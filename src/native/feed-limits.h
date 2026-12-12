#ifndef _MEDIA_DECODERS_FEED_LIMITS_H_
#define _MEDIA_DECODERS_FEED_LIMITS_H_

#include <cstdint>

static constexpr int FEED_MAX_READERS = 8;
static constexpr uint32_t AUDIO_FEED_MAX_CHANNELS = 512;
static constexpr int64_t AUDIO_FEED_MIN_FRAMES = 256;
static constexpr int64_t AUDIO_FEED_MAX_SAMPLES = int64_t(1) << 28;
static constexpr int VIDEO_FEED_MAX_FRAMES = 1024;

#endif
