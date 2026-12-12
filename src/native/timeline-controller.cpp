#include "timeline-controller.h"
#include "time-epsilon.h"
#include <algorithm>


double
TimelineController::currentTime ()
{
	double time = -1;
	for (TrackSlot &slot : _tracks.slots()) {
		const double position = slot.position();
		if (position >= 0 && (time < 0 || position < time)) { time = position; }
	}
	if (time < 0) { time = _timeline.resume_time; }
	return time < 0 ? _timeline.segment_start : time;
}

void
TimelineController::startTracks (const std::vector<TrackRef> &started, double time, FileLock &lock)
{
	Timeline &timeline = _timeline;
	const bool moved = time > timeline.segment_start + TIME_EPSILON;
	const bool demuxes = std::any_of(started.begin(), started.end(), [] (const TrackRef &track) { return !std::holds_alternative<SilentTrack *>(track); });
	if (!moved && !(demuxes && _demuxer.demuxed())) { return; }

	auto playing = [&started] (const TrackRef &ref) {
		return visitTrack(ref, [] (auto &track) { return track.enabled(); }) && std::find(started.begin(), started.end(), ref) == started.end();
	};
	const bool video_playing = std::any_of(_tracks.video().begin(), _tracks.video().end(), [&playing] (VideoTrack *track) { return playing(track); });
	bool keep = !video_playing;
	std::vector<AudioRef> kept;
	for (const AudioRef &audio : _tracks.audio()) {
		if (!keep) { break; }
		if (!playing(asTrack(audio))) { continue; }
		if (!visitTrack(audio, [] (auto &track) { return track.canKeepPlaying(); })) { keep = false; }
		else { kept.push_back(audio); }
	}
	if (!keep || kept.empty()) {
		applySeek({ time, moved || video_playing ? timeline.newSegment() : timeline.segment }, lock);
		return;
	}

	timeline.resume_time = -1;
	for (const TrackRef &track : started) {
		if (FeedLink *writer = visitTrack(track, [] (auto &started_track) { return started_track.attachedLink(); })) { writer->reset(time, timeline.segment, true, timeline.duration); }
	}
	if (!demuxes) { return; }

	_reposition(time, kept, false, lock);
}

void
TimelineController::finishOrWrap (FileLock &lock)
{
	if (_timeline.loop && (_timeline.duration > 0 || _demuxer.demuxed()) && !_demuxer.failed()) {
		_wrap(lock);
		return;
	}
	for (const StreamRef &stream : _tracks.streams()) {
		visitTrack(stream, [] (auto &track) {
			if (track.enabled() && !track.ended()) { track.finish(); }
		});
	}
	for (TrackSlot &slot : _tracks.slots()) {
		slot.visit([] (auto &track) {
			FeedLink *writer = track.attachedLink();
			if (!writer || writer->finished()) { return; }
			if (track.failed()) { writer->finishFailed(track.failure()); }
			else { writer->finish(); }
		});
	}
}

// A seek decodes forward instead of flushing when the target is ahead and before the next keyframe, so stepping one frame at a time stays cheap.
bool
TimelineController::_canSeekForward (double time)
{
	bool any = false;
	for (const StreamRef &stream : _tracks.streams()) {
		bool enabled = false;
		const bool can = visitTrack(stream, [&] (auto &track) {
			enabled = track.enabled();
			return !enabled || track.canSeekForward(time, _timeline.segment);
		});
		if (!enabled) { continue; }
		any = true;
		if (!can) { return false; }
	}
	return any;
}

void
TimelineController::applySeek (const SeekRequest &request, FileLock &lock)
{
	const bool forward = _canSeekForward(request.time);
	_timeline.enter(request.segment, request.time);
	_resetFeeds(request.time, true);

	if (!forward) {
		_reposition(request.time, {}, false, lock);
		return;
	}

	for (const StreamRef &stream : _tracks.streams()) {
		visitTrack(stream, [&] (auto &track) {
			if (track.enabled()) { track.seekForward(request.time, _timeline.segment); }
		});
	}
}

// Every input seek goes through here, and after relocking it only resets the demux state, so its callers must return to _reconcile or to the top of _run's loop.
void
TimelineController::_reposition (double time, const std::vector<AudioRef> &kept, bool keep_ready, FileLock &lock)
{
	for (const StreamRef &stream : _tracks.streams()) {
		if (std::any_of(kept.begin(), kept.end(), [&stream] (const AudioRef &audio) { return asTrack(audio) == asTrack(stream); })) { continue; }
		visitTrack(stream, [&] (auto &track) { track.restart(time, keep_ready); });
	}
	double from = time;
	for (const AudioRef &audio : kept) {
		const double end = visitTrack(audio, [] (auto &track) { return track.keepPlaying(); });
		if (end >= 0) { from = std::min(from, end); }
	}
	_demuxer.seek(std::max(0.0, from - _preroll()), lock);
}

double
TimelineController::_preroll () const
{
	double preroll = 0;
	for (const AudioRef &audio : _tracks.audio()) {
		visitTrack(audio, [&preroll] (auto &track) {
			if (track.enabled()) { preroll = std::max(preroll, track.preroll()); }
		});
	}
	return preroll;
}

void
TimelineController::_resetFeeds (double time, bool drop)
{
	for (TrackSlot &slot : _tracks.slots()) {
		if (FeedLink *writer = slot.attachedLink()) { writer->reset(time, _timeline.segment, drop, _timeline.duration); }
	}
}

// Writes the start of the file right after the end, so looping is gapless.
void
TimelineController::_wrap (FileLock &lock)
{
	_timeline.enter(_timeline.newSegment(), 0);
	_resetFeeds(0, false);
	_reposition(0, {}, true, lock);
}

// The previous reader held the sound or frames that were decoded ahead for it, so a new reader is handled as a seek to the current position.
bool
TimelineController::checkReader (FileLock &lock)
{
	double time = -1;
	bool video_only = true;
	std::vector<TrackRef> changed;
	for (TrackSlot &slot : _tracks.slots()) {
		double next = 0;
		if (!slot.visit([&next] (auto &track) { return track.takeReaderChange(&next); })) { continue; }
		changed.push_back(slot.track);
		if (!slot.isVideo()) { video_only = false; }
		if (time < 0 || next < time) { time = next; }
	}
	if (time < 0) { return false; }
	if (video_only) {
		startTracks(changed, time, lock);
		return true;
	}
	applySeek({ time, _timeline.newSegment() }, lock);
	return true;
}

void
TimelineController::setLoop (bool loop)
{
	_timeline.loop = loop;
	if (loop) {
		for (const StreamRef &stream : _tracks.streams()) {
			visitTrack(stream, [] (auto &track) { track.reopen(); });
		}
	}
	_applyLoopChange();
}

void
TimelineController::_applyLoopChange ()
{
	if (_timeline.loop) {
		for (const AudioRef &audio : _tracks.audio()) {
			visitTrack(audio, [] (auto &track) { track.resumeLoop(); });
		}
		return;
	}
	bool any = false;
	bool all = true;
	int64_t last = 0;
	for (const AudioRef &audio : _tracks.audio()) {
		int64_t segment = 0;
		switch (visitTrack(audio, [&segment] (auto &track) { return track.cutAtLoop(&segment); })) {
			case LoopCut::None: break;
			case LoopCut::Pending: any = true; all = false; break;
			case LoopCut::Cut: any = true; last = std::max(last, segment); break;
		}
	}
	if (any && all) {
		for (VideoTrack *track : _tracks.video()) {
			if (track->enabled()) { track->cutAfter(last); }
		}
	}
}
