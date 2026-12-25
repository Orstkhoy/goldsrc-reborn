// Small worlds for the campaign tests: a simulation without a map, and a whole engine in the test chamber.

#pragma once

#include "test_harness.hpp"

#include <initializer_list>
#include <string>
#include <unordered_map>
#include <utility>

namespace campaign {

using namespace gsr;

using Keys = std::unordered_map<std::string, std::string>;

inline constexpr f32 kDt = 0.02f;
inline constexpr Vec3 kFarAway{0.0f, 5000.0f, 36.0f};

inline formats::BspEntityData entity(const std::string& classname, Keys keys) {
    keys["classname"] = classname;
    return {classname, std::move(keys)};
}

// Firing `name` speaks the sentence `name`, so that a test can hear which targets fired.
inline formats::BspEntityData bell(const std::string& name) {
    return entity("scripted_sentence", {{"targetname", name}, {"sentence", name}, {"origin", "0 0 0"}});
}

struct Sim {
    world::WorldSimulation sim;
    formats::BspWorldMesh mesh;
    Vec3 player = kFarAway;
    std::unordered_map<std::string, int> heard;
    int hits = 0; // Attacks on the player
    f32 damage = 0.0f;
    int healed = 0;
    int explosions = 0;
    Vec3 look{0.0f, 1.0f, 0.0f}; // Where the player looks, in GoldSrc coordinates

    explicit Sim(std::initializer_list<formats::BspEntityData> entities, bool deathmatch = false) {
        mesh.entities.assign(entities.begin(), entities.end());
        formats::BspSubmodelSpan wall{}; // Brush model *1: a wall across the X axis
        wall.model_index = 1;
        wall.vertex_count = 3;
        wall.mins_goldsrc = {-8.0f, -256.0f, 0.0f};
        wall.maxs_goldsrc = {8.0f, 256.0f, 128.0f};
        mesh.submodels.push_back(wall);
        mesh.vertices.resize(3);
        sim.load_from_world(mesh, deathmatch);
    }

    void run(f32 seconds) {
        const int frames = static_cast<int>(std::lround(seconds / kDt));
        for (int i = 0; i < frames; ++i) {
            sim.step(player, physics::BspCollisionWorld::goldsrc_to_yup({player.x, player.y, player.z + 28.0f}),
                     physics::BspCollisionWorld::goldsrc_to_yup(look), false, kDt);
            listen();
        }
    }
    void fire(const std::string& name) {
        sim.fire_target(name);
        listen();
    }
    void listen() {
        for (const auto& s : sim.take_sentence_events()) ++heard[s.sentence];
        for (const auto& d : sim.take_damage_events()) {
            ++hits;
            damage += d.amount;
        }
        for (const auto& p : sim.take_pickup_events()) healed += p.kind == world::PickupKind::Health ? p.amount : 0;
        for (const auto& fx : sim.take_fx_events()) explosions += fx.kind == world::WorldFxKind::Explosion ? 1 : 0;
    }
    // The model code reports the end of an animation, and there are no models here.
    void end_animation(const world::NpcEntity& npc) {
        sim.notify_npc_script_finished(npc.id);
        listen();
    }
    void reload() {
        std::string saved;
        sim.serialize_state(saved);
        sim.load_from_world(mesh);
        sim.deserialize_state(saved);
    }
    [[nodiscard]] const world::NpcEntity& npc(std::size_t i = 0) const { return sim.npcs().at(i); }
    [[nodiscard]] std::vector<world::NpcEntity> living() const {
        std::vector<world::NpcEntity> out;
        for (const auto& n : sim.npcs()) {
            if (n.alive) out.push_back(n);
        }
        return out;
    }
};

// The test chamber with real collision, where every NPC is a solid box itself. The player starts at (0, -300, 36)
// on open floor and looks along +Y.
struct Chamber {
    runtime::Engine engine;

    explicit Chamber(std::initializer_list<formats::BspEntityData> entities, const std::string& start = "0 -300 36") {
        std::string ents = "{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"" +
                           start + "\"\n\"angle\" \"90\"\n}\n";
        for (const auto& e : entities) {
            ents += "{\n";
            for (const auto& [key, value] : e.kv) ents += "\"" + key + "\" \"" + value + "\"\n";
            ents += "}\n";
        }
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
        expect(engine.initialize(cfg).ok(), "campaign: headless engine starts");
        expect(engine.load_bsp_memory(bsp, {}, "campaign.bsp").ok(), "campaign: test map loads");
        engine.set_noclip(false);
    }

    void run(int frames) {
        for (int i = 0; i < frames; ++i) engine.step_player({}, 0.01f);
    }
    [[nodiscard]] world::WorldSimulation& sim() { return engine.world_sim(); }
    [[nodiscard]] Vec3 player() const { return engine.player().origin_goldsrc(); }
};

} // namespace campaign
