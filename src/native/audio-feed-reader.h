#ifndef _MEDIA_DECODERS_AUDIO_FEED_READER_H_
#define _MEDIA_DECODERS_AUDIO_FEED_READER_H_

#include "feed-reader-base.h"
#include "audio-feed-reader-core.h"

class AudioFeedReader : public FeedReaderBase<AudioFeedReader, AudioFeedReaderCore> {
	friend class FeedReaderBase<AudioFeedReader, AudioFeedReaderCore>;

public:
	static Napi::Function init (Napi::Env env);

	AudioFeedReader (const Napi::CallbackInfo &info);
	~AudioFeedReader ();

private:
	Napi::Value read (const Napi::CallbackInfo &info);
	Napi::Value readBlock (const Napi::CallbackInfo &info);
	Napi::Value ready (const Napi::CallbackInfo &info);
	Napi::Value getChannels (const Napi::CallbackInfo &info);
	Napi::Value getEnded (const Napi::CallbackInfo &info);
	Napi::Value getPrimary (const Napi::CallbackInfo &info);

	void _release () {}
};

Napi::Value initAudioFeed (const Napi::CallbackInfo &info);
Napi::Value audioPosition (const Napi::CallbackInfo &info);

#endif // _MEDIA_DECODERS_AUDIO_FEED_READER_H_
