#pragma once

#include "gsr/core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace gsr::qa {

// Notices when a player on a moving platform moves in a way that neither their own legs nor the platform explain:
// they slide while the platform carries them, or a jump throws them back because they lose the platform's speed.
// Only the horizontal part counts, because gravity and steps explain the rest. Being stopped by a wall is normal.
class RideWatch {
public:
    struct Tick {
        Vec3 from{};           // player before the tick
        Vec3 to{};             // player after the tick
        Vec3 velocity{};       // the player's own speed after the tick
        Vec3 carry{};          // how far the platform should have taken the player
        f32 dt = 0.0f;
        bool on_ground = true; // after the tick
        bool held = false;     // a wall of the map or a character is in the way, so staying behind is normal
    };

    static constexpr f32 kMinRideSpeed = 20.0f; // slower platforms hide in rounding
    static constexpr f32 kTeleportSpeed = 4000.0f;

    // The player did not stand on a moving platform in this tick.
    void off() noexcept { filled_ = 0u; }

    void ride(const Tick& t) noexcept {
        if (!(t.dt > 0.0f) || length(t.carry) < kMinRideSpeed * t.dt || !t.on_ground || t.held) return off();
        Vec3 slip{t.to.x - t.from.x - t.carry.x - t.velocity.x * t.dt, t.to.y - t.from.y - t.carry.y - t.velocity.y * t.dt, 0.0f};
        if (length(slip) > kTeleportSpeed * t.dt) return off();
        // A player who runs into a wall gets less far than their speed says. That is no slide.
        if (const f32 speed = length(t.velocity); speed > 1.0f) {
            const f32 along = (slip.x * t.velocity.x + slip.y * t.velocity.y) / speed;
            const f32 blocked = std::clamp(-along, 0.0f, speed * t.dt);
            slip.x += t.velocity.x / speed * blocked;
            slip.y += t.velocity.y / speed * blocked;
        }

        slips_[next_] = slip;
        times_[next_] = t.dt;
        next_ = (next_ + 1u) % kWindow;
        filled_ = std::min(filled_ + 1u, kWindow);
        if (filled_ < kWindow) return;
        // Both halves of the window must slide, so a short hiccup, for example after a landing, is not enough.
        slide_ = std::max(slide_, std::min(mean_speed(0u), mean_speed(kWindow / 2u)));
    }

    // The player jumped off a platform that moved by `carry` in this tick. `velocity` is their own speed before the jump.
    void jump(Vec3 velocity, Vec3 carry, f32 dt) noexcept {
        off();
        const f32 len = length(carry);
        flying_ = 0u;
        if (!(dt > 0.0f) || len < kMinRideSpeed * dt) return;
        ahead_ = {carry.x / len, carry.y / len, 0.0f};
        own_back_ = std::max(0.0f, -(velocity.x * ahead_.x + velocity.y * ahead_.y));
        back_ = 0.0f;
        time_ = 0.0f;
        flying_ = kFlight;
    }

    [[nodiscard]] bool flying() const noexcept { return flying_ > 0u; }
    void land() noexcept { flying_ = 0u; }

    // One tick after `jump()`, with how far the platform moved meanwhile.
    void fly(Vec3 from, Vec3 to, Vec3 carry, f32 dt) noexcept {
        const Vec3 moved{to.x - from.x - carry.x, to.y - from.y - carry.y, 0.0f}; // as seen from the platform
        if (!(dt > 0.0f) || length(moved) > kTeleportSpeed * dt) return land();
        back_ -= moved.x * ahead_.x + moved.y * ahead_.y;
        time_ += dt;
        if (--flying_ == 0u) jump_loss_ = std::max(jump_loss_, back_ / time_ - own_back_);
    }

    // The fastest slide since the last call, in units per second.
    [[nodiscard]] f32 take_slide() noexcept { return std::exchange(slide_, 0.0f); }

    // How fast the worst jump since the last call threw the player back across the platform, in units per second.
    [[nodiscard]] f32 take_jump_loss() noexcept { return std::exchange(jump_loss_, 0.0f); }

private:
    static constexpr u32 kWindow = 24u; // about a quarter of a second at 100 ticks
    static constexpr u32 kFlight = 20u;

    [[nodiscard]] static f32 length(Vec3 v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y); }

    // Mean speed over half a window, starting `skip` ticks after the oldest one.
    [[nodiscard]] f32 mean_speed(u32 skip) const noexcept {
        Vec3 sum{};
        f32 time = 0.0f;
        for (u32 i = 0; i < kWindow / 2u; ++i) {
            const u32 k = (next_ + skip + i) % kWindow;
            sum.x += slips_[k].x;
            sum.y += slips_[k].y;
            time += times_[k];
        }
        return length(sum) / time;
    }

    std::array<Vec3, kWindow> slips_{};
    std::array<f32, kWindow> times_{};
    u32 next_ = 0u;
    u32 filled_ = 0u;
    f32 slide_ = 0.0f;

    Vec3 ahead_{};
    f32 own_back_ = 0.0f;
    f32 back_ = 0.0f;
    f32 time_ = 0.0f;
    u32 flying_ = 0u;
    f32 jump_loss_ = 0.0f;
};

} // namespace gsr::qa
