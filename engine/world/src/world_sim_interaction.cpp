#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <istream>
#include <string>
#include <string_view>
#include <utility>

namespace gsr::world {

using namespace sim_detail;

// A crank wheel turns the brushes it targets along with it.
void WorldSimulation::drive_momentary_targets(BrushEntity& crank, f32 prev_prog) {
    if (crank.target.empty()) return;
    bool drove_brush = false;
    auto turn_along = [&](BrushEntity& dst) {
        const bool start_open =
            (dst.kind == BrushEntityKind::MomentaryDoor ||
             dst.kind == BrushEntityKind::Door ||
             dst.kind == BrushEntityKind::DoorRotating) &&
            ((dst.spawnflags & 1) != 0);
        const f32 target_prog = start_open ? (1.0f - crank.progress) : crank.progress;
        if (std::abs(dst.progress - target_prog) > 1e-5f) {
            const Vec3 old_ofs = current_offset_goldsrc(dst);
            const bool is_z_rot = has_axis_rotation(dst) && std::abs(dst.rot_axis.z) > 0.5f;
            const f32 old_yaw = is_z_rot
                ? (mover_rotation_deg(dst, dst.progress) * math::kPi / 180.0f)
                : 0.0f;
            const f32 prev_dst_prog = dst.progress;
            dst.progress = target_prog;
            if (dst.kind == BrushEntityKind::Rotating) {
                dst.cur_angle_deg = dst.travel_distance * dst.progress;
            }
            dst.state = (dst.progress >= 0.99f) ? MoverState::Open
                      : (dst.progress <= 0.01f) ? MoverState::Closed
                      : (dst.progress >= prev_dst_prog ? MoverState::Opening : MoverState::Closing);
            const Vec3 new_ofs = current_offset_goldsrc(dst);
            dst.frame_delta = {
                new_ofs.x - old_ofs.x,
                new_ofs.y - old_ofs.y,
                new_ofs.z - old_ofs.z
            };
            if (is_z_rot) {
                const f32 new_yaw = mover_rotation_deg(dst, dst.progress) * math::kPi / 180.0f;
                dst.frame_yaw_delta = new_yaw - old_yaw;
            }
            emit_dirty_slice(dst);
        }
    };
    auto drive_single_target = [&](std::string_view target_name) {
        if (target_name.empty()) return;
        for (auto& dst : entities_) {
            if (dst.killed || dst.id == crank.id || dst.targetname != target_name) continue;
            if (dst.kind == BrushEntityKind::MomentaryRotButton ||
                dst.kind == BrushEntityKind::MomentaryDoor ||
                dst.kind == BrushEntityKind::Door ||
                dst.kind == BrushEntityKind::DoorRotating ||
                dst.kind == BrushEntityKind::Platform ||
                dst.kind == BrushEntityKind::Rotating) {
                drove_brush = true;
                dst.momentary_driven = true;
                dst.use_activatable = false;
                dst.touch_activatable = false;
                turn_along(dst);
            } else if (dst.kind == BrushEntityKind::Train || dst.kind == BrushEntityKind::TrackTrain) {
                drove_brush = true;
                if (prev_prog < 0.95f && crank.progress >= 0.95f) {
                    activate_entity(dst);
                }
            }
        }
    };
    drive_single_target(crank.target);
    // Wheels and bridges with the same target turn together (`CMomentaryRotButton::UpdateAllButtons`), as on t0a0a (#46)
    for (auto& dst : entities_) {
        if (!dst.killed && dst.id != crank.id && dst.kind == BrushEntityKind::MomentaryRotButton && dst.target == crank.target) {
            turn_along(dst);
        }
    }
    for (const auto& rl : trigger_relays_) {
        if (rl.targetname == crank.target && !rl.target.empty()) {
            drive_single_target(rl.target);
        }
    }
    for (const auto& mm : multi_managers_) {
        if (!mm.killed && mm.targetname == crank.target) {
            for (const auto& e : mm.entries) {
                if (e.delay <= 0.0f) {
                    drive_single_target(e.target);
                }
            }
        }
    }
    if (prev_prog < 0.99f && crank.progress >= 0.99f) {
        if (!drove_brush) {
            fire_target(crank.target);
        } else {
            for (std::size_t mm_idx = 0; mm_idx < multi_managers_.size(); ++mm_idx) {
                auto& mm = multi_managers_[mm_idx];
                if (!mm.killed && mm.targetname == crank.target) {
                    const bool is_clone = (mm.spawnflags & 1) != 0;
                    if (!is_clone && mm.running_timer > 0.0f) continue;
                    const std::string mm_ckey = "mm:" + std::to_string(mm_idx);
                    f32 max_delay = 0.0f;
                    for (const auto& entry : mm.entries) {
                        if (entry.delay <= 0.0f) fire_target_impl(entry.target, 0, 2, mm_ckey);
                        else {
                            max_delay = std::max(max_delay, entry.delay);
                            pending_fires_.push_back({entry.target, entry.delay, 2, mm_ckey});
                        }
                    }
                    if (!is_clone && max_delay > 0.0f) mm.running_timer = max_delay;
                }
            }
            for (auto& relay : trigger_relays_) {
                if (relay.targetname == crank.target) {
                    if (relay.remove_on_fire && relay.fired) continue;
                    relay.fired = true;
                    if (!relay.target.empty()) {
                        if (relay.delay <= 0.0f) fire_target(relay.target);
                        else pending_fires_.push_back({relay.target, relay.delay, 2, {}});
                    }
                    if (!relay.killtarget.empty()) kill_target(relay.killtarget);
                }
            }
        }
    }
}

// Momentary rotary wheel (hold [E] within 118 units of wheel AABB, #46).
// Driven SF_MOMENTARY_DOOR ("Door Hack", spawnflags & 1) and "Not useable" (spawnflags & 2)
// bridges are strictly non-usable directly by the player — only the crankwheel drives them!
void WorldSimulation::step_momentary_button(BrushEntity& ent, Vec3 emin, Vec3 emax, const StepFrame& frame) {
    if (!ent.use_activatable || ent.momentary_driven) {
        return;
    }
    const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(frame.player_eye_yup);
    const Vec3 closest_g{
        std::clamp(eye_g.x, emin.x, emax.x),
        std::clamp(eye_g.y, emin.y, emax.y),
        std::clamp(eye_g.z, emin.z, emax.z)
    };
    const Vec3 closest_y = physics::BspCollisionWorld::goldsrc_to_yup(closest_g);
    const Vec3 to_ent{
        closest_y.x - frame.player_eye_yup.x,
        closest_y.y - frame.player_eye_yup.y,
        closest_y.z - frame.player_eye_yup.z
    };
    const f32 dist = std::sqrt(to_ent.x * to_ent.x + to_ent.y * to_ent.y + to_ent.z * to_ent.z);
    bool actively_turned = false;
    if (dist <= 118.0f) {
        const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
        const f32 facing = math::dot({to_ent.x * inv, to_ent.y * inv, to_ent.z * inv}, frame.look_dir_yup);
        if (facing > 0.20f || dist < 64.0f) {
            has_nearby_usable_ = true;
            if (frame.use_pressed && is_master_triggered(ent.master)) {
                actively_turned = true;
                if (frame.use_just_pressed && !ent.sound_open.empty()) {
                    sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.75f, 1.0f, true});
                }
                if (!ent.auto_return && frame.use_just_pressed) {
                    if (ent.progress >= 0.99f) {
                        ent.momentary_reversing = true;
                    } else if (ent.progress <= 0.01f) {
                        ent.momentary_reversing = false;
                    }
                }
                const f32 prev_prog = ent.progress;
                const f32 rate = ent.speed / std::max(1.0f, std::abs(ent.travel_distance));
                if (ent.momentary_reversing) {
                    ent.progress = std::max(0.0f, ent.progress - rate * frame.dt);
                } else {
                    ent.progress = std::min(1.0f, ent.progress + rate * frame.dt);
                }
                if (std::abs(ent.progress - prev_prog) > 1e-5f) {
                    emit_dirty_slice(ent);
                    drive_momentary_targets(ent, prev_prog);
                }
            }
        }
    }
    // Authentic GoldSrc CMomentaryRotButton::Return(): auto-returns only when Auto Return (16)
    // is set AND returnspeed > 0.
    if (!actively_turned && ent.auto_return && ent.return_speed > 0.0f && ent.progress > 0.0f) {
        const f32 prev_prog = ent.progress;
        const f32 rate = ent.return_speed / std::max(1.0f, std::abs(ent.travel_distance));
        ent.progress = std::max(0.0f, ent.progress - rate * frame.dt);
        if (std::abs(ent.progress - prev_prog) > 1e-5f) {
            emit_dirty_slice(ent);
            drive_momentary_targets(ent, prev_prog);
        }
    }
}

// Is this brush the best one to press [E] on? Wall chargers are used right away.
void WorldSimulation::consider_brush_for_use(BrushEntity& ent, Vec3 emin, Vec3 emax, const StepFrame& frame, UseTarget& use) {
    // Check if within Use reach (<= 118 units and loosely in front of player)
    if (ent.kind == BrushEntityKind::Button ||
        ent.kind == BrushEntityKind::RotButton ||
        (ent.kind == BrushEntityKind::ButtonTarget && (ent.spawnflags & 1) != 0) ||
        (ent.kind == BrushEntityKind::Tank && !ent.tank_controllable) ||
        ent.kind == BrushEntityKind::Door ||
        ent.kind == BrushEntityKind::DoorRotating ||
        ent.kind == BrushEntityKind::HealthCharger ||
        ent.kind == BrushEntityKind::SuitCharger) {
        const Vec3 center_y = entity_center_yup(ent);
        const Vec3 to_ent{
            center_y.x - frame.player_eye_yup.x,
            center_y.y - frame.player_eye_yup.y,
            center_y.z - frame.player_eye_yup.z
        };
        f32 dist = std::sqrt(to_ent.x * to_ent.x + to_ent.y * to_ent.y + to_ent.z * to_ent.z);
        f32 facing = -1.0f;
        bool ray_hit_button = false;
        if (dist <= 118.0f) {
            const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
            facing = math::dot({to_ent.x * inv, to_ent.y * inv, to_ent.z * inv}, frame.look_dir_yup);
        }
        if (ent.kind == BrushEntityKind::Button ||
            ent.kind == BrushEntityKind::RotButton ||
            (ent.kind == BrushEntityKind::ButtonTarget && (ent.spawnflags & 1) != 0)) {
            const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(frame.player_eye_yup);
            const Vec3 dir_g = physics::BspCollisionWorld::yup_to_goldsrc(frame.look_dir_yup);
            const f32 pad = 5.0f;
            const f32 bmin[3]{emin.x - pad, emin.y - pad, emin.z - pad};
            const f32 bmax[3]{emax.x + pad, emax.y + pad, emax.z + pad};
            const f32 orig[3]{eye_g.x, eye_g.y, eye_g.z};
            const f32 dir[3]{dir_g.x, dir_g.y, dir_g.z};
            f32 tmin = 0.0f;
            f32 tmax = 96.0f;
            bool hit = true;
            for (int a = 0; a < 3; ++a) {
                if (std::abs(dir[a]) < 1e-6f) {
                    if (orig[a] < bmin[a] || orig[a] > bmax[a]) {
                        hit = false;
                        break;
                    }
                } else {
                    const f32 inv_d = 1.0f / dir[a];
                    f32 t0 = (bmin[a] - orig[a]) * inv_d;
                    f32 t1 = (bmax[a] - orig[a]) * inv_d;
                    if (t0 > t1) std::swap(t0, t1);
                    tmin = std::max(tmin, t0);
                    tmax = std::min(tmax, t1);
                    if (tmin > tmax) {
                        hit = false;
                        break;
                    }
                }
            }
            if (hit) {
                ray_hit_button = true;
                dist = std::min(dist, tmin);
                facing = std::max(facing, 0.95f);
            }
        }
        if (dist <= 118.0f && (ray_hit_button || facing > 0.25f || dist < 56.0f)) {
            if (ent.kind == BrushEntityKind::HealthCharger || ent.kind == BrushEntityKind::SuitCharger) {
                if (ent.kind == BrushEntityKind::SuitCharger && !player_has_suit_) {
                    if (frame.use_just_pressed && ent.cooldown <= 0.0f) {
                        ent.cooldown = 0.65f;
                        sound_events_.push_back({"items/suitchargeno1.wav", center_y, 0.8f, 1.0f, true});
                    }
                } else if (ent.charger_pool > 0.5f) {
                    has_nearby_usable_ = true;
                    if (frame.use_pressed) {
                        const f32 rate = 22.0f * frame.dt;
                        ent.charger_accum += rate;
                        if (ent.charger_accum >= 1.0f) {
                            const int units = std::min(static_cast<int>(ent.charger_accum), static_cast<int>(ent.charger_pool));
                            if (units > 0) {
                                ent.charger_accum -= static_cast<f32>(units);
                                ent.charger_pool -= static_cast<f32>(units);
                                pickup_events_.push_back({
                                    ent.kind == BrushEntityKind::HealthCharger ? PickupKind::Health : PickupKind::Battery,
                                    WeaponId::Handgun9mm,
                                    units
                                });
                                if (ent.cooldown <= 0.0f) {
                                    ent.cooldown = 0.45f;
                                    sound_events_.push_back({"items/suitchargeok1.wav", center_y, 0.7f, 1.0f, true});
                                }
                            }
                        }
                    }
                }
            } else if (!ent.momentary_driven &&
                       (ent.kind == BrushEntityKind::Button ||
                        ent.kind == BrushEntityKind::RotButton ||
                        (ent.kind == BrushEntityKind::ButtonTarget && ent.use_activatable) ||
                        (ent.kind == BrushEntityKind::Tank && ent.tank_kind == TankWeaponKind::MortarField) ||
                        ent.use_activatable ||
                        ent.touch_activatable)) {
                has_nearby_usable_ = true;
                const f32 score = dist - facing * 40.0f - (ray_hit_button ? 24.0f : 0.0f);
                if (score < use.brush_score) {
                    use.brush_score = score;
                    use.brush_facing = facing;
                    use.brush = &ent;
                }
            }
        }
    }
}

// A zone has the shape that the map gives it, not that of the box around it. The one along the rail of c2a2a would hurt
// everybody on the map. `from` and `to` are the middle of a hull. Everything that is no zone counts as touched.
bool WorldSimulation::is_in_zone(
    const BrushEntity& ent, Vec3 from, Vec3 to, u32 hull, const physics::BspCollisionWorld* collision
) const noexcept {
    switch (ent.kind) {
        case BrushEntityKind::TriggerOnce:
        case BrushEntityKind::TriggerMultiple:
        case BrushEntityKind::TriggerTeleport:
        case BrushEntityKind::TriggerHurt:
        case BrushEntityKind::TriggerPush:
        case BrushEntityKind::TriggerChangeLevel:
        case BrushEntityKind::TriggerGravity:
        case BrushEntityKind::TriggerFriction: break;
        default: return true;
    }
    if (collision == nullptr || !collision->valid()) return true;
    physics::DynamicSolidBox zone{};
    entity_world_aabb(ent, zone.mins_goldsrc, zone.maxs_goldsrc);
    zone.model_index = ent.submodel_index;
    zone.hull_offset_goldsrc = math::add(ent.pivot_goldsrc, current_offset_goldsrc(ent));
    return collision->hull_touches_solid(from, to, hull, zone);
}

bool WorldSimulation::is_npc_in_zone(const BrushEntity& ent, const NpcEntity& npc, const physics::BspCollisionWorld* collision) const noexcept {
    const u32 hull = npc.radius > 32.0f ? 2u : (npc.height <= 40.0f ? 3u : 1u);
    const f32 half_height = hull == 2u ? 32.0f : (hull == 3u ? 18.0f : 36.0f);
    const Vec3 middle{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + half_height};
    return is_in_zone(ent, middle, middle, hull, collision);
}

// Does the player, or whatever else may set off this brush, touch it?
bool WorldSimulation::is_brush_touched(const BrushEntity& ent, Vec3 emin, Vec3 emax, const StepFrame& frame) const {
    const f32 plat_top_pad = (ent.kind == BrushEntityKind::Platform) ? 24.0f : 6.0f;
    const Vec3 pad_min{emin.x - 6.0f, emin.y - 6.0f, emin.z - 6.0f};
    const Vec3 pad_max{emax.x + 6.0f, emax.y + 6.0f, emax.z + plat_top_pad};
    const bool use_swept = (ent.kind == BrushEntityKind::TriggerTeleport ||
                            ent.kind == BrushEntityKind::TriggerOnce ||
                            ent.kind == BrushEntityKind::TriggerMultiple);
    const bool noclient_trig = ((ent.kind == BrushEntityKind::TriggerOnce ||
                                 ent.kind == BrushEntityKind::TriggerMultiple) &&
                                (ent.spawnflags & 2) != 0);
    bool overlapping = !noclient_trig &&
        aabb_overlaps(use_swept ? frame.swept_p_min : frame.p_min, use_swept ? frame.swept_p_max : frame.p_max, pad_min, pad_max) &&
        is_in_zone(ent, use_swept ? frame.prev_p_origin : frame.player_origin_goldsrc, frame.player_origin_goldsrc,
                   frame.player_crouching ? 3u : 1u, frame.collision);
    // HL1 CBaseTrigger::PassesTriggerFilters (triggers.cpp):
    //   bit 1 = SF_TRIGGER_ALLOWMONSTERS, bit 2 = SF_TRIGGER_NOCLIENTS, bit 4 = SF_TRIGGER_PUSHABLES.
    // Moving trains do NOT unconditionally fire trigger_once/trigger_multiple.
    if (!overlapping &&
        (ent.kind == BrushEntityKind::TriggerOnce ||
         ent.kind == BrushEntityKind::TriggerMultiple) &&
        (ent.spawnflags & 1) != 0) { // SF_TRIGGER_ALLOWMONSTERS
        for (const auto& npc : npcs_) {
            if (!npc.alive || !npc.visible) continue;
            const Vec3 nmin{npc.origin_goldsrc.x - npc.radius, npc.origin_goldsrc.y - npc.radius, npc.origin_goldsrc.z};
            const Vec3 nmax{npc.origin_goldsrc.x + npc.radius, npc.origin_goldsrc.y + npc.radius, npc.origin_goldsrc.z + npc.height};
            if (aabb_overlaps(nmin, nmax, pad_min, pad_max) && is_npc_in_zone(ent, npc, frame.collision)) {
                overlapping = true;
                break;
            }
        }
    }
    // Issue #49: TriggerChangeLevel may be triggered via a tram/elevator ONLY when the player
    // is physically inside/riding that train — never by an empty parked elevator after exit!
    if (!overlapping && ent.kind == BrushEntityKind::TriggerChangeLevel) {
        for (const auto& [tmin, tmax] : frame.train_boxes) {
            const Vec3 t_pad_min{tmin.x - 16.0f, tmin.y - 16.0f, tmin.z - 16.0f};
            const Vec3 t_pad_max{tmax.x + 16.0f, tmax.y + 16.0f, tmax.z + 48.0f};
            if (aabb_overlaps(frame.p_min, frame.p_max, t_pad_min, t_pad_max) &&
                aabb_overlaps(tmin, tmax, pad_min, pad_max)) {
                overlapping = true;
                break;
            }
        }
    }
    if (!overlapping &&
        (ent.kind == BrushEntityKind::TriggerOnce ||
         ent.kind == BrushEntityKind::TriggerMultiple) &&
        (ent.spawnflags & 4) != 0) { // SF_TRIGGER_PUSHABLES
        for (const auto& [pbmin, pbmax] : frame.pushable_boxes) {
            if (aabb_overlaps(pbmin, pbmax, pad_min, pad_max)) {
                overlapping = true;
                break;
            }
        }
    }
    return overlapping;
}

void WorldSimulation::step_trigger_hurt(
    BrushEntity& ent, Vec3 emin, Vec3 emax, bool overlapping, const physics::BspCollisionWorld* collision
) {
    // HL1 CTriggerHurt::HurtTouch (triggers.cpp): dmg is DPS, ticked every 0.5s (dmg * 0.5).
    // Flags: 1=TARGETONCE, 2=START_OFF, 8=NO_CLIENTS, 16=CLIENTONLYFIRE, 32=CLIENTONLYTOUCH.
    const f32 tick_dmg = ent.hurt_damage * 0.5f;
    const bool hurt_player = overlapping && (ent.spawnflags & 8) == 0;
    bool hurt_any = false;
    if (hurt_player) {
        hurt_any = true;
        if (std::abs(tick_dmg) > 1e-4f) {
            damage_events_.push_back({tick_dmg, false});
        }
    }
    if ((ent.spawnflags & 32) == 0 && std::abs(tick_dmg) > 1e-4f) {
        for (auto& npc : npcs_) {
            if (!npc.alive || npc.invulnerable || npc.kind == NpcKind::Tentacle) continue; // See `step_tentacle`
            const Vec3 nmin{npc.origin_goldsrc.x - npc.radius, npc.origin_goldsrc.y - npc.radius, npc.origin_goldsrc.z};
            const Vec3 nmax{npc.origin_goldsrc.x + npc.radius, npc.origin_goldsrc.y + npc.radius, npc.origin_goldsrc.z + npc.height};
            if (!aabb_overlaps(nmin, nmax, emin, emax) || !is_npc_in_zone(ent, npc, collision)) continue;
            hurt_any = true;
            if (tick_dmg > 0.0f) {
                (void)damage_npc(npc.id, tick_dmg);
            } else {
                npc.health = std::min(npc.max_health, npc.health - tick_dmg);
            }
        }
    }
    if (hurt_any) {
        ent.cooldown = 0.50f;
        const bool client_fire_ok = ((ent.spawnflags & 16) == 0) || hurt_player;
        const bool target_once = (ent.spawnflags & 1) != 0;
        if (client_fire_ok && (!target_once || !ent.fired_once)) {
            if (target_once) ent.fired_once = true;
            fire_entity_targets(ent, 2);
        }
    }
}

// What happens when the player touches a trigger, door, conveyor and so on.
void WorldSimulation::touch_brush(BrushEntity& ent, Vec3 emin, Vec3 emax, const StepFrame& frame) {
    if (ent.kind == BrushEntityKind::TriggerOnce || ent.kind == BrushEntityKind::TriggerMultiple) {
        if (!ent.fired_once && ent.cooldown <= 0.0f && is_master_triggered(ent.master)) {
            if (ent.kind == BrushEntityKind::TriggerOnce || ent.wait_seconds <= 0.0f) {
                ent.fired_once = true;
            } else {
                ent.cooldown = ent.wait_seconds;
            }
            fire_entity_targets(ent, 2);
            if (ent.story_index >= 0) tell_story(story_entities_[static_cast<std::size_t>(ent.story_index)]);
        }
    } else if (ent.kind == BrushEntityKind::TriggerTeleport) {
        take_teleport(ent);
    } else if (ent.kind == BrushEntityKind::Rotating) {
        // HL1 CFuncRotating::HurtTouch (bmodels.cpp): SF_BRUSH_HURT (32) deals avelocity/10 + knockback.
        if (ent.active && (ent.spawnflags & 32) != 0 && std::abs(ent.speed) > 1e-3f && ent.cooldown <= 0.0f) {
            const f32 dmg = std::max(1.0f, std::abs(ent.speed) / 10.0f);
            ent.cooldown = 0.25f;
            damage_events_.push_back({dmg, false});
            const Vec3 center_g{(emin.x + emax.x) * 0.5f, (emin.y + emax.y) * 0.5f, (emin.z + emax.z) * 0.5f};
            Vec3 dir = math::sub(frame.player_origin_goldsrc, center_g);
            const f32 len = math::length(dir);
            if (len > 1e-3f) {
                push_events_.push_back({math::scale(dir, dmg / len), false, true});
            }
        }
    } else if (ent.kind == BrushEntityKind::TriggerChangeLevel) {
        if (!ent.changelevel_use_only && !ent.suppressed_until_exit && changelevel_cooldown_ <= 0.0f) {
            queue_changelevel(ent);
        }
    } else if (ent.kind == BrushEntityKind::TriggerPush) {
        if (ent.active && !ent.fired_once && (ent.spawnflags & 1) != 0) { // The others and belts: see `zone_effects`
            push_events_.push_back({math::scale(ent.move_dir_goldsrc, ent.speed), true, true});
            ent.fired_once = true;
            ent.active = false;
        }
    } else if (ent.kind == BrushEntityKind::TriggerGravity) {
        player_gravity_scale_ = ent.gravity_scale;
    } else if (ent.kind == BrushEntityKind::TriggerFriction) {
        player_friction_scale_ = ent.friction_scale;
    } else if (ent.kind == BrushEntityKind::Breakable) {
        if (!ent.broken && !ent.unbreakable && ((ent.spawnflags & 2) != 0 || (ent.spawnflags & 4) != 0)) {
            break_entity(ent);
        }
    } else if (ent.kind == BrushEntityKind::Platform && ent.state == MoverState::Open) {
        ent.wait_timer = ent.wait_seconds;
    } else if (ent.touch_activatable &&
               (ent.kind == BrushEntityKind::Door ||
                ent.kind == BrushEntityKind::DoorRotating ||
                ent.kind == BrushEntityKind::Platform ||
                ent.kind == BrushEntityKind::Button)) {
        if (ent.kind != BrushEntityKind::Platform || ent.state == MoverState::Closed) {
            activate_entity(ent);
        }
    }
}

void WorldSimulation::step_brush_interactions(const StepFrame& frame, UseTarget& use) {
    for (auto& ent : entities_) {
        if (ent.killed) continue;
        if (ent.cooldown > 0.0f) {
            ent.cooldown = std::max(0.0f, ent.cooldown - frame.dt);
        }

        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);

        if (ent.kind == BrushEntityKind::MomentaryRotButton) {
            step_momentary_button(ent, emin, emax, frame);
            continue;
        }
        consider_brush_for_use(ent, emin, emax, frame, use);

        const bool overlapping = is_brush_touched(ent, emin, emax, frame);
        if (ent.kind == BrushEntityKind::TriggerChangeLevel && !overlapping && changelevel_cooldown_ <= 0.0f) {
            const Vec3 exit_min{emin.x - 24.0f, emin.y - 24.0f, emin.z - 24.0f};
            const Vec3 exit_max{emax.x + 24.0f, emax.y + 24.0f, emax.z + 24.0f};
            if (!aabb_overlaps(frame.p_min, frame.p_max, exit_min, exit_max)) {
                ent.suppressed_until_exit = false;
            }
        }

        if (ent.kind == BrushEntityKind::Pushable) {
            continue;
        }

        if (ent.kind == BrushEntityKind::TriggerHurt && ent.active && ent.cooldown <= 0.0f &&
            is_master_triggered(ent.master)) {
            step_trigger_hurt(ent, emin, emax, overlapping, frame.collision);
            continue;
        }
        if (overlapping) {
            touch_brush(ent, emin, emax, frame);
        }
    }
}

// Check Friendly followable NPCs within [E] USE reach (<= 118 units)
void WorldSimulation::find_usable_npc(const StepFrame& frame, UseTarget& use) {
    for (auto& npc : npcs_) {
        if (!npc.alive || !npc.visible || npc.faction != NpcFaction::Friendly) continue;
        if (npc.classname != "monster_scientist" && npc.classname != "monster_barney") continue;
        const Vec3 npc_center_y = physics::BspCollisionWorld::goldsrc_to_yup(
            {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.6f}
        );
        const Vec3 to_npc{
            npc_center_y.x - frame.player_eye_yup.x,
            npc_center_y.y - frame.player_eye_yup.y,
            npc_center_y.z - frame.player_eye_yup.z
        };
        const f32 dist = std::sqrt(to_npc.x * to_npc.x + to_npc.y * to_npc.y + to_npc.z * to_npc.z);
        if (dist <= 118.0f) {
            const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
            const f32 facing = math::dot({to_npc.x * inv, to_npc.y * inv, to_npc.z * inv}, frame.look_dir_yup);
            if (facing > 0.25f || dist < 56.0f) {
                has_nearby_usable_ = true;
                const f32 score = dist - facing * 40.0f;
                if (score < use.npc_score) {
                    use.npc_score = score;
                    use.npc = &npc;
                }
            }
        }
    }
}

// The player just pressed [E].
void WorldSimulation::apply_use(const StepFrame& frame, const UseTarget& use) {
    const bool button_wins_aim = (use.brush != nullptr && use.brush_facing > 0.72f);
    if (try_toggle_vehicle_or_turret_use(frame.player_origin_goldsrc, frame.player_eye_yup, frame.look_dir_yup, frame.player_crouching)) {
        // Mounted or dismounted a controllable vehicle/turret cleanly
    } else if (use.npc != nullptr && !button_wins_aim && (use.brush == nullptr || use.npc_score < use.brush_score)) {
        use.npc->following = !use.npc->following;
        const std::string& snd = use.npc->following
            ? (!use.npc->sound_follow.empty() ? use.npc->sound_follow : use.npc->sound_use)
            : (!use.npc->sound_use.empty() ? use.npc->sound_use : use.npc->sound_follow);
        if (!snd.empty()) {
            sound_events_.push_back({
                snd,
                physics::BspCollisionWorld::goldsrc_to_yup(use.npc->origin_goldsrc),
                0.9f, 1.0f, true
            });
        }
    } else if (use.brush != nullptr) {
        activate_entity(*use.brush);
    }
}

// Shows a pickup in the world, or hides it.
void WorldSimulation::emit_pickup_slice(const PickupItem& pk, bool visible) {
    if (pk.base_vertices.empty()) return;
    DirtyVertexSlice slice{pk.first_vertex, pk.base_vertices};
    if (!visible) {
        for (auto& v : slice.vertices) {
            v.pos[0] = 0.0f;
            v.pos[1] = -99999.0f;
            v.pos[2] = 0.0f;
        }
    }
    dirty_slices_.push_back(std::move(slice));
}

namespace {

void move_pickup(WorldSimulation::PickupItem& pk, Vec3 to_goldsrc) {
    const Vec3 by = physics::BspCollisionWorld::goldsrc_to_yup(math::sub(to_goldsrc, pk.origin_goldsrc));
    pk.origin_goldsrc = to_goldsrc;
    for (auto& v : pk.base_vertices) {
        v.pos[0] += by.x;
        v.pos[1] += by.y;
        v.pos[2] += by.z;
    }
}

} // namespace

// The items of all crates lie ready from the start, so this only has to bring one out.
void WorldSimulation::drop_crate_item(const BrushEntity& crate) {
    for (auto& pk : pickups_) {
        if (!pk.in_crate || pk.crate_id != crate.id) continue;
        const Vec3 at = current_offset_goldsrc(crate); // It may have been pushed away
        move_pickup(pk, {
            (crate.base_mins_goldsrc.x + crate.base_maxs_goldsrc.x) * 0.5f + at.x,
            (crate.base_mins_goldsrc.y + crate.base_maxs_goldsrc.y) * 0.5f + at.y,
            crate.base_mins_goldsrc.z + at.z + 1.0f
        });
        pk.in_crate = false;
        pk.falling = true;
        pk.respawn_timer = 0.0f;
        emit_pickup_slice(pk, true);
        return;
    }
}

// An item of a saved game. `in`: the rest of its line, which games from before v0.11.7 do not have.
void WorldSimulation::put_item_back(std::size_t index, f32 respawn_timer, std::istream& in) {
    auto& pk = pickups_[index];
    const auto crate = std::find_if(entities_.begin(), entities_.end(), [&](const BrushEntity& e) { return e.id == pk.crate_id; });
    bool in_crate = false;
    int cans = 0;
    Vec3 at{};
    const bool is_told = (in >> in_crate >> cans >> at.x >> at.y >> at.z) && std::isfinite(at.x + at.y + at.z);
    if (is_told) {
        pk.cans_left = std::max(0, cans);
        move_pickup(pk, at);
    } else if (pk.crate_id > 0 && crate != entities_.end()) { // The saved crates are known by now. A broken one has dropped its item.
        in_crate = !crate->broken;
        if (!in_crate && pk.in_crate) drop_crate_item(*crate);
    } else {
        in_crate = pk.in_crate;
    }
    pk.in_crate = in_crate;
    if (in_crate) {
        pk.falling = false;
        pk.respawn_timer = kPickupTaken;
    } else {
        pk.respawn_timer = std::max(0.0f, respawn_timer);
    }
    if (!in_crate && (pk.crate_id > 0 || !pk.dispenser.empty())) pk.falling = true; // Saved while it was in the air
    emit_pickup_slice(pk, !in_crate && pk.respawn_timer <= 0.0f);
}

// A soda machine gives one can after another, but never a second one while the first is still there.
void WorldSimulation::dispense_can(const std::string& name) {
    for (auto& can : pickups_) {
        if (can.dispenser != name || can.cans_left <= 0 || can.respawn_timer <= 0.0f) continue;
        --can.cans_left;
        move_pickup(can, can.slot);
        can.in_crate = false;
        can.falling = true;
        can.respawn_timer = 0.0f;
        can.hold = 1.0f; // Otherwise the player would take it before anybody can see it
        emit_pickup_slice(can, true);
        sound_events_.push_back({"weapons/g_bounce3.wav", physics::BspCollisionWorld::goldsrc_to_yup(can.slot), 0.8f, 1.0f, true});
    }
}

// Point Pickups (healthkits, HEV batteries, weapons, ammo)
void WorldSimulation::step_pickups(const StepFrame& frame) {
    for (auto& pk : pickups_) {
        if (pk.in_crate) continue;
        if (pk.respawn_timer > 0.0f) {
            pk.respawn_timer = std::max(0.0f, pk.respawn_timer - frame.dt);
            if (pk.respawn_timer <= 0.0f) {
                emit_pickup_slice(pk, true);
            }
            continue;
        }
        if (pk.falling && frame.collision != nullptr && frame.collision->valid()) {
            const Vec3 from{pk.origin_goldsrc.x, pk.origin_goldsrc.y, pk.origin_goldsrc.z + 4.0f};
            const auto floor = frame.collision->trace_hull(from, {from.x, from.y, from.z - 1024.0f}, 0u);
            // The broken crate itself may still be in the way for a moment
            if (!floor.start_solid && !floor.all_solid) {
                pk.falling = false;
                if (floor.fraction < 1.0f) {
                    move_pickup(pk, {pk.origin_goldsrc.x, pk.origin_goldsrc.y, floor.end_pos.z + 1.0f});
                    emit_pickup_slice(pk, true);
                }
            }
        }
        pk.hold = std::max(0.0f, pk.hold - frame.dt);
        if (pk.hold > 0.0f) continue;
        const f32 dx = frame.player_origin_goldsrc.x - pk.origin_goldsrc.x;
        const f32 dy = frame.player_origin_goldsrc.y - pk.origin_goldsrc.y;
        const f32 dz = frame.player_origin_goldsrc.z - pk.origin_goldsrc.z;
        constexpr f32 reach = 48.0f; // The origin of an item is on the floor, and that of a player 36 units above it
        bool pickup_blocked = false;
        if (pk.kind == PickupKind::Suit && frame.collision != nullptr && frame.collision->valid()) {
            const Vec3 suit_probe{pk.origin_goldsrc.x, pk.origin_goldsrc.y, pk.origin_goldsrc.z + 24.0f};
            const auto los_tr = frame.collision->trace_hull(frame.player_origin_goldsrc, suit_probe, 0u);
            pickup_blocked = (los_tr.fraction < 0.92f && !los_tr.start_solid);
        }
        if (!pickup_blocked && (dx * dx + dy * dy + dz * dz <= reach * reach)) {
            // Single-player Campaign & Hazard Course (!is_deathmatch_) consume pickups permanently!
            pk.respawn_timer = (!is_deathmatch_ || !pk.dispenser.empty() || pk.kind == PickupKind::Suit)
                ? kPickupTaken
                : 20.0f;
            emit_pickup_slice(pk, false);
            if (pk.amount > 0 || pk.kind == PickupKind::Weapon ||
                pk.kind == PickupKind::Suit || pk.kind == PickupKind::LongJump) {
                pickup_events_.push_back({pk.kind, pk.weapon, pk.amount});
            }
            for (const auto& extra : pk.extra_items) {
                pickup_events_.push_back(extra);
            }
            sound_events_.push_back({
                (pk.kind == PickupKind::Suit)
                    ? "fvox/bell.wav"
                    : ((pk.kind == PickupKind::Health || pk.kind == PickupKind::Battery)
                           ? "items/smallmedkit1.wav"
                           : "items/gunpickup2.wav"),
                physics::BspCollisionWorld::goldsrc_to_yup(pk.origin_goldsrc),
                (pk.kind == PickupKind::Suit) ? 0.95f : 0.85f,
                1.0f,
                false
            });
            if (pk.kind == PickupKind::Suit) {
                player_has_suit_ = true;
                global_states_["suit_equipped"] = 1;
                sentence_events_.push_back({"HEV_AAx", physics::BspCollisionWorld::goldsrc_to_yup(pk.origin_goldsrc), 0.95f, false});
            }
            if (!pk.target.empty()) {
                fire_target(pk.target);
            }
        }
    }
}

void WorldSimulation::take_teleport(BrushEntity& ent) {
    if (ent.cooldown > 0.0f || ent.target.empty() || !is_master_triggered(ent.master)) return;
    const auto dest = std::find_if(teleport_dests_.begin(), teleport_dests_.end(), [&](const auto& d) { return d.targetname == ent.target; });
    if (dest == teleport_dests_.end()) return;
    ent.cooldown = ent.wait_seconds;
    teleport_events_.push_back({dest->origin_goldsrc, dest->yaw_radians});
    sound_events_.push_back({"debris/beamstart7.wav", physics::BspCollisionWorld::goldsrc_to_yup(dest->origin_goldsrc), 0.9f, 1.0f, false});
}

} // namespace gsr::world
