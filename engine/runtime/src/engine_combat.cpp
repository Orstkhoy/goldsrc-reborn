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
    const bool dropped_silenced = mod_arsenal_.is_silenced();
    const bool dropped_burst = mod_arsenal_.is_burst_mode();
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
        cs_match_.drop_weapon(
            dropped_cls, dropped_name, dropped_wm, drop_pos_g,
            dropped_clip, dropped_res, dropped_c4, 0.75f, &collision_,
            dropped_silenced, dropped_burst, false
        );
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
    weapons_.clear_active_satchels();
    projectiles_.clear();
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
        if (play_weapon_sound(desc) == 0u) {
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
        if (pk.is_defuse_kit) {
            cs_has_defuse_kit_ = true;
            push_pickup_notice("defuser");
            play_sound_auto({"items/kevlar.wav", {}, false, 0.72f, 1.0f});
            continue;
        }
        if (mod_arsenal_.is_active()) {
            mod_arsenal_.give_weapon_with_ammo(pk.classname, pk.clip, pk.reserve, false);
            mod_arsenal_.set_weapon_alt_flags(pk.classname, pk.silenced, pk.burst_mode);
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
        apply_cs_damage(ev.player_damage, ev.player_armor_penetration, ev.player_attacker_headshot, ev.player_hitgroup);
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

void Engine::spawn_bubbles(Vec3 low_yup, Vec3 high_yup, int count) {
    const auto share = [&] {
        spread_rng_ = spread_rng_ * 1664525u + 1013904223u;
        return static_cast<f32>((spread_rng_ >> 8) & 0xFFFFu) / 65535.0f;
    };
    const Vec3 lo{std::min(low_yup.x, high_yup.x), std::min(low_yup.y, high_yup.y), std::min(low_yup.z, high_yup.z)};
    const Vec3 hi{std::max(low_yup.x, high_yup.x), std::max(low_yup.y, high_yup.y), std::max(low_yup.z, high_yup.z)};
    for (int i = 0; i < count && sparks_.size() < 160u; ++i) { // Leaves room for sparks and debris
        SparkParticle sp{};
        sp.pos_yup = {lo.x + share() * (hi.x - lo.x), lo.y + share() * (hi.y - lo.y), lo.z + share() * (hi.z - lo.z)};
        sp.vel_yup = {(share() - 0.5f) * 12.0f, 45.0f + share() * 45.0f, (share() - 0.5f) * 12.0f};
        sp.in_water = collision_.valid() && collision_.is_in_water(physics::BspCollisionWorld::yup_to_goldsrc(sp.pos_yup));
        // Other water ends at the top of the volume
        sp.life = sp.max_life = sp.in_water ? 6.0f : std::max(0.1f, (hi.y - sp.pos_yup.y) / sp.vel_yup.y);
        sp.r = 0.75f;
        sp.g = 0.88f;
        sp.b = 0.95f;
        sp.base_size = 1.0f + share() * 1.2f;
        sp.custom_color = true;
        sp.floats = true;
        sparks_.push_back(sp);
    }
}

void Engine::spawn_funnel(const world::WorldFxEvent& fx) {
    const int count = static_cast<int>(fx.magnitude);
    const bool away = (fx.spawnflags & 1) != 0;
    for (int i = 0; i < count && sparks_.size() < 256u; ++i) {
        // Evenly spread over a ball
        const f32 up = 1.0f - 2.0f * (static_cast<f32>(i) + 0.5f) / static_cast<f32>(count);
        const f32 round = std::sqrt(1.0f - up * up);
        const f32 turn = 2.399963f * static_cast<f32>(i);
        const f32 far = fx.radius * (0.5f + 0.5f * static_cast<f32>(i % 7) / 6.0f);
        const Vec3 out{std::cos(turn) * round * far, up * far, std::sin(turn) * round * far};
        SparkParticle sp{};
        sp.life = sp.max_life = std::max(0.1f, fx.duration);
        const f32 speed = (away ? 1.0f : -1.0f) / sp.max_life;
        sp.pos_yup = away ? fx.position_yup : math::add(fx.position_yup, out);
        sp.vel_yup = {out.x * speed, out.y * speed, out.z * speed};
        sp.r = static_cast<f32>(fx.color_r) / 255.0f;
        sp.g = static_cast<f32>(fx.color_g) / 255.0f;
        sp.b = static_cast<f32>(fx.color_b) / 255.0f;
        sp.base_size = 14.0f;
        sp.custom_color = true;
        sp.floats = true;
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

} // namespace gsr::runtime
