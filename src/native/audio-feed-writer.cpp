#include "audio-feed-writer.h"
#include "time-epsilon.h"
#include <cmath>
#include <algorithm>


void
AudioFeedWriter::attach (AudioFeedStateRef feed, uint64_t file, bool silent, double time, int64_t segment, double duration)
{
	_feed = std::move(feed);
	_bind(&_feed->control, file);
	_silent = silent;
	_block.reset();
	_ring_rate = 0;
	_channels = silent ? 1 : 0;
	_has_entry = false;
	reset(time, segment, true, duration);
	_publishAttach([] () {});
}

bool
AudioFeedWriter::detach (bool owned)
{
	const bool wake = FeedLink::detach(owned);
	_block.reset();
	_feed.reset();
	return wake;
}

// The only place that moves write_index back, so it must not cut under a read in progress.
LoopCut
AudioFeedWriter::cutAtLoop (int64_t *segment)
{
	if (!_attached) { return LoopCut::None; }
	if (_loop_boundary < 0 || _finished) { return LoopCut::Pending; }
	AudioFeedState *header = _feed.get();
	double consumed = 0;
	seqRead(header->control.reader_seq, [&] () {
		consumed = header->consumed.load(std::memory_order_relaxed);
	});
	consumed = std::max(consumed, static_cast<double>(header->start_index.load(std::memory_order_relaxed)));
	if (consumed >= static_cast<double>(_loop_boundary)) { return LoopCut::Pending; }
	int64_t boundary = _loop_boundary;
	const int64_t count = header->log_count.load(std::memory_order_relaxed);
	const int64_t oldest = std::max<int64_t>(0, count - AUDIO_FEED_LOG_SIZE);
	for (int64_t k = oldest + 1; k < count; k++) {
		const AudioFeedLogEntry &entry = header->log[k % AUDIO_FEED_LOG_SIZE];
		const int64_t index = entry.index.load(std::memory_order_relaxed);
		if (static_cast<double>(index) <= consumed || index >= boundary) { continue; }
		const int64_t previous = header->log[(k - 1) % AUDIO_FEED_LOG_SIZE].segment.load(std::memory_order_relaxed);
		if (entry.segment.load(std::memory_order_relaxed) != previous) {
			boundary = index;
			break;
		}
	}
	int64_t cut = count;
	for (int64_t k = oldest; k < count; k++) {
		if (header->log[k % AUDIO_FEED_LOG_SIZE].index.load(std::memory_order_relaxed) >= boundary) {
			cut = k;
			break;
		}
	}
	if (cut <= oldest) { return LoopCut::Pending; }
	*segment = header->log[(cut - 1) % AUDIO_FEED_LOG_SIZE].segment.load(std::memory_order_relaxed);

	const int64_t write = header->write_index.load(std::memory_order_relaxed);
	const int64_t end = header->end_index.load(std::memory_order_relaxed);
	seqWrite(header->control.writer_seq, [&] () {
		header->log_count.store(cut, std::memory_order_relaxed);
		header->write_index.store(boundary, std::memory_order_relaxed);
		header->end_index.store(boundary, std::memory_order_relaxed);
	});
	// Pairs with the fence after _read sets reading. Waiting with the file's mutex held is safe, because readers never take it.
	std::atomic_thread_fence(std::memory_order_seq_cst);
	while (header->reading.load(std::memory_order_acquire)) { std::this_thread::yield(); }
	if (_consumed() > static_cast<double>(boundary)) {
		seqWrite(header->control.writer_seq, [&] () {
			header->log_count.store(count, std::memory_order_relaxed);
			header->write_index.store(write, std::memory_order_relaxed);
			header->end_index.store(end, std::memory_order_relaxed);
		});
		return LoopCut::Pending;
	}
	_wakeReader();

	_silence_until = -1;
	_loop_ended = true;
	_finished = true;
	return LoopCut::Cut;
}

void
AudioFeedWriter::resumeLoop ()
{
	if (!_attached || !_loop_ended) { return; }
	_publishEnd(-1);
	_loop_ended = false;
	_finished = false;
}

void
AudioFeedWriter::reopen ()
{
	if (!_finished) { return; }
	_publishEnd(-1);
	_loop_ended = false;
	_finished = false;
}

bool
AudioFeedWriter::active ()
{
	if (!_attached || _finished || _ring_rate <= 0) { return false; }
	return _readerCurrent();
}

bool
AudioFeedWriter::takeReaderChange (double fallback, double *time)
{
	if (!readerChanged()) { return false; }
	uint64_t epoch = 0;
	AudioFeedBlockRef block = feedAs<AudioFeedBlock>(_feed->block(&epoch));
	if (!block || epoch == _epoch) { return false; }
	const bool changed = _block && _has_entry;
	_block = std::move(block);
	_epoch = epoch;
	_ring_rate = _block->rate;
	if (_silent) { _channels = _silentChannels(); }
	if (!changed) { return false; }
	*time = consumedTime(fallback);
	return true;
}

double
AudioFeedWriter::position (double fallback)
{
	if (!_attached || !_has_entry) { return -1; }
	return consumedTime(fallback);
}

int
AudioFeedWriter::outputChannels (int source) const
{
	if (!_block) { return source; }
	return _block->fixed ? _block->channels : std::min(source, _block->channels);
}

int64_t
AudioFeedWriter::freeFrames ()
{
	if (!_block) { return 0; }
	const int64_t capacity = _block->capacity;
	AudioFeedState *header = _feed.get();
	const double consumed = _consumed();
	const int64_t write = header->write_index.load(std::memory_order_relaxed);
	const int64_t used = write - static_cast<int64_t>(std::floor(consumed));
	return std::clamp<int64_t>(capacity - used, 0, capacity);
}

double
AudioFeedWriter::_writtenTime ()
{
	if (_entry_pending || !_has_entry) { return _entry_pending_time; }
	const int64_t write = _feed->write_index.load(std::memory_order_relaxed);
	return _entry_time + static_cast<double>(write - _entry_index) / _ring_rate;
}

// Counting from start_index too reuses dropped sound right away, which is safe because _read discards a block whose start moved under it.
double
AudioFeedWriter::_consumed ()
{
	AudioFeedState *header = _feed.get();
	double consumed = 0;
	seqRead(header->control.reader_seq, [&] () {
		consumed = header->consumed.load(std::memory_order_relaxed);
	});
	return std::max(consumed, static_cast<double>(header->start_index.load(std::memory_order_relaxed)));
}

double
AudioFeedWriter::consumedTime (double fallback)
{
	AudioFeedState *header = _feed.get();
	const double consumed = _consumed();
	if (_entry_pending && consumed >= static_cast<double>(header->write_index.load(std::memory_order_relaxed))) { return _entry_pending_time; }
	AudioFeedEntry entry;
	int64_t next = 0;
	if (!findAudioFeedEntry(header, consumed, &entry, &next) || entry.rate <= 0) { return fallback; }
	const double offset = std::max(0.0, consumed - static_cast<double>(entry.index));
	return std::max(0.0, entry.time + offset / entry.rate);
}

int64_t
AudioFeedWriter::consumedSegment ()
{
	if (!_attached) { return -1; }
	AudioFeedState *header = _feed.get();
	const double consumed = _consumed();
	if (_entry_pending && consumed >= static_cast<double>(header->write_index.load(std::memory_order_relaxed))) { return _entry_segment; }
	AudioFeedEntry entry;
	int64_t next = 0;
	if (!findAudioFeedEntry(header, consumed, &entry, &next)) { return -1; }
	return entry.segment;
}

int64_t
AudioFeedWriter::silenceRemaining ()
{
	if (_silence_until < 0) { return 0; }
	const double remaining = _silence_until - _writtenTime();
	if (remaining <= TIME_EPSILON) { return 0; }
	if (_ring_rate <= 0) { return 1; }
	return std::max<int64_t>(0, std::llround(remaining * _ring_rate));
}

void
AudioFeedWriter::reset (double time, int64_t segment, bool drop, double duration)
{
	AudioFeedState *header = _feed.get();
	_entry_pending = true;
	_entry_pending_time = time;
	_entry_segment = segment;
	_silence_until = _silent ? duration : -1;
	_finished = false;
	_loop_ended = false;

	const int64_t write = header->write_index.load(std::memory_order_relaxed);
	_loop_boundary = drop ? -1 : write;
	seqWrite(header->control.writer_seq, [&] () {
		if (drop) { header->start_index.store(write, std::memory_order_relaxed); }
		header->end_index.store(-1, std::memory_order_relaxed);
	});
	_wakeReader();
}

void
AudioFeedWriter::_publishEnd (int64_t index)
{
	AudioFeedState *header = _feed.get();
	seqWrite(header->control.writer_seq, [&] () {
		header->end_index.store(index, std::memory_order_relaxed);
	});
	_wakeReader();
}

void
AudioFeedWriter::finish ()
{
	AudioFeedState *header = _feed.get();
	const int64_t write = header->write_index.load(std::memory_order_relaxed);
	const bool append = _entry_pending && _ring_rate > 0 && _channels > 0;
	seqWrite(header->control.writer_seq, [&] () {
		if (append) { _storeEntry(write); }
		header->end_index.store(write, std::memory_order_relaxed);
	});
	if (append) { _entryStored(write); }
	_wakeReader();
	_finished = true;
}

bool
AudioFeedWriter::finishFailed (int code, const std::string &message)
{
	_writeFailure(code, message);
	if (_ring_rate <= 0) { return false; }
	if (_channels <= 0) { _channels = _silentChannels(); }
	finish();
	return true;
}

void
AudioFeedWriter::_storeEntry (int64_t write)
{
	AudioFeedState *header = _feed.get();
	const int64_t slot = header->log_count.load(std::memory_order_relaxed);
	AudioFeedLogEntry &entry = header->log[slot % AUDIO_FEED_LOG_SIZE];
	entry.index.store(write, std::memory_order_relaxed);
	entry.time.store(_entry_pending_time, std::memory_order_relaxed);
	entry.generation.store(_generation, std::memory_order_relaxed);
	entry.segment.store(_entry_segment, std::memory_order_relaxed);
	entry.rate.store(_ring_rate, std::memory_order_relaxed);
	entry.channels.store(_channels, std::memory_order_relaxed);
	entry.epoch.store(_epoch, std::memory_order_relaxed);
	entry.file.store(_file, std::memory_order_relaxed);
	header->log_count.store(slot + 1, std::memory_order_relaxed);
}

void
AudioFeedWriter::_entryStored (int64_t write)
{
	_entry_pending = false;
	_has_entry = true;
	_entry_index = write;
	_entry_time = _entry_pending_time;
}

bool
AudioFeedWriter::_logFull ()
{
	AudioFeedState *header = _feed.get();
	double consumed = 0;
	seqRead(header->control.reader_seq, [&] () {
		consumed = header->consumed.load(std::memory_order_relaxed);
	});
	consumed = std::max(consumed, static_cast<double>(header->start_index.load(std::memory_order_relaxed)));
	AudioFeedEntry entry;
	int64_t next = 0;
	if (!findAudioFeedEntry(header, consumed, &entry, &next)) { return false; }
	return header->log_count.load(std::memory_order_relaxed) - entry.slot >= AUDIO_FEED_LOG_SIZE - AUDIO_FEED_LOG_SPARE;
}

void
AudioFeedWriter::setChannels (int count, int64_t segment)
{
	if (count == _channels) { return; }
	if (_has_entry && !_entry_pending) {
		_entry_pending_time = _writtenTime();
		_entry_pending = true;
		_entry_segment = segment;
	}
	_channels = count;
}

int64_t
AudioFeedWriter::write (const float *const *source, int64_t count)
{
	AudioFeedState *header = _feed.get();
	count = std::min(count, freeFrames());
	if (count <= 0 || _channels <= 0) { return 0; }
	const bool append = _entry_pending || !_has_entry;
	if (append && _logFull()) { return 0; }

	const int64_t write = header->write_index.load(std::memory_order_relaxed);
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

	seqWrite(header->control.writer_seq, [&] () {
		if (append) { _storeEntry(write); }
		header->write_index.store(write + count, std::memory_order_relaxed);
	});
	if (append) { _entryStored(write); }
	_wakeReader();
	return count;
}

int64_t
AudioFeedWriter::writeSilence ()
{
	if (_channels <= 0) { _channels = _silentChannels(); }
	return write(nullptr, silenceRemaining());
}
