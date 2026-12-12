#ifndef _MEDIA_DECODERS_STALL_MONITOR_H_
#define _MEDIA_DECODERS_STALL_MONITOR_H_

#include "track-set.h"
#include <chrono>
#include <optional>
#include <vector>

class StallMonitor {
public:
	using Clock = std::chrono::steady_clock;
	using Deadline = std::optional<Clock::time_point>;

	void demuxed ();
	bool due (int full, Deadline *deadline);
	static void readerDeadline (const std::vector<AudioRef> &audio, Deadline *deadline);

private:
	Deadline _since;
	bool _reported = false;
};

#endif // _MEDIA_DECODERS_STALL_MONITOR_H_
