#include "feed-link.h"


void
FeedLink::_bind (FeedControl *control, uint64_t file, int reader_slots)
{
	_control = control;
	_reader_slots = reader_slots;
	_id = control->id;
	_file = file;
	_attached = true;
	_finished = false;
	_failure_written = false;
}

// Returns the pending reader notifies as wakes for the caller to send, since the writer drops its FeedRef.
uint32_t
FeedLink::detach (bool owned)
{
	if (owned) {
		seqWrite(_control->writer_seq, [&] () {
			_control->attached.store(0, std::memory_order_relaxed);
		});
		_wakeReaders();
	}
	const uint32_t wake = _notify_readers;
	_notify_readers = 0;
	_attached = false;
	return wake;
}

void
FeedLink::request (int64_t serial, int64_t seek_serial)
{
	_control->seek_requested.store(seek_serial, std::memory_order_release);
	_control->requested.store(serial, std::memory_order_release);
}

void
FeedLink::applied (int64_t serial)
{
	if (_control->applied.load(std::memory_order_relaxed) == serial) { return; }
	_control->applied.store(serial, std::memory_order_release);
	_wakeReaders();
}

uint32_t
FeedLink::takeReaderNotify ()
{
	const uint32_t notify = _notify_readers;
	_notify_readers = 0;
	return notify;
}

void
FeedLink::armWaiting ()
{
	_control->writer_waiting.store(1);
}

bool
FeedLink::_readerOpen (int slot) const
{
	return _control->readers[slot].open.load() != 0;
}

// Only flags the wake, because this runs under the file's mutex and feed wakes are never sent with it held.
void
FeedLink::_wakeReader (int slot)
{
	if (_control->readers[slot].waiting.exchange(0)) { _notify_readers |= 1u << slot; }
}

void
FeedLink::_wakeReaders ()
{
	for (int i = 0; i < _reader_slots; i++) { _wakeReader(i); }
}

void
FeedLink::_writeFailure (const TrackFailure &failure)
{
	if (_failure_written) { return; }
	_failure_written = true;
	_control->writeError(failure.code, failure.track, failure.message);
	_wakeReaders();
}
