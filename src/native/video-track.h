#ifndef _MEDIA_DECODERS_VIDEO_TRACK_H_
#define _MEDIA_DECODERS_VIDEO_TRACK_H_

#include "file-lock.h"
#include "track.h"
#include "video-output.h"
#include "video-feed-writer.h"
#include <functional>

struct VideoParams {
	AVRational time_base = { 0, 1 };
	double frame_duration = 0;
	bool in_order = false;
	bool full_range = false;
	AVColorSpace colorspace = AVCOL_SPC_UNSPECIFIED;
	AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
	AVColorTransferCharacteristic transfer = AVCOL_TRC_UNSPECIFIED;
};

class VideoTrack : public StreamTrack {
public:
	VideoTrack (const TrackHost &host, std::function<void ()> wake_file, int index, AVStream *stream, AVFormatContext *format);

	VideoFeedWriter *writer () { return &_writer; }
	FeedLink *link () { return &_writer; }
	FeedLink *attachedLink () { return attachedOnly(_writer); }
	bool enable (double segment_start, int threads, FileLock &lock);
	void disable ();
	void clear (bool keep_ready);
	void restart (double time, bool keep_ready);
	void reopen ();
	void queue (PacketPtr packet) { _queue(*this, std::move(packet)); }
	bool complete () { return drained() && !_has_pending; }
	bool hasRoom () { return true; }
	StepResult step (FileLock &lock) { return _decodeStep(*this, lock); }
	bool canSeekForward (double time, int64_t segment);
	void seekForward (double time, int64_t segment);
	void cutAfter (int64_t segment);

	double position () { return enabled() ? _nextTime() : -1; }
	bool takeReaderChange (double *time);

	AVDiscard skipPacket (const AVPacket &packet);
	void packetSent (int64_t pts, bool skipped);
	Handled handleOutput (const Decoder::Output &output, FileLock &lock);

private:
	enum class Next {
		Unknown,
		Known,
		Last,
	};

	struct SentPacket {
		int64_t pts;
		bool skipped;
	};

	void _opened ();
	Handled _handleFrame (AVFrame *frame, FileLock &lock);
	Handled _finishPending (double next_timestamp, bool last, FileLock &lock);
	Handled _finishLast (FileLock &lock);
	void _pushReady (const VideoTargets &targets, const OutFrame &frame);
	Next _nextFromPackets (int64_t pts, double *next);
	double _nextTime ();
	void _prune ();

	const std::function<void ()> _wake_file;
	AVFormatContext *_format;
	VideoParams _params;
	VideoFeedWriter _writer;
	std::deque<OutFrame> _ready;
	double _last_decoded = -1;
	double _last_duration = 0;
	std::deque<SentPacket> _sent;
	bool _sent_valid = true;

	VideoOutput _output;
	FramePtr _pending_frame = allocFrame();
	bool _has_pending = false;
	OutFrame _pending;
	double _converting = -1;
	double _pending_fallback_duration = 0;
};

#endif // _MEDIA_DECODERS_VIDEO_TRACK_H_
