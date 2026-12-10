#ifndef _MEDIA_DECODERS_VIDEO_FEED_H_
#define _MEDIA_DECODERS_VIDEO_FEED_H_

#include "feed.h"
#include "video-output.h"
#include <mutex>
#include <memory>
#include <vector>

static constexpr int VIDEO_FEED_MAX_FRAMES = 1024;

enum class ReadMode : int32_t {
	None = 0,
	Read = 1,
	At = 2,
};

struct VideoReaderPosition {
	std::atomic<int32_t> mode;
	std::atomic<int32_t> has_position;
	std::atomic<uint64_t> file;
	std::atomic<int64_t> segment;
	std::atomic<double> time;
};

struct VideoFeedState : FeedState {
	static constexpr FeedKind KIND = FeedKind::Video;
	static constexpr int MAX_READERS = FEED_MAX_READERS;

	std::atomic<uint64_t> file;
	std::atomic<int64_t> segment;
	std::atomic<int32_t> ended;
	std::atomic<int64_t> end_segment;
	std::atomic<double> end_time;

	VideoReaderPosition positions[FEED_MAX_READERS];
};

using VideoFeedStateRef = std::shared_ptr<VideoFeedState>;

VideoFeedStateRef createVideoFeedState ();

// Either side moves a slot out of FREE or READY only by compare-and-swap, so when both race for it exactly one wins.
// Only the writer holds a slot in WRITING, and it writes the pixels and VideoSlot::frame only then.
enum : int32_t {
	SLOT_FREE = 0,
	SLOT_WRITING = 1,
	SLOT_READY = 2,
	SLOT_LEASED = 3,
};

struct VideoSlot {
	std::atomic<int32_t> state { SLOT_FREE };
	std::atomic<int64_t> number { 0 };
	std::atomic<int64_t> segment { 0 };
	std::atomic<double> timestamp { 0 };
	std::atomic<double> duration { 0 };
	uint8_t *data = nullptr;
	OutFrame frame;

	void store (const OutFrame &value);
};

struct VideoFeedBlock : FeedData {
	static constexpr FeedKind KIND = FeedKind::Video;

	VideoFeedBlock (const FrameLayout &layout, const std::vector<uint8_t *> &data);

	const FrameLayout layout;
	const int count;
	std::unique_ptr<VideoSlot[]> slots;
	// The pixel memory belongs to JS, so pixels are written under mutex and only while alive; VideoFeedReaderCore::close clears alive before the buffers are dropped.
	std::mutex mutex;
	bool alive = true;

	int leaseNext ();
	bool hasReady ();
	bool release (int slot);
};

using VideoFeedBlockRef = std::shared_ptr<VideoFeedBlock>;

#endif // _MEDIA_DECODERS_VIDEO_FEED_H_
