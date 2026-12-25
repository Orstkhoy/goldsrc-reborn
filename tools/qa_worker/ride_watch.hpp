#pragma once

#include "gsr/core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace gsr::qa {

// Notices when a player on a moving platform moves in a way that neither their own legs nor the platform explain:
// they slide while the platform carries them, or lose the platform's speed when they jump.
// Only the horizontal part counts, because gravity and steps explain the rest.
class RideWatch {
public:
    struct Tick {
        Vec3 from{};             // player before the tick
        Vec3 to{};               // player after the tick
        Vec3 velocity_before{};
        Vec3 velocity_after{};
        Vec3 carry{};            // how far the platform should have taken the player
        f32 dt = 0.0f;
        bool on_ground = false;  // after the tick
        bool jumped = false;
        bool held = false;       // a wall of the map or a character is in the way, so staying behind is normal
    };

    static constexpr f32 kMinRideSpeed = 20.0f; // slower platforms hide in rounding
    static constexpr f32 kMaxJumpSpeed = 500.0f; // above this the game itself slows a jumping player down
    static constexpr f32 kTeleportSpeed = 4000.0f;

    // The player did not stand on a moving platform in this tick.
    void off() noexcept { filled_ = 0u; }

    void add(const Tick& t) noexcept {
        if (!(t.dt > 0.0f)) return off();
        const f32 carry_ups = length(t.carry) / t.dt;
        if (carry_ups < kMinRideSpeed) return off();
        if (t.jumped) {
            off();
            if (!t.held && length(t.velocity_before) + carry_ups < kMaxJumpSpeed) jump_loss_ = std::max(jump_loss_, lost_in_jump(t, carry_ups));
            return;
        }
        const Vec3 slip{
            t.to.x - t.from.x - t.carry.x - t.velocity_after.x * t.dt,
            t.to.y - t.from.y - t.carry.y - t.velocity_after.y * t.dt,
            0.0f,
        };
        if (!t.on_ground || t.held || length(slip) > kTeleportSpeed * t.dt) return off();

        slips_[next_] = slip;
        times_[next_] = t.dt;
        next_ = (next_ + 1u) % kWindow;
        filled_ = std::min(filled_ + 1u, kWindow);
        if (filled_ < kWindow) return;
        // The mean over the window, so a single bump cancels out and only steady sliding stays.
        Vec3 sum{};
        f32 time = 0.0f;
        for (u32 i = 0; i < kWindow; ++i) {
            sum.x += slips_[i].x;
            sum.y += slips_[i].y;
            time += times_[i];
        }
        slide_ = std::max(slide_, length(sum) / time);
    }

    // The fastest slide since the last call, in units per second.
    [[nodiscard]] f32 take_slide() noexcept { return std::exchange(slide_, 0.0f); }

    // The most speed a jump has lost since the last call, in units per second.
    [[nodiscard]] f32 take_jump_loss() noexcept { return std::exchange(jump_loss_, 0.0f); }

private:
    static constexpr u32 kWindow = 25u; // a quarter of a second at 100 ticks

    [[nodiscard]] static f32 length(Vec3 v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y); }

    // How much of the platform's speed a jumping player did not keep.
    [[nodiscard]] static f32 lost_in_jump(const Tick& t, f32 carry_ups) noexcept {
        const f32 len = length(t.carry);
        const f32 gained = ((t.velocity_after.x - t.velocity_before.x) * t.carry.x +
                            (t.velocity_after.y - t.velocity_before.y) * t.carry.y) / len;
        return std::max(0.0f, carry_ups - gained);
    }

    std::array<Vec3, kWindow> slips_{};
    std::array<f32, kWindow> times_{};
    u32 next_ = 0u;
    u32 filled_ = 0u;
    f32 slide_ = 0.0f;
    f32 jump_loss_ = 0.0f;
};

} // namespace gsr::qa
