#ifndef _MEDIA_DECODERS_AUDIO_FEED_READER_CORE_H_
#define _MEDIA_DECODERS_AUDIO_FEED_READER_CORE_H_

#include "feed-reader-core-base.h"
#include "audio-feed.h"
#include "time-stretcher.h"
#include <limits>

struct AudioFeedReadInfo {
	double timestamp = 0;
	int64_t segment = -1;
	int64_t entry = -1;
};

struct AudioFeedPosition {
	bool has = false;
	uint64_t file = 0;
	int64_t generation = -1;
	int64_t segment = -1;
	double time = 0;
	bool ended = false;
};

AudioFeedPosition audioFeedPosition (AudioFeedState *header, double lag);

class AudioFeedReaderCore : public FeedReaderCoreBase<AudioFeedState> {
public:
	~AudioFeedReaderCore () { close(); }

	void start (int rate, int channels, bool fixed, int64_t frames, bool preferred, std::function<void ()> wake);
	void close ();

	int outputChannels () const { return _block ? _block->channels : 0; }
	int channels () const { return _channels; }
	bool ended () const;

	size_t read (float **out, uint32_t plane_count, size_t frames, double rate, double gain, bool preserve_pitch = false);
	size_t readBlock (float **out, uint32_t plane_count, size_t stride, size_t frames, int64_t expected, AudioFeedReadInfo *block);
	bool ready (double frames, double rate, bool preserve_pitch = false);

private:
	AudioFeedRing &_ring () const { return _header->rings[_slot]; }
	double _skipToStart ();
	void _storeHeard (bool stretching);
	size_t _read (float **out, uint32_t plane_count, size_t stride, size_t frames, double rate, double gain_from, double gain_to, int64_t expected, bool span, AudioFeedReadInfo *block);

	AudioFeedBlockRef _block;
	int _rate = 0;
	int _channels = 0;
	double _gain = std::numeric_limits<double>::quiet_NaN();
	TimeStretcher _stretcher;
	bool _stretching = false;
};

#endif // _MEDIA_DECODERS_AUDIO_FEED_READER_CORE_H_
