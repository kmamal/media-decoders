#ifndef _MEDIA_DECODERS_THREADED_DECODER_H_
#define _MEDIA_DECODERS_THREADED_DECODER_H_

#include "file-lock.h"
#include "decoder.h"
#include "codec.h"
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

class ThreadedDecoder final : public Decoder {
public:
	explicit ThreadedDecoder (std::function<void ()> wake);
	ThreadedDecoder (const ThreadedDecoder &) = delete;
	ThreadedDecoder &operator= (const ThreadedDecoder &) = delete;
	~ThreadedDecoder () override;

	int open (const AVCodecParameters *params, AVRational time_base, int threads, FileLock &lock) override;
	void close () override;
	bool decode (PacketPtr &packet, AVDiscard skip) override;
	void flush () override;
	void reset () override;
	bool pump (FileLock &) override { return false; }
	int64_t takeConsumed () override;
	const Output *front () override;
	void pop () override;

private:
	enum class Type {
		Configure,
		Decode,
		Flush,
		Reset,
		Close,
	};

	struct Command {
		Command (Type type, uint64_t flush_id) : type(type), flush_id(flush_id) {}

		Type type;
		uint64_t flush_id;
		PacketPtr packet;
		AVDiscard skip = AVDISCARD_DEFAULT;
		CodecParametersPtr params;
		AVRational time_base = { 0, 1 };
		int threads = 0;
	};

	void _stop ();
	void _push (Command &&command);
	void _run ();
	void _process (Command &command, AVFrame *frame);
	bool _receive (uint64_t flush_id, AVFrame *frame);
	bool _emit (uint64_t flush_id, Output &&output);

	const std::function<void ()> _wake;
	Codec _codec;
	std::mutex _mutex;
	std::condition_variable _cond;
	std::deque<Command> _commands;
	std::deque<Output> _outputs;
	int _queued = 0;
	int _capacity = 2;
	int _frames = 0;
	int64_t _consumed = 0;
	uint64_t _flush_id = 0;
	bool _configured = false;
	int _configure_error = 0;
	bool _closing = false;
	std::thread _thread;
};

#endif // _MEDIA_DECODERS_THREADED_DECODER_H_
