// Titles, music, automatic saves, the end of the training, and debris that a map shoots.

#include "test_harness.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

using namespace gsr;
using world::StoryEventKind;

namespace {

void step(world::WorldSimulation& sim, Vec3 player) {
    sim.step(player, {player.x, player.z + 28.0f, -player.y}, {1.0f, 0.0f, 0.0f}, false, 0.02f);
}

void test_story_events_of_the_world() {
    formats::BspWorldMesh mesh{};
    mesh.vertices.resize(3u);
    formats::BspSubmodelSpan sm{};
    sm.model_index = 1u;
    sm.vertex_count = 3u;
    sm.mins_goldsrc = {500.0f, -32.0f, 0.0f};
    sm.maxs_goldsrc = {564.0f, 32.0f, 72.0f};
    mesh.submodels.push_back(sm);
    mesh.entities.push_back({"env_message", {{"classname", "env_message"}, {"targetname", "chapter"}, {"message", "C1A1TITLE"},
                                             {"spawnflags", "1"}, {"origin", "0 0 0"}, {"messagesound", "misc/title.wav"}}});
    mesh.entities.push_back({"env_message", {{"classname", "env_message"}, {"targetname", "hint"}, {"message", "HZPUSH"}, {"origin", "0 0 0"}}});
    mesh.entities.push_back({"trigger_cdaudio", {{"classname", "trigger_cdaudio"}, {"model", "*1"}, {"health", "7"}}});
    mesh.entities.push_back({"target_cdaudio", {{"classname", "target_cdaudio"}, {"origin", "2000 0 0"}, {"radius", "128"}, {"health", "26"}}});
    mesh.entities.push_back({"env_shooter", {{"classname", "env_shooter"}, {"targetname", "boom"}, {"origin", "0 0 64"},
                                             {"shootmodel", "models/woodgibs.mdl"}, {"m_igibs", "5"}}});
    world::WorldSimulation sim;
    sim.load_from_world(mesh);
    step(sim, {0.0f, 0.0f, 36.0f});
    expect(sim.take_story_events().empty(), "titles: a map says nothing by itself");

    for (int i = 0; i < 2; ++i) {
        sim.fire_target("chapter");
        sim.fire_target("hint");
    }
    auto events = sim.take_story_events();
    expect(events.size() == 3u && events[0].kind == StoryEventKind::Title && events[0].title == "C1A1TITLE" && events[1].title == "HZPUSH",
           "titles: a chapter name appears once, a hint again and again");
    expect(sim.take_sound_events().size() == 1u, "titles: a title can have a sound");

    for (int i = 0; i < 5; ++i) step(sim, {532.0f, 0.0f, 36.0f});
    events = sim.take_story_events();
    expect(events.size() == 1u && events[0].kind == StoryEventKind::Music && events[0].track == 7, "music: a touched trigger plays its track once");
    step(sim, {1800.0f, 0.0f, 0.0f});
    expect(sim.take_story_events().empty(), "music: a player far away hears nothing");
    for (int i = 0; i < 5; ++i) step(sim, {1900.0f, 0.0f, 0.0f});
    events = sim.take_story_events();
    expect(events.size() == 1u && events[0].track == 26, "music: a target_cdaudio plays when the player comes near");

    (void)sim.take_fx_events();
    sim.fire_target("boom");
    sim.fire_target("boom");
    const auto fx = sim.take_fx_events();
    expect(fx.size() == 1u && fx[0].kind == world::WorldFxKind::Debris && fx[0].color_r > fx[0].color_b, "debris: an env_shooter throws its pieces once");
}

struct Room {
    runtime::Engine engine;
    std::filesystem::path saves;

    Room(const std::string& entities, bool unattended, const char* name) : saves(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(saves);
        std::string ents = "{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"0 -300 36\"\n}\n" + entities;
        ents.push_back('\0');
        auto bsp = formats::generate_testchamber_bsp30();
        write_le<i32>(bsp, 4u, static_cast<i32>(bsp.size())); // Lump 0 holds the entities
        write_le<i32>(bsp, 8u, static_cast<i32>(ents.size()));
        bsp.insert(bsp.end(), ents.begin(), ents.end());
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.enable_gpu_validation = false;
        cfg.load_default_testchamber = false;
        cfg.unattended = unattended;
        expect(engine.initialize(cfg).ok(), "titles: headless engine starts");
        engine.set_save_directory(saves);
        expect(engine.load_bsp_memory(bsp, {}, "titles.bsp").ok(), "titles: the test map loads");
    }
    ~Room() {
        engine.shutdown();
        std::filesystem::remove_all(saves);
    }
    void run(int frames) {
        for (int i = 0; i < frames; ++i) engine.step_player({}, 0.01f);
    }
};

const std::string kTouched = "\"model\" \"*6\"\n\"origin\" \"128 -164 0\"\n"; // Around the start of the player

void test_autosave_and_end_of_the_training() {
    for (const bool unattended : {false, true}) {
        Room room("{\n\"classname\" \"trigger_autosave\"\n" + kTouched + "}\n"
                  "{\n\"classname\" \"trigger_endsection\"\n\"targetname\" \"done\"\n\"spawnflags\" \"1\"\n" + kTouched + "}\n",
                  unattended, unattended ? "gsr_test_autosave_bot" : "gsr_test_autosave");
        room.run(5);
        expect(room.engine.has_save_slot("autosave") != unattended, "autosave: a touched trigger saves the game, but not for bots");
        expect(room.engine.has_loaded_world(), "training: its end waits for the trigger");
        room.engine.world_sim().fire_target("done");
        room.run(2);
        expect(room.engine.has_loaded_world() == unattended, "training: it ends in the menu, but not for bots");
    }
}

void test_title_on_the_screen() {
    Room room("{\n\"classname\" \"env_message\"\n\"targetname\" \"t\"\n\"origin\" \"0 0 0\"\n\"message\" \"HELLO\"\n}\n", false, "gsr_test_titles");
    room.engine.world_sim().fire_target("t");
    room.run(2);
    expect(room.engine.screen_titles().size() == 1u && room.engine.screen_titles()[0].def.text == "HELLO", "titles: the text is on the screen");
    room.engine.world_sim().fire_target("t");
    room.run(200);
    expect(room.engine.screen_titles().size() == 1u, "titles: the same text is there only once");
    room.run(600);
    expect(room.engine.screen_titles().empty(), "titles: it goes away again");
}

} // namespace

void run_campaign_title_tests() {
    test_story_events_of_the_world();
    test_autosave_and_end_of_the_training();
    test_title_on_the_screen();
}
