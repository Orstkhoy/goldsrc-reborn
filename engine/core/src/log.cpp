#include "gsr/core/log.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

namespace gsr::core {

namespace {
std::atomic<LogLevel> g_min_level{LogLevel::Info};
std::mutex g_log_mutex;

const char* level_tag(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Info:  return "INFO ";
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
    }
    return "INFO ";
}
} // namespace

void set_min_log_level(LogLevel level) noexcept {
    g_min_level.store(level, std::memory_order_relaxed);
}

void log_message(LogLevel level, std::string_view subsystem, std::string_view message) {
    if (static_cast<int>(level) < static_cast<int>(g_min_level.load(std::memory_order_relaxed))) {
        return;
    }

#if defined(__ANDROID__)
    android_LogPriority prio = ANDROID_LOG_INFO;
    switch (level) {
        case LogLevel::Trace: prio = ANDROID_LOG_VERBOSE; break;
        case LogLevel::Info:  prio = ANDROID_LOG_INFO;    break;
        case LogLevel::Warn:  prio = ANDROID_LOG_WARN;    break;
        case LogLevel::Error: prio = ANDROID_LOG_ERROR;   break;
    }
    __android_log_print(
        prio,
        "GoldSrcReborn",
        "[%.*s] %.*s",
        static_cast<int>(subsystem.size()), subsystem.data(),
        static_cast<int>(message.size()), message.data()
    );
#else
    std::scoped_lock lock(g_log_mutex);
    std::FILE* out = (level == LogLevel::Error) ? stderr : stdout;
    std::fprintf(
        out,
        "[%s][%.*s] %.*s\n",
        level_tag(level),
        static_cast<int>(subsystem.size()), subsystem.data(),
        static_cast<int>(message.size()), message.data()
    );
    std::fflush(out);
#endif
}

} // namespace gsr::core
