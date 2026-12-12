#ifndef _MEDIA_DECODERS_RESAMPLER_H_
#define _MEDIA_DECODERS_RESAMPLER_H_

#include "ffmpeg.h"

class Resampler {
public:
	~Resampler () { reset(); }

	bool matches (const AVFrame *frame) const;
	int configure (const AVFrame *frame, int out_rate, int out_channels, int phase_shift = 16);
	void reset ();

	SwrContext *swr = nullptr;

private:
	int _in_rate = 0;
	int _in_format = -1;
	AVChannelLayout _in_layout = {};
};

#endif // _MEDIA_DECODERS_RESAMPLER_H_
