// Titles on the screen, the music of the maps, automatic saves and the way back to the menu after the training.

#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/formats/goldsrc_aux.hpp"

#include <algorithm>
#include <string>

namespace gsr::runtime {

using namespace engine_detail;

namespace {

constexpr std::size_t kMaxTitles = 4;

f32 scan_seconds(const ScreenTitle& title) noexcept {
    return title.def.effect == 2 ? title.def.fade_in * static_cast<f32>(title.def.text.size()) : title.def.fade_in;
}

} // namespace

void Engine::show_title(std::string_view name) {
    if (!titles_loaded_) {
        titles_loaded_ = true;
        if (auto bytes = read_registered_asset("titles.txt"); bytes) {
            (void)titles_.parse({reinterpret_cast<const char*>(bytes->data()), bytes->size()});
        }
    }
    ScreenTitle title{};
    if (const auto* def = titles_.find(name); def != nullptr) {
        title.def = *def;
    } else {
        title.def.name = std::string(name); // Mods also write the text itself into the map
        title.def.text = title.def.name;
        title.def.pos_y = 0.3f;
    }
    std::erase_if(screen_titles_, [&](const ScreenTitle& t) { return t.def.name == title.def.name || t.def.pos_y == title.def.pos_y; });
    if (screen_titles_.size() >= kMaxTitles) screen_titles_.erase(screen_titles_.begin());
    screen_titles_.push_back(std::move(title));
}

std::vector<ui::HudTitle> Engine::hud_titles() const {
    std::vector<ui::HudTitle> out;
    for (const auto& t : screen_titles_) {
        const f32 shown = scan_seconds(t);
        const f32 fades_at = shown + t.def.hold_time;
        ui::HudTitle hud{};
        hud.x = t.def.pos_x;
        hud.y = t.def.pos_y;
        hud.r = static_cast<f32>(t.def.color1[0]) / 255.0f;
        hud.g = static_cast<f32>(t.def.color1[1]) / 255.0f;
        hud.b = static_cast<f32>(t.def.color1[2]) / 255.0f;
        hud.text = t.def.text;
        if (t.age < shown && t.def.effect == 2) { // The letters appear one by one, and keep their places
            hud.letters = static_cast<std::size_t>(t.age / std::max(t.def.fade_in, 1e-4f));
        } else if (t.age < shown) {
            hud.alpha = t.age / std::max(shown, 1e-4f);
        } else if (t.age > fades_at) {
            hud.alpha = 1.0f - (t.age - fades_at) / std::max(t.def.fade_out, 1e-4f);
        }
        if (hud.alpha > 0.0f) out.push_back(std::move(hud));
    }
    return out;
}

bool Engine::step_story(f32 dt) {
    for (auto& t : screen_titles_) t.age += dt;
    std::erase_if(screen_titles_, [](const ScreenTitle& t) { return t.age > scan_seconds(t) + t.def.hold_time + t.def.fade_out; });

    for (const auto& ev : world_sim_.take_story_events()) {
        switch (ev.kind) {
            case world::StoryEventKind::Title: show_title(ev.title); break;
            case world::StoryEventKind::Music:
                if (plays_music_) (void)console_.execute_line(ev.track > 0 ? "cd play " + std::to_string(ev.track) : "cd stop");
                break;
            case world::StoryEventKind::Autosave:
                if (unattended_ || player_dead_) break;
                if (auto saved = save_game("autosave"); !saved) core::log_warn("SaveLoad", saved.error().message);
                break;
            case world::StoryEventKind::EndSection:
                if (unattended_) break;
                unload_world();
                return true;
        }
    }
    return false;
}

} // namespace gsr::runtime
