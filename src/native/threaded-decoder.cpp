#include "threaded-decoder.h"
#include <algorithm>


static constexpr int QUEUE_MARGIN = 2;
static constexpr int FRAME_CAPACITY = 1;

ThreadedDecoder::ThreadedDecoder (std::function<void ()> wake)
	: _wake(std::move(wake))
{
	_thread = std::thread([this] () { _run(); });
}

ThreadedDecoder::~ThreadedDecoder ()
{
	_stop();
}

void
ThreadedDecoder::_stop ()
{
	{
		std::unique_lock<std::mutex> lock(_mutex);
		_closing = true;
		_cond.notify_all();
	}
	if (_thread.joinable()) { _thread.join(); }
	_commands.clear();
	_outputs.clear();
	_frames = 0;
}

void
ThreadedDecoder::_push (Command &&command)
{
	std::unique_lock<std::mutex> lock(_mutex);
	command.flush_id = _flush_id;
	_commands.push_back(std::move(command));
	_cond.notify_all();
}

int
ThreadedDecoder::open (const AVCodecParameters *params, AVRational time_base, int threads, FileLock &file_lock)
{
	Command command(Type::Configure, 0);
	command.params.reset(avcodec_parameters_alloc());
	if (command.params) { avcodec_parameters_copy(command.params.get(), params); }
	command.time_base = time_base;
	command.threads = threads;
	_push(std::move(command));
	return file_lock.unlocked([this] () {
		std::unique_lock<std::mutex> lock(_mutex);
		_cond.wait(lock, [this] () { return _configured; });
		_configured = false;
		return _configure_error;
	});
}

bool
ThreadedDecoder::decode (PacketPtr &packet, AVDiscard skip)
{
	std::unique_lock<std::mutex> lock(_mutex);
	if (_queued >= _capacity) { return false; }
	_queued += 1;
	Command command(Type::Decode, _flush_id);
	command.packet = std::move(packet);
	command.skip = skip;
	_commands.push_back(std::move(command));
	_cond.notify_all();
	return true;
}

void
ThreadedDecoder::flush ()
{
	_push(Command(Type::Flush, 0));
}

void
ThreadedDecoder::close ()
{
	_push(Command(Type::Close, 0));
}

void
ThreadedDecoder::reset ()
{
	std::deque<Command> dropped;
	std::deque<Output> outputs;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		dropped.swap(_commands);
		outputs.swap(_outputs);
		_queued = 0;
		_frames = 0;
		_consumed = 0;
		const uint64_t flush_id = ++_flush_id;
		_commands.emplace_back(Type::Reset, flush_id);
		_cond.notify_all();
	}
}

int64_t
ThreadedDecoder::takeConsumed ()
{
	std::unique_lock<std::mutex> lock(_mutex);
	const int64_t consumed = _consumed;
	_consumed = 0;
	return consumed;
}

const Decoder::Output *
ThreadedDecoder::front ()
{
	std::unique_lock<std::mutex> lock(_mutex);
	return _outputs.empty() ? nullptr : &_outputs.front();
}

void
ThreadedDecoder::pop ()
{
	Output output;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		output = std::move(_outputs.front());
		_outputs.pop_front();
		if (output.type == OutputType::Frame) {
			_frames -= 1;
			_cond.notify_all();
		}
	}
}

void
ThreadedDecoder::_run ()
{
	FramePtr frame = allocFrame();
	std::unique_lock<std::mutex> lock(_mutex);
	for (;;) {
		_cond.wait(lock, [this] () { return _closing || !_commands.empty(); });
		if (_closing) { break; }
		Command command = std::move(_commands.front());
		_commands.pop_front();
		if (command.type == Type::Decode) { _queued -= 1; }
		lock.unlock();
		_process(command, frame.get());
		command.packet.reset();
		command.params.reset();
		lock.lock();
	}
	lock.unlock();
	_codec.close();
}

bool
ThreadedDecoder::_emit (uint64_t flush_id, Output &&output)
{
	{
		std::unique_lock<std::mutex> lock(_mutex);
		const bool is_frame = output.type == OutputType::Frame;
		if (is_frame) { _cond.wait(lock, [&] () { return _closing || _flush_id != flush_id || _frames < FRAME_CAPACITY; }); }
		if (_closing || _flush_id != flush_id) {
			lock.unlock();
			output.frame.reset();
			return false;
		}
		if (is_frame) { _frames += 1; }
		_outputs.push_back(std::move(output));
	}
	_wake();
	return true;
}

bool
ThreadedDecoder::_receive (uint64_t flush_id, AVFrame *frame)
{
	for (;;) {
		int error = 0;
		const Received received = _codec.receive(frame, &error);
		if (received == Received::Frame) {
			Output output;
			output.type = OutputType::Frame;
			output.frame = allocFrame();
			if (!output.frame) {
				av_frame_unref(frame);
				continue;
			}
			av_frame_move_ref(output.frame.get(), frame);
			if (!_emit(flush_id, std::move(output))) { return false; }
			continue;
		}
		if (received == Received::Error) {
			Output output;
			output.type = OutputType::Error;
			output.code = error;
			_emit(flush_id, std::move(output));
			continue;
		}
		return true;
	}
}

void
ThreadedDecoder::_process (Command &command, AVFrame *frame)
{
	const uint64_t flush_id = command.flush_id;
	switch (command.type) {
		case Type::Configure: {
			int error = command.params ? 0 : AVERROR(ENOMEM);
			if (error == 0) { error = _codec.open(command.params.get(), command.time_base, command.threads); }
			std::unique_lock<std::mutex> lock(_mutex);
			if (error == 0) { _capacity = std::max(1, _codec.context()->thread_count) + QUEUE_MARGIN; }
			_configured = true;
			_configure_error = error;
			_cond.notify_all();
			break;
		}
		case Type::Decode: {
			{
				std::unique_lock<std::mutex> lock(_mutex);
				if (flush_id == _flush_id) { _consumed += command.packet->size; }
			}
			_wake();
			if (!_codec.opened()) { break; }
			_codec.context()->skip_frame = command.skip;
			int error = _codec.send(command.packet.get());
			while (error == AVERROR(EAGAIN)) {
				if (!_receive(flush_id, frame)) { return; }
				error = _codec.send(command.packet.get());
			}
			if (error < 0) {
				Output output;
				output.type = OutputType::Error;
				output.code = error;
				_emit(flush_id, std::move(output));
			}
			_receive(flush_id, frame);
			break;
		}
		case Type::Flush: {
			if (_codec.opened()) {
				_codec.drain();
				if (!_receive(flush_id, frame)) { return; }
			}
			if (!_emit(flush_id, Output())) { return; }
			_codec.flush();
			break;
		}
		case Type::Reset: _codec.flush(); break;
		case Type::Close: _codec.close(); break;
	}
}
