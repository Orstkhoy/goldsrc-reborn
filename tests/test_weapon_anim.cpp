#include "test_harness.hpp"

#include "gsr/world/mod_weapons.hpp"
#include "gsr/world/weapon_anim.hpp"
#include "gsr/world/weapons.hpp"

#include <functional>
#include <initializer_list>
#include <set>

namespace {

using namespace gsr;
using world::ModAnimState;
using world::ViewmodelAnimInput;

constexpr f32 kDt = 0.02f;

// Synthetic rig: 1-second sequences at 30 fps with the names used by the original viewmodels
formats::Mdl10Model make_rig(std::initializer_list<const char*> names) {
    formats::Mdl10Model m;
    for (const char* n : names) {
        formats::MdlSequence sq;
        sq.name = n;
        sq.fps = 30.0f;
        sq.num_frames = 31u;
        sq.looping = false;
        m.sequences.push_back(std::move(sq));
    }
    return m;
}

std::string pick(const formats::Mdl10Model& m, const ViewmodelAnimInput& in) {
    const i32 seq = world::select_viewmodel_sequence(m, in);
    return (seq >= 0) ? m.sequences[static_cast<std::size_t>(seq)].name : std::string("-");
}

ViewmodelAnimInput action(const char* cls, ModAnimState st, int clip = 10, u32 n = 0u) {
    ViewmodelAnimInput in{};
    in.classname = cls;
    in.state = st;
    in.attack_serial = n;
    in.uses_clip = true;
    in.clip = clip;
    return in;
}

void test_sequence_selection() {
    const auto usp = make_rig({"idle", "shoot1", "shoot2", "shootlast", "reload", "draw", "add_silencer",
                               "idle_unsil", "shoot1_unsil", "shoot2_unsil", "shootlast_unsil",
                               "reload_unsil", "draw_unsil", "detach_silencer"});
    auto in = action("weapon_usp", ModAnimState::Attack, 5, 1u);
    expect(pick(usp, in) == "shoot2_unsil", "guns: unsilenced USP uses the _unsil shots");
    in.clip = 0;
    expect(pick(usp, in) == "shootlast_unsil", "guns: last USP round locks the slide back");
    in.silenced = true;
    expect(pick(usp, in) == "shootlast", "guns: silenced USP keeps the silencer on for its last round");
    in.state = ModAnimState::Draw;
    expect(pick(usp, in) == "draw", "guns: silenced USP is drawn with its silencer");

    const auto nade = make_rig({"idle", "pullpin", "throw", "deploy"});
    expect(pick(nade, action("weapon_hegrenade", ModAnimState::PinPull)) == "pullpin", "guns: grenade pulls its pin");
    expect(pick(nade, action("weapon_hegrenade", ModAnimState::Throw)) == "throw", "guns: grenade is thrown");
    expect(pick(nade, action("weapon_hegrenade", ModAnimState::Draw)) == "deploy", "guns: grenade deploys");

    const auto elite = make_rig({"idle", "idle_leftempty", "shoot_left1", "shoot_leftlast",
                                 "shoot_right1", "shoot_rightlast", "reload", "draw"});
    expect(pick(elite, action("weapon_elite", ModAnimState::Attack, 29)) == "shoot_left1" &&
           pick(elite, action("weapon_elite", ModAnimState::Attack, 28)) == "shoot_right1",
           "guns: Dual Elites fire left and right in turn");
    expect(pick(elite, action("weapon_elite", ModAnimState::Attack, 1)) == "shoot_leftlast" &&
           pick(elite, action("weapon_elite", ModAnimState::Attack, 0)) == "shoot_rightlast",
           "guns: each Elite has its own last shot");

    const auto m3 = make_rig({"idle", "shoot1", "shoot2", "insert", "after_reload", "start_reload", "draw"});
    expect(pick(m3, action("weapon_m3", ModAnimState::ReloadStart)) == "start_reload" &&
           pick(m3, action("weapon_m3", ModAnimState::ReloadInsert)) == "insert" &&
           pick(m3, action("weapon_m3", ModAnimState::ReloadFinish)) == "after_reload",
           "guns: M3 opens, loads shells and pumps");

    const auto spas = make_rig({"sm_idle", "shoot", "shoot_big", "reload", "pump", "start_reload", "draw"});
    expect(pick(spas, action("weapon_shotgun", ModAnimState::Attack, 4, 1u)) == "shoot" &&
           pick(spas, action("weapon_shotgun", ModAnimState::AttackAlt, 4, 1u)) == "shoot_big" &&
           pick(spas, action("weapon_shotgun", ModAnimState::ReloadFinish, 8)) == "pump",
           "guns: SPAS-12 double shot and pump use their own sequences");

    const auto snark = make_rig({"idle1", "fidgetfit", "fidgetnip", "down", "up", "throw"});
    expect(pick(snark, action("weapon_snark", ModAnimState::Draw)) == "up" &&
           pick(snark, action("weapon_snark", ModAnimState::Throw)) == "throw",
           "guns: snarks come up and are thrown, not fidgeted");

    const auto bar = make_rig({"idle1", "draw", "attack1", "attack1miss", "attack2", "attack2hit", "attack3", "attack3hit"});
    auto swing = action("weapon_crowbar", ModAnimState::Attack, 0, 1u);
    swing.uses_clip = false;
    expect(pick(bar, swing) == "attack2", "guns: crowbar miss");
    swing.melee_hit = true;
    expect(pick(bar, swing) == "attack2hit", "guns: crowbar hit");

    const auto gauss = make_rig({"idle", "spinup", "spin", "fire", "fire2"});
    auto charge = action("weapon_gauss", ModAnimState::Charge);
    expect(pick(gauss, charge) == "spinup", "guns: Tau Cannon spins up");
    charge.time_s = 1.5f;
    expect(pick(gauss, charge) == "spin", "guns: Tau Cannon keeps spinning");
}

void test_animator_finishes_one_shots() {
    auto rig = make_rig({"idle", "draw", "reload"});
    rig.sequences[2].events.push_back({12, 5004, "weapons/clipout1.wav"});
    expect(world::viewmodel_action_has_sound(rig, action("weapon_ak47", ModAnimState::Reload)) &&
           !world::viewmodel_action_has_sound(rig, action("weapon_ak47", ModAnimState::Draw)),
           "guns: only sequences with 5004 events replace the scripted sound");

    world::ViewmodelAnimator anim;
    auto in = action("weapon_ak47", ModAnimState::Draw);
    in.serial = 1u;
    in.time_s = 0.36f;
    auto fr = anim.update(rig, in);
    expect(fr.restarted && fr.sequence == 1u, "guns: draw starts");
    in.state = ModAnimState::Idle; // The gun is ready long before the 1-second draw is over
    in.serial = 2u;
    in.time_s = 0.30f;
    fr = anim.update(rig, in);
    expect(fr.sequence == 1u && std::abs(fr.time_s - 0.66f) < 1e-3f, "guns: draw plays to its end");
    in.time_s = 0.70f;
    fr = anim.update(rig, in);
    expect(fr.sequence == 0u && fr.time_s < 1e-3f, "guns: idle starts from its first frame after the draw");
}

void test_cs_arsenal() {
    using world::ModArsenal;
    ModArsenal a;
    a.configure(world::ModProfile::CounterStrike, world::build_cstrike_weapon_catalog());
    a.reset_loadout(1u);
    world::ModFireEvent ev{};
    std::string aux;
    auto run = [&](f32 seconds, bool fire = false, bool reload = false, bool alt = false) {
        for (f32 t = 0.0f; t < seconds; t += kDt) (void)a.step(fire, reload, alt, 0.0f, true, kDt, ev, aux);
    };

    // Every CS 1.6 weapon is there, with its own view, world and player model
    std::set<std::string> view_models;
    for (const auto& d : a.catalog()) {
        view_models.insert(d.viewmodel_path);
        expect(!d.viewmodel_path.empty() && !d.worldmodel_path.empty() && !d.playermodel_path.empty() &&
               !d.fire_sound.empty(), ("guns: " + d.classname + " has all three models and a fire sound").c_str());
    }
    expect(a.catalog().size() == 30u && view_models.size() == 30u, "guns: 30 distinct CS 1.6 weapons");

    // Grenade: pin, throw, then the best gun rather than the C4
    (void)a.give_weapon("weapon_c4", false);
    (void)a.give_weapon("weapon_ak47", false);
    (void)a.give_weapon("weapon_hegrenade", true);
    run(0.6f);
    run(0.1f, true);
    expect(a.anim_state() == ModAnimState::PinPull, "guns: holding fire pulls the pin");
    expect(a.step(false, false, false, 0.0f, true, kDt, ev, aux) && a.anim_state() == ModAnimState::Throw,
           "guns: releasing fire throws");
    expect(ev.fire_sound.find("fireinhole") != std::string::npos, "guns: throwing calls out, the pin is not heard twice");
    run(0.4f);
    expect(a.active_def()->classname == "weapon_hegrenade", "guns: the throw is still on screen after 0.4 s");
    run(0.5f);
    expect(a.active_def()->classname == "weapon_ak47", "guns: the primary comes up after the last grenade");
    (void)a.select_slot(4u);
    expect(a.active_def()->classname == "weapon_ak47", "guns: a thrown grenade is gone");

    // Two flashbangs: the second is taken out after the first
    (void)a.give_weapon_with_ammo("weapon_flashbang", 0, 2, true);
    run(0.6f);
    run(0.1f, true);
    run(0.8f);
    expect(a.active_def()->classname == "weapon_flashbang" && a.anim_state() == ModAnimState::Draw,
           "guns: the second flashbang is drawn");

    // M3 loads one shell at a time, and a shot interrupts it
    (void)a.give_weapon_with_ammo("weapon_m3", 2, 32, true);
    run(0.6f);
    run(kDt, false, true);
    expect(a.anim_state() == ModAnimState::ReloadStart && a.active_slot_state()->clip == 2, "guns: M3 opens first");
    run(1.1f);
    expect(a.active_slot_state()->clip == 3 && a.active_slot_state()->reserve == 31, "guns: M3 loads single shells");
    expect(a.step(true, false, false, 0.0f, true, kDt, ev, aux) && !a.is_reloading(),
           "guns: M3 can fire in the middle of a reload");
    run(1.0f);
    run(kDt, false, true);
    run(4.6f);
    expect(a.active_slot_state()->clip == 8 && !a.is_reloading(), "guns: M3 fills up");

    // Empty clicks differ between pistols and rifles
    (void)a.give_weapon_with_ammo("weapon_ak47", 0, 0, true);
    run(0.6f);
    run(kDt, true);
    expect(aux == "sound/weapons/dryfire_rifle.wav", "guns: empty rifle click");
    (void)a.select_slot(3u);
    run(kDt);
    expect(aux == "sound/weapons/knife_deploy1.wav", "guns: the knife is heard when drawn");

    // C4 keypad
    (void)a.select_slot(5u);
    a.set_planting(true);
    const u32 plant_serial = a.anim_serial();
    a.set_planting(true);
    expect(a.anim_state() == ModAnimState::Plant && a.anim_serial() == plant_serial, "guns: planting starts once");
    a.set_planting(false);
    expect(a.anim_state() == ModAnimState::Idle, "guns: letting go stops the keypad");

    // An online loadout update must not redraw the gun in hand
    (void)a.give_weapon_with_ammo("weapon_ak47", 30, 90, true);
    run(1.0f);
    const u32 serial = a.anim_serial();
    a.sync_loadout({{"weapon_knife", 0, 0, false, false}, {"weapon_ak47", 29, 90, false, false}}, "weapon_ak47");
    expect(a.anim_serial() == serial && a.active_slot_state()->clip == 29, "guns: sync keeps the gun in hand");
    expect(!a.select_slot(5u), "guns: sync removes what the server does not list");
    a.sync_loadout({{"weapon_knife", 0, 0, false, false}, {"weapon_ak47", 29, 90, false, false},
                    {"weapon_deagle", 7, 35, false, false}}, "weapon_deagle");
    expect(a.active_def()->classname == "weapon_deagle", "guns: sync draws a gun that was just bought");

    const auto found = world::discover_mod_weapons(world::ModProfile::CounterStrike,
        {"models/v_knife.mdl", "models/v_knife_r.mdl", "models/v_ak47.mdl"}, {}, {});
    expect(found.size() == 2u, "guns: v_knife_r is not an extra weapon");
}

void test_hl1_arsenal() {
    using world::WeaponId;
    world::WeaponArsenal a;
    world::WeaponFireEvent ev{};
    std::string aux;
    std::set<std::string> heard;
    auto run = [&](f32 seconds, bool fire = false, bool reload = false, bool alt = false) {
        for (f32 t = 0.0f; t < seconds; t += kDt) {
            (void)a.step(fire, reload, 0.0f, true, kDt, ev, aux, alt);
            if (!aux.empty()) heard.insert(aux);
        }
    };

    a.select_weapon(WeaponId::Shotgun);
    a.set_slot_state(WeaponId::Shotgun, true, 5, 20);
    run(0.6f);
    run(kDt, true);
    expect(a.anim_state() == ModAnimState::Attack && a.slot(WeaponId::Shotgun).clip == 4, "guns: SPAS-12 fires");
    run(0.9f);
    expect(heard.count("weapons/scock1.wav") == 1u, "guns: SPAS-12 pump is heard after the shot");
    run(kDt, false, true);
    run(1.2f);
    expect(a.slot(WeaponId::Shotgun).clip == 5 && a.is_reloading(), "guns: SPAS-12 loads single shells");
    run(3.0f);
    expect(a.slot(WeaponId::Shotgun).clip == 8 && a.slot(WeaponId::Shotgun).reserve == 16, "guns: SPAS-12 fills up");

    a.select_weapon(WeaponId::HandGrenade);
    a.set_slot_state(WeaponId::HandGrenade, true, 0, 2);
    run(0.6f);
    run(0.6f, true);
    expect(a.anim_state() == ModAnimState::PinPull, "guns: HL1 grenade pulls its pin");
    run(kDt);
    expect(a.anim_state() == ModAnimState::Throw, "guns: HL1 grenade is thrown");
    run(0.7f);
    expect(a.active_weapon() == WeaponId::HandGrenade && a.anim_state() == ModAnimState::Draw,
           "guns: the next HL1 grenade is drawn");
    run(1.0f);
    run(0.6f, true);
    run(0.8f);
    expect(a.active_weapon() == WeaponId::Mp5 && !a.slot(WeaponId::HandGrenade).owned,
           "guns: another weapon comes up after the last HL1 grenade");

    a.select_weapon(WeaponId::Satchel);
    run(0.6f);
    run(kDt, true);
    expect(a.satchel_radio_out() && a.anim_state() == ModAnimState::Draw, "guns: the satchel radio comes up");
    run(1.0f);
    run(kDt, true);
    expect(ev.detonate_satchels || a.active_satchels() == 0, "guns: the radio detonates");
    expect(a.satchel_radio_out(), "guns: the radio stays up while its button is pressed");
    run(0.7f);
    expect(!a.satchel_radio_out(), "guns: the next satchel is taken out");

    a.select_weapon(WeaponId::Egon);
    run(0.6f);
    run(kDt, true);
    const u32 beam = a.anim_serial();
    run(0.5f, true);
    expect(a.anim_serial() == beam, "guns: the Gluon Gun beam does not restart its animation");

    a.select_weapon(WeaponId::Gauss);
    run(0.6f);
    run(0.3f, false, false, true);
    expect(a.anim_state() == ModAnimState::Charge, "guns: the Tau Cannon shows its charge");
}

void test_player_poses() {
    auto pose = [](const char* cls) {
        const i32 i = world::player_pose_index(cls);
        return (i >= 0) ? std::string(world::kPlayerPoses[static_cast<std::size_t>(i)]) : std::string("-");
    };
    expect(pose("weapon_flashbang") == "grenade" && pose("weapon_c4") == "c4", "guns: grenades are not held like the C4");
    expect(pose("weapon_elite") == "dualpistols" && pose("weapon_mac10") == "onehanded" &&
           pose("weapon_ak47") == "ak47" && pose("weapon_m4a1") == "rifle", "guns: CS weapons use their own poses");
    for (const auto& d : world::build_cstrike_weapon_catalog()) {
        if (d.classname == "weapon_shield") continue; // Uses separate shield poses
        expect(world::player_pose_index(d.classname) >= 0, ("guns: " + d.classname + " has a third-person pose").c_str());
    }
    for (u32 i = 0; i < static_cast<u32>(world::WeaponId::Count); ++i) {
        const char* cls = world::weapon_spec(static_cast<world::WeaponId>(i)).classname;
        expect(world::player_pose_index(cls) >= 0, (std::string("guns: ") + cls + " has a third-person pose").c_str());
    }
    expect(pose("weapon_customlaser") == "-", "guns: mod weapons fall back to the closest grip");
}

void test_tripmine_world_model() {
    // Body parts as in v_tripmine: hands on / off, then the mine in hand / on a wall
    auto m = make_rig({"idle1", "world", "ground"});
    formats::Mdl10Model other = m;
    expect(!world::make_tripmine_world_model(other, "world"), "guns: models without the mine body stay as they are");
    m.bones.emplace_back();
    m.bones[0].parent = -1;
    m.skinned_verts.emplace_back();
    m.vertices.emplace_back();
    for (u32 part = 0; part < 2u; ++part) {
        formats::MdlBodypart bp;
        bp.base = (part == 0u) ? 1 : 2;
        for (u32 sub = 0; sub < 2u; ++sub) {
            formats::MdlMeshBatch b{};
            b.first_index = part * 6u + sub * 3u;
            b.index_count = 3u;
            formats::MdlSubmodelBatchSpan span{};
            span.first_batch = static_cast<u32>(m.all_submodel_batches.size());
            span.batch_count = 1u;
            bp.submodels.push_back(span);
            m.all_submodel_batches.push_back(b);
        }
        m.bodyparts.push_back(std::move(bp));
    }
    expect(world::make_tripmine_world_model(m, "world") && m.batches.size() == 2u &&
           m.batches[0].first_index == 3u && m.batches[1].first_index == 9u,
           "guns: a placed tripmine shows the wall mine without the hands");
    expect(!world::make_tripmine_world_model(m, "missing"), "guns: unknown tripmine sequence is refused");
}

void test_sound_variants() {
    std::set<std::string> ak;
    for (u32 i = 0; i < 4u; ++i) ak.insert(world::pick_weapon_sound_variant("sound/weapons/ak47-1.wav", i));
    expect(ak == std::set<std::string>{"sound/weapons/ak47-1.wav", "sound/weapons/ak47-2.wav"},
           "guns: AK-47 alternates between its two recordings");
    expect(world::pick_weapon_sound_variant("weapons/knife_hitwall1.wav", 1u) == "weapons/knife_hitwall1.wav" &&
           world::pick_weapon_sound_variant("weapons/usp_unsil-1.wav", 1u) == "weapons/usp_unsil-1.wav" &&
           world::pick_weapon_sound_variant("weapons/awp1.wav", 1u) == "weapons/awp1.wav",
           "guns: sounds with one recording stay as they are");
}

} // namespace

void run_weapon_anim_tests() {
    test_sequence_selection();
    test_animator_finishes_one_shots();
    test_cs_arsenal();
    test_hl1_arsenal();
    test_player_poses();
    test_tripmine_world_model();
    test_sound_variants();
}
