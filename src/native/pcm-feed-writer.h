#ifndef _MEDIA_DECODERS_PCM_FEED_WRITER_H_
#define _MEDIA_DECODERS_PCM_FEED_WRITER_H_

#include <napi.h>
#include "audio-feed-writer.h"
#include "resampler.h"
#include <vector>

class PcmFeedWriter : public Napi::ObjectWrap<PcmFeedWriter> {
public:
	static Napi::Function init (Napi::Env env);

	PcmFeedWriter (const Napi::CallbackInfo &info);
	~PcmFeedWriter ();

private:
	struct Slot {
		Resampler resampler;
		int in_channels = 0;
		int out_channels = 0;
		bool primed = false;
		double fill = 0;
		int64_t base = 0;
		int64_t chunk = 0;
		std::vector<std::vector<float>> out;
	};

	Napi::Value write (const Napi::CallbackInfo &info);
	Napi::Value end (const Napi::CallbackInfo &info);
	Napi::Value getEnded (const Napi::CallbackInfo &info);

	bool _configure (int slot, int in_channels, int out_channels);
	void _writeSlot (int slot, const float *const *planes, int channels, int64_t frames);
	void _flushWakes ();
	void _release ();

	AudioFeedStateRef _feed;
	AudioFeedWriter _writer;
	Slot _slots[AudioFeedWriter::SLOTS];
	AVFrame *_frame = nullptr;
	int _rate = 0;
	double _latency = 0;
	bool _ended = false;
};

#endif // _MEDIA_DECODERS_PCM_FEED_WRITER_H_
