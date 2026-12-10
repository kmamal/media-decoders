#include "video-track.h"
#include "time-epsilon.h"
#include <cmath>
#include <algorithm>


VideoTrack::VideoTrack (TrackHost &host, int index, AVStream *stream, AVFormatContext *format)
	: StreamTrack(host, index, stream)
	, _format(format)
{
	_output.orientation = Orientation::of(stream->codecpar);
	_pending_frame = av_frame_alloc();
}

VideoTrack::~VideoTrack ()
{
	_decoder.reset();
	av_frame_free(&_pending_frame);
	_resetOutput();
}

int
VideoTrack::_openCodec (std::unique_lock<std::mutex> &lock)
{
	if (!_decoder) {
		PacketDecoderSink &sink = *this;
		_decoder = std::make_unique<PacketDecoder>(sink);
	}
	const int scaler_threads = _threads <= 2 ? _threads : std::max(1, _threads / 4);
	const int decoder_threads = _threads <= 2 ? 1 : _threads - scaler_threads;
	_configuring = true;
	_decoder->configure(stream->codecpar, stream->time_base, decoder_threads, [this, scaler_threads] (AVCodecContext *) {
		_resetOutput();
		_output.sws = sws_alloc_context();
		_output.sws->flags = SWS_BICUBIC;
		_output.sws->threads = scaler_threads;
	});
	_flush_id = _decoder->flushId();
	_configured_cond.wait(lock, [this] () { return !_configuring; });
	return _configure_error;
}

// Runs after configured arrived, and the decoder thread handles commands in order, so no callback of an earlier flush id still reads _params.
void
VideoTrack::_opened ()
{
	const AVCodecParameters *params = stream->codecpar;
	_params.time_base = stream->time_base;
	const AVRational rate = av_guess_frame_rate(_format, stream, nullptr);
	_params.frame_duration = rate.num > 0 ? av_q2d(av_inv_q(rate)) : 1.0 / 25;
	const AVCodecDescriptor *descriptor = avcodec_descriptor_get(params->codec_id);
	_params.in_order = descriptor && !(descriptor->props & AV_CODEC_PROP_REORDER);
	_params.full_range = params->color_range == AVCOL_RANGE_JPEG;
	_params.colorspace = defaultColorspace(params->color_space, params->height);
	_params.range = defaultRange(params->color_range);
	_params.transfer = params->color_trc;
}

void
VideoTrack::_resetOutput ()
{
	sws_free_context(&_output.sws);
	av_frame_free(&_output.scaled);
}

void
VideoTrack::disable ()
{
	StreamTrack::disable();
	if (_decoder) { _decoder->unconfigure(); }
	_ready.clear();
}

void
VideoTrack::clear (bool keep_ready)
{
	if (!keep_ready) {
		for (const OutFrame &frame : _ready) { _writer.takeBack(frame); }
		_ready.clear();
	}
	if (_pending_frame) { av_frame_unref(_pending_frame); }
	_has_pending = false;
	_sent.clear();
	_sent_valid = true;
	StreamTrack::clear(keep_ready);
	_last_decoded = -1;
	if (_decoder) { _flush_id = _decoder->reset(); }
	_output_blocked = false;
}

void
VideoTrack::queue (AVPacket *packet)
{
	StreamTrack::queue(packet);
	_sendPackets();
}

bool
VideoTrack::_sendPackets ()
{
	if (!_decoder || _state != TrackState::Decoding) { return false; }
	while (!_packets.empty()) {
		AVPacket *packet = _packets.front();
		// Packets of frames that end before the reader's position and that no other frame refers to, which many H.264 and HEVC files have, aren't even decoded, so a display that falls behind catches up on decoding too.
		AVDiscard skip = AVDISCARD_DEFAULT;
		if (packet->pts != AV_NOPTS_VALUE) {
			const double end = toSeconds(packet->pts + packet->duration, _params.time_base) - _host.startTime();
			if (packet->duration > 0 && _writer.behindReader(_host.currentSegment(), end)) { skip = AVDISCARD_NONREF; }
		}
		const int64_t pts = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
		if (!_decoder->decode(packet, skip)) { return false; }
		_noteSent(pts, skip != AVDISCARD_DEFAULT);
		_packets.pop_front();
		_packets_sent += 1;
	}
	if (!_host.demuxEnded()) { return true; }
	_decoder->flush();
	_state = TrackState::Flushing;
	return false;
}

void
VideoTrack::_noteSent (int64_t pts, bool skipped)
{
	if (!_params.in_order || !_sent_valid) { return; }
	if (pts == AV_NOPTS_VALUE) {
		_sent_valid = false;
		_sent.clear();
		return;
	}
	_sent.push_back({ pts, skipped });
}

VideoTrack::Next
VideoTrack::_nextFromPackets (int64_t pts, double *next)
{
	if (!_params.in_order || !_sent_valid || pts == AV_NOPTS_VALUE) { return Next::Unknown; }
	while (!_sent.empty() && _sent.front().pts <= pts) { _sent.pop_front(); }
	if (!_sent.empty()) {
		if (_sent.front().skipped) { return Next::Unknown; }
		*next = toSeconds(_sent.front().pts, _params.time_base) - _host.startTime();
		return Next::Known;
	}
	return _host.demuxEnded() && _packets.empty() ? Next::Last : Next::Unknown;
}

void
VideoTrack::_prune ()
{
	if (!_writer.hasBlock()) { return; }
	_ready.erase(
		std::remove_if(_ready.begin(), _ready.end(), [this] (const OutFrame &frame) { return !_writer.isReady(frame); }),
		_ready.end());
}

double
VideoTrack::_nextTime ()
{
	_prune();
	if (!_ready.empty()) { return _ready.front().timestamp; }
	if (_converting >= 0) { return _converting; }
	if (_has_pending) { return _pending.timestamp; }
	if (_last_decoded >= 0) { return _last_decoded + _last_duration; }
	return _segment_start;
}

bool
VideoTrack::takeReaderChange (double *time)
{
	if (!_writer.readerChanged()) { return false; }
	_prune();
	double next = -1;
	const bool changed = _writer.takeReaderChange([&] () {
		for (auto it = _ready.rbegin(); it != _ready.rend(); ++it) {
			if (_writer.takeBack(*it)) { next = it->timestamp; }
		}
		if (next < 0) { next = _nextTime(); }
	});
	double sampled = 0;
	bool every = false;
	if (_writer.readerPosition(_host.currentSegment(), &sampled, &every)) {
		sampled = std::max(_host.segmentStart(), sampled);
		next = every ? sampled : std::min(next, sampled);
	}
	if (changed) { _ready.clear(); }
	else { _prune(); }
	if (!changed || !enabled()) { return false; }
	*time = next;
	return true;
}

StepResult
VideoTrack::step (std::unique_lock<std::mutex> &)
{
	if (_output_blocked && _writer.hasFree()) {
		_output_blocked = false;
		_decoder->wake();
	}
	return _sendPackets() ? StepResult::NeedPackets : StepResult::Blocked;
}

// The decoder callbacks check this but not pending requests, so the writer methods they reach must stay safe on a detached writer.
bool
VideoTrack::_current (uint64_t flush_id) const
{
	return flush_id == _flush_id && !_host.closing();
}

void
VideoTrack::_finishOutput (Output output, std::unique_lock<std::mutex> &lock)
{
	if (output == Output::Stale) { return; }
	const bool blocked = output == Output::Blocked;
	_output_blocked = blocked;
	const uint32_t notify = _writer.takeReaderNotify();
	const FeedRef feed = notify ? _writer.feed() : nullptr;
	const bool wake = blocked || complete() || failed();
	lock.unlock();
	if (feed) { feed->wakeReaders(notify); }
	if (wake) { _host.wakeFile(); }
}

void
VideoTrack::configured (int error, uint64_t)
{
	std::unique_lock<std::mutex> lock(_host.trackMutex());
	_configuring = false;
	_configure_error = error;
	_configured_cond.notify_all();
}

bool
VideoTrack::frame (AVFrame *frame, uint64_t flush_id)
{
	std::unique_lock<std::mutex> lock(_host.trackMutex());
	if (!_current(flush_id)) { return true; }
	const Output output = _handleFrame(frame, flush_id, lock);
	_finishOutput(output, lock);
	return output != Output::Blocked;
}

void
VideoTrack::consumed (int64_t bytes, uint64_t flush_id)
{
	std::unique_lock<std::mutex> lock(_host.trackMutex());
	if (!_current(flush_id)) { return; }
	_queued_bytes -= bytes;
	_sendPackets();
	lock.unlock();
	_host.wakeFile();
}

bool
VideoTrack::flushed (uint64_t flush_id)
{
	std::unique_lock<std::mutex> lock(_host.trackMutex());
	if (!_current(flush_id)) { return true; }
	if (!drained()) { _setDrained(); }
	const Output output = _has_pending ? _finishLast(flush_id, lock) : Output::Done;
	_finishOutput(output, lock);
	return output != Output::Blocked;
}

void
VideoTrack::error (int code, uint64_t flush_id)
{
	std::unique_lock<std::mutex> lock(_host.trackMutex());
	if (!_current(flush_id)) { return; }
	_host.reportError(code, averror(code), false, index);
}

void
VideoTrack::released ()
{
	_resetOutput();
}

VideoTrack::Output
VideoTrack::_finishLast (uint64_t flush_id, std::unique_lock<std::mutex> &lock)
{
	const double end = std::max(
		_host.duration(),
		_pending.timestamp + _pending_fallback_duration);
	return _finishPending(end, true, flush_id, lock);
}

VideoTrack::Output
VideoTrack::_handleFrame (AVFrame *frame, uint64_t flush_id, std::unique_lock<std::mutex> &lock)
{
	double timestamp;
	if (frame->best_effort_timestamp != AV_NOPTS_VALUE) {
		timestamp = toSeconds(frame->best_effort_timestamp, _params.time_base) - _host.startTime();
	}
	else if (_last_decoded >= 0) {
		timestamp = _last_decoded + _last_duration;
	}
	else {
		timestamp = _segment_start;
	}

	double fallback_duration = frame->duration > 0 ? toSeconds(frame->duration, _params.time_base) : 0;
	if (fallback_duration <= 0) { fallback_duration = _params.frame_duration; }

	if (_first_in_segment) {
		if (!_has_pending && timestamp > _segment_start + TIME_EPSILON) {
			VideoTargets targets;
			if (!_writer.acquire(&targets)) { return Output::Blocked; }
			for (int i = 0; i < targets.count; i++) {
				const VideoTargets::Target &target = targets.items[i];
				std::unique_lock<std::mutex> pixels(target.block->mutex);
				if (target.block->alive) { VideoOutput::fillBlack(target.block->layout, target.block->slots[target.buffer].data, _params.full_range); }
			}
			OutFrame black;
			black.timestamp = _segment_start;
			black.duration = timestamp - _segment_start;
			black.colorspace = _params.colorspace;
			black.range = _params.range;
			black.transfer = _params.transfer;
			_pushReady(targets, black);
		}
		_first_in_segment = false;
	}

	if (_has_pending) {
		const Output finished = _finishPending(timestamp, false, flush_id, lock);
		if (finished != Output::Done) { return finished; }
	}

	double next_timestamp = 0;
	const Next next = _nextFromPackets(frame->best_effort_timestamp, &next_timestamp);

	av_frame_move_ref(_pending_frame, frame);
	_has_pending = true;
	_pending.timestamp = timestamp;
	_pending_fallback_duration = fallback_duration;
	_last_decoded = timestamp;
	_last_duration = fallback_duration;

	Output output = Output::Done;
	if (next == Next::Known) { output = _finishPending(next_timestamp, false, flush_id, lock); }
	else if (next == Next::Last) { output = _finishLast(flush_id, lock); }
	return output == Output::Blocked ? Output::Done : output;
}

VideoTrack::Output
VideoTrack::_finishPending (double next_timestamp, bool last, uint64_t flush_id, std::unique_lock<std::mutex> &lock)
{
	const double timestamp = _pending.timestamp;
	const bool before_target = next_timestamp <= _segment_start + TIME_EPSILON;
	if (before_target && !last) {
		_has_pending = false;
		av_frame_unref(_pending_frame);
		return Output::Done;
	}

	double duration = next_timestamp - timestamp;
	if (duration <= 0) { duration = _pending_fallback_duration; }

	const int64_t segment = _host.currentSegment();
	// Frames that end before the reader's position are dropped without converting them.
	if (!last && _writer.behindReader(segment, timestamp + duration)) {
		_has_pending = false;
		av_frame_unref(_pending_frame);
		_writer.noteEnd(segment, timestamp + duration);
		return Output::Done;
	}

	VideoTargets targets;
	if (!_writer.acquire(&targets)) { return Output::Blocked; }
	_has_pending = false;

	OutFrame out;
	out.timestamp = timestamp;
	out.duration = duration;

	// Moved out with _converting set before unlocking, so complete() and _nextTime() stay right for the file thread meanwhile.
	AVFrame *frame = av_frame_alloc();
	av_frame_move_ref(frame, _pending_frame);
	_converting = timestamp;
	lock.unlock();
	int error = 0;
	bool reuse = false;
	for (int i = 0; i < targets.count; i++) {
		const VideoTargets::Target &target = targets.items[i];
		std::unique_lock<std::mutex> pixels(target.block->mutex);
		if (!target.block->alive) { continue; }
		const int result = _output.convert(frame, target.block->layout, target.block->slots[target.buffer].data, _params.full_range, reuse, &out);
		reuse = result >= 0;
		if (result < 0) { error = result; }
	}
	lock.lock();
	_converting = -1;
	av_frame_free(&frame);

	const bool stale = !_current(flush_id);
	const bool superseded = _host.currentSegment() != segment && timestamp + duration <= _segment_start + TIME_EPSILON;
	if (stale || superseded) {
		_writer.abandon(targets);
		return stale ? Output::Stale : Output::Done;
	}
	if (error < 0) { _host.reportError(error, averror(error), false, index); }
	_pushReady(targets, out);
	return Output::Done;
}

void
VideoTrack::_pushReady (const VideoTargets &targets, const OutFrame &frame)
{
	OutFrame out = frame;
	out.segment = _host.currentSegment();
	if (_writer.publish(targets, out)) { _ready.push_back(out); }
}

bool
VideoTrack::canSeekForward (double time, int64_t segment)
{
	if (drained() || _last_decoded < 0) { return false; }

	const double earliest = _nextTime();
	if (!_ready.empty() && _ready.front().segment != segment) { return false; }
	if (time < earliest - TIME_EPSILON) { return false; }

	const double start_time = _host.startTime();
	const AVRational time_base = stream->time_base;
	const int64_t target = static_cast<int64_t>(std::llround((time + start_time) / av_q2d(time_base)));
	const int entry_index = av_index_search_timestamp(stream, target, AVSEEK_FLAG_BACKWARD);
	const AVIndexEntry *entry = entry_index >= 0 ? avformat_index_get_entry(stream, entry_index) : nullptr;
	if (entry) {
		const double keyframe = toSeconds(entry->timestamp, time_base) - start_time;
		if (keyframe > _last_decoded + TIME_EPSILON) { return false; }
	}
	else if (time - _last_decoded > 1.0) {
		return false;
	}
	return true;
}

void
VideoTrack::seekForward (double time, int64_t segment)
{
	std::deque<OutFrame> kept;
	for (OutFrame &frame : _ready) {
		if (frame.timestamp + frame.duration <= time + TIME_EPSILON) {
			_writer.takeBack(frame);
			continue;
		}
		if (!_writer.relabel(frame, segment)) { continue; }
		frame.segment = segment;
		kept.push_back(frame);
	}
	_ready = std::move(kept);
	_segment_start = time;
	_first_in_segment = false;
}

void
VideoTrack::cutAfter (int64_t segment)
{
	_cut();
	std::deque<OutFrame> kept;
	for (const OutFrame &frame : _ready) {
		if (frame.segment > segment) { _writer.takeBack(frame); }
		else { kept.push_back(frame); }
	}
	_ready = std::move(kept);
	_writer.cutAfter(segment);
}
