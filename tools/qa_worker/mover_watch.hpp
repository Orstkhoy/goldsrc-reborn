#pragma once

#include "gsr/world/world_simulation.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <unordered_map>
#include <vector>

namespace gsr::qa {

// Notices buttons and wheels that work while the door, lift or bridge behind them does not move, doors, lifts and
// trains that stop on their way, and lifts that drive off without their button. One moving door is enough for a button,
// because the map can send it to several, but everything on a wheel has to turn with it.
class MoverWatch {
public:
    // Different things since the map was loaded.
    struct Counts {
        u32 dead_buttons = 0;
        u32 stopped_movers = 0;
        u32 left_buttons = 0;
    };

    static constexpr f32 kAnswerSeconds = 1.5f; // how long a door may take to start
    static constexpr f32 kStopSeconds = 3.0f;
    static constexpr f32 kWheelTurn = 0.25f;    // a quarter of the way
    static constexpr f32 kLiftWay = 32.0f;

    void reset() noexcept {
        seen_.clear();
        presses_.clear();
        riders_.clear();
        counts_ = {};
        time_ = 0.0f;
        fresh_ = true;
    }
    [[nodiscard]] const Counts& counts() const noexcept { return counts_; }

    // `links_of(id)` lists the movers that the map puts behind a button or wheel.
    template <class LinksOf>
    void tick(Vec3 player, f32 dt, std::span<const world::MoverProbe> now, const LinksOf& links_of) {
        if (!(dt > 0.0f)) return;
        time_ += dt;
        if (fresh_) find_riders(now);
        for (const auto& m : now) {
            const auto [it, first] = seen_.try_emplace(m.id);
            Seen& s = it->second;
            if (first) {
                s.start = m.offset;
                s.last = m;
            }
            s.was = s.last;
            s.last = m;
            if (moved(s.was, m)) s.moved_at = time_;
            if (m.role == world::MoverProbe::Role::Mover) check_stop(player, dt, m, s);
        }
        for (const auto& m : now) {
            if (m.role == world::MoverProbe::Role::Button) check_press(m, seen_[m.id], links_of);
            if (m.role == world::MoverProbe::Role::Wheel) check_wheel(m, seen_[m.id], links_of);
        }
        check_answers();
        check_riders();
        fresh_ = false;
    }

private:
    static constexpr f32 kNear = 48.0f; // a player this close can hold a door
    static constexpr f32 kLongestDelay = 10.0f;

    struct Seen {
        world::MoverProbe was{};
        world::MoverProbe last{};
        Vec3 start{};
        f32 moved_at = -1.0f;
        f32 stood = 0.0f;
        f32 turned = 0.0f; // how far its wheel has turned without it
        bool dead = false;
        bool stopped = false;
        bool left = false;
    };
    struct Press {
        i32 button = 0;
        f32 since = 0.0f;
        f32 until = 0.0f;
        std::vector<i32> movers;
    };
    struct Rider {
        i32 lift = 0;
        i32 button = 0;
    };

    static void once(bool& flag, u32& count) noexcept {
        if (flag) return;
        flag = true;
        ++count;
    }

    [[nodiscard]] static f32 far(Vec3 a, Vec3 b) noexcept {
        return std::max({std::abs(a.x - b.x), std::abs(a.y - b.y), std::abs(a.z - b.z)});
    }

    // A door that is held by a player turns around, which is an answer too.
    [[nodiscard]] static bool moved(const world::MoverProbe& a, const world::MoverProbe& b) noexcept {
        return a.progress != b.progress || a.busy != b.busy || a.pressed != b.pressed || far(a.offset, b.offset) > 1e-3f;
    }

    void check_stop(Vec3 player, f32 dt, const world::MoverProbe& m, Seen& s) noexcept {
        const bool near = player.x > m.mins.x - kNear && player.x < m.maxs.x + kNear && player.y > m.mins.y - kNear &&
                          player.y < m.maxs.y + kNear && player.z > m.mins.z - 2.0f * kNear && player.z < m.maxs.z + 2.0f * kNear;
        s.stood = m.busy && !near && s.moved_at < time_ ? s.stood + dt : 0.0f;
        if (s.stood > kStopSeconds) once(s.stopped, counts_.stopped_movers);
    }

    template <class LinksOf>
    void check_press(const world::MoverProbe& m, const Seen& s, const LinksOf& links_of) {
        if (s.dead || !m.pressed || s.was.pressed) return;
        Press press{m.id, time_, time_ + kAnswerSeconds, {}};
        for (const auto& link : links_of(m.id)) {
            const auto it = seen_.find(link.id);
            // It must have been ready before the press, because a door that already moves has nothing to answer
            if (it == seen_.end() || !it->second.was.ready || link.delay > kLongestDelay) continue;
            press.movers.push_back(link.id);
            press.until = std::max(press.until, time_ + link.delay + kAnswerSeconds);
        }
        if (!press.movers.empty()) presses_.push_back(std::move(press));
    }

    template <class LinksOf>
    void check_wheel(const world::MoverProbe& m, Seen& s, const LinksOf& links_of) {
        const f32 step = std::abs(m.progress - s.was.progress);
        if (s.dead || step <= 0.0f) return;
        for (const auto& link : links_of(m.id)) {
            const auto it = seen_.find(link.id);
            if (it == seen_.end() || !it->second.last.follows_wheel) continue;
            Seen& follower = it->second;
            follower.turned = follower.moved_at >= time_ ? 0.0f : follower.turned + step;
            if (follower.turned > kWheelTurn) once(s.dead, counts_.dead_buttons);
        }
    }

    void check_answers() {
        std::erase_if(presses_, [this](const Press& p) {
            const bool answered = std::any_of(p.movers.begin(), p.movers.end(), [&](i32 id) { return seen_[id].moved_at >= p.since; });
            if (answered) return true;
            if (time_ < p.until) return false;
            once(seen_[p.button].dead, counts_.dead_buttons);
            return true;
        });
    }

    // Buttons inside a lift when the map starts
    void find_riders(std::span<const world::MoverProbe> now) {
        for (const auto& lift : now) {
            if (!lift.lift) continue;
            for (const auto& b : now) {
                if (b.role != world::MoverProbe::Role::Button) continue;
                const Vec3 mid{(b.mins.x + b.maxs.x) * 0.5f, (b.mins.y + b.maxs.y) * 0.5f, (b.mins.z + b.maxs.z) * 0.5f};
                if (mid.x > lift.mins.x && mid.x < lift.maxs.x && mid.y > lift.mins.y && mid.y < lift.maxs.y &&
                    mid.z > lift.mins.z - 8.0f && mid.z < lift.maxs.z + 80.0f) {
                    riders_.push_back({lift.id, b.id});
                }
            }
        }
    }

    void check_riders() {
        for (const auto& r : riders_) {
            const auto lift = seen_.find(r.lift);
            const auto button = seen_.find(r.button);
            if (lift == seen_.end() || button == seen_.end()) continue;
            if (far(lift->second.last.offset, lift->second.start) > kLiftWay &&
                far(button->second.last.offset, button->second.start) < 1.0f) {
                once(lift->second.left, counts_.left_buttons);
            }
        }
    }

    std::unordered_map<i32, Seen> seen_;
    std::vector<Press> presses_;
    std::vector<Rider> riders_;
    Counts counts_{};
    f32 time_ = 0.0f;
    bool fresh_ = true;
};

} // namespace gsr::qa
