// What a player sees of the others on a server: where they look, what they shoot, and that they bleed.

#include "two_players.hpp"

using namespace gsr;
using two_players::Game;
using two_players::Player;

namespace {

const net::RemotePlayerRenderState* see(std::vector<net::RemotePlayerRenderState>& seen, Player& by, Player& who) {
    seen = by.engine.other_players();
    for (const auto& p : seen) {
        if (p.slot == who.engine.net_client().local_slot()) return &p;
    }
    return nullptr;
}

// The view of a player who looks from one place to another
void look_at(Player& who, Vec3 target) {
    const Vec3 d = math::sub(target, who.at());
    who.keys.yaw = std::atan2(d.x, d.y); // 0 looks along +y
    who.keys.pitch = 0.0f;
}

void test_direction_of_the_model() {
    Game game("look", two_players::chamber_with({two_players::kTwoStarts}));
    for (const f32 degrees : {0.0f, 50.0f, 200.0f}) {
        game.guest.keys.yaw = degrees * math::kPi / 180.0f;
        game.guest.keys.forward = 0.0f;
        game.run(0.4f);
        const Vec3 from = game.guest.at();
        game.guest.keys.forward = 1.0f; // Walking shows where this view goes on the map
        game.run(0.25f);
        Vec3 way = math::sub(game.guest.at(), from);
        way.z = 0.0f; // There are stairs
        std::vector<net::RemotePlayerRenderState> seen;
        const auto* model = see(seen, game.host, game.guest);
        expect(model != nullptr && math::length(way) > 20.0f, "others: the guest walks");
        if (model == nullptr) return;
        const f32 along = (std::cos(model->model_yaw()) * way.x + std::sin(model->model_yaw()) * way.y) / math::length(way);
        two_players::expect_that(along > 0.99f, "others: a model looks where its player looks, " + std::to_string(along));
    }
}

void fire(Game& game, Player& who, world::WeaponId weapon, f32 seconds) {
    who.engine.select_weapon(weapon);
    game.run(1.2f);
    who.keys.fire = true;
    game.run(seconds);
    who.keys.fire = false;
}

void test_shots_of_others() {
    Game game("shots", two_players::chamber_with({two_players::kTwoStarts}));
    game.host.engine.execute_command("impulse 101");
    look_at(game.host, {game.host.at().x, -512.0f, 0.0f}); // To the wall, where nobody is
    game.run(0.3f);

    std::size_t most = 0;
    const auto count_beams = [&] { most = std::max(most, game.guest.engine.effects().beams); };
    game.host.engine.select_weapon(world::WeaponId::Gauss);
    game.run(1.2f);
    game.host.keys.fire = true;
    game.run(0.15f, count_beams);
    game.host.keys.fire = false;
    game.run(0.1f, count_beams);
    expect(most > 0, "others: the beam of their Tau cannon is there");

    most = 0;
    game.run(0.5f);
    game.host.engine.select_weapon(world::WeaponId::Mp5);
    game.run(1.2f);
    game.host.keys.fire = true;
    game.run(0.3f, count_beams);
    game.host.keys.fire = false;
    expect(most > 0, "others: their bullets leave a streak");

    // A rocket: the watcher, the shooter and the server see it at the same place, and it ends at the same moment
    game.run(0.5f);
    fire(game, game.host, world::WeaponId::Rpg, 0.05f);
    f32 apart = 0.0f, flown = 0.0f;
    Vec3 first{};
    bool was_there = false;
    int own_end = -1, seen_end = -1, frame = 0;
    game.run(1.5f, [&] {
        ++frame;
        const auto own = game.host.engine.effects().flying_goldsrc, seen = game.guest.engine.effects().flying_goldsrc;
        if (!own.empty() && !seen.empty()) {
            if (!was_there) first = seen[0];
            was_there = true;
            apart = std::max(apart, math::length(math::sub(own[0], seen[0])));
            flown = std::max(flown, math::length(math::sub(seen[0], first)));
        }
        if (own.empty() && was_there && own_end < 0) own_end = frame;
        if (seen.empty() && was_there && seen_end < 0) seen_end = frame;
    });
    expect(was_there && flown > 100.0f, "others: their rocket flies");
    two_players::expect_that(apart < 90.0f, "others: at the place where the shooter sees it, " + std::to_string(apart) + " units apart at most");
    two_players::expect_that(std::abs(own_end - seen_end) <= 12, "others: and explodes at the same moment, " + std::to_string(own_end) + " and " + std::to_string(seen_end));
}

void test_blood() {
    Game game("blood", two_players::chamber_with({two_players::kTwoStarts}));
    const f32 distance = math::length(math::sub(game.host.at(), game.guest.at()));
    expect(distance > 200.0f, "others: they stand apart");
    game.host.engine.execute_command("impulse 101");
    look_at(game.host, game.guest.at());
    const int health = game.guest.engine.net_client().local_player_state()->health;
    std::size_t blood = 0;
    game.host.engine.select_weapon(world::WeaponId::Mp5);
    game.run(1.2f);
    game.host.keys.fire = true;
    game.run(0.3f, [&] { blood = std::max(blood, game.host.engine.effects().blood_drops); });
    game.host.keys.fire = false;
    game.run(0.2f);
    expect(game.guest.engine.net_client().local_player_state()->health < health, "others: the shots hit");
    expect(blood > 0, "others: who is hit bleeds");

    // A rocket into another player ends there, for the shooter too
    game.host.engine.select_weapon(world::WeaponId::Rpg);
    game.run(1.2f);
    game.host.keys.fire = true;
    game.run(0.05f);
    game.host.keys.fire = false;
    f32 furthest = 0.0f;
    game.run(1.0f, [&] {
        for (const Vec3 p : game.host.engine.effects().flying_goldsrc) furthest = std::max(furthest, math::length(math::sub(p, game.host.at())));
    });
    two_players::expect_that(furthest > 100.0f && furthest < distance + 40.0f, "others: a rocket does not fly through a player, " + std::to_string(furthest));
}

void test_bots_of_the_host_are_there_once() {
    Game game("bots", two_players::chamber_with({two_players::kTwoStarts}));
    game.host.engine.execute_command("bot_add");
    game.run(0.5f);
    std::size_t for_host = 0, for_guest = 0;
    for (const auto& p : game.host.engine.other_players()) for_host += p.slot >= net::kBotSlotBase;
    for (const auto& p : game.guest.engine.other_players()) for_guest += p.slot >= net::kBotSlotBase;
    expect(for_host == 0, "#194: the host draws a bot once, not also as a player from the network");
    expect(for_guest == 1, "#194: a guest sees that bot");
}

} // namespace

void run_other_player_tests() {
    test_direction_of_the_model();
    test_shots_of_others();
    test_blood();
    test_bots_of_the_host_are_there_once();
}
