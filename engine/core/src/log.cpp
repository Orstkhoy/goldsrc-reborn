#include "gsr/core/log.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <utility>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

namespace gsr::core {

namespace {
std::atomic<LogLevel> g_min_level{LogLevel::Info};
std::mutex g_log_mutex;
LogSink g_log_sink;

#if !defined(__ANDROID__)
const char* level_tag(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Info:  return "INFO ";
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
    }
    return "INFO ";
}
#endif
} // namespace

void set_min_log_level(LogLevel level) noexcept {
    g_min_level.store(level, std::memory_order_relaxed);
}

void set_log_sink(LogSink sink) {
    LogSink old_sink;
    {
        std::scoped_lock lock(g_log_mutex);
        old_sink = std::move(g_log_sink);
        g_log_sink = std::move(sink);
    }
}

void log_message(LogLevel level, std::string_view subsystem, std::string_view message) {
    if (static_cast<int>(level) < static_cast<int>(g_min_level.load(std::memory_order_relaxed))) {
        return;
    }

    const char* sub_ptr = subsystem.empty() ? "" : subsystem.data();
    const char* msg_ptr = message.empty() ? "" : message.data();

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
        static_cast<int>(subsystem.size()), sub_ptr,
        static_cast<int>(message.size()), msg_ptr
    );

    LogSink sink_copy;
    {
        std::scoped_lock lock(g_log_mutex);
        sink_copy = g_log_sink;
    }
#else
    LogSink sink_copy;
    {
        std::scoped_lock lock(g_log_mutex);
        std::FILE* out = (level == LogLevel::Error) ? stderr : stdout;
        std::fprintf(
            out,
            "[%s][%.*s] %.*s\n",
            level_tag(level),
            static_cast<int>(subsystem.size()), sub_ptr,
            static_cast<int>(message.size()), msg_ptr
        );
        std::fflush(out);
        sink_copy = g_log_sink;
    }
#endif

    if (sink_copy) {
        thread_local bool in_log_sink = false;
        if (!in_log_sink) {
            struct ReentrancyGuard {
                bool& flag;
                ~ReentrancyGuard() noexcept { flag = false; }
            };
            in_log_sink = true;
            ReentrancyGuard guard{in_log_sink};
            sink_copy(level, subsystem, message);
        }
    }
}

} // namespace gsr::core
