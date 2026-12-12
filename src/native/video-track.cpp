#include "video-track.h"
#include "threaded-decoder.h"
#include "time-epsilon.h"
#include <cmath>
#include <algorithm>


VideoTrack::VideoTrack (const TrackHost &host, std::function<void ()> wake_file, int index, AVStream *stream, AVFormatContext *format)
	: StreamTrack(host, index, stream)
	, _wake_file(std::move(wake_file))
	, _format(format)
{
	_output.setOrientation(Orientation::of(stream->codecpar));
}

bool
VideoTrack::enable (double segment_start, int threads, FileLock &lock)
{
	_begin(segment_start, threads);
	if (!_decoder) { _decoder = std::make_unique<ThreadedDecoder>(_wake_file); }
	const int scaler_threads = _threads <= 2 ? _threads : std::max(1, _threads / 4);
	const int decoder_threads = _threads <= 2 ? 1 : _threads - scaler_threads;
	_output.configure(scaler_threads);
	if (!_started(_decoder->open(stream->codecpar, stream->time_base, decoder_threads, lock))) { return false; }
	_opened();
	return true;
}

void
VideoTrack::_opened ()
{
	const AVCodecParameters *params = stream->codecpar;
	_params.time_base = stream->time_base;
	const AVRational rate = av_guess_frame_rate(_format, stream, nullptr);
	_params.frame_duration = rate.num > 0 ? av_q2d(av_inv_q(rate)) : 1.0 / 25;
	const AVCodecDescriptor *descriptor = avcodec_descriptor_get(params->codec_id);
	_params.in_order = descriptor && !(descriptor->props & AV_CODEC_PROP_REORDER);
	_params.full_range = params->color_range == AVCOL_RANGE_JPEG;
	_params.colorspace = defaultColorspace(params->color_space, params->height);
	_params.range = defaultRange(params->color_range);
	_params.transfer = params->color_trc;
}

void
VideoTrack::disable ()
{
	clear(false);
	_stop();
	_output.reset();
	_ready.clear();
}

void
VideoTrack::clear (bool keep_ready)
{
	if (!keep_ready) {
		for (const OutFrame &frame : _ready) { _writer.takeBack(frame); }
		_ready.clear();
	}
	av_frame_unref(_pending_frame.get());
	_has_pending = false;
	_sent.clear();
	_sent_valid = true;
	_clearStream();
	_last_decoded = -1;
}

void
VideoTrack::restart (double time, bool keep_ready)
{
	clear(keep_ready);
	_segment_start = time;
}

void
VideoTrack::reopen ()
{
	if (_reopenStream() && _writer.attached()) { _writer.reopen(); }
}

AVDiscard
VideoTrack::skipPacket (const AVPacket &packet)
{
	// Packets of frames that end before the reader's position and that no other frame refers to, which many H.264 and HEVC files have, aren't even decoded, so a display that falls behind catches up on decoding too.
	if (packet.pts == AV_NOPTS_VALUE || packet.duration <= 0) { return AVDISCARD_DEFAULT; }
	const double end = toSeconds(packet.pts + packet.duration, _params.time_base) - _timeline.start_time;
	return _writer.behindReader(_timeline.segment, end) ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
}

void
VideoTrack::packetSent (int64_t pts, bool skipped)
{
	if (!_params.in_order || !_sent_valid) { return; }
	if (pts == AV_NOPTS_VALUE) {
		_sent_valid = false;
		_sent.clear();
		return;
	}
	_sent.push_back({ pts, skipped });
}

VideoTrack::Next
VideoTrack::_nextFromPackets (int64_t pts, double *next)
{
	if (!_params.in_order || !_sent_valid || pts == AV_NOPTS_VALUE) { return Next::Unknown; }
	while (!_sent.empty() && _sent.front().pts <= pts) { _sent.pop_front(); }
	if (!_sent.empty()) {
		if (_sent.front().skipped) { return Next::Unknown; }
		*next = toSeconds(_sent.front().pts, _params.time_base) - _timeline.start_time;
		return Next::Known;
	}
	return _timeline.demux_eof && _packets.empty() ? Next::Last : Next::Unknown;
}

void
VideoTrack::_prune ()
{
	if (!_writer.hasBlock()) { return; }
	_ready.erase(
		std::remove_if(_ready.begin(), _ready.end(), [this] (const OutFrame &frame) { return !_writer.isReady(frame); }),
		_ready.end());
}

double
VideoTrack::_nextTime ()
{
	_prune();
	if (!_ready.empty()) { return _ready.front().timestamp; }
	if (_converting >= 0) { return _converting; }
	if (_has_pending) { return _pending.timestamp; }
	if (_last_decoded >= 0) { return _last_decoded + _last_duration; }
	return _segment_start;
}

bool
VideoTrack::takeReaderChange (double *time)
{
	if (!_writer.readerChanged()) { return false; }
	_prune();
	double next = -1;
	const bool changed = _writer.takeReaderChange([&] () {
		for (auto it = _ready.rbegin(); it != _ready.rend(); ++it) {
			if (_writer.takeBack(*it)) { next = it->timestamp; }
		}
		if (next < 0) { next = _nextTime(); }
	});
	double sampled = 0;
	bool every = false;
	if (_writer.readerPosition(_timeline.segment, &sampled, &every)) {
		sampled = std::max(_timeline.segment_start, sampled);
		next = every ? sampled : std::min(next, sampled);
	}
	if (changed) { _ready.clear(); }
	else { _prune(); }
	if (!changed || !enabled()) { return false; }
	*time = next;
	return true;
}

bool
VideoTrack::canSeekForward (double time, int64_t segment)
{
	if (drained() || _last_decoded < 0) { return false; }

	const double earliest = _nextTime();
	if (!_ready.empty() && _ready.front().segment != segment) { return false; }
	if (time < earliest - TIME_EPSILON) { return false; }

	const double start_time = _timeline.start_time;
	const AVRational time_base = stream->time_base;
	const int64_t target = static_cast<int64_t>(std::llround((time + start_time) / av_q2d(time_base)));
	const int entry_index = av_index_search_timestamp(stream, target, AVSEEK_FLAG_BACKWARD);
	const AVIndexEntry *entry = entry_index >= 0 ? avformat_index_get_entry(stream, entry_index) : nullptr;
	if (entry) {
		const double keyframe = toSeconds(entry->timestamp, time_base) - start_time;
		if (keyframe > _last_decoded + TIME_EPSILON) { return false; }
	}
	else if (time - _last_decoded > 1.0) {
		return false;
	}
	return true;
}

void
VideoTrack::seekForward (double time, int64_t segment)
{
	std::deque<OutFrame> kept;
	for (OutFrame &frame : _ready) {
		if (frame.timestamp + frame.duration <= time + TIME_EPSILON) {
			_writer.takeBack(frame);
			continue;
		}
		if (!_writer.relabel(frame, segment)) { continue; }
		frame.segment = segment;
		kept.push_back(frame);
	}
	_ready = std::move(kept);
	_segment_start = time;
	_first_in_segment = false;
}

void
VideoTrack::cutAfter (int64_t segment)
{
	clear(true);
	_markCut();
	std::deque<OutFrame> kept;
	for (const OutFrame &frame : _ready) {
		if (frame.segment > segment) { _writer.takeBack(frame); }
		else { kept.push_back(frame); }
	}
	_ready = std::move(kept);
	_writer.cutAfter(segment);
}
