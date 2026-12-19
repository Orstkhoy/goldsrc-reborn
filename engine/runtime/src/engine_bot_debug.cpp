#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/mdl10.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

std::string lower_trim(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    std::string out;
    out.reserve(sv.size());
    for (char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

const char* bot_anim_state_short_label(const world::CsBot& b) noexcept {
    if (!b.alive || b.anim_state == world::CsBotAnimState::Dead) return "DEAD";
    if (b.forced_mdl_sequence >= 0) return "SEQ-LOCK";
    if (b.reload_timer > 0.0f || b.anim_state == world::CsBotAnimState::Reload) return "RELOAD";
    if (b.plant_timer > 0.0f || b.anim_state == world::CsBotAnimState::Plant) return "PLANT";
    if (b.defuse_timer > 0.0f || b.anim_state == world::CsBotAnimState::Defuse) {
        return (b.fake_defuse_timer > 0.0f) ? "FAKE-DEF" : "DEFUSE";
    }
    if (b.shoot_pose_hold_s > 0.0f || b.anim_state == world::CsBotAnimState::Shoot) return "SHOOT";
    if (b.crouching || b.anim_state == world::CsBotAnimState::Crouch) return "CROUCH";
    if (b.anim_state == world::CsBotAnimState::Run) return b.walking_gait ? "WALK" : "RUN";
    return "IDLE";
}

} // namespace

int Engine::resolve_watched_bot_index() const noexcept {
    const auto& bots = cs_match_.bots();
    if (bots.empty()) {
        return -1;
    }
    const int n = static_cast<int>(bots.size());
    int idx = std::clamp(ai_studio_bot_idx_, 0, n - 1);
    if (!bots[static_cast<std::size_t>(idx)].alive && bots[static_cast<std::size_t>(idx)].death_timer >= 2.5f) {
        for (int k = 0; k < n; ++k) {
            const int cand = (idx + k) % n;
            if (bots[static_cast<std::size_t>(cand)].alive) {
                idx = cand;
                break;
            }
        }
    }
    return idx;
}

void Engine::resolve_first_person_bot_ids(i32& out_main_fp_id, i32& out_pip_fp_id) const noexcept {
    out_main_fp_id = -1;
    out_pip_fp_id = active_pip_fp_bot_id_;

    const auto& bots = cs_match_.bots();
    if (bots.empty()) {
        return;
    }
    if (ai_studio_open_ && ai_studio_cam_active_ && ai_studio_cam_mode_ == AiStudioCamMode::BotFirstPerson) {
        const int idx = std::clamp(ai_studio_bot_idx_, 0, static_cast<int>(bots.size()) - 1);
        out_main_fp_id = bots[static_cast<std::size_t>(idx)].id;
    } else if (spec_cam_active_ && spec_cam_mode_ == SpectatorCamMode::FirstPerson) {
        if (spec_target_idx_ >= 0 && spec_target_idx_ < static_cast<int>(bots.size())) {
            out_main_fp_id = bots[static_cast<std::size_t>(spec_target_idx_)].id;
        }
    }
}

Vec3 Engine::trace_player_crosshair_ground_goldsrc(f32 max_dist) const noexcept {
    const Vec3 eye_yup = (ai_studio_open_ && ai_studio_cam_active_)
        ? ai_studio_cam_eye_yup_
        : player_.eye_position_yup();
    const f32 yaw = (ai_studio_open_ && ai_studio_cam_active_) ? ai_studio_cam_yaw_ : last_view_yaw_;
    const f32 pitch = (ai_studio_open_ && ai_studio_cam_active_) ? ai_studio_cam_pitch_ : last_view_pitch_;

    const f32 cp = std::cos(pitch);
    const Vec3 fwd_yup{cp * std::sin(yaw), std::sin(pitch), -cp * std::cos(yaw)};
    const Vec3 start_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);
    const Vec3 dir_g = physics::BspCollisionWorld::yup_to_goldsrc(fwd_yup);
    const Vec3 end_g{
        start_g.x + dir_g.x * max_dist,
        start_g.y + dir_g.y * max_dist,
        start_g.z + dir_g.z * max_dist
    };

    if (!collision_.valid()) {
        return {start_g.x + dir_g.x * 160.0f, start_g.y + dir_g.y * 160.0f, start_g.z};
    }
    const auto tr = collision_.trace_hull(start_g, end_g, 0u);
    Vec3 hit_g = tr.end_pos;
    if (tr.fraction < 1.0f) {
        // Pull back 22u from walls so a standing +/-16u Hull-1 bot never embeds in brush faces
        hit_g.x += tr.plane_normal.x * 22.0f;
        hit_g.y += tr.plane_normal.y * 22.0f;
        hit_g.z += std::max(0.0f, tr.plane_normal.z) * 36.0f;
    }
    return hit_g;
}

void Engine::configure_bot_pip_camera(rhi::FrameInput& effective, u32 disp_w, u32 disp_h) noexcept {
    effective.pip_camera = {};
    active_pip_mode_ = 0;
    active_pip_bot_id_ = -1;
    active_pip_fp_bot_id_ = -1;
    last_pip_desc_ = {};

    if (!has_world_ || main_menu_state_.visible || launcher_state_.visible) {
        return;
    }
    const int pip_mode = std::clamp(console_.get_int("bot_pip", 0), 0, 2);
    if (pip_mode <= 0) {
        return;
    }
    const int watch_idx = resolve_watched_bot_index();
    if (watch_idx < 0 || watch_idx >= static_cast<int>(cs_match_.bots().size())) {
        return;
    }
    ai_studio_bot_idx_ = watch_idx;
    const auto& bot = cs_match_.bots()[static_cast<std::size_t>(watch_idx)];

    const f32 scale = std::clamp(console_.get_float("bot_pip_scale", 0.28f), 0.16f, 0.48f);
    const int corner = std::clamp(console_.get_int("bot_pip_corner", 0), 0, 3);
    const f32 pip_fov = std::clamp(console_.get_float("bot_pip_fov", 90.0f), 55.0f, 120.0f);

    const u32 safe_w = std::max<u32>(disp_w, 320u);
    const u32 safe_h = std::max<u32>(disp_h, 240u);
    const u32 pw = std::clamp<u32>(static_cast<u32>(std::lround(static_cast<f32>(safe_w) * scale)), 160u, safe_w - 32u);
    const u32 ph = std::clamp<u32>((pw * 10u) / 16u, 100u, safe_h - 64u);
    const u32 pad_x = 18u;
    const u32 top_pad_y = 42u;    // Room for PiP status header bar
    const u32 bot_pad_y = 84u;    // Clear of bottom ammo / health / money HUD

    u32 px = (safe_w > pw + pad_x) ? (safe_w - pw - pad_x) : 0u;
    u32 py = top_pad_y;
    if (corner == 1) { // Top-Left (below CS radar if active)
        px = pad_x;
        py = (mod_manifest_.kind == formats::ModKind::CounterStrike) ? std::min(safe_h - ph - 8u, 176u) : top_pad_y;
    } else if (corner == 2) { // Bottom-Right
        px = (safe_w > pw + pad_x) ? (safe_w - pw - pad_x) : 0u;
        py = (safe_h > ph + bot_pad_y) ? (safe_h - ph - bot_pad_y) : 0u;
    } else if (corner == 3) { // Bottom-Left
        px = pad_x;
        py = (safe_h > ph + bot_pad_y) ? (safe_h - ph - bot_pad_y) : 0u;
    }

    const f32 eye_z = bot.crouching ? 12.0f : 28.0f;
    const Vec3 bot_eye_g{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z + eye_z};
    const f32 bot_cam_yaw = (math::kPi * 0.5f) - bot.yaw_rad;

    rhi::PipCameraDesc desc{};
    desc.enabled = true;
    desc.rect_x = px;
    desc.rect_y = py;
    desc.rect_w = pw;
    desc.rect_h = ph;
    desc.fov_degrees = pip_fov;

    if (pip_mode == 1) {
        // 1st-Person Bot Eye Camera (GoldSrc +pitch is down -> Y-up -pitch is down!)
        desc.camera_position = physics::BspCollisionWorld::goldsrc_to_yup(bot_eye_g);
        desc.camera_yaw = bot_cam_yaw;
        desc.camera_pitch = std::clamp(-bot.ai_agent.motor().pitch_deg() * (math::kPi / 180.0f), -1.2f, 1.2f);
        active_pip_fp_bot_id_ = bot.id;
    } else {
        // 3rd-Person Wall-Clamped Bot Chase Camera
        const Vec3 fwd_g{std::cos(bot.yaw_rad), std::sin(bot.yaw_rad), 0.0f};
        const Vec3 desired_g{
            bot_eye_g.x - fwd_g.x * 104.0f,
            bot_eye_g.y - fwd_g.y * 104.0f,
            bot_eye_g.z + 26.0f
        };
        const auto tr = collision_.valid() ? collision_.trace_hull(bot_eye_g, desired_g, 0u) : physics::TraceResult{};
        const Vec3 clamped_g = (collision_.valid() && tr.fraction < 1.0f && !tr.all_solid)
            ? Vec3{
                bot_eye_g.x + (desired_g.x - bot_eye_g.x) * std::max(0.18f, tr.fraction - 0.08f),
                bot_eye_g.y + (desired_g.y - bot_eye_g.y) * std::max(0.18f, tr.fraction - 0.08f),
                bot_eye_g.z + (desired_g.z - bot_eye_g.z) * std::max(0.18f, tr.fraction - 0.08f)
              }
            : desired_g;
        desc.camera_position = physics::BspCollisionWorld::goldsrc_to_yup(clamped_g);
        desc.camera_yaw = bot_cam_yaw;
        desc.camera_pitch = -0.22f;
    }

    effective.pip_camera = desc;
    last_pip_desc_ = desc;
    active_pip_mode_ = pip_mode;
    active_pip_bot_id_ = bot.id;
}

void Engine::draw_bot_pip_hud_overlay(u32 disp_w, u32 disp_h) {
    (void)disp_w;
    (void)disp_h;
    if (!last_pip_desc_.enabled || active_pip_mode_ <= 0) {
        return;
    }
    const int watch_idx = resolve_watched_bot_index();
    if (watch_idx < 0 || watch_idx >= static_cast<int>(cs_match_.bots().size())) {
        return;
    }
    const auto& bot = cs_match_.bots()[static_cast<std::size_t>(watch_idx)];

    const f32 x = static_cast<f32>(last_pip_desc_.rect_x);
    const f32 y = static_cast<f32>(last_pip_desc_.rect_y);
    const f32 w = static_cast<f32>(last_pip_desc_.rect_w);
    const f32 h = static_cast<f32>(last_pip_desc_.rect_h);
    const f32 hdr_h = 20.0f;
    const f32 bdr = 2.0f;

    const bool is_cs = (mod_manifest_.kind == formats::ModKind::CounterStrike) && !cs_match_.is_deathmatch_mode();
    const bool frozen = cs_match_.is_bot_pose_frozen() || bot.pose_frozen;
    f32 ar = 0.96f, ag = 0.72f, ab = 0.18f;
    if (frozen) {
        ar = 0.25f; ag = 0.92f; ab = 0.98f;
    } else if (is_cs) {
        if (bot.team == world::kCsTeamCT) { ar = 0.32f; ag = 0.72f; ab = 1.0f; }
        else { ar = 1.0f; ag = 0.44f; ab = 0.26f; }
    }

    // Header bar above the 3D PiP viewport
    const f32 hy = std::max(2.0f, y - hdr_h);
    hud_.draw_rect(x - bdr, hy, w + bdr * 2.0f, hdr_h, 0.05f, 0.07f, 0.10f, 0.88f);
    hud_.draw_rect(x - bdr, hy, 4.0f, hdr_h, ar, ag, ab, 0.96f);

    char hdr[160];
    std::snprintf(
        hdr, sizeof(hdr),
        "[%s] #%d %s | %s (%d) | HP:%.0f | %s%s",
        (active_pip_mode_ == 1) ? "PIP 1ST" : "PIP CHASE",
        bot.id,
        bot.name.c_str(),
        bot.weapon_name.c_str(),
        bot.clip,
        std::max(0.0f, bot.health),
        bot_anim_state_short_label(bot),
        frozen ? " [POSE-FROZEN]" : ""
    );
    hud_.draw_text(x + 6.0f, hy + 4.0f, 1.0f, hdr, 0.94f, 0.96f, 0.98f, 0.96f);

    // 4-edge monitor frame around the unobstructed 3D sub-viewport
    hud_.draw_rect(x - bdr, y - bdr, w + bdr * 2.0f, bdr, ar, ag, ab, 0.90f);
    hud_.draw_rect(x - bdr, y + h,   w + bdr * 2.0f, bdr, ar, ag, ab, 0.90f);
    hud_.draw_rect(x - bdr, y,       bdr, h,              ar, ag, ab, 0.90f);
    hud_.draw_rect(x + w,   y,       bdr, h,              ar, ag, ab, 0.90f);

    // Mini aim reticle in 1st-person Bot Eye PiP so exact bot aim elevation on crouched/standing targets is clear
    if (active_pip_mode_ == 1 && bot.alive) {
        const f32 cx = x + w * 0.5f;
        const f32 cy = y + h * 0.5f;
        hud_.draw_rect(cx - 7.0f, cy - 0.5f, 5.0f, 1.5f, 0.20f, 1.0f, 0.35f, 0.85f);
        hud_.draw_rect(cx + 2.5f, cy - 0.5f, 5.0f, 1.5f, 0.20f, 1.0f, 0.35f, 0.85f);
        hud_.draw_rect(cx - 0.5f, cy - 7.0f, 1.5f, 5.0f, 0.20f, 1.0f, 0.35f, 0.85f);
        hud_.draw_rect(cx - 0.5f, cy + 2.5f, 1.5f, 5.0f, 0.20f, 1.0f, 0.35f, 0.85f);
    }
}

void Engine::append_bot_hitbox_debug_ribbons(Vec3 cam_pos_yup) {
    const int mode = std::clamp(console_.get_int("bot_debug_hitboxes", 0), 0, 2);
    if (mode <= 0 || cs_match_.bots().empty()) {
        return;
    }
    i32 filter_id = -1;
    if (mode == 2) {
        const int widx = resolve_watched_bot_index();
        if (widx >= 0 && widx < static_cast<int>(cs_match_.bots().size())) {
            filter_id = cs_match_.bots()[static_cast<std::size_t>(widx)].id;
        }
    }

    static constexpr std::array<std::pair<u8, u8>, 12> kObbEdges = {{
        {0u, 1u}, {1u, 2u}, {2u, 3u}, {3u, 0u},
        {4u, 5u}, {5u, 6u}, {6u, 7u}, {7u, 4u},
        {0u, 4u}, {1u, 5u}, {2u, 6u}, {3u, 7u}
    }};

    const auto obbs = cs_match_.collect_bot_hitbox_obbs(filter_id);
    for (const auto& obb : obbs) {
        f32 r = 0.25f, g = 0.90f, b = 1.0f;
        switch (obb.hitgroup) {
            case formats::kHitGroupHead:     r = 1.00f; g = 0.22f; b = 0.18f; break;
            case formats::kHitGroupChest:    r = 0.18f; g = 0.90f; b = 1.00f; break;
            case formats::kHitGroupStomach:  r = 1.00f; g = 0.76f; b = 0.16f; break;
            case formats::kHitGroupLeftArm:
            case formats::kHitGroupRightArm: r = 0.22f; g = 0.95f; b = 0.42f; break;
            case formats::kHitGroupLeftLeg:
            case formats::kHitGroupRightLeg: r = 0.38f; g = 0.56f; b = 1.00f; break;
            case formats::kHitGroupShield:   r = 0.96f; g = 0.96f; b = 1.00f; break;
            default: break;
        }

        std::array<Vec3, 8> cy{};
        for (std::size_t i = 0u; i < 8u; ++i) {
            cy[i] = physics::BspCollisionWorld::goldsrc_to_yup(obb.corners_g[i]);
        }
        for (const auto& [ea, eb] : kObbEdges) {
            append_beam_ribbon_quads(
                scratch_spark_verts_,
                cy[ea],
                cy[eb],
                cam_pos_yup,
                0.48f,
                r, g, b,
                0.86f
            );
        }
    }
}

void Engine::register_bot_debug_cvars_and_commands() {
    console_.register_cvar_bounded(
        "bot_pip", "0", 0.0f, 2.0f,
        "Live Picture-in-Picture Bot Camera monitor while playing (0=Off, 1=1st-Person Bot Eye, 2=3rd-Person Chase)"
    );
    console_.register_cvar_bounded(
        "bot_pip_scale", "0.28", 0.16f, 0.48f,
        "Picture-in-Picture Bot Camera width as fraction of screen (0.16..0.48)"
    );
    console_.register_cvar_bounded(
        "bot_pip_corner", "0", 0.0f, 3.0f,
        "Picture-in-Picture Bot Camera corner (0=Top-Right, 1=Top-Left, 2=Bottom-Right, 3=Bottom-Left)"
    );
    console_.register_cvar_bounded(
        "bot_pip_fov", "90", 55.0f, 120.0f,
        "Picture-in-Picture Bot Camera horizontal 4:3 FOV in degrees"
    );
    console_.register_cvar(
        "bot_pose_freeze", "0",
        "Freeze all bots at their exact current world pose & animation frame (mid-reload / mid-doorframe) (0/1)"
    );
    console_.register_cvar_bounded(
        "bot_debug_hitboxes", "0", 0.0f, 2.0f,
        "Draw 3D posed StudioMDL OBB wireframe hitboxes on bots (0=Off, 1=All Bots, 2=Selected/PiP Bot)"
    );

    auto resolve_bot_targets = [this](std::string_view token) -> std::vector<i32> {
        std::vector<i32> ids;
        const auto& bots = cs_match_.bots();
        if (bots.empty()) {
            return ids;
        }
        std::string key = lower_trim(token);
        if (!key.empty() && key.front() == '@') {
            key.erase(key.begin());
        }
        if (key == "all" || key == "*") {
            for (const auto& b : bots) {
                if (b.alive) ids.push_back(b.id);
            }
            return ids;
        }
        if (key.empty() || key == "selected" || key == "pip") {
            const int widx = resolve_watched_bot_index();
            if (widx >= 0 && widx < static_cast<int>(bots.size())) {
                ids.push_back(bots[static_cast<std::size_t>(widx)].id);
            }
            return ids;
        }
        char* endp = nullptr;
        const long num = std::strtol(key.c_str(), &endp, 10);
        if (endp != key.c_str() && *endp == '\0') {
            for (const auto& b : bots) {
                if (b.id == static_cast<i32>(num)) {
                    ids.push_back(b.id);
                    return ids;
                }
            }
            if (num >= 0 && num < static_cast<long>(bots.size())) {
                ids.push_back(bots[static_cast<std::size_t>(num)].id);
                return ids;
            }
        }
        for (const auto& b : bots) {
            if (lower_trim(b.name).find(key) != std::string::npos) {
                ids.push_back(b.id);
                return ids;
            }
        }
        return ids;
    };

    console_.register_command("bot_pip_next", [this](const auto&) {
        ai_debug_studio_cycle_bot(+1);
        const int idx = resolve_watched_bot_index();
        if (idx >= 0) {
            const auto& b = cs_match_.bots()[static_cast<std::size_t>(idx)];
            console_.print("PiP watching Bot #" + std::to_string(b.id) + " (" + b.name + ")");
        }
    });
    console_.register_command("bot_pip_prev", [this](const auto&) {
        ai_debug_studio_cycle_bot(-1);
        const int idx = resolve_watched_bot_index();
        if (idx >= 0) {
            const auto& b = cs_match_.bots()[static_cast<std::size_t>(idx)];
            console_.print("PiP watching Bot #" + std::to_string(b.id) + " (" + b.name + ")");
        }
    });

    console_.register_command("bot_pose_toggle", [this, resolve_bot_targets](const std::vector<std::string>& args) {
        if (args.size() <= 1u) {
            const bool next = !console_.get_bool("bot_pose_freeze", false);
            console_.set_cvar("bot_pose_freeze", next ? "1" : "0");
            cs_match_.set_bot_pose_freeze(next);
            console_.print(std::string("Global bot_pose_freeze = ") + (next ? "1 (exact animation frames locked)" : "0 (resumed)"));
            return;
        }
        const auto ids = resolve_bot_targets(args[1]);
        for (i32 id : ids) {
            (void)cs_match_.execute_bot_puppeteer_action(id, world::BotPuppeteerAction::TogglePoseFreeze);
        }
        console_.print("Toggled per-bot pose freeze on " + std::to_string(ids.size()) + " bot(s).");
    });

    console_.register_command("bot_tp", [this, resolve_bot_targets](const std::vector<std::string>& args) {
        if (cs_match_.bots().empty()) {
            console_.print("No active bots on map (use bot_add or bot_quota > 0).");
            return;
        }
        auto parse_f = [](std::string_view sv, f32& out) -> bool {
            const std::string s(sv);
            char* ep = nullptr;
            const float v = std::strtof(s.c_str(), &ep);
            if (ep == s.c_str() || *ep != '\0' || !std::isfinite(v)) return false;
            out = v;
            return true;
        };

        std::vector<i32> ids;
        Vec3 dest_g{};
        bool explicit_xyz = false;
        f32 x = 0.0f, y = 0.0f, z = 0.0f;
        if (args.size() >= 4u && parse_f(args[1], x) && parse_f(args[2], y) && parse_f(args[3], z)) {
            ids = resolve_bot_targets({});
            dest_g = {x, y, z};
            explicit_xyz = true;
        } else if (args.size() >= 5u && parse_f(args[2], x) && parse_f(args[3], y) && parse_f(args[4], z)) {
            ids = resolve_bot_targets(args[1]);
            dest_g = {x, y, z};
            explicit_xyz = true;
        } else {
            ids = resolve_bot_targets(args.size() >= 2u ? args[1] : std::string_view{});
            dest_g = trace_player_crosshair_ground_goldsrc();
        }
        if (ids.empty()) {
            console_.print("No matching bot found for bot_tp.");
            return;
        }
        const Vec3 p_g = player_.origin_goldsrc();
        int moved = 0;
        for (std::size_t i = 0u; i < ids.size(); ++i) {
            const Vec3 slot_dest{
                dest_g.x + static_cast<f32>(i) * 38.0f,
                dest_g.y,
                dest_g.z
            };
            const f32 face_yaw = std::atan2(p_g.y - slot_dest.y, p_g.x - slot_dest.x);
            if (explicit_xyz) {
                for (std::size_t bi = 0u; bi < cs_match_.bots().size(); ++bi) {
                    if (cs_match_.bots()[bi].id == ids[i]) {
                        cs_match_.teleport_bot(bi, slot_dest, face_yaw);
                        ++moved;
                        break;
                    }
                }
            } else if (cs_match_.teleport_bot_grounded(ids[i], slot_dest, face_yaw, &collision_)) {
                ++moved;
            }
        }
        console_.print("Teleported " + std::to_string(moved) + " bot(s) to (" +
                       std::to_string(static_cast<int>(dest_g.x)) + ", " +
                       std::to_string(static_cast<int>(dest_g.y)) + ", " +
                       std::to_string(static_cast<int>(dest_g.z)) + ").");
    });

    console_.register_command("bot_bring", [this, resolve_bot_targets](const std::vector<std::string>& args) {
        const auto ids = resolve_bot_targets(args.size() >= 2u ? args[1] : std::string_view{});
        if (ids.empty()) {
            console_.print("No matching bot found for bot_bring.");
            return;
        }
        const Vec3 p_g = player_.origin_goldsrc();
        const f32 p_yaw_g = (math::kPi * 0.5f) - last_view_yaw_;
        const Vec3 fwd_g{std::cos(p_yaw_g), std::sin(p_yaw_g), 0.0f};
        const Vec3 right_g{fwd_g.y, -fwd_g.x, 0.0f};
        int moved = 0;
        for (std::size_t i = 0u; i < ids.size(); ++i) {
            const f32 lateral = (static_cast<f32>(i) - 0.5f * static_cast<f32>(ids.size() - 1u)) * 42.0f;
            Vec3 desired_g{
                p_g.x + fwd_g.x * 104.0f + right_g.x * lateral,
                p_g.y + fwd_g.y * 104.0f + right_g.y * lateral,
                p_g.z + 4.0f
            };
            if (collision_.valid()) {
                const auto tr = collision_.trace_hull(p_g, desired_g, 1u);
                if (!tr.all_solid) {
                    desired_g = tr.end_pos;
                }
            }
            const f32 face_player_yaw = std::atan2(p_g.y - desired_g.y, p_g.x - desired_g.x);
            if (cs_match_.teleport_bot_grounded(ids[i], desired_g, face_player_yaw, &collision_)) {
                ++moved;
            }
        }
        console_.print("Brought " + std::to_string(moved) + " bot(s) in front of player.");
    });

    console_.register_command("bot_goto", [this, resolve_bot_targets](const std::vector<std::string>& args) {
        const auto ids = resolve_bot_targets(args.size() >= 2u ? args[1] : std::string_view{});
        if (ids.empty()) {
            console_.print("No matching bot found for bot_goto.");
            return;
        }
        for (const auto& b : cs_match_.bots()) {
            if (b.id != ids.front()) continue;
            const Vec3 fwd_g{std::cos(b.yaw_rad), std::sin(b.yaw_rad), 0.0f};
            Vec3 dest_g{b.pos_g.x + fwd_g.x * 88.0f, b.pos_g.y + fwd_g.y * 88.0f, b.pos_g.z + 4.0f};
            if (collision_.valid()) {
                const auto tr = collision_.trace_hull(b.pos_g, dest_g, 1u);
                if (!tr.all_solid && tr.fraction > 0.2f) {
                    dest_g = tr.end_pos;
                } else {
                    dest_g = {b.pos_g.x - fwd_g.x * 72.0f, b.pos_g.y - fwd_g.y * 72.0f, b.pos_g.z + 4.0f};
                }
            }
            const Vec3 eye_dest_yup = physics::BspCollisionWorld::goldsrc_to_yup(
                {dest_g.x, dest_g.y, dest_g.z + 28.0f}
            );
            player_.teleport_to_yup(eye_dest_yup);
            const f32 look_g = std::atan2(b.pos_g.y - dest_g.y, b.pos_g.x - dest_g.x);
            restored_view_yaw_ = (math::kPi * 0.5f) - look_g;
            restored_view_pitch_ = 0.0f;
            has_restored_view_angles_ = true;
            console_.print("Teleported player to Bot #" + std::to_string(b.id) + " (" + b.name + ").");
            return;
        }
    });

    console_.register_command("bot_cmd", [this, resolve_bot_targets](const std::vector<std::string>& args) {
        if (args.size() < 2u) {
            console_.print(
                "Usage: bot_cmd [@bot|all] <reload|crouch|stand|jump|crouchjump|shoot|altfire|use|weapon <cls>|"
                "throw <he|flash|smoke>|plant|defuse|fake_defuse|move_here|look_me|anim <seq|name> [time]|freeze_pose|stop|resume>"
            );
            return;
        }
        if (cs_match_.bots().empty()) {
            console_.print("No active bots on map (set bot_quota > 0 or bot_add).");
            return;
        }

        std::size_t act_idx = 1u;
        std::vector<i32> targets;
        const std::string first_low = lower_trim(args[1]);
        if ((!first_low.empty() && first_low.front() == '@') || first_low == "all" || first_low == "*") {
            targets = resolve_bot_targets(args[1]);
            act_idx = 2u;
        } else {
            targets = resolve_bot_targets({});
        }
        if (act_idx >= args.size() || targets.empty()) {
            console_.print("bot_cmd: missing action or no matching living bot.");
            return;
        }

        const std::string act = lower_trim(args[act_idx]);
        const std::string sub1 = (act_idx + 1u < args.size()) ? lower_trim(args[act_idx + 1u]) : std::string{};
        const std::string sub2 = (act_idx + 2u < args.size()) ? lower_trim(args[act_idx + 2u]) : std::string{};

        world::CsMatchEvents ev{};
        int ok_count = 0;

        for (i32 bid : targets) {
            if (act == "weapon" || act == "equip" || act == "gun") {
                if (!sub1.empty() && cs_match_.equip_bot_weapon(bid, sub1)) {
                    ++ok_count;
                }
                continue;
            }
            if (act == "anim" || act == "seq") {
                if (sub1.empty() || sub1 == "off" || sub1 == "reset") {
                    if (cs_match_.force_bot_mdl_sequence(bid, -1, 0.0f, false)) ++ok_count;
                    continue;
                }
                i32 seq_idx = -1;
                char* ep = nullptr;
                const long parsed_seq = std::strtol(sub1.c_str(), &ep, 10);
                if (ep != sub1.c_str() && *ep == '\0') {
                    seq_idx = static_cast<i32>(parsed_seq);
                } else {
                    for (const auto& b : cs_match_.bots()) {
                        if (b.id == bid && b.posed_mdl != nullptr) {
                            seq_idx = formats::find_mdl_sequence(*b.posed_mdl, {sub1});
                            break;
                        }
                    }
                    if (seq_idx < 0) seq_idx = 0;
                }
                const f32 t_s = !sub2.empty() ? std::max(0.0f, std::strtof(sub2.c_str(), nullptr)) : 0.0f;
                const bool freeze_f = !(act_idx + 3u < args.size() && lower_trim(args[act_idx + 3u]) == "play");
                if (cs_match_.force_bot_mdl_sequence(bid, seq_idx, t_s, freeze_f)) {
                    ++ok_count;
                }
                continue;
            }

            world::BotPuppeteerAction op = world::BotPuppeteerAction::NoOp;
            Vec3 target_pt{};
            if (act == "reload" || act == "r") op = world::BotPuppeteerAction::Reload;
            else if (act == "crouch" || act == "duck") op = world::BotPuppeteerAction::Crouch;
            else if (act == "stand" || act == "unduck") op = world::BotPuppeteerAction::Stand;
            else if (act == "jump") op = world::BotPuppeteerAction::Jump;
            else if (act == "crouchjump" || act == "duckjump") op = world::BotPuppeteerAction::CrouchJump;
            else if (act == "shoot" || act == "fire" || act == "attack") op = world::BotPuppeteerAction::Shoot;
            else if (act == "altfire" || act == "attack2") op = world::BotPuppeteerAction::AltFire;
            else if (act == "use") op = world::BotPuppeteerAction::Use;
            else if (act == "he" || (act == "throw" && (sub1.empty() || sub1 == "he"))) op = world::BotPuppeteerAction::ThrowHE;
            else if (act == "flash" || (act == "throw" && sub1 == "flash")) op = world::BotPuppeteerAction::ThrowFlash;
            else if (act == "smoke" || (act == "throw" && sub1 == "smoke")) op = world::BotPuppeteerAction::ThrowSmoke;
            else if (act == "plant") op = world::BotPuppeteerAction::Plant;
            else if (act == "defuse") op = world::BotPuppeteerAction::Defuse;
            else if (act == "fake_defuse" || act == "fakedefuse") op = world::BotPuppeteerAction::FakeDefuse;
            else if (act == "move_here" || act == "move" || act == "goto_crosshair") {
                op = world::BotPuppeteerAction::MoveTo;
                target_pt = trace_player_crosshair_ground_goldsrc();
            } else if (act == "look_me" || act == "look") {
                op = world::BotPuppeteerAction::LookAt;
                target_pt = physics::BspCollisionWorld::yup_to_goldsrc(player_.eye_position_yup());
            } else if (act == "look_here") {
                op = world::BotPuppeteerAction::LookAt;
                target_pt = trace_player_crosshair_ground_goldsrc();
            } else if (act == "freeze_pose" || act == "pose_freeze") {
                op = world::BotPuppeteerAction::TogglePoseFreeze;
            } else if (act == "stop" || act == "hold") {
                op = world::BotPuppeteerAction::StopHold;
            } else if (act == "resume" || act == "ai") {
                op = world::BotPuppeteerAction::ResumeAi;
            }

            if (op != world::BotPuppeteerAction::NoOp &&
                cs_match_.execute_bot_puppeteer_action(bid, op, target_pt, &collision_, &ev)) {
                ++ok_count;
            }
        }

        apply_cs_match_events(ev);
        if (ok_count > 0) {
            console_.print("bot_cmd '" + act + "' executed on " + std::to_string(ok_count) + " bot(s).");
        } else {
            console_.print("bot_cmd: unknown or inapplicable action '" + act + "'.");
        }
    });
}

} // namespace gsr::runtime
