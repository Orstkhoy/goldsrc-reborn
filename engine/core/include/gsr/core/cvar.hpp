#pragma once

#include "gsr/core/types.hpp"

#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::core {

struct CVar {
    std::string name;
    std::string value;
    std::string default_value;
    std::string description;
    f32 float_value = 0.0f;
    i32 int_value = 0;

    [[nodiscard]] bool as_bool() const noexcept { return float_value != 0.0f; }
};

using CommandCallback = std::function<void(const std::vector<std::string>& args)>;

// Classic Quake/GoldSrc CVar registry & command console (.cfg parser + command dispatch).
class Console {
public:
    CVar& register_cvar(std::string name, std::string default_val, std::string description = {});
    void register_command(std::string name, CommandCallback callback, std::string description = {});

    [[nodiscard]] bool has_command(std::string_view name) const;
    [[nodiscard]] CVar* find_cvar(std::string_view name);
    [[nodiscard]] const CVar* find_cvar(std::string_view name) const;

    template <typename Fn>
    decltype(auto) with_cvar_map(Fn&& fn) const {
        std::scoped_lock lock(mutex_);
        return fn(cvars_);
    }

    bool set_cvar(std::string_view name, std::string_view value);
    [[nodiscard]] f32 get_float(std::string_view name, f32 fallback = 0.0f) const;
    [[nodiscard]] i32 get_int(std::string_view name, i32 fallback = 0) const;
    [[nodiscard]] bool get_bool(std::string_view name, bool fallback = false) const;
    [[nodiscard]] std::string get_string(std::string_view name, std::string_view fallback = {}) const;

    // Executes a single command line (may contain ';' separators, quotes, and '//' comments).
    bool execute_line(std::string_view line);
    // Executes a multi-line GoldSrc .cfg script (autoexec.cfg / config.cfg).
    u32 execute_config(std::string_view cfg_text);

    [[nodiscard]] std::vector<std::string> history() const;
    void print(std::string line);

private:
    static std::string to_lower(std::string_view s);
    static std::vector<std::string> tokenize_command(std::string_view cmd);
    static void update_parsed_values(CVar& cv) noexcept;

    struct CommandEntry {
        CommandCallback callback;
        std::string description;
    };

    static constexpr u32 kMaxExecDepth = 16;

    mutable std::recursive_mutex mutex_;
    std::unordered_map<std::string, CVar> cvars_;
    std::unordered_map<std::string, CommandEntry> commands_;
    std::deque<std::string> output_log_;
    u32 exec_depth_ = 0;
};

} // namespace gsr::core
