// A loaded game is the game that was saved: what happened after that has not happened.

#include "campaign_sim.hpp"

#include <algorithm>

using namespace gsr;
using campaign::Chamber;
using campaign::entity;
using campaign::Sim;

namespace {

void expect_that(bool ok, const std::string& what) { expect(ok, what.c_str()); }

// One of everything that a trigger can switch, fire or take away
std::initializer_list<formats::BspEntityData> all_kinds() {
    static const std::initializer_list<formats::BspEntityData> kAll = {
        entity("light", {{"targetname", "lamp"}, {"style", "33"}, {"origin", "0 0 0"}}),
        entity("ambient_generic", {{"targetname", "radio"}, {"message", "a.wav"}, {"origin", "0 0 0"}, {"spawnflags", "1"}}),
        entity("env_beam", {{"targetname", "ray"}, {"LightningStart", "a"}, {"LightningEnd", "b"}, {"life", "0"}, {"origin", "0 0 0"}}),
        entity("multi_manager", {{"targetname", "plan"}, {"late", "3"}}),
        entity("scripted_sentence", {{"targetname", "talk"}, {"sentence", "HELLO"}, {"origin", "0 0 0"}, {"spawnflags", "1"}}),
        entity("env_message", {{"targetname", "title"}, {"message", "CHAPTER"}, {"spawnflags", "1"}}),
        entity("env_fog", {{"targetname", "mist"}, {"density", "0.002"}, {"rendercolor", "90 90 90"}}),
        entity("env_global", {{"targetname", "remember"}, {"globalstate", "door_is_open"}, {"triggermode", "1"}}),
        entity("func_wall", {{"model", "*1"}, {"targetname", "curtain"}}),
        entity("env_render", {{"targetname", "hide"}, {"target", "curtain"}, {"rendermode", "2"}, {"renderamt", "0"}}),
        entity("trigger_relay", {{"targetname", "no_radio"}, {"killtarget", "radio"}}),
    };
    return kAll;
}

// A world with all of them, and a sprite
struct World : Sim {
    World() : Sim(all_kinds()) {
        formats::BspSpritePlacement glow{};
        glow.targetname = "glow";
        mesh.sprites.push_back(glow);
        sim.load_from_world(mesh);
    }
};

constexpr const char* kSwitches[] = {"lamp", "glow", "ray", "plan", "talk", "title", "mist", "remember", "hide", "no_radio"};

std::string state_of(const world::WorldSimulation& sim) {
    std::string out;
    sim.serialize_state(out);
    return out;
}

// The first line that is not the same
std::string difference(const std::string& a, const std::string& b) {
    std::istringstream left(a), right(b);
    std::string x, y;
    while (true) {
        const bool has_x = static_cast<bool>(std::getline(left, x));
        const bool has_y = static_cast<bool>(std::getline(right, y));
        if (!has_x && !has_y) return {};
        if (has_x != has_y || x != y) return "'" + (has_x ? x : std::string{}) + "' and '" + (has_y ? y : std::string{}) + "'";
    }
}

bool is_drawn(world::WorldSimulation& sim) { // The wall, in what was last sent to the screen
    bool drawn = true;
    for (const auto& slice : sim.take_dirty_vertex_slices()) {
        drawn = std::any_of(slice.vertices.begin(), slice.vertices.end(), [](const auto& v) { return v.pos[1] > -1000.0f; });
    }
    return drawn;
}

void test_everything_goes_back() {
    World sim;
    const std::string first = state_of(sim.sim);
    (void)sim.sim.take_sound_events();
    (void)is_drawn(sim.sim);
    for (const auto* name : kSwitches) {
        const std::string before = state_of(sim.sim);
        sim.fire(name);
        expect_that(state_of(sim.sim) != before, std::string("saved game: it knows of '") + name + "'");
    }
    expect(!is_drawn(sim.sim), "saved game: the wall is hidden");
    const std::string later = state_of(sim.sim);

    sim.sim.deserialize_state(first); // A quick load on the same map
    expect_that(difference(first, state_of(sim.sim)).empty(), "saved game: a quick load brings everything back, " + difference(first, state_of(sim.sim)));
    expect(is_drawn(sim.sim), "saved game: the wall can be seen again");
    const auto sounds = sim.sim.take_sound_events();
    expect(std::any_of(sounds.begin(), sounds.end(), [](const auto& s) { return s.sound_path == "a.wav" && s.loop && !s.stop; }),
           "saved game: the radio plays again");
    expect(sim.sim.take_sentence_events().empty() && sim.sim.take_story_events().empty(), "saved game: nobody says anything by loading");

    World other; // The map from the disk, and then the later game
    other.sim.deserialize_state(later);
    expect_that(difference(later, state_of(other.sim)).empty(), "saved game: and so does a game from the disk, " + difference(later, state_of(other.sim)));
    expect(!is_drawn(other.sim), "saved game: the wall is hidden there as well");
}

void test_crate_is_full_again() {
    Chamber chamber({entity("func_breakable", {{"model", "*6"}, {"health", "10"}, {"material", "1"}, {"spawnobject", "1"}})});
    const std::string saved = chamber.engine.serialize_save_state();
    const auto lies_there = [&] {
        const auto& items = chamber.sim().pickups();
        return std::any_of(items.begin(), items.end(), [](const auto& p) { return !p.in_crate && p.respawn_timer <= 0.0f; });
    };
    for (const auto* when : {"first", "second"}) {
        for (const auto& box : chamber.sim().collect_solid_boxes()) (void)chamber.sim().damage_entity(box.entity_id, 100.0f);
        chamber.run(5);
        expect_that(lies_there(), std::string("saved game: the crate gives its item the ") + when + " time");
        expect(chamber.engine.deserialize_save_state(saved).ok(), "saved game: it loads");
        expect(!lies_there(), "saved game: the item is in the crate again");
    }
}

void test_old_saves() {
    World sim;
    for (const auto* name : kSwitches) sim.fire(name);
    sim.sim.deserialize_state("ent 1 0 0 0 1 0 0 0 0 0 -1 0 0 25 0 50 0 1 0\nswitch\nswitch q 1 1 1 1\nswitch l 99 1 1 0\nswitch l 0 x\nswitch w 9 0 1 0\n");
    World fresh;
    std::string now = state_of(sim.sim), start = state_of(fresh.sim);
    now.erase(0, now.find("switch"));
    start.erase(0, start.find("switch"));
    expect_that(difference(start, now).empty(), "saved game: an older one has the map as at its start, " + difference(start, now));
}

} // namespace

void run_saved_game_tests() {
    test_everything_goes_back();
    test_crate_is_full_again();
    test_old_saves();
}
