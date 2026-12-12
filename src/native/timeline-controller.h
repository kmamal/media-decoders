#ifndef _MEDIA_DECODERS_TIMELINE_CONTROLLER_H_
#define _MEDIA_DECODERS_TIMELINE_CONTROLLER_H_

#include "file-lock.h"
#include "request-queue.h"
#include "track-set.h"
#include "timeline.h"
#include "file-demuxer.h"
#include <mutex>
#include <vector>

class TimelineController {
public:
	TimelineController (TrackSet &tracks, Timeline &timeline, FileDemuxer &demuxer) : _tracks(tracks), _timeline(timeline), _demuxer(demuxer) {}

	double currentTime ();
	void startTracks (const std::vector<TrackRef> &started, double time, FileLock &lock);
	void applySeek (const SeekRequest &request, FileLock &lock);
	void setLoop (bool loop);
	bool checkReader (FileLock &lock);
	void finishOrWrap (FileLock &lock);

private:
	bool _canSeekForward (double time);
	void _reposition (double time, const std::vector<AudioRef> &kept, bool keep_ready, FileLock &lock);
	double _preroll () const;
	void _resetFeeds (double time, bool drop);
	void _wrap (FileLock &lock);
	void _applyLoopChange ();

	TrackSet &_tracks;
	Timeline &_timeline;
	FileDemuxer &_demuxer;
};

#endif // _MEDIA_DECODERS_TIMELINE_CONTROLLER_H_
