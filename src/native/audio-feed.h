#ifndef _MEDIA_DECODERS_AUDIO_FEED_H_
#define _MEDIA_DECODERS_AUDIO_FEED_H_

#include "feed.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

static constexpr uint32_t AUDIO_FEED_MAX_CHANNELS = 512;
static constexpr int64_t AUDIO_FEED_MIN_FRAMES = 256;
static constexpr int64_t AUDIO_FEED_MAX_SAMPLES = int64_t(1) << 28;
static constexpr int AUDIO_FEED_LOG_SIZE = 64;
static constexpr int AUDIO_FEED_LOG_SPARE = 8;

struct AudioFeedLogEntry {
	std::atomic<int64_t> index;
	std::atomic<double> time;
	std::atomic<int64_t> generation;
	std::atomic<int64_t> segment;
	std::atomic<int32_t> rate;
	std::atomic<int32_t> channels;
	std::atomic<uint64_t> epoch;
	std::atomic<uint64_t> file;
};

// One per reader slot: the ring indices and the log are written under the control's writer_seq, and consumed under the slot's own sequence counter.
struct AudioFeedRing {
	std::atomic<int64_t> write_index;
	std::atomic<int64_t> start_index;
	std::atomic<int64_t> end_index;
	std::atomic<int64_t> log_count;
	AudioFeedLogEntry log[AUDIO_FEED_LOG_SIZE];

	std::atomic<double> consumed;
	std::atomic<double> starved;
	std::atomic<int32_t> reading;
};

struct AudioFeedState : FeedState {
	static constexpr FeedKind KIND = FeedKind::Audio;
	static constexpr int MAX_READERS = FEED_MAX_READERS;

	AudioFeedRing rings[FEED_MAX_READERS];
};

static_assert(std::atomic<float>::is_always_lock_free, "atomic floats must be lock free");

using AudioFeedStateRef = std::shared_ptr<AudioFeedState>;

AudioFeedStateRef createAudioFeedState ();

struct AudioFeedBlock : FeedData {
	static constexpr FeedKind KIND = FeedKind::Audio;

	AudioFeedBlock (int channels, bool fixed, int rate, int64_t capacity)
		: FeedData(KIND)
		, channels(channels)
		, fixed(fixed)
		, rate(rate)
		, capacity(capacity)
		, samples(static_cast<size_t>(channels) * static_cast<size_t>(capacity))
	{}

	const int channels;
	const bool fixed;
	const int rate;
	const int64_t capacity;
	std::vector<std::atomic<float>> samples;

	std::atomic<float> *plane (int channel) { return samples.data() + static_cast<size_t>(channel) * static_cast<size_t>(capacity); }
};

using AudioFeedBlockRef = std::shared_ptr<AudioFeedBlock>;

struct AudioFeedEntry {
	int64_t index = 0;
	double time = 0;
	int64_t generation = -1;
	int64_t segment = -1;
	int rate = 0;
	int channels = 0;
	uint64_t epoch = 0;
	uint64_t file = 0;
	int64_t slot = -1;
};

bool findAudioFeedEntry (const AudioFeedRing &ring, double position, AudioFeedEntry *entry, int64_t *next_index);

#endif // _MEDIA_DECODERS_AUDIO_FEED_H_
