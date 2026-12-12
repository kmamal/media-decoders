#include "audio-feed-writer.h"
#include "time-epsilon.h"
#include <cmath>
#include <algorithm>


void
AudioFeedWriter::attach (AudioFeedStateRef feed, uint64_t file, bool silent, double time, int64_t segment, double duration)
{
	_feed = std::move(feed);
	_bind(&_feed->control, file, SLOTS);
	_silent = silent;
	for (int s = 0; s < SLOTS; s++) {
		_clearRing(_rings[s]);
		_rings[s].shared = &_feed->rings[s];
	}
	_primary = -1;
	_primary_epoch = 0;
	_added = 0;
	_hungry = false;
	_progress_time.reset();
	reset(time, segment, true, duration);
	_publishAttach([&] () {
		for (AudioFeedRing &shared : _feed->rings) {
			shared.start_index.store(shared.write_index.load(std::memory_order_relaxed), std::memory_order_relaxed);
			shared.end_index.store(-1, std::memory_order_relaxed);
		}
	});
}

uint32_t
AudioFeedWriter::detach (bool owned)
{
	const uint32_t wake = FeedLink::detach(owned);
	for (Ring &ring : _rings) {
		_clearRing(ring);
		ring.shared = nullptr;
	}
	_feed.reset();
	return wake;
}

void
AudioFeedWriter::_clearRing (Ring &ring)
{
	AudioFeedRing *shared = ring.shared;
	ring = Ring();
	ring.shared = shared;
}

bool
AudioFeedWriter::_anyLive () const
{
	for (const Ring &ring : _rings) {
		if (ring.live) { return true; }
	}
	return false;
}

void
AudioFeedWriter::_startEntry (Ring &ring, double time, int64_t segment)
{
	ring.entry_pending = true;
	ring.entry_pending_time = time;
	ring.entry_segment = segment;
}

AudioFeedWriter::Ring *
AudioFeedWriter::_primaryRing ()
{
	if (_primary < 0 || !_rings[_primary].block) { return nullptr; }
	return &_rings[_primary];
}

void
AudioFeedWriter::_electPrimary ()
{
	int best = -1;
	for (int s = 0; s < SLOTS; s++) {
		const Ring &ring = _rings[s];
		if (!ring.live || ring.stalled || !ring.preferred || !ring.has_entry) { continue; }
		if (best < 0 || ring.epoch < _rings[best].epoch) { best = s; }
	}
	if (best < 0) {
		for (int s = 0; s < SLOTS; s++) {
			const Ring &ring = _rings[s];
			if (ring.live && !ring.stalled && (best < 0 || ring.epoch < _rings[best].epoch)) { best = s; }
		}
	}
	for (int s = 0; s < SLOTS && best < 0; s++) {
		if (_rings[s].live) { best = s; }
	}
	for (int s = 0; s < SLOTS && best < 0; s++) {
		if (_rings[s].block) { best = s; }
	}
	const uint64_t epoch = best >= 0 ? _rings[best].epoch : 0;
	if (best == _primary && epoch == _primary_epoch) { return; }
	_primary = best;
	_primary_epoch = epoch;
	seqWrite(_control->writer_seq, [&] () {
		_control->primary.store(best, std::memory_order_relaxed);
		_control->primary_epoch.store(epoch, std::memory_order_relaxed);
	});
}

void
AudioFeedWriter::_adopt (int slot, AudioFeedBlockRef block, uint64_t epoch)
{
	Ring &ring = _rings[slot];
	_clearRing(ring);
	const FeedReaderControl &reader = _control->readers[slot];
	bool preferred = false;
	uint64_t current = 0;
	seqRead(reader.seq, [&] () {
		current = reader.epoch.load(std::memory_order_relaxed);
		preferred = reader.preferred.load(std::memory_order_relaxed) != 0;
	});
	ring.block = std::move(block);
	ring.live = true;
	ring.epoch = epoch;
	ring.preferred = current == epoch && preferred;
	ring.rate = ring.block->rate;
	ring.channels = _silent ? _silentChannels(ring) : 0;
	ring.silence_until = _base_silence_until;
}

bool
AudioFeedWriter::takeReaderChange (double fallback, double *time)
{
	if (!_attached) { return false; }
	uint32_t adopt = 0;
	uint32_t drop = 0;
	AudioFeedBlockRef blocks[SLOTS];
	uint64_t epochs[SLOTS] = {};
	for (int s = 0; s < SLOTS; s++) {
		Ring &ring = _rings[s];
		const bool open = _readerOpen(s);
		if (open ? _control->readerEpoch(s) == ring.epoch : !ring.live) { continue; }
		uint64_t epoch = 0;
		AudioFeedBlockRef block = feedAs<AudioFeedBlock>(_feed->block(s, &epoch));
		if (block && epoch != ring.epoch) {
			adopt |= 1u << s;
			blocks[s] = std::move(block);
			epochs[s] = epoch;
			if (ring.live) { drop |= 1u << s; }
		}
		else if (!block && ring.live) { drop |= 1u << s; }
	}
	if (!adopt && !drop) { return false; }

	for (int s = 0; s < SLOTS; s++) {
		if (drop & (1u << s)) { _rings[s].live = false; }
	}
	const bool others = _anyLive();
	int keep = -1;
	if (!others) {
		const Ring *primary = _primaryRing();
		if (primary && primary->has_entry) { keep = _primary; }
		for (int s = 0; s < SLOTS && keep < 0; s++) {
			if (_rings[s].block && _rings[s].has_entry) { keep = s; }
		}
	}
	bool seek = false;
	if (keep >= 0 && adopt) {
		seek = true;
		*time = _consumedTime(_rings[keep], keep, fallback);
	}
	for (int s = 0; s < SLOTS; s++) {
		Ring &ring = _rings[s];
		if (!ring.live && ring.block && (s != keep || adopt)) { _clearRing(ring); }
	}

	const Ring *ref = nullptr;
	int ref_slot = -1;
	if (others) {
		const Ring *primary = _primaryRing();
		if (primary && primary->live && primary->has_entry) {
			ref = primary;
			ref_slot = _primary;
		}
		for (int s = 0; s < SLOTS && !ref; s++) {
			if (_rings[s].live && _rings[s].has_entry) {
				ref = &_rings[s];
				ref_slot = s;
			}
		}
	}
	double join_time = _base_time;
	int64_t join_segment = _base_segment;
	double ref_written = -1;
	if (ref) {
		const int64_t segment = _consumedSegment(*ref, ref_slot);
		if (segment == _base_segment) { join_time = _consumedTime(*ref, ref_slot, fallback); }
		ref_written = _writtenTime(*ref);
	}

	for (int s = 0; s < SLOTS; s++) {
		if (!(adopt & (1u << s))) { continue; }
		_adopt(s, std::move(blocks[s]), epochs[s]);
		Ring &ring = _rings[s];
		_startEntry(ring, join_time, join_segment);
		const int64_t write = ring.shared->write_index.load(std::memory_order_relaxed);
		seqWrite(_control->writer_seq, [&] () {
			ring.shared->start_index.store(write, std::memory_order_relaxed);
			ring.shared->end_index.store(-1, std::memory_order_relaxed);
		});
		if (!_finished || seek) { continue; }
		if (ring.channels <= 0) { ring.channels = _silentChannels(ring); }
		ring.pad_until = ref_written;
		writePad(s);
		_finishRing(ring);
	}
	_added |= adopt;
	_electPrimary();
	_wakeReaders();
	return seek;
}

uint32_t
AudioFeedWriter::takeAdded ()
{
	const uint32_t added = _added;
	_added = 0;
	return added;
}

double
AudioFeedWriter::position (double fallback)
{
	const Ring *ring = _primaryRing();
	if (!_attached || !ring || !ring->has_entry) { return -1; }
	return _consumedTime(*ring, _primary, fallback);
}

bool
AudioFeedWriter::active ()
{
	return _attached && !_finished && _anyLive();
}

double
AudioFeedWriter::consumedTime (double fallback)
{
	const Ring *ring = _primaryRing();
	if (!ring) { return fallback; }
	return _consumedTime(*ring, _primary, fallback);
}

int64_t
AudioFeedWriter::consumedSegment ()
{
	const Ring *primary = _primaryRing();
	if (!_attached || !primary) { return -1; }
	const int64_t segment = _consumedSegment(*primary, _primary);
	for (int s = 0; s < SLOTS; s++) {
		const Ring &ring = _rings[s];
		if (s == _primary || !ring.live || !ring.has_entry) { continue; }
		if (_consumedSegment(ring, s) != segment) { return -1; }
	}
	return segment;
}

void
AudioFeedWriter::silenceUntil (double time)
{
	_base_silence_until = time;
	for (Ring &ring : _rings) {
		if (ring.block) { ring.silence_until = time; }
	}
}

int
AudioFeedWriter::outputChannels (int slot, int source) const
{
	const Ring &ring = _rings[slot];
	if (!ring.block) { return source; }
	return ring.block->fixed ? ring.block->channels : std::min(source, ring.block->channels);
}

int64_t
AudioFeedWriter::freeFrames (int slot)
{
	const Ring &ring = _rings[slot];
	if (!ring.block) { return 0; }
	const int64_t capacity = ring.block->capacity;
	const double consumed = _consumed(ring, slot);
	const int64_t write = ring.shared->write_index.load(std::memory_order_relaxed);
	const int64_t used = write - static_cast<int64_t>(std::floor(consumed));
	return std::clamp<int64_t>(capacity - used, 0, capacity);
}

void
AudioFeedWriter::trackProgress ()
{
	const auto now = std::chrono::steady_clock::now();
	const double elapsed = _progress_time ? std::chrono::duration<double>(now - *_progress_time).count() : 0;
	_progress_time = now;
	double played[SLOTS] = {};
	bool progressed[SLOTS] = {};
	double most = 0;
	bool hungry = false;
	for (int s = 0; s < SLOTS; s++) {
		Ring &ring = _rings[s];
		if (!ring.live || ring.rate <= 0) { continue; }
		const FeedReaderControl &reader = _control->readers[s];
		double consumed = 0;
		double starved = 0;
		seqRead(reader.seq, [&] () {
			consumed = ring.shared->consumed.load(std::memory_order_relaxed);
			starved = ring.shared->starved.load(std::memory_order_relaxed);
		});
		consumed = std::max(consumed, static_cast<double>(ring.shared->start_index.load(std::memory_order_relaxed)));
		const int64_t write = ring.shared->write_index.load(std::memory_order_relaxed);
		const bool waiting = reader.waiting.load(std::memory_order_relaxed) != 0;
		progressed[s] = ring.seen < 0 || consumed > ring.seen || consumed >= static_cast<double>(write) || waiting;
		if (ring.seen >= 0) { played[s] = std::max(0.0, consumed - ring.seen) / ring.rate; }
		if (ring.starved >= 0) { played[s] += std::max(0.0, starved - ring.starved) / ring.rate; }
		ring.seen = consumed;
		ring.starved = starved;
		most = std::max(most, played[s]);
		if (waiting) { hungry = true; }
	}
	const double idle = _hungry ? elapsed : std::min(most, elapsed);
	_hungry = hungry;
	bool changed = false;
	for (int s = 0; s < SLOTS; s++) {
		Ring &ring = _rings[s];
		if (!ring.live || ring.rate <= 0) { continue; }
		ring.idle = progressed[s] ? 0 : ring.idle + idle;
		const bool stalled = ring.idle >= _stallTime(ring);
		if (stalled != ring.stalled) {
			ring.stalled = stalled;
			changed = true;
		}
	}
	if (changed) { _electPrimary(); }
}

double
AudioFeedWriter::stallDelay () const
{
	if (!_hungry) { return -1; }
	double delay = -1;
	for (const Ring &ring : _rings) {
		if (!ring.live || ring.rate <= 0 || ring.stalled) { continue; }
		const double remaining = std::max(0.0, _stallTime(ring) - ring.idle);
		if (delay < 0 || remaining < delay) { delay = remaining; }
	}
	return delay;
}

double
AudioFeedWriter::_stallTime (const Ring &ring) const
{
	return static_cast<double>(ring.block->capacity) / ring.rate / 2;
}

bool
AudioFeedWriter::overrun (int slot, int64_t frames)
{
	Ring &ring = _rings[slot];
	if (!ring.live || !ring.stalled) { return false; }
	AudioFeedRing &shared = *ring.shared;
	const int64_t capacity = ring.block->capacity;
	const int64_t write = shared.write_index.load(std::memory_order_relaxed);
	const int64_t start = shared.start_index.load(std::memory_order_relaxed);
	const int64_t base = static_cast<int64_t>(std::floor(_consumed(ring, slot)));
	const int64_t room = std::clamp<int64_t>(frames, capacity / 4, capacity);
	const int64_t next = std::min(write, std::max(start, base + room));
	if (next <= start) { return false; }
	seqWrite(_control->writer_seq, [&] () {
		shared.start_index.store(next, std::memory_order_relaxed);
	});
	ring.seen = _consumed(ring, slot);
	return true;
}

bool
AudioFeedWriter::trim (int slot, int64_t keep)
{
	Ring &ring = _rings[slot];
	if (!ring.live) { return false; }
	AudioFeedRing &shared = *ring.shared;
	const int64_t write = shared.write_index.load(std::memory_order_relaxed);
	const int64_t next = write - std::max<int64_t>(0, keep);
	if (static_cast<double>(next) <= _consumed(ring, slot)) { return false; }
	seqWrite(_control->writer_seq, [&] () {
		shared.start_index.store(next, std::memory_order_relaxed);
	});
	ring.seen = _consumed(ring, slot);
	return true;
}

double
AudioFeedWriter::_writtenTime (const Ring &ring) const
{
	if (ring.entry_pending || !ring.has_entry) { return ring.entry_pending_time; }
	const int64_t write = ring.shared->write_index.load(std::memory_order_relaxed);
	return ring.entry_time + static_cast<double>(write - ring.entry_index) / ring.rate;
}

// Counting from start_index too reuses dropped sound right away, which is safe because _read discards a block whose start moved under it.
double
AudioFeedWriter::_consumed (const Ring &ring, int slot) const
{
	const FeedReaderControl &reader = _control->readers[slot];
	double consumed = 0;
	seqRead(reader.seq, [&] () {
		consumed = ring.shared->consumed.load(std::memory_order_relaxed);
	});
	return std::max(consumed, static_cast<double>(ring.shared->start_index.load(std::memory_order_relaxed)));
}

double
AudioFeedWriter::_consumedTime (const Ring &ring, int slot, double fallback) const
{
	const AudioFeedRing &shared = *ring.shared;
	const double consumed = _consumed(ring, slot);
	if (ring.entry_pending && consumed >= static_cast<double>(shared.write_index.load(std::memory_order_relaxed))) { return ring.entry_pending_time; }
	AudioFeedEntry entry;
	int64_t next = 0;
	if (!findAudioFeedEntry(shared, consumed, &entry, &next) || entry.rate <= 0) { return fallback; }
	const double offset = std::max(0.0, consumed - static_cast<double>(entry.index));
	return std::max(0.0, entry.time + offset / entry.rate);
}

int64_t
AudioFeedWriter::_consumedSegment (const Ring &ring, int slot) const
{
	const AudioFeedRing &shared = *ring.shared;
	const double consumed = _consumed(ring, slot);
	if (ring.entry_pending && consumed >= static_cast<double>(shared.write_index.load(std::memory_order_relaxed))) { return ring.entry_segment; }
	AudioFeedEntry entry;
	int64_t next = 0;
	if (!findAudioFeedEntry(shared, consumed, &entry, &next)) { return -1; }
	return entry.segment;
}

int64_t
AudioFeedWriter::_remaining (const Ring &ring, double until) const
{
	if (until < 0) { return 0; }
	const double remaining = until - _writtenTime(ring);
	if (remaining <= TIME_EPSILON) { return 0; }
	if (ring.rate <= 0) { return 1; }
	return std::max<int64_t>(0, std::llround(remaining * ring.rate));
}

int64_t
AudioFeedWriter::silenceRemaining (int slot)
{
	const Ring &ring = _rings[slot];
	return _remaining(ring, std::max(ring.silence_until, ring.pad_until));
}

bool
AudioFeedWriter::silencePending () const
{
	return _base_silence_until >= 0 && !_anyLive();
}

int64_t
AudioFeedWriter::padRemaining (int slot)
{
	const Ring &ring = _rings[slot];
	return _remaining(ring, ring.pad_until);
}

void
AudioFeedWriter::reset (double time, int64_t segment, bool drop, double duration)
{
	_base_time = time;
	_base_segment = segment;
	_base_silence_until = _silent ? duration : -1;
	_finished = false;
	_loop_ended = false;

	int64_t writes[SLOTS] = {};
	for (int s = 0; s < SLOTS; s++) {
		Ring &ring = _rings[s];
		if (!ring.block) { continue; }
		_startEntry(ring, time, segment);
		ring.silence_until = _base_silence_until;
		ring.pad_until = -1;
		writes[s] = ring.shared->write_index.load(std::memory_order_relaxed);
		ring.loop_boundary = drop ? -1 : writes[s];
	}
	seqWrite(_control->writer_seq, [&] () {
		for (int s = 0; s < SLOTS; s++) {
			Ring &ring = _rings[s];
			if (!ring.block) { continue; }
			if (drop) { ring.shared->start_index.store(writes[s], std::memory_order_relaxed); }
			ring.shared->end_index.store(-1, std::memory_order_relaxed);
		}
	});
	_wakeReaders();
}

LoopCut
AudioFeedWriter::_planCut (Ring &ring, int slot, Cut *plan, int64_t *segment)
{
	if (ring.loop_boundary < 0) { return LoopCut::Pending; }
	const AudioFeedRing &shared = *ring.shared;
	const double consumed = _consumed(ring, slot);
	if (consumed >= static_cast<double>(ring.loop_boundary)) { return LoopCut::Pending; }
	int64_t boundary = ring.loop_boundary;
	const int64_t count = shared.log_count.load(std::memory_order_relaxed);
	const int64_t oldest = std::max<int64_t>(0, count - AUDIO_FEED_LOG_SIZE);
	for (int64_t k = oldest + 1; k < count; k++) {
		const AudioFeedLogEntry &entry = shared.log[k % AUDIO_FEED_LOG_SIZE];
		const int64_t index = entry.index.load(std::memory_order_relaxed);
		if (static_cast<double>(index) <= consumed || index >= boundary) { continue; }
		const int64_t previous = shared.log[(k - 1) % AUDIO_FEED_LOG_SIZE].segment.load(std::memory_order_relaxed);
		if (entry.segment.load(std::memory_order_relaxed) != previous) {
			boundary = index;
			break;
		}
	}
	int64_t cut = count;
	for (int64_t k = oldest; k < count; k++) {
		if (shared.log[k % AUDIO_FEED_LOG_SIZE].index.load(std::memory_order_relaxed) >= boundary) {
			cut = k;
			break;
		}
	}
	if (cut <= oldest) { return LoopCut::Pending; }
	*segment = shared.log[(cut - 1) % AUDIO_FEED_LOG_SIZE].segment.load(std::memory_order_relaxed);
	plan->boundary = boundary;
	plan->count = count;
	plan->cut = cut;
	plan->write = shared.write_index.load(std::memory_order_relaxed);
	plan->end = shared.end_index.load(std::memory_order_relaxed);
	return LoopCut::Cut;
}

// The only place that moves write_index back, so it must not cut under a read in progress.
LoopCut
AudioFeedWriter::cutAtLoop (int64_t *segment)
{
	if (!_attached) { return LoopCut::None; }
	if (_finished) { return LoopCut::Pending; }
	Cut plans[SLOTS];
	bool any = false;
	int64_t last = 0;
	for (int s = 0; s < SLOTS; s++) {
		Ring &ring = _rings[s];
		if (!ring.block) { continue; }
		int64_t ring_segment = 0;
		if (_planCut(ring, s, &plans[s], &ring_segment) == LoopCut::Pending) { return LoopCut::Pending; }
		last = any ? std::max(last, ring_segment) : ring_segment;
		any = true;
	}
	if (!any) { return LoopCut::Pending; }

	const auto store = [&] (bool restore) {
		seqWrite(_control->writer_seq, [&] () {
			for (int s = 0; s < SLOTS; s++) {
				const Ring &ring = _rings[s];
				if (!ring.block) { continue; }
				const Cut &plan = plans[s];
				ring.shared->log_count.store(restore ? plan.count : plan.cut, std::memory_order_relaxed);
				ring.shared->write_index.store(restore ? plan.write : plan.boundary, std::memory_order_relaxed);
				ring.shared->end_index.store(restore ? plan.end : plan.boundary, std::memory_order_relaxed);
			}
		});
	};
	store(false);
	// Pairs with the fence after _read sets reading. Waiting with the file's mutex held is safe, because readers never take it.
	std::atomic_thread_fence(std::memory_order_seq_cst);
	bool passed = false;
	for (int s = 0; s < SLOTS; s++) {
		const Ring &ring = _rings[s];
		if (!ring.block) { continue; }
		while (ring.shared->reading.load(std::memory_order_acquire)) { std::this_thread::yield(); }
		if (_consumed(ring, s) > static_cast<double>(plans[s].boundary)) { passed = true; }
	}
	if (passed) {
		store(true);
		return LoopCut::Pending;
	}
	_wakeReaders();

	_base_silence_until = -1;
	for (Ring &ring : _rings) { ring.silence_until = -1; }
	*segment = last;
	_loop_ended = true;
	_finished = true;
	return LoopCut::Cut;
}

void
AudioFeedWriter::resumeLoop ()
{
	if (!_attached || !_loop_ended) { return; }
	reopen();
}

void
AudioFeedWriter::reopen ()
{
	if (!_finished) { return; }
	seqWrite(_control->writer_seq, [&] () {
		for (const Ring &ring : _rings) {
			if (ring.block) { ring.shared->end_index.store(-1, std::memory_order_relaxed); }
		}
	});
	_wakeReaders();
	_loop_ended = false;
	_finished = false;
}

void
AudioFeedWriter::_finishRing (Ring &ring)
{
	AudioFeedRing &shared = *ring.shared;
	const int64_t write = shared.write_index.load(std::memory_order_relaxed);
	const bool append = ring.entry_pending && ring.rate > 0 && ring.channels > 0;
	seqWrite(_control->writer_seq, [&] () {
		if (append) { _storeEntry(ring, write); }
		shared.end_index.store(write, std::memory_order_relaxed);
	});
	if (append) { _entryStored(ring, write); }
}

void
AudioFeedWriter::finish ()
{
	for (Ring &ring : _rings) {
		if (ring.block) { _finishRing(ring); }
	}
	_wakeReaders();
	_finished = true;
}

bool
AudioFeedWriter::finishFailed (int code, const std::string &message)
{
	_writeFailure(code, message);
	bool any = false;
	for (Ring &ring : _rings) {
		if (!ring.block) { continue; }
		if (ring.channels <= 0) { ring.channels = _silentChannels(ring); }
		any = true;
	}
	if (!any) { return false; }
	finish();
	return true;
}

void
AudioFeedWriter::_storeEntry (Ring &ring, int64_t write)
{
	AudioFeedRing &shared = *ring.shared;
	const int64_t slot = shared.log_count.load(std::memory_order_relaxed);
	AudioFeedLogEntry &entry = shared.log[slot % AUDIO_FEED_LOG_SIZE];
	entry.index.store(write, std::memory_order_relaxed);
	entry.time.store(ring.entry_pending_time, std::memory_order_relaxed);
	entry.generation.store(_generation, std::memory_order_relaxed);
	entry.segment.store(ring.entry_segment, std::memory_order_relaxed);
	entry.rate.store(ring.rate, std::memory_order_relaxed);
	entry.channels.store(ring.channels, std::memory_order_relaxed);
	entry.epoch.store(ring.epoch, std::memory_order_relaxed);
	entry.file.store(_file, std::memory_order_relaxed);
	shared.log_count.store(slot + 1, std::memory_order_relaxed);
}

void
AudioFeedWriter::_entryStored (Ring &ring, int64_t write)
{
	const bool first = !ring.has_entry;
	ring.entry_pending = false;
	ring.has_entry = true;
	ring.entry_index = write;
	ring.entry_time = ring.entry_pending_time;
	if (first && ring.preferred) { _electPrimary(); }
}

bool
AudioFeedWriter::_logFull (const Ring &ring, int slot) const
{
	const AudioFeedRing &shared = *ring.shared;
	const double consumed = _consumed(ring, slot);
	AudioFeedEntry entry;
	int64_t next = 0;
	if (!findAudioFeedEntry(shared, consumed, &entry, &next)) { return false; }
	return shared.log_count.load(std::memory_order_relaxed) - entry.slot >= AUDIO_FEED_LOG_SIZE - AUDIO_FEED_LOG_SPARE;
}

void
AudioFeedWriter::setChannels (int slot, int count, int64_t segment)
{
	Ring &ring = _rings[slot];
	if (count == ring.channels) { return; }
	if (ring.has_entry && !ring.entry_pending) {
		_startEntry(ring, _writtenTime(ring), segment);
	}
	ring.channels = count;
}

int64_t
AudioFeedWriter::write (int slot, const float *const *source, int64_t count)
{
	return _write(slot, source, count);
}

int64_t
AudioFeedWriter::writeSilence (int slot)
{
	Ring &ring = _rings[slot];
	if (ring.channels <= 0) { ring.channels = _silentChannels(ring); }
	return _write(slot, nullptr, silenceRemaining(slot));
}

int64_t
AudioFeedWriter::writePad (int slot)
{
	Ring &ring = _rings[slot];
	if (ring.channels <= 0) { ring.channels = _silentChannels(ring); }
	return _write(slot, nullptr, padRemaining(slot));
}

int64_t
AudioFeedWriter::_write (int slot, const float *const *source, int64_t count)
{
	Ring &ring = _rings[slot];
	if (!ring.live) { return 0; }
	count = std::min(count, freeFrames(slot));
	if (count <= 0 || ring.channels <= 0) { return 0; }
	const bool append = ring.entry_pending || !ring.has_entry;
	if (append && _logFull(ring, slot)) { return 0; }

	AudioFeedRing &shared = *ring.shared;
	const AudioFeedBlockRef &block = ring.block;
	const int64_t write = shared.write_index.load(std::memory_order_relaxed);
	const int64_t capacity = block->capacity;
	const int channels = std::min(ring.channels, block->channels);
	std::atomic_thread_fence(std::memory_order_release);
	for (int c = 0; c < channels; c++) {
		std::atomic<float> *plane = block->plane(c);
		int64_t done = 0;
		while (done < count) {
			const int64_t at = (write + done) % capacity;
			const int64_t run = std::min(count - done, capacity - at);
			for (int64_t i = 0; i < run; i++) {
				plane[at + i].store(source ? source[c][done + i] : 0.0f, std::memory_order_relaxed);
			}
			done += run;
		}
	}

	seqWrite(_control->writer_seq, [&] () {
		if (append) { _storeEntry(ring, write); }
		shared.write_index.store(write + count, std::memory_order_relaxed);
	});
	if (append) { _entryStored(ring, write); }
	_wakeReader(slot);
	return count;
}
