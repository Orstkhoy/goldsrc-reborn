#include "gsr/world/cs_match.hpp"
#include "cs_match_internal.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::world {

using namespace cs_detail;

namespace {

Vec3 transform_mdl_bone_point(const formats::MdlBoneMatrix& bm, Vec3 p) noexcept {
    return {
        bm.mat[0][0] * p.x + bm.mat[0][1] * p.y + bm.mat[0][2] * p.z + bm.mat[0][3],
        bm.mat[1][0] * p.x + bm.mat[1][1] * p.y + bm.mat[1][2] * p.z + bm.mat[1][3],
        bm.mat[2][0] * p.x + bm.mat[2][1] * p.y + bm.mat[2][2] * p.z + bm.mat[2][3]
    };
}

std::string normalize_weapon_classname(std::string_view raw, bool is_dm) {
    std::string low = to_lower_ascii(raw);
    if (low.empty()) {
        return {};
    }
    if (low.rfind("weapon_", 0) != 0) {
        if (low == "ak" || low == "ak47") return "weapon_ak47";
        if (low == "m4" || low == "m4a1") return "weapon_m4a1";
        if (low == "awp") return "weapon_awp";
        if (low == "scout") return "weapon_scout";
        if (low == "deagle") return "weapon_deagle";
        if (low == "usp") return "weapon_usp";
        if (low == "glock" || low == "glock18") return "weapon_glock18";
        if (low == "mp5" || low == "mp5navy") return is_dm ? "weapon_9mmar" : "weapon_mp5navy";
        if (low == "shotgun" || low == "m3") return is_dm ? "weapon_shotgun" : "weapon_m3";
        if (low == "knife") return "weapon_knife";
        if (low == "crowbar") return "weapon_crowbar";
        if (low == "c4") return "weapon_c4";
        if (low == "rpg") return "weapon_rpg";
        if (low == "crossbow") return "weapon_crossbow";
        if (low == "gauss" || low == "tau") return "weapon_gauss";
        if (low == "egon" || low == "gluon") return "weapon_egon";
        if (low == "357" || low == "python" || low == "magnum") return "weapon_357";
        if (low == "9mm" || low == "pistol") return "weapon_9mmhandgun";
        low = "weapon_" + low;
    }
    return low;
}

} // namespace

bool CsMatchSystem::teleport_bot_grounded(
    i32 bot_id,
    Vec3 dest_pos_g,
    f32 dest_yaw_rad,
    const physics::BspCollisionWorld* col
) noexcept {
    CsBot* bot = find_bot(bot_id);
    if (bot == nullptr) {
        return false;
    }
    Vec3 final_g = dest_pos_g;
    if (col != nullptr && col->valid()) {
        // Settle bot onto floor using standing Hull-1 (+/-16 x +/-16 x +/-36) so feet rest cleanly on ground.
        const Vec3 probe_start{dest_pos_g.x, dest_pos_g.y, dest_pos_g.z + 38.0f};
        const Vec3 probe_end{dest_pos_g.x, dest_pos_g.y, dest_pos_g.z - 96.0f};
        const auto tr = col->trace_hull(probe_start, probe_end, 1u);
        if (!tr.all_solid && !tr.start_solid) {
            final_g = tr.end_pos;
        } else {
            // Try crouched Hull-3 inside low ducts/vents, then convert center back to canonical feet+36u
            const Vec3 c_start{dest_pos_g.x, dest_pos_g.y, dest_pos_g.z + 20.0f};
            const Vec3 c_end{dest_pos_g.x, dest_pos_g.y, dest_pos_g.z - 96.0f};
            const auto ctr = col->trace_hull(c_start, c_end, 3u);
            if (!ctr.all_solid && !ctr.start_solid) {
                final_g = {ctr.end_pos.x, ctr.end_pos.y, ctr.end_pos.z + 18.0f};
                bot->crouching = true;
                bot->forced_crouch_active = true;
                bot->forced_crouch_value = true;
            }
        }
    }

    bot->pos_g = final_g;
    bot->last_pos_g = final_g;
    if (std::isfinite(dest_yaw_rad)) {
        bot->yaw_rad = dest_yaw_rad;
        bot->ai_agent.motor().reset(dest_yaw_rad * (180.0f / math::kPi), bot->ai_agent.motor().pitch_deg());
    }
    bot->vel_g = {};
    bot->stuck_timer = 0.0f;
    bot->nav_path.clear();
    bot->nav_waypoints.clear();
    bot->nav_path_idx = 0u;
    bot->repath_pending = false;
    bot->player_move_synced = false;
    return true;
}

bool CsMatchSystem::equip_bot_weapon(i32 bot_id, std::string_view weapon_classname) {
    CsBot* bot = find_bot(bot_id);
    if (bot == nullptr) {
        return false;
    }
    const std::string cls = normalize_weapon_classname(weapon_classname, deathmatch_ffa_);
    if (cls.empty()) {
        return false;
    }

    if (deathmatch_ffa_) {
        const WeaponId wid = dm_weapon_id_from_classname(cls);
        const std::size_t widx = static_cast<std::size_t>(wid);
        if (widx < bot->dm_inventory.size()) {
            const auto& spec = weapon_spec(wid);
            bot->dm_inventory[widx].owned = true;
            bot->dm_inventory[widx].clip = (spec.clip_size > 0) ? spec.clip_size : 1;
            bot->dm_inventory[widx].reserve = (spec.max_reserve > 0) ? spec.max_reserve : 60;
            if (wid == WeaponId::Mp5) {
                bot->mp5_grenades = std::max(bot->mp5_grenades, 4);
            }
            switch_bot_dm_weapon(*bot, wid);
            bot->reload_timer = 0.0f;
            return true;
        }
    }

    if (cls == "weapon_c4") {
        bot->has_c4 = true;
    }
    const auto stats = weapon_stats_for(cls);
    bot->weapon_classname = stats.classname;
    bot->weapon_name = stats.display_name;
    bot->weapon_worldmodel = stats.worldmodel;
    bot->max_clip = std::max(1, stats.clip_size);
    bot->clip = bot->max_clip;
    bot->reload_timer = 0.0f;
    bot->fire_cooldown = 0.0f;
    return true;
}

bool CsMatchSystem::force_bot_mdl_sequence(
    i32 bot_id,
    i32 sequence_index,
    f32 time_seconds,
    bool freeze_frame
) noexcept {
    CsBot* bot = find_bot(bot_id);
    if (bot == nullptr) {
        return false;
    }
    bot->forced_mdl_sequence = sequence_index;
    bot->forced_mdl_time_s = std::isfinite(time_seconds) ? std::max(0.0f, time_seconds) : 0.0f;
    bot->forced_mdl_freeze_frame = (sequence_index >= 0) && freeze_frame;
    return true;
}

bool CsMatchSystem::execute_bot_puppeteer_action(
    i32 bot_id,
    BotPuppeteerAction action,
    Vec3 target_pos_g,
    const physics::BspCollisionWorld* col,
    CsMatchEvents* out_events
) {
    CsBot* bot = find_bot(bot_id);
    if (bot == nullptr || !bot->alive) {
        return false;
    }
    const auto wstats = weapon_stats_for(bot->weapon_classname);
    const f32 eye_z = bot->crouching ? 12.0f : kEyeHeightOffset;
    const Vec3 bot_eye{bot->pos_g.x, bot->pos_g.y, bot->pos_g.z + eye_z};

    auto aim_dir_goldsrc = [&]() -> Vec3 {
        const f32 pitch_rad = -bot->ai_agent.motor().pitch_deg() * (math::kPi / 180.0f);
        const f32 cp = std::cos(pitch_rad);
        return math::normalize(Vec3{
            cp * std::cos(bot->yaw_rad),
            cp * std::sin(bot->yaw_rad),
            std::sin(pitch_rad) + 0.12f
        });
    };

    switch (action) {
        case BotPuppeteerAction::NoOp:
            return false;

        case BotPuppeteerAction::Reload: {
            if (wstats.is_melee) {
                return false;
            }
            bot->pose_frozen = false;
            bot->forced_mdl_sequence = -1;
            bot->forced_mdl_freeze_frame = false;
            bot->max_clip = std::max(1, (bot->max_clip > 0) ? bot->max_clip : wstats.clip_size);
            if (bot->clip >= bot->max_clip) {
                bot->clip = std::max(0, bot->max_clip - 1);
            }
            if (deathmatch_ffa_) {
                const std::size_t aidx = static_cast<std::size_t>(bot->active_dm_weapon);
                if (aidx < bot->dm_inventory.size()) {
                    bot->dm_inventory[aidx].reserve = std::max(bot->dm_inventory[aidx].reserve, bot->max_clip);
                }
            }
            bot->reload_timer = std::max(0.5f, wstats.reload_time);
            bot->upper_anim_time_s = 0.0f;
            bot->shoot_pose_hold_s = 0.0f;
            bot->anim_state = CsBotAnimState::Reload;
            if (out_events != nullptr) {
                push_sound(*out_events, resolve_bot_sound("weapons/clipout1.wav"), bot->pos_g, 0.80f, true);
            }
            return true;
        }

        case BotPuppeteerAction::Crouch:
            bot->pose_frozen = false;
            bot->crouching = true;
            bot->forced_crouch_active = true;
            bot->forced_crouch_value = true;
            if (bot->reload_timer <= 0.0f && bot->shoot_pose_hold_s <= 0.0f) {
                bot->anim_state = CsBotAnimState::Crouch;
            }
            return true;

        case BotPuppeteerAction::Stand:
            bot->pose_frozen = false;
            bot->crouching = false;
            bot->forced_crouch_active = true;
            bot->forced_crouch_value = false;
            bot->crouch_jump_hold_timer = 0.0f;
            if (bot->reload_timer <= 0.0f && bot->shoot_pose_hold_s <= 0.0f) {
                bot->anim_state = CsBotAnimState::Idle;
            }
            return true;

        case BotPuppeteerAction::Jump:
            bot->pose_frozen = false;
            if (bot->on_ground) {
                bot->forced_crouch_active = false;
                bot->crouching = false;
                bot->vel_g.z = 268.328f;
                bot->on_ground = false;
                bot->player_move_synced = false;
            }
            return true;

        case BotPuppeteerAction::CrouchJump:
            bot->pose_frozen = false;
            if (bot->on_ground) {
                bot->crouching = true;
                bot->crouch_jump_hold_timer = 0.55f;
                bot->vel_g.z = 268.328f;
                bot->on_ground = false;
                bot->player_move_synced = false;
                bot->anim_state = CsBotAnimState::Crouch;
            }
            return true;

        case BotPuppeteerAction::Shoot:
            bot->pose_frozen = false;
            bot->forced_mdl_sequence = -1;
            bot->forced_mdl_freeze_frame = false;
            bot->reload_timer = 0.0f;
            bot->fire_cooldown = 0.0f;
            if (!wstats.is_melee && bot->clip <= 0) {
                bot->clip = std::max(1, wstats.clip_size);
            }
            bot->upper_anim_time_s = 0.0f;
            bot->shoot_pose_hold_s = 0.30f;
            bot->anim_state = CsBotAnimState::Shoot;
            bot->puppeteer_fire_once = true;
            if (out_events != nullptr) {
                push_sound(*out_events, resolve_bot_sound(wstats.fire_sound), bot->pos_g, 0.92f, true);
            }
            return true;

        case BotPuppeteerAction::AltFire:
            bot->pose_frozen = false;
            bot->alt_fire_cooldown = 0.0f;
            bot->upper_anim_time_s = 0.0f;
            bot->shoot_pose_hold_s = 0.30f;
            bot->anim_state = CsBotAnimState::Shoot;
            bot->puppeteer_altfire_once = true;
            return true;

        case BotPuppeteerAction::Use:
            bot->pose_frozen = false;
            bot->puppeteer_use_once = true;
            if (out_events != nullptr) {
                out_events->bot_use_positions_g.push_back(bot->pos_g);
            }
            return true;

        case BotPuppeteerAction::ThrowHE:
            bot->pose_frozen = false;
            bot->has_he = false;
            throw_grenade(CsGrenade::Kind::HE, bot_eye, aim_dir_goldsrc(), bot->team, bot->id, col);
            bot->shoot_pose_hold_s = 0.28f;
            bot->anim_state = CsBotAnimState::Shoot;
            return true;

        case BotPuppeteerAction::ThrowFlash:
            bot->pose_frozen = false;
            bot->has_flash = false;
            throw_grenade(CsGrenade::Kind::Flashbang, bot_eye, aim_dir_goldsrc(), bot->team, bot->id, col);
            bot->shoot_pose_hold_s = 0.28f;
            bot->anim_state = CsBotAnimState::Shoot;
            return true;

        case BotPuppeteerAction::ThrowSmoke:
            bot->pose_frozen = false;
            bot->has_smoke = false;
            throw_grenade(CsGrenade::Kind::Smoke, bot_eye, aim_dir_goldsrc(), bot->team, bot->id, col);
            bot->shoot_pose_hold_s = 0.28f;
            bot->anim_state = CsBotAnimState::Shoot;
            return true;

        case BotPuppeteerAction::Plant:
            bot->pose_frozen = false;
            bot->has_c4 = true;
            bot->crouching = true;
            bot->forced_crouch_active = true;
            bot->forced_crouch_value = true;
            bot->vel_g = {};
            bot->plant_timer = std::max(bot->plant_timer, 0.05f);
            bot->anim_state = CsBotAnimState::Plant;
            bot->tactical_intent = BotTacticalIntent::Planting;
            bot->puppeteer_hold_timer = 5.0f;
            return true;

        case BotPuppeteerAction::Defuse:
            bot->pose_frozen = false;
            bot->crouching = true;
            bot->forced_crouch_active = true;
            bot->forced_crouch_value = true;
            bot->vel_g = {};
            bot->fake_defuse_timer = 0.0f;
            bot->defuse_timer = std::max(bot->defuse_timer, 0.05f);
            bot->anim_state = CsBotAnimState::Defuse;
            bot->tactical_intent = BotTacticalIntent::Defusing;
            bot->puppeteer_hold_timer = 11.0f;
            if (out_events != nullptr) {
                push_sound(*out_events, resolve_bot_sound("weapons/c4_disarm.wav"), bot->pos_g, 0.85f, true);
            }
            return true;

        case BotPuppeteerAction::FakeDefuse:
            bot->pose_frozen = false;
            bot->crouching = true;
            bot->vel_g = {};
            bot->defuse_timer = 0.05f;
            bot->fake_defuse_timer = 1.10f;
            bot->last_fake_defuse_s = ai_sim_time_s_;
            bot->anim_state = CsBotAnimState::Defuse;
            bot->tactical_intent = BotTacticalIntent::Defusing;
            bot->puppeteer_hold_timer = 2.5f;
            if (out_events != nullptr) {
                push_sound(*out_events, resolve_bot_sound("weapons/c4_disarm.wav"), bot->pos_g, 0.85f, true);
            }
            return true;

        case BotPuppeteerAction::MoveTo:
            bot->pose_frozen = false;
            bot->forced_mdl_sequence = -1;
            bot->forced_mdl_freeze_frame = false;
            if (col != nullptr && col->valid() && ai_nav_graph_.empty() && nav_nodes_.empty() && !nav_build_attempted_) {
                build_nav_graph(*col);
            }
            bot->investigate_timer = 0.0f;
            bot->ambush_timer = 0.0f;
            bot->puppeteer_hold_timer = 15.0f;
            bot->goal_commit_timer = 15.0f;
            bot->roam_timer = 15.0f;
            assign_bot_goal(*bot, target_pos_g, true);
            if (bot->repath_pending) {
                execute_bot_repath(*bot);
            }
            return true;

        case BotPuppeteerAction::LookAt: {
            const Vec3 delta = math::sub(target_pos_g, bot_eye);
            const f32 horiz = std::hypot(delta.x, delta.y);
            if (horiz > 1e-3f || std::abs(delta.z) > 1e-3f) {
                const f32 yaw_r = std::atan2(delta.y, delta.x);
                // GoldSrc HumanMotor pitch_deg: + is looking DOWN (-delta.z), - is looking UP (+delta.z)
                const f32 pitch_up_rad = std::clamp(std::atan2(delta.z, std::max(1e-3f, horiz)), -0.7854f, 0.7854f);
                const f32 motor_pitch_deg = -pitch_up_rad * (180.0f / math::kPi);
                bot->yaw_rad = yaw_r;
                bot->aim_pitch_rad = pitch_up_rad;
                bot->ai_agent.motor().reset(yaw_r * (180.0f / math::kPi), motor_pitch_deg);
            }
            return true;
        }

        case BotPuppeteerAction::TogglePoseFreeze:
            bot->pose_frozen = !bot->pose_frozen;
            return true;

        case BotPuppeteerAction::StopHold:
            bot->pose_frozen = false;
            bot->vel_g = {};
            bot->goal_g = bot->pos_g;
            bot->nav_path.clear();
            bot->nav_waypoints.clear();
            bot->nav_path_idx = 0u;
            bot->repath_pending = false;
            bot->investigate_timer = 0.0f;
            bot->puppeteer_hold_timer = 30.0f;
            bot->roam_timer = 30.0f;
            bot->player_move_synced = false;
            return true;

        case BotPuppeteerAction::ResumeAi:
            bot->pose_frozen = false;
            bot->forced_crouch_active = false;
            bot->forced_mdl_sequence = -1;
            bot->forced_mdl_freeze_frame = false;
            bot->puppeteer_hold_timer = 0.0f;
            bot->plant_timer = 0.0f;
            bot->defuse_timer = 0.0f;
            bot->fake_defuse_timer = 0.0f;
            return true;
    }
    return false;
}

void CsMatchSystem::sync_bot_posed_hitbox(
    i32 bot_id,
    const formats::Mdl10Model* mdl,
    std::span<const formats::MdlBoneMatrix> bones,
    f32 rest_min_y
) {
    CsBot* bot = find_bot(bot_id);
    if (bot == nullptr) {
        return;
    }
    if (mdl == nullptr || mdl->hitboxes.empty() || bones.empty()) {
        bot->posed_mdl = nullptr;
        bot->posed_bones.clear();
        return;
    }
    bot->posed_mdl = mdl;
    bot->posed_bones.assign(bones.begin(), bones.end());
    bot->posed_rest_min_y = std::isfinite(rest_min_y) ? rest_min_y : -36.0f;
}

void CsMatchSystem::clear_posed_hitboxes() noexcept {
    for (auto& b : bots_) {
        b.posed_mdl = nullptr;
        b.posed_bones.clear();
    }
}

std::vector<BotHitboxDebugObb> CsMatchSystem::collect_bot_hitbox_obbs(i32 filter_bot_id) const {
    std::vector<BotHitboxDebugObb> out;
    const auto& ident_bones = identity_single_bone();

    for (const auto& bot : bots_) {
        if (!bot.alive) {
            continue;
        }
        if (filter_bot_id >= 0 && bot.id != filter_bot_id) {
            continue;
        }

        const bool use_mdl = (bot.posed_mdl != nullptr &&
                              !bot.posed_mdl->hitboxes.empty() &&
                              !bot.posed_bones.empty());
        const CsBotAnimState eff_anim =
            (bot.reload_timer > 0.0f) ? CsBotAnimState::Reload : bot.anim_state;
        const formats::Mdl10Model& mdl = use_mdl
            ? *bot.posed_mdl
            : canonical_humanoid_hitbox_rig(bot.crouching, eff_anim);
        const std::span<const formats::MdlBoneMatrix> bones = use_mdl
            ? std::span<const formats::MdlBoneMatrix>(bot.posed_bones)
            : std::span<const formats::MdlBoneMatrix>(ident_bones);
        const Vec3 origin_g = use_mdl
            ? Vec3{bot.pos_g.x, bot.pos_g.y, (bot.pos_g.z - 36.0f) - bot.posed_rest_min_y}
            : bot.pos_g;
        const f32 cy = std::cos(bot.yaw_rad);
        const f32 sy = std::sin(bot.yaw_rad);

        for (const auto& hb : mdl.hitboxes) {
            if (hb.bone < 0 || static_cast<std::size_t>(hb.bone) >= bones.size()) {
                continue;
            }
            const auto& bm = bones[static_cast<std::size_t>(hb.bone)];
            const Vec3 mn{
                std::min(hb.bbmin.x, hb.bbmax.x),
                std::min(hb.bbmin.y, hb.bbmax.y),
                std::min(hb.bbmin.z, hb.bbmax.z)
            };
            const Vec3 mx{
                std::max(hb.bbmin.x, hb.bbmax.x),
                std::max(hb.bbmin.y, hb.bbmax.y),
                std::max(hb.bbmin.z, hb.bbmax.z)
            };
            const std::array<Vec3, 8> local_corners = {{
                {mn.x, mn.y, mn.z},
                {mx.x, mn.y, mn.z},
                {mx.x, mx.y, mn.z},
                {mn.x, mx.y, mn.z},
                {mn.x, mn.y, mx.z},
                {mx.x, mn.y, mx.z},
                {mx.x, mx.y, mx.z},
                {mn.x, mx.y, mx.z}
            }};
            BotHitboxDebugObb obb{};
            obb.bot_id = bot.id;
            obb.hitgroup = hb.group;
            for (std::size_t ci = 0u; ci < 8u; ++ci) {
                const Vec3 mp = transform_mdl_bone_point(bm, local_corners[ci]);
                obb.corners_g[ci] = {
                    mp.x * cy - mp.y * sy + origin_g.x,
                    mp.x * sy + mp.y * cy + origin_g.y,
                    mp.z + origin_g.z
                };
            }
            out.push_back(obb);
        }
    }
    return out;
}

} // namespace gsr::world
