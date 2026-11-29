#include "packet-decoder.h"
#include <algorithm>


static constexpr int QUEUE_MARGIN = 2;

PacketDecoder::PacketDecoder (PacketDecoderSink &sink)
	: _sink(sink)
{
	_thread = std::thread([this] () { _run(); });
}

PacketDecoder::~PacketDecoder ()
{
	close();
}

void
PacketDecoder::close ()
{
	{
		std::unique_lock<std::mutex> lock(_mutex);
		_closing = true;
		_cond.notify_all();
	}
	if (_thread.joinable()) { _thread.join(); }
	for (Command &command : _commands) { _free(command); }
	_commands.clear();
}

void
PacketDecoder::_free (Command &command)
{
	av_packet_free(&command.packet);
	avcodec_parameters_free(&command.params);
}

void
PacketDecoder::_push (Command &&command)
{
	std::unique_lock<std::mutex> lock(_mutex);
	command.flush_id = _flush_id;
	_commands.push_back(std::move(command));
	_cond.notify_all();
}

void
PacketDecoder::configure (const AVCodecParameters *params, AVRational time_base, int threads, std::function<void (AVCodecContext *)> hook)
{
	Command command(Type::Configure, 0);
	command.params = avcodec_parameters_alloc();
	if (command.params) { avcodec_parameters_copy(command.params, params); }
	command.time_base = time_base;
	command.threads = threads;
	command.hook = std::move(hook);
	_push(std::move(command));
}

bool
PacketDecoder::decode (AVPacket *packet, AVDiscard skip)
{
	std::unique_lock<std::mutex> lock(_mutex);
	if (_queued >= _capacity) { return false; }
	_queued += 1;
	Command command(Type::Decode, _flush_id);
	command.packet = packet;
	command.skip = skip;
	_commands.push_back(std::move(command));
	_cond.notify_all();
	return true;
}

void
PacketDecoder::flush ()
{
	_push(Command(Type::Flush, 0));
}

void
PacketDecoder::unconfigure ()
{
	_push(Command(Type::Unconfigure, 0));
}

uint64_t
PacketDecoder::reset ()
{
	std::deque<Command> dropped;
	uint64_t flush_id;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		dropped.swap(_commands);
		_queued = 0;
		flush_id = ++_flush_id;
		_commands.emplace_back(Type::Reset, flush_id);
		_cond.notify_all();
	}
	for (Command &command : dropped) { _free(command); }
	return flush_id;
}

void
PacketDecoder::wake ()
{
	std::unique_lock<std::mutex> lock(_mutex);
	_woken = true;
	_cond.notify_all();
}

uint64_t
PacketDecoder::flushId ()
{
	std::unique_lock<std::mutex> lock(_mutex);
	return _flush_id;
}

void
PacketDecoder::_run ()
{
	AVFrame *frame = av_frame_alloc();
	std::unique_lock<std::mutex> lock(_mutex);
	for (;;) {
		_cond.wait(lock, [this] () { return _closing || !_commands.empty(); });
		if (_closing) { break; }
		Command command = std::move(_commands.front());
		_commands.pop_front();
		if (command.type == Type::Decode) { _queued -= 1; }
		lock.unlock();
		_process(command, frame);
		_free(command);
		lock.lock();
	}
	lock.unlock();
	_codec.close();
	av_frame_free(&frame);
}

bool
PacketDecoder::_emit (uint64_t flush_id, const std::function<bool ()> &deliver)
{
	for (;;) {
		{
			std::unique_lock<std::mutex> lock(_mutex);
			if (_closing || _flush_id != flush_id) { return false; }
			_woken = false;
		}
		if (deliver()) { return true; }
		std::unique_lock<std::mutex> lock(_mutex);
		_cond.wait(lock, [&] () { return _closing || _woken || _flush_id != flush_id; });
	}
}

bool
PacketDecoder::_receive (uint64_t flush_id, AVFrame *frame)
{
	for (;;) {
		int error = 0;
		const Received received = _codec.receive(frame, &error);
		if (received == Received::Frame) {
			const bool delivered = _emit(flush_id, [&] () { return _sink.frame(frame, flush_id); });
			av_frame_unref(frame);
			if (!delivered) { return false; }
			continue;
		}
		if (received == Received::Error) {
			_sink.error(error, flush_id);
			continue;
		}
		return true;
	}
}

void
PacketDecoder::_process (Command &command, AVFrame *frame)
{
	const uint64_t flush_id = command.flush_id;
	switch (command.type) {
		case Type::Configure: {
			int error = command.params ? 0 : AVERROR(ENOMEM);
			if (error == 0) { error = _codec.open(command.params, command.time_base, command.threads, command.hook); }
			if (error == 0) {
				std::unique_lock<std::mutex> lock(_mutex);
				_capacity = std::max(1, _codec.context()->thread_count) + QUEUE_MARGIN;
			}
			_sink.configured(error, flush_id);
			break;
		}
		case Type::Decode: {
			_sink.consumed(command.packet->size, flush_id);
			if (!_codec.opened()) { break; }
			_codec.context()->skip_frame = command.skip;
			int error = _codec.send(command.packet);
			while (error == AVERROR(EAGAIN)) {
				if (!_receive(flush_id, frame)) { return; }
				error = _codec.send(command.packet);
			}
			if (error < 0) { _sink.error(error, flush_id); }
			_receive(flush_id, frame);
			break;
		}
		case Type::Flush: {
			if (_codec.opened()) {
				_codec.drain();
				if (!_receive(flush_id, frame)) { return; }
			}
			if (!_emit(flush_id, [&] () { return _sink.flushed(flush_id); })) { return; }
			_codec.flush();
			break;
		}
		case Type::Reset: _codec.flush(); break;
		case Type::Unconfigure:
			_codec.close();
			_sink.released();
			break;
	}
}
