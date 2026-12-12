#ifndef _MEDIA_DECODERS_REQUEST_QUEUE_H_
#define _MEDIA_DECODERS_REQUEST_QUEUE_H_

#include <cstdint>
#include <optional>

struct SeekRequest {
	double time;
	int64_t segment;
};

class RequestQueue {
public:
	bool changed () const { return _changed; }
	void markChanged () { _changed = true; }

	void seek (const SeekRequest &request)
	{
		_seek = request;
		_seek_serial = ++_serial;
		_changed = true;
	}

	void setLoop (bool loop)
	{
		_loop = loop;
		_serial += 1;
		_changed = true;
	}

	int64_t serial () const { return _serial; }
	int64_t seekSerial () const { return _seek_serial; }
	int64_t appliedSerial () const { return _applied_serial; }

	int64_t begin ()
	{
		_changed = false;
		return _serial;
	}

	bool seekPending () const { return _seek.has_value(); }

	std::optional<SeekRequest> takeSeek ()
	{
		std::optional<SeekRequest> seek;
		seek.swap(_seek);
		return seek;
	}

	std::optional<bool> takeLoop ()
	{
		std::optional<bool> loop;
		loop.swap(_loop);
		return loop;
	}

	void applied (int64_t serial) { _applied_serial = serial; }

private:
	std::optional<SeekRequest> _seek;
	std::optional<bool> _loop;
	bool _changed = false;
	int64_t _serial = 0;
	int64_t _seek_serial = 0;
	int64_t _applied_serial = 0;
};

#endif // _MEDIA_DECODERS_REQUEST_QUEUE_H_
