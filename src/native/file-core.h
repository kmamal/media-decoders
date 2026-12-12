#ifndef _MEDIA_DECODERS_FILE_CORE_H_
#define _MEDIA_DECODERS_FILE_CORE_H_

#include "file-lock.h"
#include "media-input.h"
#include "file-info.h"
#include "log-capture.h"
#include "track-set.h"
#include "request-queue.h"
#include "event-queue.h"
#include "file-demuxer.h"
#include "stall-monitor.h"
#include "timeline-controller.h"
#include "file-scheduler.h"
#include <atomic>
#include <vector>
#include <mutex>
#include <thread>
#include <memory>
#include <string>
#include <functional>
#include <condition_variable>

struct AttachError {
	const char *code = nullptr;
	std::string message;
};

class FileCore final : private TrackEvents, private FileView, private StopCheck {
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
	void reportError (int code, const std::string &message, bool fatal, int track) override { _events.error(code, message, fatal, track); }
	const Timeline &timeline () const override { return _timeline; }
	bool failed () const override { return _demuxer.failed(); }
	const TrackFailure &failure () const override { return _demuxer.failure(); }
	bool videoEnabled () const override;
	bool requestsPending () const override { return _requests.changed(); }
	bool closing () const override { return _closing; }
	void retire (CodecContextPtr ctx) override { if (ctx) { _retired.push_back(std::move(ctx)); } }

	void _collectLogErrors ();
	TrackFailure _readError (int error);
	static int _interrupt (void *opaque);

	void _run ();
	void _sleep (int full, FileLock &lock);
	void _teardown ();
	TrackFailure _open ();
	void _readPacket (FileLock &lock);
	AttachError _reserve (int index, FeedState &feed, AVMediaType type);
	void _attached (TrackSlot &slot, FeedLink &writer, int threads);
	void _disable (int index, FeedLink *writer, const FeedRef &feed);
	void _requestChanged ();
	void _reconcile (FileLock &lock);
	void _flushReaderNotify (FileLock &lock);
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

	InputSource _source;
	MediaInput _input;
	FileInfo _info;

	std::vector<CodecContextPtr> _retired;
	const double _max_queued_bytes;

	std::atomic<bool> _closing { false };
	bool _closed = false;
	bool _opened = false;
	EventQueue _events;
	LogCapture _logs;
	RequestQueue _requests;
	Timeline _timeline;
	const TrackHost _host { *this, *this, *this };
	TrackSet _tracks { _host };
	FileDemuxer _demuxer { _input, _tracks, _timeline };
	StallMonitor _stall;
	TimelineController _controller { _tracks, _timeline, _demuxer };
	FileScheduler _scheduler { _tracks, _timeline, *this, _max_queued_bytes };
};

#endif // _MEDIA_DECODERS_FILE_CORE_H_
