#ifndef _MEDIA_DECODERS_RESAMPLER_H_
#define _MEDIA_DECODERS_RESAMPLER_H_

#include "ffmpeg.h"

class Resampler {
public:
	~Resampler () { reset(); }

	bool matches (const AVFrame *frame) const;
	int configure (const AVFrame *frame, int out_rate, int out_channels, int phase_shift = 16);
	void reset ();

	bool configured () const { return _swr != nullptr; }
	int outSamples (int count) const { return swr_get_out_samples(_swr.get(), count); }
	int convert (uint8_t **out, int capacity, const uint8_t **in, int count) { return swr_convert(_swr.get(), out, capacity, in, count); }
	int injectSilence (int count) { return swr_inject_silence(_swr.get(), count); }
	int setCompensation (int delta, int distance) { return swr_set_compensation(_swr.get(), delta, distance); }

private:
	SwrPtr _swr;
	int _in_rate = 0;
	int _in_format = -1;
	AVChannelLayout _in_layout = {};
};

#endif // _MEDIA_DECODERS_RESAMPLER_H_
