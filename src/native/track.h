#ifndef _MEDIA_DECODERS_TRACK_H_
#define _MEDIA_DECODERS_TRACK_H_

#include "ffmpeg.h"
#include "feed-link.h"
#include <deque>
#include <mutex>
#include <string>

enum class TrackState {
	Idle,
	Decoding,
	Flushing,
	Drained,
	Ended,
	Failed,
};

enum class StepResult {
	Progress,
	NeedPackets,
	Blocked,
	Interrupted,
};

struct TrackFailure {
	int code = 0;
	std::string message;
};

class TrackHost {
public:
	virtual void reportError (int code, const std::string &message, bool fatal, int track) = 0;
	virtual bool demuxEnded () const = 0;
	virtual bool fileFailed () const = 0;
	virtual const TrackFailure &fileFailure () const = 0;
	virtual int64_t currentSegment () const = 0;
	virtual double segmentStart () const = 0;
	virtual double startTime () const = 0;
	virtual double duration () const = 0;
	virtual bool videoEnabled () const = 0;
	virtual bool requestsPending () const = 0;
	virtual bool closing () const = 0;
	virtual void retire (AVCodecContext *ctx) = 0;
	virtual std::mutex &trackMutex () = 0;
	virtual void wakeFile () = 0;

protected:
	~TrackHost () = default;
};

// Every method is called with the file's mutex held.
class Track {
public:
	explicit Track (TrackHost &host) : _host(host) {}
	virtual ~Track () = default;

	virtual FeedLink *link () { return nullptr; }
	FeedLink *attachedLink ();
	virtual bool demuxes () const { return false; }
	virtual bool enable (double segment_start, int threads, std::unique_lock<std::mutex> &lock) = 0;
	virtual void disable () = 0;
	virtual bool complete () = 0;
	virtual bool hasRoom () = 0;
	// Entered only when the file is not closing and no request is pending.
	virtual StepResult step (std::unique_lock<std::mutex> &lock) = 0;
	virtual bool failed () const = 0;
	virtual bool ended () const = 0;
	virtual const TrackFailure &failure () const { return _host.fileFailure(); }

	virtual double position () { return -1; }
	virtual bool takeReaderChange (double *) { return false; }

	bool enabled () const { return _enabled; }

protected:
	TrackHost &_host;
	bool _enabled = false;
};

class AudioPlayback {
public:
	virtual Track &track () = 0;
	virtual bool canKeepPlaying () = 0;
	virtual double keepPlaying () { return -1; }
	virtual double preroll () const { return 0; }
	virtual void resumeLoop () = 0;
	virtual LoopCut cutAtLoop (int64_t *segment) = 0;
	virtual double stallDelay () const = 0;

protected:
	~AudioPlayback () = default;
};

class StreamTrack : public Track {
public:
	StreamTrack (TrackHost &host, int index, AVStream *stream);
	~StreamTrack () override;

	bool demuxes () const override { return true; }
	bool enable (double segment_start, int threads, std::unique_lock<std::mutex> &lock) override;
	void disable () override;
	bool complete () override { return drained(); }
	bool hasRoom () override { return false; }
	StepResult step (std::unique_lock<std::mutex> &) override { return StepResult::Blocked; }
	bool failed () const override { return _state == TrackState::Failed; }
	bool ended () const override { return _state == TrackState::Ended || _state == TrackState::Failed; }
	const TrackFailure &failure () const override { return _failure.code != 0 ? _failure : _host.fileFailure(); }

	virtual void clear (bool keep_ready);
	virtual void restart (double time, bool keep_ready);
	virtual void queue (AVPacket *packet);
	virtual bool canSeekForward (double, int64_t) { return false; }
	virtual void seekForward (double, int64_t) {}
	void finish ();
	void reopen ();
	void fail (int code, const std::string &message);

	bool drained () const { return _state == TrackState::Drained || _state == TrackState::Ended || _state == TrackState::Failed; }
	int64_t queuedBytes () const { return _queued_bytes; }

	const int index;
	AVStream *const stream;
	const AVMediaType type;

protected:
	virtual int _openCodec (std::unique_lock<std::mutex> &) { return AVERROR_DECODER_NOT_FOUND; }
	virtual void _opened () {}
	void _cut ();
	void _setDrained ();

	TrackState _state = TrackState::Idle;
	int _threads = 0;
	int64_t _packets_sent = 0;
	std::deque<AVPacket *> _packets;
	int64_t _queued_bytes = 0;

	double _segment_start = 0;
	bool _first_in_segment = true;
	TrackFailure _failure;
};

#endif // _MEDIA_DECODERS_TRACK_H_
