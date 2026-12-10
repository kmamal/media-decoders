#include "silent-track.h"
#include <algorithm>


bool
SilentTrack::enable (double, int, std::unique_lock<std::mutex> &)
{
	_enabled = true;
	return true;
}

bool
SilentTrack::complete ()
{
	if (_writer.silencePending()) { return false; }
	for (int s = 0; s < AudioFeedWriter::SLOTS; s++) {
		if (_writer.live(s) && _writer.silenceRemaining(s) > 0) { return false; }
	}
	return true;
}

bool
SilentTrack::hasRoom ()
{
	if (!_writer.active()) { return false; }
	_writer.trackProgress();
	for (int s = 0; s < AudioFeedWriter::SLOTS; s++) {
		if (!_writer.live(s)) { continue; }
		const int64_t remaining = _writer.silenceRemaining(s);
		if (_writer.freeFrames(s) >= std::min<int64_t>(remaining, _writer.capacity(s) / 4)) { return true; }
	}
	return false;
}

StepResult
SilentTrack::step (std::unique_lock<std::mutex> &)
{
	int64_t written = 0;
	for (int s = 0; s < AudioFeedWriter::SLOTS; s++) {
		if (_writer.live(s)) { written += _writer.writeSilence(s); }
	}
	return written > 0 ? StepResult::Progress : StepResult::Blocked;
}

bool
SilentTrack::takeReaderChange (double *time)
{
	const bool seek = _writer.takeReaderChange(_host.segmentStart(), time);
	_writer.takeAdded();
	return seek;
}
