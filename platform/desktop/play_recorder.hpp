#pragma once

#include "gsr/runtime/engine.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gsr::desktop {

// Writes down how a person plays, so that goldsrc-gym can learn a way from them. Goes on over map changes.
class PlayRecorder {
public:
    // Never overwrites a file.
    [[nodiscard]] static std::unique_ptr<PlayRecorder> create(const std::filesystem::path& file, std::string& error);

    // Call before every `Engine::step_player`. While recording, everybody moves by the same rules as the bots.
    void before_step(runtime::Engine& engine);
    void after_step(const runtime::Engine& engine, f32 dt);

    // Gives the player's own movement settings back. Call before anything saves settings.
    void pause(runtime::Engine& engine);
    void finish(runtime::Engine& engine);

private:
    std::ofstream out_;
    std::string map_;
    std::vector<std::pair<std::string, std::string>> own_settings_;
    f32 owed_ = 0.0f;
    u32 buttons_ = 0;
    u32 rows_ = 0;
};

} // namespace gsr::desktop
