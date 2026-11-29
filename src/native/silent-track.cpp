#include "silent-track.h"
#include <algorithm>


bool
SilentTrack::enable (double, int, std::unique_lock<std::mutex> &)
{
	_enabled = true;
	return true;
}

bool
SilentTrack::hasRoom ()
{
	const int64_t remaining = _writer.silenceRemaining();
	return _writer.active() && _writer.freeFrames() >= std::min<int64_t>(remaining, _writer.capacity() / 4);
}

StepResult
SilentTrack::step (std::unique_lock<std::mutex> &)
{
	return _writer.writeSilence() > 0 ? StepResult::Progress : StepResult::Blocked;
}
