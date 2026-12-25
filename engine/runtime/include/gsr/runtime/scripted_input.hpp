#pragma once

#include "gsr/core/types.hpp"
#include "gsr/runtime/engine.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gsr::runtime {

// One recorded or externally chosen decision, held for `ticks` fixed simulation ticks.
struct ScriptedInput {
    enum Button : u32 {
        kAttack1 = 1u << 0u,
        kJump = 1u << 1u,
        kDuck = 1u << 2u,
        kUse = 1u << 5u,
        kAttack2 = 1u << 8u,
        kReload = 1u << 9u,
        kSprint = 1u << 10u
    };

    u32 ticks = 1;
    f32 forward = 0.0f;
    f32 side = 0.0f;
    f32 up = 0.0f;
    f32 delta_yaw_deg = 0.0f;   // GoldSrc: counter-clockwise is positive
    f32 delta_pitch_deg = 0.0f; // GoldSrc: down is positive
    u32 buttons = 0;
    u8 weapon_slot = 0;
};

// Movement rules for recordings. The engine reads the player's own config files, and a changed value
// moves the player differently, so a recording must not depend on them.
inline constexpr std::pair<const char*, const char*> kScriptedInputRules[] = {
    {"sv_gravity", "800"},        {"sv_maxspeed", "320"},     {"sv_friction", "4"},  {"sv_accelerate", "10"},
    {"sv_airaccelerate", "10"},   {"sv_stopspeed", "100"},    {"sv_stepsize", "18"}, {"sv_allow_sprint", "0"},
    {"sv_autobunnyhopping", "0"},
};

// Turns decisions into engine input. The QA worker and the replay player in the game window share it,
// because a recording only plays back exactly if both do precisely the same.
class ScriptedInputDriver {
public:
    static constexpr f32 kTickSeconds = 0.01f;

    void start(const Engine& engine) noexcept {
        yaw_ = engine.loaded_world_info().spawn_yaw_radians;
        pitch_ = 0.0f;
    }

    // Call once per decision, then pass the result to `Engine::step_player` for every tick.
    [[nodiscard]] physics::MoveCommand begin(Engine& engine, const ScriptedInput& in) {
        // Every time, because a map change can run config files again
        for (const auto& [name, value] : kScriptedInputRules) engine.console().set_cvar(name, value);

        constexpr f32 kPi = 3.14159265358979323846f;
        constexpr f32 kDegToRad = kPi / 180.0f;
        yaw_ = std::remainder(yaw_ - finite(in.delta_yaw_deg) * kDegToRad, 2.0f * kPi);
        pitch_ = std::clamp(pitch_ - finite(in.delta_pitch_deg) * kDegToRad, -1.5f, 1.5f);

        const auto held = [&in](u32 bit) { return (in.buttons & bit) != 0u; };
        physics::MoveCommand cmd{};
        cmd.forward = std::clamp(finite(in.forward), -1.0f, 1.0f);
        cmd.right = std::clamp(finite(in.side), -1.0f, 1.0f);
        cmd.up = std::clamp(finite(in.up), -1.0f, 1.0f);
        cmd.yaw = yaw_;
        cmd.pitch = pitch_;
        cmd.jump = held(ScriptedInput::kJump);
        cmd.crouch = held(ScriptedInput::kDuck);
        cmd.sprint = held(ScriptedInput::kSprint);
        cmd.use = held(ScriptedInput::kUse);
        cmd.fire = held(ScriptedInput::kAttack1);
        cmd.alt_fire = held(ScriptedInput::kAttack2);
        cmd.reload = held(ScriptedInput::kReload);
        if (in.weapon_slot != 0u) engine.select_weapon_slot(in.weapon_slot);
        return cmd;
    }

    // Turns the view to an absolute direction, in the convention of `yaw()` and `pitch()`.
    void look(f32 yaw, f32 pitch) noexcept {
        yaw_ = std::remainder(finite(yaw), 6.28318530717958647693f);
        pitch_ = std::clamp(finite(pitch), -1.5f, 1.5f);
    }

    [[nodiscard]] f32 yaw() const noexcept { return yaw_; }     // engine convention: clockwise, 0 = +Y
    [[nodiscard]] f32 pitch() const noexcept { return pitch_; } // engine convention: up is positive

private:
    [[nodiscard]] static f32 finite(f32 v) noexcept { return std::isfinite(v) ? v : 0.0f; }

    f32 yaw_ = 0.0f;
    f32 pitch_ = 0.0f;
};

} // namespace gsr::runtime
