#ifndef _MEDIA_DECODERS_VIDEO_TRACK_H_
#define _MEDIA_DECODERS_VIDEO_TRACK_H_

#include "track.h"
#include "packet-decoder.h"
#include "video-output.h"
#include "video-feed-writer.h"
#include <condition_variable>
#include <memory>

struct VideoParams {
	AVRational time_base = { 0, 1 };
	double frame_duration = 0;
	bool in_order = false;
	bool full_range = false;
	AVColorSpace colorspace = AVCOL_SPC_UNSPECIFIED;
	AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
	AVColorTransferCharacteristic transfer = AVCOL_TRC_UNSPECIFIED;
};

class VideoTrack : public StreamTrack, private PacketDecoderSink {
public:
	VideoTrack (TrackHost &host, int index, AVStream *stream, AVFormatContext *format);
	~VideoTrack () override;

	FeedLink *link () override { return &_writer; }
	VideoFeedWriter *writer () { return &_writer; }
	void disable () override;
	void clear (bool keep_ready) override;
	void queue (AVPacket *packet) override;
	bool complete () override { return drained() && !_has_pending && _converting < 0; }
	bool hasRoom () override { return true; }
	StepResult step (std::unique_lock<std::mutex> &lock) override;
	bool canSeekForward (double time, int64_t segment) override;
	void seekForward (double time, int64_t segment) override;
	void cutAfter (int64_t segment);

	const Orientation &orientation () const { return _output.orientation; }
	double position () override { return enabled() ? _nextTime() : -1; }
	bool takeReaderChange (double *time) override;

private:
	enum class Output {
		Done,
		Blocked,
		Stale,
	};

	enum class Next {
		Unknown,
		Known,
		Last,
	};

	struct SentPacket {
		int64_t pts;
		bool skipped;
	};

	int _openCodec (std::unique_lock<std::mutex> &lock) override;
	void _opened () override;
	bool _sendPackets ();
	void _noteSent (int64_t pts, bool skipped);
	Next _nextFromPackets (int64_t pts, double *next);
	double _nextTime ();
	void _prune ();
	bool _current (uint64_t flush_id) const;
	void _resetOutput ();
	void _finishOutput (Output output, std::unique_lock<std::mutex> &lock);
	Output _handleFrame (AVFrame *frame, uint64_t flush_id, std::unique_lock<std::mutex> &lock);
	Output _finishPending (double next_timestamp, bool last, uint64_t flush_id, std::unique_lock<std::mutex> &lock);
	Output _finishLast (uint64_t flush_id, std::unique_lock<std::mutex> &lock);
	void _pushReady (const VideoTargets &targets, const OutFrame &frame);

	// Run on the video thread and take the file's mutex themselves, except released.
	void configured (int error, uint64_t flush_id) override;
	bool frame (AVFrame *frame, uint64_t flush_id) override;
	void consumed (int64_t bytes, uint64_t flush_id) override;
	bool flushed (uint64_t flush_id) override;
	void error (int code, uint64_t flush_id) override;
	void released () override;

	AVFormatContext *_format;
	// Copied from the stream in _opened, because the video thread must not read the AVStream or the AVFormatContext while the file thread may be in av_read_frame without the lock.
	VideoParams _params;
	VideoOutput _output;
	VideoFeedWriter _writer;
	std::deque<OutFrame> _ready;
	AVFrame *_pending_frame = nullptr;
	bool _has_pending = false;
	OutFrame _pending;
	double _converting = -1;
	double _pending_fallback_duration = 0;
	double _last_decoded = -1;
	double _last_duration = 0;
	std::deque<SentPacket> _sent;
	bool _sent_valid = true;

	uint64_t _flush_id = 0;
	bool _configuring = false;
	int _configure_error = 0;
	std::condition_variable _configured_cond;
	bool _output_blocked = false;
	std::unique_ptr<PacketDecoder> _decoder;
};

#endif // _MEDIA_DECODERS_VIDEO_TRACK_H_
