#include "byte-source-state.h"
#include "ffmpeg.h"
#include <algorithm>
#include <cstring>


static constexpr int64_t REQUEST_SLACK = 256 * 1024;


bool
ByteSourceState::_find (int64_t offset, const uint8_t **data, int64_t *length)
{
	auto it = chunks.upper_bound(offset);
	while (it != chunks.begin()) {
		--it;
		const int64_t start = it->first;
		const int64_t end = start + static_cast<int64_t>(it->second.size());
		if (offset < end) {
			*data = it->second.data() + (offset - start);
			*length = end - offset;
			return true;
		}
		if (start + max_chunk <= offset) { break; }
	}
	return false;
}

void
ByteSourceState::evict ()
{
	if (!windowed) { return; }
	const int64_t low = position - behind_limit;
	const int64_t high = std::max(position, stream_end) + ahead_limit;
	for (auto it = chunks.begin(); it != chunks.end();) {
		const int64_t start = it->first;
		const int64_t end = start + static_cast<int64_t>(it->second.size());
		if (end < low || start > high) {
			it = chunks.erase(it);
		}
		else {
			++it;
		}
	}
}

void
ByteSourceState::_notify ()
{
	if (closed) { return; }
	notify();
}

void
ByteSourceState::_checkSpace ()
{
	if (full && stream_end - position < ahead_limit / 2) {
		full = false;
		space_pending = true;
		_notify();
	}
}

// The demuxer calls this on the file's thread, which waits here for bytes that haven't been pushed yet.
int
ByteSourceState::read (uint8_t *buffer, int length)
{
	std::unique_lock<std::mutex> lock(mutex);
	for (;;) {
		if (closed) { return AVERROR_EXIT; }
		if (!error.empty()) { return AVERROR(EIO); }

		const uint8_t *data;
		int64_t available;
		if (_find(position, &data, &available)) {
			const int count = static_cast<int>(std::min<int64_t>(available, length));
			memcpy(buffer, data, count);
			position += count;
			evict();
			_checkSpace();
			return count;
		}

		_checkSpace();
		if (size >= 0 && position >= size) { return AVERROR_EOF; }

		const bool coming = stream_end <= position && position <= stream_end + REQUEST_SLACK;
		if (!coming && requested != position) {
			requested = position;
			request_pending = true;
			_notify();
		}

		cond.wait(lock);
	}
}

int64_t
ByteSourceState::seek (int64_t offset, int whence)
{
	std::unique_lock<std::mutex> lock(mutex);
	switch (whence & ~AVSEEK_FORCE) {
		case AVSEEK_SIZE: return size >= 0 ? size : AVERROR(ENOSYS);
		case SEEK_SET: position = offset; break;
		case SEEK_CUR: position += offset; break;
		case SEEK_END: {
			if (size < 0) { return AVERROR(ENOSYS); }
			position = size + offset;
			break;
		}
		default: return AVERROR(EINVAL);
	}
	return position;
}

void
ByteSourceState::close ()
{
	std::unique_lock<std::mutex> lock(mutex);
	if (closed) { return; }
	closed = true;
	chunks.clear();
	on_close();
	cond.notify_all();
}

