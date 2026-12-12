#include "event-queue.h"


static constexpr size_t MAX_QUEUED_ERRORS = 64;

void
EventQueue::_send ()
{
	if (_pending || _closed) { return; }
	_pending = true;
	_notify();
}

void
EventQueue::opened ()
{
	_open_done = true;
	_send();
}

void
EventQueue::openFailed (int code, const std::string &message)
{
	_open_done = true;
	_open_errno = code;
	_open_error = message;
	_send();
}

void
EventQueue::error (int code, const std::string &message, bool fatal, int track)
{
	if (!fatal && _errors.size() >= MAX_QUEUED_ERRORS) { return; }
	_errors.push_back({ code, message, fatal, track });
	_send();
}

void
EventQueue::stall (int track)
{
	_stalls.push_back(track);
	_send();
}

FileEvents
EventQueue::take ()
{
	FileEvents events;
	_pending = false;
	if (_open_done && !_open_reported) {
		_open_reported = true;
		events.opened = true;
		events.open_errno = _open_errno;
		events.open_error = _open_error;
	}
	events.errors.assign(_errors.begin(), _errors.end());
	_errors.clear();
	events.stalls.swap(_stalls);
	return events;
}
