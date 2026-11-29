#ifndef _MEDIA_DECODERS_FEED_BINDING_H_
#define _MEDIA_DECODERS_FEED_BINDING_H_

// The N-API side of the feeds, kept out of feed.h so the native tests can build without Node.
#include <napi.h>
#include "feed.h"
#include <cstdint>

bool feedIdFromValue (const Napi::Value &value, uint64_t *id);
FeedRef feedFromValue (const Napi::Value &value);
Napi::Value writeFeedId (Napi::Env env, const Napi::Value &value, uint64_t id);
Napi::Value destroyFeed (const Napi::CallbackInfo &info);

#endif // _MEDIA_DECODERS_FEED_BINDING_H_
