#ifndef _MEDIA_DECODERS_TRACK_H_
#define _MEDIA_DECODERS_TRACK_H_

#include "file-lock.h"
#include "ffmpeg.h"
#include "decoder.h"
#include "feed-link.h"
#include "track-host.h"
#include <deque>
#include <memory>
#include <mutex>
#include <string>

enum class TrackState {
	Idle,
	Decoding,
	Flushing,
	Drained,
	Ended,
	Failed,
};

enum class StepResult {
	Progress,
	NeedPackets,
	Blocked,
	Interrupted,
};

enum class Handled {
	Done,
	Kept,
	Blocked,
	Interrupted,
};

inline FeedLink *
attachedOnly (FeedLink &link)
{
	return link.attached() ? &link : nullptr;
}

// Every method is called with the file's mutex held.
class StreamTrack {
public:
	bool enabled () const { return _enabled; }
	TrackState state () const { return _state; }
	bool failed () const { return _state == TrackState::Failed; }
	bool ended () const { return _state == TrackState::Ended || _state == TrackState::Failed; }
	bool drained () const { return _state == TrackState::Drained || _state == TrackState::Ended || _state == TrackState::Failed; }
	const TrackFailure &failure () const { return _failure.code != 0 ? _failure : _host.file.failure(); }
	int64_t queuedBytes () const { return _queued_bytes; }
	void finish ();
	void fail (int code, const std::string &message);

	const int index;
	AVStream *const stream;
	const AVMediaType type;

protected:
	StreamTrack (const TrackHost &host, int index, AVStream *stream);
	~StreamTrack () = default;

	void _begin (double segment_start, int threads);
	bool _started (int error);
	void _stop ();
	void _clearStream ();
	void _markCut ();
	bool _reopenStream ();
	void _setDrained ();

	template <typename Self> void _queue (Self &self, PacketPtr packet);
	template <typename Self> StepResult _decodeStep (Self &self, FileLock &lock);

	const TrackHost _host;
	const Timeline &_timeline;
	bool _enabled = false;
	TrackState _state = TrackState::Idle;
	int _threads = 0;
	int64_t _packets_sent = 0;
	std::deque<PacketPtr> _packets;
	int64_t _queued_bytes = 0;

	double _segment_start = 0;
	bool _first_in_segment = true;
	TrackFailure _failure;
	std::unique_ptr<Decoder> _decoder;

private:
	template <typename Self> bool _sendPackets (Self &self);
	template <typename Self> StepResult _drainOutputs (Self &self, FileLock &lock);
};

template <typename Self>
void
StreamTrack::_queue (Self &self, PacketPtr packet)
{
	_queued_bytes += packet->size;
	_packets.push_back(std::move(packet));
	_sendPackets(self);
}

template <typename Self>
bool
StreamTrack::_sendPackets (Self &self)
{
	if (!_decoder || _state != TrackState::Decoding) { return false; }
	while (!_packets.empty()) {
		const AVPacket &packet = *_packets.front();
		const AVDiscard skip = self.skipPacket(packet);
		const int64_t pts = packet.pts != AV_NOPTS_VALUE ? packet.pts : packet.dts;
		if (!_decoder->decode(_packets.front(), skip)) { return false; }
		self.packetSent(pts, skip != AVDISCARD_DEFAULT);
		_packets.pop_front();
		_packets_sent += 1;
	}
	if (!_timeline.demux_eof) { return true; }
	_decoder->flush();
	_state = TrackState::Flushing;
	return false;
}

template <typename Self>
StepResult
StreamTrack::_decodeStep (Self &self, FileLock &lock)
{
	_queued_bytes -= _decoder->takeConsumed();
	const bool need_packets = _sendPackets(self);
	const StepResult drained = _drainOutputs(self, lock);
	if (drained != StepResult::Blocked) { return drained; }
	if (!_decoder->pump(lock)) { return need_packets ? StepResult::NeedPackets : StepResult::Blocked; }
	_queued_bytes -= _decoder->takeConsumed();
	if (_host.stop.closing()) { return StepResult::Interrupted; }
	const StepResult result = _drainOutputs(self, lock);
	return result == StepResult::Blocked ? StepResult::Progress : result;
}

template <typename Self>
StepResult
StreamTrack::_drainOutputs (Self &self, FileLock &lock)
{
	bool progress = false;
	const Decoder::Output *output;
	while (!_host.stop.closing() && (output = _decoder->front())) {
		const Handled handled = self.handleOutput(*output, lock);
		if (handled == Handled::Blocked || handled == Handled::Interrupted) { break; }
		progress = true;
		if (handled == Handled::Kept) { break; }
		_decoder->pop();
	}
	if (_host.stop.shouldStop()) { return StepResult::Interrupted; }
	return progress ? StepResult::Progress : StepResult::Blocked;
}

#endif // _MEDIA_DECODERS_TRACK_H_
