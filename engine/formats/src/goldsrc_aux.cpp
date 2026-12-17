#include "gsr/formats/goldsrc_aux.hpp"

#include "gsr/formats/wad3.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <sstream>
#include <vector>

namespace gsr::formats {

namespace {

bool is_valid_material_char(char c) noexcept {
    switch (c) {
        case kCharTexConcrete:
        case kCharTexMetal:
        case kCharTexDirt:
        case kCharTexVent:
        case kCharTexGrate:
        case kCharTexTile:
        case kCharTexSlosh:
        case kCharTexWood:
        case kCharTexComputer:
        case kCharTexGlass:
        case kCharTexFlesh:
        case kCharTexSnow:
            return true;
        default:
            return false;
    }
}

std::string_view trim_ws(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    return sv;
}

std::string_view strip_line_comment(std::string_view sv) noexcept {
    bool in_quotes = false;
    for (std::size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] == '"') {
            in_quotes = !in_quotes;
        } else if (!in_quotes && sv[i] == '/' && i + 1u < sv.size() && sv[i + 1u] == '/') {
            return sv.substr(0, i);
        }
    }
    return sv;
}

bool parse_aux_f32(std::string_view sv, f32& out) noexcept {
    sv = trim_ws(sv);
    if (sv.empty()) return false;
    bool neg = false;
    if (sv.front() == '-') { neg = true; sv.remove_prefix(1); }
    else if (sv.front() == '+') { sv.remove_prefix(1); }
    if (sv.empty()) return false;

    double val = 0.0;
    bool any = false;
    std::size_t i = 0;
    while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
        val = val * 10.0 + static_cast<double>(sv[i] - '0');
        any = true;
        ++i;
    }
    if (i < sv.size() && sv[i] == '.') {
        ++i;
        double scale = 0.1;
        while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
            val += static_cast<double>(sv[i] - '0') * scale;
            scale *= 0.1;
            any = true;
            ++i;
        }
    }
    if (!any || !std::isfinite(val)) return false;
    out = static_cast<f32>(neg ? -val : val);
    return std::isfinite(out);
}

bool parse_aux_i32(std::string_view sv, i32& out) noexcept {
    f32 fv = 0.0f;
    if (!parse_aux_f32(sv, fv)) return false;
    out = static_cast<i32>(std::lround(fv));
    return true;
}

std::vector<std::string_view> split_ws_tokens(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        if (i >= line.size()) break;
        if (line[i] == '"') {
            ++i;
            const std::size_t start = i;
            while (i < line.size() && line[i] != '"') ++i;
            out.push_back(line.substr(start, i - start));
            if (i < line.size() && line[i] == '"') ++i;
        } else {
            const std::size_t start = i;
            while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i]))) ++i;
            out.push_back(line.substr(start, i - start));
        }
    }
    return out;
}

} // namespace

// -----------------------------------------------------------------------------
// 1. MaterialSurfaceMap (`materials.txt`)
// -----------------------------------------------------------------------------
std::string canonicalize_material_texture_key(std::string_view raw_tex_name) {
    std::string_view sv = trim_ws(raw_tex_name);
    if (sv.empty()) {
        return {};
    }
    // Strip GoldSrc special prefixes matching PM_FindTextureType in pm_shared.c:
    //   '-0'..'-9', '+0'..'+9', '+a'..'+j' -> skip 2 chars
    //   '{', '!', '~', ' '                 -> skip 1 char
    if ((sv.front() == '-' || sv.front() == '+') && sv.size() >= 2u) {
        sv.remove_prefix(2u);
    } else if (sv.front() == '{' || sv.front() == '!' || sv.front() == '~' || sv.front() == ' ') {
        sv.remove_prefix(1u);
    }

    constexpr std::size_t kGoldSrcMaxTexKey = 12u; // CBTEXTURENAMEMAX(13) - 1
    std::string out;
    out.reserve(std::min(sv.size(), kGoldSrcMaxTexKey));
    for (std::size_t i = 0; i < sv.size() && out.size() < kGoldSrcMaxTexKey; ++i) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i]))));
    }
    return out;
}

void MaterialSurfaceMap::set_entry(std::string_view tex_name, char material_char) {
    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(material_char)));
    if (!is_valid_material_char(up)) {
        return;
    }
    const std::string key = canonicalize_material_texture_key(tex_name);
    if (!key.empty()) {
        entries_[key] = up;
    }
}

std::size_t MaterialSurfaceMap::load_materials_txt(std::string_view text) {
    std::size_t added = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1u;

        line = trim_ws(strip_line_comment(line));
        if (line.empty()) continue;

        const auto toks = split_ws_tokens(line);
        if (toks.size() < 2u || toks[0].size() != 1u) continue;
        const char mat = static_cast<char>(std::toupper(static_cast<unsigned char>(toks[0][0])));
        if (!is_valid_material_char(mat)) continue;

        const std::string key = canonicalize_material_texture_key(toks[1]);
        if (!key.empty()) {
            entries_[key] = mat;
            ++added;
        }
    }
    return added;
}

char MaterialSurfaceMap::classify(std::string_view raw_tex_name) const noexcept {
    const std::string raw_low = to_lower_ascii(trim_ws(raw_tex_name));
    if (raw_low.empty()) {
        return kCharTexConcrete;
    }
    if (raw_low.front() == '!') {
        return kCharTexSlosh;
    }

    const std::string key = canonicalize_material_texture_key(raw_tex_name);
    if (!key.empty()) {
        if (const auto it = entries_.find(key); it != entries_.end()) {
            return it->second;
        }
    }

    // Clean-room keyword heuristics for custom WAD textures not listed in materials.txt
    if (raw_low.find("glass") != std::string::npos || raw_low.find("window") != std::string::npos) {
        return kCharTexGlass;
    }
    if (raw_low.find("vent") != std::string::npos || raw_low.find("duct") != std::string::npos) {
        return kCharTexVent;
    }
    if (raw_low.find("grate") != std::string::npos || raw_low.find("fence") != std::string::npos ||
        (raw_low.front() == '{' && raw_low.find("rail") != std::string::npos)) {
        return kCharTexGrate;
    }
    if (raw_low.find("wood") != std::string::npos || raw_low.find("crate") != std::string::npos ||
        raw_low.find("plank") != std::string::npos || raw_low.find("door_w") != std::string::npos) {
        return kCharTexWood;
    }
    if (raw_low.find("comp") != std::string::npos || raw_low.find("console") != std::string::npos ||
        raw_low.find("panel") != std::string::npos || raw_low.find("monitor") != std::string::npos) {
        return kCharTexComputer;
    }
    if (raw_low.find("metal") != std::string::npos || raw_low.find("steel") != std::string::npos ||
        raw_low.find("iron") != std::string::npos || raw_low.find("pipe") != std::string::npos ||
        raw_low.find("barrel") != std::string::npos || raw_low.find("sil") != std::string::npos) {
        return kCharTexMetal;
    }
    if (raw_low.find("snow") != std::string::npos || raw_low.find("ice") != std::string::npos) {
        return kCharTexSnow;
    }
    if (raw_low.find("dirt") != std::string::npos || raw_low.find("sand") != std::string::npos ||
        raw_low.find("grass") != std::string::npos || raw_low.find("mud") != std::string::npos ||
        raw_low.find("gravel") != std::string::npos) {
        return kCharTexDirt;
    }
    if (raw_low.find("tile") != std::string::npos || raw_low.find("marble") != std::string::npos ||
        raw_low.find("labflr") != std::string::npos) {
        return kCharTexTile;
    }
    if (raw_low.find("water") != std::string::npos || raw_low.find("slime") != std::string::npos ||
        raw_low.find("slosh") != std::string::npos) {
        return kCharTexSlosh;
    }
    if (raw_low.find("flesh") != std::string::npos || raw_low.find("xen_bio") != std::string::npos) {
        return kCharTexFlesh;
    }
    return kCharTexConcrete;
}

// -----------------------------------------------------------------------------
// 2. TitleMessageTable (`titles.txt`)
// -----------------------------------------------------------------------------
namespace {

std::string normalize_title_key(std::string_view name) {
    name = trim_ws(name);
    if (!name.empty() && name.front() == '#') {
        name.remove_prefix(1);
    }
    return to_lower_ascii(name);
}

} // namespace

std::size_t TitleMessageTable::parse(std::string_view titles_txt) {
    TitleMessageDef state{}; // Rolling state modified by $position / $color / $effect / $fade* directives
    std::string pending_name;
    bool in_brace_body = false;
    std::string body_accum;
    std::size_t parsed_count = 0;

    std::size_t pos = 0;
    while (pos < titles_txt.size()) {
        std::size_t end = titles_txt.find('\n', pos);
        if (end == std::string_view::npos) end = titles_txt.size();
        std::string_view raw_line = titles_txt.substr(pos, end - pos);
        pos = end + 1u;
        if (!raw_line.empty() && raw_line.back() == '\r') {
            raw_line.remove_suffix(1u);
        }

        if (in_brace_body) {
            const std::string_view trimmed = trim_ws(raw_line);
            if (trimmed == "}") {
                TitleMessageDef msg = state;
                msg.name = pending_name;
                msg.text = std::move(body_accum);
                const std::string key = normalize_title_key(pending_name);
                if (!key.empty()) {
                    messages_[key] = std::move(msg);
                    ++parsed_count;
                }
                pending_name.clear();
                body_accum.clear();
                in_brace_body = false;
                continue;
            }
            const std::string_view clean_body = strip_line_comment(raw_line);
            if (!body_accum.empty()) {
                body_accum.push_back('\n');
            }
            body_accum.append(clean_body);
            continue;
        }

        const std::string_view line = trim_ws(strip_line_comment(raw_line));
        if (line.empty()) {
            continue;
        }

        if (line == "{") {
            if (!pending_name.empty()) {
                in_brace_body = true;
                body_accum.clear();
            }
            continue;
        }

        if (line.front() == '$') {
            const auto toks = split_ws_tokens(line);
            if (toks.empty()) continue;
            const std::string dir = to_lower_ascii(toks[0]);
            if (dir == "$position" && toks.size() >= 3u) {
                (void)parse_aux_f32(toks[1], state.pos_x);
                (void)parse_aux_f32(toks[2], state.pos_y);
            } else if (dir == "$effect" && toks.size() >= 2u) {
                (void)parse_aux_i32(toks[1], state.effect);
            } else if (dir == "$color" && toks.size() >= 4u) {
                i32 r = 255, g = 255, b = 255;
                (void)parse_aux_i32(toks[1], r);
                (void)parse_aux_i32(toks[2], g);
                (void)parse_aux_i32(toks[3], b);
                state.color1 = {
                    static_cast<u8>(std::clamp(r, 0, 255)),
                    static_cast<u8>(std::clamp(g, 0, 255)),
                    static_cast<u8>(std::clamp(b, 0, 255))
                };
            } else if (dir == "$color2" && toks.size() >= 4u) {
                i32 r = 255, g = 255, b = 255;
                (void)parse_aux_i32(toks[1], r);
                (void)parse_aux_i32(toks[2], g);
                (void)parse_aux_i32(toks[3], b);
                state.color2 = {
                    static_cast<u8>(std::clamp(r, 0, 255)),
                    static_cast<u8>(std::clamp(g, 0, 255)),
                    static_cast<u8>(std::clamp(b, 0, 255))
                };
            } else if (dir == "$fadein" && toks.size() >= 2u) {
                (void)parse_aux_f32(toks[1], state.fade_in);
            } else if (dir == "$fadeout" && toks.size() >= 2u) {
                (void)parse_aux_f32(toks[1], state.fade_out);
            } else if (dir == "$holdtime" && toks.size() >= 2u) {
                (void)parse_aux_f32(toks[1], state.hold_time);
            } else if (dir == "$fxtime" && toks.size() >= 2u) {
                (void)parse_aux_f32(toks[1], state.fx_time);
            }
            continue;
        }

        // Handle inline `NAME { text }` on a single line or standalone `NAME` before `{`
        const std::size_t open_b = line.find('{');
        if (open_b != std::string_view::npos) {
            const std::string_view npart = trim_ws(line.substr(0, open_b));
            if (!npart.empty()) {
                pending_name.assign(npart);
            }
            const std::size_t close_b = line.find('}', open_b + 1u);
            if (close_b != std::string_view::npos) {
                if (!pending_name.empty()) {
                    TitleMessageDef msg = state;
                    msg.name = pending_name;
                    msg.text.assign(trim_ws(line.substr(open_b + 1u, close_b - open_b - 1u)));
                    const std::string key = normalize_title_key(pending_name);
                    if (!key.empty()) {
                        messages_[key] = std::move(msg);
                        ++parsed_count;
                    }
                    pending_name.clear();
                }
            } else {
                in_brace_body = !pending_name.empty();
                body_accum.assign(trim_ws(line.substr(open_b + 1u)));
            }
        } else {
            pending_name.assign(line);
        }
    }
    return parsed_count;
}

const TitleMessageDef* TitleMessageTable::find(std::string_view name) const noexcept {
    const std::string key = normalize_title_key(name);
    if (key.empty()) return nullptr;
    const auto it = messages_.find(key);
    return (it != messages_.end()) ? &it->second : nullptr;
}

// -----------------------------------------------------------------------------
// 3. SkillTable (`skill.cfg`)
// -----------------------------------------------------------------------------
SkillTable::SkillTable() {
    reset_defaults();
}

void SkillTable::reset_defaults() {
    values_.clear();
    auto set3 = [&](const char* stem, f32 easy, f32 norm, f32 hard) {
        const std::string s = to_lower_ascii(stem);
        values_[s + "1"] = easy;
        values_[s + "2"] = norm;
        values_[s + "3"] = hard;
    };

    // Player weapons & items (canonical Half-Life 1 Valve skill.cfg values)
    set3("sk_plr_crowbar",           10.0f, 10.0f, 10.0f);
    set3("sk_plr_9mm_bullet",         8.0f,  8.0f,  8.0f);
    set3("sk_plr_357_bullet",        40.0f, 40.0f, 40.0f);
    set3("sk_plr_9mmar_bullet",       5.0f,  5.0f,  5.0f);
    set3("sk_plr_9mmar_grenade",    100.0f, 100.0f, 100.0f);
    set3("sk_plr_buckshot",           5.0f,  5.0f,  5.0f);
    set3("sk_plr_xbow_bolt_client",  10.0f, 10.0f, 10.0f);
    set3("sk_plr_xbow_bolt_monster", 50.0f, 50.0f, 50.0f);
    set3("sk_plr_rpg",              100.0f, 100.0f, 100.0f);
    set3("sk_plr_gauss",             20.0f, 20.0f, 20.0f);
    set3("sk_plr_egon_narrow",        6.0f,  6.0f,  6.0f);
    set3("sk_plr_egon_wide",         14.0f, 14.0f, 14.0f);
    set3("sk_plr_hand_grenade",     100.0f, 100.0f, 100.0f);
    set3("sk_plr_satchel",          150.0f, 150.0f, 150.0f);
    set3("sk_plr_tripmine",         150.0f, 150.0f, 150.0f);

    set3("sk_healthkit",             15.0f, 15.0f, 10.0f);
    set3("sk_battery",               15.0f, 15.0f, 10.0f);
    set3("sk_healthcharger",         50.0f, 40.0f, 25.0f);
    set3("sk_suitcharger",           75.0f, 50.0f, 35.0f);

    // Core Half-Life 1 monsters & allies
    set3("sk_headcrab_health",        10.0f,  10.0f,  20.0f);
    set3("sk_headcrab_dmg_bite",       5.0f,  10.0f,  10.0f);
    set3("sk_zombie_health",          50.0f,  50.0f, 100.0f);
    set3("sk_zombie_dmg_one_slash",   10.0f,  20.0f,  25.0f);
    set3("sk_zombie_dmg_both_slash",  25.0f,  40.0f,  40.0f);
    set3("sk_houndeye_health",        20.0f,  20.0f,  30.0f);
    set3("sk_houndeye_dmg_blast",     10.0f,  15.0f,  15.0f);
    set3("sk_bullsquid_health",       40.0f,  40.0f, 120.0f);
    set3("sk_bullsquid_dmg_bite",     15.0f,  25.0f,  25.0f);
    set3("sk_bullsquid_dmg_whip",     25.0f,  35.0f,  35.0f);
    set3("sk_bullsquid_dmg_spit",     10.0f,  10.0f,  15.0f);
    set3("sk_islave_health",          30.0f,  30.0f,  60.0f);
    set3("sk_islave_dmg_claw",         8.0f,  10.0f,  10.0f);
    set3("sk_islave_dmg_zap",         10.0f,  10.0f,  15.0f);
    set3("sk_hgrunt_health",          50.0f,  50.0f,  80.0f);
    set3("sk_hgrunt_kick",             5.0f,  10.0f,  10.0f);
    set3("sk_hgrunt_pellets",          3.0f,   5.0f,   6.0f);
    set3("sk_hgrunt_gspeed",         400.0f, 600.0f, 800.0f);
    set3("sk_agrunt_health",          60.0f,  90.0f, 120.0f);
    set3("sk_agrunt_dmg_punch",       10.0f,  20.0f,  20.0f);
    set3("sk_barnacle_health",         2.0f,   2.0f,   2.0f);
    set3("sk_turret_health",          50.0f,  50.0f,  60.0f);
    set3("sk_miniturret_health",      40.0f,  40.0f,  50.0f);
    set3("sk_sentry_health",          40.0f,  40.0f,  50.0f);
    set3("sk_apache_health",         150.0f, 250.0f, 400.0f);
    set3("sk_gargantua_health",      800.0f, 800.0f, 1000.0f);
    set3("sk_nihilanth_health",      800.0f, 800.0f, 1000.0f);
    set3("sk_barney_health",          35.0f,  35.0f,  35.0f);
    set3("sk_scientist_health",       20.0f,  20.0f,  20.0f);
    set3("sk_scientist_heal",         25.0f,  25.0f,  25.0f);
}

void SkillTable::set(std::string_view raw_key, f32 value) {
    const std::string key = to_lower_ascii(trim_ws(raw_key));
    if (!key.empty() && std::isfinite(value)) {
        values_[key] = value;
    }
}

std::size_t SkillTable::parse(std::string_view skill_cfg_text) {
    std::size_t count = 0;
    std::size_t pos = 0;
    while (pos < skill_cfg_text.size()) {
        std::size_t end = skill_cfg_text.find('\n', pos);
        if (end == std::string_view::npos) end = skill_cfg_text.size();
        std::string_view line = skill_cfg_text.substr(pos, end - pos);
        pos = end + 1u;

        line = trim_ws(strip_line_comment(line));
        if (line.empty()) continue;

        const auto toks = split_ws_tokens(line);
        if (toks.size() < 2u) continue;
        f32 val = 0.0f;
        if (!parse_aux_f32(toks[1], val)) continue;

        const std::string key = to_lower_ascii(toks[0]);
        if (!key.empty()) {
            values_[key] = val;
            ++count;
        }
    }
    return count;
}

f32 SkillTable::get(std::string_view base_key, int skill_level, f32 fallback) const noexcept {
    std::string key = to_lower_ascii(trim_ws(base_key));
    if (key.empty()) return fallback;

    const int clamped_lvl = std::clamp(skill_level, 1, 3);
    const char suffix = static_cast<char>('0' + clamped_lvl);

    // If caller passed a bare stem like "sk_hgrunt_health", check "sk_hgrunt_health2" first
    if (key.back() < '1' || key.back() > '3') {
        std::string numbered = key;
        numbered.push_back(suffix);
        if (const auto it = values_.find(numbered); it != values_.end()) {
            return it->second;
        }
    }
    if (const auto it = values_.find(key); it != values_.end()) {
        return it->second;
    }
    return fallback;
}

} // namespace gsr::formats
