#ifndef _MEDIA_DECODERS_VIDEO_FEED_WRITER_H_
#define _MEDIA_DECODERS_VIDEO_FEED_WRITER_H_

#include "video-feed.h"
#include "feed-link.h"
#include <functional>

struct VideoTargets {
	struct Target {
		int reader;
		int buffer;
		VideoFeedBlockRef block;
	};

	int count = 0;
	Target items[FEED_MAX_READERS];
};

class VideoFeedWriter : public FeedLink {
public:
	void attach (VideoFeedStateRef feed, uint64_t file, int64_t segment, int display_width, int display_height);
	FeedRef feed () const override { return _feed; }
	uint32_t detach (bool owned) override;
	void reset (double time, int64_t segment, bool drop, double duration) override;
	void reopen () override;
	void finish () override;
	bool finishFailed (int code, const std::string &message) override;

	bool hasBlock () const;
	bool readerChanged ();
	bool takeReaderChange (const std::function<void ()> &reclaim = {});
	bool hasFree ();
	bool acquire (VideoTargets *targets);
	void abandon (const VideoTargets &targets);
	bool publish (const VideoTargets &targets, OutFrame &frame);
	bool isReady (const OutFrame &frame) const;
	bool takeBack (const OutFrame &frame);
	bool relabel (OutFrame &frame, int64_t segment);
	bool behindReader (int64_t segment, double end);
	bool readerPosition (int64_t segment, double *time, bool *every);
	void noteEnd (int64_t segment, double end);
	void cutAfter (int64_t segment);

private:
	struct Slot {
		VideoFeedBlockRef block;
		uint64_t epoch = 0;
	};

	bool _live (int reader) const;
	bool _readyIn (int reader, const OutFrame &frame) const;
	void _freeReady (const VideoFeedBlockRef &block);

	VideoFeedStateRef _feed;
	Slot _slots[FEED_MAX_READERS];
	bool _had_block = false;
	int _display_width = 0;
	int _display_height = 0;
	int64_t _number = 0;
	int64_t _end_segment = -1;
	double _end_time = 0;
	int64_t _previous_end_segment = -1;
	double _previous_end_time = 0;
};

#endif // _MEDIA_DECODERS_VIDEO_FEED_WRITER_H_
