#include "gsr/world/mod_weapons.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace gsr::world {

namespace {

[[nodiscard]] bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::string to_lower_ascii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char ch : input) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        out.push_back(static_cast<char>(std::tolower(uch)));
    }
    return out;
}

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

std::vector<DynamicWeaponDef> build_cstrike_weapon_catalog() {
    std::vector<DynamicWeaponDef> catalog;
    catalog.reserve(29u);

    auto add = [&](DynamicWeaponDef def) {
        def.id = static_cast<u32>(catalog.size());
        catalog.push_back(std::move(def));
    };

    // -------------------------------------------------------------------------
    // Slot 3: Melee
    // -------------------------------------------------------------------------
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_knife";
        d.max_speed = 250.0f;
        d.display_name = "Knife";
        d.viewmodel_path = "models/v_knife.mdl";
        d.worldmodel_path = "models/w_knife.mdl";
        d.playermodel_path = "models/p_knife.mdl";
        d.fire_sound = "sound/weapons/knife_slash1.wav";
        d.draw_sound = "sound/weapons/knife_deploy1.wav";
        d.hit_sound = "sound/weapons/knife_hit1.wav";
        d.hud_slot = 3u;
        d.bucket_pos = 0u;
        d.price = 0;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.melee = true;
        d.automatic = true;
        d.clip_size = 0;
        d.max_reserve = 0;
        d.damage = 15.0f;
        d.armor_penetration = 0.85f;
        d.fire_interval = 0.40f;
        d.reload_time = 0.0f;
        d.base_spread = 0.0f;
        d.move_spread = 0.0f;
        d.air_spread = 0.0f;
        d.recoil_kick = 0.02f;
        d.range = 64.0f;
        d.alt_mode = WeaponAltMode::KnifeStab;
        add(std::move(d));
    }

    // -------------------------------------------------------------------------
    // Slot 2: Pistols
    // -------------------------------------------------------------------------
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_glock18";
        d.max_speed = 250.0f;
        d.display_name = "9x19mm Sidearm (Glock-18)";
        d.viewmodel_path = "models/v_glock18.mdl";
        d.worldmodel_path = "models/w_glock18.mdl";
        d.playermodel_path = "models/p_glock18.mdl";
        d.fire_sound = "sound/weapons/glock18-2.wav";
        d.reload_sound = "sound/weapons/clipin1.wav";
        d.draw_sound = "sound/weapons/slideback1.wav";
        d.hud_slot = 2u;
        d.bucket_pos = 0u;
        d.price = 400;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = false;
        d.clip_size = 20;
        d.max_reserve = 120;
        d.damage = 25.0f;
        d.armor_penetration = 0.525f;
        d.fire_interval = 0.15f;
        d.reload_time = 2.2f;
        d.base_spread = 0.014f;
        d.move_spread = 0.032f;
        d.air_spread = 0.095f;
        d.recoil_kick = 0.022f;
        d.range = 4096.0f;
        d.alt_mode = WeaponAltMode::BurstToggle;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_usp";
        d.max_speed = 250.0f;
        d.display_name = "K&M .45 Tactical (USP)";
        d.viewmodel_path = "models/v_usp.mdl";
        d.worldmodel_path = "models/w_usp.mdl";
        d.playermodel_path = "models/p_usp.mdl";
        d.fire_sound = "sound/weapons/usp_unsil-1.wav";
        d.fire_silenced_sound = "sound/weapons/usp1.wav";
        d.reload_sound = "sound/weapons/usp_clipin.wav";
        d.draw_sound = "sound/weapons/usp_slideback.wav";
        d.hud_slot = 2u;
        d.bucket_pos = 1u;
        d.price = 500;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = false;
        d.clip_size = 12;
        d.max_reserve = 100;
        d.damage = 34.0f;
        d.armor_penetration = 0.505f;
        d.fire_interval = 0.15f;
        d.reload_time = 2.7f;
        d.base_spread = 0.011f;
        d.move_spread = 0.032f;
        d.air_spread = 0.10f;
        d.recoil_kick = 0.026f;
        d.range = 4096.0f;
        d.alt_mode = WeaponAltMode::SilencerToggle;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_p228";
        d.max_speed = 250.0f;
        d.display_name = "228 Compact (P228)";
        d.viewmodel_path = "models/v_p228.mdl";
        d.worldmodel_path = "models/w_p228.mdl";
        d.playermodel_path = "models/p_p228.mdl";
        d.fire_sound = "sound/weapons/p228-1.wav";
        d.reload_sound = "sound/weapons/p228_clipin.wav";
        d.draw_sound = "sound/weapons/p228_slidepull.wav";
        d.hud_slot = 2u;
        d.bucket_pos = 2u;
        d.price = 600;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = false;
        d.clip_size = 13;
        d.max_reserve = 52;
        d.damage = 32.0f;
        d.armor_penetration = 0.7765f;
        d.fire_interval = 0.15f;
        d.reload_time = 2.7f;
        d.base_spread = 0.012f;
        d.move_spread = 0.035f;
        d.air_spread = 0.10f;
        d.recoil_kick = 0.028f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_deagle";
        d.max_speed = 250.0f;
        d.display_name = "Night Hawk .50C (Desert Eagle)";
        d.viewmodel_path = "models/v_deagle.mdl";
        d.worldmodel_path = "models/w_deagle.mdl";
        d.playermodel_path = "models/p_deagle.mdl";
        d.fire_sound = "sound/weapons/deagle-1.wav";
        d.reload_sound = "sound/weapons/de_clipin.wav";
        d.draw_sound = "sound/weapons/de_deploy.wav";
        d.hud_slot = 2u;
        d.bucket_pos = 3u;
        d.price = 650;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = false;
        d.clip_size = 7;
        d.max_reserve = 35;
        d.damage = 54.0f;
        d.armor_penetration = 0.75f;
        d.fire_interval = 0.225f;
        d.reload_time = 2.2f;
        d.base_spread = 0.008f;
        d.move_spread = 0.048f;
        d.air_spread = 0.14f;
        d.recoil_kick = 0.055f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_fiveseven";
        d.max_speed = 250.0f;
        d.display_name = "ES Five-Seven";
        d.viewmodel_path = "models/v_fiveseven.mdl";
        d.worldmodel_path = "models/w_fiveseven.mdl";
        d.playermodel_path = "models/p_fiveseven.mdl";
        d.fire_sound = "sound/weapons/fiveseven-1.wav";
        d.reload_sound = "sound/weapons/fiveseven_clipin.wav";
        d.draw_sound = "sound/weapons/fiveseven_slidepull.wav";
        d.hud_slot = 2u;
        d.bucket_pos = 4u;
        d.price = 750;
        d.kill_reward = 300;
        d.team_mask = 2u; // CT only
        d.automatic = false;
        d.clip_size = 20;
        d.max_reserve = 100;
        d.damage = 20.0f;
        d.armor_penetration = 0.75f;
        d.fire_interval = 0.15f;
        d.reload_time = 3.1f;
        d.base_spread = 0.011f;
        d.move_spread = 0.030f;
        d.air_spread = 0.095f;
        d.recoil_kick = 0.022f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_elite";
        d.max_speed = 250.0f;
        d.display_name = ".40 Dual Elites";
        d.viewmodel_path = "models/v_elite.mdl";
        d.worldmodel_path = "models/w_elite.mdl";
        d.playermodel_path = "models/p_elite.mdl";
        d.fire_sound = "sound/weapons/elite_fire.wav";
        d.reload_sound = "sound/weapons/elite_reloadstart.wav";
        d.draw_sound = "sound/weapons/elite_deploy.wav";
        d.hud_slot = 2u;
        d.bucket_pos = 5u;
        d.price = 800;
        d.kill_reward = 300;
        d.team_mask = 1u; // T only
        d.automatic = false;
        d.clip_size = 30;
        d.max_reserve = 120;
        d.damage = 36.0f;
        d.armor_penetration = 0.525f;
        d.fire_interval = 0.12f;
        d.reload_time = 4.6f;
        d.base_spread = 0.016f;
        d.move_spread = 0.040f;
        d.air_spread = 0.11f;
        d.recoil_kick = 0.028f;
        d.range = 4096.0f;
        add(std::move(d));
    }

    // -------------------------------------------------------------------------
    // Slot 1: Primary (Shotguns, SMGs, Rifles, Snipers, Machine Gun)
    // -------------------------------------------------------------------------
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_m3";
        d.max_speed = 230.0f;
        d.display_name = "Leone 12 Gauge Super (M3)";
        d.viewmodel_path = "models/v_m3.mdl";
        d.worldmodel_path = "models/w_m3.mdl";
        d.playermodel_path = "models/p_m3.mdl";
        d.fire_sound = "sound/weapons/m3-1.wav";
        d.reload_sound = "sound/weapons/m3_insertshell.wav";
        d.draw_sound = "sound/weapons/m3_pump.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 0u;
        d.price = 1700;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = false;
        d.clip_size = 8;
        d.max_reserve = 32;
        d.pellets = 9;
        d.damage = 20.0f;
        d.armor_penetration = 0.50f;
        d.fire_interval = 0.875f;
        d.reload_time = 2.8f;
        d.base_spread = 0.0675f;
        d.move_spread = 0.025f;
        d.air_spread = 0.07f;
        d.recoil_kick = 0.085f;
        d.range = 2048.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_xm1014";
        d.max_speed = 240.0f;
        d.display_name = "Leone YG1265 Auto Shotgun (XM1014)";
        d.viewmodel_path = "models/v_xm1014.mdl";
        d.worldmodel_path = "models/w_xm1014.mdl";
        d.playermodel_path = "models/p_xm1014.mdl";
        d.fire_sound = "sound/weapons/xm1014-1.wav";
        d.reload_sound = "sound/weapons/m3_insertshell.wav";
        d.draw_sound = "sound/weapons/m3_pump.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 1u;
        d.price = 3000;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = true;
        d.clip_size = 7;
        d.max_reserve = 32;
        d.pellets = 6;
        d.damage = 20.0f;
        d.armor_penetration = 0.50f;
        d.fire_interval = 0.25f;
        d.reload_time = 2.8f;
        d.base_spread = 0.0725f;
        d.move_spread = 0.025f;
        d.air_spread = 0.07f;
        d.recoil_kick = 0.060f;
        d.range = 2048.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_tmp";
        d.max_speed = 250.0f;
        d.display_name = "Schmidt Machine Pistol (TMP)";
        d.viewmodel_path = "models/v_tmp.mdl";
        d.worldmodel_path = "models/w_tmp.mdl";
        d.playermodel_path = "models/p_tmp.mdl";
        d.fire_sound = "sound/weapons/tmp-1.wav";
        d.fire_silenced_sound = "sound/weapons/tmp-1.wav";
        d.reload_sound = "sound/weapons/mp5_clipin.wav";
        d.draw_sound = "sound/weapons/mp5_slideback.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 2u;
        d.price = 1250;
        d.kill_reward = 300;
        d.team_mask = 2u; // CT only
        d.automatic = true;
        d.clip_size = 30;
        d.max_reserve = 120;
        d.damage = 20.0f;
        d.armor_penetration = 0.50f;
        d.fire_interval = 0.07f;
        d.reload_time = 2.1f;
        d.base_spread = 0.018f;
        d.move_spread = 0.030f;
        d.air_spread = 0.085f;
        d.recoil_kick = 0.018f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_mac10";
        d.max_speed = 250.0f;
        d.display_name = "Ingram MAC-10";
        d.viewmodel_path = "models/v_mac10.mdl";
        d.worldmodel_path = "models/w_mac10.mdl";
        d.playermodel_path = "models/p_mac10.mdl";
        d.fire_sound = "sound/weapons/mac10-1.wav";
        d.reload_sound = "sound/weapons/mac10_clipin.wav";
        d.draw_sound = "sound/weapons/mac10_boltpull.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 3u;
        d.price = 1400;
        d.kill_reward = 300;
        d.team_mask = 1u; // T only
        d.automatic = true;
        d.clip_size = 30;
        d.max_reserve = 100;
        d.damage = 29.0f;
        d.armor_penetration = 0.475f;
        d.fire_interval = 0.07f;
        d.reload_time = 3.15f;
        d.base_spread = 0.022f;
        d.move_spread = 0.032f;
        d.air_spread = 0.09f;
        d.recoil_kick = 0.022f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_mp5navy";
        d.max_speed = 230.0f;
        d.display_name = "K&M Sub-Machine Gun (MP5)";
        d.viewmodel_path = "models/v_mp5.mdl";
        d.worldmodel_path = "models/w_mp5.mdl";
        d.playermodel_path = "models/p_mp5.mdl";
        d.fire_sound = "sound/weapons/mp5-1.wav";
        d.reload_sound = "sound/weapons/mp5_clipin.wav";
        d.draw_sound = "sound/weapons/mp5_slideback.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 4u;
        d.price = 1500;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = true;
        d.clip_size = 30;
        d.max_reserve = 120;
        d.damage = 26.0f;
        d.armor_penetration = 0.50f;
        d.fire_interval = 0.075f;
        d.reload_time = 2.6f;
        d.base_spread = 0.015f;
        d.move_spread = 0.028f;
        d.air_spread = 0.08f;
        d.recoil_kick = 0.020f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_ump45";
        d.max_speed = 250.0f;
        d.display_name = "K&M UMP45";
        d.viewmodel_path = "models/v_ump45.mdl";
        d.worldmodel_path = "models/w_ump45.mdl";
        d.playermodel_path = "models/p_ump45.mdl";
        d.fire_sound = "sound/weapons/ump45-1.wav";
        d.reload_sound = "sound/weapons/ump45_clipin.wav";
        d.draw_sound = "sound/weapons/ump45_boltslap.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 5u;
        d.price = 1700;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = true;
        d.clip_size = 25;
        d.max_reserve = 100;
        d.damage = 30.0f;
        d.armor_penetration = 0.50f;
        d.fire_interval = 0.105f;
        d.reload_time = 3.5f;
        d.base_spread = 0.016f;
        d.move_spread = 0.032f;
        d.air_spread = 0.09f;
        d.recoil_kick = 0.025f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_p90";
        d.max_speed = 245.0f;
        d.display_name = "ES C90 (P90)";
        d.viewmodel_path = "models/v_p90.mdl";
        d.worldmodel_path = "models/w_p90.mdl";
        d.playermodel_path = "models/p_p90.mdl";
        d.fire_sound = "sound/weapons/p90-1.wav";
        d.reload_sound = "sound/weapons/p90_clipin.wav";
        d.draw_sound = "sound/weapons/p90_boltpull.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 6u;
        d.price = 2350;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = true;
        d.clip_size = 50;
        d.max_reserve = 100;
        d.damage = 21.0f;
        d.armor_penetration = 0.75f;
        d.fire_interval = 0.066f;
        d.reload_time = 3.4f;
        d.base_spread = 0.018f;
        d.move_spread = 0.030f;
        d.air_spread = 0.085f;
        d.recoil_kick = 0.019f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_famas";
        d.max_speed = 240.0f;
        d.display_name = "Clarion 5.56 (FAMAS)";
        d.viewmodel_path = "models/v_famas.mdl";
        d.worldmodel_path = "models/w_famas.mdl";
        d.playermodel_path = "models/p_famas.mdl";
        d.fire_sound = "sound/weapons/famas-1.wav";
        d.reload_sound = "sound/weapons/famas_clipin.wav";
        d.draw_sound = "sound/weapons/famas_forearm.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 7u;
        d.price = 2250;
        d.kill_reward = 300;
        d.team_mask = 2u; // CT only
        d.automatic = true;
        d.clip_size = 25;
        d.max_reserve = 90;
        d.damage = 30.0f;
        d.armor_penetration = 0.70f;
        d.fire_interval = 0.0825f;
        d.reload_time = 3.3f;
        d.base_spread = 0.012f;
        d.move_spread = 0.048f;
        d.air_spread = 0.13f;
        d.recoil_kick = 0.029f;
        d.range = 4096.0f;
        d.alt_mode = WeaponAltMode::BurstToggle;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_galil";
        d.max_speed = 240.0f;
        d.display_name = "IDF Defender (Galil)";
        d.viewmodel_path = "models/v_galil.mdl";
        d.worldmodel_path = "models/w_galil.mdl";
        d.playermodel_path = "models/p_galil.mdl";
        d.fire_sound = "sound/weapons/galil-1.wav";
        d.reload_sound = "sound/weapons/galil_clipin.wav";
        d.draw_sound = "sound/weapons/galil_boltpull.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 8u;
        d.price = 2000;
        d.kill_reward = 300;
        d.team_mask = 1u; // T only
        d.automatic = true;
        d.clip_size = 35;
        d.max_reserve = 90;
        d.damage = 30.0f;
        d.armor_penetration = 0.775f;
        d.fire_interval = 0.0875f;
        d.reload_time = 2.45f;
        d.base_spread = 0.013f;
        d.move_spread = 0.050f;
        d.air_spread = 0.13f;
        d.recoil_kick = 0.030f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_ak47";
        d.max_speed = 221.0f;
        d.display_name = "CV-47 / AK-47";
        d.viewmodel_path = "models/v_ak47.mdl";
        d.worldmodel_path = "models/w_ak47.mdl";
        d.playermodel_path = "models/p_ak47.mdl";
        d.fire_sound = "sound/weapons/ak47-1.wav";
        d.reload_sound = "sound/weapons/ak47_clipin.wav";
        d.draw_sound = "sound/weapons/ak47_boltpull.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 9u;
        d.price = 2500;
        d.kill_reward = 300;
        d.team_mask = 1u; // T only
        d.automatic = true;
        d.clip_size = 30;
        d.max_reserve = 90;
        d.damage = 36.0f;
        d.armor_penetration = 0.775f;
        d.fire_interval = 0.0955f;
        d.reload_time = 2.45f;
        d.base_spread = 0.009f;
        d.move_spread = 0.055f;
        d.air_spread = 0.145f;
        d.recoil_kick = 0.036f;
        d.range = 4096.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_m4a1";
        d.max_speed = 230.0f;
        d.display_name = "Maverick M4A1 Carbine";
        d.viewmodel_path = "models/v_m4a1.mdl";
        d.worldmodel_path = "models/w_m4a1.mdl";
        d.playermodel_path = "models/p_m4a1.mdl";
        d.fire_sound = "sound/weapons/m4a1_unsil-1.wav";
        d.fire_silenced_sound = "sound/weapons/m4a1-1.wav";
        d.reload_sound = "sound/weapons/m4a1_clipin.wav";
        d.draw_sound = "sound/weapons/m4a1_boltpull.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 10u;
        d.price = 3100;
        d.kill_reward = 300;
        d.team_mask = 2u; // CT only
        d.automatic = true;
        d.clip_size = 30;
        d.max_reserve = 90;
        d.damage = 32.0f;
        d.armor_penetration = 0.70f;
        d.fire_interval = 0.0875f;
        d.reload_time = 3.05f;
        d.base_spread = 0.0085f;
        d.move_spread = 0.048f;
        d.air_spread = 0.135f;
        d.recoil_kick = 0.030f;
        d.range = 4096.0f;
        d.alt_mode = WeaponAltMode::SilencerToggle;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_aug";
        d.max_speed = 240.0f;
        d.display_name = "Bullpup (AUG)";
        d.viewmodel_path = "models/v_aug.mdl";
        d.worldmodel_path = "models/w_aug.mdl";
        d.playermodel_path = "models/p_aug.mdl";
        d.fire_sound = "sound/weapons/aug-1.wav";
        d.reload_sound = "sound/weapons/aug_clipin.wav";
        d.draw_sound = "sound/weapons/aug_boltpull.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 11u;
        d.price = 3500;
        d.kill_reward = 300;
        d.team_mask = 2u; // CT only
        d.automatic = true;
        d.clip_size = 30;
        d.max_reserve = 90;
        d.damage = 32.0f;
        d.armor_penetration = 0.70f;
        d.fire_interval = 0.0825f;
        d.reload_time = 3.3f;
        d.base_spread = 0.0085f;
        d.move_spread = 0.050f;
        d.air_spread = 0.135f;
        d.recoil_kick = 0.030f;
        d.range = 4096.0f;
        d.alt_mode = WeaponAltMode::SingleZoom;
        d.zoom_fov_1 = 55.0f;
        d.zoom_fov_2 = 55.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_sg552";
        d.max_speed = 235.0f;
        d.display_name = "Krieg 552 (SG552)";
        d.viewmodel_path = "models/v_sg552.mdl";
        d.worldmodel_path = "models/w_sg552.mdl";
        d.playermodel_path = "models/p_sg552.mdl";
        d.fire_sound = "sound/weapons/sg552-1.wav";
        d.reload_sound = "sound/weapons/sg552_clipin.wav";
        d.draw_sound = "sound/weapons/sg552_boltpull.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 12u;
        d.price = 3500;
        d.kill_reward = 300;
        d.team_mask = 1u; // T only
        d.automatic = true;
        d.clip_size = 30;
        d.max_reserve = 90;
        d.damage = 33.0f;
        d.armor_penetration = 0.70f;
        d.fire_interval = 0.0825f;
        d.reload_time = 3.0f;
        d.base_spread = 0.0085f;
        d.move_spread = 0.050f;
        d.air_spread = 0.135f;
        d.recoil_kick = 0.031f;
        d.range = 4096.0f;
        d.alt_mode = WeaponAltMode::SingleZoom;
        d.zoom_fov_1 = 55.0f;
        d.zoom_fov_2 = 55.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_scout";
        d.max_speed = 260.0f;
        d.display_name = "Schmidt Scout";
        d.viewmodel_path = "models/v_scout.mdl";
        d.worldmodel_path = "models/w_scout.mdl";
        d.playermodel_path = "models/p_scout.mdl";
        d.fire_sound = "sound/weapons/scout_fire-1.wav";
        d.reload_sound = "sound/weapons/scout_clipin.wav";
        d.draw_sound = "sound/weapons/scout_bolt.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 13u;
        d.price = 2750;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = false;
        d.clip_size = 10;
        d.max_reserve = 90;
        d.damage = 75.0f;
        d.armor_penetration = 0.85f;
        d.fire_interval = 1.25f;
        d.reload_time = 2.0f;
        d.base_spread = 0.002f;
        d.move_spread = 0.045f;
        d.air_spread = 0.05f;
        d.recoil_kick = 0.065f;
        d.range = 8192.0f;
        d.alt_mode = WeaponAltMode::DualZoom;
        d.zoom_fov_1 = 40.0f;
        d.zoom_fov_2 = 15.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_awp";
        d.max_speed = 210.0f;
        d.display_name = "Magnum Sniper Rifle (AWP)";
        d.viewmodel_path = "models/v_awp.mdl";
        d.worldmodel_path = "models/w_awp.mdl";
        d.playermodel_path = "models/p_awp.mdl";
        d.fire_sound = "sound/weapons/awp1.wav";
        d.reload_sound = "sound/weapons/awp_clipin.wav";
        d.draw_sound = "sound/weapons/boltup.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 14u;
        d.price = 4750;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = false;
        d.clip_size = 10;
        d.max_reserve = 30;
        d.damage = 115.0f;
        d.armor_penetration = 0.975f;
        d.fire_interval = 1.45f;
        d.reload_time = 2.9f;
        d.base_spread = 0.001f;
        d.move_spread = 0.095f;
        d.air_spread = 0.22f;
        d.recoil_kick = 0.095f;
        d.range = 8192.0f;
        d.alt_mode = WeaponAltMode::DualZoom;
        d.zoom_fov_1 = 40.0f;
        d.zoom_fov_2 = 15.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_g3sg1";
        d.max_speed = 210.0f;
        d.display_name = "D3/AU-1 (G3SG1)";
        d.viewmodel_path = "models/v_g3sg1.mdl";
        d.worldmodel_path = "models/w_g3sg1.mdl";
        d.playermodel_path = "models/p_g3sg1.mdl";
        d.fire_sound = "sound/weapons/g3sg1-1.wav";
        d.reload_sound = "sound/weapons/g3sg1_clipin.wav";
        d.draw_sound = "sound/weapons/g3sg1_slide.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 15u;
        d.price = 5000;
        d.kill_reward = 300;
        d.team_mask = 1u; // T only
        d.automatic = true;
        d.clip_size = 20;
        d.max_reserve = 90;
        d.damage = 80.0f;
        d.armor_penetration = 0.825f;
        d.fire_interval = 0.25f;
        d.reload_time = 3.5f;
        d.base_spread = 0.003f;
        d.move_spread = 0.075f;
        d.air_spread = 0.18f;
        d.recoil_kick = 0.055f;
        d.range = 8192.0f;
        d.alt_mode = WeaponAltMode::DualZoom;
        d.zoom_fov_1 = 40.0f;
        d.zoom_fov_2 = 15.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_sg550";
        d.max_speed = 210.0f;
        d.display_name = "Krieg 550 Commando (SG550)";
        d.viewmodel_path = "models/v_sg550.mdl";
        d.worldmodel_path = "models/w_sg550.mdl";
        d.playermodel_path = "models/p_sg550.mdl";
        d.fire_sound = "sound/weapons/sg550-1.wav";
        d.reload_sound = "sound/weapons/sg550_clipin.wav";
        d.draw_sound = "sound/weapons/sg550_boltpull.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 16u;
        d.price = 4200;
        d.kill_reward = 300;
        d.team_mask = 2u; // CT only
        d.automatic = true;
        d.clip_size = 30;
        d.max_reserve = 90;
        d.damage = 70.0f;
        d.armor_penetration = 0.825f;
        d.fire_interval = 0.25f;
        d.reload_time = 3.35f;
        d.base_spread = 0.003f;
        d.move_spread = 0.070f;
        d.air_spread = 0.17f;
        d.recoil_kick = 0.050f;
        d.range = 8192.0f;
        d.alt_mode = WeaponAltMode::DualZoom;
        d.zoom_fov_1 = 40.0f;
        d.zoom_fov_2 = 15.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_m249";
        d.max_speed = 220.0f;
        d.display_name = "M249 Para";
        d.viewmodel_path = "models/v_m249.mdl";
        d.worldmodel_path = "models/w_m249.mdl";
        d.playermodel_path = "models/p_m249.mdl";
        d.fire_sound = "sound/weapons/m249-1.wav";
        d.reload_sound = "sound/weapons/m249_boxin.wav";
        d.draw_sound = "sound/weapons/m249_coverdown.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 17u;
        d.price = 5750;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.automatic = true;
        d.clip_size = 100;
        d.max_reserve = 200;
        d.damage = 32.0f;
        d.armor_penetration = 0.80f;
        d.fire_interval = 0.10f;
        d.reload_time = 4.7f;
        d.base_spread = 0.015f;
        d.move_spread = 0.065f;
        d.air_spread = 0.17f;
        d.recoil_kick = 0.038f;
        d.range = 4096.0f;
        add(std::move(d));
    }

    // -------------------------------------------------------------------------
    // Slot 4: Grenades
    // -------------------------------------------------------------------------
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_hegrenade";
        d.max_speed = 250.0f;
        d.display_name = "HE Grenade";
        d.viewmodel_path = "models/v_hegrenade.mdl";
        d.worldmodel_path = "models/w_hegrenade.mdl";
        d.playermodel_path = "models/p_hegrenade.mdl";
        d.fire_sound = "sound/weapons/pinpull.wav";
        d.hit_sound = "sound/weapons/explode3.wav";
        d.hud_slot = 4u;
        d.bucket_pos = 0u;
        d.price = 300;
        d.kill_reward = 300;
        d.team_mask = 3u;
        d.is_grenade = true;
        d.clip_size = 0;
        d.max_reserve = 1;
        d.damage = 98.0f;
        d.armor_penetration = 0.60f;
        d.fire_interval = 0.85f;
        d.reload_time = 0.0f;
        d.base_spread = 0.005f;
        d.move_spread = 0.015f;
        d.air_spread = 0.03f;
        d.recoil_kick = 0.03f;
        d.range = 1024.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_flashbang";
        d.max_speed = 250.0f;
        d.display_name = "Flashbang";
        d.viewmodel_path = "models/v_flashbang.mdl";
        d.worldmodel_path = "models/w_flashbang.mdl";
        d.playermodel_path = "models/p_flashbang.mdl";
        d.fire_sound = "sound/weapons/pinpull.wav";
        d.hit_sound = "sound/weapons/flashbang-1.wav";
        d.hud_slot = 4u;
        d.bucket_pos = 1u;
        d.price = 200;
        d.kill_reward = 0;
        d.team_mask = 3u;
        d.is_grenade = true;
        d.clip_size = 0;
        d.max_reserve = 2;
        d.damage = 0.0f;
        d.armor_penetration = 0.0f;
        d.fire_interval = 0.85f;
        d.reload_time = 0.0f;
        d.base_spread = 0.005f;
        d.move_spread = 0.015f;
        d.air_spread = 0.03f;
        d.recoil_kick = 0.03f;
        d.range = 1024.0f;
        add(std::move(d));
    }
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_smokegrenade";
        d.max_speed = 250.0f;
        d.display_name = "Smoke Grenade";
        d.viewmodel_path = "models/v_smokegrenade.mdl";
        d.worldmodel_path = "models/w_smokegrenade.mdl";
        d.playermodel_path = "models/p_smokegrenade.mdl";
        d.fire_sound = "sound/weapons/pinpull.wav";
        d.hit_sound = "sound/weapons/sg_explode.wav";
        d.hud_slot = 4u;
        d.bucket_pos = 2u;
        d.price = 300;
        d.kill_reward = 0;
        d.team_mask = 3u;
        d.is_grenade = true;
        d.clip_size = 0;
        d.max_reserve = 1;
        d.damage = 0.0f;
        d.armor_penetration = 0.0f;
        d.fire_interval = 0.85f;
        d.reload_time = 0.0f;
        d.base_spread = 0.005f;
        d.move_spread = 0.015f;
        d.air_spread = 0.03f;
        d.recoil_kick = 0.03f;
        d.range = 1024.0f;
        add(std::move(d));
    }
    // CT Tactical Shield (Equipment, $2200, occupies Primary slot so CT can pair with any Pistol)
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_shield";
        d.display_name = "TACTICAL SHIELD";
        d.viewmodel_path = "models/shield/v_shield_usp.mdl";
        d.worldmodel_path = "models/w_shield.mdl";
        d.playermodel_path = "models/shield/p_shield_usp.mdl";
        d.fire_sound = "sound/weapons/usp_unsil-1.wav";
        d.reload_sound = "sound/weapons/usp_clipin.wav";
        d.draw_sound = "sound/weapons/usp_slideback.wav";
        d.hud_slot = 1u;
        d.bucket_pos = 18u;
        d.price = 2200;
        d.kill_reward = 300;
        d.team_mask = 2u; // CT only
        d.automatic = false;
        d.clip_size = 12;
        d.max_reserve = 100;
        d.damage = 30.0f;
        d.armor_penetration = 0.50f;
        d.fire_interval = 0.19f;
        d.reload_time = 2.5f;
        d.base_spread = 0.014f;
        d.move_spread = 0.028f;
        d.air_spread = 0.075f;
        d.recoil_kick = 0.012f;
        d.range = 4096.0f;
        add(std::move(d));
    }

    // -------------------------------------------------------------------------
    // Slot 5: Objective
    // -------------------------------------------------------------------------
    {
        DynamicWeaponDef d{};
        d.classname = "weapon_c4";
        d.max_speed = 250.0f;
        d.display_name = "C4 Explosive";
        d.viewmodel_path = "models/v_c4.mdl";
        d.worldmodel_path = "models/w_c4.mdl";
        d.playermodel_path = "models/p_c4.mdl";
        d.fire_sound = "sound/weapons/c4_plant.wav";
        d.draw_sound = "sound/weapons/c4_beep1.wav";
        d.hud_slot = 5u;
        d.bucket_pos = 0u;
        d.price = 0;
        d.kill_reward = 0;
        d.team_mask = 1u; // T only
        d.is_c4 = true;
        d.clip_size = 0;
        d.max_reserve = 1;
        d.damage = 0.0f;
        d.armor_penetration = 0.0f;
        d.fire_interval = 1.0f;
        d.reload_time = 0.0f;
        d.base_spread = 0.0f;
        d.move_spread = 0.0f;
        d.air_spread = 0.0f;
        d.recoil_kick = 0.0f;
        d.range = 64.0f;
        add(std::move(d));
    }

    return catalog;
}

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

void ModArsenal::configure(ModProfile profile, std::vector<DynamicWeaponDef> catalog) {
    profile_ = profile;
    catalog_ = std::move(catalog);
    for (std::size_t i = 0; i < catalog_.size(); ++i) {
        catalog_[i].id = static_cast<u32>(i);
    }
    slots_.assign(catalog_.size(), ModWeaponSlotState{});
    active_index_ = kInvalidIndex;
    last_active_index_ = kInvalidIndex;
    fire_cooldown_ = 0.0f;
    reload_timer_ = 0.0f;
    silencer_timer_ = 0.0f;
    silencer_target_state_ = false;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    anim_time_ = 0.0f;
    anim_state_ = ModAnimState::Idle;
    zoom_stage_ = 0u;
    burst_remaining_ = 0;
    burst_timer_ = 0.0f;
    crosshair_gap_ = 6.0f;
    money_ = kStartMoney;
    prev_fire_ = false;
    prev_alt_fire_ = false;
}

void ModArsenal::reset_loadout(u8 team) {
    slots_.assign(catalog_.size(), ModWeaponSlotState{});
    active_index_ = kInvalidIndex;
    last_active_index_ = kInvalidIndex;
    fire_cooldown_ = 0.0f;
    reload_timer_ = 0.0f;
    silencer_timer_ = 0.0f;
    silencer_target_state_ = false;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    anim_time_ = 0.0f;
    anim_state_ = ModAnimState::Draw;
    zoom_stage_ = 0u;
    burst_remaining_ = 0;
    burst_timer_ = 0.0f;
    crosshair_gap_ = 6.0f;
    prev_fire_ = false;
    prev_alt_fire_ = false;

    if (catalog_.empty()) {
        return;
    }

    if (profile_ == ModProfile::CounterStrike) {
        money_ = kStartMoney;
        (void)give_weapon("weapon_knife", false);
        const std::string_view pistol = (team == 1u) ? "weapon_glock18" : "weapon_usp";
        if (!give_weapon(pistol, true)) {
            if (!give_weapon("weapon_knife", true)) {
                slots_[0].owned = true;
                slots_[0].clip = catalog_[0].clip_size;
                slots_[0].reserve = catalog_[0].max_reserve;
                active_index_ = 0u;
            }
        }
        return;
    }

    // GenericGoldSrc / HalfLife: grant all discovered weapons
    u32 preferred = kInvalidIndex;
    for (std::size_t i = 0; i < catalog_.size(); ++i) {
        const DynamicWeaponDef& def = catalog_[i];
        slots_[i].owned = true;
        slots_[i].clip = def.clip_size;
        slots_[i].reserve = def.max_reserve;
        if (preferred == kInvalidIndex && !def.melee && !def.is_c4) {
            preferred = static_cast<u32>(i);
        }
    }
    active_index_ = (preferred != kInvalidIndex) ? preferred : 0u;
}

u32 ModArsenal::find_by_classname(std::string_view classname) const noexcept {
    for (std::size_t i = 0; i < catalog_.size(); ++i) {
        if (iequals_ascii(catalog_[i].classname, classname)) {
            return static_cast<u32>(i);
        }
    }
    return kInvalidIndex;
}

bool ModArsenal::give_weapon(std::string_view classname, bool select_now) {
    const u32 idx = find_by_classname(classname);
    if (idx == kInvalidIndex || idx >= slots_.size()) {
        return false;
    }

    const DynamicWeaponDef& def = catalog_[idx];
    ModWeaponSlotState& slot = slots_[idx];
    slot.owned = true;

    if (def.is_grenade || def.is_c4) {
        slot.clip = 0;
        slot.reserve = std::min(def.max_reserve, std::max(1, slot.reserve + 1));
    } else if (def.melee) {
        slot.clip = 0;
        slot.reserve = 0;
    } else {
        slot.clip = def.clip_size;
        slot.reserve = def.max_reserve;
    }

    if (select_now || active_index_ == kInvalidIndex) {
        (void)select_by_index(idx);
    }
    return true;
}

bool ModArsenal::give_weapon_with_ammo(
    std::string_view classname,
    i32 clip,
    i32 reserve,
    bool auto_select
) {
    const u32 idx = find_by_classname(classname);
    if (idx == kInvalidIndex || idx >= slots_.size()) {
        return false;
    }

    const DynamicWeaponDef& def = catalog_[idx];
    ModWeaponSlotState& slot = slots_[idx];
    slot.owned = true;

    if (def.is_grenade || def.is_c4) {
        slot.clip = 0;
        const int max_r = std::max(1, def.max_reserve);
        slot.reserve = std::clamp(static_cast<int>(reserve), def.is_c4 ? 1 : 0, max_r);
    } else if (def.melee) {
        slot.clip = 0;
        slot.reserve = 0;
    } else {
        slot.clip = std::clamp(static_cast<int>(clip), 0, std::max(0, def.clip_size));
        slot.reserve = std::clamp(static_cast<int>(reserve), 0, std::max(0, def.max_reserve));
    }

    if (auto_select || active_index_ == kInvalidIndex) {
        (void)select_by_index(idx);
    }
    return true;
}

bool ModArsenal::select_by_index(u32 idx) {
    if (idx >= slots_.size() || !slots_[idx].owned) {
        return false;
    }
    if (active_index_ == idx) {
        return true;
    }
    if (active_index_ < slots_.size() && slots_[active_index_].owned) {
        last_active_index_ = active_index_;
    }
    active_index_ = idx;
    reload_timer_ = 0.0f;
    silencer_timer_ = 0.0f;
    fire_cooldown_ = 0.25f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    anim_state_ = ModAnimState::Draw;
    anim_time_ = 0.0f;
    zoom_stage_ = 0u;
    burst_remaining_ = 0;
    burst_timer_ = 0.0f;
    return true;
}

bool ModArsenal::select_slot(u8 hud_slot) {
    if (hud_slot < 1u || hud_slot > 5u || catalog_.empty()) {
        return false;
    }
    std::vector<u32> candidates;
    for (std::size_t i = 0; i < catalog_.size(); ++i) {
        if (slots_[i].owned && catalog_[i].hud_slot == hud_slot) {
            candidates.push_back(static_cast<u32>(i));
        }
    }
    if (candidates.empty()) {
        return false;
    }

    // If active weapon is already in this HUD slot, cycle to the next owned weapon in that slot
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (candidates[i] == active_index_) {
            const u32 next = candidates[(i + 1u) % candidates.size()];
            return select_by_index(next);
        }
    }
    return select_by_index(candidates[0]);
}

void ModArsenal::cycle_weapon(int dir) {
    if (catalog_.empty()) {
        return;
    }
    const int count = static_cast<int>(catalog_.size());
    int cur = (active_index_ < catalog_.size()) ? static_cast<int>(active_index_) : 0;
    const int step_dir = (dir >= 0) ? 1 : -1;
    for (int i = 0; i < count; ++i) {
        cur = (cur + step_dir + count) % count;
        if (slots_[static_cast<std::size_t>(cur)].owned) {
            (void)select_by_index(static_cast<u32>(cur));
            return;
        }
    }
}

bool ModArsenal::select_last_weapon() {
    if (last_active_index_ < slots_.size() &&
        slots_[last_active_index_].owned &&
        last_active_index_ != active_index_) {
        return select_by_index(last_active_index_);
    }
    return false;
}

bool ModArsenal::remove_weapon(std::string_view classname) {
    const u32 idx = find_by_classname(classname);
    if (idx == kInvalidIndex || !slots_[idx].owned) {
        return false;
    }
    slots_[idx].owned = false;
    slots_[idx].clip = 0;
    slots_[idx].reserve = 0;
    if (active_index_ == idx) {
        reload_timer_ = 0.0f;
        silencer_timer_ = 0.0f;
        burst_remaining_ = 0;
        burst_timer_ = 0.0f;
        fire_cooldown_ = 0.0f;
        zoom_stage_ = 0u;
        active_index_ = kInvalidIndex;
        // Prefer primary (slot 1), then pistol (slot 2), then knife (slot 3), then any owned
        for (u8 pref_slot : {u8{1}, u8{2}, u8{3}, u8{4}, u8{5}}) {
            for (u32 i = 0; i < catalog_.size(); ++i) {
                if (slots_[i].owned && catalog_[i].hud_slot == pref_slot) {
                    active_index_ = i;
                    anim_state_ = ModAnimState::Draw;
                    anim_time_ = 0.0f;
                    zoom_stage_ = 0u;
                    return true;
                }
            }
        }
    }
    return true;
}

bool ModArsenal::drop_active() {
    if (active_index_ >= catalog_.size() || active_index_ >= slots_.size() || !slots_[active_index_].owned) {
        return false;
    }
    const DynamicWeaponDef& def = catalog_[active_index_];
    // In CS 1.6 you cannot drop the Knife or Grenades (Primary, Pistol, and C4 can be dropped)
    if (def.melee || def.is_grenade) {
        return false;
    }

    const u32 dropped_idx = active_index_;
    slots_[dropped_idx].owned = false;
    slots_[dropped_idx].clip = 0;
    slots_[dropped_idx].reserve = 0;
    slots_[dropped_idx].silenced = false;
    slots_[dropped_idx].burst_mode = false;
    if (last_active_index_ == dropped_idx) {
        last_active_index_ = kInvalidIndex;
    }

    // Auto-select best remaining weapon: Primary -> Pistol -> Knife -> any owned
    static constexpr std::array<u8, 5> kPrioritySlots = {1u, 2u, 3u, 4u, 5u};
    for (const u8 slot_num : kPrioritySlots) {
        for (std::size_t i = 0; i < catalog_.size(); ++i) {
            if (slots_[i].owned && catalog_[i].hud_slot == slot_num) {
                active_index_ = kInvalidIndex;
                return select_by_index(static_cast<u32>(i));
            }
        }
    }
    active_index_ = kInvalidIndex;
    return true;
}

f32 ModArsenal::compute_spread(
    const DynamicWeaponDef& def,
    const ModWeaponSlotState& slot,
    f32 move_speed_ups,
    bool on_ground
) const noexcept {
    const f32 speed_factor = std::clamp(move_speed_ups / 250.0f, 0.0f, 1.25f);
    f32 spread = def.base_spread
                 + speed_factor * def.move_spread
                 + (on_ground ? 0.0f : def.air_spread)
                 + recoil_kick_ * 0.45f;
    if (zoom_stage_ > 0u) {
        spread *= (zoom_stage_ == 2u) ? 0.15f : 0.30f;
    }
    if (slot.silenced) {
        spread *= 0.85f;
    }
    return std::max(0.0f, spread);
}

bool ModArsenal::step(
    bool fire_pressed,
    bool reload_pressed,
    bool alt_fire_pressed,
    f32 move_speed_ups,
    bool on_ground,
    f32 dt,
    ModFireEvent& out_fire,
    std::string& out_aux_sound
) {
    if (!std::isfinite(dt) || dt < 0.0f) {
        dt = 0.0f;
    }
    dt = std::clamp(dt, 0.0f, 0.05f);
    if (!std::isfinite(move_speed_ups) || move_speed_ups < 0.0f) {
        move_speed_ups = 0.0f;
    }

    out_aux_sound.clear();
    out_fire = ModFireEvent{};

    const bool fire_just_pressed = fire_pressed && !prev_fire_;
    const bool alt_just_pressed = alt_fire_pressed && !prev_alt_fire_;
    prev_fire_ = fire_pressed;
    prev_alt_fire_ = alt_fire_pressed;

    if (active_index_ >= catalog_.size() || !slots_[active_index_].owned) {
        return false;
    }

    const DynamicWeaponDef& def = catalog_[active_index_];
    ModWeaponSlotState& slot = slots_[active_index_];
    const bool uses_clip = (!def.melee && !def.is_grenade && !def.is_c4 && def.clip_size > 0);

    anim_time_ += dt;
    fire_cooldown_ = std::max(0.0f, fire_cooldown_ - dt);
    muzzle_flash_timer_ = std::max(0.0f, muzzle_flash_timer_ - dt);
    recoil_kick_ = std::max(0.0f, recoil_kick_ - dt * 0.30f);

    // Classic GoldSrc walk bobbing
    const f32 target_amp = (on_ground && move_speed_ups > 20.0f)
                               ? std::clamp(move_speed_ups / 260.0f, 0.0f, 1.0f)
                               : 0.0f;
    bob_amp_ += (target_amp - bob_amp_) * (1.0f - std::exp(-10.0f * dt));
    if (bob_amp_ > 0.01f) {
        bob_phase_ += dt * (7.5f + bob_amp_ * 3.5f);
    }

    if (def.is_c4) {
        if (anim_state_ == ModAnimState::Draw && fire_cooldown_ <= 0.0f && anim_time_ > 0.35f) {
            anim_state_ = ModAnimState::Idle;
            anim_time_ = 0.0f;
        }
        return false;
    }

    // Update dynamic CS crosshair gap in pixels
    const f32 live_spread = compute_spread(def, slot, move_speed_ups, on_ground);
    const f32 target_gap = std::clamp(4.0f + live_spread * 165.0f + recoil_kick_ * 65.0f, 4.0f, 36.0f);
    crosshair_gap_ += (target_gap - crosshair_gap_) * (1.0f - std::exp(-16.0f * dt));

    // 1. Silencer attach/detach transition
    if (silencer_timer_ > 0.0f) {
        silencer_timer_ -= dt;
        if (silencer_timer_ <= 0.0f) {
            silencer_timer_ = 0.0f;
            slot.silenced = silencer_target_state_;
            anim_state_ = ModAnimState::Idle;
            anim_time_ = 0.0f;
        }
        return false;
    }

    // 2. Reload completion
    if (reload_timer_ > 0.0f) {
        reload_timer_ -= dt;
        if (reload_timer_ <= 0.0f) {
            reload_timer_ = 0.0f;
            const int need = def.clip_size - slot.clip;
            const int take = std::min(need, slot.reserve);
            slot.clip += take;
            slot.reserve -= take;
            anim_state_ = ModAnimState::Idle;
            anim_time_ = 0.0f;
        }
        return false;
    }

    // 3. Pending 3-round burst follow-up shots (Glock-18 / FAMAS)
    if (burst_remaining_ > 0) {
        burst_timer_ -= dt;
        if (burst_timer_ <= 0.0f) {
            if (uses_clip && slot.clip > 0) {
                --slot.clip;
                --burst_remaining_;
                burst_timer_ = (burst_remaining_ > 0) ? 0.06f : 0.0f;
                if (burst_remaining_ == 0) {
                    fire_cooldown_ = 0.34f;
                }
                muzzle_flash_timer_ = 0.05f;
                recoil_kick_ = std::min(0.18f, recoil_kick_ + def.recoil_kick * 1.15f);
                anim_state_ = ModAnimState::Attack;
                anim_time_ = 0.0f;

                out_fire.weapon_id = def.id;
                out_fire.classname = def.classname;
                out_fire.melee = false;
                out_fire.is_alt_fire = false;
                out_fire.silenced = slot.silenced;
                out_fire.is_grenade = false;
                out_fire.pellets = def.pellets;
                out_fire.damage = def.damage;
                out_fire.armor_penetration = def.armor_penetration;
                out_fire.spread = compute_spread(def, slot, move_speed_ups, on_ground) * 1.25f;
                out_fire.range = def.range;
                out_fire.recoil_kick = def.recoil_kick * 1.15f;
                out_fire.fire_sound = def.fire_sound;
                out_fire.hit_sound = def.hit_sound;
                return true;
            }
            burst_remaining_ = 0;
            burst_timer_ = 0.0f;
        }
        return false;
    }

    // 4. Start manual reload or auto-reload on empty clip
    const bool wants_reload =
        (reload_pressed && fire_cooldown_ <= 0.0f) ||
        (uses_clip && fire_pressed && slot.clip == 0 && slot.reserve > 0 && fire_cooldown_ <= 0.0f);
    if (wants_reload && uses_clip && slot.clip < def.clip_size && slot.reserve > 0) {
        reload_timer_ = def.reload_time;
        zoom_stage_ = 0u;
        burst_remaining_ = 0;
        anim_state_ = ModAnimState::Reload;
        anim_time_ = 0.0f;
        out_aux_sound = def.reload_sound.empty() ? "sound/weapons/reload1.wav" : def.reload_sound;
        return false;
    }

    // 5. Return transient animations to idle once cooldown finishes
    if ((anim_state_ == ModAnimState::Attack ||
         anim_state_ == ModAnimState::AttackAlt ||
         anim_state_ == ModAnimState::Draw) &&
        fire_cooldown_ <= 0.0f && anim_time_ > 0.35f) {
        anim_state_ = ModAnimState::Idle;
        anim_time_ = 0.0f;
    }

    // 6. Alt-fire mode handling
    if (alt_just_pressed) {
        switch (def.alt_mode) {
            case WeaponAltMode::SilencerToggle: {
                if (fire_cooldown_ <= 0.0f) {
                    silencer_target_state_ = !slot.silenced;
                    silencer_timer_ = 1.4f;
                    zoom_stage_ = 0u;
                    anim_state_ = silencer_target_state_ ? ModAnimState::AddSilencer
                                                         : ModAnimState::DetachSilencer;
                    anim_time_ = 0.0f;
                    const std::string cls_low = to_lower_ascii(def.classname);
                    if (cls_low == "weapon_m4a1") {
                        out_aux_sound = silencer_target_state_ ? "sound/weapons/m4a1_silencer_on.wav"
                                                               : "sound/weapons/m4a1_silencer_off.wav";
                    } else {
                        out_aux_sound = silencer_target_state_ ? "sound/weapons/usp_silencer_on.wav"
                                                               : "sound/weapons/usp_silencer_off.wav";
                    }
                    return false;
                }
                break;
            }
            case WeaponAltMode::BurstToggle: {
                slot.burst_mode = !slot.burst_mode;
                out_aux_sound = "sound/weapons/dryfire_rifle.wav";
                return false;
            }
            case WeaponAltMode::SingleZoom: {
                if (fire_cooldown_ <= 0.0f) {
                    zoom_stage_ = (zoom_stage_ == 0u) ? 1u : 0u;
                    out_aux_sound = "sound/weapons/zoom.wav";
                    return false;
                }
                break;
            }
            case WeaponAltMode::DualZoom: {
                if (fire_cooldown_ <= 0.0f) {
                    zoom_stage_ = static_cast<u8>((zoom_stage_ + 1u) % 3u);
                    out_aux_sound = "sound/weapons/zoom.wav";
                    return false;
                }
                break;
            }
            case WeaponAltMode::KnifeStab: {
                if (fire_cooldown_ <= 0.0f) {
                    fire_cooldown_ = 1.10f;
                    recoil_kick_ = std::min(0.18f, recoil_kick_ + 0.045f);
                    anim_state_ = ModAnimState::AttackAlt;
                    anim_time_ = 0.0f;

                    out_fire.weapon_id = def.id;
                    out_fire.classname = def.classname;
                    out_fire.melee = true;
                    out_fire.is_alt_fire = true;
                    out_fire.silenced = false;
                    out_fire.is_grenade = false;
                    out_fire.pellets = 1;
                    out_fire.damage = 65.0f;
                    out_fire.armor_penetration = def.armor_penetration;
                    out_fire.spread = 0.0f;
                    out_fire.range = def.range;
                    out_fire.recoil_kick = 0.045f;
                    out_fire.fire_sound = def.fire_sound;
                    out_fire.hit_sound = "sound/weapons/knife_stab.wav";
                    return true;
                }
                break;
            }
            case WeaponAltMode::DoubleShot: {
                if (uses_clip && fire_cooldown_ <= 0.0f && slot.clip > 0) {
                    const int shells = std::min(2, slot.clip);
                    slot.clip -= shells;
                    fire_cooldown_ = def.fire_interval * (shells == 2 ? 1.65f : 1.0f);
                    muzzle_flash_timer_ = 0.08f;
                    recoil_kick_ = std::min(0.18f, recoil_kick_ + def.recoil_kick * 1.5f);
                    anim_state_ = ModAnimState::AttackAlt;
                    anim_time_ = 0.0f;

                    out_fire.weapon_id = def.id;
                    out_fire.classname = def.classname;
                    out_fire.melee = false;
                    out_fire.is_alt_fire = true;
                    out_fire.silenced = slot.silenced;
                    out_fire.is_grenade = false;
                    out_fire.pellets = def.pellets * shells;
                    out_fire.damage = def.damage;
                    out_fire.armor_penetration = def.armor_penetration;
                    out_fire.spread = compute_spread(def, slot, move_speed_ups, on_ground) * 1.35f;
                    out_fire.range = def.range;
                    out_fire.recoil_kick = def.recoil_kick * 1.5f;
                    out_fire.fire_sound = def.fire_sound;
                    out_fire.hit_sound = def.hit_sound;
                    return true;
                }
                break;
            }
            case WeaponAltMode::None:
            default:
                break;
        }
    }

    if (fire_cooldown_ > 0.0f) {
        return false;
    }

    // C4 does not fire hitscan shots
    if (def.is_c4) {
        return false;
    }

    // 7. Grenade throw
    if (def.is_grenade) {
        if (!fire_just_pressed || slot.reserve <= 0) {
            return false;
        }
        --slot.reserve;
        fire_cooldown_ = def.fire_interval;
        recoil_kick_ = std::min(0.18f, recoil_kick_ + def.recoil_kick);
        anim_state_ = ModAnimState::Attack;
        anim_time_ = 0.0f;

        out_fire.weapon_id = def.id;
        out_fire.classname = def.classname;
        out_fire.melee = false;
        out_fire.is_alt_fire = false;
        out_fire.silenced = false;
        out_fire.is_grenade = true;
        out_fire.pellets = 1;
        out_fire.damage = def.damage;
        out_fire.armor_penetration = def.armor_penetration;
        out_fire.spread = compute_spread(def, slot, move_speed_ups, on_ground);
        out_fire.range = def.range;
        out_fire.recoil_kick = def.recoil_kick;
        out_fire.fire_sound = def.fire_sound;
        out_fire.hit_sound = def.hit_sound;

        if (slot.reserve <= 0) {
            slot.owned = false;
            cycle_weapon(1);
        }
        return true;
    }

    // 8. Primary fire (melee, semi-auto, full-auto, or burst-mode)
    const bool burst_active = (def.alt_mode == WeaponAltMode::BurstToggle && slot.burst_mode);
    const bool trigger = (!burst_active && def.automatic) ? fire_pressed : fire_just_pressed;
    if (!trigger) {
        return false;
    }

    if (uses_clip && slot.clip <= 0) {
        if (fire_just_pressed) {
            out_aux_sound = "sound/weapons/dryfire_pistol.wav";
        }
        return false;
    }

    if (uses_clip) {
        --slot.clip;
        if (!slot.silenced) {
            muzzle_flash_timer_ = 0.055f;
        }
    }

    if (burst_active && uses_clip) {
        const int extra = std::min(2, slot.clip);
        burst_remaining_ = extra;
        burst_timer_ = (extra > 0) ? 0.06f : 0.0f;
        fire_cooldown_ = (extra > 0) ? 0.06f : 0.34f;
    } else {
        fire_cooldown_ = def.fire_interval;
    }

    const f32 effective_recoil = slot.silenced ? (def.recoil_kick * 0.85f) : def.recoil_kick;
    recoil_kick_ = std::min(0.18f, recoil_kick_ + effective_recoil);
    anim_state_ = ModAnimState::Attack;
    anim_time_ = 0.0f;

    out_fire.weapon_id = def.id;
    out_fire.classname = def.classname;
    out_fire.melee = def.melee;
    out_fire.is_alt_fire = false;
    out_fire.silenced = slot.silenced;
    out_fire.is_grenade = false;
    out_fire.pellets = def.pellets;
    out_fire.damage = slot.silenced ? (def.damage * 0.92f) : def.damage;
    out_fire.armor_penetration = def.armor_penetration;
    out_fire.spread = compute_spread(def, slot, move_speed_ups, on_ground);
    out_fire.range = def.range;
    out_fire.recoil_kick = effective_recoil;
    out_fire.fire_sound = (slot.silenced && !def.fire_silenced_sound.empty())
                              ? def.fire_silenced_sound
                              : def.fire_sound;
    out_fire.hit_sound = def.hit_sound;

    // Bolt-action snipers (AWP / Scout) unscope after firing
    if (def.alt_mode == WeaponAltMode::DualZoom && !def.automatic) {
        zoom_stage_ = 0u;
    }
    return true;
}

void ModArsenal::set_money(int amount) noexcept {
    money_ = std::clamp(amount, 0, kMaxMoney);
}

void ModArsenal::add_money(int delta) noexcept {
    const i64 next = static_cast<i64>(money_) + static_cast<i64>(delta);
    money_ = static_cast<int>(std::clamp<i64>(next, 0, kMaxMoney));
}

bool ModArsenal::buy_weapon(std::string_view classname, u8 team) {
    const u32 idx = find_by_classname(classname);
    if (idx == kInvalidIndex || idx >= catalog_.size()) {
        return false;
    }
    const DynamicWeaponDef& def = catalog_[idx];
    if (def.price <= 0) {
        return false;
    }
    if ((def.team_mask & team) == 0u) {
        return false;
    }
    if (money_ < def.price) {
        return false;
    }
    if (!def.is_grenade && slots_[idx].owned) {
        return false;
    }
    if (def.is_grenade && slots_[idx].owned && slots_[idx].reserve >= def.max_reserve) {
        return false;
    }

    // In CS 1.6, buying a new Primary (slot 1) or Pistol (slot 2) replaces the previous weapon in that slot
    if (profile_ == ModProfile::CounterStrike && (def.hud_slot == 1u || def.hud_slot == 2u)) {
        for (std::size_t i = 0; i < catalog_.size(); ++i) {
            if (static_cast<u32>(i) != idx && catalog_[i].hud_slot == def.hud_slot) {
                slots_[i].owned = false;
                slots_[i].clip = 0;
                slots_[i].reserve = 0;
                slots_[i].silenced = false;
                slots_[i].burst_mode = false;
            }
        }
    }

    if (!slots_[idx].owned) {
        slots_[idx].silenced = false;
        slots_[idx].burst_mode = false;
    }

    money_ -= def.price;
    return give_weapon(def.classname, true);
}

bool ModArsenal::refill_all_ammo() noexcept {
    const std::size_t n = std::min(catalog_.size(), slots_.size());
    bool refilled = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (slots_[i].owned && !catalog_[i].melee && !catalog_[i].is_c4 && !catalog_[i].is_grenade) {
            if (slots_[i].reserve < catalog_[i].max_reserve) {
                slots_[i].reserve = catalog_[i].max_reserve;
                refilled = true;
            }
        }
    }
    return refilled;
}

bool ModArsenal::refill_slot_ammo(u8 hud_slot) noexcept {
    const std::size_t n = std::min(catalog_.size(), slots_.size());
    bool refilled = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (slots_[i].owned && catalog_[i].hud_slot == hud_slot &&
            !catalog_[i].melee && !catalog_[i].is_c4 && !catalog_[i].is_grenade) {
            if (slots_[i].reserve < catalog_[i].max_reserve) {
                slots_[i].reserve = catalog_[i].max_reserve;
                refilled = true;
            }
        }
    }
    return refilled;
}

std::vector<const DynamicWeaponDef*> ModArsenal::buy_catalog(u8 team) const {
    std::vector<const DynamicWeaponDef*> out;
    out.reserve(catalog_.size());
    for (const DynamicWeaponDef& def : catalog_) {
        if (def.price > 0 && (def.team_mask & team) != 0u) {
            out.push_back(&def);
        }
    }
    return out;
}

const DynamicWeaponDef* ModArsenal::active_def() const noexcept {
    if (active_index_ >= catalog_.size()) {
        return nullptr;
    }
    return &catalog_[active_index_];
}

const ModWeaponSlotState* ModArsenal::active_slot_state() const noexcept {
    if (active_index_ >= slots_.size()) {
        return nullptr;
    }
    return &slots_[active_index_];
}

f32 ModArsenal::active_max_speed() const noexcept {
    if (active_index_ >= catalog_.size()) {
        return 250.0f;
    }
    const DynamicWeaponDef& def = catalog_[active_index_];
    if (zoom_stage_ > 0u) {
        if (def.alt_mode == WeaponAltMode::DualZoom) {
            return 150.0f;
        }
        if (def.alt_mode == WeaponAltMode::SingleZoom) {
            return std::min(def.max_speed, 200.0f);
        }
    }
    return def.max_speed;
}

f32 ModArsenal::zoom_fov() const noexcept {
    if (active_index_ >= catalog_.size() || zoom_stage_ == 0u) {
        return 90.0f;
    }
    const DynamicWeaponDef& def = catalog_[active_index_];
    if (def.alt_mode == WeaponAltMode::SingleZoom) {
        return def.zoom_fov_1;
    }
    if (def.alt_mode == WeaponAltMode::DualZoom) {
        return (zoom_stage_ == 1u) ? def.zoom_fov_1 : def.zoom_fov_2;
    }
    return 90.0f;
}

bool ModArsenal::is_silenced() const noexcept {
    return (active_index_ < slots_.size()) ? slots_[active_index_].silenced : false;
}

bool ModArsenal::is_burst_mode() const noexcept {
    return (active_index_ < slots_.size()) ? slots_[active_index_].burst_mode : false;
}

std::vector<u32> ModArsenal::owned_weapons() const {
    std::vector<u32> owned;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].owned) {
            owned.push_back(static_cast<u32>(i));
        }
    }
    return owned;
}

// =============================================================================
// CsRoundManager Implementation
// =============================================================================

CsRoundManager::CsRoundManager() {
    reset();
}

void CsRoundManager::configure(const CsRoundConfig& cfg) noexcept {
    set_freeze_time(cfg.freeze_time_s);
    set_round_time(cfg.round_time_s);
    set_c4_timer(cfg.c4_timer_s);
    if (std::isfinite(cfg.round_end_s) && cfg.round_end_s >= 0.5f) {
        config_.round_end_s = std::clamp(cfg.round_end_s, 0.5f, 15.0f);
    }
}

void CsRoundManager::set_freeze_time(f32 seconds) noexcept {
    if (std::isfinite(seconds)) {
        config_.freeze_time_s = std::clamp(seconds, 0.0f, 60.0f);
    }
}

void CsRoundManager::set_round_time(f32 seconds) noexcept {
    if (std::isfinite(seconds)) {
        config_.round_time_s = std::clamp(seconds, 15.0f, 540.0f);
    }
}

void CsRoundManager::set_c4_timer(f32 seconds) noexcept {
    if (std::isfinite(seconds)) {
        config_.c4_timer_s = std::clamp(seconds, 10.0f, 90.0f);
    }
}

void CsRoundManager::reset() {
    state_.phase = (config_.freeze_time_s > 0.0f) ? CsRoundPhase::FreezeTime : CsRoundPhase::Live;
    state_.round_number = 1;
    state_.ct_score = 0;
    state_.t_score = 0;
    state_.phase_timer_s = (state_.phase == CsRoundPhase::FreezeTime) ? config_.freeze_time_s : config_.round_time_s;
    state_.bomb_planted = false;
    state_.winner_banner.clear();
    ct_loss_streak_ = 0;
    t_loss_streak_ = 0;
    last_event_ = CsRoundStepEvent{};
}

void CsRoundManager::end_round(bool ct_won, std::string_view banner) {
    int ct_award = 0;
    int t_award = 0;
    if (ct_won) {
        ++state_.ct_score;
        ct_award = kWinMoneyAward;
        t_award = kLossBaseAward + kLossStreakStep * std::min(t_loss_streak_, kMaxLossStreak);
        ct_loss_streak_ = 0;
        t_loss_streak_ = std::min(t_loss_streak_ + 1, kMaxLossStreak);
    } else {
        ++state_.t_score;
        t_award = kWinMoneyAward;
        ct_award = kLossBaseAward + kLossStreakStep * std::min(ct_loss_streak_, kMaxLossStreak);
        t_loss_streak_ = 0;
        ct_loss_streak_ = std::min(ct_loss_streak_ + 1, kMaxLossStreak);
    }

    state_.phase = CsRoundPhase::RoundEnd;
    state_.phase_timer_s = config_.round_end_s;
    state_.bomb_planted = false;
    state_.winner_banner = std::string(banner);

    last_event_ = CsRoundStepEvent{};
    last_event_.phase_changed = true;
    last_event_.round_ended = true;
    last_event_.ct_won = ct_won;
    last_event_.ct_money_award = ct_award;
    last_event_.t_money_award = t_award;
    last_event_.banner = state_.winner_banner;
}

void CsRoundManager::start_next_round() {
    ++state_.round_number;
    state_.phase = (config_.freeze_time_s > 0.0f) ? CsRoundPhase::FreezeTime : CsRoundPhase::Live;
    state_.phase_timer_s = (state_.phase == CsRoundPhase::FreezeTime) ? config_.freeze_time_s : config_.round_time_s;
    state_.bomb_planted = false;
    state_.winner_banner.clear();

    last_event_ = CsRoundStepEvent{};
    last_event_.phase_changed = true;
    last_event_.new_round_started = true;
}

bool CsRoundManager::step(f32 dt, bool ct_alive, bool t_alive, bool is_hostage_map) {
    last_event_ = CsRoundStepEvent{};
    if (!std::isfinite(dt) || dt < 0.0f) {
        dt = 0.0f;
    }

    state_.phase_timer_s = std::max(0.0f, state_.phase_timer_s - dt);

    switch (state_.phase) {
        case CsRoundPhase::FreezeTime: {
            if (state_.phase_timer_s <= 0.0f) {
                state_.phase = CsRoundPhase::Live;
                state_.phase_timer_s = config_.round_time_s;
                state_.winner_banner.clear();
                last_event_.phase_changed = true;
                last_event_.freeze_ended = true;
                return true;
            }
            return false;
        }
        case CsRoundPhase::Live: {
            if (!t_alive) {
                end_round(true, "Counter-Terrorists Win!");
                return true;
            }
            if (!ct_alive) {
                end_round(false, "Terrorists Win!");
                return true;
            }
            if (state_.phase_timer_s <= 0.0f) {
                if (is_hostage_map) {
                    end_round(false, "Hostages Have Not Been Rescued!");
                } else {
                    end_round(true, "Counter-Terrorists Win! (Time Expired)");
                }
                return true;
            }
            return false;
        }
        case CsRoundPhase::BombPlanted: {
            if (!ct_alive) {
                end_round(false, "Terrorists Win!");
                return true;
            }
            if (state_.phase_timer_s <= 0.0f) {
                end_round(false, "Terrorists Win! (Target Bombed)");
                return true;
            }
            return false;
        }
        case CsRoundPhase::RoundEnd: {
            if (state_.phase_timer_s <= 0.0f) {
                start_next_round();
                return true;
            }
            return false;
        }
    }
    return false;
}

bool CsRoundManager::plant_bomb() {
    if (state_.phase != CsRoundPhase::Live || state_.bomb_planted) {
        return false;
    }
    state_.bomb_planted = true;
    state_.phase = CsRoundPhase::BombPlanted;
    state_.phase_timer_s = config_.c4_timer_s;
    state_.winner_banner = "The bomb has been planted!";
    return true;
}

bool CsRoundManager::defuse_bomb() {
    if (state_.phase != CsRoundPhase::BombPlanted || !state_.bomb_planted) {
        return false;
    }
    end_round(true, "Counter-Terrorists Win! (Bomb Defused)");
    return true;
}

bool CsRoundManager::force_round_end(bool ct_won, std::string_view banner) {
    if (state_.phase == CsRoundPhase::RoundEnd) {
        return false;
    }
    end_round(ct_won, banner);
    return true;
}

} // namespace gsr::world
