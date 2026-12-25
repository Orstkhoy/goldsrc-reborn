#pragma once

#include "gsr/core/types.hpp"
#include "gsr/formats/mdl10.hpp"

#include <array>
#include <string>
#include <string_view>

namespace gsr::world {

// First-person weapon actions shared by the Half-Life 1 and Counter-Strike arsenals.
enum class ModAnimState : u8 {
    Idle = 0,
    Attack = 1,
    AttackAlt = 2,
    Reload = 3,
    Draw = 4,
    AddSilencer = 5,
    DetachSilencer = 6,
    PinPull = 7,
    Throw = 8,
    ReloadStart = 9,   // Shotguns load one shell at a time: start -> insert (per shell) -> finish
    ReloadInsert = 10,
    ReloadFinish = 11,
    Charge = 12,       // Tau Cannon spin-up, then spin
    Plant = 13         // C4 keypad
};

struct ViewmodelAnimInput {
    std::string_view classname;
    ModAnimState state = ModAnimState::Idle;
    u32 serial = 0;         // Changes every time an action (re)starts
    u32 attack_serial = 0;  // Counts shots and swings; walks through shoot1 / shoot2 / shoot3 variants
    f32 time_s = 0.0f;      // Seconds since the action started
    bool uses_clip = false;
    int clip = 0;
    bool silenced = false;
    bool melee_hit = false; // The last swing connected
};

struct ViewmodelAnimFrame {
    u32 sequence = 0;
    f32 time_s = 0.0f;
    bool restarted = false; // A new action began on this frame
};

// Picks the sequence a real GoldSrc viewmodel uses for an action, or -1 when it has none.
[[nodiscard]] i32 select_viewmodel_sequence(const formats::Mdl10Model& model, const ViewmodelAnimInput& in) noexcept;

// True when the model plays its own sounds (event 5004) for this action, e.g. clip out / clip in.
[[nodiscard]] bool viewmodel_action_has_sound(const formats::Mdl10Model& model, const ViewmodelAnimInput& in) noexcept;

// Follows an arsenal's action state, but lets one-shot animations finish before returning to idle.
class ViewmodelAnimator {
public:
    void reset() noexcept { *this = ViewmodelAnimator{}; }
    [[nodiscard]] ViewmodelAnimFrame update(const formats::Mdl10Model& model, const ViewmodelAnimInput& in) noexcept;

private:
    bool started_ = false;
    u32 serial_ = 0;
    ModAnimState state_ = ModAnimState::Idle;
    u32 sequence_ = 0;
    f32 last_time_s_ = 0.0f;
    bool finishing_ = false;      // Arsenal is idle, but the previous one-shot is still playing
    f32 finish_offset_s_ = 0.0f;
    f32 idle_start_s_ = 0.0f;
};

// The original games alternate between recordings of the same shot (ak47-1 / ak47-2, 357_shot1 / 357_shot2).
// Returns the path to play for this roll, or the input unchanged when the sound has no variants.
[[nodiscard]] std::string pick_weapon_sound_variant(std::string_view path, u32 roll);

// Third-person poses (ref_aim_<pose>, ref_shoot_<pose>, ref_reload_<pose>) found in HL1 and CS 1.6 player models.
inline constexpr std::array<std::string_view, 20> kPlayerPoses = {
    "crowbar", "knife", "onehanded", "python", "dualpistols", "shotgun", "mp5", "rifle", "ak47",
    "carbine", "m249", "bow", "rpg", "gauss", "egon", "hive", "squeak", "trip", "grenade", "c4"
};
// Index into kPlayerPoses for a stock HL1 / CS 1.6 weapon, or -1 for weapons of other mods.
[[nodiscard]] i32 player_pose_index(std::string_view classname) noexcept;

// There is no w_tripmine.mdl: placed mines and pickups are v_tripmine.mdl without the hands.
// `sequence` is "world" (on a wall) or "ground" (lying on the floor). Returns false for any other model.
bool make_tripmine_world_model(formats::Mdl10Model& model, std::string_view sequence);

} // namespace gsr::world
