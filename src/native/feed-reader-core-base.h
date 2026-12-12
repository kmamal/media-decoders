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
		for (int slot = 0; slot < State::MAX_READERS; slot++) {
			int32_t expected = 0;
			if (!feed->control.readers[slot].open.compare_exchange_strong(expected, 1)) { continue; }
			_feed = std::move(feed);
			_header = _feed.get();
			_slot = slot;
			return true;
		}
		return false;
	}

	bool open () const { return _open; }

	void setWaiting (bool waiting)
	{
		if (!_open) { return; }
		if (_reader().waiting.exchange(waiting ? 1 : 0) == 0 && waiting) { _wakeWriter(); }
	}

	bool primary () const
	{
		if (!_open) { return false; }
		const FeedControl &control = _header->control;
		bool primary = false;
		seqRead(control.writer_seq, [&] () {
			primary = control.primary.load(std::memory_order_relaxed) == _slot
				&& control.primary_epoch.load(std::memory_order_relaxed) == _epoch;
		});
		return primary;
	}

	bool seeking () const { return _open && _header->control.seeking(); }

	int error (std::string *message, int *track) const
	{
		if (!_open) { return 0; }
		return _header->control.readError(message, track);
	}

protected:
	~FeedReaderCoreBase () = default;

	FeedReaderControl &_reader () const { return _header->control.readers[_slot]; }

	template <typename F>
	void _begin (std::function<void ()> wake, FeedDataRef block, bool preferred, F &&fields)
	{
		_open = true;
		FeedReaderControl &reader = _reader();
		_epoch = _header->setReader(_slot, this, std::move(wake), std::move(block));
		seqWrite(reader.seq, [&] () {
			reader.epoch.store(_epoch, std::memory_order_relaxed);
			reader.preferred.store(preferred ? 1 : 0, std::memory_order_relaxed);
			fields();
		});
		_header->wakeWriter();
	}

	bool _end ()
	{
		if (!_open) { return false; }
		_open = false;
		_header->clearReader(_slot, this);
		return true;
	}

	void _unclaim ()
	{
		FeedReaderControl &reader = _reader();
		reader.waiting.store(0);
		reader.open.store(0);
		_header->wakeWriter();
	}

	void _wakeWriter ()
	{
		if (_header->control.writer_waiting.exchange(0)) { _header->wakeWriter(); }
	}

	std::shared_ptr<State> _feed;
	State *_header = nullptr;
	int _slot = 0;
	uint64_t _epoch = 0;
	bool _open = false;
};

#endif // _MEDIA_DECODERS_FEED_READER_CORE_BASE_H_
