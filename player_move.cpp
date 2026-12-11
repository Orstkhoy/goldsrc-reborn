#include "gsr/physics/player_move.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::physics {

namespace {

constexpr f32 kCrouchSpeed      = 130.0f;
constexpr f32 kStopSpeed        = 100.0f;
constexpr f32 kAirWishCap       = 30.0f;  // Classic Quake/GoldSrc 30 ups air-strafe cap!
constexpr f32 kJumpVelocity     = 268.328f;
constexpr f32 kStepSize         = 18.0f;
constexpr f32 kOverbounce       = 1.001f;
constexpr f32 kEyeStand         = 28.0f;
constexpr f32 kEyeCrouch        = 12.0f;
constexpr f32 kLadderMaxSpeed   = 200.0f;
constexpr f32 kWaterMaxSpeed    = 220.0f;
constexpr f32 kFootstepStride   = 96.0f;
constexpr f32 kLadderStride     = 52.0f;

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

} // namespace

void PlayerMove::spawn_at_yup(Vec3 eye_pos_yup, f32 /*yaw_rad*/) noexcept {
    const Vec3 eye_g = BspCollisionWorld::yup_to_goldsrc(eye_pos_yup);
    origin_ = {eye_g.x, eye_g.y, eye_g.z - kEyeStand};
    velocity_ = {0.0f, 0.0f, 0.0f};
    eye_height_ = kEyeStand;
    step_distance_ = 0.0f;
    crouching_ = false;
    on_ground_ = false;
    on_ladder_ = false;
    water_level_ = 0;
    ground_entity_id_ = -1;
    last_events_ = {};
}

void PlayerMove::teleport_to_yup(Vec3 eye_pos_yup) noexcept {
    const Vec3 eye_g = BspCollisionWorld::yup_to_goldsrc(eye_pos_yup);
    origin_ = {eye_g.x, eye_g.y, eye_g.z - eye_height_};
    velocity_ = {0.0f, 0.0f, 0.0f};
    on_ground_ = false;
    on_ladder_ = false;
    ground_entity_id_ = -1;
}

Vec3 PlayerMove::eye_position_yup() const noexcept {
    return BspCollisionWorld::goldsrc_to_yup({origin_.x, origin_.y, origin_.z + eye_height_});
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
}

void PlayerMove::apply_friction(f32 dt) noexcept {
    const f32 speed = std::sqrt(velocity_.x * velocity_.x + velocity_.y * velocity_.y + velocity_.z * velocity_.z);
    if (speed < 0.1f) {
        velocity_.x = 0.0f;
        velocity_.y = 0.0f;
        return;
    }

    const f32 control = (speed < kStopSpeed) ? kStopSpeed : speed;
    const f32 drop = control * params_.friction * dt;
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
    // 1. Categorize water level (0 = dry, 1 = feet, 2 = waist, 3 = submerged eyes)
    const f32 half_h = crouching_ ? 18.0f : 36.0f;
    water_level_ = 0;
    if (world.is_in_water({origin_.x, origin_.y, origin_.z - half_h + 2.0f})) {
        water_level_ = 1;
        if (world.is_in_water({origin_.x, origin_.y, origin_.z})) {
            water_level_ = 2;
            if (world.is_in_water({origin_.x, origin_.y, origin_.z + eye_height_})) {
                water_level_ = 3;
            }
        }
    }

    // 2. Categorize ladder contact
    const u32 hull = crouching_ ? 3u : 1u;
    on_ladder_ = world.is_touching_ladder(origin_, hull);

    // 3. Categorize ground support
    if (velocity_.z > 180.0f || on_ladder_) {
        on_ground_ = false;
        ground_entity_id_ = -1;
        return;
    }
    const Vec3 probe{origin_.x, origin_.y, origin_.z - 2.0f};
    const TraceResult tr = world.trace_hull(origin_, probe, hull);
    on_ground_ = (tr.fraction < 1.0f && tr.plane_normal.z >= 0.7f);
    ground_entity_id_ = on_ground_ ? tr.hit_entity_id : -1;
}

void PlayerMove::apply_platform_carry(
    const BspCollisionWorld& world,
    Vec3 delta_goldsrc,
    Vec3 pivot_goldsrc,
    f32 delta_yaw_rad
) noexcept {
    if (noclip_) return;
    if (!std::isfinite(delta_goldsrc.x) || !std::isfinite(delta_goldsrc.y) || !std::isfinite(delta_goldsrc.z)) {
        return;
    }

    Vec3 target = origin_;
    if (std::abs(delta_yaw_rad) > 1e-6f) {
        const f32 c = std::cos(delta_yaw_rad);
        const f32 s = std::sin(delta_yaw_rad);
        const f32 rx = origin_.x - pivot_goldsrc.x;
        const f32 ry = origin_.y - pivot_goldsrc.y;
        target.x = pivot_goldsrc.x + rx * c - ry * s;
        target.y = pivot_goldsrc.y + rx * s + ry * c;
    }
    target.x += delta_goldsrc.x;
    target.y += delta_goldsrc.y;
    target.z += delta_goldsrc.z;

    if (!world.valid()) {
        origin_ = target;
        return;
    }

    const u32 hull = crouching_ ? 3u : 1u;
    const TraceResult tr = world.trace_hull(origin_, target, hull);
    if (!tr.all_solid && !tr.start_solid) {
        origin_ = tr.end_pos;
        return;
    }

    // If the moving platform shifted slightly into our feet before carry, lift by step clearance and settle.
    const f32 lift = std::max(0.0f, delta_goldsrc.z) + 2.0f;
    const Vec3 lifted_start{origin_.x, origin_.y, origin_.z + lift};
    const Vec3 lifted_target{target.x, target.y, target.z + lift};
    const TraceResult tr2 = world.trace_hull(lifted_start, lifted_target, hull);
    if (!tr2.all_solid) {
        const Vec3 settle_end{tr2.end_pos.x, tr2.end_pos.y, tr2.end_pos.z - lift};
        const TraceResult drop = world.trace_hull(tr2.end_pos, settle_end, hull);
        origin_ = (!drop.all_solid) ? drop.end_pos : tr2.end_pos;
    }
}

void PlayerMove::fly_move(const BspCollisionWorld& world, f32 dt) noexcept {
    const u32 hull = crouching_ ? 3u : 1u;
    const Vec3 original_vel = velocity_;
    std::array<Vec3, 5> planes{};
    int num_planes = 0;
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
            velocity_ = {0.0f, 0.0f, 0.0f};
            return;
        }

        if (tr.fraction > 0.0f) {
            origin_ = tr.end_pos;
            num_planes = 0;
        }
        if (tr.fraction == 1.0f) {
            break;
        }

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
                const Vec3 crease = math::normalize(math::cross(planes[0], planes[1]));
                const f32 d = math::dot(crease, velocity_);
                velocity_ = {crease.x * d, crease.y * d, crease.z * d};
            } else {
                velocity_ = {0.0f, 0.0f, 0.0f};
                break;
            }
        }

        if (math::dot(velocity_, original_vel) <= 0.0f) {
            velocity_ = {0.0f, 0.0f, 0.0f};
            break;
        }
    }
}

void PlayerMove::step_slide_move(const BspCollisionWorld& world, f32 dt) noexcept {
    const Vec3 start_org = origin_;
    const Vec3 start_vel = velocity_;

    fly_move(world, dt);

    const Vec3 down_org = origin_;
    const Vec3 down_vel = velocity_;

    const u32 hull = crouching_ ? 3u : 1u;
    const Vec3 up_dest{start_org.x, start_org.y, start_org.z + kStepSize};
    const TraceResult up_tr = world.trace_hull(start_org, up_dest, hull);
    if (up_tr.all_solid || up_tr.start_solid) {
        return;
    }

    origin_ = up_tr.end_pos;
    velocity_ = start_vel;
    fly_move(world, dt);

    const Vec3 drop_dest{origin_.x, origin_.y, origin_.z - kStepSize};
    const TraceResult down_tr = world.trace_hull(origin_, drop_dest, hull);
    if (down_tr.all_solid || down_tr.start_solid || down_tr.fraction >= 1.0f || down_tr.plane_normal.z < 0.7f) {
        origin_ = down_org;
        velocity_ = down_vel;
        return;
    }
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

void PlayerMove::step_ladder_move(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept {
    const Vec3 fwd_g{std::sin(cmd.yaw), std::cos(cmd.yaw), 0.0f};
    const Vec3 right_g{std::cos(cmd.yaw), -std::sin(cmd.yaw), 0.0f};

    if (cmd.jump) {
        // Classic GoldSrc jump-off-ladder impulse
        velocity_ = {
            -fwd_g.x * 160.0f,
            -fwd_g.y * 160.0f,
            kJumpVelocity * 0.85f
        };
        on_ladder_ = false;
        last_events_.jumped = true;
        fly_move(world, dt);
        return;
    }

    // Looking up/down while holding forward climbs up/down smoothly;
    // holding forward looking roughly level still climbs upward gently.
    const f32 pitch_bias = (std::abs(cmd.pitch) < 0.25f) ? 0.85f : std::sin(cmd.pitch);
    const f32 climb_z = cmd.forward * kLadderMaxSpeed * std::clamp(pitch_bias * 1.4f, -1.0f, 1.0f) +
                        cmd.up * (kLadderMaxSpeed * 0.7f);

    velocity_.x = (fwd_g.x * cmd.forward * 0.45f + right_g.x * cmd.right) * kLadderMaxSpeed;
    velocity_.y = (fwd_g.y * cmd.forward * 0.45f + right_g.y * cmd.right) * kLadderMaxSpeed;
    velocity_.z = std::clamp(climb_z, -kLadderMaxSpeed, kLadderMaxSpeed);

    const Vec3 before = origin_;
    fly_move(world, dt);

    const f32 dz = std::abs(origin_.z - before.z);
    step_distance_ += dz;
    if (step_distance_ >= kLadderStride) {
        step_distance_ = 0.0f;
        last_events_.ladder_step = true;
    }
}

void PlayerMove::step_water_move(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept {
    // 3D swimming along view vector + jump floats upward
    const f32 cp = std::cos(cmd.pitch);
    const Vec3 fwd_y{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};
    const Vec3 fwd_g = BspCollisionWorld::yup_to_goldsrc(fwd_y);
    const Vec3 right_g{std::cos(cmd.yaw), -std::sin(cmd.yaw), 0.0f};

    Vec3 wish_vel{
        (fwd_g.x * cmd.forward + right_g.x * cmd.right) * kWaterMaxSpeed,
        (fwd_g.y * cmd.forward + right_g.y * cmd.right) * kWaterMaxSpeed,
        fwd_g.z * cmd.forward * kWaterMaxSpeed
    };

    if (cmd.jump) {
        wish_vel.z = kWaterMaxSpeed * 0.85f;
    } else if (cmd.crouch) {
        wish_vel.z = -kWaterMaxSpeed * 0.75f;
    } else if (std::abs(cmd.forward) < 0.05f && std::abs(cmd.right) < 0.05f) {
        // Gentle GoldSrc underwater sink drift
        wish_vel.z -= 45.0f;
    }

    // Water friction
    const f32 speed = std::sqrt(velocity_.x * velocity_.x + velocity_.y * velocity_.y + velocity_.z * velocity_.z);
    if (speed > 0.1f) {
        const f32 drop = speed * 2.2f * dt;
        const f32 scale = std::max(0.0f, speed - drop) / speed;
        velocity_.x *= scale;
        velocity_.y *= scale;
        velocity_.z *= scale;
    }

    const f32 wish_speed = std::sqrt(wish_vel.x * wish_vel.x + wish_vel.y * wish_vel.y + wish_vel.z * wish_vel.z);
    if (wish_speed > 1e-4f) {
        const Vec3 wish_dir{wish_vel.x / wish_speed, wish_vel.y / wish_speed, wish_vel.z / wish_speed};
        accelerate(wish_dir, std::min(wish_speed, kWaterMaxSpeed), 6.0f, dt);
    }

    const Vec3 before = origin_;
    step_slide_move(world, dt);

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

void PlayerMove::step(const BspCollisionWorld& world, const MoveCommand& cmd, f32 dt) noexcept {
    last_events_ = {};
    if (!std::isfinite(dt) || dt <= 0.0f) return;
    dt = std::min(dt, 0.05f);

    if (noclip_ || !world.valid()) {
        step_noclip(cmd, dt);
        return;
    }

    const bool was_on_ground = on_ground_;
    const i32 prev_water = water_level_;
    const f32 prev_vz = velocity_.z;

    // Handle crouching (Hull 1 <-> Hull 3) with headroom check on uncrouch
    if (cmd.crouch && !crouching_) {
        crouching_ = true;
        if (on_ground_) {
            origin_.z -= 18.0f;
        }
    } else if (!cmd.crouch && crouching_) {
        const Vec3 stand_pos = on_ground_
                                   ? Vec3{origin_.x, origin_.y, origin_.z + 18.0f}
                                   : origin_;
        const TraceResult tr = world.trace_hull(stand_pos, stand_pos, 1u);
        if (!tr.start_solid && !tr.all_solid) {
            crouching_ = false;
            origin_ = stand_pos;
        }
    }

    const f32 target_eye = crouching_ ? kEyeCrouch : kEyeStand;
    eye_height_ += (target_eye - eye_height_) * std::min(1.0f, dt * 16.0f);

    categorize_position(world);

    if (prev_water == 0 && water_level_ > 0) {
        last_events_.entered_water = true;
    } else if (prev_water > 0 && water_level_ == 0) {
        last_events_.exited_water = true;
    }

    if (on_ladder_) {
        step_ladder_move(world, cmd, dt);
        categorize_position(world);
        return;
    }

    if (water_level_ >= 2) {
        step_water_move(world, cmd, dt);
        categorize_position(world);
        return;
    }

    // Jump!
    if (cmd.jump && on_ground_) {
        velocity_.z = kJumpVelocity;
        on_ground_ = false;
        last_events_.jumped = true;
    }

    const Vec3 fwd_g{std::sin(cmd.yaw), std::cos(cmd.yaw), 0.0f};
    const Vec3 right_g{std::cos(cmd.yaw), -std::sin(cmd.yaw), 0.0f};

    Vec3 wish_vel{
        fwd_g.x * cmd.forward + right_g.x * cmd.right,
        fwd_g.y * cmd.forward + right_g.y * cmd.right,
        0.0f
    };

    const f32 wish_len = std::sqrt(wish_vel.x * wish_vel.x + wish_vel.y * wish_vel.y);
    const f32 max_spd = crouching_ ? kCrouchSpeed : (cmd.sprint ? params_.max_speed * 1.25f : params_.max_speed);
    Vec3 wish_dir{0.0f, 0.0f, 0.0f};
    f32 wish_speed = 0.0f;
    if (wish_len > 1e-4f) {
        const f32 inv = 1.0f / wish_len;
        wish_dir = {wish_vel.x * inv, wish_vel.y * inv, 0.0f};
        wish_speed = std::min(1.0f, wish_len) * max_spd;
    }

    const Vec3 before = origin_;

    if (on_ground_) {
        apply_friction(dt);
        accelerate(wish_dir, wish_speed, params_.accelerate, dt);
        velocity_.z = 0.0f;
        step_slide_move(world, dt);

        const f32 dxy = std::sqrt(
            (origin_.x - before.x) * (origin_.x - before.x) +
            (origin_.y - before.y) * (origin_.y - before.y)
        );
        step_distance_ += dxy;
        if (step_distance_ >= kFootstepStride) {
            step_distance_ = 0.0f;
            if (water_level_ >= 1) {
                last_events_.water_step = true;
            } else {
                last_events_.footstep = true;
            }
        }
    } else {
        velocity_.z -= params_.gravity * dt * 0.5f;
        air_accelerate(wish_dir, wish_speed, params_.air_accelerate, dt);
        fly_move(world, dt);
        velocity_.z -= params_.gravity * dt * 0.5f;
    }

    categorize_position(world);
    if (!was_on_ground && on_ground_ && prev_vz < -160.0f) {
        last_events_.landed = true;
        last_events_.land_speed = -prev_vz;
        step_distance_ = 0.0f;
    }
    if (on_ground_ && velocity_.z < 0.0f) {
        velocity_.z = 0.0f;
    }
}

} // namespace gsr::physics
