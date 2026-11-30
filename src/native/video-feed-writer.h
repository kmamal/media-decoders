#ifndef _MEDIA_DECODERS_VIDEO_FEED_WRITER_H_
#define _MEDIA_DECODERS_VIDEO_FEED_WRITER_H_

#include "video-feed.h"
#include "feed-link.h"

class VideoFeedWriter : public FeedLink {
public:
	void attach (VideoFeedStateRef feed, uint64_t file, int64_t segment, int display_width, int display_height);
	FeedRef feed () const override { return _feed; }
	bool detach (bool owned) override;
	void reset (double time, int64_t segment, bool drop, double duration) override;
	void reopen () override;
	void finish () override;
	bool finishFailed (int code, const std::string &message) override;

	const VideoFeedBlockRef &block () const { return _block; }

	bool takeReaderChange ();
	bool hasFree ();
	int acquire ();
	void publish (int slot, OutFrame &frame);
	bool isReady (const OutFrame &frame) const;
	void takeBack (const OutFrame &frame);
	bool relabel (const OutFrame &frame, int64_t segment);
	bool behindReader (int64_t segment, double end);
	bool readerPosition (int64_t segment, double *time);
	void noteEnd (int64_t segment, double end);
	void cutAfter (int64_t segment);

private:
	bool _active ();

	VideoFeedStateRef _feed;
	VideoFeedBlockRef _block;
	int _display_width = 0;
	int _display_height = 0;
	int64_t _number = 0;
	int64_t _end_segment = -1;
	double _end_time = 0;
	int64_t _previous_end_segment = -1;
	double _previous_end_time = 0;
};

#endif // _MEDIA_DECODERS_VIDEO_FEED_WRITER_H_
