#include "audio-track.h"
#include "inline-decoder.h"
#include "time-epsilon.h"
#include <algorithm>
#include <iterator>


AudioTrack::AudioTrack (const TrackHost &host, int index, AVStream *stream)
	: StreamTrack(host, index, stream)
{
	_decoder = std::make_unique<InlineDecoder>([this] (CodecContextPtr ctx) { _host.events.retire(std::move(ctx)); });
	for (AudioPipeline &pipeline : _pipelines) {
		pipeline.onError = [this] (int error) { _host.events.reportError(error, averror(error), false, this->index); };
	}
}

bool
AudioTrack::enable (double segment_start, int threads, FileLock &lock)
{
	_begin(segment_start, threads);
	if (!_started(_decoder->open(stream->codecpar, stream->time_base, _threads, lock))) { return false; }
	for (AudioPipeline &pipeline : _pipelines) {
		pipeline.open(stream, _timeline.start_time);
		pipeline.restart(_segment_start);
	}
	return true;
}

void
AudioTrack::disable ()
{
	clear(false);
	_stop();
}

void
AudioTrack::_clearDecoder ()
{
	std::fill(std::begin(_taken), std::end(_taken), false);
	_clearStream();
}

void
AudioTrack::clear (bool)
{
	_clearDecoder();
	for (AudioPipeline &pipeline : _pipelines) { pipeline.clear(); }
	_audio_end = -1;
}

void
AudioTrack::restart (double time, bool keep_ready)
{
	clear(keep_ready);
	_segment_start = time;
	for (AudioPipeline &pipeline : _pipelines) { pipeline.restart(time); }
}

void
AudioTrack::reopen ()
{
	if (_reopenStream() && _writer.attached()) { _writer.reopen(); }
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
	const bool seek = _writer.takeReaderChange(_timeline.segment_start, time);
	const uint32_t added = _writer.takeAdded();
	if (seek || !added || _writer.finished()) { return seek; }
	double from = -1;
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.ring(s).live() || (added & (1u << s))) { continue; }
		const double next = _pipelines[s].nextTime();
		if (from < 0 || next < from) { from = next; }
	}
	if (from < 0) { return seek; }
	for (int s = 0; s < SLOTS; s++) {
		if (!(added & (1u << s))) { continue; }
		_pipelines[s].restart(from);
		_writer.ring(s).padUntil(from);
		_taken[s] = false;
	}
	return seek;
}

bool
AudioTrack::canKeepPlaying ()
{
	if (_state == TrackState::Failed || _writer.consumedSegment() != _timeline.segment) { return false; }
	return drained() || _audio_end >= 0;
}

double
AudioTrack::keepPlaying ()
{
	if (drained()) {
		if (!_padded && !_host.file.videoEnabled()) { return -1; }
		if (_state == TrackState::Ended) {
			_state = TrackState::Drained;
			_writer.reopen();
		}
		_writer.silenceUntil(_timeline.duration);
		return -1;
	}
	_clearDecoder();
	for (AudioPipeline &pipeline : _pipelines) { pipeline.resume(); }
	return _audio_end;
}

LoopCut
AudioTrack::cutAtLoop (int64_t *segment)
{
	const LoopCut cut = _writer.cutAtLoop(segment);
	if (cut == LoopCut::Cut && enabled()) {
		clear(true);
		_markCut();
	}
	return cut;
}

bool
AudioTrack::complete ()
{
	if (!drained() || _decoder->front() || _writer.silencePending()) { return false; }
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.ring(s).live()) { continue; }
		const AudioPipeline &pipeline = _pipelines[s];
		if (pipeline.needsFlush() || pipeline.pending() > 0 || _writer.ring(s).silenceRemaining() > 0) { return false; }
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
		RingWriter &ring = _writer.ring(s);
		if (!ring.live()) { continue; }
		const int64_t pending = std::max(_pipelines[s].pending(), ring.padRemaining());
		if (ring.freeFrames() < ring.capacity() / 4) { ring.overrun(pending); }
		const int64_t free = ring.freeFrames();
		if ((_pipelines[s].pending() > 0 || ring.padRemaining() > 0) && free > 0) { return true; }
		if (free < ring.capacity() / 4) { all = false; }
	}
	if (all) { return true; }
	if (!drained()) { return false; }
	for (int s = 0; s < SLOTS; s++) {
		if (_writer.ring(s).live() && _pipelines[s].needsFlush()) { return false; }
	}
	for (int s = 0; s < SLOTS; s++) {
		RingWriter &ring = _writer.ring(s);
		if (!ring.live()) { continue; }
		const int64_t remaining = ring.silenceRemaining();
		if (remaining > 0 && ring.freeFrames() >= remaining) { return true; }
	}
	return false;
}

StepResult
AudioTrack::step (FileLock &lock)
{
	bool pending = false;
	int64_t written = 0;
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.ring(s).live() || (_pipelines[s].pending() == 0 && _writer.ring(s).padRemaining() == 0)) { continue; }
		pending = true;
		written += _writePending(s);
	}
	if (pending) { return written > 0 ? StepResult::Progress : StepResult::Blocked; }

	const StepResult result = _decodeStep(*this, lock);
	if (result != StepResult::Blocked || !drained()) { return result; }

	bool flushed = false;
	for (int s = 0; s < SLOTS; s++) {
		if (!_writer.ring(s).live() || !_pipelines[s].needsFlush()) { continue; }
		flushed = true;
		const int error = _pipelines[s].flush();
		if (error < 0) { _host.events.reportError(error, averror(error), false, index); }
	}
	if (flushed) { return StepResult::Progress; }
	for (int s = 0; s < SLOTS; s++) {
		RingWriter &ring = _writer.ring(s);
		if (ring.live() && ring.silenceRemaining() > 0) { written += ring.writeSilence(); }
	}
	return written > 0 ? StepResult::Progress : StepResult::Blocked;
}

Handled
AudioTrack::handleOutput (const Decoder::Output &output, FileLock &)
{
	switch (output.type) {
		case Decoder::OutputType::Frame:
			if (_host.stop.requestsPending()) { return Handled::Interrupted; }
			return _handleFrame(output.frame.get()) ? Handled::Done : Handled::Kept;
		case Decoder::OutputType::Error:
			_host.events.reportError(output.code, averror(output.code), false, index);
			return Handled::Done;
		case Decoder::OutputType::Flushed:
			_setDrained();
			if (_state != TrackState::Failed && (_padded || _host.file.videoEnabled())) { _writer.silenceUntil(_timeline.duration); }
			return Handled::Done;
	}
	return Handled::Done;
}

bool
AudioTrack::_handleFrame (const AVFrame *frame)
{
	bool all = true;
	for (int s = 0; s < SLOTS; s++) {
		RingWriter &ring = _writer.ring(s);
		if (!ring.live() || _taken[s]) { continue; }
		AudioPipeline &pipeline = _pipelines[s];
		const int channels = ring.outputChannels(frame->ch_layout.nb_channels);
		const bool consumed = pipeline.push(frame, ring.rate(), channels);
		if (pipeline.channels() > 0) { ring.setChannels(pipeline.channels(), _timeline.segment); }
		if (consumed) {
			_taken[s] = true;
			if (pipeline.decodedEnd() >= 0) { _audio_end = pipeline.decodedEnd(); }
		}
		else { all = false; }
		if (pipeline.pending() > 0) { _writePending(s); }
	}
	if (!all) { return false; }
	std::fill(std::begin(_taken), std::end(_taken), false);
	return true;
}

int64_t
AudioTrack::_writePending (int slot)
{
	RingWriter &ring = _writer.ring(slot);
	if (ring.padRemaining() > 0) { return ring.writePad(); }
	AudioPipeline &pipeline = _pipelines[slot];
	_sources.resize(static_cast<size_t>(pipeline.channels()));
	for (int c = 0; c < pipeline.channels(); c++) { _sources[c] = pipeline.plane(c); }
	const int64_t written = ring.write(_sources.data(), pipeline.pending());
	pipeline.consume(written);
	return written;
}
