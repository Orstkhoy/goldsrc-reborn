// Titles on the screen, the music of the maps, automatic saves, the way back to the menu after the training,
// and the decals of the maps.

#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/goldsrc_aux.hpp"
#include "gsr/formats/wad3.hpp"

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

std::vector<Engine::MapDecal> Engine::place_map_decals(formats::BspWorldMesh& mesh, const std::vector<std::filesystem::path>& dirs) {
    if (std::none_of(mesh.entities.begin(), mesh.entities.end(), [](const auto& e) { return e.classname == "infodecal"; })) return {};
    std::unordered_map<std::string, std::vector<u8>> mem_assets;
    {
        std::scoped_lock lock(asset_mutex_);
        mem_assets = registered_assets_;
    }
    const auto wad = load_asset_bytes("decals.wad", dirs, mem_assets, &vfs_);
    if (!wad) return {};
    const auto pictures = formats::decode_wad3_decal_textures(*wad);
    if (!pictures) {
        core::log_warn("Engine", "decals.wad: " + pictures.error().message);
        return {};
    }
    std::vector<MapDecal> out;
    for (auto& placed : formats::place_bsp30_decals(mesh, pictures.value())) {
        const bool shown = placed.targetname.empty();
        if (!shown) mesh.batches[placed.batch_index].alpha = 0.0f;
        out.push_back({placed.batch_index, std::move(placed.targetname), shown});
    }
    return out;
}

void Engine::show_map_decals(const std::string& targetname) {
    bool changed = false;
    for (auto& decal : map_decals_) {
        if (decal.shown || decal.targetname != targetname || decal.batch_index >= full_world_batches_.size()) continue;
        decal.shown = true;
        full_world_batches_[decal.batch_index].alpha = 1.0f;
        changed = true;
    }
    if (!changed || !device_) return;
    last_pvs_leaf_ = -1; // The visible part of the map is chosen anew
    if (!world_pvs_.valid()) device_->update_world_indices(full_world_indices_, full_world_batches_);
}

// Those of a saved game: some have appeared by then, and some not yet
void Engine::show_told_map_decals() {
    for (auto& decal : map_decals_) {
        if (decal.targetname.empty() || decal.batch_index >= full_world_batches_.size()) continue;
        decal.shown = world_sim_.has_told(world::StoryEventKind::Decal, decal.targetname);
        full_world_batches_[decal.batch_index].alpha = decal.shown ? 1.0f : 0.0f;
    }
    last_pvs_leaf_ = -1;
    if (device_ && !map_decals_.empty() && !world_pvs_.valid()) device_->update_world_indices(full_world_indices_, full_world_batches_);
}

u32 Engine::shown_map_decal_count() const noexcept {
    return static_cast<u32>(std::count_if(map_decals_.begin(), map_decals_.end(), [](const MapDecal& d) { return d.shown; }));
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
            case world::StoryEventKind::Decal: show_map_decals(ev.title); break;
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
