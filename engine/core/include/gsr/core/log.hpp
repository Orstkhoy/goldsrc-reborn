#pragma once

#include <functional>
#include <string_view>

namespace gsr::core {

enum class LogLevel {
    Trace,
    Info,
    Warn,
    Error
};

using LogSink = std::function<void(LogLevel level, std::string_view subsystem, std::string_view message)>;

void set_min_log_level(LogLevel level) noexcept;
void set_log_sink(LogSink sink);
void log_message(LogLevel level, std::string_view subsystem, std::string_view message);

inline void log_info(std::string_view subsystem, std::string_view message) {
    log_message(LogLevel::Info, subsystem, message);
}

inline void log_warn(std::string_view subsystem, std::string_view message) {
    log_message(LogLevel::Warn, subsystem, message);
}

inline void log_error(std::string_view subsystem, std::string_view message) {
    log_message(LogLevel::Error, subsystem, message);
}

} // namespace gsr::core
