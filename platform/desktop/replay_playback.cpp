#include "replay_playback.hpp"

#include "gsr/core/log.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace gsr::desktop {

namespace {
constexpr std::size_t kMaxInputs = 200000u;
constexpr u32 kMaxTicks = 100u;

// The map name becomes part of a path.
[[nodiscard]] bool is_plain_name(const std::string& s) {
    return !s.empty() && s.size() <= 63u && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}
}

// Text format, written by goldsrc-gym:
//   GSR_QA_REPLAY 1
//   map c1a0c
//   end <x> <y> <z>        (optional: where the recording ended, to verify the playback)
//   in <ticks> <forward> <side> <up> <yaw> <pitch> <buttons> <weapon>
std::optional<ReplayPlayback> ReplayPlayback::load(const std::filesystem::path& file, std::string& error) {
    std::ifstream in(file);
    std::string line;
    if (!in || !std::getline(in, line) || line.rfind("GSR_QA_REPLAY 1", 0) != 0) {
        error = "Not a replay file: " + file.string();
        return std::nullopt;
    }
    ReplayPlayback out;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        std::string tag;
        row >> tag;
        if (tag == "map") {
            row >> out.map_;
        } else if (tag == "end") {
            Vec3 p{};
            if (row >> p.x >> p.y >> p.z) out.expected_end_ = p;
        } else if (tag == "in") {
            runtime::ScriptedInput i{};
            u32 weapon = 0;
            if (!(row >> i.ticks >> i.forward >> i.side >> i.up >> i.delta_yaw_deg >> i.delta_pitch_deg >> i.buttons >> weapon) ||
                i.ticks == 0u || i.ticks > kMaxTicks || weapon > 5u || out.inputs_.size() >= kMaxInputs) {
                error = "Damaged replay file: " + file.string();
                return std::nullopt;
            }
            i.weapon_slot = static_cast<u8>(weapon);
            out.inputs_.push_back(i);
        }
    }
    if (!is_plain_name(out.map_) || out.inputs_.empty()) {
        error = "Incomplete replay file: " + file.string();
        return std::nullopt;
    }
    return out;
}

void ReplayPlayback::release(runtime::Engine& engine) {
    for (const auto& [name, value] : own_settings_) engine.console().set_cvar(name, value);
    own_settings_.clear();
    finished_ = true;
}

void ReplayPlayback::advance(runtime::Engine& engine, f32 real_dt) {
    if (finished_) return;
    if (!started_) {
        started_ = true;
        driver_.start(engine);
        for (const auto& [name, value] : runtime::kScriptedInputRules) {
            own_settings_.emplace_back(name, engine.console().get_string(name, value));
        }
        core::log_info("Replay", "Playing " + std::to_string(inputs_.size()) + " recorded decisions on " + map_);
    }
    owed_ += real_dt;
    while (owed_ >= runtime::ScriptedInputDriver::kTickSeconds) {
        owed_ -= runtime::ScriptedInputDriver::kTickSeconds;
        if (ticks_left_ == 0u) {
            if (next_ >= inputs_.size()) {
                finish(engine);
                return;
            }
            const auto& input = inputs_[next_++];
            cmd_ = driver_.begin(engine, input);
            ticks_left_ = input.ticks;
        }
        engine.clear_held_key_binds(); // real key presses must not change the recording
        engine.step_player(cmd_, runtime::ScriptedInputDriver::kTickSeconds);
        --ticks_left_;
    }
}

void ReplayPlayback::finish(runtime::Engine& engine) {
    release(engine);
    const Vec3 p = engine.player().origin_goldsrc();
    std::ostringstream msg;
    msg << "Finished on " << engine.loaded_world_info().map_name << " at " << p.x << ' ' << p.y << ' ' << p.z;
    if (expected_end_) {
        const f32 dx = p.x - expected_end_->x;
        const f32 dy = p.y - expected_end_->y;
        const f32 dz = p.z - expected_end_->z;
        msg << (dx * dx + dy * dy + dz * dz < 1.0f ? ". Same place as the recording" : ". DIFFERENT place than the recording");
    }
    msg << ". You have control now.";
    core::log_info("Replay", msg.str());
}

} // namespace gsr::desktop
