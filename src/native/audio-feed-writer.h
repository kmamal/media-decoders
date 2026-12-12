#ifndef _MEDIA_DECODERS_AUDIO_FEED_WRITER_H_
#define _MEDIA_DECODERS_AUDIO_FEED_WRITER_H_

#include "audio-feed.h"
#include "feed-link.h"
#include "ring-writer.h"
#include "audio-primary.h"

class AudioFeedWriter : public FeedLink, private RingWriter::Owner {
public:
	static constexpr int SLOTS = AudioFeedState::MAX_READERS;

	void attach (AudioFeedStateRef feed, uint64_t file, bool silent, double time, int64_t segment, double duration);
	FeedRef feed () const override { return _feed; }
	uint32_t detach (bool owned) override;
	void reset (double time, int64_t segment, bool drop, double duration) override;
	LoopCut cutAtLoop (int64_t *segment);
	void resumeLoop ();
	void reopen () override;
	void finish () override;
	bool finishFailed (const TrackFailure &failure) override;
	bool takeReaderChange (double fallback, double *time);
	uint32_t takeAdded ();
	double position (double fallback);

	bool active ();
	double consumedTime (double fallback);
	int64_t consumedSegment ();
	void silenceUntil (double time);
	bool silencePending () const;
	void trackProgress () { _primary.trackProgress(_control); }
	double stallDelay () const { return _primary.stallDelay(); }

	RingWriter &ring (int slot) { return _rings[slot]; }

private:
	int64_t entryGeneration () const override { return _generation; }
	uint64_t entryFile () const override { return _file; }
	void ringWritten (int slot) override { _wakeReader(slot); }
	void ringEntered () override { _primary.elect(_control); }

	bool _anyLive () const;

	AudioFeedStateRef _feed;
	RingWriter _rings[SLOTS];
	bool _silent = false;
	bool _loop_ended = false;
	AudioPrimary _primary { _rings };
	uint32_t _added = 0;

	double _base_time = 0;
	int64_t _base_segment = 0;
	double _base_silence_until = -1;
};

#endif // _MEDIA_DECODERS_AUDIO_FEED_WRITER_H_
