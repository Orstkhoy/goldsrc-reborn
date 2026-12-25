#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace gsr::world {

using namespace sim_detail;

// Would the character get into the player's way at `origin`? The player is not in the list of solid boxes, and a player
// who shares space with a solid character cannot move any more. Getting out again is always allowed.
bool WorldSimulation::npc_runs_into_player(const NpcEntity& npc, Vec3 origin, const StepFrame& frame) {
    const f32 r = npc_solid_radius(npc);
    const f32 h = npc_solid_height(npc);
    const auto touches = [&](Vec3 at) {
        return at.x - r < frame.p_max.x && at.x + r > frame.p_min.x && at.y - r < frame.p_max.y && at.y + r > frame.p_min.y &&
               at.z < frame.p_max.z && at.z + h > frame.p_min.z;
    };
    if (!touches(origin)) return false;
    if (!touches(npc.origin_goldsrc)) return true;
    const auto distance_sq = [&](Vec3 at) {
        const f32 dx = at.x - frame.player_origin_goldsrc.x;
        const f32 dy = at.y - frame.player_origin_goldsrc.y;
        return dx * dx + dy * dy;
    };
    return distance_sq(origin) < distance_sq(npc.origin_goldsrc);
}

// Walks a character, up stairs and along walls, and keeps it on the floor. It stops in front of the player.
void WorldSimulation::move_npc_clamped(NpcEntity& npc, f32 step_x, f32 step_y, const StepFrame& frame) const {
    const Vec3 before = npc.origin_goldsrc;
    const auto place = [&](Vec3 feet) {
        const bool blocked = npc.hits_monsterclip && in_monster_clip(npc, feet) && !in_monster_clip(npc, before);
        npc.origin_goldsrc = blocked ? before : feet;
    };
    if (frame.collision == nullptr || !frame.collision->valid()) {
        place({before.x + step_x, before.y + step_y, before.z});
        return;
    }
    const u32 hull = (npc.height <= 40.0f) ? 3u : 1u;
    const f32 half_h = (hull == 3u) ? 18.0f : 36.0f;
    // The character is in the list of solid boxes itself, so without this it would stand in its own way.
    const auto trace = [&](Vec3 from, Vec3 to) {
        return frame.collision->trace_hull_ignoring(from, to, hull, npc_solid_id(npc));
    };
    const Vec3 start_c{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + half_h};
    Vec3 pos_c = start_c;
    if (step_x * step_x + step_y * step_y > 1e-6f) {
        const Vec3 target_c{pos_c.x + step_x, pos_c.y + step_y, pos_c.z};
        const auto wall_tr = trace(pos_c, target_c);
        if (!wall_tr.all_solid && !wall_tr.start_solid) {
            bool stepped_up = false;
            if (wall_tr.fraction < 0.99f) {
                // Attempt 18u stair step-up before falling back to wall slide
                const Vec3 up_dest{pos_c.x, pos_c.y, pos_c.z + 18.0f};
                const auto up_tr = trace(pos_c, up_dest);
                if (!up_tr.all_solid && !up_tr.start_solid && up_tr.end_pos.z > pos_c.z + 0.5f) {
                    const Vec3 step_dest{up_tr.end_pos.x + step_x, up_tr.end_pos.y + step_y, up_tr.end_pos.z};
                    const auto step_tr = trace(up_tr.end_pos, step_dest);
                    if (!step_tr.all_solid && !step_tr.start_solid && step_tr.fraction > wall_tr.fraction + 0.05f) {
                        const Vec3 down_dest{step_tr.end_pos.x, step_tr.end_pos.y, step_tr.end_pos.z - 20.0f};
                        const auto down_tr = trace(step_tr.end_pos, down_dest);
                        if (!down_tr.all_solid && !down_tr.start_solid && down_tr.fraction < 1.0f && down_tr.plane_normal.z >= 0.7f) {
                            pos_c = down_tr.end_pos;
                            stepped_up = true;
                        }
                    }
                }
            }
            if (!stepped_up) {
                pos_c = wall_tr.end_pos;
                if (wall_tr.fraction < 0.99f) {
                    const f32 rem = 1.0f - wall_tr.fraction;
                    f32 rx = step_x * rem;
                    f32 ry = step_y * rem;
                    const f32 dn = rx * wall_tr.plane_normal.x + ry * wall_tr.plane_normal.y;
                    if (dn < 0.0f) {
                        rx -= wall_tr.plane_normal.x * dn;
                        ry -= wall_tr.plane_normal.y * dn;
                    }
                    if (rx * rx + ry * ry > 1e-4f) {
                        const auto slide_tr = trace(pos_c, {pos_c.x + rx, pos_c.y + ry, pos_c.z});
                        if (!slide_tr.all_solid && !slide_tr.start_solid) {
                            pos_c = slide_tr.end_pos;
                        }
                    }
                }
            }
        }
    }
    // Floor gravity clamp so ground NPCs do not float off ledges
    const f32 drop = std::max(18.0f, 320.0f * frame.dt);
    const auto down = [&](Vec3 from) { return trace(from, {from.x, from.y, from.z - drop}); };
    auto floor_tr = down(pos_c);
    const bool leaves_floor = floor_tr.fraction >= 1.0f && down(start_c).fraction < 1.0f; // `SV_movestep` stays on the edge
    if (leaves_floor || npc_runs_into_player(npc, {pos_c.x, pos_c.y, floor_tr.end_pos.z - half_h}, frame)) {
        pos_c = start_c;
        floor_tr = down(pos_c);
    }
    if (!floor_tr.all_solid && !floor_tr.start_solid) {
        pos_c = floor_tr.end_pos;
    }
    const Vec3 origin{pos_c.x, pos_c.y, pos_c.z - half_h};
    if (!npc_runs_into_player(npc, origin, frame)) place(origin);
}

// Walks to the place a scripted sequence asks for, then plays the sequence.
void WorldSimulation::step_npc_script_move(NpcEntity& npc, const StepFrame& frame) {
    const f32 sdx = npc.script_move_target.x - npc.origin_goldsrc.x;
    const f32 sdy = npc.script_move_target.y - npc.origin_goldsrc.y;
    const f32 sdist = std::sqrt(sdx * sdx + sdy * sdy);
    const Vec3 mark{npc.script_move_target.x, npc.script_move_target.y, npc.origin_goldsrc.z};
    if (sdist <= 2.0f && !npc_runs_into_player(npc, mark, frame)) {
        npc.origin_goldsrc = mark;
        if (npc.has_script_target_yaw) {
            npc.yaw_radians = npc.script_target_yaw;
        }
        play_npc_script(npc, npc.pending_play_sequence, 0);
    } else {
        const Vec3 before_pos = npc.origin_goldsrc;
        npc.yaw_radians = std::atan2(sdy, sdx);
        npc.state = NpcState::Chase;
        npc.active_sequence_name.clear();
        const f32 step_dist = std::min(npc.script_move_speed * frame.dt, sdist);
        if (step_dist > 0.0f) {
            move_npc_clamped(npc, (sdx / sdist) * step_dist, (sdy / sdist) * step_dist, frame);
            npc.moving = true;
        }
        const f32 moved_sq = (npc.origin_goldsrc.x - before_pos.x) * (npc.origin_goldsrc.x - before_pos.x) +
                             (npc.origin_goldsrc.y - before_pos.y) * (npc.origin_goldsrc.y - before_pos.y);
        if (moved_sq < 0.25f * frame.dt * frame.dt * 60.0f) {
            npc.script_stuck_timer += frame.dt;
            // Only the player may keep an actor from its mark
            if (npc.script_stuck_timer >= 1.5f && !npc_runs_into_player(npc, npc.script_move_target, frame)) {
                npc.origin_goldsrc = npc.script_move_target;
                npc.script_stuck_timer = 0.0f;
            }
        } else {
            npc.script_stuck_timer = 0.0f;
        }
    }
}

// Step NPCs / Monsters (AI aggro, chase, melee/ranged attack)
void WorldSimulation::step_npcs(const StepFrame& frame) {
    const bool has_col = (frame.collision != nullptr && frame.collision->valid());
    for (auto& npc : npcs_) {
        npc.anim_time += frame.dt;
        if (npc.playing_script) {
            npc.sequence_time += frame.dt;
        }
        if (!npc.alive) {
            npc.state = NpcState::Dead;
            continue;
        }
        if (!npc.visible && npc.script_index < 0) {
            continue;
        }
        if (npc.attack_cooldown > 0.0f) {
            npc.attack_cooldown = std::max(0.0f, npc.attack_cooldown - frame.dt);
        }
        const f32 dx = frame.player_origin_goldsrc.x - npc.origin_goldsrc.x;
        const f32 dy = frame.player_origin_goldsrc.y - npc.origin_goldsrc.y;
        const f32 dz = frame.player_origin_goldsrc.z - (npc.origin_goldsrc.z + npc.height * 0.5f);
        const f32 dist_xy = std::sqrt(dx * dx + dy * dy);
        const f32 dist3d = std::sqrt(dx * dx + dy * dy + dz * dz);
        bool moved_this_frame = false;
        npc.moving = false;

        if (npc.playing_script && npc.sequence_time >= 15.0f) {
            finish_npc_script(npc, 0);
            continue;
        }
        if (npc.has_script_move_target) {
            step_npc_script_move(npc, frame);
            continue;
        }
        if (npc.playing_script) {
            npc.state = NpcState::Idle; // The script comes before everything else the NPC wants
            continue;
        }

        if (npc.faction == NpcFaction::Hostile && dist3d <= npc.aggro_range) {
            if (dist_xy > 1.0f) {
                npc.yaw_radians = std::atan2(dy, dx);
            }
            bool has_los = true;
            if (dist3d <= npc.attack_range && has_col) {
                const Vec3 npc_eye{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.75f};
                const auto los_tr = frame.collision->trace_hull_ignoring(npc_eye, frame.player_origin_goldsrc, 0u, npc_solid_id(npc));
                has_los = (!los_tr.all_solid && !los_tr.start_solid && los_tr.fraction >= 0.999f);
            }
            if (dist3d <= npc.attack_range && has_los) {
                npc.state = NpcState::Attack;
                if (npc.attack_cooldown <= 0.0f) {
                    npc.attack_cooldown = 1.15f;
                    damage_events_.push_back({npc.attack_damage, false});
                    sound_events_.push_back({
                        npc.sound_attack.empty() ? "player/pl_pain2.wav" : npc.sound_attack,
                        physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc),
                        0.85f, 1.0f, true
                    });
                }
            } else if (npc.move_speed > 0.0f && dist_xy > npc.radius + 22.0f) {
                npc.state = NpcState::Chase;
                const f32 step_dist = std::min(npc.move_speed * frame.dt, dist_xy - (npc.radius + 20.0f));
                if (step_dist > 0.0f) {
                    move_npc_clamped(npc, (dx / dist_xy) * step_dist, (dy / dist_xy) * step_dist, frame);
                    moved_this_frame = true;
                    npc.moving = true;
                }
            } else {
                npc.state = NpcState::Idle;
            }
        } else if (npc.faction == NpcFaction::Friendly) {
            if (npc.following && dist_xy > 4.0f) {
                npc.yaw_radians = std::atan2(dy, dx);
                if (npc.move_speed > 0.0f && dist_xy > 72.0f && dist_xy < 640.0f) {
                    npc.state = NpcState::Chase;
                    const f32 step_dist = std::min(npc.move_speed * frame.dt, dist_xy - 64.0f);
                    if (step_dist > 0.0f) {
                        move_npc_clamped(npc, (dx / dist_xy) * step_dist, (dy / dist_xy) * step_dist, frame);
                        moved_this_frame = true;
                    }
                } else {
                    npc.state = NpcState::Idle;
                }
            } else {
                npc.state = NpcState::Idle;
                if (!npc.playing_script && npc.active_sequence_name.empty() &&
                    npc.classname != "monster_sitting_scientist" &&
                    dist3d <= 256.0f && dist_xy > 4.0f) {
                    npc.yaw_radians = std::atan2(dy, dx);
                }
            }
        } else {
            npc.state = NpcState::Idle;
        }
        // NPCs that sit or pose stay where the map puts them, like in `ground_entities`
        const bool stands = !npc.invulnerable && npc.active_sequence_name.empty() && npc.classname != "monster_sitting_scientist";
        if (has_col && !moved_this_frame && npc.move_speed > 0.0f && stands) {
            move_npc_clamped(npc, 0.0f, 0.0f, frame);
        }
    }
}

} // namespace gsr::world
