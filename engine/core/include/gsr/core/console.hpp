#pragma once

#include "gsr/core/cvar.hpp"
#include "gsr/core/types.hpp"
#include "gsr/core/vfs.hpp"

#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::core {

class Console;

using ConsoleCommandFn = std::function<void(std::span<const std::string_view> args, Console& console)>;

class Console {
public:
    static constexpr std::size_t kMaxScrollbackLines = 256;
    static constexpr u32 kMaxExecDepth = 8;

    explicit Console(CVarRegistry& cvars);

    Console(const Console&) = delete;
    Console& operator=(const Console&) = delete;

    void bind_vfs(const Vfs* vfs) noexcept;
    void register_command(std::string name, std::string help, ConsoleCommandFn fn);

    void print(std::string_view line);
    void clear_lines();
    [[nodiscard]] std::vector<std::string> lines() const;
    [[nodiscard]] std::string joined_lines(std::size_t max_lines = 48) const;

    void execute_line(std::string_view line);
    void execute_text(std::string_view script_text);
    [[nodiscard]] Result<u32> exec_file(const Vfs& vfs, std::string_view virtual_path);

    void enqueue_command(std::string command);
    u32 execute_pending();

    [[nodiscard]] std::vector<std::string> complete_prefix(std::string_view prefix) const;
    [[nodiscard]] std::vector<std::string> list_commands(std::string_view prefix = {}) const;
    [[nodiscard]] CVarRegistry& cvars() noexcept { return cvars_; }

    [[nodiscard]] static std::vector<std::vector<std::string>> tokenize_script(std::string_view text);

private:
    struct CommandEntry {
        std::string name;
        std::string help;
        ConsoleCommandFn fn;
    };

    void register_builtin_commands();
    u32 execute_script_internal(std::string_view script_text);
    void dispatch_command(const std::vector<std::string>& tokens);
    void push_single_line_locked(std::string line);

    CVarRegistry& cvars_;
    std::atomic<const Vfs*> bound_vfs_{nullptr};

    mutable std::mutex commands_mutex_;
    std::unordered_map<std::string, CommandEntry> commands_;

    mutable std::mutex lines_mutex_;
    std::array<std::string, kMaxScrollbackLines> scrollback_{};
    std::size_t scrollback_head_ = 0;
    std::size_t scrollback_count_ = 0;

    mutable std::mutex pending_mutex_;
    std::vector<std::string> pending_commands_;
};

} // namespace gsr::core
