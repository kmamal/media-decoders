#ifndef _MEDIA_DECODERS_AUDIO_PRIMARY_H_
#define _MEDIA_DECODERS_AUDIO_PRIMARY_H_

#include "ring-writer.h"
#include <chrono>
#include <optional>

class AudioPrimary {
public:
	static constexpr int SLOTS = AudioFeedState::MAX_READERS;

	explicit AudioPrimary (RingWriter (&rings)[SLOTS]) : _rings(rings) {}

	void reset ();
	void elect (FeedControl *control);
	RingWriter *ring ();
	int slot () const { return _slot; }
	void trackProgress (FeedControl *control);
	double stallDelay () const;

private:
	RingWriter (&_rings)[SLOTS];
	int _slot = -1;
	uint64_t _epoch = 0;
	bool _hungry = false;
	std::optional<std::chrono::steady_clock::time_point> _progress_time;
};

#endif // _MEDIA_DECODERS_AUDIO_PRIMARY_H_
