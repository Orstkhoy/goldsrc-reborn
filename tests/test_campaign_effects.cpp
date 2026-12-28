// Bubbles, particles around a portal, blood, and soda machines.

#include "campaign_sim.hpp"

using namespace gsr;
using namespace campaign;

namespace {

using world::WorldFxKind;

// Runs for a while and collects what there is to see
std::vector<world::WorldFxEvent> watch(Sim& s, f32 seconds) {
    std::vector<world::WorldFxEvent> seen;
    for (int i = 0; i < static_cast<int>(std::lround(seconds / kDt)); ++i) {
        s.sim.step(s.player, physics::BspCollisionWorld::goldsrc_to_yup(s.player), {0.0f, 0.0f, 1.0f}, false, kDt);
        const auto fx = s.sim.take_fx_events();
        seen.insert(seen.end(), fx.begin(), fx.end());
    }
    return seen;
}

void test_bubbles() {
    const auto pool = [](const std::string& flags) {
        Sim s({entity("env_bubbles", {{"model", "*1"}, {"targetname", "air"}, {"density", "5"}, {"frequency", "3"}, {"spawnflags", flags}})});
        s.player = {200.0f, 0.0f, 36.0f};
        return s;
    };
    Sim on = pool("0");
    const auto seen = watch(on, 5.0f);
    expect(seen.size() >= 4 && seen.size() <= 6, "bubbles: frequency says how often they come");
    expect(!seen.empty() && seen.front().kind == WorldFxKind::Bubbles && seen.front().magnitude == 5.0f, "bubbles: density says how many");
    const Vec3 lo = physics::BspCollisionWorld::yup_to_goldsrc(seen.front().position_yup);
    const Vec3 hi = physics::BspCollisionWorld::yup_to_goldsrc(seen.front().end_position_yup);
    expect(std::abs(lo.y + 256.0f) < 1.0f && std::abs(hi.z - 128.0f) < 1.0f, "bubbles: they come up inside their volume");
    on.sim.fire_target("air");
    (void)on.sim.take_fx_events();
    expect(watch(on, 3.0f).empty(), "bubbles: a trigger stops them");
    on.sim.fire_target("air");
    expect(!watch(on, 3.0f).empty(), "bubbles: and starts them again");
    Sim off = pool("1");
    expect(watch(off, 3.0f).empty(), "bubbles: with flag 1 they wait for a trigger");
    Sim far = pool("0");
    far.player = {9000.0f, 0.0f, 36.0f};
    expect(watch(far, 3.0f).empty(), "bubbles: far away there are none");
}

void test_funnel_and_blood() {
    Sim s({entity("env_funnel", {{"targetname", "portal"}, {"origin", "0 0 100"}, {"spawnflags", "1"}}),
           entity("env_blood", {{"targetname", "ouch"}, {"origin", "0 0 100"}, {"amount", "2000"}, {"color", "1"}, {"spawnflags", "13"}})});
    expect(watch(s, 1.0f).empty(), "funnel: it waits for its trigger");
    s.sim.fire_target("portal");
    auto seen = s.sim.take_fx_events();
    expect(seen.size() == 1 && seen[0].kind == WorldFxKind::Funnel && (seen[0].spawnflags & 1) != 0, "funnel: then there are particles");
    s.sim.fire_target("portal");
    expect(s.sim.take_fx_events().empty(), "funnel: only once");
    for (int i = 0; i < 2; ++i) {
        s.sim.fire_target("ouch");
        seen = s.sim.take_fx_events();
        expect(seen.size() == 1 && seen[0].kind == WorldFxKind::Debris && seen[0].color_g > 100 && seen[0].magnitude == 32.0f, "blood: an alien's is yellow, every time");
    }
}

void test_particles() {
    Chamber c({entity("env_funnel", {{"targetname", "portal"}, {"origin", "0 0 100"}})});
    c.sim().fire_target("portal");
    c.run(2);
    expect(c.engine.active_spark_count() == 96, "funnel: the engine shows its particles");
    c.run(250);
    expect(c.engine.active_spark_count() == 0, "funnel: and they do not stay");
}

void test_soda_machine() {
    Sim s({entity("env_beverage", {{"targetname", "soda"}, {"origin", "0 0 40"}, {"health", "2"}})});
    s.player = {0.0f, 20.0f, 36.0f};
    s.run(2.0f);
    expect(s.healed == 0 && s.sim.pickup_count() == 0, "soda: nothing comes before somebody presses the button");
    s.fire("soda");
    s.fire("soda");
    expect(s.sim.pickup_count() == 1, "soda: one can, also after two presses");
    s.run(0.5f);
    expect(s.healed == 0, "soda: it lies there for a moment");
    s.run(1.0f);
    expect(s.healed == 1, "soda: it is good for one point of health");
    s.run(1.0f);
    expect(s.healed == 1, "soda: and only once");
    s.fire("soda");
    s.run(2.0f);
    expect(s.healed == 2, "soda: the next can");
    s.fire("soda");
    s.run(2.0f);
    expect(s.healed == 2, "soda: then the machine is empty");
}

} // namespace

void run_campaign_effect_tests() {
    test_bubbles();
    test_funnel_and_blood();
    test_particles();
    test_soda_machine();
}
