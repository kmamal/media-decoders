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

struct TrackFailure {
	int code = 0;
	std::string message;
	int track = -1;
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
	virtual uint32_t detach (bool owned);
	virtual void reset (double time, int64_t segment, bool drop, double duration) = 0;
	virtual void reopen () = 0;
	virtual void finish () = 0;
	virtual bool finishFailed (const TrackFailure &failure) = 0;

	void request (int64_t serial, int64_t seek_serial);
	void applied (int64_t serial);
	uint32_t takeReaderNotify ();
	void armWaiting ();

protected:
	void _bind (FeedControl *control, uint64_t file, int reader_slots);

	template <typename F>
	void _publishAttach (F &&fields)
	{
		seqWrite(_control->writer_seq, [&] () {
			_generation = _control->generation.load(std::memory_order_relaxed) + 1;
			_control->generation.store(_generation, std::memory_order_relaxed);
			_control->attached.store(1, std::memory_order_relaxed);
			_control->error_code.store(0, std::memory_order_relaxed);
			_control->error_track.store(-1, std::memory_order_relaxed);
			_control->error_message[0].store(0, std::memory_order_relaxed);
			fields();
		});
	}

	bool _readerOpen (int slot) const;
	bool _readerCurrent (int slot, uint64_t epoch) const { return _readerOpen(slot) && _control->readerEpoch(slot) == epoch; }
	bool _slotUnchanged (int slot, uint64_t epoch, bool held) const { return _readerOpen(slot) ? _control->readerEpoch(slot) == epoch : !held; }
	void _wakeReader (int slot);
	void _wakeReaders ();
	void _writeFailure (const TrackFailure &failure);

	FeedControl *_control = nullptr;
	int _reader_slots = 0;
	uint64_t _id = 0;
	uint64_t _file = 0;
	int64_t _generation = -1;
	bool _attached = false;
	bool _finished = false;
	bool _failure_written = false;
	uint32_t _notify_readers = 0;
};

#endif // _MEDIA_DECODERS_FEED_LINK_H_
