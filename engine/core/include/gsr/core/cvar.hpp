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

// GoldSrc cvardef.h compatible flags.
enum CVarFlags : u32 {
    kCvarNone          = 0u,
    kCvarArchive       = (1u << 0), // FCVAR_ARCHIVE: saved to config.cfg
    kCvarUserInfo      = (1u << 1), // FCVAR_USERINFO: changes client userinfo
    kCvarServer        = (1u << 2), // FCVAR_SERVER: notifies players when changed
    kCvarExtDll        = (1u << 3), // FCVAR_EXTDLL: defined by external game DLL
    kCvarClientDll     = (1u << 4), // FCVAR_CLIENTDLL: defined by client DLL
    kCvarProtected     = (1u << 5), // FCVAR_PROTECTED: password/secret; never broadcast or archived
    kCvarSpOnly        = (1u << 6), // FCVAR_SPONLY: cannot be changed by clients in multiplayer
    kCvarPrintableOnly = (1u << 7), // FCVAR_PRINTABLEONLY: strips non-printable control bytes
    kCvarUnlogged      = (1u << 8), // FCVAR_UNLOGGED: omit change notice from server logs
    kCvarCheat         = (1u << 9), // FCVAR_CHEAT: requires sv_cheats != 0 when modified via console
};

inline constexpr u32 FCVAR_NONE          = kCvarNone;
inline constexpr u32 FCVAR_ARCHIVE       = kCvarArchive;
inline constexpr u32 FCVAR_USERINFO      = kCvarUserInfo;
inline constexpr u32 FCVAR_SERVER        = kCvarServer;
inline constexpr u32 FCVAR_EXTDLL        = kCvarExtDll;
inline constexpr u32 FCVAR_CLIENTDLL     = kCvarClientDll;
inline constexpr u32 FCVAR_PROTECTED     = kCvarProtected;
inline constexpr u32 FCVAR_SPONLY        = kCvarSpOnly;
inline constexpr u32 FCVAR_PRINTABLEONLY = kCvarPrintableOnly;
inline constexpr u32 FCVAR_UNLOGGED      = kCvarUnlogged;
inline constexpr u32 FCVAR_CHEAT         = kCvarCheat;

struct CVar;
using CVarChangeCallback = std::function<void(const CVar& cv, std::string_view old_value)>;

struct CVar {
    std::string name;
    std::string value;
    std::string default_value;
    std::string description;
    f32 float_value = 0.0f;
    i32 int_value = 0;
    u32 flags = kCvarNone;
    bool has_min = false;
    bool has_max = false;
    f32 min_value = 0.0f;
    f32 max_value = 0.0f;
    CVarChangeCallback on_change;

    [[nodiscard]] bool as_bool() const noexcept { return float_value != 0.0f; }
    [[nodiscard]] bool has_flag(u32 flag) const noexcept { return (flags & flag) != 0u; }
};

using CommandCallback = std::function<void(const std::vector<std::string>& args)>;
// Asked before a line runs a command or changes a setting. Returns why it may not, or nothing. `cvar_flags` is 0 for a command.
using StatementGuard = std::function<std::string(const std::vector<std::string>& args, u32 cvar_flags)>;

// Classic Quake/GoldSrc CVar registry, frame-deferred Cbuf, & command console (.cfg parser + command dispatch).
class Console {
public:
    CVar& register_cvar(
        std::string name,
        std::string default_val,
        std::string description = {},
        u32 flags = kCvarNone
    );
    CVar& register_cvar_bounded(
        std::string name,
        std::string default_val,
        f32 min_val,
        f32 max_val,
        std::string description = {},
        u32 flags = kCvarNone
    );
    void set_cvar_bounds(std::string_view name, f32 min_val, f32 max_val);
    void set_cvar_flags(std::string_view name, u32 flags);
    void set_cvar_change_callback(std::string_view name, CVarChangeCallback callback);
    void set_statement_guard(StatementGuard guard) { statement_guard_ = std::move(guard); }

    void register_command(std::string name, CommandCallback callback, std::string description = {});

    [[nodiscard]] bool has_command(std::string_view name) const;
    [[nodiscard]] CVar* find_cvar(std::string_view name);
    [[nodiscard]] const CVar* find_cvar(std::string_view name) const;

    template <typename Fn>
    decltype(auto) with_cvar_map(Fn&& fn) const {
        std::scoped_lock lock(mutex_);
        return fn(cvars_);
    }

    bool set_cvar(std::string_view name, std::string_view value, bool enforce_restrictions = false);
    void set_multiplayer_client_restricted(bool restricted) noexcept;
    [[nodiscard]] bool is_multiplayer_client_restricted() const noexcept;

    [[nodiscard]] f32 get_float(std::string_view name, f32 fallback = 0.0f) const;
    [[nodiscard]] i32 get_int(std::string_view name, i32 fallback = 0) const;
    [[nodiscard]] bool get_bool(std::string_view name, bool fallback = false) const;
    [[nodiscard]] std::string get_string(std::string_view name, std::string_view fallback = {}) const;

    // Serializes all FCVAR_ARCHIVE (non-FCVAR_PROTECTED) CVars as sorted `<name> "<value>"` lines.
    [[nodiscard]] std::string serialize_archived_cvars() const;

    // Executes a single command line (may contain ';' separators, quotes, 'wait', and '//' comments).
    bool execute_line(std::string_view line);
    // Executes a multi-line GoldSrc .cfg script (autoexec.cfg / config.cfg).
    u32 execute_config(std::string_view cfg_text);

    // GoldSrc frame-deferred Command Buffer (Cbuf_AddText / Cbuf_InsertText / Cbuf_Execute + `wait`).
    void cbuf_add_text(std::string_view text);
    void cbuf_insert_text(std::string_view text);
    u32 cbuf_execute();
    void cbuf_clear();
    [[nodiscard]] bool has_pending_cbuf() const;
    [[nodiscard]] u32 cbuf_wait_frames() const;

    // Console UX helpers: prefix tab-completion & submitted command input recall.
    [[nodiscard]] std::vector<std::string> autocomplete(std::string_view prefix) const;
    [[nodiscard]] std::vector<std::string> list_command_names() const;
    void record_input_history(std::string line);
    [[nodiscard]] std::vector<std::string> input_history() const;

    [[nodiscard]] std::vector<std::string> history() const;
    void clear_output();
    void print(std::string line);

private:
    static std::string to_lower(std::string_view s);
    static std::vector<std::string> tokenize_command(std::string_view cmd);
    static bool split_statements(std::string_view text, std::vector<std::string>& out_stmts, bool& out_bad_quote);
    static std::string sanitize_printable(std::string_view sv);
    static std::string format_clamped_double(f64 v);
    static void update_parsed_values(CVar& cv) noexcept;
    bool assign_cvar_locked(
        std::unique_lock<std::recursive_mutex>& lock,
        CVar& cv,
        std::string new_val,
        bool enforce_restrictions,
        bool echo_change
    );
    bool execute_single_statement_locked(
        std::unique_lock<std::recursive_mutex>& lock,
        std::string_view stmt,
        bool& out_triggered_wait,
        u32& out_wait_frames
    );

    struct CommandEntry {
        CommandCallback callback;
        std::string description;
    };

    static constexpr u32 kMaxExecDepth = 16;
    static constexpr std::size_t kMaxCbufBytes = 65536;
    static constexpr std::size_t kMaxInputHistory = 64;

    mutable std::recursive_mutex mutex_;
    std::unordered_map<std::string, CVar> cvars_;
    std::unordered_map<std::string, CommandEntry> commands_;
    std::deque<std::string> output_log_;
    std::deque<std::string> input_history_;
    std::deque<std::string> cbuf_queue_;
    u32 cbuf_wait_frames_ = 0;
    StatementGuard statement_guard_;
    u32 exec_depth_ = 0;
    bool mp_client_restricted_ = false;
};

} // namespace gsr::core
