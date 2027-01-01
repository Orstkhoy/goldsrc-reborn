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

namespace {

// Authentic Quake / Half-Life 1 built-in lightstyle animation strings (0..11), evaluated at 10 Hz.
constexpr std::array<std::string_view, 12> kGoldSrcLightstyles = {{
    "m",                                                     // 0: normal
    "mmnmmommommnonmmonqnmmo",                               // 1: FLICKER (first variety)
    "abcdefghijklmnopqrstuvwxyzyxwvutsrqponmlkjihgfedcba",   // 2: SLOW STRONG PULSE
    "mmmmmaaaaammmmmaaaaaabcdefgabcdefg",                    // 3: CANDLE (first variety)
    "mamamamamama",                                          // 4: FAST STROBE
    "jklmnopqrstuvwxyzyxwvutsrqponmlkj",                     // 5: GENTLE PULSE 1
    "nmonqnmomnmomomno",                                     // 6: FLICKER (second variety)
    "mmmaaaabcdefgmmmmaaaammmaamm",                          // 7: CANDLE (second variety)
    "mmmaaammmaaammmabcdefaaaammmmabcdefmmmaaaa",            // 8: CANDLE (third variety)
    "aaaaaaaazzzzzzzz",                                      // 9: SLOW STROBE (4 fps)
    "mmamammmmammamamaaamammma",                             // 10: FLUORESCENT FLICKER
    "abcdefghijklmnopqrrqponmlkjihgfedcba"                   // 11: SLOW PULSE NOT FADE TO BLACK
}};

} // namespace

std::array<f32, 12> evaluate_goldsrc_lightstyles(f32 time_seconds) noexcept {
    std::array<f32, 12> out{};
    const f32 safe_time = std::isfinite(time_seconds) ? std::clamp(time_seconds, 0.0f, 1e9f) : 0.0f;
    const u64 frame = static_cast<u64>(safe_time * 10.0f);
    for (std::size_t i = 0; i < kGoldSrcLightstyles.size(); ++i) {
        const std::string_view pat = kGoldSrcLightstyles[i];
        if (pat.empty()) {
            out[i] = 1.0f;
            continue;
        }
        const char ch = pat[frame % pat.size()];
        const int idx = std::clamp(static_cast<int>(ch) - static_cast<int>('a'), 0, 25);
        // 'm' (12) == 1.0f normal brightness
        out[i] = static_cast<f32>(idx) / 12.0f;
    }
    return out;
}

void WorldSimulation::evaluate_lightstyle_scales_64(f32 time_seconds, std::span<f32, 64> out_scales) const noexcept {
    for (u32 s = 0u; s < 64u; ++s) {
        out_scales[s] = formats::evaluate_goldsrc_lightstyle_scale(
            formats::default_goldsrc_lightstyle_pattern(s),
            time_seconds
        );
    }
    for (const auto& sl : switchable_lights_) {
        if (sl.style == 0u || sl.style >= 64u) continue;
        if (sl.killed || !sl.active) {
            out_scales[sl.style] = 0.0f;
        } else if (!sl.pattern.empty()) {
            out_scales[sl.style] = formats::evaluate_goldsrc_lightstyle_scale(sl.pattern, time_seconds);
        } else {
            out_scales[sl.style] = formats::evaluate_goldsrc_lightstyle_scale(
                formats::default_goldsrc_lightstyle_pattern(sl.style),
                time_seconds
            );
        }
    }
}

bool WorldSimulation::is_lightstyle_active(u8 style) const noexcept {
    if (style >= 64u) return false;
    bool found = false;
    for (const auto& sl : switchable_lights_) {
        if (sl.style == style) {
            found = true;
            if (!sl.killed && sl.active) {
                return true;
            }
        }
    }
    return found ? false : true;
}

// Advance delayed target fires (multi_manager, trigger_relay, delayed trigger_auto)
void WorldSimulation::step_delayed_fires(f32 dt) {
    for (auto& mm : multi_managers_) {
        if (mm.running_timer > 0.0f) {
            mm.running_timer = std::max(0.0f, mm.running_timer - dt);
        }
    }
    if (!pending_fires_.empty()) {
        std::vector<PendingTargetFire> due;
        std::vector<PendingTargetFire> remaining;
        remaining.reserve(pending_fires_.size());
        for (auto& pf : pending_fires_) {
            pf.timer -= dt;
            if (pf.timer <= 0.0f) {
                due.push_back(std::move(pf));
            } else {
                remaining.push_back(std::move(pf));
            }
        }
        pending_fires_ = std::move(remaining);
        for (const auto& pf : due) {
            if (!pf.target.empty()) fire_target_impl(pf.target, 0, pf.trigger_state, pf.caller_key);
            if (!pf.killtarget.empty()) kill_target(pf.killtarget);
        }
    }
}

// The nearest env_sound the player can hear sets the room echo.
void WorldSimulation::step_env_sound_zones(Vec3 player_eye_yup, const physics::BspCollisionWorld* collision) {
    if (env_sound_zones_.empty()) return;
    const Vec3 p_eye_g = physics::BspCollisionWorld::yup_to_goldsrc(player_eye_yup);
    f32 best_d2 = 1e30f;
    int best_rt = -1;
    for (const auto& z : env_sound_zones_) {
        const f32 dx = p_eye_g.x - z.origin_goldsrc.x;
        const f32 dy = p_eye_g.y - z.origin_goldsrc.y;
        const f32 dz = p_eye_g.z - z.origin_goldsrc.z;
        const f32 d2 = dx * dx + dy * dy + dz * dz;
        if (d2 <= z.radius * z.radius && d2 < best_d2) {
            if (collision && collision->valid()) {
                const auto tr = collision->trace_hull(p_eye_g, z.origin_goldsrc, 0u);
                if (tr.fraction < 0.98f) continue;
            }
            best_d2 = d2;
            best_rt = static_cast<int>(z.room_type);
        }
    }
    if (best_rt >= 0) {
        active_room_type_ = static_cast<u8>(best_rt);
        has_active_room_type_ = true;
    }
}

// Fills in where the player moved from and which moving boxes can set off triggers.
void WorldSimulation::build_step_boxes(StepFrame& frame) const {
    const Vec3 player_origin_goldsrc = frame.player_origin_goldsrc;
    const Vec3 prev_p_origin = frame.prev_p_origin;
    const f32 player_half_h = frame.player_crouching ? 18.0f : 36.0f;
    frame.p_min = {player_origin_goldsrc.x - 18.0f, player_origin_goldsrc.y - 18.0f, player_origin_goldsrc.z - player_half_h};
    frame.p_max = {player_origin_goldsrc.x + 18.0f, player_origin_goldsrc.y + 18.0f, player_origin_goldsrc.z + player_half_h};
    frame.swept_p_min = {
        std::min(prev_p_origin.x, player_origin_goldsrc.x) - 18.0f,
        std::min(prev_p_origin.y, player_origin_goldsrc.y) - 18.0f,
        std::min(prev_p_origin.z, player_origin_goldsrc.z) - player_half_h
    };
    frame.swept_p_max = {
        std::max(prev_p_origin.x, player_origin_goldsrc.x) + 18.0f,
        std::max(prev_p_origin.y, player_origin_goldsrc.y) + 18.0f,
        std::max(prev_p_origin.z, player_origin_goldsrc.z) + player_half_h
    };

    for (const auto& tr : entities_) {
        if (tr.killed || tr.broken) continue;
        if ((tr.kind == BrushEntityKind::TrackTrain || tr.kind == BrushEntityKind::Train || tr.kind == BrushEntityKind::Vehicle) && tr.moving) {
            Vec3 tmin{}, tmax{};
            entity_world_aabb(tr, tmin, tmax);
            frame.train_boxes.push_back({tmin, tmax});
        } else if (tr.kind == BrushEntityKind::Pushable && !tr.broken) {
            Vec3 pmin_b{}, pmax_b{};
            entity_world_aabb(tr, pmin_b, pmax_b);
            frame.pushable_boxes.push_back({pmin_b, pmax_b});
        }
    }
}

// Advance mover state machines & emit updated vertex slices
void WorldSimulation::step_movers(f32 dt) {
    for (auto& ent : entities_) {
        if (ent.killed || ent.kind == BrushEntityKind::Pushable ||
            ent.kind == BrushEntityKind::Vehicle ||
            ent.kind == BrushEntityKind::TrainControls ||
            ent.kind == BrushEntityKind::VehicleControls) {
            continue;
        }
        if (ent.kind == BrushEntityKind::Rotating) {
            if (ent.momentary_driven) {
                continue;
            }
            if (ent.active && std::abs(ent.speed) > 1e-4f && dt > 0.0f) {
                const f32 dir = ((ent.spawnflags & 2) != 0) ? -1.0f : 1.0f;
                const f32 prev_deg = ent.cur_angle_deg;
                ent.cur_angle_deg = std::fmod(ent.cur_angle_deg + dir * ent.speed * dt, 360.0f);
                if (ent.cur_angle_deg < 0.0f) {
                    ent.cur_angle_deg += 360.0f;
                }
                ent.progress = ent.cur_angle_deg / 360.0f;
                {
                    f32 delta_deg = ent.cur_angle_deg - prev_deg;
                    if (delta_deg > 180.0f) delta_deg -= 360.0f;
                    else if (delta_deg < -180.0f) delta_deg += 360.0f;
                    ent.frame_angle_delta_deg = {
                        ent.rot_axis.y * delta_deg,
                        ent.rot_axis.z * delta_deg,
                        ent.rot_axis.x * delta_deg
                    };
                    if (std::abs(ent.rot_axis.z) > 0.5f) {
                        ent.frame_yaw_delta = delta_deg * math::kPi / 180.0f;
                    }
                }
                emit_dirty_slice(ent);
            }
            continue;
        }
        if (ent.kind == BrushEntityKind::Pendulum) {
            if (ent.active && std::abs(ent.speed) > 1e-4f && dt > 0.0f) {
                const f32 prev_prog = ent.progress;
                ent.wait_timer += dt;
                ent.progress = std::sin(ent.wait_timer * (ent.speed * math::kPi / 180.0f));
                if (std::abs(ent.progress - prev_prog) > 1e-5f) {
                    const f32 ddeg = ent.travel_distance * (ent.progress - prev_prog);
                    ent.frame_angle_delta_deg = {
                        ent.rot_axis.y * ddeg,
                        ent.rot_axis.z * ddeg,
                        ent.rot_axis.x * ddeg
                    };
                    if (std::abs(ent.rot_axis.z) > 0.5f) {
                        ent.frame_yaw_delta = ddeg * math::kPi / 180.0f;
                    }
                    emit_dirty_slice(ent);
                }
            }
            continue;
        }
        const bool is_train = (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain);
        const bool is_door = (ent.kind == BrushEntityKind::Door || ent.kind == BrushEntityKind::DoorRotating);
        if ((!ent.solid && !is_train && !is_door) || ent.momentary_driven ||
            ent.kind == BrushEntityKind::StaticSolid ||
            ent.kind == BrushEntityKind::WallToggle ||
            ent.kind == BrushEntityKind::ButtonTarget ||
            ent.kind == BrushEntityKind::Conveyor ||
            ent.kind == BrushEntityKind::TriggerPush ||
            ent.kind == BrushEntityKind::TriggerGravity ||
            ent.kind == BrushEntityKind::TriggerFriction ||
            ent.kind == BrushEntityKind::Tank ||
            ent.kind == BrushEntityKind::Breakable ||
            ent.kind == BrushEntityKind::MomentaryRotButton ||
            ent.kind == BrushEntityKind::MomentaryDoor ||
            ent.kind == BrushEntityKind::HealthCharger || ent.kind == BrushEntityKind::SuitCharger) {
            continue;
        }

        if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain) {
            step_train(ent, dt);
            continue;
        }

        step_mover_state(ent, dt);
    }
}

void WorldSimulation::step(
    Vec3 player_origin_goldsrc,
    Vec3 player_eye_yup,
    Vec3 look_dir_yup,
    bool use_pressed,
    f32 dt,
    const physics::BspCollisionWorld* collision,
    bool player_crouching
) {
    if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
    dt = std::clamp(dt, 0.0f, 0.05f);
    const bool use_just_pressed = use_pressed && !prev_use_pressed_;
    prev_use_pressed_ = use_pressed;
    has_nearby_usable_ = false;
    player_gravity_scale_ = 1.0f;
    player_friction_scale_ = 1.0f;
    if (changelevel_cooldown_ > 0.0f) {
        changelevel_cooldown_ = std::max(0.0f, changelevel_cooldown_ - dt);
    }
    for (auto& ent : entities_) {
        ent.frame_delta = {0.0f, 0.0f, 0.0f};
        ent.frame_yaw_delta = 0.0f;
        ent.frame_angle_delta_deg = {0.0f, 0.0f, 0.0f};
        ent.prev_progress = ent.progress;
    }

    step_delayed_fires(dt);

    StepFrame frame{};
    frame.player_origin_goldsrc = player_origin_goldsrc;
    frame.player_eye_yup = player_eye_yup;
    frame.look_dir_yup = look_dir_yup;
    frame.use_pressed = use_pressed;
    frame.use_just_pressed = use_just_pressed;
    frame.player_crouching = player_crouching;
    frame.dt = dt;
    frame.collision = collision;
    // Who was moved far away in one step did not walk there, and touched nothing in between
    constexpr f32 kFarthestStep = 256.0f;
    const bool walked = has_last_player_origin_ && math::length(math::sub(player_origin_goldsrc, last_player_origin_goldsrc_)) <= kFarthestStep;
    frame.prev_p_origin = walked ? last_player_origin_goldsrc_ : player_origin_goldsrc;
    step_env_sound_zones(player_eye_yup, collision);
    step_story_entities(player_origin_goldsrc);
    player_velocity_ = dt > 0.0f ? scaled(math::sub(player_origin_goldsrc, frame.prev_p_origin), 1.0f / dt) : Vec3{};
    last_player_origin_goldsrc_ = player_origin_goldsrc;
    has_last_player_origin_ = true;
    build_step_boxes(frame);

    UseTarget use{};
    step_brush_interactions(frame, use);
    find_usable_npc(frame, use);
    if (use_just_pressed) {
        apply_use(frame, use);
    }
    step_pickups(frame);

    // Controllable map vehicles (`func_tracktrain` gears / `func_vehicle`), mounted/AI turrets, and active beams
    step_vehicles_and_turrets(player_origin_goldsrc, player_eye_yup, look_dir_yup, dt, collision, player_crouching);
    step_env_beams(frame.p_min, frame.p_max, dt, collision);
    step_bubbles(frame.player_origin_goldsrc, dt);

    step_movers(dt);
    sync_parented_children();
    move_water();

    // Advance func_pushable crates AFTER movers update so crates ride moving platforms, trains, and conveyors in lockstep (F20).
    step_pushables(
        player_origin_goldsrc,
        frame.prev_p_origin,
        player_eye_yup,
        look_dir_yup,
        frame.p_min,
        frame.p_max,
        use_pressed,
        dt,
        collision
    );

    step_scripted_sequences(player_origin_goldsrc, dt);
    step_monster_makers(frame.p_min, frame.p_max, dt, collision);

    NpcFrame npc_frame{};
    npc_frame.player = player_origin_goldsrc;
    npc_frame.player_eye = physics::BspCollisionWorld::yup_to_goldsrc(player_eye_yup);
    npc_frame.player_look = physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup);
    npc_frame.player_min = frame.p_min;
    npc_frame.player_max = frame.p_max;
    npc_frame.dt = dt;
    npc_frame.collision = (collision != nullptr && collision->valid()) ? collision : nullptr;
    step_npcs(npc_frame);
    step_cameras(npc_frame);
    step_player_loadsaved(dt);
}

} // namespace gsr::world
