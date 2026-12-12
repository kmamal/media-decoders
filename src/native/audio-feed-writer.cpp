#include "audio-feed-writer.h"
#include <algorithm>


void
AudioFeedWriter::attach (AudioFeedStateRef feed, uint64_t file, bool silent, double time, int64_t segment, double duration)
{
	_feed = std::move(feed);
	_bind(&_feed->control, file, SLOTS);
	_silent = silent;
	for (int s = 0; s < SLOTS; s++) {
		_rings[s].bind(this, _control, &_feed->rings[s], s);
	}
	_primary.reset();
	_added = 0;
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
	for (RingWriter &ring : _rings) { ring.unbind(); }
	_feed.reset();
	return wake;
}

bool
AudioFeedWriter::_anyLive () const
{
	for (const RingWriter &ring : _rings) {
		if (ring.live()) { return true; }
	}
	return false;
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
		const RingWriter &ring = _rings[s];
		if (_slotUnchanged(s, ring.epoch(), ring.live())) { continue; }
		uint64_t epoch = 0;
		AudioFeedBlockRef block = feedAs<AudioFeedBlock>(_feed->block(s, &epoch));
		if (block && epoch != ring.epoch()) {
			adopt |= 1u << s;
			blocks[s] = std::move(block);
			epochs[s] = epoch;
			if (ring.live()) { drop |= 1u << s; }
		}
		else if (!block && ring.live()) { drop |= 1u << s; }
	}
	if (!adopt && !drop) { return false; }

	for (int s = 0; s < SLOTS; s++) {
		if (drop & (1u << s)) { _rings[s].drop(); }
	}
	const bool others = _anyLive();
	int keep = -1;
	if (!others) {
		const RingWriter *primary = _primary.ring();
		if (primary && primary->hasEntry()) { keep = _primary.slot(); }
		for (int s = 0; s < SLOTS && keep < 0; s++) {
			if (_rings[s].hasBlock() && _rings[s].hasEntry()) { keep = s; }
		}
	}
	bool seek = false;
	if (keep >= 0 && adopt) {
		seek = true;
		*time = _rings[keep].consumedTime(fallback);
	}
	for (int s = 0; s < SLOTS; s++) {
		RingWriter &ring = _rings[s];
		if (!ring.live() && ring.hasBlock() && (s != keep || adopt)) { ring.clear(); }
	}

	const RingWriter *ref = nullptr;
	if (others) {
		const RingWriter *primary = _primary.ring();
		if (primary && primary->live() && primary->hasEntry()) { ref = primary; }
		for (int s = 0; s < SLOTS && !ref; s++) {
			if (_rings[s].live() && _rings[s].hasEntry()) { ref = &_rings[s]; }
		}
	}
	double join_time = _base_time;
	const int64_t join_segment = _base_segment;
	double ref_written = -1;
	if (ref) {
		if (ref->consumedSegment() == _base_segment) { join_time = ref->consumedTime(fallback); }
		ref_written = ref->writtenTime();
	}

	for (int s = 0; s < SLOTS; s++) {
		if (!(adopt & (1u << s))) { continue; }
		RingWriter &ring = _rings[s];
		ring.adopt(std::move(blocks[s]), epochs[s], _silent, _base_silence_until);
		ring.join(join_time, join_segment);
		if (!_finished || seek) { continue; }
		ring.ensureChannels();
		ring.padUntil(ref_written);
		ring.writePad();
		ring.finish();
	}
	_added |= adopt;
	_primary.elect(_control);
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
	const RingWriter *ring = _primary.ring();
	if (!_attached || !ring || !ring->hasEntry()) { return -1; }
	return ring->consumedTime(fallback);
}

bool
AudioFeedWriter::active ()
{
	return _attached && !_finished && _anyLive();
}

double
AudioFeedWriter::consumedTime (double fallback)
{
	const RingWriter *ring = _primary.ring();
	if (!ring) { return fallback; }
	return ring->consumedTime(fallback);
}

int64_t
AudioFeedWriter::consumedSegment ()
{
	const RingWriter *primary = _primary.ring();
	if (!_attached || !primary) { return -1; }
	const int64_t segment = primary->consumedSegment();
	for (int s = 0; s < SLOTS; s++) {
		const RingWriter &ring = _rings[s];
		if (s == _primary.slot() || !ring.live() || !ring.hasEntry()) { continue; }
		if (ring.consumedSegment() != segment) { return -1; }
	}
	return segment;
}

void
AudioFeedWriter::silenceUntil (double time)
{
	_base_silence_until = time;
	for (RingWriter &ring : _rings) { ring.silenceUntil(time); }
}

bool
AudioFeedWriter::silencePending () const
{
	return _base_silence_until >= 0 && !_anyLive();
}

void
AudioFeedWriter::reset (double time, int64_t segment, bool drop, double duration)
{
	_base_time = time;
	_base_segment = segment;
	_base_silence_until = _silent ? duration : -1;
	_finished = false;
	_loop_ended = false;
	for (RingWriter &ring : _rings) { ring.reset(time, segment, drop, _base_silence_until); }
	_wakeReaders();
}

// The only place that moves write_index back, so it must not cut under a read in progress.
LoopCut
AudioFeedWriter::cutAtLoop (int64_t *segment)
{
	if (!_attached) { return LoopCut::None; }
	if (_finished) { return LoopCut::Pending; }
	RingWriter::Cut plans[SLOTS];
	bool any = false;
	int64_t last = 0;
	for (int s = 0; s < SLOTS; s++) {
		const RingWriter &ring = _rings[s];
		if (!ring.hasBlock()) { continue; }
		int64_t ring_segment = 0;
		if (ring.planCut(&plans[s], &ring_segment) == LoopCut::Pending) { return LoopCut::Pending; }
		last = any ? std::max(last, ring_segment) : ring_segment;
		any = true;
	}
	if (!any) { return LoopCut::Pending; }

	const auto store = [&] (bool restore) {
		for (int s = 0; s < SLOTS; s++) {
			if (_rings[s].hasBlock()) { _rings[s].storeCut(plans[s], restore); }
		}
	};
	store(false);
	// Pairs with the fence after _read sets reading. Waiting with the file's mutex held is safe, because readers never take it.
	std::atomic_thread_fence(std::memory_order_seq_cst);
	bool passed = false;
	for (int s = 0; s < SLOTS; s++) {
		if (_rings[s].hasBlock() && _rings[s].passedCut(plans[s])) { passed = true; }
	}
	if (passed) {
		store(true);
		return LoopCut::Pending;
	}
	_wakeReaders();

	_base_silence_until = -1;
	for (RingWriter &ring : _rings) { ring.silenceUntil(-1); }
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
	for (RingWriter &ring : _rings) { ring.reopen(); }
	_wakeReaders();
	_loop_ended = false;
	_finished = false;
}

void
AudioFeedWriter::finish ()
{
	for (RingWriter &ring : _rings) { ring.finish(); }
	_wakeReaders();
	_finished = true;
}

bool
AudioFeedWriter::finishFailed (const TrackFailure &failure)
{
	_writeFailure(failure);
	bool any = false;
	for (RingWriter &ring : _rings) {
		if (!ring.hasBlock()) { continue; }
		ring.ensureChannels();
		any = true;
	}
	if (!any) { return false; }
	finish();
	return true;
}
