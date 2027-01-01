#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"
#include "gsr/formats/mdl10.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::world {

using namespace sim_detail;

namespace {

f32 wrap_angle_pi(f32 a) noexcept {
    while (a > math::kPi) a -= 2.0f * math::kPi;
    while (a < -math::kPi) a += 2.0f * math::kPi;
    return a;
}

const std::array<formats::MdlBoneMatrix, 1>& single_identity_bone() noexcept {
    static constexpr std::array<formats::MdlBoneMatrix, 1> kIdent = {{
        {{{1.0f, 0.0f, 0.0f, 0.0f},
          {0.0f, 1.0f, 0.0f, 0.0f},
          {0.0f, 0.0f, 1.0f, 0.0f}}}
    }};
    return kIdent;
}

} // namespace

void WorldSimulation::dismount_vehicle_and_turret() noexcept {
    if (controlled_vehicle_id_ > 0) {
        for (auto& e : entities_) {
            if (e.id == controlled_vehicle_id_ && e.kind == BrushEntityKind::Vehicle) {
                // Coast vehicle down to stop when driver steps off
                e.moving = false;
                e.cur_speed = 0.0f;
            }
        }
    }
    controlled_vehicle_id_ = -1;
    controlled_controls_id_ = -1;
    controlled_turret_id_ = -1;
    controlled_vehicle_gear_ = 0;
    vehicle_gear_cooldown_ = 0.0f;
}

f32 WorldSimulation::controlled_vehicle_speed() const noexcept {
    if (controlled_vehicle_id_ <= 0) return 0.0f;
    for (const auto& e : entities_) {
        if (e.id == controlled_vehicle_id_) {
            return e.reverse_gear ? -e.cur_speed : e.cur_speed;
        }
    }
    return 0.0f;
}

std::vector<TurretFireEvent> WorldSimulation::take_turret_fire_events() {
    std::vector<TurretFireEvent> out;
    out.swap(turret_fire_events_);
    return out;
}

Vec3 WorldSimulation::entity_angle_delta_deg(i32 entity_id) const noexcept {
    if (entity_id <= 0) return {0.0f, 0.0f, 0.0f};
    for (const auto& ent : entities_) {
        if (ent.id == entity_id) {
            return ent.frame_angle_delta_deg;
        }
    }
    return {0.0f, 0.0f, 0.0f};
}

i32 WorldSimulation::lookup_prev_path_node(i32 node_index) const noexcept {
    if (node_index < 0 || static_cast<std::size_t>(node_index) >= path_nodes_.size()) {
        return -1;
    }
    const std::string& cur_name = path_nodes_[static_cast<std::size_t>(node_index)].targetname;
    if (cur_name.empty()) return -1;
    for (std::size_t i = 0; i < path_nodes_.size(); ++i) {
        if (static_cast<i32>(i) == node_index) continue;
        const auto& pn = path_nodes_[i];
        const std::string& next_name = (pn.use_altpath && !pn.altpath.empty()) ? pn.altpath : pn.target;
        if (next_name == cur_name) {
            return static_cast<i32>(i);
        }
    }
    return -1;
}

void WorldSimulation::reset_for_new_round() {
    dismount_vehicle_and_turret();
    turret_fire_events_.clear();
    pending_fires_.clear();
    damage_events_.clear();
    push_events_.clear();

    if (initial_entities_.size() != entities_.size()) {
        return;
    }

    if (initial_path_nodes_.size() == path_nodes_.size()) {
        path_nodes_ = initial_path_nodes_;
    }

    for (auto& pk : pickups_) {
        if (pk.crate_id == 0 || pk.in_crate) continue;
        pk.in_crate = true; // Its crate is whole again
        pk.respawn_timer = kPickupTaken;
        emit_pickup_slice(pk, false);
    }

    for (std::size_t i = 0; i < entities_.size(); ++i) {
        const BrushEntity prev = entities_[i];
        entities_[i] = initial_entities_[i];
        const BrushEntity& cur = entities_[i];

        const bool geom_changed =
            (prev.broken != cur.broken) ||
            (prev.killed != cur.killed) ||
            (prev.solid != cur.solid) ||
            (prev.start_invisible != cur.start_invisible) ||
            (std::abs(prev.progress - cur.progress) > 1e-4f) ||
            (std::abs(prev.cur_angle_deg - cur.cur_angle_deg) > 1e-4f) ||
            (std::abs(prev.cur_yaw_radians - cur.cur_yaw_radians) > 1e-4f) ||
            (std::abs(prev.tank_pitch_radians - cur.tank_pitch_radians) > 1e-4f) ||
            (std::abs(prev.offset_g.x - cur.offset_g.x) > 1e-4f) ||
            (std::abs(prev.offset_g.y - cur.offset_g.y) > 1e-4f) ||
            (std::abs(prev.offset_g.z - cur.offset_g.z) > 1e-4f);

        if (geom_changed && !cur.base_vertices.empty()) {
            if (cur.broken || cur.killed || cur.start_invisible ||
                (cur.kind == BrushEntityKind::WallToggle && !cur.solid)) {
                emit_collapsed_slice(cur);
            } else {
                emit_dirty_slice(cur);
            }
        }
        if (prev.tex_frame != cur.tex_frame) {
            submodel_tex_frame_events_.push_back({cur.submodel_index, cur.tex_frame});
        }
    }

    for (auto& mm : multi_managers_) {
        mm.running_timer = 0.0f;
    }
    for (auto& rl : trigger_relays_) {
        rl.fired = false;
    }
    for (auto& tc : trigger_counters_) {
        tc.current_count = 0;
        tc.fired = false;
    }
    for (auto& sl : switchable_lights_) {
        sl.killed = false;
        sl.active = sl.initial_active;
    }
    for (auto& ts : toggle_sprites_) {
        ts.killed = false;
        if (ts.active != ts.initial_active) {
            ts.active = ts.initial_active;
            sprite_toggle_events_.push_back({ts.sprite_index, ts.active});
        }
    }
    map_fog_ = initial_map_fog_;
    env_fx_ = initial_env_fx_;
    multisources_ = initial_multisources_;
    for (std::size_t i = 0; i < ambients_.size(); ++i) {
        const AmbientEmitter prev = std::exchange(ambients_[i], initial_ambients_[i]);
        const AmbientEmitter& amb = ambients_[i];
        if (prev.playing == amb.playing) continue;
        sound_events_.push_back({amb.sound_path, amb.position_yup, amb.playing ? amb.volume : 0.0f, 1.0f, !amb.play_everywhere,
                                 amb.id, !amb.playing, amb.playing});
    }
    for (auto& cam : cameras_) cam.active = false;
    view_camera_ = -1;
}

// A train without `func_traincontrols` is driven from anywhere on it, like those of On a Rail. Returns its id, or -1.
i32 WorldSimulation::train_driven_from_deck(Vec3 player_origin_goldsrc, f32 half_height) const noexcept {
    for (const auto& train : entities_) {
        if (train.killed || !train.solid || train.kind != BrushEntityKind::TrackTrain) continue;
        if ((train.spawnflags & 2) != 0) continue; // SF_TRACKTRAIN_NOCONTROL
        const Vec3 d = math::sub(player_origin_goldsrc, math::add(train.ref_point, train.offset_g));
        const f32 c = std::cos(train.cur_yaw_radians);
        const f32 s = std::sin(train.cur_yaw_radians);
        const Vec3 at = math::add(train.ref_point, {d.x * c + d.y * s, d.y * c - d.x * s, d.z - half_height});
        if (at.x < train.base_mins_goldsrc.x || at.x > train.base_maxs_goldsrc.x || at.y < train.base_mins_goldsrc.y ||
            at.y > train.base_maxs_goldsrc.y || at.z < train.base_mins_goldsrc.z || at.z > train.base_maxs_goldsrc.z + 36.0f) continue;
        const bool has_controls = std::any_of(entities_.begin(), entities_.end(), [&](const BrushEntity& ctrl) {
            return !ctrl.killed && ctrl.kind == BrushEntityKind::TrainControls && ctrl.target == train.targetname;
        });
        if (!has_controls) return train.id;
    }
    return -1;
}

bool WorldSimulation::try_toggle_vehicle_or_turret_use(
    Vec3 player_origin_goldsrc,
    Vec3 player_eye_yup,
    Vec3 look_dir_yup,
    bool player_crouching
) {
    // Pressing +use while already controlling a vehicle or turret dismounts immediately
    if (controlled_vehicle_id_ > 0 || controlled_turret_id_ > 0) {
        sound_events_.push_back({"buttons/lightswitch2.wav", player_eye_yup, 0.70f, 0.95f, false});
        dismount_vehicle_and_turret();
        return true;
    }

    const f32 half_h = player_crouching ? 18.0f : 36.0f;
    const Vec3 p_min{player_origin_goldsrc.x - 18.0f, player_origin_goldsrc.y - 18.0f, player_origin_goldsrc.z - half_h};
    const Vec3 p_max{player_origin_goldsrc.x + 18.0f, player_origin_goldsrc.y + 18.0f, player_origin_goldsrc.z + half_h};

    auto find_vehicle_by_target = [&](std::string_view tgt, BrushEntityKind expected_kind) -> BrushEntity* {
        if (tgt.empty()) return nullptr;
        for (auto& v : entities_) {
            if (!v.killed && v.kind == expected_kind && v.targetname == tgt) {
                return &v;
            }
        }
        return nullptr;
    };

    const auto take_controls = [&](const BrushEntity& veh, i32 controls_id) {
        controlled_vehicle_id_ = veh.id;
        controlled_controls_id_ = controls_id;
        controlled_vehicle_gear_ = veh.moving
            ? (veh.reverse_gear ? -1 : std::clamp(static_cast<int>(std::round((veh.cur_speed / std::max(1.0f, veh.speed)) * 4.0f)), 1, 4))
            : 0;
        vehicle_gear_cooldown_ = 0.0f;
        sound_events_.push_back({"plats/train_use1.wav", entity_center_yup(veh), 0.80f, 1.0f, true});
    };

    // 1. Check `func_traincontrols` & `func_vehiclecontrols` brush volumes overlapping the player
    for (const auto& ctrl : entities_) {
        if (ctrl.killed) continue;
        if (ctrl.kind != BrushEntityKind::TrainControls && ctrl.kind != BrushEntityKind::VehicleControls) {
            continue;
        }
        const BrushEntityKind want_kind = (ctrl.kind == BrushEntityKind::TrainControls)
            ? BrushEntityKind::TrackTrain
            : BrushEntityKind::Vehicle;
        BrushEntity* veh = find_vehicle_by_target(ctrl.target, want_kind);
        if (veh == nullptr) continue;

        // Controls brush follows the parent train/vehicle offset & yaw!
        Vec3 cmin = math::add(ctrl.base_mins_goldsrc, veh->offset_g);
        Vec3 cmax = math::add(ctrl.base_maxs_goldsrc, veh->offset_g);
        if (veh->yaw_follow && std::abs(veh->cur_yaw_radians) > 1e-4f) {
            rotate_aabb_xy(
                ctrl.base_mins_goldsrc, ctrl.base_maxs_goldsrc, veh->ref_point, veh->cur_yaw_radians, veh->offset_g, cmin, cmax
            );
        }
        const Vec3 pad_min{cmin.x - 12.0f, cmin.y - 12.0f, cmin.z - 16.0f};
        const Vec3 pad_max{cmax.x + 12.0f, cmax.y + 12.0f, cmax.z + 24.0f};
        if (aabb_overlaps(p_min, p_max, pad_min, pad_max)) {
            if (want_kind == BrushEntityKind::TrackTrain && (veh->spawnflags & 2) != 0) {
                continue; // SF_TRACKTRAIN_NOCONTROL
            }
            take_controls(*veh, ctrl.id);
            return true;
        }
    }

    const i32 train_id = train_driven_from_deck(player_origin_goldsrc, half_h);
    for (const auto& train : entities_) {
        if (train.id != train_id) continue;
        take_controls(train, -1);
        return true;
    }

    // 1b. Direct deck mount for `func_vehicle` when map author placed no separate `func_vehiclecontrols`
    for (auto& veh : entities_) {
        if (veh.killed || veh.kind != BrushEntityKind::Vehicle) continue;
        bool has_explicit_controls = false;
        if (!veh.targetname.empty()) {
            for (const auto& c : entities_) {
                if (!c.killed && c.kind == BrushEntityKind::VehicleControls && c.target == veh.targetname) {
                    has_explicit_controls = true;
                    break;
                }
            }
        }
        if (has_explicit_controls) continue;
        Vec3 vmin{}, vmax{};
        entity_world_aabb(veh, vmin, vmax);
        const Vec3 deck_min{vmin.x - 16.0f, vmin.y - 16.0f, vmin.z - 8.0f};
        const Vec3 deck_max{vmax.x + 16.0f, vmax.y + 16.0f, vmax.z + 56.0f};
        if (aabb_overlaps(p_min, p_max, deck_min, deck_max)) {
            controlled_vehicle_id_ = veh.id;
            controlled_controls_id_ = -1;
            controlled_vehicle_gear_ = 0;
            vehicle_gear_cooldown_ = 0.0f;
            sound_events_.push_back({"plats/vehicle_start1.wav", entity_center_yup(veh), 0.80f, 1.0f, true});
            return true;
        }
    }

    // 2. Check `func_tankcontrols` brush volumes overlapping the player (HL1 CFuncTankControls)
    for (const auto& ctrl : entities_) {
        if (ctrl.killed || ctrl.kind != BrushEntityKind::TankControls) continue;
        if (!is_master_triggered(ctrl.master)) continue;
        BrushEntity* tank = find_vehicle_by_target(ctrl.target, BrushEntityKind::Tank);
        if (tank == nullptr || tank->tank_kind == TankWeaponKind::MortarField) continue;
        if (!is_master_triggered(tank->master)) continue;

        Vec3 cmin{}, cmax{};
        entity_world_aabb(ctrl, cmin, cmax);
        const Vec3 pad_min{cmin.x - 12.0f, cmin.y - 12.0f, cmin.z - 16.0f};
        const Vec3 pad_max{cmax.x + 12.0f, cmax.y + 12.0f, cmax.z + 24.0f};
        if (aabb_overlaps(p_min, p_max, pad_min, pad_max)) {
            controlled_turret_id_ = tank->id;
            controlled_controls_id_ = ctrl.id;
            sound_events_.push_back({"weapons/mine_deploy.wav", entity_center_yup(*tank), 0.78f, 1.0f, true});
            return true;
        }
    }

    // 2b. Check directly controllable mounted weapons/turrets (`SF_TANK_CANCONTROL`, flag 32)
    BrushEntity* best_turret = nullptr;
    f32 best_score = 1e9f;
    for (auto& ent : entities_) {
        if (ent.killed || ent.kind != BrushEntityKind::Tank || !ent.tank_controllable) {
            continue;
        }
        if (!is_master_triggered(ent.master)) {
            continue;
        }
        const Vec3 center_y = entity_center_yup(ent);
        const Vec3 to_t{
            center_y.x - player_eye_yup.x,
            center_y.y - player_eye_yup.y,
            center_y.z - player_eye_yup.z
        };
        const f32 dist = math::length(to_t);
        if (dist <= 104.0f) {
            const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
            const f32 facing = math::dot({to_t.x * inv, to_t.y * inv, to_t.z * inv}, look_dir_yup);
            if (facing > 0.20f || dist < 52.0f) {
                const f32 score = dist - facing * 36.0f;
                if (score < best_score) {
                    best_score = score;
                    best_turret = &ent;
                }
            }
        }
    }

    if (best_turret != nullptr) {
        controlled_turret_id_ = best_turret->id;
        controlled_controls_id_ = -1;
        sound_events_.push_back({"weapons/mine_deploy.wav", entity_center_yup(*best_turret), 0.78f, 1.0f, true});
        return true;
    }

    return false;
}

void WorldSimulation::step_vehicles_and_turrets(
    Vec3 player_origin_goldsrc,
    Vec3 player_eye_yup,
    Vec3 look_dir_yup,
    f32 dt,
    const physics::BspCollisionWorld* collision,
    bool player_crouching
) {
    if (vehicle_gear_cooldown_ > 0.0f) {
        vehicle_gear_cooldown_ = std::max(0.0f, vehicle_gear_cooldown_ - dt);
    }

    // Surface `has_nearby_usable_` prompt when standing at vehicle controls or facing a controllable turret
    if (controlled_vehicle_id_ <= 0 && controlled_turret_id_ <= 0) {
        const f32 half_h = player_crouching ? 18.0f : 36.0f;
        if (train_driven_from_deck(player_origin_goldsrc, half_h) > 0) has_nearby_usable_ = true;
        const Vec3 p_min{player_origin_goldsrc.x - 18.0f, player_origin_goldsrc.y - 18.0f, player_origin_goldsrc.z - half_h};
        const Vec3 p_max{player_origin_goldsrc.x + 18.0f, player_origin_goldsrc.y + 18.0f, player_origin_goldsrc.z + half_h};
        for (const auto& e : entities_) {
            if (e.killed) continue;
            if (e.kind == BrushEntityKind::TrainControls || e.kind == BrushEntityKind::VehicleControls) {
                const BrushEntity* parent_veh = nullptr;
                for (const auto& v : entities_) {
                    if (!v.killed && v.targetname == e.target &&
                        (v.kind == BrushEntityKind::TrackTrain || v.kind == BrushEntityKind::Vehicle)) {
                        parent_veh = &v;
                        break;
                    }
                }
                Vec3 cmin = e.base_mins_goldsrc;
                Vec3 cmax = e.base_maxs_goldsrc;
                if (parent_veh != nullptr) {
                    if (parent_veh->yaw_follow && std::abs(parent_veh->cur_yaw_radians) > 1e-4f) {
                        rotate_aabb_xy(
                            e.base_mins_goldsrc, e.base_maxs_goldsrc,
                            parent_veh->ref_point, parent_veh->cur_yaw_radians, parent_veh->offset_g, cmin, cmax
                        );
                    } else {
                        cmin = math::add(cmin, parent_veh->offset_g);
                        cmax = math::add(cmax, parent_veh->offset_g);
                    }
                }
                if (aabb_overlaps(p_min, p_max, {cmin.x - 12.0f, cmin.y - 12.0f, cmin.z - 16.0f},
                                                {cmax.x + 12.0f, cmax.y + 12.0f, cmax.z + 24.0f})) {
                    has_nearby_usable_ = true;
                    break;
                }
            } else if (e.kind == BrushEntityKind::TankControls) {
                Vec3 cmin{}, cmax{};
                entity_world_aabb(e, cmin, cmax);
                if (aabb_overlaps(p_min, p_max, {cmin.x - 12.0f, cmin.y - 12.0f, cmin.z - 16.0f},
                                                {cmax.x + 12.0f, cmax.y + 12.0f, cmax.z + 24.0f})) {
                    has_nearby_usable_ = true;
                    break;
                }
            } else if (e.kind == BrushEntityKind::Tank && e.tank_controllable) {
                const Vec3 cy = entity_center_yup(e);
                if (math::length(math::sub(cy, player_eye_yup)) <= 104.0f) {
                    has_nearby_usable_ = true;
                    break;
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 1. Active Player Vehicle Control (`func_tracktrain` gears or `func_vehicle` driving)
    // -------------------------------------------------------------------------
    if (controlled_vehicle_id_ > 0) {
        BrushEntity* veh = nullptr;
        for (auto& e : entities_) {
            if (!e.killed && e.id == controlled_vehicle_id_) {
                veh = &e;
                break;
            }
        }
        if (veh == nullptr || vehicle_input_.jump_pressed) {
            dismount_vehicle_and_turret();
        } else {
            // Auto-dismount if player walked off the vehicle deck / control stand (> 160u away)
            Vec3 vmin{}, vmax{};
            entity_world_aabb(*veh, vmin, vmax);
            const Vec3 pad_min{vmin.x - 72.0f, vmin.y - 72.0f, vmin.z - 48.0f};
            const Vec3 pad_max{vmax.x + 72.0f, vmax.y + 72.0f, vmax.z + 96.0f};
            if (player_origin_goldsrc.x < pad_min.x || player_origin_goldsrc.x > pad_max.x ||
                player_origin_goldsrc.y < pad_min.y || player_origin_goldsrc.y > pad_max.y ||
                player_origin_goldsrc.z < pad_min.z || player_origin_goldsrc.z > pad_max.z) {
                dismount_vehicle_and_turret();
            } else {
                // Step throttle gear (-1 = reverse, 0 = neutral/stop, 1..4 = 25%, 50%, 75%, 100%)
                if (vehicle_gear_cooldown_ <= 0.0f) {
                    int next_gear = controlled_vehicle_gear_;
                    if (vehicle_input_.forward > 0.35f && controlled_vehicle_gear_ < 4) {
                        ++next_gear;
                    } else if (vehicle_input_.forward < -0.35f && controlled_vehicle_gear_ > -1) {
                        const bool no_reverse = (veh->kind == BrushEntityKind::TrackTrain) && ((veh->spawnflags & 4) != 0); // SF_TRACKTRAIN_FORWARDONLY
                        const int min_gear = no_reverse ? 0 : -1;
                        if (controlled_vehicle_gear_ > min_gear) {
                            --next_gear;
                        }
                    }
                    if (next_gear != controlled_vehicle_gear_) {
                        const int prev_gear = controlled_vehicle_gear_;
                        controlled_vehicle_gear_ = next_gear;
                        vehicle_gear_cooldown_ = 0.26f;

                        if (veh->kind == BrushEntityKind::TrackTrain) {
                            // If switching between forward and reverse on a tracktrain, flip `cur_node` <-> `next_node`!
                            const bool was_rev = veh->reverse_gear;
                            const bool now_rev = (controlled_vehicle_gear_ < 0);
                            if (controlled_vehicle_gear_ == 0) {
                                veh->cur_speed = 0.0f;
                                veh->moving = false;
                            } else {
                                if (was_rev != now_rev) {
                                    if (now_rev) {
                                        if (veh->cur_node >= 0) {
                                            const i32 prev_n = lookup_prev_path_node(veh->next_node >= 0 ? veh->next_node : veh->cur_node);
                                            veh->next_node = (prev_n >= 0) ? prev_n : veh->cur_node;
                                        }
                                    } else {
                                        if (veh->cur_node >= 0 && static_cast<std::size_t>(veh->cur_node) < path_nodes_.size()) {
                                            const auto& cn = path_nodes_[static_cast<std::size_t>(veh->cur_node)];
                                            const std::string& nxt = (cn.use_altpath && !cn.altpath.empty()) ? cn.altpath : cn.target;
                                            const i32 fwd_n = lookup_path_node(nxt);
                                            if (fwd_n >= 0) veh->next_node = fwd_n;
                                        }
                                    }
                                    veh->reverse_gear = now_rev;
                                }
                                const f32 gear_frac = (controlled_vehicle_gear_ < 0)
                                    ? 0.50f
                                    : (0.25f * static_cast<f32>(controlled_vehicle_gear_));
                                veh->cur_speed = veh->speed * gear_frac;
                                veh->moving = (veh->next_node >= 0);
                                veh->wait_timer = 0.0f;
                            }
                            const f32 pitch = 0.85f + 0.08f * static_cast<f32>(std::abs(controlled_vehicle_gear_));
                            sound_events_.push_back({
                                (controlled_vehicle_gear_ == 0 && prev_gear != 0) ? "plats/ttrain_brake1.wav" : "plats/ttrain_start1.wav",
                                entity_center_yup(*veh), 0.78f, pitch, true
                            });
                        }
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 2. Step Free-Steering `func_vehicle` Entities (CS 1.6 APC / Jeep Physics)
    // -------------------------------------------------------------------------
    for (auto& ent : entities_) {
        if (ent.killed || ent.kind != BrushEntityKind::Vehicle) continue;

        const bool is_driven = (controlled_vehicle_id_ == ent.id);
        f32 target_signed_spd = 0.0f;
        if (is_driven && controlled_vehicle_gear_ != 0) {
            const f32 frac = (controlled_vehicle_gear_ < 0)
                ? -0.45f
                : (0.25f * static_cast<f32>(controlled_vehicle_gear_));
            target_signed_spd = ent.speed * frac;
        }

        f32 signed_spd = ent.reverse_gear ? -ent.cur_speed : ent.cur_speed;
        const f32 accel = (std::abs(target_signed_spd) > std::abs(signed_spd)) ? (ent.speed * 1.4f) : (ent.speed * 2.2f);
        if (signed_spd < target_signed_spd) {
            signed_spd = std::min(target_signed_spd, signed_spd + accel * dt);
        } else if (signed_spd > target_signed_spd) {
            signed_spd = std::max(target_signed_spd, signed_spd - accel * dt);
        }
        if (std::abs(signed_spd) < 0.5f && target_signed_spd == 0.0f) {
            signed_spd = 0.0f;
        }

        ent.reverse_gear = (signed_spd < 0.0f);
        ent.cur_speed = std::abs(signed_spd);
        ent.moving = (ent.cur_speed > 0.5f);

        if (!ent.moving && (!is_driven || std::abs(vehicle_input_.right) < 0.05f)) {
            continue;
        }

        const Vec3 old_ofs = ent.offset_g;
        const f32 old_yaw = ent.cur_yaw_radians;

        // Steer yaw proportional to steering input and travel direction
        if (is_driven && std::abs(vehicle_input_.right) > 0.05f && ent.cur_speed > 4.0f) {
            const f32 turn_rate = 1.65f * std::clamp(ent.cur_speed / std::max(60.0f, ent.speed * 0.5f), 0.25f, 1.15f);
            const f32 dir_sign = (signed_spd >= 0.0f) ? -1.0f : 1.0f; // GoldSrc +Z CCW: right>0 turns CW (-yaw)
            ent.cur_yaw_radians = wrap_angle_pi(ent.cur_yaw_radians + dir_sign * vehicle_input_.right * turn_rate * dt);
        }

        // GoldSrc func_vehicle faces along (base_yaw + cur_yaw); default Hammer orientation faces -X (+pi) like TrackTrain
        const f32 heading = ent.cur_yaw_radians - math::kPi;
        const Vec3 fwd_g{std::cos(heading), std::sin(heading), 0.0f};
        Vec3 step_delta{fwd_g.x * signed_spd * dt, fwd_g.y * signed_spd * dt, 0.0f};

        if (collision != nullptr && collision->valid() && (std::abs(step_delta.x) > 1e-5f || std::abs(step_delta.y) > 1e-5f)) {
            const Vec3 cur_center{
                ent.ref_point.x + ent.offset_g.x,
                ent.ref_point.y + ent.offset_g.y,
                ent.ref_point.z + ent.offset_g.z + 18.0f
            };
            const f32 bumper = ent.vehicle_length * 0.5f * ((signed_spd >= 0.0f) ? 1.0f : -1.0f);
            const Vec3 probe_start{cur_center.x + fwd_g.x * bumper * 0.6f, cur_center.y + fwd_g.y * bumper * 0.6f, cur_center.z};
            const Vec3 probe_end{probe_start.x + step_delta.x + fwd_g.x * (bumper * 0.4f),
                                 probe_start.y + step_delta.y + fwd_g.y * (bumper * 0.4f),
                                 probe_start.z};
            const auto wtr = collision->trace_hull(probe_start, probe_end, 0u);
            if (wtr.fraction < 1.0f && wtr.hit_entity_id != ent.id && std::abs(wtr.plane_normal.z) < 0.5f) {
                // Slide or stop cleanly against world walls
                const f32 vn = step_delta.x * wtr.plane_normal.x + step_delta.y * wtr.plane_normal.y;
                if (vn < 0.0f) {
                    step_delta.x -= wtr.plane_normal.x * vn;
                    step_delta.y -= wtr.plane_normal.y * vn;
                    ent.cur_speed *= 0.65f;
                }
            }

            // Follow terrain height smoothly under vehicle chassis
            const Vec3 floor_probe_top{cur_center.x + step_delta.x, cur_center.y + step_delta.y, ent.base_mins_goldsrc.z + ent.offset_g.z + 24.0f};
            const Vec3 floor_probe_bot{floor_probe_top.x, floor_probe_top.y, floor_probe_top.z - 64.0f};
            const auto ftr = collision->trace_hull(floor_probe_top, floor_probe_bot, 0u);
            if (!ftr.all_solid && ftr.fraction < 1.0f && ftr.hit_entity_id != ent.id && ftr.plane_normal.z >= 0.65f) {
                const f32 target_min_z = ftr.end_pos.z + ent.height_offset;
                const f32 cur_min_z = ent.base_mins_goldsrc.z + ent.offset_g.z;
                const f32 dz = std::clamp(target_min_z - cur_min_z, -180.0f * dt, 180.0f * dt);
                step_delta.z = dz;
            }
        }

        ent.offset_g = math::add(ent.offset_g, step_delta);
        ent.frame_delta = math::sub(ent.offset_g, old_ofs);
        ent.frame_yaw_delta = wrap_angle_pi(ent.cur_yaw_radians - old_yaw);
        ent.frame_angle_delta_deg = {0.0f, ent.frame_yaw_delta * (180.0f / math::kPi), 0.0f};
        if (math::length(ent.frame_delta) > 1e-5f || std::abs(ent.frame_yaw_delta) > 1e-5f) {
            emit_dirty_slice(ent);
        }
    }

    // -------------------------------------------------------------------------
    // 3. Step Mounted Weapons & Autonomous Turrets (`func_tank*`)
    // -------------------------------------------------------------------------
    const Vec3 look_g = physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup);
    const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(player_eye_yup);

    for (auto& ent : entities_) {
        if (ent.killed || ent.kind != BrushEntityKind::Tank || ent.tank_kind == TankWeaponKind::MortarField) {
            continue;
        }
        if (ent.tank_fire_cooldown > 0.0f) {
            ent.tank_fire_cooldown = std::max(0.0f, ent.tank_fire_cooldown - dt);
        }

        const bool player_mounted = (controlled_turret_id_ == ent.id);
        if (player_mounted) {
            bool in_controls = false;
            if (controlled_controls_id_ > 0) {
                for (const auto& ctrl : entities_) {
                    if (!ctrl.killed && ctrl.id == controlled_controls_id_ && ctrl.kind == BrushEntityKind::TankControls) {
                        Vec3 cmin{}, cmax{};
                        entity_world_aabb(ctrl, cmin, cmax);
                        const f32 half_h = player_crouching ? 18.0f : 36.0f;
                        const Vec3 p_min{player_origin_goldsrc.x - 18.0f, player_origin_goldsrc.y - 18.0f, player_origin_goldsrc.z - half_h};
                        const Vec3 p_max{player_origin_goldsrc.x + 18.0f, player_origin_goldsrc.y + 18.0f, player_origin_goldsrc.z + half_h};
                        in_controls = aabb_overlaps(
                            p_min, p_max,
                            {cmin.x - 48.0f, cmin.y - 48.0f, cmin.z - 48.0f},
                            {cmax.x + 48.0f, cmax.y + 48.0f, cmax.z + 48.0f}
                        );
                        break;
                    }
                }
            }
            const Vec3 to_player = math::sub(player_origin_goldsrc, ent.pivot_goldsrc);
            if (vehicle_input_.jump_pressed || (!in_controls && math::length(to_player) > 128.0f)) {
                dismount_vehicle_and_turret();
                continue;
            }
        } else if (!ent.active || ent.tank_controllable) {
            continue;
        }

        // Determine desired world aim point in GoldSrc space
        Vec3 aim_target_g{};
        bool wants_fire = false;
        if (player_mounted) {
            Vec3 end_g{
                eye_g.x + look_g.x * 4096.0f,
                eye_g.y + look_g.y * 4096.0f,
                eye_g.z + look_g.z * 4096.0f
            };
            if (collision != nullptr && collision->valid()) {
                const auto tr = collision->trace_hull(eye_g, end_g, 0u);
                if (tr.fraction < 1.0f && tr.hit_entity_id != ent.id) {
                    end_g = tr.end_pos;
                }
            }
            aim_target_g = end_g;
            wants_fire = vehicle_input_.fire_pressed;
        } else {
            // Autonomous AI turret (`SF_TANK_ACTIVE` & non-controllable): track player within [minRange..maxRange]
            const Vec3 target_chest{player_origin_goldsrc.x, player_origin_goldsrc.y, player_origin_goldsrc.z + 12.0f};
            const f32 dist = math::length(math::sub(target_chest, ent.pivot_goldsrc));
            if (dist < ent.tank_min_range || dist > ent.tank_max_range) {
                continue;
            }
            if (collision != nullptr && collision->valid()) {
                const auto los = collision->trace_hull(ent.pivot_goldsrc, target_chest, 0u);
                if (los.fraction < 0.96f && los.hit_entity_id != ent.id) {
                    continue;
                }
            }
            aim_target_g = target_chest;
            wants_fire = true;
        }

        const Vec3 to_aim = math::sub(aim_target_g, ent.pivot_goldsrc);
        const f32 horiz_d = std::sqrt(to_aim.x * to_aim.x + to_aim.y * to_aim.y);
        if (horiz_d < 1e-3f && std::abs(to_aim.z) < 1e-3f) {
            continue;
        }

        const f32 desired_world_yaw = std::atan2(to_aim.y, to_aim.x);
        const f32 desired_pitch = std::atan2(to_aim.z, std::max(1e-3f, horiz_d)); // +pitch = aim UP in GoldSrc +Z

        // HL1 func_tank.cpp:106: yawrange == 0 means unlimited 360-degree rotation.
        const bool unlimited_yaw = (ent.tank_yaw_range_deg <= 0.0f || ent.tank_yaw_range_deg >= 180.0f);
        const f32 max_yaw_rel = unlimited_yaw ? math::kPi : (ent.tank_yaw_range_deg * (math::kPi / 180.0f));
        const f32 max_pitch = ent.tank_pitch_range_deg * (math::kPi / 180.0f);

        const f32 rel_desired_yaw = wrap_angle_pi(desired_world_yaw - ent.base_yaw_radians);
        const f32 clamped_rel_yaw = unlimited_yaw
            ? rel_desired_yaw
            : std::clamp(rel_desired_yaw, -max_yaw_rel, max_yaw_rel);
        const f32 clamped_pitch = std::clamp(desired_pitch, -max_pitch, max_pitch);

        const f32 cur_rel_yaw = ent.cur_yaw_radians;
        const f32 old_yaw = ent.cur_yaw_radians;
        const f32 old_pitch = ent.tank_pitch_radians;

        const f32 yaw_step = std::max(10.0f, ent.tank_yaw_rate_deg) * (math::kPi / 180.0f) * dt;
        const f32 pitch_step = std::max(10.0f, ent.tank_pitch_rate_deg) * (math::kPi / 180.0f) * dt;

        const f32 yaw_err = wrap_angle_pi(clamped_rel_yaw - cur_rel_yaw);
        ent.cur_yaw_radians = wrap_angle_pi(cur_rel_yaw + std::clamp(yaw_err, -yaw_step, yaw_step));

        const f32 pitch_err = clamped_pitch - ent.tank_pitch_radians;
        ent.tank_pitch_radians = std::clamp(ent.tank_pitch_radians + std::clamp(pitch_err, -pitch_step, pitch_step), -max_pitch, max_pitch);

        ent.frame_yaw_delta = wrap_angle_pi(ent.cur_yaw_radians - old_yaw);
        ent.frame_angle_delta_deg = {
            -(ent.tank_pitch_radians - old_pitch) * (180.0f / math::kPi),
            ent.frame_yaw_delta * (180.0f / math::kPi),
            0.0f
        };

        if (std::abs(ent.frame_yaw_delta) > 1e-5f || std::abs(ent.tank_pitch_radians - old_pitch) > 1e-5f) {
            emit_dirty_slice(ent);
        }

        // Fire turret weapon when aligned (or player-mounted) and cooldown is ready!
        const bool in_arc = unlimited_yaw || (std::abs(rel_desired_yaw) <= max_yaw_rel + 0.15f);
        if (wants_fire && ent.tank_fire_cooldown <= 0.0f && (player_mounted || in_arc)) {
            const f32 rate = std::clamp(ent.tank_fire_rate, 0.25f, 30.0f);
            ent.tank_fire_cooldown = 1.0f / rate;

            const f32 world_yaw = ent.base_yaw_radians + ent.cur_yaw_radians;
            const f32 cy = std::cos(world_yaw);
            const f32 sy = std::sin(world_yaw);
            const f32 cp = std::cos(ent.tank_pitch_radians);
            const f32 sp = std::sin(ent.tank_pitch_radians);

            const Vec3 fwd{cp * cy, cp * sy, sp};
            const Vec3 right{sy, -cy, 0.0f};
            const Vec3 up{-sp * cy, -sp * sy, cp};

            const Vec3 muzzle_g{
                ent.pivot_goldsrc.x + fwd.x * ent.tank_barrel_local_g.x + right.x * ent.tank_barrel_local_g.y + up.x * ent.tank_barrel_local_g.z,
                ent.pivot_goldsrc.y + fwd.y * ent.tank_barrel_local_g.x + right.y * ent.tank_barrel_local_g.y + up.y * ent.tank_barrel_local_g.z,
                ent.pivot_goldsrc.z + fwd.z * ent.tank_barrel_local_g.x + right.z * ent.tank_barrel_local_g.y + up.z * ent.tank_barrel_local_g.z
            };

            TurretFireEvent fe{};
            fe.kind = ent.tank_kind;
            fe.turret_entity_id = ent.id;
            fe.player_controlled = player_mounted;
            fe.muzzle_pos_goldsrc = muzzle_g;
            fe.aim_dir_goldsrc = fwd;
            fe.damage = ent.tank_damage;
            fe.spread = ent.tank_spread;
            fe.range = std::max(512.0f, ent.tank_max_range);
            if (ent.tank_kind == TankWeaponKind::Mortar) {
                fe.splash_radius = std::max(160.0f, ent.tank_damage * 2.4f);
            } else if (ent.tank_kind == TankWeaponKind::Rocket) {
                fe.splash_radius = std::max(140.0f, ent.tank_damage * 2.0f);
            }
            turret_fire_events_.push_back(fe);
        }
    }
}

NpcRaycastHit WorldSimulation::raycast_npc_hitbox(
    Vec3 start_goldsrc,
    Vec3 end_goldsrc
) const noexcept {
    NpcRaycastHit best{};
    if (!std::isfinite(start_goldsrc.x) || !std::isfinite(start_goldsrc.y) || !std::isfinite(start_goldsrc.z) ||
        !std::isfinite(end_goldsrc.x) || !std::isfinite(end_goldsrc.y) || !std::isfinite(end_goldsrc.z)) {
        return best;
    }

    const auto& bones = single_identity_bone();
    formats::Mdl10Model rig{};
    formats::MdlBone root{};
    root.name = "Bip01";
    root.parent = -1;
    rig.bones.push_back(root);

    for (const auto& npc : npcs_) {
        if (!npc.alive || !npc.visible || npc.invulnerable) continue;

        const f32 r = std::max(8.0f, npc.radius);
        const f32 h = std::max(16.0f, npc.height);

        rig.hitboxes.clear();
        if (h <= 36.0f) {
            // Low-profile creature (headcrab / houndeye / baby alien): core head/body + legs
            rig.hitboxes.push_back({0, formats::kHitGroupHead,    {-r * 0.65f, -r * 0.65f, h * 0.45f}, {r * 0.65f, r * 0.65f, h}});
            rig.hitboxes.push_back({0, formats::kHitGroupStomach, {-r,         -r,         0.0f},      {r,         r,         h * 0.45f}});
        } else {
            // Full GoldSrc 7-hitgroup OBB skeleton scaled to `npc.radius` & `npc.height` (origin at feet z=0)
            const f32 torso_r = r * 0.68f;
            rig.hitboxes = {
                {0, formats::kHitGroupHead,     {-r * 0.62f, -r * 0.62f, h * 0.78f}, { r * 0.62f,  r * 0.62f, h}},
                {0, formats::kHitGroupChest,    {-torso_r,   -torso_r,   h * 0.55f}, { torso_r,    torso_r,   h * 0.78f}},
                {0, formats::kHitGroupStomach,  {-torso_r,   -torso_r,   h * 0.36f}, { torso_r,    torso_r,   h * 0.55f}},
                {0, formats::kHitGroupLeftArm,  {-r * 0.58f,  torso_r,   h * 0.48f}, { r * 0.58f,  r,         h * 0.78f}},
                {0, formats::kHitGroupRightArm, {-r * 0.58f, -r,         h * 0.48f}, { r * 0.58f, -torso_r,   h * 0.78f}},
                {0, formats::kHitGroupLeftLeg,  {-torso_r,    0.0f,      0.0f},      { torso_r,    r * 0.90f, h * 0.36f}},
                {0, formats::kHitGroupRightLeg, {-torso_r,   -r * 0.90f, 0.0f},      { torso_r,    0.0f,      h * 0.36f}}
            };
        }

        const auto hit = formats::raycast_mdl10_hitboxes_goldsrc(
            rig,
            bones,
            npc.origin_goldsrc,
            npc.yaw_radians,
            start_goldsrc,
            end_goldsrc
        );
        if (hit.hit && hit.fraction < best.fraction) {
            best.hit = true;
            best.npc_id = npc.id;
            best.fraction = hit.fraction;
            best.hitgroup = hit.hitgroup;
            best.damage_multiplier = formats::hitgroup_damage_multiplier_goldsrc(hit.hitgroup);
            best.hit_pos_goldsrc = hit.hit_point_goldsrc;
            best.hit_normal_goldsrc = hit.hit_normal_goldsrc;
        }
    }

    return best;
}

} // namespace gsr::world
