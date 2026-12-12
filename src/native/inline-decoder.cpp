#include "inline-decoder.h"


InlineDecoder::InlineDecoder (std::function<void (CodecContextPtr)> retire)
	: _retire(std::move(retire))
{}

int
InlineDecoder::open (const AVCodecParameters *params, AVRational time_base, int threads, FileLock &)
{
	reset();
	return _codec.open(params, time_base, threads);
}

void
InlineDecoder::close ()
{
	reset();
	if (_codec.opened()) { _retire(_codec.release()); }
}

bool
InlineDecoder::decode (PacketPtr &packet, AVDiscard skip)
{
	if (_packet) { return false; }
	_packet = std::move(packet);
	_skip = skip;
	return true;
}

void
InlineDecoder::reset ()
{
	while (!_outputs.empty()) { pop(); }
	_packet.reset();
	_drain = false;
	_receiving = false;
	_consumed = 0;
	_codec.flush();
}

int64_t
InlineDecoder::takeConsumed ()
{
	const int64_t consumed = _consumed;
	_consumed = 0;
	return consumed;
}

void
InlineDecoder::pop ()
{
	Output output = std::move(_outputs.front());
	_outputs.pop_front();
	if (output.type != OutputType::Frame) { return; }
	_frames -= 1;
	av_frame_unref(output.frame.get());
	if (!_spare) { _spare = std::move(output.frame); }
}

void
InlineDecoder::_push (OutputType type, int code)
{
	Output output;
	output.type = type;
	output.code = code;
	_outputs.push_back(std::move(output));
}

bool
InlineDecoder::pump (FileLock &lock)
{
	if (_frames > 0 || !_codec.opened() || (!_packet && !_drain && !_receiving)) { return false; }
	if (!_spare) { _spare = allocFrame(); }
	if (!_spare) {
		_push(OutputType::Error, AVERROR(ENOMEM));
		return true;
	}

	int receive_error = 0;
	bool sent = false;
	bool drained = false;
	int send_error = 0;
	const Received received = lock.unlocked([&] () {
		const Received result = _codec.receive(_spare.get(), &receive_error);
		if (result == Received::NeedPacket) {
			if (_packet) {
				_codec.context()->skip_frame = _skip;
				send_error = _codec.send(_packet.get());
				sent = true;
			}
			else if (_drain) {
				_codec.drain();
				drained = true;
			}
		}
		return result;
	});

	switch (received) {
		case Received::Frame: {
			Output output;
			output.type = OutputType::Frame;
			output.frame = std::move(_spare);
			_outputs.push_back(std::move(output));
			_frames += 1;
			return true;
		}
		case Received::Error:
			_push(OutputType::Error, receive_error);
			return true;
		case Received::Drained:
			_receiving = false;
			_codec.flush();
			_push(OutputType::Flushed, 0);
			return true;
		case Received::NeedPacket:
			break;
	}
	if (sent) {
		_consumed += _packet->size;
		_packet.reset();
		_receiving = true;
		if (send_error < 0) { _push(OutputType::Error, send_error); }
		return true;
	}
	if (drained) {
		_drain = false;
		_receiving = true;
		return true;
	}
	_receiving = false;
	return false;
}
