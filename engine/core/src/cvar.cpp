#include "gsr/core/cvar.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <utility>

namespace gsr::core {

namespace {

std::string to_lower_ascii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char c : input) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') {
            out.push_back(static_cast<char>(uc + ('a' - 'A')));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string_view trim_ascii(std::string_view s) noexcept {
    while (!s.empty()) {
        const char c = s.front();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f') {
            s.remove_prefix(1);
        } else {
            break;
        }
    }
    while (!s.empty()) {
        const char c = s.back();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f') {
            s.remove_suffix(1);
        } else {
            break;
        }
    }
    return s;
}

std::optional<f32> parse_finite_float(std::string_view input) {
    const std::string_view trimmed = trim_ascii(input);
    if (trimmed.empty()) {
        return std::nullopt;
    }

    // Reject hexadecimal float prefixes ("0x...") and non-numeric leads.
    for (const char c : trimmed) {
        if (c == 'x' || c == 'X') {
            return std::nullopt;
        }
    }

    const std::string buf(trimmed);
    errno = 0;
    char* end = nullptr;
    const f32 val = std::strtof(buf.c_str(), &end);
    if (end != buf.c_str() + buf.size()) {
        return std::nullopt;
    }
    if (!std::isfinite(val)) {
        return std::nullopt;
    }
    return val;
}

std::optional<i32> parse_int32(std::string_view input) {
    const std::string_view trimmed = trim_ascii(input);
    if (trimmed.empty()) {
        return std::nullopt;
    }

    const std::string buf(trimmed);
    errno = 0;
    char* end = nullptr;
    const long long val = std::strtoll(buf.c_str(), &end, 10);
    if (end == buf.c_str() + buf.size() && errno != ERANGE) {
        if (val >= static_cast<long long>(std::numeric_limits<i32>::min()) &&
            val <= static_cast<long long>(std::numeric_limits<i32>::max())) {
            return static_cast<i32>(val);
        }
        return std::nullopt;
    }

    if (const auto fval = parse_finite_float(trimmed)) {
        const f64 d = static_cast<f64>(*fval);
        if (d >= static_cast<f64>(std::numeric_limits<i32>::min()) &&
            d <= static_cast<f64>(std::numeric_limits<i32>::max())) {
            return static_cast<i32>(d);
        }
    }
    return std::nullopt;
}

std::string format_float(f32 value) {
    if (value == 0.0f) {
        value = 0.0f; // Normalize -0.0f to 0.0f
    }
    char buf[64]{};
    const int n = std::snprintf(buf, sizeof(buf), "%.7g", static_cast<double>(value));
    if (n <= 0) {
        return "0";
    }
    return std::string(buf, static_cast<std::size_t>(std::min<int>(n, static_cast<int>(sizeof(buf) - 1))));
}

f32 clamp_to_bounds(f32 val, const std::optional<f32>& min_val, const std::optional<f32>& max_val) noexcept {
    if (min_val.has_value() && val < *min_val) {
        val = *min_val;
    }
    if (max_val.has_value() && val > *max_val) {
        val = *max_val;
    }
    return val;
}

} // namespace

void CVarRegistry::register_cvar(CVarDesc desc, CVarChangeCallback on_change) {
    if (desc.name.empty()) {
        return;
    }

    if (desc.min_value.has_value() && !std::isfinite(*desc.min_value)) {
        desc.min_value.reset();
    }
    if (desc.max_value.has_value() && !std::isfinite(*desc.max_value)) {
        desc.max_value.reset();
    }
    if (desc.min_value.has_value() && desc.max_value.has_value() && *desc.min_value > *desc.max_value) {
        std::swap(*desc.min_value, *desc.max_value);
    }

    const bool has_bounds = desc.min_value.has_value() || desc.max_value.has_value();
    std::string initial_value = desc.default_value;
    if (has_bounds) {
        if (const auto parsed = parse_finite_float(initial_value)) {
            initial_value = format_float(clamp_to_bounds(*parsed, desc.min_value, desc.max_value));
            desc.default_value = initial_value;
        }
    }

    const std::string key = to_lower_ascii(desc.name);
    CVarChangeCallback replaced_cb;
    {
        std::scoped_lock lock(mutex_);
        const auto it = cvars_.find(key);
        if (it == cvars_.end()) {
            cvars_.emplace(key, Entry{std::move(desc), std::move(initial_value), std::move(on_change)});
        } else {
            it->second.desc = std::move(desc);
            if (on_change) {
                replaced_cb = std::move(it->second.on_change);
                it->second.on_change = std::move(on_change);
            }
            if (has_bounds) {
                if (const auto parsed = parse_finite_float(it->second.value)) {
                    it->second.value = format_float(
                        clamp_to_bounds(*parsed, it->second.desc.min_value, it->second.desc.max_value)
                    );
                } else {
                    it->second.value = it->second.desc.default_value;
                }
            }
        }
    }
}

bool CVarRegistry::exists(std::string_view name) const {
    if (name.empty()) {
        return false;
    }
    const std::string key = to_lower_ascii(name);
    std::scoped_lock lock(mutex_);
    return cvars_.find(key) != cvars_.end();
}

bool CVarRegistry::set_string(std::string_view name, std::string_view value) {
    if (name.empty()) {
        return false;
    }

    const std::string key = to_lower_ascii(name);
    CVarChangeCallback cb;
    std::string canonical_name;
    std::string new_value_copy;

    {
        std::scoped_lock lock(mutex_);
        const auto it = cvars_.find(key);
        if (it == cvars_.end()) {
            return false;
        }

        Entry& entry = it->second;
        if (has_cvar_flag(entry.desc.flags, CVarFlags::ReadOnly)) {
            return false;
        }

        std::string next_value;
        if (entry.desc.min_value.has_value() || entry.desc.max_value.has_value()) {
            const auto parsed = parse_finite_float(value);
            if (!parsed.has_value()) {
                return false;
            }
            const f32 clamped = clamp_to_bounds(*parsed, entry.desc.min_value, entry.desc.max_value);
            next_value = format_float(clamped);
        } else {
            next_value = std::string(value);
        }

        const bool changed = (entry.value != next_value);
        entry.value = std::move(next_value);
        if (changed && entry.on_change) {
            cb = entry.on_change;
            canonical_name = entry.desc.name;
            new_value_copy = entry.value;
        }
    }

    if (cb) {
        cb(canonical_name, new_value_copy);
    }
    return true;
}

bool CVarRegistry::set_float(std::string_view name, f32 value) {
    if (name.empty() || !std::isfinite(value)) {
        return false;
    }

    const std::string key = to_lower_ascii(name);
    CVarChangeCallback cb;
    std::string canonical_name;
    std::string new_value_copy;

    {
        std::scoped_lock lock(mutex_);
        const auto it = cvars_.find(key);
        if (it == cvars_.end()) {
            return false;
        }

        Entry& entry = it->second;
        if (has_cvar_flag(entry.desc.flags, CVarFlags::ReadOnly)) {
            return false;
        }

        const f32 final_val = (entry.desc.min_value.has_value() || entry.desc.max_value.has_value())
                                  ? clamp_to_bounds(value, entry.desc.min_value, entry.desc.max_value)
                                  : value;
        std::string next_value = format_float(final_val);

        const bool changed = (entry.value != next_value);
        entry.value = std::move(next_value);
        if (changed && entry.on_change) {
            cb = entry.on_change;
            canonical_name = entry.desc.name;
            new_value_copy = entry.value;
        }
    }

    if (cb) {
        cb(canonical_name, new_value_copy);
    }
    return true;
}

bool CVarRegistry::set_int(std::string_view name, i32 value) {
    if (name.empty()) {
        return false;
    }

    const std::string key = to_lower_ascii(name);
    CVarChangeCallback cb;
    std::string canonical_name;
    std::string new_value_copy;

    {
        std::scoped_lock lock(mutex_);
        const auto it = cvars_.find(key);
        if (it == cvars_.end()) {
            return false;
        }

        Entry& entry = it->second;
        if (has_cvar_flag(entry.desc.flags, CVarFlags::ReadOnly)) {
            return false;
        }

        std::string next_value;
        if (entry.desc.min_value.has_value() || entry.desc.max_value.has_value()) {
            const f64 d = static_cast<f64>(value);
            if (entry.desc.min_value.has_value() && d < static_cast<f64>(*entry.desc.min_value)) {
                next_value = format_float(*entry.desc.min_value);
            } else if (entry.desc.max_value.has_value() && d > static_cast<f64>(*entry.desc.max_value)) {
                next_value = format_float(*entry.desc.max_value);
            } else {
                next_value = std::to_string(value);
            }
        } else {
            next_value = std::to_string(value);
        }

        const bool changed = (entry.value != next_value);
        entry.value = std::move(next_value);
        if (changed && entry.on_change) {
            cb = entry.on_change;
            canonical_name = entry.desc.name;
            new_value_copy = entry.value;
        }
    }

    if (cb) {
        cb(canonical_name, new_value_copy);
    }
    return true;
}

bool CVarRegistry::set_bool(std::string_view name, bool value) {
    return set_string(name, value ? "1" : "0");
}

std::string CVarRegistry::get_string(std::string_view name, std::string_view fallback) const {
    if (name.empty()) {
        return std::string(fallback);
    }
    const std::string key = to_lower_ascii(name);
    std::scoped_lock lock(mutex_);
    const auto it = cvars_.find(key);
    if (it == cvars_.end()) {
        return std::string(fallback);
    }
    return it->second.value;
}

f32 CVarRegistry::get_float(std::string_view name, f32 fallback) const {
    if (name.empty()) {
        return fallback;
    }
    std::string raw;
    {
        const std::string key = to_lower_ascii(name);
        std::scoped_lock lock(mutex_);
        const auto it = cvars_.find(key);
        if (it == cvars_.end()) {
            return fallback;
        }
        raw = it->second.value;
    }
    const auto parsed = parse_finite_float(raw);
    return parsed.has_value() ? *parsed : fallback;
}

i32 CVarRegistry::get_int(std::string_view name, i32 fallback) const {
    if (name.empty()) {
        return fallback;
    }
    std::string raw;
    {
        const std::string key = to_lower_ascii(name);
        std::scoped_lock lock(mutex_);
        const auto it = cvars_.find(key);
        if (it == cvars_.end()) {
            return fallback;
        }
        raw = it->second.value;
    }
    const auto parsed = parse_int32(raw);
    return parsed.has_value() ? *parsed : fallback;
}

bool CVarRegistry::get_bool(std::string_view name, bool fallback) const {
    if (name.empty()) {
        return fallback;
    }
    std::string raw;
    {
        const std::string key = to_lower_ascii(name);
        std::scoped_lock lock(mutex_);
        const auto it = cvars_.find(key);
        if (it == cvars_.end()) {
            return fallback;
        }
        raw = it->second.value;
    }

    const std::string low = to_lower_ascii(trim_ascii(raw));
    if (low == "1" || low == "true" || low == "on" || low == "yes") {
        return true;
    }
    if (low == "0" || low == "false" || low == "off" || low == "no" || low.empty()) {
        return false;
    }
    if (const auto fval = parse_finite_float(low)) {
        return *fval != 0.0f;
    }
    return fallback;
}

std::string CVarRegistry::get_help(std::string_view name) const {
    if (name.empty()) {
        return {};
    }
    const std::string key = to_lower_ascii(name);
    std::scoped_lock lock(mutex_);
    const auto it = cvars_.find(key);
    if (it == cvars_.end()) {
        return {};
    }
    return it->second.desc.help;
}

std::vector<std::string> CVarRegistry::list_names(std::string_view prefix) const {
    const std::string lower_prefix = to_lower_ascii(prefix);
    std::vector<std::string> out;
    {
        std::scoped_lock lock(mutex_);
        out.reserve(cvars_.size());
        for (const auto& [key, entry] : cvars_) {
            if (lower_prefix.empty() ||
                (key.size() >= lower_prefix.size() && key.compare(0, lower_prefix.size(), lower_prefix) == 0)) {
                out.push_back(entry.desc.name);
            }
        }
    }

    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        const std::string la = to_lower_ascii(a);
        const std::string lb = to_lower_ascii(b);
        if (la != lb) {
            return la < lb;
        }
        return a < b;
    });
    return out;
}

void CVarRegistry::set_on_change(std::string_view name, CVarChangeCallback on_change) {
    if (name.empty()) {
        return;
    }
    const std::string key = to_lower_ascii(name);
    CVarChangeCallback old_cb;
    {
        std::scoped_lock lock(mutex_);
        const auto it = cvars_.find(key);
        if (it != cvars_.end()) {
            old_cb = std::move(it->second.on_change);
            it->second.on_change = std::move(on_change);
        }
    }
}

} // namespace gsr::core
