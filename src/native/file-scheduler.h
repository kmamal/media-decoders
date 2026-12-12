#ifndef _MEDIA_DECODERS_FILE_SCHEDULER_H_
#define _MEDIA_DECODERS_FILE_SCHEDULER_H_

#include "file-lock.h"
#include "track-set.h"
#include "timeline.h"
#include <mutex>

struct StepProgress {
	bool progress = false;
	bool need_packets = false;
	bool audio_starved = false;
	int active = 0;
	bool all_drained = true;
};

class FileScheduler {
public:
	FileScheduler (TrackSet &tracks, const Timeline &timeline, const StopCheck &stop, double max_queued_bytes)
		: _tracks(tracks), _timeline(timeline), _stop(stop), _max_queued_bytes(max_queued_bytes) {}

	StepProgress step (FileLock &lock);
	int fullTrack ();
	bool armWriters ();

private:
	void _pass (bool video, StepProgress &step, FileLock &lock);
	// Entered only when the file is not closing and no request is pending.
	template <typename T> void _stepTrack (T &track, bool video, StepProgress &step, FileLock &lock);

	TrackSet &_tracks;
	const Timeline &_timeline;
	const StopCheck &_stop;
	const double _max_queued_bytes;
};

#endif // _MEDIA_DECODERS_FILE_SCHEDULER_H_
