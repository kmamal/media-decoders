#include "audio-track.h"
#include "time-epsilon.h"
#include <algorithm>
#include <iterator>


AudioTrack::AudioTrack (TrackHost &host, int index, AVStream *stream)
	: StreamTrack(host, index, stream)
{
	_stash = av_frame_alloc();
	for (AudioPipeline &pipeline : _pipelines) {
		pipeline.onError = [this] (int error) { _host.reportError(error, averror(error), false, this->index); };
	}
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
	for (AudioPipeline &pipeline : _pipelines) {
		pipeline.open(stream, _host.startTime());
		pipeline.restart(_segment_start);
	}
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
	std::fill(std::begin(_taken), std::end(_taken), false);
	StreamTrack::clear(keep_ready);
	_codec.flush();
}

void
AudioTrack::clear (bool keep_ready)
{
	_clearDecoder(keep_ready);
	for (AudioPipeline &pipeline : _pipelines) { pipeline.clear(); }
	_audio_end = -1;
}

void
AudioTrack::restart (double time, bool keep_ready)
{
	StreamTrack::restart(time, keep_ready);
	for (AudioPipeline &pipeline : _pipelines) { pipeline.restart(time); }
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
	for (AudioPipeline &pipeline : _pipelines) { pipeline.restart(time); }
	_segment_start = time;
	_first_in_segment = true;
}

bool
AudioTrack::takeReaderChange (double *time)
{
	const bool seek = _writer.takeReaderChange(_host.segmentStart(), time);
	const uint32_t added = _writer.takeAdded();
	if (seek || !added || _writer.finished()) { return seek; }
	double from = -1;
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.live(s) || (added & (1u << s))) { continue; }
		const double next = _pipelines[s].nextTime();
		if (from < 0 || next < from) { from = next; }
	}
	if (from < 0) { return seek; }
	for (int s = 0; s < SLOTS; s++) {
		if (!(added & (1u << s))) { continue; }
		_pipelines[s].restart(from);
		_writer.padUntil(s, from);
		_taken[s] = false;
	}
	return seek;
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
	for (AudioPipeline &pipeline : _pipelines) { pipeline.resume(); }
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
	if (!drained() || _has_stash || _writer.silencePending()) { return false; }
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.live(s)) { continue; }
		const AudioPipeline &pipeline = _pipelines[s];
		if (pipeline.needsFlush() || pipeline.pending() > 0 || _writer.silenceRemaining(s) > 0) { return false; }
	}
	return true;
}

bool
AudioTrack::hasRoom ()
{
	if (!_writer.active()) { return false; }
	_writer.trackProgress();
	bool all = true;
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.live(s)) { continue; }
		const int64_t pending = std::max(_pipelines[s].pending(), _writer.padRemaining(s));
		if (_writer.freeFrames(s) < _writer.capacity(s) / 4) { _writer.overrun(s, pending); }
		const int64_t free = _writer.freeFrames(s);
		if ((_pipelines[s].pending() > 0 || _writer.padRemaining(s) > 0) && free > 0) { return true; }
		if (free < _writer.capacity(s) / 4) { all = false; }
	}
	if (all) { return true; }
	if (!drained()) { return false; }
	for (int s = 0; s < SLOTS; s++) {
		if (_writer.live(s) && _pipelines[s].needsFlush()) { return false; }
	}
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.live(s)) { continue; }
		const int64_t remaining = _writer.silenceRemaining(s);
		if (remaining > 0 && _writer.freeFrames(s) >= remaining) { return true; }
	}
	return false;
}

StepResult
AudioTrack::step (std::unique_lock<std::mutex> &lock)
{
	bool pending = false;
	int64_t written = 0;
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.live(s) || (_pipelines[s].pending() == 0 && _writer.padRemaining(s) == 0)) { continue; }
		pending = true;
		written += _writePending(s);
	}
	if (pending) { return written > 0 ? StepResult::Progress : StepResult::Blocked; }
	if (_has_stash) {
		_handleFrame();
		return StepResult::Progress;
	}
	if (drained()) {
		bool flushed = false;
		for (int s = 0; s < SLOTS; s++) {
			if (!_writer.live(s) || !_pipelines[s].needsFlush()) { continue; }
			flushed = true;
			const int error = _pipelines[s].flush();
			if (error < 0) { _host.reportError(error, averror(error), false, index); }
		}
		if (flushed) { return StepResult::Progress; }
		for (int s = 0; s < SLOTS; s++) {
			if (_writer.live(s) && _writer.silenceRemaining(s) > 0) { written += _writer.writeSilence(s); }
		}
		return written > 0 ? StepResult::Progress : StepResult::Blocked;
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
	bool all = true;
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.live(s) || _taken[s]) { continue; }
		AudioPipeline &pipeline = _pipelines[s];
		const int channels = _writer.outputChannels(s, _stash->ch_layout.nb_channels);
		const bool consumed = pipeline.push(_stash, _writer.rate(s), channels);
		if (pipeline.channels() > 0) { _writer.setChannels(s, pipeline.channels(), _host.currentSegment()); }
		if (consumed) {
			_taken[s] = true;
			if (pipeline.decodedEnd() >= 0) { _audio_end = pipeline.decodedEnd(); }
		}
		else { all = false; }
		if (pipeline.pending() > 0) { _writePending(s); }
	}
	if (!all) { return; }
	av_frame_unref(_stash);
	_has_stash = false;
	std::fill(std::begin(_taken), std::end(_taken), false);
}

int64_t
AudioTrack::_writePending (int slot)
{
	if (_writer.padRemaining(slot) > 0) { return _writer.writePad(slot); }
	AudioPipeline &pipeline = _pipelines[slot];
	_sources.resize(static_cast<size_t>(pipeline.channels()));
	for (int c = 0; c < pipeline.channels(); c++) { _sources[c] = pipeline.plane(c); }
	const int64_t written = _writer.write(slot, _sources.data(), pipeline.pending());
	pipeline.consume(written);
	return written;
}
