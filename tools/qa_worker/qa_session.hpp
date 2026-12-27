#pragma once

#include "brush_watch.hpp"
#include "gsr/runtime/engine.hpp"
#include "gsr/runtime/scripted_input.hpp"
#include "mover_watch.hpp"
#include "qa_shm_abi.h"
#include "ride_watch.hpp"

#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace gsr::qa {

struct QaSessionConfig {
    runtime::EngineConfig engine{};
    // Cast every Nth ray in both directions and repeat it, because rays cost far more than game ticks.
    u32 ray_stride = 2;
};

// Plays episodes of the real engine for an external trainer. Reads the action block of a
// `GsrQaShmSlot` and fills in its observation and oracle blocks. Knows nothing about shared memory
// or processes, so tests can drive it with a plain slot.
class QaSession {
public:
    explicit QaSession(QaSessionConfig config) : config_(std::move(config)) {}
    ~QaSession();
    QaSession(const QaSession&) = delete;
    QaSession& operator=(const QaSession&) = delete;

    // Cold start: a new engine and a freshly loaded map, so equal inputs give equal episodes.
    [[nodiscard]] Result<bool> reset(GsrQaShmSlot& slot);

    // Runs `slot.step_ticks` fixed ticks with the requested action.
    void step(GsrQaShmSlot& slot);

    // Puts the player where the slot says, for comparing the movement with a recording of the original game.
    // Returns false and changes nothing when the slot holds no usable place.
    bool place(GsrQaShmSlot& slot);

    [[nodiscard]] const runtime::Engine& engine() const noexcept { return *engine_; }

private:
    void observe(GsrQaShmSlot& slot);
    void cast_rays(GsrQaShmSlot& slot) const;
    void track_map_change();
    void track_interactions();
    void ignore_initial_state();
    [[nodiscard]] i32 platform_under_player() const;
    [[nodiscard]] Vec3 platform_carry(i32 platform, Vec3 at) const;
    [[nodiscard]] bool has_room(const world::BrushProbe& b, int axis, f32 sign) const;
    void track_brushes(const physics::MoveCommand& cmd, Vec3 from, int clip_before, f32 dt);
    void track_movers(f32 dt);
    void track_ride(const physics::MoveCommand& cmd, i32 platform, Vec3 from, Vec3 velocity_before, f32 dt);

    QaSessionConfig config_;
    std::unique_ptr<runtime::Engine> engine_;
    std::string map_name_;
    u32 map_crc32_ = 0;
    runtime::ScriptedInputDriver input_;
    u64 total_ticks_ = 0;
    u32 level_transitions_ = 0;
    u32 all_solid_ticks_ = 0;
    u32 nan_events_ = 0;
    bool placed_ = false; // since the last reset
    int last_health_ = 0;
    std::unordered_set<u64> done_; // map checksum and interaction key, so each one counts once
    std::vector<u32> keys_;
    u32 interactions_ = 0;
    u32 items_taken_ = 0;
    RideWatch ride_;
    i32 jumped_off_ = 0; // the platform of the last jump
    bool riding_ = false;
    BrushWatch brushes_;
    std::vector<world::BrushProbe> probes_;
    MoverWatch movers_;
    std::vector<world::MoverProbe> mover_probes_;
    std::vector<world::MoverLink> links_;
};

} // namespace gsr::qa
