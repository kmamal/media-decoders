#include "audio-feed.h"
#include <limits>
#include <algorithm>


AudioFeedStateRef
createAudioFeedState ()
{
	AudioFeedStateRef feed = std::make_shared<AudioFeedState>();
	feed->kind = AudioFeedState::KIND;
	feed->end_index.store(-1);
	FeedHub::add(feed);
	return feed;
}

bool
findAudioFeedEntry (AudioFeedState *header, double position, AudioFeedEntry *entry, int64_t *next_index)
{
	const int64_t count = header->log_count.load(std::memory_order_relaxed);
	if (count <= 0) { return false; }
	const int64_t oldest = std::max<int64_t>(0, count - AUDIO_FEED_LOG_SIZE);
	int64_t found = oldest;
	for (int64_t k = count - 1; k >= oldest; k--) {
		if (static_cast<double>(header->log[k % AUDIO_FEED_LOG_SIZE].index.load(std::memory_order_relaxed)) <= position) {
			found = k;
			break;
		}
	}
	const AudioFeedLogEntry &source = header->log[found % AUDIO_FEED_LOG_SIZE];
	entry->index = source.index.load(std::memory_order_relaxed);
	entry->time = source.time.load(std::memory_order_relaxed);
	entry->generation = source.generation.load(std::memory_order_relaxed);
	entry->segment = source.segment.load(std::memory_order_relaxed);
	entry->rate = source.rate.load(std::memory_order_relaxed);
	entry->channels = source.channels.load(std::memory_order_relaxed);
	entry->epoch = source.epoch.load(std::memory_order_relaxed);
	entry->file = source.file.load(std::memory_order_relaxed);
	entry->slot = found;
	*next_index = found + 1 < count
		? header->log[(found + 1) % AUDIO_FEED_LOG_SIZE].index.load(std::memory_order_relaxed)
		: std::numeric_limits<int64_t>::max();
	return true;
}

