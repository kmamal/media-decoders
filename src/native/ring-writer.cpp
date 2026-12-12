#include "ring-writer.h"
#include "time-epsilon.h"
#include <cmath>
#include <thread>


void
RingWriter::bind (Owner *owner, FeedControl *control, AudioFeedRing *shared, int slot)
{
	clear();
	_owner = owner;
	_control = control;
	_shared = shared;
	_slot = slot;
}

void
RingWriter::unbind ()
{
	clear();
	_shared = nullptr;
	_control = nullptr;
}

void
RingWriter::clear ()
{
	_block.reset();
	_live = false;
	_epoch = 0;
	_preferred = false;
	_rate = 0;
	_channels = 0;
	_loop_boundary = -1;
	_has_entry = false;
	_entry_pending = false;
	_entry_pending_time = 0;
	_entry_segment = 0;
	_entry_index = 0;
	_entry_time = 0;
	_silence_until = -1;
	_pad_until = -1;
	_seen = -1;
	_starved = -1;
	_idle = 0;
	_stalled = false;
}

void
RingWriter::adopt (AudioFeedBlockRef block, uint64_t epoch, bool silent, double silence_until)
{
	clear();
	const FeedReaderControl &reader = _control->readers[_slot];
	bool preferred = false;
	uint64_t current = 0;
	seqRead(reader.seq, [&] () {
		current = reader.epoch.load(std::memory_order_relaxed);
		preferred = reader.preferred.load(std::memory_order_relaxed) != 0;
	});
	_block = std::move(block);
	_live = true;
	_epoch = epoch;
	_preferred = current == epoch && preferred;
	_rate = _block->rate;
	_channels = silent ? _silentChannels() : 0;
	_silence_until = silence_until;
}

void
RingWriter::_startEntry (double time, int64_t segment)
{
	_entry_pending = true;
	_entry_pending_time = time;
	_entry_segment = segment;
}

void
RingWriter::join (double time, int64_t segment)
{
	_startEntry(time, segment);
	const int64_t write = _shared->write_index.load(std::memory_order_relaxed);
	seqWrite(_control->writer_seq, [&] () {
		_shared->start_index.store(write, std::memory_order_relaxed);
		_shared->end_index.store(-1, std::memory_order_relaxed);
	});
}

void
RingWriter::reset (double time, int64_t segment, bool drop, double silence_until)
{
	if (!_block) { return; }
	_startEntry(time, segment);
	_silence_until = silence_until;
	_pad_until = -1;
	const int64_t write = _shared->write_index.load(std::memory_order_relaxed);
	_loop_boundary = drop ? -1 : write;
	seqWrite(_control->writer_seq, [&] () {
		if (drop) { _shared->start_index.store(write, std::memory_order_relaxed); }
		_shared->end_index.store(-1, std::memory_order_relaxed);
	});
}

void
RingWriter::reopen ()
{
	if (!_block) { return; }
	seqWrite(_control->writer_seq, [&] () {
		_shared->end_index.store(-1, std::memory_order_relaxed);
	});
}

void
RingWriter::finish ()
{
	if (!_block) { return; }
	const int64_t write = _shared->write_index.load(std::memory_order_relaxed);
	const bool append = _entry_pending && _rate > 0 && _channels > 0;
	seqWrite(_control->writer_seq, [&] () {
		if (append) { _storeEntry(write); }
		_shared->end_index.store(write, std::memory_order_relaxed);
	});
	if (append) { _entryStored(write); }
}

int
RingWriter::outputChannels (int source) const
{
	if (!_block) { return source; }
	return _block->fixed ? _block->channels : std::min(source, _block->channels);
}

double
RingWriter::writtenTime () const
{
	if (_entry_pending || !_has_entry) { return _entry_pending_time; }
	const int64_t write = _shared->write_index.load(std::memory_order_relaxed);
	return _entry_time + static_cast<double>(write - _entry_index) / _rate;
}

// Counting from start_index too reuses dropped sound right away, which is safe because _read discards a block whose start moved under it.
double
RingWriter::_consumed () const
{
	const FeedReaderControl &reader = _control->readers[_slot];
	double consumed = 0;
	seqRead(reader.seq, [&] () {
		consumed = _shared->consumed.load(std::memory_order_relaxed);
	});
	return std::max(consumed, static_cast<double>(_shared->start_index.load(std::memory_order_relaxed)));
}

double
RingWriter::consumedTime (double fallback) const
{
	const double consumed = _consumed();
	if (_entry_pending && consumed >= static_cast<double>(_shared->write_index.load(std::memory_order_relaxed))) { return _entry_pending_time; }
	AudioFeedEntry entry;
	int64_t next = 0;
	if (!findAudioFeedEntry(*_shared, consumed, &entry, &next) || entry.rate <= 0) { return fallback; }
	const double offset = std::max(0.0, consumed - static_cast<double>(entry.index));
	return std::max(0.0, entry.time + offset / entry.rate);
}

int64_t
RingWriter::consumedSegment () const
{
	const double consumed = _consumed();
	if (_entry_pending && consumed >= static_cast<double>(_shared->write_index.load(std::memory_order_relaxed))) { return _entry_segment; }
	AudioFeedEntry entry;
	int64_t next = 0;
	if (!findAudioFeedEntry(*_shared, consumed, &entry, &next)) { return -1; }
	return entry.segment;
}

RingWriter::Progress
RingWriter::sampleProgress ()
{
	Progress progress;
	if (!_live || _rate <= 0) { return progress; }
	const FeedReaderControl &reader = _control->readers[_slot];
	double consumed = 0;
	double starved = 0;
	seqRead(reader.seq, [&] () {
		consumed = _shared->consumed.load(std::memory_order_relaxed);
		starved = _shared->starved.load(std::memory_order_relaxed);
	});
	consumed = std::max(consumed, static_cast<double>(_shared->start_index.load(std::memory_order_relaxed)));
	const int64_t write = _shared->write_index.load(std::memory_order_relaxed);
	progress.waiting = reader.waiting.load(std::memory_order_relaxed) != 0;
	progress.progressed = _seen < 0 || consumed > _seen || consumed >= static_cast<double>(write) || progress.waiting;
	if (_seen >= 0) { progress.played = std::max(0.0, consumed - _seen) / _rate; }
	if (_starved >= 0) { progress.played += std::max(0.0, starved - _starved) / _rate; }
	_seen = consumed;
	_starved = starved;
	return progress;
}

bool
RingWriter::updateStall (bool progressed, double idle)
{
	if (!_live || _rate <= 0) { return false; }
	_idle = progressed ? 0 : _idle + idle;
	const bool stalled = _idle >= _stallTime();
	if (stalled == _stalled) { return false; }
	_stalled = stalled;
	return true;
}

double
RingWriter::stallRemaining () const
{
	if (!_live || _rate <= 0 || _stalled) { return -1; }
	return std::max(0.0, _stallTime() - _idle);
}

double
RingWriter::_stallTime () const
{
	return static_cast<double>(_block->capacity) / _rate / 2;
}

int64_t
RingWriter::freeFrames () const
{
	if (!_block) { return 0; }
	const int64_t capacity = _block->capacity;
	const int64_t write = _shared->write_index.load(std::memory_order_relaxed);
	const int64_t used = write - static_cast<int64_t>(std::floor(_consumed()));
	return std::clamp<int64_t>(capacity - used, 0, capacity);
}

bool
RingWriter::overrun (int64_t frames)
{
	if (!_live || !_stalled) { return false; }
	const int64_t capacity = _block->capacity;
	const int64_t write = _shared->write_index.load(std::memory_order_relaxed);
	const int64_t start = _shared->start_index.load(std::memory_order_relaxed);
	const int64_t base = static_cast<int64_t>(std::floor(_consumed()));
	const int64_t room = std::clamp<int64_t>(frames, capacity / 4, capacity);
	const int64_t next = std::min(write, std::max(start, base + room));
	if (next <= start) { return false; }
	seqWrite(_control->writer_seq, [&] () {
		_shared->start_index.store(next, std::memory_order_relaxed);
	});
	_seen = _consumed();
	return true;
}

bool
RingWriter::trim (int64_t keep)
{
	if (!_live) { return false; }
	const int64_t write = _shared->write_index.load(std::memory_order_relaxed);
	const int64_t next = write - std::max<int64_t>(0, keep);
	if (static_cast<double>(next) <= _consumed()) { return false; }
	seqWrite(_control->writer_seq, [&] () {
		_shared->start_index.store(next, std::memory_order_relaxed);
	});
	_seen = _consumed();
	return true;
}

LoopCut
RingWriter::planCut (Cut *plan, int64_t *segment) const
{
	if (_loop_boundary < 0) { return LoopCut::Pending; }
	const AudioFeedRing &shared = *_shared;
	const double consumed = _consumed();
	if (consumed >= static_cast<double>(_loop_boundary)) { return LoopCut::Pending; }
	int64_t boundary = _loop_boundary;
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

void
RingWriter::storeCut (const Cut &plan, bool restore)
{
	seqWrite(_control->writer_seq, [&] () {
		_shared->log_count.store(restore ? plan.count : plan.cut, std::memory_order_relaxed);
		_shared->write_index.store(restore ? plan.write : plan.boundary, std::memory_order_relaxed);
		_shared->end_index.store(restore ? plan.end : plan.boundary, std::memory_order_relaxed);
	});
}

bool
RingWriter::passedCut (const Cut &plan) const
{
	while (_shared->reading.load(std::memory_order_acquire)) { std::this_thread::yield(); }
	return _consumed() > static_cast<double>(plan.boundary);
}

int64_t
RingWriter::_remaining (double until) const
{
	if (until < 0) { return 0; }
	const double remaining = until - writtenTime();
	if (remaining <= TIME_EPSILON) { return 0; }
	if (_rate <= 0) { return 1; }
	return std::max<int64_t>(0, std::llround(remaining * _rate));
}

void
RingWriter::_storeEntry (int64_t write)
{
	const int64_t slot = _shared->log_count.load(std::memory_order_relaxed);
	AudioFeedLogEntry &entry = _shared->log[slot % AUDIO_FEED_LOG_SIZE];
	entry.index.store(write, std::memory_order_relaxed);
	entry.time.store(_entry_pending_time, std::memory_order_relaxed);
	entry.generation.store(_owner->entryGeneration(), std::memory_order_relaxed);
	entry.segment.store(_entry_segment, std::memory_order_relaxed);
	entry.rate.store(_rate, std::memory_order_relaxed);
	entry.channels.store(_channels, std::memory_order_relaxed);
	entry.epoch.store(_epoch, std::memory_order_relaxed);
	entry.file.store(_owner->entryFile(), std::memory_order_relaxed);
	_shared->log_count.store(slot + 1, std::memory_order_relaxed);
}

void
RingWriter::_entryStored (int64_t write)
{
	const bool first = !_has_entry;
	_entry_pending = false;
	_has_entry = true;
	_entry_index = write;
	_entry_time = _entry_pending_time;
	if (first && _preferred) { _owner->ringEntered(); }
}

bool
RingWriter::_logFull () const
{
	const double consumed = _consumed();
	AudioFeedEntry entry;
	int64_t next = 0;
	if (!findAudioFeedEntry(*_shared, consumed, &entry, &next)) { return false; }
	return _shared->log_count.load(std::memory_order_relaxed) - entry.slot >= AUDIO_FEED_LOG_SIZE - AUDIO_FEED_LOG_SPARE;
}

void
RingWriter::setChannels (int count, int64_t segment)
{
	if (count == _channels) { return; }
	if (_has_entry && !_entry_pending) { _startEntry(writtenTime(), segment); }
	_channels = count;
}

int64_t
RingWriter::writeSilence ()
{
	ensureChannels();
	return _write(nullptr, silenceRemaining());
}

int64_t
RingWriter::writePad ()
{
	ensureChannels();
	return _write(nullptr, padRemaining());
}

int64_t
RingWriter::_write (const float *const *source, int64_t count)
{
	if (!_live) { return 0; }
	count = std::min(count, freeFrames());
	if (count <= 0 || _channels <= 0) { return 0; }
	const bool append = _entry_pending || !_has_entry;
	if (append && _logFull()) { return 0; }

	const int64_t write = _shared->write_index.load(std::memory_order_relaxed);
	const int64_t capacity = _block->capacity;
	const int channels = std::min(_channels, _block->channels);
	std::atomic_thread_fence(std::memory_order_release);
	for (int c = 0; c < channels; c++) {
		std::atomic<float> *plane = _block->plane(c);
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
		if (append) { _storeEntry(write); }
		_shared->write_index.store(write + count, std::memory_order_relaxed);
	});
	if (append) { _entryStored(write); }
	_owner->ringWritten(_slot);
	return count;
}
