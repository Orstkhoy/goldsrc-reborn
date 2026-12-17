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

void Engine::step_player(const physics::MoveCommand& raw_cmd, f32 dt) {
    if (!initialized_ || !has_world_) {
        return;
    }
    if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
    const f32 raw_dt = std::min(dt, 0.05f);
    dt = raw_dt;

    console_.set_multiplayer_client_restricted(net_client_.is_connected() && !net_server_.is_running());
    (void)console_.cbuf_execute();

    physics::MoveCommand cmd = raw_cmd;
    if (!console_overlay_open_ && !main_menu_state_.visible && !chat_input_open_) {
        const f32 bf = (bound_actions_.forward > 0 ? 1.0f : 0.0f) - (bound_actions_.back > 0 ? 1.0f : 0.0f);
        const f32 br = (bound_actions_.moveright > 0 ? 1.0f : 0.0f) - (bound_actions_.moveleft > 0 ? 1.0f : 0.0f);
        const f32 bu = (bound_actions_.moveup > 0 || bound_actions_.jump > 0 ? 1.0f : 0.0f) -
                       (bound_actions_.movedown > 0 || bound_actions_.duck > 0 ? 1.0f : 0.0f);
        if (std::abs(bf) > 0.0f) cmd.forward = std::clamp(cmd.forward + bf, -1.0f, 1.0f);
        if (std::abs(br) > 0.0f) cmd.right   = std::clamp(cmd.right + br, -1.0f, 1.0f);
        if (std::abs(bu) > 0.0f) cmd.up      = std::clamp(cmd.up + bu, -1.0f, 1.0f);
        cmd.jump     = cmd.jump     || (bound_actions_.jump > 0);
        cmd.crouch   = cmd.crouch   || (bound_actions_.duck > 0);
        cmd.sprint   = cmd.sprint   || (bound_actions_.speed > 0);
        cmd.use      = cmd.use      || (bound_actions_.use > 0);
        cmd.fire     = cmd.fire     || (bound_actions_.attack > 0);
        cmd.alt_fire = cmd.alt_fire || (bound_actions_.attack2 > 0);
        cmd.reload   = cmd.reload   || (bound_actions_.reload > 0);

        const f32 yaw_dir = (bound_actions_.turn_right > 0 ? 1.0f : 0.0f) - (bound_actions_.turn_left > 0 ? 1.0f : 0.0f);
        const f32 pitch_dir = (bound_actions_.look_up > 0 ? 1.0f : 0.0f) - (bound_actions_.look_down > 0 ? 1.0f : 0.0f);
        if (std::abs(yaw_dir) > 0.0f || std::abs(pitch_dir) > 0.0f) {
            const f32 dyaw = yaw_dir * console_.get_float("cl_yawspeed", 210.0f) * math::kDegToRad * raw_dt;
            const f32 dpitch = pitch_dir * console_.get_float("cl_pitchspeed", 225.0f) * math::kDegToRad * raw_dt;
            cmd.yaw += dyaw;
            cmd.pitch = std::clamp(cmd.pitch + dpitch, -1.50f, 1.50f);
            bound_view_dyaw_rad_ += dyaw;
            bound_view_dpitch_rad_ += dpitch;
        }
    }

    last_view_yaw_ = cmd.yaw;
    last_view_pitch_ = cmd.pitch;

    poll_ai_studio_bridge();

    // Keep ai_debug_studio CVar and runtime Studio open state synchronized
    const bool cvar_studio = console_.get_bool("ai_debug_studio", false);
    if (cvar_studio != ai_studio_open_) {
        ai_studio_open_ = cvar_studio;
        if (!ai_studio_open_) {
            ai_studio_cam_active_ = false;
            ai_studio_paused_ = false;
            ai_studio_step_once_ = false;
            ai_studio_time_scale_ = 1.0f;
        }
    }
    update_ai_debug_studio_camera(cmd, raw_dt);
    if (ai_studio_open_ && ai_studio_paused_) {
        if (ai_studio_step_once_) {
            ai_studio_step_once_ = false;
            dt = 0.01f;
        } else {
            step_sparks_and_decals(0.0f);
            refresh_ai_studio_cached_snapshot();
            return;
        }
    } else if (ai_studio_open_ && std::abs(ai_studio_time_scale_ - 1.0f) > 0.01f) {
        dt = std::clamp(raw_dt * ai_studio_time_scale_, 0.0005f, 0.10f);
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

    if (!pending_wheel_releases_.empty()) {
        auto wheel_keys = std::move(pending_wheel_releases_);
        pending_wheel_releases_.clear();
        for (const auto& wk : wheel_keys) {
            (void)handle_key_event(wk, false);
        }
    }

    audio_.update_listener(player_.eye_position_yup(), cmd.yaw, cmd.pitch);
    refresh_ai_studio_cached_snapshot();
}


} // namespace gsr::runtime
