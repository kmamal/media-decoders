#include "feed-link.h"


void
FeedLink::_bind (FeedControl *control, uint64_t file)
{
	_control = control;
	_id = control->id;
	_file = file;
	_epoch = 0;
	_attached = true;
	_finished = false;
	_failure_written = false;
}

// Returns a pending reader notify as a wake for the caller to send, since the writer drops its FeedRef.
bool
FeedLink::detach (bool owned)
{
	bool wake = _notify_reader;
	_notify_reader = false;
	if (owned) {
		seqWrite(_control->writer_seq, [&] () {
			_control->attached.store(0, std::memory_order_relaxed);
		});
		if (_control->reader_waiting.exchange(0)) { wake = true; }
	}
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
	_wakeReader();
}

bool
FeedLink::takeReaderNotify ()
{
	const bool notify = _notify_reader;
	_notify_reader = false;
	return notify;
}

void
FeedLink::armWaiting ()
{
	_control->writer_waiting.store(1);
}

bool
FeedLink::readerChanged ()
{
	if (!_attached || !_control->reader_open.load()) { return false; }
	return _control->readerEpoch() != _epoch;
}

bool
FeedLink::_readerCurrent ()
{
	if (!_control->reader_open.load()) { return false; }
	return _control->readerEpoch() == _epoch;
}

// Only flags the wake, because this runs under the file's mutex and feed wakes are never sent with it held.
void
FeedLink::_wakeReader ()
{
	if (_control->reader_waiting.exchange(0)) { _notify_reader = true; }
}

void
FeedLink::_writeFailure (int code, const std::string &message)
{
	if (_failure_written) { return; }
	_failure_written = true;
	_control->writeError(code, message);
	_wakeReader();
}
