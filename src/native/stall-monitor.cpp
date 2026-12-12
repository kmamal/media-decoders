#include "stall-monitor.h"


static constexpr std::chrono::seconds STALL_REPORT_DELAY { 1 };

void
StallMonitor::demuxed ()
{
	_since.reset();
	_reported = false;
}

bool
StallMonitor::due (int full, Deadline *deadline)
{
	if (full < 0) {
		_since.reset();
		return false;
	}
	if (_reported) { return false; }
	const Clock::time_point now = Clock::now();
	if (!_since) { _since = now; }
	if (now - *_since >= STALL_REPORT_DELAY) {
		_reported = true;
		return true;
	}
	*deadline = *_since + STALL_REPORT_DELAY;
	return false;
}

void
StallMonitor::readerDeadline (const std::vector<AudioRef> &audio, Deadline *deadline)
{
	for (const AudioRef &playback : audio) {
		const double delay = visitTrack(playback, [] (auto &track) { return track.enabled() ? track.stallDelay() : -1; });
		if (delay < 0) { continue; }
		const Clock::time_point wake = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(delay + 0.001));
		if (!*deadline || wake < **deadline) { *deadline = wake; }
	}
}
