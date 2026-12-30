#include "gsr/core/cvar.hpp"

#include "gsr/core/log.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <system_error>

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

bool parse_c_locale_double(std::string_view sv, f64& out) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    if (sv.empty()) {
        return false;
    }

    bool negative = false;
    if (sv.front() == '-') {
        negative = true;
        sv.remove_prefix(1);
    } else if (sv.front() == '+') {
        sv.remove_prefix(1);
    }
    if (sv.empty()) {
        return false;
    }

    f64 val = 0.0;
    const bool is_hex = sv.size() >= 2 && sv[0] == '0' && (sv[1] == 'x' || sv[1] == 'X');
#if defined(__ANDROID__)
    const std::string_view digits = is_hex ? sv.substr(2) : sv;
    if (digits.empty()) {
        return false;
    }
    const double base = is_hex ? 16.0 : 10.0;
    bool any_digit = false;
    std::size_t i = 0;
    while (i < digits.size()) {
        const unsigned char ch = static_cast<unsigned char>(digits[i]);
        int d = -1;
        if (ch >= '0' && ch <= '9') {
            d = ch - '0';
        } else if (is_hex && ch >= 'a' && ch <= 'f') {
            d = 10 + (ch - 'a');
        } else if (is_hex && ch >= 'A' && ch <= 'F') {
            d = 10 + (ch - 'A');
        } else {
            break;
        }
        val = val * base + static_cast<double>(d);
        any_digit = true;
        ++i;
    }
    if (i < digits.size() && digits[i] == '.') {
        ++i;
        double frac_scale = 1.0 / base;
        while (i < digits.size()) {
            const unsigned char ch = static_cast<unsigned char>(digits[i]);
            int d = -1;
            if (ch >= '0' && ch <= '9') {
                d = ch - '0';
            } else if (is_hex && ch >= 'a' && ch <= 'f') {
                d = 10 + (ch - 'a');
            } else if (is_hex && ch >= 'A' && ch <= 'F') {
                d = 10 + (ch - 'A');
            } else {
                break;
            }
            val += static_cast<double>(d) * frac_scale;
            frac_scale /= base;
            any_digit = true;
            ++i;
        }
    }
    if (!any_digit) {
        return false;
    }
    if (i < digits.size() && ((is_hex && (digits[i] == 'p' || digits[i] == 'P')) ||
                              (!is_hex && (digits[i] == 'e' || digits[i] == 'E')))) {
        ++i;
        bool exp_neg = false;
        if (i < digits.size() && (digits[i] == '-' || digits[i] == '+')) {
            exp_neg = (digits[i] == '-');
            ++i;
        }
        int exp_val = 0;
        bool any_exp = false;
        while (i < digits.size() && digits[i] >= '0' && digits[i] <= '9') {
            if (exp_val < 10000) {
                exp_val = exp_val * 10 + (digits[i] - '0');
            }
            any_exp = true;
            ++i;
        }
        if (any_exp) {
            const int signed_exp = exp_neg ? -exp_val : exp_val;
            val = is_hex ? std::ldexp(val, signed_exp) : (val * std::pow(10.0, signed_exp));
        }
    }
    if (!std::isfinite(val)) {
        return false;
    }
#else
    const char* begin = sv.data();
    const char* end = sv.data() + sv.size();
    std::from_chars_result res{};

    if (is_hex) {
        res = std::from_chars(begin + 2, end, val, std::chars_format::hex);
    } else {
        res = std::from_chars(begin, end, val, std::chars_format::general);
    }

    if (res.ec != std::errc{} || res.ptr == begin) {
        return false;
    }
#endif
    out = negative ? -val : val;
    return true;
}

bool is_strictly_numeric_token(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    if (sv.empty()) return false;
    std::size_t i = 0;
    if (sv[i] == '+' || sv[i] == '-') ++i;
    if (i >= sv.size()) return false;
    bool saw_digit = false;
    bool saw_dot = false;
    for (; i < sv.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(sv[i]);
        if (c >= '0' && c <= '9') {
            saw_digit = true;
        } else if (c == '.' && !saw_dot) {
            saw_dot = true;
        } else {
            return false;
        }
    }
    return saw_digit;
}

struct ExecDepthGuard {
    u32& depth;
    explicit ExecDepthGuard(u32& d) noexcept : depth(d) { ++depth; }
    ~ExecDepthGuard() noexcept { --depth; }
};

struct UnlockGuard {
    std::unique_lock<std::recursive_mutex>& lock;
    explicit UnlockGuard(std::unique_lock<std::recursive_mutex>& l) : lock(l) {
        lock.unlock();
    }
    ~UnlockGuard() {
        lock.lock();
    }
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

std::string Console::sanitize_printable(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 32u && uc != 127u) {
            out.push_back(c);
        }
    }
    return out;
}

std::string Console::format_clamped_double(f64 v) {
    if (!std::isfinite(v)) {
        return "0";
    }
    const f64 rounded = std::round(v);
    if (std::abs(v - rounded) < 1e-6 &&
        rounded >= static_cast<f64>(std::numeric_limits<i64>::min() / 2) &&
        rounded <= static_cast<f64>(std::numeric_limits<i64>::max() / 2)) {
        return std::to_string(static_cast<i64>(rounded));
    }
    char buf[64]{};
#if !defined(__ANDROID__)
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf) - 1, static_cast<f32>(v), std::chars_format::general, 6);
    if (ec == std::errc{}) {
        return std::string(buf, static_cast<std::size_t>(ptr - buf));
    }
#endif
    const int n = std::snprintf(buf, sizeof(buf), "%.6g", v);
    if (n <= 0) {
        return "0";
    }
    // Force '.' decimal separator even if host C locale uses ','
    for (int i = 0; i < n; ++i) {
        if (buf[i] == ',') buf[i] = '.';
    }
    return std::string(buf, static_cast<std::size_t>(n));
}

void Console::update_parsed_values(CVar& cv) noexcept {
    if (cv.value.empty()) {
        cv.float_value = 0.0f;
        cv.int_value = 0;
        return;
    }

    f64 parsed_d = 0.0;
    if (!parse_c_locale_double(cv.value, parsed_d)) {
        if (iequals_ascii(cv.value, "true") ||
            iequals_ascii(cv.value, "on") ||
            iequals_ascii(cv.value, "yes")) {
            parsed_d = 1.0;
        } else {
            cv.float_value = 0.0f;
            cv.int_value = 0;
            return;
        }
    }

    if (!std::isfinite(parsed_d)) {
        cv.float_value = 0.0f;
        cv.int_value = 0;
        return;
    }

    bool clamped = false;
    if (cv.has_min && parsed_d < static_cast<f64>(cv.min_value)) {
        parsed_d = static_cast<f64>(cv.min_value);
        clamped = true;
    }
    if (cv.has_max && parsed_d > static_cast<f64>(cv.max_value)) {
        parsed_d = static_cast<f64>(cv.max_value);
        clamped = true;
    }
    if (clamped && is_strictly_numeric_token(cv.value)) {
        cv.value = format_clamped_double(parsed_d);
    }

    const f32 parsed_f = static_cast<f32>(parsed_d);
    if (!std::isfinite(parsed_f)) {
        cv.float_value = 0.0f;
        cv.int_value = 0;
        return;
    }

    cv.float_value = parsed_f;
    const f64 min_i32 = static_cast<f64>(std::numeric_limits<i32>::min());
    const f64 max_i32 = static_cast<f64>(std::numeric_limits<i32>::max());
    cv.int_value = static_cast<i32>(std::clamp(std::trunc(parsed_d), min_i32, max_i32));
}

CVar& Console::register_cvar(
    std::string name,
    std::string default_val,
    std::string description,
    u32 flags
) {
    std::scoped_lock lock(mutex_);
    const std::string key = to_lower(name);
    auto [it, inserted] = cvars_.try_emplace(key);
    if (inserted) {
        it->second.name = key;
        it->second.value = default_val;
        it->second.default_value = std::move(default_val);
        it->second.description = std::move(description);
        it->second.flags = flags;
        update_parsed_values(it->second);
    } else {
        if (flags != kCvarNone) {
            it->second.flags |= flags;
        }
        if (it->second.description.empty() && !description.empty()) {
            it->second.description = std::move(description);
        }
    }
    return it->second;
}

CVar& Console::register_cvar_bounded(
    std::string name,
    std::string default_val,
    f32 min_val,
    f32 max_val,
    std::string description,
    u32 flags
) {
    std::scoped_lock lock(mutex_);
    CVar& cv = register_cvar(std::move(name), std::move(default_val), std::move(description), flags);
    cv.has_min = true;
    cv.has_max = true;
    cv.min_value = std::min(min_val, max_val);
    cv.max_value = std::max(min_val, max_val);
    update_parsed_values(cv);
    return cv;
}

void Console::set_cvar_bounds(std::string_view name, f32 min_val, f32 max_val) {
    std::scoped_lock lock(mutex_);
    if (auto* cv = find_cvar(name)) {
        cv->has_min = true;
        cv->has_max = true;
        cv->min_value = std::min(min_val, max_val);
        cv->max_value = std::max(min_val, max_val);
        update_parsed_values(*cv);
    }
}

void Console::set_cvar_flags(std::string_view name, u32 flags) {
    std::scoped_lock lock(mutex_);
    if (auto* cv = find_cvar(name)) {
        cv->flags = flags;
    }
}

void Console::set_cvar_change_callback(std::string_view name, CVarChangeCallback callback) {
    std::scoped_lock lock(mutex_);
    if (auto* cv = find_cvar(name)) {
        cv->on_change = std::move(callback);
    }
}

void Console::register_command(std::string name, CommandCallback callback, std::string description) {
    std::scoped_lock lock(mutex_);
    const std::string key = to_lower(name);
    commands_[key] = CommandEntry{std::move(callback), std::move(description)};
}

bool Console::has_command(std::string_view name) const {
    std::scoped_lock lock(mutex_);
    const std::string key = to_lower(name);
    return key == "wait" || commands_.find(key) != commands_.end();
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

void Console::set_multiplayer_client_restricted(bool restricted) noexcept {
    std::scoped_lock lock(mutex_);
    mp_client_restricted_ = restricted;
}

bool Console::is_multiplayer_client_restricted() const noexcept {
    std::scoped_lock lock(mutex_);
    return mp_client_restricted_;
}

bool Console::assign_cvar_locked(
    std::unique_lock<std::recursive_mutex>& lock,
    CVar& cv,
    std::string new_val,
    bool enforce_restrictions,
    bool echo_change
) {
    if (cv.has_flag(kCvarPrintableOnly)) {
        new_val = sanitize_printable(new_val);
    }

    if (enforce_restrictions) {
        if (cv.has_flag(kCvarSpOnly) && mp_client_restricted_) {
            print("Can't change single-player cvar \"" + cv.name + "\" while connected to multiplayer.");
            return false;
        }
        if (cv.has_flag(kCvarCheat) && new_val != cv.default_value) {
            const auto cheats_it = cvars_.find("sv_cheats");
            const bool cheats_on = (cheats_it != cvars_.end()) && cheats_it->second.as_bool();
            if (!cheats_on) {
                print("Can't change cheat cvar \"" + cv.name + "\" unless sv_cheats is 1.");
                return false;
            }
        }
    }

    std::string old_val = cv.value;
    cv.value = std::move(new_val);
    update_parsed_values(cv);

    if (echo_change) {
        const std::string shown = cv.has_flag(kCvarProtected)
                                      ? (cv.value.empty() ? "" : "***PROTECTED***")
                                      : cv.value;
        print("\"" + cv.name + "\" set to \"" + shown + "\"");
    }

    if (cv.value != old_val && cv.on_change) {
        const CVar cv_snapshot = cv;
        CVarChangeCallback cb = cv.on_change;
        UnlockGuard unlock_guard(lock);
        cb(cv_snapshot, old_val);
    }
    return true;
}

bool Console::set_cvar(std::string_view name, std::string_view value, bool enforce_restrictions) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    const auto it = cvars_.find(to_lower(name));
    if (it == cvars_.end()) {
        return false;
    }
    return assign_cvar_locked(lock, it->second, std::string(value), enforce_restrictions, false);
}

f32 Console::get_float(std::string_view name, f32 fallback) const {
    std::scoped_lock lock(mutex_);
    const auto it = cvars_.find(to_lower(name));
    return (it != cvars_.end()) ? it->second.float_value : fallback;
}

i32 Console::get_int(std::string_view name, i32 fallback) const {
    std::scoped_lock lock(mutex_);
    const auto it = cvars_.find(to_lower(name));
    return (it != cvars_.end()) ? it->second.int_value : fallback;
}

bool Console::get_bool(std::string_view name, bool fallback) const {
    std::scoped_lock lock(mutex_);
    const auto it = cvars_.find(to_lower(name));
    return (it != cvars_.end()) ? it->second.as_bool() : fallback;
}

std::string Console::get_string(std::string_view name, std::string_view fallback) const {
    std::scoped_lock lock(mutex_);
    const auto it = cvars_.find(to_lower(name));
    return (it != cvars_.end()) ? it->second.value : std::string(fallback);
}

std::string Console::serialize_archived_cvars() const {
    std::vector<std::pair<std::string, std::string>> pairs;
    {
        std::scoped_lock lock(mutex_);
        pairs.reserve(cvars_.size());
        for (const auto& [name, cv] : cvars_) {
            if (cv.has_flag(kCvarArchive) && !cv.has_flag(kCvarProtected)) {
                pairs.emplace_back(name, cv.value);
            }
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    std::string out;
    for (const auto& [name, val] : pairs) {
        out += name;
        out += " \"";
        for (char c : val) {
            if (c != '"' && c != '\r' && c != '\n') {
                out.push_back(c);
            }
        }
        out += "\"\n";
    }
    return out;
}

std::vector<std::string> Console::history() const {
    std::scoped_lock lock(mutex_);
    return {output_log_.begin(), output_log_.end()};
}

void Console::print(std::string line) {
    std::scoped_lock lock(mutex_);
    log_info("Console", line);
    output_log_.push_back(std::move(line));
    if (output_log_.size() > 256) {
        output_log_.pop_front();
    }
}

void Console::record_input_history(std::string line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
        line.pop_back();
    }
    if (line.empty()) {
        return;
    }
    std::scoped_lock lock(mutex_);
    if (!input_history_.empty() && input_history_.back() == line) {
        return;
    }
    input_history_.push_back(std::move(line));
    if (input_history_.size() > kMaxInputHistory) {
        input_history_.pop_front();
    }
}

std::vector<std::string> Console::input_history() const {
    std::scoped_lock lock(mutex_);
    return {input_history_.begin(), input_history_.end()};
}

std::vector<std::string> Console::autocomplete(std::string_view prefix) const {
    while (!prefix.empty() && std::isspace(static_cast<unsigned char>(prefix.front()))) {
        prefix.remove_prefix(1);
    }
    const std::string low = to_lower(prefix);
    std::vector<std::string> matches;
    {
        std::scoped_lock lock(mutex_);
        for (const auto& [k, _] : commands_) {
            if (low.empty() || k.starts_with(low)) {
                matches.push_back(k);
            }
        }
        if (low.empty() || std::string_view("wait").starts_with(low)) {
            if (commands_.find("wait") == commands_.end()) {
                matches.emplace_back("wait");
            }
        }
        for (const auto& [k, _] : cvars_) {
            if (low.empty() || k.starts_with(low)) {
                matches.push_back(k);
            }
        }
    }
    std::sort(matches.begin(), matches.end());
    matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
    return matches;
}

std::vector<std::string> Console::list_command_names() const {
    std::vector<std::string> out;
    {
        std::scoped_lock lock(mutex_);
        out.reserve(commands_.size() + 1u);
        for (const auto& [k, _] : commands_) {
            out.push_back(k);
        }
        if (commands_.find("wait") == commands_.end()) {
            out.emplace_back("wait");
        }
    }
    std::sort(out.begin(), out.end());
    return out;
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

bool Console::split_statements(std::string_view text, std::vector<std::string>& out_stmts, bool& out_bad_quote) {
    out_stmts.clear();
    out_bad_quote = false;

    std::size_t line_start = 0;
    while (line_start < text.size()) {
        std::size_t line_end = text.find('\n', line_start);
        if (line_end == std::string_view::npos) {
            line_end = text.size();
        }
        std::string_view line = text.substr(line_start, line_end - line_start);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        // Strip '//' comment outside quotes and split on ';' outside quotes.
        // Intentionally keep backslash-quote unescaped so HL1 `bind "\" "+use"` stays balanced.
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
                    out_stmts.push_back(std::move(cur));
                    cur.clear();
                }
            } else {
                cur.push_back(c);
            }
        }
        if (in_quotes) {
            out_bad_quote = true;
            return false;
        }
        if (!cur.empty()) {
            out_stmts.push_back(std::move(cur));
        }

        line_start = line_end + 1;
    }
    return true;
}

bool Console::execute_single_statement_locked(
    std::unique_lock<std::recursive_mutex>& lock,
    std::string_view stmt,
    bool& out_triggered_wait,
    u32& out_wait_frames
) {
    out_triggered_wait = false;
    out_wait_frames = 0;

    const auto tokens = tokenize_command(stmt);
    if (tokens.empty()) {
        return false;
    }

    const std::string key = to_lower(tokens[0]);
    if (key == "wait") {
        u32 frames = 1u;
        if (tokens.size() >= 2) {
            f64 parsed = 1.0;
            if (parse_c_locale_double(tokens[1], parsed) && parsed >= 1.0) {
                frames = static_cast<u32>(std::clamp(parsed, 1.0, 600.0));
            }
        }
        out_triggered_wait = true;
        out_wait_frames = frames;
        return true;
    }

    const auto changed = tokens.size() >= 2 ? cvars_.find(key) : cvars_.end();
    if (statement_guard_ && (commands_.contains(key) || changed != cvars_.end())) {
        const u32 flags = changed != cvars_.end() && !commands_.contains(key) ? changed->second.flags : 0u;
        std::string reason;
        {
            UnlockGuard unlock_guard(lock);
            reason = statement_guard_(tokens, flags);
        }
        if (!reason.empty()) {
            print(reason);
            return false;
        }
    }

    if (const auto cmd_it = commands_.find(key); cmd_it != commands_.end()) {
        CommandCallback cb = cmd_it->second.callback;
        if (cb) {
            UnlockGuard unlock_guard(lock);
            cb(tokens);
        }
        return true;
    }

    if (const auto cv_it = cvars_.find(key); cv_it != cvars_.end()) {
        CVar& cv = cv_it->second;
        if (tokens.size() >= 2) {
            std::string joined_val = tokens[1];
            for (std::size_t ti = 2; ti < tokens.size(); ++ti) {
                joined_val.push_back(' ');
                joined_val.append(tokens[ti]);
            }
            (void)assign_cvar_locked(lock, cv, std::move(joined_val), /*enforce_restrictions=*/true, /*echo_change=*/true);
        } else {
            const std::string shown = cv.has_flag(kCvarProtected)
                                          ? (cv.value.empty() ? "" : "***PROTECTED***")
                                          : cv.value;
            print("\"" + cv.name + "\" is \"" + shown + "\" (default \"" + cv.default_value + "\")");
        }
        return true;
    }

    print("Unknown command or cvar: " + tokens[0]);
    return false;
}

bool Console::execute_line(std::string_view line) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (exec_depth_ >= kMaxExecDepth) {
        print("Console execution depth limit exceeded");
        return false;
    }
    const ExecDepthGuard depth_guard(exec_depth_);

    std::vector<std::string> sub_cmds;
    bool bad_quote = false;
    if (!split_statements(line, sub_cmds, bad_quote)) {
        if (bad_quote) {
            print("Unterminated quote in console command");
        }
        return false;
    }

    bool any_ok = false;
    for (std::size_t idx = 0; idx < sub_cmds.size(); ++idx) {
        bool triggered_wait = false;
        u32 wait_frames = 0;
        if (execute_single_statement_locked(lock, sub_cmds[idx], triggered_wait, wait_frames)) {
            any_ok = true;
        }
        if (triggered_wait) {
            // Defer remaining statements after `wait` to the frame-queued Cbuf!
            for (std::size_t rem = sub_cmds.size(); rem > idx + 1u; --rem) {
                if (cbuf_queue_.size() < 4096u) {
                    cbuf_queue_.push_front(sub_cmds[rem - 1u]);
                }
            }
            cbuf_wait_frames_ += (wait_frames > 1u) ? (wait_frames - 1u) : 0u;
            break;
        }
    }
    return any_ok;
}

u32 Console::execute_config(std::string_view cfg_text) {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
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
        bool ok = false;
        {
            UnlockGuard unlock_guard(lock);
            ok = execute_line(line);
        }
        if (ok) {
            ++executed;
        }
        start = end + 1;
    }
    return executed;
}

void Console::cbuf_add_text(std::string_view text) {
    std::scoped_lock lock(mutex_);
    std::vector<std::string> stmts;
    bool bad_quote = false;
    if (!split_statements(text, stmts, bad_quote)) {
        if (bad_quote) {
            print("Unterminated quote in Cbuf command");
        }
        return;
    }
    std::size_t total_bytes = 0;
    for (const auto& q : cbuf_queue_) total_bytes += q.size();
    for (auto& s : stmts) {
        if (total_bytes + s.size() > kMaxCbufBytes) {
            print("Cbuf_AddText: overflow");
            break;
        }
        total_bytes += s.size();
        cbuf_queue_.push_back(std::move(s));
    }
}

void Console::cbuf_insert_text(std::string_view text) {
    std::scoped_lock lock(mutex_);
    std::vector<std::string> stmts;
    bool bad_quote = false;
    if (!split_statements(text, stmts, bad_quote)) {
        if (bad_quote) {
            print("Unterminated quote in Cbuf command");
        }
        return;
    }
    std::size_t total_bytes = 0;
    for (const auto& q : cbuf_queue_) total_bytes += q.size();
    for (std::size_t i = stmts.size(); i > 0; --i) {
        auto& s = stmts[i - 1u];
        if (total_bytes + s.size() > kMaxCbufBytes) {
            print("Cbuf_InsertText: overflow");
            break;
        }
        total_bytes += s.size();
        cbuf_queue_.push_front(std::move(s));
    }
}

u32 Console::cbuf_execute() {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    if (cbuf_wait_frames_ > 0u) {
        --cbuf_wait_frames_;
        return 0u;
    }
    if (exec_depth_ >= kMaxExecDepth) {
        print("Console execution depth limit exceeded");
        return 0u;
    }
    const ExecDepthGuard depth_guard(exec_depth_);

    u32 executed = 0u;
    constexpr u32 kMaxStmtsPerFrame = 1024u;
    while (!cbuf_queue_.empty() && executed < kMaxStmtsPerFrame) {
        const std::string stmt = std::move(cbuf_queue_.front());
        cbuf_queue_.pop_front();

        bool triggered_wait = false;
        u32 wait_frames = 0u;
        if (execute_single_statement_locked(lock, stmt, triggered_wait, wait_frames)) {
            ++executed;
        }
        if (triggered_wait) {
            // `wait` (1 frame) stops processing remaining commands for THIS frame, resuming on the next cbuf_execute().
            // `wait N` pauses for N-1 additional cbuf_execute() calls before resuming.
            cbuf_wait_frames_ += (wait_frames > 1u) ? (wait_frames - 1u) : 0u;
            break;
        }
    }
    return executed;
}

void Console::clear_output() {
    std::scoped_lock lock(mutex_);
    output_log_.clear();
}

void Console::cbuf_clear() {
    std::scoped_lock lock(mutex_);
    cbuf_queue_.clear();
    cbuf_wait_frames_ = 0u;
}

bool Console::has_pending_cbuf() const {
    std::scoped_lock lock(mutex_);
    return !cbuf_queue_.empty() || cbuf_wait_frames_ > 0u;
}

u32 Console::cbuf_wait_frames() const {
    std::scoped_lock lock(mutex_);
    return cbuf_wait_frames_;
}

} // namespace gsr::core
