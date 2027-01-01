#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <optional>
#include <span>
#include <sstream>
#include <utility>

namespace gsr::world {

using namespace sim_detail;

std::vector<physics::DynamicSolidBox> WorldSimulation::collect_solid_boxes() const {
    std::vector<physics::DynamicSolidBox> out;
    out.reserve(entities_.size());
    for (const auto& ent : entities_) {
        if (!ent.solid || ent.killed) continue;
        const Vec3 ofs = current_offset_goldsrc(ent);
        const Vec3 hull_ofs{
            ent.pivot_goldsrc.x + ofs.x,
            ent.pivot_goldsrc.y + ofs.y,
            ent.pivot_goldsrc.z + ofs.z
        };
        const bool yaw_child = is_yaw_parented_child(ent);
        const Vec3 hull_pivot = (ent.kind == BrushEntityKind::TrackTrain || ent.kind == BrushEntityKind::Vehicle)
            ? Vec3{
                  ent.ref_point.x - ent.pivot_goldsrc.x,
                  ent.ref_point.y - ent.pivot_goldsrc.y,
                  ent.ref_point.z - ent.pivot_goldsrc.z
              }
            : (yaw_child
                ? Vec3{
                      ent.parent_pivot_goldsrc.x - ent.pivot_goldsrc.x,
                      ent.parent_pivot_goldsrc.y - ent.pivot_goldsrc.y,
                      ent.parent_pivot_goldsrc.z - ent.pivot_goldsrc.z
                  }
                : Vec3{0.0f, 0.0f, 0.0f});
        Vec3 box_mins{ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z};
        Vec3 box_maxs{ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z};
        f32 box_yaw = 0.0f;
        u8 turn_axis = 2;
        if (is_turned_train(ent)) {
            box_yaw = ent.cur_yaw_radians;
            rotate_aabb_xy(ent.base_mins_goldsrc, ent.base_maxs_goldsrc, ent.ref_point, box_yaw, ofs, box_mins, box_maxs);
        } else if (yaw_child) {
            box_yaw = ent.cur_yaw_radians;
            rotate_aabb_xy(ent.base_mins_goldsrc, ent.base_maxs_goldsrc, ent.parent_pivot_goldsrc, box_yaw, ofs, box_mins, box_maxs);
        } else if (has_axis_rotation(ent) && std::abs(ent.rot_axis.z) > 0.5f) {
            const f32 rot_yaw = mover_rotation_deg(ent, ent.progress) * math::kPi / 180.0f;
            if (std::abs(rot_yaw) > 1e-4f) {
                box_yaw = rot_yaw;
                const f32 c = std::cos(box_yaw);
                const f32 s = std::sin(box_yaw);
                const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.pivot_goldsrc.x, ent.base_maxs_goldsrc.x - ent.pivot_goldsrc.x};
                const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.pivot_goldsrc.y, ent.base_maxs_goldsrc.y - ent.pivot_goldsrc.y};
                f32 mn_x = 1e9f, mn_y = 1e9f, mx_x = -1e9f, mx_y = -1e9f;
                for (f32 rx : xs) {
                    for (f32 ry : ys) {
                        const f32 wx = ent.pivot_goldsrc.x + rx * c - ry * s + ofs.x;
                        const f32 wy = ent.pivot_goldsrc.y + rx * s + ry * c + ofs.y;
                        mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                        mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
                    }
                }
                box_mins.x = mn_x; box_maxs.x = mx_x;
                box_mins.y = mn_y; box_maxs.y = mx_y;
            }
        } else if (has_axis_rotation(ent) &&
                   (std::abs(ent.rot_axis.x) > 0.5f || std::abs(ent.rot_axis.y) > 0.5f)) {
            const f32 ang = mover_rotation_deg(ent, ent.progress) * math::kPi / 180.0f;
            if (std::abs(ang) > 1e-4f) {
                const f32 c = std::cos(ang);
                const f32 s = std::sin(ang);
                const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.pivot_goldsrc.x, ent.base_maxs_goldsrc.x - ent.pivot_goldsrc.x};
                const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.pivot_goldsrc.y, ent.base_maxs_goldsrc.y - ent.pivot_goldsrc.y};
                const f32 zs[2] = {ent.base_mins_goldsrc.z - ent.pivot_goldsrc.z, ent.base_maxs_goldsrc.z - ent.pivot_goldsrc.z};
                f32 mn_x = 1e9f, mn_y = 1e9f, mn_z = 1e9f;
                f32 mx_x = -1e9f, mx_y = -1e9f, mx_z = -1e9f;
                const bool rot_x = std::abs(ent.rot_axis.x) > 0.5f;
                box_yaw = ang;
                turn_axis = rot_x ? 0 : 1;
                for (f32 rx : xs) {
                    for (f32 ry : ys) {
                        for (f32 rz : zs) {
                            f32 nx = rx, ny = ry, nz = rz;
                            if (rot_x) {
                                ny = ry * c - rz * s;
                                nz = ry * s + rz * c;
                            } else {
                                nx = rx * c + rz * s;
                                nz = -rx * s + rz * c;
                            }
                            const f32 wx = ent.pivot_goldsrc.x + nx + ofs.x;
                            const f32 wy = ent.pivot_goldsrc.y + ny + ofs.y;
                            const f32 wz = ent.pivot_goldsrc.z + nz + ofs.z;
                            mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                            mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
                            mn_z = std::min(mn_z, wz); mx_z = std::max(mx_z, wz);
                        }
                    }
                }
                box_mins = {mn_x, mn_y, mn_z};
                box_maxs = {mx_x, mx_y, mx_z};
            }
        }
        u8 nav_flags = physics::NavSolidFlags::kStatic;
        if (ent.kind == BrushEntityKind::Door ||
            ent.kind == BrushEntityKind::DoorRotating ||
            ent.kind == BrushEntityKind::MomentaryDoor) {
            nav_flags = physics::NavSolidFlags::kDoor;
        } else if (ent.kind == BrushEntityKind::Breakable) {
            const bool trigger_only = (ent.spawnflags & 1) != 0;
            nav_flags = (ent.unbreakable || trigger_only)
                ? physics::NavSolidFlags::kStatic
                : physics::NavSolidFlags::kBreakable;
        } else if (ent.kind == BrushEntityKind::Platform ||
                   (ent.kind == BrushEntityKind::MomentaryRotButton && ((ent.spawnflags & 1) != 0 || ent.momentary_driven)) ||
                   ent.kind == BrushEntityKind::Train ||
                   ent.kind == BrushEntityKind::TrackTrain ||
                   ent.kind == BrushEntityKind::Vehicle ||
                   ent.kind == BrushEntityKind::TrackChange) {
            nav_flags = physics::NavSolidFlags::kPlatform;
        }
        out.push_back(physics::DynamicSolidBox{
            box_mins,
            box_maxs,
            ent.id,
            ent.submodel_index,
            hull_ofs,
            hull_pivot,
            box_yaw,
            nav_flags,
            turn_axis
        });
    }
    // Solid GoldSrc hulls for alive/visible NPCs so players cannot walk through scientists/Barney
    for (const auto& npc : npcs_) {
        if (!npc.alive || !npc.visible || !npc.solid) continue;
        const f32 r = npc_solid_radius(npc);
        const f32 h = npc_solid_height(npc);
        out.push_back(physics::DynamicSolidBox{
            {npc.origin_goldsrc.x - r, npc.origin_goldsrc.y - r, npc.origin_goldsrc.z},
            {npc.origin_goldsrc.x + r, npc.origin_goldsrc.y + r, npc.origin_goldsrc.z + h},
            npc_solid_id(npc),
            0u,
            {0.0f, 0.0f, 0.0f},
            {0.0f, 0.0f, 0.0f},
            0.0f,
            physics::NavSolidFlags::kDefault
        });
    }
    return out;
}

std::vector<DirtyVertexSlice> WorldSimulation::take_dirty_vertex_slices() {
    std::vector<DirtyVertexSlice> out;
    out.swap(dirty_slices_);
    return out;
}

std::vector<WorldSoundEvent> WorldSimulation::take_sound_events() {
    std::vector<WorldSoundEvent> out;
    out.swap(sound_events_);
    return out;
}

std::vector<SentenceEvent> WorldSimulation::take_sentence_events() {
    std::vector<SentenceEvent> out;
    out.swap(sentence_events_);
    return out;
}

std::vector<TeleportEvent> WorldSimulation::take_teleport_events() {
    std::vector<TeleportEvent> out;
    out.swap(teleport_events_);
    return out;
}

u32 WorldSimulation::pickup_count() const noexcept {
    return static_cast<u32>(std::count_if(pickups_.begin(), pickups_.end(), [](const PickupItem& pk) { return !pk.in_crate; }));
}

std::vector<PickupEvent> WorldSimulation::take_pickup_events() {
    std::vector<PickupEvent> out;
    out.swap(pickup_events_);
    return out;
}

std::vector<DamageEvent> WorldSimulation::take_damage_events() {
    std::vector<DamageEvent> out;
    out.swap(damage_events_);
    return out;
}

std::optional<std::pair<Vec3, f32>> WorldSimulation::check_teleport_overlap(
    Vec3 pos_g, f32 half_xy, f32 half_z
) const {
    const Vec3 p_min{pos_g.x - half_xy, pos_g.y - half_xy, pos_g.z - half_z};
    const Vec3 p_max{pos_g.x + half_xy, pos_g.y + half_xy, pos_g.z + half_z};
    for (const auto& ent : entities_) {
        if (ent.killed || ent.kind != BrushEntityKind::TriggerTeleport || ent.target.empty()) continue;
        if (!is_master_triggered(ent.master)) continue;
        const Vec3 ofs = current_offset_goldsrc(ent);
        const Vec3 emin{ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z};
        const Vec3 emax{ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z};
        if (p_max.x >= emin.x && p_min.x <= emax.x &&
            p_max.y >= emin.y && p_min.y <= emax.y &&
            p_max.z >= emin.z && p_min.z <= emax.z) {
            for (const auto& dest : teleport_dests_) {
                if (dest.targetname == ent.target) {
                    return std::make_pair(
                        Vec3{dest.origin_goldsrc.x, dest.origin_goldsrc.y, dest.origin_goldsrc.z + 36.0f},
                        dest.yaw_radians
                    );
                }
            }
        }
    }
    return std::nullopt;
}

std::vector<SubmodelTexFrameEvent> WorldSimulation::take_submodel_tex_frame_events() {
    std::vector<SubmodelTexFrameEvent> out;
    out.swap(submodel_tex_frame_events_);
    return out;
}

std::vector<SpriteToggleEvent> WorldSimulation::take_sprite_toggle_events() {
    std::vector<SpriteToggleEvent> out;
    out.swap(sprite_toggle_events_);
    return out;
}

u8 WorldSimulation::entity_tex_frame_by_targetname(std::string_view targetname) const noexcept {
    const std::string t_low = to_lower(targetname);
    for (const auto& e : entities_) {
        if (!e.killed && e.targetname == t_low) {
            return e.tex_frame;
        }
    }
    return 0u;
}

bool WorldSimulation::sprite_active_by_targetname(std::string_view targetname) const noexcept {
    const std::string t_low = to_lower(targetname);
    for (const auto& ts : toggle_sprites_) {
        if (!ts.killed && ts.targetname == t_low) {
            return ts.active;
        }
    }
    return false;
}

std::vector<PlayerPushEvent> WorldSimulation::take_push_events() {
    std::vector<PlayerPushEvent> out;
    out.swap(push_events_);
    return out;
}

std::vector<WorldFxEvent> WorldSimulation::take_fx_events() {
    std::vector<WorldFxEvent> out;
    out.swap(fx_events_);
    return out;
}

bool WorldSimulation::take_weapon_strip_event() {
    const bool was = weapon_strip_pending_;
    weapon_strip_pending_ = false;
    return was;
}

void WorldSimulation::set_global_state(std::string_view name, int state) {
    if (name.empty()) return;
    global_states_[to_lower(name)] = state;
}

ChangeLevelRequest WorldSimulation::take_changelevel_request() {
    ChangeLevelRequest out = std::move(pending_changelevel_);
    pending_changelevel_ = ChangeLevelRequest{};
    return out;
}

u32 WorldSimulation::intact_breakable_count() const noexcept {
    u32 count = 0;
    for (const auto& e : entities_) {
        if (e.kind == BrushEntityKind::Breakable && !e.broken) ++count;
    }
    return count;
}

MoverState WorldSimulation::entity_state_by_targetname(std::string_view targetname) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (ent.targetname == t) {
            return ent.state;
        }
    }
    return MoverState::Closed;
}

Vec3 WorldSimulation::entity_offset_by_targetname(std::string_view targetname) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (ent.targetname == t) {
            return current_offset_goldsrc(ent);
        }
    }
    return {0.0f, 0.0f, 0.0f};
}

Vec3 WorldSimulation::entity_frame_delta(i32 entity_id) const noexcept {
    if (entity_id <= 0) return {0.0f, 0.0f, 0.0f};
    for (const auto& ent : entities_) {
        if (ent.id == entity_id) {
            return ent.frame_delta;
        }
    }
    return {0.0f, 0.0f, 0.0f};
}

bool WorldSimulation::is_entity_moving(i32 entity_id) const noexcept {
    if (entity_id <= 0) return false;
    for (const auto& ent : entities_) {
        if (ent.id == entity_id) {
            const f32 d2 = ent.frame_delta.x * ent.frame_delta.x +
                           ent.frame_delta.y * ent.frame_delta.y +
                           ent.frame_delta.z * ent.frame_delta.z;
            return ent.moving ||
                   ent.state == MoverState::Opening ||
                   ent.state == MoverState::Closing ||
                   std::abs(ent.frame_yaw_delta) > 1e-6f ||
                   d2 > 1e-6f;
        }
    }
    return false;
}

WorldSimulation::ActorVolumeEffects WorldSimulation::query_actor_volume_effects(
    Vec3 pos_g,
    f32 half_xy,
    f32 half_z
) const noexcept {
    ActorVolumeEffects out{};
    const Vec3 a_min{pos_g.x - half_xy, pos_g.y - half_xy, pos_g.z - half_z};
    const Vec3 a_max{pos_g.x + half_xy, pos_g.y + half_xy, pos_g.z + half_z};
    for (const auto& ent : entities_) {
        if (ent.killed || ent.broken) continue;
        if (ent.kind != BrushEntityKind::TriggerHurt &&
            ent.kind != BrushEntityKind::Conveyor &&
            ent.kind != BrushEntityKind::TriggerPush) {
            continue;
        }
        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);
        if (ent.kind == BrushEntityKind::Conveyor) {
            // Conveyors push actors standing on top of or overlapping the belt surface
            if (a_min.x <= emax.x && a_max.x >= emin.x &&
                a_min.y <= emax.y && a_max.y >= emin.y &&
                a_min.z <= emax.z + 8.0f && a_max.z >= emin.z) {
                out.push_velocity_g = math::add(out.push_velocity_g, math::scale(ent.move_dir_goldsrc, belt_speed(ent)));
            }
            continue;
        }
        if (!aabb_overlaps(a_min, a_max, emin, emax)) {
            continue;
        }
        if (ent.kind == BrushEntityKind::TriggerHurt) {
            if (ent.active && (ent.spawnflags & 8) == 0 && is_master_triggered(ent.master) && ent.hurt_damage > 0.0f) {
                out.hurt_damage += ent.hurt_damage;
                out.hurt_hit = true;
            }
        } else if (ent.kind == BrushEntityKind::TriggerPush) {
            if (ent.active && !ent.fired_once) {
                out.push_velocity_g.x += ent.move_dir_goldsrc.x * ent.speed;
                out.push_velocity_g.y += ent.move_dir_goldsrc.y * ent.speed;
                out.push_velocity_g.z += ent.move_dir_goldsrc.z * ent.speed;
                if ((ent.spawnflags & 1) != 0) {
                    out.push_once_impulse = true;
                }
            }
        }
    }
    return out;
}

bool WorldSimulation::query_actor_ground_mover(
    Vec3 feet_g,
    f32 half_xy,
    i32& out_entity_id,
    Vec3& out_frame_delta_g,
    f32& out_top_z
) const noexcept {
    out_entity_id = -1;
    out_frame_delta_g = {};
    out_top_z = 0.0f;
    bool found = false;
    const f32 a_min_x = feet_g.x - half_xy;
    const f32 a_max_x = feet_g.x + half_xy;
    const f32 a_min_y = feet_g.y - half_xy;
    const f32 a_max_y = feet_g.y + half_xy;

    for (const auto& ent : entities_) {
        if (ent.killed || ent.broken || !ent.solid) continue;
        if (ent.kind != BrushEntityKind::Platform &&
            ent.kind != BrushEntityKind::Train &&
            ent.kind != BrushEntityKind::TrackTrain &&
            ent.kind != BrushEntityKind::Vehicle &&
            ent.kind != BrushEntityKind::Door) {
            continue;
        }
        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);
        if (a_min_x > emax.x || a_max_x < emin.x ||
            a_min_y > emax.y || a_max_y < emin.y) {
            continue;
        }
        const f32 below_tol = std::max(24.0f, std::abs(ent.frame_delta.z) + 12.0f);
        if (feet_g.z < emax.z - below_tol || feet_g.z > emax.z + 12.0f) {
            continue;
        }
        if (!found || emax.z > out_top_z) {
            found = true;
            out_entity_id = ent.id;
            out_frame_delta_g = ent.frame_delta;
            out_top_z = emax.z;
        }
    }
    return found;
}


f32 WorldSimulation::entity_yaw_by_targetname(std::string_view targetname) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (ent.targetname == t) {
            if (has_axis_rotation(ent) && std::abs(ent.rot_axis.z) > 0.5f) {
                return mover_rotation_deg(ent, ent.progress) * math::kPi / 180.0f;
            }
            return ent.cur_yaw_radians;
        }
    }
    return 0.0f;
}

f32 WorldSimulation::entity_yaw_delta(i32 entity_id) const noexcept {
    if (entity_id <= 0) return 0.0f;
    for (const auto& ent : entities_) {
        if (ent.id == entity_id) {
            return ent.frame_yaw_delta;
        }
    }
    return 0.0f;
}

Vec3 WorldSimulation::entity_world_pivot(i32 entity_id) const noexcept {
    if (entity_id <= 0) return {0.0f, 0.0f, 0.0f};
    for (const auto& ent : entities_) {
        if (ent.id == entity_id) {
            const Vec3 ofs = current_offset_goldsrc(ent);
            if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain || ent.kind == BrushEntityKind::Vehicle) {
                return {ent.ref_point.x + ofs.x, ent.ref_point.y + ofs.y, ent.ref_point.z + ofs.z};
            }
            return {ent.pivot_goldsrc.x + ofs.x, ent.pivot_goldsrc.y + ofs.y, ent.pivot_goldsrc.z + ofs.z};
        }
    }
    return {0.0f, 0.0f, 0.0f};
}

u32 WorldSimulation::alive_npc_count() const noexcept {
    u32 count = 0;
    for (const auto& npc : npcs_) {
        if (npc.alive) ++count;
    }
    return count;
}

i32 WorldSimulation::raycast_npc(
    Vec3 start_goldsrc,
    Vec3 end_goldsrc,
    f32& out_fraction,
    Vec3& out_hit_pos
) const noexcept {
    const NpcRaycastHit hit = raycast_npc_hitbox(start_goldsrc, end_goldsrc);
    if (hit.hit && hit.npc_id >= 0) {
        out_fraction = hit.fraction;
        out_hit_pos = hit.hit_pos_goldsrc;
        return hit.npc_id;
    }
    return -1;
}

bool WorldSimulation::damage_npc(i32 npc_id, f32 damage, i32 attacker) {
    if (damage <= 0.0f) return false;
    for (auto& npc : npcs_) {
        if (npc.id != npc_id || !npc.alive || !npc.visible || npc.invulnerable) continue;
        npc.ai_flags &= kNpcPrisoner; // Pain ends all waiting
        if (npc.kind == NpcKind::Turret && !npc.active) {
            if (npc.classname == "monster_sentry") npc.active = true;
            else damage *= 0.1f; // Folded into its armor
        }
        const bool looks = (npc.faction == NpcFaction::Hostile || npc.classname == "monster_barney") && npc.kind != NpcKind::Tentacle && (npc.ai_flags & kNpcPrisoner) == 0;
        if (looks && npc.enemy_id < 0) { // Hurt out of nowhere: goes and looks where the attacker is
            const auto other = std::find_if(npcs_.begin(), npcs_.end(), [&](const NpcEntity& n) { return n.id == attacker; });
            const bool by_player = attacker == kNpcEnemyPlayer && has_last_player_origin_ && npc.faction == NpcFaction::Hostile;
            if (by_player || (other != npcs_.end() && are_enemies(npc, *other))) {
                npc.enemy_id = attacker;
                npc.enemy_last_seen = by_player ? last_player_origin_goldsrc_ : npc_middle(*other);
                npc.enemy_memory = 6.0f;
            }
        }
        npc.soldier.was_hurt = true;
        brain_of(npc).hurt_at = npc_clock_;
        if (survive_boss_damage(npc, damage)) return true;
        npc.health -= damage;
        fire_npc_condition(npc, 2);
        if (npc.health <= npc.max_health * 0.5f) fire_npc_condition(npc, 3);
        if (npc.health <= 0.0f) {
            npc.health = 0.0f;
            npc.alive = false;
            npc.state = NpcState::Dead;
            npc.anim_time = 0.0f;
            release_npc_script(npc);
            if (npc.kind == NpcKind::Tripmine) explode_tripmine(npc);
            drop_weapons(npc);
            squad_loses(npc, attacker);
            if (is_aircraft(npc)) shoot_down(npc);
            if (const std::string name = to_lower(get_kv_str(npc.spawn_keys, "globalname")); !name.empty()) global_states_[name] = kGlobalDead;
            sound_events_.push_back({
                npc.sound_die.empty() ? "player/pl_pain2.wav" : npc.sound_die,
                physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc),
                0.9f, 1.0f, true
            });
            const std::string death_tgt = npc.target;
            const std::string death_ktgt = npc.killtarget;
            fire_npc_condition(npc, 4);
            if (!death_tgt.empty()) {
                fire_target(death_tgt);
            }
            if (!death_ktgt.empty()) {
                kill_target(death_ktgt);
            }
        } else {
            sound_events_.push_back({
                npc.sound_pain.empty() ? "player/pl_pain2.wav" : npc.sound_pain,
                physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc),
                0.8f, 1.0f, true
            });
        }
        return true;
    }
    return false;
}

void WorldSimulation::serialize_state(std::string& out) const {
    std::ostringstream oss;
    for (const auto& ent : entities_) {
        oss << "ent " << ent.id << ' '
            << static_cast<int>(ent.state) << ' '
            << ent.progress << ' '
            << (ent.broken ? 1 : 0) << ' '
            << (ent.solid ? 1 : 0) << ' '
            << (ent.moving ? 1 : 0) << ' '
            << ent.offset_g.x << ' ' << ent.offset_g.y << ' ' << ent.offset_g.z << ' '
            << ent.cur_yaw_radians << ' '
            << ent.next_node << ' '
            << ent.cur_speed << ' '
            << ent.wait_timer << ' '
            << ent.health << ' '
            << (ent.fired_once ? 1 : 0) << ' '
            << ent.charger_pool << ' '
            << (ent.killed ? 1 : 0) << ' '
            << (ent.active ? 1 : 0) << ' '
            << ent.cur_angle_deg << ' '
            << static_cast<int>(ent.tex_frame) << ' '
            << (ent.start_invisible ? 1 : 0) << '\n';
    }
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        const auto& pk = pickups_[i];
        oss << "pickup " << i << ' ' << pk.respawn_timer << ' ' << (pk.in_crate ? 1 : 0) << ' ' << pk.cans_left << ' '
            << pk.origin_goldsrc.x << ' ' << pk.origin_goldsrc.y << ' ' << pk.origin_goldsrc.z << '\n';
    }
    for (std::size_t i = 0; i < npcs_.size(); ++i) {
        const auto& npc = npcs_[i];
        oss << "npc " << i << ' '
            << (npc.alive ? 1 : 0) << ' '
            << static_cast<int>(npc.state) << ' '
            << npc.health << ' '
            << npc.origin_goldsrc.x << ' ' << npc.origin_goldsrc.y << ' ' << npc.origin_goldsrc.z << ' '
            << npc.yaw_radians << ' '
            << (npc.following ? 1 : 0) << '\n';
        oss << "npcscript " << i << ' '
            << (npc.visible ? 1 : 0) << ' '
            << (npc.playing_script ? 1 : 0) << ' '
            << npc.sequence_time << ' '
            << (npc.has_script_move_target ? 1 : 0) << ' '
            << npc.script_move_target.x << ' ' << npc.script_move_target.y << ' ' << npc.script_move_target.z << ' '
            << npc.script_move_speed << ' '
            << (npc.has_script_target_yaw ? 1 : 0) << ' '
            << npc.script_target_yaw << ' '
            << npc.script_stuck_timer << ' '
            << std::quoted(npc.active_sequence_name) << ' '
            << std::quoted(npc.script_finish_target) << ' '
            << std::quoted(npc.pending_play_sequence) << '\n';
    }
    for (std::size_t i = 0; i < trigger_relays_.size(); ++i) {
        oss << "relay " << i << ' ' << (trigger_relays_[i].fired ? 1 : 0) << '\n';
    }
    for (std::size_t i = 0; i < path_nodes_.size(); ++i) {
        const auto& pn = path_nodes_[i];
        oss << "pathnode " << i << ' '
            << (pn.use_altpath ? 1 : 0) << ' '
            << (pn.fired_once ? 1 : 0) << ' '
            << pn.spawnflags << '\n';
    }
    for (const auto& [gname, gval] : global_states_) {
        if (!gname.empty()) {
            oss << "global " << gname << ' ' << gval << '\n';
        }
    }
    for (std::size_t i = 0; i < trigger_counters_.size(); ++i) {
        const auto& tc = trigger_counters_[i];
        oss << "counter " << i << ' ' << tc.current_count << ' ' << (tc.fired ? 1 : 0) << '\n';
    }
    for (std::size_t i = 0; i < multisources_.size(); ++i) {
        const auto& ms = multisources_[i];
        oss << "ms " << i << ' ' << ms.active_count << ' ' << (ms.active ? 1 : 0)
            << ' ' << (ms.killed ? 1 : 0) << ' ' << ms.active_callers.size();
        for (const auto& ck : ms.active_callers) {
            oss << ' ' << std::quoted(ck);
        }
        oss << '\n';
    }
    for (std::size_t i = 0; i < auto_triggers_.size(); ++i) {
        oss << "auto " << i << ' ' << (auto_triggers_[i].removed ? 1 : 0) << '\n';
    }
    serialize_switches(oss);
    serialize_scripts(oss);
    serialize_npc_ai(oss);
    serialize_dropped_weapons(oss);
    serialize_cameras(oss);
    for (const auto& pf : pending_fires_) {
        if (!pf.target.empty() || !pf.killtarget.empty()) {
            oss << "pfire " << std::quoted(pf.target) << ' ' << pf.timer << ' ' << pf.trigger_state
                << ' ' << std::quoted(pf.caller_key) << ' ' << std::quoted(pf.killtarget) << '\n';
        }
    }
    oss << "suit " << (player_has_suit_ ? 1 : 0) << '\n';
    out += oss.str();
}

void WorldSimulation::deserialize_state(std::string_view data) {
    pending_fires_.clear();
    npc_shots_.clear();
    noises_.clear();
    forget_brains();
    dangers_.clear();
    for (auto& clip : monster_clips_) clip.killed = false;
    forget_what_happened();
    failure_ = -1; // A game that is lost already is not worth keeping
    reload_requested_ = false;
    std::istringstream iss{std::string(data)};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        std::string tag;
        ls >> tag;
        if (tag == "ent") {
            i32 id = 0, st = 0, broken = 0, solid = 1, moving = 0, next_node = -1;
            f32 prog = 0.0f, ox = 0.0f, oy = 0.0f, oz = 0.0f, yaw = 0.0f, spd = 0.0f, wt = 0.0f, hp = 25.0f;
            if (ls >> id >> st >> prog >> broken >> solid >> moving >> ox >> oy >> oz >> yaw >> next_node >> spd >> wt >> hp) {
                if (st < 0 || st > 3 ||
                    !std::isfinite(prog) || !std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz) ||
                    !std::isfinite(yaw) || !std::isfinite(spd) || !std::isfinite(wt) || !std::isfinite(hp)) {
                    continue;
                }
                if (next_node < -1 || next_node >= static_cast<i32>(path_nodes_.size())) {
                    next_node = -1;
                    moving = 0;
                }
                int fired_once_v = 0;
                f32 charger_pool_v = 0.0f;
                int killed_v = 0;
                int active_v = 0;
                f32 cur_angle_v = 0.0f;
                const bool has_fired_once = static_cast<bool>(ls >> fired_once_v);
                const bool has_charger_pool = has_fired_once && static_cast<bool>(ls >> charger_pool_v);
                const bool has_killed = has_charger_pool && static_cast<bool>(ls >> killed_v);
                const bool has_active = has_killed && static_cast<bool>(ls >> active_v);
                const bool has_cur_angle = has_active && static_cast<bool>(ls >> cur_angle_v);
                for (auto& ent : entities_) {
                    if (ent.id != id) continue;
                    ent.state = static_cast<MoverState>(st);
                    ent.progress = (ent.kind == BrushEntityKind::Pendulum)
                                       ? std::clamp(prog, -1.0f, 1.0f)
                                       : std::clamp(prog, 0.0f, 1.0f);
                    ent.broken = (broken != 0);
                    ent.solid = (solid != 0);
                    ent.moving = (moving != 0);
                    ent.offset_g = {ox, oy, oz};
                    ent.cur_yaw_radians = yaw;
                    ent.next_node = next_node;
                    ent.cur_speed = std::max(0.0f, spd);
                    ent.wait_timer = std::max(0.0f, wt);
                    if (ent.start_open && ent.state != MoverState::Open) {
                        ent.start_open_waiting = false;
                    }
                    if (ent.kind == BrushEntityKind::Platform && ent.state != MoverState::Open) {
                        ent.plat_waiting_at_top = false;
                        if (!ent.toggle_door) ent.touch_activatable = true;
                    }
                    ent.health = hp;
                    if (has_fired_once) {
                        ent.fired_once = (fired_once_v != 0);
                    }
                    if (has_charger_pool && std::isfinite(charger_pool_v)) {
                        ent.charger_pool = std::max(0.0f, charger_pool_v);
                    }
                    if (has_killed) {
                        ent.killed = (killed_v != 0);
                    }
                    if (has_active) {
                        ent.active = (active_v != 0);
                    }
                    if (has_cur_angle && std::isfinite(cur_angle_v)) {
                        ent.cur_angle_deg = cur_angle_v;
                    }
                    if (int frame_v = 0, hidden_v = 0; has_cur_angle && ls >> frame_v >> hidden_v) {
                        ent.tex_frame = static_cast<u8>(frame_v != 0);
                        ent.start_invisible = hidden_v != 0;
                    }
                    submodel_tex_frame_events_.push_back({ent.submodel_index, ent.tex_frame});
                    ent.frame_delta = {};
                    ent.frame_yaw_delta = 0.0f;
                    ent.cooldown = 0.0f;
                    ent.charger_accum = 0.0f;
                    emit_slice_as_seen(ent);
                    break;
                }
            }
        } else if (tag == "pickup") {
            std::size_t idx = 0;
            f32 rt = 0.0f;
            if (ls >> idx >> rt && idx < pickups_.size() && std::isfinite(rt)) put_item_back(idx, rt, ls);
        } else if (tag == "npc") {
            std::size_t idx = 0;
            int alive = 1, st = 0;
            f32 hp = 40.0f, ox = 0.0f, oy = 0.0f, oz = 0.0f, yaw = 0.0f;
            if (ls >> idx >> alive >> st >> hp >> ox >> oy >> oz >> yaw && idx < npcs_.size()) {
                if (st < 0 || st > 3 ||
                    !std::isfinite(hp) || !std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz) || !std::isfinite(yaw)) {
                    continue;
                }
                int following_v = 0;
                const bool has_following = static_cast<bool>(ls >> following_v);
                auto& npc = npcs_[idx];
                npc.alive = (alive != 0);
                npc.state = static_cast<NpcState>(st);
                npc.health = hp;
                npc.origin_goldsrc = {ox, oy, oz};
                npc.yaw_radians = yaw;
                npc.attack_cooldown = 0.0f;
                npc.script_index = -1; // An `npcowner` line sets it again
                if (has_following) {
                    npc.following = (following_v != 0);
                }
            }
        } else if (tag == "relay") {
            std::size_t idx = 0;
            int fired = 0;
            if (ls >> idx >> fired && idx < trigger_relays_.size()) {
                trigger_relays_[idx].fired = (fired != 0);
            }
        } else if (tag == "pathnode") {
            std::size_t idx = 0;
            int use_alt = 0, fired_once_v = 0;
            i32 sflags = 0;
            if (ls >> idx >> use_alt >> fired_once_v >> sflags && idx < path_nodes_.size()) {
                path_nodes_[idx].use_altpath = (use_alt != 0);
                path_nodes_[idx].fired_once = (fired_once_v != 0);
                path_nodes_[idx].spawnflags = sflags;
            }
        } else if (tag == "global") {
            std::string gname;
            int gval = 0;
            if (ls >> gname >> gval && !gname.empty()) {
                global_states_[to_lower(gname)] = gval;
            }
        } else if (tag == "counter") {
            std::size_t idx = 0;
            i32 cur = 0;
            int fired_v = 0;
            if (ls >> idx >> cur >> fired_v && idx < trigger_counters_.size()) {
                trigger_counters_[idx].current_count = std::max(0, cur);
                trigger_counters_[idx].fired = (fired_v != 0);
            }
        } else if (tag == "ms") {
            std::size_t idx = 0;
            i32 ac = 0;
            int act_v = 0;
            if (ls >> idx >> ac >> act_v && idx < multisources_.size()) {
                auto& ms = multisources_[idx];
                ms.active_count = std::max(0, ac);
                ms.active = (act_v != 0);
                ms.active_callers.clear();
                int killed_v = 0;
                if (ls >> killed_v) {
                    ms.killed = (killed_v != 0);
                    std::size_t n_callers = 0;
                    if (ls >> n_callers) {
                        const std::size_t cap = std::min<std::size_t>(n_callers, 256u);
                        for (std::size_t ci = 0; ci < cap; ++ci) {
                            std::string ck;
                            if (!(ls >> std::quoted(ck))) break;
                            ms.active_callers.push_back(std::move(ck));
                        }
                    }
                }
            }
        } else if (tag == "auto") {
            std::size_t idx = 0;
            int removed_v = 0;
            if (ls >> idx >> removed_v && idx < auto_triggers_.size()) {
                auto_triggers_[idx].removed = (removed_v != 0);
                auto_triggers_[idx].fired_this_load = auto_triggers_[idx].removed;
            }
        } else if (tag == "npcscript") {
            std::size_t idx = 0;
            int vis_v = 1, playing_v = 0, has_mt_v = 0, has_yaw_v = 0;
            f32 seq_t = 0.0f, mtx = 0.0f, mty = 0.0f, mtz = 0.0f, mspd = 85.0f, syaw = 0.0f, stuck_t = 0.0f;
            std::string active_seq, finish_tgt, pending_seq;
            if (ls >> idx >> vis_v >> playing_v >> seq_t >> has_mt_v >> mtx >> mty >> mtz >> mspd >> has_yaw_v >> syaw >> stuck_t
                   >> std::quoted(active_seq) >> std::quoted(finish_tgt) >> std::quoted(pending_seq) &&
                idx < npcs_.size()) {
                if (std::isfinite(seq_t) && std::isfinite(mtx) && std::isfinite(mty) && std::isfinite(mtz) &&
                    std::isfinite(mspd) && std::isfinite(syaw) && std::isfinite(stuck_t)) {
                    auto& npc = npcs_[idx];
                    npc.visible = (vis_v != 0);
                    npc.playing_script = (playing_v != 0);
                    npc.sequence_time = std::max(0.0f, seq_t);
                    npc.has_script_move_target = (has_mt_v != 0);
                    npc.script_move_target = {mtx, mty, mtz};
                    npc.script_move_speed = std::max(0.0f, mspd);
                    npc.has_script_target_yaw = (has_yaw_v != 0);
                    npc.script_target_yaw = syaw;
                    npc.script_stuck_timer = std::max(0.0f, stuck_t);
                    npc.active_sequence_name = std::move(active_seq);
                    npc.script_finish_target = std::move(finish_tgt);
                    npc.pending_play_sequence = std::move(pending_seq);
                }
            }
        } else if (tag == "pfire") {
            std::string tgt;
            f32 tmr = 0.0f;
            int tstate = 2;
            std::string ckey;
            std::string ktgt;
            if (ls >> std::quoted(tgt) >> tmr >> tstate && std::isfinite(tmr)) {
                ls >> std::quoted(ckey);
                ls >> std::quoted(ktgt);
                if (!tgt.empty() || !ktgt.empty()) {
                    pending_fires_.push_back({std::move(tgt), std::max(0.0f, tmr), std::clamp(tstate, 0, 2), std::move(ckey), std::move(ktgt)});
                }
            }
        } else if (tag == "suit") {
            int has_suit_v = 0;
            if (ls >> has_suit_v) {
                player_has_suit_ = (has_suit_v != 0);
            }
        } else if (tag == "npcai") {
            deserialize_npc_ai_line(ls);
        } else if (tag == "dropped") {
            deserialize_dropped_weapon_line(ls);
        } else if (tag == "clipgone") {
            std::size_t clip = 0;
            if (ls >> clip && clip < monster_clips_.size()) monster_clips_[clip].killed = true;
        } else if (tag == "switch") {
            deserialize_switch_line(ls);
        } else if (tag == "camera") {
            deserialize_camera_line(ls);
        } else {
            (void)deserialize_script_line(tag, ls);
        }
    }
    for (const auto& ts : toggle_sprites_) sprite_toggle_events_.push_back({ts.sprite_index, ts.active});
    for (const auto& amb : ambients_) {
        if (amb.playing) sound_events_.push_back({amb.sound_path, amb.position_yup, amb.volume, 1.0f, !amb.play_everywhere, amb.id, false, true});
    }
    // Re-fire any non-SF_AUTO_FIREONCE trigger_auto entities on restore (HL1 CAutoTrigger::Restore -> Precache).
    fire_auto_triggers(/*only_unfired=*/false);
    move_water();
}

bool WorldSimulation::try_collect_pickup_for_actor(
    Vec3 actor_origin_goldsrc,
    const std::function<bool(const PickupItem&)>& wants_pickup,
    PickupItem& out_collected,
    f32 collect_radius
) {
    const f32 r = std::max(8.0f, collect_radius);
    const f32 r2 = r * r;
    for (auto& pk : pickups_) {
        if (pk.in_crate || pk.respawn_timer > 0.0f) {
            continue;
        }
        if (pk.kind == PickupKind::LongJump || pk.kind == PickupKind::Suit) {
            continue;
        }
        const f32 dx = actor_origin_goldsrc.x - pk.origin_goldsrc.x;
        const f32 dy = actor_origin_goldsrc.y - pk.origin_goldsrc.y;
        const f32 dz = actor_origin_goldsrc.z - pk.origin_goldsrc.z;
        if (dx * dx + dy * dy + dz * dz > r2) {
            continue;
        }
        if (wants_pickup && !wants_pickup(pk)) {
            continue;
        }

        pk.respawn_timer = 20.0f;
        emit_pickup_slice(pk, false);
        sound_events_.push_back({
            (pk.kind == PickupKind::Health || pk.kind == PickupKind::Battery)
                ? "items/smallmedkit1.wav"
                : "items/gunpickup2.wav",
            physics::BspCollisionWorld::goldsrc_to_yup(pk.origin_goldsrc),
            0.78f,
            1.0f,
            true
        });
        if (!pk.target.empty()) {
            fire_target(pk.target);
        }
        out_collected = pk;
        return true;
    }
    return false;
}

void WorldSimulation::append_interaction_keys(Vec3 player_g, f32 radius, std::vector<u32>& out) const {
    constexpr u32 kPickupBase = 0x10000u;
    for (std::size_t i = 0; i < entities_.size(); ++i) {
        const auto& ent = entities_[i];
        switch (ent.kind) {
            case BrushEntityKind::Door:
            case BrushEntityKind::DoorRotating:
            case BrushEntityKind::Button:
            case BrushEntityKind::RotButton:
            case BrushEntityKind::MomentaryRotButton:
            case BrushEntityKind::Breakable:
            case BrushEntityKind::TriggerOnce:
            case BrushEntityKind::TriggerMultiple:
                break;
            default:
                continue;
        }
        if (ent.state == MoverState::Closed && !ent.broken && !ent.fired_once) continue;
        Vec3 lo{};
        Vec3 hi{};
        entity_world_aabb(ent, lo, hi);
        const f32 dx = std::max({lo.x - player_g.x, 0.0f, player_g.x - hi.x});
        const f32 dy = std::max({lo.y - player_g.y, 0.0f, player_g.y - hi.y});
        const f32 dz = std::max({lo.z - player_g.z, 0.0f, player_g.z - hi.z});
        if (dx * dx + dy * dy + dz * dz <= radius * radius) out.push_back(static_cast<u32>(i));
    }
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        if (!pickups_[i].in_crate && pickups_[i].respawn_timer > 0.0f) out.push_back(kPickupBase + static_cast<u32>(i));
    }
}

void WorldSimulation::probe_brushes(Vec3 player_g, f32 radius, std::vector<BrushProbe>& out) const {
    for (const auto& ent : entities_) {
        const bool crate = ent.kind == BrushEntityKind::Pushable;
        if (ent.killed || (!crate && ent.kind != BrushEntityKind::Breakable)) continue;
        BrushProbe b{};
        entity_world_aabb(ent, b.mins, b.maxs);
        const f32 dx = std::max({b.mins.x - player_g.x, 0.0f, player_g.x - b.maxs.x});
        const f32 dy = std::max({b.mins.y - player_g.y, 0.0f, player_g.y - b.maxs.y});
        const f32 dz = std::max({b.mins.z - player_g.z, 0.0f, player_g.z - b.maxs.z});
        if (!ent.broken && dx * dx + dy * dy + dz * dz > radius * radius) continue;
        b.id = ent.id;
        b.crate = crate;
        b.unbreakable = !crate && ent.break_material == 7u;
        b.trigger_only = crate ? (ent.spawnflags & 128) == 0 : (ent.spawnflags & 1) != 0;
        b.broken = ent.broken;
        b.health = ent.health;
        out.push_back(b);
    }
}

void WorldSimulation::probe_movers(std::vector<MoverProbe>& out) const {
    const auto node_open = [this](const BrushEntity& train) {
        return train.next_node >= 0 && static_cast<std::size_t>(train.next_node) < path_nodes_.size() &&
               (path_nodes_[static_cast<std::size_t>(train.next_node)].spawnflags & 1) == 0;
    };
    for (const auto& ent : entities_) {
        if (ent.killed) continue;
        MoverProbe m{};
        const bool on_its_way = ent.state == MoverState::Opening || ent.state == MoverState::Closing;
        const bool has_way = std::abs(ent.travel_distance) > 1.0f && ent.speed > 0.0f && !ent.momentary_driven;
        switch (ent.kind) {
            case BrushEntityKind::Button:
            case BrushEntityKind::RotButton:
                m.role = MoverProbe::Role::Button;
                m.pressed = ent.state != MoverState::Closed;
                break;
            case BrushEntityKind::MomentaryRotButton:
                // Flag 1 makes it a door, and flag 2 says that nobody can use it, so another wheel turns it
                m.follows_wheel = (ent.spawnflags & 3) != 0;
                m.role = m.follows_wheel ? MoverProbe::Role::Mover : MoverProbe::Role::Wheel;
                break;
            case BrushEntityKind::MomentaryDoor:
                m.follows_wheel = true;
                break;
            case BrushEntityKind::Door:
            case BrushEntityKind::DoorRotating:
                m.lift = ent.kind == BrushEntityKind::Door && std::abs(ent.move_dir_goldsrc.z) > 0.7f;
                m.busy = has_way && on_its_way;
                m.ready = has_way && ((ent.state == MoverState::Closed && !ent.start_open) ||
                                      (ent.state == MoverState::Open && (ent.toggle_door || ent.start_open_waiting)));
                break;
            case BrushEntityKind::Platform:
                m.lift = true;
                m.busy = has_way && on_its_way;
                m.ready = has_way && !on_its_way && (ent.toggle_door || ent.plat_waiting_at_top);
                break;
            case BrushEntityKind::Train:
            case BrushEntityKind::TrackTrain:
                m.lift = ent.kind == BrushEntityKind::TrackTrain;
                m.busy = ent.moving && ent.cur_speed > 0.0f && ent.wait_timer <= 0.0f && node_open(ent);
                m.ready = !ent.moving && ent.speed > 0.0f && node_open(ent);
                break;
            default:
                continue;
        }
        m.id = ent.id;
        m.ready = m.ready && ent.cooldown <= 0.0f && is_master_triggered(ent.master);
        m.progress = ent.progress;
        m.offset = current_offset_goldsrc(ent);
        entity_world_aabb(ent, m.mins, m.maxs);
        out.push_back(m);
    }
}

void WorldSimulation::movers_behind(i32 id, std::vector<MoverLink>& out) const {
    const auto from = std::find_if(entities_.begin(), entities_.end(), [id](const BrushEntity& e) { return e.id == id; });
    if (from == entities_.end()) return;
    const auto follow = [&](const auto& self, std::string_view target, f32 delay, int depth) -> void {
        if (target.empty() || depth > 4) return;
        const std::string name = to_lower(target);
        for (const auto& ent : entities_) {
            if (!ent.killed && ent.id != id && ent.targetname == name) out.push_back({ent.id, delay});
        }
        for (const auto& relay : trigger_relays_) {
            if (relay.targetname != name || relay.trigger_state == 0 || (relay.remove_on_fire && relay.fired)) continue;
            self(self, relay.target, delay + relay.delay, depth + 1);
        }
        for (const auto& manager : multi_managers_) {
            if (manager.targetname != name || manager.killed || manager.running_timer > 0.0f) continue;
            for (const auto& entry : manager.entries) self(self, entry.target, delay + entry.delay, depth + 1);
        }
    };
    follow(follow, from->target, from->delay, 0);
    if (from->kind != BrushEntityKind::MomentaryRotButton || from->target.empty()) return;
    // Everything that turns with the same target turns together (`CMomentaryRotButton::UpdateAllButtons`)
    for (const auto& ent : entities_) {
        if (!ent.killed && ent.id != id && ent.kind == from->kind && ent.target == from->target) out.push_back({ent.id, 0.0f});
    }
}

std::vector<ReplicatedBrushState> WorldSimulation::export_replicated_states() const {
    std::vector<ReplicatedBrushState> out;
    out.reserve(entities_.size());
    for (std::size_t i = 0; i < entities_.size(); ++i) {
        const auto& b = entities_[i];
        if (b.kind == BrushEntityKind::Door ||
            b.kind == BrushEntityKind::DoorRotating ||
            b.kind == BrushEntityKind::Button ||
            b.kind == BrushEntityKind::MomentaryRotButton ||
            b.kind == BrushEntityKind::MomentaryDoor ||
            b.kind == BrushEntityKind::RotButton ||
            b.kind == BrushEntityKind::Breakable ||
            b.kind == BrushEntityKind::Platform) {
            ReplicatedBrushState st{};
            st.entity_index = static_cast<u16>(i);
            st.state = static_cast<u8>(b.state);
            st.broken = b.broken;
            st.progress = std::clamp(b.progress, 0.0f, 1.0f);
            out.push_back(st);
        }
    }
    return out;
}

void WorldSimulation::apply_replicated_states(std::span<const ReplicatedBrushState> states) {
    for (const auto& st : states) {
        if (st.entity_index >= entities_.size()) continue;
        if (st.state > 3u) continue;
        const f32 prog = std::isfinite(st.progress) ? std::clamp(st.progress, 0.0f, 1.0f) : 0.0f;
        auto& b = entities_[st.entity_index];
        const bool broken_changed = (b.broken != st.broken);
        const bool prog_changed = std::abs(b.progress - prog) > 0.005f;
        const bool state_changed = (static_cast<u8>(b.state) != st.state);
        if (!broken_changed && !prog_changed && !state_changed) continue;
        b.state = static_cast<MoverState>(st.state);
        b.broken = st.broken;
        b.progress = prog;
        if (b.broken) {
            b.solid = false;
            emit_collapsed_slice(b);
        } else {
            if (b.kind == BrushEntityKind::Breakable) {
                b.solid = true;
            }
            emit_dirty_slice(b);
        }
    }
}

} // namespace gsr::world
