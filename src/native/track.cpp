#include "track.h"
#include "time-epsilon.h"


StreamTrack::StreamTrack (TrackHost &host, int index, AVStream *stream)
	: Track(host)
	, index(index)
	, stream(stream)
	, type(stream->codecpar->codec_type)
{
	// Tracks that nothing reads are discarded at the demuxer.
	stream->discard = AVDISCARD_ALL;
}

StreamTrack::~StreamTrack ()
{
	for (AVPacket *packet : _packets) { av_packet_free(&packet); }
}

FeedLink *
Track::attachedLink ()
{
	FeedLink *writer = link();
	return writer && writer->attached() ? writer : nullptr;
}

bool
StreamTrack::enable (double segment_start, int threads, std::unique_lock<std::mutex> &lock)
{
	_threads = threads;
	_packets_sent = 0;
	_segment_start = segment_start;
	_failure = TrackFailure();

	const int error = _openCodec(lock);
	if (error < 0) {
		fail(error, averror(error));
		return false;
	}

	_enabled = true;
	_opened();
	stream->discard = AVDISCARD_DEFAULT;
	_state = TrackState::Decoding;
	_first_in_segment = true;
	return true;
}

void
StreamTrack::disable ()
{
	clear(false);
	_enabled = false;
	stream->discard = AVDISCARD_ALL;
	_state = TrackState::Idle;
	_packets_sent = 0;
}

void
StreamTrack::clear (bool)
{
	for (AVPacket *packet : _packets) { av_packet_free(&packet); }
	_packets.clear();
	_queued_bytes = 0;
	if (_state == TrackState::Flushing || _state == TrackState::Drained || _state == TrackState::Ended) { _state = TrackState::Decoding; }
	_first_in_segment = true;
}

void
StreamTrack::restart (double time, bool keep_ready)
{
	clear(keep_ready);
	_segment_start = time;
}

void
StreamTrack::queue (AVPacket *packet)
{
	_queued_bytes += packet->size;
	_packets.push_back(packet);
}

void
StreamTrack::_cut ()
{
	clear(true);
	if (_state != TrackState::Failed) { _state = TrackState::Ended; }
}

void
StreamTrack::finish ()
{
	_state = _host.fileFailed() ? TrackState::Failed : TrackState::Ended;
}

void
StreamTrack::reopen ()
{
	if (_state != TrackState::Ended) { return; }
	_state = TrackState::Drained;
	if (FeedLink *writer = attachedLink()) { writer->reopen(); }
}

void
StreamTrack::fail (int code, const std::string &message)
{
	_state = TrackState::Failed;
	_failure = { code, message };
	_host.reportError(code, message, true, index);
}

void
StreamTrack::_setDrained ()
{
	_state = TrackState::Drained;
	if (_packets_sent == 0 && _segment_start <= TIME_EPSILON && !_host.fileFailed()) { fail(AVERROR_INVALIDDATA, "the track has no data"); }
}
