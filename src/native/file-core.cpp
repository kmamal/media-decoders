#include "file-core.h"
#include <algorithm>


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
	: _id(FeedHub::nextSource())
	, _source(std::move(source))
	, _max_queued_bytes(max_queued_bytes)
	, _events(std::move(notify))
	, _logs(_input.format)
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
		_events.close();
		_wake_state->wake();
		if (_opened) {
			for (TrackSlot &slot : _tracks.slots()) {
				if (FeedLink *writer = slot.attachedLink()) {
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
	TrackSet::Owned tracks;
	{
		std::unique_lock<std::mutex> lock(_mutex);
		_stop_cond.wait(lock, [this] () { return _released; });
		tracks = _tracks.release();
	}
	tracks = {};
	_demuxer.close();
	_input.close();
	_source.source.reset();
}

bool
FileCore::videoEnabled () const
{
	return std::any_of(_tracks.video().begin(), _tracks.video().end(), [] (VideoTrack *track) { return track->enabled(); });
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

// Fills _tracks and _info without the lock, and they don't change until _teardown.
// That is safe only because JS gets the File after the opened event, and seek and setLoop don't check _opened themselves.
TrackFailure
FileCore::_open ()
{
	const AVIOInterruptCB interrupt = { _interrupt, this };
	const int error = _input.open(&_source, &interrupt);
	if (error < 0) { return _readError(error); }

	const double format_start = _input.format->start_time != AV_NOPTS_VALUE
		? static_cast<double>(_input.format->start_time) / AV_TIME_BASE
		: 0;
	const double format_duration = _input.format->duration != AV_NOPTS_VALUE
		? static_cast<double>(_input.format->duration) / AV_TIME_BASE
		: 0;
	_timeline.start_time = _input.startTime();
	_timeline.duration = std::max(0.0, format_start + format_duration - _timeline.start_time);

	_demuxer.open();

	_tracks.open(_host, [state = _wake_state] () { state->wake(); }, _input.format);
	_info = readFileInfo(_input.format, _timeline.start_time, _timeline.duration);

	return TrackFailure();
}

void
FileCore::_requestChanged ()
{
	_requests.markChanged();
	_wake_state->wake();
}

void
FileCore::_reconcile (FileLock &lock)
{
	const int64_t serial = _requests.begin();

	for (TrackSlot &slot : _tracks.slots()) {
		TrackRequest &request = slot.request;
		if (!slot.enabled() || (request.reader && request.applied == request.revision)) { continue; }
		const double time = request.resume_time >= 0 ? request.resume_time : slot.position();
		request.resume_time = -1;
		if (time >= 0 && (_timeline.resume_time < 0 || time < _timeline.resume_time)) { _timeline.resume_time = time; }
		slot.visit([] (auto &track) { track.disable(); });
	}

	if (const std::optional<bool> loop = _requests.takeLoop()) {
		_controller.setLoop(*loop);
	}

	const double time = _controller.currentTime();
	std::vector<TrackRef> started;
	for (TrackSlot &slot : _tracks.slots()) {
		if (_closing) { break; }
		TrackRequest &request = slot.request;
		if (!request.reader || slot.enabled()) { continue; }
		request.applied = request.revision;
		if (!slot.visit([&] (auto &track) { return track.enable(_timeline.segment_start, request.threads, lock); })) { request.reader = false; }
		else { started.push_back(slot.track); }
	}
	if (!started.empty() && !_requests.seekPending() && !_closing) { _controller.startTracks(started, time, lock); }

	if (_requests.seekPending() && !_closing) { _controller.applySeek(*_requests.takeSeek(), lock); }

	// The serial read on entry, so requests made while the lock was released stay pending until the next pass.
	_requests.applied(serial);
	for (TrackSlot &slot : _tracks.slots()) {
		if (FeedLink *writer = slot.attachedLink()) { writer->applied(serial); }
	}

	if (_retired.empty()) { return; }
	std::vector<CodecContextPtr> retired;
	retired.swap(_retired);
	lock.unlocked([&retired] () { retired.clear(); });
}

void
FileCore::_run ()
{
	_logs.bind();
	const TrackFailure failure = _open();

	FileLock lock(_mutex);
	if (failure.code != 0) {
		_events.openFailed(failure.code, failure.message);
		return;
	}
	_opened = true;
	_events.opened();

	bool armed = false;
	while (!_closing) {
		_collectLogErrors();
		_flushReaderNotify(lock);
		if (_closing) { break; }

		// Seeks and loops are handled here rather than from JS, so a stalled JS thread never starves the reader.
		if (_requests.changed()) {
			_reconcile(lock);
			continue;
		}

		if (_controller.checkReader(lock)) { continue; }

		const StepProgress step = _scheduler.step(lock);
		if (_closing || _requests.changed() || (step.progress && !step.audio_starved)) {
			armed = false;
			continue;
		}

		if (step.active > 0 && step.all_drained) {
			_controller.finishOrWrap(lock);
			continue;
		}

		const int full = step.need_packets && !_timeline.demux_eof ? _scheduler.fullTrack() : -1;
		if (step.need_packets && !_timeline.demux_eof && full < 0) {
			_readPacket(lock);
			continue;
		}

		if (step.progress) {
			armed = false;
			continue;
		}

		// One more pass after arming, so a reader that moved before the flags were set isn't missed.
		if (!armed && _scheduler.armWriters()) {
			armed = true;
			continue;
		}
		armed = false;

		_sleep(full, lock);
	}
}

void
FileCore::_readPacket (FileLock &lock)
{
	const int error = _demuxer.readOne(lock);
	_collectLogErrors();
	_stall.demuxed();
	if (error >= 0 || error == AVERROR_EOF || error == AVERROR_EXIT || _closing) { return; }
	_demuxer.fail(_readError(error));
	reportError(_demuxer.failure().code, _demuxer.failure().message, true, -1);
}

void
FileCore::_sleep (int full, FileLock &lock)
{
	StallMonitor::Deadline deadline;
	if (_stall.due(full, &deadline)) {
		_events.stall(full);
		return;
	}
	StallMonitor::readerDeadline(_tracks.audio(), &deadline);

	lock.unlocked([this, &deadline] () {
		WakeState &state = *_wake_state;
		std::unique_lock<std::mutex> wake_lock(state.mutex);
		if (deadline) { state.cond.wait_until(wake_lock, *deadline, [&state] () { return state.woken; }); }
		else { state.cond.wait(wake_lock, [&state] () { return state.woken; }); }
		state.woken = false;
	});
}


void
FileCore::_flushReaderNotify (FileLock &lock)
{
	std::vector<std::pair<FeedRef, uint32_t>> feeds;
	for (TrackSlot &slot : _tracks.slots()) {
		FeedLink *writer = slot.link();
		if (!writer) { continue; }
		const uint32_t notify = writer->takeReaderNotify();
		if (notify) { feeds.emplace_back(writer->feed(), notify); }
	}
	if (feeds.empty()) { return; }
	lock.unlocked([&feeds] () {
		for (const auto &feed : feeds) { feed.first->wakeReaders(feed.second); }
	});
}


FileEvents
FileCore::takeEvents ()
{
	std::unique_lock<std::mutex> lock(_mutex);
	return _events.take();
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
		if (!_tracks.has(index)) { return { "ERR_TRACK_TYPE", "invalid track" }; }
		const TrackSlot *target = _tracks.slot(index);
		if (index >= 0 && target && (target->request.reader || target->attachedLink())) { return { "ERR_TRACK_BUSY", "track already has a reader" }; }
		for (TrackSlot &slot : _tracks.slots()) {
			FeedLink *writer = slot.attachedLink();
			if (writer && writer->id() == feed.control.id) { return { "ERR_ALREADY_ATTACHED", "the feed is already attached to this file" }; }
		}
		if (index < 0) {
			if (type == AVMEDIA_TYPE_VIDEO) { return { "ERR_TRACK_TYPE", "a video feed needs a video track" }; }
			if (target->request.reader) { return { "ERR_ALREADY_ATTACHED", "the file is already attached to a feed without a track" }; }
		}
		else {
			if (_info.tracks[index].type != type) { return { "ERR_TRACK_TYPE", type == AVMEDIA_TYPE_VIDEO ? "not a video track" : "not an audio track" }; }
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
	writer.request(_requests.serial(), _requests.seekSerial());
	writer.applied(_requests.appliedSerial());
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
		if (_closed || !_tracks.has(static_cast<int>(index))) { return; }
		const TrackSlot *slot = _tracks.slot(static_cast<int>(index));
		if (!slot) { return; }
		writer = slot->attachedLink();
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
		TrackSlot &slot = *_tracks.slot(index);
		double time = -1;
		if (writer && writer->attached()) {
			time = slot.position();
			wake = writer->detach(owned);
		}
		if (slot.enabled() && time >= 0) { slot.request.resume_time = time; }
		slot.request.reader = false;
		_requestChanged();
	}
	if (wake) { feed->wakeReaders(wake); }
}


int64_t
FileCore::seek (double time)
{
	std::unique_lock<std::mutex> lock(_mutex);
	const int64_t segment = _timeline.newSegment();
	_requests.seek({ std::max(0.0, time), segment });
	_publishRequest();
	_wake_state->wake();
	return segment;
}

int64_t
FileCore::lastSegment ()
{
	std::unique_lock<std::mutex> lock(_mutex);
	return _timeline.next_segment;
}

void
FileCore::setLoop (bool loop)
{
	std::unique_lock<std::mutex> lock(_mutex);
	_requests.setLoop(loop);
	_publishRequest();
	_wake_state->wake();
}

void
FileCore::_publishRequest ()
{
	for (TrackSlot &slot : _tracks.slots()) {
		if (FeedLink *writer = slot.attachedLink()) { writer->request(_requests.serial(), _requests.seekSerial()); }
	}
}

AttachError
FileCore::attachAudio (int index, AudioFeedStateRef feed, bool pad, int64_t *generation)
{
	AttachError error = _reserve(index, *feed, AVMEDIA_TYPE_AUDIO);
	if (error.code) { return error; }

	std::unique_lock<std::mutex> lock(_mutex);
	TrackSlot &slot = *_tracks.slot(index);
	AudioFeedWriter *audio_writer = nullptr;
	if (AudioTrack **audio = std::get_if<AudioTrack *>(&slot.track)) {
		(*audio)->setPadded(pad && _tracks.hasVideo());
		audio_writer = (*audio)->writer();
	}
	else { audio_writer = std::get<SilentTrack *>(slot.track)->writer(); }
	AudioFeedWriter &writer = *audio_writer;
	writer.attach(std::move(feed), _id, index < 0, _timeline.segment_start, _timeline.segment, _timeline.duration);
	_attached(slot, writer, 0);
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
	TrackSlot &slot = *_tracks.slot(index);
	VideoFeedWriter &writer = *std::get<VideoTrack *>(slot.track)->writer();
	writer.attach(std::move(feed), _id, _timeline.segment, info.display_width, info.display_height);
	_attached(slot, writer, threads);
	*generation = writer.generation();
	return AttachError();
}

std::vector<int>
FileCore::attachedTracks ()
{
	std::vector<int> result;
	std::unique_lock<std::mutex> lock(_mutex);
	if (!_opened || _closed) { return result; }
	for (TrackSlot &slot : _tracks.slots()) {
		if (slot.attachedLink()) { result.push_back(slot.index); }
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
		for (TrackSlot &slot : _tracks.slots()) {
			FeedLink *attached = slot.attachedLink();
			if (!attached || attached->id() != id) { continue; }
			writer = attached;
			feed = attached->feed();
			index = slot.index;
		}
	}
	if (writer) { _disable(index, writer, feed); }
}
