// The way back: a new round puts the map to its start, and a loaded game is the game that was saved.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include <algorithm>
#include <cmath>
#include <istream>
#include <ostream>
#include <utility>

namespace gsr::world {

// All that a trigger can switch on or off, or take away. `visit`: kind, index, is on, is gone, a clock that runs
struct WorldSimulation::Switches {
    template <typename Sim, typename Visit>
    static void visit_all(Sim& sim, Visit&& visit) {
        bool no_switch = false; // For things that have only one of the three
        f32 no_timer = 0.0f;
        const auto each = [](auto& list, auto&& one) {
            for (std::size_t i = 0; i < list.size(); ++i) one(list[i], i);
        };
        each(sim.switchable_lights_, [&](auto& x, std::size_t i) { visit('l', i, x.active, x.killed, no_timer); });
        each(sim.toggle_sprites_, [&](auto& x, std::size_t i) { visit('s', i, x.active, x.killed, no_timer); });
        each(sim.ambients_, [&](auto& x, std::size_t i) { visit('a', i, x.playing, x.killed, no_timer); });
        each(sim.env_fx_, [&](auto& x, std::size_t i) { visit('f', i, x.active, x.killed, x.active_timer); });
        each(sim.multi_managers_, [&](auto& x, std::size_t i) { visit('m', i, no_switch, x.killed, x.running_timer); });
        each(sim.scripted_sentences_, [&](auto& x, std::size_t i) { visit('t', i, x.fired, x.killed, no_timer); });
        each(sim.story_entities_, [&](auto& x, std::size_t i) { visit('y', i, x.done, no_switch, no_timer); });
        each(sim.env_renders_, [&](auto& x, std::size_t i) { visit('r', i, no_switch, x.killed, no_timer); });
        each(sim.player_equips_, [&](auto& x, std::size_t i) { visit('e', i, no_switch, x.killed, no_timer); });
        visit('g', std::size_t{0}, sim.map_fog_.active, sim.map_fog_.killed, no_timer);
    }
};

void WorldSimulation::keep_map_start() {
    start_ = {ambients_, env_fx_, multisources_, multi_managers_, scripted_sentences_, story_entities_, env_renders_, player_equips_, weapon_strip_targets_};
}

void WorldSimulation::switch_back_to_start() {
    multi_managers_ = start_.managers;
    env_fx_ = start_.env_fx;
    multisources_ = start_.multisources;
    for (auto& rl : trigger_relays_) rl.fired = false;
    for (auto& tc : trigger_counters_) {
        tc.current_count = 0;
        tc.fired = false;
    }
    for (auto& sl : switchable_lights_) {
        sl.killed = false;
        sl.active = sl.initial_active;
    }
    for (auto& ts : toggle_sprites_) {
        ts.killed = false;
        if (std::exchange(ts.active, ts.initial_active) != ts.initial_active) sprite_toggle_events_.push_back({ts.sprite_index, ts.active});
    }
    for (std::size_t i = 0; i < ambients_.size(); ++i) {
        const AmbientEmitter prev = std::exchange(ambients_[i], start_.ambients[i]);
        const AmbientEmitter& amb = ambients_[i];
        if (prev.playing == amb.playing) continue;
        sound_events_.push_back({amb.sound_path, amb.position_yup, amb.playing ? amb.volume : 0.0f, 1.0f, !amb.play_everywhere,
                                 amb.id, !amb.playing, amb.playing});
    }
    map_fog_ = initial_map_fog_;
    for (auto& cam : cameras_) cam.active = false;
    view_camera_ = -1;
}

void WorldSimulation::forget_what_happened() {
    switch_back_to_start();
    scripted_sentences_ = start_.sentences;
    story_entities_ = start_.story;
    env_renders_ = start_.renders;
    player_equips_ = start_.equips;
    weapon_strip_targets_ = start_.strips;
    global_states_.clear(); // The saved game has all of them
    // What was about to be heard, seen or felt
    sound_events_.clear();
    sentence_events_.clear();
    fx_events_.clear();
    story_events_.clear();
    damage_events_.clear();
    push_events_.clear();
}

bool WorldSimulation::has_told(StoryEventKind kind, std::string_view title) const {
    return std::any_of(story_entities_.begin(), story_entities_.end(), [&](const StoryEntity& se) { return se.done && se.event.kind == kind && se.event.title == title; });
}

void WorldSimulation::serialize_switches(std::ostream& out) const {
    Switches::visit_all(*this, [&](char kind, std::size_t i, const bool& on, const bool& gone, const f32& timer) {
        out << "switch " << kind << ' ' << i << ' ' << on << ' ' << gone << ' ' << timer << '\n';
    });
    for (std::size_t i = 0; i < start_.strips.size(); ++i) {
        const auto& all = weapon_strip_targets_;
        out << "switch w " << i << " 0 " << (std::find(all.begin(), all.end(), start_.strips[i]) == all.end()) << " 0\n";
    }
    out << "switch o " << static_cast<int>(active_room_type_) << ' ' << has_active_room_type_ << " 0 0\n";
}

void WorldSimulation::deserialize_switch_line(std::istream& in) {
    char kind = 0;
    std::size_t index = 0;
    bool on = false, gone = false;
    f32 timer = 0.0f;
    if (!(in >> kind >> index >> on >> gone >> timer) || !std::isfinite(timer)) return;
    if (kind == 'o') {
        active_room_type_ = static_cast<u8>(std::min<std::size_t>(index, 255u));
        has_active_room_type_ = on;
        return;
    }
    if (kind == 'w') {
        if (gone && index < start_.strips.size()) std::erase(weapon_strip_targets_, start_.strips[index]);
        return;
    }
    Switches::visit_all(*this, [&](char k, std::size_t i, bool& is_on, bool& is_gone, f32& clock) {
        if (k != kind || i != index) return;
        is_on = on;
        is_gone = gone;
        clock = std::max(0.0f, timer);
    });
}

} // namespace gsr::world
