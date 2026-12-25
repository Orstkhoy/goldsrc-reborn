#pragma once

#include "gsr/runtime/scripted_input.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gsr::desktop {

// Plays a recording made by goldsrc-gym in the normal game window. Afterwards the player takes over.
class ReplayPlayback {
public:
    [[nodiscard]] static std::optional<ReplayPlayback> load(const std::filesystem::path& file, std::string& error);

    [[nodiscard]] const std::string& map_name() const noexcept { return map_; }
    [[nodiscard]] bool finished() const noexcept { return finished_; }
    [[nodiscard]] f32 yaw() const noexcept { return driver_.yaw(); }
    [[nodiscard]] f32 pitch() const noexcept { return driver_.pitch(); }

    // Advances by real time, in the same fixed ticks as the recording.
    void advance(runtime::Engine& engine, f32 real_dt);

    // Gives the player's own movement settings back. Call before anything saves settings.
    void release(runtime::Engine& engine);

private:
    void finish(runtime::Engine& engine);

    std::string map_;
    std::vector<runtime::ScriptedInput> inputs_;
    std::optional<Vec3> expected_end_;
    std::vector<std::pair<std::string, std::string>> own_settings_;
    runtime::ScriptedInputDriver driver_;
    physics::MoveCommand cmd_{};
    std::size_t next_ = 0;
    u32 ticks_left_ = 0;
    f32 owed_ = 0.0f;
    bool started_ = false;
    bool finished_ = false;
};

} // namespace gsr::desktop
