#pragma once

#include "gsr/world/world_simulation.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <unordered_map>

namespace gsr::qa {

// Notices crates and breakable brushes that do not do what the map asks for: a crate that cannot be pushed or
// pulled, a broken one that is still there, glass that breaks although it must not, or does not break when hit.
// What a brush should do comes from the map, so a mistake in the engine's own flags is noticed too.
class BrushWatch {
public:
    struct Player {
        Vec3 from{};              // before the tick
        Vec3 to{};                // after the tick
        Vec3 eye{};
        Vec3 look{};              // unit vector
        Vec3 wish{};              // where the movement keys point, horizontal, length 0 to 1
        f32 half_height = 36.0f;
        f32 dt = 0.0f;
        bool on_ground = true;
        bool use = false;
        i32 hit_id = 0;           // the brush this tick's attack went into, 0 = none
        f32 hits = 0.0f;          // how many hits that was
    };

    // Different brushes since the map was loaded.
    struct Counts {
        u32 stuck_crates = 0;
        u32 broken_but_there = 0;
        u32 broke_wrongly = 0;
        u32 did_not_break = 0;
    };

    static constexpr f32 kRoom = 4.0f; // free space a crate needs before it has to move

    void reset() noexcept {
        seen_.clear();
        counts_ = {};
    }
    [[nodiscard]] const Counts& counts() const noexcept { return counts_; }

    // `has_room(brush, axis, sign)` tells whether the map leaves `kRoom` units of space on that side (axis 0 = x, 1 = y).
    template <class HasRoom>
    void tick(const Player& p, std::span<const world::BrushProbe> brushes, const HasRoom& has_room) {
        if (!(p.dt > 0.0f)) return;
        for (const auto& b : brushes) {
            const auto [it, first] = seen_.try_emplace(b.id);
            Seen& s = it->second;
            const Vec3 moved = first ? Vec3{} : Vec3{b.mins.x - s.mins.x, b.mins.y - s.mins.y, 0.0f};
            if (first) s.health = b.health;
            s.mins = b.mins;
            if (b.broken) {
                check_broken(b, moved, s);
            } else {
                if (b.crate && !s.stuck) check_crate(p, b, moved, s, has_room);
                check_hits(p, b, s);
            }
        }
    }

private:
    static constexpr f32 kReach = 2.0f;        // the player touches the crate
    static constexpr f32 kPullReach = 24.0f;
    static constexpr f32 kPushSeconds = 1.0f;
    static constexpr f32 kPullUnits = 24.0f;
    static constexpr f32 kMoved = 1.0f;
    static constexpr f32 kEnoughHits = 5.0f;
    static constexpr u32 kGhostTicks = 10u;    // the collision world follows one tick later

    struct Seen {
        Vec3 mins{};
        f32 health = 0.0f;
        f32 hits = 0.0f;
        f32 push_time = 0.0f;
        f32 push_moved = 0.0f;
        f32 pull_walked = 0.0f;
        f32 pull_moved = 0.0f;
        f32 ghost_moved = 0.0f;
        u32 ghost_ticks = 0u;
        bool stuck = false;
        bool ghost = false;
        bool broken = false;
        bool wrong = false;
        bool hard = false;
    };

    static void once(bool& flag, u32& count) noexcept {
        if (flag) return;
        flag = true;
        ++count;
    }

    void check_broken(const world::BrushProbe& b, Vec3 moved, Seen& s) noexcept {
        if (b.unbreakable) once(s.wrong, counts_.broke_wrongly);
        // A crate may still be pushed in the very tick in which it breaks.
        if (s.broken) s.ghost_moved += std::abs(moved.x) + std::abs(moved.y);
        s.broken = true;
        s.ghost_ticks = b.blocks ? s.ghost_ticks + 1u : 0u;
        if (s.ghost_moved > kMoved || s.ghost_ticks > kGhostTicks) once(s.ghost, counts_.broken_but_there);
    }

    void check_hits(const Player& p, const world::BrushProbe& b, Seen& s) noexcept {
        if (b.health != s.health) {
            s.health = b.health;
            s.hits = 0.0f;
        }
        if (p.hit_id != b.id || b.unbreakable || b.trigger_only) return;
        s.hits += p.hits;
        if (s.hits >= kEnoughHits) once(s.hard, counts_.did_not_break);
    }

    template <class HasRoom>
    void check_crate(const Player& p, const world::BrushProbe& b, Vec3 moved, Seen& s, const HasRoom& has_room) {
        const f32 gap_x = std::max(b.mins.x - p.from.x, p.from.x - b.maxs.x) - 16.0f;
        const f32 gap_y = std::max(b.mins.y - p.from.y, p.from.y - b.maxs.y) - 16.0f;
        const int axis = gap_x > gap_y ? 0 : 1;
        const f32 gap = std::max(gap_x, gap_y);
        const f32 center = axis == 0 ? b.mins.x + b.maxs.x : b.mins.y + b.maxs.y;
        const f32 at = axis == 0 ? p.from.x : p.from.y;
        const f32 toward = center * 0.5f > at ? 1.0f : -1.0f; // from the player to the crate
        const f32 wish = (axis == 0 ? p.wish.x : p.wish.y) * toward;
        const f32 step = (axis == 0 ? moved.x : moved.y) * toward;

        // The player stands beside the crate, not on it, under it or only at its corner. Low things are walked onto.
        const bool beside = p.on_ground && std::min(gap_x, gap_y) < -4.0f && gap > -1.0f &&
                            p.from.z - p.half_height < b.maxs.z - 20.0f && p.from.z + p.half_height > b.mins.z + 8.0f;

        if (beside && !p.use && gap < kReach && wish > 0.7f && has_room(b, axis, toward)) {
            s.push_time += p.dt;
            s.push_moved += std::abs(moved.x) + std::abs(moved.y);
            if (s.push_moved > kMoved) s.push_time = s.push_moved = 0.0f;
            if (s.push_time > kPushSeconds) once(s.stuck, counts_.stuck_crates);
        } else {
            s.push_time = s.push_moved = 0.0f;
        }

        // Pulling: the use key is held, the player looks at the crate and walks away from it.
        const f32 walked = (axis == 0 ? p.from.x - p.to.x : p.from.y - p.to.y) * toward;
        const bool starts = s.pull_walked == 0.0f;
        if (beside && p.use && wish < -0.5f && gap < (starts ? kPullReach : kPullReach + kPullUnits) && looks_at(p, b) &&
            has_room(b, axis, -toward)) {
            s.pull_walked += std::max(walked, 0.0f);
            s.pull_moved += std::max(-step, 0.0f);
            if (s.pull_moved > kMoved) s.pull_walked = s.pull_moved = 0.0f;
            if (s.pull_walked > kPullUnits) once(s.stuck, counts_.stuck_crates);
        } else {
            s.pull_walked = s.pull_moved = 0.0f;
        }
    }

    [[nodiscard]] static bool looks_at(const Player& p, const world::BrushProbe& b) noexcept {
        const Vec3 d{std::clamp(p.eye.x, b.mins.x, b.maxs.x) - p.eye.x, std::clamp(p.eye.y, b.mins.y, b.maxs.y) - p.eye.y,
                     std::clamp(p.eye.z, b.mins.z, b.maxs.z) - p.eye.z};
        const f32 len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        return len > 1.0f && (d.x * p.look.x + d.y * p.look.y + d.z * p.look.z) > 0.8f * len;
    }

    std::unordered_map<i32, Seen> seen_;
    Counts counts_{};
};

} // namespace gsr::qa
