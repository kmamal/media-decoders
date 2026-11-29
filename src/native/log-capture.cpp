#include "log-capture.h"
#include <cctype>
#include <cstdio>


static constexpr size_t MAX_CAPTURED = 64;

static thread_local LogCapture *log_target = nullptr;


void
LogCapture::install ()
{
	av_log_set_callback(_log);
}

void
LogCapture::bind ()
{
	log_target = this;
}

std::vector<std::string>
LogCapture::take ()
{
	std::vector<std::string> messages;
	messages.swap(_messages);
	return messages;
}

void
LogCapture::_log (void *avcl, int level, const char *fmt, va_list args)
{
	LogCapture *capture = log_target;
	if (capture && avcl && avcl == capture->_context && level <= AV_LOG_ERROR && capture->_messages.size() < MAX_CAPTURED) {
		char buffer[1024];
		va_list copy;
		va_copy(copy, args);
		vsnprintf(buffer, sizeof(buffer), fmt, copy);
		va_end(copy);
		std::string message(buffer);
		while (!message.empty() && std::isspace(static_cast<unsigned char>(message.back()))) { message.pop_back(); }
		capture->_messages.push_back(message);
	}
	av_log_default_callback(avcl, level, fmt, args);
}
