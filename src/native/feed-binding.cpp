#include "feed-binding.h"
#include <cstring>


bool
feedIdFromValue (const Napi::Value &value, uint64_t *id)
{
	Napi::Env env = value.Env();
	uint64_t words[2] = { 0, 0 };
	if (value.IsTypedArray() && value.As<Napi::TypedArray>().TypedArrayType() == napi_uint8_array) {
		Napi::Uint8Array array = value.As<Napi::Uint8Array>();
		if (array.ByteLength() >= FEED_ID_SIZE) { std::memcpy(words, array.Data(), sizeof(words)); }
	}
	if (words[1] == 0) {
		NAPI_THROW(Napi::TypeError::New(env, "not a feed"), false);
	}
	// Each loaded copy of the addon has its own FeedHub, so an id from another copy would look up the wrong feed.
	if (words[1] != FeedHub::tag()) {
		Napi::Error error = Napi::Error::New(env, "the feed was created by a different copy of @kmamal/media-decoders, so the package is installed more than once; make every package that uses it share one copy");
		error.Set("code", Napi::String::New(env, "ERR_FOREIGN_FEED"));
		NAPI_THROW(error, false);
	}
	*id = words[0];
	return true;
}

FeedRef
feedFromValue (const Napi::Value &value)
{
	Napi::Env env = value.Env();
	uint64_t id = 0;
	if (!feedIdFromValue(value, &id)) { return nullptr; }
	FeedRef feed = FeedHub::find(id);
	if (!feed) {
		Napi::Error error = Napi::Error::New(env, "the feed is destroyed");
		error.Set("code", Napi::String::New(env, "ERR_FEED_DESTROYED"));
		NAPI_THROW(error, nullptr);
	}
	return feed;
}

Napi::Value
writeFeedId (Napi::Env env, const Napi::Value &value, uint64_t id)
{
	Napi::Uint8Array array = value.As<Napi::Uint8Array>();
	if (array.ByteLength() < FEED_ID_SIZE) {
		FeedHub::destroy(id);
		NAPI_THROW(Napi::Error::New(env, "feed buffer too small"), Napi::Value());
	}
	const uint64_t words[2] = { id, FeedHub::tag() };
	std::memcpy(array.Data(), words, sizeof(words));
	return env.Undefined();
}

Napi::Value
destroyFeed (const Napi::CallbackInfo &info)
{
	Napi::Env env = info.Env();
	uint64_t id = 0;
	if (!feedIdFromValue(info[0], &id)) { return Napi::Value(); }
	return Napi::Boolean::New(env, FeedHub::destroy(id));
}
