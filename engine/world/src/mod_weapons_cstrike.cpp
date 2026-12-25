#include "gsr/world/mod_weapons.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace gsr::world {

std::vector<DynamicWeaponDef> build_cstrike_weapon_catalog() {
    std::vector<DynamicWeaponDef> catalog;
    catalog.reserve(29u);

    auto populate_cs16_ballistics = [](DynamicWeaponDef& d) {
        if (d.melee || d.is_grenade || d.is_c4 || d.classname == "weapon_shield") {
            d.penetration_power = 0u;
            d.penetration_distance = 0.0f;
            d.crouch_spread_scale = 1.0f;
            return;
        }
        if (d.classname == "weapon_awp") {
            d.range_modifier = 0.99f;
        } else if (d.classname == "weapon_ak47" || d.classname == "weapon_g3sg1" ||
                   d.classname == "weapon_sg550" || d.classname == "weapon_scout" ||
                   d.classname == "weapon_aug" || d.classname == "weapon_sg552") {
            d.range_modifier = 0.98f;
        } else if (d.classname == "weapon_m4a1" || d.classname == "weapon_famas" ||
                   d.classname == "weapon_galil" || d.classname == "weapon_m249") {
            d.range_modifier = 0.97f;
        } else if (d.classname == "weapon_deagle") {
            d.range_modifier = 0.81f;
        } else if (d.classname == "weapon_m3" || d.classname == "weapon_xm1014") {
            d.range_modifier = 0.90f;
        } else if (d.hud_slot == 1u) {
            d.range_modifier = 0.84f;
        } else {
            d.range_modifier = 0.79f;
        }
        if (d.classname == "weapon_awp") {
            d.penetration_power = 3u;
            d.penetration_distance = 96.0f;
            d.crouch_spread_scale = 0.55f;
            d.kickback = {4.2f, 0.45f, 0.50f, 0.10f, 9.0f, 2.5f, 4u};
        } else if (d.classname == "weapon_ak47") {
            d.penetration_power = 2u;
            d.penetration_distance = 64.0f;
            d.crouch_spread_scale = 0.62f;
            d.kickback = {0.95f, 0.35f, 0.275f, 0.045f, 4.75f, 2.75f, 7u};
        } else if (d.classname == "weapon_m4a1") {
            d.penetration_power = 2u;
            d.penetration_distance = 56.0f;
            d.crouch_spread_scale = 0.60f;
            d.kickback = {0.65f, 0.30f, 0.225f, 0.035f, 3.75f, 2.25f, 7u};
        } else if (d.classname == "weapon_deagle") {
            d.penetration_power = 2u;
            d.penetration_distance = 64.0f;
            d.crouch_spread_scale = 0.55f;
            d.kickback = {2.25f, 0.35f, 0.45f, 0.08f, 6.0f, 2.2f, 4u};
        } else if (d.classname == "weapon_g3sg1" || d.classname == "weapon_sg550" || d.classname == "weapon_scout") {
            d.penetration_power = 2u;
            d.penetration_distance = 64.0f;
            d.crouch_spread_scale = 0.58f;
            d.kickback = {1.65f, 0.32f, 0.32f, 0.05f, 5.5f, 2.2f, 5u};
        } else if (d.classname == "weapon_aug" || d.classname == "weapon_sg552" ||
                   d.classname == "weapon_famas" || d.classname == "weapon_galil") {
            d.penetration_power = 2u;
            d.penetration_distance = 56.0f;
            d.crouch_spread_scale = 0.62f;
            d.kickback = {0.72f, 0.30f, 0.24f, 0.038f, 4.1f, 2.4f, 7u};
        } else if (d.classname == "weapon_m249") {
            d.penetration_power = 2u;
            d.penetration_distance = 64.0f;
            d.crouch_spread_scale = 0.58f;
            d.kickback = {0.90f, 0.38f, 0.28f, 0.055f, 5.2f, 3.1f, 6u};
        } else if (d.classname == "weapon_m3" || d.classname == "weapon_xm1014") {
            d.penetration_power = 0u;
            d.penetration_distance = 0.0f;
            d.crouch_spread_scale = 0.85f;
            d.kickback = {2.8f, 0.40f, 0.35f, 0.06f, 6.5f, 2.4f, 4u};
        } else if (d.hud_slot == 1u) {
            // SMGs (MP5, P90, UMP-45, MAC-10, TMP)
            d.penetration_power = 1u;
            d.penetration_distance = 36.0f;
            d.crouch_spread_scale = 0.68f;
            d.kickback = {0.42f, 0.22f, 0.16f, 0.028f, 3.1f, 1.85f, 8u};
        } else {
            // Sidearms (USP, Glock-18, P228, Five-SeveN, Dual Elites)
            d.penetration_power = 1u;
            d.penetration_distance = 32.0f;
            d.crouch_spread_scale = 0.60f;
            d.kickback = {0.55f, 0.20f, 0.20f, 0.03f, 3.2f, 1.6f, 5u};
        }
    };

    auto add = [&](DynamicWeaponDef def) {
        populate_cs16_ballistics(def);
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
        d.shell_reload = true;
        d.shell_insert_time = 0.45f;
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
        d.reload_sound = "sound/weapons/reload1.wav"; // v_xm1014 has no shell sound of its own
        d.draw_sound = "sound/weapons/m3_pump.wav";
        d.shell_reload = true;
        d.shell_insert_time = 0.30f;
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
        d.fire_sound = "sound/radio/ct_fireinhole.wav";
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
        d.fire_sound = "sound/radio/ct_fireinhole.wav";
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
        d.fire_sound = "sound/radio/ct_fireinhole.wav";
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

} // namespace gsr::world
