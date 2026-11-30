#ifndef _MEDIA_DECODERS_FILE_CORE_H_
#define _MEDIA_DECODERS_FILE_CORE_H_

#include "ffmpeg.h"
#include "media-input.h"
#include "file-info.h"
#include "log-capture.h"
#include "feed.h"
#include "audio-feed-writer.h"
#include "video-track.h"
#include "video-feed.h"
#include "audio-track.h"
#include "silent-track.h"
#include <atomic>
#include <deque>
#include <optional>
#include <vector>
#include <mutex>
#include <thread>
#include <memory>
#include <string>
#include <functional>
#include <condition_variable>
#include <chrono>

struct ErrorEvent {
	int code;
	std::string message;
	bool fatal;
	int track;
};

struct AttachError {
	const char *code = nullptr;
	std::string message;
};

struct FileEvents {
	bool opened = false;
	int open_errno = 0;
	std::string open_error;
	std::vector<ErrorEvent> errors;
	std::vector<int> stalls;
};

struct SeekRequest {
	double time;
	int64_t segment;
};

struct TrackRequest {
	bool reader = false;
	uint64_t revision = 0;
	uint64_t applied = 0;
	double resume_time = -1;
	int threads = 0;
};

struct TrackSlot {
	Track *track;
	int index;
	TrackRequest request;
};

struct StepProgress {
	bool progress = false;
	bool need_packets = false;
	bool audio_starved = false;
	int active = 0;
	bool all_drained = true;
};

struct Requested {
	std::optional<SeekRequest> seek;
	std::optional<bool> loop;
	bool changed = false;
};

class FileCore final : private TrackHost {
public:
	static void captureLogs () { LogCapture::install(); }

	static std::shared_ptr<FileCore> create (InputSource &&source, double max_queued_bytes, std::function<void ()> notify);
	static void waitForTeardowns ();

	FileCore (InputSource &&source, double max_queued_bytes, std::function<void ()> notify);
	~FileCore ();

	uint64_t id () const { return _id; }
	FileEvents takeEvents ();
	FileInfo info ();
	void disableTrack (uint32_t index);
	int64_t seek (double time);
	int64_t lastSegment ();
	void setLoop (bool loop);
	AttachError attachAudio (int index, AudioFeedStateRef feed, bool pad, int64_t *generation);
	AttachError attachVideo (int index, VideoFeedStateRef feed, int threads, int64_t *generation);
	void detach (uint64_t id);
	std::vector<int> attachedTracks ();
	void close ();

private:
	void notify ();
	void reportError (int code, const std::string &message, bool fatal, int track) override;
	bool demuxEnded () const override { return _demux_eof; }
	bool fileFailed () const override { return _failed; }
	const TrackFailure &fileFailure () const override { return _failure; }
	int64_t currentSegment () const override { return _segment; }
	double segmentStart () const override { return _segment_start; }
	double startTime () const override { return _start_time; }
	double duration () const override { return _duration; }
	bool videoEnabled () const override;
	bool requestsPending () const override { return _requested.changed; }
	bool closing () const override { return _closing; }
	void retire (AVCodecContext *ctx) override { if (ctx) { _retired.push_back(ctx); } }
	std::mutex &trackMutex () override { return _mutex; }
	void wakeFile () override { _wake_state->wake(); }

	void _collectLogErrors ();
	TrackFailure _readError (int error);
	static int _interrupt (void *opaque);

	void _run ();
	StepProgress _stepTracks (std::unique_lock<std::mutex> &lock);
	void _stepPass (bool video, StepProgress &step, std::unique_lock<std::mutex> &lock);
	void _stepTrack (Track &track, bool video, StepProgress &step, std::unique_lock<std::mutex> &lock);
	void _finishOrWrap (std::unique_lock<std::mutex> &lock);
	void _demuxOne (std::unique_lock<std::mutex> &lock);
	bool _armWriters ();
	void _sleep (int full, std::unique_lock<std::mutex> &lock);
	void _teardown ();
	bool _open ();
	TrackSlot &_slot (int index);
	AttachError _reserve (int index, FeedState &feed, AVMediaType type);
	void _attached (TrackSlot &slot, FeedLink &writer, int threads);
	void _disable (int index, FeedLink *writer, const FeedRef &feed);
	void _requestChanged ();
	void _reconcile (std::unique_lock<std::mutex> &lock);
	double _currentTime ();
	void _startTracks (const std::vector<Track *> &started, double time, std::unique_lock<std::mutex> &lock);
	void _applySeek (const SeekRequest &request, std::unique_lock<std::mutex> &lock);
	bool _canSeekForward (double time);
	void _reposition (double time, const std::vector<AudioPlayback *> &kept, bool keep_ready, std::unique_lock<std::mutex> &lock);
	double _preroll () const;
	void _resetFeeds (double time, bool drop);
	void _wrap (std::unique_lock<std::mutex> &lock);
	int _fullTrack ();

	void _flushReaderNotify (std::unique_lock<std::mutex> &lock);
	bool _checkReader (std::unique_lock<std::mutex> &lock);
	void _applyLoopChange ();
	void _publishRequest ();

	const uint64_t _id;
	std::mutex _mutex;
	struct WakeState {
		std::mutex mutex;
		std::condition_variable cond;
		bool woken = false;

		void wake ()
		{
			std::unique_lock<std::mutex> lock(mutex);
			woken = true;
			cond.notify_one();
		}
	};
	// Shared with the wake callbacks, so a wake that arrives after close is harmless.
	const std::shared_ptr<WakeState> _wake_state = std::make_shared<WakeState>();
	std::condition_variable _stop_cond;
	bool _released = false;
	std::thread _thread;
	std::function<void ()> _notify;

	InputSource _source;
	MediaInput _input;
	FileInfo _info;
	AVPacket *_packet = nullptr;

	std::vector<std::unique_ptr<StreamTrack>> _tracks;
	std::vector<TrackSlot> _slots;
	std::vector<AudioPlayback *> _audio;
	std::vector<VideoTrack *> _video;
	bool _has_video = false;
	std::vector<AVCodecContext *> _retired;
	double _start_time = 0;
	double _duration = 0;
	double _max_queued_bytes;

	std::atomic<bool> _closing { false };
	bool _closed = false;
	bool _opened = false;
	bool _open_reported = false;
	int _open_errno = 0;
	std::string _open_error;
	std::deque<ErrorEvent> _errors;
	std::vector<int> _stalls;
	LogCapture _logs;
	bool _failed = false;
	TrackFailure _failure;
	int64_t _request_serial = 0;
	int64_t _seek_serial = 0;
	int64_t _applied_serial = 0;
	bool _notify_pending = false;
	bool _demux_eof = false;
	bool _loop = false;
	Requested _requested;
	int64_t _segment = 0;
	int64_t _next_segment = 0;
	double _segment_start = 0;
	double _demuxed_time = 0;
	bool _demuxed = false;
	double _resume_time = -1;
	std::optional<std::chrono::steady_clock::time_point> _stall_since;
	bool _stall_reported = false;

	SilentTrack _silent;
};

#endif // _MEDIA_DECODERS_FILE_CORE_H_
