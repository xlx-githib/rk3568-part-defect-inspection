#pragma once
// 极简日志：级别 + 时间戳 + 内部加锁。板端只要 printf 级别的开销，不引入 spdlog。
#include <cstdarg>

namespace pdi {

enum class LogLevel { kDebug = 0, kInfo, kWarn, kError };

void logWrite(LogLevel level, const char* tag, const char* fmt, ...);

}  // namespace pdi

// printf 风格，避免 operator<< 的模板膨胀
#define PDI_LOGD(tag, ...) ::pdi::logWrite(::pdi::LogLevel::kDebug, tag, __VA_ARGS__)
#define PDI_LOGI(tag, ...) ::pdi::logWrite(::pdi::LogLevel::kInfo, tag, __VA_ARGS__)
#define PDI_LOGW(tag, ...) ::pdi::logWrite(::pdi::LogLevel::kWarn, tag, __VA_ARGS__)
#define PDI_LOGE(tag, ...) ::pdi::logWrite(::pdi::LogLevel::kError, tag, __VA_ARGS__)

#define PDI_CHECK(cond, tag, ...)                 \
    do {                                          \
        if (!(cond)) {                            \
            PDI_LOGE(tag, __VA_ARGS__);           \
        }                                         \
    } while (0)
