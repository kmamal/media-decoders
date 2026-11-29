#ifndef _MEDIA_DECODERS_VIDEO_FEED_READER_CORE_H_
#define _MEDIA_DECODERS_VIDEO_FEED_READER_CORE_H_

#include "feed-reader-core-base.h"
#include "video-feed.h"
#include <optional>
#include <vector>

struct VideoFeedSnapshot {
	bool attached = false;
	uint64_t file = 0;
	int64_t segment = -1;
	bool ended = false;
	int64_t end_segment = -1;
	double end_time = 0;
};

struct VideoFeedAt {
	int frame = -1;
	bool ended = false;
	bool settled = false;
};

class VideoFeedReaderCore : public FeedReaderCoreBase<VideoFeedState> {
public:
	~VideoFeedReaderCore () { close(); }

	void start (const FrameLayout &layout, const std::vector<uint8_t *> &data, ReadMode mode, std::function<void ()> wake);
	void close ();

	const OutFrame &frame (int slot) const { return _block->slots[slot].frame; }
	VideoFeedSnapshot state () const;
	bool ended () const;
	bool attached () const { return _open && state().attached; }

	int tryRead ();
	VideoFeedAt at (std::optional<uint64_t> file, std::optional<int64_t> segment, double time);
	void release (int slot);
	bool ready () const;

private:
	VideoFeedBlockRef _block;
	std::vector<bool> _leased;
	int _current = -1;
};

#endif // _MEDIA_DECODERS_VIDEO_FEED_READER_CORE_H_
