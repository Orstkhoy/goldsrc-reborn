#pragma once

#include "gsr/world/cs_match.hpp"

#include "cs_match_internal.hpp"

#include <cstddef>
#include <string_view>
#include <vector>

namespace gsr::world {

// What every bot of one step_bots() shares.
struct CsMatchSystem::BotStepContext {
    const physics::BspCollisionWorld& col;
    Vec3 player_pos_g;
    Vec3 player_eye_g;
    u8 player_team;
    bool player_alive;
    f32 safe_dt;
    CsMatchEvents& out_events;
    const WorldSimulation* active_world_sim;
    const cs_detail::BspAiWorldView& ai_world;
    const std::vector<ai::BotTargetView>& ai_targets;
    // HL1 DM bounty on a dominant top fragger
    i32 active_bounty_id = -1;
    f32 coalition_truce = 1.0f;
    bool bounty_just_activated = false;
    // From bot_difficulty
    std::size_t diff_idx = 0u;
    f32 reaction_floor = 0.0f;
    f32 base_acc = 0.0f;
    f32 rof_scale = 1.0f;
    f32 crouch_chance = 0.0f;
};

// What the parts of one bot's step pass on to each other.
struct CsMatchSystem::BotTick {
    BotWeaponStats wstats{};     // Of the weapon held when the step began
    BotWeaponStats cur_wstats{}; // After a possible weapon switch
    Vec3 bot_eye{};
    bool has_enemy = false;
    bool enemy_is_player = false;
    bool enemy_crouched = false;
    i32 enemy_bot_id = -1;
    Vec3 enemy_pos{};
    Vec3 to_enemy{};
    f32 best_enemy_dist = 0.0f;
    bool coalition_member = false;
    u8 sq_slot = 0u;
    f32 reaction_base = 0.0f;
    bool busy_with_objective = false;
    bool fired_this_tick = false;
    bool want_counter_strafe = false;
    i32 best_scavenge_idx = -1;
    f32 best_scavenge_score = 0.0f;
    u16 chosen_utility_action_id = static_cast<u16>(ai::DmActionId::RoamArena);
};

struct CsMatchSystem::BotAltFire {
    bool used = false;
    f32 dmg_scale = 1.0f;
    f32 acc_scale = 1.0f;
    std::string_view sound;
};

} // namespace gsr::world
