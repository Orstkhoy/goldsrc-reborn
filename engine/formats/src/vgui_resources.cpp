#include "gsr/formats/vgui_resources.hpp"

#include <algorithm>
#include <charconv>
#include <unordered_map>

namespace gsr::formats {

namespace detail {


[[nodiscard]] inline constexpr VguiColor vgui_rgb(u8 r, u8 g, u8 b, f32 a = 1.0f) noexcept {
    return VguiColor{
        static_cast<f32>(r) / 255.0f,
        static_cast<f32>(g) / 255.0f,
        static_cast<f32>(b) / 255.0f,
        a
    };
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


VguiScheme default_vgui_scheme(bool is_cstrike) noexcept {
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

VguiScheme parse_client_scheme_res(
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

std::string localize_vgui_token(std::string_view token) {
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

std::vector<GameMenuEntry> parse_game_menu_res(std::string_view text) {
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

std::vector<GameMenuEntry> default_game_menu_entries(bool is_cstrike) {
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

bool is_game_menu_entry_shown(const GameMenuEntry& entry, bool in_game, bool in_multiplayer) noexcept {
    if (!in_game) return !entry.only_in_game;
    if (entry.not_in_game) return false;
    return in_multiplayer ? !entry.not_multi : !entry.only_multi;
}

std::vector<BackgroundTileRef> parse_background_layout(std::string_view text) {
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


std::vector<HudSpriteRect> parse_hud_sprite_defs(std::string_view hud_txt) {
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

} // namespace gsr::formats
