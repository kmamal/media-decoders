#include "file-core.h"
#include "time-epsilon.h"
#include <algorithm>


static constexpr size_t MAX_QUEUED_ERRORS = 64;
static constexpr std::chrono::seconds STALL_REPORT_DELAY { 1 };

static std::atomic<uint64_t> next_file_id { 1 };

static std::mutex &teardowns_mutex = *new std::mutex;
static std::condition_variable &teardowns_cond = *new std::condition_variable;
static int teardowns_running = 0;

std::shared_ptr<FileCore>
FileCore::create (InputSource &&source, double max_queued_bytes, std::function<void ()> notify)
{
	std::shared_ptr<FileCore> core = std::make_shared<FileCore>(std::move(source), max_queued_bytes, std::move(notify));
	core->_thread = std::thread([core] () mutable {
		core->_run();
		core->_teardown();
		core.reset();
		std::unique_lock<std::mutex> lock(teardowns_mutex);
		if (--teardowns_running == 0) { teardowns_cond.notify_all(); }
	});
	return core;
}

void
FileCore::waitForTeardowns ()
{
	std::unique_lock<std::mutex> lock(teardowns_mutex);
	teardowns_cond.wait(lock, [] () { return teardowns_running == 0; });
}

FileCore::FileCore (InputSource &&source, double max_queued_bytes, std::function<void ()> notify)
	: _id(next_file_id.fetch_add(1))
	, _notify(std::move(notify))
	, _source(std::move(source))
	, _max_queued_bytes(max_queued_bytes)
	, _logs(_input.format)
	, _silent(*this)
{}

FileCore::~FileCore ()
{
	close();
}

// Tracks outlive this, because _teardown waits for _released, which is set last.
void
FileCore::close ()
{
	std::vector<FeedLink *> writers;
	std::vector<FeedRef> feeds;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		if (_closed) { return; }
		_closed = true;
		_closing = true;
		_wake_state->wake();
		if (_opened) {
			for (TrackSlot &slot : _slots) {
				if (FeedLink *writer = slot.track->attachedLink()) {
					writers.push_back(writer);
					feeds.push_back(writer->feed());
				}
			}
		}
	}
	std::vector<bool> owned;
	for (const FeedRef &feed : feeds) { owned.push_back(feed->clearWriter(this)); }
	if (_source.source) { _source.source->close(); }
	std::vector<uint32_t> wake;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		for (size_t i = 0; i < writers.size(); i++) { wake.push_back(writers[i]->detach(owned[i])); }
	}
	for (size_t i = 0; i < feeds.size(); i++) { feeds[i]->wakeReaders(wake[i]); }

	{
		std::unique_lock<std::mutex> lock(teardowns_mutex);
		teardowns_running += 1;
	}
	_thread.detach();
	{
		std::unique_lock<std::mutex> lock(_mutex);
		_released = true;
	}
	_stop_cond.notify_all();
}

void
FileCore::_teardown ()
{
	std::vector<std::unique_ptr<StreamTrack>> tracks;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		_stop_cond.wait(lock, [this] () { return _released; });
		tracks.swap(_tracks);
		_slots.clear();
		_audio.clear();
		_video.clear();
	}
	// Without the mutex, because ~VideoTrack joins the video thread and its callbacks take the mutex.
	tracks.clear();
	av_packet_free(&_packet);
	_input.close();
	_source.source.reset();
}

void
FileCore::notify ()
{
	if (_notify_pending || _closed) { return; }
	_notify_pending = true;
	_notify();
}

void
FileCore::reportError (int code, const std::string &message, bool fatal, int track)
{
	if (!fatal && _errors.size() >= MAX_QUEUED_ERRORS) { return; }
	_errors.push_back({ code, message, fatal, track });
	notify();
}

bool
FileCore::videoEnabled () const
{
	return std::any_of(_video.begin(), _video.end(), [] (VideoTrack *track) { return track->enabled(); });
}

TrackFailure
FileCore::_readError (int error)
{
	if (_source.source && error != AVERROR_EXIT) {
		std::unique_lock<std::mutex> lock(_source.source->mutex);
		if (!_source.source->error.empty()) { return { AVERROR(EIO), _source.source->error }; }
	}
	return { error, averror(error) };
}

void
FileCore::_collectLogErrors ()
{
	for (const std::string &message : _logs.take()) { reportError(0, message, false, -1); }
}

int
FileCore::_interrupt (void *opaque)
{
	FileCore *file = static_cast<FileCore *>(opaque);
	return file->_closing ? 1 : 0;
}

// Fills _tracks, _slots, _audio, _video and _info without the lock, and they don't change until _teardown.
// That is safe only because JS gets the File after the opened event, and seek and setLoop don't check _opened themselves.
bool
FileCore::_open ()
{
	const AVIOInterruptCB interrupt = { _interrupt, this };
	const int error = _input.open(&_source, &interrupt);
	if (error < 0) {
		const TrackFailure failure = _readError(error);
		_open_errno = failure.code;
		_open_error = failure.message;
		return false;
	}

	const double format_start = _input.format->start_time != AV_NOPTS_VALUE
		? static_cast<double>(_input.format->start_time) / AV_TIME_BASE
		: 0;
	const double format_duration = _input.format->duration != AV_NOPTS_VALUE
		? static_cast<double>(_input.format->duration) / AV_TIME_BASE
		: 0;
	_start_time = _input.startTime();
	_duration = std::max(0.0, format_start + format_duration - _start_time);

	_packet = av_packet_alloc();

	_tracks.reserve(_input.format->nb_streams);
	for (unsigned int i = 0; i < _input.format->nb_streams; i++) {
		AVStream *stream = _input.format->streams[i];
		const int index = static_cast<int>(i);
		TrackHost &host = *this;
		switch (stream->codecpar->codec_type) {
			case AVMEDIA_TYPE_VIDEO: {
				auto track = std::make_unique<VideoTrack>(host, index, stream, _input.format);
				_video.push_back(track.get());
				if ((stream->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0) { _has_video = true; }
				_tracks.push_back(std::move(track));
				break;
			}
			case AVMEDIA_TYPE_AUDIO: {
				auto track = std::make_unique<AudioTrack>(host, index, stream);
				_audio.push_back(track.get());
				_tracks.push_back(std::move(track));
				break;
			}
			default: _tracks.push_back(std::make_unique<StreamTrack>(host, index, stream)); break;
		}
		_slots.push_back({ _tracks.back().get(), index, {} });
	}
	_slots.push_back({ &_silent, -1, {} });
	_audio.push_back(&_silent);
	_info = readFileInfo(_input.format, _tracks, _start_time, _duration);

	return true;
}

TrackSlot &
FileCore::_slot (int index)
{
	return _slots[index < 0 ? _tracks.size() : static_cast<size_t>(index)];
}

void
FileCore::_requestChanged ()
{
	_requested.changed = true;
	_wake_state->wake();
}

void
FileCore::_reconcile (std::unique_lock<std::mutex> &lock)
{
	_requested.changed = false;
	const int64_t serial = _request_serial;

	for (TrackSlot &slot : _slots) {
		Track &track = *slot.track;
		TrackRequest &request = slot.request;
		if (!track.enabled() || (request.reader && request.applied == request.revision)) { continue; }
		const double time = request.resume_time >= 0 ? request.resume_time : track.position();
		request.resume_time = -1;
		if (time >= 0 && (_resume_time < 0 || time < _resume_time)) { _resume_time = time; }
		track.disable();
	}

	if (_requested.loop) {
		_loop = *_requested.loop;
		_requested.loop.reset();
		if (_loop) {
			for (auto &track : _tracks) { track->reopen(); }
		}
		_applyLoopChange();
	}

	const double time = _currentTime();
	std::vector<Track *> started;
	for (TrackSlot &slot : _slots) {
		if (_closing) { break; }
		Track &track = *slot.track;
		TrackRequest &request = slot.request;
		if (!request.reader || track.enabled()) { continue; }
		request.applied = request.revision;
		if (!track.enable(_segment_start, request.threads, lock)) { request.reader = false; }
		else { started.push_back(&track); }
	}
	if (!started.empty() && !_requested.seek && !_closing) { _startTracks(started, time, lock); }

	if (_requested.seek && !_closing) {
		const SeekRequest seek = *_requested.seek;
		_requested.seek.reset();
		_applySeek(seek, lock);
	}

	// The serial read on entry, so requests made while the lock was released stay pending until the next pass.
	_applied_serial = serial;
	for (TrackSlot &slot : _slots) {
		if (FeedLink *writer = slot.track->attachedLink()) { writer->applied(serial); }
	}

	if (_retired.empty()) { return; }
	std::vector<AVCodecContext *> retired;
	retired.swap(_retired);
	lock.unlock();
	for (AVCodecContext *ctx : retired) { avcodec_free_context(&ctx); }
	lock.lock();
}

double
FileCore::_currentTime ()
{
	double time = -1;
	for (TrackSlot &slot : _slots) {
		const double position = slot.track->position();
		if (position >= 0 && (time < 0 || position < time)) { time = position; }
	}
	if (time < 0) { time = _resume_time; }
	return time < 0 ? _segment_start : time;
}

void
FileCore::_startTracks (const std::vector<Track *> &started, double time, std::unique_lock<std::mutex> &lock)
{
	const bool moved = time > _segment_start + TIME_EPSILON;
	const bool demuxes = std::any_of(started.begin(), started.end(), [] (Track *track) { return track->demuxes(); });
	if (!moved && !(demuxes && _demuxed)) { return; }

	auto playing = [&started] (Track &track) { return track.enabled() && std::find(started.begin(), started.end(), &track) == started.end(); };
	bool keep = std::none_of(_video.begin(), _video.end(), [&playing] (VideoTrack *track) { return playing(*track); });
	std::vector<AudioPlayback *> kept;
	for (AudioPlayback *audio : _audio) {
		if (!keep) { break; }
		if (!playing(audio->track())) { continue; }
		if (!audio->canKeepPlaying()) { keep = false; }
		else { kept.push_back(audio); }
	}
	if (!keep || kept.empty()) {
		if (moved) { _next_segment += 1; }
		_applySeek({ time, moved ? _next_segment : _segment }, lock);
		return;
	}

	_resume_time = -1;
	for (Track *track : started) {
		if (FeedLink *writer = track->attachedLink()) { writer->reset(time, _segment, true, _duration); }
	}
	if (!demuxes) { return; }

	_reposition(time, kept, false, lock);
}

void
FileCore::_run ()
{
	_logs.bind();
	const bool ok = _open();

	std::unique_lock<std::mutex> lock(_mutex);
	_opened = ok;
	notify();
	if (!ok) { return; }

	bool armed = false;
	while (!_closing) {
		_collectLogErrors();
		_flushReaderNotify(lock);
		if (_closing) { break; }

		// Seeks and loops are handled here rather than from JS, so a stalled JS thread never starves the reader.
		if (_requested.changed) {
			_reconcile(lock);
			continue;
		}

		if (_checkReader(lock)) { continue; }

		const StepProgress step = _stepTracks(lock);
		if (_closing || _requested.changed || (step.progress && !step.audio_starved)) {
			armed = false;
			continue;
		}

		if (step.active > 0 && step.all_drained) {
			_finishOrWrap(lock);
			continue;
		}

		const int full = step.need_packets && !_demux_eof ? _fullTrack() : -1;
		if (step.need_packets && !_demux_eof && full < 0) {
			_demuxOne(lock);
			continue;
		}

		if (step.progress) {
			armed = false;
			continue;
		}

		// One more pass after arming, so a reader that moved before the flags were set isn't missed.
		if (!armed && _armWriters()) {
			armed = true;
			continue;
		}
		armed = false;

		_sleep(full, lock);
	}
}

// Keeps the audio decoded ahead before turning to the video, so a video track that decodes slower than real time doesn't hold up the sound: its packets wait for it, up to maxQueuedBytes.
StepProgress
FileCore::_stepTracks (std::unique_lock<std::mutex> &lock)
{
	StepProgress step;
	_stepPass(false, step, lock);
	if (!step.audio_starved || _demux_eof || _fullTrack() >= 0) { _stepPass(true, step, lock); }
	return step;
}

void
FileCore::_stepPass (bool video, StepProgress &step, std::unique_lock<std::mutex> &lock)
{
	if (video) {
		for (VideoTrack *track : _video) {
			if (_closing || _requested.changed) { break; }
			_stepTrack(*track, true, step, lock);
		}
		return;
	}
	for (AudioPlayback *audio : _audio) {
		if (_closing || _requested.changed) { break; }
		_stepTrack(audio->track(), false, step, lock);
	}
}

void
FileCore::_stepTrack (Track &track, bool video, StepProgress &step, std::unique_lock<std::mutex> &lock)
{
	FeedLink *writer = track.attachedLink();
	if (writer && !writer->finished() && track.failed()) {
		if (writer->finishFailed(track.failure().code, track.failure().message)) { step.progress = true; }
		return;
	}
	if (!track.enabled() || track.ended()) { return; }
	step.active += 1;
	if (track.complete()) { return; }
	step.all_drained = false;
	while (track.hasRoom()) {
		const StepResult result = track.step(lock);
		if (result == StepResult::NeedPackets) {
			step.need_packets = true;
			if (!video) { step.audio_starved = true; }
		}
		if (result != StepResult::Progress) { break; }
		step.progress = true;
		if (video) { break; }
	}
}

void
FileCore::_finishOrWrap (std::unique_lock<std::mutex> &lock)
{
	if (_loop && (_duration > 0 || _demuxed) && !_failed) {
		_wrap(lock);
		return;
	}
	for (auto &track : _tracks) {
		if (track->enabled() && !track->ended()) { track->finish(); }
	}
	for (TrackSlot &slot : _slots) {
		Track *track = slot.track;
		FeedLink *writer = track->attachedLink();
		if (!writer || writer->finished()) { continue; }
		if (track->failed()) { writer->finishFailed(track->failure().code, track->failure().message); }
		else { writer->finish(); }
	}
}

void
FileCore::_demuxOne (std::unique_lock<std::mutex> &lock)
{
	lock.unlock();
	const int error = av_read_frame(_input.format, _packet);
	lock.lock();
	_collectLogErrors();
	_stall_since.reset();
	_stall_reported = false;
	if (error < 0) {
		_demux_eof = true;
		if (error != AVERROR_EOF && error != AVERROR_EXIT && !_closing) {
			_failed = true;
			_failure = _readError(error);
			reportError(_failure.code, _failure.message, true, -1);
		}
		return;
	}
	_demuxed = true;
	StreamTrack &track = *_tracks[_packet->stream_index];
	if (!track.enabled() || track.drained()) {
		av_packet_unref(_packet);
		return;
	}
	if (_packet->pts != AV_NOPTS_VALUE) {
		_demuxed_time = std::max(_demuxed_time, toSeconds(_packet->pts, track.stream->time_base) - _start_time);
	}
	AVPacket *packet = av_packet_alloc();
	av_packet_move_ref(packet, _packet);
	track.queue(packet);
}

bool
FileCore::_armWriters ()
{
	bool waiting = false;
	for (TrackSlot &slot : _slots) {
		FeedLink *writer = slot.track->attachedLink();
		if (!writer) { continue; }
		writer->armWaiting();
		waiting = true;
	}
	return waiting;
}

void
FileCore::_sleep (int full, std::unique_lock<std::mutex> &lock)
{
	std::optional<std::chrono::steady_clock::time_point> deadline;
	if (full < 0) { _stall_since.reset(); }
	else if (!_stall_reported) {
		const auto now = std::chrono::steady_clock::now();
		if (!_stall_since) { _stall_since = now; }
		if (now - *_stall_since >= STALL_REPORT_DELAY) {
			_stall_reported = true;
			_stalls.push_back(full);
			notify();
			return;
		}
		deadline = *_stall_since + STALL_REPORT_DELAY;
	}
	for (AudioPlayback *audio : _audio) {
		if (!audio->track().enabled()) { continue; }
		const double delay = audio->stallDelay();
		if (delay < 0) { continue; }
		const auto wake = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(delay + 0.001));
		if (!deadline || wake < *deadline) { deadline = wake; }
	}

	lock.unlock();
	{
		WakeState &state = *_wake_state;
		std::unique_lock<std::mutex> wake_lock(state.mutex);
		if (deadline) { state.cond.wait_until(wake_lock, *deadline, [&state] () { return state.woken; }); }
		else { state.cond.wait(wake_lock, [&state] () { return state.woken; }); }
		state.woken = false;
	}
	lock.lock();
}

int
FileCore::_fullTrack ()
{
	for (const auto &track : _tracks) {
		if (track->enabled() && !track->ended() && static_cast<double>(track->queuedBytes()) >= _max_queued_bytes) { return track->index; }
	}
	return -1;
}

// A seek decodes forward instead of flushing when the target is ahead and before the next keyframe, so stepping one frame at a time stays cheap.
bool
FileCore::_canSeekForward (double time)
{
	bool any = false;
	for (auto &track : _tracks) {
		if (!track->enabled()) { continue; }
		any = true;
		if (!track->canSeekForward(time, _segment)) { return false; }
	}
	return any;
}

void
FileCore::_applySeek (const SeekRequest &request, std::unique_lock<std::mutex> &lock)
{
	const bool forward = _canSeekForward(request.time);
	_segment = request.segment;
	_segment_start = request.time;
	_resume_time = -1;
	_resetFeeds(request.time, true);

	if (!forward) {
		_reposition(request.time, {}, false, lock);
		return;
	}

	for (auto &track : _tracks) {
		if (track->enabled()) { track->seekForward(request.time, _segment); }
	}
}

// Every input seek goes through here, and after relocking it only resets the demux state, so its callers must return to _reconcile or to the top of _run's loop.
void
FileCore::_reposition (double time, const std::vector<AudioPlayback *> &kept, bool keep_ready, std::unique_lock<std::mutex> &lock)
{
	for (auto &track : _tracks) {
		if (std::none_of(kept.begin(), kept.end(), [&track] (AudioPlayback *audio) { return &audio->track() == track.get(); })) { track->restart(time, keep_ready); }
	}
	double from = time;
	for (AudioPlayback *audio : kept) {
		const double end = audio->keepPlaying();
		if (end >= 0) { from = std::min(from, end); }
	}
	const double target = std::max(0.0, from - _preroll());

	lock.unlock();
	_input.seek(target);
	lock.lock();

	_demux_eof = _failed;
	_demuxed = false;
}

double
FileCore::_preroll () const
{
	double preroll = 0;
	for (AudioPlayback *audio : _audio) {
		if (audio->track().enabled()) { preroll = std::max(preroll, audio->preroll()); }
	}
	return preroll;
}

void
FileCore::_resetFeeds (double time, bool drop)
{
	for (TrackSlot &slot : _slots) {
		if (FeedLink *writer = slot.track->attachedLink()) { writer->reset(time, _segment, drop, _duration); }
	}
}

// Writes the start of the file right after the end, so looping is gapless.
void
FileCore::_wrap (std::unique_lock<std::mutex> &lock)
{
	_segment = ++_next_segment;
	_segment_start = 0;
	_resume_time = -1;
	_resetFeeds(0, false);
	_reposition(0, {}, true, lock);
}


void
FileCore::_flushReaderNotify (std::unique_lock<std::mutex> &lock)
{
	std::vector<std::pair<FeedRef, uint32_t>> feeds;
	for (TrackSlot &slot : _slots) {
		FeedLink *writer = slot.track->link();
		if (!writer) { continue; }
		const uint32_t notify = writer->takeReaderNotify();
		if (notify) { feeds.emplace_back(writer->feed(), notify); }
	}
	if (feeds.empty()) { return; }
	lock.unlock();
	for (const auto &feed : feeds) { feed.first->wakeReaders(feed.second); }
	lock.lock();
}

// The previous reader held the sound or frames that were decoded ahead for it, so a new reader is handled as a seek to the current position.
bool
FileCore::_checkReader (std::unique_lock<std::mutex> &lock)
{
	double time = -1;
	bool video_only = true;
	std::vector<Track *> changed;
	for (TrackSlot &slot : _slots) {
		double next = 0;
		if (!slot.track->takeReaderChange(&next)) { continue; }
		changed.push_back(slot.track);
		if (std::find(_video.begin(), _video.end(), slot.track) == _video.end()) { video_only = false; }
		if (time < 0 || next < time) { time = next; }
	}
	if (time < 0) { return false; }
	if (video_only) {
		_startTracks(changed, time, lock);
		return true;
	}
	_next_segment += 1;
	_applySeek({ time, _next_segment }, lock);
	return true;
}


void
FileCore::_applyLoopChange ()
{
	if (_loop) {
		for (AudioPlayback *audio : _audio) { audio->resumeLoop(); }
		return;
	}
	bool any = false;
	bool all = true;
	int64_t last = 0;
	for (AudioPlayback *audio : _audio) {
		int64_t segment = 0;
		switch (audio->cutAtLoop(&segment)) {
			case LoopCut::None: break;
			case LoopCut::Pending: any = true; all = false; break;
			case LoopCut::Cut: any = true; last = std::max(last, segment); break;
		}
	}
	if (any && all) {
		for (VideoTrack *track : _video) {
			if (track->enabled()) { track->cutAfter(last); }
		}
	}
}


FileEvents
FileCore::takeEvents ()
{
	FileEvents events;
	std::unique_lock<std::mutex> lock(_mutex);
	_notify_pending = false;
	if (!_open_reported && (_opened || !_open_error.empty())) {
		_open_reported = true;
		events.opened = true;
		if (!_opened) {
			events.open_errno = _open_errno;
			events.open_error = _open_error;
		}
	}
	events.errors.assign(_errors.begin(), _errors.end());
	_errors.clear();
	events.stalls.swap(_stalls);
	return events;
}

FileInfo
FileCore::info ()
{
	std::unique_lock<std::mutex> lock(_mutex);
	return _info;
}

AttachError
FileCore::_reserve (int index, FeedState &feed, AVMediaType type)
{
	{
		std::unique_lock<std::mutex> lock(_mutex);
		if (!_opened || _closed) { return { "ERR_FILE_CLOSED", "the file is closed" }; }
		if (index >= static_cast<int>(_tracks.size())) { return { "ERR_TRACK_TYPE", "invalid track" }; }
		if (index >= 0 && (_slot(index).request.reader || _slot(index).track->attachedLink())) { return { "ERR_TRACK_BUSY", "track already has a reader" }; }
		for (TrackSlot &slot : _slots) {
			FeedLink *writer = slot.track->attachedLink();
			if (writer && writer->id() == feed.control.id) { return { "ERR_ALREADY_ATTACHED", "the feed is already attached to this file" }; }
		}
		if (index < 0) {
			if (type == AVMEDIA_TYPE_VIDEO) { return { "ERR_TRACK_TYPE", "a video feed needs a video track" }; }
			if (_slot(index).request.reader) { return { "ERR_ALREADY_ATTACHED", "the file is already attached to a feed without a track" }; }
		}
		else {
			if (_tracks[index]->type != type) { return { "ERR_TRACK_TYPE", type == AVMEDIA_TYPE_VIDEO ? "not a video track" : "not an audio track" }; }
			if (!_info.tracks[index].decodable) { return { "ERR_NO_DECODER", "no decoder for " + _info.tracks[index].codec }; }
		}
	}

	if (!feed.setWriter(this, [state = _wake_state] () { state->wake(); })) {
		return { "ERR_ALREADY_ATTACHED", "the feed is already attached to another file" };
	}
	return AttachError();
}

void
FileCore::_attached (TrackSlot &slot, FeedLink &writer, int threads)
{
	writer.request(_request_serial, _seek_serial);
	writer.applied(_applied_serial);
	slot.request.reader = true;
	slot.request.revision += 1;
	slot.request.threads = threads;
	_requestChanged();
}

void
FileCore::disableTrack (uint32_t index)
{
	FeedLink *writer = nullptr;
	FeedRef feed;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		if (_closed || index >= _tracks.size()) { return; }
		writer = _tracks[index]->attachedLink();
		if (writer) { feed = writer->feed(); }
	}
	_disable(static_cast<int>(index), writer, feed);
}

void
FileCore::_disable (int index, FeedLink *writer, const FeedRef &feed)
{
	const bool owned = writer && feed->clearWriter(this);

	uint32_t wake = 0;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		if (_closed) { return; }
		TrackSlot &slot = _slot(index);
		double time = -1;
		if (writer && writer->attached()) {
			time = slot.track->position();
			wake = writer->detach(owned);
		}
		if (slot.track->enabled() && time >= 0) { slot.request.resume_time = time; }
		slot.request.reader = false;
		_requestChanged();
	}
	if (wake) { feed->wakeReaders(wake); }
}


int64_t
FileCore::seek (double time)
{
	std::unique_lock<std::mutex> lock(_mutex);
	_next_segment += 1;
	_requested.seek = SeekRequest { std::max(0.0, time), _next_segment };
	_seek_serial = ++_request_serial;
	_publishRequest();
	_requestChanged();
	return _next_segment;
}

int64_t
FileCore::lastSegment ()
{
	std::unique_lock<std::mutex> lock(_mutex);
	return _next_segment;
}

void
FileCore::setLoop (bool loop)
{
	std::unique_lock<std::mutex> lock(_mutex);
	_requested.loop = loop;
	_request_serial += 1;
	_publishRequest();
	_requestChanged();
}

void
FileCore::_publishRequest ()
{
	for (TrackSlot &slot : _slots) {
		if (FeedLink *writer = slot.track->attachedLink()) { writer->request(_request_serial, _seek_serial); }
	}
}

AttachError
FileCore::attachAudio (int index, AudioFeedStateRef feed, bool pad, int64_t *generation)
{
	AttachError error = _reserve(index, *feed, AVMEDIA_TYPE_AUDIO);
	if (error.code) { return error; }

	std::unique_lock<std::mutex> lock(_mutex);
	if (index >= 0) { static_cast<AudioTrack &>(*_tracks[index]).setPadded(pad && _has_video); }
	AudioFeedWriter &writer = index < 0 ? *_silent.writer() : *static_cast<AudioTrack &>(*_tracks[index]).writer();
	writer.attach(std::move(feed), _id, index < 0, _segment_start, _segment, _duration);
	_attached(_slot(index), writer, 0);
	*generation = writer.generation();
	return AttachError();
}

AttachError
FileCore::attachVideo (int index, VideoFeedStateRef feed, int threads, int64_t *generation)
{
	AttachError error = _reserve(index, *feed, AVMEDIA_TYPE_VIDEO);
	if (error.code) { return error; }

	std::unique_lock<std::mutex> lock(_mutex);
	const TrackInfo &info = _info.tracks[index];
	VideoFeedWriter &writer = *static_cast<VideoTrack &>(*_tracks[index]).writer();
	writer.attach(std::move(feed), _id, _segment, info.display_width, info.display_height);
	_attached(_slot(index), writer, threads);
	*generation = writer.generation();
	return AttachError();
}

std::vector<int>
FileCore::attachedTracks ()
{
	std::vector<int> result;
	std::unique_lock<std::mutex> lock(_mutex);
	if (!_opened || _closed) { return result; }
	for (TrackSlot &slot : _slots) {
		if (slot.track->attachedLink()) { result.push_back(slot.index); }
	}
	return result;
}

void
FileCore::detach (uint64_t id)
{
	FeedLink *writer = nullptr;
	FeedRef feed;
	int index = -1;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		if (!_opened || _closed) { return; }
		for (TrackSlot &slot : _slots) {
			FeedLink *attached = slot.track->attachedLink();
			if (!attached || attached->id() != id) { continue; }
			writer = attached;
			feed = attached->feed();
			index = slot.index;
		}
	}
	if (writer) { _disable(index, writer, feed); }
}
