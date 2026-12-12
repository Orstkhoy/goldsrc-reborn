#include "gsr/core/log.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <limits>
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

int clamped_sv_len(std::string_view sv) noexcept {
    return static_cast<int>(std::min<std::size_t>(
        sv.size(),
        static_cast<std::size_t>(std::numeric_limits<int>::max())
    ));
}

const char* safe_sv_data(std::string_view sv) noexcept {
    return sv.empty() ? "" : sv.data();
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
        clamped_sv_len(subsystem), safe_sv_data(subsystem),
        clamped_sv_len(message), safe_sv_data(message)
    );
#else
    std::scoped_lock lock(g_log_mutex);
    std::FILE* out = (level == LogLevel::Error) ? stderr : stdout;
    std::fprintf(
        out,
        "[%s][%.*s] %.*s\n",
        level_tag(level),
        clamped_sv_len(subsystem), safe_sv_data(subsystem),
        clamped_sv_len(message), safe_sv_data(message)
    );
    std::fflush(out);
#endif
}

} // namespace gsr::core
