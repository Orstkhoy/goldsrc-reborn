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
bool WorldSimulation::npc_runs_into_player(const NpcEntity& npc, Vec3 origin, const NpcFrame& f) {
    const f32 r = npc_solid_radius(npc);
    const f32 h = npc_solid_height(npc);
    const auto touches = [&](Vec3 at) {
        return at.x - r < f.player_max.x && at.x + r > f.player_min.x && at.y - r < f.player_max.y && at.y + r > f.player_min.y &&
               at.z < f.player_max.z && at.z + h > f.player_min.z;
    };
    if (!touches(origin)) return false;
    if (!touches(npc.origin_goldsrc)) return true;
    const auto distance_sq = [&](Vec3 at) {
        const f32 dx = at.x - f.player.x;
        const f32 dy = at.y - f.player.y;
        return dx * dx + dy * dy;
    };
    return distance_sq(origin) < distance_sq(npc.origin_goldsrc);
}

// Walks a character, up stairs and along walls, and keeps it on the floor. It stops in front of the player.
void WorldSimulation::move_npc(NpcEntity& npc, f32 step_x, f32 step_y, const NpcFrame& f) {
    const Vec3 before = npc.origin_goldsrc;
    if (f.collision == nullptr) {
        (void)place_npc(npc, {before.x + step_x, before.y + step_y, before.z});
        return;
    }
    const u32 hull = npc_hull(npc);
    const f32 half_h = npc_hull_half_height(hull);
    // The character is in the list of solid boxes itself, so without this it would stand in its own way.
    const auto trace = [&](Vec3 from, Vec3 to) {
        return f.collision->trace_hull_ignoring(from, to, hull, npc_solid_id(npc));
    };
    const Vec3 start_c{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + half_h};
    Vec3 pos_c = start_c;
    if (step_x * step_x + step_y * step_y > 1e-6f) {
        const Vec3 target_c{pos_c.x + step_x, pos_c.y + step_y, pos_c.z};
        const auto wall_tr = trace(pos_c, target_c);
        if (!wall_tr.all_solid && !wall_tr.start_solid) {
            if (wall_tr.fraction < 1.0f) open_door_for_npc(npc, wall_tr.hit_entity_id);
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
    const f32 drop = std::max(18.0f, 320.0f * f.dt);
    const auto down = [&](Vec3 from) { return trace(from, {from.x, from.y, from.z - drop}); };
    auto floor_tr = down(pos_c);
    // `SV_movestep` stays on the edge. A monster clip below is as good as a floor.
    const bool on_clip = npc.hits_monsterclip && find_monster_clip(npc, {pos_c.x, pos_c.y, floor_tr.end_pos.z - half_h}) != nullptr;
    const bool leaves_floor = floor_tr.fraction >= 1.0f && !on_clip && down(start_c).fraction < 1.0f;
    if (leaves_floor || npc_runs_into_player(npc, {pos_c.x, pos_c.y, floor_tr.end_pos.z - half_h}, f)) {
        pos_c = start_c;
        floor_tr = down(pos_c);
    }
    if (!floor_tr.all_solid && !floor_tr.start_solid) {
        pos_c = floor_tr.end_pos;
    }
    const Vec3 origin{pos_c.x, pos_c.y, pos_c.z - half_h};
    if (!npc_runs_into_player(npc, origin, f)) (void)place_npc(npc, origin);
}

// One step through air or water, along walls. It stops in front of the player too.
void WorldSimulation::fly_npc(NpcEntity& npc, Vec3 delta, const NpcFrame& f) {
    const Vec3 before = npc.origin_goldsrc;
    if (f.collision == nullptr) {
        (void)place_npc(npc, math::add(before, delta));
        return;
    }
    const u32 hull = npc.radius > 32.0f ? 2u : (npc.height <= 12.0f ? 0u : (npc.height <= 40.0f ? 3u : 1u));
    const f32 half_h = (hull == 0u || hull == 2u) ? npc.height * 0.5f : (hull == 3u ? 18.0f : 36.0f);
    Vec3 at{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + half_h};
    for (int i = 0; i < 2; ++i) {
        const auto tr = f.collision->trace_hull_ignoring(at, math::add(at, delta), hull, npc_solid_id(npc.id));
        if (tr.start_solid || tr.all_solid) break;
        at = tr.end_pos;
        if (tr.fraction >= 1.0f) break;
        delta = scaled(delta, 1.0f - tr.fraction);
        delta = math::sub(delta, scaled(tr.plane_normal, math::dot(delta, tr.plane_normal)));
    }
    const Vec3 origin{at.x, at.y, at.z - half_h};
    if (!npc_runs_into_player(npc, origin, f)) (void)place_npc(npc, origin);
}

const WorldSimulation::MonsterClip* WorldSimulation::find_monster_clip(const NpcEntity& npc, Vec3 feet) const noexcept {
    const Vec3 mins{feet.x - npc.radius, feet.y - npc.radius, feet.z};
    const Vec3 maxs{feet.x + npc.radius, feet.y + npc.radius, feet.z + npc.height};
    const auto found = std::find_if(monster_clips_.begin(), monster_clips_.end(), [&](const MonsterClip& clip) {
        return !clip.killed && aabb_overlaps(mins, maxs, clip.box.mins_goldsrc, clip.box.maxs_goldsrc);
    });
    return found != monster_clips_.end() ? &*found : nullptr;
}

// Moves an NPC unless a monster clip is in its way. One that lies below it carries it. Returns whether it moved.
bool WorldSimulation::place_npc(NpcEntity& npc, Vec3 feet) const noexcept {
    const Vec3 before = npc.origin_goldsrc;
    if (npc.hits_monsterclip && find_monster_clip(npc, before) == nullptr) { // Who is inside one already may get out
        if (const auto* clip = find_monster_clip(npc, feet); clip != nullptr) {
            feet.z = clip->box.maxs_goldsrc.z + 0.05f;
            if (feet.z > before.z + 1.0f || find_monster_clip(npc, feet) != nullptr) return false;
        }
    }
    npc.origin_goldsrc = feet;
    return true;
}

// Returns false if the NPC is in no script.
bool WorldSimulation::step_npc_script(NpcEntity& npc, const NpcFrame& f) {
    if (npc.playing_script) {
        if (npc.sequence_time >= 15.0f) finish_npc_script(npc, 0);
        else npc.state = NpcState::Idle; // The script comes before everything else the NPC wants
        return true;
    }
    if (!npc.has_script_move_target) return false;
    const f32 dx = npc.script_move_target.x - npc.origin_goldsrc.x;
    const f32 dy = npc.script_move_target.y - npc.origin_goldsrc.y;
    const f32 dist = std::sqrt(dx * dx + dy * dy);
    const Vec3 mark{npc.script_move_target.x, npc.script_move_target.y, npc.origin_goldsrc.z};
    if (dist <= 2.0f && !npc_runs_into_player(npc, mark, f)) {
        npc.origin_goldsrc = mark;
        if (npc.has_script_target_yaw) npc.yaw_radians = npc.script_target_yaw;
        play_npc_script(npc, npc.pending_play_sequence, 0);
        return true;
    }
    const Vec3 before = npc.origin_goldsrc;
    npc.yaw_radians = std::atan2(dy, dx);
    npc.state = NpcState::Chase;
    npc.running = npc.script_move_speed > (npc.run_pace > 0.0f ? 0.5f * (npc.walk_pace + npc.run_pace) : 149.0f);
    npc.active_sequence_name.clear();
    npc.moving = true;
    const f32 step = std::min(npc.script_move_speed * f.dt, dist) / std::max(dist, 0.001f);
    if (npc.airborne) fly_npc(npc, scaled(math::sub(npc.script_move_target, npc.origin_goldsrc), step), f);
    else walk_npc(npc, npc.script_move_target, dist * step, f);

    const f32 mx = npc.origin_goldsrc.x - before.x, my = npc.origin_goldsrc.y - before.y;
    const bool stuck = mx * mx + my * my < 15.0f * f.dt * f.dt;
    npc.script_stuck_timer = stuck ? npc.script_stuck_timer + f.dt : 0.0f;
    // Only the player may keep an actor from its mark
    if (npc.script_stuck_timer >= 1.5f && !npc_runs_into_player(npc, npc.script_move_target, f)) {
        npc.origin_goldsrc = npc.script_move_target;
        npc.script_stuck_timer = 0.0f;
    }
    return true;
}

void WorldSimulation::set_npc_pace(i32 npc_id, f32 walk, f32 run) noexcept {
    for (auto& npc : npcs_) {
        if (npc.id != npc_id) continue;
        npc.walk_pace = walk;
        npc.run_pace = run;
    }
}

// Every NPC takes its turn.
void WorldSimulation::step_npcs(const NpcFrame& f) {
    npc_clock_ += f.dt;
    step_noises(f);
    step_walk_nodes(f);
    soldier_talk_wait_ = std::max(0.0f, soldier_talk_wait_ - f.dt);
    soldier_grenade_wait_ = std::max(0.0f, soldier_grenade_wait_ - f.dt);
    for (auto& npc : npcs_) npc.held = false;
    for (auto& npc : npcs_) { // First, because the others must know whether they are held
        if (npc.kind == NpcKind::Barnacle && npc.alive && npc.visible) step_barnacle(npc, f);
    }
    for (auto& npc : npcs_) {
        npc.anim_time += f.dt;
        if (npc.playing_script) npc.sequence_time += f.dt;
        if (!npc.alive) {
            npc.state = NpcState::Dead;
            if (npc.kind == NpcKind::Nihilanth) step_dying_nihilanth(npc, f);
            if (is_aircraft(npc)) step_crash(npc, f);
            continue;
        }
        if (!npc.visible && npc.script_index < 0) continue;
        npc.attack_cooldown = std::max(0.0f, npc.attack_cooldown - f.dt);
        npc.moving = false;
        npc.strafes = 0;
        if (npc.held) {
            npc.state = NpcState::Idle;
            continue;
        }
        if (npc.on_rope) {
            step_rope(npc, f);
            continue;
        }
        if (step_npc_script(npc, f)) continue;
        switch (npc.kind) {
            case NpcKind::Tripmine: step_tripmine(npc, f); continue;
            case NpcKind::Leech: step_leech(npc, f); continue;
            case NpcKind::Controller: step_controller(npc, f); continue;
            case NpcKind::Barnacle: continue;
            case NpcKind::Tentacle: step_tentacle(npc, f); animate_tentacle(npc, f.dt); continue;
            case NpcKind::BigMomma: step_big_momma(npc, f); continue;
            case NpcKind::Nihilanth: step_nihilanth(npc, f); continue;
            case NpcKind::Apache: step_apache(npc, f); continue;
            case NpcKind::Osprey: step_osprey(npc, f); continue;
            case NpcKind::Bird: step_bird(npc, f); continue;
            case NpcKind::Turret:
            case NpcKind::Walker: break;
        }
        if (npc.is_soldier) step_soldier(npc, f);
        else if (npc.faction == NpcFaction::Hostile) step_npc_combat(npc, f);
        else step_npc_friend(npc, f);
        // NPCs that sit or pose stay where the map puts them, like in `ground_entities`
        const bool stands = !npc.invulnerable && !npc.airborne && npc.move_speed > 0.0f &&
                            npc.active_sequence_name.empty() && npc.classname != "monster_sitting_scientist";
        if (f.collision != nullptr && !npc.moving && stands) move_npc(npc, 0.0f, 0.0f, f);
    }
    step_npc_shots(f);
    dangers_.clear();
}

} // namespace gsr::world
