#include "file-demuxer.h"


int
FileDemuxer::readOne (FileLock &lock)
{
	const int error = lock.unlocked([this] () { return av_read_frame(_input.format, _packet.get()); });
	if (error < 0) {
		_timeline.demux_eof = true;
		return error;
	}
	_demuxed = true;
	const StreamRef *stream = _tracks.stream(_packet->stream_index);
	if (!stream) {
		av_packet_unref(_packet.get());
		return 0;
	}
	visitTrack(*stream, [this] (auto &track) {
		if (!track.enabled() || track.drained()) {
			av_packet_unref(_packet.get());
			return;
		}
		PacketPtr packet = allocPacket();
		av_packet_move_ref(packet.get(), _packet.get());
		track.queue(std::move(packet));
	});
	return 0;
}

void
FileDemuxer::fail (const TrackFailure &failure)
{
	_failed = true;
	_failure = failure;
}

void
FileDemuxer::seek (double target, FileLock &lock)
{
	lock.unlocked([this, target] () { _input.seek(target); });

	_timeline.demux_eof = _failed;
	_demuxed = false;
}
