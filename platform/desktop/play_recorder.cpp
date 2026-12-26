#include "play_recorder.hpp"

#include "gsr/core/log.hpp"
#include "gsr/runtime/scripted_input.hpp"

#include <cmath>

namespace gsr::desktop {

namespace {
constexpr f32 kRowSeconds = 0.01f;
constexpr u32 kRowsPerFlush = 50u; // so that a crash loses half a second at most
constexpr f32 kRadToDeg = 57.29577951308232f;

[[nodiscard]] u32 buttons_of(const physics::MoveCommand& cmd) {
    using Button = runtime::ScriptedInput::Button;
    return (cmd.fire ? Button::kAttack1 : 0u) | (cmd.jump ? Button::kJump : 0u) | (cmd.crouch ? Button::kDuck : 0u) |
           (cmd.use ? Button::kUse : 0u) | (cmd.alt_fire ? Button::kAttack2 : 0u) | (cmd.reload ? Button::kReload : 0u);
}
}

// Text format, read by goldsrc-gym. Units, angles and buttons are those of the original game:
//   GSR_PLAY 1
//   map t0a0a              (again after every map change)
//   at <ms> <x> <y> <z> <vx> <vy> <vz> <yaw> <pitch> <ducked> <on ground> <water level> <health> <forward> <side> <up> <buttons>
//   end                    (missing if the game was closed hard)
std::unique_ptr<PlayRecorder> PlayRecorder::create(const std::filesystem::path& file, std::string& error) {
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        error = "There is already a file: " + file.string();
        return nullptr;
    }
    auto out = std::make_unique<PlayRecorder>();
    out->out_.open(file);
    if (!(out->out_ << "GSR_PLAY 1\n" << std::flush)) {
        error = "Cannot write to: " + file.string();
        return nullptr;
    }
    return out;
}

void PlayRecorder::before_step(runtime::Engine& engine) {
    const std::string& map = engine.loaded_world_info().map_name;
    const bool new_map = map != map_;
    if (own_settings_.empty()) {
        for (const auto& [name, value] : runtime::kScriptedInputRules) {
            own_settings_.emplace_back(name, engine.console().get_string(name, value));
        }
    } else if (!new_map) {
        return;
    }
    // Again on every map, because a map change can run config files
    for (const auto& [name, value] : runtime::kScriptedInputRules) engine.console().set_cvar(name, value);
    if (new_map) {
        map_ = map;
        out_ << "map " << std::filesystem::path(map_).stem().string() << '\n' << std::flush;
        core::log_info("Record", "Recording your play on " + map_);
    }
}

void PlayRecorder::after_step(const runtime::Engine& engine, f32 dt) {
    const auto& cmd = engine.last_player_command();
    buttons_ |= buttons_of(cmd); // a short press between two rows counts too
    owed_ += dt;
    if (owed_ < kRowSeconds || engine.loaded_world_info().map_name != map_) return;
    const auto& player = engine.player();
    const Vec3 at = player.origin_goldsrc();
    const Vec3 v = player.velocity_goldsrc();
    out_ << "at " << std::lround(owed_ * 1000.0f) << ' ' << at.x << ' ' << at.y << ' ' << at.z << ' ' << v.x << ' ' << v.y << ' '
         << v.z << ' ' << std::remainder(90.0f - cmd.yaw * kRadToDeg, 360.0f) << ' ' << -cmd.pitch * kRadToDeg << ' '
         << (player.is_crouching() ? 1 : 0) << ' ' << (player.is_on_ground() ? 1 : 0) << ' ' << static_cast<int>(player.water_level())
         << ' ' << engine.player_health() << ' ' << cmd.forward << ' ' << cmd.right << ' ' << cmd.up << ' ' << buttons_ << '\n';
    owed_ = 0.0f;
    buttons_ = 0;
    if (++rows_ % kRowsPerFlush == 0u) out_.flush();
}

void PlayRecorder::pause(runtime::Engine& engine) {
    for (const auto& [name, value] : own_settings_) engine.console().set_cvar(name, value);
    own_settings_.clear();
}

void PlayRecorder::finish(runtime::Engine& engine) {
    pause(engine);
    if (!out_.is_open()) return;
    out_ << "end\n";
    out_.close();
    core::log_info("Record", "Recorded " + std::to_string(rows_) + " moments");
}

} // namespace gsr::desktop
