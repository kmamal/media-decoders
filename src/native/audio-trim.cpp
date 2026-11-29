#include "audio-trim.h"
#include "time-epsilon.h"
#include <cmath>
#include <algorithm>


void
AudioTrim::open (const AVStream *stream, double start_time)
{
	_time_base = stream->time_base;
	_start_time = start_time;
}

TrimmedFrame
AudioTrim::trim (const AVFrame *frame, double fallback_time, double from, bool snap)
{
	const double rate = frame->sample_rate;
	const bool timed = frame->best_effort_timestamp != AV_NOPTS_VALUE;
	TrimmedFrame result;
	result.time = timed ? toSeconds(frame->best_effort_timestamp, _time_base) - _start_time : fallback_time;
	result.count = frame->nb_samples;
	const double tolerance = snap ? std::max(TIME_EPSILON, 1.5 * av_q2d(_time_base)) : TIME_EPSILON;
	if (result.count > 0 && result.time < from - tolerance) {
		const int drop = static_cast<int>(std::min<int64_t>(result.count, std::llround((from - result.time) * rate)));
		result.skip += drop;
		result.count -= drop;
		result.time += drop / rate;
	}
	return result;
}

int
AudioTrim::silenceBefore (double time, double next_time, bool first, int rate)
{
	const double gap = time - next_time;
	const double threshold = first ? 0.5 / rate : 0.02;
	if (gap <= threshold) { return 0; }
	return static_cast<int>(std::llround(gap * rate));
}

std::vector<const uint8_t *>
AudioTrim::planes (const AVFrame *frame, int skip)
{
	const AVSampleFormat format = static_cast<AVSampleFormat>(frame->format);
	const int bytes = av_get_bytes_per_sample(format);
	const int channel_count = frame->ch_layout.nb_channels;
	const bool planar = av_sample_fmt_is_planar(format);
	std::vector<const uint8_t *> result(planar ? channel_count : 1);
	for (size_t i = 0; i < result.size(); i++) {
		result[i] = frame->extended_data[i] + static_cast<size_t>(skip) * bytes * (planar ? 1 : channel_count);
	}
	return result;
}
