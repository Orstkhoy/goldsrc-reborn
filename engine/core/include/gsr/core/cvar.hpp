#pragma once

#include "gsr/core/types.hpp"

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::core {

enum class CVarFlags : u32 {
    None     = 0,
    Archive  = 1u << 0,
    ReadOnly = 1u << 1,
    Cheat    = 1u << 2
};

[[nodiscard]] constexpr u32 cvar_flag(CVarFlags flag) noexcept {
    return static_cast<u32>(flag);
}

[[nodiscard]] constexpr bool has_cvar_flag(u32 flags, CVarFlags flag) noexcept {
    return (flags & static_cast<u32>(flag)) != 0u;
}

struct CVarDesc {
    std::string name;
    std::string default_value;
    std::string help;
    u32 flags = 0;
    std::optional<f32> min_value;
    std::optional<f32> max_value;
};

using CVarChangeCallback = std::function<void(std::string_view name, std::string_view new_value)>;

class CVarRegistry {
public:
    CVarRegistry() = default;

    CVarRegistry(const CVarRegistry&) = delete;
    CVarRegistry& operator=(const CVarRegistry&) = delete;

    void register_cvar(CVarDesc desc, CVarChangeCallback on_change = {});

    [[nodiscard]] bool exists(std::string_view name) const;

    bool set_string(std::string_view name, std::string_view value);
    bool set_float(std::string_view name, f32 value);
    bool set_int(std::string_view name, i32 value);
    bool set_bool(std::string_view name, bool value);

    [[nodiscard]] std::string get_string(std::string_view name, std::string_view fallback = {}) const;
    [[nodiscard]] f32 get_float(std::string_view name, f32 fallback = 0.0f) const;
    [[nodiscard]] i32 get_int(std::string_view name, i32 fallback = 0) const;
    [[nodiscard]] bool get_bool(std::string_view name, bool fallback = false) const;
    [[nodiscard]] std::string get_help(std::string_view name) const;
    [[nodiscard]] std::vector<std::string> list_names(std::string_view prefix = {}) const;

    void set_on_change(std::string_view name, CVarChangeCallback on_change);

private:
    struct Entry {
        CVarDesc desc;
        std::string value;
        CVarChangeCallback on_change;
    };

    mutable std::mutex mutex_;
    std::unordered_map<std::string, Entry> cvars_;
};

} // namespace gsr::core
