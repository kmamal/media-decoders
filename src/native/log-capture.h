#ifndef _MEDIA_DECODERS_LOG_CAPTURE_H_
#define _MEDIA_DECODERS_LOG_CAPTURE_H_

#include "ffmpeg.h"
#include <cstdarg>
#include <string>
#include <vector>

// Demuxers hide most damage behind a resync or a clean AVERROR_EOF and only log it,
// so the av_log callback reports the errors logged for the file this thread belongs to.
class LogCapture {
public:
	static void install ();

	explicit LogCapture (AVFormatContext *const &context) : _context(context) {}

	void bind ();
	std::vector<std::string> take ();

private:
	static void _log (void *avcl, int level, const char *fmt, va_list args);

	AVFormatContext *const &_context;
	std::vector<std::string> _messages;
};

#endif // _MEDIA_DECODERS_LOG_CAPTURE_H_
