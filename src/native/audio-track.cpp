#include "audio-track.h"
#include "time-epsilon.h"


AudioTrack::AudioTrack (TrackHost &host, int index, AVStream *stream)
	: StreamTrack(host, index, stream)
{
	_stash = av_frame_alloc();
	_pipeline.onError = [this] (int error) { _host.reportError(error, averror(error), false, this->index); };
}

AudioTrack::~AudioTrack ()
{
	av_frame_free(&_stash);
}

int
AudioTrack::_openCodec (std::unique_lock<std::mutex> &)
{
	return _codec.open(stream->codecpar, stream->time_base, _threads, [this] (AVCodecContext *ctx) { _configure(ctx); });
}

void
AudioTrack::_configure (AVCodecContext *)
{
	_pipeline.open(stream, _host.startTime());
	_pipeline.restart(_segment_start);
}

void
AudioTrack::disable ()
{
	_host.retire(_codec.release());
	StreamTrack::disable();
}

void
AudioTrack::_clearDecoder (bool keep_ready)
{
	if (_stash) { av_frame_unref(_stash); }
	_has_stash = false;
	StreamTrack::clear(keep_ready);
	_codec.flush();
}

void
AudioTrack::clear (bool keep_ready)
{
	_clearDecoder(keep_ready);
	_pipeline.clear();
	_audio_end = -1;
}

void
AudioTrack::restart (double time, bool keep_ready)
{
	StreamTrack::restart(time, keep_ready);
	_pipeline.restart(time);
}

bool
AudioTrack::canSeekForward (double time, int64_t)
{
	if (drained() || _audio_end < 0) { return false; }
	return time >= _audio_end - TIME_EPSILON;
}

void
AudioTrack::seekForward (double time, int64_t)
{
	_pipeline.restart(time);
	_segment_start = time;
	_first_in_segment = true;
}

bool
AudioTrack::canKeepPlaying ()
{
	if (_state == TrackState::Failed || _writer.consumedSegment() != _host.currentSegment()) { return false; }
	return drained() || _audio_end >= 0;
}

double
AudioTrack::keepPlaying ()
{
	if (drained()) {
		if (!_padded && !_host.videoEnabled()) { return -1; }
		if (_state == TrackState::Ended) {
			_state = TrackState::Drained;
			_writer.reopen();
		}
		_writer.silenceUntil(_host.duration());
		return -1;
	}
	_clearDecoder(true);
	_pipeline.resume();
	return _audio_end;
}

LoopCut
AudioTrack::cutAtLoop (int64_t *segment)
{
	const LoopCut cut = _writer.cutAtLoop(segment);
	if (cut == LoopCut::Cut && enabled()) { _cut(); }
	return cut;
}

bool
AudioTrack::complete ()
{
	if (!drained() || _has_stash) { return false; }
	if (_pipeline.needsFlush()) { return false; }
	return _pipeline.pending() == 0 && _writer.silenceRemaining() == 0;
}

bool
AudioTrack::hasRoom ()
{
	if (!_writer.active()) { return false; }
	const int64_t free = _writer.freeFrames();
	if (free >= _writer.capacity() / 4) { return true; }
	if (_pipeline.pending() > 0) { return free > 0; }
	if (drained() && !_pipeline.needsFlush()) {
		const int64_t remaining = _writer.silenceRemaining();
		return remaining > 0 && free >= remaining;
	}
	return false;
}

StepResult
AudioTrack::step (std::unique_lock<std::mutex> &lock)
{
	if (_pipeline.pending() > 0) { return _writePending() > 0 ? StepResult::Progress : StepResult::Blocked; }
	if (_has_stash) {
		_handleFrame();
		return StepResult::Progress;
	}
	if (drained()) {
		if (_pipeline.needsFlush()) {
			const int error = _pipeline.flush();
			if (error < 0) { _host.reportError(error, averror(error), false, index); }
			return StepResult::Progress;
		}
		if (_writer.silenceRemaining() > 0) { return _writer.writeSilence() > 0 ? StepResult::Progress : StepResult::Blocked; }
		return StepResult::Blocked;
	}

	Decode work = _take();
	lock.unlock();
	_decode(work);
	lock.lock();
	return _commit(work);
}

AudioTrack::Decode
AudioTrack::_take ()
{
	Decode work;
	if (!_packets.empty()) { work.packet = _packets.front(); }
	else { work.drain = _host.demuxEnded() && _state == TrackState::Decoding; }
	return work;
}

void
AudioTrack::_decode (Decode &work)
{
	work.received = _codec.receive(_stash, &work.receive_error);
	if (work.received != Received::NeedPacket) { return; }
	if (work.packet) {
		work.send_error = _codec.send(work.packet);
		work.sent = true;
	}
	else if (work.drain) {
		_codec.drain();
		work.drained = true;
	}
}

StepResult
AudioTrack::_commit (const Decode &work)
{
	if (work.sent) {
		AVPacket *packet = _packets.front();
		_packets.pop_front();
		_queued_bytes -= packet->size;
		_packets_sent += 1;
		av_packet_free(&packet);
	}
	if (work.drained) { _state = TrackState::Flushing; }
	if (work.received == Received::Frame) { _has_stash = true; }
	if (_host.closing()) { return StepResult::Interrupted; }

	switch (work.received) {
		case Received::NeedPacket:
			if (!work.sent && !work.drained) { return StepResult::NeedPackets; }
			if (work.send_error < 0) { _host.reportError(work.send_error, averror(work.send_error), false, index); }
			break;
		case Received::Error:
			_host.reportError(work.receive_error, averror(work.receive_error), false, index);
			break;
		case Received::Drained:
			_setDrained();
			if (_state != TrackState::Failed && (_padded || _host.videoEnabled())) { _writer.silenceUntil(_host.duration()); }
			break;
		case Received::Frame:
			break;
	}

	if (_host.requestsPending()) { return StepResult::Interrupted; }
	if (work.received == Received::Frame) { _handleFrame(); }
	return StepResult::Progress;
}

void
AudioTrack::_handleFrame ()
{
	const int channels = _writer.outputChannels(_stash->ch_layout.nb_channels);
	const bool consumed = _pipeline.push(_stash, _writer.rate(), channels);
	if (_pipeline.channels() > 0) { _writer.setChannels(_pipeline.channels(), _host.currentSegment()); }
	if (consumed) {
		if (_pipeline.decodedEnd() >= 0) { _audio_end = _pipeline.decodedEnd(); }
		av_frame_unref(_stash);
		_has_stash = false;
	}
	if (_pipeline.pending() > 0) { _writePending(); }
}

int64_t
AudioTrack::_writePending ()
{
	_sources.resize(static_cast<size_t>(_pipeline.channels()));
	for (int c = 0; c < _pipeline.channels(); c++) { _sources[c] = _pipeline.plane(c); }
	const int64_t written = _writer.write(_sources.data(), _pipeline.pending());
	_pipeline.consume(written);
	return written;
}
