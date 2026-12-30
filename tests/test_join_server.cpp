// Joining a server from the main menu, with no map loaded (#146). Two engines talk over loopback.

#include "test_harness.hpp"

#include "gsr/net/relay_server.hpp"

#if defined(GSR_TEST_DESKTOP_MENU)
#include "desktop_common.hpp"
#endif

namespace {

namespace fs = std::filesystem;
using namespace gsr;

// Closes the engine before its folder is deleted.
struct Player {
    fs::path folder;
    runtime::Engine engine;

    Player(const std::string& name, bool with_map) : folder(fs::temp_directory_path() / ("gsr_join_" + name) / "valve") {
        std::error_code ec;
        fs::remove_all(folder.parent_path(), ec);
        fs::create_directories(folder);
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "#146: engine starts");
        (void)engine.set_game_folder(folder);
        engine.unload_world();
        if (with_map) expect(static_cast<bool>(engine.load_bundled_testchamber()), "#146: host has a map");
    }
    ~Player() {
        engine.shutdown();
        std::error_code ec;
        fs::remove_all(folder.parent_path(), ec);
    }
    void frame(bool menu_open, f32 forward = 0.0f) {
        physics::MoveCommand cmd{};
        cmd.forward = forward;
        engine.step_frame(cmd, 0.01f, menu_open);
    }
};

template <typename Done>
bool run_until(int frames, Done&& done) {
    for (int i = 0; i < frames; ++i) {
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    return done();
}

void test_join_without_a_map() {
    Player host("host", true);
    Player guest("guest", false);
    expect(static_cast<bool>(host.engine.host_lan_server(0, 4, "Join test")), "#146: host a server");
    const auto address = net::NetAddress::loopback(host.engine.net_server().bound_port());
    expect(!guest.engine.has_loaded_world(), "#146: the guest is in the main menu");

    // The list of servers fills while the menu is open
    guest.engine.open_server_browser_dialog(0);
    guest.engine.probe_server_addresses({address});
    expect(run_until(500, [&] {
        host.frame(true);
        guest.frame(true);
        return !guest.engine.server_browser_dialog().rows.empty();
    }), "#146: a server that answers shows up in the list, without a map and without a click");
    guest.engine.server_browser_dialog().visible = false;

    // The host sits in the menu too, and the server must go on
    const std::string code = host.engine.generate_active_invite_code();
    net::NetAddress code_address{};
    u16 token = 0;
    expect(net::parse_invite_link(code, code_address, token), "#146: the host has a room code");
    expect(static_cast<bool>(guest.engine.connect_to_server(address.to_string(), "#GSRTOK:" + std::to_string(token))),
           "#146: the guest joins");
    expect(guest.engine.is_multiplayer_active() && !guest.engine.is_multiplayer_connected(), "#146: joining takes a moment");
    expect(run_until(3000, [&] {
        host.frame(true);
        guest.frame(true);
        return guest.engine.has_loaded_world();
    }), "#146: the guest gets the map of the server and loads it");
    expect(guest.engine.loaded_world_info().map_name == host.engine.loaded_world_info().map_name, "#146: both are on the same map");

    const auto* me = guest.engine.net_client().local_player_state();
    (void)run_until(200, [&] {
        host.frame(false);
        guest.frame(false);
        me = guest.engine.net_client().local_player_state();
        return me != nullptr && (me->flags & net::kStateAlive) != 0u;
    });
    expect(me != nullptr && (me->flags & net::kStateAlive) != 0u, "#146: the guest is alive in the game");
    expect(host.engine.net_server().connected_player_count() == 2u, "#146: the server has both players");
    expect(!guest.engine.take_connection_notice().has_value(), "#146: nothing to complain about");

    // The game is not frozen: the guest walks, and the host sees it
    const auto seen_by_host = [&] {
        for (const auto& p : host.engine.net_client().active_players()) {
            if (p.slot == guest.engine.net_client().local_slot()) return p.origin_goldsrc;
        }
        return Vec3{};
    };
    const Vec3 seen_from = seen_by_host();
    const Vec3 walked_from = guest.engine.player().origin_goldsrc();
    for (int i = 0; i < 60; ++i) {
        host.frame(false);
        guest.frame(false, 1.0f);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    expect(math::length(math::sub(guest.engine.player().origin_goldsrc(), walked_from)) > 30.0f, "#146: the guest can walk");
    expect(math::length(math::sub(seen_by_host(), seen_from)) > 30.0f, "#146: the host sees the guest walk");

    // Opening the menu does not end the game for anybody (15 seconds of silence would)
    for (int i = 0; i < 1700; ++i) {
        host.frame(true);
        guest.frame(true);
    }
    expect(guest.engine.is_multiplayer_connected() && host.engine.net_server().connected_player_count() == 2u,
           "#146: the menu does not stop the server or the connection");

    host.engine.disconnect_multiplayer();
    expect(run_until(200, [&] {
        guest.frame(false);
        return !guest.engine.is_multiplayer_active();
    }), "#146: the guest notices that the server is gone");
    expect(guest.engine.take_connection_notice().has_value(), "#146: the guest is told why the game ended");
}

void test_no_answer() {
    Player guest("lonely", false);
    net::UdpSocket silent; // takes the packets and never answers
    const auto port = silent.open_ephemeral(true);
    expect(static_cast<bool>(port), "#146: open a silent port");
    const auto address = net::NetAddress::loopback(silent.local_port());
    expect(static_cast<bool>(guest.engine.connect_to_server(address.to_string())), "#146: try a server that never answers");
    int frames = 0;
    for (; frames < 2000 && guest.engine.is_multiplayer_active(); ++frames) guest.frame(true);
    expect(frames > 500 && frames < 1600, "#146: joining gives up after a while, but not at once");
    const auto notice = guest.engine.take_connection_notice();
    expect(notice.has_value() && notice->find(address.to_string()) != std::string::npos, "#146: says which server did not answer");
    expect(!guest.engine.take_connection_notice().has_value(), "#146: says it once");

    expect(static_cast<bool>(guest.engine.connect_to_server(address.to_string())), "#146: try again");
    guest.frame(true);
    guest.engine.disconnect_multiplayer();
    guest.frame(true);
    expect(!guest.engine.take_connection_notice().has_value(), "#146: no notice after leaving on purpose");
}

// A menu can draw thousands of frames per second. The clock of the network must not run faster because of it.
void test_clock_with_many_frames() {
    Player guest("fast", false);
    net::UdpSocket silent;
    expect(static_cast<bool>(silent.open_ephemeral(true)), "#151: open a silent port for the fast menu");
    expect(static_cast<bool>(guest.engine.connect_to_server(net::NetAddress::loopback(silent.local_port()).to_string())),
           "#151: try to join from a fast menu");
    physics::MoveCommand idle{};
    for (int i = 0; i < 20000; ++i) guest.engine.step_frame(idle, 0.0002f, true); // 4 seconds
    expect(guest.engine.is_multiplayer_active(), "#151: joining does not give up after a third of its time");
}

// The Internet tab: without a list, with an empty list, and with a server in the list
void test_internet_tab() {
    net::UdpSocket socket;
    expect(static_cast<bool>(socket.open_ephemeral(false)), "#151: open the port of the server list");
    net::RelayServer relay([&](const net::NetAddress& to, std::span<const u8> packet) { (void)socket.send_to(to, packet); });
    f64 now = 0.0;
    bool list_is_up = false;
    Player guest("list_guest", false);
    Player host("list_host", true);
    auto& tab = guest.engine.server_browser_dialog();
    const auto search = [&] {
        guest.engine.open_server_browser_dialog(0);
        expect(tab.refreshing && tab.status_text == "Asking the server list...", "#151: the search starts");
        return run_until(700, [&] {
            now += 0.01;
            std::array<u8, 2048> buffer{};
            net::NetAddress from{};
            while (const auto n = socket.try_recv_from(from, buffer)) {
                if (list_is_up) relay.handle_packet(from, std::span<const u8>(buffer).first(*n), now);
            }
            host.frame(true);
            guest.frame(true);
            return !tab.refreshing;
        });
    };
    const std::string list_address = net::NetAddress::loopback(socket.local_port()).to_string();
    guest.engine.console().set_cvar("sv_master", list_address);

    expect(search(), "#151: the search ends without a list");
    expect(tab.rows.empty() && tab.status_text == "0 servers found", "#151: and says that it found nothing");
    expect(tab.empty_text.starts_with("There is no public server list yet"), "#151: and why");

    list_is_up = true;
    now += 2.0;
    expect(search() && tab.empty_text == "Nobody has a public server open right now.", "#151: an empty list is something else");

    host.engine.console().set_cvar("sv_lan", "0");
    host.engine.console().set_cvar("sv_master", list_address);
    expect(static_cast<bool>(host.engine.host_lan_server(0, 4, "Public test")), "#151: open a public server");
    now += 2.0;
    (void)search(); // the server registers itself meanwhile
    now += 2.0;
    expect(search() && tab.rows.size() == 1u && tab.status_text == "1 server found", "#151: a public server is in the list");
    expect(tab.empty_text.empty() && !tab.rows.empty() && tab.rows[0].hostname == "Public test", "#151: with its name");
}

// An internet server behind a relay. The guest can only reach it with the relay, and joins with the room code.
void test_join_through_relay() {
    net::UdpSocket socket;
    expect(static_cast<bool>(socket.open_ephemeral(false)), "#146: open the relay port");
    net::RelayServer relay([&](const net::NetAddress& to, std::span<const u8> packet) { (void)socket.send_to(to, packet); });
    f64 now = 0.0;
    const auto run_relay = [&] {
        now += 0.01;
        std::array<u8, 2048> buffer{};
        net::NetAddress from{};
        while (const auto n = socket.try_recv_from(from, buffer)) relay.handle_packet(from, std::span<const u8>(buffer).first(*n), now);
    };
    const std::string relay_address = net::NetAddress::loopback(socket.local_port()).to_string();

    Player host("relay_host", true);
    Player guest("relay_guest", false);
    host.engine.console().set_cvar("sv_lan", "0");
    host.engine.console().set_cvar("sv_master", relay_address);
    expect(static_cast<bool>(host.engine.host_lan_server(0, 4, "Relay test")), "#146: host behind a relay");
    (void)run_until(500, [&] {
        run_relay();
        host.frame(true);
        return host.engine.net_server().stun_reflexive_address().has_value();
    });
    host.frame(true);
    net::NetAddress in_code{};
    u16 token = 0;
    expect(net::parse_invite_link(host.engine.active_invite_code(), in_code, token) &&
           in_code == host.engine.net_server().stun_reflexive_address(),
           "#146: the room code follows the outside address of the server");

    guest.engine.console().set_cvar("cl_relay_addr", relay_address);
    guest.engine.console().set_cvar("cl_use_relay", "1");
    expect(static_cast<bool>(guest.engine.join_by_invite_code(host.engine.active_invite_code())), "#146: join with the code");
    expect(run_until(6000, [&] {
        run_relay();
        host.frame(true);
        guest.frame(true);
        return guest.engine.has_loaded_world();
    }), "#146: the guest gets into the game through the relay");
    expect(guest.engine.net_client().is_using_relay_tunnel() && host.engine.net_server().connected_player_count() == 2u,
           "#146: and really uses the relay");
}

#if defined(GSR_TEST_DESKTOP_MENU)
void test_menu_while_joining() {
    Player host("menu_host", true);
    Player guest("menu_guest", false);
    expect(static_cast<bool>(host.engine.host_lan_server(0, 4, "Menu test")), "#146: host a server for the menu test");
    const std::string address = net::NetAddress::loopback(host.engine.net_server().bound_port()).to_string();

    desktop::DesktopMenuController menu;
    menu.open = false; // what the join buttons do
    expect(static_cast<bool>(guest.engine.connect_to_server(address)), "#146: join from the menu");
    expect(!menu.follow_connection(guest.engine) && menu.open && menu.status_notice.find(address) != std::string::npos,
           "#146: without a map, the menu stays and says what happens");
    bool grabbed = false;
    expect(run_until(3000, [&] {
        host.frame(false);
        guest.frame(menu.open);
        grabbed = menu.follow_connection(guest.engine);
        return guest.engine.has_loaded_world();
    }), "#146: the map loads while the menu is open");
    expect(grabbed && !menu.open && menu.status_notice.empty(), "#146: the menu closes when the game starts");
    menu.open = true;
    expect(!menu.follow_connection(guest.engine) && menu.open, "#146: the player can open the menu in the game");
    menu.open = false;

    host.engine.disconnect_multiplayer();
    (void)run_until(200, [&] {
        guest.frame(menu.open);
        (void)menu.follow_connection(guest.engine);
        return menu.open;
    });
    expect(menu.open && !menu.status_notice.empty(), "#146: the menu opens and says that the server is gone");
    guest.engine.unload_world();
    menu.open = false;
    expect(!menu.follow_connection(guest.engine) && menu.open, "#146: no map and no menu would be an empty screen");
}
#endif

} // namespace

void run_join_server_tests() {
    test_join_without_a_map();
    test_no_answer();
    test_clock_with_many_frames();
    test_internet_tab();
    test_join_through_relay();
#if defined(GSR_TEST_DESKTOP_MENU)
    test_menu_while_joining();
#endif
}
