#include "common/log.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>

namespace pdi {
namespace {

const char* levelName(LogLevel level) {
    switch (level) {
        case LogLevel::kDebug: return "D";
        case LogLevel::kInfo: return "I";
        case LogLevel::kWarn: return "W";
        case LogLevel::kError: return "E";
    }
    return "?";
}

std::mutex g_log_mutex;

}  // namespace

void logWrite(LogLevel level, const char* tag, const char* fmt, ...) {
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms =
        duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
    const std::time_t t = system_clock::to_time_t(now);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif

    char ts[32];
    std::snprintf(ts, sizeof(ts), "%02d:%02d:%02d.%03d", tmv.tm_hour, tmv.tm_min,
                  tmv.tm_sec, static_cast<int>(ms));

    std::lock_guard<std::mutex> lock(g_log_mutex);
    std::fprintf(stdout, "[%s][%s][%-8s] %s\n", ts, levelName(level),
                 tag ? tag : "-", msg);
    std::fflush(stdout);
}

}  // namespace pdi
