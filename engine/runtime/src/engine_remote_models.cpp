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
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

// CS bot corpses fade from the round after this long; dropped guns stay until the round resets (#111)
static constexpr f32 kBotCorpseVisibleS = 10.0f;

void Engine::update_remote_player_meshes(const rhi::FrameInput& cam, f32 aspect) {
    last_culled_entities_ = 0u;
    if (!device_) return;
    u8 local_player_mask = 0u;
    if (!player_dead_ && !cs_spectating_) {
        if (ai_studio_open_ && ai_studio_cam_active_ && ai_studio_cam_mode_ != AiStudioCamMode::Player) {
            local_player_mask |= rhi::kViewMaskMain;
        }
        if (cam.pip_camera.enabled) local_player_mask |= rhi::kViewMaskPip;
    }
    const bool has_cs_entities =
        (local_player_mask != 0u) || !cs_match_.bots().empty() || !cs_match_.hostages().empty() ||
        cs_match_.c4_planted() || !cs_match_.dropped_weapons().empty() ||
        !cs_match_.grenades().empty() || !projectiles_.empty() ||
        !cs_match_.dm_projectiles().empty() || !cs_match_.dm_beams().empty();
    if (!net_client_.is_connected() && !has_cs_entities) {
        if (!scratch_remote_verts_.empty()) {
            scratch_remote_verts_.clear();
            device_->update_dynamic_entities({});
        }
        rt_frame_dyn_prev_pos_.clear();
        rt_prev_dyn_entity_verts_.clear();
        return;
    }

    const auto remotes = net_client_.is_connected()
        ? net_client_.sample_remote_players(net_clock_s_)
        : decltype(net_client_.sample_remote_players(0.0)){};
    scratch_remote_verts_.clear();
    scratch_remote_prev_pos_.clear();
    rt_cur_dyn_entity_verts_.clear();
    if (remotes.empty() && !has_cs_entities) {
        device_->update_dynamic_entities({});
        rt_frame_dyn_prev_pos_.clear();
        rt_prev_dyn_entity_verts_.clear();
        return;
    }

    auto emit_box = [&](Vec3 base_yup, f32 yaw, Vec3 mn, Vec3 mx, f32 u0, f32 u1) {
        const f32 cy = std::cos(yaw);
        const f32 sy = std::sin(yaw);
        auto xf = [&](Vec3 p) -> Vec3 {
            return {
                p.x * cy + p.z * sy + base_yup.x,
                p.y + base_yup.y,
                -p.x * sy + p.z * cy + base_yup.z
            };
        };
        auto xfn = [&](Vec3 n) -> Vec3 {
            return {n.x * cy + n.z * sy, n.y, -n.x * sy + n.z * cy};
        };
        auto quad = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n) {
            const Vec3 pa = xf(a), pb = xf(b), pc = xf(c), pd = xf(d);
            const Vec3 wn = xfn(n);
            const rhi::WorldVertexData va{{pa.x, pa.y, pa.z}, {wn.x, wn.y, wn.z}, {u0, 0}, {0, 0}, 5.0f};
            const rhi::WorldVertexData vb{{pb.x, pb.y, pb.z}, {wn.x, wn.y, wn.z}, {u1, 0}, {0, 0}, 5.0f};
            const rhi::WorldVertexData vc{{pc.x, pc.y, pc.z}, {wn.x, wn.y, wn.z}, {u1, 1}, {0, 0}, 5.0f};
            const rhi::WorldVertexData vd{{pd.x, pd.y, pd.z}, {wn.x, wn.y, wn.z}, {u0, 1}, {0, 0}, 5.0f};
            scratch_remote_verts_.push_back(va);
            scratch_remote_verts_.push_back(vb);
            scratch_remote_verts_.push_back(vc);
            scratch_remote_verts_.push_back(va);
            scratch_remote_verts_.push_back(vc);
            scratch_remote_verts_.push_back(vd);
        };
        quad({mn.x, mx.y, mx.z}, {mx.x, mx.y, mx.z}, {mx.x, mx.y, mn.z}, {mn.x, mx.y, mn.z}, {0, 1, 0});
        quad({mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mn.y, mx.z}, {mn.x, mn.y, mx.z}, {0, -1, 0});
        quad({mx.x, mn.y, mx.z}, {mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z}, {mx.x, mx.y, mx.z}, {1, 0, 0});
        quad({mn.x, mn.y, mn.z}, {mn.x, mn.y, mx.z}, {mn.x, mx.y, mx.z}, {mn.x, mx.y, mn.z}, {-1, 0, 0});
        quad({mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}, {0, 0, 1});
        quad({mx.x, mn.y, mn.z}, {mn.x, mn.y, mn.z}, {mn.x, mx.y, mn.z}, {mx.x, mx.y, mn.z}, {0, 0, -1});
    };

    scratch_remote_batches_.clear();

    auto push_fallback_batch = [&](u32 start_v, u8 vmask = rhi::kViewMaskAll) {
        const u32 cnt = static_cast<u32>(scratch_remote_verts_.size()) - start_v;
        if (cnt > 0u) {
            rhi::WorldBatchData fb{0xFFFFFFFFu, start_v, cnt, false};
            fb.view_mask = vmask;
            scratch_remote_batches_.push_back(fb);
        }
    };
    auto emit_humanoid_fallback = [&](Vec3 fy, f32 ybox, f32 cs, f32 u0, f32 u1, f32 lsw) {
        emit_box(fy, ybox, {-8.5f, 0.0f, -4.5f + lsw}, {-2.0f, 30.0f * cs, 4.5f + lsw}, 0.28f, 0.46f);
        emit_box(fy, ybox, { 2.0f, 0.0f, -4.5f - lsw}, { 8.5f, 30.0f * cs, 4.5f - lsw}, 0.28f, 0.46f);
        emit_box(fy, ybox, {-11.0f, 30.0f * cs, -6.5f}, {11.0f, 56.0f * cs, 6.5f}, u0, u1);
        emit_box(fy, ybox, {-6.0f, 56.0f * cs, -6.0f}, {6.0f, 69.0f * cs, 6.0f}, u0, u1);
        emit_box(fy, ybox, {-5.0f, 60.5f * cs, -7.0f}, {5.0f, 65.5f * cs, -5.5f}, 0.78f, 0.96f);
        emit_box(fy, ybox, {11.0f, 38.0f * cs, -10.0f}, {15.0f, 52.0f * cs, 4.0f}, u0, u1);
        emit_box(fy, ybox, {11.5f, 43.0f * cs, -25.0f}, {14.2f, 46.5f * cs, -5.0f}, 0.78f, 0.96f);
        emit_box(fy, ybox, {-15.0f, 36.0f * cs, -6.0f}, {-11.0f, 52.0f * cs, 4.0f}, u0, u1);
    };

    const bool is_cs_mode = (mod_manifest_.kind == formats::ModKind::CounterStrike);
    auto resolve_remote_player_mdl = [&](const net::RemotePlayerRenderState& rp) -> const CachedWorldMdl* {
        const auto candidates = resolve_remote_player_model_candidates(is_cs_mode, rp.team, rp.slot, rp.model_name);
        for (const auto& path : candidates) {
            if (const CachedWorldMdl* wm = get_or_load_world_mdl(path)) {
                return wm;
            }
        }
        return nullptr;
    };

    auto remote_weapon_classname = [&](const net::RemotePlayerRenderState& rp) -> const char* {
        if (rp.weapon_id >= net::kCs16NetWeaponBase && rp.weapon_id < net::kNetWeaponCount) {
            return net::net_weapon_classname(rp.weapon_id);
        }
        const auto wid = static_cast<world::WeaponId>(rp.weapon_id);
        if (is_cs_mode) {
            const bool is_ct = (rp.team == net::TeamId::Blue) || (rp.team == net::TeamId::None && (rp.slot % 2u == 0u));
            switch (wid) {
                case world::WeaponId::Crowbar:     return "weapon_knife";
                case world::WeaponId::Handgun9mm:  return is_ct ? "weapon_usp" : "weapon_glock18";
                case world::WeaponId::Magnum357:   return "weapon_deagle";
                case world::WeaponId::Shotgun:     return "weapon_m3";
                case world::WeaponId::Mp5:         return is_ct ? "weapon_m4a1" : "weapon_ak47";
                case world::WeaponId::HandGrenade: return "weapon_hegrenade";
                case world::WeaponId::Crossbow:    return "weapon_awp";
                case world::WeaponId::Satchel:     return "weapon_c4";
                default:                           return is_ct ? "weapon_m4a1" : "weapon_ak47";
            }
        }
        switch (wid) {
            case world::WeaponId::Crowbar:     return "weapon_crowbar";
            case world::WeaponId::Handgun9mm:  return "weapon_9mmhandgun";
            case world::WeaponId::Magnum357:   return "weapon_357";
            case world::WeaponId::Shotgun:     return "weapon_shotgun";
            case world::WeaponId::Mp5:         return "weapon_9mmar";
            case world::WeaponId::HandGrenade: return "weapon_handgrenade";
            case world::WeaponId::Crossbow:    return "weapon_crossbow";
            case world::WeaponId::Rpg:         return "weapon_rpg";
            case world::WeaponId::Gauss:       return "weapon_gauss";
            case world::WeaponId::Egon:        return "weapon_egon";
            case world::WeaponId::Hornetgun:   return "weapon_hornetgun";
            case world::WeaponId::Satchel:     return "weapon_satchel";
            case world::WeaponId::Tripmine:    return "weapon_tripmine";
            case world::WeaponId::Snark:       return "weapon_snark";
            case world::WeaponId::Count:       break;
        }
        return "weapon_9mmhandgun";
    };

    // Pre-load per-player MDLs & third-person p_*.mdl weapons before building the shared texture atlas
    for (const auto& rp : remotes) {
        if (!rp.alive || rp.spectating) continue;
        (void)resolve_remote_player_mdl(rp);
        bool dummy_p = false;
        (void)resolve_held_weapon_mdl(remote_weapon_classname(rp), {}, dummy_p);
    }

    auto resolve_bot_mdl = [&](const world::CsBot& bot) -> const CachedWorldMdl* {
        if (!is_cs_mode) {
            static constexpr std::array<const char*, 7> kHlBotModels = {
                "models/player/gordon/gordon.mdl",
                "models/player/helmet/helmet.mdl",
                "models/player/gina/gina.mdl",
                "models/player/hgrunt/hgrunt.mdl",
                "models/player/robo/robo.mdl",
                "models/player/barney/barney.mdl",
                "models/player/zombie/zombie.mdl"
            };
            const std::size_t start_idx = static_cast<std::size_t>(
                (static_cast<u32>(bot.id >= 0 ? bot.id : 0) + bot.model_variant) % kHlBotModels.size()
            );
            for (std::size_t k = 0; k < kHlBotModels.size(); ++k) {
                if (const CachedWorldMdl* wm = get_or_load_world_mdl(kHlBotModels[(start_idx + k) % kHlBotModels.size()])) {
                    return wm;
                }
            }
            if (const CachedWorldMdl* wm = get_or_load_world_mdl("models/player.mdl")) return wm;
            return nullptr;
        }
        static constexpr std::array<const char*, 4> kCtModels = {
            "models/player/urban/urban.mdl",
            "models/player/gsg9/gsg9.mdl",
            "models/player/sas/sas.mdl",
            "models/player/gign/gign.mdl"
        };
        static constexpr std::array<const char*, 4> kTModels = {
            "models/player/terror/terror.mdl",
            "models/player/leet/leet.mdl",
            "models/player/arctic/arctic.mdl",
            "models/player/guerilla/guerilla.mdl"
        };
        const auto& pool = (bot.team == world::kCsTeamCT) ? kCtModels : kTModels;
        const std::size_t start_idx = static_cast<std::size_t>(bot.model_variant % 4u);
        for (std::size_t k = 0; k < pool.size(); ++k) {
            if (const CachedWorldMdl* wm = get_or_load_world_mdl(pool[(start_idx + k) % pool.size()])) {
                return wm;
            }
        }
        if (const CachedWorldMdl* wm = get_or_load_world_mdl("models/player.mdl")) return wm;
        return nullptr;
    };

    auto resolve_hostage_mdl = [&](const world::CsHostage& h) -> const CachedWorldMdl* {
        if (!h.model_path.empty()) {
            if (const CachedWorldMdl* wm = get_or_load_world_mdl(h.model_path)) return wm;
        }
        static constexpr std::array<const char*, 6> kHostageFallbacks = {
            "models/hostage.mdl",
            "models/hostage01.mdl",
            "models/hostage02.mdl",
            "models/hostage03.mdl",
            "models/hostage04.mdl",
            "models/scientist.mdl"
        };
        const std::size_t variant = static_cast<std::size_t>(std::max(0, h.id - 1));
        if (const CachedWorldMdl* wm = get_or_load_world_mdl(kHostageFallbacks[1u + (variant % 4u)])) return wm;
        for (const char* cand : kHostageFallbacks) {
            if (const CachedWorldMdl* wm = get_or_load_world_mdl(cand)) return wm;
        }
        return nullptr;
    };

    auto resolve_local_player_mdl = [&]() -> const CachedWorldMdl* {
        const auto nt = is_cs_mode ? ((cs_player_team_ == world::kCsTeamCT) ? net::TeamId::Blue : net::TeamId::Red) : net::TeamId::None;
        for (const auto& p : resolve_remote_player_model_candidates(is_cs_mode, nt, 0u, console_.get_string("cl_model", "gordon"))) {
            if (const CachedWorldMdl* wm = get_or_load_world_mdl(p)) return wm;
        }
        return nullptr;
    };
    auto resolve_local_weapon_cls = [&]() -> std::string_view {
        if (mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr) return mod_arsenal_.active_def()->classname;
        if (weapons_.has_active_weapon()) return world::CsMatchSystem::dm_weapon_classname(weapons_.active_weapon());
        return is_cs_mode ? std::string_view("weapon_knife") : std::string_view("weapon_crowbar");
    };
    if (local_player_mask != 0u) {
        (void)resolve_local_player_mdl();
        bool dummy_p = false;
        (void)resolve_held_weapon_mdl(resolve_local_weapon_cls(), {}, dummy_p);
    }
    // Pre-load all needed bot, hostage, third-person p_*.mdl weapon, C4, grenade, and projectile MDLs
    // BEFORE rebuilding the shared dynamic entity texture atlas once.
    for (const auto& bot : cs_match_.bots()) {
        if (!bot.alive && bot.death_timer >= kBotCorpseVisibleS) continue;
        (void)resolve_bot_mdl(bot);
        if (bot.alive && (!bot.weapon_classname.empty() || !bot.weapon_worldmodel.empty())) {
            bool dummy_p = false;
            (void)resolve_held_weapon_mdl(bot.weapon_classname, bot.weapon_worldmodel, dummy_p);
        }
    }
    for (const auto& h : cs_match_.hostages()) {
        if (!h.alive || h.rescued) continue;
        (void)resolve_hostage_mdl(h);
    }
    const CachedWorldMdl* c4_mdl = cs_match_.c4_planted() ? get_or_load_world_mdl("models/w_c4.mdl") : nullptr;
    for (const auto& dw : cs_match_.dropped_weapons()) {
        if (!dw.worldmodel_path.empty()) (void)get_or_load_world_mdl(dw.worldmodel_path);
        else if (dw.is_defuse_kit) (void)get_or_load_world_mdl("models/w_thighpack.mdl");
        else if (dw.is_c4) (void)get_or_load_world_mdl("models/w_c4.mdl");
    }
    for (const auto& g : cs_match_.grenades()) {
        if (!g.detonated) {
            const char* gm = (g.kind == world::CsGrenade::Kind::Flashbang) ? "models/w_flashbang.mdl"
                           : (g.kind == world::CsGrenade::Kind::Smoke ? "models/w_smokegrenade.mdl" : "models/w_hegrenade.mdl");
            (void)get_or_load_world_mdl(gm);
        }
    }
    auto resolve_m203_mdl = [&](bool& out_plus_x) -> const CachedWorldMdl* {
        if (const CachedWorldMdl* wm = get_or_load_world_mdl("models/grenade.mdl")) {
            out_plus_x = true;
            return wm;
        }
        if (const CachedWorldMdl* wm = get_or_load_world_mdl("models/w_argrenade.mdl")) {
            out_plus_x = true;
            return wm;
        }
        out_plus_x = false;
        return get_or_load_world_mdl("models/w_grenade.mdl");
    };
    for (const auto& pr : projectiles_) {
        if (pr.kind == world::ProjectileKind::RpgRocket) (void)get_or_load_world_mdl("models/rpgrocket.mdl");
        else if (pr.kind == world::ProjectileKind::Mp5Grenade) { bool px = true; (void)resolve_m203_mdl(px); }
        else if (pr.kind == world::ProjectileKind::HandGrenade) (void)get_or_load_world_mdl("models/w_grenade.mdl");
        else if (pr.kind == world::ProjectileKind::CrossbowBolt) (void)get_or_load_world_mdl("models/crossbow_bolt.mdl");
        else if (pr.kind == world::ProjectileKind::SatchelCharge) (void)get_or_load_world_mdl("models/w_satchel.mdl");
        else if (pr.kind == world::ProjectileKind::Hornet) (void)get_or_load_world_mdl("models/hornet.mdl");
        else if (pr.kind == world::ProjectileKind::Tripmine) (void)get_or_load_world_mdl("models/w_tripmine.mdl");
        else if (pr.kind == world::ProjectileKind::Snark) (void)get_or_load_world_mdl("models/w_squeak.mdl");
    }
    for (const auto& pr : cs_match_.dm_projectiles()) {
        if (!pr.active) continue;
        if (pr.kind == world::DmProjectileKind::RpgRocket) (void)get_or_load_world_mdl("models/rpgrocket.mdl");
        else if (pr.kind == world::DmProjectileKind::M203Grenade) { bool px = true; (void)resolve_m203_mdl(px); }
        else if (pr.kind == world::DmProjectileKind::CrossbowBolt) (void)get_or_load_world_mdl("models/crossbow_bolt.mdl");
        else (void)get_or_load_world_mdl("models/w_grenade.mdl");
    }
    rebuild_dynamic_entity_texture_atlas();

    // Fast view-frustum sphere culling (Y-up camera basis matching Hor+ 4:3 RHI projection)
    const f32 cam_cy = std::cos(cam.camera_yaw);
    const f32 cam_sy = std::sin(cam.camera_yaw);
    const f32 cam_cp = std::cos(cam.camera_pitch);
    const f32 cam_sp = std::sin(cam.camera_pitch);
    const Vec3 cam_fwd{cam_sy * cam_cp, cam_sp, -cam_cy * cam_cp};
    const Vec3 cam_right{cam_cy, 0.0f, cam_sy};
    const Vec3 cam_up{-cam_sy * cam_sp, cam_cp, cam_cy * cam_sp};
    const f32 hfov_43_rad = std::clamp(cam.fov_degrees, 50.0f, 130.0f) * (math::kPi / 180.0f);
    const f32 tan_v = (std::tan(hfov_43_rad * 0.5f) * 0.75f) * 1.22f;
    const f32 tan_h = tan_v * std::max(0.5f, aspect);
    const f32 pip_cy = std::cos(cam.pip_camera.camera_yaw), pip_sy = std::sin(cam.pip_camera.camera_yaw);
    const f32 pip_cp = std::cos(cam.pip_camera.camera_pitch), pip_sp = std::sin(cam.pip_camera.camera_pitch);
    const Vec3 pip_fwd{pip_sy * pip_cp, pip_sp, -pip_cy * pip_cp};
    const Vec3 pip_right{pip_cy, 0.0f, pip_sy};
    const Vec3 pip_up{-pip_sy * pip_sp, pip_cp, pip_cy * pip_sp};
    const f32 pip_hfov_rad = std::clamp(cam.pip_camera.fov_degrees, 50.0f, 130.0f) * (math::kPi / 180.0f);
    const f32 pip_tan_v = (std::tan(pip_hfov_rad * 0.5f) * 0.75f) * 1.22f;
    const f32 pip_aspect = (cam.pip_camera.rect_h > 0u) ? (static_cast<f32>(cam.pip_camera.rect_w) / static_cast<f32>(cam.pip_camera.rect_h)) : 1.6f;
    const f32 pip_tan_h = pip_tan_v * std::max(0.5f, pip_aspect);

    auto sphere_in_frustum = [](Vec3 pos, Vec3 fwd, Vec3 right, Vec3 up, f32 th, f32 tv, Vec3 c, f32 r) -> bool {
        const Vec3 d{c.x - pos.x, c.y - pos.y, c.z - pos.z};
        const f32 z = d.x * fwd.x + d.y * fwd.y + d.z * fwd.z;
        if (z < -r || z > 6000.0f + r) return false;
        const f32 zp = std::max(1.0f, z);
        if (std::abs(d.x * right.x + d.y * right.y + d.z * right.z) > zp * th + r * 1.45f) return false;
        if (std::abs(d.x * up.x + d.y * up.y + d.z * up.z) > zp * tv + r * 1.45f) return false;
        return true;
    };
    auto is_sphere_visible_for_mask = [&](Vec3 center_y, f32 radius, u8 mask) -> bool {
        if ((mask & rhi::kViewMaskMain) != 0u &&
            (!cam.use_free_camera || sphere_in_frustum(cam.camera_position, cam_fwd, cam_right, cam_up, tan_h, tan_v, center_y, radius))) {
            return true;
        }
        return cam.pip_camera.enabled && ((mask & rhi::kViewMaskPip) != 0u) &&
               sphere_in_frustum(cam.pip_camera.camera_position, pip_fwd, pip_right, pip_up, pip_tan_h, pip_tan_v, center_y, radius);
    };
    auto is_sphere_visible = [&](Vec3 center_y, f32 radius) -> bool {
        return is_sphere_visible_for_mask(center_y, radius, rhi::kViewMaskAll);
    };

    std::vector<formats::MdlMeshBatch> custom_body_batches;
    auto emit_posed_batches = [&](const CachedWorldMdl* wm, std::vector<formats::MdlVertex>& posed_verts,
                                  Vec3 feet_y, f32 base_y, f32 yaw_goldsrc, u8 vmask = rhi::kViewMaskAll,
                                  i32 body_val = 0, i32 skin_val = 0) -> bool {
        if (!wm || !wm->valid || wm->model.batches.empty() || posed_verts.empty() || vmask == 0u) return false;
        const std::vector<formats::MdlMeshBatch>* active_batches = &wm->model.batches;
        if ((body_val != 0 || skin_val != 0) && !wm->model.bodyparts.empty()) {
            formats::select_mdl10_body_batches(wm->model, body_val, skin_val, custom_body_batches);
            if (!custom_body_batches.empty()) {
                active_batches = &custom_body_batches;
            }
        }
        const f32 cy = std::cos(yaw_goldsrc), sy = std::sin(yaw_goldsrc);
        const Vec3 local_right{cam_right.x * cy - cam_right.z * sy, cam_right.y, cam_right.x * sy + cam_right.z * cy};
        const Vec3 local_up{cam_up.x * cy - cam_up.z * sy, cam_up.y, cam_up.x * sy + cam_up.z * cy};
        formats::apply_mdl10_viewer_chrome_uvs(wm->model, local_right, local_up, posed_verts);
        const Vec2 lm_amb = sample_entity_ambient_packed(physics::BspCollisionWorld::yup_to_goldsrc(feet_y));
        for (const auto& mb : *active_batches) {
            const u32 first_v = static_cast<u32>(scratch_remote_verts_.size());
            for (u32 k = 0; k < mb.index_count; ++k) {
                const u32 idx = wm->model.indices[mb.first_index + k];
                if (idx >= posed_verts.size()) continue;
                const auto& v = posed_verts[idx];
                scratch_remote_verts_.push_back(rhi::WorldVertexData{
                    {v.pos[0] * cy + v.pos[2] * sy + feet_y.x, v.pos[1] + base_y, -v.pos[0] * sy + v.pos[2] * cy + feet_y.z},
                    {v.normal[0] * cy + v.normal[2] * sy, v.normal[1], -v.normal[0] * sy + v.normal[2] * cy},
                    {v.uv[0], v.uv[1]}, {lm_amb.x, lm_amb.y}, 5.0f
                });
            }
            const u32 vcnt = static_cast<u32>(scratch_remote_verts_.size()) - first_v;
            if (vcnt > 0u) {
                const bool masked = (mb.texture_index < wm->model.textures.size()) && wm->model.textures[mb.texture_index].alpha_masked;
                rhi::WorldBatchData wb{wm->tex_base + mb.texture_index, first_v, vcnt, false, 0u, 1.0f, feet_y, masked};
                wb.view_mask = vmask;
                scratch_remote_batches_.push_back(wb);
            }
        }
        return true;
    };

    auto emit_animated_mdl = [&](const CachedWorldMdl* wm, Vec3 feet_y, f32 yaw_goldsrc, u32 seq, f32 anim_time,
                                 u8 vmask = rhi::kViewMaskAll, bool capture_bones = false,
                                 i32 body_val = 0, i32 skin_val = 0) -> bool {
        if (!wm || !wm->valid || wm->model.batches.empty()) return false;
        if (capture_bones) scratch_remote_bones_.clear();
        formats::evaluate_mdl10_pose(wm->model, seq, anim_time, scratch_remote_pose_, 0.5f, nullptr, capture_bones ? &scratch_remote_bones_ : nullptr);
        return (vmask == 0u) || emit_posed_batches(wm, scratch_remote_pose_, feet_y, feet_y.y - wm->rest_min_y, yaw_goldsrc, vmask, body_val, skin_val);
    };

    auto emit_layered_character_mdl = [&](
        const CachedWorldMdl* wm, Vec3 feet_y, f32 yaw_goldsrc, u32 gait_seq, f32 gait_time_s,
        u32 upper_seq, f32 upper_time_s, f32 pitch_blend_01, bool prefer_upper_when_unsplit, u8 vmask = rhi::kViewMaskAll
    ) -> bool {
        scratch_remote_bones_.clear();
        if (!wm || !wm->valid || wm->model.batches.empty()) return false;
        formats::evaluate_mdl10_layered_pose(
            wm->model, gait_seq, gait_time_s, upper_seq, upper_time_s,
            pitch_blend_01, prefer_upper_when_unsplit, scratch_remote_pose_, &scratch_remote_bones_
        );
        return (vmask == 0u) || emit_posed_batches(wm, scratch_remote_pose_, feet_y, feet_y.y - wm->rest_min_y, yaw_goldsrc, vmask);
    };

    auto emit_world_mdl = [&](const CachedWorldMdl* wm, Vec3 pos_y, f32 yaw, f32 pitch = 0.0f,
                              bool goldsrc_plus_x_forward = false, u8 vmask = rhi::kViewMaskAll) -> bool {
        if (!wm || !wm->valid || wm->model.batches.empty() || vmask == 0u) return false;
        const f32 cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
        const Vec2 lm_amb = sample_entity_ambient_packed(physics::BspCollisionWorld::yup_to_goldsrc(pos_y));
        for (const auto& mb : wm->model.batches) {
            const u32 first_v = static_cast<u32>(scratch_remote_verts_.size());
            for (u32 k = 0; k < mb.index_count; ++k) {
                const u32 idx = wm->model.indices[mb.first_index + k];
                if (idx >= wm->model.vertices.size()) continue;
                const auto& v = wm->model.vertices[idx];
                const f32 lx = goldsrc_plus_x_forward ? v.pos[2] : v.pos[0], ly = v.pos[1], lz = goldsrc_plus_x_forward ? -v.pos[0] : v.pos[2];
                const f32 lnx = goldsrc_plus_x_forward ? v.normal[2] : v.normal[0], lny = v.normal[1], lnz = goldsrc_plus_x_forward ? -v.normal[0] : v.normal[2];
                const f32 py1 = ly * cp - lz * sp, pz1 = ly * sp + lz * cp;
                const f32 ny1 = lny * cp - lnz * sp, nz1 = lny * sp + lnz * cp;
                scratch_remote_verts_.push_back(rhi::WorldVertexData{
                    {lx * cy + pz1 * sy + pos_y.x, py1 + pos_y.y, -lx * sy + pz1 * cy + pos_y.z},
                    {lnx * cy + nz1 * sy, ny1, -lnx * sy + nz1 * cy},
                    {v.uv[0], v.uv[1]}, {lm_amb.x, lm_amb.y}, 5.0f
                });
            }
            const u32 vcnt = static_cast<u32>(scratch_remote_verts_.size()) - first_v;
            if (vcnt > 0u) {
                const bool masked = (mb.texture_index < wm->model.textures.size()) && wm->model.textures[mb.texture_index].alpha_masked;
                rhi::WorldBatchData wb{wm->tex_base + mb.texture_index, first_v, vcnt, false, 0u, 1.0f, pos_y, masked};
                wb.view_mask = vmask;
                scratch_remote_batches_.push_back(wb);
            }
        }
        return true;
    };

    auto emit_held_weapon_mdl = [&](
        const CachedWorldMdl* char_mdl, bool char_bones_valid, Vec3 feet_y, f32 yaw_goldsrc,
        bool crouching, std::string_view weapon_classname, std::string_view weapon_worldmodel, u8 vmask = rhi::kViewMaskAll
    ) {
        if (vmask == 0u) return;
        bool is_p_model = false;
        const CachedWorldMdl* wmdl = resolve_held_weapon_mdl(weapon_classname, weapon_worldmodel, is_p_model);
        if (!wmdl || !wmdl->valid || wmdl->model.batches.empty()) return;
        if (char_bones_valid && char_mdl != nullptr && !scratch_remote_bones_.empty()) {
            if (formats::evaluate_mdl10_merged_pose(wmdl->model, char_mdl->model, scratch_remote_bones_, scratch_attachment_pose_)) {
                (void)emit_posed_batches(wmdl, scratch_attachment_pose_, feet_y, feet_y.y - char_mdl->rest_min_y, yaw_goldsrc, vmask);
                return;
            }
            Vec3 hand_model_yup{};
            if (formats::find_mdl10_hand_anchor_yup(char_mdl->model, scratch_remote_bones_, hand_model_yup)) {
                const f32 cy = std::cos(yaw_goldsrc), sy = std::sin(yaw_goldsrc), base_y = feet_y.y - char_mdl->rest_min_y;
                const Vec3 hw{hand_model_yup.x * cy + hand_model_yup.z * sy + feet_y.x, hand_model_yup.y + base_y,
                              -hand_model_yup.x * sy + hand_model_yup.z * cy + feet_y.z};
                (void)emit_world_mdl(wmdl, hw, yaw_goldsrc, 0.0f, false, vmask);
                return;
            }
        }
        const f32 cy = std::cos(yaw_goldsrc), sy = std::sin(yaw_goldsrc);
        const Vec3 hp{feet_y.x + cy * 11.0f + sy * 6.5f, feet_y.y + (crouching ? 24.0f : 44.0f), feet_y.z - sy * 11.0f + cy * 6.5f};
        (void)emit_world_mdl(wmdl, hp, yaw_goldsrc, 0.0f, false, vmask);
    };

    const f32 remote_dt = (last_remote_anim_clock_s_ > 0.0 && net_clock_s_ >= last_remote_anim_clock_s_)
        ? static_cast<f32>(std::clamp(net_clock_s_ - last_remote_anim_clock_s_, 0.0, 0.1))
        : 0.016f;
    last_remote_anim_clock_s_ = net_clock_s_;

    // Render Multiplayer Remote Players (two-layer gait + weapon-aim/shoot + STUDIO_MERGE p_*.mdl in hand)
    if (!remotes.empty()) {
        const auto active_players = net_client_.active_players();
        const u32 remote_fb_start = static_cast<u32>(scratch_remote_verts_.size());
        for (const auto& rp : remotes) {
            if (!rp.alive || rp.spectating) continue;
            const u32 rp_ent_start = static_cast<u32>(scratch_remote_verts_.size());
            f32 horiz_speed = 0.0f;
            bool is_reloading = false;
            for (const auto& ap : active_players) {
                if (ap.slot == rp.slot) {
                    horiz_speed = std::hypot(ap.velocity_goldsrc.x, ap.velocity_goldsrc.y);
                    is_reloading = (ap.flags & net::kStateReload) != 0u;
                    break;
                }
            }

            auto& trk = remote_anim_trackers_[rp.slot % net::kMaxPlayers];
            trk.upper_time_s = std::min(trk.upper_time_s + remote_dt, 60.0f);
            if (trk.shoot_hold_s > 0.0f) {
                trk.shoot_hold_s = std::max(0.0f, trk.shoot_hold_s - remote_dt);
            }
            if (rp.firing && !trk.prev_firing) {
                trk.upper_time_s = 0.0f;
                trk.shoot_hold_s = 0.26f;
            } else if (rp.firing && trk.shoot_hold_s <= 0.02f) {
                trk.upper_time_s = 0.0f;
                trk.shoot_hold_s = 0.14f;
            }
            trk.prev_firing = rp.firing;
            if (horiz_speed > 12.0f) {
                const f32 ref_spd = rp.crouching ? 85.0f : (horiz_speed < 145.0f ? 115.0f : 220.0f);
                trk.gait_time_s = std::fmod(trk.gait_time_s + remote_dt * std::clamp(horiz_speed / ref_spd, 0.45f, 1.20f), 1000.0f);
            } else {
                trk.gait_time_s = std::fmod(trk.gait_time_s + remote_dt, 1000.0f);
            }

            if (!is_sphere_visible(rp.origin_yup, 72.0f)) {
                ++last_culled_entities_;
                continue;
            }
            const f32 half_h = rp.crouching ? 18.0f : 36.0f;
            const Vec3 feet_yup{rp.origin_yup.x, rp.origin_yup.y - half_h, rp.origin_yup.z};
            const char* rp_wcls = remote_weapon_classname(rp);
            const f32 rp_pitch_01 = std::clamp(0.5f + rp.pitch / (math::kPi * 0.5f), 0.0f, 1.0f);

            if (const CachedWorldMdl* wm = resolve_remote_player_mdl(rp)) {
                const bool is_moving = (horiz_speed > 15.0f);
                const bool is_walking = (is_moving && !rp.crouching && horiz_speed < 145.0f);
                const u32 gait_seq = rp.crouching
                    ? (is_moving ? wm->seq_crouch_walk : wm->seq_crouch_idle)
                    : (is_walking ? wm->seq_walk : (is_moving ? wm->seq_run : wm->seq_idle));
                const auto grip = classify_weapon_grip(rp_wcls);
                const auto& gset = wm->grip_seqs[static_cast<std::size_t>(grip)];
                const bool shooting_now = rp.firing || (trk.shoot_hold_s > 0.0f);
                const u32 upper_seq = rp.crouching
                    ? (is_reloading ? gset.crouch_reload : (shooting_now ? gset.crouch_shoot : gset.crouch_aim))
                    : (is_reloading ? gset.stand_reload  : (shooting_now ? gset.stand_shoot  : gset.stand_aim));
                const f32 upper_t = (shooting_now || is_reloading) ? trk.upper_time_s : trk.gait_time_s;
                if (emit_layered_character_mdl(
                        wm, feet_yup, rp.yaw, gait_seq, trk.gait_time_s, upper_seq, upper_t,
                        rp_pitch_01, shooting_now || is_reloading)) {
                    emit_held_weapon_mdl(wm, true, feet_yup, rp.yaw, rp.crouching, rp_wcls, {});
                    resolve_dynamic_entity_prev_positions(
                        (1ull << 32u) | static_cast<u64>(rp.slot),
                        rp_ent_start,
                        static_cast<u32>(scratch_remote_verts_.size())
                    );
                    continue;
                }
            }
            emit_humanoid_fallback(feet_yup, rp.yaw, rp.crouching ? 0.62f : 1.0f, 0.04f, 0.22f, 0.0f);
            resolve_dynamic_entity_prev_positions(
                (1ull << 32u) | static_cast<u64>(rp.slot),
                rp_ent_start,
                static_cast<u32>(scratch_remote_verts_.size())
            );
        }
        push_fallback_batch(remote_fb_start);
    }

    // Render Local Human Player 3D Body + Bone-Merged p_*.mdl in External / Bot / PiP Views
    if (local_player_mask != 0u) {
        const Vec3 p_vel_g = player_.velocity_goldsrc();
        const f32 p_hspd = std::hypot(p_vel_g.x, p_vel_g.y);
        const bool p_crouch = player_.is_crouching();
        const bool mod_w = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
        const bool p_rld = mod_w ? mod_arsenal_.is_reloading() : weapons_.is_reloading();
        const bool p_fire = mod_w ? mod_arsenal_.muzzle_flash_active() : weapons_.muzzle_flash_active();
        auto& ptrk = local_player_anim_tracker_;
        if (!(ai_studio_open_ && ai_studio_paused_)) {
            ptrk.upper_time_s = std::min(ptrk.upper_time_s + remote_dt, 60.0f);
            if (ptrk.shoot_hold_s > 0.0f) ptrk.shoot_hold_s = std::max(0.0f, ptrk.shoot_hold_s - remote_dt);
            if (p_fire && !ptrk.prev_firing) { ptrk.upper_time_s = 0.0f; ptrk.shoot_hold_s = 0.24f; }
            ptrk.prev_firing = p_fire;
            const f32 ref_s = p_crouch ? 85.0f : (p_hspd < 145.0f ? 115.0f : 220.0f);
            ptrk.gait_time_s = std::fmod(ptrk.gait_time_s + remote_dt * ((p_hspd > 12.0f) ? std::clamp(p_hspd / ref_s, 0.45f, 1.20f) : 1.0f), 1000.0f);
        }
        const Vec3 p_orig_y = physics::BspCollisionWorld::goldsrc_to_yup(player_.origin_goldsrc());
        if (is_sphere_visible_for_mask(p_orig_y, 72.0f, local_player_mask)) {
            const Vec3 p_feet_y{p_orig_y.x, p_orig_y.y - (p_crouch ? 18.0f : 36.0f), p_orig_y.z};
            const f32 p_yaw_g = (math::kPi * 0.5f) - last_view_yaw_;
            const f32 p_pitch_01 = std::clamp(0.5f + last_view_pitch_ / (math::kPi * 0.5f), 0.0f, 1.0f);
            const std::string_view p_wcls = resolve_local_weapon_cls();
            const CachedWorldMdl* pmdl = resolve_local_player_mdl();
            bool drew_local_mdl = false;
            if (pmdl && pmdl->valid && !pmdl->model.batches.empty()) {
                const bool p_mov = (p_hspd > 15.0f), p_sh = p_fire || (ptrk.shoot_hold_s > 0.0f);
                const u32 g_seq = p_crouch ? (p_mov ? pmdl->seq_crouch_walk : pmdl->seq_crouch_idle)
                                           : ((p_mov && p_hspd < 145.0f) ? pmdl->seq_walk : (p_mov ? pmdl->seq_run : pmdl->seq_idle));
                const auto& gset = pmdl->grip_seqs[static_cast<std::size_t>(classify_weapon_grip(p_wcls))];
                const u32 u_seq = p_crouch ? (p_rld ? gset.crouch_reload : (p_sh ? gset.crouch_shoot : gset.crouch_aim))
                                           : (p_rld ? gset.stand_reload  : (p_sh ? gset.stand_shoot  : gset.stand_aim));
                drew_local_mdl = emit_layered_character_mdl(
                    pmdl, p_feet_y, p_yaw_g, g_seq, ptrk.gait_time_s, u_seq,
                    (p_sh || p_rld) ? ptrk.upper_time_s : ptrk.gait_time_s, p_pitch_01, p_sh || p_rld, local_player_mask
                );
                if (drew_local_mdl) emit_held_weapon_mdl(pmdl, true, p_feet_y, p_yaw_g, p_crouch, p_wcls, {}, local_player_mask);
            }
            if (!drew_local_mdl) {
                const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
                const f32 u0 = (!is_cs_mode || cs_player_team_ != world::kCsTeamCT) ? 0.04f : 0.54f;
                const f32 u1 = (!is_cs_mode || cs_player_team_ != world::kCsTeamCT) ? 0.22f : 0.72f;
                emit_humanoid_fallback(p_feet_y, -last_view_yaw_, p_crouch ? 0.52f : 1.0f, u0, u1, 0.0f);
                push_fallback_batch(sv, local_player_mask);
            }
        }
    }

    i32 main_fp_bot_id = -1, pip_fp_bot_id = -1;
    resolve_first_person_bot_ids(main_fp_bot_id, pip_fp_bot_id);

    // Render Bots (1st-person self-culled per viewport, posed StudioMDL hitbox synced, two-layer gait + p_*.mdl!)
    for (const auto& bot : cs_match_.bots()) {
        if (!bot.alive && bot.death_timer >= kBotCorpseVisibleS) continue;
        u8 bot_mask = rhi::kViewMaskAll;
        if (bot.id == main_fp_bot_id) bot_mask = static_cast<u8>(bot_mask & ~rhi::kViewMaskMain);
        if (bot.id == pip_fp_bot_id)  bot_mask = static_cast<u8>(bot_mask & ~rhi::kViewMaskPip);
        const Vec3 center_y = physics::BspCollisionWorld::goldsrc_to_yup(bot.pos_g);
        const bool vis_in_view = (bot_mask != 0u) && is_sphere_visible_for_mask(center_y, 72.0f, bot_mask);
        if (!vis_in_view) {
            ++last_culled_entities_;
            if (!bot.alive) continue;
        }
        const u32 bot_ent_start = static_cast<u32>(scratch_remote_verts_.size());
        const u8 emit_mask = vis_in_view ? bot_mask : 0u;
        const Vec3 feet_y{center_y.x, center_y.y - 36.0f, center_y.z};
        const CachedWorldMdl* bmdl = resolve_bot_mdl(bot);
        bool drew_mdl = false;
        bool has_char_bones = false;
        if (bmdl && bmdl->valid && !bmdl->model.batches.empty()) {
            if (!bot.alive || bot.anim_state == world::CsBotAnimState::Dead) {
                drew_mdl = emit_animated_mdl(bmdl, feet_y, bot.yaw_rad, bmdl->seq_dead, bot.death_timer, emit_mask, false);
            } else if (bot.forced_mdl_sequence >= 0) {
                const u32 fseq = static_cast<u32>(bot.forced_mdl_sequence) % std::max<u32>(1u, static_cast<u32>(bmdl->model.sequences.size()));
                drew_mdl = emit_animated_mdl(bmdl, feet_y, bot.yaw_rad, fseq, bot.forced_mdl_time_s, emit_mask, true);
                has_char_bones = !scratch_remote_bones_.empty();
            } else if (bot.anim_state == world::CsBotAnimState::Plant || bot.anim_state == world::CsBotAnimState::Defuse) {
                drew_mdl = emit_layered_character_mdl(
                    bmdl, feet_y, bot.yaw_rad, bmdl->seq_crouch_idle, bot.anim_phase,
                    bmdl->seq_plant, bot.anim_phase, 0.35f, true, emit_mask
                );
                has_char_bones = !scratch_remote_bones_.empty();
            } else {
                const f32 horiz_spd = std::hypot(bot.vel_g.x, bot.vel_g.y);
                const bool is_moving = (horiz_spd > 15.0f || bot.anim_state == world::CsBotAnimState::Run);
                const u32 gait_seq = bot.crouching
                    ? (is_moving ? bmdl->seq_crouch_walk : bmdl->seq_crouch_idle)
                    : (bot.walking_gait ? bmdl->seq_walk : (is_moving ? bmdl->seq_run : bmdl->seq_idle));
                const auto& gset = bmdl->grip_seqs[static_cast<std::size_t>(classify_weapon_grip(bot.weapon_classname, bot.weapon_worldmodel))];
                const bool reloading = (bot.anim_state == world::CsBotAnimState::Reload || bot.reload_timer > 0.0f);
                const bool shooting = (!reloading && (bot.anim_state == world::CsBotAnimState::Shoot || bot.shoot_pose_hold_s > 0.0f));
                const u32 upper_seq = bot.crouching
                    ? (reloading ? gset.crouch_reload : (shooting ? gset.crouch_shoot : gset.crouch_aim))
                    : (reloading ? gset.stand_reload  : (shooting ? gset.stand_shoot  : gset.stand_aim));
                const f32 upper_t = (reloading || shooting) ? bot.upper_anim_time_s : bot.anim_phase;
                const f32 since_hit_s = cs_match_.ai_sim_time_s() - bot.last_damage_taken_s;
                const f32 flinch_rad = (since_hit_s >= 0.0f && since_hit_s < 0.18f)
                    ? (0.28f * (1.0f - since_hit_s / 0.18f))
                    : 0.0f;
                const f32 pitch_01 = std::clamp(0.5f + (bot.aim_pitch_rad + flinch_rad) / (math::kPi * 0.5f), 0.0f, 1.0f);
                drew_mdl = emit_layered_character_mdl(
                    bmdl, feet_y, bot.yaw_rad, gait_seq, bot.anim_phase,
                    upper_seq, upper_t, pitch_01, reloading || shooting, emit_mask
                );
                has_char_bones = !scratch_remote_bones_.empty();
            }
            if (bot.alive && has_char_bones) {
                cs_match_.sync_bot_posed_hitbox(bot.id, &bmdl->model, scratch_remote_bones_, bmdl->rest_min_y);
            }
        }
        if (emit_mask == 0u) continue;
        if (!drew_mdl && bot.alive) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            const f32 body_u0 = (!is_cs_mode) ? 0.78f : ((bot.team == world::kCsTeamCT) ? 0.54f : 0.04f);
            const f32 body_u1 = (!is_cs_mode) ? 0.96f : ((bot.team == world::kCsTeamCT) ? 0.72f : 0.22f);
            const f32 leg_sw = (bot.anim_state == world::CsBotAnimState::Run) ? std::sin(bot.anim_phase * 8.0f) * 3.0f : 0.0f;
            emit_humanoid_fallback(feet_y, bot.yaw_rad - (math::kPi * 0.5f), bot.crouching ? 0.52f : 1.0f, body_u0, body_u1, leg_sw);
            push_fallback_batch(sv, emit_mask);
        }
        if (bot.alive && (!bot.weapon_classname.empty() || !bot.weapon_worldmodel.empty())) {
            const std::string_view active_cls =
                (bot.anim_state == world::CsBotAnimState::Plant) ? std::string_view("weapon_c4") : std::string_view(bot.weapon_classname);
            emit_held_weapon_mdl(bmdl, has_char_bones, feet_y, bot.yaw_rad, bot.crouching, active_cls, bot.weapon_worldmodel, emit_mask);
        }
        resolve_dynamic_entity_prev_positions(
            (2ull << 32u) | static_cast<u64>(static_cast<u32>(bot.id)),
            bot_ent_start,
            static_cast<u32>(scratch_remote_verts_.size())
        );
    }

    // Render Hostages (frustum-culled, cached sequences, authentic models/hostage.mdl or models/scientist.mdl!)
    for (const auto& h : cs_match_.hostages()) {
        if (!h.alive || h.rescued) continue;
        const Vec3 center_y = physics::BspCollisionWorld::goldsrc_to_yup(h.origin_g);
        if (!is_sphere_visible(center_y, 70.0f)) {
            ++last_culled_entities_;
            continue;
        }
        const u32 h_ent_start = static_cast<u32>(scratch_remote_verts_.size());
        const Vec3 feet_y{center_y.x, center_y.y - (h.is_chicken ? 8.0f : 36.0f), center_y.z};
        const CachedWorldMdl* hmdl = resolve_hostage_mdl(h);
        bool drew_mdl = false;
        if (hmdl && hmdl->valid && !hmdl->model.batches.empty()) {
            u32 seq = hmdl->seq_idle;
            if (h.state == world::CsHostageState::Cowering) {
                seq = hmdl->seq_cower;
            } else if (h.crouching) {
                seq = h.moving ? hmdl->seq_crouch_walk : hmdl->seq_crouch_idle;
            } else if (h.moving) {
                const f32 hspd = std::hypot(h.vel_g.x, h.vel_g.y);
                seq = (hspd > 205.0f) ? hmdl->seq_run : hmdl->seq_walk;
            }
            drew_mdl = emit_animated_mdl(hmdl, feet_y, h.yaw_rad, seq, h.anim_phase, rhi::kViewMaskAll, false, h.body, h.skin);
        }
        if (!drew_mdl) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            const f32 yaw_box = h.yaw_rad - (math::kPi * 0.5f);
            emit_box(feet_y, yaw_box, {-7.5f, 0.0f, -4.0f}, {-1.5f, 29.0f, 4.0f}, 0.28f, 0.46f);
            emit_box(feet_y, yaw_box, { 1.5f, 0.0f, -4.0f}, { 7.5f, 29.0f, 4.0f}, 0.28f, 0.46f);
            emit_box(feet_y, yaw_box, {-9.5f, 29.0f, -5.5f}, {9.5f, 54.0f, 5.5f}, 0.78f, 0.96f);
            emit_box(feet_y, yaw_box, {-5.5f, 54.0f, -5.5f}, {5.5f, 66.0f, 5.5f}, 0.04f, 0.22f);
            push_fallback_batch(sv);
        }
        resolve_dynamic_entity_prev_positions(
            (3ull << 32u) | static_cast<u64>(static_cast<u32>(h.id)),
            h_ent_start,
            static_cast<u32>(scratch_remote_verts_.size())
        );
    }

    // Render Planted C4 Explosive (authentic models/w_c4.mdl or detailed C4 pack fallback)
    if (cs_match_.c4_planted()) {
        const u32 c4_start = static_cast<u32>(scratch_remote_verts_.size());
        const Vec3 c4_y = physics::BspCollisionWorld::goldsrc_to_yup(cs_match_.c4_pos_g());
        if (!emit_world_mdl(c4_mdl, c4_y, 0.0f)) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            emit_box(c4_y, 0.0f, {-7.0f, 0.0f, -4.5f}, {7.0f, 3.8f, 4.5f}, 0.28f, 0.46f);
            emit_box(c4_y, 0.0f, {-3.5f, 3.8f, -2.5f}, {3.5f, 4.8f, 2.5f}, 0.78f, 0.96f);
            emit_box(c4_y, 0.0f, {-1.2f, 4.8f, -1.2f}, {1.2f, 5.6f, 1.2f}, 0.04f, 0.22f);
            push_fallback_batch(sv);
        }
        resolve_dynamic_entity_prev_positions(4ull << 32u, c4_start, static_cast<u32>(scratch_remote_verts_.size()));
    }

    // Render Dropped Weapons & C4 (frustum-culled, authentic models/w_*.mdl or gun silhouette fallback)
    for (const auto& dw : cs_match_.dropped_weapons()) {
        const Vec3 dw_y = physics::BspCollisionWorld::goldsrc_to_yup(dw.pos_g);
        if (!is_sphere_visible(dw_y, 32.0f)) {
            ++last_culled_entities_;
            continue;
        }
        const u32 dw_start = static_cast<u32>(scratch_remote_verts_.size());
        const std::string wm_path = !dw.worldmodel_path.empty()
            ? dw.worldmodel_path
            : (dw.is_defuse_kit ? "models/w_thighpack.mdl" : (dw.is_c4 ? "models/w_c4.mdl" : ""));
        const CachedWorldMdl* wm = wm_path.empty() ? nullptr : get_or_load_world_mdl(wm_path);
        const f32 yaw = static_cast<f32>(dw.id) * 1.15f;
        if (!emit_world_mdl(wm, dw_y, yaw)) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            if (dw.is_defuse_kit) {
                emit_box(dw_y, yaw, {-5.5f, 0.0f, -4.0f}, {5.5f, 3.6f, 4.0f}, 0.54f, 0.72f);
                emit_box(dw_y, yaw, {-2.5f, 3.6f, -1.5f}, {2.5f, 4.4f, 1.5f}, 0.78f, 0.96f);
            } else if (dw.is_c4) {
                emit_box(dw_y, yaw, {-7.0f, 0.0f, -4.5f}, {7.0f, 3.8f, 4.5f}, 0.04f, 0.22f);
            } else {
                // Rifle/Pistol silhouette: receiver + barrel + magazine + stock
                emit_box(dw_y, yaw, {-9.0f, 0.5f, -1.5f}, {7.0f, 3.8f, 1.5f}, 0.28f, 0.46f);
                emit_box(dw_y, yaw, { 7.0f, 1.8f, -0.8f}, {17.0f, 3.2f, 0.8f}, 0.78f, 0.96f);
                emit_box(dw_y, yaw, {-15.0f, 0.5f, -1.2f}, {-9.0f, 3.2f, 1.2f}, 0.04f, 0.22f);
                emit_box(dw_y, yaw, {-1.5f, 0.0f, -1.0f}, {1.5f, 2.0f, 1.0f}, 0.28f, 0.46f);
            }
            push_fallback_batch(sv);
        }
        resolve_dynamic_entity_prev_positions(
            (5ull << 32u) | static_cast<u64>(static_cast<u32>(dw.id)),
            dw_start,
            static_cast<u32>(scratch_remote_verts_.size())
        );
    }

    // Render Flying CS Grenades (authentic models/w_*.mdl or cylindrical grenade fallback; smoke clouds render as translucent sprites!)
    u32 g_idx = 0u;
    for (const auto& g : cs_match_.grenades()) {
        ++g_idx;
        if (g.detonated) continue;
        const u32 g_start = static_cast<u32>(scratch_remote_verts_.size());
        const Vec3 gy = physics::BspCollisionWorld::goldsrc_to_yup(g.pos_g);
        const char* gm = (g.kind == world::CsGrenade::Kind::Flashbang) ? "models/w_flashbang.mdl"
                       : (g.kind == world::CsGrenade::Kind::Smoke ? "models/w_smokegrenade.mdl" : "models/w_hegrenade.mdl");
        const CachedWorldMdl* wm = get_or_load_world_mdl(gm);
        if (!emit_world_mdl(wm, gy, g.fuse_s * 6.0f)) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            emit_box(gy, g.fuse_s * 6.0f, {-2.2f, -3.2f, -2.2f}, {2.2f, 3.2f, 2.2f}, 0.28f, 0.46f);
            emit_box(gy, g.fuse_s * 6.0f, {-1.2f, 3.2f, -1.2f}, {1.2f, 4.8f, 1.2f}, 0.78f, 0.96f);
            push_fallback_batch(sv);
        }
        resolve_dynamic_entity_prev_positions(
            (6ull << 32u) | static_cast<u64>(g_idx),
            g_start,
            static_cast<u32>(scratch_remote_verts_.size())
        );
    }

    auto emit_hl1_projectile = [&](Vec3 pos_g, Vec3 orient_g, f32 age_s, int kind_code) {
        // kind_code: 0=RpgRocket, 1=CrossbowBolt, 2=M203Grenade, 3=HandGrenade, 4=SatchelCharge, 5=Hornet, 6=Tripmine, 7=Snark
        const Vec3 py = physics::BspCollisionWorld::goldsrc_to_yup(pos_g);
        const Vec3 vy = physics::BspCollisionWorld::goldsrc_to_yup(orient_g);
        const f32 horiz = std::sqrt(vy.x * vy.x + vy.z * vy.z);
        const f32 yaw = (horiz > 1e-4f) ? std::atan2(-vy.x, -vy.z) : 0.0f;
        const f32 pitch = std::atan2(vy.y, std::max(horiz, 1e-3f));
        bool plus_x_mdl = (kind_code == 0 || kind_code == 1 || kind_code == 5 || kind_code == 6 || kind_code == 7);
        const CachedWorldMdl* wm = nullptr;
        if (kind_code == 2) {
            wm = resolve_m203_mdl(plus_x_mdl);
        } else {
            const char* pm = (kind_code == 0) ? "models/rpgrocket.mdl"
                           : (kind_code == 1) ? "models/crossbow_bolt.mdl"
                           : (kind_code == 4) ? "models/w_satchel.mdl"
                           : (kind_code == 5) ? "models/hornet.mdl"
                           : (kind_code == 6) ? "models/w_tripmine.mdl"
                           : (kind_code == 7) ? "models/w_squeak.mdl"
                                              : "models/w_grenade.mdl";
            wm = get_or_load_world_mdl(pm);
        }
        const f32 mdl_yaw = (kind_code == 3) ? (age_s * 7.0f) : yaw;
        const f32 mdl_pitch = (kind_code == 3 || kind_code == 4 || kind_code == 7) ? 0.0f : pitch;
        if (!emit_world_mdl(wm, py, mdl_yaw, mdl_pitch, plus_x_mdl)) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            if (kind_code == 0) {
                emit_box(py, yaw, {-2.2f, -2.2f, -10.0f}, {2.2f, 2.2f, 8.0f}, 0.28f, 0.46f);
                emit_box(py, yaw, {-1.5f, -1.5f, -15.0f}, {1.5f, 1.5f, -10.0f}, 0.04f, 0.22f);
                emit_box(py, yaw, {-5.5f, -0.6f, 5.0f}, {5.5f, 0.6f, 10.0f}, 0.78f, 0.96f);
                emit_box(py, yaw, {-0.6f, -5.5f, 5.0f}, {0.6f, 5.5f, 10.0f}, 0.78f, 0.96f);
            } else if (kind_code == 1) {
                emit_box(py, yaw, {-0.7f, -0.7f, -12.0f}, {0.7f, 0.7f, 12.0f}, 0.04f, 0.22f);
            } else if (kind_code == 2) {
                emit_box(py, yaw, {-1.7f, -1.7f, -4.5f}, {1.7f, 1.7f, 4.2f}, 0.28f, 0.46f);
                emit_box(py, yaw, {-1.3f, -1.3f, -7.2f}, {1.3f, 1.3f, -4.5f}, 0.78f, 0.96f);
            } else if (kind_code == 5) {
                // Organic amber/gold Alien Hornet dart
                emit_box(py, yaw, {-1.1f, -1.1f, -5.2f}, {1.1f, 1.1f, 4.2f}, 0.78f, 0.96f);
                emit_box(py, yaw, {-2.6f, 0.2f, -1.2f}, {2.6f, 0.7f, 1.8f}, 0.04f, 0.22f);
            } else if (kind_code == 6) {
                // Wall-mounted Laser Tripmine chassis + cyan emitter lens
                emit_box(py, yaw, {-4.8f, -2.6f, -2.4f}, {4.8f, 2.6f, 2.4f}, 0.28f, 0.46f);
                emit_box(py, yaw, {-1.6f, -1.6f, -3.8f}, {1.6f, 1.6f, -2.4f}, 0.54f, 0.72f);
            } else if (kind_code == 7) {
                // Live crimson-backed Snark critter
                emit_box(py, yaw, {-3.2f, -1.8f, -4.6f}, {3.2f, 2.8f, 4.2f}, 0.04f, 0.22f);
                emit_box(py, yaw, {-1.4f, 1.2f, -5.8f}, {1.4f, 3.0f, -3.8f}, 0.78f, 0.96f);
            } else {
                emit_box(py, age_s * 7.0f, {-2.5f, -3.5f, -2.5f}, {2.5f, 3.5f, 2.5f}, 0.28f, 0.46f);
                emit_box(py, age_s * 7.0f, {-1.2f, 3.5f, -1.2f}, {1.2f, 5.2f, 1.2f}, 0.78f, 0.96f);
            }
            push_fallback_batch(sv);
        }
    };

    // Render Flying & Planted Half-Life 1 Player Projectiles (all 8 projectile archetypes)
    u32 pr_idx = 0u;
    for (const auto& pr : projectiles_) {
        ++pr_idx;
        const u32 pr_start = static_cast<u32>(scratch_remote_verts_.size());
        const int kc = (pr.kind == world::ProjectileKind::RpgRocket) ? 0
                     : (pr.kind == world::ProjectileKind::CrossbowBolt) ? 1
                     : (pr.kind == world::ProjectileKind::Mp5Grenade) ? 2
                     : (pr.kind == world::ProjectileKind::SatchelCharge) ? 4
                     : (pr.kind == world::ProjectileKind::Hornet) ? 5
                     : (pr.kind == world::ProjectileKind::Tripmine) ? 6
                     : (pr.kind == world::ProjectileKind::Snark) ? 7 : 3;
        const Vec3 orient_g = (pr.kind == world::ProjectileKind::Tripmine) ? pr.wall_normal_g : pr.vel_g;
        emit_hl1_projectile(pr.pos_g, orient_g, pr.age, kc);
        resolve_dynamic_entity_prev_positions(
            (7ull << 32u) | static_cast<u64>(pr_idx),
            pr_start,
            static_cast<u32>(scratch_remote_verts_.size())
        );
    }

    // Render HL1 Bot Physical Projectiles (RPG Rocket, Crossbow Bolt, 40mm M203 AR Grenade, Hand Grenade)
    u32 dm_pr_idx = 0u;
    for (const auto& pr : cs_match_.dm_projectiles()) {
        ++dm_pr_idx;
        if (!pr.active) continue;
        const u32 pr_start = static_cast<u32>(scratch_remote_verts_.size());
        const int kc = (pr.kind == world::DmProjectileKind::RpgRocket) ? 0
                     : (pr.kind == world::DmProjectileKind::CrossbowBolt) ? 1
                     : (pr.kind == world::DmProjectileKind::M203Grenade) ? 2 : 3;
        emit_hl1_projectile(pr.pos_g, pr.vel_g, pr.age_s, kc);
        resolve_dynamic_entity_prev_positions(
            (8ull << 32u) | static_cast<u64>(dm_pr_idx),
            pr_start,
            static_cast<u32>(scratch_remote_verts_.size())
        );
    }

    // Render HL1 DM Gauss/Egon Energy Beams as oriented crossed 3D quads (Main & PiP viewports via kViewMaskAll)
    for (const auto& bm : cs_match_.dm_beams()) {
        if (bm.ttl_s <= 0.0f) continue;
        const Vec3 a = physics::BspCollisionWorld::goldsrc_to_yup(bm.start_g);
        const Vec3 b = physics::BspCollisionWorld::goldsrc_to_yup(bm.end_g);
        const Vec3 delta{b.x - a.x, b.y - a.y, b.z - a.z};
        const f32 len = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
        if (len < 1.0f) continue;
        const Vec3 fwd{delta.x / len, delta.y / len, delta.z / len};
        const Vec3 up_ref = (std::abs(fwd.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        Vec3 side{
            fwd.y * up_ref.z - fwd.z * up_ref.y,
            fwd.z * up_ref.x - fwd.x * up_ref.z,
            fwd.x * up_ref.y - fwd.y * up_ref.x
        };
        const f32 slen = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
        if (slen > 1e-4f) side = {side.x / slen, side.y / slen, side.z / slen};
        const Vec3 up2{
            side.y * fwd.z - side.z * fwd.y,
            side.z * fwd.x - side.x * fwd.z,
            side.x * fwd.y - side.y * fwd.x
        };
        const f32 hw = std::max(0.8f, bm.thickness * 0.5f);
        const f32 fade = std::clamp(bm.ttl_s / std::max(0.01f, bm.max_ttl_s), 0.0f, 1.0f);
        const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
        const auto emit_ribbon = [&](const Vec3& axis) {
            const Vec3 off{axis.x * hw, axis.y * hw, axis.z * hw};
            const Vec3 v0{a.x - off.x, a.y - off.y, a.z - off.z};
            const Vec3 v1{a.x + off.x, a.y + off.y, a.z + off.z};
            const Vec3 v2{b.x + off.x, b.y + off.y, b.z + off.z};
            const Vec3 v3{b.x - off.x, b.y - off.y, b.z - off.z};
            const f32 u0 = bm.is_egon ? 0.54f : 0.04f;
            const f32 u1 = bm.is_egon ? 0.72f : 0.22f;
            const f32 l = 0.65f + 0.35f * fade;
            scratch_remote_verts_.push_back({{v0.x, v0.y, v0.z}, {axis.x, axis.y, axis.z}, {u0, 0.2f}, {l, l}, 0.0f});
            scratch_remote_verts_.push_back({{v1.x, v1.y, v1.z}, {axis.x, axis.y, axis.z}, {u1, 0.2f}, {l, l}, 0.0f});
            scratch_remote_verts_.push_back({{v2.x, v2.y, v2.z}, {axis.x, axis.y, axis.z}, {u1, 0.8f}, {l, l}, 0.0f});
            scratch_remote_verts_.push_back({{v0.x, v0.y, v0.z}, {axis.x, axis.y, axis.z}, {u0, 0.2f}, {l, l}, 0.0f});
            scratch_remote_verts_.push_back({{v2.x, v2.y, v2.z}, {axis.x, axis.y, axis.z}, {u1, 0.8f}, {l, l}, 0.0f});
            scratch_remote_verts_.push_back({{v3.x, v3.y, v3.z}, {axis.x, axis.y, axis.z}, {u0, 0.8f}, {l, l}, 0.0f});
        };
        emit_ribbon(side);
        emit_ribbon(up2);
        push_fallback_batch(sv);
    }

    // Ensure scratch_remote_prev_pos_ stays 1:1 with scratch_remote_verts_
    if (scratch_remote_prev_pos_.size() < scratch_remote_verts_.size()) {
        const std::size_t old_sz = scratch_remote_prev_pos_.size();
        scratch_remote_prev_pos_.resize(scratch_remote_verts_.size());
        for (std::size_t i = old_sz; i < scratch_remote_verts_.size(); ++i) {
            const auto& v = scratch_remote_verts_[i];
            scratch_remote_prev_pos_[i] = {v.pos[0], v.pos[1], v.pos[2]};
        }
    }
    rt_prev_dyn_entity_verts_.swap(rt_cur_dyn_entity_verts_);
    rt_cur_dyn_entity_verts_.clear();

    // Smart batch merging: only sort & compact when at least two batches share a texture_index
    bool has_dup_tex = false;
    for (std::size_t i = 0; !has_dup_tex && i < scratch_remote_batches_.size(); ++i) {
        if (scratch_remote_batches_[i].blend_mode != 0u) continue;
        const u32 ti = scratch_remote_batches_[i].texture_index;
        const bool am = scratch_remote_batches_[i].alpha_masked;
        const u8 vm = scratch_remote_batches_[i].view_mask;
        for (std::size_t j = i + 1u; j < scratch_remote_batches_.size(); ++j) {
            if (scratch_remote_batches_[j].blend_mode == 0u &&
                scratch_remote_batches_[j].texture_index == ti &&
                scratch_remote_batches_[j].alpha_masked == am &&
                scratch_remote_batches_[j].view_mask == vm) {
                has_dup_tex = true;
                break;
            }
        }
    }
    if (has_dup_tex) {
        std::sort(
            scratch_remote_batches_.begin(),
            scratch_remote_batches_.end(),
            [](const rhi::WorldBatchData& a, const rhi::WorldBatchData& b) {
                if (a.blend_mode != b.blend_mode) return a.blend_mode < b.blend_mode;
                if (a.view_mask != b.view_mask) return a.view_mask < b.view_mask;
                if (a.alpha_masked != b.alpha_masked) return !a.alpha_masked;
                if (a.texture_index != b.texture_index) return a.texture_index < b.texture_index;
                return a.first_index < b.first_index;
            }
        );
        scratch_merged_verts_.clear();
        scratch_merged_verts_.reserve(scratch_remote_verts_.size());
        scratch_merged_prev_pos_.clear();
        scratch_merged_prev_pos_.reserve(scratch_remote_prev_pos_.size());
        scratch_merged_batches_.clear();
        for (const auto& b : scratch_remote_batches_) {
            if (b.index_count == 0u || b.first_index + b.index_count > scratch_remote_verts_.size()) continue;
            const u32 dst_first = static_cast<u32>(scratch_merged_verts_.size());
            scratch_merged_verts_.insert(
                scratch_merged_verts_.end(),
                scratch_remote_verts_.begin() + b.first_index,
                scratch_remote_verts_.begin() + b.first_index + b.index_count
            );
            scratch_merged_prev_pos_.insert(
                scratch_merged_prev_pos_.end(),
                scratch_remote_prev_pos_.begin() + b.first_index,
                scratch_remote_prev_pos_.begin() + b.first_index + b.index_count
            );
            if (!scratch_merged_batches_.empty() &&
                b.blend_mode == 0u &&
                scratch_merged_batches_.back().blend_mode == 0u &&
                scratch_merged_batches_.back().view_mask == b.view_mask &&
                scratch_merged_batches_.back().alpha_masked == b.alpha_masked &&
                scratch_merged_batches_.back().texture_index == b.texture_index &&
                scratch_merged_batches_.back().is_sky == b.is_sky) {
                scratch_merged_batches_.back().index_count += b.index_count;
            } else {
                rhi::WorldBatchData mb = b;
                mb.first_index = dst_first;
                scratch_merged_batches_.push_back(mb);
            }
        }
        rt_frame_dyn_prev_pos_ = scratch_merged_prev_pos_;
        device_->update_dynamic_entities(scratch_merged_verts_, scratch_merged_batches_);
    } else {
        rt_frame_dyn_prev_pos_ = scratch_remote_prev_pos_;
        device_->update_dynamic_entities(scratch_remote_verts_, scratch_remote_batches_);
    }
}


} // namespace gsr::runtime
