#include "gsr/physics/player_move.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::physics {

namespace {

constexpr f32 kDuckShare        = 0.333f;  // A ducked player moves and swims at a third of the speed
constexpr f32 kAirWishCap       = 30.0f;  // Classic Quake/GoldSrc 30 ups air-strafe cap!
constexpr f32 kJumpVelocity     = 268.328f;
constexpr f32 kOverbounce       = 1.0f;
constexpr f32 kEyeStand         = 28.0f;
constexpr f32 kEyeCrouch        = 12.0f;
constexpr f32 kLadderMaxSpeed   = 200.0f;
constexpr f32 kLadderPushOff    = 270.0f;
// Water, measured in recordings of the original game with `goldsrc-gym compare`
constexpr f32 kSwimShare        = 0.8f;    // of the running speed
constexpr f32 kSinkSpeed        = 60.0f;   // wished, without a key
constexpr f32 kSwimUpSpeed      = 100.0f;  // with the jump key
constexpr f32 kWaterExitUp      = 225.0f;
constexpr f32 kWaterExitForward = 50.0f;
constexpr f32 kWaterExitTimeS   = 2.0f;
constexpr f32 kLandingSpeed     = 200.0f;  // A slower fall is no landing. One stair reaches about 170
constexpr f32 kGroundReach      = 2.0f;    // The ground is at most this far below the feet of a standing player
constexpr f32 kFootstepStride   = 96.0f;
constexpr f32 kLadderStride     = 52.0f;
constexpr f32 kCsStaminaMaxS    = 0.65f;
constexpr f32 kTimeToDuckS      = 0.4f;     // GoldSrc TIME_TO_DUCK = 0.4s (pm_shared.c)
constexpr f32 kDuckStartMs      = 1000.0f;  // GoldSrc flDuckTime = 1000 ms -> ducks complete at 600 ms (0.4s)
constexpr f32 kDuckDoneMs       = 600.0f;
constexpr f32 kFuser2MaxMs      = 1315.789429f; // CS 1.6 PM_Jump stamina ceiling (1000 / 19 * 25 ms)

Vec3 clip_velocity(Vec3 in, Vec3 normal) noexcept {
    const f32 backoff = math::dot(in, normal) * kOverbounce;
    Vec3 out{
        in.x - normal.x * backoff,
        in.y - normal.y * backoff,
        in.z - normal.z * backoff
    };
    if (std::abs(out.x) < 0.01f) out.x = 0.0f;
    if (std::abs(out.y) < 0.01f) out.y = 0.0f;
    if (std::abs(out.z) < 0.01f) out.z = 0.0f;
    return out;
}

// Where the player looks, in GoldSrc coordinates.
Vec3 view_direction(const MoveCommand& cmd) noexcept {
    const f32 flat = std::cos(cmd.pitch);
    return {flat * std::sin(cmd.yaw), flat * std::cos(cmd.yaw), std::sin(cmd.pitch)};
}

} // namespace

void PlayerMove::spawn_at_yup(Vec3 eye_pos_yup, f32 /*yaw_rad*/) noexcept {
    const Vec3 eye_g = BspCollisionWorld::yup_to_goldsrc(eye_pos_yup);
    origin_ = {eye_g.x, eye_g.y, eye_g.z - kEyeStand};
    prev_origin_ = origin_;
    velocity_ = {0.0f, 0.0f, 0.0f};
    eye_height_ = kEyeStand;
    prev_eye_height_ = kEyeStand;
    step_accum_ = 0.0f;
    pending_jump_ = false;
    step_distance_ = 0.0f;
    crouching_ = false;
    in_duck_ = false;
    duck_time_ms_ = 0.0f;
    on_ground_ = false;
    on_ladder_ = false;
    water_level_ = 0;
    water_type_ = kContentsEmpty;
    ladder_detach_timer_ = 0.0f;
    longjump_cooldown_ = 0.0f;
    stamina_timer_ = 0.0f;
    fuser2_ms_ = 0.0f;
    fall_velocity_ = 0.0f;
    water_exit_timer_ = 0.0f;
    ride(0, {});
    gravity_scale_ = 1.0f;
    friction_scale_ = 1.0f;
    last_events_ = {};
}

void PlayerMove::teleport_to_yup(Vec3 eye_pos_yup) noexcept {
    const Vec3 eye_g = BspCollisionWorld::yup_to_goldsrc(eye_pos_yup);
    teleport_to_goldsrc({eye_g.x, eye_g.y, eye_g.z - eye_height_});
}

void PlayerMove::teleport_to_goldsrc(Vec3 origin) noexcept {
    origin_ = origin;
    prev_origin_ = origin_;
    prev_eye_height_ = eye_height_;
    ride(0, {});
    step_accum_ = 0.0f;
    pending_jump_ = false;
    velocity_ = {0.0f, 0.0f, 0.0f};
    on_ground_ = false;
    on_ladder_ = false;
    ladder_detach_timer_ = 0.0f;
    longjump_cooldown_ = 0.0f;
    stamina_timer_ = 0.0f;
    fuser2_ms_ = 0.0f;
    fall_velocity_ = 0.0f;
    prev_jump_ = false;
}

void PlayerMove::translate_goldsrc(Vec3 delta_goldsrc) noexcept {
    origin_.x += delta_goldsrc.x;
    origin_.y += delta_goldsrc.y;
    origin_.z += delta_goldsrc.z;
    prev_origin_.x += delta_goldsrc.x;
    prev_origin_.y += delta_goldsrc.y;
    prev_origin_.z += delta_goldsrc.z;
}

Vec3 PlayerMove::eye_position_yup() const noexcept {
    constexpr f32 kFixedStep = 0.01f; // 100 Hz GoldSrc physics tick
    const f32 a = noclip_ ? 1.0f : std::clamp(step_accum_ / kFixedStep, 0.0f, 1.0f);
    const Vec3 interp{
        prev_origin_.x + (origin_.x - prev_origin_.x) * a,
        prev_origin_.y + (origin_.y - prev_origin_.y) * a,
        prev_origin_.z + (origin_.z - prev_origin_.z) * a
    };
    const f32 eye_h = prev_eye_height_ + (eye_height_ - prev_eye_height_) * a;
    return BspCollisionWorld::goldsrc_to_yup({interp.x, interp.y, interp.z + eye_h});
}

f32 PlayerMove::horizontal_speed_ups() const noexcept {
    return std::sqrt(velocity_.x * velocity_.x + velocity_.y * velocity_.y);
}

void PlayerMove::step_noclip(const MoveCommand& cmd, f32 dt) noexcept {
    const f32 speed = cmd.sprint ? 720.0f : 360.0f;
    const f32 cp = std::cos(cmd.pitch);
    const Vec3 fwd_y{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};
    const Vec3 right_y{std::cos(cmd.yaw), 0.0f, std::sin(cmd.yaw)};

    const Vec3 delta_y{
        (fwd_y.x * cmd.forward + right_y.x * cmd.right) * speed * dt,
        (fwd_y.y * cmd.forward + cmd.up) * speed * dt,
        (fwd_y.z * cmd.forward + right_y.z * cmd.right) * speed * dt
    };
    const Vec3 delta_g = BspCollisionWorld::yup_to_goldsrc(delta_y);
    origin_.x += delta_g.x;
    origin_.y += delta_g.y;
    origin_.z += delta_g.z;
    velocity_ = {delta_g.x / std::max(dt, 1e-4f), delta_g.y / std::max(dt, 1e-4f), delta_g.z / std::max(dt, 1e-4f)};
    on_ground_ = false;
    on_ladder_ = false;
    water_level_ = 0;
    water_type_ = kContentsEmpty;
    fall_velocity_ = 0.0f;
}

void PlayerMove::apply_friction(f32 dt) noexcept {
    const f32 speed = std::sqrt(velocity_.x * velocity_.x + velocity_.y * velocity_.y + velocity_.z * velocity_.z);
    if (speed < 0.1f) {
        velocity_.x = 0.0f;
        velocity_.y = 0.0f;
        return;
    }

    const f32 stop_speed = std::max(1.0f, params_.sv_stopspeed);
    const f32 control = (speed < stop_speed) ? stop_speed : speed;
    const f32 drop = control * effective_friction() * friction_scale_ * dt;
    const f32 new_speed = std::max(0.0f, speed - drop);
    const f32 scale = new_speed / speed;
    velocity_.x *= scale;
    velocity_.y *= scale;
    velocity_.z *= scale;
}

void PlayerMove::accelerate(Vec3 wish_dir, f32 wish_speed, f32 accel, f32 dt) noexcept {
    const f32 current_speed = math::dot(velocity_, wish_dir);
    const f32 add_speed = wish_speed - current_speed;
    if (add_speed <= 0.0f) return;

    f32 accel_speed = accel * dt * wish_speed;
    if (accel_speed > add_speed) accel_speed = add_speed;

    velocity_.x += accel_speed * wish_dir.x;
    velocity_.y += accel_speed * wish_dir.y;
    velocity_.z += accel_speed * wish_dir.z;
}

void PlayerMove::air_accelerate(Vec3 wish_dir, f32 wish_speed, f32 accel, f32 dt) noexcept {
    const f32 capped_wish = std::min(wish_speed, kAirWishCap);
    const f32 current_speed = math::dot(velocity_, wish_dir);
    const f32 add_speed = capped_wish - current_speed;
    if (add_speed <= 0.0f) return;

    f32 accel_speed = accel * wish_speed * dt;
    if (accel_speed > add_speed) accel_speed = add_speed;

    velocity_.x += accel_speed * wish_dir.x;
    velocity_.y += accel_speed * wish_dir.y;
    velocity_.z += accel_speed * wish_dir.z;
}

void PlayerMove::categorize_position(const BspCollisionWorld& world) noexcept {
    // 1. Categorize water level & hazard contents (kContentsWater / kContentsSlime / kContentsLava)
    const f32 half_h = crouching_ ? 18.0f : 36.0f;
    water_level_ = 0;
    water_type_ = kContentsEmpty;
    const i32 feet_c = world.water_contents_at({origin_.x, origin_.y, origin_.z - half_h + 2.0f});
    if (feet_c != kContentsEmpty) {
        water_level_ = 1;
        water_type_ = feet_c;
        const i32 waist_c = world.water_contents_at({origin_.x, origin_.y, origin_.z});
        if (waist_c != kContentsEmpty) {
            water_level_ = 2;
            water_type_ = waist_c;
            const i32 eye_c = world.water_contents_at({origin_.x, origin_.y, origin_.z + eye_height_});
            if (eye_c != kContentsEmpty) {
                water_level_ = 3;
                water_type_ = eye_c;
            }
        }
    }

    // 2. Categorize ladder contact
    const u32 hull = crouching_ ? 3u : 1u;
    on_ladder_ = (ladder_detach_timer_ <= 0.0f) && world.is_touching_ladder(origin_, hull);

    // 3. Categorize ground support
    if (velocity_.z > 180.0f || on_ladder_ || is_lifted()) {
        on_ground_ = false;
        return;
    }
    const Vec3 probe{origin_.x, origin_.y, origin_.z - kGroundReach};
    const TraceResult tr = world.trace_hull(origin_, probe, hull);
    on_ground_ = (tr.fraction < 1.0f && tr.plane_normal.z >= 0.7f);
}

void PlayerMove::step_duck(const BspCollisionWorld& world, const MoveCommand& cmd) noexcept {
    // Authentic GoldSrc PM_Duck (pm_shared.c):
    // - On ground: holding duck starts a 0.4s (TIME_TO_DUCK) spline transition (`in_duck_ = true`,
    //   `duck_time_ms_` counts down from 1000 -> 600 ms) smoothly lowering world-space eye Z by 34u
    //   (from floor+64 to floor+30), then switches to Hull 3 (`crouching_ = true`, `origin_.z -= 18`,
    //   `eye_height_ = 12`) with zero camera discontinuity when the 0.4s duck completes.
    //   Releasing duck early on ground performs a GoldSrc duck-tap and eases back to 28u.
    // - In mid-air: pressing duck switches immediately to Hull 3 (`crouching_ = true`) so Half-Life
    //   crouch-jumping over 54u obstacles works instantaneously without teleporting mid-air uncrouch.
    auto try_uncrouch = [&]() noexcept -> bool {
        if (!crouching_) {
            in_duck_ = false;
            duck_time_ms_ = 0.0f;
            return true;
        }
        if (on_ground_) {
            const Vec3 stand_pos{origin_.x, origin_.y, origin_.z + 18.0f};
            const TraceResult tr = world.trace_hull(stand_pos, stand_pos, 1u);
            if (!tr.start_solid && !tr.all_solid) {
                crouching_ = false;
                in_duck_ = false;
                duck_time_ms_ = 0.0f;
                origin_ = stand_pos;
                eye_height_ -= 18.0f;
                return true;
            }
            return false;
        }
        // Mid-air uncrouch: keep origin in place when clear (never teleport upward by +18u in open air!)
        const TraceResult tr = world.trace_hull(origin_, origin_, 1u);
        if (!tr.start_solid && !tr.all_solid) {
            crouching_ = false;
            in_duck_ = false;
            duck_time_ms_ = 0.0f;
            return true;
        }
        const Vec3 lifted_pos{origin_.x, origin_.y, origin_.z + 18.0f};
        const TraceResult tr_up = world.trace_hull(lifted_pos, lifted_pos, 1u);
        if (!tr_up.start_solid && !tr_up.all_solid) {
            crouching_ = false;
            in_duck_ = false;
            duck_time_ms_ = 0.0f;
            origin_ = lifted_pos;
            eye_height_ -= 18.0f;
            return true;
        }
        return false;
    };

    if (cmd.crouch) {
        if (!crouching_ && !in_duck_) {
            in_duck_ = true;
            duck_time_ms_ = kDuckStartMs;
        }
        if (in_duck_) {
            if (!on_ground_ || duck_time_ms_ <= kDuckDoneMs) {
                const bool was_ducked = crouching_;
                crouching_ = true;
                in_duck_ = false;
                duck_time_ms_ = 0.0f;
                if (!was_ducked && on_ground_) {
                    origin_.z -= 18.0f;
                    eye_height_ = kEyeCrouch;
                }
            } else {
                // While Hull 1 center is still floor+36, world eye Z lowers smoothly from floor+64 (eye_height=28)
                // to floor+30 (eye_height=-6), matching Hull 3 center (floor+18) + kEyeCrouch (12) = floor+30!
                const f32 time_elapsed_s = std::max(0.0f, (kDuckStartMs - duck_time_ms_) * 0.001f);
                const f32 frac = std::clamp(time_elapsed_s / kTimeToDuckS, 0.0f, 1.0f);
                const f32 spline = frac * frac * (3.0f - 2.0f * frac);
                constexpr f32 kInDuckTargetEye = kEyeCrouch - 18.0f; // -6.0f relative to Hull 1 center
                eye_height_ = kEyeStand + (kInDuckTargetEye - kEyeStand) * spline;
                return;
            }
        }
    } else if (crouching_ || in_duck_) {
        (void)try_uncrouch();
    }

    const f32 target_eye = crouching_ ? kEyeCrouch : kEyeStand;
    eye_height_ += (target_eye - eye_height_) * (1.0f - std::exp(-16.0f * 0.01f));
    if (std::abs(target_eye - eye_height_) < 0.02f) {
        eye_height_ = target_eye;
    }
}

bool PlayerMove::fly_move(const BspCollisionWorld& world, f32 dt) noexcept {
    const u32 hull = crouching_ ? 3u : 1u;
    Vec3 original_vel = velocity_;
    const Vec3 primal_vel = velocity_;
    std::array<Vec3, 5> planes{};
    int num_planes = 0;
    bool hit_anything = false;
    f32 time_left = dt;

    for (int bump = 0; bump < 4; ++bump) {
        if (time_left <= 1e-5f) break;

        const Vec3 end{
            origin_.x + velocity_.x * time_left,
            origin_.y + velocity_.y * time_left,
            origin_.z + velocity_.z * time_left
        };

        const TraceResult tr = world.trace_hull(origin_, end, hull);
        if (tr.all_solid) {
            hit_anything = true;
            // Tiny steps first: a rider who leans on a wall of a tram is inside it by a rounding error in every tick.
            constexpr f32 kHair = 1.0f / 256.0f;
            constexpr std::array<Vec3, 24> kNudgeOffsets = {{
                {kHair, 0.0f, 0.0f}, {-kHair, 0.0f, 0.0f}, {0.0f, kHair, 0.0f},
                {0.0f, -kHair, 0.0f}, {0.0f, 0.0f, kHair}, {0.0f, 0.0f, -kHair},
                {0.0f, 0.0f, 1.0f},  {0.0f, 0.0f, 2.0f},  {0.0f, 0.0f, 4.0f},
                {1.0f, 0.0f, 0.0f},  {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},  {0.0f, -1.0f, 0.0f},
                {2.0f, 0.0f, 0.0f},  {-2.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f},  {0.0f, -2.0f, 0.0f},
                {2.0f, 2.0f, 1.0f},  {-2.0f, 2.0f, 1.0f}, {2.0f, -2.0f, 1.0f}, {-2.0f, -2.0f, 1.0f},
                {4.0f, 0.0f, 2.0f},  {-4.0f, 0.0f, 2.0f}, {0.0f, 0.0f, -2.0f}
            }};
            bool nudged = false;
            for (const Vec3& off : kNudgeOffsets) {
                const Vec3 cand{origin_.x + off.x, origin_.y + off.y, origin_.z + off.z};
                const TraceResult ntr = world.trace_hull(cand, cand, hull);
                if (!ntr.all_solid && !ntr.start_solid) {
                    origin_ = cand;
                    nudged = true;
                    break;
                }
            }
            if (!nudged) {
                velocity_ = {0.0f, 0.0f, 0.0f};
                return true;
            }
            continue;
        }

        if (tr.fraction > 0.0f) {
            origin_ = tr.end_pos;
            original_vel = velocity_;
            num_planes = 0;
        }
        if (tr.fraction == 1.0f) {
            break;
        }

        hit_anything = true;
        time_left -= time_left * tr.fraction;

        if (num_planes < 5) {
            planes[static_cast<std::size_t>(num_planes++)] = tr.plane_normal;
        }

        int i = 0;
        for (; i < num_planes; ++i) {
            velocity_ = clip_velocity(original_vel, planes[static_cast<std::size_t>(i)]);
            int j = 0;
            for (; j < num_planes; ++j) {
                if (j != i && math::dot(velocity_, planes[static_cast<std::size_t>(j)]) < 0.0f) {
                    break;
                }
            }
            if (j == num_planes) break;
        }

        if (i == num_planes) {
            if (num_planes == 2) {
                const Vec3 raw_crease = math::cross(planes[0], planes[1]);
                const f32 crease_len_sq = math::dot(raw_crease, raw_crease);
                if (crease_len_sq < 1e-6f) {
                    velocity_ = {0.0f, 0.0f, 0.0f};
                    break;
                }
                const f32 inv_len = 1.0f / std::sqrt(crease_len_sq);
                const Vec3 crease{raw_crease.x * inv_len, raw_crease.y * inv_len, raw_crease.z * inv_len};
                const f32 d = math::dot(crease, velocity_);
                velocity_ = {crease.x * d, crease.y * d, crease.z * d};
            } else {
                velocity_ = {0.0f, 0.0f, 0.0f};
                break;
            }
        }

        if (math::dot(velocity_, primal_vel) <= 0.0f) {
            velocity_ = {0.0f, 0.0f, 0.0f};
            break;
        }
    }
    return hit_anything;
}

void PlayerMove::step_slide_move(const BspCollisionWorld& world, f32 dt) noexcept {
    const Vec3 start_org = origin_;
    const Vec3 start_vel = velocity_;
    const u32 hull = crouching_ ? 3u : 1u;
    const f32 step_size = std::clamp(params_.sv_stepsize, 1.0f, 4096.0f);

    if (fly_move(world, dt)) {
        const Vec3 down_org = origin_;
        const Vec3 down_vel = velocity_;

        const Vec3 up_dest{start_org.x, start_org.y, start_org.z + step_size};
        const TraceResult up_tr = world.trace_hull(start_org, up_dest, hull);
        if (!up_tr.all_solid && !up_tr.start_solid) {
            const f32 step_gained = up_tr.end_pos.z - start_org.z;
            if (step_gained > 0.0f) {
                origin_ = up_tr.end_pos;
                velocity_ = start_vel;
                fly_move(world, dt);

                const Vec3 drop_dest{origin_.x, origin_.y, origin_.z - (step_gained + 1.0f)};
                const TraceResult down_tr = world.trace_hull(origin_, drop_dest, hull);
                if (down_tr.all_solid || down_tr.start_solid || down_tr.fraction >= 1.0f || down_tr.plane_normal.z < 0.7f) {
                    origin_ = down_org;
                    velocity_ = down_vel;
                } else {
                    origin_ = down_tr.end_pos;

                    const f32 down_dist = (down_org.x - start_org.x) * (down_org.x - start_org.x) +
                                          (down_org.y - start_org.y) * (down_org.y - start_org.y);
                    const f32 step_dist = (origin_.x - start_org.x) * (origin_.x - start_org.x) +
                                          (origin_.y - start_org.y) * (origin_.y - start_org.y);

                    if (down_dist >= step_dist) {
                        origin_ = down_org;
                        velocity_ = down_vel;
                    } else {
                        velocity_.z = down_vel.z;
                    }
                }
            }
        }
    }

    // A player who walks down a ramp stays on it (#20). Stairs and edges are higher, there the player falls.
    if (on_ground_ && velocity_.z <= 180.0f) {
        const Vec3 snap_dest{origin_.x, origin_.y, origin_.z - kGroundReach};
        const TraceResult snap_tr = world.trace_hull(origin_, snap_dest, hull);
        if (!snap_tr.all_solid && !snap_tr.start_solid &&
            snap_tr.fraction < 1.0f && snap_tr.plane_normal.z >= 0.7f) {
            origin_ = snap_tr.end_pos;
            velocity_.z = 0.0f;
        }
    }
}

Vec3 PlayerMove::ladder_normal(const BspCollisionWorld& world, f32 yaw) const noexcept {
    Vec3 normal{};
    if (world.find_ladder_normal(origin_, crouching_ ? 3u : 1u, normal) && math::dot(normal, normal) > 1e-6f) return normal;
    return {-std::sin(yaw), -std::cos(yaw), 0.0f};
}

void PlayerMove::step_ladder_move(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept {
    fall_velocity_ = 0.0f;
    // The player flies where they look. The part of it that goes into the ladder becomes a way up, and the part that
    // goes away from the ladder a way down. So looking up and walking into the ladder is faster than either alone.
    const Vec3 n = ladder_normal(world, cmd.yaw);
    const Vec3 ahead = view_direction(cmd);
    const Vec3 wish{
        (ahead.x * cmd.forward + std::cos(cmd.yaw) * cmd.right) * kLadderMaxSpeed,
        (ahead.y * cmd.forward - std::sin(cmd.yaw) * cmd.right) * kLadderMaxSpeed,
        (ahead.z * cmd.forward + cmd.up * 0.7f) * kLadderMaxSpeed
    };
    const f32 away = math::dot(wish, n);
    velocity_ = {wish.x - n.x * away, wish.y - n.y * away, wish.z - away};
    if (away > 0.0f) {
        // At the foot of the ladder, the player can walk away from it.
        const Vec3 below{origin_.x, origin_.y, origin_.z - kGroundReach};
        if (world.trace_hull(origin_, below, crouching_ ? 3u : 1u).fraction < 1.0f) {
            velocity_.x += n.x * kLadderMaxSpeed;
            velocity_.y += n.y * kLadderMaxSpeed;
        }
    }

    const Vec3 before = origin_;
    fly_move(world, dt);

    const f32 dz = std::abs(origin_.z - before.z);
    step_distance_ += dz;
    if (step_distance_ >= kLadderStride) {
        step_distance_ = 0.0f;
        if (!(params_.cs_movement && cmd.sprint)) {
            last_events_.ladder_step = true;
        }
    }
}

// A player who swims at the surface towards a wall climbs out, if there is room above its edge. No jump key is needed.
bool PlayerMove::start_water_exit(const BspCollisionWorld& world, const MoveCommand& cmd) noexcept {
    constexpr f32 kReach = 24.0f;
    constexpr f32 kWallHeight = 8.0f; // above the middle of the player
    const Vec3 ahead{std::sin(cmd.yaw), std::cos(cmd.yaw), 0.0f};
    if (cmd.forward <= 0.0f || velocity_.z < -180.0f || velocity_.x * ahead.x + velocity_.y * ahead.y < 0.0f) return false;

    const auto look = [&](f32 height) {
        const Vec3 from{origin_.x, origin_.y, origin_.z + height};
        return world.trace_hull(from, {from.x + ahead.x * kReach, from.y + ahead.y * kReach, from.z}, 0u);
    };
    const TraceResult wall = look(kWallHeight);
    if (wall.fraction >= 1.0f || wall.start_solid || std::abs(wall.plane_normal.z) >= 0.1f) return false;
    const TraceResult edge = look(crouching_ ? 18.0f : 36.0f);
    if (edge.fraction < 1.0f || edge.start_solid) return false;

    water_exit_dir_ = {-wall.plane_normal.x, -wall.plane_normal.y, 0.0f};
    water_exit_timer_ = kWaterExitTimeS;
    velocity_.z = kWaterExitUp;
    last_events_.jumped = true;
    return true;
}

void PlayerMove::step_water_exit(const BspCollisionWorld& world, f32 dt) noexcept {
    fall_velocity_ = 0.0f;
    // Out of the water, the player goes on as in any jump.
    water_exit_timer_ = (water_level_ == 0) ? 0.0f : std::max(0.0f, water_exit_timer_ - dt);
    velocity_.x = water_exit_dir_.x * kWaterExitForward;
    velocity_.y = water_exit_dir_.y * kWaterExitForward;
    fly_move(world, dt);
}

void PlayerMove::step_water_move(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept {
    fall_velocity_ = 0.0f;
    if (water_level_ == 2) (void)start_water_exit(world, cmd);
    if (cmd.jump && water_exit_timer_ <= 0.0f) velocity_.z = kSwimUpSpeed;

    const Vec3 ahead = view_direction(cmd);
    Vec3 wish{
        ahead.x * cmd.forward + std::cos(cmd.yaw) * cmd.right,
        ahead.y * cmd.forward - std::sin(cmd.yaw) * cmd.right,
        ahead.z * cmd.forward
    };
    const f32 keys = math::length(wish);
    const f32 share = params_.max_speed * (crouching_ ? kDuckShare : 1.0f) / std::max(1.0f, keys);
    wish = {wish.x * share, wish.y * share, wish.z * share};
    if (keys < 0.05f) wish.z -= kSinkSpeed;

    const f32 speed = math::length(velocity_);
    const f32 slower = speed * std::max(0.0f, 1.0f - effective_friction() * friction_scale_ * dt);
    if (speed > 1e-4f) {
        const f32 scale = slower / speed;
        velocity_ = {velocity_.x * scale, velocity_.y * scale, velocity_.z * scale};
    }
    const f32 wish_len = math::length(wish);
    const f32 wish_speed = wish_len * kSwimShare;
    if (wish_speed > slower) {
        const f32 add = std::min(wish_speed - slower, effective_accelerate() * wish_speed * friction_scale_ * dt) / wish_len;
        velocity_ = {velocity_.x + wish.x * add, velocity_.y + wish.y * add, velocity_.z + wish.z * add};
    }

    const Vec3 before = origin_;
    velocity_ = math::add(velocity_, base_velocity_);
    const u32 hull = crouching_ ? 3u : 1u;
    const Vec3 dest{origin_.x + velocity_.x * dt, origin_.y + velocity_.y * dt, origin_.z + velocity_.z * dt};
    // Swimming over a step or up a ramp works like walking: a free place that is not higher than a step is good enough.
    const Vec3 above{dest.x, dest.y, dest.z + std::clamp(params_.sv_stepsize, 1.0f, 4096.0f) + 1.0f};
    const TraceResult down = world.trace_hull(above, dest, hull);
    if (!down.start_solid && !down.all_solid && world.trace_hull(origin_, {origin_.x, origin_.y, down.end_pos.z}, hull).fraction >= 1.0f) {
        origin_ = down.end_pos;
    } else {
        fly_move(world, dt);
    }
    velocity_ = math::sub(velocity_, base_velocity_);

    const f32 dxy = std::sqrt(
        (origin_.x - before.x) * (origin_.x - before.x) +
        (origin_.y - before.y) * (origin_.y - before.y)
    );
    step_distance_ += dxy;
    if (step_distance_ >= kFootstepStride * 1.1f) {
        step_distance_ = 0.0f;
        last_events_.water_step = true;
    }
}

void PlayerMove::ride(i32 entity_id, Vec3 velocity_goldsrc) noexcept {
    ride_entity_ = std::max(0, entity_id);
    ride_velocity_ = velocity_goldsrc;
    if (on_ground_ || ride_entity_ == 0) jumped_on_ride_ = false;
}

void PlayerMove::leave_ride() noexcept {
    if (jumped_on_ride_ && std::isfinite(math::length(ride_velocity_))) {
        velocity_.x += ride_velocity_.x;
        velocity_.y += ride_velocity_.y;
        velocity_.z += std::max(0.0f, ride_velocity_.z);
    }
    ride(0, {});
}

// A jump turns the base velocity into the player's own. The rest of the tick must not add it a second time, and take it
// away again after a wall has stopped the player.
Vec3 PlayerMove::take_base_velocity() noexcept {
    const Vec3 v{base_velocity_.x, base_velocity_.y, std::max(0.0f, base_velocity_.z)};
    base_velocity_ = {0.0f, 0.0f, 0.0f};
    return v;
}

void PlayerMove::check_jump(const MoveCommand& cmd, Vec3 fwd_g) noexcept {
    if (!cmd.jump || !on_ground_) return;
    if (prev_jump_ && !params_.auto_bhop) return;

    jumped_on_ride_ = true;
    const Vec3 base = asks_zones_ ? Vec3{} : take_base_velocity(); // `enter_zones` does it when the player leaves
    const bool can_longjump = !params_.cs_movement && has_longjump_ && on_ground_ &&
                              (crouching_ || in_duck_) && longjump_cooldown_ <= 0.0f &&
                              (cmd.forward > 0.1f || horizontal_speed_ups() >= 50.0f);
    if (can_longjump) {
        const f32 flen = std::sqrt(fwd_g.x * fwd_g.x + fwd_g.y * fwd_g.y);
        const f32 fx = (flen > 1e-4f) ? (fwd_g.x / flen) : 0.0f;
        const f32 fy = (flen > 1e-4f) ? (fwd_g.y / flen) : 1.0f;
        velocity_.x = fx * 560.0f + base.x;
        velocity_.y = fy * 560.0f + base.y;
        velocity_.z = 299.33f + base.z;
        on_ground_ = false;
        longjump_cooldown_ = 1.0f;
        last_events_.long_jumped = true;
        last_events_.jumped = true;
        return;
    }

    // Authentic GoldSrc / CS 1.6 fuser2 jump-stamina curve (pm_shared.c PM_Jump):
    // Consecutive jumps before fuser2_ms_ decays to 0 scale down vertical jump impulse.
    f32 jump_vel = std::sqrt(2.0f * effective_gravity() * 45.0f); // 268.328157 at 800 gravity
    if (params_.cs_movement && !params_.auto_bhop) {
        if (fuser2_ms_ > 0.0f) {
            const f32 stam_ratio = (fuser2_ms_ * 0.001f) * 19.0f; // [0..25]
            const f32 factor = std::clamp((100.0f - stam_ratio) * 0.01f, 0.65f, 1.0f);
            jump_vel *= factor;
        }
        fuser2_ms_ = kFuser2MaxMs;
    }

    velocity_.x += base.x;
    velocity_.y += base.y;
    velocity_.z = jump_vel + base.z;
    on_ground_ = false;
    last_events_.jumped = true;
}

// Who leaves a zone keeps the speed that it gave them. Upwards it was the player's own speed all the time.
void PlayerMove::enter_zones(const ZoneEffects& zones, f32 dt) noexcept {
    const Vec3 push = std::isfinite(math::length(zones.push_goldsrc)) ? zones.push_goldsrc : Vec3{};
    if (push.x == 0.0f && push.y == 0.0f) {
        velocity_.x += zone_push_.x * (1.0f + dt * 0.5f);
        velocity_.y += zone_push_.y * (1.0f + dt * 0.5f);
    }
    zone_push_ = push;
    lift_ = push.z;
    base_velocity_ = {push.x, push.y, water_level_ >= 2 ? push.z : 0.0f};
    if (zones.gravity_scale > 0.0f) set_gravity_scale(zones.gravity_scale);
    set_friction_scale(zones.friction_scale);
}

void PlayerMove::step(const BspCollisionWorld& world, const MoveCommand& raw_cmd, f32 dt, const ZoneQuery& zones) noexcept {
    last_events_ = {};
    asks_zones_ = static_cast<bool>(zones);
    if (!std::isfinite(dt) || dt <= 0.0f) return;
    dt = std::min(dt, 0.05f);

    MoveCommand cmd = raw_cmd;
    auto clean_axis = [](f32 v) noexcept -> f32 {
        return std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
    };
    auto clean_angle = [](f32 v) noexcept -> f32 {
        return std::isfinite(v) ? v : 0.0f;
    };
    cmd.forward = clean_axis(cmd.forward);
    cmd.right   = clean_axis(cmd.right);
    cmd.up      = clean_axis(cmd.up);
    cmd.yaw     = clean_angle(cmd.yaw);
    cmd.pitch   = clean_angle(cmd.pitch);

    if (noclip_ || !world.valid()) {
        step_noclip(cmd, dt);
        prev_origin_ = origin_;
        prev_eye_height_ = eye_height_;
        step_accum_ = 0.0f;
        prev_jump_ = cmd.jump;
        return;
    }

    constexpr f32 kFixedStep = 0.01f;
    pending_jump_ = pending_jump_ || cmd.jump;
    step_accum_ = std::min(step_accum_ + dt, kFixedStep * 6.0f);

    MoveEvents merged{};
    int substeps = 0;
    while (step_accum_ >= kFixedStep - 1e-6f && substeps < 6) {
        step_accum_ = std::max(0.0f, step_accum_ - kFixedStep);
        prev_origin_ = origin_;
        prev_eye_height_ = eye_height_;

        MoveCommand sub_cmd = cmd;
        sub_cmd.jump = cmd.jump || pending_jump_;
        pending_jump_ = false;

        last_events_ = {};
        if (asks_zones_) enter_zones(zones(*this), kFixedStep);
        step_fixed(world, sub_cmd, kFixedStep);

        merged.jumped        = merged.jumped        || last_events_.jumped;
        merged.long_jumped   = merged.long_jumped   || last_events_.long_jumped;
        merged.landed        = merged.landed        || last_events_.landed;
        merged.footstep      = merged.footstep      || last_events_.footstep;
        merged.ladder_step   = merged.ladder_step   || last_events_.ladder_step;
        merged.water_step    = merged.water_step    || last_events_.water_step;
        merged.entered_water = merged.entered_water || last_events_.entered_water;
        merged.exited_water  = merged.exited_water  || last_events_.exited_water;
        merged.land_speed    = std::max(merged.land_speed, last_events_.land_speed);
        merged.fall_damage   = std::max(merged.fall_damage, last_events_.fall_damage);
        ++substeps;
    }
    last_events_ = merged;
}

void PlayerMove::step_fixed(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept {
    struct JumpEdgeGuard { bool& dst; bool val; ~JumpEdgeGuard() { dst = val; } } jump_guard{prev_jump_, cmd.jump};

    const f32 dt_ms = dt * 1000.0f;
    if (ladder_detach_timer_ > 0.0f) {
        ladder_detach_timer_ = std::max(0.0f, ladder_detach_timer_ - dt);
    }
    if (longjump_cooldown_ > 0.0f) {
        longjump_cooldown_ = std::max(0.0f, longjump_cooldown_ - dt);
    }
    if (stamina_timer_ > 0.0f) {
        stamina_timer_ = std::max(0.0f, stamina_timer_ - dt);
    }
    if (fuser2_ms_ > 0.0f) {
        fuser2_ms_ = std::max(0.0f, fuser2_ms_ - dt_ms);
    }
    if (duck_time_ms_ > 0.0f) {
        duck_time_ms_ = std::max(0.0f, duck_time_ms_ - dt_ms);
    }

    // CS 1.6 mp_freezetime / C4 plant-defuse lock: zero horizontal velocity, no walking or jumping
    if (params_.frozen) {
        velocity_.x = 0.0f;
        velocity_.y = 0.0f;
        categorize_position(world);
        if (!on_ground_) {
            const f32 eff_grav = effective_gravity() * gravity_scale_;
            velocity_.z -= eff_grav * dt * 0.5f;
            fly_move(world, dt);
            velocity_.z -= eff_grav * dt * 0.5f;
            categorize_position(world);
        }
        if (on_ground_ && velocity_.z < 0.0f) {
            velocity_.z = 0.0f;
        }
        velocity_.x = 0.0f;
        velocity_.y = 0.0f;
        return;
    }

    const bool was_on_ground = on_ground_;
    const i32 prev_water = water_level_;

    // PM_Duck: 0.4s duck transition, duck-tap, mid-air crouch-jump, and headroom-checked uncrouch
    step_duck(world, cmd);

    categorize_position(world);

    if (prev_water == 0 && water_level_ > 0) {
        last_events_.entered_water = true;
        fall_velocity_ = 0.0f;
    } else if (prev_water > 0 && water_level_ == 0) {
        last_events_.exited_water = true;
    }

    if (on_ladder_ && cmd.jump) {
        // Pushes off and falls from here on, as from any edge.
        const Vec3 n = ladder_normal(world, cmd.yaw);
        velocity_ = {n.x * kLadderPushOff, n.y * kLadderPushOff, 0.0f};
        on_ladder_ = false;
        ladder_detach_timer_ = 0.25f;
        last_events_.jumped = true;
    }
    if (on_ladder_) {
        water_exit_timer_ = 0.0f;
        step_ladder_move(world, cmd, dt);
        categorize_position(world);
        return;
    }

    if (water_exit_timer_ > 0.0f) {
        step_water_exit(world, dt);
        categorize_position(world);
        return;
    }

    if (water_level_ >= 2) {
        step_water_move(world, cmd, dt);
        categorize_position(world);
        return;
    }

    const Vec3 fwd_g{std::sin(cmd.yaw), std::cos(cmd.yaw), 0.0f};
    const Vec3 right_g{std::cos(cmd.yaw), -std::sin(cmd.yaw), 0.0f};

    check_jump(cmd, fwd_g);

    Vec3 wish_vel{
        fwd_g.x * cmd.forward + right_g.x * cmd.right,
        fwd_g.y * cmd.forward + right_g.y * cmd.right,
        0.0f
    };

    const f32 wish_len = std::sqrt(wish_vel.x * wish_vel.x + wish_vel.y * wish_vel.y);
    f32 max_spd = params_.max_speed;
    bool silent_walk = false;
    const bool duck_slow = crouching_; // full speed until the player is down
    if (params_.cs_movement) {
        f32 base_spd = std::min(params_.max_speed, std::max(60.0f, params_.weapon_max_speed));
        if (stamina_timer_ > 0.0f) {
            const f32 stamina_frac = std::clamp(stamina_timer_ / kCsStaminaMaxS, 0.0f, 1.0f);
            base_spd *= (1.0f - 0.35f * stamina_frac);
        } else if (fuser2_ms_ > 0.0f && !params_.auto_bhop) {
            const f32 f2_frac = std::clamp(fuser2_ms_ / kFuser2MaxMs, 0.0f, 1.0f);
            base_spd *= (1.0f - 0.18f * f2_frac);
        }
        if (duck_slow) {
            max_spd = base_spd * std::clamp(params_.crouch_speed_ratio, 0.15f, 1.0f);
            silent_walk = true;
        } else if (cmd.sprint) {
            max_spd = base_spd * std::clamp(params_.walk_speed_ratio, 0.20f, 1.0f);
            silent_walk = true;
        } else {
            max_spd = base_spd;
        }
    } else {
        if (duck_slow) {
            max_spd = params_.max_speed * kDuckShare;
        } else if (cmd.sprint && params_.hl1_shift_mode == 1) {
            max_spd = params_.max_speed * std::clamp(params_.walk_speed_ratio, 0.20f, 1.0f);
            silent_walk = true;
        } else if (cmd.sprint && params_.hl1_shift_mode == 2 && params_.sv_allow_sprint) {
            max_spd = params_.max_speed * 1.35f;
        } else {
            max_spd = params_.max_speed;
        }
    }

    Vec3 wish_dir{0.0f, 0.0f, 0.0f};
    f32 wish_speed = 0.0f;
    if (wish_len > 1e-4f) {
        const f32 inv = 1.0f / wish_len;
        wish_dir = {wish_vel.x * inv, wish_vel.y * inv, 0.0f};
        wish_speed = std::min(1.0f, wish_len) * max_spd;
    }

    const Vec3 before = origin_;
    const bool has_base_vel =
        (base_velocity_.x * base_velocity_.x +
         base_velocity_.y * base_velocity_.y +
         base_velocity_.z * base_velocity_.z) > 1e-6f;

    if (on_ground_) {
        fall_velocity_ = 0.0f;
        apply_friction(dt);
        accelerate(wish_dir, wish_speed, effective_accelerate(), dt);
        velocity_.z = 0.0f;
        if (!has_base_vel &&
            wish_speed < 1e-3f &&
            (velocity_.x * velocity_.x + velocity_.y * velocity_.y) < 1.0f) {
            velocity_.x = 0.0f;
            velocity_.y = 0.0f;
        } else {
            velocity_.x += base_velocity_.x;
            velocity_.y += base_velocity_.y;
            velocity_.z += base_velocity_.z;
            step_slide_move(world, dt);
            velocity_.x -= base_velocity_.x;
            velocity_.y -= base_velocity_.y;
            velocity_.z -= base_velocity_.z;
        }

        const f32 dxy = std::sqrt(
            (origin_.x - before.x) * (origin_.x - before.x) +
            (origin_.y - before.y) * (origin_.y - before.y)
        );
        step_distance_ += dxy;
        if (step_distance_ >= kFootstepStride) {
            step_distance_ = 0.0f;
            if (!silent_walk) {
                if (water_level_ >= 1) {
                    last_events_.water_step = true;
                } else {
                    last_events_.footstep = true;
                }
            }
        }
    } else {
        const f32 eff_grav = effective_gravity() * gravity_scale_;
        velocity_.z += lift_ * dt - eff_grav * dt * 0.5f;
        if (velocity_.z < 0.0f) {
            fall_velocity_ = std::max(fall_velocity_, -velocity_.z);
        }
        air_accelerate(wish_dir, wish_speed, effective_air_accelerate(), dt);
        velocity_.x += base_velocity_.x;
        velocity_.y += base_velocity_.y;
        velocity_.z += base_velocity_.z;
        fly_move(world, dt);
        velocity_.x -= base_velocity_.x;
        velocity_.y -= base_velocity_.y;
        velocity_.z -= base_velocity_.z;
        velocity_.z -= eff_grav * dt * 0.5f;
        if (velocity_.z < 0.0f) {
            fall_velocity_ = std::max(fall_velocity_, -velocity_.z);
        }
    }

    categorize_position(world);
    // GoldSrc PM_CheckFalling: evaluate landing events & fall damage on air -> ground transition
    if (!was_on_ground && on_ground_) {
        if (fall_velocity_ > kLandingSpeed) {
            last_events_.landed = true;
            last_events_.land_speed = fall_velocity_;
            if (water_level_ == 0) {
                last_events_.fall_damage = compute_goldsrc_fall_damage(fall_velocity_);
            }
            step_distance_ = 0.0f;
            if (params_.cs_movement) {
                stamina_timer_ = kCsStaminaMaxS;
                if (!params_.auto_bhop && fall_velocity_ > 220.0f) {
                    fuser2_ms_ = std::max(fuser2_ms_, kFuser2MaxMs * 0.85f);
                }
            }
        }
        fall_velocity_ = 0.0f;
    }
    if (on_ground_ && velocity_.z < 0.0f) {
        velocity_.z = 0.0f;
    }
}

bool PlayerMove::resolve_moving_solid_push(const BspCollisionWorld& world, Vec3 mover_delta_goldsrc) noexcept {
    if (noclip_ || !world.valid()) return false;
    const f32 d2 = mover_delta_goldsrc.x * mover_delta_goldsrc.x +
                   mover_delta_goldsrc.y * mover_delta_goldsrc.y +
                   mover_delta_goldsrc.z * mover_delta_goldsrc.z;
    if (d2 < 1e-8f) return false;
    const u32 hull = crouching_ ? 3u : 1u;
    const TraceResult stuck = world.trace_hull(origin_, origin_, hull);
    if (!stuck.start_solid && !stuck.all_solid) {
        return false;
    }
    const Vec3 cand{
        origin_.x + mover_delta_goldsrc.x,
        origin_.y + mover_delta_goldsrc.y,
        origin_.z + mover_delta_goldsrc.z
    };
    const TraceResult tr = world.trace_hull(cand, cand, hull);
    if (!tr.start_solid && !tr.all_solid) {
        origin_ = cand;
        prev_origin_ = origin_;
        return true;
    }
    const Vec3 cand2{
        origin_.x + mover_delta_goldsrc.x * 1.5f,
        origin_.y + mover_delta_goldsrc.y * 1.5f,
        origin_.z + mover_delta_goldsrc.z * 1.5f + 2.0f
    };
    const TraceResult tr2 = world.trace_hull(cand2, cand2, hull);
    if (!tr2.start_solid && !tr2.all_solid) {
        origin_ = cand2;
        prev_origin_ = origin_;
        return true;
    }
    return false;
}

} // namespace gsr::physics
