#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/tga.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gsr::formats {

struct VguiColor {
    f32 r = 1.0f;
    f32 g = 1.0f;
    f32 b = 1.0f;
    f32 a = 1.0f;
};

struct VguiScheme {
    bool is_cstrike = false;
    VguiColor window_bg{};
    VguiColor title_bg{};
    VguiColor panel_bg{};
    VguiColor border_bright{};
    VguiColor border_dark{};
    VguiColor button_bg{};
    VguiColor button_hover{};
    VguiColor text_normal{};
    VguiColor text_bright{};
    VguiColor text_dim{};
    VguiColor accent{};
    VguiColor hud_primary{};
    VguiColor hud_critical{};
    VguiColor hud_money{};
};

struct GameMenuEntry {
    std::string label;
    std::string command;
    bool only_in_game = false;
    bool not_in_game = false;
    bool only_multi = false;
    bool not_multi = false;
};

struct BackgroundTileRef {
    std::string path;
    bool scaled = false;
    u32 x = 0;
    u32 y = 0;
    u32 target_width = 0;
    u32 target_height = 0;
};

struct StitchedImage {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba8;
};

struct HudSpriteRect {
    std::string name;
    i32 resolution = 640;
    std::string sprite_file;
    i32 x = 0;
    i32 y = 0;
    i32 width = 0;
    i32 height = 0;
};

struct HudSpriteAtlasEntry {
    std::string name;
    f32 u0 = 0.0f;
    f32 v0 = 0.0f;
    f32 u1 = 0.0f;
    f32 v1 = 0.0f;
    i32 width = 0;
    i32 height = 0;
    bool additive = true;
};

struct HudSpriteAtlas {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba8;
    std::vector<HudSpriteAtlasEntry> entries;

    [[nodiscard]] const HudSpriteAtlasEntry* find(std::string_view name) const noexcept {
        for (const auto& entry : entries) {
            if (entry.name == name) {
                return &entry;
            }
        }
        auto lower_eq = [](std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                unsigned char ca = static_cast<unsigned char>(a[i]);
                unsigned char cb = static_cast<unsigned char>(b[i]);
                if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
                if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
                if (ca != cb) return false;
            }
            return true;
        };
        for (const auto& entry : entries) {
            if (lower_eq(entry.name, name)) {
                return &entry;
            }
        }
        return nullptr;
    }
};

namespace detail {

inline constexpr std::size_t kMaxVguiTextBytes = 512u * 1024u;
inline constexpr u32 kMaxVguiCanvasDim = 2048u;
inline constexpr u32 kMaxVguiAtlasDim = 2048u;
inline constexpr u32 kAtlasPaddingPx = 1u;

[[nodiscard]] inline constexpr VguiColor vgui_rgb(u8 r, u8 g, u8 b, f32 a = 1.0f) noexcept {
    return VguiColor{
        static_cast<f32>(r) / 255.0f,
        static_cast<f32>(g) / 255.0f,
        static_cast<f32>(b) / 255.0f,
        a
    };
}

[[nodiscard]] inline char vgui_ascii_lower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

[[nodiscard]] inline bool vgui_is_upper(char c) noexcept {
    return c >= 'A' && c <= 'Z';
}

[[nodiscard]] inline bool vgui_is_lower(char c) noexcept {
    return c >= 'a' && c <= 'z';
}

[[nodiscard]] inline bool vgui_is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

[[nodiscard]] inline std::string vgui_to_lower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (const char c : sv) {
        out.push_back(vgui_ascii_lower(c));
    }
    return out;
}

[[nodiscard]] inline bool vgui_iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (vgui_ascii_lower(a[i]) != vgui_ascii_lower(b[i])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool vgui_istarts_with(std::string_view sv, std::string_view prefix) noexcept {
    if (sv.size() < prefix.size()) {
        return false;
    }
    return vgui_iequals(sv.substr(0u, prefix.size()), prefix);
}

[[nodiscard]] inline std::string_view vgui_strip_bom(std::string_view text) noexcept {
    if (text.size() >= 3u &&
        static_cast<unsigned char>(text[0]) == 0xEFu &&
        static_cast<unsigned char>(text[1]) == 0xBBu &&
        static_cast<unsigned char>(text[2]) == 0xBFu) {
        return text.substr(3u);
    }
    return text;
}

[[nodiscard]] inline bool vgui_parse_i32(std::string_view sv, i32& out) noexcept {
    if (sv.empty()) {
        return false;
    }
    i32 val = 0;
    const char* begin = sv.data();
    const char* end = sv.data() + sv.size();
    const auto [ptr, ec] = std::from_chars(begin, end, val);
    if (ec != std::errc{} || ptr != end) {
        return false;
    }
    out = val;
    return true;
}

[[nodiscard]] inline bool vgui_parse_u32(std::string_view sv, u32& out) noexcept {
    if (sv.empty()) {
        return false;
    }
    u32 val = 0;
    const char* begin = sv.data();
    const char* end = sv.data() + sv.size();
    const auto [ptr, ec] = std::from_chars(begin, end, val);
    if (ec != std::errc{} || ptr != end) {
        return false;
    }
    out = val;
    return true;
}

[[nodiscard]] inline bool vgui_parse_rgba_tuple(std::string_view sv, VguiColor& out) noexcept {
    i32 comps[4] = {0, 0, 0, 255};
    int count = 0;
    std::size_t pos = 0;
    while (pos < sv.size() && count < 4) {
        while (pos < sv.size() && (vgui_is_space(sv[pos]) || sv[pos] == ',')) {
            ++pos;
        }
        if (pos >= sv.size()) {
            break;
        }
        const std::size_t start = pos;
        while (pos < sv.size() && !vgui_is_space(sv[pos]) && sv[pos] != ',') {
            ++pos;
        }
        i32 v = 0;
        if (!vgui_parse_i32(sv.substr(start, pos - start), v)) {
            return false;
        }
        comps[count++] = std::clamp(v, 0, 255);
    }
    if (count < 3) {
        return false;
    }
    out.r = static_cast<f32>(comps[0]) / 255.0f;
    out.g = static_cast<f32>(comps[1]) / 255.0f;
    out.b = static_cast<f32>(comps[2]) / 255.0f;
    out.a = static_cast<f32>(comps[3]) / 255.0f;
    return true;
}

[[nodiscard]] inline bool vgui_line_next_token(
    std::string_view line,
    std::size_t& pos,
    std::string_view& out_tok
) noexcept {
    while (pos < line.size() && vgui_is_space(line[pos])) {
        ++pos;
    }
    if (pos >= line.size()) {
        return false;
    }
    if (line[pos] == '/' && (pos + 1u) < line.size() && line[pos + 1u] == '/') {
        pos = line.size();
        return false;
    }
    if (line[pos] == '"') {
        ++pos;
        const std::size_t start = pos;
        while (pos < line.size() && line[pos] != '"') {
            ++pos;
        }
        out_tok = line.substr(start, pos - start);
        if (pos < line.size() && line[pos] == '"') {
            ++pos;
        }
        return true;
    }
    const std::size_t start = pos;
    while (pos < line.size() && !vgui_is_space(line[pos])) {
        if (line[pos] == '/' && (pos + 1u) < line.size() && line[pos + 1u] == '/') {
            break;
        }
        ++pos;
    }
    out_tok = line.substr(start, pos - start);
    return !out_tok.empty();
}

struct KvToken {
    enum class Kind : u8 {
        String,
        LBrace,
        RBrace
    };
    Kind kind = Kind::String;
    std::string text;
};

[[nodiscard]] inline std::vector<KvToken> vgui_tokenize_kv(std::string_view raw) {
    const std::string_view text = vgui_strip_bom(
        raw.substr(0u, std::min(raw.size(), kMaxVguiTextBytes))
    );
    std::vector<KvToken> tokens;
    std::size_t pos = 0;

    while (pos < text.size()) {
        while (pos < text.size() && vgui_is_space(text[pos])) {
            ++pos;
        }
        if (pos >= text.size()) {
            break;
        }

        // Line comment: // ...
        if (text[pos] == '/' && (pos + 1u) < text.size() && text[pos + 1u] == '/') {
            pos += 2u;
            while (pos < text.size() && text[pos] != '\n') {
                ++pos;
            }
            continue;
        }
        // Block comment: /* ... */
        if (text[pos] == '/' && (pos + 1u) < text.size() && text[pos + 1u] == '*') {
            pos += 2u;
            while ((pos + 1u) < text.size() && !(text[pos] == '*' && text[pos + 1u] == '/')) {
                ++pos;
            }
            pos = ((pos + 1u) < text.size()) ? (pos + 2u) : text.size();
            continue;
        }

        if (text[pos] == '{') {
            tokens.push_back(KvToken{KvToken::Kind::LBrace, "{"});
            ++pos;
            continue;
        }
        if (text[pos] == '}') {
            tokens.push_back(KvToken{KvToken::Kind::RBrace, "}"});
            ++pos;
            continue;
        }

        // Optional Valve platform conditional tag like [$WIN32], [!$OSX], [$X360], [$PS3]
        if (text[pos] == '[') {
            const std::size_t tag_start = pos + 1u;
            ++pos;
            while (pos < text.size() && text[pos] != ']' && text[pos] != '\n') {
                ++pos;
            }
            const std::string_view cond_expr = text.substr(tag_start, pos - tag_start);
            if (pos < text.size() && text[pos] == ']') {
                ++pos;
            }

            // Evaluate desktop platform condition (supports !, &&, ||)
            auto eval_atom = [](std::string_view atom) noexcept -> bool {
                while (!atom.empty() && vgui_is_space(atom.front())) atom.remove_prefix(1u);
                while (!atom.empty() && vgui_is_space(atom.back())) atom.remove_suffix(1u);
                bool neg = false;
                while (!atom.empty() && atom.front() == '!') {
                    neg = !neg;
                    atom.remove_prefix(1u);
                    while (!atom.empty() && vgui_is_space(atom.front())) atom.remove_prefix(1u);
                }
                bool val = true;
                if (vgui_iequals(atom, "$X360") || vgui_iequals(atom, "$PS3") ||
                    vgui_iequals(atom, "$OSX") || vgui_iequals(atom, "$XBOX") ||
                    vgui_iequals(atom, "$CONSOLE") || vgui_iequals(atom, "$GAMECONSOLE") ||
                    vgui_iequals(atom, "$DECK")) {
                    val = false;
                } else if (vgui_iequals(atom, "$WIN32") || vgui_iequals(atom, "$WINDOWS") ||
                           vgui_iequals(atom, "$PC") || vgui_iequals(atom, "$LINUX") ||
                           vgui_iequals(atom, "$DESKTOP")) {
                    val = true;
                }
                return neg ? !val : val;
            };

            auto eval_cond = [&](std::string_view expr) noexcept -> bool {
                bool or_result = false;
                std::size_t cur = 0;
                while (cur <= expr.size()) {
                    const std::size_t or_pos = expr.find("||", cur);
                    const std::string_view and_group = (or_pos == std::string_view::npos)
                        ? expr.substr(cur)
                        : expr.substr(cur, or_pos - cur);
                    bool and_result = true;
                    std::size_t acur = 0;
                    while (acur <= and_group.size()) {
                        const std::size_t and_pos = and_group.find("&&", acur);
                        const std::string_view atom = (and_pos == std::string_view::npos)
                            ? and_group.substr(acur)
                            : and_group.substr(acur, and_pos - acur);
                        if (!eval_atom(atom)) {
                            and_result = false;
                        }
                        if (and_pos == std::string_view::npos) break;
                        acur = and_pos + 2u;
                    }
                    if (and_result) {
                        or_result = true;
                    }
                    if (or_pos == std::string_view::npos) break;
                    cur = or_pos + 2u;
                }
                return or_result;
            };

            if (!eval_cond(cond_expr)) {
                // Skip whitespace/comments to see whether this tag guards a following { ... } block
                // or the preceding "key" "value" pair.
                std::size_t look = pos;
                while (look < text.size()) {
                    while (look < text.size() && vgui_is_space(text[look])) ++look;
                    if (look + 1u < text.size() && text[look] == '/' && text[look + 1u] == '/') {
                        look += 2u;
                        while (look < text.size() && text[look] != '\n') ++look;
                        continue;
                    }
                    if (look + 1u < text.size() && text[look] == '/' && text[look + 1u] == '*') {
                        look += 2u;
                        while (look + 1u < text.size() && !(text[look] == '*' && text[look + 1u] == '/')) ++look;
                        look = (look + 1u < text.size()) ? (look + 2u) : text.size();
                        continue;
                    }
                    break;
                }
                if (look < text.size() && text[look] == '{') {
                    if (!tokens.empty() && tokens.back().kind == KvToken::Kind::String) {
                        tokens.pop_back();
                    }
                    pos = look + 1u;
                    u32 depth = 1u;
                    while (pos < text.size() && depth > 0u) {
                        if (text[pos] == '/' && (pos + 1u) < text.size() && text[pos + 1u] == '/') {
                            pos += 2u;
                            while (pos < text.size() && text[pos] != '\n') ++pos;
                            continue;
                        }
                        if (text[pos] == '/' && (pos + 1u) < text.size() && text[pos + 1u] == '*') {
                            pos += 2u;
                            while ((pos + 1u) < text.size() && !(text[pos] == '*' && text[pos + 1u] == '/')) ++pos;
                            pos = ((pos + 1u) < text.size()) ? (pos + 2u) : text.size();
                            continue;
                        }
                        if (text[pos] == '"') {
                            ++pos;
                            while (pos < text.size() && text[pos] != '"') {
                                if (text[pos] == '\\' && (pos + 1u) < text.size()) {
                                    pos += 2u;
                                    continue;
                                }
                                ++pos;
                            }
                            if (pos < text.size() && text[pos] == '"') ++pos;
                            continue;
                        }
                        if (text[pos] == '{') {
                            ++depth;
                        } else if (text[pos] == '}') {
                            --depth;
                        }
                        ++pos;
                    }
                } else if (tokens.size() >= 2u &&
                           tokens[tokens.size() - 1u].kind == KvToken::Kind::String &&
                           tokens[tokens.size() - 2u].kind == KvToken::Kind::String) {
                    tokens.pop_back();
                    tokens.pop_back();
                }
            }
            continue;
        }

        if (text[pos] == '"') {
            ++pos;
            std::string val;
            while (pos < text.size() && text[pos] != '"') {
                if (text[pos] == '\\' && (pos + 1u) < text.size()) {
                    const char next = text[pos + 1u];
                    if (next == '"' || next == '\\') {
                        val.push_back(next);
                        pos += 2u;
                        continue;
                    }
                }
                val.push_back(text[pos]);
                ++pos;
            }
            if (pos < text.size() && text[pos] == '"') {
                ++pos;
            }
            tokens.push_back(KvToken{KvToken::Kind::String, std::move(val)});
            continue;
        }

        const std::size_t start = pos;
        while (pos < text.size() &&
               !vgui_is_space(text[pos]) &&
               text[pos] != '{' &&
               text[pos] != '}' &&
               text[pos] != '"') {
            if (text[pos] == '/' && (pos + 1u) < text.size() &&
                (text[pos + 1u] == '/' || text[pos + 1u] == '*')) {
                break;
            }
            ++pos;
        }
        if (pos > start) {
            tokens.push_back(KvToken{KvToken::Kind::String, std::string(text.substr(start, pos - start))});
        }
    }

    return tokens;
}

inline void vgui_skip_kv_block(const std::vector<KvToken>& tokens, std::size_t& idx) noexcept {
    if (idx >= tokens.size() || tokens[idx].kind != KvToken::Kind::LBrace) {
        return;
    }
    ++idx;
    u32 depth = 1u;
    while (idx < tokens.size() && depth > 0u) {
        if (tokens[idx].kind == KvToken::Kind::LBrace) {
            ++depth;
        } else if (tokens[idx].kind == KvToken::Kind::RBrace) {
            --depth;
        }
        ++idx;
    }
}

[[nodiscard]] inline bool vgui_is_truthy(std::string_view sv) noexcept {
    return sv == "1" || vgui_iequals(sv, "true");
}

inline void vgui_apply_scheme_color(
    VguiScheme& scheme,
    std::string_view key_lower,
    const VguiColor& c
) noexcept {
    if (key_lower == "controlbg" || key_lower == "frame.bgcolor" || key_lower == "bgcolor") {
        scheme.window_bg = c;
        if (key_lower == "controlbg") {
            scheme.button_bg = c;
        }
    } else if (key_lower == "controldarkbg" || key_lower == "darkbg") {
        scheme.title_bg = c;
        scheme.panel_bg = c;
    } else if (key_lower == "frametitlebar.bgcolor" || key_lower == "titlebar.bgcolor") {
        scheme.title_bg = c;
    } else if (key_lower == "panel.bgcolor" || key_lower == "listpanel.bgcolor") {
        scheme.panel_bg = c;
    } else if (key_lower == "borderbright" || key_lower == "border.bright") {
        scheme.border_bright = c;
    } else if (key_lower == "borderdark" || key_lower == "border.dark") {
        scheme.border_dark = c;
    } else if (key_lower == "button.bgcolor") {
        scheme.button_bg = c;
    } else if (key_lower == "button.armedbgcolor" || key_lower == "controlhoverbg" || key_lower == "armedbgcolor") {
        scheme.button_hover = c;
    } else if (key_lower == "basetext" || key_lower == "button.textcolor" ||
               key_lower == "label.textcolor" || key_lower == "fgcolor") {
        scheme.text_normal = c;
    } else if (key_lower == "brightcontroltext" || key_lower == "brightbasetext" ||
               key_lower == "button.armedtextcolor" || key_lower == "label.textbrightcolor") {
        scheme.text_bright = c;
    } else if (key_lower == "disabledtext1" || key_lower == "disabledtext2" ||
               key_lower == "label.textdullcolor" || key_lower == "dimtext") {
        scheme.text_dim = c;
    } else if (key_lower == "yellow" || key_lower == "yellowish" || key_lower == "accent" ||
               key_lower == "frametitlebar.textcolor" || key_lower == "button.depressedtextcolor") {
        scheme.accent = c;
    } else if (key_lower == "orange" || key_lower == "brightorange" || key_lower == "hudprimary") {
        scheme.hud_primary = c;
    } else if (key_lower == "red" || key_lower == "hudcritical" || key_lower == "critical") {
        scheme.hud_critical = c;
    } else if (key_lower == "green" || key_lower == "hudmoney" || key_lower == "money") {
        scheme.hud_money = c;
    }
}

} // namespace detail

[[nodiscard]] inline VguiScheme default_vgui_scheme(bool is_cstrike) noexcept {
    VguiScheme s{};
    s.is_cstrike = is_cstrike;
    if (is_cstrike) {
        s.window_bg     = detail::vgui_rgb(0x4Cu, 0x58u, 0x44u, 0.94f); // #4C5844
        s.title_bg      = detail::vgui_rgb(0x3Eu, 0x46u, 0x37u, 1.00f); // #3E4637
        s.panel_bg      = detail::vgui_rgb(0x3Eu, 0x46u, 0x37u, 1.00f); // #3E4637
        s.border_bright = detail::vgui_rgb(0x88u, 0x91u, 0x80u, 1.00f); // #889180
        s.border_dark   = detail::vgui_rgb(0x28u, 0x2Eu, 0x22u, 1.00f); // #282E22
        s.button_bg     = detail::vgui_rgb(0x4Cu, 0x58u, 0x44u, 1.00f); // #4C5844
        s.button_hover  = detail::vgui_rgb(0x5Au, 0x6Au, 0x50u, 1.00f); // #5A6A50
        s.text_normal   = detail::vgui_rgb(0xD8u, 0xDEu, 0xD3u, 1.00f); // #D8DED3
        s.text_bright   = detail::vgui_rgb(0xFFu, 0xFFu, 0xFFu, 1.00f); // #FFFFFF
        s.text_dim      = detail::vgui_rgb(0xA0u, 0xAAu, 0x95u, 1.00f); // #A0AA95
        s.accent        = detail::vgui_rgb(0xC4u, 0xB5u, 0x50u, 1.00f); // #C4B550
        s.hud_primary   = detail::vgui_rgb(0xFFu, 0xAEu, 0x00u, 1.00f); // #FFAE00
    } else {
        s.window_bg     = detail::vgui_rgb(0x1Eu, 0x1Fu, 0x1Cu, 0.92f); // #1E1F1C
        s.title_bg      = detail::vgui_rgb(0x2Bu, 0x2Au, 0x24u, 1.00f); // #2B2A24
        s.panel_bg      = detail::vgui_rgb(0x15u, 0x16u, 0x13u, 1.00f); // #151613
        s.border_bright = detail::vgui_rgb(0x6Bu, 0x68u, 0x58u, 1.00f); // #6B6858
        s.border_dark   = detail::vgui_rgb(0x0Cu, 0x0Cu, 0x0Au, 1.00f); // #0C0C0A
        s.button_bg     = detail::vgui_rgb(0x2Bu, 0x2Au, 0x24u, 1.00f); // #2B2A24
        s.button_hover  = detail::vgui_rgb(0x4Au, 0x3Cu, 0x1Cu, 1.00f); // #4A3C1C
        s.text_normal   = detail::vgui_rgb(0xE6u, 0xE0u, 0xD0u, 1.00f); // #E6E0D0
        s.text_bright   = detail::vgui_rgb(0xFFu, 0xE0u, 0x82u, 1.00f); // #FFE082
        s.text_dim      = detail::vgui_rgb(0x9Eu, 0x98u, 0x86u, 1.00f); // #9E9886
        s.accent        = detail::vgui_rgb(0xFFu, 0x9Eu, 0x18u, 1.00f); // #FF9E18
        s.hud_primary   = detail::vgui_rgb(0xFFu, 0xA0u, 0x00u, 1.00f); // #FFA000
    }
    s.hud_critical = detail::vgui_rgb(0xFFu, 0x30u, 0x20u, 1.00f); // #FF3020
    s.hud_money    = detail::vgui_rgb(0x5Au, 0xE6u, 0x5Au, 1.00f); // #5AE65A
    return s;
}

[[nodiscard]] inline VguiScheme parse_client_scheme_res(
    std::string_view text,
    bool is_cstrike
) {
    VguiScheme scheme = default_vgui_scheme(is_cstrike);
    const std::vector<detail::KvToken> tokens = detail::vgui_tokenize_kv(text);
    if (tokens.empty()) {
        return scheme;
    }

    std::unordered_map<std::string, VguiColor> named_colors;
    std::vector<std::pair<std::string, std::string>> base_settings;

    auto parse_kv_map = [&](std::size_t& idx, bool is_colors_section) {
        if (idx >= tokens.size() || tokens[idx].kind != detail::KvToken::Kind::LBrace) {
            return;
        }
        ++idx;
        while (idx < tokens.size()) {
            if (tokens[idx].kind == detail::KvToken::Kind::RBrace) {
                ++idx;
                break;
            }
            if (tokens[idx].kind != detail::KvToken::Kind::String) {
                ++idx;
                continue;
            }
            const std::string key_lower = detail::vgui_to_lower(tokens[idx].text);
            ++idx;
            if (idx >= tokens.size()) {
                break;
            }
            if (tokens[idx].kind == detail::KvToken::Kind::LBrace) {
                detail::vgui_skip_kv_block(tokens, idx);
            } else if (tokens[idx].kind == detail::KvToken::Kind::String) {
                const std::string& val = tokens[idx].text;
                if (is_colors_section) {
                    VguiColor col{};
                    if (detail::vgui_parse_rgba_tuple(val, col)) {
                        named_colors[key_lower] = col;
                        detail::vgui_apply_scheme_color(scheme, key_lower, col);
                    }
                } else {
                    base_settings.emplace_back(key_lower, val);
                }
                ++idx;
            }
        }
    };

    // Walk top-level or Scheme { ... } blocks to locate Colors and BaseSettings sections.
    std::size_t idx = 0;
    while (idx < tokens.size()) {
        if (tokens[idx].kind == detail::KvToken::Kind::String &&
            (idx + 1u) < tokens.size() &&
            tokens[idx + 1u].kind == detail::KvToken::Kind::LBrace) {
            const std::string section_lower = detail::vgui_to_lower(tokens[idx].text);
            if (section_lower == "colors") {
                ++idx;
                parse_kv_map(idx, true);
                continue;
            }
            if (section_lower == "basesettings") {
                ++idx;
                parse_kv_map(idx, false);
                continue;
            }
            if (section_lower == "scheme") {
                // Descend into root Scheme { ... } block
                idx += 2u;
                continue;
            }
            // Skip unrelated sections (Fonts, Borders, CustomFontFiles, etc.)
            ++idx;
            detail::vgui_skip_kv_block(tokens, idx);
            continue;
        }
        ++idx;
    }

    // Apply BaseSettings (resolving direct RGBA tuples or symbolic Colors references)
    for (const auto& [key_lower, raw_val] : base_settings) {
        VguiColor col{};
        if (detail::vgui_parse_rgba_tuple(raw_val, col)) {
            detail::vgui_apply_scheme_color(scheme, key_lower, col);
        } else {
            const auto it = named_colors.find(detail::vgui_to_lower(raw_val));
            if (it != named_colors.end()) {
                detail::vgui_apply_scheme_color(scheme, key_lower, it->second);
            }
        }
    }

    return scheme;
}

[[nodiscard]] inline std::string localize_vgui_token(std::string_view token) {
    if (token.empty() || token[0] != '#') {
        return std::string(token);
    }

    if (detail::vgui_iequals(token, "#GameUI_GameMenu_ResumeGame"))   return "Resume Game";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_Disconnect"))   return "Disconnect";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_PlayerList"))   return "Player List";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_NewGame"))      return "New Game";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_HazardCourse")) return "Hazard Course";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_LoadGame"))     return "Load Game";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_SaveGame"))     return "Save Game";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_FindServers"))  return "Find Servers";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_CreateServer")) return "Create Server";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_Options"))      return "Options";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_ChangeGame"))   return "Change Game";
    if (detail::vgui_iequals(token, "#GameUI_GameMenu_Quit"))         return "Quit";

    std::string_view stripped = token.substr(1u);
    if (detail::vgui_istarts_with(stripped, "GameUI_GameMenu_")) {
        stripped.remove_prefix(16u);
    } else if (detail::vgui_istarts_with(stripped, "GameUI_")) {
        stripped.remove_prefix(7u);
    } else if (detail::vgui_istarts_with(stripped, "Cstrike_")) {
        stripped.remove_prefix(8u);
    } else if (detail::vgui_istarts_with(stripped, "Valve_")) {
        stripped.remove_prefix(6u);
    }

    std::string out;
    out.reserve(stripped.size() + 8u);
    for (std::size_t i = 0; i < stripped.size(); ++i) {
        const char c = stripped[i];
        if (c == '_') {
            if (!out.empty() && out.back() != ' ') {
                out.push_back(' ');
            }
            continue;
        }
        if (i > 0u && detail::vgui_is_upper(c) && !out.empty() && out.back() != ' ') {
            const char prev = stripped[i - 1u];
            const bool prev_lower = detail::vgui_is_lower(prev);
            const bool next_lower = ((i + 1u) < stripped.size()) && detail::vgui_is_lower(stripped[i + 1u]);
            if (prev_lower || (detail::vgui_is_upper(prev) && next_lower)) {
                out.push_back(' ');
            }
        }
        out.push_back(c);
    }

    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

[[nodiscard]] inline std::vector<GameMenuEntry> parse_game_menu_res(std::string_view text) {
    std::vector<GameMenuEntry> entries;
    const std::vector<detail::KvToken> tokens = detail::vgui_tokenize_kv(text);
    if (tokens.empty()) {
        return entries;
    }

    std::size_t idx = 0;
    // Locate "GameMenu" { ... } root block if present; otherwise parse top-level blocks directly.
    while (idx < tokens.size()) {
        if (tokens[idx].kind == detail::KvToken::Kind::String &&
            detail::vgui_iequals(tokens[idx].text, "GameMenu") &&
            (idx + 1u) < tokens.size() &&
            tokens[idx + 1u].kind == detail::KvToken::Kind::LBrace) {
            idx += 2u;
            break;
        }
        ++idx;
    }
    if (idx >= tokens.size()) {
        idx = 0;
    }

    while (idx < tokens.size()) {
        if (tokens[idx].kind == detail::KvToken::Kind::RBrace) {
            break;
        }
        if (tokens[idx].kind == detail::KvToken::Kind::String &&
            (idx + 1u) < tokens.size() &&
            tokens[idx + 1u].kind == detail::KvToken::Kind::LBrace) {
            idx += 2u; // enter entry block
            GameMenuEntry entry{};
            while (idx < tokens.size()) {
                if (tokens[idx].kind == detail::KvToken::Kind::RBrace) {
                    ++idx;
                    break;
                }
                if (tokens[idx].kind != detail::KvToken::Kind::String) {
                    ++idx;
                    continue;
                }
                const std::string key_lower = detail::vgui_to_lower(tokens[idx].text);
                ++idx;
                if (idx >= tokens.size()) {
                    break;
                }
                if (tokens[idx].kind == detail::KvToken::Kind::LBrace) {
                    detail::vgui_skip_kv_block(tokens, idx);
                } else if (tokens[idx].kind == detail::KvToken::Kind::String) {
                    const std::string& val = tokens[idx].text;
                    if (key_lower == "label") {
                        entry.label = localize_vgui_token(val);
                    } else if (key_lower == "command") {
                        entry.command = val;
                    } else if (key_lower == "onlyingame") {
                        entry.only_in_game = detail::vgui_is_truthy(val);
                    } else if (key_lower == "notingame") {
                        entry.not_in_game = detail::vgui_is_truthy(val);
                    } else if (key_lower == "notsingle" || key_lower == "onlymulti") {
                        entry.only_multi = detail::vgui_is_truthy(val);
                    } else if (key_lower == "notmulti") {
                        entry.not_multi = detail::vgui_is_truthy(val);
                    }
                    ++idx;
                }
            }
            if (!entry.label.empty() || !entry.command.empty()) {
                entries.push_back(std::move(entry));
            }
            continue;
        }
        ++idx;
    }

    return entries;
}

[[nodiscard]] inline std::vector<GameMenuEntry> default_game_menu_entries(bool is_cstrike) {
    std::vector<GameMenuEntry> entries;
    entries.push_back(GameMenuEntry{"Resume Game", "ResumeGame", true, false, false, false});
    entries.push_back(GameMenuEntry{"Disconnect", "Disconnect", true, false, false, false});
    entries.push_back(GameMenuEntry{"Player List", "OpenPlayerListDialog", true, false, true, false});

    if (is_cstrike) {
        entries.push_back(GameMenuEntry{"New Game", "OpenCreateMultiplayerGameDialog", false, false, false, false});
        entries.push_back(GameMenuEntry{"Find Servers", "OpenServerBrowser", false, false, false, false});
        entries.push_back(GameMenuEntry{"Options", "OpenOptionsDialog", false, false, false, false});
        entries.push_back(GameMenuEntry{"Quit", "Quit", false, false, false, false});
    } else {
        entries.push_back(GameMenuEntry{"New Game", "OpenNewGameDialog", false, false, false, false});
        entries.push_back(GameMenuEntry{"Hazard Course", "engine map t0a0", false, false, false, false});
        entries.push_back(GameMenuEntry{"Load Game", "OpenLoadGameDialog", false, false, false, false});
        entries.push_back(GameMenuEntry{"Save Game", "OpenSaveGameDialog", true, false, false, true});
        entries.push_back(GameMenuEntry{"Find Servers", "OpenServerBrowser", false, false, false, false});
        entries.push_back(GameMenuEntry{"Create Server", "OpenCreateMultiplayerGameDialog", false, false, false, false});
        entries.push_back(GameMenuEntry{"Options", "OpenOptionsDialog", false, false, false, false});
        entries.push_back(GameMenuEntry{"Change Game", "OpenChangeGameDialog", false, false, false, false});
        entries.push_back(GameMenuEntry{"Quit", "Quit", false, false, false, false});
    }
    return entries;
}

[[nodiscard]] inline std::vector<BackgroundTileRef> parse_background_layout(std::string_view text) {
    std::vector<BackgroundTileRef> tiles;
    const std::string_view bounded = detail::vgui_strip_bom(
        text.substr(0u, std::min(text.size(), detail::kMaxVguiTextBytes))
    );

    u32 declared_w = 0;
    u32 declared_h = 0;

    std::size_t line_start = 0;
    while (line_start < bounded.size()) {
        const std::size_t nl = bounded.find('\n', line_start);
        const std::size_t line_end = (nl == std::string_view::npos) ? bounded.size() : nl;
        const std::string_view line = bounded.substr(line_start, line_end - line_start);
        line_start = (nl == std::string_view::npos) ? bounded.size() : (nl + 1u);

        std::size_t pos = 0;
        std::string_view t0;
        std::string_view t1;
        std::string_view t2;
        std::string_view t3;
        if (!detail::vgui_line_next_token(line, pos, t0)) {
            continue;
        }
        if (detail::vgui_iequals(t0, "resolution")) {
            if (detail::vgui_line_next_token(line, pos, t1) &&
                detail::vgui_line_next_token(line, pos, t2)) {
                u32 rw = 0;
                u32 rh = 0;
                if (detail::vgui_parse_u32(t1, rw) && detail::vgui_parse_u32(t2, rh) &&
                    rw > 0u && rh > 0u &&
                    rw <= detail::kMaxVguiCanvasDim && rh <= detail::kMaxVguiCanvasDim) {
                    declared_w = rw;
                    declared_h = rh;
                    for (auto& existing : tiles) {
                        existing.target_width = declared_w;
                        existing.target_height = declared_h;
                    }
                }
            }
            continue;
        }
        if (!detail::vgui_line_next_token(line, pos, t1) ||
            !detail::vgui_line_next_token(line, pos, t2) ||
            !detail::vgui_line_next_token(line, pos, t3)) {
            continue;
        }

        u32 x = 0;
        u32 y = 0;
        if (!detail::vgui_parse_u32(t2, x) || !detail::vgui_parse_u32(t3, y)) {
            continue;
        }

        std::string norm_path(t0);
        for (char& ch : norm_path) {
            if (ch == '\\') {
                ch = '/';
            }
        }

        BackgroundTileRef ref{};
        ref.path = std::move(norm_path);
        ref.scaled = detail::vgui_iequals(t1, "scaled");
        ref.x = x;
        ref.y = y;
        ref.target_width = declared_w;
        ref.target_height = declared_h;
        tiles.push_back(std::move(ref));
    }

    return tiles;
}

template <typename TileLoader>
[[nodiscard]] inline Result<StitchedImage> stitch_background_tiles(
    std::span<const BackgroundTileRef> tiles,
    TileLoader&& load_bytes
) {
    struct DecodedTile {
        u32 x = 0;
        u32 y = 0;
        TgaImage img;
    };

    std::vector<DecodedTile> decoded;
    decoded.reserve(tiles.size());

    u32 canvas_w = 0;
    u32 canvas_h = 0;
    u32 declared_w = 0;
    u32 declared_h = 0;

    for (const auto& ref : tiles) {
        if (declared_w == 0u && declared_h == 0u && ref.target_width > 0u && ref.target_height > 0u) {
            declared_w = std::min(ref.target_width, detail::kMaxVguiCanvasDim);
            declared_h = std::min(ref.target_height, detail::kMaxVguiCanvasDim);
        }
        const std::vector<u8> bytes = load_bytes(ref.path);
        if (bytes.empty()) {
            continue;
        }
        auto tga_res = decode_tga(std::span<const u8>(bytes.data(), bytes.size()));
        if (!tga_res) {
            continue;
        }
        TgaImage img = std::move(tga_res).value();
        if (img.width == 0u || img.height == 0u) {
            continue;
        }

        const u64 right = static_cast<u64>(ref.x) + static_cast<u64>(img.width);
        const u64 bottom = static_cast<u64>(ref.y) + static_cast<u64>(img.height);
        const u32 clamped_right = static_cast<u32>(std::min<u64>(right, detail::kMaxVguiCanvasDim));
        const u32 clamped_bottom = static_cast<u32>(std::min<u64>(bottom, detail::kMaxVguiCanvasDim));
        canvas_w = std::max(canvas_w, clamped_right);
        canvas_h = std::max(canvas_h, clamped_bottom);

        decoded.push_back(DecodedTile{ref.x, ref.y, std::move(img)});
    }

    if (declared_w > 0u && declared_h > 0u) {
        canvas_w = std::min(canvas_w, declared_w);
        canvas_h = std::min(canvas_h, declared_h);
    }

    if (decoded.empty() || canvas_w == 0u || canvas_h == 0u) {
        return Error{"No background TGA tiles could be decoded"};
    }

    StitchedImage out{};
    out.width = canvas_w;
    out.height = canvas_h;
    const std::size_t pixel_count = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h);
    out.rgba8.assign(pixel_count * 4u, 0u);
    for (std::size_t i = 0; i < pixel_count; ++i) {
        out.rgba8[i * 4u + 3u] = 255u;
    }

    for (const auto& tile : decoded) {
        if (tile.x >= canvas_w || tile.y >= canvas_h) {
            continue;
        }
        const u32 copy_w = std::min(tile.img.width, canvas_w - tile.x);
        const u32 copy_h = std::min(tile.img.height, canvas_h - tile.y);
        for (u32 row = 0; row < copy_h; ++row) {
            const std::size_t src_off = static_cast<std::size_t>(row) * static_cast<std::size_t>(tile.img.width) * 4u;
            const std::size_t dst_off =
                (static_cast<std::size_t>(tile.y + row) * static_cast<std::size_t>(canvas_w) +
                 static_cast<std::size_t>(tile.x)) * 4u;
            const std::size_t row_bytes = static_cast<std::size_t>(copy_w) * 4u;
            std::copy_n(tile.img.rgba8.data() + src_off, row_bytes, out.rgba8.data() + dst_off);
        }
    }

    return out;
}

[[nodiscard]] inline std::vector<HudSpriteRect> parse_hud_sprite_defs(std::string_view hud_txt) {
    std::vector<HudSpriteRect> defs;
    const std::string_view bounded = detail::vgui_strip_bom(
        hud_txt.substr(0u, std::min(hud_txt.size(), detail::kMaxVguiTextBytes))
    );

    std::size_t line_start = 0;
    while (line_start < bounded.size()) {
        const std::size_t nl = bounded.find('\n', line_start);
        const std::size_t line_end = (nl == std::string_view::npos) ? bounded.size() : nl;
        const std::string_view line = bounded.substr(line_start, line_end - line_start);
        line_start = (nl == std::string_view::npos) ? bounded.size() : (nl + 1u);

        std::size_t pos = 0;
        std::string_view t0;
        std::string_view t1;
        std::string_view t2;
        std::string_view t3;
        std::string_view t4;
        std::string_view t5;
        std::string_view t6;
        if (!detail::vgui_line_next_token(line, pos, t0) ||
            !detail::vgui_line_next_token(line, pos, t1) ||
            !detail::vgui_line_next_token(line, pos, t2) ||
            !detail::vgui_line_next_token(line, pos, t3) ||
            !detail::vgui_line_next_token(line, pos, t4) ||
            !detail::vgui_line_next_token(line, pos, t5) ||
            !detail::vgui_line_next_token(line, pos, t6)) {
            continue;
        }

        i32 res = 0;
        i32 x = 0;
        i32 y = 0;
        i32 w = 0;
        i32 h = 0;
        if (!detail::vgui_parse_i32(t1, res) ||
            !detail::vgui_parse_i32(t3, x) ||
            !detail::vgui_parse_i32(t4, y) ||
            !detail::vgui_parse_i32(t5, w) ||
            !detail::vgui_parse_i32(t6, h)) {
            continue;
        }
        if (x < 0 || y < 0 || w <= 0 || h <= 0) {
            continue;
        }

        HudSpriteRect rect{};
        rect.name = std::string(t0);
        rect.resolution = res;
        rect.sprite_file = std::string(t2);
        rect.x = x;
        rect.y = y;
        rect.width = w;
        rect.height = h;
        defs.push_back(std::move(rect));
    }

    return defs;
}

template <typename SpriteLoader>
[[nodiscard]] inline Result<HudSpriteAtlas> build_hud_sprite_atlas(
    std::span<const HudSpriteRect> defs,
    SpriteLoader&& load_spr_bytes
) {
    if (defs.empty()) {
        return Error{"No HUD sprite definitions provided"};
    }

    // Group candidate resolutions per sprite name (prefer 640, fallback to 320 / others if 640 sheet missing).
    auto res_priority = [](i32 res) noexcept -> i32 {
        if (res == 640) return 3;
        if (res > 640)  return 2;
        if (res == 320) return 1;
        return 0;
    };

    struct SpriteGroup {
        std::vector<HudSpriteRect> candidates;
    };
    std::vector<SpriteGroup> groups;
    std::unordered_map<std::string, std::size_t> name_to_group;
    groups.reserve(defs.size());

    for (const auto& def : defs) {
        if (def.name.empty() || def.sprite_file.empty() || def.width <= 0 || def.height <= 0) {
            continue;
        }
        const std::string key_lower = detail::vgui_to_lower(def.name);
        const auto it = name_to_group.find(key_lower);
        if (it == name_to_group.end()) {
            name_to_group.emplace(key_lower, groups.size());
            groups.push_back(SpriteGroup{{def}});
        } else {
            groups[it->second].candidates.push_back(def);
        }
    }

    if (groups.empty()) {
        return Error{"No valid HUD sprite definitions to pack"};
    }

    for (auto& g : groups) {
        std::stable_sort(g.candidates.begin(), g.candidates.end(), [&](const HudSpriteRect& a, const HudSpriteRect& b) {
            return res_priority(a.resolution) > res_priority(b.resolution);
        });
    }

    struct LoadedSheet {
        std::string key_lower;
        SprFrame frame;
        SprTexFormat tex_format = SprTexFormat::Additive;
        bool additive = true;
        u32 atlas_x = 0;
        u32 atlas_y = 0;
        bool placed = false;
    };

    std::vector<LoadedSheet> sheets;
    std::unordered_map<std::string, std::size_t> sheet_lookup;

    auto ensure_sheet_loaded = [&](const std::string& sprite_file) -> std::size_t {
        const std::string key_lower = detail::vgui_to_lower(sprite_file);
        if (const auto it = sheet_lookup.find(key_lower); it != sheet_lookup.end()) {
            return it->second;
        }

        const std::string spr_path = "sprites/" + sprite_file + ".spr";
        const std::vector<u8> bytes = load_spr_bytes(spr_path);
        if (bytes.empty()) {
            sheet_lookup.emplace(key_lower, static_cast<std::size_t>(-1));
            return static_cast<std::size_t>(-1);
        }
        auto spr_res = parse_spr2(std::span<const u8>(bytes.data(), bytes.size()));
        if (!spr_res || spr_res.value().frames.empty()) {
            sheet_lookup.emplace(key_lower, static_cast<std::size_t>(-1));
            return static_cast<std::size_t>(-1);
        }

        SprModel model = std::move(spr_res).value();
        SprFrame frame = std::move(model.frames[0]);
        if (frame.width == 0u || frame.height == 0u ||
            frame.width + detail::kAtlasPaddingPx * 2u > detail::kMaxVguiAtlasDim ||
            frame.height + detail::kAtlasPaddingPx * 2u > detail::kMaxVguiAtlasDim) {
            sheet_lookup.emplace(key_lower, static_cast<std::size_t>(-1));
            return static_cast<std::size_t>(-1);
        }

        const bool is_additive =
            (model.tex_format == SprTexFormat::Additive || model.tex_format == SprTexFormat::IndexAlpha);

        const std::size_t idx = sheets.size();
        sheet_lookup.emplace(key_lower, idx);
        sheets.push_back(LoadedSheet{
            key_lower,
            std::move(frame),
            model.tex_format,
            is_additive,
            0u,
            0u,
            false
        });
        return idx;
    };

    // Pick highest-priority candidate per sprite whose SPR sheet actually decodes (640 -> 320 fallback)
    std::vector<HudSpriteRect> selected;
    selected.reserve(groups.size());
    for (const auto& g : groups) {
        for (const auto& cand : g.candidates) {
            if (ensure_sheet_loaded(cand.sprite_file) != static_cast<std::size_t>(-1)) {
                selected.push_back(cand);
                break;
            }
        }
    }

    if (sheets.empty()) {
        return Error{"No HUD SPR sheets could be decoded"};
    }

    // Sort sheet indices by height descending for efficient shelf packing.
    std::vector<std::size_t> order(sheets.size());
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (sheets[a].frame.height != sheets[b].frame.height) {
            return sheets[a].frame.height > sheets[b].frame.height;
        }
        return sheets[a].frame.width > sheets[b].frame.width;
    });

    // Choose smallest power-of-two atlas width (up to 2048) that fits all sheets within 2048 height.
    u32 atlas_w = detail::kMaxVguiAtlasDim;
    u32 atlas_h = 0u;

    auto try_pack = [&](u32 candidate_w, u32& out_h) -> bool {
        u32 cur_x = detail::kAtlasPaddingPx;
        u32 cur_y = detail::kAtlasPaddingPx;
        u32 shelf_h = 0u;
        bool all_fit = true;

        for (const std::size_t si : order) {
            auto& sh = sheets[si];
            sh.placed = false;
            const u32 w = sh.frame.width;
            const u32 h = sh.frame.height;

            if (cur_x + w + detail::kAtlasPaddingPx > candidate_w) {
                cur_x = detail::kAtlasPaddingPx;
                cur_y += shelf_h + detail::kAtlasPaddingPx;
                shelf_h = 0u;
            }
            if (cur_x + w + detail::kAtlasPaddingPx > candidate_w ||
                cur_y + h + detail::kAtlasPaddingPx > detail::kMaxVguiAtlasDim) {
                all_fit = false;
                continue;
            }
            sh.atlas_x = cur_x;
            sh.atlas_y = cur_y;
            sh.placed = true;
            cur_x += w + detail::kAtlasPaddingPx;
            shelf_h = std::max(shelf_h, h);
        }

        out_h = std::min(detail::kMaxVguiAtlasDim, cur_y + shelf_h + detail::kAtlasPaddingPx);
        return all_fit;
    };

    constexpr u32 kCandidateWidths[] = {256u, 512u, 1024u, 2048u};
    bool packed_all = false;
    for (const u32 cand_w : kCandidateWidths) {
        u32 h = 0u;
        if (try_pack(cand_w, h)) {
            atlas_w = cand_w;
            atlas_h = h;
            packed_all = true;
            break;
        }
    }
    if (!packed_all) {
        atlas_w = detail::kMaxVguiAtlasDim;
        (void)try_pack(atlas_w, atlas_h);
    }

    if (atlas_w == 0u || atlas_h == 0u) {
        return Error{"Failed to pack HUD sprites into atlas"};
    }

    // Round atlas height up to next power-of-two (clamped to 2048) for GPU friendliness.
    u32 pot_h = 64u;
    while (pot_h < atlas_h && pot_h < detail::kMaxVguiAtlasDim) {
        pot_h <<= 1u;
    }
    atlas_h = std::min(pot_h, detail::kMaxVguiAtlasDim);

    HudSpriteAtlas atlas{};
    atlas.width = atlas_w;
    atlas.height = atlas_h;
    atlas.rgba8.assign(static_cast<std::size_t>(atlas_w) * static_cast<std::size_t>(atlas_h) * 4u, 0u);

    for (const auto& sh : sheets) {
        if (!sh.placed) {
            continue;
        }
        const u32 fw = sh.frame.width;
        const u32 fh = sh.frame.height;
        for (u32 row = 0; row < fh; ++row) {
            for (u32 col = 0; col < fw; ++col) {
                const std::size_t src_i = (static_cast<std::size_t>(row) * static_cast<std::size_t>(fw) +
                                           static_cast<std::size_t>(col)) * 4u;
                const std::size_t dst_i =
                    (static_cast<std::size_t>(sh.atlas_y + row) * static_cast<std::size_t>(atlas_w) +
                     static_cast<std::size_t>(sh.atlas_x + col)) * 4u;

                u8 r = sh.frame.rgba8[src_i + 0u];
                u8 g = sh.frame.rgba8[src_i + 1u];
                u8 b = sh.frame.rgba8[src_i + 2u];
                u8 a = sh.frame.rgba8[src_i + 3u];

                if (sh.tex_format == SprTexFormat::IndexAlpha) {
                    if (a == 0u) {
                        r = 0u;
                        g = 0u;
                        b = 0u;
                    } else {
                        const u8 peak = std::max({r, g, b});
                        if (peak > 0u) {
                            r = static_cast<u8>((static_cast<u32>(r) * 255u) / static_cast<u32>(peak));
                            g = static_cast<u8>((static_cast<u32>(g) * 255u) / static_cast<u32>(peak));
                            b = static_cast<u8>((static_cast<u32>(b) * 255u) / static_cast<u32>(peak));
                        } else {
                            r = 255u;
                            g = 255u;
                            b = 255u;
                        }
                    }
                } else if (sh.additive) {
                    const u8 peak = std::max({r, g, b});
                    a = peak;
                    if (peak == 0u) {
                        r = 0u;
                        g = 0u;
                        b = 0u;
                    } else {
                        r = static_cast<u8>((static_cast<u32>(r) * 255u) / static_cast<u32>(peak));
                        g = static_cast<u8>((static_cast<u32>(g) * 255u) / static_cast<u32>(peak));
                        b = static_cast<u8>((static_cast<u32>(b) * 255u) / static_cast<u32>(peak));
                    }
                }

                atlas.rgba8[dst_i + 0u] = r;
                atlas.rgba8[dst_i + 1u] = g;
                atlas.rgba8[dst_i + 2u] = b;
                atlas.rgba8[dst_i + 3u] = a;
            }
        }
    }

    const f32 inv_w = 1.0f / static_cast<f32>(atlas_w);
    const f32 inv_h = 1.0f / static_cast<f32>(atlas_h);

    atlas.entries.reserve(selected.size());
    for (const auto& def : selected) {
        const auto it = sheet_lookup.find(detail::vgui_to_lower(def.sprite_file));
        if (it == sheet_lookup.end() || it->second == static_cast<std::size_t>(-1)) {
            continue;
        }
        const auto& sh = sheets[it->second];
        if (!sh.placed) {
            continue;
        }

        const u32 rx = std::min(static_cast<u32>(def.x), sh.frame.width);
        const u32 ry = std::min(static_cast<u32>(def.y), sh.frame.height);
        const u32 rw = std::min(static_cast<u32>(def.width), sh.frame.width - rx);
        const u32 rh = std::min(static_cast<u32>(def.height), sh.frame.height - ry);
        if (rw == 0u || rh == 0u) {
            continue;
        }

        HudSpriteAtlasEntry entry{};
        entry.name = def.name;
        entry.u0 = static_cast<f32>(sh.atlas_x + rx) * inv_w;
        entry.v0 = static_cast<f32>(sh.atlas_y + ry) * inv_h;
        entry.u1 = static_cast<f32>(sh.atlas_x + rx + rw) * inv_w;
        entry.v1 = static_cast<f32>(sh.atlas_y + ry + rh) * inv_h;
        entry.width = static_cast<i32>(rw);
        entry.height = static_cast<i32>(rh);
        entry.additive = sh.additive;
        atlas.entries.push_back(std::move(entry));
    }

    if (atlas.entries.empty()) {
        return Error{"No HUD sprite entries matched decoded sheets"};
    }

    return atlas;
}

} // namespace gsr::formats
