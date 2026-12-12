#include "audio-primary.h"
#include <algorithm>


void
AudioPrimary::reset ()
{
	_slot = -1;
	_epoch = 0;
	_hungry = false;
	_progress_time.reset();
}

RingWriter *
AudioPrimary::ring ()
{
	if (_slot < 0 || !_rings[_slot].hasBlock()) { return nullptr; }
	return &_rings[_slot];
}

void
AudioPrimary::elect (FeedControl *control)
{
	int best = -1;
	for (int s = 0; s < SLOTS; s++) {
		const RingWriter &ring = _rings[s];
		if (!ring.live() || ring.stalled() || !ring.preferred() || !ring.hasEntry()) { continue; }
		if (best < 0 || ring.epoch() < _rings[best].epoch()) { best = s; }
	}
	if (best < 0) {
		for (int s = 0; s < SLOTS; s++) {
			const RingWriter &ring = _rings[s];
			if (ring.live() && !ring.stalled() && (best < 0 || ring.epoch() < _rings[best].epoch())) { best = s; }
		}
	}
	for (int s = 0; s < SLOTS && best < 0; s++) {
		if (_rings[s].live()) { best = s; }
	}
	for (int s = 0; s < SLOTS && best < 0; s++) {
		if (_rings[s].hasBlock()) { best = s; }
	}
	const uint64_t epoch = best >= 0 ? _rings[best].epoch() : 0;
	if (best == _slot && epoch == _epoch) { return; }
	_slot = best;
	_epoch = epoch;
	seqWrite(control->writer_seq, [&] () {
		control->primary.store(best, std::memory_order_relaxed);
		control->primary_epoch.store(epoch, std::memory_order_relaxed);
	});
}

void
AudioPrimary::trackProgress (FeedControl *control)
{
	const auto now = std::chrono::steady_clock::now();
	const double elapsed = _progress_time ? std::chrono::duration<double>(now - *_progress_time).count() : 0;
	_progress_time = now;
	RingWriter::Progress progress[SLOTS];
	double most = 0;
	bool hungry = false;
	for (int s = 0; s < SLOTS; s++) {
		progress[s] = _rings[s].sampleProgress();
		most = std::max(most, progress[s].played);
		if (progress[s].waiting) { hungry = true; }
	}
	const double idle = _hungry ? elapsed : std::min(most, elapsed);
	_hungry = hungry;
	bool changed = false;
	for (int s = 0; s < SLOTS; s++) {
		if (_rings[s].updateStall(progress[s].progressed, idle)) { changed = true; }
	}
	if (changed) { elect(control); }
}

double
AudioPrimary::stallDelay () const
{
	if (!_hungry) { return -1; }
	double delay = -1;
	for (const RingWriter &ring : _rings) {
		const double remaining = ring.stallRemaining();
		if (remaining < 0) { continue; }
		if (delay < 0 || remaining < delay) { delay = remaining; }
	}
	return delay;
}
