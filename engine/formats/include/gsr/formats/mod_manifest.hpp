#pragma once

#include "gsr/core/types.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

namespace gsr::formats {

enum class ModKind : u8 {
    HalfLife = 0,
    CounterStrike = 1,
    OpposingForce = 2,
    BlueShift = 3,
    TeamFortress = 4,
    DayOfDefeat = 5,
    GenericMod = 6
};

struct ModManifest {
    std::string game_title = "Half-Life";
    std::string mod_dir_name = "valve";
    std::string fallback_dir = "valve";
    std::string start_map = "c0a0";
    std::string train_map = "t0a0";
    std::string mp_entity = "info_player_deathmatch";
    std::string gamedll_win;
    std::string gamedll_linux;
    std::string type = "singleplayer_only";
    ModKind kind = ModKind::HalfLife;
    std::filesystem::path mod_root;
    std::filesystem::path fallback_root;
    bool has_liblist = false;
};

struct WeaponScriptDef {
    std::string classname; // e.g. "weapon_ak47"
    std::string weapon_sprite;
    std::string ammo_sprite;
    std::string crosshair_sprite;
    i32 hud_slot = 0; // 0..4, 0-based GoldSrc slot; default inferred if not present
    i32 bucket_pos = 0;
    bool has_zoom_sprite = false;
};

namespace detail {

inline constexpr std::size_t kMaxManifestTextBytes = 256u * 1024u;
inline constexpr std::size_t kMaxManifestFieldBytes = 256u;

[[nodiscard]] inline char manifest_ascii_lower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

[[nodiscard]] inline bool manifest_is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

[[nodiscard]] inline std::string manifest_to_lower(std::string_view s) {
    const std::size_t len = std::min(s.size(), kMaxManifestFieldBytes);
    std::string out;
    out.reserve(len);
    for (std::size_t i = 0; i < len; ++i) {
        out.push_back(manifest_ascii_lower(s[i]));
    }
    return out;
}

[[nodiscard]] inline std::string manifest_sanitize_value(std::string_view s) {
    const std::size_t len = std::min(s.size(), kMaxManifestFieldBytes);
    std::string out;
    out.reserve(len);
    for (std::size_t i = 0; i < len; ++i) {
        const unsigned char ch = static_cast<unsigned char>(s[i]);
        if (ch >= 0x20u && ch <= 0x7Eu) {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

[[nodiscard]] inline bool manifest_iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (manifest_ascii_lower(a[i]) != manifest_ascii_lower(b[i])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool manifest_icontains(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || needle.size() > haystack.size()) {
        return false;
    }
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t i = 0; i <= limit; ++i) {
        bool match = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (manifest_ascii_lower(haystack[i + j]) != manifest_ascii_lower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline bool manifest_is_safe_dir_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 128u || name == "." || name == "..") {
        return false;
    }
    for (const char c : name) {
        const unsigned char ch = static_cast<unsigned char>(c);
        if (ch < 0x20u || ch > 0x7Eu) {
            return false;
        }
        if (c == '/' || c == '\\' || c == ':' || c == '\0') {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool manifest_parse_i32(std::string_view sv, i32& out) noexcept {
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

[[nodiscard]] inline std::string_view manifest_strip_bom(std::string_view text) noexcept {
    if (text.size() >= 3u &&
        static_cast<unsigned char>(text[0]) == 0xEFu &&
        static_cast<unsigned char>(text[1]) == 0xBBu &&
        static_cast<unsigned char>(text[2]) == 0xBFu) {
        return text.substr(3u);
    }
    return text;
}

// Extracts the next whitespace-delimited or double-quoted token from `line`,
// stopping at an unquoted `//` comment. Advances `pos`.
[[nodiscard]] inline bool manifest_next_token(
    std::string_view line,
    std::size_t& pos,
    std::string_view& out_tok
) noexcept {
    while (pos < line.size() && manifest_is_space(line[pos])) {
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
    while (pos < line.size() && !manifest_is_space(line[pos])) {
        if (line[pos] == '/' && (pos + 1u) < line.size() && line[pos + 1u] == '/') {
            break;
        }
        ++pos;
    }
    out_tok = line.substr(start, pos - start);
    return !out_tok.empty();
}

[[nodiscard]] inline ModKind classify_mod_kind(
    std::string_view mod_dir_name,
    std::string_view game_title
) noexcept {
    if (manifest_iequals(mod_dir_name, "cstrike") ||
        manifest_iequals(mod_dir_name, "czero") ||
        manifest_iequals(mod_dir_name, "cscz") ||
        manifest_icontains(game_title, "counter-strike") ||
        manifest_icontains(game_title, "counterstrike")) {
        return ModKind::CounterStrike;
    }
    if (manifest_iequals(mod_dir_name, "gearbox") ||
        manifest_iequals(mod_dir_name, "op4") ||
        manifest_iequals(mod_dir_name, "opfor") ||
        manifest_icontains(game_title, "opposing force")) {
        return ModKind::OpposingForce;
    }
    if (manifest_iequals(mod_dir_name, "bshift") ||
        manifest_iequals(mod_dir_name, "blueshift") ||
        manifest_icontains(game_title, "blue shift")) {
        return ModKind::BlueShift;
    }
    if (manifest_iequals(mod_dir_name, "tfc") ||
        manifest_icontains(game_title, "team fortress")) {
        return ModKind::TeamFortress;
    }
    if (manifest_iequals(mod_dir_name, "dod") ||
        manifest_icontains(game_title, "day of defeat")) {
        return ModKind::DayOfDefeat;
    }
    if (manifest_iequals(mod_dir_name, "valve") ||
        manifest_iequals(game_title, "half-life")) {
        return ModKind::HalfLife;
    }
    return ModKind::GenericMod;
}

[[nodiscard]] inline i32 infer_default_weapon_slot(std::string_view classname) noexcept {
    // Counter-Strike 1.6 0-indexed slots (0=Primary, 1=Secondary Pistol, 2=Knife, 3=Grenades, 4=C4)
    if (manifest_icontains(classname, "c4")) {
        return 4;
    }
    if (manifest_icontains(classname, "hegrenade") ||
        manifest_icontains(classname, "flashbang") ||
        manifest_icontains(classname, "smokegrenade")) {
        return 3;
    }
    if (manifest_icontains(classname, "knife")) {
        return 2;
    }
    if (manifest_icontains(classname, "ak47") ||
        manifest_icontains(classname, "m4a1") ||
        manifest_icontains(classname, "mp5navy") ||
        manifest_icontains(classname, "m3") ||
        manifest_icontains(classname, "xm1014") ||
        manifest_icontains(classname, "tmp") ||
        manifest_icontains(classname, "mac10") ||
        manifest_icontains(classname, "ump45") ||
        manifest_icontains(classname, "p90") ||
        manifest_icontains(classname, "famas") ||
        manifest_icontains(classname, "galil") ||
        manifest_icontains(classname, "aug") ||
        manifest_icontains(classname, "sg552") ||
        manifest_icontains(classname, "awp") ||
        manifest_icontains(classname, "scout") ||
        manifest_icontains(classname, "g3sg1") ||
        manifest_icontains(classname, "sg550") ||
        manifest_icontains(classname, "m249") ||
        manifest_icontains(classname, "shield")) {
        return 0;
    }

    // Half-Life / Generic GoldSrc slots (0=Melee, 1=Pistols, 2=Rifles/Shotguns, 3=Heavy, 4=Explosives)
    if (manifest_icontains(classname, "crowbar") ||
        manifest_icontains(classname, "wrench") ||
        manifest_icontains(classname, "barnacle") ||
        manifest_icontains(classname, "spade")) {
        return 0;
    }
    // Slot 1: pistols / sidearms
    if (manifest_icontains(classname, "glock") ||
        manifest_icontains(classname, "usp") ||
        manifest_icontains(classname, "p228") ||
        manifest_icontains(classname, "deagle") ||
        manifest_icontains(classname, "elite") ||
        manifest_icontains(classname, "fiveseven") ||
        manifest_icontains(classname, "357") ||
        manifest_icontains(classname, "python") ||
        manifest_icontains(classname, "eagle") ||
        manifest_icontains(classname, "9mmhandgun") ||
        manifest_icontains(classname, "colt") ||
        manifest_icontains(classname, "luger")) {
        return 1;
    }
    // Slot 4: grenades / explosives / throwables
    if (manifest_icontains(classname, "grenade") ||
        manifest_icontains(classname, "flashbang") ||
        manifest_icontains(classname, "c4") ||
        manifest_icontains(classname, "satchel") ||
        manifest_icontains(classname, "tripmine") ||
        manifest_icontains(classname, "snark") ||
        manifest_icontains(classname, "penguin")) {
        return 4;
    }
    // Slot 3: heavy / energy / launchers
    if (manifest_icontains(classname, "rpg") ||
        manifest_icontains(classname, "gauss") ||
        manifest_icontains(classname, "egon") ||
        manifest_icontains(classname, "hornet") ||
        manifest_icontains(classname, "shockrifle") ||
        manifest_icontains(classname, "displacer") ||
        manifest_icontains(classname, "sporelauncher") ||
        manifest_icontains(classname, "bazooka") ||
        manifest_icontains(classname, "panzerschreck")) {
        return 3;
    }
    // Slot 2: rifles / SMGs / shotguns / snipers
    if (manifest_icontains(classname, "ak47") ||
        manifest_icontains(classname, "m4a1") ||
        manifest_icontains(classname, "mp5") ||
        manifest_icontains(classname, "shotgun") ||
        manifest_icontains(classname, "m3") ||
        manifest_icontains(classname, "xm1014") ||
        manifest_icontains(classname, "tmp") ||
        manifest_icontains(classname, "mac10") ||
        manifest_icontains(classname, "ump45") ||
        manifest_icontains(classname, "p90") ||
        manifest_icontains(classname, "famas") ||
        manifest_icontains(classname, "galil") ||
        manifest_icontains(classname, "aug") ||
        manifest_icontains(classname, "sg552") ||
        manifest_icontains(classname, "awp") ||
        manifest_icontains(classname, "scout") ||
        manifest_icontains(classname, "g3sg1") ||
        manifest_icontains(classname, "sg550") ||
        manifest_icontains(classname, "m249") ||
        manifest_icontains(classname, "9mmar") ||
        manifest_icontains(classname, "crossbow") ||
        manifest_icontains(classname, "sniper") ||
        manifest_icontains(classname, "m16") ||
        manifest_icontains(classname, "saw") ||
        manifest_icontains(classname, "garand") ||
        manifest_icontains(classname, "thompson")) {
        return 2;
    }
    return 0;
}

} // namespace detail

// Parses GoldSrc liblist.gam key "value" lines (ignoring // comments) and classifies ModKind.
[[nodiscard]] inline ModManifest parse_liblist_gam(
    std::string_view text,
    std::string_view mod_dir_name = "valve"
) {
    ModManifest manifest{};
    const std::string sanitized_dir = detail::manifest_sanitize_value(mod_dir_name);
    manifest.mod_dir_name = sanitized_dir.empty() ? std::string("valve") : sanitized_dir;

    const std::string_view bounded = detail::manifest_strip_bom(
        text.substr(0u, std::min(text.size(), detail::kMaxManifestTextBytes))
    );

    bool parsed_any = false;
    std::size_t line_start = 0;
    while (line_start < bounded.size()) {
        const std::size_t nl = bounded.find('\n', line_start);
        const std::size_t line_end = (nl == std::string_view::npos) ? bounded.size() : nl;
        const std::string_view line = bounded.substr(line_start, line_end - line_start);
        line_start = (nl == std::string_view::npos) ? bounded.size() : (nl + 1u);

        std::size_t pos = 0;
        std::string_view raw_key;
        std::string_view raw_val;
        if (!detail::manifest_next_token(line, pos, raw_key)) {
            continue;
        }
        if (!detail::manifest_next_token(line, pos, raw_val)) {
            continue;
        }

        const std::string key = detail::manifest_to_lower(raw_key);
        const std::string val = detail::manifest_sanitize_value(raw_val);

        if (key == "game") {
            if (!val.empty()) {
                manifest.game_title = val;
            }
            parsed_any = true;
        } else if (key == "fallback_dir") {
            if (detail::manifest_is_safe_dir_name(val)) {
                manifest.fallback_dir = val;
            }
            parsed_any = true;
        } else if (key == "startmap") {
            if (!val.empty()) {
                manifest.start_map = val;
            }
            parsed_any = true;
        } else if (key == "trainmap") {
            if (!val.empty()) {
                manifest.train_map = val;
            }
            parsed_any = true;
        } else if (key == "mpentity") {
            if (!val.empty()) {
                manifest.mp_entity = val;
            }
            parsed_any = true;
        } else if (key == "gamedll") {
            manifest.gamedll_win = val;
            parsed_any = true;
        } else if (key == "gamedll_linux") {
            manifest.gamedll_linux = val;
            parsed_any = true;
        } else if (key == "type") {
            if (!val.empty()) {
                manifest.type = val;
            }
            parsed_any = true;
        }
    }

    manifest.has_liblist = parsed_any;
    manifest.kind = detail::classify_mod_kind(manifest.mod_dir_name, manifest.game_title);
    return manifest;
}

// Reads <game_folder>/liblist.gam if present (case-insensitive) and resolves fallback_root as
// <game_folder.parent_path()>/<fallback_dir> if that directory exists and differs from game_folder.
[[nodiscard]] inline ModManifest detect_mod_manifest(const std::filesystem::path& game_folder) {
    std::filesystem::path norm_root = game_folder.lexically_normal();
    if (!norm_root.empty() && norm_root.filename().empty() && norm_root.has_parent_path()) {
        norm_root = norm_root.parent_path();
    }

    std::string dir_name = norm_root.filename().string();
    if (dir_name.empty()) {
        dir_name = "valve";
    }

    std::string file_text;
    bool loaded_liblist = false;

    std::error_code ec;
    std::filesystem::path liblist_path = norm_root / "liblist.gam";
    if (!(std::filesystem::is_regular_file(liblist_path, ec) && !ec)) {
        liblist_path.clear();
        std::error_code dir_ec;
        std::filesystem::directory_iterator it(norm_root, dir_ec);
        const std::filesystem::directory_iterator end{};
        while (!dir_ec && it != end) {
            const auto& entry = *it;
            std::error_code entry_ec;
            if (detail::manifest_iequals(entry.path().filename().string(), "liblist.gam") &&
                entry.is_regular_file(entry_ec) && !entry_ec) {
                liblist_path = entry.path();
                break;
            }
            it.increment(dir_ec);
        }
    }

    ec.clear();
    if (!liblist_path.empty() && std::filesystem::is_regular_file(liblist_path, ec) && !ec) {
        const auto fsize = std::filesystem::file_size(liblist_path, ec);
        if (!ec && fsize <= detail::kMaxManifestTextBytes) {
            std::ifstream ifs(liblist_path, std::ios::binary);
            if (ifs) {
                file_text.resize(static_cast<std::size_t>(fsize));
                if (fsize > 0u) {
                    ifs.read(file_text.data(), static_cast<std::streamsize>(fsize));
                    const auto nread = ifs.gcount();
                    if (nread >= 0) {
                        file_text.resize(static_cast<std::size_t>(nread));
                    } else {
                        file_text.clear();
                    }
                }
                loaded_liblist = true;
            }
        }
    }

    ModManifest manifest = parse_liblist_gam(file_text, dir_name);
    manifest.mod_root = norm_root;
    manifest.has_liblist = loaded_liblist;

    if (detail::manifest_is_safe_dir_name(manifest.fallback_dir) && norm_root.has_parent_path()) {
        const std::filesystem::path candidate = norm_root.parent_path() / manifest.fallback_dir;
        ec.clear();
        if (std::filesystem::is_directory(candidate, ec) && !ec) {
            std::error_code eq_ec;
            const bool same = std::filesystem::equivalent(candidate, norm_root, eq_ec);
            if ((!eq_ec && !same) || (eq_ec && candidate.lexically_normal() != norm_root)) {
                manifest.fallback_root = candidate;
            }
        }
    }

    return manifest;
}

// Parses GoldSrc sprites/weapon_*.txt definitions (weapon, weapon_s, ammo, crosshair, zoom, zoom_autoaim, etc.).
[[nodiscard]] inline WeaponScriptDef parse_weapon_script(
    std::string_view classname,
    std::string_view text
) {
    WeaponScriptDef def{};
    def.classname = detail::manifest_sanitize_value(classname);

    const std::string_view bounded = detail::manifest_strip_bom(
        text.substr(0u, std::min(text.size(), detail::kMaxManifestTextBytes))
    );

    bool has_explicit_slot = false;
    i32 weapon_prio = -1;
    i32 ammo_prio = -1;
    i32 crosshair_prio = -1;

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
        if (!detail::manifest_next_token(line, pos, t0)) {
            continue;
        }
        if (!detail::manifest_next_token(line, pos, t1)) {
            // Single-token line (e.g. leading entry count like "11")
            continue;
        }

        const std::string key = detail::manifest_to_lower(t0);

        // Optional metadata lines (bucket/slot/bucket_position)
        if (key == "bucket" || key == "slot" || key == "hud_slot") {
            i32 slot_val = 0;
            if (detail::manifest_parse_i32(t1, slot_val)) {
                def.hud_slot = std::clamp(slot_val, 0, 4);
                has_explicit_slot = true;
            }
            continue;
        }
        if (key == "bucket_position" || key == "bucket_pos") {
            i32 bpos_val = 0;
            if (detail::manifest_parse_i32(t1, bpos_val)) {
                def.bucket_pos = std::clamp(bpos_val, 0, 16);
            }
            continue;
        }

        // Standard sprite line: <key> <res(320|640)> <sprite_name> ...
        if (!detail::manifest_next_token(line, pos, t2)) {
            continue;
        }
        i32 res = 0;
        if (!detail::manifest_parse_i32(t1, res)) {
            continue;
        }
        const std::string sprite = detail::manifest_sanitize_value(t2);
        if (sprite.empty()) {
            continue;
        }
        const i32 res_prio = (res >= 640) ? 2 : 0;

        if (key == "weapon" || key == "weapon_s") {
            const i32 prio = res_prio + ((key == "weapon") ? 1 : 0);
            if (prio > weapon_prio) {
                def.weapon_sprite = sprite;
                weapon_prio = prio;
            }
        } else if (key == "ammo" || key == "ammo2") {
            const i32 prio = res_prio + ((key == "ammo") ? 1 : 0);
            if (prio > ammo_prio) {
                def.ammo_sprite = sprite;
                ammo_prio = prio;
            }
        } else if (key == "crosshair" || key == "autoaim") {
            const i32 prio = res_prio + ((key == "crosshair") ? 1 : 0);
            if (prio > crosshair_prio) {
                def.crosshair_sprite = sprite;
                crosshair_prio = prio;
            }
        } else if (key == "zoom" || key == "zoom_autoaim") {
            def.has_zoom_sprite = true;
        }
    }

    if (!has_explicit_slot) {
        def.hud_slot = detail::infer_default_weapon_slot(def.classname);
    }

    return def;
}

} // namespace gsr::formats
