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
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

void Engine::toggle_flashlight() {
    if (player_dead_) return;
    if (!flashlight_on_ && flashlight_battery_ <= 1.0f) {
        flashlight_on_ = false;
        return;
    }
    flashlight_on_ = !flashlight_on_;
    const std::string sfx = audio_.has_clip("items/flashlight1.wav")
        ? "items/flashlight1.wav"
        : "buttons/button9.wav";
    play_sound_auto({sfx, {}, false, 0.65f, flashlight_on_ ? 1.05f : 0.92f});
}


void Engine::select_weapon(world::WeaponId id) {
    if (mod_arsenal_.is_active()) {
        stop_weapon_loop_sounds(false);
        const u8 slot_num = static_cast<u8>(static_cast<u32>(id) + 1u);
        if (slot_num >= 1u && slot_num <= 5u) {
            (void)mod_arsenal_.select_slot(slot_num);
        }
        upload_active_viewmodel();
        return;
    }
    const world::WeaponId prev = weapons_.active_weapon();
    weapons_.select_weapon(id);
    if (weapons_.active_weapon() != prev) {
        stop_weapon_loop_sounds(false);
    }
    upload_active_viewmodel();
}

void Engine::select_weapon_slot(u8 slot_num) {
    if (slot_num < 1u || slot_num > 5u) {
        return;
    }
    if (mod_arsenal_.is_active()) {
        stop_weapon_loop_sounds(false);
        (void)mod_arsenal_.select_slot(slot_num);
    } else {
        const world::WeaponId prev = weapons_.active_weapon();
        (void)weapons_.select_slot(slot_num);
        if (weapons_.active_weapon() != prev) {
            stop_weapon_loop_sounds(false);
        }
    }
    upload_active_viewmodel();
}

void Engine::cycle_weapon(int direction) {
    if (mod_arsenal_.is_active()) {
        stop_weapon_loop_sounds(false);
        mod_arsenal_.cycle_weapon(direction);
        upload_active_viewmodel();
        return;
    }
    const world::WeaponId prev = weapons_.active_weapon();
    weapons_.cycle_weapon(direction);
    if (weapons_.active_weapon() != prev) {
        stop_weapon_loop_sounds(false);
    }
    upload_active_viewmodel();
}

bool Engine::drop_active_weapon() {
    if (!mod_arsenal_.is_active()) {
        return false;
    }
    std::string dropped_cls, dropped_name, dropped_wm;
    int dropped_clip = 0, dropped_res = 0;
    bool dropped_c4 = false;
    if (const auto* adef = mod_arsenal_.active_def(); adef != nullptr) {
        dropped_cls = adef->classname;
        dropped_name = adef->display_name;
        dropped_wm = adef->worldmodel_path;
        dropped_c4 = (adef->classname == "weapon_c4");
    }
    if (const auto* aslot = mod_arsenal_.active_slot_state(); aslot != nullptr) {
        dropped_clip = aslot->clip;
        dropped_res = aslot->reserve;
    }
    if (!mod_arsenal_.drop_active()) {
        return false;
    }
    stop_weapon_loop_sounds(false);
    if (!dropped_cls.empty() && mod_manifest_.kind == formats::ModKind::CounterStrike) {
        const Vec3 p_g = player_.origin_goldsrc();
        const Vec3 fwd_yup{std::sin(last_view_yaw_), 0.0f, -std::cos(last_view_yaw_)};
        const Vec3 fwd_g = physics::BspCollisionWorld::yup_to_goldsrc(fwd_yup);
        const Vec3 drop_pos_g{p_g.x + fwd_g.x * 36.0f, p_g.y + fwd_g.y * 36.0f, p_g.z - 16.0f};
        cs_match_.drop_weapon(dropped_cls, dropped_name, dropped_wm, drop_pos_g, dropped_clip, dropped_res, dropped_c4, 0.75f, &collision_);
        if (dropped_c4) {
            cs_match_.set_player_has_c4(false);
        }
    }
    upload_active_viewmodel();
    play_sound_auto({"items/gunpickup2.wav", {}, false, 0.65f, 0.90f});
    return true;
}

bool Engine::switch_last_weapon() {
    if (!mod_arsenal_.is_active()) {
        return false;
    }
    if (!mod_arsenal_.select_last_weapon()) {
        return false;
    }
    stop_weapon_loop_sounds(false);
    upload_active_viewmodel();
    return true;
}

void Engine::reset_cs_round_spawn(bool reset_loadout) {
    Vec3 spawn_eye = world_info_.spawn_position;
    f32 spawn_yaw = world_info_.spawn_yaw_radians;
    std::size_t used_ct_slot = 0u;
    std::size_t used_t_slot = 0u;
    if (cs_player_team_ == 2u && !ct_spawns_.empty()) {
        used_ct_slot = ct_spawn_cursor_++ % ct_spawns_.size();
        const auto& sp = ct_spawns_[used_ct_slot];
        spawn_eye = sp.eye_yup;
        spawn_yaw = sp.yaw_rad;
    } else if (cs_player_team_ == 1u && !t_spawns_.empty()) {
        used_t_slot = t_spawn_cursor_++ % t_spawns_.size();
        const auto& sp = t_spawns_[used_t_slot];
        spawn_eye = sp.eye_yup;
        spawn_yaw = sp.yaw_rad;
    }

    const bool was_dead = player_dead_;
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    player_.spawn_at_yup(spawn_eye, spawn_yaw);
    restored_view_yaw_ = spawn_yaw;
    restored_view_pitch_ = 0.0f;
    has_restored_view_angles_ = true;

    hud_health_ = cs_spectating_ ? 0 : 100;
    health_f_ = cs_spectating_ ? 0.0f : 100.0f;
    player_dead_ = cs_spectating_;
    drown_timer_ = 0.0f;
    hazard_damage_timer_ = 0.0f;
    was_drowning_ = false;
    flashlight_on_ = false;
    cs_nightvision_on_ = false;
    flash_rgba_[3] = 0.0f;

    // Restore broken crates, vents, windows, doors, buttons, pushables, vehicles & turrets for the new CS round!
    world_sim_.reset_for_new_round();
    collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());
    if (device_) {
        for (const auto& slice : world_sim_.take_dirty_vertex_slices()) {
            scratch_gpu_verts_.resize(slice.vertices.size());
            for (std::size_t i = 0; i < slice.vertices.size(); ++i) {
                const auto& v = slice.vertices[i];
                scratch_gpu_verts_[i] = rhi::WorldVertexData{
                    {v.pos[0], v.pos[1], v.pos[2]},
                    {v.normal[0], v.normal[1], v.normal[2]},
                    {v.uv[0], v.uv[1]},
                    {v.lm_uv[0], v.lm_uv[1]},
                    v.flags
                };
            }
            upload_world_vertex_slice_tracked(slice.first_vertex, scratch_gpu_verts_);
        }
    } else {
        (void)world_sim_.take_dirty_vertex_slices();
    }

    if (was_dead || reset_loadout) {
        hud_suit_ = 0;
        suit_f_ = 0.0f;
        cs_has_helmet_ = false;
        cs_has_defuse_kit_ = false;
        cs_has_nightvision_ = false;
        if (mod_arsenal_.is_active()) {
            const int preserved_money = mod_arsenal_.money();
            mod_arsenal_.reset_loadout(cs_player_team_);
            mod_arsenal_.set_money(preserved_money);
        }
        {
            std::scoped_lock lock(asset_mutex_);
            uploaded_vm_path_.clear();
            uploaded_vm_weapon_ = world::WeaponId::Count;
            remote_player_mdl_dirty_ = true;
        }
        upload_active_viewmodel();
    }

    // Reset C4, hostages, dropped weapons, grenades & offline CS bots for the new round
    cs_match_.set_c4_timer_duration(console_.get_float("mp_c4timer", 45.0f));
    const bool give_c4 = (!cs_spectating_ && cs_player_team_ == world::kCsTeamT && cs_match_.has_bomb_sites());
    cs_match_.reset_bomb_state(give_c4);
    if (give_c4 && mod_arsenal_.is_active()) {
        mod_arsenal_.give_weapon("weapon_c4", false);
    }
    cs_round_elapsed_s_ = 0.0f;
    flash_blind_timer_ = 0.0f;
    flash_blind_max_ = 0.0f;
    explosions_.clear();
    if (reset_loadout) {
        local_cs_kills_ = 0;
        local_cs_deaths_ = 0;
        local_kill_streak_ = 0;
    }
    const auto& last_rev = cs_round_.last_event();
    const u8 win_team = (!reset_loadout && (last_rev.round_ended || last_rev.new_round_started) &&
                         (cs_round_.state().ct_score + cs_round_.state().t_score) > 0)
        ? (last_rev.ct_won ? world::kCsTeamCT : world::kCsTeamT)
        : world::kCsTeamNone;
    cs_match_.reset_bots_for_new_round(
        reset_loadout,
        static_cast<int>(console_.get_float("mp_startmoney", 800.0f)),
        win_team,
        cs_round_.t_loss_streak(),
        cs_round_.ct_loss_streak(),
        used_ct_slot,
        used_t_slot
    );
}


void Engine::clear_kill_feed() noexcept {
    kill_feed_.clear();
    kill_feed_entries_.clear();
}

void Engine::push_kill_feed_entry(const world::CsKillFeedEntry& kf) {
    const bool is_cs = (mod_manifest_.kind == formats::ModKind::CounterStrike);
    const std::string_view weapon_key = !kf.weapon_classname.empty()
        ? std::string_view(kf.weapon_classname)
        : std::string_view(kf.weapon);
    const auto info = ui::resolve_death_notice_weapon(weapon_key, is_cs);

    TimedKillFeedEntry te{};
    te.entry.killer = kf.killer;
    te.entry.victim = kf.victim;
    te.entry.weapon_sprite = info.sprite_name;
    te.entry.weapon_alt_sprite = info.alt_sprite;
    te.entry.weapon_fallback = info.short_label;
    te.entry.headshot = kf.headshot;
    te.entry.killer_team = is_cs ? kf.killer_team : 0u;
    te.entry.victim_team = is_cs ? kf.victim_team : 0u;
    te.entry.alpha = 1.0f;
    te.age_s = 0.0f;

    kill_feed_entries_.push_back(std::move(te));
    while (kill_feed_entries_.size() > 5u) {
        kill_feed_entries_.erase(kill_feed_entries_.begin());
    }

    kill_feed_.push_back(kf.formatted);
    while (kill_feed_.size() > 8u) {
        kill_feed_.erase(kill_feed_.begin());
    }
    console_.print("[KILL] " + kf.formatted);
}

void Engine::tick_kill_feed(f32 dt) noexcept {
    if (kill_feed_entries_.empty() || dt <= 0.0f) return;
    for (auto it = kill_feed_entries_.begin(); it != kill_feed_entries_.end();) {
        it->age_s += dt;
        if (it->age_s >= kKillFeedLifetimeS) {
            it = kill_feed_entries_.erase(it);
        } else {
            const f32 remain = kKillFeedLifetimeS - it->age_s;
            it->entry.alpha = (remain < kKillFeedFadeOutS)
                ? std::clamp(remain / kKillFeedFadeOutS, 0.0f, 1.0f)
                : 1.0f;
            ++it;
        }
    }
    if (kill_feed_entries_.empty()) {
        kill_feed_.clear();
    }
}

void Engine::apply_cs_match_events(const world::CsMatchEvents& ev) {
    for (const auto& snd : ev.sounds) {
        const Vec3 pos_y = snd.spatial ? physics::BspCollisionWorld::goldsrc_to_yup(snd.pos_g) : Vec3{};
        audio::PlayDesc desc{snd.sound_path, pos_y, snd.spatial, snd.volume, 1.0f};
        desc.loop = false;
        if (play_sound_auto(desc) == 0u) {
            if (snd.sound_path.rfind("weapons/", 0) == 0) {
                audio::PlayDesc fb{"weapons/hks1.wav", pos_y, snd.spatial, snd.volume, 1.0f};
                fb.loop = false;
                (void)play_sound_auto(fb);
            } else if (snd.sound_path.rfind("player/", 0) == 0) {
                audio::PlayDesc fb{"player/pl_pain2.wav", pos_y, snd.spatial, snd.volume, 1.0f};
                fb.loop = false;
                (void)play_sound_auto(fb);
            }
        }
    }
    for (const auto& msg : ev.hud_messages) {
        console_.print(msg);
    }
    for (const auto& kf : ev.kill_feed) {
        push_kill_feed_entry(kf);
    }
    if (ev.cash_delta != 0 && mod_arsenal_.is_active()) {
        mod_arsenal_.add_money(ev.cash_delta);
    }
    if (ev.hostage_rescued_reward > 0 && mod_arsenal_.is_active()) {
        mod_arsenal_.add_money(ev.hostage_rescued_reward);
    }
    for (const auto& pk : ev.picked_up_weapons) {
        if (mod_arsenal_.is_active()) {
            mod_arsenal_.give_weapon_with_ammo(pk.classname, pk.clip, pk.reserve, false);
            push_pickup_notice(pk.classname + "_weapon");
            upload_active_viewmodel();
        }
        play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
    }
    for (const auto& pos_g : ev.he_explosion_positions_g) {
        spawn_explosion_fx(pos_g, 125.0f, false);
    }
    for (const auto& use_pos_g : ev.bot_use_positions_g) {
        (void)world_sim_.trigger_nearby_use(use_pos_g, 112.0f);
    }
    for (const auto& ch : ev.bot_charger_drains) {
        (void)world_sim_.drain_charger(ch.entity_id, ch.units);
    }
    if (cs_match_.is_deathmatch_mode()) {
        const auto raw_ch = world_sim_.export_charger_stations();
        std::vector<world::DmChargerStation> sync_ch;
        sync_ch.reserve(raw_ch.size());
        for (const auto& c : raw_ch) {
            sync_ch.push_back({c.entity_id, c.is_health, c.use_pos_g, c.center_g, c.remaining_juice});
        }
        cs_match_.set_dm_chargers(std::move(sync_ch));
        const auto siren_ev = world_sim_.take_crossfire_siren_event();
        if (siren_ev.triggered) {
            Vec3 bunker_pos = siren_ev.button_pos_g;
            const auto& callouts = cs_match_.sector_callouts(16u);
            for (const auto& sc : callouts) {
                if (sc.kind == world::SectorCalloutKind::Bunker) {
                    bunker_pos = sc.pos_g;
                    break;
                }
            }
            cs_match_.trigger_dm_crossfire_siren(bunker_pos, siren_ev.button_pos_g, 14.0f);
        }
    }
    for (const auto& ray : ev.bot_breakable_rays_g) {
        const auto hit = collision_.trace_hull(ray.first, ray.second, 0u);
        if (hit.fraction < 1.0f && hit.hit_entity_id >= 0) {
            (void)world_sim_.damage_entity(hit.hit_entity_id, 35.0f);
        }
    }
    for (const auto& imp : ev.bullet_impacts) {
        if (imp.is_flesh) {
            spawn_blood_fx(imp.pos_g, imp.shot_dir_g, imp.is_headshot, false);
        } else {
            spawn_bullet_decal(imp.pos_g, imp.normal_g);
            spawn_impact_sparks(imp.pos_g, imp.normal_g, imp.is_wallbang ? 4 : 6);
        }
        if (imp.hit_entity_id >= 0 && imp.damage > 0.0f) {
            (void)world_sim_.damage_entity(imp.hit_entity_id, imp.damage);
        }
    }
    if (ev.screen_shake > 0.0f) {
        shake_timer_ = std::max(shake_timer_, 0.85f);
        shake_amplitude_ = std::max(shake_amplitude_, ev.screen_shake * 10.0f);
    }
    if (ev.flash_blind_intensity > 0.05f) {
        const f32 dur = std::max(1.2f, ev.flash_blind_duration_s);
        flash_blind_timer_ = std::max(flash_blind_timer_, dur);
        flash_blind_max_ = std::max(flash_blind_max_, dur);
        trigger_screen_flash(1.0f, 1.0f, 1.0f, std::clamp(ev.flash_blind_intensity, 0.35f, 1.0f));
    }
    if (ev.player_he_kills != 0) {
        local_cs_kills_ += ev.player_he_kills;
        if (ev.player_he_kills > 0) local_kill_streak_ += ev.player_he_kills;
    }
    if (ev.player_damaged && ev.player_damage > 0.0f && !player_dead_) {
        const bool was_alive = !player_dead_;
        apply_cs_damage(ev.player_damage, ev.player_armor_penetration, ev.player_attacker_headshot);
        if (was_alive && player_dead_) {
            if (ev.player_attacker_bot_id >= 0) {
                world::CsMatchEvents kill_ev{};
                cs_match_.record_bot_kill_on_player(
                    ev.player_attacker_bot_id,
                    console_.get_string("name", "Player"),
                    cs_player_team_,
                    ev.player_attacker_weapon,
                    ev.player_attacker_weapon_classname,
                    ev.player_attacker_headshot,
                    kill_ev
                );
                for (const auto& kf : kill_ev.kill_feed) {
                    push_kill_feed_entry(kf);
                }
            } else if (!ev.player_attacker_weapon.empty()) {
                world::CsKillFeedEntry self_kf{};
                self_kf.killer = console_.get_string("name", "Player");
                self_kf.victim = self_kf.killer;
                self_kf.weapon = ev.player_attacker_weapon;
                self_kf.weapon_classname = ev.player_attacker_weapon_classname;
                self_kf.killer_team = cs_player_team_;
                self_kf.victim_team = cs_player_team_;
                self_kf.formatted = self_kf.killer + " [" + self_kf.weapon + "] " + self_kf.victim;
                push_kill_feed_entry(self_kf);
            }
        }
    }
    if (ev.bomb_planted) {
        if (mod_arsenal_.remove_weapon("weapon_c4")) {
            upload_active_viewmodel();
        }
        (void)cs_round_.plant_bomb();
        play_sound_auto({"radio/bombpl.wav", {}, false, 0.85f, 1.0f});
    }
    if (ev.bomb_defused) {
        if (cs_round_.defuse_bomb()) {
            const auto& rev = cs_round_.last_event();
            const int award = (cs_player_team_ == world::kCsTeamCT) ? rev.ct_money_award : rev.t_money_award;
            mod_arsenal_.add_money(award);
            play_sound_auto({"radio/bombdef.wav", {}, false, 0.85f, 1.0f});
        }
    }
    if (ev.bomb_exploded) {
        spawn_explosion_fx(ev.bomb_explode_pos_g, 320.0f, true);
        if (cs_round_.force_round_end(false, "Target Successfully Bombed!", world::CsRoundEndReason::TargetBombed)) {
            const auto& rev = cs_round_.last_event();
            const int award = (cs_player_team_ == world::kCsTeamCT) ? rev.ct_money_award : rev.t_money_award;
            mod_arsenal_.add_money(award);
            play_sound_auto({"radio/terwin.wav", {}, false, 0.85f, 1.0f});
        }
    }
    if (ev.all_hostages_rescued) {
        if (cs_round_.force_round_end(true, "All Hostages Have Been Rescued!", world::CsRoundEndReason::AllHostagesRescued)) {
            const auto& rev = cs_round_.last_event();
            const int award = (cs_player_team_ == world::kCsTeamCT) ? rev.ct_money_award : rev.t_money_award;
            mod_arsenal_.add_money(award);
            play_sound_auto({"radio/ctwin.wav", {}, false, 0.85f, 1.0f});
        }
    }
}

void Engine::spawn_impact_sparks(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc, int count) {
    const Vec3 pos_y = physics::BspCollisionWorld::goldsrc_to_yup(hit_pos_goldsrc);
    Vec3 n_y = physics::BspCollisionWorld::goldsrc_to_yup(normal_goldsrc);
    const f32 nlen = std::sqrt(n_y.x * n_y.x + n_y.y * n_y.y + n_y.z * n_y.z);
    if (nlen > 1e-4f) {
        n_y = {n_y.x / nlen, n_y.y / nlen, n_y.z / nlen};
    } else {
        n_y = {0.0f, 1.0f, 0.0f};
    }

    auto next_rand = [&]() -> f32 {
        spread_rng_ = spread_rng_ * 1664525u + 1013904223u;
        return (static_cast<f32>((spread_rng_ >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
    };

    const int n_spawn = std::clamp(count, 4, 24);
    for (int i = 0; i < n_spawn; ++i) {
        if (sparks_.size() >= 256u) {
            sparks_.erase(sparks_.begin());
        }
        const f32 speed = 90.0f + (next_rand() * 0.5f + 0.5f) * 140.0f;
        const f32 life = 0.22f + (next_rand() * 0.5f + 0.5f) * 0.22f;
        SparkParticle sp{};
        sp.pos_yup = {pos_y.x + n_y.x * 0.5f, pos_y.y + n_y.y * 0.5f, pos_y.z + n_y.z * 0.5f};
        sp.vel_yup = {
            (n_y.x + next_rand() * 0.75f) * speed,
            (n_y.y + 0.35f + next_rand() * 0.65f) * speed,
            (n_y.z + next_rand() * 0.75f) * speed
        };
        sp.life = life;
        sp.max_life = life;
        sparks_.push_back(sp);
    }
}

void Engine::spawn_debris_chunks(Vec3 center_goldsrc, f32 radius, f32 r, f32 g, f32 b, int count) {
    const Vec3 center_y = physics::BspCollisionWorld::goldsrc_to_yup(center_goldsrc);
    auto next_rand = [&]() -> f32 {
        spread_rng_ = spread_rng_ * 1664525u + 1013904223u;
        return (static_cast<f32>((spread_rng_ >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
    };
    const int n = std::clamp(count, 4, 36);
    for (int i = 0; i < n && sparks_.size() < 160u; ++i) {
        SparkParticle sp{};
        const f32 rad = std::clamp(radius, 8.0f, 64.0f);
        sp.pos_yup = {
            center_y.x + next_rand() * rad * 0.65f,
            center_y.y + next_rand() * rad * 0.55f,
            center_y.z + next_rand() * rad * 0.65f
        };
        sp.vel_yup = {
            next_rand() * 165.0f,
            95.0f + std::abs(next_rand()) * 145.0f,
            next_rand() * 165.0f
        };
        const f32 life = 0.65f + std::abs(next_rand()) * 0.55f;
        sp.life = life;
        sp.max_life = life;
        const f32 shade = 0.80f + std::abs(next_rand()) * 0.30f;
        sp.r = std::clamp(r * shade, 0.05f, 1.0f);
        sp.g = std::clamp(g * shade, 0.05f, 1.0f);
        sp.b = std::clamp(b * shade, 0.05f, 1.0f);
        sp.base_size = 4.2f + std::abs(next_rand()) * 4.0f;
        sp.custom_color = true;
        sparks_.push_back(sp);
    }
}

void Engine::spawn_bullet_decal(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc) {
    char mat_char = formats::kCharTexConcrete;
    if (collision_.valid()) {
        Vec3 n_g = normal_goldsrc;
        const f32 nlen = std::sqrt(n_g.x * n_g.x + n_g.y * n_g.y + n_g.z * n_g.z);
        if (nlen > 1e-4f) {
            n_g = {n_g.x / nlen, n_g.y / nlen, n_g.z / nlen};
            const Vec3 p0{hit_pos_goldsrc.x + n_g.x * 3.0f, hit_pos_goldsrc.y + n_g.y * 3.0f, hit_pos_goldsrc.z + n_g.z * 3.0f};
            const Vec3 p1{hit_pos_goldsrc.x - n_g.x * 6.0f, hit_pos_goldsrc.y - n_g.y * 6.0f, hit_pos_goldsrc.z - n_g.z * 6.0f};
            const std::string tex = collision_.trace_texture(p0, p1);
            if (!tex.empty()) {
                mat_char = surface_materials_.classify(tex);
            }
        }
    }
    spawn_surface_decal(hit_pos_goldsrc, normal_goldsrc, mat_char, false);
}

void Engine::spawn_explosion_fx(Vec3 pos_goldsrc, f32 radius, bool is_c4) {
    ActiveExplosion ex{};
    ex.pos_yup = physics::BspCollisionWorld::goldsrc_to_yup(pos_goldsrc);
    ex.age = 0.0f;
    ex.duration = is_c4 ? 1.85f : 1.05f;
    ex.max_radius = std::clamp(radius, 64.0f, 360.0f);
    ex.is_c4 = is_c4;
    if (explosions_.size() >= 24u) {
        explosions_.erase(explosions_.begin());
    }
    explosions_.push_back(ex);
    spawn_impact_sparks(pos_goldsrc, {0.0f, 0.0f, 1.0f}, is_c4 ? 24 : 18);
    shake_timer_ = std::max(shake_timer_, is_c4 ? 1.35f : 0.55f);
    shake_amplitude_ = std::max(shake_amplitude_, is_c4 ? 14.0f : 6.0f);
    trigger_screen_flash(1.0f, is_c4 ? 0.62f : 0.72f, 0.22f, is_c4 ? 0.42f : 0.18f);
}

void Engine::detonate_explosion(Vec3 pos_goldsrc, Vec3 normal_goldsrc, f32 damage, f32 radius) {
    spawn_explosion_fx(pos_goldsrc, std::max(96.0f, radius * 0.65f), false);
    if (collision_.valid()) {
        Vec3 scorch_pos = pos_goldsrc;
        Vec3 scorch_n = normal_goldsrc;
        if (math::length_sq(scorch_n) < 1e-4f) {
            const auto tr = collision_.trace_hull(
                {pos_goldsrc.x, pos_goldsrc.y, pos_goldsrc.z + 8.0f},
                {pos_goldsrc.x, pos_goldsrc.y, pos_goldsrc.z - 48.0f},
                0u
            );
            if (tr.fraction < 1.0f) {
                scorch_pos = tr.end_pos;
                scorch_n = tr.plane_normal;
            }
        }
        if (math::length_sq(scorch_n) > 1e-4f) {
            spawn_surface_decal(scorch_pos, scorch_n, formats::kCharTexConcrete, true);
        }
    }
    if (!cs_match_.bots().empty()) {
        cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
            pos_goldsrc, 0, cs_player_team_, ai::SoundKind::Explosion, 1400.0f, 0.0f
        });
    }
    const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(pos_goldsrc);
    const std::string exp_sfx = ensure_sound_loaded("weapons/explode3.wav")
        ? "weapons/explode3.wav"
        : "weapons/cbar_hit1.wav";
    play_sound_auto({exp_sfx, hit_y, true, 0.95f, 0.95f});
    trigger_screen_flash(1.0f, 0.72f, 0.28f, 0.16f);

    if (radius > 1.0f) {
        auto has_blast_los = [&](Vec3 target_g) -> bool {
            const Vec3 start_g{pos_goldsrc.x, pos_goldsrc.y, pos_goldsrc.z + 4.0f};
            const auto tr = collision_.trace_hull(start_g, target_g, 0u);
            return tr.fraction >= 0.96f;
        };
        // Splash damage to NPCs (wall-occluded)
        for (std::size_t ni = 0; ni < world_sim_.npcs().size(); ++ni) {
            const auto& npc = world_sim_.npcs()[ni];
            if (!npc.alive) continue;
            const Vec3 npc_mid{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.5f};
            const Vec3 d{npc_mid.x - pos_goldsrc.x, npc_mid.y - pos_goldsrc.y, npc_mid.z - pos_goldsrc.z};
            const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (dist < radius && has_blast_los(npc_mid)) {
                const f32 falloff = 1.0f - (dist / radius);
                (void)world_sim_.damage_npc(npc.id, damage * falloff);
            }
        }
        // Splash damage to offline bots (HL1 DM crossfire & CS bots, wall-occluded)
        if (!cs_match_.bots().empty()) {
            world::CsMatchEvents bev{};
            for (const auto& bot : cs_match_.bots()) {
                if (!bot.alive) continue;
                const Vec3 bmid{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z};
                const Vec3 d{bmid.x - pos_goldsrc.x, bmid.y - pos_goldsrc.y, bmid.z - pos_goldsrc.z};
                const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                if (dist < radius && has_blast_los(bmid)) {
                    const f32 falloff = 1.0f - (dist / radius);
                    const bool killed = cs_match_.damage_bot(
                        bot.id, damage * falloff, false,
                        console_.get_string("name", "Player"), "Explosion", bev, 0.85f,
                        cs_player_team_, &collision_, "weapon_handgrenade",
                        0, pos_goldsrc
                    );
                    if (killed) {
                        ++local_cs_kills_;
                        ++local_kill_streak_;
                    }
                }
            }
            apply_cs_match_events(bev);
        }
        // Splash damage to breakable brushes within blast radius
        for (const auto& box : world_sim_.collect_solid_boxes()) {
            const Vec3 bc{
                0.5f * (box.mins_goldsrc.x + box.maxs_goldsrc.x),
                0.5f * (box.mins_goldsrc.y + box.maxs_goldsrc.y),
                0.5f * (box.mins_goldsrc.z + box.maxs_goldsrc.z)
            };
            const Vec3 d{bc.x - pos_goldsrc.x, bc.y - pos_goldsrc.y, bc.z - pos_goldsrc.z};
            const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (dist < radius) {
                const f32 falloff = 1.0f - (dist / radius);
                (void)world_sim_.damage_entity(box.entity_id, damage * falloff);
            }
        }
        // Self-damage + rocket-jump pushback if player is inside blast radius (wall-occluded)
        const Vec3 po = player_.origin_goldsrc();
        const Vec3 dp{po.x - pos_goldsrc.x, po.y - pos_goldsrc.y, po.z - pos_goldsrc.z};
        const f32 pdist = std::sqrt(dp.x * dp.x + dp.y * dp.y + dp.z * dp.z);
        if (pdist < radius * 0.85f && has_blast_los(po)) {
            const f32 falloff = 1.0f - (pdist / (radius * 0.85f));
            apply_damage(damage * 0.45f * falloff, false);
            if (pdist > 1.0f) {
                const f32 push = 320.0f * falloff;
                player_.add_velocity_goldsrc({dp.x / pdist * push, dp.y / pdist * push, (dp.z / pdist + 0.35f) * push});
            }
        }
    }
}

void Engine::step_projectiles(f32 dt, Vec3 eye_goldsrc, Vec3 look_dir_goldsrc) {
    // Update RPG red laser dot target in world
    rpg_laser_dot_visible_ = false;
    Vec3 laser_target_g{};
    if (!player_dead_ && weapons_.active_weapon() == world::WeaponId::Rpg && weapons_.rpg_laser_on()) {
        const Vec3 end_g{
            eye_goldsrc.x + look_dir_goldsrc.x * 4096.0f,
            eye_goldsrc.y + look_dir_goldsrc.y * 4096.0f,
            eye_goldsrc.z + look_dir_goldsrc.z * 4096.0f
        };
        const auto tr = collision_.trace_hull(eye_goldsrc, end_g, 0u);
        laser_target_g = tr.end_pos;
        rpg_laser_dot_yup_ = physics::BspCollisionWorld::goldsrc_to_yup(laser_target_g);
        rpg_laser_dot_visible_ = true;
    }

    if (projectiles_.empty()) return;

    std::size_t write = 0;
    for (std::size_t i = 0; i < projectiles_.size(); ++i) {
        ActiveProjectile pr = projectiles_[i];
        pr.age += dt;
        pr.fuse -= dt;

        // Gravity & guidance by projectile type
        if (pr.kind == world::ProjectileKind::Mp5Grenade) {
            pr.vel_g.z -= 800.0f * dt;
        } else if (pr.kind == world::ProjectileKind::HandGrenade ||
                   pr.kind == world::ProjectileKind::SatchelCharge) {
            pr.vel_g.z -= 600.0f * dt;
        } else if (pr.kind == world::ProjectileKind::CrossbowBolt) {
            pr.vel_g.z -= 120.0f * dt;
        } else if (pr.kind == world::ProjectileKind::RpgRocket) {
            // HL1 exact: rocket accelerates to 1200 u/s and steers toward the active laser dot!
            const f32 cur_spd = std::sqrt(pr.vel_g.x * pr.vel_g.x + pr.vel_g.y * pr.vel_g.y + pr.vel_g.z * pr.vel_g.z);
            Vec3 dir = (cur_spd > 1e-3f) ? Vec3{pr.vel_g.x / cur_spd, pr.vel_g.y / cur_spd, pr.vel_g.z / cur_spd} : look_dir_goldsrc;
            const f32 spd = std::min(1200.0f, cur_spd + 1400.0f * dt);
            if (rpg_laser_dot_visible_ && pr.age > 0.12f) {
                Vec3 to{laser_target_g.x - pr.pos_g.x, laser_target_g.y - pr.pos_g.y, laser_target_g.z - pr.pos_g.z};
                const f32 td = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
                if (td > 8.0f) {
                    to = {to.x / td, to.y / td, to.z / td};
                    const f32 steer = std::min(1.0f, dt * 5.5f);
                    dir = {dir.x + (to.x - dir.x) * steer, dir.y + (to.y - dir.y) * steer, dir.z + (to.z - dir.z) * steer};
                    const f32 dl = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
                    if (dl > 1e-4f) dir = {dir.x / dl, dir.y / dl, dir.z / dl};
                }
            }
            pr.vel_g = {dir.x * spd, dir.y * spd, dir.z * spd};
            // Emit glowing rocket exhaust sparks behind flying RPG
            if (sparks_.size() < 240u) {
                SparkParticle ex{};
                ex.pos_yup = physics::BspCollisionWorld::goldsrc_to_yup({
                    pr.pos_g.x - dir.x * 14.0f,
                    pr.pos_g.y - dir.y * 14.0f,
                    pr.pos_g.z - dir.z * 14.0f
                });
                ex.vel_yup = {0.0f, 18.0f, 0.0f};
                ex.life = 0.24f;
                ex.max_life = 0.24f;
                sparks_.push_back(ex);
            }
        }

        const Vec3 next_g{
            pr.pos_g.x + pr.vel_g.x * dt,
            pr.pos_g.y + pr.vel_g.y * dt,
            pr.pos_g.z + pr.vel_g.z * dt
        };

        const auto tr = collision_.trace_hull(pr.pos_g, next_g, 0u);
        f32 npc_frac = 1.0f;
        Vec3 npc_hit_pos{};
        const i32 hit_npc = world_sim_.raycast_npc(pr.pos_g, next_g, npc_frac, npc_hit_pos);

        bool dead = false;
        if (hit_npc >= 0 && npc_frac <= tr.fraction) {
            if (pr.kind == world::ProjectileKind::CrossbowBolt) {
                const bool bolt_kill = world_sim_.damage_npc(hit_npc, pr.damage);
                spawn_blood_fx(npc_hit_pos, pr.vel_g, false, bolt_kill);
                play_sound_auto({"weapons/xbow_hitbod1.wav", physics::BspCollisionWorld::goldsrc_to_yup(npc_hit_pos), true, 0.85f, 1.0f});
                dead = true;
            } else if (pr.kind == world::ProjectileKind::HandGrenade ||
                       pr.kind == world::ProjectileKind::SatchelCharge) {
                // Bounce slightly off NPC
                pr.pos_g = npc_hit_pos;
                pr.vel_g = {-pr.vel_g.x * 0.35f, -pr.vel_g.y * 0.35f, pr.vel_g.z * 0.35f};
            } else {
                detonate_explosion(npc_hit_pos, {0.0f, 0.0f, 1.0f}, pr.damage, pr.splash_radius);
                dead = true;
            }
        } else if (tr.fraction < 1.0f) {
            if (pr.kind == world::ProjectileKind::SatchelCharge) {
                // Satchel Charge lands and rests on the surface until remotely detonated!
                pr.pos_g = {
                    tr.end_pos.x + tr.plane_normal.x * 2.0f,
                    tr.end_pos.y + tr.plane_normal.y * 2.0f,
                    tr.end_pos.z + tr.plane_normal.z * 2.0f
                };
                if (tr.plane_normal.z > 0.7f) {
                    pr.vel_g = {0.0f, 0.0f, 0.0f};
                } else {
                    pr.vel_g.x *= 0.25f;
                    pr.vel_g.y *= 0.25f;
                    pr.vel_g.z *= 0.25f;
                }
            } else if (pr.kind == world::ProjectileKind::HandGrenade) {
                // HL1 bouncing grenade!
                pr.pos_g = {
                    tr.end_pos.x + tr.plane_normal.x * 2.0f,
                    tr.end_pos.y + tr.plane_normal.y * 2.0f,
                    tr.end_pos.z + tr.plane_normal.z * 2.0f
                };
                const f32 vn = pr.vel_g.x * tr.plane_normal.x + pr.vel_g.y * tr.plane_normal.y + pr.vel_g.z * tr.plane_normal.z;
                pr.vel_g.x -= 1.55f * vn * tr.plane_normal.x;
                pr.vel_g.y -= 1.55f * vn * tr.plane_normal.y;
                pr.vel_g.z -= 1.55f * vn * tr.plane_normal.z;
                pr.vel_g.x *= 0.72f;
                pr.vel_g.y *= 0.72f;
                pr.vel_g.z *= 0.65f;
                if (std::abs(vn) > 60.0f) {
                    play_sound_auto({"weapons/g_bounce1.wav", physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g), true, 0.7f, 1.0f});
                }
            } else if (pr.kind == world::ProjectileKind::CrossbowBolt) {
                if (tr.hit_entity_id >= 0) {
                    (void)world_sim_.damage_entity(tr.hit_entity_id, pr.damage);
                }
                spawn_impact_sparks(tr.end_pos, tr.plane_normal, 6);
                spawn_bullet_decal(tr.end_pos, tr.plane_normal);
                play_sound_auto({"weapons/xbow_hit1.wav", physics::BspCollisionWorld::goldsrc_to_yup(tr.end_pos), true, 0.7f, 1.0f});
                dead = true;
            } else {
                detonate_explosion(tr.end_pos, tr.plane_normal, pr.damage, pr.splash_radius);
                dead = true;
            }
        } else {
            pr.pos_g = next_g;
        }

        if (!dead && pr.fuse <= 0.0f) {
            if (pr.kind == world::ProjectileKind::HandGrenade ||
                pr.kind == world::ProjectileKind::Mp5Grenade ||
                pr.kind == world::ProjectileKind::RpgRocket) {
                detonate_explosion(pr.pos_g, {0.0f, 0.0f, 1.0f}, pr.damage, pr.splash_radius);
            }
            dead = true;
        }

        if (!dead) {
            projectiles_[write++] = pr;
        }
    }
    projectiles_.resize(write);
}

void Engine::step_sparks_and_decals(f32 dt) {
    if (!sparks_.empty()) {
        std::size_t write = 0;
        for (std::size_t i = 0; i < sparks_.size(); ++i) {
            SparkParticle& sp = sparks_[i];
            sp.life -= dt;
            if (sp.life <= 0.0f) continue;
            sp.vel_yup.y -= (sp.custom_color ? 560.0f : 420.0f) * dt;
            const Vec3 next_y{
                sp.pos_yup.x + sp.vel_yup.x * dt,
                sp.pos_yup.y + sp.vel_yup.y * dt,
                sp.pos_yup.z + sp.vel_yup.z * dt
            };
            if (sp.custom_color && collision_.valid()) {
                const Vec3 g0 = physics::BspCollisionWorld::yup_to_goldsrc(sp.pos_yup);
                const Vec3 g1 = physics::BspCollisionWorld::yup_to_goldsrc(next_y);
                const auto tr = collision_.trace_hull(g0, g1, 0u);
                if (!tr.start_solid && !tr.all_solid && tr.fraction < 1.0f) {
                    const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(tr.end_pos);
                    const Vec3 n_y = physics::BspCollisionWorld::goldsrc_to_yup(tr.plane_normal);
                    const f32 vn = sp.vel_yup.x * n_y.x + sp.vel_yup.y * n_y.y + sp.vel_yup.z * n_y.z;
                    if (vn < 0.0f) {
                        sp.vel_yup.x = (sp.vel_yup.x - 1.42f * vn * n_y.x) * 0.72f;
                        sp.vel_yup.y = (sp.vel_yup.y - 1.42f * vn * n_y.y) * 0.72f;
                        sp.vel_yup.z = (sp.vel_yup.z - 1.42f * vn * n_y.z) * 0.72f;
                    }
                    sp.pos_yup = {hit_y.x + n_y.x * 0.8f, hit_y.y + n_y.y * 0.8f, hit_y.z + n_y.z * 0.8f};
                } else {
                    sp.pos_yup = next_y;
                }
            } else {
                sp.pos_yup = next_y;
            }
            sparks_[write++] = sp;
        }
        sparks_.resize(write);
    }

    if (device_) {
        scratch_spark_verts_.clear();
        if (!sparks_.empty()) {
            scratch_spark_verts_.reserve(sparks_.size() * 6u);
            for (const auto& sp : sparks_) {
                const f32 frac = std::clamp(sp.life / std::max(sp.max_life, 1e-3f), 0.0f, 1.0f);
                const f32 sz = sp.custom_color ? (sp.base_size * (0.55f + 0.45f * frac)) : (2.2f + 2.0f * frac);
                const f32 r = sp.custom_color ? sp.r : 1.0f;
                const f32 g = sp.custom_color ? sp.g : (0.55f + 0.40f * frac);
                const f32 b = sp.custom_color ? sp.b : (0.15f + 0.35f * frac);
                const f32 a = sp.custom_color ? std::clamp(frac * 1.35f, 0.0f, 1.0f) : frac;
                const rhi::SpriteVertexData c0{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, {-sz, -sz}, {0.0f, 1.0f}, {r, g, b, a}};
                const rhi::SpriteVertexData c1{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, { sz, -sz}, {1.0f, 1.0f}, {r, g, b, a}};
                const rhi::SpriteVertexData c2{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, { sz,  sz}, {1.0f, 0.0f}, {r, g, b, a}};
                const rhi::SpriteVertexData c3{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, {-sz,  sz}, {0.0f, 0.0f}, {r, g, b, a}};
                scratch_spark_verts_.push_back(c0);
                scratch_spark_verts_.push_back(c1);
                scratch_spark_verts_.push_back(c2);
                scratch_spark_verts_.push_back(c0);
                scratch_spark_verts_.push_back(c2);
                scratch_spark_verts_.push_back(c3);
            }
        }
        auto emit_sprite = [&](Vec3 pos_y, f32 sz, f32 r, f32 g, f32 b, f32 a) {
            const rhi::SpriteVertexData c0{{pos_y.x, pos_y.y, pos_y.z}, {-sz, -sz}, {0.0f, 1.0f}, {r, g, b, a}};
            const rhi::SpriteVertexData c1{{pos_y.x, pos_y.y, pos_y.z}, { sz, -sz}, {1.0f, 1.0f}, {r, g, b, a}};
            const rhi::SpriteVertexData c2{{pos_y.x, pos_y.y, pos_y.z}, { sz,  sz}, {1.0f, 0.0f}, {r, g, b, a}};
            const rhi::SpriteVertexData c3{{pos_y.x, pos_y.y, pos_y.z}, {-sz,  sz}, {0.0f, 0.0f}, {r, g, b, a}};
            scratch_spark_verts_.push_back(c0); scratch_spark_verts_.push_back(c1); scratch_spark_verts_.push_back(c2);
            scratch_spark_verts_.push_back(c0); scratch_spark_verts_.push_back(c2); scratch_spark_verts_.push_back(c3);
        };
        // Rocket thruster glow only (actual 3D projectile bodies render in update_remote_player_meshes!)
        for (const auto& pr : projectiles_) {
            if (pr.kind == world::ProjectileKind::RpgRocket) {
                const Vec3 py = physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g);
                emit_sprite(py, 9.5f, 1.0f, 0.68f, 0.22f, 0.92f);
            }
        }
        // Render animated multi-layer 3D explosions (HL1 RPG, M203, Hand Grenade, CS HE Grenade & CS C4)
        if (!explosions_.empty()) {
            std::size_t ew = 0;
            for (std::size_t i = 0; i < explosions_.size(); ++i) {
                ActiveExplosion ex = explosions_[i];
                ex.age += dt;
                if (ex.age >= ex.duration) continue;
                const f32 t = std::clamp(ex.age / std::max(ex.duration, 1e-3f), 0.0f, 1.0f);
                const f32 expand = std::sqrt(t);
                const f32 base_r = ex.max_radius * (0.28f + 0.72f * expand);
                const f32 fade = std::clamp(1.0f - t, 0.0f, 1.0f);
                const f32 core_a = std::clamp(1.0f - t * 1.45f, 0.0f, 1.0f);
                // White-hot center core
                if (core_a > 0.02f) {
                    emit_sprite({ex.pos_yup.x, ex.pos_yup.y + base_r * 0.18f, ex.pos_yup.z},
                                base_r * 0.55f, 1.0f, 0.96f, 0.82f, core_a);
                }
                // Expanding fiery fireball lobes + rising smoke ring
                const int lobes = ex.is_c4 ? 14 : 9;
                for (int k = 0; k < lobes; ++k) {
                    const f32 ang = (static_cast<f32>(k) / static_cast<f32>(lobes)) * (2.0f * math::kPi) + t * 0.6f;
                    const f32 ring_r = base_r * (0.35f + 0.38f * static_cast<f32>(k % 3) * 0.5f);
                    const f32 lift = base_r * (0.15f + 0.48f * t) + static_cast<f32>(k % 3) * (ex.is_c4 ? 18.0f : 9.0f);
                    const Vec3 lp{
                        ex.pos_yup.x + std::cos(ang) * ring_r,
                        ex.pos_yup.y + lift,
                        ex.pos_yup.z + std::sin(ang) * ring_r
                    };
                    if (t < 0.58f) {
                        const f32 fa = std::clamp(1.0f - t / 0.58f, 0.0f, 1.0f);
                        emit_sprite(lp, base_r * 0.46f, 1.0f, 0.45f + 0.35f * fa, 0.08f, fa * 0.92f);
                    }
                    // Rising warm-to-dark smoke puff
                    emit_sprite({lp.x, lp.y + base_r * 0.25f * t, lp.z},
                                base_r * 0.52f, 0.38f * fade + 0.16f, 0.26f * fade + 0.14f, 0.16f, fade * 0.55f);
                }
                explosions_[ew++] = ex;
            }
            explosions_.resize(ew);
        }
        // Render deployed CS Smoke Grenades as soft billowing translucent smoke puffs (no opaque box!)
        for (const auto& g : cs_match_.grenades()) {
            if (g.detonated && g.kind == world::CsGrenade::Kind::Smoke && g.smoke_life_s > 0.0f) {
                const Vec3 gy = physics::BspCollisionWorld::goldsrc_to_yup(g.pos_g);
                const f32 life_fade = std::clamp(g.smoke_life_s / 3.0f, 0.0f, 1.0f);
                const f32 grow = std::clamp((world::CsMatchSystem::kSmokeLifeS - g.smoke_life_s) / 1.2f, 0.25f, 1.0f);
                constexpr int kPuffs = 10;
                for (int k = 0; k < kPuffs; ++k) {
                    const f32 ang = (static_cast<f32>(k) / static_cast<f32>(kPuffs)) * (2.0f * math::kPi);
                    const f32 rad = (k == 0 ? 0.0f : (38.0f + 22.0f * static_cast<f32>(k % 3))) * grow;
                    const f32 hy = (28.0f + 24.0f * static_cast<f32>(k % 3)) * grow;
                    emit_sprite({gy.x + std::cos(ang) * rad, gy.y + hy, gy.z + std::sin(ang) * rad},
                                68.0f * grow, 0.72f, 0.74f, 0.76f, 0.38f * life_fade);
                }
            }
        }
        // Blinking red LED on planted C4
        if (cs_match_.c4_planted()) {
            const bool blink = (std::fmod(last_frame_time_ * 3.5f, 1.0f) < 0.35f);
            if (blink) {
                const Vec3 c4_y = physics::BspCollisionWorld::goldsrc_to_yup(cs_match_.c4_pos_g());
                emit_sprite({c4_y.x, c4_y.y + 6.0f, c4_y.z}, 5.5f, 1.0f, 0.10f, 0.08f, 0.95f);
            }
        }
        if (rpg_laser_dot_visible_) {
            emit_sprite(rpg_laser_dot_yup_, 4.2f, 1.0f, 0.08f, 0.05f, 0.98f);
        }
        if (!beam_trails_.empty()) {
            const Vec3 cam_eye_y = (ai_studio_open_ && ai_studio_cam_active_)
                ? ai_studio_cam_eye_yup_
                : (spec_cam_active_ ? spec_cam_eye_yup_ : player_.eye_position_yup());
            std::size_t bw = 0;
            for (std::size_t i = 0; i < beam_trails_.size(); ++i) {
                BeamTrail bt = beam_trails_[i];
                bt.life -= dt;
                if (bt.life <= 0.0f) continue;
                const f32 frac = std::clamp(bt.life / std::max(bt.max_life, 1e-3f), 0.0f, 1.0f);
                const bool is_energy = (bt.b > 0.65f && bt.r < 0.65f); // Egon / plasma jitter
                append_beam_ribbon_quads(
                    scratch_spark_verts_,
                    bt.start_yup,
                    bt.end_yup,
                    cam_eye_y,
                    2.6f + 2.2f * frac,
                    bt.r,
                    bt.g,
                    bt.b,
                    frac,
                    last_frame_time_,
                    is_energy ? 2.4f : 0.0f
                );
                beam_trails_[bw++] = bt;
            }
            beam_trails_.resize(bw);
        }
        // v0.10.0 Phase 2 + v0.10.3 AI Debug Studio: Live 3D Bot Debug Overlay
        const int bot_dbg_mode = static_cast<int>(console_.get_float("bot_debug", 0.0f));
        const bool draw_paths = (bot_dbg_mode > 0) || (ai_studio_open_ && ai_studio_show_paths_);
        const bool draw_nav = (bot_dbg_mode >= 2) || (ai_studio_open_ && ai_studio_show_nav_);
        const bool draw_pickups = ai_studio_open_ && ai_studio_show_pickups_;
        const i32 studio_sel_id = (ai_studio_open_ && ai_studio_bot_idx_ >= 0 &&
                                   ai_studio_bot_idx_ < static_cast<int>(cs_match_.bots().size()))
            ? cs_match_.bots()[static_cast<std::size_t>(ai_studio_bot_idx_)].id
            : -1;

        if (draw_paths && !cs_match_.bots().empty()) {
            const bool is_cs_dbg = (mod_manifest_.kind == formats::ModKind::CounterStrike) && !cs_match_.is_deathmatch_mode();
            for (const auto& b : cs_match_.bots()) {
                if (!b.alive) continue;
                const bool is_sel = (studio_sel_id >= 0 && b.id == studio_sel_id);
                const f32 ffa_r = ((b.id & 1) == 0) ? 0.96f : 0.20f;
                const f32 ffa_g = ((b.id & 1) == 0) ? 0.62f : 0.90f;
                const f32 ffa_b = ((b.id & 1) == 0) ? 0.14f : 0.72f;
                const f32 tr = is_sel ? 1.0f : (is_cs_dbg ? ((b.team == world::kCsTeamT) ? 1.0f : 0.25f) : ffa_r);
                const f32 tg = is_sel ? 0.86f : (is_cs_dbg ? ((b.team == world::kCsTeamT) ? 0.35f : 0.75f) : ffa_g);
                const f32 tb = is_sel ? 0.16f : (is_cs_dbg ? ((b.team == world::kCsTeamT) ? 0.20f : 1.0f) : ffa_b);

                // Overhead status beacon (Red=COMBAT, Orange=STUCK, Gold=SELECTED/COALITION, TeamColor=NAV)
                {
                    const bool is_stuck = (b.stuck_timer > 0.35f);
                    const bool is_coalition = cs_match_.is_bounty_coalition_active() &&
                                              cs_match_.ai_squad(0u).bounty().target_entity_id != b.id;
                    const f32 br = is_sel ? 1.0f : (b.cached_enemy_visible ? 1.0f : (is_stuck ? 1.0f : (is_coalition ? 1.0f : tr)));
                    const f32 bg = is_sel ? 0.92f : (b.cached_enemy_visible ? 0.15f : (is_stuck ? 0.50f : (is_coalition ? 0.85f : tg)));
                    const f32 bb = is_sel ? 0.20f : (b.cached_enemy_visible ? 0.15f : (is_stuck ? 0.05f : (is_coalition ? 0.10f : tb)));
                    const Vec3 head_y = physics::BspCollisionWorld::goldsrc_to_yup({b.pos_g.x, b.pos_g.y, b.pos_g.z + (b.crouching ? 44.0f : 78.0f)});
                    emit_sprite(head_y, (is_sel || is_stuck) ? 6.4f : 4.8f, br, bg, bb, 0.95f);
                }

                // Selected bot forward aim/FOV sight ray breadcrumbs
                if (is_sel) {
                    const f32 eye_z = b.pos_g.z + (b.crouching ? 12.0f : 28.0f);
                    const f32 cy = std::cos(b.yaw_rad);
                    const f32 sy = std::sin(b.yaw_rad);
                    for (f32 dist : {64.0f, 128.0f, 192.0f, 256.0f}) {
                        const Vec3 ray_y = physics::BspCollisionWorld::goldsrc_to_yup({
                            b.pos_g.x + cy * dist, b.pos_g.y + sy * dist, eye_z
                        });
                        emit_sprite(ray_y, 2.2f, 1.0f, 0.92f, 0.24f, 0.78f);
                    }
                }

                // Active path nodes with 3-point segment breadcrumbs
                for (std::size_t pi = b.nav_path_idx; pi < b.nav_path.size(); ++pi) {
                    const Vec3 wp_g = b.nav_path[pi];
                    const Vec3 wp_y = physics::BspCollisionWorld::goldsrc_to_yup({wp_g.x, wp_g.y, wp_g.z + 16.0f});
                    emit_sprite(wp_y, is_sel ? 4.4f : 3.8f, tr, tg, tb, 0.88f);
                    if (pi + 1u < b.nav_path.size()) {
                        const Vec3 nxt_g = b.nav_path[pi + 1u];
                        for (f32 frac : {0.25f, 0.50f, 0.75f}) {
                            const Vec3 mid_y = physics::BspCollisionWorld::goldsrc_to_yup({
                                wp_g.x + (nxt_g.x - wp_g.x) * frac,
                                wp_g.y + (nxt_g.y - wp_g.y) * frac,
                                wp_g.z + (nxt_g.z - wp_g.z) * frac + 16.0f
                            });
                            emit_sprite(mid_y, is_sel ? 2.6f : 2.0f, tr, tg, tb, 0.62f);
                        }
                    }
                }
                // Last-known threat / investigate marker (yellow/orange)
                if (b.cached_enemy_visible || b.investigate_timer > 0.0f) {
                    const Vec3 mk_g = b.cached_enemy_visible ? b.cached_enemy_pos_g : b.investigate_pos_g;
                    const Vec3 mk_y = physics::BspCollisionWorld::goldsrc_to_yup({mk_g.x, mk_g.y, mk_g.z + 40.0f});
                    emit_sprite(mk_y, 5.2f, 1.0f, 0.88f, 0.15f, 0.92f);
                }
            }
        }
        if (draw_pickups) {
            for (const auto& pk : world_sim_.pickups()) {
                if (pk.respawn_timer > 0.0f) continue;
                const bool is_wep = (pk.kind == world::PickupKind::Weapon || pk.kind == world::PickupKind::Ammo || pk.kind == world::PickupKind::Mp5GrenadeAmmo);
                const Vec3 pk_y = physics::BspCollisionWorld::goldsrc_to_yup({pk.origin_goldsrc.x, pk.origin_goldsrc.y, pk.origin_goldsrc.z + 24.0f});
                emit_sprite(pk_y, is_wep ? 4.2f : 3.6f, is_wep ? 0.24f : 0.30f, is_wep ? 0.96f : 0.68f, is_wep ? 0.42f : 1.0f, 0.85f);
            }
        }
        if (draw_nav && !cs_match_.ai_nav_graph().empty()) {
            std::vector<ai::NavDebugEdge> nav_edges;
            const Vec3 cam_g = ai_studio_cam_active_
                ? physics::BspCollisionWorld::yup_to_goldsrc(ai_studio_cam_eye_yup_)
                : player_.origin_goldsrc();
            cs_match_.ai_nav_graph().collect_debug_edges(cam_g, 768.0f, nav_edges);
            const std::size_t max_draw = std::min<std::size_t>(nav_edges.size(), 180u);
            for (std::size_t ei = 0; ei < max_draw; ++ei) {
                const auto& e = nav_edges[ei];
                const f32 dng = std::clamp(e.max_danger * 0.5f, 0.0f, 1.0f);
                const bool is_crouch = ((e.flags & ai::NavEdgeFlags::kCrouch) != 0u);
                const bool is_ladder = ((e.flags & ai::NavEdgeFlags::kLadder) != 0u);
                const bool is_jump = ((e.flags & (ai::NavEdgeFlags::kJump | ai::NavEdgeFlags::kCrouchJump)) != 0u);
                f32 r = 0.15f + 0.85f * dng;
                f32 g = 0.85f * (1.0f - dng);
                f32 b = 0.90f * (1.0f - dng);
                if (is_crouch) { r = 0.98f; g = 0.90f; b = 0.20f; }
                else if (is_ladder) { r = 0.95f; g = 0.28f; b = 0.95f; }
                else if (is_jump) { r = 0.25f; g = 0.95f; b = 0.35f; }
                const Vec3 mid_y = physics::BspCollisionWorld::goldsrc_to_yup({
                    0.5f * (e.a_g.x + e.b_g.x),
                    0.5f * (e.a_g.y + e.b_g.y),
                    0.5f * (e.a_g.z + e.b_g.z) + 8.0f
                });
                emit_sprite(mid_y, is_crouch ? 3.0f : 2.4f, r, g, b, 0.78f);
            }
        }
        const Vec3 hb_cam_y = (ai_studio_open_ && ai_studio_cam_active_)
            ? ai_studio_cam_eye_yup_
            : (spec_cam_active_ ? spec_cam_eye_yup_ : player_.eye_position_yup());
        append_bot_hitbox_debug_ribbons(hb_cam_y);
        device_->update_dynamic_sprites(scratch_spark_verts_);

        if (decals_dirty_) {
            scratch_decal_verts_.clear();
            scratch_decal_verts_.reserve(bullet_decals_.size() * 6u);
            for (const auto& q : bullet_decals_) {
                scratch_decal_verts_.insert(scratch_decal_verts_.end(), q.begin(), q.end());
            }
            device_->update_decals(scratch_decal_verts_);
            decals_dirty_ = false;
        }
    }
}

void Engine::trigger_screen_flash(f32 r, f32 g, f32 b, f32 a) noexcept {
    flash_rgba_[0] = r;
    flash_rgba_[1] = g;
    flash_rgba_[2] = b;
    flash_rgba_[3] = std::max(flash_rgba_[3], a);
}

void Engine::apply_damage(f32 amount, bool bypass_armor) {
    if (!std::isfinite(amount) || amount <= 0.0f || god_mode_ || player_dead_) {
        return;
    }
    if (!std::isfinite(health_f_)) health_f_ = 100.0f;
    if (!std::isfinite(suit_f_)) suit_f_ = 0.0f;

    f32 hp_loss = amount;
    if (!bypass_armor && suit_f_ > 0.0f) {
        // Authentic Half-Life HEV suit absorbs 80% of damage at 0.5 suit per absorbed damage point
        const f32 desired_absorb = amount * 0.80f;
        const f32 max_absorb = suit_f_ * 2.0f;
        const f32 absorbed = std::min(desired_absorb, max_absorb);
        suit_f_ = std::max(0.0f, suit_f_ - absorbed * 0.5f);
        hp_loss = amount - absorbed;
    }

    health_f_ = std::max(0.0f, health_f_ - hp_loss);
    hud_health_ = static_cast<int>(std::ceil(health_f_));
    hud_suit_ = static_cast<int>(std::ceil(suit_f_));
    if (net_server_.is_running() && net_client_.is_connected()) {
        net_server_.apply_external_damage(net_client_.local_slot(), hp_loss);
    }
    trigger_screen_flash(0.92f, 0.08f, 0.06f, std::clamp(amount / 65.0f, 0.22f, 0.65f));
    play_sound_auto({"player/pl_pain2.wav", {}, false, 0.78f, 1.0f});

    if (health_f_ <= 0.0f) {
        player_dead_ = true;
        buy_menu_open_ = false;
        flashlight_on_ = false;
        hud_health_ = 0;
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        if (mod_manifest_.kind == formats::ModKind::CounterStrike || cs_match_.is_deathmatch_mode()) {
            ++local_cs_deaths_;
        }
        local_kill_streak_ = 0;
        console_.print("Player died — press Jump or Fire to respawn.");
    }
}

world::WeaponId Engine::active_net_weapon_id() const noexcept {
    if (!mod_arsenal_.is_active()) {
        return weapons_.active_weapon();
    }
    const auto* d = mod_arsenal_.active_def();
    if (!d) return world::WeaponId::Handgun9mm;
    const std::string& cls = d->classname;
    if (cls == "weapon_c4") {
        return world::WeaponId::Satchel;
    }
    if (cls == "weapon_knife" || cls == "weapon_shield") {
        return world::WeaponId::Crowbar;
    }
    if (cls == "weapon_hegrenade" || cls == "weapon_flashbang" || cls == "weapon_smokegrenade") {
        return world::WeaponId::HandGrenade;
    }
    if (cls == "weapon_m3" || cls == "weapon_xm1014") {
        return world::WeaponId::Shotgun;
    }
    if (cls == "weapon_awp" || cls == "weapon_scout" || cls == "weapon_g3sg1" || cls == "weapon_sg550") {
        return world::WeaponId::Crossbow;
    }
    if (cls == "weapon_deagle") {
        return world::WeaponId::Magnum357;
    }
    if (d->automatic) {
        return world::WeaponId::Mp5;
    }
    return world::WeaponId::Handgun9mm;
}

void Engine::apply_cs_damage(f32 amount, f32 armor_penetration, bool headshot) {
    if (!std::isfinite(amount) || amount <= 0.0f || god_mode_ || player_dead_) return;
    if (!std::isfinite(health_f_)) health_f_ = 100.0f;
    if (!std::isfinite(suit_f_)) suit_f_ = 0.0f;
    f32 hp_loss = amount;
    const bool armored = (suit_f_ > 0.0f) && (!headshot || cs_has_helmet_);
    if (armored) {
        const f32 ratio = std::clamp(armor_penetration, 0.45f, 1.0f);
        const f32 desired_hp = amount * ratio;
        const f32 desired_armor = (amount - desired_hp) * 0.5f;
        if (desired_armor <= suit_f_) {
            suit_f_ -= desired_armor;
            hp_loss = desired_hp;
        } else {
            const f32 absorbed = suit_f_ * 2.0f;
            suit_f_ = 0.0f;
            hp_loss = std::max(0.0f, amount - absorbed);
        }
    }
    health_f_ = std::max(0.0f, health_f_ - hp_loss);
    hud_health_ = static_cast<int>(std::ceil(health_f_));
    hud_suit_ = static_cast<int>(std::ceil(suit_f_));
    if (net_server_.is_running() && net_client_.is_connected()) {
        net_server_.apply_external_damage(net_client_.local_slot(), hp_loss);
    }
    trigger_screen_flash(0.92f, 0.08f, 0.06f, std::clamp(amount / 65.0f, 0.22f, 0.65f));
    play_sound_auto({"player/pl_pain2.wav", {}, false, 0.78f, 1.0f});
    if (health_f_ <= 0.0f) {
        player_dead_ = true;
        buy_menu_open_ = false;
        flashlight_on_ = false;
        hud_health_ = 0;
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        ++local_cs_deaths_;
        local_kill_streak_ = 0;
    }
}

void Engine::respawn_player() {
    if (device_) {
        device_->request_temporal_reset();
    }
    rt_has_prev_camera_ = false;
    if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
        reset_cs_round_spawn(false);
        play_sound_auto({"items/suitchargeok1.wav", {}, false, 0.7f, 1.0f});
        return;
    }
    player_dead_ = false;
    health_f_ = 100.0f;
    suit_f_ = 25.0f;
    hud_health_ = 100;
    hud_suit_ = 25;
    drown_timer_ = 0.0f;
    flashlight_on_ = false;
    flashlight_battery_ = 100.0f;
    flash_rgba_[3] = 0.0f;
    Vec3 spawn_pos = world_info_.spawn_position;
    f32 spawn_yaw = world_info_.spawn_yaw_radians;
    if (!is_hl1_campaign_map(world_info_.map_name)) {
        if (t_spawns_.size() > 1u) {
            const std::size_t n = t_spawns_.size();
            std::size_t best_idx = (dm_spawn_cursor_++) % n;
            if (static_cast<int>(best_idx) == last_dm_spawn_idx_) {
                best_idx = (best_idx + 1u) % n;
            }
            if (!cs_match_.bots().empty()) {
                f32 best_min_dist = -1.0f;
                for (std::size_t k = 0; k < n; ++k) {
                    const std::size_t idx = (best_idx + k) % n;
                    if (static_cast<int>(idx) == last_dm_spawn_idx_) continue;
                    const Vec3 cand_g = physics::BspCollisionWorld::yup_to_goldsrc(t_spawns_[idx].eye_yup);
                    f32 min_d = 1e9f;
                    for (const auto& b : cs_match_.bots()) {
                        if (!b.alive) continue;
                        const f32 dx = b.pos_g.x - cand_g.x;
                        const f32 dy = b.pos_g.y - cand_g.y;
                        const f32 dz = b.pos_g.z - cand_g.z;
                        const f32 d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (d < min_d) min_d = d;
                    }
                    if (min_d > best_min_dist) {
                        best_min_dist = min_d;
                        best_idx = idx;
                    }
                }
            }
            last_dm_spawn_idx_ = static_cast<int>(best_idx);
            dm_spawn_cursor_ = static_cast<u32>((best_idx + 1u) % n);
            spawn_pos = t_spawns_[best_idx].eye_yup;
            spawn_yaw = t_spawns_[best_idx].yaw_rad;
        } else if (mp_spawn_points_.size() > 1u) {
            const std::size_t n = mp_spawn_points_.size();
            std::size_t idx = (dm_spawn_cursor_++) % n;
            if (static_cast<int>(idx) == last_dm_spawn_idx_) {
                idx = (idx + 1u) % n;
            }
            last_dm_spawn_idx_ = static_cast<int>(idx);
            dm_spawn_cursor_ = static_cast<u32>((idx + 1u) % n);
            spawn_pos = mp_spawn_points_[idx].eye_yup;
            spawn_yaw = mp_spawn_points_[idx].yaw;
        }
    }
    player_.spawn_at_yup(spawn_pos, spawn_yaw);
    stop_weapon_loop_sounds(false);
    beam_trails_.clear();
    explosions_.clear();
    rpg_laser_dot_visible_ = false;
    const std::string resp_map_l = formats::to_lower_ascii(world_info_.map_name);
    if (cs_match_.is_deathmatch_mode() && resp_map_l != "gsr_testchamber.bsp") {
        weapons_.reset_deathmatch_loadout();
    } else if (is_hl1_campaign_map(world_info_.map_name)) {
        weapons_.reset_empty_loadout();
    } else {
        weapons_.reset_default_loadout();
    }
    {
        std::scoped_lock lock(asset_mutex_);
        uploaded_vm_path_.clear();
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
    dyn_tex_atlas_dirty_ = true;
    upload_active_viewmodel();
    play_sound_auto({"items/suitchargeok1.wav", {}, false, 0.7f, 1.0f});
}


} // namespace gsr::runtime
