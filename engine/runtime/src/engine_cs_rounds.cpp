// The rounds of Counter-Strike: alone against bots the game counts them itself, on a server it follows those of the server.

#include "gsr/runtime/engine.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gsr::runtime {

bool Engine::follows_server_round() const noexcept {
    return net_client_.is_connected() && net_client_.cs_round_state().phase != net::CsNetRoundPhase::Disabled;
}

// The server tells its time once a second. In between the clock goes on here.
world::CsRoundState Engine::round_of_server(f32 dt) {
    const auto& server = net_client_.cs_round_state();
    const bool is_ticking = server.phase == net::CsNetRoundPhase::Live && server.bomb_planted;
    world::CsRoundState round = cs_round_.state();
    round.phase = server.phase == net::CsNetRoundPhase::Freeze     ? world::CsRoundPhase::FreezeTime
                  : server.phase == net::CsNetRoundPhase::RoundEnd ? world::CsRoundPhase::RoundEnd
                  : is_ticking                                     ? world::CsRoundPhase::BombPlanted
                                                                   : world::CsRoundPhase::Live;
    const f32 told = is_ticking ? server.bomb_timer_s : server.phase_timer_s;
    const bool is_news = std::exchange(server_round_time_, told) != told;
    round.phase_timer_s = is_news || round.phase != cs_round_.state().phase ? told : std::max(0.0f, round.phase_timer_s - dt);
    round.ct_score = server.ct_wins;
    round.t_score = server.t_wins;
    round.bomb_planted = server.bomb_planted;
    round.winner_banner = server.winner_team == 2u ? "Counter-Terrorists Win!" : "Terrorists Win!";
    return round;
}

// A bomb or the hostages decide a round. On a server only the host may say so, and the server ends the round for everybody.
bool Engine::end_cs_round_here(bool ct_won, std::string_view banner, world::CsRoundEndReason reason) {
    if (!follows_server_round()) return cs_round_.force_round_end(ct_won, banner, reason);
    if (net_server_.is_running()) net_server_.report_round_won(ct_won ? 2u : 1u, banner);
    return false;
}

void Engine::step_cs_round(f32 dt) {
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
            if (net_server_.is_running()) { // Everybody starts again, not only the host
                mod_arsenal_.set_money(static_cast<int>(console_.get_float("mp_startmoney", 800.0f)));
                net_server_.restart_match();
                reset_cs_round_spawn(true);
                return;
            }
            cs_round_.set_freeze_time(console_.get_float("mp_freezetime", 3.0f));
            cs_round_.set_round_time(console_.get_float("mp_roundtime", 2.5f) * 60.0f);
            cs_round_.set_c4_timer(console_.get_float("mp_c4timer", 45.0f));
            cs_round_.reset();
            mod_arsenal_.set_money(static_cast<int>(console_.get_float("mp_startmoney", 800.0f)));
            reset_cs_round_spawn(true);
            console_.print("Game Commencing!");
        }
    }

    died_in_round_ = died_in_round_ || player_dead_;
    if (follows_server_round()) {
        if (cs_round_.follow(round_of_server(dt), net_client_.cs_round_state().winner_team == 2u)) show_new_round_phase();
        return;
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
    if (cs_round_.step(dt, ct_alive, t_alive, cs_match_.has_hostages())) show_new_round_phase();
}

void Engine::show_new_round_phase() {
    const auto& rev = cs_round_.last_event();
    if (rev.round_ended) {
        const int award = (cs_player_team_ == 2u) ? rev.ct_money_award : rev.t_money_award;
        if (!follows_server_round() || net_server_.is_running()) mod_arsenal_.add_money(award); // A guest hears it from the server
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

void Engine::reset_cs_round_spawn(bool reset_loadout) {
    const bool is_on_server = follows_server_round();
    const bool is_guest = is_on_server && !net_server_.is_running(); // The server tells them what they carry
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

    const bool was_dead = std::exchange(died_in_round_, false) || player_dead_;
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    weapons_.clear_active_satchels();
    mod_arsenal_.cancel_active_actions();
    clear_traces_of_fight();
    if (!is_on_server) { // A server decides where they start, and whether they live
        player_.spawn_at_yup(spawn_eye, spawn_yaw);
        restored_view_yaw_ = spawn_yaw;
        restored_view_pitch_ = 0.0f;
        has_restored_view_angles_ = true;
        hud_health_ = cs_spectating_ ? 0 : 100;
        health_f_ = cs_spectating_ ? 0.0f : 100.0f;
        player_dead_ = cs_spectating_;
    }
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

    if (!is_guest && (was_dead || reset_loadout)) {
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
    const bool give_c4 = is_on_server ? server_gave_c4_
                                      : (!cs_spectating_ && cs_player_team_ == world::kCsTeamT && cs_match_.has_bomb_sites());
    cs_match_.reset_bomb_state(give_c4);
    if (give_c4 && !is_guest && mod_arsenal_.is_active()) {
        mod_arsenal_.give_weapon("weapon_c4", false);
    }
    cs_round_elapsed_s_ = 0.0f;
    flash_blind_timer_ = 0.0f;
    flash_blind_max_ = 0.0f;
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

} // namespace gsr::runtime
