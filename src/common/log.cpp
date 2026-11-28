#include "common/log.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>

using namespace std;
using namespace std::chrono;

namespace pdi {
namespace {

const char* levelText(LogLevel level) {
    switch (level) {
        case LogLevel::kDebug: return "D";
        case LogLevel::kInfo: return "I";
        case LogLevel::kWarn: return "W";
        case LogLevel::kError: return "E";
    }
    return "?";
}

// 放在匿名命名空间里，别的文件根本看不见，所以不需要 g_ 前缀来"防重名"
mutex log_mutex;

}  // namespace

void logWrite(LogLevel level, const char* tag, const char* format, ...) {
    // 第一步：把可变参数按 format 格式化进缓冲区
    char message[1024];
    // va_list 是 C 的"可变参数游标"：它指向 ... 这一串实参的当前位置。
    // va_start 让它停在第一个可变参数上，vsnprintf 顺着它逐个取值，
    // va_end 负责收尾（在不支持寄存器传参的平台上必须成对出现）。
    // 原来的变量名 ap 是 argument pointer 的老缩写，这里改成 arguments。
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);

    // 第二步：拼出 hh:mm:ss.mmm 形式的时间戳
    const auto now = system_clock::now();
    const auto millis = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
    const time_t seconds = system_clock::to_time_t(now);
    tm broken_down{};
#if defined(_WIN32)
    localtime_s(&broken_down, &seconds);   // Windows 的线程安全版本
#else
    localtime_r(&seconds, &broken_down);   // Linux 的线程安全版本
#endif

    char time_text[32];
    snprintf(time_text, sizeof(time_text), "%02d:%02d:%02d.%03d", broken_down.tm_hour,
             broken_down.tm_min, broken_down.tm_sec, static_cast<int>(millis));

    // 第三步：一行输出。加锁是必须的，否则多个线程的日志会交错成半行
    lock_guard<mutex> guard(log_mutex);
    fprintf(stdout, "[%s][%s][%-8s] %s\n", time_text, levelText(level), tag ? tag : "-",
            message);
    fflush(stdout);
}

}  // namespace pdi
