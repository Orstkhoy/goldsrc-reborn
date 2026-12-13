#pragma once

#include "gsr/ai/human_motor.hpp"
#include "gsr/ai/nav_graph.hpp"
#include "gsr/ai/perception.hpp"
#include "gsr/ai/personality.hpp"
#include "gsr/ai/squad_blackboard.hpp"
#include "gsr/ai/utility_ai.hpp"
#include "gsr/ai/world_view.hpp"
#include "gsr/core/types.hpp"

#include <string>
#include <vector>

namespace gsr::ai {

struct AiDebugSnapshot {
    i32 bot_id = -1;
    Vec3 origin_g{};
    Vec3 look_target_g{};
    Vec3 lkp_g{};
    bool has_lkp = false;
    bool has_bounty_focus = false;
    const char* active_action = "Idle";
    f32 active_score = 0.0f;
    TacticalSlot slot = TacticalSlot::None;
    StuckStage stuck_stage = StuckStage::None;
    f32 awareness = 0.0f;
    std::vector<Vec3> active_path_g;
};

// High-level agent tying Personality, Perception, UtilityBrain, LookArbiter, and HumanMotor together.
class AiAgent {
public:
    void init(i32 bot_id, BotDifficulty difficulty, u32 seed, f32 init_yaw_deg = 0.0f) noexcept;
    void reset(f32 init_yaw_deg = 0.0f) noexcept;

    [[nodiscard]] AiDebugSnapshot capture_debug_snapshot(
        Vec3 self_origin_g,
        const NavGraph* nav,
        const SquadBlackboard* squad,
        f32 now_s
    ) const;

    [[nodiscard]] i32 bot_id() const noexcept { return bot_id_; }
    [[nodiscard]] BotPersonality& personality() noexcept { return personality_; }
    [[nodiscard]] const BotPersonality& personality() const noexcept { return personality_; }
    [[nodiscard]] PerceptionSystem& perception() noexcept { return perception_; }
    [[nodiscard]] const PerceptionSystem& perception() const noexcept { return perception_; }
    [[nodiscard]] LookArbiter& look_arbiter() noexcept { return look_arbiter_; }
    [[nodiscard]] HumanMotor& motor() noexcept { return motor_; }
    [[nodiscard]] const HumanMotor& motor() const noexcept { return motor_; }
    [[nodiscard]] UtilityBrain& brain() noexcept { return brain_; }
    [[nodiscard]] const UtilityBrain& brain() const noexcept { return brain_; }
    [[nodiscard]] std::vector<i32>& path_nodes() noexcept { return path_nodes_; }
    [[nodiscard]] const std::vector<i32>& path_nodes() const noexcept { return path_nodes_; }
    [[nodiscard]] u32& rng_state() noexcept { return rng_state_; }

private:
    i32 bot_id_ = -1;
    u32 rng_state_ = 1u;
    BotPersonality personality_{};
    PerceptionSystem perception_{};
    LookArbiter look_arbiter_{};
    HumanMotor motor_{};
    UtilityBrain brain_{};
    std::vector<i32> path_nodes_;
};

} // namespace gsr::ai
