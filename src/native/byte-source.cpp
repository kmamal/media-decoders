#include "byte-source.h"
#include "ffmpeg.h"
#include <algorithm>


Napi::Function
ByteSource::init (Napi::Env env)
{
	return DefineClass(env, "ByteSource", {
		InstanceMethod<&ByteSource::push>("push"),
		InstanceMethod<&ByteSource::end>("end"),
		InstanceMethod<&ByteSource::fail>("fail"),
		InstanceMethod<&ByteSource::setSize>("setSize"),
		InstanceMethod<&ByteSource::size>("size"),
		InstanceMethod<&ByteSource::restart>("restart"),
		InstanceMethod<&ByteSource::takeEvents>("takeEvents"),
		InstanceMethod<&ByteSource::bufferedRanges>("bufferedRanges"),
		InstanceMethod<&ByteSource::close>("close"),
	});
}

ByteSource::ByteSource (const Napi::CallbackInfo &info)
	: CloseableWrap<ByteSource>(info)
	, state(std::make_shared<ByteSourceState>())
{
	Napi::Env env = info.Env();
	Napi::Object options = info[0].As<Napi::Object>();
	Napi::Function callback = info[1].As<Napi::Function>();

	Napi::Value size = options.Get("size");
	state->size = size.IsNumber() ? size.As<Napi::Number>().Int64Value() : -1;
	Napi::Value window = options.Get("window");
	if (window.IsObject()) {
		Napi::Object limits = window.As<Napi::Object>();
		state->windowed = true;
		state->ahead_limit = limits.Get("ahead").As<Napi::Number>().Int64Value();
		state->behind_limit = limits.Get("behind").As<Napi::Number>().Int64Value();
	}

	Napi::ThreadSafeFunction tsfn = Napi::ThreadSafeFunction::New(env, callback, "media-decoders:byte-source", 0, 1);
	tsfn.Unref(env);
	state->notify = [tsfn] () mutable { tsfn.NonBlockingCall(); };
	state->on_close = [tsfn] () mutable { tsfn.Release(); };
}

ByteSource::~ByteSource ()
{
	_close();
}

Napi::Value
ByteSource::push (const Napi::CallbackInfo &info)
{
	const int64_t offset = info[0].As<Napi::Number>().Int64Value();
	Napi::Uint8Array array = info[1].As<Napi::Uint8Array>();
	const uint8_t *data = array.Data();
	const size_t length = array.ByteLength();

	std::unique_lock<std::mutex> lock(state->mutex);
	if (state->closed) { return Napi::Boolean::New(info.Env(), false); }

	if (length > 0) {
		auto &chunk = state->chunks[offset];
		if (chunk.size() < length) { chunk.assign(data, data + length); }
		state->max_chunk = std::max(state->max_chunk, static_cast<int64_t>(length));
	}
	state->stream_end = std::max(state->stream_end, offset + static_cast<int64_t>(length));
	state->cond.notify_all();

	const bool want_more = !state->windowed
		|| state->stream_end - state->position < state->ahead_limit;
	if (!want_more) { state->full = true; }
	return Napi::Boolean::New(info.Env(), want_more);
}

Napi::Value
ByteSource::end (const Napi::CallbackInfo &info)
{
	std::unique_lock<std::mutex> lock(state->mutex);
	if (state->size < 0) { state->size = state->stream_end; }
	state->cond.notify_all();
	return info.Env().Undefined();
}

Napi::Value
ByteSource::fail (const Napi::CallbackInfo &info)
{
	std::string message = info[0].As<Napi::String>().Utf8Value();
	std::unique_lock<std::mutex> lock(state->mutex);
	state->error = message.empty() ? "error" : message;
	state->cond.notify_all();
	return info.Env().Undefined();
}

Napi::Value
ByteSource::setSize (const Napi::CallbackInfo &info)
{
	std::unique_lock<std::mutex> lock(state->mutex);
	state->size = info[0].As<Napi::Number>().Int64Value();
	state->cond.notify_all();
	return info.Env().Undefined();
}

Napi::Value
ByteSource::size (const Napi::CallbackInfo &info)
{
	std::unique_lock<std::mutex> lock(state->mutex);
	return Napi::Number::New(info.Env(), static_cast<double>(state->size));
}

Napi::Value
ByteSource::restart (const Napi::CallbackInfo &info)
{
	const int64_t offset = info[0].As<Napi::Number>().Int64Value();
	std::unique_lock<std::mutex> lock(state->mutex);
	state->stream_end = offset;
	state->requested = -1;
	state->full = false;
	state->error.clear();
	state->evict();
	state->cond.notify_all();
	return info.Env().Undefined();
}

Napi::Value
ByteSource::takeEvents (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	Napi::Object result = Napi::Object::New(env);
	std::unique_lock<std::mutex> lock(state->mutex);
	result.Set("request", state->request_pending
		? Napi::Number::New(env, static_cast<double>(state->requested))
		: env.Null());
	result.Set("space", Napi::Boolean::New(env, state->space_pending));
	state->request_pending = false;
	state->space_pending = false;
	return result;
}

Napi::Value
ByteSource::bufferedRanges (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	Napi::Array result = Napi::Array::New(env);
	std::unique_lock<std::mutex> lock(state->mutex);
	int64_t start = -1;
	int64_t end = -1;
	uint32_t index = 0;
	const auto flush = [&] () {
		if (start < 0) { return; }
		Napi::Array range = Napi::Array::New(env, 2);
		range.Set(0u, Napi::Number::New(env, static_cast<double>(start)));
		range.Set(1u, Napi::Number::New(env, static_cast<double>(end)));
		result.Set(index++, range);
	};
	for (const auto &[ chunk_start, chunk ] : state->chunks) {
		const int64_t chunk_end = chunk_start + static_cast<int64_t>(chunk.size());
		if (start >= 0 && chunk_start <= end) {
			end = std::max(end, chunk_end);
			continue;
		}
		flush();
		start = chunk_start;
		end = chunk_end;
	}
	flush();
	return result;
}

Napi::Value
ByteSource::close (const Napi::CallbackInfo &info)
{
	state->close();
	return info.Env().Undefined();
}

Napi::Value
copyBytes (const Napi::CallbackInfo &info)
{
	Napi::Uint8Array array = info[0].As<Napi::Uint8Array>();
	const uint8_t *data = array.Data();
	auto *bytes = new std::vector<uint8_t>(data, data + array.ByteLength());
	return Napi::External<std::vector<uint8_t>>::New(info.Env(), bytes, [] (Napi::Env, std::vector<uint8_t> *bytes) { delete bytes; });
}

InputSource
inputSourceFrom (Napi::Value value)
{
	InputSource input;
	if (value.IsString()) {
		input.path = value.As<Napi::String>().Utf8Value();
	}
	else if (value.IsExternal()) {
		input.bytes = std::move(*value.As<Napi::External<std::vector<uint8_t>>>().Data());
	}
	else if (value.IsTypedArray()) {
		Napi::Uint8Array array = value.As<Napi::Uint8Array>();
		const uint8_t *data = array.Data();
		input.bytes.assign(data, data + array.ByteLength());
	}
	else {
		input.source = ByteSource::Unwrap(value.As<Napi::Object>())->state;
	}
	return input;
}
