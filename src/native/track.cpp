#include "track.h"
#include "time-epsilon.h"


StreamTrack::StreamTrack (const TrackHost &host, int index, AVStream *stream)
	: index(index)
	, stream(stream)
	, type(stream->codecpar->codec_type)
	, _host(host)
	, _timeline(host.file.timeline())
{
	// Tracks that nothing reads are discarded at the demuxer.
	stream->discard = AVDISCARD_ALL;
}

void
StreamTrack::_begin (double segment_start, int threads)
{
	_threads = threads;
	_packets_sent = 0;
	_segment_start = segment_start;
	_failure = TrackFailure();
}

bool
StreamTrack::_started (int error)
{
	if (error < 0) {
		fail(error, averror(error));
		return false;
	}
	_enabled = true;
	stream->discard = AVDISCARD_DEFAULT;
	_state = TrackState::Decoding;
	_first_in_segment = true;
	return true;
}

void
StreamTrack::_stop ()
{
	_enabled = false;
	if (_decoder) { _decoder->close(); }
	stream->discard = AVDISCARD_ALL;
	_state = TrackState::Idle;
	_packets_sent = 0;
}

void
StreamTrack::_clearStream ()
{
	_packets.clear();
	_queued_bytes = 0;
	if (_state == TrackState::Flushing || _state == TrackState::Drained || _state == TrackState::Ended) { _state = TrackState::Decoding; }
	_first_in_segment = true;
	if (_decoder) { _decoder->reset(); }
}

void
StreamTrack::_markCut ()
{
	if (_state != TrackState::Failed) { _state = TrackState::Ended; }
}

void
StreamTrack::finish ()
{
	_state = _host.file.failed() ? TrackState::Failed : TrackState::Ended;
}

bool
StreamTrack::_reopenStream ()
{
	if (_state != TrackState::Ended) { return false; }
	_state = TrackState::Drained;
	return true;
}

void
StreamTrack::fail (int code, const std::string &message)
{
	_state = TrackState::Failed;
	_failure = { code, message, index };
	_host.events.reportError(code, message, true, index);
}

void
StreamTrack::_setDrained ()
{
	_state = TrackState::Drained;
	if (_packets_sent == 0 && _segment_start <= TIME_EPSILON && !_host.file.failed()) { fail(AVERROR_INVALIDDATA, "the track has no data"); }
}
