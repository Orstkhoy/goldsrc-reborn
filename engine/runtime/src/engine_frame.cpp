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

void Engine::step_player(const physics::MoveCommand& cmd, f32 dt) {
    if (!initialized_ || !has_world_) {
        return;
    }
    if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
    const f32 raw_dt = std::min(dt, 0.05f);
    dt = raw_dt;
    last_view_yaw_ = cmd.yaw;
    last_view_pitch_ = cmd.pitch;

    // Keep ai_debug_studio CVar and runtime Studio open state synchronized
    const bool cvar_studio = console_.get_bool("ai_debug_studio", false);
    if (cvar_studio != ai_studio_open_) {
        ai_studio_open_ = cvar_studio;
        if (!ai_studio_open_) {
            ai_studio_cam_active_ = false;
            ai_studio_paused_ = false;
            ai_studio_time_scale_ = 1.0f;
        }
    }
    update_ai_debug_studio_camera(cmd, raw_dt);
    if (ai_studio_open_ && ai_studio_paused_) {
        step_sparks_and_decals(0.0f);
        return;
    }
    if (ai_studio_open_ && ai_studio_time_scale_ > 0.01f && ai_studio_time_scale_ < 0.99f) {
        dt = raw_dt * ai_studio_time_scale_;
    }

    // Decay screen tint flash (damage red / heal green / pickup amber) and hitmarker
    if (flash_rgba_[3] > 0.0f) {
        flash_rgba_[3] = std::max(0.0f, flash_rgba_[3] - dt * 1.45f);
    }
    if (hitmarker_timer_ > 0.0f) {
        hitmarker_timer_ = std::max(0.0f, hitmarker_timer_ - dt);
    }
    tick_kill_feed(dt);
    net_clock_s_ += static_cast<f64>(std::clamp(dt, 0.001f, 0.05f));
    lan_scanner_.poll(net_clock_s_);
    master_client_.poll(net_clock_s_);
    friends_.poll(net_clock_s_);
    if (net_server_.is_running()) {
        net_server_.set_bot_count(static_cast<u8>(std::clamp<std::size_t>(cs_match_.bots().size(), 0u, 31u)));
    }
    if (invite_toast_.visible) {
        invite_toast_.remaining_seconds -= dt;
        if (invite_toast_.remaining_seconds <= 0.0f) {
            invite_toast_.visible = false;
        }
    } else {
        const auto invs = friends_.pending_invites();
        if (!invs.empty()) {
            const auto& inv = invs.front();
            invite_toast_.visible = true;
            invite_toast_.invite_id = inv.invite_id;
            invite_toast_.from_name = inv.from_name.empty() ? inv.from_account_id : inv.from_name;
            invite_toast_.map_name = inv.map_name.empty() ? "Lobby" : inv.map_name;
            invite_toast_.server_address = inv.server_address;
            invite_toast_.invite_code = inv.invite_code;
            invite_toast_.remaining_seconds = 15.0f;
        }
    }
    poll_async_dns_connect();
    if (net_server_.is_running()) {
        const auto rep = world_sim_.export_replicated_states();
        std::vector<net::WorldEntityNetState> net_ents;
        net_ents.reserve(rep.size());
        for (const auto& r : rep) {
            net::WorldEntityNetState we{};
            we.entity_index = r.entity_index;
            we.state = r.state;
            we.flags = r.broken ? 1u : 0u;
            we.progress_q8 = static_cast<u8>(std::clamp(std::round(r.progress * 255.0f), 0.0f, 255.0f));
            net_ents.push_back(we);
        }
        net_server_.set_world_entity_states(std::move(net_ents));
        net_server_.tick(collision_, net_clock_s_, dt);
        if (auto next_map = net_server_.take_pending_map_change()) {
            pending_changelevel_ = *next_map;
        }
    }

    audio_.set_master_volume(console_.get_float("volume", 0.8f));
    audio_.set_muted(console_.get_bool("snd_mute", false));

    const bool is_cs_mode = (mod_manifest_.kind == formats::ModKind::CounterStrike && mod_arsenal_.is_active());
    if (is_cs_mode) {
        // Handle sv_restart / sv_restartround CVar trigger
        const f32 req_restart = std::max(console_.get_float("sv_restart", 0.0f),
                                         console_.get_float("sv_restartround", 0.0f));
        if (req_restart > 0.0f) {
            cs_restart_timer_ = std::clamp(req_restart, 0.1f, 60.0f);
            console_.set_cvar("sv_restart", "0");
            console_.set_cvar("sv_restartround", "0");
            console_.print("The game will restart in " + std::to_string(static_cast<int>(std::ceil(cs_restart_timer_))) + " SECOND(S)");
        }
        if (cs_restart_timer_ > 0.0f) {
            cs_restart_timer_ -= dt;
            if (cs_restart_timer_ <= 0.0f) {
                cs_restart_timer_ = 0.0f;
                cs_round_.set_freeze_time(console_.get_float("mp_freezetime", 3.0f));
                cs_round_.set_round_time(console_.get_float("mp_roundtime", 2.5f) * 60.0f);
                cs_round_.set_c4_timer(console_.get_float("mp_c4timer", 45.0f));
                cs_round_.reset();
                mod_arsenal_.set_money(static_cast<int>(console_.get_float("mp_startmoney", 800.0f)));
                reset_cs_round_spawn(true);
                console_.print("Game Commencing!");
            }
        }

        // Sync CS round CVars and step round state machine (runs even while dead so round resets!)
        cs_round_.set_freeze_time(console_.get_float("mp_freezetime", 3.0f));
        cs_round_.set_round_time(console_.get_float("mp_roundtime", 2.5f) * 60.0f);
        // Keep CsRoundManager's C4 timer slightly above CsMatchSystem so CsMatchSystem is the single authoritative detonator
        if (!cs_match_.c4_planted()) {
            cs_round_.set_c4_timer(console_.get_float("mp_c4timer", 45.0f) + 2.0f);
        }
        const int ct_bots_alive = cs_match_.alive_ct_bots();
        const int t_bots_alive = cs_match_.alive_t_bots();
        const bool has_bots = !cs_match_.bots().empty();
        const bool ct_alive = (!cs_spectating_ && cs_player_team_ == 2u && !player_dead_) || (ct_bots_alive > 0) || (!has_bots && (cs_spectating_ || cs_player_team_ != 2u));
        const bool t_alive = (!cs_spectating_ && cs_player_team_ == 1u && !player_dead_) || (t_bots_alive > 0) || (!has_bots && (cs_spectating_ || cs_player_team_ != 1u));
        if (cs_round_.step(dt, ct_alive, t_alive, cs_match_.has_hostages())) {
            const auto& rev = cs_round_.last_event();
            if (rev.round_ended) {
                const int award = (cs_player_team_ == 2u) ? rev.ct_money_award : rev.t_money_award;
                mod_arsenal_.add_money(award);
                if (!rev.banner.empty()) {
                    console_.print(rev.banner + " (+$" + std::to_string(award) + ")");
                }
                play_sound_auto({rev.ct_won ? "radio/ctwin.wav" : "radio/terwin.wav", {}, false, 0.80f, 1.0f});
            } else if (rev.new_round_started) {
                reset_cs_round_spawn(false);
                play_sound_auto({"radio/locknload.wav", {}, false, 0.75f, 1.0f});
            } else if (rev.freeze_ended) {
                play_sound_auto({"radio/com_go.wav", {}, false, 0.75f, 1.0f});
            }
        }
    }

    if (is_cs_mode && cs_round_.is_live()) {
        cs_round_elapsed_s_ += dt;
    }
    if (flash_blind_timer_ > 0.0f) {
        flash_blind_timer_ = std::max(0.0f, flash_blind_timer_ - dt);
        const f32 frac = (flash_blind_max_ > 1e-3f) ? std::clamp(flash_blind_timer_ / flash_blind_max_, 0.0f, 1.0f) : 0.0f;
        flash_rgba_[0] = 1.0f;
        flash_rgba_[1] = 1.0f;
        flash_rgba_[2] = 1.0f;
        flash_rgba_[3] = std::clamp(frac * 1.45f, 0.0f, 1.0f);
    }

    if (player_dead_) {
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        // Keep C4 countdown/detonation, bots, hostages, grenades & explosions ticking while dead!
        if (is_cs_mode) {
            const Vec3 p_g = player_.origin_goldsrc();
            const Vec3 p_eye_g = physics::BspCollisionWorld::yup_to_goldsrc(player_.eye_position_yup());
            const bool ff = console_.get_bool("mp_friendlyfire", false);
            world::CsMatchEvents mev{};
            cs_match_.step_player_c4(p_g, cs_player_team_, false, false, false, dt, mev, &collision_, false);
            cs_match_.step_hostages(p_g, collision_, dt, mev, false, cs_player_team_);
            cs_match_.step_grenades(collision_, p_eye_g, {1.0f, 0.0f, 0.0f}, dt, mev, ff, cs_player_team_);
            cs_match_.step_bots(collision_, p_g, p_eye_g, cs_player_team_, false, cs_round_.is_freeze_time(), dt, mev);
            for (std::size_t bi = 0; bi < cs_match_.bots().size(); ++bi) {
                const auto& b = cs_match_.bots()[bi];
                if (!b.alive) continue;
                if (auto tp = world_sim_.check_teleport_overlap(b.pos_g, 16.0f, 36.0f)) {
                    cs_match_.teleport_bot(bi, tp->first, tp->second);
                }
            }
            apply_cs_match_events(mev);
        }
        if (!is_cs_mode) {
            if (!cs_match_.bots().empty() && !is_hl1_campaign_map(world_info_.map_name)) {
                const Vec3 p_g = player_.origin_goldsrc();
                const Vec3 p_eye_g = physics::BspCollisionWorld::yup_to_goldsrc(player_.eye_position_yup());
                world::CsMatchEvents mev{};
                {
                    std::vector<ai::PickupView> dm_pks;
                    const auto& w_pickups = world_sim_.pickups();
                    dm_pks.reserve(w_pickups.size());
                    for (std::size_t pi = 0; pi < w_pickups.size(); ++pi) {
                        const auto& pk = w_pickups[pi];
                        ai::PickupView pv{};
                        pv.entity_id = static_cast<i32>(pi);
                        pv.origin_g = pk.origin_goldsrc;
                        pv.available = (pk.respawn_timer <= 0.0f);
                        pv.is_charger = false;
                        pv.respawn_remaining_s = pk.respawn_timer;
                        if (pk.kind == world::PickupKind::Health) {
                            pv.health_value = static_cast<f32>(pk.amount);
                        } else if (pk.kind == world::PickupKind::Battery || pk.kind == world::PickupKind::Suit) {
                            pv.armor_value = static_cast<f32>(pk.amount);
                        } else if (pk.kind == world::PickupKind::Weapon) {
                            pv.weapon_slot = static_cast<u8>(pk.weapon);
                            pv.is_ammo = false;
                            pv.weapon_value = world::CsMatchSystem::dm_weapon_tier_score(pk.weapon) * 50.0f;
                        } else if (pk.kind == world::PickupKind::Ammo || pk.kind == world::PickupKind::Mp5GrenadeAmmo) {
                            pv.weapon_slot = static_cast<u8>(pk.weapon);
                            pv.is_ammo = true;
                            pv.ammo_value = static_cast<f32>(pk.amount);
                        }
                        dm_pks.push_back(pv);
                    }
                    cs_match_.set_dm_pickups(std::move(dm_pks));
                }
                cs_match_.step_bots(collision_, p_g, p_eye_g, cs_player_team_, false, false, dt, mev);
                for (std::size_t bi = 0; bi < cs_match_.bots().size(); ++bi) {
                    const auto& b = cs_match_.bots()[bi];
                    if (!b.alive) continue;
                    world::WorldSimulation::PickupItem collected{};
                    if (world_sim_.try_collect_pickup_for_actor(
                            b.pos_g,
                            [&](const world::WorldSimulation::PickupItem& item) {
                                return cs_match_.bot_needs_dm_pickup(bi, item.kind, item.weapon);
                            },
                            collected)) {
                        (void)cs_match_.apply_dm_pickup_to_bot(bi, collected.kind, collected.weapon, collected.amount);
                    }
                }
                apply_cs_match_events(mev);
            }
            step_projectiles(dt, physics::BspCollisionWorld::yup_to_goldsrc(player_.eye_position_yup()), {1.0f, 0.0f, 0.0f});
        }
        step_sparks_and_decals(dt);
        {
            const f32 cp_dead = std::cos(cmd.pitch);
            const Vec3 dead_look{cp_dead * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp_dead * std::cos(cmd.yaw)};
            world_sim_.step(player_.origin_goldsrc(), player_.eye_position_yup(), dead_look, false, dt, &collision_, false);
            step_world_sound_fx_and_sentences(dt);
        }
        if (net_client_.state() != net::ClientConnState::Disconnected) {
            constexpr f32 kNetCmdStep = 0.01f; // 100 Hz fixed-step matching PlayerMove
            if (cmd.jump) net_cmd_pending_buttons_ |= net::kBtnJump;
            if (cmd.fire) net_cmd_pending_buttons_ |= net::kBtnFire;
            if (cmd.alt_fire) net_cmd_pending_buttons_ |= net::kBtnAltFire;
            if (cmd.use) net_cmd_pending_buttons_ |= net::kBtnUse;
            if (cmd.reload) net_cmd_pending_buttons_ |= net::kBtnReload;
            net_cmd_accum_s_ = std::min(net_cmd_accum_s_ + dt, kNetCmdStep * 4.0f);
            while (net_cmd_accum_s_ >= kNetCmdStep) {
                net_cmd_accum_s_ -= kNetCmdStep;
                physics::MoveCommand net_cmd = cmd;
                net_cmd.jump = net_cmd.jump || ((net_cmd_pending_buttons_ & net::kBtnJump) != 0u);
                net_cmd.fire = net_cmd.fire || ((net_cmd_pending_buttons_ & net::kBtnFire) != 0u);
                net_cmd.alt_fire = net_cmd.alt_fire || ((net_cmd_pending_buttons_ & net::kBtnAltFire) != 0u);
                net_cmd.use = net_cmd.use || ((net_cmd_pending_buttons_ & net::kBtnUse) != 0u);
                net_cmd.reload = net_cmd.reload || ((net_cmd_pending_buttons_ & net::kBtnReload) != 0u);
                net_cmd_pending_buttons_ = 0u;
                net_client_.send_user_cmd(net_cmd, static_cast<u8>(active_net_weapon_id()), kNetCmdStep, net_clock_s_, player_.origin_goldsrc());
            }
            net_client_.poll(net_clock_s_);
            if (net_client_.is_connected()) {
                net_client_.tick(dt);
                if (console_.get_bool("voice_enable", true)) {
                    for (const auto& vp : net_client_.consume_voice_packets()) {
                        audio_.push_voice_pcm(vp.pcm_16k.data(), vp.pcm_16k.size(), 16000u, vp.sender_slot);
                    }
                } else {
                    (void)net_client_.consume_voice_packets();
                }
                drain_net_client_events();
            }
            if (const auto* ls = net_client_.local_player_state(); ls != nullptr) {
                hud_health_ = static_cast<int>(ls->health);
                hud_suit_ = static_cast<int>(ls->armor);
                health_f_ = static_cast<f32>(hud_health_);
                suit_f_ = static_cast<f32>(hud_suit_);
                if ((ls->flags & net::kStateAlive) != 0u) {
                    player_dead_ = false;
                    net_client_.reconcile_local_player(player_, collision_);
                }
            }
        } else if ((cmd.jump || cmd.fire) && !cs_spectating_ && !(is_cs_mode && !cs_match_.bots().empty())) {
            respawn_player();
        }
        if (step_compat_bridges_and_changelevel(cmd, dt)) {
            return;
        }

        // CS 1.6 Spectator Camera Controller (Space: cycle mode, LMB/RMB: cycle target, WASD in Free Look)
        spec_cam_active_ = (is_cs_mode && (cs_spectating_ || !cs_match_.bots().empty()));
        if (spec_cam_active_) {
            if (cmd.jump && !spec_prev_jump_) {
                cycle_spectator_cam_mode();
            }
            if (cmd.fire && !spec_prev_fire_) {
                cycle_spectator_target(+1);
            }
            if (cmd.alt_fire && !spec_prev_alt_fire_) {
                cycle_spectator_target(-1);
            }
            spec_prev_jump_ = cmd.jump;
            spec_prev_fire_ = cmd.fire;
            spec_prev_alt_fire_ = cmd.alt_fire;

            const auto& bots = cs_match_.bots();
            const world::CsBot* target = nullptr;
            if (!bots.empty()) {
                if (spec_target_idx_ < 0 || spec_target_idx_ >= static_cast<int>(bots.size()) ||
                    !bots[static_cast<std::size_t>(spec_target_idx_)].alive) {
                    for (std::size_t bi = 0; bi < bots.size(); ++bi) {
                        if (bots[bi].alive) {
                            spec_target_idx_ = static_cast<int>(bi);
                            break;
                        }
                    }
                }
                if (spec_target_idx_ >= 0 && spec_target_idx_ < static_cast<int>(bots.size())) {
                    target = &bots[static_cast<std::size_t>(spec_target_idx_)];
                }
            }

            if (spec_cam_mode_ == SpectatorCamMode::FreeLook || target == nullptr) {
                const f32 speed = cmd.crouch ? 240.0f : 560.0f;
                const f32 cp = std::cos(cmd.pitch);
                const Vec3 fwd{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};
                const Vec3 right{std::cos(cmd.yaw), 0.0f, std::sin(cmd.yaw)};
                if (spec_cam_eye_yup_.x == 0.0f && spec_cam_eye_yup_.y == 0.0f && spec_cam_eye_yup_.z == 0.0f) {
                    spec_cam_eye_yup_ = player_.eye_position_yup();
                }
                spec_cam_eye_yup_.x += (fwd.x * cmd.forward + right.x * cmd.right) * speed * dt;
                spec_cam_eye_yup_.y += (fwd.y * cmd.forward + right.y * cmd.right) * speed * dt;
                spec_cam_eye_yup_.z += (fwd.z * cmd.forward + right.z * cmd.right) * speed * dt;
                spec_cam_yaw_ = cmd.yaw;
                spec_cam_pitch_ = cmd.pitch;
                spec_target_name_.clear();
                spec_target_hp_ = 0;
                spec_target_team_ = 0;
            } else {
                spec_target_name_ = target->name;
                spec_target_hp_ = static_cast<int>(std::max(0.0f, target->health));
                spec_target_team_ = target->team;
                const Vec3 bot_eye_g{target->pos_g.x, target->pos_g.y, target->pos_g.z + 28.0f};
                const Vec3 bot_eye_yup = physics::BspCollisionWorld::goldsrc_to_yup(bot_eye_g);
                if (spec_cam_mode_ == SpectatorCamMode::FirstPerson) {
                    spec_cam_eye_yup_ = bot_eye_yup;
                    spec_cam_yaw_ = target->yaw_rad;
                    spec_cam_pitch_ = 0.0f;
                } else {
                    // Third-Person Chase Cam (player mouse orbits around bot, wall-clamped via trace_hull)
                    const f32 cp = std::cos(cmd.pitch);
                    const Vec3 look_yup{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};
                    const f32 chase_dist = 92.0f;
                    const Vec3 desired_yup{
                        bot_eye_yup.x - look_yup.x * chase_dist,
                        bot_eye_yup.y - look_yup.y * chase_dist + 12.0f,
                        bot_eye_yup.z - look_yup.z * chase_dist
                    };
                    const Vec3 desired_g = physics::BspCollisionWorld::yup_to_goldsrc(desired_yup);
                    const auto tr = collision_.trace_hull(bot_eye_g, desired_g, 0u);
                    const Vec3 clamped_g = (tr.fraction < 1.0f && !tr.all_solid)
                        ? Vec3{
                            bot_eye_g.x + (desired_g.x - bot_eye_g.x) * std::max(0.15f, tr.fraction - 0.08f),
                            bot_eye_g.y + (desired_g.y - bot_eye_g.y) * std::max(0.15f, tr.fraction - 0.08f),
                            bot_eye_g.z + (desired_g.z - bot_eye_g.z) * std::max(0.15f, tr.fraction - 0.08f)
                          }
                        : desired_g;
                    spec_cam_eye_yup_ = physics::BspCollisionWorld::goldsrc_to_yup(clamped_g);
                    spec_cam_yaw_ = cmd.yaw;
                    spec_cam_pitch_ = cmd.pitch;
                }
            }
            audio_.update_listener(spec_cam_eye_yup_, spec_cam_yaw_, spec_cam_pitch_);
        } else {
            audio_.update_listener(player_.eye_position_yup(), cmd.yaw, cmd.pitch);
        }
        return;
    }
    spec_cam_active_ = false;

    physics::MoveParams mp{};
    mp.gravity          = console_.get_float("sv_gravity", 800.0f);
    mp.sv_gravity       = mp.gravity;
    mp.max_speed        = console_.get_float("sv_maxspeed", 320.0f);
    mp.friction         = console_.get_float("sv_friction", 4.0f);
    mp.sv_friction      = mp.friction;
    const f32 raw_accel = console_.get_float("sv_accelerate", 10.0f);
    // Vanilla Counter-Strike 1.6 uses sv_accelerate 5 (HL1 uses 10)
    mp.accelerate       = (is_cs_mode && std::abs(raw_accel - 10.0f) < 0.01f) ? 5.0f : raw_accel;
    mp.sv_accelerate    = mp.accelerate;
    mp.air_accelerate   = console_.get_float("sv_airaccelerate", 10.0f);
    mp.sv_airaccelerate = mp.air_accelerate;
    mp.sv_stopspeed     = console_.get_float("sv_stopspeed", 100.0f);
    mp.sv_stepsize      = console_.get_float("sv_stepsize", 18.0f);
    mp.cs_movement      = is_cs_mode;
    mp.frozen           = is_cs_mode && (cs_round_.is_freeze_time() || cs_match_.planting_active() || cs_match_.defusing_active());
    mp.auto_bhop        = console_.get_bool("sv_autobunnyhopping", false);
    mp.weapon_max_speed = mod_arsenal_.is_active() ? mod_arsenal_.active_max_speed() : 250.0f;
    player_.set_params(mp);

    const f32 cp = std::cos(cmd.pitch);
    const Vec3 look_dir_yup{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};

    // Detect moving brush entity under the player's feet BEFORE advancing world movers
    i32 ground_entity_id = -1;
    if (!player_.is_noclip() && player_.is_on_ground()) {
        const Vec3 p_org = player_.origin_goldsrc();
        const u32 hull = player_.is_crouching() ? 3u : 1u;
        const auto ground_tr = collision_.trace_hull(p_org, {p_org.x, p_org.y, p_org.z - 2.0f}, hull);
        if (ground_tr.fraction < 1.0f && ground_tr.hit_entity_id > 0) {
            ground_entity_id = ground_tr.hit_entity_id;
        }
    }

    // Step world movers (trams, trains, plats, doors) BEFORE player_.step
    world_sim_.step(player_.origin_goldsrc(), player_.eye_position_yup(), look_dir_yup, cmd.use, dt, &collision_, player_.is_crouching());

    // Carry the standing player smoothly (translation + tangential rotation) with the moving platform/tram
    Vec3 last_carry{0.0f, 0.0f, 0.0f};
    if (ground_entity_id > 0 && !player_.is_noclip() && player_.is_on_ground()) {
        Vec3 carry = world_sim_.entity_frame_delta(ground_entity_id);
        const f32 dyaw = world_sim_.entity_yaw_delta(ground_entity_id);
        if (std::abs(dyaw) > 1e-6f) {
            const Vec3 new_pivot = world_sim_.entity_world_pivot(ground_entity_id);
            const Vec3 old_pivot{new_pivot.x - carry.x, new_pivot.y - carry.y, new_pivot.z - carry.z};
            const Vec3 p_org = player_.origin_goldsrc();
            const f32 rx = p_org.x - old_pivot.x;
            const f32 ry = p_org.y - old_pivot.y;
            const f32 c = std::cos(dyaw);
            const f32 s = std::sin(dyaw);
            carry.x += (rx * c - ry * s) - rx;
            carry.y += (rx * s + ry * c) - ry;
        }
        last_carry = carry;
        if (std::abs(carry.x) > 1e-6f || std::abs(carry.y) > 1e-6f || std::abs(carry.z) > 1e-6f) {
            player_.translate_goldsrc(carry);
            if (dt > 1e-4f) {
                player_.set_base_velocity_goldsrc({carry.x / dt, carry.y / dt, carry.z / dt});
            }
        } else {
            player_.clear_base_velocity();
        }
    } else if (player_.is_on_ground()) {
        player_.clear_base_velocity();
    }

    // Apply trigger_gravity and trigger_push / func_conveyor forces
    player_.set_gravity_scale(world_sim_.player_gravity_scale());
    for (const auto& push : world_sim_.take_push_events()) {
        if (player_.is_noclip()) continue;
        if (push.additive) {
            player_.apply_trigger_push_goldsrc(push.velocity_goldsrc, dt, push.once_impulse);
        } else {
            player_.translate_goldsrc({
                push.velocity_goldsrc.x * dt,
                push.velocity_goldsrc.y * dt,
                push.velocity_goldsrc.z * dt
            });
        }
    }

    const auto dynamic_solids = world_sim_.collect_solid_boxes();
    collision_.set_dynamic_solids(dynamic_solids);

    // SV_PushMove: if a moving tram/door/platform swept into an airborne or standing player, push cleanly
    if (!player_.is_noclip()) {
        if (std::abs(last_carry.x) > 1e-6f || std::abs(last_carry.y) > 1e-6f || std::abs(last_carry.z) > 1e-6f) {
            (void)player_.resolve_moving_solid_push(collision_, last_carry);
        } else {
            for (const auto& box : dynamic_solids) {
                const Vec3 fd = world_sim_.entity_frame_delta(box.entity_id);
                if (fd.x * fd.x + fd.y * fd.y + fd.z * fd.z > 1e-6f) {
                    if (player_.resolve_moving_solid_push(collision_, fd)) {
                        break;
                    }
                }
            }
        }
    }

    player_.step(collision_, cmd, dt);

    const auto& ev = player_.last_events();
    const bool footsteps_on = console_.get_bool("snd_footsteps", true);
    if (footsteps_on) {
        static constexpr const char* kStepWavs[4] = {
            "player/pl_step1.wav", "player/pl_step2.wav", "player/pl_step3.wav", "player/pl_step4.wav"
        };
        static constexpr const char* kLadderWavs[4] = {
            "player/pl_ladder1.wav", "player/pl_ladder2.wav", "player/pl_ladder3.wav", "player/pl_ladder4.wav"
        };
        static constexpr const char* kWadeWavs[4] = {
            "player/pl_wade1.wav", "player/pl_wade2.wav", "player/pl_wade3.wav", "player/pl_wade4.wav"
        };
        if (ev.jumped) {
            // Authentic GoldSrc HL1 / CS 1.6 uses subtle concrete push-off step on jump (no synthetic boing)
            const u32 idx = (++footstep_toggle_) & 3u;
            play_sound_auto({kStepWavs[idx], {}, false, 0.40f, 1.04f});
        }
        if (ev.landed) {
            if (ev.land_speed > 580.0f) {
                play_sound_auto({((++footstep_toggle_) & 1u) ? "player/pl_fallpain1.wav" : "player/pl_fallpain3.wav", {}, false, 0.85f, 1.0f});
            } else {
                const f32 vol = std::clamp(ev.land_speed / 460.0f, 0.35f, 0.85f);
                const u32 idx = (++footstep_toggle_) & 3u;
                play_sound_auto({kStepWavs[idx], {}, false, vol, 0.92f});
            }
        }
        if (ev.entered_water || ev.exited_water) {
            play_sound_auto({ev.entered_water ? "player/pl_splash1.wav" : "player/pl_splash2.wav", {}, false, 0.72f, 1.0f});
        }
        if (ev.footstep) {
            const u32 idx = (++footstep_toggle_) & 3u;
            play_sound_auto({kStepWavs[idx], {}, false, 0.48f, (idx & 1u) ? 0.98f : 1.03f});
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

    // Emit local player movement sounds into the AI hearing bus so bots hear footsteps/jumps around corners (#42)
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

    // Authentic GoldSrc fall damage (> 580 ups impact speed, bypassed in noclip/water)
    if (ev.landed && !player_.is_noclip() && player_.water_level() == 0 && ev.land_speed > 580.0f) {
        const f32 fall_dmg = (ev.land_speed - 580.0f) * (100.0f / (1024.0f - 580.0f));
        if (fall_dmg >= 1.0f) {
            apply_damage(fall_dmg, true);
        }
    }

    // Underwater drowning (after 12 seconds submerged)
    if (player_.water_level() >= 3 && !player_.is_noclip()) {
        drown_timer_ += dt;
        if (drown_timer_ >= 12.0f) {
            drown_timer_ = 10.0f;
            apply_damage(5.0f, true);
        }
    } else {
        drown_timer_ = 0.0f;
    }

    // HEV Flashlight battery drain / recharge
    if (flashlight_on_) {
        flashlight_battery_ = std::max(0.0f, flashlight_battery_ - 6.5f * dt);
        if (suit_f_ > 0.0f) {
            suit_f_ = std::max(0.0f, suit_f_ - 0.35f * dt);
            hud_suit_ = static_cast<i32>(std::round(suit_f_));
        }
        if (flashlight_battery_ <= 0.0f) {
            flashlight_on_ = false;
        }
    } else if (flashlight_battery_ < 100.0f) {
        flashlight_battery_ = std::min(100.0f, flashlight_battery_ + 10.0f * dt);
    }

    const Vec3 eye_yup = player_.eye_position_yup();

    // v0.9.4 Half-Life 1 Deathmatch Offline Bots (strictly disabled on HL1 single-player campaign maps)
    if (!is_cs_mode) {
        if (is_hl1_campaign_map(world_info_.map_name)) {
            if (!cs_match_.bots().empty()) {
                (void)cs_match_.kick_bots("all");
                console_.set_cvar("bot_quota", "0");
            }
        } else {
            if (!cs_match_.is_deathmatch_mode()) {
                cs_match_.set_deathmatch_mode(true);
            }
            const int want_quota = std::clamp(static_cast<int>(console_.get_float("bot_quota", 0.0f)), 0, world::CsMatchSystem::kMaxBots);
            if (want_quota != cs_match_.bot_settings().bot_quota) {
                cs_match_.set_bot_quota(want_quota, world::kCsTeamNone);
            }
            if (!cs_match_.bots().empty()) {
                cs_match_.set_bot_difficulty(static_cast<int>(console_.get_float("bot_difficulty", 1.0f)));
                cs_match_.set_bot_stop(console_.get_bool("bot_stop", false));
                cs_match_.set_bot_freeze(console_.get_bool("bot_freeze", false));
                const f32 raw_aggr = console_.get_float("bot_aggression", -1.0f);
                const f32 want_aggr = (!std::isfinite(raw_aggr) || raw_aggr < 0.0f) ? -1.0f : std::clamp(raw_aggr, 0.0f, 1.0f);
                if (std::abs(want_aggr - cs_match_.bot_settings().bot_aggression) > 1e-3f) {
                    cs_match_.set_bot_aggression(want_aggr);
                }
                const f32 raw_tw = console_.get_float("bot_teamwork", -1.0f);
                const f32 want_tw = (!std::isfinite(raw_tw) || raw_tw < 0.0f) ? -1.0f : std::clamp(raw_tw, 0.0f, 1.0f);
                if (std::abs(want_tw - cs_match_.bot_settings().bot_teamwork) > 1e-3f) {
                    cs_match_.set_bot_teamwork(want_tw);
                }
                const Vec3 p_g = player_.origin_goldsrc();
                const Vec3 p_eye_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);
                world::CsMatchEvents mev{};
                // v0.10.3: Sync live HL1 DM pickups (with WeaponId slot, ammo flag & respawn timer) + player stats
                {
                    std::vector<ai::PickupView> dm_pks;
                    const auto& w_pickups = world_sim_.pickups();
                    dm_pks.reserve(w_pickups.size());
                    for (std::size_t pi = 0; pi < w_pickups.size(); ++pi) {
                        const auto& pk = w_pickups[pi];
                        ai::PickupView pv{};
                        pv.entity_id = static_cast<i32>(pi);
                        pv.origin_g = pk.origin_goldsrc;
                        pv.available = (pk.respawn_timer <= 0.0f);
                        pv.is_charger = false;
                        pv.respawn_remaining_s = pk.respawn_timer;
                        if (pk.kind == world::PickupKind::Health) {
                            pv.health_value = static_cast<f32>(pk.amount);
                        } else if (pk.kind == world::PickupKind::Battery || pk.kind == world::PickupKind::Suit) {
                            pv.armor_value = static_cast<f32>(pk.amount);
                        } else if (pk.kind == world::PickupKind::Weapon) {
                            pv.weapon_slot = static_cast<u8>(pk.weapon);
                            pv.is_ammo = false;
                            pv.weapon_value = world::CsMatchSystem::dm_weapon_tier_score(pk.weapon) * 50.0f;
                        } else if (pk.kind == world::PickupKind::Ammo || pk.kind == world::PickupKind::Mp5GrenadeAmmo) {
                            pv.weapon_slot = static_cast<u8>(pk.weapon);
                            pv.is_ammo = true;
                            pv.ammo_value = static_cast<f32>(pk.amount);
                        }
                        dm_pks.push_back(pv);
                    }
                    cs_match_.set_dm_pickups(std::move(dm_pks));
                    cs_match_.set_player_match_stats(local_cs_kills_, local_kill_streak_, console_.get_string("name", "Player"));
                }
                cs_match_.step_bots(collision_, p_g, p_eye_g, world::kCsTeamNone, !player_dead_, false, dt, mev);
                for (std::size_t bi = 0; bi < cs_match_.bots().size(); ++bi) {
                    const auto& b = cs_match_.bots()[bi];
                    if (!b.alive) continue;
                    world::WorldSimulation::PickupItem collected{};
                    if (world_sim_.try_collect_pickup_for_actor(
                            b.pos_g,
                            [&](const world::WorldSimulation::PickupItem& item) {
                                return cs_match_.bot_needs_dm_pickup(bi, item.kind, item.weapon);
                            },
                            collected)) {
                        (void)cs_match_.apply_dm_pickup_to_bot(bi, collected.kind, collected.weapon, collected.amount);
                    }
                    if (const auto tp = world_sim_.check_teleport_overlap(b.pos_g)) {
                        cs_match_.teleport_bot(bi, tp->first, tp->second);
                    }
                }
                apply_cs_match_events(mev);
                // Individual bots auto-respawn after 3s at rotating DM spawnpoints inside cs_match_.step_bots()
            }
        }
    }

    // v0.8.17 Counter-Strike Offline Bots, C4 Plant/Defuse, Hostages, Grenades & Weapon Pickups
    if (is_cs_mode) {
        if (cs_match_.is_deathmatch_mode()) {
            cs_match_.set_deathmatch_mode(false);
        }
        if (cs_match_.is_bounty_coalition_enabled()) {
            cs_match_.set_bounty_coalition_enabled(false);
        }
        const int want_quota = std::clamp(static_cast<int>(console_.get_float("bot_quota", 0.0f)), 0, world::CsMatchSystem::kMaxBots);
        if (want_quota != cs_match_.bot_settings().bot_quota) {
            cs_match_.set_bot_quota(want_quota, cs_player_team_);
        }
        cs_match_.set_bot_difficulty(static_cast<int>(console_.get_float("bot_difficulty", 1.0f)));
        cs_match_.set_bot_stop(console_.get_bool("bot_stop", false));
        cs_match_.set_bot_freeze(console_.get_bool("bot_freeze", false));
        const f32 raw_aggr = console_.get_float("bot_aggression", -1.0f);
        const f32 want_aggr = (!std::isfinite(raw_aggr) || raw_aggr < 0.0f) ? -1.0f : std::clamp(raw_aggr, 0.0f, 1.0f);
        if (std::abs(want_aggr - cs_match_.bot_settings().bot_aggression) > 1e-3f) {
            cs_match_.set_bot_aggression(want_aggr);
        }
        const f32 raw_tw = console_.get_float("bot_teamwork", -1.0f);
        const f32 want_tw = (!std::isfinite(raw_tw) || raw_tw < 0.0f) ? -1.0f : std::clamp(raw_tw, 0.0f, 1.0f);
        if (std::abs(want_tw - cs_match_.bot_settings().bot_teamwork) > 1e-3f) {
            cs_match_.set_bot_teamwork(want_tw);
        }
        const Vec3 p_g = player_.origin_goldsrc();
        const Vec3 p_eye_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);
        const Vec3 p_fwd_g = physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup);
        world::CsMatchEvents mev{};
        const auto* active_d = mod_arsenal_.is_active() ? mod_arsenal_.active_def() : nullptr;
        const bool holding_c4_fire = (active_d != nullptr && active_d->classname == "weapon_c4" && cmd.fire && !buy_menu_open_);
        const bool ff = console_.get_bool("mp_friendlyfire", false);
        cs_match_.step_player_c4(p_g, cs_player_team_, holding_c4_fire, cmd.use, cs_has_defuse_kit_, dt, mev, &collision_, player_.is_on_ground());
        if (cmd.use && !prev_use_pressed_) {
            (void)cs_match_.try_use_hostage(p_g, cs_player_team_, mev);
        }
        cs_match_.step_hostages(p_g, collision_, dt, mev, !player_dead_, cs_player_team_);
        cs_match_.step_grenades(collision_, p_eye_g, p_fwd_g, dt, mev, ff, cs_player_team_);
        bool has_primary = false, has_pistol = false;
        if (mod_arsenal_.is_active()) {
            for (u32 idx : mod_arsenal_.owned_weapons()) {
                const u8 sl = mod_arsenal_.catalog()[idx].hud_slot;
                if (sl == 1u) has_primary = true;
                else if (sl == 2u) has_pistol = true;
            }
        }
        (void)cs_match_.try_pickup_weapons(p_g, cs_player_team_, has_primary, has_pistol, dt, mev);
        cs_match_.step_bots(
            collision_,
            p_g,
            p_eye_g,
            cs_player_team_,
            !player_dead_,
            cs_round_.is_freeze_time(),
            dt,
            mev
        );
        for (std::size_t bi = 0; bi < cs_match_.bots().size(); ++bi) {
            const auto& b = cs_match_.bots()[bi];
            if (!b.alive) continue;
            if (auto tp = world_sim_.check_teleport_overlap(b.pos_g, 16.0f, 36.0f)) {
                cs_match_.teleport_bot(bi, tp->first, tp->second);
            }
        }
        apply_cs_match_events(mev);
    }
    prev_use_pressed_ = cmd.use;


    // Step weapons (ModArsenal for CS/mods, WeaponArsenal for Half-Life 1)
    world::WeaponFireEvent fire_ev{};
    std::string aux_sound;
    bool fired = false;
    std::string pre_step_mod_cls;
    if (mod_arsenal_.is_active()) {
        if (const auto* pre_d = mod_arsenal_.active_def()) {
            pre_step_mod_cls = pre_d->classname;
        }
        world::ModFireEvent mev{};
        const bool cs_block_weapons = buy_menu_open_ || (is_cs_mode && (cs_round_.is_freeze_time() || cs_match_.planting_active() || cs_match_.defusing_active()));
        fired = mod_arsenal_.step(
            cmd.fire && !cs_block_weapons,
            cmd.reload && !cs_block_weapons,
            cmd.alt_fire && !cs_block_weapons,
            player_.horizontal_speed_ups(),
            player_.is_on_ground(),
            dt,
            mev,
            aux_sound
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
        }
    } else {
        fired = weapons_.step(
            cmd.fire,
            cmd.reload,
            player_.horizontal_speed_ups(),
            player_.is_on_ground(),
            dt,
            fire_ev,
            aux_sound,
            cmd.alt_fire
        );
    }
    if (!aux_sound.empty()) {
        play_sound_auto({aux_sound, {}, false, 0.72f, 1.0f});
        if (!cs_match_.bots().empty() &&
            (aux_sound.find("clip") != std::string::npos || aux_sound.find("reload") != std::string::npos)) {
            cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
                player_.origin_goldsrc(), 0, cs_player_team_, ai::SoundKind::Reload, 620.0f, 0.0f
            });
        }
    }
    update_weapon_loop_sounds();
    if (fired) {
        const Vec3 right_yup{std::cos(cmd.yaw), 0.0f, std::sin(cmd.yaw)};
        const Vec3 up_yup{
            -std::sin(cmd.pitch) * std::sin(cmd.yaw),
            std::cos(cmd.pitch),
            std::sin(cmd.pitch) * std::cos(cmd.yaw)
        };
        const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);

        bool hit_anything = false;
        auto next_spread = [&]() -> f32 {
            spread_rng_ = spread_rng_ * 1664525u + 1013904223u;
            return (static_cast<f32>((spread_rng_ >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
        };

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
        } else if (fire_ev.projectile != world::ProjectileKind::Hitscan) {
            ActiveProjectile pr{};
            pr.kind = fire_ev.projectile;
            pr.pos_g = {eye_g.x + look_g.x * 20.0f, eye_g.y + look_g.y * 20.0f, eye_g.z + look_g.z * 20.0f};
            const f32 lob_z = (pr.kind == world::ProjectileKind::HandGrenade || pr.kind == world::ProjectileKind::Mp5Grenade) ? 110.0f : 0.0f;
            pr.vel_g = {
                look_g.x * fire_ev.projectile_speed,
                look_g.y * fire_ev.projectile_speed,
                look_g.z * fire_ev.projectile_speed + lob_z
            };
            pr.fuse = fire_ev.fuse_seconds;
            pr.damage = fire_ev.damage_per_pellet;
            pr.splash_radius = fire_ev.splash_radius;
            projectiles_.push_back(pr);
        } else for (int p = 0; p < fire_ev.pellets; ++p) {
            const f32 sx = (fire_ev.pellets > 1 || fire_ev.spread > 0.0f) ? (next_spread() * fire_ev.spread) : 0.0f;
            const f32 sy = (fire_ev.pellets > 1 || fire_ev.spread > 0.0f) ? (next_spread() * fire_ev.spread) : 0.0f;
            Vec3 dir_y{
                look_dir_yup.x + right_yup.x * sx + up_yup.x * sy,
                look_dir_yup.y + right_yup.y * sx + up_yup.y * sy,
                look_dir_yup.z + right_yup.z * sx + up_yup.z * sy
            };
            const f32 len = std::sqrt(dir_y.x * dir_y.x + dir_y.y * dir_y.y + dir_y.z * dir_y.z);
            if (len > 1e-5f) {
                dir_y = {dir_y.x / len, dir_y.y / len, dir_y.z / len};
            }
            const Vec3 dir_g = physics::BspCollisionWorld::yup_to_goldsrc(dir_y);
            const Vec3 end_g{
                eye_g.x + dir_g.x * fire_ev.range,
                eye_g.y + dir_g.y * fire_ev.range,
                eye_g.z + dir_g.z * fire_ev.range
            };

            const auto tr = collision_.trace_hull(eye_g, end_g, 0u);
            f32 npc_frac = 1.0f;
            Vec3 npc_hit_pos{};
            const i32 hit_npc_id = world_sim_.raycast_npc(eye_g, end_g, npc_frac, npc_hit_pos);
            const bool allow_bot_ff = is_cs_mode ? console_.get_bool("mp_friendlyfire", false) : true;
            const world::CsRaycastHit cs_hit = (is_cs_mode || !cs_match_.bots().empty())
                ? cs_match_.raycast_hit_bot_or_hostage(eye_g, end_g, cs_player_team_, allow_bot_ff)
                : world::CsRaycastHit{};
            bool did_impact = false;
            i32 direct_npc_hit_id = -1;
            Vec3 impact_pos_g = end_g;
            Vec3 impact_normal_g{0.0f, 0.0f, 1.0f};
            if (cs_hit.hit && cs_hit.fraction <= tr.fraction && cs_hit.fraction <= npc_frac) {
                hit_anything = true;
                did_impact = true;
                impact_pos_g = cs_hit.hit_pos_g;
                world::CsMatchEvents hit_ev{};
                if (cs_hit.is_hostage) {
                    (void)cs_match_.damage_hostage(cs_hit.target_id, fire_ev.damage_per_pellet, hit_ev);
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
                    const f32 hit_dmg = fire_ev.damage_per_pellet * (cs_hit.headshot ? 2.0f : 1.0f);
                    const bool killed = cs_match_.damage_bot(
                        cs_hit.target_id,
                        hit_dmg,
                        cs_hit.headshot,
                        console_.get_string("name", "Player"),
                        wname,
                        hit_ev,
                        apen,
                        cs_player_team_,
                        &collision_,
                        wcls,
                        0,
                        eye_g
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
                            if (is_cs_mode && mod_arsenal_.is_active()) mod_arsenal_.add_money(300);
                        }
                    }
                }
                apply_cs_match_events(hit_ev);
                spawn_impact_sparks(cs_hit.hit_pos_g, {0.0f, 0.0f, 1.0f}, cs_hit.headshot ? 9 : 5);
            } else if (hit_npc_id >= 0 && npc_frac <= tr.fraction) {
                hit_anything = true;
                did_impact = true;
                direct_npc_hit_id = hit_npc_id;
                impact_pos_g = npc_hit_pos;
                (void)world_sim_.damage_npc(hit_npc_id, fire_ev.damage_per_pellet);
                spawn_impact_sparks(npc_hit_pos, {0.0f, 0.0f, 1.0f}, 5);
            } else if (tr.fraction < 1.0f) {
                hit_anything = true;
                did_impact = true;
                impact_pos_g = tr.end_pos;
                impact_normal_g = tr.plane_normal;
                spawn_impact_sparks(tr.end_pos, tr.plane_normal, fire_ev.pellets > 1 ? 4 : 6);
                if (!fire_ev.melee && !world_sim_.is_entity_moving(tr.hit_entity_id)) {
                    spawn_bullet_decal(tr.end_pos, tr.plane_normal);
                }
                if (!fire_ev.melee && p == 0) {
                    const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(tr.end_pos);
                    const std::string impact_sfx = ensure_sound_loaded("weapons/ric1.wav")
                                                       ? "weapons/ric1.wav"
                                                       : "weapons/cbar_hit1.wav";
                    play_sound_auto({impact_sfx, hit_y, true, 0.35f, 1.35f});
                }
                if (tr.hit_entity_id >= 0) {
                    (void)world_sim_.damage_entity(tr.hit_entity_id, fire_ev.damage_per_pellet);
                }
            }
            if (fire_ev.is_beam) {
                const bool is_egon = (fire_ev.weapon == world::WeaponId::Egon);
                BeamTrail bt{};
                bt.start_yup = {eye_yup.x + right_yup.x * 5.0f - up_yup.x * 4.0f,
                                eye_yup.y + right_yup.y * 5.0f - up_yup.y * 4.0f,
                                eye_yup.z + right_yup.z * 5.0f - up_yup.z * 4.0f};
                bt.end_yup = physics::BspCollisionWorld::goldsrc_to_yup(impact_pos_g);
                bt.r = is_egon ? 0.30f : 1.00f;
                bt.g = is_egon ? 0.80f : 0.85f;
                bt.b = is_egon ? 1.00f : 0.22f;
                bt.life = is_egon ? 0.11f : 0.16f;
                bt.max_life = bt.life;
                beam_trails_.push_back(bt);
            }
            if (did_impact && fire_ev.explosive && fire_ev.splash_radius > 1.0f) {
                spawn_impact_sparks(impact_pos_g, impact_normal_g, 14);
                const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(impact_pos_g);
                const std::string exp_sfx = ensure_sound_loaded("weapons/explode3.wav")
                    ? "weapons/explode3.wav"
                    : "weapons/cbar_hit1.wav";
                play_sound_auto({exp_sfx, hit_y, true, 0.90f, 0.95f});
                for (std::size_t ni = 0; ni < world_sim_.npcs().size(); ++ni) {
                    const auto& npc = world_sim_.npcs()[ni];
                    if (!npc.alive || npc.id == direct_npc_hit_id) continue;
                    const Vec3 d{
                        npc.origin_goldsrc.x - impact_pos_g.x,
                        npc.origin_goldsrc.y - impact_pos_g.y,
                        (npc.origin_goldsrc.z + npc.height * 0.5f) - impact_pos_g.z
                    };
                    const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                    if (dist < fire_ev.splash_radius) {
                        const f32 falloff = 1.0f - (dist / fire_ev.splash_radius);
                        (void)world_sim_.damage_npc(npc.id, fire_ev.damage_per_pellet * falloff);
                    }
                }
            }
        }

        if (fire_ev.weapon != world::WeaponId::Egon) {
            const std::string& sfx = (fire_ev.melee && hit_anything && !fire_ev.hit_sound.empty())
                                         ? fire_ev.hit_sound
                                         : fire_ev.fire_sound;
            audio::PlayDesc shot_desc{sfx, {}, false, 0.85f, 1.0f};
            shot_desc.loop = false;
            play_sound_auto(shot_desc);
        }
    }

    // Step dynamic impact sparks (gravity + billboard emission) and upload oriented bullet decals
    step_projectiles(dt, physics::BspCollisionWorld::yup_to_goldsrc(eye_yup), physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup));
    step_sparks_and_decals(dt);

    // Apply hazard damage events (trigger_hurt)
    for (const auto& dmg : world_sim_.take_damage_events()) {
        apply_damage(dmg.amount, dmg.bypass_armor);
    }

    // Apply pickup & wall-charger events (healthkits, HEV batteries, weapons, ammo)
    for (const auto& pk : world_sim_.take_pickup_events()) {
        if (pk.kind == world::PickupKind::Health) {
            if (health_f_ < 100.0f) {
                health_f_ = std::min(100.0f, health_f_ + static_cast<f32>(pk.amount));
                hud_health_ = static_cast<int>(std::ceil(health_f_));
                trigger_screen_flash(0.18f, 0.90f, 0.35f, 0.24f);
            }
        } else if (pk.kind == world::PickupKind::Battery) {
            if (suit_f_ < 100.0f) {
                suit_f_ = std::min(100.0f, suit_f_ + static_cast<f32>(pk.amount));
                hud_suit_ = static_cast<int>(std::ceil(suit_f_));
                trigger_screen_flash(0.95f, 0.72f, 0.16f, 0.24f);
            }
        } else if (pk.kind == world::PickupKind::Weapon) {
            if (weapons_.give_weapon(pk.weapon, pk.amount)) {
                trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.22f);
            }
        } else if (pk.kind == world::PickupKind::Ammo) {
            if (weapons_.give_ammo(pk.weapon, pk.amount)) {
                trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.18f);
            }
        } else if (pk.kind == world::PickupKind::Mp5GrenadeAmmo) {
            if (weapons_.give_mp5_grenades(pk.amount)) {
                trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.18f);
            }
        } else if (pk.kind == world::PickupKind::LongJump) {
            player_.set_has_longjump(true);
            trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.26f);
        } else if (pk.kind == world::PickupKind::Suit) {
            has_suit_ = true;
            world_sim_.set_player_has_suit(true);
            if (suit_f_ < 25.0f) {
                suit_f_ = 25.0f;
                hud_suit_ = 25;
            }
            trigger_screen_flash(0.95f, 0.72f, 0.16f, 0.26f);
        }
    }

    for (const auto& tp : world_sim_.take_teleport_events()) {
        player_.teleport_to_yup(tp.dest_eye_yup);
        if (tp.set_yaw) {
            restored_view_yaw_ = tp.dest_yaw_radians;
            restored_view_pitch_ = 0.0f;
            has_restored_view_angles_ = true;
        }
    }

    step_world_sound_fx_and_sentences(dt);

    // Handle trigger_changelevel with seamless Half-Life landmark & tram preservation!
    if (auto cl_req = world_sim_.take_changelevel_request(); !cl_req.map_name.empty()) {
        pending_transition_.active = true;
        pending_transition_.req = cl_req;
        pending_transition_.player_vel_g = player_.velocity_goldsrc();
        pending_transition_.noclip = player_.is_noclip();
        pending_transition_.crouching = player_.is_crouching();
        pending_transition_.yaw_rad = cmd.yaw;

        const std::string bsp_rel = "maps/" + formats::to_lower_ascii(cl_req.map_name) + ".bsp";
        if (auto bytes = read_registered_asset(bsp_rel); bytes) {
            core::log_info("Engine", "trigger_changelevel -> " + bsp_rel +
                (cl_req.has_landmark ? (" (landmark=" + cl_req.landmark_name + ")") : ""));
            const auto dirs = active_asset_dirs_;
            (void)load_bsp_memory(bytes.value(), dirs, cl_req.map_name + ".bsp");
            return;
        } else {
            // Defer to platform loader (e.g. Android SAF assetUriIndex) while keeping pending_transition_ armed!
            external_changelevel_request_ = formats::to_lower_ascii(cl_req.map_name);
        }
    }

    if (step_compat_bridges_and_changelevel(cmd, dt)) {
        return;
    }

    // Sync multiplayer voice settings & drain incoming ADPCM voice packets into AudioEngine
    audio_.set_voice_scale(console_.get_float("voice_scale", 1.0f));
    if (net_server_.is_running()) {
        net_server_.set_move_params(player_.params());
        net_server_.set_voice_enabled(console_.get_bool("sv_voiceenable", true));
        net_server_.set_alltalk(console_.get_bool("sv_alltalk", false));
    }
    if (net_client_.is_connected()) {
        net_client_.tick(dt);
        if (console_.get_bool("voice_enable", true)) {
            for (const auto& vp : net_client_.consume_voice_packets()) {
                audio_.push_voice_pcm(vp.pcm_16k.data(), vp.pcm_16k.size(), 16000u, vp.sender_slot);
            }
        } else {
            (void)net_client_.consume_voice_packets();
        }
    }

    // Multiplayer Client Sync (100 Hz fixed-step 10ms UserCmds matching GoldSrc physics at any FPS)
    if (net_client_.state() != net::ClientConnState::Disconnected) {
        constexpr f32 kNetCmdStep = 0.01f; // 100 Hz exact 10 ms step (prevents high-FPS movement breakdown)
        if (cmd.jump) net_cmd_pending_buttons_ |= net::kBtnJump;
        if (cmd.fire) net_cmd_pending_buttons_ |= net::kBtnFire;
        if (cmd.alt_fire) net_cmd_pending_buttons_ |= net::kBtnAltFire;
        if (cmd.use) net_cmd_pending_buttons_ |= net::kBtnUse;
        if (cmd.reload) net_cmd_pending_buttons_ |= net::kBtnReload;
        net_cmd_accum_s_ = std::min(net_cmd_accum_s_ + dt, kNetCmdStep * 4.0f);
        while (net_cmd_accum_s_ >= kNetCmdStep) {
            net_cmd_accum_s_ -= kNetCmdStep;
            physics::MoveCommand net_cmd = cmd;
            net_cmd.jump = net_cmd.jump || ((net_cmd_pending_buttons_ & net::kBtnJump) != 0u);
            net_cmd.fire = net_cmd.fire || ((net_cmd_pending_buttons_ & net::kBtnFire) != 0u);
            net_cmd.alt_fire = net_cmd.alt_fire || ((net_cmd_pending_buttons_ & net::kBtnAltFire) != 0u);
            net_cmd.use = net_cmd.use || ((net_cmd_pending_buttons_ & net::kBtnUse) != 0u);
            net_cmd.reload = net_cmd.reload || ((net_cmd_pending_buttons_ & net::kBtnReload) != 0u);
            net_cmd_pending_buttons_ = 0u;
            net_client_.send_user_cmd(net_cmd, static_cast<u8>(active_net_weapon_id()), kNetCmdStep, net_clock_s_, player_.origin_goldsrc());
        }
        net_client_.poll(net_clock_s_);

        // Auto-load server map on connect if client is on a different map
        if (net_client_.is_connected() && !net_client_.server_map().empty()) {
            const std::string& srv_map = net_client_.server_map();
            const std::string srv_map_l = formats::to_lower_ascii(srv_map);
            if (srv_map_l != formats::to_lower_ascii(world_info_.map_name) &&
                srv_map_l != formats::to_lower_ascii(last_auto_loaded_server_map_)) {
                last_auto_loaded_server_map_ = srv_map;
                std::string target_l = srv_map_l;
                if (target_l.size() < 4 || target_l.substr(target_l.size() - 4) != ".bsp") {
                    target_l += ".bsp";
                }
                bool loaded_local = false;
                for (const auto& mp : discovered_maps_) {
                    if (formats::to_lower_ascii(mp.filename().string()) == target_l) {
                        if (load_bsp_file(mp)) {
                            loaded_local = true;
                        }
                        break;
                    }
                }
                if (!loaded_local) {
                    external_changelevel_request_ = srv_map;
                }
            }
        } else if (!net_client_.is_connected()) {
            last_auto_loaded_server_map_.clear();
        }

        // Apply replicated interactive world brush entities on remote clients
        if (!net_server_.is_running()) {
            const auto net_ents = net_client_.take_world_entity_states();
            if (!net_ents.empty()) {
                std::vector<world::ReplicatedBrushState> rep;
                rep.reserve(net_ents.size());
                for (const auto& we : net_ents) {
                    rep.push_back({
                        we.entity_index,
                        we.state,
                        (we.flags & 1u) != 0u,
                        static_cast<f32>(we.progress_q8) / 255.0f
                    });
                }
                world_sim_.apply_replicated_states(rep);
            }
        }

        net_client_.reconcile_local_player(player_, collision_);

        if (const auto* ls = net_client_.local_player_state(); ls != nullptr) {
            const int prev_hp = hud_health_;
            hud_health_ = static_cast<int>(ls->health);
            hud_suit_ = static_cast<int>(ls->armor);
            health_f_ = static_cast<f32>(hud_health_);
            suit_f_ = static_cast<f32>(hud_suit_);
            player_dead_ = (ls->flags & net::kStateAlive) == 0u;
            if (player_dead_) {
                stop_weapon_loop_sounds(false);
                weapons_.cancel_active_actions();
            }
            if (hud_health_ < prev_hp) {
                trigger_screen_flash(0.92f, 0.08f, 0.06f, 0.35f);
                play_sound_auto({"player/pl_pain2.wav", {}, false, 0.78f, 1.0f});
            }
        }

        drain_net_client_events();
    }

    audio_.update_listener(player_.eye_position_yup(), cmd.yaw, cmd.pitch);
}


bool Engine::render_frame(const rhi::FrameInput& input) {
    if (!initialized_ || !device_) {
        return false;
    }
    if (main_menu_state_.visible || console_overlay_open_) {
        stop_weapon_loop_sounds(false);
    }

    const bool want_vsync = console_.get_bool("gl_vsync", false);
    if (device_->vsync_enabled() != want_vsync) {
        device_->set_vsync(want_vsync);
    }
    const bool want_linear = console_.get_bool("r_texture_filter", true);
    const f32 want_aniso = std::clamp(console_.get_float("r_anisotropy", 8.0f), 1.0f, 16.0f);
    if (device_->texture_filter_linear() != want_linear ||
        std::abs(device_->texture_anisotropy() - want_aniso) > 0.25f) {
        device_->set_texture_filter(want_linear, want_aniso);
    }
    {
        rhi::NeuralRenderConfig nr_cfg{};
        nr_cfg.enabled = false;
        device_->set_neural_render_config(nr_cfg);
    }

    poll_async_dns_connect();
    rhi::FrameInput effective = input;
    if (net_client_.is_connected() && !spec_cam_active_) {
        const f32 rec_dt = (smoothed_wall_fps_ > 1.0f) ? std::clamp(1.0f / smoothed_wall_fps_, 0.001f, 0.05f) : (1.0f / 60.0f);
        const Vec3 rec_g = net_client_.sample_reconcile_offset_goldsrc(rec_dt);
        if (std::abs(rec_g.x) > 1e-4f || std::abs(rec_g.y) > 1e-4f || std::abs(rec_g.z) > 1e-4f) {
            const Vec3 rec_y = physics::BspCollisionWorld::goldsrc_to_yup(rec_g);
            effective.camera_position.x += rec_y.x;
            effective.camera_position.y += rec_y.y;
            effective.camera_position.z += rec_y.z;
        }
    }
    effective.fov_degrees = console_.get_float("default_fov", 90.0f);
    effective.overbright_scale = std::clamp(console_.get_float("r_overbright", 1.85f), 0.5f, 3.0f);
    effective.enable_skybox = console_.get_bool("r_skybox", true);
    effective.lightstyles = world::evaluate_goldsrc_lightstyles(effective.time_seconds);
    if (console_.get_bool("r_fullbright", false)) {
        effective.fullbright_mode = true;
    }

    const auto cpu_frame_start = std::chrono::steady_clock::now();
    if (has_wall_frame_tp_) {
        const f32 wall_ms = std::chrono::duration<f32, std::milli>(cpu_frame_start - last_wall_frame_tp_).count();
        const f32 clamped_ms = std::clamp(wall_ms, 0.05f, 250.0f);
        const f32 inst_fps = 1000.0f / clamped_ms;
        smoothed_wall_fps_ = (smoothed_wall_fps_ <= 0.1f) ? inst_fps : (smoothed_wall_fps_ * 0.90f + inst_fps * 0.10f);
        if (frametime_ring_count_ < frametime_ring_ms_.size()) {
            frametime_ring_ms_[frametime_ring_count_++] = clamped_ms;
        } else {
            for (std::size_t k = 1u; k < frametime_ring_ms_.size(); ++k) {
                frametime_ring_ms_[k - 1u] = frametime_ring_ms_[k];
            }
            frametime_ring_ms_.back() = clamped_ms;
        }
    }
    last_wall_frame_tp_ = cpu_frame_start;
    has_wall_frame_tp_ = true;
    const auto disp_pre = device_->display_extent();
    const f32 aspect_pre = static_cast<f32>(std::max(1u, disp_pre.width)) /
                           static_cast<f32>(std::max(1u, disp_pre.height));
    // Apply AI Debug Studio Bot Camera or CS 1.6 Spectator Camera override BEFORE PVS culling
    if (ai_studio_open_ && ai_studio_cam_active_ && has_world_) {
        effective.use_free_camera = true;
        effective.camera_position = ai_studio_cam_eye_yup_;
        effective.camera_yaw = ai_studio_cam_yaw_;
        effective.camera_pitch = ai_studio_cam_pitch_;
    } else if (spec_cam_active_ && has_world_) {
        effective.use_free_camera = true;
        effective.camera_position = spec_cam_eye_yup_;
        effective.camera_yaw = spec_cam_yaw_;
        effective.camera_pitch = spec_cam_pitch_;
    }

    update_pvs_if_needed(effective.camera_position);
    update_animated_studios(effective.time_seconds);
    update_remote_player_meshes(effective, aspect_pre);
    upload_active_viewmodel();
    update_viewmodel_animation();
    last_frame_time_ = effective.time_seconds;

    // Populate 3D first-person viewmodel bob, recoil kick & reload dip (ModArsenal or HL1 WeaponArsenal)
    const bool mod_wep = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    const f32 bob_ph = mod_wep ? mod_arsenal_.bob_phase() : weapons_.bob_phase();
    const f32 bob_am = mod_wep ? mod_arsenal_.bob_amplitude() : weapons_.bob_amplitude();
    const f32 rec_off = mod_wep ? mod_arsenal_.recoil_offset() : weapons_.recoil_offset();
    const bool is_rld = mod_wep ? mod_arsenal_.is_reloading() : weapons_.is_reloading();
    const bool mflash = mod_wep ? mod_arsenal_.muzzle_flash_active() : weapons_.muzzle_flash_active();
    const f32 bob_x = std::cos(bob_ph) * bob_am * 0.42f;
    const f32 bob_y = -std::abs(std::sin(bob_ph)) * bob_am * 0.34f;
    const f32 reload_dip = is_rld ? -1.4f : 0.0f;
    const f32 recoil_z = rec_off * 26.0f;
    const f32 zoom_fov = mod_wep ? mod_arsenal_.zoom_fov() : weapons_.zoom_fov();
    if (zoom_fov > 1.0f && zoom_fov < 89.0f && !player_dead_) {
        effective.fov_degrees = zoom_fov;
    }
    const bool is_hl1_magnum = (!mod_wep && weapons_.active_weapon() == world::WeaponId::Magnum357);
    const bool sniper_scoped = (zoom_fov > 1.0f && zoom_fov <= 42.0f && !player_dead_ && !is_hl1_magnum);
    effective.draw_viewmodel = console_.get_bool("r_drawviewmodel", true) && !player_dead_ && !sniper_scoped &&
                               !(ai_studio_open_ && ai_studio_cam_active_) &&
                               (mod_wep || weapons_.has_active_weapon());
    const bool dynamic_lights = console_.get_bool("r_dynamic", true);
    effective.muzzle_flash = mflash && dynamic_lights;
    effective.flashlight_on = flashlight_on_ && !player_dead_ && dynamic_lights;
    const f32 rh_sign = console_.get_bool("cl_righthand", true) ? 1.0f : -1.0f;
    const f32 vm_ox = console_.get_float("vm_offset_x", 0.0f) * rh_sign;
    const f32 vm_oy = console_.get_float("vm_offset_y", -1.0f);
    const f32 vm_oz = console_.get_float("vm_offset_z", 0.0f);
    effective.viewmodel_offset = {bob_x + vm_ox, bob_y + reload_dip + (active_vm_is_mdl_ ? vm_oy : 0.0f), recoil_z + vm_oz};
    effective.viewmodel_pitch_kick = rec_off * 2.2f;
    effective.viewmodel_fov_degrees = console_.get_float("vm_fov", 74.0f);
    constexpr f32 kDeg2Rad = math::kPi / 180.0f;
    effective.viewmodel_euler_radians = {
        console_.get_float("vm_pitch", 0.0f) * kDeg2Rad,
        console_.get_float("vm_yaw", 0.0f) * kDeg2Rad,
        console_.get_float("vm_roll", 0.0f) * kDeg2Rad
    };
    effective.viewmodel_scale = console_.get_float("vm_scale", 1.0f);

    // Build 2D Orthographic GoldSrc HUD, PC Main Menu & optional Console Overlay
    const auto disp = device_->display_extent();
    hud_.begin_frame(static_cast<f32>(std::max(1u, disp.width)), static_cast<f32>(std::max(1u, disp.height)));
    if (has_world_ && console_.get_bool("hud_draw", true)) {
        ui::HudStatusState st{};
        st.health = hud_health_;
        st.suit = hud_suit_;
        st.is_scoped = sniper_scoped;
        st.is_dead = player_dead_;
        st.mp_spectating = cs_spectating_ || spec_cam_active_;
        if (spec_cam_active_) {
            st.spectator_mode_label = (spec_cam_mode_ == SpectatorCamMode::FirstPerson)
                ? "FIRST PERSON"
                : ((spec_cam_mode_ == SpectatorCamMode::ThirdPerson) ? "CHASE CAM" : "FREE LOOK");
            st.spectator_target_name = spec_target_name_;
            st.spectator_target_hp = spec_target_hp_;
            st.spectator_target_team = spec_target_team_;
        }
        if (mod_wep) {
            const auto* mdef = mod_arsenal_.active_def();
            const auto* mslot = mod_arsenal_.active_slot_state();
            st.ammo_clip = mslot ? mslot->clip : 0;
            st.ammo_reserve = mslot ? mslot->reserve : 0;
            st.is_melee = mdef->melee;
            st.has_clip = (mdef->clip_size > 0);
            st.secondary_ammo = -1;
            st.charge_ratio = 0.0f;
            st.is_reloading = mod_arsenal_.is_reloading();
            st.muzzle_flash = mod_arsenal_.muzzle_flash_active();
            st.weapon_name = mdef->display_name;
            if (console_.get_bool("cl_dynamiccrosshair", true)) {
                st.crosshair_gap_px = mod_arsenal_.crosshair_gap();
            }
            if (mod_arsenal_.profile() == world::ModProfile::CounterStrike) {
                st.is_cstrike = true;
                st.has_helmet = cs_has_helmet_;
                st.has_defuse_kit = cs_has_defuse_kit_;
                st.player_team = cs_player_team_;
                st.player_yaw_rad = effective.camera_yaw;
                st.crosshair_green = true;
                st.show_money = true;
                st.money_amount = mod_arsenal_.money();
                if (mod_arsenal_.is_silenced()) st.weapon_mode_tag = "SILENCED";
                else if (mod_arsenal_.is_burst_mode()) st.weapon_mode_tag = "BURST (3X)";
                else if (zoom_fov > 1.0f && zoom_fov <= 20.0f) st.weapon_mode_tag = "ZOOM 6X";
                else if (zoom_fov > 1.0f && zoom_fov < 80.0f) st.weapon_mode_tag = "ZOOM 2X";
                const auto& rs = cs_round_.state();
                const int sec = std::max(0, static_cast<int>(std::ceil(rs.phase_timer_s)));
                st.cs_round_time_s = sec;
                st.cs_ct_score = rs.ct_score;
                st.cs_t_score = rs.t_score;
                st.cs_round_banner = rs.winner_banner;
                st.cs_bomb_planted = rs.bomb_planted || cs_match_.c4_planted();
                const Vec3 p_g = player_.origin_goldsrc();
                st.in_buyzone = console_.get_bool("mp_buyanywhere", false) || cs_match_.is_in_buyzone(p_g, cs_player_team_);
                st.in_bomb_site = cs_match_.is_in_bomb_site(p_g);
                st.has_c4 = cs_match_.player_has_c4();
                if (cs_match_.planting_active()) {
                    st.action_progress = cs_match_.plant_progress();
                    st.action_progress_label = "PLANTING C4...";
                } else if (cs_match_.defusing_active()) {
                    st.action_progress = cs_match_.defuse_progress();
                    st.action_progress_label = cs_has_defuse_kit_ ? "DEFUSING C4 (KIT)..." : "DEFUSING C4...";
                }
                for (const auto& h : cs_match_.hostages()) {
                    if (h.rescued) {
                        ++st.hostages_rescued;
                    } else if (h.alive) {
                        ++st.hostages_remaining;
                        st.radar_blips.push_back(ui::HudRadarBlip{
                            h.origin_g.x - p_g.x,
                            h.origin_g.y - p_g.y,
                            2u
                        });
                    }
                }
                for (const auto& bot : cs_match_.bots()) {
                    if (!bot.alive) continue;
                    if (bot.team == cs_player_team_) {
                        st.radar_blips.push_back(ui::HudRadarBlip{
                            bot.pos_g.x - p_g.x,
                            bot.pos_g.y - p_g.y,
                            0u
                        });
                    }
                }
                if (cs_match_.c4_planted()) {
                    st.radar_blips.push_back(ui::HudRadarBlip{
                        cs_match_.c4_pos_g().x - p_g.x,
                        cs_match_.c4_pos_g().y - p_g.y,
                        1u
                    });
                } else {
                    for (const auto& dw : cs_match_.dropped_weapons()) {
                        if (dw.is_c4) {
                            st.radar_blips.push_back(ui::HudRadarBlip{
                                dw.pos_g.x - p_g.x,
                                dw.pos_g.y - p_g.y,
                                1u
                            });
                        }
                    }
                }
                st.team_menu_open = team_menu_open_;
                st.team_menu_selected = team_menu_selected_;
                if (buy_menu_open_) {
                    st.buy_menu_open = true;
                    st.buy_menu_selected = buy_menu_selected_;
                    const std::string team_tag = (cs_player_team_ == 1) ? "TERRORIST" : "COUNTER-TERRORIST";
                    if (buy_menu_category_ == 0) {
                        st.buy_menu_title = "BUY MENU  ($" + std::to_string(mod_arsenal_.money()) + " - " + team_tag + ")";
                        st.buy_menu_items = {
                            "1. PISTOLS",
                            "2. SHOTGUNS",
                            "3. SMG",
                            "4. RIFLES",
                            "5. MACHINE GUNS",
                            "6. PRIMARY AMMO  ($60)",
                            "7. SECONDARY AMMO  ($60)",
                            "8. EQUIPMENT",
                            "0. EXIT"
                        };
                        st.buy_preview_name = "SELECT CATEGORY";
                        st.buy_preview_price = "$" + std::to_string(mod_arsenal_.money()) + " AVAILABLE";
                        st.buy_preview_clip = "PRESS 1-8 TO BUY";
                        hud_.set_has_preview_texture(false);
                    } else if (buy_menu_category_ == 8) {
                        st.buy_menu_title = "EQUIPMENT  ($" + std::to_string(mod_arsenal_.money()) + ")";
                        st.buy_menu_items = {
                            "1. KEVLAR VEST  ($650)",
                            "2. KEVLAR + HELMET  ($1000)",
                            "3. FLASHBANG  ($200)",
                            "4. HE GRENADE  ($300)",
                            "5. SMOKE GRENADE  ($300)"
                        };
                        if (cs_player_team_ == 2) {
                            st.buy_menu_items.push_back("6. DEFUSAL KIT  ($200)");
                            st.buy_menu_items.push_back("7. TACTICAL SHIELD  ($2200)");
                        }
                        st.buy_menu_items.push_back("0. BACK");
                        const int eq_count = (cs_player_team_ == 2) ? 7 : 5;
                        st.buy_preview_name = (buy_menu_selected_ >= 0 && buy_menu_selected_ < eq_count)
                            ? st.buy_menu_items[static_cast<std::size_t>(buy_menu_selected_)]
                            : "BACK TO CATEGORIES";
                        st.buy_preview_price = "$" + std::to_string(mod_arsenal_.money()) + " AVAILABLE";
                        hud_.set_has_preview_texture(false);
                    } else {
                        static constexpr const char* kCatNames[] = {"", "PISTOLS", "SHOTGUNS", "SMG", "RIFLES", "MACHINE GUNS"};
                        st.buy_menu_title = std::string(kCatNames[buy_menu_category_]) + "  ($" + std::to_string(mod_arsenal_.money()) + ")";
                        const auto bcat = mod_arsenal_.buy_catalog(cs_player_team_);
                        std::vector<const world::DynamicWeaponDef*> filtered;
                        for (const auto* d : bcat) {
                            if (cs_weapon_buy_category(*d) == buy_menu_category_) filtered.push_back(d);
                        }
                        for (std::size_t i = 0; i < filtered.size(); ++i) {
                            st.buy_menu_items.push_back(
                                std::to_string(i + 1) + ". " + filtered[i]->display_name +
                                "  ($" + std::to_string(filtered[i]->price) + ")"
                            );
                        }
                        st.buy_menu_items.push_back("0. BACK");
                        if (buy_menu_selected_ >= 0 && static_cast<std::size_t>(buy_menu_selected_) < filtered.size()) {
                            const auto* sel = filtered[static_cast<std::size_t>(buy_menu_selected_)];
                            st.buy_preview_name = sel->display_name;
                            st.buy_preview_price = "$" + std::to_string(sel->price);
                            st.buy_preview_clip = std::to_string(sel->clip_size) + " / " + std::to_string(sel->max_reserve);
                            st.buy_preview_caliber = std::to_string(static_cast<int>(sel->damage)) + " DMG";
                            st.buy_preview_origin = (sel->alt_mode == world::WeaponAltMode::SilencerToggle ? "SUPPRESSOR" : (sel->alt_mode == world::WeaponAltMode::BurstToggle ? "3-ROUND BURST" : ((sel->alt_mode == world::WeaponAltMode::SingleZoom || sel->alt_mode == world::WeaponAltMode::DualZoom) ? "OPTICAL SCOPE" : "STANDARD")));
                            update_buy_preview_texture(sel->classname);
                        } else {
                            hud_.set_has_preview_texture(false);
                        }
                    }
                }
            }
            // Populate authentic 1..5 multi-weapon buckets + legacy flat bar for CS 1.6
            const auto owned = mod_arsenal_.owned_weapons();
            for (u8 s = 1; s <= 5; ++s) {
                bool added_flat = false;
                for (u32 idx : owned) {
                    const auto& d = mod_arsenal_.catalog()[idx];
                    if (d.hud_slot == s) {
                        std::string spr = d.classname;
                        if (spr.rfind("weapon_", 0) == 0) spr = spr.substr(7);
                        f32 ratio = 1.0f;
                        if (!d.melee && d.clip_size > 0) {
                            const auto* sl = mod_arsenal_.slot_state(idx);
                            if (sl) {
                                const int tot = sl->clip + sl->reserve;
                                const int cap = std::max(1, d.clip_size + d.max_reserve);
                                ratio = std::clamp(static_cast<f32>(tot) / static_cast<f32>(cap), 0.0f, 1.0f);
                            }
                        }
                        const bool is_act = (idx == mod_arsenal_.active_index());
                        if (is_act) {
                            st.active_weapon_bucket = static_cast<int>(s - 1u);
                        }
                        st.weapon_buckets[static_cast<std::size_t>(s - 1u)].push_back(
                            ui::HudStatusState::WeaponBucketItem{d.display_name.substr(0, 12), spr, ratio, is_act}
                        );
                        if (!added_flat) {
                            if (is_act) {
                                st.active_slot_bar_index = static_cast<int>(st.weapon_slots_bar.size());
                            }
                            st.weapon_slots_bar.push_back("[" + std::to_string(s) + "] " + d.display_name.substr(0, 10));
                            st.weapon_slots_sprites.push_back(spr);
                            st.weapon_slots_ammo_ratio.push_back(ratio);
                            added_flat = true;
                        }
                    }
                }
            }
        } else if (!weapons_.has_active_weapon()) {
            st.ammo_clip = 0;
            st.ammo_reserve = 0;
            st.is_melee = true;
            st.has_clip = false;
            st.secondary_ammo = -1;
            st.charge_ratio = 0.0f;
            st.is_reloading = false;
            st.muzzle_flash = false;
            st.weapon_name.clear();
        } else {
            const auto& spec = weapons_.active_spec();
            const auto& slot = weapons_.slot(weapons_.active_weapon());
            st.ammo_clip = slot.clip;
            st.ammo_reserve = slot.reserve;
            st.is_melee = spec.melee;
            st.has_clip = (spec.clip_size > 0);
            st.secondary_ammo = (weapons_.active_weapon() == world::WeaponId::Mp5) ? weapons_.mp5_grenades() : -1;
            st.charge_ratio = weapons_.gauss_charge();
            st.is_reloading = weapons_.is_reloading();
            st.muzzle_flash = weapons_.muzzle_flash_active();
            st.weapon_name = spec.display_name;

            // Populate authentic HL1 1..5 multi-weapon buckets (all owned weapons grouped under their slot key!)
            static constexpr std::pair<world::WeaponId, const char*> kHl1Buckets[] = {
                {world::WeaponId::Crowbar, "weapon_crowbar"},
                {world::WeaponId::Handgun9mm, "weapon_9mmhandgun"},
                {world::WeaponId::Magnum357, "weapon_357"},
                {world::WeaponId::Mp5, "weapon_9mmar"},
                {world::WeaponId::Shotgun, "weapon_shotgun"},
                {world::WeaponId::Crossbow, "weapon_crossbow"},
                {world::WeaponId::Rpg, "weapon_rpg"},
                {world::WeaponId::Gauss, "weapon_gauss"},
                {world::WeaponId::Egon, "weapon_egon"},
                {world::WeaponId::HandGrenade, "weapon_handgrenade"},
                {world::WeaponId::Satchel, "weapon_satchel"},
            };
            for (const auto& [wid, spr_name] : kHl1Buckets) {
                const auto& wsl = weapons_.slot(wid);
                if (!wsl.owned) continue;
                const auto& wsp = world::weapon_spec(wid);
                f32 ratio = 1.0f;
                if (!wsp.melee && (wsp.clip_size > 0 || wsp.max_reserve > 0)) {
                    const int tot = std::max(0, wsl.clip) + std::max(0, wsl.reserve);
                    const int cap = std::max(1, wsp.clip_size + wsp.max_reserve);
                    ratio = std::clamp(static_cast<f32>(tot) / static_cast<f32>(cap), 0.0f, 1.0f);
                }
                const bool is_act = (wid == weapons_.active_weapon());
                const std::size_t b_idx = (wsp.hud_slot >= 1u && wsp.hud_slot <= 5u)
                                              ? static_cast<std::size_t>(wsp.hud_slot - 1u)
                                              : 0u;
                if (is_act) {
                    st.active_weapon_bucket = static_cast<int>(b_idx);
                    st.active_slot_bar_index = static_cast<int>(st.weapon_slots_bar.size());
                }
                st.weapon_buckets[b_idx].push_back(
                    ui::HudStatusState::WeaponBucketItem{std::string(wsp.display_name).substr(0, 12), spr_name, ratio, is_act}
                );
                st.weapon_slots_bar.push_back(std::string(wsp.display_name).substr(0, 12));
                st.weapon_slots_sprites.push_back(spr_name);
                st.weapon_slots_ammo_ratio.push_back(ratio);
            }
        }
        st.flash_r = flash_rgba_[0];
        st.flash_g = flash_rgba_[1];
        st.flash_b = flash_rgba_[2];
        st.flash_a = flash_rgba_[3];
        st.show_crosshair = console_.get_bool("crosshair", true) && !player_dead_;
        st.show_use_prompt = (mod_manifest_.kind != formats::ModKind::CounterStrike) && world_sim_.has_nearby_usable() && !player_dead_;
        st.on_ladder = player_.is_on_ladder();
        st.water_level = player_.water_level();
        st.noclip = player_.is_noclip();
        st.map_label = world_info_.map_name;
        st.is_multiplayer = net_client_.is_connected();
        st.chat_lines = chat_lines_;
        st.kill_feed = kill_feed_;
        st.kill_feed_entries.reserve(kill_feed_entries_.size());
        for (const auto& tke : kill_feed_entries_) {
            st.kill_feed_entries.push_back(tke.entry);
        }
        const bool is_hl1_dm = !st.is_cstrike && !is_hl1_campaign_map(world_info_.map_name);
        const bool bounty_active = cs_match_.is_bounty_coalition_active();
        const i32 bounty_target_id = bounty_active ? cs_match_.ai_squad(0u).bounty().target_entity_id : -1;
        st.bounty_coalition_active = bounty_active;
        st.show_scoreboard = scoreboard_open_ && (net_client_.is_connected() || st.is_cstrike || is_hl1_dm);
        st.voice_transmitting = voice_ptt_active_ && console_.get_bool("voice_enable", true);
        if (net_client_.is_connected()) {
            st.voice_speakers = net_client_.active_voice_speakers();
        }
        if (st.show_scoreboard && !net_client_.is_connected()) {
            st.scoreboard.push_back(ui::HudScoreEntry{
                console_.get_string("name", "Player"),
                local_cs_kills_, local_cs_deaths_, 0,
                st.is_cstrike ? cs_player_team_ : world::kCsTeamNone,
                true, player_dead_, false,
                bounty_active && bounty_target_id == 0
            });
            for (const auto& bot : cs_match_.bots()) {
                st.scoreboard.push_back(ui::HudScoreEntry{
                    bot.name, bot.kills, bot.deaths, 0,
                    st.is_cstrike ? bot.team : world::kCsTeamNone,
                    false, !bot.alive, true,
                    bounty_active && bounty_target_id == bot.id
                });
            }
            ui::sort_scoreboard_entries(st.scoreboard);
        }
        st.hitmarker_alpha = console_.get_bool("cl_hitmarker", false)
            ? std::clamp(hitmarker_timer_ / 0.25f, 0.0f, 1.0f)
            : 0.0f;
        st.hitmarker_kill = hitmarker_kill_;
        st.chat_input_open = chat_input_open_;
        st.chat_input_team = chat_input_team_;
        st.chat_input_text = chat_input_buffer_;
        if (st.is_multiplayer) {
            st.ping_ms = static_cast<int>(net_client_.ping_ms());
            const auto& ms = net_client_.match_state();
            if (ms.game_mode == net::GameMode::TeamDeathmatch) st.mp_mode_label = "TDM";
            else if (ms.game_mode == net::GameMode::Coop) st.mp_mode_label = "COOP";
            else st.mp_mode_label = "DM";
            st.mp_time_remaining_s = ms.time_remaining_s;
            st.mp_frag_limit = static_cast<int>(ms.frag_limit);
            st.mp_red_score = static_cast<int>(ms.red_score);
            st.mp_blue_score = static_cast<int>(ms.blue_score);
            st.mp_intermission = ms.intermission;
            st.mp_winner_name = ms.winner_name;
            if (const auto* ls = net_client_.local_player_state(); ls != nullptr) {
                st.frags = static_cast<int>(ls->frags);
                st.deaths = static_cast<int>(ls->deaths);
                st.mp_spectating = (ls->flags & net::kStateSpectating) != 0u;
                if (st.is_cstrike && !st.mp_spectating) {
                    if (ls->team == net::TeamId::Red) cs_player_team_ = 1u;
                    else if (ls->team == net::TeamId::Blue) cs_player_team_ = 2u;
                }
            }

            if (st.show_scoreboard) {
                for (const auto& p : net_client_.active_players()) {
                    st.scoreboard.push_back(ui::HudScoreEntry{
                        p.name, p.frags, p.deaths, static_cast<int>(p.ping_ms),
                        static_cast<u8>(p.team),
                        p.slot == net_client_.local_slot(),
                        false, false, false
                    });
                }
                if (net_server_.is_running()) {
                    for (const auto& bot : cs_match_.bots()) {
                        st.scoreboard.push_back(ui::HudScoreEntry{
                            bot.name, bot.kills, bot.deaths, 0,
                            st.is_cstrike ? bot.team : world::kCsTeamNone,
                            false, !bot.alive, true,
                            bounty_active && bounty_target_id == bot.id
                        });
                    }
                }
                ui::sort_scoreboard_entries(st.scoreboard);
            }
        }
        if (console_.get_bool("vm_debug", false)) {
            auto fmt1 = [](f32 v) {
                char b[24];
                std::snprintf(b, sizeof(b), "%.1f", v);
                return std::string(b);
            };
            st.debug_lines.push_back(
                "VM DEBUG: " + st.weapon_name +
                " (" + std::string(active_vm_is_mdl_ ? "MDL" : "PROC") + ") | F7 ROT | F8 DUMP"
            );
            if (!scratch_vm_gpu_.empty()) {
                f32 mnx = 1e9f, mny = 1e9f, mnz = 1e9f, mxx = -1e9f, mxy = -1e9f, mxz = -1e9f;
                for (const auto& v : scratch_vm_gpu_) {
                    mnx = std::min(mnx, v.pos[0]); mxx = std::max(mxx, v.pos[0]);
                    mny = std::min(mny, v.pos[1]); mxy = std::max(mxy, v.pos[1]);
                    mnz = std::min(mnz, v.pos[2]); mxz = std::max(mxz, v.pos[2]);
                }
                st.debug_lines.push_back(
                    "BBOX X[" + fmt1(mnx) + ".." + fmt1(mxx) +
                    "] Y[" + fmt1(mny) + ".." + fmt1(mxy) +
                    "] Z[" + fmt1(mnz) + ".." + fmt1(mxz) + "]"
                );
            }
            st.debug_lines.push_back(
                "ROT_MODE=" + std::to_string(active_vm_rot_mode_) +
                "  FOV=" + fmt1(effective.viewmodel_fov_degrees) +
                "  SCALE=" + fmt1(effective.viewmodel_scale) +
                "  OFS=(" + fmt1(vm_ox) + "," + fmt1(vm_oy) + "," + fmt1(vm_oz) + ")"
            );
            st.debug_lines.push_back(
                "EULER P=" + fmt1(console_.get_float("vm_pitch", 0.0f)) +
                " Y=" + fmt1(console_.get_float("vm_yaw", 0.0f)) +
                " R=" + fmt1(console_.get_float("vm_roll", 0.0f)) +
                " | ~ CONSOLE: vm_offset_y / vm_pitch / vm_yaw / vm_reset"
            );
        }
        const int hud_bot_dbg = static_cast<int>(console_.get_float("bot_debug", 0.0f));
        if (hud_bot_dbg > 0) {
            const auto& bots = cs_match_.bots();
            if (st.is_cstrike && !cs_match_.is_deathmatch_mode()) {
                int alive_t = 0, alive_ct = 0;
                for (const auto& b : bots) {
                    if (!b.alive) continue;
                    if (b.team == world::kCsTeamT) ++alive_t;
                    else if (b.team == world::kCsTeamCT) ++alive_ct;
                }
                st.debug_lines.push_back(
                    "CS BOT DEBUG (lvl=" + std::to_string(hud_bot_dbg) +
                    ") | BOTS=" + std::to_string(bots.size()) +
                    " (T:" + std::to_string(alive_t) + " CT:" + std::to_string(alive_ct) +
                    ") | NAV_NODES=" + std::to_string(cs_match_.nav_node_count()) +
                    " | DIFF=" + std::to_string(cs_match_.bot_settings().bot_difficulty)
                );
            } else {
                int alive_ffa = 0;
                for (const auto& b : bots) {
                    if (b.alive) ++alive_ffa;
                }
                st.debug_lines.push_back(
                    "HL1 DM BOT DEBUG (lvl=" + std::to_string(hud_bot_dbg) +
                    ") | FFA BOTS=" + std::to_string(alive_ffa) + "/" + std::to_string(bots.size()) +
                    " | NAV_NODES=" + std::to_string(cs_match_.nav_node_count()) +
                    " | DIFF=" + std::to_string(cs_match_.bot_settings().bot_difficulty)
                );
            }
            const bool coal_active = cs_match_.is_bounty_coalition_active();
            const i32 coal_target = coal_active ? cs_match_.ai_squad(0u).bounty().target_entity_id : -1;
            if (coal_active) {
                std::array<ai::ClearedSectorRecord, ai::SquadBlackboard::kMaxClearedSectors> clr{};
                const std::size_t n_clr = cs_match_.ai_squad(0u).collect_cleared_sectors(
                    static_cast<f32>(net_clock_s_), clr, 12.0f
                );
                st.debug_lines.push_back(
                    "COALITION ACTIVE -> TARGET=" + std::to_string(coal_target) +
                    " (FRAGS=" + std::to_string(cs_match_.ai_squad(0u).bounty().target_frags) +
                    " LEAD=+" + std::to_string(cs_match_.ai_squad(0u).bounty().target_lead) +
                    " CLEARED_SECTORS=" + std::to_string(n_clr) + ")"
                );
            }
            int shown = 0;
            for (const auto& b : bots) {
                if (!b.alive || shown >= 16) continue;
                const f32 spd_xy = std::sqrt(b.vel_g.x * b.vel_g.x + b.vel_g.y * b.vel_g.y);
                const char* state_lbl = "NAV";
                if (b.reload_timer > 0.0f) state_lbl = "RELOAD";
                else if (b.cached_enemy_visible) state_lbl = (coal_active && b.id != coal_target) ? "HUNT-LOS" : "COMBAT";
                else if (coal_active && b.id != coal_target) state_lbl = "SEARCH";
                else if (b.investigate_timer > 0.0f) state_lbl = "SOUND";
                char line[192];
                std::snprintf(
                    line, sizeof(line),
                    "#%-2d %-9.9s %-10.10s HP:%3.0f SPD:%3.0f WP:%2zu/%-2zu %-8s%s",
                    b.id,
                    b.name.c_str(),
                    b.weapon_name.c_str(),
                    b.health,
                    spd_xy,
                    b.nav_path_idx,
                    b.nav_path.size(),
                    state_lbl,
                    b.stuck_timer > 0.35f ? " [STUCK]" : ""
                );
                st.debug_lines.emplace_back(line);
                ++shown;
            }
        }
        last_hud_debug_lines_ = st.debug_lines;
        st.show_fps_counter = console_.get_bool("cl_showfps", false);
        st.current_fps = smoothed_wall_fps_;
        const std::string_view backend_sv = rhi::to_string(device_->info().backend);
        const int ng_mode = std::clamp(static_cast<int>(console_.get_float("net_graph", 0.0f) + 0.5f), 0, 3);
        if (ng_mode > 0) {
            const auto fstats = device_->last_frame_stats();
            st.show_net_graph = true;
            st.net_graph_mode = ng_mode;
            st.net_graph_frametimes_ms = frametime_ring_ms_;
            st.net_graph_sample_count = frametime_ring_count_;
            char l1[144], l2[144], l3[144];
            const f32 disp_fps = (smoothed_wall_fps_ > 0.1f) ? smoothed_wall_fps_ : ((cpu_frame_ms_ > 0.01f) ? (1000.0f / cpu_frame_ms_) : 0.0f);
            std::snprintf(l1, sizeof(l1), "FPS: %.0f  MS: %.2f  RHI: %.*s%s",
                          disp_fps, cpu_frame_ms_,
                          static_cast<int>(backend_sv.size()), backend_sv.data(),
                          "");
            if (net_client_.is_connected()) {
                const auto ng = net_client_.net_graph_stats();
                std::snprintf(l2, sizeof(l2), "IN:%.1fKB/s OUT:%.1fKB/s PING:%ums LOSS:%.1f%%",
                              ng.in_kbps, ng.out_kbps, ng.ping_ms, ng.packet_loss_pct);
                std::snprintf(l3, sizeof(l3), "INTERP:%.0fms SNAP:%.0fHz(%u) DRAWS:%u TRIS:%.1fk",
                              ng.interp_ms, ng.snap_rate_hz, ng.buffered_snaps,
                              fstats.draw_calls, static_cast<f32>(fstats.triangles) * 0.001f);
            } else {
                std::snprintf(l2, sizeof(l2), "LOCAL  BOTS:%zu  DRAWS:%u  TRIS:%.1fk",
                              cs_match_.bots().size(), fstats.draw_calls,
                              static_cast<f32>(fstats.triangles) * 0.001f);
                std::snprintf(l3, sizeof(l3), "WORLD:%u  DYN:%u  CULLED:%u",
                              fstats.world_batches, fstats.dyn_batches, last_culled_entities_);
            }
            st.net_graph_line1 = l1;
            st.net_graph_line2 = l2;
            st.net_graph_line3 = l3;
        }
        if (console_.get_bool("r_speeds", false)) {
            const auto fstats = device_->last_frame_stats();
            char rbuf[192];
            std::snprintf(
                rbuf, sizeof(rbuf),
                "R_SPEEDS [%.*s%s]: %.2fms | DRAWS: %u (W:%u D:%u) | TRIS: %.1fk | CULLED: %u",
                static_cast<int>(backend_sv.size()), backend_sv.data(),
                "",
                cpu_frame_ms_,
                fstats.draw_calls,
                fstats.world_batches,
                fstats.dyn_batches,
                static_cast<f32>(fstats.triangles) * 0.001f,
                last_culled_entities_
            );
            st.debug_lines.push_back(rbuf);
        }
        hud_.draw_goldsrc_hud(st);

        if (client_bridge_.is_loaded()) {
            client_bridge_.redraw(effective.time_seconds);
        }
    }
    if (launcher_state_.visible) {
        hud_.draw_launcher(launcher_state_);
    } else if (main_menu_state_.visible) {
        hud_.draw_main_menu(main_menu_state_);
    }
    if (create_server_dialog_.visible) {
        ui::draw_create_server_dialog(hud_, create_server_dialog_);
    }
    if (server_browser_dialog_.visible) {
        ui::draw_server_browser_dialog(hud_, server_browser_dialog_);
    }
    if (friends_dialog_.visible) {
        ui::draw_friends_dialog(hud_, friends_dialog_);
    }
    if (invite_toast_.visible) {
        ui::draw_invite_toast(hud_, invite_toast_);
    }
    if (ai_studio_open_ && has_world_ && !launcher_state_.visible && !main_menu_state_.visible) {
        sync_ai_debug_studio_state();
        ui::draw_ai_debug_studio(hud_, ai_studio_state_);
    }
    if (console_overlay_open_) {
        hud_.draw_console_overlay(console_.history(), console_input_);
    }

    const auto& hud_v = hud_.vertices();
    scratch_hud_verts_.clear();
    scratch_hud_verts_.reserve(hud_v.size());
    for (const auto& v : hud_v) {
        scratch_hud_verts_.push_back(rhi::HudVertexData{
            {v.pos[0], v.pos[1]},
            {v.uv[0], v.uv[1]},
            {v.color[0], v.color[1], v.color[2], v.color[3]}
        });
    }
    device_->update_hud_vertices(scratch_hud_verts_);
    const auto& hud_b = hud_.batches();
    scratch_hud_batches_.clear();
    scratch_hud_batches_.reserve(hud_b.size());
    for (const auto& b : hud_b) {
        scratch_hud_batches_.push_back(rhi::HudDrawBatch{
            b.first_vertex,
            b.vertex_count,
            static_cast<rhi::UiTextureSlot>(b.texture),
            b.additive
        });
    }
    device_->update_hud_batches(scratch_hud_batches_);

    const bool ok = device_->render_demo_frame(effective);
    const f32 frame_ms = std::chrono::duration<f32, std::milli>(
        std::chrono::steady_clock::now() - cpu_frame_start
    ).count();
    cpu_frame_ms_ = (cpu_frame_ms_ <= 0.001f) ? frame_ms : (cpu_frame_ms_ * 0.88f + frame_ms * 0.12f);
    if (ok) {
        ++frame_index_;
    }
    return ok;
}

void Engine::set_ai_debug_studio_open(bool open) noexcept {
    ai_studio_open_ = open;
    console_.set_cvar("ai_debug_studio", open ? "1" : "0");
    if (!open) {
        ai_studio_cam_active_ = false;
        ai_studio_paused_ = false;
        ai_studio_time_scale_ = 1.0f;
        ai_studio_state_.visible = false;
    } else {
        ai_studio_state_.visible = true;
        if (cs_match_.bots().empty()) {
            ai_studio_cam_mode_ = ui::AiStudioCamMode::Player;
        } else if (ai_studio_cam_mode_ == ui::AiStudioCamMode::Player) {
            ai_studio_cam_mode_ = ui::AiStudioCamMode::BotChase;
        }
    }
}

void Engine::toggle_ai_debug_studio() noexcept {
    set_ai_debug_studio_open(!ai_studio_open_);
}

void Engine::ai_debug_studio_cycle_bot(int delta) noexcept {
    const int n = static_cast<int>(cs_match_.bots().size());
    if (n <= 0) {
        ai_studio_bot_idx_ = 0;
        return;
    }
    ai_studio_bot_idx_ = ((ai_studio_bot_idx_ + delta) % n + n) % n;
}

void Engine::ai_debug_studio_cycle_cam() noexcept {
    const u8 next = static_cast<u8>((static_cast<u8>(ai_studio_cam_mode_) + 1u) % 4u);
    ai_studio_cam_mode_ = static_cast<ui::AiStudioCamMode>(next);
}

void Engine::handle_ai_debug_studio_hover(f32 mx, f32 my) noexcept {
    ai_studio_state_.mouse_x = mx;
    ai_studio_state_.mouse_y = my;
}

bool Engine::handle_ai_debug_studio_click(f32 mx, f32 my) {
    if (!ai_studio_open_) {
        return false;
    }
    ai_studio_state_.visible = true;
    ai_studio_state_.mouse_x = mx;
    ai_studio_state_.mouse_y = my;
    const ui::AiStudioHit hit = ui::hit_test_ai_debug_studio(
        ai_studio_state_,
        std::max(320.0f, hud_.screen_width()),
        std::max(240.0f, hud_.screen_height()),
        mx,
        my
    );
    if (hit.kind == ui::AiStudioHitKind::Nothing) {
        return false;
    }

    const i32 sel_bot_id = (ai_studio_bot_idx_ >= 0 && ai_studio_bot_idx_ < static_cast<int>(cs_match_.bots().size()))
        ? cs_match_.bots()[static_cast<std::size_t>(ai_studio_bot_idx_)].id
        : -1;

    switch (hit.kind) {
        case ui::AiStudioHitKind::Close:
            set_ai_debug_studio_open(false);
            break;
        case ui::AiStudioHitKind::PrevBot:
            ai_debug_studio_cycle_bot(-1);
            break;
        case ui::AiStudioHitKind::NextBot:
            ai_debug_studio_cycle_bot(1);
            break;
        case ui::AiStudioHitKind::CamPlayer:
            ai_studio_cam_mode_ = ui::AiStudioCamMode::Player;
            break;
        case ui::AiStudioHitKind::CamFirstPerson:
            ai_studio_cam_mode_ = ui::AiStudioCamMode::BotFirstPerson;
            break;
        case ui::AiStudioHitKind::CamChase:
            ai_studio_cam_mode_ = ui::AiStudioCamMode::BotChase;
            break;
        case ui::AiStudioHitKind::CamFree:
            ai_studio_cam_mode_ = ui::AiStudioCamMode::FreeCam;
            if (ai_studio_cam_eye_yup_.x == 0.0f && ai_studio_cam_eye_yup_.y == 0.0f && ai_studio_cam_eye_yup_.z == 0.0f) {
                ai_studio_cam_eye_yup_ = player_.eye_position_yup();
            }
            break;
        case ui::AiStudioHitKind::SimPause:
            ai_studio_paused_ = !ai_studio_paused_;
            break;
        case ui::AiStudioHitKind::SimSlow:
            ai_studio_paused_ = false;
            ai_studio_time_scale_ = 0.25f;
            break;
        case ui::AiStudioHitKind::SimNormal:
            ai_studio_paused_ = false;
            ai_studio_time_scale_ = 1.0f;
            break;
        case ui::AiStudioHitKind::ToggleFreeze: {
            const bool next_f = !console_.get_bool("bot_freeze", false);
            console_.set_cvar("bot_freeze", next_f ? "1" : "0");
            cs_match_.set_bot_freeze(next_f);
            break;
        }
        case ui::AiStudioHitKind::ToggleCoalition: {
            if (cs_match_.is_deathmatch_mode()) {
                const bool en = !cs_match_.is_bounty_coalition_enabled();
                cs_match_.set_bounty_coalition_enabled(en);
                if (en && !cs_match_.is_bounty_coalition_active()) {
                    local_cs_kills_ = std::max(local_cs_kills_, 10);
                    local_kill_streak_ = std::max(local_kill_streak_, 6);
                }
            }
            break;
        }
        case ui::AiStudioHitKind::PingSound: {
            const Vec3 src_g = ai_studio_cam_active_
                ? physics::BspCollisionWorld::yup_to_goldsrc(ai_studio_cam_eye_yup_)
                : player_.origin_goldsrc();
            cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
                src_g, 0, cs_player_team_, ai::SoundKind::GunshotRifle, 1200.0f, 0.0f
            });
            break;
        }
        case ui::AiStudioHitKind::Toggle3DPaths:
            ai_studio_show_paths_ = !ai_studio_show_paths_;
            break;
        case ui::AiStudioHitKind::Toggle3DNav:
            ai_studio_show_nav_ = !ai_studio_show_nav_;
            break;
        case ui::AiStudioHitKind::Toggle3DPickups:
            ai_studio_show_pickups_ = !ai_studio_show_pickups_;
            break;
        case ui::AiStudioHitKind::ToggleRadar:
            ai_studio_show_radar_ = !ai_studio_show_radar_;
            break;
        case ui::AiStudioHitKind::ConfAuto:
            cs_match_.set_bot_confidence_override(sel_bot_id, -1.0f);
            break;
        case ui::AiStudioHitKind::ConfSet0:
        case ui::AiStudioHitKind::ConfSet25:
        case ui::AiStudioHitKind::ConfSet50:
        case ui::AiStudioHitKind::ConfSet75:
        case ui::AiStudioHitKind::ConfSet100:
            cs_match_.set_bot_confidence_override(sel_bot_id, hit.value);
            break;
        case ui::AiStudioHitKind::Nothing:
            return false;
    }
    sync_ai_debug_studio_state();
    return true;
}

void Engine::update_ai_debug_studio_camera(const physics::MoveCommand& cmd, f32 raw_dt) noexcept {
    if (!ai_studio_open_ || ai_studio_cam_mode_ == ui::AiStudioCamMode::Player) {
        ai_studio_cam_active_ = false;
        return;
    }
    const auto& bots = cs_match_.bots();
    if (!bots.empty()) {
        if (ai_studio_bot_idx_ < 0 || ai_studio_bot_idx_ >= static_cast<int>(bots.size())) {
            ai_studio_bot_idx_ = 0;
        }
    }

    if (ai_studio_cam_mode_ == ui::AiStudioCamMode::FreeCam || bots.empty()) {
        ai_studio_cam_active_ = true;
        if (ai_studio_cam_eye_yup_.x == 0.0f && ai_studio_cam_eye_yup_.y == 0.0f && ai_studio_cam_eye_yup_.z == 0.0f) {
            ai_studio_cam_eye_yup_ = player_.eye_position_yup();
        }
        const f32 speed = cmd.crouch ? 220.0f : 520.0f;
        const f32 cp = std::cos(cmd.pitch);
        const Vec3 fwd{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};
        const Vec3 right{std::cos(cmd.yaw), 0.0f, std::sin(cmd.yaw)};
        ai_studio_cam_eye_yup_.x += (fwd.x * cmd.forward + right.x * cmd.right) * speed * raw_dt;
        ai_studio_cam_eye_yup_.y += (fwd.y * cmd.forward + right.y * cmd.right) * speed * raw_dt;
        ai_studio_cam_eye_yup_.z += (fwd.z * cmd.forward + right.z * cmd.right) * speed * raw_dt;
        ai_studio_cam_yaw_ = cmd.yaw;
        ai_studio_cam_pitch_ = cmd.pitch;
        return;
    }

    const auto& bot = bots[static_cast<std::size_t>(ai_studio_bot_idx_)];
    ai_studio_cam_active_ = true;
    const f32 eye_z = bot.crouching ? 12.0f : 28.0f;
    const Vec3 bot_eye_g{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + eye_z};
    const Vec3 bot_eye_yup = physics::BspCollisionWorld::goldsrc_to_yup(bot_eye_g);
    const f32 bot_cam_yaw = (math::kPi * 0.5f) - bot.yaw_rad;

    if (ai_studio_cam_mode_ == ui::AiStudioCamMode::BotFirstPerson) {
        ai_studio_cam_eye_yup_ = bot_eye_yup;
        ai_studio_cam_yaw_ = bot_cam_yaw;
        ai_studio_cam_pitch_ = std::clamp(bot.ai_agent.motor().pitch_deg() * (math::kPi / 180.0f), -1.2f, 1.2f);
    } else {
        // Wall-clamped 3rd-person Chase Cam behind the bot looking over its shoulder
        const Vec3 fwd_g{std::cos(bot.yaw_rad), std::sin(bot.yaw_rad), 0.0f};
        const Vec3 desired_g{
            bot_eye_g.x - fwd_g.x * 108.0f,
            bot_eye_g.y - fwd_g.y * 108.0f,
            bot_eye_g.z + 28.0f
        };
        const auto tr = collision_.valid() ? collision_.trace_hull(bot_eye_g, desired_g, 0u) : physics::TraceResult{};
        const Vec3 clamped_g = (collision_.valid() && tr.fraction < 1.0f && !tr.all_solid)
            ? Vec3{
                bot_eye_g.x + (desired_g.x - bot_eye_g.x) * std::max(0.18f, tr.fraction - 0.08f),
                bot_eye_g.y + (desired_g.y - bot_eye_g.y) * std::max(0.18f, tr.fraction - 0.08f),
                bot_eye_g.z + (desired_g.z - bot_eye_g.z) * std::max(0.18f, tr.fraction - 0.08f)
              }
            : desired_g;
        ai_studio_cam_eye_yup_ = physics::BspCollisionWorld::goldsrc_to_yup(clamped_g);
        ai_studio_cam_yaw_ = bot_cam_yaw;
        ai_studio_cam_pitch_ = -0.22f;
    }
}

void Engine::sync_ai_debug_studio_state() {
    auto& st = ai_studio_state_;
    st.visible = ai_studio_open_;
    st.sim_paused = ai_studio_paused_;
    st.time_scale = ai_studio_time_scale_;
    st.bots_frozen = cs_match_.bot_settings().bot_freeze;
    st.coalition_active = cs_match_.is_bounty_coalition_active();
    st.bounty_target_id = st.coalition_active ? cs_match_.ai_squad(0u).bounty().target_entity_id : -1;
    st.show_3d_paths = ai_studio_show_paths_;
    st.show_3d_nav = ai_studio_show_nav_;
    st.show_3d_pickups = ai_studio_show_pickups_;
    st.show_radar = ai_studio_show_radar_;
    st.cam_mode = ai_studio_cam_mode_;

    const auto& bots = cs_match_.bots();
    st.bot_count = static_cast<i32>(bots.size());
    st.inventory.clear();
    st.utility_bars.clear();
    st.radar_edges.clear();
    st.radar_blips.clear();

    Vec3 radar_center_g = player_.origin_goldsrc();
    if (bots.empty()) {
        st.selected_slot = 0;
        st.bot_id = -1;
        st.bot_name.clear();
        return;
    }

    if (ai_studio_bot_idx_ < 0 || ai_studio_bot_idx_ >= static_cast<int>(bots.size())) {
        ai_studio_bot_idx_ = 0;
    }
    const auto& b = bots[static_cast<std::size_t>(ai_studio_bot_idx_)];
    radar_center_g = b.pos_g;

    st.selected_slot = ai_studio_bot_idx_;
    st.bot_id = b.id;
    st.bot_name = b.name;
    st.team_label = cs_match_.is_deathmatch_mode() ? "DM" : ((b.team == world::kCsTeamCT) ? "CT" : "T");
    st.intent_label = world::bot_tactical_intent_name(b.tactical_intent);
    if (!b.alive) st.stance_label = "DEAD";
    else if (b.forced_crouch_ceiling) st.stance_label = "DUCT-CROUCH";
    else if (b.crouching) st.stance_label = "CROUCH";
    else if (b.stealth_walking) st.stance_label = "STEALTH";
    else st.stance_label = "STAND";

    st.health = b.health;
    st.armor = b.armor;
    st.speed_ups = std::sqrt(b.vel_g.x * b.vel_g.x + b.vel_g.y * b.vel_g.y);
    st.yaw_deg = b.yaw_rad * (180.0f / math::kPi);
    st.active_weapon = b.weapon_name;
    st.clip = b.clip;
    if (cs_match_.is_deathmatch_mode()) {
        const std::size_t aidx = static_cast<std::size_t>(b.active_dm_weapon);
        st.reserve = (aidx < b.dm_inventory.size()) ? b.dm_inventory[aidx].reserve : 0;
        for (std::size_t wi = 0; wi < b.dm_inventory.size(); ++wi) {
            if (!b.dm_inventory[wi].owned) continue;
            const auto wid = static_cast<world::WeaponId>(wi);
            st.inventory.push_back({
                world::weapon_spec(wid).display_name,
                b.dm_inventory[wi].clip,
                b.dm_inventory[wi].reserve,
                wid == b.active_dm_weapon
            });
        }
    } else {
        st.reserve = b.max_clip * 3;
        st.inventory.push_back({b.weapon_name, b.clip, st.reserve, true});
    }

    st.conf_total = b.confidence.total;
    st.conf_vitals = b.confidence.vitals;
    st.conf_weapon = b.confidence.weapon;
    st.conf_allies = b.confidence.allies;
    st.conf_terrain = b.confidence.terrain;
    st.conf_momentum = b.confidence.momentum;
    st.conf_override_active = b.confidence.override_active;

    const char* active_u_name = b.ai_agent.brain().active_action_name();
    for (const auto& ue : b.utility_scores) {
        if (ue.action_name == nullptr || ue.score <= 0.001f) continue;
        const bool is_act = (active_u_name != nullptr && std::strcmp(active_u_name, ue.action_name) == 0);
        st.utility_bars.push_back({ue.action_name, ue.score, is_act});
    }

    st.enemy_visible = b.cached_enemy_visible;
    st.awareness_pct = b.last_awareness_pct;
    if (b.cached_enemy_visible) {
        char tb[64];
        const f32 ed = std::sqrt(
            (b.cached_enemy_pos_g.x - b.pos_g.x) * (b.cached_enemy_pos_g.x - b.pos_g.x) +
            (b.cached_enemy_pos_g.y - b.pos_g.y) * (b.cached_enemy_pos_g.y - b.pos_g.y)
        );
        std::snprintf(tb, sizeof(tb), "THREAT: %s (%.0fu)",
                      b.cached_enemy_is_player ? "PLAYER" : ("BOT #" + std::to_string(b.cached_enemy_bot_id)).c_str(),
                      ed);
        st.threat_summary = tb;
    } else if (b.investigate_timer > 0.0f) {
        st.threat_summary = "THREAT: INVESTIGATING LKP";
    } else {
        st.threat_summary = "THREAT: NONE";
    }

    if (const auto* snd = b.ai_agent.perception().strongest_recent_sound(static_cast<f32>(net_clock_s_), 4.0f)) {
        const f32 sd = std::sqrt(
            (snd->estimated_pos_g.x - b.pos_g.x) * (snd->estimated_pos_g.x - b.pos_g.x) +
            (snd->estimated_pos_g.y - b.pos_g.y) * (snd->estimated_pos_g.y - b.pos_g.y)
        );
        char hb[64];
        std::snprintf(hb, sizeof(hb), "HEARD: SND @ %.0fu", sd);
        st.hearing_summary = hb;
    } else {
        st.hearing_summary = "HEARING: QUIET";
    }

    if (st.coalition_active) {
        char cb[64];
        std::snprintf(cb, sizeof(cb), "COALITION: HUNT #%d (+%d)",
                      st.bounty_target_id, cs_match_.ai_squad(0u).bounty().target_lead);
        st.coalition_summary = cb;
    } else {
        st.coalition_summary = cs_match_.is_deathmatch_mode() ? "COALITION: STANDBY" : "COALITION: CS TEAM";
    }

    st.nav_node_id = b.current_nav_node;
    st.local_exposure = b.local_exposure;
    st.local_danger = b.local_danger;
    st.near_cover = b.near_cover;
    st.crouch_ceiling = b.forced_crouch_ceiling;
    st.path_wp_idx = static_cast<i32>(b.nav_path_idx);
    st.path_wp_count = static_cast<i32>(b.nav_path.size());
    st.pickup_goal_summary = (b.claimed_pickup_id >= 0)
        ? ("SCAVENGE CLAIM: PICKUP #" + std::to_string(b.claimed_pickup_id))
        : "";

    // Build Top-Down 2D Tactical Radar (NavGraph edges + active path + pickups + actors)
    const f32 range = std::max(256.0f, st.radar_range_u);
    const f32 inv_r = 1.0f / range;
    if (st.show_radar) {
        if (!cs_match_.ai_nav_graph().empty()) {
            std::vector<ai::NavDebugEdge> dbg_edges;
            cs_match_.ai_nav_graph().collect_debug_edges(radar_center_g, range * 0.92f, dbg_edges);
            const std::size_t n_e = std::min<std::size_t>(dbg_edges.size(), 48u);
            for (std::size_t ei = 0; ei < n_e; ++ei) {
                const auto& e = dbg_edges[ei];
                u8 ek = 0u;
                if ((e.flags & ai::NavEdgeFlags::kCrouch) != 0u) ek = 1u;
                else if (e.max_danger >= 0.45f) ek = 2u;
                st.radar_edges.push_back({
                    (e.a_g.x - radar_center_g.x) * inv_r,
                    (e.a_g.y - radar_center_g.y) * inv_r,
                    (e.b_g.x - radar_center_g.x) * inv_r,
                    (e.b_g.y - radar_center_g.y) * inv_r,
                    ek
                });
            }
        }
        // Selected bot's active path edges in gold
        if (b.nav_path_idx < b.nav_path.size()) {
            Vec3 prev = b.pos_g;
            const std::size_t limit = std::min<std::size_t>(b.nav_path.size(), b.nav_path_idx + 12u);
            for (std::size_t pi = b.nav_path_idx; pi < limit; ++pi) {
                const Vec3 nxt = b.nav_path[pi];
                st.radar_edges.push_back({
                    (prev.x - radar_center_g.x) * inv_r,
                    (prev.y - radar_center_g.y) * inv_r,
                    (nxt.x - radar_center_g.x) * inv_r,
                    (nxt.y - radar_center_g.y) * inv_r,
                    3u
                });
                prev = nxt;
            }
        }
        // Pickups on radar
        for (const auto& pk : world_sim_.pickups()) {
            if (pk.respawn_timer > 0.0f) continue;
            const f32 rx = (pk.origin_goldsrc.x - radar_center_g.x) * inv_r;
            const f32 ry = (pk.origin_goldsrc.y - radar_center_g.y) * inv_r;
            if (std::abs(rx) > 1.0f || std::abs(ry) > 1.0f) continue;
            const bool is_wep = (pk.kind == world::PickupKind::Weapon || pk.kind == world::PickupKind::Ammo);
            st.radar_blips.push_back({rx, ry, 0.0f, static_cast<u8>(is_wep ? 3u : 4u)});
        }
        // Player blip
        if (!player_dead_) {
            const Vec3 pg = player_.origin_goldsrc();
            const f32 rx = (pg.x - radar_center_g.x) * inv_r;
            const f32 ry = (pg.y - radar_center_g.y) * inv_r;
            if (std::abs(rx) <= 1.0f && std::abs(ry) <= 1.0f) {
                st.radar_blips.push_back({rx, ry, 0.0f, 6u});
            }
        }
        // Other bots + selected bot at center
        for (const auto& ob : bots) {
            if (!ob.alive) continue;
            const f32 rx = (ob.pos_g.x - radar_center_g.x) * inv_r;
            const f32 ry = (ob.pos_g.y - radar_center_g.y) * inv_r;
            if (std::abs(rx) > 1.0f || std::abs(ry) > 1.0f) continue;
            u8 bk = 1u;
            if (ob.id == b.id) bk = 0u;
            else if (cs_match_.is_deathmatch_mode()) bk = (st.coalition_active && ob.id != st.bounty_target_id) ? 1u : 2u;
            else bk = (ob.team == b.team) ? 1u : 2u;
            st.radar_blips.push_back({rx, ry, ob.yaw_rad, bk});
        }
        // LKP / Sound marker
        if (b.cached_enemy_visible || b.investigate_timer > 0.0f) {
            const Vec3 mk = b.cached_enemy_visible ? b.cached_enemy_pos_g : b.investigate_pos_g;
            const f32 rx = (mk.x - radar_center_g.x) * inv_r;
            const f32 ry = (mk.y - radar_center_g.y) * inv_r;
            if (std::abs(rx) <= 1.0f && std::abs(ry) <= 1.0f) {
                st.radar_blips.push_back({rx, ry, 0.0f, 5u});
            }
        }
    }
}


} // namespace gsr::runtime
