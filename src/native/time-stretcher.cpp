#include "time-stretcher.h"
#include <algorithm>
#include <cmath>
#include <limits>


void
TimeStretcher::configure (int sample_rate, int channels)
{
	_channels = channels;
	_seq = std::max<int64_t>(4, std::llround(sample_rate * 0.04));
	_overlap = std::max<int64_t>(1, std::llround(sample_rate * 0.01));
	_delta = std::max<int64_t>(1, std::llround(sample_rate * 0.0075));
	_in.assign(static_cast<size_t>(channels), {});
	_tail.assign(static_cast<size_t>(channels), std::vector<float>(static_cast<size_t>(_overlap)));
	_out.assign(static_cast<size_t>(channels), std::vector<float>(static_cast<size_t>(_seq)));
	_fade.resize(static_cast<size_t>(_overlap));
	const double pi = std::acos(-1.0);
	for (int64_t i = 0; i < _overlap; i++) {
		_fade[static_cast<size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(pi * (static_cast<double>(i) + 0.5) / static_cast<double>(_overlap)));
	}
	reset();
}

void
TimeStretcher::reset ()
{
	_in_len = 0;
	_t = 0;
	_cont = 0;
	_has_tail = false;
	_out_len = 0;
	_out_pos = 0;
	_out_rate = 1;
}

double
TimeStretcher::held () const
{
	return static_cast<double>(_in_len) - _t + static_cast<double>(_out_len - _out_pos) * _out_rate;
}

size_t
TimeStretcher::_need (size_t frames, double rate) const
{
	const size_t ready = _out_len - _out_pos;
	if (frames <= ready) { return 0; }
	const int64_t hop = _seq - _overlap;
	const int64_t steps = (static_cast<int64_t>(frames - ready) + hop - 1) / hop;
	const double last = _t + static_cast<double>((steps - 1) * hop) * rate;
	return static_cast<size_t>(std::max<int64_t>(0, static_cast<int64_t>(std::floor(last + 0.5)) + _delta + _seq + 2));
}

size_t
TimeStretcher::deficit (size_t frames, double rate) const
{
	const size_t need = _need(frames, rate);
	return need > _in_len ? need - _in_len : 0;
}

void
TimeStretcher::_reserve (size_t frames)
{
	for (std::vector<float> &plane : _in) {
		if (plane.size() < frames) { plane.resize(frames); }
	}
}

int64_t
TimeStretcher::_search (int64_t center) const
{
	const int64_t lo = std::max<int64_t>(0, center - _delta);
	const int64_t hi = std::max(lo, center + _delta);
	const size_t overlap = static_cast<size_t>(_overlap);
	const size_t span = static_cast<size_t>(hi - lo) + overlap;
	_mono.assign(span, 0.0f);
	_template.assign(overlap, 0.0f);
	for (int c = 0; c < _channels; c++) {
		const float *in = _in[static_cast<size_t>(c)].data() + lo;
		const float *tail = _tail[static_cast<size_t>(c)].data();
		for (size_t i = 0; i < span; i++) { _mono[i] += in[i]; }
		for (size_t i = 0; i < overlap; i++) { _template[i] += tail[i]; }
	}

	double energy = 0;
	for (size_t i = 0; i < overlap; i++) { energy += static_cast<double>(_mono[i]) * _mono[i]; }
	int64_t best = std::clamp(center, lo, hi);
	double best_score = -std::numeric_limits<double>::infinity();
	for (int64_t s = lo; s <= hi; s++) {
		const size_t offset = static_cast<size_t>(s - lo);
		if (s > lo) {
			const double gone = _mono[offset - 1];
			const double added = _mono[offset + overlap - 1];
			energy = std::max(0.0, energy - gone * gone + added * added);
		}
		double dot = 0;
		const float *candidate = _mono.data() + offset;
		for (size_t i = 0; i < overlap; i++) { dot += static_cast<double>(_template[i]) * candidate[i]; }
		const double score = dot / std::sqrt(energy + 1e-9);
		if (score > best_score || (score == best_score && std::llabs(s - center) < std::llabs(best - center))) {
			best_score = score;
			best = s;
		}
	}
	return best;
}

void
TimeStretcher::_step (double rate)
{
	const int64_t center = std::max<int64_t>(0, static_cast<int64_t>(std::floor(_t + 0.5)));
	const int64_t start = _has_tail ? _search(center) : center;
	const size_t hop = static_cast<size_t>(_seq - _overlap);
	const size_t overlap = static_cast<size_t>(_overlap);
	for (int c = 0; c < _channels; c++) {
		const float *in = _in[static_cast<size_t>(c)].data() + start;
		float *out = _out[static_cast<size_t>(c)].data();
		std::vector<float> &tail = _tail[static_cast<size_t>(c)];
		size_t i = 0;
		if (_has_tail) {
			for (; i < overlap; i++) { out[i] = tail[i] + (in[i] - tail[i]) * _fade[i]; }
		}
		for (; i < hop; i++) { out[i] = in[i]; }
		std::copy(in + hop, in + hop + overlap, tail.begin());
	}
	_out_len = hop;
	_out_pos = 0;
	_out_rate = rate;
	_has_tail = true;
	_cont = start + _seq;
	_t += static_cast<double>(hop) * rate;
	_drop();
}

void
TimeStretcher::_drop ()
{
	const int64_t keep = std::min<int64_t>(static_cast<int64_t>(std::floor(_t)) - _delta, _cont);
	const size_t drop = static_cast<size_t>(std::clamp<int64_t>(keep, 0, static_cast<int64_t>(_in_len)));
	if (drop == 0) { return; }
	for (std::vector<float> &plane : _in) {
		std::copy(plane.begin() + static_cast<std::ptrdiff_t>(drop), plane.begin() + static_cast<std::ptrdiff_t>(_in_len), plane.begin());
	}
	_in_len -= drop;
	_t -= static_cast<double>(drop);
	_cont -= static_cast<int64_t>(drop);
}

void
TimeStretcher::_flush ()
{
	const size_t ready = _out_len - _out_pos;
	const size_t tail = _has_tail ? static_cast<size_t>(_overlap) : 0;
	const size_t from = static_cast<size_t>(std::clamp<int64_t>(_cont, 0, static_cast<int64_t>(_in_len)));
	const size_t rest = _in_len - from;
	const size_t total = ready + tail + rest;
	for (int c = 0; c < _channels; c++) {
		std::vector<float> &out = _out[static_cast<size_t>(c)];
		std::vector<float> flushed(total);
		std::copy(out.begin() + static_cast<std::ptrdiff_t>(_out_pos), out.begin() + static_cast<std::ptrdiff_t>(_out_len), flushed.begin());
		std::copy(_tail[static_cast<size_t>(c)].begin(), _tail[static_cast<size_t>(c)].begin() + static_cast<std::ptrdiff_t>(tail), flushed.begin() + static_cast<std::ptrdiff_t>(ready));
		const float *in = _in[static_cast<size_t>(c)].data() + from;
		std::copy(in, in + rest, flushed.begin() + static_cast<std::ptrdiff_t>(ready + tail));
		if (out.size() < total) { out.resize(total); }
		std::copy(flushed.begin(), flushed.end(), out.begin());
	}
	_in_len = 0;
	_t = 0;
	_cont = 0;
	_has_tail = false;
	_out_len = total;
	_out_pos = 0;
	_out_rate = 1;
}

size_t
TimeStretcher::_serve (float **out, uint32_t plane_count, size_t from, size_t frames)
{
	const size_t count = std::min(frames - from, _out_len - _out_pos);
	for (uint32_t c = 0; c < plane_count; c++) {
		const float *source = _out[c].data() + _out_pos;
		std::copy(source, source + count, out[c] + from);
	}
	_out_pos += count;
	return count;
}

size_t
TimeStretcher::process (float **out, uint32_t plane_count, size_t frames, double rate, const Pull &pull)
{
	const size_t wanted = deficit(frames, rate);
	bool short_read = false;
	if (wanted > 0) {
		_reserve(_in_len + wanted);
		std::vector<float *> planes(static_cast<size_t>(_channels));
		for (int c = 0; c < _channels; c++) { planes[static_cast<size_t>(c)] = _in[static_cast<size_t>(c)].data() + _in_len; }
		const size_t got = pull(planes.data(), wanted);
		_in_len += got;
		short_read = got < wanted;
	}

	size_t written = 0;
	while (written < frames) {
		if (_out_pos < _out_len) {
			written += _serve(out, plane_count, written, frames);
			continue;
		}
		const int64_t center = std::max<int64_t>(0, static_cast<int64_t>(std::floor(_t + 0.5)));
		if (static_cast<int64_t>(_in_len) >= center + _delta + _seq) {
			_step(rate);
			continue;
		}
		if (!short_read || !pending()) { break; }
		_flush();
	}
	return written;
}

size_t
TimeStretcher::drain (float **out, uint32_t plane_count, size_t frames)
{
	if (_out_pos >= _out_len) { _flush(); }
	size_t written = 0;
	while (written < frames && _out_pos < _out_len) {
		written += _serve(out, plane_count, written, frames);
		if (_out_pos >= _out_len && pending()) { _flush(); }
	}
	return written;
}
