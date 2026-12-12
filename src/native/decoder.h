#ifndef _MEDIA_DECODERS_DECODER_H_
#define _MEDIA_DECODERS_DECODER_H_

#include "file-lock.h"
#include "ffmpeg.h"
#include <cstdint>
#include <mutex>

class Decoder {
public:
	enum class OutputType {
		Frame,
		Error,
		Flushed,
	};

	struct Output {
		OutputType type = OutputType::Flushed;
		FramePtr frame;
		int code = 0;
	};

	virtual ~Decoder () = default;

	virtual int open (const AVCodecParameters *params, AVRational time_base, int threads, FileLock &lock) = 0;
	virtual void close () = 0;
	virtual bool decode (PacketPtr &packet, AVDiscard skip) = 0;
	virtual void flush () = 0;
	virtual void reset () = 0;
	virtual bool pump (FileLock &lock) = 0;
	virtual int64_t takeConsumed () = 0;
	virtual const Output *front () = 0;
	virtual void pop () = 0;
};

#endif // _MEDIA_DECODERS_DECODER_H_
