#include "video-track.h"
#include "time-epsilon.h"
#include <algorithm>


Handled
VideoTrack::handleOutput (const Decoder::Output &output, FileLock &lock)
{
	if (_host.stop.requestsPending()) { return Handled::Interrupted; }
	switch (output.type) {
		case Decoder::OutputType::Frame: return _handleFrame(output.frame.get(), lock);
		case Decoder::OutputType::Error:
			_host.events.reportError(output.code, averror(output.code), false, index);
			return Handled::Done;
		case Decoder::OutputType::Flushed:
			if (!drained()) { _setDrained(); }
			return _has_pending ? _finishLast(lock) : Handled::Done;
	}
	return Handled::Done;
}

Handled
VideoTrack::_finishLast (FileLock &lock)
{
	const double end = std::max(
		_timeline.duration,
		_pending.timestamp + _pending_fallback_duration);
	return _finishPending(end, true, lock);
}

Handled
VideoTrack::_handleFrame (AVFrame *frame, FileLock &lock)
{
	double timestamp;
	if (frame->best_effort_timestamp != AV_NOPTS_VALUE) {
		timestamp = toSeconds(frame->best_effort_timestamp, _params.time_base) - _timeline.start_time;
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
			if (!_writer.acquire(&targets)) { return Handled::Blocked; }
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
		const Handled finished = _finishPending(timestamp, false, lock);
		if (finished != Handled::Done) { return finished; }
	}

	double next_timestamp = 0;
	const Next next = _nextFromPackets(frame->best_effort_timestamp, &next_timestamp);

	av_frame_move_ref(_pending_frame.get(), frame);
	_has_pending = true;
	_pending.timestamp = timestamp;
	_pending_fallback_duration = fallback_duration;
	_last_decoded = timestamp;
	_last_duration = fallback_duration;

	Handled output = Handled::Done;
	if (next == Next::Known) { output = _finishPending(next_timestamp, false, lock); }
	else if (next == Next::Last) { output = _finishLast(lock); }
	return output == Handled::Blocked ? Handled::Done : output;
}

Handled
VideoTrack::_finishPending (double next_timestamp, bool last, FileLock &lock)
{
	const double timestamp = _pending.timestamp;
	const bool before_target = next_timestamp <= _segment_start + TIME_EPSILON;
	if (before_target && !last) {
		_has_pending = false;
		av_frame_unref(_pending_frame.get());
		return Handled::Done;
	}

	double duration = next_timestamp - timestamp;
	if (duration <= 0) { duration = _pending_fallback_duration; }

	const int64_t segment = _timeline.segment;
	// Frames that end before the reader's position are dropped without converting them.
	if (!last && _writer.behindReader(segment, timestamp + duration)) {
		_has_pending = false;
		av_frame_unref(_pending_frame.get());
		_writer.noteEnd(segment, timestamp + duration);
		return Handled::Done;
	}

	VideoTargets targets;
	if (!_writer.acquire(&targets)) { return Handled::Blocked; }
	_has_pending = false;

	OutFrame out;
	out.timestamp = timestamp;
	out.duration = duration;

	// Moved out with _converting set before unlocking, so _nextTime() stays right for JS meanwhile.
	FramePtr frame = allocFrame();
	av_frame_move_ref(frame.get(), _pending_frame.get());
	_converting = timestamp;
	const int error = lock.unlocked([&] () {
		int failed = 0;
		bool reuse = false;
		for (int i = 0; i < targets.count; i++) {
			const VideoTargets::Target &target = targets.items[i];
			std::unique_lock<std::mutex> pixels(target.block->mutex);
			if (!target.block->alive) { continue; }
			const int result = _output.convert(frame.get(), target.block->layout, target.block->slots[target.buffer].data, _params.full_range, reuse, &out);
			reuse = result >= 0;
			if (result < 0) { failed = result; }
		}
		return failed;
	});
	_converting = -1;
	frame.reset();

	if (_host.stop.closing()) {
		_writer.abandon(targets);
		return Handled::Done;
	}
	if (error < 0) { _host.events.reportError(error, averror(error), false, index); }
	_pushReady(targets, out);
	return Handled::Done;
}

void
VideoTrack::_pushReady (const VideoTargets &targets, const OutFrame &frame)
{
	OutFrame out = frame;
	out.segment = _timeline.segment;
	if (_writer.publish(targets, out)) { _ready.push_back(out); }
}
