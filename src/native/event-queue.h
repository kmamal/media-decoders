#ifndef _MEDIA_DECODERS_EVENT_QUEUE_H_
#define _MEDIA_DECODERS_EVENT_QUEUE_H_

#include <deque>
#include <functional>
#include <string>
#include <vector>

struct ErrorEvent {
	int code;
	std::string message;
	bool fatal;
	int track;
};

struct FileEvents {
	bool opened = false;
	int open_errno = 0;
	std::string open_error;
	std::vector<ErrorEvent> errors;
	std::vector<int> stalls;
};

// Every method is called with the file's mutex held.
class EventQueue {
public:
	explicit EventQueue (std::function<void ()> notify) : _notify(std::move(notify)) {}

	void opened ();
	void openFailed (int code, const std::string &message);
	void error (int code, const std::string &message, bool fatal, int track);
	void stall (int track);
	void close () { _closed = true; }
	FileEvents take ();

private:
	void _send ();

	std::function<void ()> _notify;
	bool _pending = false;
	bool _closed = false;
	bool _open_done = false;
	bool _open_reported = false;
	int _open_errno = 0;
	std::string _open_error;
	std::deque<ErrorEvent> _errors;
	std::vector<int> _stalls;
};

#endif // _MEDIA_DECODERS_EVENT_QUEUE_H_
