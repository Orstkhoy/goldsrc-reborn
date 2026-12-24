#pragma once

#include "gsr/runtime/engine.hpp"
#include "qa_shm_abi.h"

#include <memory>
#include <string>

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

    [[nodiscard]] const runtime::Engine& engine() const noexcept { return *engine_; }

private:
    void observe(GsrQaShmSlot& slot);
    void cast_rays(GsrQaShmSlot& slot) const;
    void track_map_change();

    QaSessionConfig config_;
    std::unique_ptr<runtime::Engine> engine_;
    std::string map_name_;
    u32 map_crc32_ = 0;
    f32 yaw_rad_ = 0.0f;   // engine convention: clockwise, 0 = +Y
    f32 pitch_rad_ = 0.0f; // engine convention: up is positive
    u64 total_ticks_ = 0;
    u32 level_transitions_ = 0;
    u32 all_solid_ticks_ = 0;
    u32 nan_events_ = 0;
    int last_health_ = 0;
};

} // namespace gsr::qa
