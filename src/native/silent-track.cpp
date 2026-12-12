#include "silent-track.h"
#include <algorithm>


bool
SilentTrack::enable (double, int, FileLock &)
{
	_enabled = true;
	return true;
}

bool
SilentTrack::complete ()
{
	if (_writer.silencePending()) { return false; }
	for (int s = 0; s < AudioFeedWriter::SLOTS; s++) {
		const RingWriter &ring = _writer.ring(s);
		if (ring.live() && ring.silenceRemaining() > 0) { return false; }
	}
	return true;
}

bool
SilentTrack::hasRoom ()
{
	if (!_writer.active()) { return false; }
	_writer.trackProgress();
	for (int s = 0; s < AudioFeedWriter::SLOTS; s++) {
		const RingWriter &ring = _writer.ring(s);
		if (!ring.live()) { continue; }
		const int64_t remaining = ring.silenceRemaining();
		if (ring.freeFrames() >= std::min<int64_t>(remaining, ring.capacity() / 4)) { return true; }
	}
	return false;
}

StepResult
SilentTrack::step (FileLock &)
{
	int64_t written = 0;
	for (int s = 0; s < AudioFeedWriter::SLOTS; s++) {
		RingWriter &ring = _writer.ring(s);
		if (ring.live()) { written += ring.writeSilence(); }
	}
	return written > 0 ? StepResult::Progress : StepResult::Blocked;
}

bool
SilentTrack::takeReaderChange (double *time)
{
	const bool seek = _writer.takeReaderChange(_timeline.segment_start, time);
	_writer.takeAdded();
	return seek;
}

TrackState
SilentTrack::state () const
{
	if (_host.file.failed()) { return TrackState::Failed; }
	return _writer.finished() ? TrackState::Ended : TrackState::Decoding;
}
