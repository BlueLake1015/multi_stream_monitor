#pragma once

#include <string>

namespace msm {

enum class LogLevel { Error, Warning, Info, Debug };

// Writes to stderr when the environment variable MSM_LOG allows the level
// ("error", "warning", "info", "debug"; default "error").
void log(LogLevel level, const std::string &message);

// Routes FFmpeg's messages through log(). They only appear with MSM_LOG=info or debug:
// damaged streams are normal here and are counted, not printed.
void installFFmpegLog();

} // namespace msm
