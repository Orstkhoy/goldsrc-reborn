#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/goldsrc_aux.hpp"
#include "gsr/formats/mdl10.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

f32 material_penetration_retention(char mat_char) noexcept {
    switch (mat_char) {
        case formats::kCharTexGlass:
        case formats::kCharTexWood:
        case formats::kCharTexVent:
            return 0.78f; // Low loss through glass panes, wooden crates/doors, and aluminum vents
        case formats::kCharTexDirt:
        case formats::kCharTexSnow:
        case formats::kCharTexSlosh:
        case formats::kCharTexFlesh:
            return 0.65f;
        case formats::kCharTexTile:
        case formats::kCharTexComputer:
        case formats::kCharTexConcrete:
            return 0.56f;
        case formats::kCharTexMetal:
        case formats::kCharTexGrate:
            return 0.45f; // High attenuation through heavy steel plates
        default:
            return 0.56f;
    }
}

const std::array<const char*, 4>& footstep_wavs_for_material(char mat_char) noexcept {
    static constexpr std::array<const char*, 4> kConcrete = {
        "player/pl_step1.wav", "player/pl_step2.wav", "player/pl_step3.wav", "player/pl_step4.wav"
    };
    static constexpr std::array<const char*, 4> kMetal = {
        "player/pl_metal1.wav", "player/pl_metal2.wav", "player/pl_metal3.wav", "player/pl_metal4.wav"
    };
    static constexpr std::array<const char*, 4> kDirt = {
        "player/pl_dirt1.wav", "player/pl_dirt2.wav", "player/pl_dirt3.wav", "player/pl_dirt4.wav"
    };
    static constexpr std::array<const char*, 4> kVent = {
        "player/pl_duct1.wav", "player/pl_duct2.wav", "player/pl_duct3.wav", "player/pl_duct4.wav"
    };
    static constexpr std::array<const char*, 4> kGrate = {
        "player/pl_grate1.wav", "player/pl_grate2.wav", "player/pl_grate3.wav", "player/pl_grate4.wav"
    };
    static constexpr std::array<const char*, 4> kTile = {
        "player/pl_tile1.wav", "player/pl_tile2.wav", "player/pl_tile3.wav", "player/pl_tile4.wav"
    };
    static constexpr std::array<const char*, 4> kSlosh = {
        "player/pl_slosh1.wav", "player/pl_slosh2.wav", "player/pl_slosh3.wav", "player/pl_slosh4.wav"
    };
    static constexpr std::array<const char*, 4> kWood = {
        "player/pl_wood1.wav", "player/pl_wood2.wav", "player/pl_wood3.wav", "player/pl_wood4.wav"
    };
    static constexpr std::array<const char*, 4> kSnow = {
        "player/pl_snow1.wav", "player/pl_snow2.wav", "player/pl_snow3.wav", "player/pl_snow4.wav"
    };

    switch (mat_char) {
        case formats::kCharTexMetal:
        case formats::kCharTexComputer:
            return kMetal;
        case formats::kCharTexDirt:
            return kDirt;
        case formats::kCharTexVent:
            return kVent;
        case formats::kCharTexGrate:
            return kGrate;
        case formats::kCharTexTile:
        case formats::kCharTexGlass:
            return kTile;
        case formats::kCharTexSlosh:
            return kSlosh;
        case formats::kCharTexWood:
            return kWood;
        case formats::kCharTexSnow:
            return kSnow;
        case formats::kCharTexConcrete:
        default:
            return kConcrete;
    }
}

bool is_knife_backstab(Vec3 attack_dir_g, f32 target_yaw_rad) noexcept {
    const f32 ax = attack_dir_g.x;
    const f32 ay = attack_dir_g.y;
    const f32 alen = std::sqrt(ax * ax + ay * ay);
    if (alen < 1e-4f) return false;
    const f32 nx = ax / alen;
    const f32 ny = ay / alen;
    const f32 tfx = std::cos(target_yaw_rad);
    const f32 tfy = std::sin(target_yaw_rad);
    // Attacker looking in the same forward hemisphere as the victim's facing direction = behind their back!
    return (nx * tfx + ny * tfy) > 0.30f;
}

} // namespace

void Engine::toggle_nightvision() {
    if (player_dead_ || !cs_has_nightvision_) {
        return;
    }
    cs_nightvision_on_ = !cs_nightvision_on_;
    const char* sfx = cs_nightvision_on_ ? "items/nvg_on.wav" : "items/nvg_off.wav";
    if (play_sound_auto({sfx, {}, false, 0.72f, cs_nightvision_on_ ? 1.05f : 0.92f}) == 0u) {
        (void)play_sound_auto({"buttons/button9.wav", {}, false, 0.55f, cs_nightvision_on_ ? 1.15f : 0.88f});
    }
}

void Engine::load_surface_materials() {
    surface_materials_.clear();

    auto try_parse_bytes = [&](const std::vector<u8>& bytes) {
        if (!bytes.empty()) {
            const std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            (void)surface_materials_.load_materials_txt(text);
        }
    };

    if (auto reg = read_registered_asset("sound/materials.txt"); reg.has_value()) {
        try_parse_bytes(*reg);
        return;
    }
    if (auto vfs_res = vfs_.read_file("sound/materials.txt"); vfs_res.ok()) {
        try_parse_bytes(vfs_res.value());
        return;
    }
    for (const auto& dir : active_asset_dirs_) {
        const auto cand = dir / "sound" / "materials.txt";
        std::error_code ec;
        if (std::filesystem::is_regular_file(cand, ec)) {
            std::ifstream ifs(cand, std::ios::binary);
            if (ifs) {
                std::ostringstream oss;
                oss << ifs.rdbuf();
                (void)surface_materials_.load_materials_txt(oss.str());
                return;
            }
        }
    }
}

char Engine::trace_ground_surface_material() const noexcept {
    if (player_.water_level() >= 1) {
        return formats::kCharTexSlosh;
    }
    const Vec3 org = player_.origin_goldsrc();
    const f32 half_h = player_.is_crouching() ? 18.0f : 36.0f;
    const Vec3 start_g{org.x, org.y, org.z - half_h + 8.0f};
    const Vec3 end_g{org.x, org.y, org.z - half_h - 32.0f};
    const std::string tex = collision_.trace_texture(start_g, end_g);
    return surface_materials_.classify(tex);
}

void Engine::play_material_footstep(char mat_char, f32 volume, f32 pitch) {
    const u32 idx = (++footstep_toggle_) & 3u;
    const auto& wavs = footstep_wavs_for_material(mat_char);
    if (play_sound_auto({wavs[idx], {}, false, volume, pitch}) == 0u && mat_char != formats::kCharTexConcrete) {
        const auto& fallback = footstep_wavs_for_material(formats::kCharTexConcrete);
        (void)play_sound_auto({fallback[idx], {}, false, volume, pitch});
    }
}

void Engine::step_player_hazards_and_footsteps(
    const physics::MoveEvents& ev,
    bool is_cs_mode,
    f32 dt
) {
    const bool footsteps_on = console_.get_bool("snd_footsteps", true);
    const char ground_mat = (footsteps_on && (ev.jumped || ev.landed || ev.footstep))
        ? trace_ground_surface_material()
        : formats::kCharTexConcrete;

    if (footsteps_on) {
        static constexpr const char* kLadderWavs[4] = {
            "player/pl_ladder1.wav", "player/pl_ladder2.wav", "player/pl_ladder3.wav", "player/pl_ladder4.wav"
        };
        static constexpr const char* kWadeWavs[4] = {
            "player/pl_wade1.wav", "player/pl_wade2.wav", "player/pl_wade3.wav", "player/pl_wade4.wav"
        };
        if (ev.jumped) {
            play_material_footstep(ground_mat, 0.42f, 1.04f);
        }
        if (ev.landed) {
            if (ev.land_speed > 580.0f) {
                play_sound_auto({((++footstep_toggle_) & 1u) ? "player/pl_fallpain1.wav" : "player/pl_fallpain3.wav", {}, false, 0.85f, 1.0f});
            } else {
                const f32 vol = std::clamp(ev.land_speed / 460.0f, 0.35f, 0.85f);
                play_material_footstep(ground_mat, vol, 0.92f);
            }
        }
        if (ev.entered_water || ev.exited_water) {
            play_sound_auto({ev.entered_water ? "player/pl_splash1.wav" : "player/pl_splash2.wav", {}, false, 0.72f, 1.0f});
        }
        if (ev.footstep) {
            const u32 p_bit = (footstep_toggle_ + 1u) & 1u;
            play_material_footstep(ground_mat, 0.48f, p_bit ? 0.98f : 1.03f);
        }
        if (ev.ladder_step) {
            const u32 idx = (++footstep_toggle_) & 3u;
            play_sound_auto({kLadderWavs[idx], {}, false, 0.54f, (idx & 1u) ? 0.97f : 1.04f});
        }
        if (ev.water_step) {
            const u32 idx = (++footstep_toggle_) & 3u;
            play_sound_auto({kWadeWavs[idx], {}, false, 0.52f, 1.0f});
        }
    }

    // Emit local player movement sounds into the AI hearing bus
    if (!cs_match_.bots().empty() && !player_.is_noclip() && !player_dead_) {
        const Vec3 p_g = player_.origin_goldsrc();
        const u8 snd_team = is_cs_mode ? cs_player_team_ : world::kCsTeamNone;
        const bool silent_move = player_.is_crouching() || player_.horizontal_speed_ups() < 150.0f;
        if (ev.landed) {
            const f32 rad = (ev.land_speed > 420.0f) ? 880.0f : 720.0f;
            cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
                p_g, 0, snd_team, ai::SoundKind::FootstepRun, rad, 0.0f
            });
        } else if (ev.entered_water || ev.exited_water) {
            cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
                p_g, 0, snd_team, ai::SoundKind::FootstepRun, 840.0f, 0.0f
            });
        } else if (ev.jumped) {
            cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
                p_g, 0, snd_team, ai::SoundKind::FootstepRun, 700.0f, 0.0f
            });
        } else if (ev.ladder_step && !player_.is_crouching()) {
            cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
                p_g, 0, snd_team, ai::SoundKind::FootstepRun, 680.0f, 0.0f
            });
        } else if ((ev.footstep || ev.water_step) && !silent_move) {
            cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
                p_g, 0, snd_team, ai::SoundKind::FootstepRun, ev.water_step ? 780.0f : 760.0f, 0.0f
            });
        }
    }

    if (player_.is_noclip() || player_dead_) {
        drown_timer_ = 0.0f;
        hazard_damage_timer_ = 0.0f;
        was_drowning_ = false;
        return;
    }

    // 1. Authentic GoldSrc PM_CheckFalling dry landing fall damage (> 580 ups)
    if (ev.landed && player_.water_level() == 0 && ev.fall_damage >= 1.0f) {
        apply_damage(ev.fall_damage, true);
    }

    // 2. Environmental Slime (`CONTENTS_SLIME`) & Lava (`CONTENTS_LAVA`) contact ticks
    const i32 wtype = player_.water_type();
    if (player_.water_level() >= 1 && (wtype == physics::kContentsSlime || wtype == physics::kContentsLava)) {
        hazard_damage_timer_ += dt;
        const f32 interval = (wtype == physics::kContentsLava) ? 0.20f : 0.50f;
        while (hazard_damage_timer_ >= interval && !player_dead_) {
            hazard_damage_timer_ -= interval;
            if (wtype == physics::kContentsLava) {
                apply_damage(15.0f, false);
                trigger_screen_flash(1.0f, 0.30f, 0.08f, 0.38f);
            } else {
                apply_damage(4.0f, false);
                trigger_screen_flash(0.20f, 0.88f, 0.18f, 0.28f);
            }
        }
    } else {
        hazard_damage_timer_ = 0.0f;
    }

    // 3. Underwater drowning (12s breath hold -> 5 HP every 2.0s + gasping recovery on surfacing)
    if (player_.water_level() >= 3) {
        drown_timer_ += dt;
        if (drown_timer_ >= 12.0f) {
            drown_timer_ = 10.0f;
            was_drowning_ = true;
            apply_damage(5.0f, true);
            trigger_screen_flash(0.12f, 0.35f, 0.85f, 0.32f);
            play_sound_auto({"player/pl_drown1.wav", {}, false, 0.82f, 1.0f});
        }
    } else {
        if (was_drowning_) {
            was_drowning_ = false;
            play_sound_auto({"player/pl_wade1.wav", {}, false, 0.72f, 1.12f});
        }
        drown_timer_ = 0.0f;
    }
}

void Engine::execute_player_weapon_and_turret_fire(
    const physics::MoveCommand& cmd,
    Vec3 eye_yup,
    Vec3 look_dir_yup,
    bool is_cs_mode,
    f32 dt
) {
    // 1. Process mounted or autonomous turret fire events (`func_tank*`)
    for (const auto& tfe : world_sim_.take_turret_fire_events()) {
        const Vec3 muz_y = physics::BspCollisionWorld::goldsrc_to_yup(tfe.muzzle_pos_goldsrc);
        if (tfe.kind == world::TankWeaponKind::Rocket) {
            ActiveProjectile pr{};
            pr.kind = world::ProjectileKind::RpgRocket;
            pr.pos_g = tfe.muzzle_pos_goldsrc;
            pr.vel_g = math::scale(tfe.aim_dir_goldsrc, 900.0f);
            pr.fuse = 6.0f;
            pr.damage = tfe.damage;
            pr.splash_radius = tfe.splash_radius;
            projectiles_.push_back(pr);
            play_sound_auto({"weapons/rocketfire1.wav", muz_y, true, 0.92f, 1.0f});
            continue;
        }

        const Vec3 end_g{
            tfe.muzzle_pos_goldsrc.x + tfe.aim_dir_goldsrc.x * tfe.range,
            tfe.muzzle_pos_goldsrc.y + tfe.aim_dir_goldsrc.y * tfe.range,
            tfe.muzzle_pos_goldsrc.z + tfe.aim_dir_goldsrc.z * tfe.range
        };
        const auto tr = collision_.trace_hull(tfe.muzzle_pos_goldsrc, end_g, 0u);
        Vec3 hit_g = tr.end_pos;
        Vec3 hit_norm_g = (tr.fraction < 1.0f) ? tr.plane_normal : Vec3{0.0f, 0.0f, 1.0f};

        if (tfe.kind == world::TankWeaponKind::Mortar) {
            detonate_explosion(hit_g, hit_norm_g, tfe.damage, tfe.splash_radius);
            continue;
        }

        const auto npc_hit = world_sim_.raycast_npc_hitbox(tfe.muzzle_pos_goldsrc, end_g);
        const auto cs_hit = (!cs_match_.bots().empty() || is_cs_mode)
            ? cs_match_.raycast_hit_bot_or_hostage(tfe.muzzle_pos_goldsrc, end_g,
                  tfe.player_controlled ? cs_player_team_ : world::kCsTeamNone, true)
            : world::CsRaycastHit{};

        if (cs_hit.hit && cs_hit.fraction <= tr.fraction && (!npc_hit.hit || cs_hit.fraction <= npc_hit.fraction)) {
            hit_g = cs_hit.hit_pos_g;
            world::CsMatchEvents bev{};
            if (cs_hit.is_hostage) {
                (void)cs_match_.damage_hostage(cs_hit.target_id, tfe.damage, bev, tfe.player_controlled);
            } else {
                (void)cs_match_.damage_bot(
                    cs_hit.target_id, tfe.damage * cs_hit.damage_multiplier, cs_hit.headshot,
                    tfe.player_controlled ? console_.get_string("name", "Player") : "Turret",
                    "Mounted Gun", bev, 0.82f,
                    tfe.player_controlled ? cs_player_team_ : world::kCsTeamNone,
                    &collision_, "func_tank", 0, tfe.muzzle_pos_goldsrc
                );
            }
            apply_cs_match_events(bev);
            spawn_blood_fx(hit_g, tfe.aim_dir_goldsrc, cs_hit.headshot, false);
        } else if (npc_hit.hit && npc_hit.fraction <= tr.fraction) {
            hit_g = npc_hit.hit_pos_goldsrc;
            (void)world_sim_.damage_npc(npc_hit.npc_id, tfe.damage * npc_hit.damage_multiplier);
            spawn_blood_fx(hit_g, tfe.aim_dir_goldsrc, npc_hit.hitgroup == formats::kHitGroupHead, false);
        } else if (!tfe.player_controlled && !player_dead_) {
            // Check if autonomous AI turret shot hits the local player
            const Vec3 p_org = player_.origin_goldsrc();
            const Vec3 to_p = math::sub(p_org, tfe.muzzle_pos_goldsrc);
            const f32 proj = math::dot(to_p, tfe.aim_dir_goldsrc);
            if (proj > 0.0f && proj <= tfe.range * tr.fraction) {
                const Vec3 closest = math::add(tfe.muzzle_pos_goldsrc, math::scale(tfe.aim_dir_goldsrc, proj));
                if (math::length(math::sub(closest, p_org)) <= 22.0f) {
                    hit_g = closest;
                    apply_damage(tfe.damage, false);
                }
            }
        }
        if (tr.fraction < 1.0f && hit_g.x == tr.end_pos.x && hit_g.y == tr.end_pos.y && hit_g.z == tr.end_pos.z) {
            spawn_impact_sparks(tr.end_pos, tr.plane_normal, 6);
            spawn_bullet_decal(tr.end_pos, tr.plane_normal);
            if (tr.hit_entity_id >= 0 && tr.hit_entity_id != tfe.turret_entity_id) {
                (void)world_sim_.damage_entity(tr.hit_entity_id, tfe.damage);
            }
        }

        BeamTrail bt{};
        bt.start_yup = muz_y;
        bt.end_yup = physics::BspCollisionWorld::goldsrc_to_yup(hit_g);
        if (tfe.kind == world::TankWeaponKind::Laser) {
            bt.r = 1.0f; bt.g = 0.22f; bt.b = 0.18f;
            bt.life = 0.14f; bt.max_life = 0.14f;
            play_sound_auto({"weapons/gauss2.wav", muz_y, true, 0.85f, 1.05f});
        } else {
            bt.r = 1.0f; bt.g = 0.88f; bt.b = 0.38f;
            bt.life = 0.07f; bt.max_life = 0.07f;
            play_sound_auto({"weapons/hks1.wav", muz_y, true, 0.88f, 0.94f});
        }
        beam_trails_.push_back(bt);
    }

    // While operating a mounted turret, player's personal handheld weapons stay holstered
    if (world_sim_.is_controlling_turret()) {
        stop_weapon_loop_sounds(false);
        return;
    }

    // 2. `hud_fastswitch 0` bucket preview: +attack confirms weapon selection without firing a shot
    if (!cmd.fire) {
        fastswitch_eat_fire_ = false;
    }
    if (fastswitch_preview_open_) {
        if (cmd.fire) {
            (void)confirm_fastswitch_preview();
            fastswitch_eat_fire_ = true;
        } else if (cmd.alt_fire) {
            cancel_fastswitch_preview();
        }
    }
    const bool allow_primary_fire = cmd.fire && !fastswitch_eat_fire_;

    // 3. Step handheld weapons (ModArsenal for CS/mods, WeaponArsenal for Half-Life 1)
    world::WeaponFireEvent fire_ev{};
    f32 cs_range_modifier = 1.0f;
    u8 wallbang_power = 0u;
    f32 wallbang_dist = 0.0f;
    Vec2 shot_punch_deg{0.0f, 0.0f};
    std::string aux_sound;
    bool fired = false;
    std::string pre_step_mod_cls;

    if (mod_arsenal_.is_active()) {
        if (const auto* pre_d = mod_arsenal_.active_def()) {
            pre_step_mod_cls = pre_d->classname;
        }
        world::ModFireEvent mev{};
        const bool cs_block_weapons = buy_menu_open_ || class_menu_open_ || is_radio_menu_open() ||
            (is_cs_mode && (cs_round_.is_freeze_time() || cs_match_.planting_active() || cs_match_.defusing_active()));
        mod_arsenal_.set_planting(cs_match_.planting_active() && pre_step_mod_cls == "weapon_c4");
        fired = mod_arsenal_.step(
            allow_primary_fire && !cs_block_weapons,
            cmd.reload && !cs_block_weapons,
            cmd.alt_fire && !cs_block_weapons,
            player_.horizontal_speed_ups(),
            player_.is_on_ground(),
            dt,
            mev,
            aux_sound,
            player_.is_crouching()
        );
        if (fired) {
            fire_ev.projectile = mev.is_grenade ? world::ProjectileKind::HandGrenade : world::ProjectileKind::Hitscan;
            fire_ev.melee = mev.melee;
            fire_ev.is_alt_fire = mev.is_alt_fire;
            fire_ev.explosive = mev.is_grenade;
            fire_ev.splash_radius = mev.is_grenade ? 260.0f : 0.0f;
            fire_ev.projectile_speed = mev.is_grenade ? 620.0f : 0.0f;
            fire_ev.fuse_seconds = mev.is_grenade ? 2.2f : 0.0f;
            fire_ev.pellets = mev.pellets;
            fire_ev.damage_per_pellet = mev.damage;
            fire_ev.spread = mev.spread;
            fire_ev.range = mev.range;
            fire_ev.recoil_kick = mev.recoil_kick;
            fire_ev.fire_sound = mev.fire_sound;
            fire_ev.hit_sound = mev.hit_sound;
            cs_range_modifier = mev.range_modifier;
            wallbang_power = mev.penetration_power;
            wallbang_dist = mev.penetration_distance;
            shot_punch_deg = mev.punch_angle_deg;
        }
    } else {
        fired = weapons_.step(
            allow_primary_fire,
            cmd.reload,
            player_.horizontal_speed_ups(),
            player_.is_on_ground(),
            dt,
            fire_ev,
            aux_sound,
            cmd.alt_fire
        );
        if (fired && !fire_ev.melee && fire_ev.projectile == world::ProjectileKind::Hitscan &&
            (fire_ev.weapon == world::WeaponId::Magnum357 || fire_ev.weapon == world::WeaponId::Gauss)) {
            wallbang_power = 1u;
            wallbang_dist = 36.0f;
        }
    }

    if (!aux_sound.empty()) {
        if (!viewmodel_plays_action_sound()) {
            (void)play_weapon_sound({aux_sound, {}, false, 0.72f, 1.0f});
        }
        if (!cs_match_.bots().empty() &&
            (aux_sound.find("clip") != std::string::npos || aux_sound.find("reload") != std::string::npos)) {
            cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
                player_.origin_goldsrc(), 0, cs_player_team_, ai::SoundKind::Reload, 620.0f, 0.0f
            });
        }
    }
    update_weapon_loop_sounds();
    if (!fired) {
        return;
    }

    // Apply CS 1.6 `2.0x punchangle` recoil kick to bullet aim vector (`aim_pitch = cmd.pitch + 2*punch.x`, `aim_yaw = cmd.yaw + 2*punch.y`)
    constexpr f32 kDeg2Rad = math::kPi / 180.0f;
    const f32 aim_pitch = std::clamp(cmd.pitch + shot_punch_deg.x * 2.0f * kDeg2Rad, -1.52f, 1.52f);
    const f32 aim_yaw   = cmd.yaw + shot_punch_deg.y * 2.0f * kDeg2Rad;
    const f32 cp_a = std::cos(aim_pitch);
    const Vec3 punched_look_yup{cp_a * std::sin(aim_yaw), std::sin(aim_pitch), -cp_a * std::cos(aim_yaw)};
    const Vec3 right_yup{std::cos(aim_yaw), 0.0f, std::sin(aim_yaw)};
    const Vec3 up_yup{
        -std::sin(aim_pitch) * std::sin(aim_yaw),
        std::cos(aim_pitch),
        std::sin(aim_pitch) * std::cos(aim_yaw)
    };
    const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);

    bool hit_anything = false;
    bool hit_flesh = false;
    bool hit_backstab = false;
    const Vec3 look_g = physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup);
    if (fire_ev.self_zap) {
        apply_damage(50.0f, false);
        trigger_screen_flash(0.95f, 0.75f, 0.20f, 0.45f);
    }
    if (fire_ev.pushback_speed > 1.0f) {
        player_.add_velocity_goldsrc({
            -look_g.x * fire_ev.pushback_speed,
            -look_g.y * fire_ev.pushback_speed,
            -look_g.z * fire_ev.pushback_speed
        });
    }

    const std::string active_mod_cls = !pre_step_mod_cls.empty()
        ? pre_step_mod_cls
        : ((mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr)
            ? mod_arsenal_.active_def()->classname
            : std::string{});
    const bool is_cs_nade = is_cs_mode && (
        active_mod_cls == "weapon_hegrenade" ||
        active_mod_cls == "weapon_flashbang" ||
        active_mod_cls == "weapon_smokegrenade"
    );
    // A grenade makes its noise where it explodes, not where it is thrown
    const auto kind = fire_ev.projectile;
    const bool silent = fire_ev.melee || fire_ev.detonate_satchels || is_cs_nade || kind == world::ProjectileKind::HandGrenade ||
                        kind == world::ProjectileKind::SatchelCharge || kind == world::ProjectileKind::Tripmine || kind == world::ProjectileKind::Snark;
    if (!silent) world_sim_.report_noise(eye_g, 1000.0f);
    if (!cs_match_.bots().empty() && !fire_ev.melee && !is_cs_nade) {
        const bool silenced = is_cs_mode && mod_arsenal_.is_silenced();
        cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
            eye_g,
            0,
            cs_player_team_,
            silenced ? ai::SoundKind::GunshotSuppressed : ai::SoundKind::GunshotRifle,
            silenced ? 420.0f : 1250.0f,
            0.0f
        });
    }

    if (fire_ev.detonate_satchels) {
        std::vector<ActiveProjectile> remaining;
        remaining.reserve(projectiles_.size());
        for (const auto& pr : projectiles_) {
            if (pr.kind == world::ProjectileKind::SatchelCharge) {
                detonate_explosion(pr.pos_g, {0.0f, 0.0f, 1.0f}, pr.damage, pr.splash_radius);
            } else {
                remaining.push_back(pr);
            }
        }
        projectiles_ = std::move(remaining);
    } else if (is_cs_nade) {
        auto gkind = world::CsGrenade::Kind::HE;
        if (active_mod_cls == "weapon_flashbang") gkind = world::CsGrenade::Kind::Flashbang;
        else if (active_mod_cls == "weapon_smokegrenade") gkind = world::CsGrenade::Kind::Smoke;
        cs_match_.throw_grenade(gkind, eye_g, look_g, cs_player_team_, -1, &collision_);
    } else if (fire_ev.projectile == world::ProjectileKind::Tripmine) {
        const Vec3 reach_end_g{
            eye_g.x + look_g.x * 128.0f,
            eye_g.y + look_g.y * 128.0f,
            eye_g.z + look_g.z * 128.0f
        };
        const auto wall_tr = collision_.trace_hull(eye_g, reach_end_g, 0u);
        if (wall_tr.fraction < 1.0f && !wall_tr.all_solid && math::length_sq(wall_tr.plane_normal) > 0.25f) {
            const Vec3 wn = math::normalize(wall_tr.plane_normal);
            ActiveProjectile pr{};
            pr.kind = world::ProjectileKind::Tripmine;
            pr.pos_g = {
                wall_tr.end_pos.x + wn.x * 2.5f,
                wall_tr.end_pos.y + wn.y * 2.5f,
                wall_tr.end_pos.z + wn.z * 2.5f
            };
            pr.vel_g = {0.0f, 0.0f, 0.0f};
            pr.wall_normal_g = wn;
            pr.fuse = 99999.0f;
            pr.age = 0.0f;
            pr.damage = fire_ev.damage_per_pellet;
            pr.splash_radius = fire_ev.splash_radius;
            pr.armed = false;
            projectiles_.push_back(pr);
        } else {
            // HL1 exact: Tripmine cannot be thrown in mid-air; refund ammo when out of wall reach
            (void)weapons_.give_ammo(world::WeaponId::Tripmine, 1);
            return;
        }
    } else if (fire_ev.projectile != world::ProjectileKind::Hitscan) {
        ActiveProjectile pr{};
        pr.kind = fire_ev.projectile;
        pr.pos_g = {eye_g.x + look_g.x * 20.0f, eye_g.y + look_g.y * 20.0f, eye_g.z + look_g.z * 20.0f};
        Vec3 launch_dir_g = look_g;
        if (fire_ev.spread > 0.0f) {
            const Vec2 offset = world::next_bullet_offset(spread_rng_);
            const f32 sx = offset.x * fire_ev.spread;
            const f32 sy = offset.y * fire_ev.spread;
            const Vec3 j_y = math::normalize({
                punched_look_yup.x + right_yup.x * sx + up_yup.x * sy,
                punched_look_yup.y + right_yup.y * sx + up_yup.y * sy,
                punched_look_yup.z + right_yup.z * sx + up_yup.z * sy
            });
            launch_dir_g = physics::BspCollisionWorld::yup_to_goldsrc(j_y);
        }
        pr.vel_g = world::launch_velocity(pr.kind, launch_dir_g, fire_ev.projectile_speed);
        pr.fuse = fire_ev.fuse_seconds;
        pr.damage = fire_ev.damage_per_pellet;
        pr.splash_radius = fire_ev.splash_radius;
        pr.homing = (pr.kind == world::ProjectileKind::Hornet && !fire_ev.is_alt_fire);
        pr.aux_timer = (pr.kind == world::ProjectileKind::Snark) ? 0.12f : 0.0f;
        projectiles_.push_back(pr);
    } else {
        // Helper to raycast HL1 NPCs using real loaded Studio MDL OBB hitboxes when mounted,
        // falling back seamlessly to WorldSimulation::raycast_npc_hitbox 7-hitgroup OBBs!
        auto trace_npc_studio_or_obb = [&](Vec3 seg_start_g, Vec3 seg_end_g) -> world::NpcRaycastHit {
            world::NpcRaycastHit best = world_sim_.raycast_npc_hitbox(seg_start_g, seg_end_g);
            if (animated_studios_.empty()) {
                return best;
            }
            std::vector<formats::MdlBoneMatrix> bones;
            for (const auto& inst : animated_studios_) {
                if (inst.npc_id < 0 || inst.model->hitboxes.empty() || inst.model->bones.empty()) {
                    continue;
                }
                const world::NpcEntity* target_npc = nullptr;
                for (const auto& n : world_sim_.npcs()) {
                    if (n.id == inst.npc_id && n.alive && n.visible && !n.invulnerable) {
                        target_npc = &n;
                        break;
                    }
                }
                if (target_npc == nullptr) continue;
                Vec3 model_origin_g = target_npc->origin_goldsrc;
                model_origin_g.z += target_npc->model_offset_z;
                formats::evaluate_mdl10_pose(*inst.model, 0u, target_npc->anim_time, scratch_pose_verts_, 0.5f, nullptr, &bones);
                const auto hb = formats::raycast_mdl10_hitboxes_goldsrc(
                    *inst.model, bones, model_origin_g, target_npc->yaw_radians, seg_start_g, seg_end_g
                );
                if (hb.hit && hb.fraction <= best.fraction) {
                    best.hit = true;
                    best.npc_id = target_npc->id;
                    best.fraction = hb.fraction;
                    best.hitgroup = hb.hitgroup;
                    best.damage_multiplier = formats::hitgroup_damage_multiplier_goldsrc(hb.hitgroup);
                    best.hit_pos_goldsrc = hb.hit_point_goldsrc;
                    best.hit_normal_goldsrc = hb.hit_normal_goldsrc;
                }
            }
            return best;
        };

        for (int p = 0; p < fire_ev.pellets; ++p) {
            const Vec2 offset = world::next_bullet_offset(spread_rng_);
            const f32 sx = offset.x * fire_ev.spread;
            const f32 sy = offset.y * fire_ev.spread;
            Vec3 dir_y{
                punched_look_yup.x + right_yup.x * sx + up_yup.x * sy,
                punched_look_yup.y + right_yup.y * sx + up_yup.y * sy,
                punched_look_yup.z + right_yup.z * sx + up_yup.z * sy
            };
            const f32 len = std::sqrt(dir_y.x * dir_y.x + dir_y.y * dir_y.y + dir_y.z * dir_y.z);
            if (len > 1e-5f) {
                dir_y = {dir_y.x / len, dir_y.y / len, dir_y.z / len};
            }
            const Vec3 dir_g = physics::BspCollisionWorld::yup_to_goldsrc(dir_y);

            Vec3 cur_start_g = eye_g;
            f32 rem_range = fire_ev.range;
            f32 cur_damage = fire_ev.damage_per_pellet;
            u8 pens_left = fire_ev.melee ? 0u : wallbang_power;
            const f32 max_pen_thick = std::max(8.0f, wallbang_dist);

            bool did_impact = false;
            i32 direct_npc_hit_id = -1;
            Vec3 first_impact_pos_g{
                eye_g.x + dir_g.x * fire_ev.range,
                eye_g.y + dir_g.y * fire_ev.range,
                eye_g.z + dir_g.z * fire_ev.range
            };
            Vec3 first_impact_normal_g{0.0f, 0.0f, 1.0f};

            // Authentic CS 1.6 `FireBullets3` multi-penetration ray loop
            for (int seg = 0; seg <= 3 && rem_range > 1.0f && cur_damage >= 1.0f; ++seg) {
                const Vec3 seg_end_g{
                    cur_start_g.x + dir_g.x * rem_range,
                    cur_start_g.y + dir_g.y * rem_range,
                    cur_start_g.z + dir_g.z * rem_range
                };

                const auto tr = collision_.trace_hull(cur_start_g, seg_end_g, 0u);
                // Check shootable planted Tripmines & live Snarks along segment
                {
                    f32 best_proj_t = tr.fraction;
                    std::size_t hit_proj_idx = projectiles_.size();
                    const Vec3 seg_d = math::sub(seg_end_g, cur_start_g);
                    const f32 seg_len2 = math::length_sq(seg_d);
                    if (seg_len2 > 1e-4f) {
                        for (std::size_t pi = 0; pi < projectiles_.size(); ++pi) {
                            const auto& pr = projectiles_[pi];
                            if (pr.kind != world::ProjectileKind::Tripmine &&
                                pr.kind != world::ProjectileKind::Snark) {
                                continue;
                            }
                            const Vec3 to_p = math::sub(pr.pos_g, cur_start_g);
                            const f32 t_p = std::clamp(math::dot(to_p, seg_d) / seg_len2, 0.0f, 1.0f);
                            if (t_p > best_proj_t) continue;
                            const Vec3 closest{
                                cur_start_g.x + seg_d.x * t_p,
                                cur_start_g.y + seg_d.y * t_p,
                                cur_start_g.z + seg_d.z * t_p
                            };
                            const f32 hit_r = (pr.kind == world::ProjectileKind::Tripmine) ? 14.0f : 11.0f;
                            if (math::length_sq(math::sub(pr.pos_g, closest)) <= hit_r * hit_r) {
                                best_proj_t = t_p;
                                hit_proj_idx = pi;
                            }
                        }
                    }
                    if (hit_proj_idx < projectiles_.size()) {
                        const ActiveProjectile shot_pr = projectiles_[hit_proj_idx];
                        projectiles_.erase(projectiles_.begin() + static_cast<std::ptrdiff_t>(hit_proj_idx));
                        hit_anything = true;
                        did_impact = true;
                        first_impact_pos_g = shot_pr.pos_g;
                        if (shot_pr.kind == world::ProjectileKind::Tripmine) {
                            detonate_explosion(shot_pr.pos_g, shot_pr.wall_normal_g, shot_pr.damage, shot_pr.splash_radius);
                        } else {
                            spawn_debris_chunks(shot_pr.pos_g, 16.0f, 0.45f, 0.95f, 0.18f, 8);
                        }
                        break;
                    }
                }
                const world::NpcRaycastHit npc_hit = trace_npc_studio_or_obb(cur_start_g, seg_end_g);
                const bool allow_bot_ff = is_cs_mode ? console_.get_bool("mp_friendlyfire", false) : true;
                const world::CsRaycastHit cs_hit = (is_cs_mode || !cs_match_.bots().empty())
                    ? cs_match_.raycast_hit_bot_or_hostage(cur_start_g, seg_end_g, cs_player_team_, allow_bot_ff)
                    : world::CsRaycastHit{};

                if (const auto body = body_on_line(cur_start_g, seg_end_g, net_client_.local_slot());
                    body && body->fraction <= tr.fraction && (!npc_hit.hit || body->fraction <= npc_hit.fraction) &&
                    (!cs_hit.hit || body->fraction <= cs_hit.fraction)) { // Another player. The server counts the damage
                    hit_anything = true;
                    hit_flesh = true;
                    if (!did_impact) {
                        did_impact = true;
                        first_impact_pos_g = body->at_g;
                    }
                    spawn_blood_fx(body->at_g, dir_g, body->is_head, false);
                    break;
                }

                if (cs_hit.hit && cs_hit.fraction <= tr.fraction && (!npc_hit.hit || cs_hit.fraction <= npc_hit.fraction)) {
                    hit_anything = true;
                    hit_flesh = true;
                    if (!did_impact) {
                        did_impact = true;
                        first_impact_pos_g = cs_hit.hit_pos_g;
                    }
                    world::CsMatchEvents hit_ev{};
                    bool hit_killed_target = false;
                    const f32 dist_to_hit_g = math::length(math::sub(cs_hit.hit_pos_g, eye_g));
                    const f32 range_atten = (!fire_ev.melee && cs_range_modifier < 0.9999f)
                        ? std::pow(std::clamp(cs_range_modifier, 0.50f, 1.0f), dist_to_hit_g / 500.0f)
                        : 1.0f;
                    const f32 dist_scaled_dmg = cur_damage * range_atten;
                    if (cs_hit.is_hostage) {
                        hit_killed_target = cs_match_.damage_hostage(cs_hit.target_id, dist_scaled_dmg * cs_hit.damage_multiplier, hit_ev);
                    } else {
                        const std::string wname = (mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr)
                            ? mod_arsenal_.active_def()->display_name
                            : std::string(weapons_.active_spec().display_name);
                        const std::string wcls = (mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr)
                            ? mod_arsenal_.active_def()->classname
                            : std::string(weapons_.active_spec().classname);
                        const f32 apen = (mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr)
                            ? mod_arsenal_.active_def()->armor_penetration
                            : 0.75f;
                        bool is_teammate = false;
                        if (is_cs_mode) {
                            for (const auto& b : cs_match_.bots()) {
                                if (b.id == cs_hit.target_id) { is_teammate = (b.team == cs_player_team_); break; }
                            }
                        }

                        // CS 1.6 Knife Backstab (`3.0x` damage when striking from behind target's facing vector!)
                        f32 hit_dmg = dist_scaled_dmg;
                        bool is_headshot = cs_hit.headshot;
                        if (fire_ev.melee && wcls == "weapon_knife") {
                            is_headshot = false;
                            if (is_knife_backstab(dir_g, cs_hit.target_yaw_rad)) {
                                hit_dmg = cur_damage * 3.0f; // 65 * 3 = 195 alt-stab, 15 * 3 = 45 slash!
                                hit_backstab = true;
                            }
                        } else {
                            hit_dmg = dist_scaled_dmg * cs_hit.damage_multiplier;
                        }

                        const bool killed = hit_killed_target = cs_match_.damage_bot(
                            cs_hit.target_id,
                            hit_dmg,
                            is_headshot,
                            console_.get_string("name", "Player"),
                            wname,
                            hit_ev,
                            apen,
                            cs_player_team_,
                            &collision_,
                            wcls,
                            0,
                            eye_g,
                            cs_hit.hitgroup
                        );
                        if (console_.get_bool("cl_hitmarker", false)) {
                            hitmarker_timer_ = killed ? 0.32f : 0.18f;
                            hitmarker_kill_ = killed;
                        }
                        if (killed) {
                            if (is_teammate) {
                                --local_cs_kills_;
                                if (is_cs_mode && mod_arsenal_.is_active()) mod_arsenal_.add_money(-3300);
                            } else {
                                ++local_cs_kills_;
                                ++local_kill_streak_;
                                if (is_cs_mode && mod_arsenal_.is_active()) {
                                    const int reward = (mod_arsenal_.active_def() != nullptr)
                                        ? mod_arsenal_.active_def()->kill_reward
                                        : 300;
                                    mod_arsenal_.add_money(reward);
                                }
                            }
                        }
                    }
                    apply_cs_match_events(hit_ev);
                    spawn_blood_fx(cs_hit.hit_pos_g, dir_g, cs_hit.headshot, hit_killed_target);
                    break;
                }

                if (npc_hit.hit && npc_hit.fraction <= tr.fraction) {
                    hit_anything = true;
                    hit_flesh = true;
                    if (!did_impact) {
                        did_impact = true;
                        first_impact_pos_g = npc_hit.hit_pos_goldsrc;
                    }
                    direct_npc_hit_id = npc_hit.npc_id;
                    const f32 mult = fire_ev.melee ? 1.0f : npc_hit.damage_multiplier;
                    const bool npc_killed = world_sim_.damage_npc(npc_hit.npc_id, cur_damage * mult);
                    spawn_blood_fx(npc_hit.hit_pos_goldsrc, dir_g,
                                   npc_hit.hitgroup == formats::kHitGroupHead, npc_killed);
                    break;
                }

                if (tr.fraction >= 1.0f) {
                    break;
                }

                // Hit solid world or dynamic brush entity!
                hit_anything = true;
                if (!did_impact) {
                    did_impact = true;
                    first_impact_pos_g = tr.end_pos;
                    first_impact_normal_g = tr.plane_normal;
                }

                const std::string hit_tex = collision_.trace_texture(
                    cur_start_g,
                    {tr.end_pos.x + dir_g.x * 4.0f, tr.end_pos.y + dir_g.y * 4.0f, tr.end_pos.z + dir_g.z * 4.0f}
                );
                const char hit_mat = surface_materials_.classify(hit_tex);

                spawn_impact_sparks(tr.end_pos, tr.plane_normal, fire_ev.pellets > 1 ? 4 : 6);
                if (!fire_ev.melee && !world_sim_.is_entity_moving(tr.hit_entity_id)) {
                    spawn_bullet_decal(tr.end_pos, tr.plane_normal);
                }
                if (!fire_ev.melee && p == 0 && seg == 0) {
                    const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(tr.end_pos);
                    const f32 ric_pitch = (hit_mat == formats::kCharTexMetal || hit_mat == formats::kCharTexGrate) ? 1.50f
                                        : (hit_mat == formats::kCharTexWood) ? 0.95f : 1.30f;
                    const std::string impact_sfx = ensure_sound_loaded("weapons/ric1.wav")
                                                       ? "weapons/ric1.wav"
                                                       : "weapons/cbar_hit1.wav";
                    play_sound_auto({impact_sfx, hit_y, true, 0.35f, ric_pitch});
                }
                if (tr.hit_entity_id >= 0) {
                    (void)world_sim_.damage_entity(tr.hit_entity_id, cur_damage);
                    // Refresh dynamic solids immediately if bullet shattered a breakable glass/crate so wallbang continues cleanly!
                    collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());
                }

                if (pens_left == 0u) {
                    break;
                }

                Vec3 exit_pos_g{};
                Vec3 exit_normal_g{};
                f32 wall_thickness = 0.0f;
                if (!collision_.trace_wall_exit_goldsrc(tr.end_pos, dir_g, max_pen_thick, exit_pos_g, exit_normal_g, wall_thickness)) {
                    break;
                }

                // Spawn exit bullet hole & exit sparks on the back side of the penetrated wall/crate/door!
                spawn_impact_sparks(exit_pos_g, exit_normal_g, 4);
                spawn_bullet_decal(exit_pos_g, exit_normal_g);

                const f32 mat_ret = material_penetration_retention(hit_mat);
                const f32 thick_factor = std::clamp(1.0f - 0.35f * (wall_thickness / max_pen_thick), 0.35f, 1.0f);
                cur_damage *= (mat_ret * thick_factor);
                const f32 traveled = math::length(math::sub(exit_pos_g, cur_start_g));
                rem_range = std::max(0.0f, rem_range - traveled);
                cur_start_g = exit_pos_g;
                --pens_left;
            }

            if (fire_ev.is_beam) {
                const bool is_egon = (fire_ev.weapon == world::WeaponId::Egon);
                BeamTrail bt{};
                bt.start_yup = {eye_yup.x + right_yup.x * 5.0f - up_yup.x * 4.0f,
                                eye_yup.y + right_yup.y * 5.0f - up_yup.y * 4.0f,
                                eye_yup.z + right_yup.z * 5.0f - up_yup.z * 4.0f};
                bt.end_yup = physics::BspCollisionWorld::goldsrc_to_yup(first_impact_pos_g);
                bt.r = is_egon ? 0.30f : 1.00f;
                bt.g = is_egon ? 0.80f : 0.85f;
                bt.b = is_egon ? 1.00f : 0.22f;
                bt.life = is_egon ? 0.11f : 0.16f;
                bt.max_life = bt.life;
                beam_trails_.push_back(bt);
            }
            if (did_impact && fire_ev.explosive && fire_ev.splash_radius > 1.0f) {
                spawn_impact_sparks(first_impact_pos_g, first_impact_normal_g, 14);
                const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(first_impact_pos_g);
                const std::string exp_sfx = ensure_sound_loaded("weapons/explode3.wav")
                    ? "weapons/explode3.wav"
                    : "weapons/cbar_hit1.wav";
                play_sound_auto({exp_sfx, hit_y, true, 0.90f, 0.95f});
                for (std::size_t ni = 0; ni < world_sim_.npcs().size(); ++ni) {
                    const auto& npc = world_sim_.npcs()[ni];
                    if (!npc.alive || npc.id == direct_npc_hit_id) continue;
                    const Vec3 d{
                        npc.origin_goldsrc.x - first_impact_pos_g.x,
                        npc.origin_goldsrc.y - first_impact_pos_g.y,
                        (npc.origin_goldsrc.z + npc.height * 0.5f) - first_impact_pos_g.z
                    };
                    const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                    if (dist < fire_ev.splash_radius) {
                        const f32 falloff = 1.0f - (dist / fire_ev.splash_radius);
                        (void)world_sim_.damage_npc(npc.id, fire_ev.damage_per_pellet * falloff);
                    }
                }
            }
        }
    }

    vm_melee_hit_ = fire_ev.melee && hit_anything;
    if (fire_ev.weapon != world::WeaponId::Egon) {
        std::string sfx = hit_backstab ? std::string("sound/weapons/knife_stab.wav") : fire_ev.fire_sound;
        if (fire_ev.melee && hit_anything && !hit_backstab && !fire_ev.hit_sound.empty()) {
            // Knives and crowbars sound different on walls and on bodies
            const bool knife = fire_ev.hit_sound.find("knife_") != std::string::npos;
            if (knife) sfx = hit_flesh ? fire_ev.hit_sound : "sound/weapons/knife_hitwall1.wav";
            else sfx = hit_flesh ? "weapons/cbar_hitbod1.wav" : fire_ev.hit_sound;
        }
        audio::PlayDesc shot_desc{sfx, {}, false, 0.85f, 1.0f};
        shot_desc.loop = false;
        shot_desc.entity_id = 1;
        shot_desc.channel = audio::kChanWeapon;
        (void)play_weapon_sound(shot_desc);
    }
}

} // namespace gsr::runtime
