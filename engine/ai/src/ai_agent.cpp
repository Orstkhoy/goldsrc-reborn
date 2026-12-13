#include "gsr/ai/ai_agent.hpp"

namespace gsr::ai {

void AiAgent::init(i32 bot_id, BotDifficulty difficulty, u32 seed, f32 init_yaw_deg) noexcept {
    bot_id_ = bot_id;
    rng_state_ = (seed == 0u) ? (static_cast<u32>(bot_id + 1) * 2654435761u) : seed;
    personality_ = generate_personality(difficulty, rng_state_);
    reset(init_yaw_deg);
}

void AiAgent::reset(f32 init_yaw_deg) noexcept {
    perception_.reset();
    look_arbiter_.reset();
    motor_.reset(init_yaw_deg, 0.0f);
    brain_.reset();
    path_nodes_.clear();
}

AiDebugSnapshot AiAgent::capture_debug_snapshot(
    Vec3 self_origin_g,
    const NavGraph* nav,
    const SquadBlackboard* squad,
    f32 now_s
) const {
    AiDebugSnapshot snap{};
    snap.bot_id = bot_id_;
    snap.origin_g = self_origin_g;
    snap.active_action = brain_.active_action_name();
    snap.active_score = brain_.active_score();
    snap.stuck_stage = motor_.stuck_state().stage;

    if (squad != nullptr) {
        snap.slot = squad->bot_slot(bot_id_, now_s);
        snap.has_bounty_focus = squad->bounty().active && (squad->bounty().target_entity_id >= 0);
    }

    for (const auto& tm : perception_.threats()) {
        if (tm.awareness > snap.awareness) {
            snap.awareness = tm.awareness;
            snap.lkp_g = tm.last_known_pos_g;
            snap.has_lkp = true;
        }
    }

    if (nav != nullptr && !path_nodes_.empty()) {
        snap.active_path_g.reserve(path_nodes_.size());
        for (i32 node_idx : path_nodes_) {
            if (node_idx >= 0 && static_cast<std::size_t>(node_idx) < nav->node_count()) {
                snap.active_path_g.push_back(nav->node(node_idx).origin_g);
            }
        }
    }
    return snap;
}

} // namespace gsr::ai
