#ifndef _MEDIA_DECODERS_TIME_STRETCHER_H_
#define _MEDIA_DECODERS_TIME_STRETCHER_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

class TimeStretcher {
public:
	using Pull = std::function<size_t (float **planes, size_t frames)>;

	void configure (int sample_rate, int channels);
	void reset ();

	bool pending () const { return _in_len > 0 || _out_pos < _out_len || _has_tail; }
	double held () const;
	size_t deficit (size_t frames, double rate) const;

	size_t process (float **out, uint32_t plane_count, size_t frames, double rate, const Pull &pull);
	size_t drain (float **out, uint32_t plane_count, size_t frames);

private:
	size_t _need (size_t frames, double rate) const;
	void _reserve (size_t frames);
	void _step (double rate);
	void _flush ();
	void _drop ();
	size_t _serve (float **out, uint32_t plane_count, size_t from, size_t frames);
	int64_t _search (int64_t center) const;

	int _channels = 0;
	int64_t _seq = 0;
	int64_t _overlap = 0;
	int64_t _delta = 0;

	std::vector<std::vector<float>> _in;
	size_t _in_len = 0;
	double _t = 0;
	int64_t _cont = 0;

	std::vector<std::vector<float>> _tail;
	bool _has_tail = false;

	std::vector<std::vector<float>> _out;
	size_t _out_len = 0;
	size_t _out_pos = 0;
	double _out_rate = 1;

	std::vector<float> _fade;
	mutable std::vector<float> _mono;
	mutable std::vector<float> _template;
};

#endif // _MEDIA_DECODERS_TIME_STRETCHER_H_
