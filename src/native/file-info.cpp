#include "file-info.h"
#include "video-output.h"
#include "audio-pipeline.h"
#include <cmath>
#include <algorithm>

static std::string
_tag (const AVStream *stream, const char *key)
{
	const AVDictionaryEntry *entry = av_dict_get(stream->metadata, key, nullptr, 0);
	return entry ? entry->value : "";
}

static int
_bestStream (AVFormatContext *format, AVMediaType type)
{
	const AVCodec *decoder = nullptr;
	const int index = av_find_best_stream(format, type, -1, -1, &decoder, 0);
	return index >= 0 ? index : -1;
}


FileInfo
readFileInfo (AVFormatContext *format, double start_time, double duration)
{
	FileInfo result;
	result.duration = duration;
	result.start_time = start_time;
	result.format = format->iformat->name;
	result.best_video = _bestStream(format, AVMEDIA_TYPE_VIDEO);
	result.best_audio = _bestStream(format, AVMEDIA_TYPE_AUDIO);

	for (unsigned int i = 0; i < format->nb_streams; i++) {
		const AVStream *stream = format->streams[i];
		const AVCodecParameters *params = stream->codecpar;

		TrackInfo info;
		info.type = params->codec_type;
		info.id = stream->id;
		info.codec = avcodec_get_name(params->codec_id);
		info.decodable = avcodec_find_decoder(params->codec_id) != nullptr;
		info.language = _tag(stream, "language");
		if (info.language == "und") { info.language.clear(); }
		info.title = _tag(stream, "title");
		info.is_default = (stream->disposition & AV_DISPOSITION_DEFAULT) != 0;
		info.start_time = stream->start_time != AV_NOPTS_VALUE
			? toSeconds(stream->start_time, stream->time_base) - start_time
			: 0;
		info.duration = stream->duration != AV_NOPTS_VALUE ? toSeconds(stream->duration, stream->time_base) : -1;

		if (params->codec_type == AVMEDIA_TYPE_VIDEO) {
			const Orientation orientation = Orientation::of(params);
			const int width = params->width;
			const int height = params->height;
			int display_width = width;
			int display_height = height;
			const AVRational sar = av_guess_sample_aspect_ratio(format, const_cast<AVStream *>(stream), nullptr);
			if (sar.num > 0 && sar.den > 0 && av_cmp_q(sar, av_make_q(1, 1)) != 0) {
				if (av_cmp_q(sar, av_make_q(1, 1)) > 0) {
					display_width = static_cast<int>(std::lround(width * av_q2d(sar)));
				}
				else {
					display_height = static_cast<int>(std::lround(height / av_q2d(sar)));
				}
			}
			if (orientation.swap) { std::swap(display_width, display_height); }
			const AVRational rate = av_guess_frame_rate(format, const_cast<AVStream *>(stream), nullptr);
			info.width = width;
			info.height = height;
			info.display_width = display_width;
			info.display_height = display_height;
			info.rotation = orientation.rotation();
			info.flip = orientation.mirrored();
			info.frame_rate = rate.num > 0 ? av_q2d(rate) : -1;
			info.color_matrix = matrixName(defaultColorspace(params->color_space, height));
			info.full_range = params->color_range == AVCOL_RANGE_JPEG;
			info.transfer = transferName(params->color_trc);
		}
		else if (params->codec_type == AVMEDIA_TYPE_AUDIO) {
			info.sample_rate = params->sample_rate;
			info.channels = params->ch_layout.nb_channels;
			if (av_q2d(stream->time_base) * params->sample_rate <= 1) { info.seek_preroll = AudioPipeline::preroll(stream); }
		}

		result.tracks.push_back(std::move(info));
	}
	return result;
}
