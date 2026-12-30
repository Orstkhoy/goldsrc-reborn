// A guest on the server of somebody else: no cheats, no commands of the host. The host and a player who is alone keep all of them.

#include "two_players.hpp"

using namespace gsr;

namespace {

void test_guests_cannot_cheat() {
    two_players::Game game("rules", two_players::chamber_with({}));
    auto& guest = game.guest.engine;
    auto& host = game.host.engine;
    expect(guest.is_guest() && !host.is_guest(), "guests: the guest is one, and the host is not");

    expect(!guest.execute_command("sv_cheats 1") && !guest.console().get_bool("sv_cheats", false), "guests: they cannot allow cheats");
    guest.console().set_cvar("sv_cheats", "1"); // Even if they had
    expect(!guest.execute_command("noclip") && !guest.is_noclip(), "guests: no noclip");
    for (const char* line : {"god", "hurt 10", "impulse 101", "ent_fire chamber_door", "give_mod weapon_ak47", "bot_add", "bot_kick", "kick 0",
                             "mp_restart", "changelevel c1a0", "sv_gravity 100", "mp_fraglimit 1", "host_timescale 5", "save cheat"}) {
        two_players::expect_that(!guest.execute_command(line), std::string("guests: refused: ") + line);
    }
    expect(guest.console().get_float("sv_gravity", 0.0f) == 800.0f && host.cs_match().bots().empty(), "guests: nothing of it happened");
    expect(guest.execute_command("sv_gravity") && guest.execute_command("impulse 100") && guest.execute_command("sensitivity 2") &&
               guest.execute_command("say hello") && guest.execute_command("impulse 100; bind k \"+voicerecord\""),
           "guests: they can ask for a value, use the flashlight, talk, and change what is theirs");

    expect(host.execute_command("sv_cheats 1") && host.execute_command("noclip") && host.is_noclip() && host.execute_command("noclip") &&
               host.execute_command("sv_gravity 700") && host.execute_command("bot_add") && host.cs_match().bots().size() == 1u,
           "guests: the host can do all of it");
}

void test_own_game_leaves_the_server() {
    two_players::Game game("leave", two_players::chamber_with({}));
    const auto own_map = game.guest.folder / "maps" / "own.bsp";
    const auto map = two_players::chamber_with({});
    std::ofstream(own_map, std::ios::binary).write(reinterpret_cast<const char*>(map.data()), static_cast<std::streamsize>(map.size()));
    game.guest.engine.execute_command("map own");
    expect(!game.guest.engine.is_multiplayer_active() && game.guest.engine.loaded_world_info().map_name.starts_with("own"),
           "guests: who starts a map of their own leaves the server");
    expect(game.guest.engine.execute_command("sv_gravity 500") && game.guest.engine.execute_command("god"), "guests: and there everything is allowed");
}

void test_cheats_stay_at_home() {
    two_players::Player host("home_host"), guest("home_guest");
    const auto map = two_players::chamber_with({});
    host.load(map);
    guest.load(map);
    guest.engine.execute_command("sv_cheats 1; noclip");
    expect(guest.engine.is_noclip(), "guests: noclip works at home");
    expect(static_cast<bool>(host.engine.host_lan_server(0, 4, "home")), "guests: the host starts a server");
    expect(static_cast<bool>(guest.engine.connect_to_server(net::NetAddress::loopback(host.engine.net_server().bound_port()).to_string())),
           "guests: the guest joins");
    expect(!guest.engine.is_noclip(), "guests: but it does not come along to a server");
}

} // namespace

void run_guest_rule_tests() {
    test_guests_cannot_cheat();
    test_own_game_leaves_the_server();
    test_cheats_stay_at_home();
}
