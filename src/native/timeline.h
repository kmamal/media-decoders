#ifndef _MEDIA_DECODERS_TIMELINE_H_
#define _MEDIA_DECODERS_TIMELINE_H_

#include <cstdint>

struct Timeline {
	double start_time = 0;
	double duration = 0;
	int64_t segment = 0;
	int64_t next_segment = 0;
	double segment_start = 0;
	double resume_time = -1;
	bool loop = false;
	bool demux_eof = false;

	int64_t newSegment () { return ++next_segment; }

	void enter (int64_t to, double start)
	{
		segment = to;
		segment_start = start;
		resume_time = -1;
	}
};

#endif // _MEDIA_DECODERS_TIMELINE_H_
