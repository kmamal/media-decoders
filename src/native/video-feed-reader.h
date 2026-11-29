#ifndef _MEDIA_DECODERS_VIDEO_FEED_READER_H_
#define _MEDIA_DECODERS_VIDEO_FEED_READER_H_

#include "feed-reader-base.h"
#include "video-feed-reader-core.h"
#include <vector>

class VideoFeedReader : public FeedReaderBase<VideoFeedReader, VideoFeedReaderCore> {
	friend class FeedReaderBase<VideoFeedReader, VideoFeedReaderCore>;

public:
	static Napi::Function init (Napi::Env env);

	VideoFeedReader (const Napi::CallbackInfo &info);
	~VideoFeedReader ();

private:
	Napi::Value tryRead (const Napi::CallbackInfo &info);
	Napi::Value at (const Napi::CallbackInfo &info);
	Napi::Value release (const Napi::CallbackInfo &info);
	Napi::Value ready (const Napi::CallbackInfo &info);
	Napi::Value getEnded (const Napi::CallbackInfo &info);
	Napi::Value getAttached (const Napi::CallbackInfo &info);

	void _release () { _buffers.clear(); }
	Napi::Object _frame (Napi::Env env, int slot);

	std::vector<Napi::Reference<Napi::Uint8Array>> _buffers;
};

Napi::Value initVideoFeed (const Napi::CallbackInfo &info);

#endif // _MEDIA_DECODERS_VIDEO_FEED_READER_H_
