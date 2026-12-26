// How far bullets fly off the crosshair, and what the scopes do (#145). The numbers are those of the original games.

#include "test_harness.hpp"

#include "gsr/world/cs_spread.hpp"
#include "gsr/world/weapons.hpp"

namespace {

using namespace gsr;

bool near(f32 a, f32 b) { return std::abs(a - b) < 1e-5f; }

struct Stance {
    f32 speed = 0.0f;
    bool on_ground = true;
    bool crouching = false;
};

// A player with one gun in the hand, drawn and ready.
struct Shooter {
    world::ModArsenal guns;
    world::ModFireEvent shot{};
    std::string sound;

    explicit Shooter(std::string_view gun) {
        guns.configure(world::ModProfile::CounterStrike, world::build_cstrike_weapon_catalog());
        guns.reset_loadout(2u);
        expect(guns.give_weapon(gun, true), "#145: the gun exists");
        wait(1.0f);
    }
    bool step(bool fire, bool alt, Stance s = {}) {
        return guns.step(fire, false, alt, s.speed, s.on_ground, 0.01f, shot, sound, s.crouching);
    }
    void wait(f32 seconds) {
        for (f32 t = 0.0f; t < seconds; t += 0.01f) (void)step(false, false);
    }
    void press_alt() {
        (void)step(false, true);
        wait(0.1f);
    }
    f32 fire(Stance s = {}) {
        for (int i = 0; i < 400; ++i) {
            if (step(true, false, s)) return shot.spread;
            (void)step(false, false, s); // pistols and bolt guns only fire when the trigger is pulled again
        }
        expect(false, "#145: the gun fires");
        return -1.0f;
    }
};

f32 first_shot(std::string_view gun, Stance s = {}) { return Shooter(gun).fire(s); }

void test_first_shots() {
    struct Row { std::string_view gun; f32 stand, duck, run, air; };
    // Standing, ducked, running, in the air
    constexpr Row kRows[] = {
        {"weapon_ak47", 0.0055f, 0.0055f, 0.054f, 0.12f},   {"weapon_m4a1", 0.004f, 0.004f, 0.049f, 0.115f},
        {"weapon_aug", 0.004f, 0.004f, 0.049f, 0.115f},     {"weapon_sg552", 0.004f, 0.004f, 0.05f, 0.125f},
        {"weapon_famas", 0.014f, 0.014f, 0.054f, 0.1f},     {"weapon_galil", 0.0075f, 0.0075f, 0.054f, 0.1f},
        {"weapon_m249", 0.006f, 0.006f, 0.064f, 0.145f},    {"weapon_mp5navy", 0.0f, 0.0f, 0.0f, 0.0f},
        {"weapon_tmp", 0.006f, 0.006f, 0.006f, 0.05f},      {"weapon_p90", 0.009f, 0.009f, 0.023f, 0.06f},
        {"weapon_mac10", 0.0045f, 0.0045f, 0.0045f, 0.05625f}, {"weapon_ump45", 0.0f, 0.0f, 0.0f, 0.0f},
        {"weapon_deagle", 0.013f, 0.0115f, 0.025f, 0.15f},  {"weapon_usp", 0.008f, 0.0064f, 0.018f, 0.096f},
        {"weapon_glock18", 0.01f, 0.0075f, 0.0165f, 0.1f},  {"weapon_p228", 0.015f, 0.0075f, 0.0255f, 0.15f},
        {"weapon_fiveseven", 0.012f, 0.006f, 0.0204f, 0.12f}, {"weapon_elite", 0.012f, 0.0096f, 0.021f, 0.156f},
        {"weapon_m3", 0.0675f, 0.0675f, 0.0675f, 0.0675f},  {"weapon_xm1014", 0.0725f, 0.0725f, 0.0725f, 0.0725f},
        // Without the scope
        {"weapon_scout", 0.032f, 0.025f, 0.1f, 0.225f},     {"weapon_awp", 0.081f, 0.08f, 0.33f, 0.93f},
        {"weapon_g3sg1", 0.0016f, 0.0012f, 0.0035f, 0.0095f}, {"weapon_sg550", 0.026f, 0.0258f, 0.175f, 0.034f},
    };
    for (const Row& r : kRows) {
        const bool ok = near(first_shot(r.gun), r.stand) && near(first_shot(r.gun, {0.0f, true, true}), r.duck) &&
                        near(first_shot(r.gun, {220.0f, true, false}), r.run) && near(first_shot(r.gun, {0.0f, false, false}), r.air);
        if (!ok) std::cerr << r.gun << ": " << first_shot(r.gun) << ' ' << first_shot(r.gun, {0.0f, true, true}) << ' '
                           << first_shot(r.gun, {220.0f, true, false}) << ' ' << first_shot(r.gun, {0.0f, false, false}) << '\n';
        expect(ok, "#145: the first shot of every gun is as accurate as in the original");
    }
    expect(near(first_shot("weapon_awp", {60.0f, true, false}), 0.18f), "#145: slow steps already disturb the AWP");
    expect(near(first_shot("weapon_ak47", {100.0f, true, false}), 0.0055f), "#145: a rifle does not mind walking slowly");
    for (const auto& def : world::build_cstrike_weapon_catalog()) {
        const bool gun = !def.melee && !def.is_grenade && !def.is_c4 && def.classname != "weapon_shield";
        expect(gun == (def.spread_rule != nullptr), "#145: every gun has its original spread");
    }
}

void test_scopes() {
    Shooter scout("weapon_scout");
    scout.press_alt();
    expect(scout.guns.zoom_fov() == 40.0f && near(scout.fire(), 0.007f), "#145: a scoped Scout hits what it aims at");
    Shooter awp("weapon_awp");
    awp.press_alt();
    awp.press_alt();
    expect(awp.guns.zoom_fov() == 10.0f && near(awp.fire(), 0.001f), "#145: the second zoom of the AWP");
    expect(near(awp.fire(), 0.081f), "#145: the bolt takes the scope away");

    // The renderers used to stop at 50 degrees, so both zooms looked the same
    expect(rhi::drawn_fov_degrees(40.0f) == 40.0f && rhi::drawn_fov_degrees(15.0f) == 15.0f && rhi::drawn_fov_degrees(10.0f) == 10.0f,
           "#145: every zoom is drawn as it is");
    expect(rhi::drawn_fov_degrees(0.0f) > 1.0f && rhi::drawn_fov_degrees(500.0f) == 130.0f, "#145: other values are limited");

    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    cfg.load_default_testchamber = true;
    expect(static_cast<bool>(engine.initialize(cfg)), "#145: engine starts");
    expect(engine.look_scale() == 1.0f, "#145: normal mouse speed without a scope");
    engine.console().set_cvar("default_fov", "120");
    expect(engine.weapons().give_weapon(world::WeaponId::Crossbow, 5), "#145: give the crossbow");
    engine.weapons().select_weapon(world::WeaponId::Crossbow);
    physics::MoveCommand cmd{};
    for (int i = 0; i < 100; ++i) engine.step_player(cmd, 0.01f);
    cmd.alt_fire = true;
    engine.step_player(cmd, 0.01f);
    expect(engine.active_zoom_fov() == 20.0f && near(engine.look_scale(), 20.0f / 120.0f * 1.2f),
           "#145: the mouse is slower while zoomed in");
    engine.shutdown();
}

void test_sprays_and_pauses() {
    Shooter ak("weapon_ak47");
    f32 last = ak.fire();
    for (int shot = 1; shot <= 5; ++shot) {
        const f32 now = ak.fire();
        expect(near(now, 0.0275f * (static_cast<f32>(shot * shot * shot) / 200.0f + 0.35f)), "#145: a spray opens like in the original");
        expect(now > last, "#145: every shot of a spray is less accurate");
        last = now;
    }
    while (ak.guns.active_slot_state()->clip > 5) last = ak.fire();
    expect(near(last, 0.0275f * 1.25f), "#145: a spray has a limit");
    ak.wait(0.3f);
    Shooter early = ak;
    expect(early.fire() > 0.03f, "#145: a short pause does not help");
    ak.wait(0.6f);
    expect(near(ak.fire(), 0.0055f), "#145: a long pause makes the gun accurate again");

    Shooter deagle("weapon_deagle");
    const f32 slow = deagle.fire();
    deagle.wait(0.01f);
    const f32 fast = deagle.fire(); // 0.23 s after the first shot
    deagle.wait(1.5f);
    expect(fast > slow * 1.3f && near(deagle.fire(), slow), "#145: fast shots with a pistol cost accuracy, a pause brings it back");
}

void test_silencer_and_burst() {
    Shooter usp("weapon_usp");
    usp.press_alt();
    usp.wait(4.0f);
    expect(usp.guns.is_silenced() && near(usp.fire(), 0.15f * 0.08f), "#145: the silencer costs a USP some accuracy");
    Shooter glock("weapon_glock18");
    glock.press_alt();
    expect(glock.guns.is_burst_mode() && near(glock.fire(), 0.03f), "#145: a Glock burst spreads more");
    Shooter famas("weapon_famas");
    famas.press_alt();
    expect(famas.guns.is_burst_mode() && near(famas.fire(), 0.004f), "#145: a FAMAS burst starts accurate");
}

void test_other_mods_and_half_life() {
    // A gun without original numbers: its own kick must not count for the shot that causes it
    world::DynamicWeaponDef def{};
    def.classname = "weapon_modgun";
    def.recoil_kick = 0.1f;
    world::ModArsenal guns;
    guns.configure(world::ModProfile::GenericGoldSrc, {def});
    guns.reset_loadout();
    world::ModFireEvent shot{};
    std::string sound;
    for (int i = 0; i < 50; ++i) (void)guns.step(false, false, false, 0.0f, true, 0.02f, shot, sound);
    expect(guns.step(true, false, false, 0.0f, true, 0.01f, shot, sound) && near(shot.spread, def.base_spread),
           "#145: the first shot of a mod gun only has its base spread");

    expect(world::weapon_spec(world::WeaponId::Handgun9mm).spread == 0.01f && world::weapon_spec(world::WeaponId::Magnum357).spread == 0.00873f &&
           world::weapon_spec(world::WeaponId::Mp5).spread == 0.02618f && world::weapon_spec(world::WeaponId::Shotgun).spread == 0.08716f,
           "#145: Half-Life guns have the spread of the public SDK");
}

void test_bullets_go_near_the_middle() {
    u32 rng = 0x5A17C319u;
    f64 square = 0.0, product = 0.0;
    int inner = 0;
    f32 widest = 0.0f;
    constexpr int kBullets = 20000;
    for (int i = 0; i < kBullets; ++i) {
        const Vec2 o = world::next_bullet_offset(rng);
        square += static_cast<f64>(o.x) * o.x + static_cast<f64>(o.y) * o.y;
        product += static_cast<f64>(o.x) * o.y;
        inner += std::abs(o.x) < 0.5f ? 1 : 0;
        widest = std::max({widest, std::abs(o.x), std::abs(o.y)});
    }
    // The sum of two even random numbers: 1/6 variance and three quarters in the inner half. One even number has 1/3 and one half.
    expect(std::abs(square / (2.0 * kBullets) - 1.0 / 6.0) < 0.01 && std::abs(inner / static_cast<f64>(kBullets) - 0.75) < 0.02,
           "#145: most bullets go near the middle");
    expect(widest <= 1.0f && widest > 0.95f && std::abs(product / kBullets) < 0.01, "#145: the whole cone is used, both ways independently");
}

} // namespace

void run_weapon_spread_tests() {
    test_first_shots();
    test_scopes();
    test_sprays_and_pauses();
    test_silencer_and_burst();
    test_other_mods_and_half_life();
    test_bullets_go_near_the_middle();
}
