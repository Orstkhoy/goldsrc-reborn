#pragma once

// The mind of a character that fights. It is made of the parts of the deathmatch bots (gsr_ai): their eyes and ears, their
// hands, their decisions and their squad memory. Not in here: the coalition of the bots, and everything about Counter-Strike.

#include "gsr/ai/human_motor.hpp"
#include "gsr/ai/perception.hpp"
#include "gsr/ai/personality.hpp"
#include "gsr/ai/squad_blackboard.hpp"
#include "gsr/ai/utility_ai.hpp"

#include <string>

namespace gsr::world {

// What somebody in a fight wants to do next
enum class NpcStance : u16 { Fight = 1, Press, TakeCover, Flank, Retreat };

enum class FightPlace : u8 { Cover, View, Flank };

// Kept beside the NpcEntity, and never saved: after loading, everybody looks around again.
struct NpcBrain {
    bool ready = false;
    ai::PerceptionSystem eyes;
    ai::HumanMotor hands;
    ai::BotPersonality person;
    ai::UtilityBrain choice;
    ai::WeaponClass weapon = ai::WeaponClass::Melee;
    u32 rng = 1u;
    f32 half_view_deg = 90.0f;
    i32 squad = -1;          // Into the squads of the map. -1 = fights alone
    f32 confidence = 0.5f;
    f32 aimed_at = -100.0f;  // When it aimed for the last time
    Vec3 aimed_from{};
    f32 hurt_at = -100.0f;
    f32 strafe_side = 0.0f;  // See ai::compute_dm_combat_move
    f32 strafe_left = 0.0f;
    i32 strafed = 0;         // The side of its last steps, -1 or 1
    f32 turned_at = -100.0f;
    // Everybody but the soldiers, who have tasks of their own
    f32 strike_left = 0.0f;  // Seconds until the attack that it has begun lands
    bool goes = false;       // On the way to `place`
    Vec3 place{};
    Vec3 was_at{};
    f32 moved_at = 0.0f;
    f32 stays = 0.0f;        // Seconds that it stays hidden
    bool has_hidden = false; // Once is enough
};

struct NpcSquad {
    std::string name;
    ai::SquadBlackboard board;
};

} // namespace gsr::world
