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
    // Some track elevators are far away from their track, the one on c0a0d hangs 237 units above it. So the track point
    // that the train stands on counts, not only the height of the elevator.
    const bool on_its_track = train.cur_node >= 0 && (train.cur_node == lookup_path_node(tc.top_track) ||
                                                      train.cur_node == lookup_path_node(tc.bottom_track));
    const Vec3 tr_center{
        (tr_min.x + tr_max.x) * 0.5f,
        (tr_min.y + tr_max.y) * 0.5f,
        (tr_min.z + tr_max.z) * 0.5f
    };
    return tr_center.x >= tc_min.x - 48.0f && tr_center.x <= tc_max.x + 48.0f &&
           tr_center.y >= tc_min.y - 48.0f && tr_center.y <= tc_max.y + 48.0f &&
           (on_its_track || (tr_center.z >= tc_min.z - 64.0f && tr_center.z <= tc_max.z + 128.0f));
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
        if (ent.gun_target) ent.health = ent.gun_target_health;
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

void WorldSimulation::crush_rider(i32 train_id, Vec3 origin_goldsrc, u32 hull_index, const physics::BspCollisionWorld& collision) {
    for (const auto& ent : entities_) {
        if (ent.id != train_id || ent.train_damage <= 0.0f) continue;
        if (collision.trace_hull(origin_goldsrc, origin_goldsrc, hull_index).hit_entity_id == train_id) {
            damage_events_.push_back({ent.train_damage, false});
        }
        return;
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
        // Only a track train knows disabled stops. For a func_train the same flag means that it waits there for the next trigger (c2a2e).
        if (n.is_path_track && ent.kind != BrushEntityKind::Train && (n.spawnflags & 1) != 0) { // SF_PATH_DISABLED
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

        std::string end_target;
        const bool fire_once = n.is_path_track ? ((n.spawnflags & 2) != 0) : ((n.spawnflags & 4) != 0);
        if (!fire_once || !n.fired_once) {
            bool fired_any = false;
            if (n.is_path_track) {
                // HLSDK CPathTrack: `message` = Fire on Pass (always fires); `netname` = Fire on Dead End
                if (!n.message.empty()) {
                    fire_target(n.message);
                    fired_any = true;
                }
                if (!n.netname.empty() && resolved_next < 0) {
                    end_target = n.netname;
                    fired_any = true;
                } else if (!n.netname.empty() && n.netname != n.message) {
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
        if ((!n.is_path_track || ent.kind == BrushEntityKind::Train) && (n.spawnflags & 1) != 0) { // SF_CORNER_WAITFORTRIG
            ent.moving = false;
        }
        ent.wait_timer = std::max(0.0f, n.wait);
        ent.next_node = resolved_next;
        if (ent.next_node < 0) {
            // As in HL1 CFuncTrackTrain::DeadEnd, the train stands still before the end of its track fires its target.
            // The target can be the track elevator under it, which refuses a moving train (c0a0b, c0a0d).
            ent.moving = false;
            if (!end_target.empty()) fire_target(end_target);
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

f32 WorldSimulation::yaw_on_track(i32 at, i32 next, f32 otherwise) const noexcept {
    const PathNode& here = path_nodes_[static_cast<std::size_t>(at)];
    const auto yaw = [](const PathNode& from, const PathNode& to) -> std::optional<f32> {
        const f32 dx = to.origin.x - from.origin.x, dy = to.origin.y - from.origin.y;
        if (dx * dx + dy * dy <= 1e-3f) return std::nullopt;
        const f32 facing = std::atan2(dy, dx) + math::kPi; // The front of a tram is its -X side
        return facing > math::kPi ? facing - 2.0f * math::kPi : facing;
    };
    if (next >= 0) {
        if (const auto ahead = yaw(here, path_nodes_[static_cast<std::size_t>(next)])) return *ahead;
    }
    // At the end of the track there is nothing ahead, so the tram stands the way it came in (c0a0e).
    for (const PathNode& before : path_nodes_) {
        if (before.target.empty() || lookup_path_node(before.target) != at) continue;
        if (const auto behind = yaw(before, here)) return *behind;
    }
    return otherwise;
}

i32 WorldSimulation::next_track_after_level_change(const BrushEntity& tram) const noexcept {
    // Both maps share the piece of track around their landmark, so the tram is already on it. Where the tram would start
    // on this map is no help: on c0a0a, that point lies far ahead and the straight way to it leads through the walls.
    const Vec3 at = math::add(tram.ref_point, tram.offset_g);
    const f32 heading = tram.cur_yaw_radians - math::kPi;
    i32 best = -1;
    f32 best_score = 1e18f;
    for (i32 i = 0; i < static_cast<i32>(path_nodes_.size()); ++i) {
        const PathNode& from = path_nodes_[static_cast<std::size_t>(i)];
        if (!from.is_path_track) continue;
        const i32 next = lookup_path_node((from.use_altpath && !from.altpath.empty()) ? from.altpath : from.target);
        const Vec3 a{from.origin.x, from.origin.y, from.origin.z + tram.height_offset};
        const Vec3 to_tram = math::sub(at, a);
        Vec3 dir{0.0f, 0.0f, 0.0f};
        f32 len = 0.0f;
        if (next >= 0) {
            const Vec3& end = path_nodes_[static_cast<std::size_t>(next)].origin;
            dir = math::sub({end.x, end.y, end.z + tram.height_offset}, a);
            len = math::length(dir);
            if (len > 1e-3f) dir = {dir.x / len, dir.y / len, dir.z / len};
        }
        const f32 on = std::clamp(math::dot(to_tram, dir), 0.0f, len);
        const f32 away = math::length({to_tram.x - dir.x * on, to_tram.y - dir.y * on, to_tram.z - dir.z * on});
        // A tram that stands on a track point has already passed it, so the section that starts there wins.
        constexpr f32 kOnPoint = 0.1f;
        const f32 score = away + ((len > 1e-3f) ? kOnPoint * on / len : kOnPoint);
        if (score >= best_score) continue;
        best_score = score;
        const bool against = tram.yaw_follow && dir.x * std::cos(heading) + dir.y * std::sin(heading) < -0.5f;
        const bool not_there_yet = on <= 0.0f && away > kOnPoint;
        best = (next < 0 || not_there_yet || against) ? i : next;
    }
    return best;
}

i32 WorldSimulation::entity_id_by_targetname(std::string_view targetname) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (!t.empty() && ent.targetname == t) return ent.id;
    }
    return 0;
}

bool WorldSimulation::is_inside_or_above(i32 entity_id, Vec3 origin_goldsrc) const noexcept {
    for (const auto& ent : entities_) {
        if (ent.id != entity_id) continue;
        if (ent.killed || ent.broken || !ent.solid ||
            (ent.kind != BrushEntityKind::TrackTrain && ent.kind != BrushEntityKind::Train &&
             ent.kind != BrushEntityKind::Vehicle && ent.kind != BrushEntityKind::Platform &&
             ent.kind != BrushEntityKind::TrackChange && ent.kind != BrushEntityKind::Door)) {
            return false;
        }
        constexpr f32 kHalfWidth = 16.0f;
        constexpr f32 kReach = 128.0f; // a player's center is up to 100 units above the brush in a crouched jump
        Vec3 mins{}, maxs{};
        entity_world_aabb(ent, mins, maxs);
        return origin_goldsrc.x > mins.x - kHalfWidth && origin_goldsrc.x < maxs.x + kHalfWidth &&
               origin_goldsrc.y > mins.y - kHalfWidth && origin_goldsrc.y < maxs.y + kHalfWidth &&
               origin_goldsrc.z > mins.z && origin_goldsrc.z < maxs.z + kReach;
    }
    return false;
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
