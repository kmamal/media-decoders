#include "video-feed-reader-core.h"
#include "time-epsilon.h"


void
VideoFeedReaderCore::start (const FrameLayout &layout, const std::vector<uint8_t *> &data, ReadMode mode, std::function<void ()> wake)
{
	_block = std::make_shared<VideoFeedBlock>(layout, data);
	_leased.assign(data.size(), false);
	VideoReaderPosition &position = _header->positions[_slot];
	_begin(std::move(wake), _block, false, [&] () {
		position.mode.store(static_cast<int32_t>(mode), std::memory_order_relaxed);
		position.has_position.store(0, std::memory_order_relaxed);
	});
}

void
VideoFeedReaderCore::close ()
{
	if (!_end()) { return; }
	{
		std::unique_lock<std::mutex> pixels(_block->mutex);
		_block->alive = false;
	}
	_block.reset();
	_current = -1;
	_unclaim();
}

VideoFeedSnapshot
VideoFeedReaderCore::state () const
{
	VideoFeedState *header = _header;
	VideoFeedSnapshot state;
	seqRead(header->control.writer_seq, [&] () {
		state.attached = header->control.attached.load(std::memory_order_relaxed) != 0;
		state.file = header->file.load(std::memory_order_relaxed);
		state.segment = header->segment.load(std::memory_order_relaxed);
		state.ended = header->ended.load(std::memory_order_relaxed) != 0;
		state.end_segment = header->end_segment.load(std::memory_order_relaxed);
		state.end_time = header->end_time.load(std::memory_order_relaxed);
	});
	if (header->control.pending()) { state.ended = false; }
	return state;
}

bool
VideoFeedReaderCore::ended () const
{
	if (!_open) { return false; }
	const VideoFeedSnapshot current = state();
	return current.attached && current.ended && !_block->hasReady();
}

// Leases nothing while a seek is pending, because VideoTrack::seekForward relabels ready frames into the new segment, and a reader that drops frames of older segments would lose them.
int
VideoFeedReaderCore::tryRead ()
{
	if (!_open || !state().attached || _header->control.seeking()) { return -1; }
	const int slot = _block->leaseNext();
	if (slot < 0) { return -1; }
	_leased[slot] = true;
	return slot;
}

VideoFeedAt
VideoFeedReaderCore::at (std::optional<uint64_t> file, std::optional<int64_t> wanted, double time)
{
	VideoFeedAt result;
	if (!_open) { return result; }

	const VideoFeedSnapshot current = state();
	const bool same_file = !file || *file == current.file;
	if (!current.attached || !same_file) {
		result.frame = _current;
		return result;
	}
	const int64_t segment = wanted.value_or(current.segment);

	VideoReaderPosition &position = _header->positions[_slot];
	seqWrite(_reader().seq, [&] () {
		position.has_position.store(1, std::memory_order_relaxed);
		position.file.store(current.file, std::memory_order_relaxed);
		position.segment.store(segment, std::memory_order_relaxed);
		position.time.store(time, std::memory_order_relaxed);
	});

	const bool seeking = _header->control.seeking();
	bool freed = false;
	VideoSlot *slots = _block->slots.get();
	for (;;) {
		int best = -1;
		double best_time = 0;
		for (int i = 0; i < _block->count; i++) {
			if (slots[i].state.load(std::memory_order_acquire) != SLOT_READY) { continue; }
			const double timestamp = slots[i].timestamp.load(std::memory_order_relaxed);
			if (slots[i].segment.load(std::memory_order_relaxed) != segment || timestamp > time + TIME_EPSILON) { continue; }
			if (best < 0 || timestamp > best_time) {
				best = i;
				best_time = timestamp;
			}
		}
		for (int i = 0; i < _block->count; i++) {
			if (i == best || slots[i].state.load(std::memory_order_acquire) != SLOT_READY) { continue; }
			const int64_t candidate = slots[i].segment.load(std::memory_order_relaxed);
			// A pending seek may still relabel older frames into the new segment, and a slot freed before that loses its frame.
			const bool stale = (candidate < segment && !seeking)
				|| (candidate == segment && best >= 0 && slots[i].timestamp.load(std::memory_order_relaxed) < best_time);
			if (!stale) { continue; }
			int32_t expected = SLOT_READY;
			if (slots[i].state.compare_exchange_strong(expected, SLOT_FREE, std::memory_order_acq_rel)) { freed = true; }
		}
		if (best < 0) { break; }
		int32_t expected = SLOT_READY;
		if (!slots[best].state.compare_exchange_strong(expected, SLOT_LEASED, std::memory_order_acq_rel)) { continue; }
		if (_current >= 0 && _block->release(_current)) {
			_leased[_current] = false;
			freed = true;
		}
		_current = best;
		_leased[best] = true;
		break;
	}
	if (freed) { _wakeWriter(); }

	bool settled = false;
	for (int i = 0; i < _block->count && !settled; i++) {
		if (slots[i].state.load(std::memory_order_acquire) != SLOT_READY) { continue; }
		const int64_t candidate = slots[i].segment.load(std::memory_order_relaxed);
		settled = candidate > segment || (candidate == segment && slots[i].timestamp.load(std::memory_order_relaxed) > time + TIME_EPSILON);
	}
	if (_current >= 0) {
		const OutFrame &frame = slots[_current].frame;
		if (frame.segment == segment && frame.timestamp <= time + TIME_EPSILON && time + TIME_EPSILON < frame.timestamp + frame.duration) { settled = true; }
	}

	result.frame = _current;
	result.ended = current.ended && (segment > current.end_segment || (segment == current.end_segment && time >= current.end_time - TIME_EPSILON));
	result.settled = settled;
	return result;
}

void
VideoFeedReaderCore::release (int slot)
{
	if (!_open) { return; }
	if (slot < 0 || slot >= _block->count || !_leased[slot]) { return; }
	_leased[slot] = false;
	if (slot == _current) { _current = -1; }
	if (_block->release(slot)) { _wakeWriter(); }
}

bool
VideoFeedReaderCore::ready () const
{
	if (!_open) { return true; }
	const VideoFeedSnapshot current = state();
	if (!current.attached) { return true; }
	// As in tryRead.
	if (_header->control.seeking()) { return false; }
	if (current.ended || _block->hasReady()) { return true; }
	std::string message;
	int track = -1;
	return _header->control.readError(&message, &track) != 0;
}
