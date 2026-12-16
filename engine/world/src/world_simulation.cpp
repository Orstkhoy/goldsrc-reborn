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
            fire_target_impl(pf.target, 0, pf.trigger_state, pf.caller_key);
        }
    }

    const Vec3 prev_p_origin = has_last_player_origin_ ? last_player_origin_goldsrc_ : player_origin_goldsrc;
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
        if ((tr.kind == BrushEntityKind::TrackTrain || tr.kind == BrushEntityKind::Train) && tr.moving) {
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
            ent.kind == BrushEntityKind::Tank ||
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
            const f32 dist = std::sqrt(to_ent.x * to_ent.x + to_ent.y * to_ent.y + to_ent.z * to_ent.z);
            if (dist <= 118.0f) {
                const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
                const f32 facing = math::dot({to_ent.x * inv, to_ent.y * inv, to_ent.z * inv}, look_dir_yup);
                if (facing > 0.25f || dist < 56.0f) {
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
                                ent.kind == BrushEntityKind::Tank ||
                                ent.use_activatable ||
                                ent.touch_activatable)) {
                        has_nearby_usable_ = true;
                        const f32 score = dist - facing * 40.0f;
                        if (score < best_use_score) {
                            best_use_score = score;
                            best_usable = &ent;
                        }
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
            ent.state == MoverState::Closed && !train_boxes.empty()) {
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
            // Issue #47: Broken func_pushable crates stay collapsed, non-solid, and unpushable!
            if (ent.broken) {
                continue;
            }
            const Vec3 old_ofs = ent.offset_g;
            const bool horiz_near = (p_min.x <= emax.x + 6.0f && p_max.x >= emin.x - 6.0f &&
                                     p_min.y <= emax.y + 6.0f && p_max.y >= emin.y - 6.0f);
            const bool vert_overlap = (p_min.z < emax.z - 4.0f && p_max.z > emin.z + 4.0f);
            const f32 cx = (emin.x + emax.x) * 0.5f;
            const f32 cy = (emin.y + emax.y) * 0.5f;
            const f32 cz = (emin.z + emax.z) * 0.5f;
            f32 move_x = 0.0f;
            f32 move_y = 0.0f;
            if (horiz_near && vert_overlap && dt > 0.0f) {
                f32 dx = cx - player_origin_goldsrc.x;
                f32 dy = cy - player_origin_goldsrc.y;
                const f32 len = std::sqrt(dx * dx + dy * dy);
                if (len > 1e-4f) {
                    dx /= len;
                    dy /= len;
                    const f32 push_dist = 120.0f * dt;
                    move_x = dx * push_dist;
                    move_y = dy * push_dist;
                    if (collision != nullptr && collision->valid()) {
                        const f32 hx = (emax.x - emin.x) * 0.5f;
                        const f32 hy = (emax.y - emin.y) * 0.5f;
                        const f32 edge_ofs = std::abs(dx) * hx + std::abs(dy) * hy + 1.0f;
                        const Vec3 lead_start{cx + dx * edge_ofs, cy + dy * edge_ofs, cz};
                        const Vec3 lead_end{lead_start.x + move_x, lead_start.y + move_y, cz};
                        const auto tr = collision->trace_hull(lead_start, lead_end, 0u);
                        if (tr.all_solid || tr.start_solid) {
                            move_x = 0.0f;
                            move_y = 0.0f;
                        } else {
                            move_x *= tr.fraction;
                            move_y *= tr.fraction;
                        }
                    }
                    ent.offset_g.x += move_x;
                    ent.offset_g.y += move_y;
                }
            }
            if (collision != nullptr && collision->valid() && dt > 0.0f) {
                const f32 drop = 320.0f * dt;
                const Vec3 foot_start{cx + move_x, cy + move_y, emin.z - 0.5f};
                const Vec3 foot_end{cx + move_x, cy + move_y, emin.z - 0.5f - drop};
                const auto ftr = collision->trace_hull(foot_start, foot_end, 0u);
                if (!ftr.all_solid && !ftr.start_solid && ftr.fraction > 1e-4f) {
                    ent.offset_g.z -= drop * ftr.fraction;
                }
            }
            ent.frame_delta = {
                ent.offset_g.x - old_ofs.x,
                ent.offset_g.y - old_ofs.y,
                ent.offset_g.z - old_ofs.z
            };
            if (std::abs(ent.frame_delta.x) > 1e-5f ||
                std::abs(ent.frame_delta.y) > 1e-5f ||
                std::abs(ent.frame_delta.z) > 1e-5f) {
                emit_dirty_slice(ent);
            }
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

    // 1a. Check Friendly NPCs within [E] USE reach (<= 118 units)
    NpcEntity* best_usable_npc = nullptr;
    f32 best_npc_score = 1e9f;
    for (auto& npc : npcs_) {
        if (!npc.alive || !npc.visible || npc.faction != NpcFaction::Friendly) continue;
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
        if (best_usable_npc != nullptr && (best_usable == nullptr || best_npc_score < best_use_score)) {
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
        if (dx * dx + dy * dy + dz * dz <= 48.0f * 48.0f) {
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
                (pk.kind == PickupKind::Health || pk.kind == PickupKind::Battery)
                    ? "items/smallmedkit1.wav"
                    : "items/gunpickup2.wav",
                physics::BspCollisionWorld::goldsrc_to_yup(pk.origin_goldsrc),
                0.85f,
                1.0f,
                false
            });
            if (pk.kind == PickupKind::Suit) {
                player_has_suit_ = true;
                global_states_["suit_equipped"] = 1;
            }
            if (!pk.target.empty()) {
                fire_target(pk.target);
            }
        }
    }

    // 2. Advance mover state machines & emit updated vertex slices
    for (auto& ent : entities_) {
        if (ent.killed || ent.kind == BrushEntityKind::Pushable) {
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
                if (std::abs(ent.rot_axis.z) > 0.5f) {
                    f32 delta_deg = ent.cur_angle_deg - prev_deg;
                    if (delta_deg > 180.0f) {
                        delta_deg -= 360.0f;
                    } else if (delta_deg < -180.0f) {
                        delta_deg += 360.0f;
                    }
                    ent.frame_yaw_delta = delta_deg * math::kPi / 180.0f;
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
                    if (std::abs(ent.rot_axis.z) > 0.5f) {
                        ent.frame_yaw_delta = (ent.travel_distance * (ent.progress - prev_prog)) * math::kPi / 180.0f;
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
                const std::string& next_name = (n.use_altpath && !n.altpath.empty()) ? n.altpath : n.target;
                const i32 resolved_next = lookup_path_node(next_name);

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
            if (ent.kind == BrushEntityKind::DoorRotating && std::abs(ent.rot_axis.z) > 0.5f) {
                ent.frame_yaw_delta = (ent.travel_distance * (ent.progress - prev_progress)) * math::kPi / 180.0f;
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
        const Vec3 hull_pivot = (ent.kind == BrushEntityKind::TrackTrain)
            ? Vec3{
                  ent.ref_point.x - ent.pivot_goldsrc.x,
                  ent.ref_point.y - ent.pivot_goldsrc.y,
                  ent.ref_point.z - ent.pivot_goldsrc.z
              }
            : Vec3{0.0f, 0.0f, 0.0f};
        Vec3 box_mins{ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z};
        Vec3 box_maxs{ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z};
        f32 box_yaw = 0.0f;
        if (ent.kind == BrushEntityKind::TrackTrain && ent.yaw_follow && std::abs(ent.cur_yaw_radians) > 1e-4f) {
            box_yaw = ent.cur_yaw_radians;
            const f32 c = std::cos(box_yaw);
            const f32 s = std::sin(box_yaw);
            const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.ref_point.x, ent.base_maxs_goldsrc.x - ent.ref_point.x};
            const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.ref_point.y, ent.base_maxs_goldsrc.y - ent.ref_point.y};
            f32 mn_x = 1e9f, mn_y = 1e9f, mx_x = -1e9f, mx_y = -1e9f;
            for (f32 rx : xs) {
                for (f32 ry : ys) {
                    const f32 wx = ent.ref_point.x + rx * c - ry * s + ofs.x;
                    const f32 wy = ent.ref_point.y + rx * s + ry * c + ofs.y;
                    mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                    mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
                }
            }
            box_mins.x = mn_x; box_maxs.x = mx_x;
            box_mins.y = mn_y; box_maxs.y = mx_y;
        } else if ((ent.kind == BrushEntityKind::DoorRotating ||
                    ent.kind == BrushEntityKind::MomentaryRotButton ||
                    ent.kind == BrushEntityKind::RotButton ||
                    ent.kind == BrushEntityKind::Rotating ||
                    ent.kind == BrushEntityKind::Pendulum) &&
                   std::abs(ent.rot_axis.z) > 0.5f) {
            const f32 rot_yaw = (ent.travel_distance * ent.progress) * math::kPi / 180.0f;
            if (std::abs(rot_yaw) > 1e-4f) {
                box_yaw = rot_yaw;
                const f32 c = std::cos(box_yaw);
                const f32 s = std::sin(box_yaw);
                const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.pivot_goldsrc.x, ent.base_maxs_goldsrc.x - ent.pivot_goldsrc.x};
                const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.pivot_goldsrc.y, ent.base_maxs_goldsrc.y - ent.pivot_goldsrc.y};
                f32 mn_x = 1e9f, mn_y = 1e9f, mx_x = -1e9f, mx_y = -1e9f;
                for (f32 rx : xs) {
                    for (f32 ry : ys) {
                        const f32 wx = ent.pivot_goldsrc.x + rx * c - ry * s;
                        const f32 wy = ent.pivot_goldsrc.y + rx * s + ry * c;
                        mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                        mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
                    }
                }
                box_mins.x = mn_x; box_maxs.x = mx_x;
                box_mins.y = mn_y; box_maxs.y = mx_y;
            }
        } else if ((ent.kind == BrushEntityKind::DoorRotating ||
                    ent.kind == BrushEntityKind::MomentaryRotButton ||
                    ent.kind == BrushEntityKind::RotButton ||
                    ent.kind == BrushEntityKind::Rotating ||
                    ent.kind == BrushEntityKind::Pendulum) &&
                   (std::abs(ent.rot_axis.x) > 0.5f || std::abs(ent.rot_axis.y) > 0.5f)) {
            const f32 ang = (ent.travel_distance * ent.progress) * math::kPi / 180.0f;
            if (std::abs(ang) > 1e-4f) {
                const f32 c = std::cos(ang);
                const f32 s = std::sin(ang);
                const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.pivot_goldsrc.x, ent.base_maxs_goldsrc.x - ent.pivot_goldsrc.x};
                const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.pivot_goldsrc.y, ent.base_maxs_goldsrc.y - ent.pivot_goldsrc.y};
                const f32 zs[2] = {ent.base_mins_goldsrc.z - ent.pivot_goldsrc.z, ent.base_maxs_goldsrc.z - ent.pivot_goldsrc.z};
                f32 mn_x = 1e9f, mn_y = 1e9f, mn_z = 1e9f;
                f32 mx_x = -1e9f, mx_y = -1e9f, mx_z = -1e9f;
                const bool rot_x = std::abs(ent.rot_axis.x) > 0.5f;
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
                            const f32 wx = ent.pivot_goldsrc.x + nx;
                            const f32 wy = ent.pivot_goldsrc.y + ny;
                            const f32 wz = ent.pivot_goldsrc.z + nz;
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
        const bool non_z_rotated =
            (ent.kind == BrushEntityKind::DoorRotating ||
             ent.kind == BrushEntityKind::MomentaryRotButton ||
             ent.kind == BrushEntityKind::RotButton ||
             ent.kind == BrushEntityKind::Rotating ||
             ent.kind == BrushEntityKind::Pendulum) &&
            (std::abs(ent.rot_axis.x) > 0.5f || std::abs(ent.rot_axis.y) > 0.5f) &&
            std::abs(ent.travel_distance * ent.progress) > 0.5f;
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
                   ent.kind == BrushEntityKind::TrackChange) {
            nav_flags = physics::NavSolidFlags::kPlatform;
        }
        out.push_back(physics::DynamicSolidBox{
            box_mins,
            box_maxs,
            ent.id,
            non_z_rotated ? 0u : ent.submodel_index,
            hull_ofs,
            hull_pivot,
            box_yaw,
            nav_flags
        });
    }
    // Solid GoldSrc hulls for alive/visible NPCs so players cannot walk through scientists/Barney
    for (const auto& npc : npcs_) {
        if (!npc.alive || !npc.visible) continue;
        const f32 r = std::max(12.0f, npc.radius);
        const f32 h = std::max(24.0f, npc.height);
        out.push_back(physics::DynamicSolidBox{
            {npc.origin_goldsrc.x - r, npc.origin_goldsrc.y - r, npc.origin_goldsrc.z},
            {npc.origin_goldsrc.x + r, npc.origin_goldsrc.y + r, npc.origin_goldsrc.z + h},
            -10000 - npc.id,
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


f32 WorldSimulation::entity_yaw_by_targetname(std::string_view targetname) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (ent.targetname == t) {
            if ((ent.kind == BrushEntityKind::DoorRotating ||
                 ent.kind == BrushEntityKind::MomentaryRotButton ||
                 ent.kind == BrushEntityKind::RotButton ||
                 ent.kind == BrushEntityKind::Rotating ||
                 ent.kind == BrushEntityKind::Pendulum) &&
                std::abs(ent.rot_axis.z) > 0.5f) {
                return (ent.travel_distance * ent.progress) * math::kPi / 180.0f;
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
            if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain) {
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
    if (!std::isfinite(start_goldsrc.x) || !std::isfinite(start_goldsrc.y) || !std::isfinite(start_goldsrc.z) ||
        !std::isfinite(end_goldsrc.x) || !std::isfinite(end_goldsrc.y) || !std::isfinite(end_goldsrc.z)) {
        return -1;
    }
    const Vec3 d{
        end_goldsrc.x - start_goldsrc.x,
        end_goldsrc.y - start_goldsrc.y,
        end_goldsrc.z - start_goldsrc.z
    };
    f32 best_t = 1.0f;
    i32 best_id = -1;

    for (const auto& npc : npcs_) {
        if (!npc.alive || !npc.visible || npc.invulnerable) continue;
        const Vec3 mn{
            npc.origin_goldsrc.x - npc.radius,
            npc.origin_goldsrc.y - npc.radius,
            npc.origin_goldsrc.z
        };
        const Vec3 mx{
            npc.origin_goldsrc.x + npc.radius,
            npc.origin_goldsrc.y + npc.radius,
            npc.origin_goldsrc.z + npc.height
        };
        f32 tmin = 0.0f;
        f32 tmax = best_t;
        const f32 s_arr[3] = {start_goldsrc.x, start_goldsrc.y, start_goldsrc.z};
        const f32 d_arr[3] = {d.x, d.y, d.z};
        const f32 mn_arr[3] = {mn.x, mn.y, mn.z};
        const f32 mx_arr[3] = {mx.x, mx.y, mx.z};
        bool hit = true;
        for (int a = 0; a < 3; ++a) {
            if (std::abs(d_arr[a]) < 1e-6f) {
                if (s_arr[a] < mn_arr[a] || s_arr[a] > mx_arr[a]) {
                    hit = false;
                    break;
                }
            } else {
                f32 t1 = (mn_arr[a] - s_arr[a]) / d_arr[a];
                f32 t2 = (mx_arr[a] - s_arr[a]) / d_arr[a];
                if (t1 > t2) std::swap(t1, t2);
                tmin = std::max(tmin, t1);
                tmax = std::min(tmax, t2);
                if (tmin > tmax) {
                    hit = false;
                    break;
                }
            }
        }
        if (hit && tmin >= 0.0f && tmin < best_t) {
            best_t = tmin;
            best_id = npc.id;
        }
    }

    if (best_id >= 0) {
        out_fraction = best_t;
        out_hit_pos = {
            start_goldsrc.x + d.x * best_t,
            start_goldsrc.y + d.y * best_t,
            start_goldsrc.z + d.z * best_t
        };
    }
    return best_id;
}

bool WorldSimulation::damage_npc(i32 npc_id, f32 damage) {
    if (damage <= 0.0f) return false;
    for (auto& npc : npcs_) {
        if (npc.id != npc_id || !npc.alive || !npc.visible || npc.invulnerable) continue;
        npc.health -= damage;
        if (npc.health <= 0.0f) {
            npc.health = 0.0f;
            npc.alive = false;
            npc.state = NpcState::Dead;
            npc.anim_time = 0.0f;
            sound_events_.push_back({
                npc.sound_die.empty() ? "player/pl_pain2.wav" : npc.sound_die,
                physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc),
                0.9f, 1.0f, true
            });
            const std::string death_tgt = npc.target;
            const std::string death_ktgt = npc.killtarget;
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

void WorldSimulation::notify_npc_script_finished(i32 npc_id) {
    for (auto& npc : npcs_) {
        if (npc.id != npc_id) continue;
        if (!npc.playing_script) return;
        npc.playing_script = false;
        std::string finish_target = std::move(npc.script_finish_target);
        npc.script_finish_target.clear();
        if (!finish_target.empty()) {
            fire_target(finish_target);
        }
        return;
    }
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
            << ent.cur_angle_deg << '\n';
    }
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        const auto& pk = pickups_[i];
        oss << "pickup " << i << ' ' << pk.respawn_timer << '\n';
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
        oss << "ms " << i << ' ' << ms.active_count << ' ' << (ms.active ? 1 : 0) << '\n';
    }
    for (std::size_t i = 0; i < scripted_sequences_.size(); ++i) {
        const auto& sq = scripted_sequences_[i];
        oss << "seq " << i << ' ' << (sq.fired ? 1 : 0) << ' ' << (sq.killed ? 1 : 0) << '\n';
    }
    for (const auto& pf : pending_fires_) {
        if (!pf.target.empty()) {
            oss << "pfire " << std::quoted(pf.target) << ' ' << pf.timer << ' ' << pf.trigger_state
                << ' ' << std::quoted(pf.caller_key) << '\n';
        }
    }
    oss << "suit " << (player_has_suit_ ? 1 : 0) << '\n';
    out += oss.str();
}

void WorldSimulation::deserialize_state(std::string_view data) {
    pending_fires_.clear();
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
                    ent.frame_delta = {};
                    ent.frame_yaw_delta = 0.0f;
                    ent.cooldown = 0.0f;
                    ent.charger_accum = 0.0f;
                    if (ent.broken || ent.killed || (ent.kind == BrushEntityKind::WallToggle && !ent.solid)) {
                        emit_collapsed_slice(ent);
                    } else {
                        emit_dirty_slice(ent);
                    }
                    break;
                }
            }
        } else if (tag == "pickup") {
            std::size_t idx = 0;
            f32 rt = 0.0f;
            if (ls >> idx >> rt && idx < pickups_.size() && std::isfinite(rt)) {
                auto& pk = pickups_[idx];
                pk.respawn_timer = std::max(0.0f, rt);
                if (!pk.base_vertices.empty()) {
                    DirtyVertexSlice slice{};
                    slice.first_vertex = pk.first_vertex;
                    slice.vertices = pk.base_vertices;
                    if (pk.respawn_timer > 0.0f) {
                        for (auto& v : slice.vertices) {
                            v.pos[0] = 0.0f; v.pos[1] = -99999.0f; v.pos[2] = 0.0f;
                        }
                    }
                    dirty_slices_.push_back(std::move(slice));
                }
            }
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
                multisources_[idx].active_count = std::max(0, ac);
                multisources_[idx].active = (act_v != 0);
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
        } else if (tag == "seq") {
            std::size_t idx = 0;
            int fired_v = 0, killed_v = 0;
            if (ls >> idx >> fired_v >> killed_v && idx < scripted_sequences_.size()) {
                scripted_sequences_[idx].fired = (fired_v != 0);
                scripted_sequences_[idx].killed = (killed_v != 0);
            }
        } else if (tag == "pfire") {
            std::string tgt;
            f32 tmr = 0.0f;
            int tstate = 2;
            std::string ckey;
            if (ls >> std::quoted(tgt) >> tmr >> tstate && std::isfinite(tmr) && !tgt.empty()) {
                ls >> std::quoted(ckey);
                pending_fires_.push_back({std::move(tgt), std::max(0.0f, tmr), std::clamp(tstate, 0, 2), std::move(ckey)});
            }
        } else if (tag == "suit") {
            int has_suit_v = 0;
            if (ls >> has_suit_v) {
                player_has_suit_ = (has_suit_v != 0);
            }
        }
    }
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
        if (pk.respawn_timer > 0.0f) {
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
