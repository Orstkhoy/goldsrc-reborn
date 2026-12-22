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
    if (net_server_.is_running()) {
        net_server_.set_bot_count(static_cast<u8>(std::clamp<std::size_t>(cs_match_.bots().size(), 0u, 31u)));
        if (server_browser_dialog_.visible) {
            if (active_invite_code_.empty()) {
                (void)generate_active_invite_code();
            }
            server_browser_dialog_.active_room_code = active_invite_code_;
        }
    } else if (server_browser_dialog_.visible) {
        server_browser_dialog_.active_room_code.clear();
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
        {
            std::vector<net::PlayerNetState> net_bots;
            const auto& bots = cs_match_.bots();
            net_bots.reserve(bots.size());
            for (const auto& b : bots) {
                net::PlayerNetState bs{};
                bs.slot = static_cast<u8>(std::clamp(static_cast<i32>(net::kBotSlotBase) + b.id,
                                                     static_cast<i32>(net::kBotSlotBase), 254));
                bs.active = true;
                bs.origin_goldsrc = b.pos_g;
                bs.velocity_goldsrc = b.vel_g;
                bs.yaw = b.yaw_rad;
                bs.pitch = b.aim_pitch_rad;
                bs.health = static_cast<u8>(std::clamp(std::ceil(b.health), 0.0f, 255.0f));
                bs.armor = static_cast<u8>(std::clamp(std::ceil(b.armor), 0.0f, 255.0f));
                bs.weapon_id = (mod_manifest_.kind == formats::ModKind::CounterStrike)
                    ? net::net_weapon_id_from_classname(b.weapon_classname, true)
                    : static_cast<u8>(b.active_dm_weapon);
                bs.flags = 0u;
                if (b.alive) bs.flags |= net::kStateAlive;
                if (b.crouching) bs.flags |= net::kStateCrouch;
                if (b.shoot_pose_hold_s > 0.0f) bs.flags |= net::kStateFiring;
                if (b.reload_timer > 0.0f) bs.flags |= net::kStateReload;
                bs.frags = static_cast<i16>(b.kills);
                bs.deaths = static_cast<i16>(b.deaths);
                bs.team = (b.team == world::kCsTeamT) ? net::TeamId::Red
                        : ((b.team == world::kCsTeamCT) ? net::TeamId::Blue : net::TeamId::None);
                bs.name = b.name;
                bs.model_name = "gordon";
                net_bots.push_back(std::move(bs));
            }
            net_server_.set_bot_states(std::move(net_bots), net_clock_s_);
        }
        net_server_.tick(collision_, net_clock_s_, dt);
        {
            const auto bot_hits = net_server_.take_bot_hit_events();
            if (!bot_hits.empty()) {
                world::CsMatchEvents hit_ev{};
                for (const auto& bh : bot_hits) {
                    (void)cs_match_.damage_bot(
                        bh.bot_id, bh.damage, bh.headshot, "Player", "Weapon",
                        hit_ev, 0.75f, world::kCsTeamNone, &collision_, "",
                        static_cast<i32>(bh.attacker_slot), bh.hit_pos_g
                    );
                }
            }
        }
        if (auto next_map = net_server_.take_pending_map_change()) {
            pending_changelevel_ = *next_map;
        }
    }

    audio_.set_master_volume(console_.get_float("volume", 0.8f));
    audio_.set_muted(console_.get_bool("snd_mute", false));
    {
        const f32 bgm = console_.get_float("bgmvolume", 1.0f);
        audio_.set_music_volume(console_.get_float("MP3Volume", 0.80f) * ((bgm > 0.01f) ? bgm : 0.0f));
    }
    if (fastswitch_preview_open_) {
        fastswitch_timer_ -= dt;
        if (fastswitch_timer_ <= 0.0f) {
            cancel_fastswitch_preview();
        }
    }
    if (weapon_hud_flash_timer_ > 0.0f) {
        weapon_hud_flash_timer_ = std::max(0.0f, weapon_hud_flash_timer_ - dt);
    }
    for (auto it = pickup_notices_.begin(); it != pickup_notices_.end();) {
        it->timer_s -= dt;
        if (it->timer_s <= 0.0f) {
            it = pickup_notices_.erase(it);
        } else {
            it->notice.alpha = std::clamp(it->timer_s / 0.85f, 0.0f, 1.0f);
            ++it;
        }
    }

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
            cs_match_.step_bots(collision_, p_g, p_eye_g, cs_player_team_, false, cs_round_.is_freeze_time(), dt, mev, &world_sim_);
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
                cs_match_.step_bots(collision_, p_g, p_eye_g, cs_player_team_, false, false, dt, mev, &world_sim_);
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
                net_client_.send_user_cmd(net_cmd, active_net_weapon_code(), kNetCmdStep, net_clock_s_, player_.origin_goldsrc());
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
                const f32 spec_eye_z = target->crouching ? 12.0f : 28.0f;
                const Vec3 bot_eye_g{target->pos_g.x, target->pos_g.y, target->pos_g.z + spec_eye_z};
                const Vec3 bot_eye_yup = physics::BspCollisionWorld::goldsrc_to_yup(bot_eye_g);
                if (spec_cam_mode_ == SpectatorCamMode::FirstPerson) {
                    spec_cam_eye_yup_ = bot_eye_yup;
                    spec_cam_yaw_ = (math::kPi * 0.5f) - target->yaw_rad;
                    spec_cam_pitch_ = std::clamp(-target->ai_agent.motor().pitch_deg() * (math::kPi / 180.0f), -1.2f, 1.2f);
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
    mp.hl1_shift_mode   = std::clamp(console_.get_int("cl_hl1_shift_mode", 0), 0, 2);
    const bool net_remote_client = net_client_.is_connected() && !net_server_.is_running();
    mp.sv_allow_sprint  = net_remote_client
        ? net_client_.match_state().allow_sprint
        : console_.get_bool("sv_allow_sprint", false);
    if (net_server_.is_running()) {
        net_server_.set_allow_sprint(console_.get_bool("sv_allow_sprint", false));
    }
    const f32 cp = std::cos(cmd.pitch);
    const Vec3 look_dir_yup{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};

    // Detect moving brush entity under the player's feet BEFORE advancing world movers/vehicles
    i32 ground_entity_id = -1;
    if (!player_.is_noclip() && player_.is_on_ground()) {
        const Vec3 p_org = player_.origin_goldsrc();
        const u32 hull = player_.is_crouching() ? 3u : 1u;
        const auto ground_tr = collision_.trace_hull(p_org, {p_org.x, p_org.y, p_org.z - 2.0f}, hull);
        if (ground_tr.fraction < 1.0f && ground_tr.hit_entity_id > 0) {
            ground_entity_id = ground_tr.hit_entity_id;
        }
    }

    // Feed live player vehicle/turret input & step world movers/vehicles/turrets BEFORE player_.step
    world_sim_.set_vehicle_control_input({cmd.forward, cmd.right, cmd.fire, cmd.jump});
    world_sim_.step(player_.origin_goldsrc(), player_.eye_position_yup(), look_dir_yup, cmd.use, dt, &collision_, player_.is_crouching());
    if (ground_entity_id <= 0 && world_sim_.is_controlling_vehicle()) {
        ground_entity_id = world_sim_.controlled_vehicle_id();
    }

    mp.frozen = (is_cs_mode && (cs_round_.is_freeze_time() || cs_match_.planting_active() || cs_match_.defusing_active())) ||
                world_sim_.is_controlling_vehicle() ||
                world_sim_.is_controlling_turret();
    mp.auto_bhop        = console_.get_bool("sv_autobunnyhopping", false);
    mp.weapon_max_speed = mod_arsenal_.is_active() ? mod_arsenal_.active_max_speed() : 250.0f;
    player_.set_params(mp);

    // Carry the standing/driving player smoothly with coupled 3-axis (translation + pitch/yaw/roll) mover kinematics
    Vec3 last_carry{0.0f, 0.0f, 0.0f};
    if (ground_entity_id > 0 && !player_.is_noclip() && (player_.is_on_ground() || world_sim_.is_controlling_vehicle())) {
        const Vec3 trans = world_sim_.entity_frame_delta(ground_entity_id);
        Vec3 ang_deg = world_sim_.entity_angle_delta_deg(ground_entity_id);
        const f32 dyaw = world_sim_.entity_yaw_delta(ground_entity_id);
        if (std::abs(ang_deg.y) < 1e-5f && std::abs(dyaw) > 1e-6f) {
            ang_deg.y = dyaw * (180.0f / math::kPi);
        }
        const Vec3 new_pivot = world_sim_.entity_world_pivot(ground_entity_id);
        const physics::BrushMoverTransformDelta mover_delta{
            {new_pivot.x - trans.x, new_pivot.y - trans.y, new_pivot.z - trans.z},
            trans,
            ang_deg
        };
        const Vec3 carry = physics::compute_3axis_rider_carry_goldsrc(player_.origin_goldsrc(), mover_delta);
        last_carry = carry;
        if (std::abs(carry.x) > 1e-6f || std::abs(carry.y) > 1e-6f || std::abs(carry.z) > 1e-6f) {
            // Translate 1:1 with the mover's exact frame delta; only seed base_velocity for jump-off inertia
            // when the player initiates a jump off the platform, NEVER simultaneously on ground (which moved 2x!).
            player_.translate_goldsrc(carry);
            if (cmd.jump && dt > 1e-4f) {
                player_.set_base_velocity_goldsrc({carry.x / dt, carry.y / dt, carry.z / dt});
            } else {
                player_.clear_base_velocity();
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

    // Ensure player hull never clips inside a func_pushable crate pinned against a wall
    if (!player_.is_noclip()) {
        Vec3 p_sep = player_.origin_goldsrc();
        if (world_sim_.resolve_player_pushable_separation(p_sep, player_.is_crouching())) {
            player_.translate_goldsrc(math::sub(p_sep, player_.origin_goldsrc()));
        }
    }

    // SV_PushMove / SV_PushRotate: resolve standing or airborne player overlapped by 3-axis moving/rotating brushes
    if (!player_.is_noclip()) {
        const u32 p_hull = player_.is_crouching() ? 3u : 1u;
        if (std::abs(last_carry.x) > 1e-6f || std::abs(last_carry.y) > 1e-6f || std::abs(last_carry.z) > 1e-6f) {
            (void)player_.resolve_moving_solid_push(collision_, last_carry);
        } else {
            for (const auto& box : dynamic_solids) {
                const Vec3 fd = world_sim_.entity_frame_delta(box.entity_id);
                const Vec3 ad = world_sim_.entity_angle_delta_deg(box.entity_id);
                if (math::dot(fd, fd) > 1e-6f || math::dot(ad, ad) > 1e-6f) {
                    const Vec3 np = world_sim_.entity_world_pivot(box.entity_id);
                    const physics::BrushMoverTransformDelta md{{np.x - fd.x, np.y - fd.y, np.z - fd.z}, fd, ad};
                    Vec3 p_org = player_.origin_goldsrc();
                    if (physics::resolve_3axis_brush_push_goldsrc(collision_, p_org, p_hull, md)) {
                        player_.translate_goldsrc(math::sub(p_org, player_.origin_goldsrc()));
                        break;
                    }
                    if (player_.resolve_moving_solid_push(collision_, fd)) {
                        break;
                    }
                }
            }
        }
    }

    player_.step(collision_, cmd, dt);

    if (!player_.is_noclip() && !player_dead_) {
        Vec3 p_org = player_.origin_goldsrc();
        Vec3 p_vel = player_.velocity_goldsrc();
        if (cs_match_.resolve_player_actor_collision(p_org, p_vel, player_.is_crouching(), &collision_)) {
            player_.restore_state_goldsrc(p_org, p_vel, false, player_.is_crouching());
        }
    }

    step_player_hazards_and_footsteps(player_.last_events(), is_cs_mode, dt);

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
                cs_match_.set_bot_pose_freeze(console_.get_bool("bot_pose_freeze", false));
                const Vec3 p_amb = has_world_ ? sample_entity_ambient_rgb(player_.origin_goldsrc()) : Vec3{0.78f, 0.78f, 0.78f};
                f32 p_light = std::clamp(0.2126f * p_amb.x + 0.7152f * p_amb.y + 0.0722f * p_amb.z, 0.0f, 1.0f);
                const bool p_flashing = !player_dead_ && (cmd.fire || flashlight_on_);
                if (p_flashing) p_light = std::max(p_light, 0.95f);
                const world::WeaponId aw = weapons_.active_weapon();
                const f32 p_threat = (aw == world::WeaponId::Rpg || aw == world::WeaponId::Gauss || aw == world::WeaponId::Egon || aw == world::WeaponId::Crossbow)
                    ? 1.75f
                    : (aw == world::WeaponId::Crowbar ? 0.35f : 1.15f);
                cs_match_.set_friendly_fire(console_.get_bool("mp_friendlyfire", false));
                cs_match_.set_player_telemetry(player_.is_crouching(), player_.velocity_goldsrc(), health_f_, suit_f_, p_light, p_flashing, p_threat);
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
                cs_match_.step_bots(collision_, p_g, p_eye_g, world::kCsTeamNone, !player_dead_, false, dt, mev, &world_sim_);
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
        cs_match_.set_bot_pose_freeze(console_.get_bool("bot_pose_freeze", false));
        const Vec3 p_amb = has_world_ ? sample_entity_ambient_rgb(player_.origin_goldsrc()) : Vec3{0.78f, 0.78f, 0.78f};
        f32 p_light = std::clamp(0.2126f * p_amb.x + 0.7152f * p_amb.y + 0.0722f * p_amb.z, 0.0f, 1.0f);
        const bool p_flashing = !player_dead_ && (cmd.fire || flashlight_on_);
        if (p_flashing) p_light = std::max(p_light, 0.95f);
        const auto* active_d_tel = mod_arsenal_.is_active() ? mod_arsenal_.active_def() : nullptr;
        const bool p_sniper = (active_d_tel != nullptr && (active_d_tel->classname == "weapon_awp" || active_d_tel->classname == "weapon_scout"));
        const bool p_knife = (active_d_tel != nullptr && active_d_tel->classname == "weapon_knife");
        const f32 p_threat = p_sniper ? 1.85f : (p_knife ? 0.35f : 1.25f);
        cs_match_.set_friendly_fire(console_.get_bool("mp_friendlyfire", false));
        cs_match_.set_player_telemetry(player_.is_crouching(), player_.velocity_goldsrc(), health_f_, suit_f_, p_light, p_flashing, p_threat);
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
        (void)cs_match_.try_pickup_weapons(p_g, cs_player_team_, has_primary, has_pistol, dt, mev, cs_has_defuse_kit_);
        cs_match_.step_bots(
            collision_,
            p_g,
            p_eye_g,
            cs_player_team_,
            !player_dead_,
            cs_round_.is_freeze_time(),
            dt,
            mev,
            &world_sim_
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


    execute_player_weapon_and_turret_fire(cmd, eye_yup, look_dir_yup, is_cs_mode, dt);

    // Step dynamic impact sparks (gravity + billboard emission) and upload oriented bullet decals
    step_projectiles(dt, physics::BspCollisionWorld::yup_to_goldsrc(eye_yup), physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup));
    step_sparks_and_decals(dt);

    // Apply hazard damage events (trigger_hurt)
    for (const auto& dmg : world_sim_.take_damage_events()) {
        apply_damage(dmg.amount, dmg.bypass_armor);
    }

    auto hl1_weapon_script_name = [](world::WeaponId wid) noexcept -> const char* {
        switch (wid) {
            case world::WeaponId::Crowbar:     return "weapon_crowbar";
            case world::WeaponId::Handgun9mm:  return "weapon_9mmhandgun";
            case world::WeaponId::Magnum357:   return "weapon_357";
            case world::WeaponId::Mp5:         return "weapon_9mmar";
            case world::WeaponId::Shotgun:     return "weapon_shotgun";
            case world::WeaponId::Crossbow:    return "weapon_crossbow";
            case world::WeaponId::Rpg:         return "weapon_rpg";
            case world::WeaponId::Gauss:       return "weapon_gauss";
            case world::WeaponId::Egon:        return "weapon_egon";
            case world::WeaponId::Hornetgun:   return "weapon_hornetgun";
            case world::WeaponId::HandGrenade: return "weapon_handgrenade";
            case world::WeaponId::Satchel:     return "weapon_satchel";
            case world::WeaponId::Tripmine:    return "weapon_tripmine";
            case world::WeaponId::Snark:       return "weapon_snark";
            default:                           return "";
        }
    };
    // Apply pickup & wall-charger events (healthkits, HEV batteries, weapons, ammo)
    for (const auto& pk : world_sim_.take_pickup_events()) {
        if (pk.kind == world::PickupKind::Health) {
            if (health_f_ < 100.0f) {
                health_f_ = std::min(100.0f, health_f_ + static_cast<f32>(pk.amount));
                hud_health_ = static_cast<int>(std::ceil(health_f_));
                push_pickup_notice("cross", pk.amount);
                trigger_screen_flash(0.18f, 0.90f, 0.35f, 0.24f);
            }
        } else if (pk.kind == world::PickupKind::Battery) {
            if (suit_f_ < 100.0f) {
                suit_f_ = std::min(100.0f, suit_f_ + static_cast<f32>(pk.amount));
                hud_suit_ = static_cast<int>(std::ceil(suit_f_));
                push_pickup_notice("suit_full", pk.amount);
                trigger_screen_flash(0.95f, 0.72f, 0.16f, 0.24f);
            }
        } else if (pk.kind == world::PickupKind::Weapon) {
            if (weapons_.give_weapon(pk.weapon, pk.amount)) {
                if (const char* ws = hl1_weapon_script_name(pk.weapon); *ws) {
                    push_pickup_notice(std::string(ws) + "_weapon");
                }
                trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.22f);
            }
        } else if (pk.kind == world::PickupKind::Ammo) {
            if (weapons_.give_ammo(pk.weapon, pk.amount)) {
                if (const char* ws = hl1_weapon_script_name(pk.weapon); *ws) {
                    push_pickup_notice(std::string(ws) + "_ammo", pk.amount);
                }
                trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.18f);
            }
        } else if (pk.kind == world::PickupKind::Mp5GrenadeAmmo) {
            if (weapons_.give_mp5_grenades(pk.amount)) {
                push_pickup_notice("weapon_9mmar_ammo2", pk.amount);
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

    audio_.set_underwater_muffle(player_.water_level() >= 3);
    if (world_sim_.has_active_room_type()) {
        const u8 rt = world_sim_.active_room_type();
        if (rt != last_env_room_type_) {
            last_env_room_type_ = rt;
            console_.set_cvar("room_type", std::to_string(rt));
        }
        audio_.set_room_type(rt);
    } else {
        audio_.set_room_type(static_cast<u8>(std::clamp(console_.get_int("room_type", 0), 0, 28)));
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
            net_client_.send_user_cmd(net_cmd, active_net_weapon_code(), kNetCmdStep, net_clock_s_, player_.origin_goldsrc());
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
                if (!loaded_local && !net_server_.is_running() && console_.get_bool("cl_allowdownload", true)) {
                    const std::string clean_dl = net::sanitize_download_map_basename(srv_map);
                    const std::filesystem::path dl_dir = (!game_folder_path_.empty() ? game_folder_path_ : std::filesystem::temp_directory_path()) / "downloads" / "maps";
                    if (!clean_dl.empty()) {
                        const std::filesystem::path cached_path = dl_dir / clean_dl;
                        std::error_code ec;
                        if (std::filesystem::exists(cached_path, ec)) {
                            std::ifstream cf(cached_path, std::ios::binary);
                            std::vector<u8> cbytes((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
                            if (!cbytes.empty() && (net_client_.server_map_crc32() == 0u ||
                                net::crc32_ieee(cbytes) == net_client_.server_map_crc32())) {
                                loaded_local = static_cast<bool>(load_bsp_file(cached_path));
                            }
                        }
                        if (!loaded_local && !net_client_.server_download_url().empty()) {
                            std::vector<u8> fast_bytes;
                            std::string fast_err;
                            if (net::fetch_fastdl_map_http(net_client_.server_download_url(), clean_dl,
                                                           net_client_.server_map_crc32(), fast_bytes, fast_err)) {
                                std::filesystem::create_directories(dl_dir, ec);
                                std::ofstream out(cached_path, std::ios::binary | std::ios::trunc);
                                out.write(reinterpret_cast<const char*>(fast_bytes.data()), static_cast<std::streamsize>(fast_bytes.size()));
                                out.close();
                                loaded_local = static_cast<bool>(load_bsp_file(cached_path));
                            }
                        }
                        if (!loaded_local && net_client_.server_allows_download() && net_client_.server_map_size_bytes() > 0u) {
                            (void)net_client_.begin_inband_map_download(clean_dl, net_client_.server_map_size_bytes(),
                                                                        net_client_.server_map_crc32());
                            chat_lines_.push_back("DOWNLOADING MAP " + clean_dl + "...");
                        }
                    }
                }
                if (!loaded_local && !net_client_.map_transfer_status().active) {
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
