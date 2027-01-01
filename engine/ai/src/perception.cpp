#include "gsr/ai/perception.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::ai {

namespace {

inline f32 wrap_angle_deg(f32 a) noexcept {
    if (!std::isfinite(a)) return 0.0f;
    return std::remainder(a, 360.0f);
}

inline f32 dist3d(Vec3 a, Vec3 b) noexcept {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    const f32 dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline f32 xorshift_signed(u32& state) noexcept {
    u32 x = (state == 0u) ? 0x6D2B79F5u : state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    const f32 u1 = static_cast<f32>(x & 0xFFFFu) / 65535.0f;
    const f32 u2 = static_cast<f32>((x >> 16) & 0xFFFFu) / 65535.0f;
    // Triangular approximation to zero-mean Gaussian in [-1, +1]
    return (u1 + u2) - 1.0f;
}

} // namespace

void PerceptionSystem::reset() noexcept {
    threats_ = {};
    threat_count_ = 0;
    sounds_ = {};
    sound_count_ = 0;
    locked_target_id_ = -1;
    lock_until_s_ = -100.0f;
}

f32 PerceptionSystem::compute_smoke_attenuation(
    Vec3 start_g,
    Vec3 end_g,
    std::span<const SmokeVolume> smokes
) noexcept {
    if (smokes.empty()) return 1.0f;

    const Vec3 d = math::sub(end_g, start_g);
    const f32 seg_len2 = math::dot(d, d);
    if (seg_len2 <= 1e-4f) return 1.0f;
    const f32 seg_len = std::sqrt(seg_len2);

    f32 atten = 1.0f;
    for (const auto& s : smokes) {
        if (s.radius <= 1.0f || s.density <= 0.01f) continue;
        const Vec3 m = math::sub(start_g, s.center_g);
        const f32 b = math::dot(m, d) / seg_len;
        const f32 c = math::dot(m, m) - s.radius * s.radius;
        const f32 disc = b * b - c;
        if (disc <= 0.0f) continue;

        const f32 sqrt_disc = std::sqrt(disc);
        const f32 t0 = std::clamp(-b - sqrt_disc, 0.0f, seg_len);
        const f32 t1 = std::clamp(-b + sqrt_disc, 0.0f, seg_len);
        const f32 chord = std::max(0.0f, t1 - t0);
        if (chord > 0.0f) {
            const f32 optical_depth = (chord / s.radius) * 1.45f * s.density;
            atten *= std::exp(-optical_depth);
        }
    }
    return std::clamp(atten, 0.0f, 1.0f);
}

f32 PerceptionSystem::effective_hearing_radius(
    SoundKind kind,
    f32 base_radius,
    f32 hearing_multiplier,
    i32 wall_count
) noexcept {
    if (kind == SoundKind::FootstepWalk) {
        return 0.0f; // Shift-walking is completely silent
    }
    f32 r0 = base_radius;
    if (r0 <= 0.0f) {
        switch (kind) {
            case SoundKind::FootstepRun:       r0 = 850.0f; break;
            case SoundKind::GunshotRifle:      r0 = 2400.0f; break;
            case SoundKind::GunshotSniper:     r0 = 2800.0f; break;
            case SoundKind::GunshotSuppressed: r0 = 750.0f; break;
            case SoundKind::Reload:            r0 = 650.0f; break;
            case SoundKind::DoorMove:          r0 = 900.0f; break;
            case SoundKind::GlassBreak:        r0 = 1350.0f; break;
            case SoundKind::C4Beep:            r0 = 1500.0f; break;
            case SoundKind::Explosion:         r0 = 3200.0f; break;
            case SoundKind::VoiceCallout:      r0 = 1100.0f; break;
            case SoundKind::FootstepWalk:      r0 = 0.0f; break;
        }
    }
    const f32 wall_factor = std::max(0.0f, 1.0f - 0.28f * static_cast<f32>(std::max(0, wall_count)));
    return r0 * std::max(0.1f, hearing_multiplier) * wall_factor;
}

void PerceptionSystem::update_vision(
    const IAIWorldView& world,
    const BotPersonality& personality,
    i32 self_entity_id,
    u8 self_team,
    bool is_ffa,
    Vec3 eye_pos_g,
    f32 eye_yaw_deg,
    f32 eye_pitch_deg,
    std::span<const BotTargetView> candidates,
    f32 dt_s,
    i32 bounty_target_id,
    f32 coalition_truce_factor,
    const PerceptionConfig& cfg
) {
    const f32 now_s = world.time_seconds();
    const DifficultyProfile prof = build_difficulty_profile(personality.difficulty);
    const f32 half_fov_h = std::max(30.0f, cfg.half_view_deg > 0.0f ? cfg.half_view_deg : prof.fov_deg * 0.5f);
    const f32 half_fov_v = half_fov_h * cfg.vertical_fov_scale;
    const auto smokes = world.smoke_volumes();

    // Mark existing entries as not visible this tick before re-evaluating.
    for (std::size_t i = 0; i < threat_count_; ++i) {
        if (!threats_[i].visible_now) threats_[i].visible_since_s = now_s;
        threats_[i].visible_now = false;
        threats_[i].in_fovea = false;
    }

    for (const auto& cand : candidates) {
        if (!cand.alive || cand.entity_id == self_entity_id) continue;
        if (!is_ffa && cand.team == self_team && self_team != 0) continue;

        const f32 d = dist3d(eye_pos_g, cand.origin_g);
        if (d > cfg.max_vis_dist || d < 1e-2f) continue;

        // Elliptical FOV check
        const Vec3 delta = math::sub(cand.origin_g, eye_pos_g);
        const f32 horiz = std::sqrt(delta.x * delta.x + delta.y * delta.y);
        const f32 target_yaw = std::atan2(delta.y, delta.x) * (180.0f / math::kPi);
        const f32 target_pitch = -std::atan2(delta.z, std::max(1e-3f, horiz)) * (180.0f / math::kPi);

        const f32 dyaw = std::abs(wrap_angle_deg(target_yaw - eye_yaw_deg));
        const f32 dpitch = std::abs(wrap_angle_deg(target_pitch - eye_pitch_deg));
        const f32 ellip = (dyaw / half_fov_h) * (dyaw / half_fov_h) +
                          (dpitch / half_fov_v) * (dpitch / half_fov_v);
        if (ellip > 1.0f) continue;

        // 3-point LOS relative to `origin_g`, 36 units above the feet. Somebody who crouches ends there.
        const bool any_body = cand.height > 0.0f;
        const f32 head_z = any_body ? cand.height / 3.0f : (cand.crouched ? -6.0f : 24.0f);
        const f32 chest_z = any_body ? cand.height / 12.0f : (cand.crouched ? -17.0f : 6.0f);
        const f32 pelvis_z = any_body ? cand.height / -6.0f : (cand.crouched ? -27.0f : -12.0f);
        const Vec3 pts[3] = {
            {cand.origin_g.x, cand.origin_g.y, cand.origin_g.z + head_z},
            {cand.origin_g.x, cand.origin_g.y, cand.origin_g.z + chest_z},
            {cand.origin_g.x, cand.origin_g.y, cand.origin_g.z + pelvis_z}
        };

        int visible_pts = 0;
        f32 best_smoke = 0.0f;
        for (const Vec3& pt : pts) {
            const auto tr = world.trace_line(eye_pos_g, pt, self_entity_id);
            const bool clear = !tr.hit || tr.hit_entity_id == cand.entity_id || tr.fraction >= 0.96f;
            if (!clear) continue;
            const f32 smoke_a = compute_smoke_attenuation(eye_pos_g, pt, smokes);
            if (smoke_a < 0.12f) continue; // Hard smoke occlusion
            ++visible_pts;
            best_smoke = std::max(best_smoke, smoke_a);
        }
        if (visible_pts == 0) continue;

        // Distance, lightmap, muzzle flash, and fovea attenuation
        const f32 dist_factor = std::clamp(
            1.0f - (d - cfg.min_vis_dist) / std::max(1.0f, cfg.max_vis_dist - cfg.min_vis_dist),
            0.22f,
            1.0f
        );
        const f32 light_raw = (cand.light_level >= 0.0f)
            ? std::clamp(cand.light_level, 0.0f, 1.0f)
            : std::clamp(world.sample_light_level(cand.origin_g), 0.0f, 1.0f);
        const bool in_fovea = (dyaw <= cfg.fovea_half_angle_deg && dpitch <= cfg.fovea_half_angle_deg);
        const f32 base_light_factor = cand.muzzle_flashing
            ? 1.0f
            : (0.20f + 0.80f * std::pow(light_raw, 0.65f));
        // Dark corners slow peripheral and distant visual acquisition; muzzle flash reveals immediately.
        const f32 dark_penalty = cand.muzzle_flashing
            ? 1.0f
            : ((in_fovea ? 1.0f : (0.55f + 0.45f * light_raw)) *
               (dist_factor < 0.75f ? (0.60f + 0.40f * light_raw) : 1.0f));
        const f32 light_factor = base_light_factor * dark_penalty;
        const f32 cone_factor = in_fovea ? 1.45f : 0.72f;
        const f32 vis_rate = (static_cast<f32>(visible_pts) / 3.0f) * dist_factor * light_factor * best_smoke * cone_factor;

        // Upsert into fixed-capacity ThreatMemory array
        ThreatMemory* slot = nullptr;
        for (std::size_t i = 0; i < threat_count_; ++i) {
            if (threats_[i].entity_id == cand.entity_id) {
                slot = &threats_[i];
                break;
            }
        }
        if (slot == nullptr) {
            if (threat_count_ < kMaxThreats) {
                slot = &threats_[threat_count_++];
                *slot = {};
                slot->entity_id = cand.entity_id;
                slot->first_seen_time_s = now_s;
                slot->visible_since_s = now_s;
            } else {
                // Evict lowest-score entry (avoid evicting locked_target_id_)
                std::size_t worst = kMaxThreats;
                for (std::size_t i = 0; i < threat_count_; ++i) {
                    if (threats_[i].entity_id == locked_target_id_) continue;
                    if (worst == kMaxThreats || threats_[i].threat_score < threats_[worst].threat_score) {
                        worst = i;
                    }
                }
                if (worst == kMaxThreats) worst = 0;
                slot = &threats_[worst];
                *slot = {};
                slot->entity_id = cand.entity_id;
                slot->first_seen_time_s = now_s;
                slot->visible_since_s = now_s;
            }
        }

        slot->team = cand.team;
        slot->last_known_pos_g = cand.origin_g;
        slot->last_known_vel_g = cand.velocity_g;
        slot->last_seen_time_s = now_s;
        slot->visible_now = true;
        slot->in_fovea = in_fovea;

        // Awareness rises smoothly; reaction_s enforces human dry-peek delay
        const f32 gain_rate = vis_rate / std::max(0.08f, personality.reaction_s * 0.65f);
        slot->awareness = std::clamp(slot->awareness + gain_rate * std::max(0.01f, dt_s), 0.0f, 1.0f);
        slot->reaction_ready = (slot->awareness >= 1.0f) &&
                               ((now_s - slot->first_seen_time_s) >= personality.reaction_s);

        // Composite threat score (distance * FOV * finishability * weapon threat)
        const f32 finishability = 1.0f + std::clamp((100.0f - cand.health) / 100.0f, 0.0f, 0.8f);
        f32 score = (1.5f - std::min(1.2f, d / 2000.0f)) *
                    (in_fovea ? 1.3f : 0.85f) *
                    finishability *
                    std::max(0.25f, cand.weapon_threat);

        // HL1 DM Bounty Coalition override: focus runaway leader, deprioritize fellow coalition hunters
        if (is_ffa && bounty_target_id >= 0) {
            if (cand.entity_id == bounty_target_id) {
                score *= 2.4f;
            } else {
                score *= std::clamp(coalition_truce_factor, 0.1f, 1.0f);
            }
        }
        slot->threat_score = score;
    }

    // Decay non-visible threats and prune expired memories
    std::size_t write_idx = 0;
    for (std::size_t i = 0; i < threat_count_; ++i) {
        auto& tm = threats_[i];
        if (!tm.visible_now) {
            tm.awareness = std::max(0.0f, tm.awareness - dt_s * 0.35f);
            tm.reaction_ready = false;
        }
        if ((now_s - tm.last_seen_time_s) <= cfg.lkp_memory_s) {
            threats_[write_idx++] = tm;
        }
    }
    threat_count_ = write_idx;
}

void PerceptionSystem::process_sound(
    const IAIWorldView& world,
    const BotPersonality& personality,
    i32 self_entity_id,
    u8 self_team,
    bool is_ffa,
    Vec3 self_pos_g,
    const SoundEvent& evt,
    u32& rng_state
) {
    if (evt.source_entity_id == self_entity_id) return;
    if (!is_ffa && evt.source_team == self_team && self_team != 0 && evt.kind != SoundKind::C4Beep) return;

    const i32 walls = world.count_walls_between(self_pos_g, evt.origin_g);
    const f32 eff_radius = effective_hearing_radius(
        evt.kind, evt.base_radius, personality.hearing_multiplier, walls
    );
    if (eff_radius <= 1.0f) return;

    const f32 d = dist3d(self_pos_g, evt.origin_g);
    if (d > eff_radius) return;

    // Single-sampled azimuth/distance Gaussian uncertainty (ZBot ±8% distance + 4-14° angle)
    const f32 jitter_mag = d * 0.08f;
    const Vec3 est_pos{
        evt.origin_g.x + xorshift_signed(rng_state) * jitter_mag,
        evt.origin_g.y + xorshift_signed(rng_state) * jitter_mag,
        evt.origin_g.z
    };

    const f32 prio = (1.0f - (d / eff_radius)) *
                     ((evt.kind == SoundKind::GunshotRifle || evt.kind == SoundKind::GunshotSniper ||
                       evt.kind == SoundKind::C4Beep) ? 1.5f : 1.0f);

    HeardSound* dst = nullptr;
    if (sound_count_ < kMaxSounds) {
        dst = &sounds_[sound_count_++];
    } else {
        std::size_t oldest = 0;
        for (std::size_t i = 1; i < sound_count_; ++i) {
            if (sounds_[i].timestamp_s < sounds_[oldest].timestamp_s) oldest = i;
        }
        dst = &sounds_[oldest];
    }
    dst->estimated_pos_g = est_pos;
    dst->timestamp_s = evt.timestamp_s;
    dst->priority = prio;
    dst->kind = evt.kind;
    dst->source_entity_id = evt.source_entity_id;
}

void PerceptionSystem::ingest_shared_threat(
    i32 entity_id,
    u8 team,
    Vec3 pos_g,
    f32 timestamp_s,
    f32 awareness_boost
) {
    for (std::size_t i = 0; i < threat_count_; ++i) {
        if (threats_[i].entity_id == entity_id) {
            if (!threats_[i].visible_now && timestamp_s > threats_[i].last_seen_time_s) {
                threats_[i].last_known_pos_g = pos_g;
                threats_[i].last_seen_time_s = timestamp_s;
                threats_[i].awareness = std::max(threats_[i].awareness, awareness_boost);
            }
            return;
        }
    }
    if (threat_count_ < kMaxThreats) {
        auto& slot = threats_[threat_count_++];
        slot = {};
        slot.entity_id = entity_id;
        slot.team = team;
        slot.last_known_pos_g = pos_g;
        slot.last_seen_time_s = timestamp_s;
        slot.first_seen_time_s = timestamp_s;
        slot.awareness = std::clamp(awareness_boost, 0.0f, 0.75f);
        slot.threat_score = 0.65f;
    }
}

const ThreatMemory* PerceptionSystem::select_primary_target(
    f32 now_s,
    const PerceptionConfig& cfg
) {
    const ThreatMemory* locked = nullptr;
    const ThreatMemory* best = nullptr;

    for (std::size_t i = 0; i < threat_count_; ++i) {
        const auto& tm = threats_[i];
        if (tm.entity_id == locked_target_id_) {
            locked = &tm;
        }
        const bool better = (best == nullptr) ||
                            (tm.visible_now && !best->visible_now) ||
                            (tm.visible_now == best->visible_now && tm.threat_score > best->threat_score);
        if (better) {
            best = &tm;
        }
    }

    if (best == nullptr) {
        locked_target_id_ = -1;
        return nullptr;
    }

    if (locked != nullptr && locked->visible_now) {
        if (now_s < lock_until_s_) {
            return locked;
        }
        if (best->entity_id != locked->entity_id &&
            best->threat_score < locked->threat_score * cfg.target_switch_margin) {
            return locked;
        }
    }

    if (best->entity_id != locked_target_id_) {
        locked_target_id_ = best->entity_id;
        lock_until_s_ = now_s + cfg.min_target_lock_s;
    }
    return best;
}

bool PerceptionSystem::is_near_lkp(
    Vec3 self_pos_g,
    f32 now_s,
    f32 radius,
    f32 max_age_s
) const noexcept {
    const f32 r2 = radius * radius;
    for (std::size_t i = 0; i < threat_count_; ++i) {
        const auto& tm = threats_[i];
        if (tm.visible_now) continue;
        if ((now_s - tm.last_seen_time_s) > max_age_s) continue;
        const f32 dx = self_pos_g.x - tm.last_known_pos_g.x;
        const f32 dy = self_pos_g.y - tm.last_known_pos_g.y;
        const f32 dz = self_pos_g.z - tm.last_known_pos_g.z;
        if (dx * dx + dy * dy + dz * dz <= r2) {
            return true;
        }
    }
    return false;
}

Vec3 PerceptionSystem::extrapolate_lkp(
    const ThreatMemory& tm,
    f32 now_s,
    const PerceptionConfig& cfg
) noexcept {
    const f32 dt = std::clamp(now_s - tm.last_seen_time_s, 0.0f, cfg.max_extrap_s);
    if (dt <= 1e-4f || cfg.vel_extrap_beta <= 1e-4f) {
        return tm.last_known_pos_g;
    }
    // Integral of exp(-beta * t) from 0 to dt = (1 - exp(-beta * dt)) / beta
    const f32 eff_t = (1.0f - std::exp(-cfg.vel_extrap_beta * dt)) / cfg.vel_extrap_beta;
    return {
        tm.last_known_pos_g.x + tm.last_known_vel_g.x * eff_t,
        tm.last_known_pos_g.y + tm.last_known_vel_g.y * eff_t,
        tm.last_known_pos_g.z + tm.last_known_vel_g.z * eff_t
    };
}

const HeardSound* PerceptionSystem::strongest_recent_sound(f32 now_s, f32 max_age_s) const noexcept {
    const HeardSound* best = nullptr;
    for (std::size_t i = 0; i < sound_count_; ++i) {
        const auto& s = sounds_[i];
        if ((now_s - s.timestamp_s) > max_age_s) continue;
        if (best == nullptr || s.priority > best->priority) {
            best = &s;
        }
    }
    return best;
}

} // namespace gsr::ai
