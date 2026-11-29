#include "video-feed-reader.h"


Napi::Value
initVideoFeed (const Napi::CallbackInfo &info)
{
	return writeFeedId(info.Env(), info[0], createVideoFeedState()->control.id);
}

Napi::Function
VideoFeedReader::init (Napi::Env env)
{
	return _define(env, "VideoFeedReader", {
		InstanceMethod<&VideoFeedReader::tryRead>("tryRead"),
		InstanceMethod<&VideoFeedReader::at>("at"),
		InstanceMethod<&VideoFeedReader::release>("release"),
		InstanceMethod<&VideoFeedReader::ready>("ready"),
		InstanceAccessor<&VideoFeedReader::getEnded>("ended"),
		InstanceAccessor<&VideoFeedReader::getAttached>("attached"),
	});
}

VideoFeedReader::VideoFeedReader (const Napi::CallbackInfo &info)
	: FeedReaderBase(info)
{
	Napi::Env env = info.Env();
	VideoFeedStateRef feed = _parse(info[0], "not a video feed");
	if (!feed) { return; }
	const std::string format = info[1].As<Napi::String>().Utf8Value();
	const int width = info[2].As<Napi::Number>().Int32Value();
	const int height = info[3].As<Napi::Number>().Int32Value();
	const std::string mode = info[5].As<Napi::String>().Utf8Value();
	FrameLayout layout;
	FrameLayout::make(format, width, height, &layout);
	Napi::Array array = info[4].As<Napi::Array>();
	std::vector<uint8_t *> data;
	for (uint32_t i = 0; i < array.Length(); i++) {
		Napi::Uint8Array buffer = array.Get(i).As<Napi::Uint8Array>();
		data.push_back(buffer.Data());
		_buffers.push_back(Napi::Persistent(buffer));
	}

	if (!_claim(env, std::move(feed))) {
		_buffers.clear();
		return;
	}
	const ReadMode read_mode = mode == "read" ? ReadMode::Read : ReadMode::At;
	_core.start(layout, data, read_mode, _start(env, info[6], "media-decoders:video-feed-reader"));
}

VideoFeedReader::~VideoFeedReader ()
{
	_close();
}

Napi::Object
VideoFeedReader::_frame (Napi::Env env, int slot)
{
	const OutFrame &frame = _core.frame(slot);
	Napi::Object result = Napi::Object::New(env);
	result.Set("slot", Napi::Number::New(env, slot));
	result.Set("timestamp", Napi::Number::New(env, frame.timestamp));
	result.Set("duration", Napi::Number::New(env, frame.duration));
	result.Set("segment", Napi::Number::New(env, static_cast<double>(frame.segment)));
	result.Set("file", Napi::Number::New(env, static_cast<double>(frame.file)));
	result.Set("displayWidth", Napi::Number::New(env, frame.display_width));
	result.Set("displayHeight", Napi::Number::New(env, frame.display_height));
	result.Set("colorMatrix", Napi::String::New(env, matrixName(frame.colorspace)));
	result.Set("fullRange", Napi::Boolean::New(env, frame.range == AVCOL_RANGE_JPEG));
	result.Set("transfer", Napi::String::New(env, transferName(frame.transfer)));
	return result;
}

Napi::Value
VideoFeedReader::tryRead (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	if (!_core.open()) { return env.Null(); }
	const int slot = _core.tryRead();
	if (slot < 0) { return env.Null(); }
	return _frame(env, slot);
}

Napi::Value
VideoFeedReader::at (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	Napi::Object result = Napi::Object::New(env);
	result.Set("frame", env.Null());
	result.Set("ended", Napi::Boolean::New(env, false));
	result.Set("settled", Napi::Boolean::New(env, false));
	if (!_core.open()) { return result; }

	std::optional<uint64_t> file;
	if (!info[0].IsUndefined()) { file = static_cast<uint64_t>(info[0].As<Napi::Number>().Int64Value()); }
	std::optional<int64_t> segment;
	if (!info[1].IsUndefined()) { segment = info[1].As<Napi::Number>().Int64Value(); }
	const double time = info[2].As<Napi::Number>().DoubleValue();

	const VideoFeedAt found = _core.at(file, segment, time);
	if (found.frame >= 0) { result.Set("frame", _frame(env, found.frame)); }
	result.Set("ended", Napi::Boolean::New(env, found.ended));
	result.Set("settled", Napi::Boolean::New(env, found.settled));
	return result;
}

Napi::Value
VideoFeedReader::release (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	if (!_core.open()) { return env.Undefined(); }
	_core.release(info[0].As<Napi::Number>().Int32Value());
	return env.Undefined();
}

Napi::Value
VideoFeedReader::ready (const Napi::CallbackInfo &info)
{
	return Napi::Boolean::New(info.Env(), _core.ready());
}

Napi::Value
VideoFeedReader::getEnded (const Napi::CallbackInfo &info)
{
	return Napi::Boolean::New(info.Env(), _core.ended());
}

Napi::Value
VideoFeedReader::getAttached (const Napi::CallbackInfo &info)
{
	return Napi::Boolean::New(info.Env(), _core.attached());
}
