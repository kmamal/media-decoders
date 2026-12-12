#ifndef _MEDIA_DECODERS_FFMPEG_H_
#define _MEDIA_DECODERS_FFMPEG_H_

extern "C" {
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

#include <memory>
#include <string>

struct PacketDeleter { void operator() (AVPacket *packet) const { av_packet_free(&packet); } };
struct FrameDeleter { void operator() (AVFrame *frame) const { av_frame_free(&frame); } };
struct CodecContextDeleter { void operator() (AVCodecContext *ctx) const { avcodec_free_context(&ctx); } };
struct SwrDeleter { void operator() (SwrContext *swr) const { swr_free(&swr); } };
struct CodecParametersDeleter { void operator() (AVCodecParameters *params) const { avcodec_parameters_free(&params); } };
struct SwsDeleter { void operator() (SwsContext *sws) const { sws_free_context(&sws); } };

using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;
using CodecContextPtr = std::unique_ptr<AVCodecContext, CodecContextDeleter>;
using CodecParametersPtr = std::unique_ptr<AVCodecParameters, CodecParametersDeleter>;
using SwrPtr = std::unique_ptr<SwrContext, SwrDeleter>;
using SwsPtr = std::unique_ptr<SwsContext, SwsDeleter>;

inline PacketPtr allocPacket () { return PacketPtr(av_packet_alloc()); }
inline FramePtr allocFrame () { return FramePtr(av_frame_alloc()); }

inline std::string
averror (int code)
{
	char buffer[AV_ERROR_MAX_STRING_SIZE] = { 0 };
	av_strerror(code, buffer, sizeof(buffer));
	return std::string(buffer);
}

inline double
toSeconds (int64_t value, AVRational time_base)
{
	return static_cast<double>(value) * av_q2d(time_base);
}

#endif // _MEDIA_DECODERS_FFMPEG_H_
