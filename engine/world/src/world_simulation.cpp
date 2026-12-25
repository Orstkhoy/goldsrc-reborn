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
    if (changelevel_cooldown_ > 0.0f) {
        changelevel_cooldown_ = std::max(0.0f, changelevel_cooldown_ - dt);
    }
    for (auto& ent : entities_) {
        ent.frame_delta = {0.0f, 0.0f, 0.0f};
        ent.frame_yaw_delta = 0.0f;
        ent.frame_angle_delta_deg = {0.0f, 0.0f, 0.0f};
        ent.prev_progress = ent.progress;
    }

    // 0. Advance delayed target fires (multi_manager, trigger_relay, delayed trigger_auto)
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

    const Vec3 prev_p_origin = has_last_player_origin_ ? last_player_origin_goldsrc_ : player_origin_goldsrc;
    if (!env_sound_zones_.empty()) {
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
    last_player_origin_goldsrc_ = player_origin_goldsrc;
    has_last_player_origin_ = true;
    const f32 player_half_h = player_crouching ? 18.0f : 36.0f;
    const Vec3 p_min{player_origin_goldsrc.x - 18.0f, player_origin_goldsrc.y - 18.0f, player_origin_goldsrc.z - player_half_h};
    const Vec3 p_max{player_origin_goldsrc.x + 18.0f, player_origin_goldsrc.y + 18.0f, player_origin_goldsrc.z + player_half_h};
    const Vec3 swept_p_min{
        std::min(prev_p_origin.x, player_origin_goldsrc.x) - 18.0f,
        std::min(prev_p_origin.y, player_origin_goldsrc.y) - 18.0f,
        std::min(prev_p_origin.z, player_origin_goldsrc.z) - player_half_h
    };
    const Vec3 swept_p_max{
        std::max(prev_p_origin.x, player_origin_goldsrc.x) + 18.0f,
        std::max(prev_p_origin.y, player_origin_goldsrc.y) + 18.0f,
        std::max(prev_p_origin.z, player_origin_goldsrc.z) + player_half_h
    };

    std::vector<std::pair<Vec3, Vec3>> train_boxes;
    std::vector<std::pair<Vec3, Vec3>> pushable_boxes;
    for (const auto& tr : entities_) {
        if (tr.killed || tr.broken) continue;
        if ((tr.kind == BrushEntityKind::TrackTrain || tr.kind == BrushEntityKind::Train || tr.kind == BrushEntityKind::Vehicle) && tr.moving) {
            Vec3 tmin{}, tmax{};
            entity_world_aabb(tr, tmin, tmax);
            train_boxes.push_back({tmin, tmax});
        } else if (tr.kind == BrushEntityKind::Pushable && !tr.broken) {
            Vec3 pmin_b{}, pmax_b{};
            entity_world_aabb(tr, pmin_b, pmax_b);
            pushable_boxes.push_back({pmin_b, pmax_b});
        }
    }

    auto drive_momentary_targets = [&](BrushEntity& crank, f32 prev_prog) {
        if (crank.target.empty()) return;
        bool drove_brush = false;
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
                    const bool start_open =
                        (dst.kind == BrushEntityKind::MomentaryDoor ||
                         dst.kind == BrushEntityKind::Door ||
                         dst.kind == BrushEntityKind::DoorRotating) &&
                        ((dst.spawnflags & 1) != 0);
                    const f32 target_prog = start_open ? (1.0f - crank.progress) : crank.progress;
                    if (std::abs(dst.progress - target_prog) > 1e-5f) {
                        const Vec3 old_ofs = current_offset_goldsrc(dst);
                        const bool is_z_rot =
                            (dst.kind == BrushEntityKind::MomentaryRotButton ||
                             dst.kind == BrushEntityKind::DoorRotating ||
                             dst.kind == BrushEntityKind::Rotating) &&
                            std::abs(dst.rot_axis.z) > 0.5f;
                        const f32 old_yaw = is_z_rot
                            ? (dst.travel_distance * dst.progress * math::kPi / 180.0f)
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
                            const f32 new_yaw = (dst.travel_distance * dst.progress * math::kPi / 180.0f);
                            dst.frame_yaw_delta = new_yaw - old_yaw;
                        }
                        emit_dirty_slice(dst);
                    }
                } else if (dst.kind == BrushEntityKind::Train || dst.kind == BrushEntityKind::TrackTrain) {
                    drove_brush = true;
                    if (prev_prog < 0.95f && crank.progress >= 0.95f) {
                        activate_entity(dst);
                    }
                }
            }
        };
        drive_single_target(crank.target);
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
    };

    // 1. Check Use / Touch interaction
    BrushEntity* best_usable = nullptr;
    f32 best_use_score = 1e9f;
    f32 best_use_facing = -1.0f;

    for (auto& ent : entities_) {
        if (ent.killed) continue;
        if (ent.cooldown > 0.0f) {
            ent.cooldown = std::max(0.0f, ent.cooldown - dt);
        }

        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);

        // Momentary rotary wheel (hold [E] within 118 units of wheel AABB, #46).
        // Driven SF_MOMENTARY_DOOR ("Door Hack", spawnflags & 1) and "Not useable" (spawnflags & 2)
        // bridges are strictly non-usable directly by the player — only the crankwheel drives them!
        if (ent.kind == BrushEntityKind::MomentaryRotButton) {
            if (!ent.use_activatable || ent.momentary_driven) {
                continue;
            }
            const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(player_eye_yup);
            const Vec3 closest_g{
                std::clamp(eye_g.x, emin.x, emax.x),
                std::clamp(eye_g.y, emin.y, emax.y),
                std::clamp(eye_g.z, emin.z, emax.z)
            };
            const Vec3 closest_y = physics::BspCollisionWorld::goldsrc_to_yup(closest_g);
            const Vec3 to_ent{
                closest_y.x - player_eye_yup.x,
                closest_y.y - player_eye_yup.y,
                closest_y.z - player_eye_yup.z
            };
            const f32 dist = std::sqrt(to_ent.x * to_ent.x + to_ent.y * to_ent.y + to_ent.z * to_ent.z);
            bool actively_turned = false;
            if (dist <= 118.0f) {
                const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
                const f32 facing = math::dot({to_ent.x * inv, to_ent.y * inv, to_ent.z * inv}, look_dir_yup);
                if (facing > 0.20f || dist < 64.0f) {
                    has_nearby_usable_ = true;
                    if (use_pressed && is_master_triggered(ent.master)) {
                        actively_turned = true;
                        if (use_just_pressed && !ent.sound_open.empty()) {
                            sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.75f, 1.0f, true});
                        }
                        if (!ent.auto_return && use_just_pressed) {
                            if (ent.progress >= 0.99f) {
                                ent.momentary_reversing = true;
                            } else if (ent.progress <= 0.01f) {
                                ent.momentary_reversing = false;
                            }
                        }
                        const f32 prev_prog = ent.progress;
                        const f32 rate = ent.speed / std::max(1.0f, std::abs(ent.travel_distance));
                        if (ent.momentary_reversing) {
                            ent.progress = std::max(0.0f, ent.progress - rate * dt);
                        } else {
                            ent.progress = std::min(1.0f, ent.progress + rate * dt);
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
                ent.progress = std::max(0.0f, ent.progress - rate * dt);
                if (std::abs(ent.progress - prev_prog) > 1e-5f) {
                    emit_dirty_slice(ent);
                    drive_momentary_targets(ent, prev_prog);
                }
            }
            continue;
        }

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
                center_y.x - player_eye_yup.x,
                center_y.y - player_eye_yup.y,
                center_y.z - player_eye_yup.z
            };
            f32 dist = std::sqrt(to_ent.x * to_ent.x + to_ent.y * to_ent.y + to_ent.z * to_ent.z);
            f32 facing = -1.0f;
            bool ray_hit_button = false;
            if (dist <= 118.0f) {
                const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
                facing = math::dot({to_ent.x * inv, to_ent.y * inv, to_ent.z * inv}, look_dir_yup);
            }
            if (ent.kind == BrushEntityKind::Button ||
                ent.kind == BrushEntityKind::RotButton ||
                (ent.kind == BrushEntityKind::ButtonTarget && (ent.spawnflags & 1) != 0)) {
                const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(player_eye_yup);
                const Vec3 dir_g = physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup);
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
                    if (ent.charger_pool > 0.5f) {
                        has_nearby_usable_ = true;
                        if (use_pressed) {
                            const f32 rate = 22.0f * dt;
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
                            (ent.kind == BrushEntityKind::Tank && !ent.tank_controllable) ||
                            ent.use_activatable ||
                            ent.touch_activatable)) {
                    has_nearby_usable_ = true;
                    const f32 score = dist - facing * 40.0f - (ray_hit_button ? 24.0f : 0.0f);
                    if (score < best_use_score) {
                        best_use_score = score;
                        best_use_facing = facing;
                        best_usable = &ent;
                    }
                }
            }
        }

        // Check touch / volume overlap (use swept player hull for non-solid triggers to prevent high-speed tunneling)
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
            aabb_overlaps(use_swept ? swept_p_min : p_min, use_swept ? swept_p_max : p_max, pad_min, pad_max);
        if (!overlapping &&
            (ent.kind == BrushEntityKind::TriggerOnce ||
             ent.kind == BrushEntityKind::TriggerMultiple)) {
            for (const auto& [tmin, tmax] : train_boxes) {
                if (aabb_overlaps(tmin, tmax, pad_min, pad_max)) {
                    overlapping = true;
                    break;
                }
            }
        }
        // Issue #49: TriggerChangeLevel may be triggered via a tram/elevator ONLY when the player
        // is physically inside/riding that train — never by an empty parked elevator after exit!
        if (!overlapping && ent.kind == BrushEntityKind::TriggerChangeLevel) {
            for (const auto& [tmin, tmax] : train_boxes) {
                const Vec3 t_pad_min{tmin.x - 16.0f, tmin.y - 16.0f, tmin.z - 16.0f};
                const Vec3 t_pad_max{tmax.x + 16.0f, tmax.y + 16.0f, tmax.z + 48.0f};
                if (aabb_overlaps(p_min, p_max, t_pad_min, t_pad_max) &&
                    aabb_overlaps(tmin, tmax, pad_min, pad_max)) {
                    overlapping = true;
                    break;
                }
            }
        }
        if (!overlapping &&
            (ent.kind == BrushEntityKind::TriggerOnce ||
             ent.kind == BrushEntityKind::TriggerMultiple) &&
            ((ent.spawnflags & 4) != 0 || (ent.spawnflags & 2) != 0)) { // SF_TRIGGER_PUSHABLES / NOCLIENTS (c1a0c crystal cart)
            for (const auto& [pbmin, pbmax] : pushable_boxes) {
                if (aabb_overlaps(pbmin, pbmax, pad_min, pad_max)) {
                    overlapping = true;
                    break;
                }
            }
        }
        if (ent.kind == BrushEntityKind::TriggerChangeLevel && !overlapping && changelevel_cooldown_ <= 0.0f) {
            const Vec3 exit_min{emin.x - 24.0f, emin.y - 24.0f, emin.z - 24.0f};
            const Vec3 exit_max{emax.x + 24.0f, emax.y + 24.0f, emax.z + 24.0f};
            if (!aabb_overlaps(p_min, p_max, exit_min, exit_max)) {
                ent.suppressed_until_exit = false;
            }
        }
        if ((ent.kind == BrushEntityKind::Door || ent.kind == BrushEntityKind::DoorRotating) &&
            ent.parent_mover_id < 0 && ent.state == MoverState::Closed && !train_boxes.empty()) {
            const Vec3 tr_pad_min{emin.x - 160.0f, emin.y - 160.0f, emin.z - 32.0f};
            const Vec3 tr_pad_max{emax.x + 160.0f, emax.y + 160.0f, emax.z + 32.0f};
            for (const auto& [tmin, tmax] : train_boxes) {
                if (aabb_overlaps(tmin, tmax, tr_pad_min, tr_pad_max)) {
                    activate_entity(ent);
                    break;
                }
            }
        }

        if (ent.kind == BrushEntityKind::Pushable) {
            continue;
        }

        if (overlapping) {
            if (ent.kind == BrushEntityKind::TriggerOnce || ent.kind == BrushEntityKind::TriggerMultiple) {
                if (!ent.fired_once && ent.cooldown <= 0.0f && is_master_triggered(ent.master)) {
                    if (ent.kind == BrushEntityKind::TriggerOnce) {
                        ent.fired_once = true;
                    } else {
                        ent.cooldown = ent.wait_seconds;
                    }
                    if (!ent.target.empty()) {
                        fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                    }
                    if (!ent.killtarget.empty()) {
                        kill_target(ent.killtarget);
                    }
                }
            } else if (ent.kind == BrushEntityKind::TriggerTeleport) {
                if (ent.cooldown <= 0.0f && !ent.target.empty() && is_master_triggered(ent.master)) {
                    for (const auto& dest : teleport_dests_) {
                        if (dest.targetname == ent.target) {
                            ent.cooldown = ent.wait_seconds;
                            const Vec3 dest_eye_y = physics::BspCollisionWorld::goldsrc_to_yup(
                                {dest.origin_goldsrc.x, dest.origin_goldsrc.y, dest.origin_goldsrc.z + 32.0f}
                            );
                            teleport_events_.push_back({dest_eye_y, dest.yaw_radians, dest.has_angle});
                            sound_events_.push_back({"debris/beamstart7.wav", dest_eye_y, 0.9f, 1.0f, false});
                            break;
                        }
                    }
                }
            } else if (ent.kind == BrushEntityKind::TriggerHurt) {
                if (ent.active && ent.cooldown <= 0.0f) {
                    ent.cooldown = 0.50f;
                    damage_events_.push_back({ent.hurt_damage, false});
                    if ((ent.spawnflags & 1) != 0 && !ent.fired_once) { // TARGETONCE
                        ent.fired_once = true;
                        if (!ent.target.empty()) fire_target(ent.target);
                        if (!ent.killtarget.empty()) kill_target(ent.killtarget);
                    }
                }
            } else if (ent.kind == BrushEntityKind::TriggerChangeLevel) {
                if (!ent.changelevel_use_only && !ent.suppressed_until_exit && changelevel_cooldown_ <= 0.0f) {
                    queue_changelevel(ent);
                }
            } else if (ent.kind == BrushEntityKind::Conveyor) {
                if (p_min.z <= emax.z + 8.0f && p_max.z >= emin.z) {
                    push_events_.push_back({
                        {ent.move_dir_goldsrc.x * ent.speed, ent.move_dir_goldsrc.y * ent.speed, ent.move_dir_goldsrc.z * ent.speed},
                        true
                    });
                }
            } else if (ent.kind == BrushEntityKind::TriggerPush) {
                if (ent.active && !ent.fired_once) {
                    const bool is_once = (ent.spawnflags & 1) != 0;
                    push_events_.push_back({
                        {ent.move_dir_goldsrc.x * ent.speed, ent.move_dir_goldsrc.y * ent.speed, ent.move_dir_goldsrc.z * ent.speed},
                        true,
                        is_once
                    });
                    if (is_once) {
                        ent.fired_once = true;
                        ent.active = false;
                    }
                }
            } else if (ent.kind == BrushEntityKind::TriggerGravity) {
                player_gravity_scale_ = ent.gravity_scale;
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
    }

    step_pushables(
        player_origin_goldsrc,
        prev_p_origin,
        player_eye_yup,
        look_dir_yup,
        p_min,
        p_max,
        use_pressed,
        dt,
        collision
    );

    // 1a. Check Friendly followable NPCs within [E] USE reach (<= 118 units)
    NpcEntity* best_usable_npc = nullptr;
    f32 best_npc_score = 1e9f;
    for (auto& npc : npcs_) {
        if (!npc.alive || !npc.visible || npc.faction != NpcFaction::Friendly) continue;
        if (npc.classname != "monster_scientist" && npc.classname != "monster_barney") continue;
        const Vec3 npc_center_y = physics::BspCollisionWorld::goldsrc_to_yup(
            {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.6f}
        );
        const Vec3 to_npc{
            npc_center_y.x - player_eye_yup.x,
            npc_center_y.y - player_eye_yup.y,
            npc_center_y.z - player_eye_yup.z
        };
        const f32 dist = std::sqrt(to_npc.x * to_npc.x + to_npc.y * to_npc.y + to_npc.z * to_npc.z);
        if (dist <= 118.0f) {
            const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
            const f32 facing = math::dot({to_npc.x * inv, to_npc.y * inv, to_npc.z * inv}, look_dir_yup);
            if (facing > 0.25f || dist < 56.0f) {
                has_nearby_usable_ = true;
                const f32 score = dist - facing * 40.0f;
                if (score < best_npc_score) {
                    best_npc_score = score;
                    best_usable_npc = &npc;
                }
            }
        }
    }

    if (use_just_pressed) {
        const bool button_wins_aim = (best_usable != nullptr && best_use_facing > 0.72f);
        if (try_toggle_vehicle_or_turret_use(player_origin_goldsrc, player_eye_yup, look_dir_yup, player_crouching)) {
            // Mounted or dismounted a controllable vehicle/turret cleanly
        } else if (best_usable_npc != nullptr && !button_wins_aim && (best_usable == nullptr || best_npc_score < best_use_score)) {
            best_usable_npc->following = !best_usable_npc->following;
            const std::string& snd = best_usable_npc->following
                ? (!best_usable_npc->sound_follow.empty() ? best_usable_npc->sound_follow : best_usable_npc->sound_use)
                : (!best_usable_npc->sound_use.empty() ? best_usable_npc->sound_use : best_usable_npc->sound_follow);
            if (!snd.empty()) {
                sound_events_.push_back({
                    snd,
                    physics::BspCollisionWorld::goldsrc_to_yup(best_usable_npc->origin_goldsrc),
                    0.9f, 1.0f, true
                });
            }
        } else if (best_usable != nullptr) {
            activate_entity(*best_usable);
        }
    }

    // 1b. Point Pickups (healthkits, HEV batteries, weapons, ammo)
    for (auto& pk : pickups_) {
        if (pk.respawn_timer > 0.0f) {
            pk.respawn_timer = std::max(0.0f, pk.respawn_timer - dt);
            if (pk.respawn_timer <= 0.0f && !pk.base_vertices.empty()) {
                dirty_slices_.push_back(DirtyVertexSlice{pk.first_vertex, pk.base_vertices});
            }
            continue;
        }
        const f32 dx = player_origin_goldsrc.x - pk.origin_goldsrc.x;
        const f32 dy = player_origin_goldsrc.y - pk.origin_goldsrc.y;
        const f32 dz = player_origin_goldsrc.z - pk.origin_goldsrc.z;
        const f32 reach = (pk.kind == PickupKind::Suit) ? 38.0f : 48.0f;
        bool pickup_blocked = false;
        if (pk.kind == PickupKind::Suit && collision != nullptr && collision->valid()) {
            const Vec3 suit_probe{pk.origin_goldsrc.x, pk.origin_goldsrc.y, pk.origin_goldsrc.z + 24.0f};
            const auto los_tr = collision->trace_hull(player_origin_goldsrc, suit_probe, 0u);
            pickup_blocked = (los_tr.fraction < 0.92f && !los_tr.start_solid);
        }
        if (!pickup_blocked && (dx * dx + dy * dy + dz * dz <= reach * reach)) {
            // Single-player Campaign & Hazard Course (!is_deathmatch_) consume pickups permanently!
            pk.respawn_timer = (!is_deathmatch_ || pk.kind == PickupKind::LongJump || pk.kind == PickupKind::Suit)
                ? 1e9f
                : 20.0f;
            if (!pk.base_vertices.empty()) {
                DirtyVertexSlice collapsed{};
                collapsed.first_vertex = pk.first_vertex;
                collapsed.vertices = pk.base_vertices;
                for (auto& v : collapsed.vertices) {
                    v.pos[0] = 0.0f;
                    v.pos[1] = -99999.0f;
                    v.pos[2] = 0.0f;
                }
                dirty_slices_.push_back(std::move(collapsed));
            }
            pickup_events_.push_back({pk.kind, pk.weapon, pk.amount});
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

    // 1c. Advance controllable map vehicles (`func_tracktrain` gears / `func_vehicle`) & mounted/AI turrets (`func_tank*`)
    step_vehicles_and_turrets(player_origin_goldsrc, player_eye_yup, look_dir_yup, dt, collision, player_crouching);

    // 2. Advance mover state machines & emit updated vertex slices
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
            ent.kind == BrushEntityKind::Tank ||
            ent.kind == BrushEntityKind::Breakable ||
            ent.kind == BrushEntityKind::MomentaryRotButton ||
            ent.kind == BrushEntityKind::MomentaryDoor ||
            ent.kind == BrushEntityKind::HealthCharger || ent.kind == BrushEntityKind::SuitCharger) {
            continue;
        }

        if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain) {
            if (!ent.moving || ent.next_node < 0 || ent.cur_speed <= 0.0f) {
                continue;
            }
            if (ent.wait_timer > 0.0f) {
                ent.wait_timer = std::max(0.0f, ent.wait_timer - dt);
                continue;
            }
            const Vec3 old_offset = ent.offset_g;
            const f32 old_yaw = ent.cur_yaw_radians;
            f32 budget = ent.cur_speed * dt;
            int guard = 0;
            while (budget > 1e-5f && ent.next_node >= 0 && ++guard <= 64) {
                PathNode& n = path_nodes_[static_cast<std::size_t>(ent.next_node)];
                if (n.is_path_track && (n.spawnflags & 1) != 0) {
                    break;
                }
                const Vec3 target_pos{n.origin.x, n.origin.y, n.origin.z + ent.height_offset};
                const Vec3 cur_pos{
                    ent.ref_point.x + ent.offset_g.x,
                    ent.ref_point.y + ent.offset_g.y,
                    ent.ref_point.z + ent.offset_g.z
                };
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
                if (n.speed != 0.0f) {
                    ent.cur_speed = std::abs(n.speed);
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
                if (n.is_path_track) {
                    if ((n.spawnflags & 8) != 0) {
                        ent.moving = false;
                    }
                } else {
                    if ((n.spawnflags & 1) != 0) {
                        ent.moving = false;
                    }
                    if ((n.spawnflags & 2) != 0 && resolved_next >= 0) {
                        const PathNode& tele = path_nodes_[static_cast<std::size_t>(resolved_next)];
                        ent.offset_g = {
                            tele.origin.x - ent.ref_point.x,
                            tele.origin.y - ent.ref_point.y,
                            (tele.origin.z + ent.height_offset) - ent.ref_point.z
                        };
                    }
                }
                ent.wait_timer = std::max(0.0f, n.wait);
                ent.next_node = resolved_next;
                if (ent.next_node < 0) {
                    ent.moving = false;
                    break;
                }
                if (ent.wait_timer > 0.0f || !ent.moving) {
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
            continue;
        }

        const Vec3 old_offset = current_offset_goldsrc(ent);
        const f32 prev_progress = ent.progress;
        const f32 rate = ent.speed / std::max(1.0f, std::abs(ent.travel_distance));

        bool finished_open = false;
        bool finished_close = false;
        switch (ent.state) {
            case MoverState::Closed:
                break;
            case MoverState::Opening:
                ent.progress = std::min(1.0f, ent.progress + rate * dt);
                if (ent.progress >= 1.0f) {
                    ent.state = MoverState::Open;
                    ent.wait_timer = ent.wait_seconds;
                    finished_open = true;
                }
                break;
            case MoverState::Open:
                if (ent.wait_seconds >= 0.0f) {
                    ent.wait_timer -= dt;
                    if (ent.wait_timer <= 0.0f) {
                        ent.state = MoverState::Closing;
                        if (!ent.sound_close.empty()) {
                            sound_events_.push_back({ent.sound_close, entity_center_yup(ent), 0.8f, 0.92f, true});
                        }
                    }
                }
                break;
            case MoverState::Closing:
                ent.progress = std::max(0.0f, ent.progress - rate * dt);
                if (ent.progress <= 0.0f) {
                    ent.state = MoverState::Closed;
                    finished_close = true;
                }
                break;
        }

        if (std::abs(ent.progress - prev_progress) > 1e-5f) {
            const Vec3 new_offset = current_offset_goldsrc(ent);
            ent.frame_delta = {
                new_offset.x - old_offset.x,
                new_offset.y - old_offset.y,
                new_offset.z - old_offset.z
            };
            if (ent.kind == BrushEntityKind::DoorRotating || ent.kind == BrushEntityKind::RotButton) {
                const f32 ddeg = ent.travel_distance * (ent.progress - prev_progress);
                ent.frame_angle_delta_deg = {
                    ent.rot_axis.y * ddeg,
                    ent.rot_axis.z * ddeg,
                    ent.rot_axis.x * ddeg
                };
                if (std::abs(ent.rot_axis.z) > 0.5f) {
                    ent.frame_yaw_delta = ddeg * math::kPi / 180.0f;
                }
            }
            emit_dirty_slice(ent);
            if (ent.kind == BrushEntityKind::TrackChange && !ent.track_train_name.empty()) {
                for (auto& dst : entities_) {
                    if (!dst.killed && dst.kind == BrushEntityKind::TrackTrain && dst.targetname == ent.track_train_name) {
                        dst.offset_g.x += ent.frame_delta.x;
                        dst.offset_g.y += ent.frame_delta.y;
                        dst.offset_g.z += ent.frame_delta.z;
                        dst.frame_delta.x += ent.frame_delta.x;
                        dst.frame_delta.y += ent.frame_delta.y;
                        dst.frame_delta.z += ent.frame_delta.z;
                        emit_dirty_slice(dst);
                    }
                }
            }
        }

        if (finished_open || finished_close) {
            if (finished_close &&
                (ent.kind == BrushEntityKind::Button || ent.kind == BrushEntityKind::RotButton) &&
                ent.tex_frame != 0u) {
                ent.tex_frame = 0u;
                submodel_tex_frame_events_.push_back({ent.submodel_index, 0u});
            }
            if ((ent.kind == BrushEntityKind::Door || ent.kind == BrushEntityKind::DoorRotating) && !ent.netname.empty()) {
                fire_target(ent.netname);
            }
            if (ent.kind == BrushEntityKind::TrackChange) {
                const std::string& dest_track = finished_open ? ent.top_track : ent.bottom_track;
                const i32 dest_node = lookup_path_node(dest_track);
                if (!ent.track_train_name.empty() && dest_node >= 0) {
                    for (auto& dst : entities_) {
                        if (!dst.killed && dst.kind == BrushEntityKind::TrackTrain && dst.targetname == ent.track_train_name) {
                            dst.next_node = dest_node;
                            dst.moving = true;
                            dst.wait_timer = 0.0f;
                            if (dst.cur_speed <= 0.0f) {
                                dst.cur_speed = (dst.start_speed > 0.0f) ? dst.start_speed : dst.speed;
                            }
                        }
                    }
                }
                if (!ent.target.empty()) {
                    fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                }
                if (!ent.killtarget.empty()) {
                    kill_target(ent.killtarget);
                }
            }
        }
    }

    // Issue #64: Carry buttons attached to moving elevators/platforms with their parent mover.
    for (auto& btn : entities_) {
        if (btn.killed || btn.parent_mover_id < 0) continue;
        for (const auto& mover : entities_) {
            if (mover.id != btn.parent_mover_id || mover.killed) continue;
            if (std::abs(mover.frame_delta.x) > 1e-5f ||
                std::abs(mover.frame_delta.y) > 1e-5f ||
                std::abs(mover.frame_delta.z) > 1e-5f ||
                std::abs(mover.frame_yaw_delta) > 1e-6f) {
                btn.offset_g.x += mover.frame_delta.x;
                btn.offset_g.y += mover.frame_delta.y;
                btn.offset_g.z += mover.frame_delta.z;
                btn.frame_delta.x += mover.frame_delta.x;
                btn.frame_delta.y += mover.frame_delta.y;
                btn.frame_delta.z += mover.frame_delta.z;
                if (mover.kind == BrushEntityKind::TrackTrain && btn.kind != BrushEntityKind::DoorRotating) {
                    btn.cur_yaw_radians = mover.cur_yaw_radians;
                    btn.frame_yaw_delta = mover.frame_yaw_delta;
                }
                emit_dirty_slice(btn);
            }
            break;
        }
    }

    // Auto-trigger unnamed scripted_sequence when player enters m_flRadius
    for (auto& sq : scripted_sequences_) {
        if (sq.killed || sq.fired || !sq.targetname.empty() || !sq.has_origin || sq.radius <= 0.0f) continue;
        const f32 dx = player_origin_goldsrc.x - sq.origin_goldsrc.x;
        const f32 dy = player_origin_goldsrc.y - sq.origin_goldsrc.y;
        const f32 dz = player_origin_goldsrc.z - sq.origin_goldsrc.z;
        if (dx * dx + dy * dy + dz * dz <= sq.radius * sq.radius) {
            trigger_scripted_sequence(sq);
        }
    }

    // Step NPCs / Monsters (AI aggro, chase, melee/ranged attack)
    const bool has_col = (collision != nullptr && collision->valid());
    auto move_npc_clamped = [&](NpcEntity& npc, f32 step_x, f32 step_y) {
        if (!has_col) {
            npc.origin_goldsrc.x += step_x;
            npc.origin_goldsrc.y += step_y;
            return;
        }
        const u32 hull = (npc.height <= 40.0f) ? 3u : 1u;
        const f32 half_h = (hull == 3u) ? 18.0f : 36.0f;
        Vec3 pos_c{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + half_h};
        if (step_x * step_x + step_y * step_y > 1e-6f) {
            const Vec3 target_c{pos_c.x + step_x, pos_c.y + step_y, pos_c.z};
            const auto wall_tr = collision->trace_hull(pos_c, target_c, hull);
            if (!wall_tr.all_solid && !wall_tr.start_solid) {
                bool stepped_up = false;
                if (wall_tr.fraction < 0.99f) {
                    // Attempt 18u stair step-up before falling back to wall slide
                    const Vec3 up_dest{pos_c.x, pos_c.y, pos_c.z + 18.0f};
                    const auto up_tr = collision->trace_hull(pos_c, up_dest, hull);
                    if (!up_tr.all_solid && !up_tr.start_solid && up_tr.end_pos.z > pos_c.z + 0.5f) {
                        const Vec3 step_dest{up_tr.end_pos.x + step_x, up_tr.end_pos.y + step_y, up_tr.end_pos.z};
                        const auto step_tr = collision->trace_hull(up_tr.end_pos, step_dest, hull);
                        if (!step_tr.all_solid && !step_tr.start_solid && step_tr.fraction > wall_tr.fraction + 0.05f) {
                            const Vec3 down_dest{step_tr.end_pos.x, step_tr.end_pos.y, step_tr.end_pos.z - 20.0f};
                            const auto down_tr = collision->trace_hull(step_tr.end_pos, down_dest, hull);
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
                            const auto slide_tr = collision->trace_hull(pos_c, {pos_c.x + rx, pos_c.y + ry, pos_c.z}, hull);
                            if (!slide_tr.all_solid && !slide_tr.start_solid) {
                                pos_c = slide_tr.end_pos;
                            }
                        }
                    }
                }
            }
        }
        // Floor gravity clamp so ground NPCs do not float off ledges
        const f32 drop = std::max(18.0f, 320.0f * dt);
        const auto floor_tr = collision->trace_hull(pos_c, {pos_c.x, pos_c.y, pos_c.z - drop}, hull);
        if (!floor_tr.all_solid && !floor_tr.start_solid) {
            pos_c = floor_tr.end_pos;
        }
        npc.origin_goldsrc = {pos_c.x, pos_c.y, pos_c.z - half_h};
    };

    for (auto& npc : npcs_) {
        npc.anim_time += dt;
        if (npc.playing_script) {
            npc.sequence_time += dt;
        }
        if (!npc.alive) {
            npc.state = NpcState::Dead;
            continue;
        }
        if (!npc.visible) {
            continue;
        }
        if (npc.attack_cooldown > 0.0f) {
            npc.attack_cooldown = std::max(0.0f, npc.attack_cooldown - dt);
        }
        const f32 dx = player_origin_goldsrc.x - npc.origin_goldsrc.x;
        const f32 dy = player_origin_goldsrc.y - npc.origin_goldsrc.y;
        const f32 dz = player_origin_goldsrc.z - (npc.origin_goldsrc.z + npc.height * 0.5f);
        const f32 dist_xy = std::sqrt(dx * dx + dy * dy);
        const f32 dist3d = std::sqrt(dx * dx + dy * dy + dz * dz);
        bool moved_this_frame = false;
        npc.moving = false;

        if (npc.playing_script && npc.sequence_time >= 15.0f) {
            notify_npc_script_finished(npc.id);
        }
        if (npc.has_script_move_target) {
            const f32 sdx = npc.script_move_target.x - npc.origin_goldsrc.x;
            const f32 sdy = npc.script_move_target.y - npc.origin_goldsrc.y;
            const f32 sdist = std::sqrt(sdx * sdx + sdy * sdy);
            if (sdist <= 20.0f) {
                npc.has_script_move_target = false;
                npc.script_stuck_timer = 0.0f;
                if (npc.has_script_target_yaw) {
                    npc.yaw_radians = npc.script_target_yaw;
                }
                npc.active_sequence_name = npc.pending_play_sequence;
                npc.playing_script = !npc.pending_play_sequence.empty();
                npc.sequence_time = 0.0f;
                npc.pending_play_sequence.clear();
                npc.state = NpcState::Idle;
                if (!npc.playing_script && !npc.script_finish_target.empty()) {
                    std::string finish_t = std::move(npc.script_finish_target);
                    npc.script_finish_target.clear();
                    fire_target(finish_t);
                }
            } else {
                const Vec3 before_pos = npc.origin_goldsrc;
                npc.yaw_radians = std::atan2(sdy, sdx);
                npc.state = NpcState::Chase;
                npc.active_sequence_name.clear();
                const f32 step_dist = std::min(npc.script_move_speed * dt, sdist);
                if (step_dist > 0.0f) {
                    move_npc_clamped(npc, (sdx / sdist) * step_dist, (sdy / sdist) * step_dist);
                    moved_this_frame = true;
                    npc.moving = true;
                }
                const f32 moved_sq = (npc.origin_goldsrc.x - before_pos.x) * (npc.origin_goldsrc.x - before_pos.x) +
                                     (npc.origin_goldsrc.y - before_pos.y) * (npc.origin_goldsrc.y - before_pos.y);
                if (moved_sq < 0.25f * dt * dt * 60.0f) {
                    npc.script_stuck_timer += dt;
                    if (npc.script_stuck_timer >= 1.5f) {
                        npc.origin_goldsrc.x = npc.script_move_target.x;
                        npc.origin_goldsrc.y = npc.script_move_target.y;
                        npc.script_stuck_timer = 0.0f;
                    }
                } else {
                    npc.script_stuck_timer = 0.0f;
                }
            }
            continue;
        }

        if (npc.faction == NpcFaction::Hostile && dist3d <= npc.aggro_range) {
            if (dist_xy > 1.0f) {
                npc.yaw_radians = std::atan2(dy, dx);
            }
            bool has_los = true;
            if (dist3d <= npc.attack_range && has_col) {
                const Vec3 npc_eye{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.75f};
                const auto los_tr = collision->trace_hull(npc_eye, player_origin_goldsrc, 0u);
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
                const f32 step_dist = std::min(npc.move_speed * dt, dist_xy - (npc.radius + 20.0f));
                if (step_dist > 0.0f) {
                    move_npc_clamped(npc, (dx / dist_xy) * step_dist, (dy / dist_xy) * step_dist);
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
                    const f32 step_dist = std::min(npc.move_speed * dt, dist_xy - 64.0f);
                    if (step_dist > 0.0f) {
                        move_npc_clamped(npc, (dx / dist_xy) * step_dist, (dy / dist_xy) * step_dist);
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
        if (has_col && !moved_this_frame && npc.move_speed > 0.0f) {
            move_npc_clamped(npc, 0.0f, 0.0f);
        }
    }
}

} // namespace gsr::world
