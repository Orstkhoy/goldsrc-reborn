// Which animation a character plays.

#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/world/npc_types.hpp"

namespace gsr::runtime {

// How fast the feet of a model go over the ground, in units per second. 0 if it has no such animation.
struct NpcPace {
    f32 walk = 0.0f;
    f32 run = 0.0f;
};
[[nodiscard]] NpcPace npc_pace_of(const formats::Mdl10Model& model);

// What a drawn character plays now
struct NpcAnimation {
    i32 sequence = -1;
    f32 time = 0.0f;
    u32 repeats = 0;       // How often it has ended and began again
    bool holds_end = false; // Stays on its last frame
};

// Lets time pass and picks the next animation where needed. Not for the animations that a script names.
// The models mark what their animations are for (`MdlSequence::activity`). Names only help where the marks end.
void step_npc_animation(NpcAnimation& now, const formats::Mdl10Model& model, const world::NpcEntity& npc, f32 dt);

} // namespace gsr::runtime
