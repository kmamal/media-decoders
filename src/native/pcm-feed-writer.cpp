#include "pcm-feed-writer.h"
#include "feed-binding.h"
#include <cmath>
#include <limits>
#include <algorithm>


static constexpr double SMOOTHING = 0.02;
static constexpr double GAIN = 0.01;
static constexpr double MAX_CORRECTION = 0.002;
static constexpr int PHASE_SHIFT = 10;

Napi::Function
PcmFeedWriter::init (Napi::Env env)
{
	return DefineClass(env, "PcmFeedWriter", {
		InstanceMethod<&PcmFeedWriter::write>("write"),
		InstanceMethod<&PcmFeedWriter::end>("end"),
		InstanceAccessor<&PcmFeedWriter::getEnded>("ended"),
	});
}

PcmFeedWriter::PcmFeedWriter (const Napi::CallbackInfo &info)
	: Napi::ObjectWrap<PcmFeedWriter>(info)
{
	Napi::Env env = info.Env();
	FeedRef feed = feedFromValue(info[0]);
	if (env.IsExceptionPending()) { return; }
	AudioFeedStateRef audio = feedAs<AudioFeedState>(feed);
	if (!audio) {
		NAPI_THROW_VOID(Napi::TypeError::New(env, "not an audio feed"));
	}
	_rate = info[1].As<Napi::Number>().Int32Value();
	_latency = info[2].As<Napi::Number>().DoubleValue();

	if (!audio->setWriter(this, [] () {})) {
		Napi::Error error = Napi::Error::New(env, "the feed is already attached to a writer");
		error.Set("code", Napi::String::New(env, "ERR_ALREADY_ATTACHED"));
		NAPI_THROW_VOID(error);
	}
	_frame = av_frame_alloc();
	_feed = std::move(audio);
	_writer.attach(_feed, FeedHub::nextSource(), false, 0, 0, std::numeric_limits<double>::infinity());
	_flushWakes();
}

PcmFeedWriter::~PcmFeedWriter ()
{
	_release();
	av_frame_free(&_frame);
}

void
PcmFeedWriter::_release ()
{
	if (!_feed) { return; }
	if (!_ended) { _writer.finish(); }
	_ended = true;
	_feed->clearWriter(this);
	const uint32_t wake = _writer.takeReaderNotify() | _writer.detach(false);
	_feed->wakeReaders(wake);
	_feed.reset();
}

void
PcmFeedWriter::_flushWakes ()
{
	_feed->wakeReaders(_writer.takeReaderNotify());
}

bool
PcmFeedWriter::_configure (int s, int in_channels, int out_channels)
{
	Slot &slot = _slots[s];
	_frame->sample_rate = _rate;
	_frame->format = AV_SAMPLE_FMT_FLTP;
	av_channel_layout_uninit(&_frame->ch_layout);
	av_channel_layout_default(&_frame->ch_layout, in_channels);
	if (slot.resampler.configure(_frame, _writer.rate(s), out_channels, PHASE_SHIFT) < 0) { return false; }
	slot.in_channels = in_channels;
	slot.out_channels = out_channels;
	slot.out.resize(out_channels);
	_writer.setChannels(s, out_channels, 0);
	return true;
}

void
PcmFeedWriter::_writeSlot (int s, const float *const *planes, int channels, int64_t frames)
{
	Slot &slot = _slots[s];
	const int out_channels = _writer.outputChannels(s, channels);
	if ((!slot.resampler.swr || slot.in_channels != channels || slot.out_channels != out_channels) && !_configure(s, channels, out_channels)) { return; }

	const int rate = _writer.rate(s);
	const int64_t capacity = _writer.capacity(s);
	const int64_t chunk = static_cast<int64_t>(std::ceil(static_cast<double>(frames) * rate / _rate));
	slot.chunk = std::max(slot.chunk, chunk);
	if (slot.base == 0) { slot.base = static_cast<int64_t>(std::ceil(_latency * rate)); }
	const int64_t target = std::max<int64_t>(1, std::min(slot.base + 2 * slot.chunk, capacity / 2));

	int64_t fill = capacity - _writer.freeFrames(s);
	if (fill > std::max(capacity / 2, 2 * target)) {
		_writer.trim(s, target);
		fill = capacity - _writer.freeFrames(s);
		slot.fill = static_cast<double>(fill);
	}
	if (!slot.primed || fill == 0) {
		if (slot.primed) { slot.base = std::min(capacity / 2, slot.base * 3 / 2); }
		fill += _writer.write(s, nullptr, std::max<int64_t>(0, target - fill));
		slot.primed = true;
		slot.fill = static_cast<double>(fill);
	}
	slot.fill += (static_cast<double>(fill) - slot.fill) * SMOOTHING;
	const double correction = std::clamp((slot.fill - static_cast<double>(target)) / static_cast<double>(target) * GAIN, -MAX_CORRECTION, MAX_CORRECTION);
	swr_set_compensation(slot.resampler.swr, static_cast<int>(-std::lround(correction * rate)), rate);

	const int room = swr_get_out_samples(slot.resampler.swr, static_cast<int>(frames));
	if (room <= 0) { return; }
	std::vector<float *> out(out_channels);
	for (int c = 0; c < out_channels; c++) {
		if (static_cast<int>(slot.out[c].size()) < room) { slot.out[c].resize(room); }
		out[c] = slot.out[c].data();
	}
	const int count = swr_convert(slot.resampler.swr, reinterpret_cast<uint8_t **>(out.data()), room, reinterpret_cast<const uint8_t **>(const_cast<const float **>(planes)), static_cast<int>(frames));
	if (count <= 0) { return; }
	if (_writer.freeFrames(s) < count) { _writer.trim(s, target); }
	_writer.write(s, out.data(), count);
}

Napi::Value
PcmFeedWriter::write (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	if (!_feed || _ended) { return env.Undefined(); }
	Napi::Array array = info[0].As<Napi::Array>();
	const int channels = static_cast<int>(array.Length());
	std::vector<Napi::Float32Array> arrays(channels);
	std::vector<const float *> planes(channels);
	int64_t frames = std::numeric_limits<int64_t>::max();
	for (int c = 0; c < channels; c++) {
		arrays[c] = array.Get(static_cast<uint32_t>(c)).As<Napi::Float32Array>();
		planes[c] = arrays[c].Data();
		frames = std::min<int64_t>(frames, static_cast<int64_t>(arrays[c].ElementLength()));
	}
	if (channels == 0 || frames <= 0) { return env.Undefined(); }

	double time = 0;
	_writer.takeReaderChange(0, &time);
	const uint32_t added = _writer.takeAdded();
	for (int s = 0; s < AudioFeedWriter::SLOTS; s++) {
		if (added & (1u << s)) {
			Slot &slot = _slots[s];
			slot.resampler.reset();
			slot.in_channels = 0;
			slot.out_channels = 0;
			slot.primed = false;
			slot.base = 0;
			slot.chunk = 0;
		}
	}
	_writer.trackProgress();
	for (int s = 0; s < AudioFeedWriter::SLOTS; s++) {
		if (_writer.live(s)) { _writeSlot(s, planes.data(), channels, frames); }
	}
	_flushWakes();
	return env.Undefined();
}

Napi::Value
PcmFeedWriter::end (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	_release();
	return env.Undefined();
}

Napi::Value
PcmFeedWriter::getEnded (const Napi::CallbackInfo &info)
{
	return Napi::Boolean::New(info.Env(), _ended);
}
