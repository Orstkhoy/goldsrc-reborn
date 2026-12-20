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

namespace {

std::mutex g_active_ffi_engine_mu;
Engine* g_active_ffi_engine = nullptr;

void copy_ai_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (dst == nullptr || cap == 0u) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0u) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

} // namespace

void Engine::register_active_ffi_instance(Engine* eng) noexcept {
    std::scoped_lock lock(g_active_ffi_engine_mu);
    g_active_ffi_engine = eng;
}

void Engine::unregister_active_ffi_instance(Engine* eng) noexcept {
    std::scoped_lock lock(g_active_ffi_engine_mu);
    if (g_active_ffi_engine == eng) {
        g_active_ffi_engine = nullptr;
    }
}

int Engine::read_active_ai_studio_snapshot(GsrAiStudioSnapshot& out_snap) noexcept {
    std::scoped_lock lock(g_active_ffi_engine_mu);
    if (g_active_ffi_engine == nullptr || !g_active_ffi_engine->is_running()) {
        std::memset(&out_snap, 0, sizeof(out_snap));
        return 0;
    }
    g_active_ffi_engine->read_cached_ai_studio_snapshot(out_snap);
    return 1;
}

int Engine::dispatch_active_ai_studio_command(const GsrAiStudioCommand& cmd) noexcept {
    std::scoped_lock lock(g_active_ffi_engine_mu);
    if (g_active_ffi_engine == nullptr || !g_active_ffi_engine->is_running()) {
        return 0;
    }
    g_active_ffi_engine->enqueue_ai_studio_command(cmd);
    return 1;
}

void Engine::set_ai_debug_studio_open(bool open) noexcept {
    ai_studio_open_ = open;
    console_.set_cvar("ai_debug_studio", open ? "1" : "0");
    if (!open) {
        ai_studio_cam_active_ = false;
        ai_studio_paused_ = false;
        ai_studio_step_once_ = false;
        ai_studio_time_scale_ = 1.0f;
        ai_studio_cam_mode_ = AiStudioCamMode::Player;
    } else if (cs_match_.bots().empty()) {
        ai_studio_cam_mode_ = AiStudioCamMode::Player;
    }
    refresh_ai_studio_cached_snapshot();
}

void Engine::toggle_ai_debug_studio() noexcept {
    set_ai_debug_studio_open(!ai_studio_open_);
    console_.print(ai_studio_open_
        ? "AI Debug Studio bridge enabled (open Rust Launcher -> AI Studio)."
        : "AI Debug Studio bridge disabled.");
}

void Engine::ai_debug_studio_cycle_bot(int delta) noexcept {
    const int n = static_cast<int>(cs_match_.bots().size());
    if (n <= 0) {
        ai_studio_bot_idx_ = 0;
        return;
    }
    ai_studio_bot_idx_ = ((ai_studio_bot_idx_ + delta) % n + n) % n;
    if (device_) {
        device_->request_temporal_reset();
    }
    rt_has_prev_camera_ = false;
}

void Engine::ai_debug_studio_cycle_cam() noexcept {
    const u8 next = static_cast<u8>((static_cast<u8>(ai_studio_cam_mode_) + 1u) % 4u);
    ai_studio_cam_mode_ = static_cast<AiStudioCamMode>(next);
    if (ai_studio_cam_mode_ != AiStudioCamMode::Player && !ai_studio_open_) {
        set_ai_debug_studio_open(true);
        ai_studio_cam_mode_ = static_cast<AiStudioCamMode>(next);
    }
    if (device_) {
        device_->request_temporal_reset();
    }
    rt_has_prev_camera_ = false;
}

void Engine::enqueue_ai_studio_command(const GsrAiStudioCommand& cmd) {
    std::scoped_lock lock(ai_studio_ffi_mutex_);
    if (ai_studio_cmd_queue_.size() < 64u) {
        ai_studio_cmd_queue_.push_back(cmd);
    }
}

void Engine::apply_ai_studio_command(const GsrAiStudioCommand& cmd) {
    if (cmd.magic != 0u && cmd.magic != GSR_AI_STUDIO_CMD_MAGIC) {
        return;
    }

    const int bot_n = static_cast<int>(cs_match_.bots().size());
    const i32 sel_bot_id = (ai_studio_bot_idx_ >= 0 && ai_studio_bot_idx_ < bot_n)
        ? cs_match_.bots()[static_cast<std::size_t>(ai_studio_bot_idx_)].id
        : -1;

    switch (cmd.kind) {
        case GSR_AI_CMD_POLL:
            break;
        case GSR_AI_CMD_SET_STUDIO_ENABLED:
            set_ai_debug_studio_open(cmd.flag_val != 0u);
            break;
        case GSR_AI_CMD_SELECT_BOT_SLOT:
            if (bot_n > 0) {
                ai_studio_bot_idx_ = std::clamp(cmd.int_arg, 0, bot_n - 1);
            } else {
                ai_studio_bot_idx_ = 0;
            }
            break;
        case GSR_AI_CMD_CYCLE_BOT:
            ai_debug_studio_cycle_bot(cmd.int_arg == 0 ? 1 : cmd.int_arg);
            break;
        case GSR_AI_CMD_SET_CAM_MODE: {
            const int cm = std::clamp(cmd.int_arg, 0, 3);
            if (cm != 0 && !ai_studio_open_) {
                set_ai_debug_studio_open(true);
            }
            ai_studio_cam_mode_ = static_cast<AiStudioCamMode>(cm);
            if (ai_studio_cam_mode_ == AiStudioCamMode::FreeCam &&
                ai_studio_cam_eye_yup_.x == 0.0f &&
                ai_studio_cam_eye_yup_.y == 0.0f &&
                ai_studio_cam_eye_yup_.z == 0.0f) {
                ai_studio_cam_eye_yup_ = player_.eye_position_yup();
            }
            break;
        }
        case GSR_AI_CMD_SET_SIM_PAUSED: {
            const bool pause = (cmd.flag_val != 0u);
            if (pause && !ai_studio_open_) {
                set_ai_debug_studio_open(true);
            }
            ai_studio_paused_ = pause;
            if (!pause) {
                ai_studio_step_once_ = false;
            }
            break;
        }
        case GSR_AI_CMD_STEP_SINGLE_TICK:
            if (!ai_studio_open_) {
                set_ai_debug_studio_open(true);
            }
            ai_studio_paused_ = true;
            ai_studio_step_once_ = true;
            break;
        case GSR_AI_CMD_SET_TIME_SCALE: {
            const f32 ts = std::isfinite(cmd.float_arg) ? std::clamp(cmd.float_arg, 0.05f, 2.0f) : 1.0f;
            if (std::abs(ts - 1.0f) > 0.01f && !ai_studio_open_) {
                set_ai_debug_studio_open(true);
            }
            ai_studio_time_scale_ = ts;
            break;
        }
        case GSR_AI_CMD_SET_BOTS_FROZEN: {
            const bool frz = (cmd.flag_val != 0u);
            console_.set_cvar("bot_freeze", frz ? "1" : "0");
            cs_match_.set_bot_freeze(frz);
            break;
        }
        case GSR_AI_CMD_SET_COALITION:
            if (cs_match_.is_deathmatch_mode()) {
                const bool en = (cmd.flag_val != 0u);
                cs_match_.set_bounty_coalition_enabled(en);
                if (en && !cs_match_.is_bounty_coalition_active()) {
                    local_cs_kills_ = std::max(local_cs_kills_, 10);
                    local_kill_streak_ = std::max(local_kill_streak_, 6);
                }
            }
            break;
        case GSR_AI_CMD_PING_SOUND: {
            const Vec3 src_g = ai_studio_cam_active_
                ? physics::BspCollisionWorld::yup_to_goldsrc(ai_studio_cam_eye_yup_)
                : player_.origin_goldsrc();
            const u8 ping_team = (mod_manifest_.kind == formats::ModKind::CounterStrike)
                ? cs_player_team_
                : world::kCsTeamNone;
            cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
                src_g, 0, ping_team, ai::SoundKind::GunshotRifle, 1200.0f, 0.0f
            });
            break;
        }
        case GSR_AI_CMD_SET_CONF_OVERRIDE: {
            const i32 target_id = (cmd.int_arg >= 0) ? cmd.int_arg : sel_bot_id;
            if (target_id >= 0) {
                const f32 val = (!std::isfinite(cmd.float_arg) || cmd.float_arg < 0.0f)
                    ? -1.0f
                    : std::clamp(cmd.float_arg, 0.0f, 1.0f);
                cs_match_.set_bot_confidence_override(target_id, val);
            }
            break;
        }
        case GSR_AI_CMD_SET_OVERLAY_FLAGS:
            ai_studio_show_paths_ = (cmd.flag_val & 0x01u) != 0u;
            ai_studio_show_nav_ = (cmd.flag_val & 0x02u) != 0u;
            ai_studio_show_pickups_ = (cmd.flag_val & 0x04u) != 0u;
            break;
        case GSR_AI_CMD_SET_RADAR_RANGE:
            if (std::isfinite(cmd.float_arg)) {
                ai_studio_radar_range_u_ = std::clamp(cmd.float_arg, 256.0f, 4096.0f);
            }
            break;
        case GSR_AI_CMD_SET_PIP_MODE: {
            const int pm = std::clamp(cmd.int_arg, 0, 2);
            console_.set_cvar("bot_pip", std::to_string(pm));
            break;
        }
        case GSR_AI_CMD_SET_POSE_FROZEN: {
            const bool pf = (cmd.flag_val != 0u);
            if (cmd.int_arg < 0) {
                console_.set_cvar("bot_pose_freeze", pf ? "1" : "0");
                cs_match_.set_bot_pose_freeze(pf);
            } else if (sel_bot_id >= 0) {
                (void)cs_match_.execute_bot_puppeteer_action(sel_bot_id, world::BotPuppeteerAction::TogglePoseFreeze);
            }
            break;
        }
        case GSR_AI_CMD_SET_HITBOX_OVERLAY: {
            const int hm = std::clamp(cmd.int_arg, 0, 2);
            console_.set_cvar("bot_debug_hitboxes", std::to_string(hm));
            break;
        }
        case GSR_AI_CMD_TELEPORT_BOT: {
            if (cmd.int_arg == 0) {
                (void)execute_command("bot_tp");
            } else if (cmd.int_arg == 1) {
                (void)execute_command("bot_bring");
            } else if (cmd.int_arg == 2) {
                (void)execute_command("bot_goto");
            }
            break;
        }
        case GSR_AI_CMD_PUPPETEER_ACTION: {
            if (sel_bot_id >= 0) {
                const auto act = static_cast<world::BotPuppeteerAction>(std::clamp(cmd.int_arg, 0, 19));
                Vec3 target_pt{};
                if (act == world::BotPuppeteerAction::MoveTo) {
                    target_pt = trace_player_crosshair_ground_goldsrc();
                } else if (act == world::BotPuppeteerAction::LookAt) {
                    target_pt = physics::BspCollisionWorld::yup_to_goldsrc(player_.eye_position_yup());
                }
                world::CsMatchEvents pev{};
                if (cs_match_.execute_bot_puppeteer_action(sel_bot_id, act, target_pt, &collision_, &pev)) {
                    apply_cs_match_events(pev);
                }
            }
            break;
        }
        default:
            break;
    }

    refresh_ai_studio_cached_snapshot();
}

void Engine::poll_ai_studio_bridge() {
    std::vector<GsrAiStudioCommand> local_cmds;
    {
        std::scoped_lock lock(ai_studio_ffi_mutex_);
        if (!ai_studio_cmd_queue_.empty()) {
            local_cmds.swap(ai_studio_cmd_queue_);
        }
    }
    for (const auto& cmd : local_cmds) {
        apply_ai_studio_command(cmd);
    }

    if (ai_studio_udp_.is_open()) {
        std::array<u8, 64> pkt{};
        for (int i = 0; i < 32; ++i) {
            net::NetAddress src{};
            const auto got = ai_studio_udp_.try_recv_from(src, pkt);
            if (!got.has_value()) {
                break;
            }
            if (src.ipv4_host != 0x7F000001u || *got != sizeof(GsrAiStudioCommand)) {
                continue;
            }
            GsrAiStudioCommand cmd{};
            std::memcpy(&cmd, pkt.data(), sizeof(cmd));
            if (cmd.magic != GSR_AI_STUDIO_CMD_MAGIC) {
                continue;
            }
            if (cmd.kind != GSR_AI_CMD_POLL) {
                apply_ai_studio_command(cmd);
            } else {
                refresh_ai_studio_cached_snapshot();
            }
            GsrAiStudioSnapshot snap{};
            read_cached_ai_studio_snapshot(snap);
            (void)ai_studio_udp_.send_to(
                src,
                std::span<const u8>(reinterpret_cast<const u8*>(&snap), sizeof(snap))
            );
        }
    }
}

void Engine::read_cached_ai_studio_snapshot(GsrAiStudioSnapshot& out_snap) const noexcept {
    std::scoped_lock lock(ai_studio_ffi_mutex_);
    out_snap = ai_studio_cached_snapshot_;
}

void Engine::refresh_ai_studio_cached_snapshot() noexcept {
    GsrAiStudioSnapshot snap{};
    export_ai_studio_snapshot(snap);
    std::scoped_lock lock(ai_studio_ffi_mutex_);
    ai_studio_cached_snapshot_ = snap;
}

void Engine::update_ai_debug_studio_camera(const physics::MoveCommand& cmd, f32 raw_dt) noexcept {
    if (!ai_studio_open_ || ai_studio_cam_mode_ == AiStudioCamMode::Player) {
        ai_studio_cam_active_ = false;
        return;
    }
    const auto& bots = cs_match_.bots();
    if (!bots.empty()) {
        if (ai_studio_bot_idx_ < 0 || ai_studio_bot_idx_ >= static_cast<int>(bots.size())) {
            ai_studio_bot_idx_ = 0;
        }
    }

    if (ai_studio_cam_mode_ == AiStudioCamMode::FreeCam || bots.empty()) {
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

    if (ai_studio_cam_mode_ == AiStudioCamMode::BotFirstPerson) {
        ai_studio_cam_eye_yup_ = bot_eye_yup;
        ai_studio_cam_yaw_ = bot_cam_yaw;
        ai_studio_cam_pitch_ = std::clamp(-bot.ai_agent.motor().pitch_deg() * (math::kPi / 180.0f), -1.2f, 1.2f);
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

void Engine::export_ai_studio_snapshot(GsrAiStudioSnapshot& out) const noexcept {
    std::memset(&out, 0, sizeof(out));
    out.magic = GSR_AI_STUDIO_SNAP_MAGIC;
    out.abi_version = GSR_AI_STUDIO_ABI_VERSION;
    out.frame_index = frame_index_;
    out.engine_active = initialized_ ? 1u : 0u;
    out.has_world = has_world_ ? 1u : 0u;
    out.studio_enabled = ai_studio_open_ ? 1u : 0u;

    const bool is_cs = (mod_manifest_.kind == formats::ModKind::CounterStrike);
    const bool is_dm = cs_match_.is_deathmatch_mode();
    out.game_mode = is_cs ? 2u : (is_dm ? 1u : 0u);

    out.sim_paused = (ai_studio_open_ && ai_studio_paused_) ? 1u : 0u;
    out.bots_frozen = cs_match_.bot_settings().bot_freeze ? 1u : 0u;
    out.coalition_active = (is_dm && cs_match_.is_bounty_coalition_active()) ? 1u : 0u;
    out.cam_mode = static_cast<u8>(ai_studio_cam_mode_);
    out.show_3d_paths = ai_studio_show_paths_ ? 1u : 0u;
    out.show_3d_nav = ai_studio_show_nav_ ? 1u : 0u;
    out.show_3d_pickups = ai_studio_show_pickups_ ? 1u : 0u;
    out.pip_mode = static_cast<u8>(std::clamp(console_.get_int("bot_pip", 0), 0, 2));
    out.pose_frozen = cs_match_.is_bot_pose_frozen() ? 1u : 0u;
    out.show_hitboxes = static_cast<u8>(std::clamp(console_.get_int("bot_debug_hitboxes", 0), 0, 2));
    out.time_scale = ai_studio_time_scale_;
    out.radar_range_u = std::clamp(ai_studio_radar_range_u_, 256.0f, 4096.0f);
    out.bounty_target_id = (out.coalition_active != 0u) ? cs_match_.ai_squad(0u).bounty().target_entity_id : -1;

    copy_ai_cstr(out.map_name, sizeof(out.map_name), world_info_.map_name);
    copy_ai_cstr(out.game_dir, sizeof(out.game_dir), game_dir_);

    const auto& bots = cs_match_.bots();
    out.bot_count = static_cast<i32>(bots.size());

    const std::size_t roster_lim = std::min<std::size_t>(bots.size(), 16u);
    out.roster_count = static_cast<u32>(roster_lim);
    for (std::size_t ri = 0; ri < roster_lim; ++ri) {
        const auto& rb = bots[ri];
        auto& dst = out.roster[ri];
        dst.bot_id = rb.id;
        dst.health = rb.health;
        dst.armor = rb.armor;
        dst.confidence = rb.confidence.total;
        dst.team = is_cs ? rb.team : 0u;
        dst.alive = rb.alive ? 1u : 0u;
        copy_ai_cstr(dst.name, sizeof(dst.name), rb.name);
        copy_ai_cstr(dst.intent, sizeof(dst.intent), world::bot_tactical_intent_name(rb.tactical_intent));
    }

    if (bots.empty()) {
        out.selected_slot = 0;
        out.bot_id = -1;
        return;
    }

    const int sel_idx = std::clamp(ai_studio_bot_idx_, 0, static_cast<int>(bots.size()) - 1);
    const auto& b = bots[static_cast<std::size_t>(sel_idx)];

    out.selected_slot = sel_idx;
    out.bot_id = b.id;
    out.bot_alive = b.alive ? 1u : 0u;
    if (b.pose_frozen) out.pose_frozen = 1u;
    copy_ai_cstr(out.bot_name, sizeof(out.bot_name), b.name);
    copy_ai_cstr(
        out.team_label,
        sizeof(out.team_label),
        is_cs ? ((b.team == world::kCsTeamCT) ? "CT" : "T") : (is_dm ? "FFA" : "HL1")
    );
    copy_ai_cstr(out.intent_label, sizeof(out.intent_label), world::bot_tactical_intent_name(b.tactical_intent));

    const char* stance = "STAND";
    if (!b.alive) stance = "DEAD";
    else if (b.forced_crouch_ceiling) stance = "DUCT-CROUCH";
    else if (b.crouching) stance = "CROUCH";
    else if (b.stealth_walking) stance = "STEALTH";
    copy_ai_cstr(out.stance_label, sizeof(out.stance_label), stance);

    out.health = b.health;
    out.armor = b.armor;
    out.speed_ups = std::sqrt(b.vel_g.x * b.vel_g.x + b.vel_g.y * b.vel_g.y);
    out.yaw_deg = b.yaw_rad * (180.0f / math::kPi);
    out.pitch_deg = b.ai_agent.motor().pitch_deg();
    out.pos_x = b.pos_g.x;
    out.pos_y = b.pos_g.y;
    out.pos_z = b.pos_g.z;

    copy_ai_cstr(out.active_weapon, sizeof(out.active_weapon), b.weapon_name);
    out.clip = b.clip;
    u32 inv_count = 0u;
    if (is_dm) {
        const std::size_t aidx = static_cast<std::size_t>(b.active_dm_weapon);
        out.reserve = (aidx < b.dm_inventory.size()) ? b.dm_inventory[aidx].reserve : 0;
        for (std::size_t wi = 0; wi < b.dm_inventory.size() && inv_count < 10u; ++wi) {
            if (!b.dm_inventory[wi].owned) continue;
            const auto wid = static_cast<world::WeaponId>(wi);
            auto& slot = out.inventory[inv_count++];
            slot.clip = b.dm_inventory[wi].clip;
            slot.reserve = b.dm_inventory[wi].reserve;
            slot.active = (wid == b.active_dm_weapon) ? 1u : 0u;
            copy_ai_cstr(slot.name, sizeof(slot.name), world::weapon_spec(wid).display_name);
        }
    } else {
        out.reserve = b.max_clip * 3;
        auto& slot = out.inventory[inv_count++];
        slot.clip = b.clip;
        slot.reserve = out.reserve;
        slot.active = 1u;
        copy_ai_cstr(slot.name, sizeof(slot.name), b.weapon_name);
    }
    out.inventory_count = inv_count;

    out.conf_total = b.confidence.total;
    out.conf_vitals = b.confidence.vitals;
    out.conf_weapon = b.confidence.weapon;
    out.conf_allies = b.confidence.allies;
    out.conf_terrain = b.confidence.terrain;
    out.conf_momentum = b.confidence.momentum;
    out.conf_override_active = b.confidence.override_active ? 1u : 0u;

    const char* active_u_name = b.ai_agent.brain().active_action_name();
    u32 util_count = 0u;
    for (const auto& ue : b.utility_scores) {
        if (ue.action_name == nullptr || ue.score <= 0.001f || util_count >= 6u) continue;
        auto& ub = out.utility_bars[util_count++];
        ub.score = ue.score;
        ub.active = (active_u_name != nullptr && std::strcmp(active_u_name, ue.action_name) == 0) ? 1u : 0u;
        copy_ai_cstr(ub.label, sizeof(ub.label), ue.action_name);
    }
    out.utility_count = util_count;

    out.enemy_visible = b.cached_enemy_visible ? 1u : 0u;
    out.awareness_pct = b.last_awareness_pct;
    if (b.cached_enemy_visible) {
        char tb[64];
        const f32 ed = std::sqrt(
            (b.cached_enemy_pos_g.x - b.pos_g.x) * (b.cached_enemy_pos_g.x - b.pos_g.x) +
            (b.cached_enemy_pos_g.y - b.pos_g.y) * (b.cached_enemy_pos_g.y - b.pos_g.y)
        );
        const std::string target_lbl = b.cached_enemy_is_player
            ? "PLAYER"
            : ("BOT #" + std::to_string(b.cached_enemy_bot_id));
        std::snprintf(tb, sizeof(tb), "THREAT: %s (%.0fu)", target_lbl.c_str(), ed);
        copy_ai_cstr(out.threat_summary, sizeof(out.threat_summary), tb);
    } else if (b.investigate_timer > 0.0f) {
        copy_ai_cstr(out.threat_summary, sizeof(out.threat_summary), "THREAT: INVESTIGATING LKP");
    } else {
        copy_ai_cstr(out.threat_summary, sizeof(out.threat_summary), "THREAT: CLEAR");
    }

    if (const auto* snd = b.ai_agent.perception().strongest_recent_sound(static_cast<f32>(net_clock_s_), 4.0f)) {
        const f32 sd = std::sqrt(
            (snd->estimated_pos_g.x - b.pos_g.x) * (snd->estimated_pos_g.x - b.pos_g.x) +
            (snd->estimated_pos_g.y - b.pos_g.y) * (snd->estimated_pos_g.y - b.pos_g.y)
        );
        char hb[64];
        std::snprintf(hb, sizeof(hb), "HEARD: SOUND @ %.0fu", sd);
        copy_ai_cstr(out.hearing_summary, sizeof(out.hearing_summary), hb);
    } else {
        copy_ai_cstr(out.hearing_summary, sizeof(out.hearing_summary), "HEARING: QUIET");
    }

    if (is_cs) {
        copy_ai_cstr(
            out.coalition_summary,
            sizeof(out.coalition_summary),
            (b.team == world::kCsTeamCT) ? "SQUAD: CT TACTICAL UNIT" : "SQUAD: T TACTICAL UNIT"
        );
    } else if (out.coalition_active != 0u) {
        char cb[64];
        std::snprintf(cb, sizeof(cb), "COALITION: HUNT #%d (+%d)",
                      out.bounty_target_id, cs_match_.ai_squad(0u).bounty().target_lead);
        copy_ai_cstr(out.coalition_summary, sizeof(out.coalition_summary), cb);
    } else {
        copy_ai_cstr(out.coalition_summary, sizeof(out.coalition_summary), "COALITION: FFA STANDBY");
    }

    out.nav_node_id = b.current_nav_node;
    out.local_exposure = b.local_exposure;
    out.local_danger = b.local_danger;
    out.near_cover = b.near_cover ? 1u : 0u;
    out.crouch_ceiling = b.forced_crouch_ceiling ? 1u : 0u;
    out.path_wp_idx = static_cast<i32>(b.nav_path_idx);
    out.path_wp_count = static_cast<i32>(b.nav_path.size());
    if (b.claimed_pickup_id >= 0) {
        const std::string pgoal = "SCAVENGE CLAIM: PICKUP #" + std::to_string(b.claimed_pickup_id);
        copy_ai_cstr(out.pickup_goal_summary, sizeof(out.pickup_goal_summary), pgoal);
    }

    const Vec3 radar_center_g = b.pos_g;
    const f32 range = out.radar_range_u;
    const f32 inv_r = 1.0f / range;
    u32 edge_count = 0u;
    if (!cs_match_.ai_nav_graph().empty()) {
        std::vector<ai::NavDebugEdge> dbg_edges;
        cs_match_.ai_nav_graph().collect_debug_edges(radar_center_g, range * 0.92f, dbg_edges);
        const std::size_t n_e = std::min<std::size_t>(dbg_edges.size(), 50u);
        for (std::size_t ei = 0; ei < n_e && edge_count < 64u; ++ei) {
            const auto& e = dbg_edges[ei];
            u8 ek = 0u;
            if ((e.flags & ai::NavEdgeFlags::kCrouch) != 0u) ek = 1u;
            else if (e.max_danger >= 0.45f) ek = 2u;
            auto& re = out.radar_edges[edge_count++];
            re.ax = (e.a_g.x - radar_center_g.x) * inv_r;
            re.ay = (e.a_g.y - radar_center_g.y) * inv_r;
            re.bx = (e.b_g.x - radar_center_g.x) * inv_r;
            re.by = (e.b_g.y - radar_center_g.y) * inv_r;
            re.kind = ek;
        }
    }
    if (b.nav_path_idx < b.nav_path.size()) {
        Vec3 prev = b.pos_g;
        const std::size_t limit = std::min<std::size_t>(b.nav_path.size(), b.nav_path_idx + 14u);
        for (std::size_t pi = b.nav_path_idx; pi < limit && edge_count < 64u; ++pi) {
            const Vec3 nxt = b.nav_path[pi];
            auto& re = out.radar_edges[edge_count++];
            re.ax = (prev.x - radar_center_g.x) * inv_r;
            re.ay = (prev.y - radar_center_g.y) * inv_r;
            re.bx = (nxt.x - radar_center_g.x) * inv_r;
            re.by = (nxt.y - radar_center_g.y) * inv_r;
            re.kind = 3u;
            prev = nxt;
        }
    }
    out.radar_edge_count = edge_count;

    u32 blip_count = 0u;
    for (const auto& pk : world_sim_.pickups()) {
        if (blip_count >= 28u) break;
        if (pk.respawn_timer > 0.0f) continue;
        const f32 rx = (pk.origin_goldsrc.x - radar_center_g.x) * inv_r;
        const f32 ry = (pk.origin_goldsrc.y - radar_center_g.y) * inv_r;
        if (std::abs(rx) > 1.0f || std::abs(ry) > 1.0f) continue;
        const bool is_wep = (pk.kind == world::PickupKind::Weapon || pk.kind == world::PickupKind::Ammo);
        auto& bl = out.radar_blips[blip_count++];
        bl.bot_slot = -1;
        bl.x = rx;
        bl.y = ry;
        bl.yaw_rad = 0.0f;
        bl.kind = is_wep ? 3u : 4u;
    }
    if (!player_dead_ && blip_count < 48u) {
        const Vec3 pg = player_.origin_goldsrc();
        const f32 rx = (pg.x - radar_center_g.x) * inv_r;
        const f32 ry = (pg.y - radar_center_g.y) * inv_r;
        if (std::abs(rx) <= 1.0f && std::abs(ry) <= 1.0f) {
            auto& bl = out.radar_blips[blip_count++];
            bl.bot_slot = -1;
            bl.x = rx;
            bl.y = ry;
            bl.yaw_rad = last_view_yaw_;
            bl.kind = 6u;
        }
    }
    for (std::size_t bi = 0; bi < bots.size() && blip_count < 47u; ++bi) {
        const auto& ob = bots[bi];
        if (!ob.alive) continue;
        const f32 rx = (ob.pos_g.x - radar_center_g.x) * inv_r;
        const f32 ry = (ob.pos_g.y - radar_center_g.y) * inv_r;
        if (std::abs(rx) > 1.0f || std::abs(ry) > 1.0f) continue;
        u8 bk = 1u;
        if (ob.id == b.id) bk = 0u;
        else if (!is_cs) bk = (out.coalition_active != 0u && ob.id != out.bounty_target_id) ? 1u : 2u;
        else bk = (ob.team == b.team) ? 1u : 2u;
        auto& bl = out.radar_blips[blip_count++];
        bl.bot_slot = static_cast<i32>(bi);
        bl.x = rx;
        bl.y = ry;
        bl.yaw_rad = ob.yaw_rad;
        bl.kind = bk;
    }
    if ((b.cached_enemy_visible || b.investigate_timer > 0.0f) && blip_count < 48u) {
        const Vec3 mk = b.cached_enemy_visible ? b.cached_enemy_pos_g : b.investigate_pos_g;
        const f32 rx = (mk.x - radar_center_g.x) * inv_r;
        const f32 ry = (mk.y - radar_center_g.y) * inv_r;
        if (std::abs(rx) <= 1.0f && std::abs(ry) <= 1.0f) {
            auto& bl = out.radar_blips[blip_count++];
            bl.bot_slot = -1;
            bl.x = rx;
            bl.y = ry;
            bl.yaw_rad = 0.0f;
            bl.kind = 5u;
        }
    }
    out.radar_blip_count = blip_count;
}

} // namespace gsr::runtime
