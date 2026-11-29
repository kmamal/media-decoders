#ifndef _MEDIA_DECODERS_SILENT_TRACK_H_
#define _MEDIA_DECODERS_SILENT_TRACK_H_

#include "track.h"
#include "audio-feed-writer.h"

class SilentTrack : public Track, public AudioPlayback {
public:
	explicit SilentTrack (TrackHost &host) : Track(host) {}

	AudioFeedWriter *writer () { return &_writer; }
	FeedLink *link () override { return &_writer; }
	bool enable (double, int, std::unique_lock<std::mutex> &) override;
	void disable () override { _enabled = false; }
	bool complete () override { return _writer.silenceRemaining() == 0; }
	bool hasRoom () override;
	StepResult step (std::unique_lock<std::mutex> &lock) override;
	bool failed () const override { return _host.fileFailed(); }
	bool ended () const override { return _writer.finished() || failed(); }

	double position () override { return _writer.position(_host.segmentStart()); }
	bool takeReaderChange (double *time) override { return _writer.takeReaderChange(_host.segmentStart(), time); }

	Track &track () override { return *this; }
	bool canKeepPlaying () override { return _writer.consumedSegment() == _host.currentSegment(); }
	void resumeLoop () override { _writer.resumeLoop(); }
	LoopCut cutAtLoop (int64_t *segment) override { return _writer.cutAtLoop(segment); }

private:
	AudioFeedWriter _writer;
};

#endif // _MEDIA_DECODERS_SILENT_TRACK_H_
