// Which animations the characters play, and how fast they walk.

#include "small_model.hpp"
#include "two_players.hpp"

#include "gsr/runtime/npc_animation.hpp"

using namespace gsr;

namespace {

struct Seq {
    std::string name;
    i32 activity = 0;
    f32 way = 0.0f; // Units that it covers in its one second
};

formats::Mdl10Model model_with(const std::vector<Seq>& sequences) {
    formats::Mdl10Model model;
    for (const auto& s : sequences) {
        formats::MdlSequence seq;
        seq.name = s.name;
        seq.activity = s.activity;
        seq.act_weight = 1;
        seq.fps = 30.0f;
        seq.num_frames = 31;
        seq.has_anim_data = true;
        seq.linear_movement_goldsrc = {s.way, 0.0f, 0.0f};
        model.sequences.push_back(seq);
    }
    return model;
}

world::NpcEntity npc_of(const std::string& classname, f32 attack_range) {
    world::NpcEntity npc;
    npc.id = 1;
    npc.classname = classname;
    npc.attack_range = attack_range;
    return npc;
}

// The name of the animation after some time
std::string plays(const formats::Mdl10Model& model, const world::NpcEntity& npc, runtime::NpcAnimation& now, f32 seconds = 0.0f) {
    runtime::step_npc_animation(now, model, npc, 0.0f);
    for (f32 t = 0.0f; t < seconds; t += 0.05f) runtime::step_npc_animation(now, model, npc, 0.05f);
    return model.sequences[static_cast<std::size_t>(now.sequence)].name;
}
std::string plays(const formats::Mdl10Model& model, const world::NpcEntity& npc) {
    runtime::NpcAnimation now;
    return plays(model, npc, now);
}

// In the order of the original models, where the first name that fits is often the wrong one.
void test_animation_by_mark() {
    const auto soldier = model_with({{"walk1", 3, 40.0f}, {"run", 4, 300.0f}, {"idle1", 1}, {"crouching_mp5", 28}, {"standing_mp5"},
                                     {"standing_shotgun"}, {"reload_mp5", 32}, {"frontkick", 30}, {"combatidle", 47}, {"crouching_wait"}, {"diesimple", 36}, {"repel_jump", 50}, {"repel_shoot", 5}});
    using Task = world::SoldierMind::Task;
    auto npc = npc_of("monster_human_grunt", 480.0f);
    npc.is_soldier = true;
    expect(plays(soldier, npc) == "idle1", "animations: a soldier waits");
    npc.enemy_id = world::kNpcEnemyPlayer;
    expect(plays(soldier, npc) == "combatidle", "animations: with an enemy around he holds his gun ready");
    npc.soldier.crouches = true;
    expect(plays(soldier, npc) == "crouching_wait", "animations: or ducks");
    npc.soldier.task = Task::Shoot;
    expect(plays(soldier, npc) == "crouching_mp5", "animations: he can shoot like that, too");
    npc.soldier.crouches = false;
    npc.soldier.task = Task::Reload;
    expect(plays(soldier, npc) == "reload_mp5", "animations: he reloads");
    npc.soldier.task = Task::Kick;
    expect(plays(soldier, npc) == "frontkick", "animations: he kicks");
    npc.state = world::NpcState::Attack;
    npc.soldier.task = Task::Shoot;
    expect(plays(soldier, npc) == "standing_mp5", "animations: a soldier stands while he shoots, and does not hang on a rope");
    npc.spawn_keys["weapons"] = "8";
    expect(plays(soldier, npc) == "standing_shotgun", "animations: and holds the gun that he has");
    npc.state = world::NpcState::Chase;
    npc.soldier.task = Task::Move;
    npc.moving = npc.running = true;
    expect(plays(soldier, npc) == "run", "animations: a soldier runs after his enemy");
    npc.running = false;
    expect(plays(soldier, npc) == "walk1", "animations: or walks");

    const auto slave = model_with({{"idle1", 1}, {"run1", 4}, {"jump"}, {"attack1", 30}, {"zapattack1", 28}});
    auto alien = npc_of("monster_alien_slave", 320.0f);
    alien.state = world::NpcState::Attack;
    expect(plays(slave, alien) == "zapattack1", "animations: an alien slave charges its lightning instead of jumping");
    alien.attack_range = 64.0f;
    expect(plays(slave, alien) == "attack1", "animations: and hits from close by");

    const auto pace = runtime::npc_pace_of(soldier);
    expect(std::abs(pace.walk - 40.0f) < 0.1f && std::abs(pace.run - 300.0f) < 0.1f, "animations: a model says how fast its feet go");
}

void test_death() {
    const auto model = model_with({{"idle1", 1}, {"diesimple", 36}, {"lying_on_back"}, {"lying_on_stomach"}, {"dead_sitting"}});
    auto npc = npc_of("monster_scientist", 64.0f);
    npc.alive = false;
    npc.anim_time = 50.0f;
    runtime::NpcAnimation now;
    expect(plays(model, npc, now) == "diesimple" && now.holds_end && now.time > 49.0f, "animations: the dead stay down, also after loading");
    auto body = npc_of("monster_scientist_dead", 64.0f);
    body.alive = false;
    expect(plays(model, body) == "lying_on_back", "animations: a dead body lies");
    body.spawn_keys["pose"] = "2";
    expect(plays(model, body) == "dead_sitting", "animations: in the pose that the map asks for");
}

void test_turret() {
    const auto model = model_with({{"idle_off"}, {"fire"}, {"spin"}, {"deploy"}, {"retire"}, {"die"}});
    auto npc = npc_of("monster_turret", 512.0f);
    npc.kind = world::NpcKind::Turret;
    runtime::NpcAnimation now;
    expect(plays(model, npc, now, 3.0f) == "idle_off", "animations: a turret without an enemy is folded");
    npc.enemy_id = world::kNpcEnemyPlayer;
    npc.state = world::NpcState::Attack;
    expect(plays(model, npc, now, 0.5f) == "deploy", "animations: it unfolds first");
    expect(plays(model, npc, now, 1.0f) == "fire", "animations: and then it shoots");
    npc.enemy_id = -1;
    npc.state = world::NpcState::Idle;
    expect(plays(model, npc, now, 0.5f) == "retire", "animations: without an enemy, it folds up again");
    expect(plays(model, npc, now, 1.0f) == "idle_off", "animations: and waits");
}

void test_pace() {
    const auto way_in_a_second = [](f32 walk, f32 run) {
        formats::BspWorldMesh mesh{};
        mesh.entities.push_back({"monster_zombie", {{"classname", "monster_zombie"}, {"origin", "0 0 0"}, {"angle", "0"}}});
        world::WorldSimulation sim;
        sim.load_from_world(mesh);
        sim.set_npc_pace(sim.npcs()[0].id, walk, run);
        const auto step = [&] { sim.step({500.0f, 0.0f, 36.0f}, {500.0f, 64.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, false, 0.01f); };
        for (int i = 0; i < 300 && sim.npcs()[0].enemy_id < 0; ++i) step(); // Until it has noticed the player
        for (int i = 0; i < 100; ++i) step();
        return sim.npcs()[0].origin_goldsrc.x;
    };
    const f32 own = way_in_a_second(50.0f, 200.0f);
    two_players::expect_that(own > 170.0f && own < 205.0f, "animations: who chases the player runs as fast as the model does, " + std::to_string(own));
    const f32 walks = way_in_a_second(50.0f, 0.0f);
    two_players::expect_that(walks > 42.0f && walks < 52.0f, "animations: who cannot run walks, " + std::to_string(walks));
}

// The same through the whole engine, which reads the pace from the file of the model.
void test_pace_of_a_loaded_model() {
    auto model = small_animated_model(); // Its only animation takes 0.1 seconds
    u32 sequence = 0;
    std::memcpy(&sequence, model.data() + 168, 4);
    write_le<i32>(model, sequence + 40, 3);     // It is for walking
    write_le<f32>(model, sequence + 76, 20.0f); // 20 units in 0.1 seconds
    two_players::Player player("pace");
    std::filesystem::create_directories(player.folder / "models");
    std::ofstream(player.folder / "models" / "zombie.mdl", std::ios::binary).write(reinterpret_cast<const char*>(model.data()), static_cast<std::streamsize>(model.size()));
    player.load(two_players::chamber_with({{"\"classname\" \"item_battery\"\n\"origin\" \"140 -220 16\"\n", "\"classname\" \"monster_zombie\"\n\"origin\" \"400 -280 4\"\n"}}));
    const auto& npcs = player.engine.world_sim().npcs();
    two_players::expect_that(npcs.size() == 1u && std::abs(npcs[0].walk_pace - 200.0f) < 1.0f,
        "animations: the engine tells a character how fast its model walks, " + std::to_string(npcs.empty() ? -1.0f : npcs[0].walk_pace));
}

// 27 bodies of the campaign hung in the air, and the scientists in the control room stood there on nothing.
void test_body_and_seat() {
    const auto bsp = two_players::chamber_with({{"\"classname\" \"item_battery\"\n\"origin\" \"140 -220 16\"\n", "\"classname\" \"monster_scientist_dead\"\n\"origin\" \"0 -280 40\"\n}\n"
        "{\n\"classname\" \"monster_sitting_scientist\"\n\"origin\" \"100 -280 40\"\n}\n"
        "{\n\"classname\" \"monster_barney_dead\"\n\"origin\" \"-128 -136 68\"\n"}}); // Above the crate that can break
    const auto map = formats::build_bsp30_world(bsp);
    expect(map.ok(), "animations: the map with a body loads");
    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.enable_gpu_validation = false;
    cfg.load_default_testchamber = false;
    expect(engine.initialize(cfg).ok() && engine.load_bsp_memory(bsp, {}, "body.bsp").ok(), "animations: and runs");
    const auto& npcs = engine.world_sim().npcs();
    expect(npcs.size() == 3u && std::abs(npcs[0].origin_goldsrc.z) < 1.0f, "animations: a dead body lies on the floor");
    expect(npcs.size() == 3u && std::abs(npcs[1].origin_goldsrc.z - 15.0f) < 1.0f, "animations: who sits is as high as the seat below");
    expect(npcs.size() == 3u && std::abs(npcs[2].origin_goldsrc.z - 48.0f) < 1.0f, "animations: a body on a crate does not fall through it");
    engine.shutdown();
}

} // namespace

void run_npc_animation_tests() {
    test_animation_by_mark();
    test_death();
    test_turret();
    test_pace();
    test_pace_of_a_loaded_model();
    test_body_and_seat();
}
