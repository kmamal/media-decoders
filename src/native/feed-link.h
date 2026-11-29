#ifndef _MEDIA_DECODERS_FEED_LINK_H_
#define _MEDIA_DECODERS_FEED_LINK_H_

#include "feed.h"
#include <cstdint>
#include <string>

enum class LoopCut {
	None,
	Pending,
	Cut,
};

// Every method is called with the file's mutex held.
class FeedLink {
public:
	virtual ~FeedLink () = default;

	bool attached () const { return _attached; }
	bool finished () const { return _finished; }
	uint64_t id () const { return _id; }
	int64_t generation () const { return _generation; }

	virtual FeedRef feed () const = 0;
	virtual bool detach (bool owned);
	virtual void reset (double time, int64_t segment, bool drop, double duration) = 0;
	virtual void reopen () = 0;
	virtual void finish () = 0;
	virtual bool finishFailed (int code, const std::string &message) = 0;

	void request (int64_t serial, int64_t seek_serial);
	void applied (int64_t serial);
	bool takeReaderNotify ();
	void armWaiting ();
	bool readerChanged ();

protected:
	void _bind (FeedControl *control, uint64_t file);

	template <typename F>
	void _publishAttach (F &&fields)
	{
		seqWrite(_control->writer_seq, [&] () {
			_generation = _control->generation.load(std::memory_order_relaxed) + 1;
			_control->generation.store(_generation, std::memory_order_relaxed);
			_control->attached.store(1, std::memory_order_relaxed);
			_control->error_code.store(0, std::memory_order_relaxed);
			_control->error_message[0].store(0, std::memory_order_relaxed);
			fields();
		});
	}

	bool _readerCurrent ();
	void _wakeReader ();
	void _writeFailure (int code, const std::string &message);

	FeedControl *_control = nullptr;
	uint64_t _epoch = 0;
	uint64_t _id = 0;
	uint64_t _file = 0;
	int64_t _generation = -1;
	bool _attached = false;
	bool _finished = false;
	bool _failure_written = false;
	bool _notify_reader = false;
};

#endif // _MEDIA_DECODERS_FEED_LINK_H_
