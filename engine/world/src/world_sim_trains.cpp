// Train, TrackTrain, TrackChange, and parented tram child simulation (F09, F15, F26, F27).

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::world {

using namespace sim_detail;

bool WorldSimulation::train_on_trackchange(const BrushEntity& tc, const BrushEntity& train) const noexcept {
    if (train.killed || train.kind != BrushEntityKind::TrackTrain) return false;
    if (train.moving && train.cur_speed > 1.0f) return false;
    Vec3 tc_min{}, tc_max{}, tr_min{}, tr_max{};
    entity_world_aabb(tc, tc_min, tc_max);
    entity_world_aabb(train, tr_min, tr_max);
    const Vec3 tr_center{
        (tr_min.x + tr_max.x) * 0.5f,
        (tr_min.y + tr_max.y) * 0.5f,
        (tr_min.z + tr_max.z) * 0.5f
    };
    return tr_center.x >= tc_min.x - 48.0f && tr_center.x <= tc_max.x + 48.0f &&
           tr_center.y >= tc_min.y - 48.0f && tr_center.y <= tc_max.y + 48.0f &&
           tr_center.z >= tc_min.z - 64.0f && tr_center.z <= tc_max.z + 128.0f;
}

void WorldSimulation::activate_trackchange(BrushEntity& ent) {
    if (ent.state == MoverState::Opening || ent.state == MoverState::Closing) {
        return;
    }
    bool train_aboard = false;
    if (!ent.track_train_name.empty()) {
        Vec3 tc_min{}, tc_max{};
        entity_world_aabb(ent, tc_min, tc_max);
        for (const auto& dst : entities_) {
            if (dst.killed || dst.kind != BrushEntityKind::TrackTrain || dst.targetname != ent.track_train_name) {
                continue;
            }
            if (train_on_trackchange(ent, dst)) {
                train_aboard = true;
            } else if (dst.moving && dst.cur_speed > 1.0f) {
                Vec3 tr_min{}, tr_max{};
                entity_world_aabb(dst, tr_min, tr_max);
                const Vec3 pad_min{tc_min.x - 48.0f, tc_min.y - 48.0f, tc_min.z - 64.0f};
                const Vec3 pad_max{tc_max.x + 48.0f, tc_max.y + 48.0f, tc_max.z + 128.0f};
                if (aabb_overlaps(tr_min, tr_max, pad_min, pad_max)) {
                    return; // TRAIN_BLOCKING: refuse to operate while train is moving across platform
                }
            }
        }
    }
    if (ent.is_track_autochange && !train_aboard) {
        return; // func_trackautochange only operates when its train has stopped aboard
    }
    ent.trackchange_carrying_train = train_aboard;
    if ((ent.spawnflags & 16) != 0) { // SF_TRACK_DONT_MOVE
        const bool next_open = (ent.state != MoverState::Open);
        ent.state = next_open ? MoverState::Open : MoverState::Closed;
        ent.progress = next_open ? 1.0f : 0.0f;
        finish_trackchange(ent, next_open);
        return;
    }
    if (ent.state == MoverState::Closed) {
        ent.state = MoverState::Opening;
        if (!ent.sound_open.empty()) {
            sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.85f, 1.0f, true});
        }
    } else if (ent.state == MoverState::Open) {
        ent.state = MoverState::Closing;
        if (!ent.sound_close.empty()) {
            sound_events_.push_back({ent.sound_close, entity_center_yup(ent), 0.8f, 0.92f, true});
        }
    }
}

void WorldSimulation::activate_train(BrushEntity& ent, int trigger_state) {
    const bool is_running = ent.moving || (ent.kind == BrushEntityKind::TrackTrain && ent.cur_speed > 0.0f);
    if (trigger_state == 0 || (trigger_state == 2 && is_running)) {
        ent.moving = false;
        if (ent.kind == BrushEntityKind::TrackTrain) {
            ent.cur_speed = 0.0f;
        }
        return;
    }
    if (ent.next_node >= 0) {
        ent.moving = true;
        ent.wait_timer = 0.0f;
        if (ent.cur_speed <= 0.0f) {
            ent.cur_speed = (ent.start_speed > 0.0f) ? ent.start_speed : ent.speed;
        }
    }
}

void WorldSimulation::step_trackchange_carry(BrushEntity& ent) {
    if (ent.kind != BrushEntityKind::TrackChange || !ent.trackchange_carrying_train || ent.track_train_name.empty()) {
        return;
    }
    for (auto& dst : entities_) {
        if (!dst.killed && dst.kind == BrushEntityKind::TrackTrain && dst.targetname == ent.track_train_name) {
            dst.offset_g.x += ent.frame_delta.x;
            dst.offset_g.y += ent.frame_delta.y;
            dst.offset_g.z += ent.frame_delta.z;
            dst.frame_delta.x += ent.frame_delta.x;
            dst.frame_delta.y += ent.frame_delta.y;
            dst.frame_delta.z += ent.frame_delta.z;
            if (std::abs(ent.frame_yaw_delta) > 1e-6f) {
                dst.cur_yaw_radians += ent.frame_yaw_delta;
                dst.frame_yaw_delta += ent.frame_yaw_delta;
            }
            emit_dirty_slice(dst);
        }
    }
}

void WorldSimulation::finish_trackchange(BrushEntity& ent, bool finished_open) {
    if (ent.kind != BrushEntityKind::TrackChange) return;
    const std::string& dest_track = finished_open ? ent.top_track : ent.bottom_track;
    const i32 dest_node = lookup_path_node(dest_track);
    if (ent.trackchange_carrying_train && !ent.track_train_name.empty() && dest_node >= 0) {
        const bool activate_train = ((ent.spawnflags & 1) != 0) || ent.is_track_autochange; // SF_TRACK_ACTIVATETRAIN
        for (auto& dst : entities_) {
            if (!dst.killed && dst.kind == BrushEntityKind::TrackTrain && dst.targetname == ent.track_train_name) {
                dst.next_node = dest_node;
                dst.wait_timer = 0.0f;
                if (activate_train) {
                    dst.moving = true;
                    if (dst.cur_speed <= 0.0f) {
                        dst.cur_speed = (dst.start_speed > 0.0f) ? dst.start_speed : dst.speed;
                    }
                }
            }
        }
    }
    ent.trackchange_carrying_train = false;
    if (!ent.target.empty()) {
        fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
    }
    if (!ent.killtarget.empty()) {
        kill_target(ent.killtarget);
    }
}

void WorldSimulation::step_train(BrushEntity& ent, f32 dt) {
    if (!ent.moving || ent.next_node < 0 || ent.cur_speed <= 0.0f) {
        return;
    }
    if (ent.wait_timer > 0.0f) {
        ent.wait_timer = std::max(0.0f, ent.wait_timer - dt);
        return;
    }
    const Vec3 old_offset = ent.offset_g;
    const f32 old_yaw = ent.cur_yaw_radians;
    f32 budget = ent.cur_speed * dt;
    int guard = 0;
    while (budget > 1e-5f && ent.next_node >= 0 && ++guard <= 64) {
        PathNode& n = path_nodes_[static_cast<std::size_t>(ent.next_node)];
        if (n.is_path_track && (n.spawnflags & 1) != 0) { // SF_PATH_DISABLED
            break;
        }
        const Vec3 target_pos{n.origin.x, n.origin.y, n.origin.z + ent.height_offset};
        const Vec3 cur_pos{
            ent.ref_point.x + ent.offset_g.x,
            ent.ref_point.y + ent.offset_g.y,
            ent.ref_point.z + ent.offset_g.z
        };
        const bool corner_teleport = !n.is_path_track && ((n.spawnflags & 2) != 0); // SF_CORNER_TELEPORT
        if (corner_teleport) {
            // HL1 CFuncTrain::Next (plats.cpp:786): teleport straight to the flagged path_corner without moving linearly.
            ent.offset_g = {
                target_pos.x - ent.ref_point.x,
                target_pos.y - ent.ref_point.y,
                target_pos.z - ent.ref_point.z
            };
        } else {
            const Vec3 to{target_pos.x - cur_pos.x, target_pos.y - cur_pos.y, target_pos.z - cur_pos.z};
            const f32 d = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
            if (d > 1e-5f && budget < d) {
                const f32 scale = budget / d;
                ent.offset_g.x += to.x * scale;
                ent.offset_g.y += to.y * scale;
                ent.offset_g.z += to.z * scale;
                break;
            }
            ent.offset_g.x += to.x;
            ent.offset_g.y += to.y;
            ent.offset_g.z += to.z;
            budget -= d;
        }

        // HL1 CFuncTrackTrain::Next (plats.cpp:1249-1259):
        // SF_PATH_DISABLE_TRAIN (8) locks player controls (sets SF_TRACKTRAIN_NOCONTROL=2) without stopping the train,
        // and path_track speed overrides train speed only when SF_TRACKTRAIN_NOCONTROL is set.
        if (n.is_path_track) {
            if ((n.spawnflags & 8) != 0) {
                ent.spawnflags |= 2; // SF_TRACKTRAIN_NOCONTROL
                if (controlled_vehicle_id_ == ent.id) {
                    dismount_vehicle_and_turret();
                }
            }
            if (n.speed != 0.0f && (ent.spawnflags & 2) != 0) {
                ent.cur_speed = std::abs(n.speed);
            }
        } else {
            if (n.speed != 0.0f) {
                ent.cur_speed = std::abs(n.speed);
            }
        }

        ent.cur_node = ent.next_node;
        const std::string& next_name = (n.use_altpath && !n.altpath.empty()) ? n.altpath : n.target;
        const i32 resolved_next = ent.reverse_gear
            ? lookup_prev_path_node(ent.next_node)
            : lookup_path_node(next_name);

        const bool fire_once = n.is_path_track ? ((n.spawnflags & 2) != 0) : ((n.spawnflags & 4) != 0);
        if (!fire_once || !n.fired_once) {
            bool fired_any = false;
            if (n.is_path_track) {
                // HLSDK CPathTrack: `message` = Fire on Pass (always fires); `netname` = Fire on Dead End
                if (!n.message.empty()) {
                    fire_target(n.message);
                    fired_any = true;
                }
                if (!n.netname.empty() && (resolved_next < 0 || n.netname != n.message)) {
                    fire_target(n.netname);
                    fired_any = true;
                }
            } else {
                if (!n.netname.empty()) {
                    fire_target(n.netname);
                    fired_any = true;
                }
                if (!n.message.empty()) {
                    fire_target(n.message);
                    fired_any = true;
                }
            }
            if (fired_any) {
                n.fired_once = true;
            }
        }
        if (!n.is_path_track && (n.spawnflags & 1) != 0) { // SF_CORNER_WAITFORTRIG
            ent.moving = false;
        }
        ent.wait_timer = std::max(0.0f, n.wait);
        ent.next_node = resolved_next;
        if (ent.next_node < 0) {
            ent.moving = false;
            break;
        }
        if (ent.wait_timer > 0.0f || !ent.moving || corner_teleport) {
            break;
        }
    }
    ent.frame_delta = {
        ent.offset_g.x - old_offset.x,
        ent.offset_g.y - old_offset.y,
        ent.offset_g.z - old_offset.z
    };
    if (ent.yaw_follow) {
        // HLSDK two-wheel lookahead along path_track chain for smooth corner anticipation
        const Vec3 cur_pos{
            ent.ref_point.x + ent.offset_g.x,
            ent.ref_point.y + ent.offset_g.y,
            ent.ref_point.z + ent.offset_g.z
        };
        Vec3 probe = cur_pos;
        f32 rem = std::max(8.0f, ent.wheels);
        i32 node_i = ent.next_node;
        int steps = 0;
        while (rem > 1e-3f && node_i >= 0 && ++steps <= 16) {
            const PathNode& n = path_nodes_[static_cast<std::size_t>(node_i)];
            if ((n.spawnflags & 1) != 0) {
                break;
            }
            const Vec3 np{n.origin.x, n.origin.y, n.origin.z + ent.height_offset};
            const Vec3 seg{np.x - probe.x, np.y - probe.y, np.z - probe.z};
            const f32 sd = std::sqrt(seg.x * seg.x + seg.y * seg.y + seg.z * seg.z);
            if (sd > 1e-4f && rem < sd) {
                const f32 s = rem / sd;
                probe = {probe.x + seg.x * s, probe.y + seg.y * s, probe.z + seg.z * s};
                rem = 0.0f;
                break;
            }
            probe = np;
            rem -= sd;
            const std::string& next_name = (n.use_altpath && !n.altpath.empty()) ? n.altpath : n.target;
            node_i = lookup_path_node(next_name);
        }
        f32 dir_x = probe.x - cur_pos.x;
        f32 dir_y = probe.y - cur_pos.y;
        if (dir_x * dir_x + dir_y * dir_y < 1e-4f) {
            dir_x = ent.frame_delta.x;
            dir_y = ent.frame_delta.y;
        }
        if (dir_x * dir_x + dir_y * dir_y > 1e-4f) {
            f32 target_yaw = std::atan2(dir_y, dir_x) + math::kPi;
            if (target_yaw > math::kPi) target_yaw -= 2.0f * math::kPi;
            f32 diff = target_yaw - ent.cur_yaw_radians;
            while (diff > math::kPi) diff -= 2.0f * math::kPi;
            while (diff < -math::kPi) diff += 2.0f * math::kPi;
            const f32 alpha = 1.0f - std::exp(-6.0f * dt);
            ent.cur_yaw_radians += diff * alpha;
        }
    }
    {
        f32 dyaw = ent.cur_yaw_radians - old_yaw;
        while (dyaw > math::kPi) dyaw -= 2.0f * math::kPi;
        while (dyaw < -math::kPi) dyaw += 2.0f * math::kPi;
        ent.frame_yaw_delta = dyaw;
    }
    if (std::abs(ent.frame_delta.x) > 1e-5f ||
        std::abs(ent.frame_delta.y) > 1e-5f ||
        std::abs(ent.frame_delta.z) > 1e-5f ||
        std::abs(ent.cur_yaw_radians - old_yaw) > 1e-5f) {
        emit_dirty_slice(ent);
    }
}

void WorldSimulation::sync_parented_children() {
    for (auto& child : entities_) {
        if (child.killed || child.parent_mover_id < 0) continue;
        for (const auto& mover : entities_) {
            if (mover.id != child.parent_mover_id || mover.killed) continue;
            if (std::abs(mover.frame_delta.x) > 1e-5f ||
                std::abs(mover.frame_delta.y) > 1e-5f ||
                std::abs(mover.frame_delta.z) > 1e-5f ||
                std::abs(mover.frame_yaw_delta) > 1e-6f) {
                child.offset_g.x += mover.frame_delta.x;
                child.offset_g.y += mover.frame_delta.y;
                child.offset_g.z += mover.frame_delta.z;
                child.frame_delta.x += mover.frame_delta.x;
                child.frame_delta.y += mover.frame_delta.y;
                child.frame_delta.z += mover.frame_delta.z;
                if (mover.kind == BrushEntityKind::TrackTrain) {
                    child.parent_pivot_goldsrc = mover.ref_point;
                    child.parent_yaw_follow = mover.yaw_follow;
                    if (child.kind != BrushEntityKind::DoorRotating) {
                        child.cur_yaw_radians = mover.cur_yaw_radians;
                        child.frame_yaw_delta = mover.frame_yaw_delta;
                    }
                }
                emit_dirty_slice(child);
            }
            break;
        }
    }
}

} // namespace gsr::world
