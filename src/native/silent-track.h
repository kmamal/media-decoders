#ifndef _MEDIA_DECODERS_SILENT_TRACK_H_
#define _MEDIA_DECODERS_SILENT_TRACK_H_

#include "file-lock.h"
#include "track.h"
#include "audio-feed-writer.h"

// Every method is called with the file's mutex held.
class SilentTrack {
public:
	explicit SilentTrack (const TrackHost &host) : _host(host), _timeline(host.file.timeline()) {}

	AudioFeedWriter *writer () { return &_writer; }
	FeedLink *link () { return &_writer; }
	FeedLink *attachedLink () { return attachedOnly(_writer); }
	bool enable (double, int, FileLock &);
	void disable () { _enabled = false; }
	bool enabled () const { return _enabled; }
	bool complete ();
	bool hasRoom ();
	StepResult step (FileLock &lock);
	TrackState state () const;
	bool failed () const { return state() == TrackState::Failed; }
	bool ended () const { return state() == TrackState::Ended || state() == TrackState::Failed; }
	const TrackFailure &failure () const { return _host.file.failure(); }

	double position () { return _writer.position(_timeline.segment_start); }
	bool takeReaderChange (double *time);

	bool canKeepPlaying () { return _writer.consumedSegment() == _timeline.segment; }
	double keepPlaying () { return -1; }
	double preroll () const { return 0; }
	void resumeLoop () { _writer.resumeLoop(); }
	LoopCut cutAtLoop (int64_t *segment) { return _writer.cutAtLoop(segment); }
	double stallDelay () const { return _writer.stallDelay(); }

private:
	const TrackHost _host;
	const Timeline &_timeline;
	bool _enabled = false;
	AudioFeedWriter _writer;
};

#endif // _MEDIA_DECODERS_SILENT_TRACK_H_
