#include "gsr/world/mod_weapons.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace gsr::world {

namespace {

[[nodiscard]] std::string normalize_path(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (const char ch : path) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        out.push_back(ch == '\\' ? '/' : static_cast<char>(std::tolower(uch)));
    }
    return out;
}

[[nodiscard]] std::string basename_no_ext(std::string_view normalized_path) {
    const std::size_t slash = normalized_path.rfind('/');
    std::string_view file = (slash == std::string_view::npos)
                                ? normalized_path
                                : normalized_path.substr(slash + 1u);
    const std::size_t dot = file.rfind('.');
    if (dot != std::string_view::npos) {
        file = file.substr(0u, dot);
    }
    return std::string(file);
}

[[nodiscard]] bool contains_any(std::string_view haystack, std::initializer_list<std::string_view> needles) {
    for (const std::string_view needle : needles) {
        if (!needle.empty() && haystack.find(needle) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] std::string prettify_stem(std::string_view stem) {
    std::string out;
    out.reserve(stem.size());
    bool upper_next = true;
    for (const char ch : stem) {
        if (ch == '_' || ch == '-') {
            if (!out.empty() && out.back() != ' ') {
                out.push_back(' ');
            }
            upper_next = true;
        } else {
            const unsigned char uch = static_cast<unsigned char>(ch);
            out.push_back(upper_next ? static_cast<char>(std::toupper(uch))
                                     : static_cast<char>(std::toupper(uch)));
            upper_next = false;
        }
    }
    return out.empty() ? std::string("WEAPON") : out;
}

[[nodiscard]] std::string extract_v_mdl_stem(std::string_view raw_path) {
    const std::string norm = normalize_path(raw_path);
    const std::string base = basename_no_ext(norm);
    if (base.size() <= 2u || base[0] != 'v' || base[1] != '_') {
        return {};
    }
    return base.substr(2u);
}

[[nodiscard]] std::string extract_script_stem(std::string_view raw_name) {
    const std::string norm = normalize_path(raw_name);
    std::string base = basename_no_ext(norm);
    constexpr std::string_view kPrefix = "weapon_";
    if (base.rfind(kPrefix, 0u) == 0u) {
        base.erase(0u, kPrefix.size());
    }
    return base;
}

[[nodiscard]] std::string find_matching_wav(
    const std::vector<std::string>& norm_wavs,
    const std::vector<std::string>& orig_wavs,
    std::string_view stem,
    std::initializer_list<std::string_view> include_keywords,
    std::initializer_list<std::string_view> exclude_keywords
) {
    for (std::size_t i = 0; i < norm_wavs.size(); ++i) {
        const std::string_view w = norm_wavs[i];
        if (!stem.empty() && w.find(stem) == std::string_view::npos) {
            continue;
        }
        if (include_keywords.size() > 0u && !contains_any(w, include_keywords)) {
            continue;
        }
        if (exclude_keywords.size() > 0u && contains_any(w, exclude_keywords)) {
            continue;
        }
        return orig_wavs[i];
    }
    return {};
}

[[nodiscard]] DynamicWeaponDef synthesize_generic_weapon(
    u32 id,
    std::string_view stem,
    std::string_view original_v_mdl,
    const std::vector<std::string>& norm_wavs,
    const std::vector<std::string>& orig_wavs,
    std::array<u8, 6>& slot_buckets
) {
    DynamicWeaponDef def{};
    def.id = id;
    def.classname = "weapon_" + std::string(stem);
    def.display_name = prettify_stem(stem);
    def.viewmodel_path = original_v_mdl.empty()
                             ? ("models/v_" + std::string(stem) + ".mdl")
                             : std::string(original_v_mdl);
    def.worldmodel_path = "models/w_" + std::string(stem) + ".mdl";
    def.playermodel_path = "models/p_" + std::string(stem) + ".mdl";
    def.team_mask = 3u;
    def.price = 0;
    def.kill_reward = 300;

    if (contains_any(stem, {"knife", "crowbar", "wrench", "axe", "spade", "shovel", "sword", "bat", "pipe", "medkit", "melee"})) {
        def.hud_slot = 3u;
        def.melee = true;
        def.automatic = true;
        def.clip_size = 0;
        def.max_reserve = 0;
        def.damage = 28.0f;
        def.armor_penetration = 0.85f;
        def.fire_interval = 0.38f;
        def.reload_time = 0.0f;
        def.base_spread = 0.0f;
        def.move_spread = 0.0f;
        def.air_spread = 0.0f;
        def.recoil_kick = 0.03f;
        def.range = 68.0f;
        def.alt_mode = WeaponAltMode::KnifeStab;
        def.fire_sound = "sound/weapons/knife_slash1.wav";
        def.hit_sound = "sound/weapons/knife_hit1.wav";
        def.draw_sound = "sound/weapons/knife_deploy1.wav";
    } else if (contains_any(stem, {"c4", "bomb", "detonator", "defuse"})) {
        def.hud_slot = 5u;
        def.is_c4 = true;
        def.clip_size = 0;
        def.max_reserve = 1;
        def.damage = 0.0f;
        def.fire_interval = 1.0f;
        def.reload_time = 0.0f;
        def.base_spread = 0.0f;
        def.move_spread = 0.0f;
        def.air_spread = 0.0f;
        def.range = 64.0f;
        def.fire_sound = "sound/weapons/c4_plant.wav";
        def.draw_sound = "sound/weapons/c4_beep1.wav";
    } else if (contains_any(stem, {"grenade", "flash", "smoke", "satchel", "tripmine", "snark", "molotov", "frag", "conc", "nade"})) {
        def.hud_slot = 4u;
        def.is_grenade = true;
        def.clip_size = 0;
        def.max_reserve = 3;
        def.damage = 95.0f;
        def.armor_penetration = 0.70f;
        def.fire_interval = 0.85f;
        def.reload_time = 0.0f;
        def.base_spread = 0.01f;
        def.move_spread = 0.02f;
        def.air_spread = 0.04f;
        def.recoil_kick = 0.03f;
        def.range = 1024.0f;
        def.fire_sound = "sound/weapons/pinpull.wav";
        def.hit_sound = "sound/weapons/explode3.wav";
    } else if (contains_any(stem, {"pistol", "glock", "usp", "deagle", "357", "revolver", "colt", "luger", "beretta", "p228", "fiveseven", "elite", "handgun", "eagle", "webley"})) {
        def.hud_slot = 2u;
        def.automatic = false;
        def.clip_size = 12;
        def.max_reserve = 72;
        def.damage = 28.0f;
        def.armor_penetration = 0.60f;
        def.fire_interval = 0.18f;
        def.reload_time = 2.2f;
        def.base_spread = 0.012f;
        def.move_spread = 0.035f;
        def.air_spread = 0.10f;
        def.recoil_kick = 0.030f;
        def.range = 4096.0f;
        def.fire_sound = "sound/weapons/pl_gun3.wav";
        def.reload_sound = "sound/weapons/reload1.wav";
    } else if (contains_any(stem, {"shotgun", "spas", "m3", "xm1014", "pump", "super", "scatter"})) {
        def.hud_slot = 1u;
        def.automatic = false;
        def.clip_size = 8;
        def.max_reserve = 32;
        def.pellets = 6;
        def.damage = 18.0f;
        def.armor_penetration = 0.55f;
        def.fire_interval = 0.76f;
        def.reload_time = 2.6f;
        def.base_spread = 0.055f;
        def.move_spread = 0.03f;
        def.air_spread = 0.08f;
        def.recoil_kick = 0.075f;
        def.range = 2048.0f;
        def.alt_mode = WeaponAltMode::DoubleShot;
        def.fire_sound = "sound/weapons/sbarrel1.wav";
        def.reload_sound = "sound/weapons/reload1.wav";
    } else if (contains_any(stem, {"sniper", "awp", "scout", "g3sg1", "sg550", "rail", "kar98", "springfield", "enfield", "crossbow"})) {
        def.hud_slot = 1u;
        def.automatic = false;
        def.clip_size = 10;
        def.max_reserve = 50;
        def.damage = 85.0f;
        def.armor_penetration = 0.90f;
        def.fire_interval = 1.15f;
        def.reload_time = 2.6f;
        def.base_spread = 0.003f;
        def.move_spread = 0.06f;
        def.air_spread = 0.18f;
        def.recoil_kick = 0.08f;
        def.range = 8192.0f;
        def.alt_mode = WeaponAltMode::DualZoom;
        def.zoom_fov_1 = 40.0f;
        def.zoom_fov_2 = 15.0f;
        def.fire_sound = "sound/weapons/awp1.wav";
        def.reload_sound = "sound/weapons/reload1.wav";
    } else if (contains_any(stem, {"rpg", "rocket", "bazooka", "panzerschreck", "mortar", "launcher", "piat"})) {
        def.hud_slot = 1u;
        def.automatic = false;
        def.clip_size = 1;
        def.max_reserve = 6;
        def.damage = 115.0f;
        def.armor_penetration = 0.95f;
        def.fire_interval = 1.35f;
        def.reload_time = 2.4f;
        def.base_spread = 0.005f;
        def.move_spread = 0.02f;
        def.air_spread = 0.06f;
        def.recoil_kick = 0.10f;
        def.range = 4096.0f;
        def.fire_sound = "sound/weapons/rocketfire1.wav";
        def.hit_sound = "sound/weapons/explode3.wav";
        def.reload_sound = "sound/weapons/reload1.wav";
    } else {
        // Default primary rifle / SMG / LMG
        def.hud_slot = 1u;
        def.automatic = true;
        def.clip_size = 30;
        def.max_reserve = 120;
        def.damage = 28.0f;
        def.armor_penetration = 0.72f;
        def.fire_interval = 0.095f;
        def.reload_time = 2.4f;
        def.base_spread = 0.015f;
        def.move_spread = 0.045f;
        def.air_spread = 0.12f;
        def.recoil_kick = 0.032f;
        def.range = 4096.0f;
        def.fire_sound = "sound/weapons/hks1.wav";
        def.reload_sound = "sound/weapons/reload1.wav";
    }

    // Attempt to match real sound files from wav_paths for this weapon stem
    if (const std::string fire_sil = find_matching_wav(norm_wavs, orig_wavs, stem, {"sil", "suppr"}, {"unsil", "detach", "attach", "reload"});
        !fire_sil.empty()) {
        def.fire_silenced_sound = fire_sil;
        if (def.alt_mode == WeaponAltMode::None && !def.melee && !def.is_grenade && !def.is_c4) {
            def.alt_mode = WeaponAltMode::SilencerToggle;
        }
    }
    if (const std::string fire = find_matching_wav(norm_wavs, orig_wavs, stem, {"fire", "shot", "shoot", "slash", "-1", "-2", "1.wav"}, {"reload", "clip", "draw", "deploy", "bolt", "slide", "hit", "sil"});
        !fire.empty()) {
        def.fire_sound = fire;
    } else if (const std::string fallback_fire = find_matching_wav(norm_wavs, orig_wavs, stem, {}, {"reload", "clip", "draw", "deploy", "bolt", "slide", "hit", "sil"});
               !fallback_fire.empty()) {
        def.fire_sound = fallback_fire;
    }
    if (const std::string reload = find_matching_wav(norm_wavs, orig_wavs, stem, {"reload", "clip", "mag", "insert", "pump"}, {});
        !reload.empty()) {
        def.reload_sound = reload;
    }
    if (const std::string draw = find_matching_wav(norm_wavs, orig_wavs, stem, {"deploy", "draw", "boltpull", "slideback"}, {});
        !draw.empty()) {
        def.draw_sound = draw;
    }
    if (const std::string hit = find_matching_wav(norm_wavs, orig_wavs, stem, {"hit", "stab", "explode", "impact"}, {});
        !hit.empty()) {
        def.hit_sound = hit;
    }

    const std::size_t slot_idx = (def.hud_slot <= 5u) ? static_cast<std::size_t>(def.hud_slot) : 1u;
    def.bucket_pos = slot_buckets[slot_idx]++;
    return def;
}

} // namespace

std::vector<DynamicWeaponDef> discover_mod_weapons(
    ModProfile profile,
    const std::vector<std::string>& v_mdl_paths,
    const std::vector<std::string>& weapon_script_names,
    const std::vector<std::string>& wav_paths
) {
    std::vector<std::string> norm_wavs;
    norm_wavs.reserve(wav_paths.size());
    for (const std::string& wav : wav_paths) {
        norm_wavs.push_back(normalize_path(wav));
    }

    // Gather discovered stems and their original viewmodel paths (preserving order)
    struct DiscoveredStem {
        std::string stem;
        std::string v_mdl_path;
    };
    std::vector<DiscoveredStem> discovered;
    std::unordered_set<std::string> seen_stems;

    for (const std::string& path : v_mdl_paths) {
        const std::string stem = extract_v_mdl_stem(path);
        if (stem.empty()) {
            continue;
        }
        if (seen_stems.insert(stem).second) {
            discovered.push_back({stem, path});
        }
    }
    for (const std::string& script : weapon_script_names) {
        const std::string stem = extract_script_stem(script);
        if (stem.empty()) {
            continue;
        }
        if (seen_stems.insert(stem).second) {
            discovered.push_back({stem, {}});
        }
    }

    std::vector<DynamicWeaponDef> result;
    std::array<u8, 6> slot_buckets{};

    if (profile == ModProfile::CounterStrike) {
        const std::vector<DynamicWeaponDef> cs_catalog = build_cstrike_weapon_catalog();
        if (discovered.empty()) {
            return cs_catalog;
        }

        std::unordered_set<std::string> matched_stems;
        result.reserve(cs_catalog.size() + discovered.size());

        for (const DynamicWeaponDef& cs_def : cs_catalog) {
            const std::string vm_stem = extract_v_mdl_stem(cs_def.viewmodel_path);
            const std::string cls_stem = extract_script_stem(cs_def.classname);
            if (seen_stems.count(vm_stem) > 0u || seen_stems.count(cls_stem) > 0u) {
                DynamicWeaponDef copy = cs_def;
                copy.id = static_cast<u32>(result.size());
                const std::size_t s = (copy.hud_slot <= 5u) ? static_cast<std::size_t>(copy.hud_slot) : 1u;
                slot_buckets[s] = std::max<u8>(slot_buckets[s], static_cast<u8>(copy.bucket_pos + 1u));
                result.push_back(std::move(copy));
                if (!vm_stem.empty()) matched_stems.insert(vm_stem);
                if (!cls_stem.empty()) matched_stems.insert(cls_stem);
            }
        }

        // If none of the provided assets matched standard CS names, include full CS catalog as baseline
        if (result.empty()) {
            result = cs_catalog;
            for (const DynamicWeaponDef& cs_def : result) {
                const std::size_t s = (cs_def.hud_slot <= 5u) ? static_cast<std::size_t>(cs_def.hud_slot) : 1u;
                slot_buckets[s] = std::max<u8>(slot_buckets[s], static_cast<u8>(cs_def.bucket_pos + 1u));
                const std::string vm_stem = extract_v_mdl_stem(cs_def.viewmodel_path);
                const std::string cls_stem = extract_script_stem(cs_def.classname);
                if (!vm_stem.empty()) matched_stems.insert(vm_stem);
                if (!cls_stem.empty()) matched_stems.insert(cls_stem);
            }
        }

        // Also auto-synthesize any custom v_*.mdl / weapon_*.txt found in the mod folder
        for (const DiscoveredStem& item : discovered) {
            if (matched_stems.count(item.stem) > 0u) {
                continue;
            }
            // v_knife_r.mdl is the right-handed copy of v_knife.mdl, not another weapon
            if (item.stem.size() > 2u && item.stem.compare(item.stem.size() - 2u, 2u, "_r") == 0 &&
                matched_stems.count(item.stem.substr(0u, item.stem.size() - 2u)) > 0u) {
                continue;
            }
            // Skip known non-weapon hand/shield helper viewmodels
            if (contains_any(item.stem, {"shield", "hands", "sleeve"})) {
                continue;
            }
            DynamicWeaponDef custom = synthesize_generic_weapon(
                static_cast<u32>(result.size()),
                item.stem,
                item.v_mdl_path,
                norm_wavs,
                wav_paths,
                slot_buckets
            );
            result.push_back(std::move(custom));
        }

        return result;
    }

    // GenericGoldSrc (TFC, DoD, Opposing Force, Blue Shift, Sven Co-op, custom mods) or HalfLife
    result.reserve(discovered.size());
    for (const DiscoveredStem& item : discovered) {
        if (contains_any(item.stem, {"hands", "sleeve"})) {
            continue;
        }
        DynamicWeaponDef def = synthesize_generic_weapon(
            static_cast<u32>(result.size()),
            item.stem,
            item.v_mdl_path,
            norm_wavs,
            wav_paths,
            slot_buckets
        );
        result.push_back(std::move(def));
    }

    return result;
}

// =============================================================================
// ModArsenal Implementation
// =============================================================================

} // namespace gsr::world
