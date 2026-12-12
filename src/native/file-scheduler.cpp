#include "file-scheduler.h"


// Keeps the audio decoded ahead before turning to the video, so a video track that decodes slower than real time doesn't hold up the sound: its packets wait for it, up to maxQueuedBytes.
StepProgress
FileScheduler::step (FileLock &lock)
{
	StepProgress step;
	_pass(false, step, lock);
	if (!step.audio_starved || _timeline.demux_eof || fullTrack() >= 0) { _pass(true, step, lock); }
	return step;
}

template <typename T>
void
FileScheduler::_stepTrack (T &track, bool video, StepProgress &step, FileLock &lock)
{
	FeedLink *writer = track.attachedLink();
	if (writer && !writer->finished() && track.failed()) {
		if (writer->finishFailed(track.failure())) { step.progress = true; }
		return;
	}
	if (!track.enabled() || track.ended()) { return; }
	step.active += 1;
	if (track.complete()) { return; }
	step.all_drained = false;
	while (track.hasRoom()) {
		const StepResult result = track.step(lock);
		if (result == StepResult::NeedPackets) {
			step.need_packets = true;
			if (!video) { step.audio_starved = true; }
		}
		if (result != StepResult::Progress) { break; }
		step.progress = true;
		if (video) { break; }
	}
}

void
FileScheduler::_pass (bool video, StepProgress &step, FileLock &lock)
{
	if (video) {
		for (VideoTrack *track : _tracks.video()) {
			if (_stop.shouldStop()) { break; }
			_stepTrack(*track, true, step, lock);
		}
		return;
	}
	for (const AudioRef &audio : _tracks.audio()) {
		if (_stop.shouldStop()) { break; }
		visitTrack(audio, [&] (auto &track) { _stepTrack(track, false, step, lock); });
	}
}

int
FileScheduler::fullTrack ()
{
	for (const StreamRef &stream : _tracks.streams()) {
		const int index = visitTrack(stream, [this] (auto &track) {
			return track.enabled() && !track.ended() && static_cast<double>(track.queuedBytes()) >= _max_queued_bytes ? track.index : -1;
		});
		if (index >= 0) { return index; }
	}
	return -1;
}

bool
FileScheduler::armWriters ()
{
	bool waiting = false;
	for (TrackSlot &slot : _tracks.slots()) {
		FeedLink *writer = slot.attachedLink();
		if (!writer) { continue; }
		writer->armWaiting();
		waiting = true;
	}
	return waiting;
}
