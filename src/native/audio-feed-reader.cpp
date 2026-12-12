#include "audio-feed-reader.h"
#include <vector>
#include <cmath>
#include <limits>
#include <algorithm>


Napi::Value
initAudioFeed (const Napi::CallbackInfo &info)
{
	return writeFeedId(info.Env(), info[0], createAudioFeedState()->control.id);
}

Napi::Value
audioPosition (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	AudioFeedStateRef feed = feedAs<AudioFeedState>(feedFromValue(info[0]));
	if (env.IsExceptionPending()) { return env.Undefined(); }
	if (!feed) {
		NAPI_THROW(Napi::TypeError::New(env, "not a feed"), Napi::Value());
	}

	const double lag = info[1].As<Napi::Number>().DoubleValue();

	const AudioFeedPosition position = audioFeedPosition(feed.get(), lag);
	Napi::Object result = Napi::Object::New(env);
	result.Set("file", Napi::Number::New(env, position.has ? static_cast<double>(position.file) : -1));
	result.Set("generation", Napi::Number::New(env, static_cast<double>(position.generation)));
	result.Set("segment", Napi::Number::New(env, static_cast<double>(position.segment)));
	result.Set("time", Napi::Number::New(env, position.time));
	result.Set("ended", Napi::Boolean::New(env, position.ended));
	return result;
}


Napi::Function
AudioFeedReader::init (Napi::Env env)
{
	return _define(env, "AudioFeedReader", {
		InstanceMethod<&AudioFeedReader::read>("read"),
		InstanceMethod<&AudioFeedReader::readBlock>("readBlock"),
		InstanceMethod<&AudioFeedReader::ready>("ready"),
		InstanceAccessor<&AudioFeedReader::getChannels>("channels"),
		InstanceAccessor<&AudioFeedReader::getEnded>("ended"),
		InstanceAccessor<&AudioFeedReader::getPrimary>("primary"),
	});
}

AudioFeedReader::AudioFeedReader (const Napi::CallbackInfo &info)
	: FeedReaderBase(info)
{
	Napi::Env env = info.Env();
	AudioFeedStateRef feed = _parse(info[0], "not a feed");
	if (!feed) { return; }
	const int rate = info[1].As<Napi::Number>().Int32Value();
	const int channels = info[2].As<Napi::Number>().Int32Value();
	const bool fixed = info[3].ToBoolean();
	const double buffer = info[4].As<Napi::Number>().DoubleValue();
	const double frames = std::max(static_cast<double>(AUDIO_FEED_MIN_FRAMES), std::ceil(buffer * rate));
	const bool preferred = info[6].ToBoolean();

	if (!_claim(env, std::move(feed))) { return; }
	_core.start(rate, channels, fixed, static_cast<int64_t>(frames), preferred, _start(env, info[5], "media-decoders:audio-feed-reader"));
}

AudioFeedReader::~AudioFeedReader ()
{
	_close();
}

static uint32_t
collectPlanes (Napi::Array planes, uint32_t available, std::vector<float *> *out, size_t *frames)
{
	const uint32_t length = planes.Length();
	const uint32_t plane_count = std::min(length, available);
	std::vector<Napi::Float32Array> arrays(length);
	*frames = length > 0 ? std::numeric_limits<size_t>::max() : 0;
	for (uint32_t i = 0; i < length; i++) {
		arrays[i] = planes.Get(i).As<Napi::Float32Array>();
		*frames = std::min(*frames, arrays[i].ElementLength());
	}
	out->resize(plane_count);
	for (uint32_t i = 0; i < length; i++) {
		float *data = arrays[i].Data();
		const size_t size = arrays[i].ElementLength();
		if (i < plane_count) {
			(*out)[i] = data;
			std::fill(data + *frames, data + size, 0.0f);
		}
		else {
			std::fill_n(data, size, 0.0f);
		}
	}
	return plane_count;
}

Napi::Value
AudioFeedReader::read (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	Napi::Array planes = info[0].As<Napi::Array>();
	const double rate = info[1].As<Napi::Number>().DoubleValue();
	const double gain = info[2].As<Napi::Number>().DoubleValue();
	const bool preserve_pitch = info[3].ToBoolean();

	std::vector<float *> out;
	size_t frames = 0;
	const uint32_t plane_count = collectPlanes(planes, static_cast<uint32_t>(_core.outputChannels()), &out, &frames);

	const size_t written = _core.read(out.data(), plane_count, frames, rate, gain, preserve_pitch);
	return Napi::Number::New(env, static_cast<double>(written));
}

Napi::Value
AudioFeedReader::readBlock (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	std::vector<float *> out;
	uint32_t plane_count = 0;
	size_t stride = 1;
	size_t frames = 0;
	const uint32_t available = static_cast<uint32_t>(_core.outputChannels());
	if (info[0].IsTypedArray()) {
		Napi::Float32Array array = info[0].As<Napi::Float32Array>();
		const uint32_t channels = std::max<uint32_t>(1, info[1].ToNumber().Uint32Value());
		plane_count = std::min<uint32_t>(channels, available);
		stride = channels;
		frames = array.ElementLength() / channels;
		std::fill_n(array.Data(), array.ElementLength(), 0.0f);
		out.resize(plane_count);
		for (uint32_t c = 0; c < plane_count; c++) { out[c] = array.Data() + c; }
	}
	else {
		plane_count = collectPlanes(info[0].As<Napi::Array>(), available, &out, &frames);
	}

	const int64_t expected = info[2].IsNumber() ? info[2].As<Napi::Number>().Int64Value() : -1;
	AudioFeedReadInfo read_info;
	const size_t written = _core.readBlock(out.data(), plane_count, stride, frames, expected, &read_info);
	Napi::Object result = Napi::Object::New(env);
	result.Set("frames", Napi::Number::New(env, static_cast<double>(written)));
	result.Set("timestamp", Napi::Number::New(env, read_info.timestamp));
	result.Set("segment", Napi::Number::New(env, static_cast<double>(read_info.segment)));
	result.Set("entry", Napi::Number::New(env, static_cast<double>(read_info.entry)));
	return result;
}

// A promise rather than a blocking read, because an offline reader may run on the thread that feeds the file's byte source.
Napi::Value
AudioFeedReader::ready (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	const double frames = std::max(1.0, info[0].As<Napi::Number>().DoubleValue());
	const double rate = info[1].As<Napi::Number>().DoubleValue();
	return Napi::Boolean::New(env, _core.ready(frames, rate, info[2].ToBoolean()));
}

Napi::Value
AudioFeedReader::getChannels (const Napi::CallbackInfo &info)
{
	return Napi::Number::New(info.Env(), _core.channels());
}

Napi::Value
AudioFeedReader::getEnded (const Napi::CallbackInfo &info)
{
	return Napi::Boolean::New(info.Env(), _core.ended());
}

Napi::Value
AudioFeedReader::getPrimary (const Napi::CallbackInfo &info)
{
	return Napi::Boolean::New(info.Env(), _core.primary());
}
