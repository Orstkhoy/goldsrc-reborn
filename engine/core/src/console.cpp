#include "gsr/core/console.hpp"

#include <algorithm>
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

bool ends_with_ci(std::string_view value, std::string_view suffix) {
    if (value.size() < suffix.size()) {
        return false;
    }
    const std::string tail = to_lower_ascii(value.substr(value.size() - suffix.size()));
    return tail == to_lower_ascii(suffix);
}

bool contains_ci(std::string_view haystack, std::string_view lower_needle) {
    if (lower_needle.empty()) {
        return true;
    }
    const std::string lower_hay = to_lower_ascii(haystack);
    return lower_hay.find(lower_needle) != std::string::npos;
}

bool is_inline_whitespace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

} // namespace

Console::Console(CVarRegistry& cvars) : cvars_(cvars) {
    register_builtin_commands();
}

void Console::bind_vfs(const Vfs* vfs) noexcept {
    bound_vfs_.store(vfs, std::memory_order_release);
}

void Console::register_command(std::string name, std::string help, ConsoleCommandFn fn) {
    if (name.empty() || !fn) {
        return;
    }
    const std::string key = to_lower_ascii(name);
    ConsoleCommandFn old_fn;
    {
        std::scoped_lock lock(commands_mutex_);
        const auto it = commands_.find(key);
        if (it != commands_.end()) {
            old_fn = std::move(it->second.fn);
            it->second.name = std::move(name);
            it->second.help = std::move(help);
            it->second.fn = std::move(fn);
        } else {
            commands_.emplace(key, CommandEntry{std::move(name), std::move(help), std::move(fn)});
        }
    }
}

void Console::push_single_line_locked(std::string line) {
    if (scrollback_count_ < kMaxScrollbackLines) {
        const std::size_t idx = (scrollback_head_ + scrollback_count_) % kMaxScrollbackLines;
        scrollback_[idx] = std::move(line);
        ++scrollback_count_;
    } else {
        scrollback_[scrollback_head_] = std::move(line);
        scrollback_head_ = (scrollback_head_ + 1) % kMaxScrollbackLines;
    }
}

void Console::print(std::string_view line) {
    std::scoped_lock lock(lines_mutex_);
    if (line.find('\n') == std::string_view::npos) {
        std::string clean(line);
        if (!clean.empty() && clean.back() == '\r') {
            clean.pop_back();
        }
        push_single_line_locked(std::move(clean));
        return;
    }

    std::size_t pos = 0;
    while (pos <= line.size()) {
        const std::size_t nl = line.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? line.size() : nl;
        std::string_view segment = line.substr(pos, end - pos);
        if (!segment.empty() && segment.back() == '\r') {
            segment.remove_suffix(1);
        }
        push_single_line_locked(std::string(segment));
        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
        if (pos == line.size()) {
            break; // Avoid pushing a spurious trailing empty line after final '\n'
        }
    }
}

void Console::clear_lines() {
    std::scoped_lock lock(lines_mutex_);
    for (std::size_t i = 0; i < scrollback_count_; ++i) {
        scrollback_[(scrollback_head_ + i) % kMaxScrollbackLines].clear();
    }
    scrollback_head_ = 0;
    scrollback_count_ = 0;
}

std::vector<std::string> Console::lines() const {
    std::scoped_lock lock(lines_mutex_);
    std::vector<std::string> out;
    out.reserve(scrollback_count_);
    for (std::size_t i = 0; i < scrollback_count_; ++i) {
        out.push_back(scrollback_[(scrollback_head_ + i) % kMaxScrollbackLines]);
    }
    return out;
}

std::string Console::joined_lines(std::size_t max_lines) const {
    std::scoped_lock lock(lines_mutex_);
    if (max_lines == 0 || scrollback_count_ == 0) {
        return {};
    }

    const std::size_t take = std::min(scrollback_count_, max_lines);
    const std::size_t start_offset = scrollback_count_ - take;

    std::size_t total_chars = take > 0 ? (take - 1) : 0;
    for (std::size_t i = 0; i < take; ++i) {
        total_chars += scrollback_[(scrollback_head_ + start_offset + i) % kMaxScrollbackLines].size();
    }

    std::string out;
    out.reserve(total_chars);
    for (std::size_t i = 0; i < take; ++i) {
        if (i > 0) {
            out.push_back('\n');
        }
        out += scrollback_[(scrollback_head_ + start_offset + i) % kMaxScrollbackLines];
    }
    return out;
}

std::vector<std::vector<std::string>> Console::tokenize_script(std::string_view text) {
    // Strip optional UTF-8 BOM.
    if (text.size() >= 3 &&
        static_cast<u8>(text[0]) == 0xEF &&
        static_cast<u8>(text[1]) == 0xBB &&
        static_cast<u8>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    std::vector<std::vector<std::string>> commands;
    std::vector<std::string> current_cmd;
    std::string current_token;
    bool has_token = false;
    bool in_quotes = false;

    auto flush_token = [&]() {
        if (has_token) {
            current_cmd.push_back(std::move(current_token));
            current_token.clear();
            has_token = false;
        }
    };

    auto flush_command = [&]() {
        flush_token();
        if (!current_cmd.empty()) {
            commands.push_back(std::move(current_cmd));
            current_cmd.clear();
        }
    };

    const std::size_t len = text.size();
    for (std::size_t i = 0; i < len; ++i) {
        const char c = text[i];

        if (in_quotes) {
            // Never let an unclosed quote swallow subsequent .cfg lines.
            if (c == '\n') {
                in_quotes = false;
                flush_command();
                continue;
            }
            if (c == '\r') {
                continue;
            }
            if (c == '\\' && i + 1 < len) {
                const char next = text[i + 1];
                // Preserve classic Half-Life `bind "\" "+use"` where the entire quoted token is a single backslash.
                const bool is_hl1_backslash_key =
                    next == '"' && current_token.empty() &&
                    (i + 2 >= len || is_inline_whitespace(text[i + 2]) || text[i + 2] == '\n' ||
                     text[i + 2] == '\r' || text[i + 2] == ';');
                if (is_hl1_backslash_key) {
                    current_token.push_back('\\');
                    in_quotes = false;
                    ++i;
                    continue;
                }
                if (next == '"' || next == '\\') {
                    current_token.push_back(next);
                    ++i;
                    continue;
                }
            }
            if (c == '"') {
                in_quotes = false;
                continue;
            }
            current_token.push_back(c);
            continue;
        }

        // Line comment outside quotes: skip to end of line.
        if (c == '/' && i + 1 < len && text[i + 1] == '/') {
            flush_command();
            i += 2;
            while (i < len && text[i] != '\n') {
                ++i;
            }
            continue;
        }

        if (c == '\n' || c == ';') {
            flush_command();
            continue;
        }

        if (is_inline_whitespace(c)) {
            flush_token();
            continue;
        }

        if (c == '"') {
            in_quotes = true;
            has_token = true;
            continue;
        }

        current_token.push_back(c);
        has_token = true;
    }

    flush_command();
    return commands;
}

void Console::execute_line(std::string_view line) {
    (void)execute_script_internal(line);
}

void Console::execute_text(std::string_view script_text) {
    (void)execute_script_internal(script_text);
}

namespace {

struct ThreadExecContext {
    u32 depth = 0;
    const Vfs* active_vfs = nullptr;
};

ThreadExecContext& thread_exec_context() noexcept {
    thread_local ThreadExecContext ctx{};
    return ctx;
}

} // namespace

Result<u32> Console::exec_file(const Vfs& vfs, std::string_view virtual_path) {
    ThreadExecContext& ctx = thread_exec_context();
    if (ctx.depth >= kMaxExecDepth) {
        return Error{"exec recursion depth limit (" + std::to_string(kMaxExecDepth) + ") exceeded: " + std::string(virtual_path)};
    }

    auto read_res = vfs.read_file(virtual_path);
    if (!read_res && !ends_with_ci(virtual_path, ".cfg")) {
        const std::string with_ext = std::string(virtual_path) + ".cfg";
        if (vfs.exists(with_ext)) {
            read_res = vfs.read_file(with_ext);
        }
    }
    if (!read_res) {
        return read_res.error();
    }

    const auto& bytes = read_res.value();
    const std::string_view text = bytes.empty()
                                      ? std::string_view{}
                                      : std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());

    struct ExecScopeGuard {
        ThreadExecContext& ctx;
        const Vfs* prev_vfs;
        ~ExecScopeGuard() noexcept {
            ctx.active_vfs = prev_vfs;
            if (ctx.depth > 0u) {
                --ctx.depth;
            }
        }
    };

    const Vfs* prev_vfs = ctx.active_vfs;
    ctx.active_vfs = &vfs;
    ++ctx.depth;
    ExecScopeGuard scope{ctx, prev_vfs};

    return execute_script_internal(text);
}

void Console::enqueue_command(std::string command) {
    std::scoped_lock lock(pending_mutex_);
    pending_commands_.push_back(std::move(command));
}

u32 Console::execute_pending() {
    std::vector<std::string> batch;
    {
        std::scoped_lock lock(pending_mutex_);
        batch.swap(pending_commands_);
    }

    u32 executed = 0;
    for (const auto& cmd : batch) {
        executed += execute_script_internal(cmd);
    }
    return executed;
}

std::vector<std::string> Console::list_commands(std::string_view prefix) const {
    const std::string lower_prefix = to_lower_ascii(prefix);
    std::vector<std::string> out;
    {
        std::scoped_lock lock(commands_mutex_);
        out.reserve(commands_.size());
        for (const auto& [key, entry] : commands_) {
            if (lower_prefix.empty() ||
                (key.size() >= lower_prefix.size() && key.compare(0, lower_prefix.size(), lower_prefix) == 0)) {
                out.push_back(entry.name);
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

std::vector<std::string> Console::complete_prefix(std::string_view prefix) const {
    auto cmds = list_commands(prefix);
    auto cvars = cvars_.list_names(prefix);

    std::unordered_map<std::string, std::string> merged;
    merged.reserve(cmds.size() + cvars.size());
    for (auto& c : cmds) {
        merged.emplace(to_lower_ascii(c), std::move(c));
    }
    for (auto& v : cvars) {
        merged.emplace(to_lower_ascii(v), std::move(v));
    }

    std::vector<std::string> out;
    out.reserve(merged.size());
    for (auto& [k, name] : merged) {
        (void)k;
        out.push_back(std::move(name));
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

u32 Console::execute_script_internal(std::string_view script_text) {
    const auto commands = tokenize_script(script_text);
    u32 executed = 0;
    for (const auto& tokens : commands) {
        if (!tokens.empty()) {
            dispatch_command(tokens);
            ++executed;
        }
    }
    return executed;
}

void Console::dispatch_command(const std::vector<std::string>& tokens) {
    if (tokens.empty()) {
        return;
    }

    std::vector<std::string_view> args;
    args.reserve(tokens.size());
    for (const auto& tok : tokens) {
        args.emplace_back(tok);
    }

    const std::string key = to_lower_ascii(args[0]);
    ConsoleCommandFn cmd_fn;
    {
        std::scoped_lock lock(commands_mutex_);
        const auto it = commands_.find(key);
        if (it != commands_.end()) {
            cmd_fn = it->second.fn;
        }
    }

    if (cmd_fn) {
        cmd_fn(args, *this);
        return;
    }

    if (cvars_.exists(args[0])) {
        if (args.size() == 1) {
            const std::string value = cvars_.get_string(args[0]);
            const std::string help = cvars_.get_help(args[0]);
            if (!help.empty()) {
                print(std::string(args[0]) + " = \"" + value + "\" (" + help + ")");
            } else {
                print(std::string(args[0]) + " = \"" + value + "\"");
            }
        } else {
            if (cvars_.set_string(args[0], args[1])) {
                print(std::string(args[0]) + " = \"" + cvars_.get_string(args[0]) + "\"");
            } else {
                print("Failed to set CVar '" + std::string(args[0]) + "' to '" + std::string(args[1]) + "'");
            }
        }
        return;
    }

    print("Unknown command: " + std::string(args[0]));
}

void Console::register_builtin_commands() {
    register_command(
        "echo",
        "Print text to the console",
        [](std::span<const std::string_view> args, Console& console) {
            if (args.size() <= 1) {
                console.print("");
                return;
            }
            std::string msg;
            for (std::size_t i = 1; i < args.size(); ++i) {
                if (i > 1) {
                    msg.push_back(' ');
                }
                msg.append(args[i]);
            }
            console.print(msg);
        }
    );

    register_command(
        "cvarlist",
        "List CVars and their current values [prefix]",
        [](std::span<const std::string_view> args, Console& console) {
            const std::string_view prefix = (args.size() >= 2) ? args[1] : std::string_view{};
            const auto names = console.cvars().list_names(prefix);
            for (const auto& name : names) {
                const std::string val = console.cvars().get_string(name);
                const std::string help = console.cvars().get_help(name);
                if (!help.empty()) {
                    console.print(name + " = \"" + val + "\" - " + help);
                } else {
                    console.print(name + " = \"" + val + "\"");
                }
            }
            console.print(std::to_string(names.size()) + " CVar(s) listed");
        }
    );

    register_command(
        "cmdlist",
        "List registered console commands [prefix]",
        [](std::span<const std::string_view> args, Console& console) {
            const std::string_view prefix = (args.size() >= 2) ? args[1] : std::string_view{};
            const std::string lower_prefix = to_lower_ascii(prefix);

            std::vector<std::pair<std::string, std::string>> items;
            {
                std::scoped_lock lock(console.commands_mutex_);
                items.reserve(console.commands_.size());
                for (const auto& [key, entry] : console.commands_) {
                    if (lower_prefix.empty() ||
                        (key.size() >= lower_prefix.size() && key.compare(0, lower_prefix.size(), lower_prefix) == 0)) {
                        items.emplace_back(entry.name, entry.help);
                    }
                }
            }

            std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
                const std::string la = to_lower_ascii(a.first);
                const std::string lb = to_lower_ascii(b.first);
                if (la != lb) {
                    return la < lb;
                }
                return a.first < b.first;
            });

            for (const auto& [name, help] : items) {
                if (!help.empty()) {
                    console.print(name + " - " + help);
                } else {
                    console.print(name);
                }
            }
            console.print(std::to_string(items.size()) + " command(s) listed");
        }
    );

    register_command(
        "find",
        "Search commands and CVars by substring",
        [](std::span<const std::string_view> args, Console& console) {
            if (args.size() < 2 || args[1].empty()) {
                console.print("Usage: find <substring>");
                return;
            }
            const std::string needle = to_lower_ascii(args[1]);

            std::vector<std::pair<std::string, std::string>> matched_cmds;
            {
                std::scoped_lock lock(console.commands_mutex_);
                for (const auto& [key, entry] : console.commands_) {
                    (void)key;
                    if (contains_ci(entry.name, needle) || contains_ci(entry.help, needle)) {
                        matched_cmds.emplace_back(entry.name, entry.help);
                    }
                }
            }
            std::sort(matched_cmds.begin(), matched_cmds.end(), [](const auto& a, const auto& b) {
                return to_lower_ascii(a.first) < to_lower_ascii(b.first);
            });

            std::vector<std::string> matched_cvars;
            for (const auto& name : console.cvars().list_names()) {
                const std::string help = console.cvars().get_help(name);
                if (contains_ci(name, needle) || contains_ci(help, needle)) {
                    matched_cvars.push_back(name);
                }
            }

            for (const auto& [name, help] : matched_cmds) {
                if (!help.empty()) {
                    console.print("[cmd] " + name + " - " + help);
                } else {
                    console.print("[cmd] " + name);
                }
            }
            for (const auto& name : matched_cvars) {
                const std::string val = console.cvars().get_string(name);
                const std::string help = console.cvars().get_help(name);
                if (!help.empty()) {
                    console.print("[cvar] " + name + " = \"" + val + "\" - " + help);
                } else {
                    console.print("[cvar] " + name + " = \"" + val + "\"");
                }
            }

            if (matched_cmds.empty() && matched_cvars.empty()) {
                console.print("No commands or CVars matching: " + std::string(args[1]));
            }
        }
    );

    register_command(
        "toggle",
        "Toggle a CVar between 0/1 or two values <cvar> [valA valB]",
        [](std::span<const std::string_view> args, Console& console) {
            if (args.size() < 2) {
                console.print("Usage: toggle <cvar> [valA valB]");
                return;
            }
            const std::string_view name = args[1];
            if (!console.cvars().exists(name)) {
                console.print("Unknown CVar: " + std::string(name));
                return;
            }

            std::string_view next_val;
            if (args.size() >= 4) {
                const std::string current = console.cvars().get_string(name);
                next_val = (to_lower_ascii(current) == to_lower_ascii(args[2])) ? args[3] : args[2];
            } else {
                const bool current_bool = console.cvars().get_bool(name, false);
                next_val = current_bool ? "0" : "1";
            }

            if (console.cvars().set_string(name, next_val)) {
                console.print(std::string(name) + " = \"" + console.cvars().get_string(name) + "\"");
            } else {
                console.print("Failed to toggle CVar '" + std::string(name) + "'");
            }
        }
    );

    register_command(
        "clear",
        "Clear console scrollback",
        [](std::span<const std::string_view> /*args*/, Console& console) {
            console.clear_lines();
        }
    );

    register_command(
        "exec",
        "Execute a .cfg script file from the VFS <cfgfile>",
        [](std::span<const std::string_view> args, Console& console) {
            if (args.size() < 2 || args[1].empty()) {
                console.print("Usage: exec <cfgfile>");
                return;
            }
            const Vfs* active = thread_exec_context().active_vfs;
            const Vfs* target_vfs = active
                                        ? active
                                        : console.bound_vfs_.load(std::memory_order_acquire);
            if (!target_vfs) {
                console.print("exec failed: no VFS bound");
                return;
            }
            auto res = console.exec_file(*target_vfs, args[1]);
            if (!res) {
                console.print("exec failed: " + res.error().message);
            }
        }
    );
}

} // namespace gsr::core
