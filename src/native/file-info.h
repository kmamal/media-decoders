#ifndef _MEDIA_DECODERS_FILE_INFO_H_
#define _MEDIA_DECODERS_FILE_INFO_H_

#include "ffmpeg.h"
#include "track.h"
#include <memory>
#include <string>
#include <vector>

struct TrackInfo {
	AVMediaType type = AVMEDIA_TYPE_UNKNOWN;
	std::string codec;
	bool decodable = false;
	std::string language;
	std::string title;
	bool is_default = false;
	double start_time = 0;
	double duration = -1;

	int width = 0;
	int height = 0;
	int display_width = 0;
	int display_height = 0;
	int rotation = 0;
	bool flip = false;
	double frame_rate = -1;
	const char *color_matrix = nullptr;
	bool full_range = false;
	const char *transfer = nullptr;

	int sample_rate = 0;
	int channels = 0;
	double seek_preroll = -1;
};

struct FileInfo {
	double duration = 0;
	double start_time = 0;
	std::string format;
	std::vector<TrackInfo> tracks;
	int best_video = -1;
	int best_audio = -1;
};

FileInfo readFileInfo (AVFormatContext *format, const std::vector<std::unique_ptr<StreamTrack>> &tracks, double start_time, double duration);

#endif // _MEDIA_DECODERS_FILE_INFO_H_
