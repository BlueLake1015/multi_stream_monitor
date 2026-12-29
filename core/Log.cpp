#include "Log.h"

#include "FFmpeg.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace msm {

static LogLevel enabledLevel()
{
    static const LogLevel level = [] {
        const char *v = std::getenv("MSM_LOG");
        if (!v)
            return LogLevel::Error;
        if (!std::strcmp(v, "debug"))
            return LogLevel::Debug;
        if (!std::strcmp(v, "info"))
            return LogLevel::Info;
        if (!std::strcmp(v, "warning"))
            return LogLevel::Warning;
        return LogLevel::Error;
    }();
    return level;
}

void log(LogLevel level, const std::string &message)
{
    if (level > enabledLevel())
        return;
    static const char *names[] = {"error", "warning", "info", "debug"};
    std::fprintf(stderr, "[msm %s] %s\n", names[int(level)], message.c_str());
}

static void ffmpegLog(void *context, int level, const char *format, va_list args)
{
    const LogLevel mapped = level <= AV_LOG_WARNING ? LogLevel::Info : LogLevel::Debug;
    if (mapped > enabledLevel() || level > AV_LOG_VERBOSE)
        return;
    char line[1024];
    static thread_local int prefix = 1;
    av_log_format_line2(context, level, format, args, line, sizeof line, &prefix);
    std::string text(line);
    while (!text.empty() && text.back() == '\n')
        text.pop_back();
    if (!text.empty())
        log(mapped, "ffmpeg: " + text);
}

void installFFmpegLog()
{
    static std::once_flag once;
    std::call_once(once, [] {
        av_log_set_callback(ffmpegLog);
        avformat_network_init();
        avdevice_register_all();
    });
}

} // namespace msm
