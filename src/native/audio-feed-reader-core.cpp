#include "audio-feed-reader-core.h"
#include <cmath>
#include <algorithm>
#include <vector>


AudioFeedPosition
audioFeedPosition (AudioFeedState *header, double lag)
{
	FeedControl &control = header->control;
	const int64_t requested = control.requested.load(std::memory_order_acquire);
	const bool pending = control.pending();

	bool has = false;
	AudioFeedEntry entry;
	int64_t end = -1;
	double heard = 0;
	for (;;) {
		int32_t primary = -1;
		seqRead(control.writer_seq, [&] () {
			primary = control.primary.load(std::memory_order_relaxed);
		});
		if (primary < 0) { return AudioFeedPosition(); }
		const AudioFeedRing &ring = header->rings[primary];
		double consumed = 0;
		seqRead(control.readers[primary].seq, [&] () {
			consumed = ring.stretching.load(std::memory_order_relaxed) != 0
				? ring.heard.load(std::memory_order_relaxed)
				: ring.consumed.load(std::memory_order_relaxed);
		});
		bool same = false;
		seqRead(control.writer_seq, [&] () {
			same = control.primary.load(std::memory_order_relaxed) == primary;
			end = ring.end_index.load(std::memory_order_relaxed);
			const int64_t write = ring.write_index.load(std::memory_order_relaxed);
			heard = std::min(consumed, static_cast<double>(write)) - lag;
			if (lag < 0) {
				const double start = static_cast<double>(ring.start_index.load(std::memory_order_relaxed));
				heard = std::min(std::max(consumed, start) - lag, static_cast<double>(write));
			}
			int64_t next = 0;
			AudioFeedEntry current;
			has = findAudioFeedEntry(ring, consumed, &current, &next);
			if (has) {
				double lookup = heard;
				if (end >= 0 && heard >= static_cast<double>(end)) {
					const bool empty = write == end && current.index == end;
					lookup = empty ? static_cast<double>(end) : static_cast<double>(end) - 0.5;
				}
				has = findAudioFeedEntry(ring, lookup, &entry, &next);
			}
		});
		if (same) { break; }
	}

	AudioFeedPosition result;
	if (!has) { return result; }
	// This may run on any thread, so it can see a cutAtLoop that is about to be undone because consumed passed it; cutAtLoop runs only inside a request.
	if (pending || control.requested.load(std::memory_order_acquire) != requested) { end = -1; }

	double time = entry.time;
	if (heard > static_cast<double>(entry.index) && entry.rate > 0) {
		time += (heard - static_cast<double>(entry.index)) / entry.rate;
	}
	result.has = true;
	result.file = entry.file;
	result.generation = entry.generation;
	result.segment = entry.segment;
	result.time = time;
	result.ended = end >= 0 && heard >= static_cast<double>(end) - 1e-6;
	return result;
}


void
AudioFeedReaderCore::start (int rate, int channels, bool fixed, int64_t frames, bool preferred, std::function<void ()> wake)
{
	_rate = rate;
	_block = std::make_shared<AudioFeedBlock>(channels, fixed, rate, frames);
	_stretcher.configure(rate, channels);
	_stretching = false;
	_begin(std::move(wake), _block, preferred, [&] () {
		_ring().stretching.store(0, std::memory_order_relaxed);
	});
}

void
AudioFeedReaderCore::close ()
{
	if (!_end()) { return; }
	_stretcher.reset();
	_stretching = false;
	_block.reset();
	_unclaim();
}

// ended and _readState run on the reader's thread, which can't pass a loop cut while it isn't reading, so ignoring end_index while a request is pending is enough.
bool
AudioFeedReaderCore::ended () const
{
	if (!_open || _stretcher.pending()) { return false; }
	AudioFeedState *header = _header;
	const AudioFeedRing &ring = _ring();
	if (header->control.pending()) { return false; }
	const double consumed = ring.consumed.load(std::memory_order_relaxed);
	int64_t end = -1;
	bool attached = false;
	seqRead(header->control.writer_seq, [&] () {
		end = ring.end_index.load(std::memory_order_relaxed);
		attached = header->control.attached.load(std::memory_order_relaxed) != 0;
	});
	return attached && end >= 0 && consumed >= static_cast<double>(end) - 1e-9;
}

double
AudioFeedReaderCore::_skipToStart ()
{
	AudioFeedState *header = _header;
	AudioFeedRing &ring = _ring();
	const double consumed = ring.consumed.load(std::memory_order_relaxed);
	int64_t start = 0;
	seqRead(header->control.writer_seq, [&] () {
		start = ring.start_index.load(std::memory_order_relaxed);
	});
	if (consumed >= static_cast<double>(start)) { return consumed; }
	const double position = static_cast<double>(start);
	seqWrite(_reader().seq, [&] () {
		ring.consumed.store(position, std::memory_order_relaxed);
	});
	_wakeWriter();
	return position;
}

struct ReadState {
	bool attached = false;
	bool has = false;
	AudioFeedEntry entry;
	int64_t next = 0;
	int64_t write = 0;
	int64_t end = -1;
	double limit = 0;
	bool hard = false;
	bool at_entry = false;
};

static void
_readState (const FeedControl &control, const AudioFeedRing &ring, double position, uint64_t epoch, ReadState *state)
{
	const bool pending = control.pending();
	seqRead(control.writer_seq, [&] () {
		state->attached = control.attached.load(std::memory_order_relaxed) != 0;
		state->write = ring.write_index.load(std::memory_order_relaxed);
		state->end = ring.end_index.load(std::memory_order_relaxed);
		state->has = findAudioFeedEntry(ring, position, &state->entry, &state->next);
	});
	if (state->has && state->entry.epoch != epoch) { state->has = false; }
	double limit = static_cast<double>(state->write);
	state->hard = false;
	state->at_entry = false;
	if (pending) { state->end = -1; }
	if (state->end >= 0 && static_cast<double>(state->end) <= limit) {
		limit = static_cast<double>(state->end);
		state->hard = true;
	}
	if (state->has && static_cast<double>(state->next) <= limit) {
		state->at_entry = state->end < 0 || state->next < state->end;
		limit = static_cast<double>(state->next);
		state->hard = true;
	}
	state->limit = limit;
}

void
AudioFeedReaderCore::_storeHeard (bool stretching)
{
	AudioFeedRing &ring = _ring();
	const double heard = ring.consumed.load(std::memory_order_relaxed) - _stretcher.held();
	seqWrite(_reader().seq, [&] () {
		ring.stretching.store(stretching ? 1 : 0, std::memory_order_relaxed);
		ring.heard.store(heard, std::memory_order_relaxed);
	});
	_stretching = stretching;
}

size_t
AudioFeedReaderCore::read (float **out, uint32_t plane_count, size_t frames, double rate, double gain, bool preserve_pitch)
{
	const double gain_from = std::isnan(_gain) ? gain : _gain;
	_gain = gain;
	AudioFeedReadInfo info;
	const bool stretch = _open && preserve_pitch && rate != 1;
	if (!stretch && !_stretcher.pending()) {
		if (_stretching) { _storeHeard(false); }
		return _read(out, plane_count, 1, frames, rate, gain_from, gain, -1, true, &info);
	}

	size_t written = 0;
	if (stretch) {
		const uint32_t channels = static_cast<uint32_t>(_block->channels);
		written = _stretcher.process(out, plane_count, frames, rate, [&] (float **planes, size_t count) {
			AudioFeedReadInfo pulled;
			return _read(planes, channels, 1, count, 1, 1, 1, -1, true, &pulled);
		});
		_storeHeard(_stretcher.pending());
	}
	else {
		written = _stretcher.drain(out, plane_count, frames);
		_storeHeard(_stretcher.pending());
		if (written < frames && !_stretcher.pending()) {
			std::vector<float *> rest(plane_count);
			for (uint32_t c = 0; c < plane_count; c++) { rest[c] = out[c] + written; }
			written += _read(rest.data(), plane_count, 1, frames - written, rate, 1, 1, -1, true, &info);
		}
	}

	for (uint32_t c = 0; c < plane_count; c++) { std::fill(out[c] + written, out[c] + frames, 0.0f); }
	if (gain_from != 1 || gain != 1) {
		const double step = frames > 0 ? (gain - gain_from) / static_cast<double>(frames) : 0;
		for (uint32_t c = 0; c < plane_count; c++) {
			for (size_t i = 0; i < written; i++) { out[c][i] *= static_cast<float>(gain_from + step * static_cast<double>(i + 1)); }
		}
	}
	return written;
}

size_t
AudioFeedReaderCore::readBlock (float **out, uint32_t plane_count, size_t stride, size_t frames, int64_t expected, AudioFeedReadInfo *info)
{
	return _read(out, plane_count, stride, frames, 1, 1, 1, expected, false, info);
}

size_t
AudioFeedReaderCore::_read (float **out, uint32_t plane_count, size_t stride, size_t frames, double rate, double gain_from, double gain_to, int64_t expected, bool span, AudioFeedReadInfo *info)
{
	const bool unity = gain_from == 1 && gain_to == 1;
	const double gain_step = frames > 0 ? (gain_to - gain_from) / static_cast<double>(frames) : 0;
	const auto gain = [&] (size_t i) { return static_cast<float>(gain_from + gain_step * static_cast<double>(i + 1)); };
	const auto fill = [&] (uint32_t c, size_t from) {
		if (stride == 1) {
			std::fill(out[c] + from, out[c] + frames, 0.0f);
			return;
		}
		for (size_t i = from; i < frames; i++) { out[c][i * stride] = 0.0f; }
	};

	if (!_open) {
		for (uint32_t c = 0; c < plane_count; c++) { fill(c, 0); }
		return 0;
	}

	AudioFeedState *header = _header;
	AudioFeedRing &ring = _ring();
	// Keeps cutAtLoop from moving write_index back until consumed is stored.
	ring.reading.store(1, std::memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_seq_cst);
	const AudioFeedReadInfo initial = *info;
	double start_position = 0;
	double position = 0;
	ReadState state;
	size_t written = 0;
	int channels = 0;
	uint32_t used = 0;
	const int64_t capacity = _block->capacity;
	for (;;) {
		start_position = _skipToStart();
		position = start_position;

		_readState(header->control, ring, position, _epoch, &state);

		written = 0;
		channels = state.has ? state.entry.channels : 0;
		_channels = channels;
		used = std::min<uint32_t>(plane_count, static_cast<uint32_t>(std::max(0, channels)));
		if (state.has) {
			info->timestamp = state.entry.time + (position - static_cast<double>(state.entry.index)) / _rate;
			info->segment = state.entry.segment;
			info->entry = state.entry.slot;
		}
		const bool blocked = expected >= 0 && state.has && state.entry.slot != expected;

		const bool readable = !blocked && state.attached && state.has;
		while (readable && written < frames && state.limit > position) {
			if (rate == 1 && position == std::floor(position)) {
				const int64_t first = static_cast<int64_t>(position);
				const int64_t count = std::min<int64_t>(static_cast<int64_t>(frames - written), static_cast<int64_t>(state.limit) - first);
				for (uint32_t c = 0; c < used; c++) {
					const std::atomic<float> *source = _block->plane(static_cast<int>(c));
					int64_t done = 0;
					while (done < count) {
						const int64_t at = (first + done) % capacity;
						const int64_t run = std::min(count - done, capacity - at);
						const size_t offset = written + static_cast<size_t>(done);
						for (int64_t i = 0; i < run; i++) {
							const size_t k = offset + static_cast<size_t>(i);
							const float sample = source[at + i].load(std::memory_order_relaxed);
							out[c][k * stride] = unity ? sample : sample * gain(k);
						}
						done += run;
					}
				}
				written += static_cast<size_t>(std::max<int64_t>(0, count));
				position += static_cast<double>(std::max<int64_t>(0, count));
			}
			else {
				const double limit = state.limit;
				const int64_t last = static_cast<int64_t>(std::ceil(limit)) - 1;
				size_t step = 0;
				for (; written < frames; written++, step++) {
					const double p = position + static_cast<double>(step) * rate;
					const int64_t index = static_cast<int64_t>(std::floor(p));
					if (index > last) { break; }
					const double fraction = p - static_cast<double>(index);
					const bool interpolate = fraction > 0 && index + 1 <= last;
					if (fraction > 0 && !interpolate && !state.hard) { break; }
					const int64_t at = index % capacity;
					const int64_t at_next = (index + 1) % capacity;
					for (uint32_t c = 0; c < used; c++) {
						const std::atomic<float> *source = _block->plane(static_cast<int>(c));
						const float a = source[at].load(std::memory_order_relaxed);
						const float sample = interpolate
							? static_cast<float>(a + (source[at_next].load(std::memory_order_relaxed) - a) * fraction)
							: a;
						out[c][written * stride] = unity ? sample : sample * gain(written);
					}
				}
				position = std::min(limit, position + static_cast<double>(step) * rate);
			}

			if (!span || !state.at_entry || position < state.limit) { break; }
			ReadState next;
			_readState(header->control, ring, position, _epoch, &next);
			if (!next.attached || !next.has || next.entry.channels != channels) { break; }
			state = next;
		}

		// Pairs with the release fence in RingWriter::_write: if the start moved past this block, the writer may have overwritten it.
		std::atomic_thread_fence(std::memory_order_acquire);
		if (static_cast<double>(ring.start_index.load(std::memory_order_relaxed)) <= start_position) { break; }
		*info = initial;
	}

	for (uint32_t c = 0; c < plane_count; c++) { fill(c, c < used ? written : 0); }

	const bool starved = state.attached && written < frames && position >= static_cast<double>(state.write) && (state.end < 0 || position < static_cast<double>(state.end));
	if (position != start_position || starved) {
		seqWrite(_reader().seq, [&] () {
			ring.consumed.store(position, std::memory_order_relaxed);
			if (starved) { ring.starved.store(ring.starved.load(std::memory_order_relaxed) + static_cast<double>(frames - written) * rate, std::memory_order_relaxed); }
		});
	}
	ring.reading.store(0, std::memory_order_release);

	const int64_t used_frames = state.write - static_cast<int64_t>(std::floor(position));
	if (capacity - used_frames >= capacity / 2) { _wakeWriter(); }

	return written;
}

bool
AudioFeedReaderCore::ready (double frames, double rate, bool preserve_pitch)
{
	if (!_open) { return true; }
	const bool stretch = preserve_pitch && rate != 1;
	const size_t deficit = stretch ? _stretcher.deficit(static_cast<size_t>(std::ceil(frames)), rate) : 0;
	if (stretch && deficit == 0) { return true; }

	AudioFeedState *header = _header;
	const AudioFeedRing &ring = _ring();
	const double position = _skipToStart();

	ReadState state;
	_readState(header->control, ring, position, _epoch, &state);
	if (!state.attached) { return true; }
	if (!state.has) { return state.end >= 0 && position >= static_cast<double>(state.end) - 1e-9; }

	const double needed = std::min(
		stretch
			? static_cast<double>(deficit) + (position == std::floor(position) ? 0 : 1)
			: (frames - 1) * rate + (rate == 1 && position == std::floor(position) ? 1 : 2),
		static_cast<double>(_block->capacity / 2));
	const int channels = state.entry.channels;
	const int64_t first_slot = state.entry.slot;
	double available = 0;
	double at = position;
	for (;;) {
		available += std::max(0.0, state.limit - at);
		if (available >= needed) { return true; }
		if (!state.at_entry) { break; }
		at = state.limit;
		ReadState next;
		_readState(header->control, ring, at, _epoch, &next);
		if (!next.attached || !next.has || next.entry.channels != channels) { return true; }
		state = next;
	}
	if (state.hard) { return true; }
	const int64_t count = ring.log_count.load(std::memory_order_relaxed);
	return count - first_slot >= AUDIO_FEED_LOG_SIZE - AUDIO_FEED_LOG_SPARE;
}
