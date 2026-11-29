#ifndef _MEDIA_DECODERS_AUDIO_FEED_WRITER_H_
#define _MEDIA_DECODERS_AUDIO_FEED_WRITER_H_

#include "audio-feed.h"
#include "feed-link.h"
#include <string>

class AudioFeedWriter : public FeedLink {
public:
	void attach (AudioFeedStateRef feed, uint64_t file, bool silent, double time, int64_t segment, double duration);
	FeedRef feed () const override { return _feed; }
	bool detach (bool owned) override;
	void reset (double time, int64_t segment, bool drop, double duration) override;
	LoopCut cutAtLoop (int64_t *segment);
	void resumeLoop ();
	void reopen () override;
	void finish () override;
	bool finishFailed (int code, const std::string &message) override;
	bool takeReaderChange (double fallback, double *time);
	double position (double fallback);

	int rate () const { return _ring_rate; }
	int64_t capacity () const { return _block ? _block->capacity : 0; }
	int outputChannels (int source) const;
	int channels () const { return _channels; }

	bool active ();
	int64_t freeFrames ();
	double consumedTime (double fallback);
	int64_t consumedSegment ();
	void setChannels (int count, int64_t segment);
	int64_t write (const float *const *source, int64_t count);
	void silenceUntil (double time) { _silence_until = time; }
	int64_t silenceRemaining ();
	int64_t writeSilence ();

private:
	double _writtenTime ();
	double _consumed ();
	int _silentChannels () const { return _block && _block->fixed ? _block->channels : 1; }
	void _publishEnd (int64_t index);
	void _storeEntry (int64_t write);
	void _entryStored (int64_t write);
	bool _logFull ();

	AudioFeedStateRef _feed;
	AudioFeedBlockRef _block;
	bool _silent = false;
	bool _loop_ended = false;
	int64_t _loop_boundary = -1;
	int _ring_rate = 0;
	int _channels = 0;

	bool _has_entry = false;
	bool _entry_pending = false;
	double _entry_pending_time = 0;
	int64_t _entry_segment = 0;
	int64_t _entry_index = 0;
	double _entry_time = 0;
	double _silence_until = -1;
};

#endif // _MEDIA_DECODERS_AUDIO_FEED_WRITER_H_
