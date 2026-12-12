#ifndef _MEDIA_DECODERS_TRACK_HOST_H_
#define _MEDIA_DECODERS_TRACK_HOST_H_

#include "ffmpeg.h"
#include "feed-link.h"
#include "timeline.h"
#include <string>

class TrackEvents {
public:
	virtual void reportError (int code, const std::string &message, bool fatal, int track) = 0;
	virtual void retire (CodecContextPtr ctx) = 0;

protected:
	~TrackEvents () = default;
};

class FileView {
public:
	virtual const Timeline &timeline () const = 0;
	virtual bool failed () const = 0;
	virtual const TrackFailure &failure () const = 0;
	virtual bool videoEnabled () const = 0;

protected:
	~FileView () = default;
};

class StopCheck {
public:
	virtual bool closing () const = 0;
	virtual bool requestsPending () const = 0;
	bool shouldStop () const { return closing() || requestsPending(); }

protected:
	~StopCheck () = default;
};

struct TrackHost {
	TrackEvents &events;
	const FileView &file;
	const StopCheck &stop;
};

#endif // _MEDIA_DECODERS_TRACK_HOST_H_
