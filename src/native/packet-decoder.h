#ifndef _MEDIA_DECODERS_PACKET_DECODER_H_
#define _MEDIA_DECODERS_PACKET_DECODER_H_

#include "ffmpeg.h"
#include "codec.h"
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

class PacketDecoderSink {
public:
	virtual void configured (int error, uint64_t flush_id) = 0;
	virtual bool frame (AVFrame *frame, uint64_t flush_id) = 0;
	virtual void consumed (int64_t bytes, uint64_t flush_id) = 0;
	virtual bool flushed (uint64_t flush_id) = 0;
	virtual void error (int code, uint64_t flush_id) = 0;
	virtual void released () {}

protected:
	~PacketDecoderSink () = default;
};

class PacketDecoder {
public:
	explicit PacketDecoder (PacketDecoderSink &sink);
	PacketDecoder (const PacketDecoder &) = delete;
	PacketDecoder &operator= (const PacketDecoder &) = delete;
	~PacketDecoder ();

	void configure (const AVCodecParameters *params, AVRational time_base, int threads, std::function<void (AVCodecContext *)> hook);
	bool decode (AVPacket *packet, AVDiscard skip = AVDISCARD_DEFAULT);
	void flush ();
	uint64_t reset ();
	void unconfigure ();
	void wake ();
	uint64_t flushId ();
	void close ();

private:
	enum class Type {
		Configure,
		Decode,
		Flush,
		Reset,
		Unconfigure,
	};

	struct Command {
		Command (Type type, uint64_t flush_id) : type(type), flush_id(flush_id) {}

		Type type;
		uint64_t flush_id;
		AVPacket *packet = nullptr;
		AVDiscard skip = AVDISCARD_DEFAULT;
		AVCodecParameters *params = nullptr;
		AVRational time_base = { 0, 1 };
		int threads = 0;
		std::function<void (AVCodecContext *)> hook;
	};

	static void _free (Command &command);
	void _push (Command &&command);
	void _run ();
	void _process (Command &command, AVFrame *frame);
	bool _receive (uint64_t flush_id, AVFrame *frame);
	bool _emit (uint64_t flush_id, const std::function<bool ()> &deliver);

	PacketDecoderSink &_sink;
	Codec _codec;
	std::mutex _mutex;
	std::condition_variable _cond;
	std::deque<Command> _commands;
	int _queued = 0;
	int _capacity = 2;
	uint64_t _flush_id = 0;
	bool _woken = false;
	bool _closing = false;
	std::thread _thread;
};

#endif // _MEDIA_DECODERS_PACKET_DECODER_H_
