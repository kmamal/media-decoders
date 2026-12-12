#ifndef _MEDIA_DECODERS_INLINE_DECODER_H_
#define _MEDIA_DECODERS_INLINE_DECODER_H_

#include "file-lock.h"
#include "decoder.h"
#include "codec.h"
#include <deque>
#include <functional>

class InlineDecoder final : public Decoder {
public:
	explicit InlineDecoder (std::function<void (CodecContextPtr)> retire);

	int open (const AVCodecParameters *params, AVRational time_base, int threads, FileLock &lock) override;
	void close () override;
	bool decode (PacketPtr &packet, AVDiscard skip) override;
	void flush () override { _drain = true; }
	void reset () override;
	bool pump (FileLock &lock) override;
	int64_t takeConsumed () override;
	const Output *front () override { return _outputs.empty() ? nullptr : &_outputs.front(); }
	void pop () override;

private:
	void _push (OutputType type, int code);

	const std::function<void (CodecContextPtr)> _retire;
	Codec _codec;
	PacketPtr _packet;
	AVDiscard _skip = AVDISCARD_DEFAULT;
	FramePtr _spare;
	std::deque<Output> _outputs;
	int _frames = 0;
	int64_t _consumed = 0;
	bool _drain = false;
	bool _receiving = false;
};

#endif // _MEDIA_DECODERS_INLINE_DECODER_H_
