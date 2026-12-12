#ifndef _MEDIA_DECODERS_FILE_DEMUXER_H_
#define _MEDIA_DECODERS_FILE_DEMUXER_H_

#include "file-lock.h"
#include "ffmpeg.h"
#include "media-input.h"
#include "timeline.h"
#include "track-set.h"
#include <mutex>

class FileDemuxer {
public:
	FileDemuxer (MediaInput &input, TrackSet &tracks, Timeline &timeline) : _input(input), _tracks(tracks), _timeline(timeline) {}
	void open () { _packet = allocPacket(); }
	void close () { _packet.reset(); }
	bool demuxed () const { return _demuxed; }
	int readOne (FileLock &lock);
	void seek (double target, FileLock &lock);

	bool failed () const { return _failed; }
	const TrackFailure &failure () const { return _failure; }
	void fail (const TrackFailure &failure);

private:
	MediaInput &_input;
	TrackSet &_tracks;
	Timeline &_timeline;
	PacketPtr _packet;
	bool _demuxed = false;
	bool _failed = false;
	TrackFailure _failure;
};

#endif // _MEDIA_DECODERS_FILE_DEMUXER_H_
