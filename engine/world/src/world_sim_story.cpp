// What a campaign map tells the player besides its scenes: titles, music, automatic saves, the end of the training,
// and decals that appear later.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace gsr::world {

using namespace sim_detail;

bool WorldSimulation::load_story_entity(const formats::BspEntityData& ent) {
    const std::string& cls = ent.classname;
    StoryEntity se{};
    if (cls == "env_message") {
        se.event = {StoryEventKind::Title, get_kv_str(ent.kv, "message"), 0};
        se.sound = get_kv_str(ent.kv, "messagesound");
        se.volume = std::clamp(get_kv_float(ent.kv, "messagevolume", 10.0f) * 0.1f, 0.0f, 1.0f);
        se.once = (static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f)) & 1) != 0;
    } else if (cls == "trigger_cdaudio" || cls == "target_cdaudio") {
        se.event = {StoryEventKind::Music, {}, static_cast<i32>(get_kv_float(ent.kv, "health", 0.0f))};
        if (cls == "target_cdaudio") se.radius = std::max(0.0f, get_kv_float(ent.kv, "radius", 0.0f));
    } else if (cls == "trigger_autosave") {
        se.event = {StoryEventKind::Autosave, {}, 0};
    } else if (cls == "trigger_endsection") {
        se.event = {StoryEventKind::EndSection, {}, 0};
    } else if (cls == "infodecal" && !get_kv_str(ent.kv, "targetname").empty()) {
        se.event = {StoryEventKind::Decal, to_lower(get_kv_str(ent.kv, "targetname")), 0};
        se.once = true;
    } else {
        return false;
    }
    se.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    (void)parse_vec3(get_kv_str(ent.kv, "origin"), se.origin_goldsrc);
    story_entities_.push_back(std::move(se));
    return true;
}

// env_shooter and gibshooter throw pieces of wood, metal and so on, and env_blood splashes. We show them as debris or sparks, not as models.
void WorldSimulation::load_gib_shooter(const formats::BspEntityData& ent) {
    EnvFxEntity fx{};
    fx.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    if (fx.targetname.empty() || !parse_vec3(get_kv_str(ent.kv, "origin"), fx.origin_goldsrc)) return;
    const std::string model = to_lower(get_kv_str(ent.kv, "shootmodel"));
    const bool glows = model.ends_with(".spr");
    fx.kind = glows ? WorldFxKind::Spark : WorldFxKind::Debris;
    const bool blood = ent.classname == "env_blood";
    fx.magnitude = std::clamp(blood ? get_kv_float(ent.kv, "amount", 100.0f) / 10.0f : get_kv_float(ent.kv, "m_igibs", 3.0f), 1.0f, 32.0f);
    fx.radius = 16.0f;
    fx.duration = -1.0f; // Only when it is triggered
    fx.fires_once = !blood && (static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f)) & 1) == 0;
    struct Look { const char* model; u8 r, g, b; };
    static constexpr Look kLooks[] = {{"wood", 140, 100, 60}, {"metal", 120, 120, 125}, {"catwalk", 120, 120, 125}, {"glass", 190, 215, 225},
                                      {"concrete", 150, 145, 135}, {"cinder", 150, 145, 135}, {"rock", 130, 115, 95}};
    const auto look = std::find_if(std::begin(kLooks), std::end(kLooks), [&](const Look& l) { return model.find(l.model) != std::string::npos; });
    if (blood && get_kv_float(ent.kv, "color", 0.0f) == 1.0f) { // Of an alien
        fx.color_r = 190; fx.color_g = 185; fx.color_b = 40;
    } else if (blood || ent.classname == "gibshooter") {
        fx.color_r = 130; fx.color_g = 12; fx.color_b = 12;
    } else if (look != std::end(kLooks)) {
        fx.color_r = look->r; fx.color_g = look->g; fx.color_b = look->b;
    } else {
        fx.color_r = fx.color_g = fx.color_b = 130;
    }
    env_fx_.push_back(std::move(fx));
}

void WorldSimulation::tell_story(StoryEntity& se) {
    if (se.done) return;
    se.done = se.once;
    story_events_.push_back(se.event);
    if (!se.sound.empty()) {
        sound_events_.push_back({se.sound, physics::BspCollisionWorld::goldsrc_to_yup(se.origin_goldsrc), se.volume, 1.0f, false});
    }
}

void WorldSimulation::fire_story_entities(const std::string& name) {
    for (auto& se : story_entities_) {
        // Only a touch saves the game. The name of a trigger_autosave is there to remove it.
        if (se.targetname == name && se.event.kind != StoryEventKind::Autosave) tell_story(se);
    }
}

void WorldSimulation::kill_story_entities(const std::string& name) {
    for (auto& se : story_entities_) {
        if (se.targetname == name) se.done = true;
    }
}

// A target_cdaudio plays as soon as the player comes near.
void WorldSimulation::step_story_entities(Vec3 player_origin_goldsrc) {
    for (auto& se : story_entities_) {
        if (se.done || se.radius <= 0.0f) continue;
        if (math::length(math::sub(player_origin_goldsrc, se.origin_goldsrc)) <= se.radius) tell_story(se);
    }
}

std::vector<StoryEvent> WorldSimulation::take_story_events() { return std::exchange(story_events_, {}); }

} // namespace gsr::world
