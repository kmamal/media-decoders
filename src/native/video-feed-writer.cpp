#include "video-feed-writer.h"
#include "time-epsilon.h"


void
VideoFeedWriter::attach (VideoFeedStateRef feed, uint64_t file, int64_t segment, int display_width, int display_height)
{
	_feed = std::move(feed);
	_bind(&_feed->control, file, VideoFeedState::MAX_READERS);
	for (Slot &slot : _slots) { slot = Slot(); }
	_had_block = false;
	_display_width = display_width;
	_display_height = display_height;
	_end_segment = -1;
	_end_time = 0;
	_previous_end_segment = -1;
	_previous_end_time = 0;
	VideoFeedState *header = _feed.get();
	_publishAttach([&] () {
		header->file.store(file, std::memory_order_relaxed);
		header->segment.store(segment, std::memory_order_relaxed);
		header->ended.store(0, std::memory_order_relaxed);
	});
	_wakeReaders();
}

uint32_t
VideoFeedWriter::detach (bool owned)
{
	const uint32_t wake = FeedLink::detach(owned);
	for (Slot &slot : _slots) {
		if (slot.block) { _freeReady(slot.block); }
		slot = Slot();
	}
	_feed.reset();
	return wake;
}

void
VideoFeedWriter::_freeReady (const VideoFeedBlockRef &block)
{
	for (int i = 0; i < block->count; i++) {
		int32_t expected = SLOT_READY;
		block->slots[i].state.compare_exchange_strong(expected, SLOT_FREE, std::memory_order_acq_rel);
	}
}

void
VideoFeedWriter::reset (double, int64_t segment, bool, double)
{
	VideoFeedState *header = _feed.get();
	seqWrite(header->control.writer_seq, [&] () {
		header->segment.store(segment, std::memory_order_relaxed);
		header->ended.store(0, std::memory_order_relaxed);
	});
	_finished = false;
	_wakeReaders();
}

void
VideoFeedWriter::reopen ()
{
	if (!_finished) { return; }
	VideoFeedState *header = _feed.get();
	seqWrite(header->control.writer_seq, [&] () {
		header->ended.store(0, std::memory_order_relaxed);
	});
	_finished = false;
	_wakeReaders();
}

void
VideoFeedWriter::finish ()
{
	VideoFeedState *header = _feed.get();
	seqWrite(header->control.writer_seq, [&] () {
		header->end_segment.store(_end_segment, std::memory_order_relaxed);
		header->end_time.store(_end_time, std::memory_order_relaxed);
		header->ended.store(1, std::memory_order_relaxed);
	});
	_finished = true;
	_wakeReaders();
}

bool
VideoFeedWriter::finishFailed (int code, const std::string &message)
{
	_writeFailure(code, message);
	finish();
	return true;
}

bool
VideoFeedWriter::hasBlock () const
{
	for (const Slot &slot : _slots) {
		if (slot.block) { return true; }
	}
	return false;
}

bool
VideoFeedWriter::readerChanged ()
{
	if (!_attached) { return false; }
	for (int i = 0; i < _reader_slots; i++) {
		if (_readerOpen(i) ? _control->readerEpoch(i) != _slots[i].epoch : _slots[i].block != nullptr) { return true; }
	}
	return false;
}

bool
VideoFeedWriter::takeReaderChange (const std::function<void ()> &reclaim)
{
	if (!readerChanged()) { return false; }
	Slot adopted[FEED_MAX_READERS];
	bool any = false;
	for (int i = 0; i < _reader_slots; i++) {
		if (!_readerOpen(i)) { continue; }
		uint64_t epoch = 0;
		VideoFeedBlockRef block = feedAs<VideoFeedBlock>(_feed->block(i, &epoch));
		if (!block || epoch == _slots[i].epoch) { continue; }
		adopted[i].block = std::move(block);
		adopted[i].epoch = epoch;
		any = true;
	}
	const bool again = any && _had_block;
	if (again && reclaim) { reclaim(); }
	for (int i = 0; i < _reader_slots; i++) {
		if (!_readerOpen(i)) { _slots[i] = Slot(); }
		else if (adopted[i].block) { _slots[i] = std::move(adopted[i]); }
	}
	if (any) { _had_block = true; }
	if (again) {
		for (Slot &slot : _slots) {
			if (slot.block) { _freeReady(slot.block); }
		}
	}
	return again;
}

bool
VideoFeedWriter::_live (int reader) const
{
	const Slot &slot = _slots[reader];
	return slot.block && _readerOpen(reader) && _control->readerEpoch(reader) == slot.epoch;
}

bool
VideoFeedWriter::hasFree ()
{
	if (!_attached) { return false; }
	bool any = false;
	for (int i = 0; i < _reader_slots; i++) {
		if (!_live(i)) { continue; }
		any = true;
		const VideoFeedBlock &block = *_slots[i].block;
		bool found = false;
		for (int j = 0; j < block.count && !found; j++) {
			found = block.slots[j].state.load(std::memory_order_acquire) == SLOT_FREE;
		}
		if (!found) { return false; }
	}
	return any;
}

bool
VideoFeedWriter::acquire (VideoTargets *targets)
{
	targets->count = 0;
	if (!_attached) { return false; }
	for (int i = 0; i < _reader_slots; i++) {
		if (!_live(i)) { continue; }
		const VideoFeedBlockRef &block = _slots[i].block;
		int buffer = -1;
		for (int j = 0; j < block->count && buffer < 0; j++) {
			int32_t expected = SLOT_FREE;
			if (block->slots[j].state.compare_exchange_strong(expected, SLOT_WRITING, std::memory_order_acq_rel)) { buffer = j; }
		}
		if (buffer < 0) {
			abandon(*targets);
			targets->count = 0;
			return false;
		}
		targets->items[targets->count++] = { i, buffer, block };
	}
	return targets->count > 0;
}

void
VideoFeedWriter::abandon (const VideoTargets &targets)
{
	for (int i = 0; i < targets.count; i++) {
		const VideoTargets::Target &target = targets.items[i];
		target.block->slots[target.buffer].state.store(SLOT_FREE, std::memory_order_release);
	}
}

bool
VideoFeedWriter::publish (const VideoTargets &targets, OutFrame &frame)
{
	bool any = false;
	for (int &buffer : frame.buffers) { buffer = -1; }
	for (int i = 0; i < targets.count; i++) {
		const VideoTargets::Target &target = targets.items[i];
		if (_slots[target.reader].block != target.block) {
			target.block->slots[target.buffer].state.store(SLOT_FREE, std::memory_order_release);
			continue;
		}
		frame.buffers[target.reader] = target.buffer;
		any = true;
	}
	if (!any) { return false; }
	frame.number = _number++;
	frame.file = _file;
	frame.display_width = _display_width;
	frame.display_height = _display_height;
	for (int i = 0; i < targets.count; i++) {
		const VideoTargets::Target &target = targets.items[i];
		if (frame.buffers[target.reader] != target.buffer) { continue; }
		VideoSlot &slot = target.block->slots[target.buffer];
		slot.store(frame);
		slot.state.store(SLOT_READY, std::memory_order_release);
	}
	noteEnd(frame.segment, frame.timestamp + frame.duration);
	_wakeReaders();
	return true;
}

bool
VideoFeedWriter::_readyIn (int reader, const OutFrame &frame) const
{
	const int buffer = frame.buffers[reader];
	const VideoFeedBlockRef &block = _slots[reader].block;
	if (!block || buffer < 0 || buffer >= block->count) { return false; }
	const VideoSlot &slot = block->slots[buffer];
	return slot.state.load(std::memory_order_acquire) == SLOT_READY && slot.frame.number == frame.number;
}

bool
VideoFeedWriter::isReady (const OutFrame &frame) const
{
	for (int i = 0; i < _reader_slots; i++) {
		if (_readyIn(i, frame)) { return true; }
	}
	return false;
}

bool
VideoFeedWriter::takeBack (const OutFrame &frame)
{
	bool taken = false;
	for (int i = 0; i < _reader_slots; i++) {
		if (!_readyIn(i, frame)) { continue; }
		int32_t expected = SLOT_READY;
		if (_slots[i].block->slots[frame.buffers[i]].state.compare_exchange_strong(expected, SLOT_FREE, std::memory_order_acq_rel)) {
			_wakeReader(i);
			taken = true;
		}
	}
	return taken;
}

bool
VideoFeedWriter::relabel (OutFrame &frame, int64_t segment)
{
	bool any = false;
	for (int i = 0; i < _reader_slots; i++) {
		if (!_readyIn(i, frame)) {
			frame.buffers[i] = -1;
			continue;
		}
		VideoSlot &slot = _slots[i].block->slots[frame.buffers[i]];
		int32_t expected = SLOT_READY;
		if (!slot.state.compare_exchange_strong(expected, SLOT_WRITING, std::memory_order_acq_rel)) {
			frame.buffers[i] = -1;
			continue;
		}
		OutFrame value = slot.frame;
		value.segment = segment;
		slot.store(value);
		slot.state.store(SLOT_READY, std::memory_order_release);
		any = true;
	}
	return any;
}

bool
VideoFeedWriter::behindReader (int64_t segment, double end)
{
	if (!_attached) { return false; }
	VideoFeedState *header = _feed.get();
	bool any = false;
	for (int i = 0; i < _reader_slots; i++) {
		if (!_readerOpen(i)) { continue; }
		const VideoReaderPosition &position = header->positions[i];
		bool has = false;
		int64_t position_segment = 0;
		double position_time = 0;
		seqRead(header->control.readers[i].seq, [&] () {
			has = position.has_position.load(std::memory_order_relaxed) != 0
				&& position.mode.load(std::memory_order_relaxed) == static_cast<int32_t>(ReadMode::At)
				&& position.file.load(std::memory_order_relaxed) == _file;
			position_segment = position.segment.load(std::memory_order_relaxed);
			position_time = position.time.load(std::memory_order_relaxed);
		});
		if (!has) { return false; }
		const bool behind = segment < position_segment
			? !header->control.seeking()
			: segment == position_segment && end <= position_time + TIME_EPSILON;
		if (!behind) { return false; }
		any = true;
	}
	return any;
}

bool
VideoFeedWriter::readerPosition (int64_t segment, double *time, bool *every)
{
	*every = true;
	if (!_attached) { return false; }
	VideoFeedState *header = _feed.get();
	bool found = false;
	for (int i = 0; i < _reader_slots; i++) {
		if (!_readerOpen(i)) { continue; }
		const VideoReaderPosition &position = header->positions[i];
		bool has = false;
		double position_time = 0;
		seqRead(header->control.readers[i].seq, [&] () {
			has = position.has_position.load(std::memory_order_relaxed) != 0
				&& position.mode.load(std::memory_order_relaxed) == static_cast<int32_t>(ReadMode::At)
				&& position.file.load(std::memory_order_relaxed) == _file
				&& position.segment.load(std::memory_order_relaxed) == segment;
			position_time = position.time.load(std::memory_order_relaxed);
		});
		if (!has) {
			*every = false;
			continue;
		}
		if (!found || position_time < *time) { *time = position_time; }
		found = true;
	}
	return found;
}

void
VideoFeedWriter::noteEnd (int64_t segment, double end)
{
	if (segment != _end_segment) {
		_previous_end_segment = _end_segment;
		_previous_end_time = _end_time;
	}
	_end_segment = segment;
	_end_time = end;
}

void
VideoFeedWriter::cutAfter (int64_t segment)
{
	if (!_attached || _finished) { return; }
	if (_end_segment > segment) {
		_end_segment = _previous_end_segment;
		_end_time = _previous_end_time;
	}
	finish();
}
