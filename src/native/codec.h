#ifndef _MEDIA_DECODERS_CODEC_H_
#define _MEDIA_DECODERS_CODEC_H_

#include "ffmpeg.h"

enum class Received {
	Frame,
	NeedPacket,
	Drained,
	Error,
};

class Codec {
public:
	Codec () = default;
	Codec (const Codec &) = delete;
	Codec &operator= (const Codec &) = delete;

	int open (const AVCodecParameters *params, AVRational time_base, int threads);
	void close ();
	CodecContextPtr release () { return std::move(_ctx); }
	bool opened () const { return _ctx != nullptr; }
	AVCodecContext *context () const { return _ctx.get(); }

	int send (const AVPacket *packet);
	int drain () { return send(nullptr); }
	Received receive (AVFrame *frame, int *error);
	void flush ();

private:
	CodecContextPtr _ctx;
};

#endif // _MEDIA_DECODERS_CODEC_H_
