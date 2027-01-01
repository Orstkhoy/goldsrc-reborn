#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/test_map_gen.hpp"
#include "gsr/formats/tga.hpp"
#include "gsr/formats/wad3.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

std::string normalize_bind_key_name(std::string_view key_name) {
    std::string k = formats::to_lower_ascii(key_name);
    while (!k.empty() && std::isspace(static_cast<unsigned char>(k.front()))) k.erase(k.begin());
    while (!k.empty() && std::isspace(static_cast<unsigned char>(k.back()))) k.pop_back();
    if (k == "control" || k == "lctrl" || k == "rctrl") return "ctrl";
    if (k == "lshift" || k == "rshift") return "shift";
    if (k == "lalt" || k == "ralt") return "alt";
    if (k == "return" || k == "kp_enter") return "enter";
    if (k == "up") return "uparrow";
    if (k == "down") return "downarrow";
    if (k == "left") return "leftarrow";
    if (k == "right") return "rightarrow";
    if (k == "escape") return "esc";
    if (k == "^" || k == "~") return "`"; // The key left of 1. What it prints depends on the keyboard
    return k;
}

std::string build_release_command_for_bind(std::string_view bound_cmd) {
    std::string release_line;
    std::string cur;
    bool in_quotes = false;
    auto flush_sub = [&](std::string_view sub) {
        std::size_t i = 0;
        while (i < sub.size() && std::isspace(static_cast<unsigned char>(sub[i]))) ++i;
        if (i < sub.size() && sub[i] == '+') {
            if (!release_line.empty()) release_line += "; ";
            release_line.push_back('-');
            release_line.append(sub.substr(i + 1u));
        }
    };
    for (std::size_t i = 0; i < bound_cmd.size(); ++i) {
        const char c = bound_cmd[i];
        if (c == '"') {
            in_quotes = !in_quotes;
            cur.push_back(c);
        } else if (!in_quotes && c == ';') {
            flush_sub(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) {
        flush_sub(cur);
    }
    return release_line;
}

} // namespace

void Engine::reset_default_key_binds() {
    clear_held_key_binds();
    key_binds_.clear();
    key_binds_["w"]          = "+forward";
    key_binds_["uparrow"]    = "+forward";
    key_binds_["s"]          = "+back";
    key_binds_["downarrow"]  = "+back";
    key_binds_["a"]          = "+moveleft";
    key_binds_["leftarrow"]  = "+moveleft";
    key_binds_["d"]          = "+moveright";
    key_binds_["rightarrow"] = "+moveright";
    key_binds_["space"]      = "+jump";
    key_binds_["ctrl"]       = "+duck";
    key_binds_["c"]          = "+duck";
    key_binds_["n"]          = "nightvision";
    key_binds_["shift"]      = "+speed";
    key_binds_["e"]          = "+use";
    key_binds_["r"]          = "+reload";
    key_binds_["mouse1"]     = "+attack";
    key_binds_["enter"]      = "+attack";
    key_binds_["mouse2"]     = "+attack2";
    key_binds_["mwheelup"]   = "invprev";
    key_binds_["mwheeldown"] = "invnext";
    key_binds_["tab"]        = "+showscores";
    key_binds_["k"]          = "+voicerecord";
    key_binds_["f"]          = "impulse 100";
    key_binds_["t"]          = "impulse 201";
    key_binds_["b"]          = "buy";
    key_binds_["o"]          = "buyequip";
    key_binds_[","]          = "buyammo1";
    key_binds_["."]          = "buyammo2";
    key_binds_["f1"]         = "autobuy";
    key_binds_["f2"]         = "rebuy";
    key_binds_["m"]          = "chooseteam";
    key_binds_["g"]          = "drop";
    key_binds_["q"]          = "lastinv";
    key_binds_["y"]          = "messagemode";
    key_binds_["u"]          = "messagemode2";
    key_binds_["v"]          = "noclip";
    key_binds_["1"]          = "slot1";
    key_binds_["2"]          = "slot2";
    key_binds_["3"]          = "slot3";
    key_binds_["4"]          = "slot4";
    key_binds_["5"]          = "slot5";
    key_binds_["6"]          = "slot6";
    key_binds_["7"]          = "slot7";
    key_binds_["8"]          = "slot8";
    key_binds_["9"]          = "slot9";
    key_binds_["0"]          = "slot10";
    key_binds_["`"]          = "toggleconsole";
    key_binds_["f6"]         = "save quicksave";
    key_binds_["f9"]         = "load quicksave";
}

void Engine::bind_key(std::string_view key_name, std::string_view command) {
    const std::string key = normalize_bind_key_name(key_name);
    if (key.empty()) return;
    if (held_bound_keys_.erase(key) > 0u) {
        if (const auto old_it = key_binds_.find(key); old_it != key_binds_.end()) {
            const std::string rel = build_release_command_for_bind(old_it->second);
            if (!rel.empty()) (void)console_.execute_line(rel);
        }
    }
    key_binds_[key] = std::string(command);
}

bool Engine::unbind_key(std::string_view key_name) {
    const std::string key = normalize_bind_key_name(key_name);
    if (key.empty()) return false;
    const auto it = key_binds_.find(key);
    if (it == key_binds_.end() || it->second.empty()) return false;
    if (held_bound_keys_.erase(key) > 0u) {
        const std::string rel = build_release_command_for_bind(it->second);
        if (!rel.empty()) (void)console_.execute_line(rel);
    }
    it->second.clear(); // It stays in the list, so that a saved config also takes away a default key
    return true;
}

// The console key works everywhere: in the menu, in a dialog and in the console itself. A key that types something only types there.
bool Engine::is_console_key(std::string_view key_name) const {
    const std::string key = normalize_bind_key_name(key_name);
    if (get_key_binding(key) != "toggleconsole") return false;
    const bool types = (key.size() == 1 && key != "`") || key == "space" || key == "enter" || key == "backspace" || key == "tab";
    return !types || !(console_overlay_open_ || is_chat_input_open() || is_any_vgui_dialog_open());
}

void Engine::unbind_all_keys() {
    clear_held_key_binds();
    key_binds_.clear();
}

std::string Engine::get_key_binding(std::string_view key_name) const {
    const std::string key = normalize_bind_key_name(key_name);
    const auto it = key_binds_.find(key);
    return (it != key_binds_.end()) ? it->second : std::string{};
}

std::string Engine::serialize_key_bindings() const {
    std::vector<std::pair<std::string, std::string>> sorted(key_binds_.begin(), key_binds_.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string out;
    for (const auto& [k, v] : sorted) {
        out += "bind \"";
        out += k;
        out += "\" \"";
        for (char c : v) {
            if (c != '"' && c != '\r' && c != '\n') out.push_back(c);
        }
        out += "\"\n";
    }
    return out;
}

std::string Engine::serialize_config_cfg() const {
    std::string out = "// Generated by GoldSrc Reborn\nunbindall\n";
    out += serialize_key_bindings();
    out += console_.serialize_archived_cvars();
    return out;
}

bool Engine::handle_key_event(std::string_view key_name, bool pressed) {
    const std::string key = normalize_bind_key_name(key_name);
    if (key.empty()) return false;

    const auto it = key_binds_.find(key);
    if (it == key_binds_.end() || it->second.empty()) {
        if (!pressed) {
            held_bound_keys_.erase(key);
        }
        return false;
    }

    if (pressed) {
        if (!held_bound_keys_.insert(key).second) {
            return true; // Ignore OS auto-repeat while key is already held
        }
        const std::string cmd_copy = it->second;
        (void)console_.execute_line(cmd_copy);
        return true;
    }

    if (held_bound_keys_.erase(key) == 0u) {
        return false;
    }
    const std::string release_cmd = build_release_command_for_bind(it->second);
    if (!release_cmd.empty()) {
        (void)console_.execute_line(release_cmd);
    }
    return true;
}

bool Engine::handle_mouse_wheel(int delta) {
    if (delta == 0) return false;
    const std::string_view key = (delta > 0) ? "mwheelup" : "mwheeldown";
    held_bound_keys_.erase(std::string(key));
    if (!handle_key_event(key, true)) {
        return false;
    }
    pending_wheel_releases_.emplace_back(key);
    return true;
}

void Engine::clear_held_key_binds() noexcept {
    held_bound_keys_.clear();
    pending_wheel_releases_.clear();
    bound_actions_ = BoundActionState{};
    bound_view_dyaw_rad_ = 0.0f;
    bound_view_dpitch_rad_ = 0.0f;
    scoreboard_open_ = false;
    voice_ptt_active_ = false;
}

bool Engine::take_bound_view_angle_delta(f32& out_dyaw_rad, f32& out_dpitch_rad) noexcept {
    if (std::abs(bound_view_dyaw_rad_) <= 1e-6f && std::abs(bound_view_dpitch_rad_) <= 1e-6f) {
        out_dyaw_rad = 0.0f;
        out_dpitch_rad = 0.0f;
        return false;
    }
    out_dyaw_rad = bound_view_dyaw_rad_;
    out_dpitch_rad = bound_view_dpitch_rad_;
    bound_view_dyaw_rad_ = 0.0f;
    bound_view_dpitch_rad_ = 0.0f;
    return true;
}

bool Engine::execute_command(std::string_view line) {
    return console_.execute_line(line);
}

void Engine::console_append_char(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc >= 32u && uc < 127u && console_input_.size() < 256u) {
        console_input_.push_back(c);
        console_history_cursor_ = -1;
    }
}

void Engine::console_backspace() {
    if (!console_input_.empty()) {
        console_input_.pop_back();
        console_history_cursor_ = -1;
    }
}

void Engine::console_autocomplete_input() {
    if (console_input_.empty()) {
        return;
    }
    std::size_t first = 0;
    while (first < console_input_.size() && std::isspace(static_cast<unsigned char>(console_input_[first]))) ++first;
    if (const std::size_t sp = console_input_.find(' ', first); sp != std::string::npos) {
        const std::string cmd_l = formats::to_lower_ascii(std::string_view(console_input_).substr(first, sp - first));
        std::size_t arg_start = sp + 1u;
        while (arg_start < console_input_.size() && console_input_[arg_start] == ' ') ++arg_start;
        const std::string arg_pref = console_input_.substr(arg_start);
        const auto cands = collect_console_argument_candidates(cmd_l, arg_pref);
        if (cands.empty()) return;
        if (cands.size() == 1u) {
            console_input_ = cmd_l + " " + cands.front();
            return;
        }
        std::string lcp = cands.front();
        for (std::size_t i = 1; i < cands.size(); ++i) {
            std::size_t k = 0;
            while (k < lcp.size() && k < cands[i].size() && lcp[k] == cands[i][k]) ++k;
            lcp.resize(k);
        }
        if (lcp.size() > arg_pref.size()) {
            console_input_ = cmd_l + " " + lcp;
        }
        std::string summary;
        const std::size_t cap = std::min<std::size_t>(cands.size(), 12u);
        for (std::size_t i = 0; i < cap; ++i) {
            if (i > 0) summary += "  ";
            summary += cands[i];
        }
        if (cands.size() > cap) summary += "  (+" + std::to_string(cands.size() - cap) + " more)";
        console_.print("] " + cmd_l + " " + arg_pref + "* -> " + summary);
        return;
    }
    const std::string prefix = console_input_.substr(first);
    const auto matches = console_.autocomplete(prefix);
    if (matches.empty()) {
        return;
    }
    if (matches.size() == 1u) {
        console_input_ = matches.front() + " ";
        return;
    }
    std::string lcp = matches.front();
    for (std::size_t i = 1; i < matches.size(); ++i) {
        std::size_t k = 0;
        while (k < lcp.size() && k < matches[i].size() && lcp[k] == matches[i][k]) ++k;
        lcp.resize(k);
    }
    if (lcp.size() > prefix.size()) {
        console_input_ = lcp;
    }
    std::string summary;
    const std::size_t cap = std::min<std::size_t>(matches.size(), 12u);
    for (std::size_t i = 0; i < cap; ++i) {
        if (i > 0) summary += "  ";
        summary += matches[i];
    }
    if (matches.size() > cap) {
        summary += "  (+" + std::to_string(matches.size() - cap) + " more)";
    }
    console_.print("] " + prefix + "* -> " + summary);
}

void Engine::console_history_navigate(int delta) {
    const auto hist = console_.input_history();
    if (hist.empty() || delta == 0) {
        return;
    }
    const int n = static_cast<int>(hist.size());
    if (console_history_cursor_ < 0) {
        console_history_cursor_ = (delta < 0) ? (n - 1) : 0;
    } else {
        console_history_cursor_ = std::clamp(console_history_cursor_ + delta, 0, n);
    }
    if (console_history_cursor_ >= 0 && console_history_cursor_ < n) {
        console_input_ = hist[static_cast<std::size_t>(console_history_cursor_)];
    } else {
        console_input_.clear();
        console_history_cursor_ = -1;
    }
}

void Engine::console_submit_input() {
    if (console_input_.empty()) {
        return;
    }
    const std::string cmd = std::move(console_input_);
    console_input_.clear();
    console_history_cursor_ = -1;
    console_scroll_offset_ = 0;
    console_.record_input_history(cmd);
    console_.print("] " + cmd);
    (void)execute_command(cmd);
}

void Engine::console_clear_input() {
    console_input_.clear();
    console_history_cursor_ = -1;
}


} // namespace gsr::runtime
