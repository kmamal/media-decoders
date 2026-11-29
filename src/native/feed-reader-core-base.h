#ifndef _MEDIA_DECODERS_FEED_READER_CORE_BASE_H_
#define _MEDIA_DECODERS_FEED_READER_CORE_BASE_H_

#include "feed.h"
#include <functional>
#include <memory>
#include <string>

template <typename StateType>
class FeedReaderCoreBase {
public:
	using State = StateType;

	FeedReaderCoreBase () = default;
	FeedReaderCoreBase (const FeedReaderCoreBase &) = delete;
	FeedReaderCoreBase &operator= (const FeedReaderCoreBase &) = delete;

	bool claim (std::shared_ptr<State> feed)
	{
		int32_t expected = 0;
		if (!feed->control.reader_open.compare_exchange_strong(expected, 1)) { return false; }
		_feed = std::move(feed);
		_header = _feed.get();
		return true;
	}

	bool open () const { return _open; }

	void setWaiting (bool waiting)
	{
		if (_open) { _header->control.reader_waiting.store(waiting ? 1 : 0); }
	}

	bool seeking () const { return _open && _header->control.seeking(); }

	int error (std::string *message) const
	{
		if (!_open) { return 0; }
		return _header->control.readError(message);
	}

protected:
	~FeedReaderCoreBase () = default;

	template <typename F>
	void _begin (std::function<void ()> wake, FeedDataRef block, F &&fields)
	{
		_open = true;
		FeedControl &control = _header->control;
		_epoch = _header->setReader(this, std::move(wake), std::move(block));
		seqWrite(control.reader_seq, [&] () {
			control.epoch.store(_epoch, std::memory_order_relaxed);
			fields();
		});
		_header->wakeWriter();
	}

	bool _end ()
	{
		if (!_open) { return false; }
		_open = false;
		_header->clearReader(this);
		return true;
	}

	void _unclaim ()
	{
		FeedControl &control = _header->control;
		control.reader_waiting.store(0);
		control.reader_open.store(0);
	}

	void _wakeWriter ()
	{
		if (_header->control.writer_waiting.exchange(0)) { _header->wakeWriter(); }
	}

	std::shared_ptr<State> _feed;
	State *_header = nullptr;
	uint64_t _epoch = 0;
	bool _open = false;
};

#endif // _MEDIA_DECODERS_FEED_READER_CORE_BASE_H_
