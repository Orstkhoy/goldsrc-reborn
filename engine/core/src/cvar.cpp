#include "gsr/core/cvar.hpp"

#include "gsr/core/log.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace gsr::core {

namespace {

bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

struct ExecDepthGuard {
    u32& depth;
    explicit ExecDepthGuard(u32& d) noexcept : depth(d) { ++depth; }
    ~ExecDepthGuard() noexcept { --depth; }
};

} // namespace

std::string Console::to_lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

void Console::update_parsed_values(CVar& cv) noexcept {
    if (cv.value.empty()) {
        cv.float_value = 0.0f;
        cv.int_value = 0;
        return;
    }
    char* end_d = nullptr;
    errno = 0;
    const f64 parsed_d = std::strtod(cv.value.c_str(), &end_d);
    if (end_d == cv.value.c_str()) {
        if (iequals_ascii(cv.value, "true") ||
            iequals_ascii(cv.value, "on") ||
            iequals_ascii(cv.value, "yes")) {
            cv.float_value = 1.0f;
            cv.int_value = 1;
        } else {
            cv.float_value = 0.0f;
            cv.int_value = 0;
        }
        return;
    }

    const f32 parsed_f = static_cast<f32>(parsed_d);
    if (!std::isfinite(parsed_d) || !std::isfinite(parsed_f)) {
        cv.float_value = 0.0f;
        cv.int_value = 0;
        return;
    }

    cv.float_value = parsed_f;
    const f64 min_i32 = static_cast<f64>(std::numeric_limits<i32>::min());
    const f64 max_i32 = static_cast<f64>(std::numeric_limits<i32>::max());
    cv.int_value = static_cast<i32>(std::clamp(std::trunc(parsed_d), min_i32, max_i32));
}

CVar& Console::register_cvar(std::string name, std::string default_val, std::string description) {
    std::scoped_lock lock(mutex_);
    const std::string key = to_lower(name);
    auto [it, inserted] = cvars_.try_emplace(key);
    if (inserted) {
        it->second.name = key;
        it->second.value = default_val;
        it->second.default_value = std::move(default_val);
        it->second.description = std::move(description);
        update_parsed_values(it->second);
    }
    return it->second;
}

void Console::register_command(std::string name, CommandCallback callback, std::string description) {
    std::scoped_lock lock(mutex_);
    const std::string key = to_lower(name);
    commands_[key] = CommandEntry{std::move(callback), std::move(description)};
}

CVar* Console::find_cvar(std::string_view name) {
    std::scoped_lock lock(mutex_);
    const auto it = cvars_.find(to_lower(name));
    return (it != cvars_.end()) ? &it->second : nullptr;
}

const CVar* Console::find_cvar(std::string_view name) const {
    std::scoped_lock lock(mutex_);
    const auto it = cvars_.find(to_lower(name));
    return (it != cvars_.end()) ? &it->second : nullptr;
}

bool Console::set_cvar(std::string_view name, std::string_view value) {
    std::scoped_lock lock(mutex_);
    CVar* cv = find_cvar(name);
    if (!cv) {
        return false;
    }
    cv->value.assign(value);
    update_parsed_values(*cv);
    return true;
}

f32 Console::get_float(std::string_view name, f32 fallback) const {
    std::scoped_lock lock(mutex_);
    const CVar* cv = find_cvar(name);
    return cv ? cv->float_value : fallback;
}

i32 Console::get_int(std::string_view name, i32 fallback) const {
    std::scoped_lock lock(mutex_);
    const CVar* cv = find_cvar(name);
    return cv ? cv->int_value : fallback;
}

bool Console::get_bool(std::string_view name, bool fallback) const {
    std::scoped_lock lock(mutex_);
    const CVar* cv = find_cvar(name);
    return cv ? cv->as_bool() : fallback;
}

std::string Console::get_string(std::string_view name, std::string_view fallback) const {
    std::scoped_lock lock(mutex_);
    const CVar* cv = find_cvar(name);
    return cv ? cv->value : std::string(fallback);
}

void Console::print(std::string line) {
    std::scoped_lock lock(mutex_);
    log_info("Console", line);
    output_log_.push_back(std::move(line));
    if (output_log_.size() > 256) {
        output_log_.erase(output_log_.begin());
    }
}

std::vector<std::string> Console::tokenize_command(std::string_view cmd) {
    std::vector<std::string> tokens;
    std::size_t i = 0;
    const std::size_t n = cmd.size();

    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(cmd[i]))) ++i;
        if (i >= n) break;

        if (cmd[i] == '"') {
            ++i;
            const std::size_t start = i;
            while (i < n && cmd[i] != '"') ++i;
            tokens.emplace_back(cmd.substr(start, i - start));
            if (i < n && cmd[i] == '"') ++i;
        } else {
            const std::size_t start = i;
            while (i < n && !std::isspace(static_cast<unsigned char>(cmd[i])) && cmd[i] != '"') ++i;
            tokens.emplace_back(cmd.substr(start, i - start));
        }
    }
    return tokens;
}

bool Console::execute_line(std::string_view line) {
    std::scoped_lock lock(mutex_);
    if (exec_depth_ >= kMaxExecDepth) {
        print("Console execution depth limit exceeded");
        return false;
    }
    const ExecDepthGuard depth_guard(exec_depth_);

    // Strip '//' comment outside quotes and split on ';' outside quotes.
    // Intentionally keep backslash-quote unescaped so HL1 `bind "\" "+use"` stays balanced.
    std::vector<std::string> sub_cmds;
    std::string cur;
    bool in_quotes = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') {
            in_quotes = !in_quotes;
            cur.push_back(c);
        } else if (!in_quotes && c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            break;
        } else if (!in_quotes && c == ';') {
            if (!cur.empty()) {
                sub_cmds.push_back(std::move(cur));
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (in_quotes) {
        print("Unterminated quote in console command");
        return false;
    }
    if (!cur.empty()) {
        sub_cmds.push_back(std::move(cur));
    }

    bool any_ok = false;
    for (const auto& sub : sub_cmds) {
        const auto tokens = tokenize_command(sub);
        if (tokens.empty()) continue;

        const std::string key = to_lower(tokens[0]);
        if (const auto cmd_it = commands_.find(key); cmd_it != commands_.end()) {
            if (auto cb = cmd_it->second.callback) {
                cb(tokens);
            }
            any_ok = true;
            continue;
        }

        if (CVar* cv = find_cvar(key); cv != nullptr) {
            if (tokens.size() >= 2) {
                set_cvar(key, tokens[1]);
                print("\"" + cv->name + "\" set to \"" + cv->value + "\"");
            } else {
                print("\"" + cv->name + "\" is \"" + cv->value + "\" (default \"" + cv->default_value + "\")");
            }
            any_ok = true;
            continue;
        }

        print("Unknown command or cvar: " + tokens[0]);
    }
    return any_ok;
}

u32 Console::execute_config(std::string_view cfg_text) {
    std::scoped_lock lock(mutex_);
    if (exec_depth_ >= kMaxExecDepth) {
        print("Console execution depth limit exceeded");
        return 0;
    }
    const ExecDepthGuard depth_guard(exec_depth_);

    u32 executed = 0;
    std::size_t start = 0;
    while (start < cfg_text.size()) {
        std::size_t end = cfg_text.find('\n', start);
        if (end == std::string_view::npos) end = cfg_text.size();
        std::string_view line = cfg_text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (execute_line(line)) {
            ++executed;
        }
        start = end + 1;
    }
    return executed;
}

} // namespace gsr::core
