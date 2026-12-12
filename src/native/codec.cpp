#include "codec.h"


int
Codec::open (const AVCodecParameters *params, AVRational time_base, int threads)
{
	close();
	const AVCodec *codec = avcodec_find_decoder(params->codec_id);
	if (!codec) { return AVERROR_DECODER_NOT_FOUND; }
	CodecContextPtr ctx(avcodec_alloc_context3(codec));
	if (!ctx) { return AVERROR(ENOMEM); }
	int error = avcodec_parameters_to_context(ctx.get(), params);
	if (error >= 0) {
		ctx->pkt_timebase = time_base;
		ctx->thread_count = threads;
		ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
		error = avcodec_open2(ctx.get(), codec, nullptr);
	}
	if (error < 0) { return error; }
	_ctx = std::move(ctx);
	return 0;
}

void
Codec::close ()
{
	_ctx.reset();
}

int
Codec::send (const AVPacket *packet)
{
	return avcodec_send_packet(_ctx.get(), packet);
}

Received
Codec::receive (AVFrame *frame, int *error)
{
	const int result = avcodec_receive_frame(_ctx.get(), frame);
	if (result >= 0) { return Received::Frame; }
	if (result == AVERROR(EAGAIN)) { return Received::NeedPacket; }
	if (result == AVERROR_EOF) { return Received::Drained; }
	if (error) { *error = result; }
	return Received::Error;
}

void
Codec::flush ()
{
	if (_ctx) { avcodec_flush_buffers(_ctx.get()); }
}
