#pragma once
// A host and a guest who play on one map. Two real engines that talk over loopback.

#include "test_harness.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace two_players {

inline void expect_that(bool ok, const std::string& what) { expect(ok, what.c_str()); }

// The test chamber with other texts in its list of entities. `changes`: what to replace, and with what.
inline std::vector<gsr::u8> chamber_with(const std::vector<std::pair<std::string, std::string>>& changes) {
    auto bsp = gsr::formats::generate_testchamber_bsp30();
    gsr::u32 offset = 0, length = 0;
    std::memcpy(&offset, bsp.data() + 4, 4);
    std::memcpy(&length, bsp.data() + 8, 4);
    std::string text(reinterpret_cast<const char*>(bsp.data() + offset), length);
    while (!text.empty() && text.back() == '\0') text.pop_back();
    for (const auto& [from, to] : changes) {
        const auto at = text.find(from);
        expect(at != std::string::npos, "two players: the test chamber has this entity");
        if (at != std::string::npos) text.replace(at, from.size(), to);
    }
    text.push_back('\0');
    write_le<gsr::u32>(bsp, 4, static_cast<gsr::u32>(bsp.size()));
    write_le<gsr::u32>(bsp, 8, static_cast<gsr::u32>(text.size()));
    bsp.insert(bsp.end(), text.begin(), text.end());
    return bsp;
}

// Two places to start, 300 units apart in the free front part of the room: the host at x = 0, the guest at x = 300.
inline const std::pair<std::string, std::string> kTwoStarts = {
    "\"0 -280 40\"\n\"angle\" \"90\"\n}\n",
    "\"0 -280 40\"\n\"angle\" \"90\"\n}\n"
    "{\n\"classname\" \"info_player_deathmatch\"\n\"origin\" \"0 -280 40\"\n\"angle\" \"90\"\n}\n"
    "{\n\"classname\" \"info_player_deathmatch\"\n\"origin\" \"300 -280 40\"\n\"angle\" \"90\"\n}\n"};

struct Player {
    std::filesystem::path folder;
    gsr::runtime::Engine engine;
    gsr::physics::MoveCommand keys{};

    explicit Player(const std::string& name, const std::string& mod = "valve")
        : folder(std::filesystem::temp_directory_path() / ("gsr_two_" + name) / mod) {
        std::error_code ec;
        std::filesystem::remove_all(folder.parent_path(), ec);
        std::filesystem::create_directories(folder / "maps");
        if (mod == "cstrike") std::ofstream(folder / "liblist.gam") << "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "two players: the engine starts");
        (void)engine.set_game_folder(folder);
        engine.unload_world();
    }
    ~Player() { // Closes the engine before its folder is deleted
        engine.shutdown();
        std::error_code ec;
        std::filesystem::remove_all(folder.parent_path(), ec);
    }
    void load(const std::vector<gsr::u8>& map) {
        const auto path = folder / "maps" / "two_players.bsp";
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(map.data()), static_cast<std::streamsize>(map.size()));
        expect(static_cast<bool>(engine.load_bsp_file(path)), "two players: the map loads");
    }
    [[nodiscard]] gsr::Vec3 at() const { return engine.player().origin_goldsrc(); }
};

struct Game {
    Player host;
    Player guest;

    Game(const std::string& name, const std::vector<gsr::u8>& map, const std::string& mod = "valve")
        : host(name + "_host", mod), guest(name + "_guest", mod) {
        host.load(map);
        expect(static_cast<bool>(host.engine.host_lan_server(0, 4, name)), "two players: the host starts a server");
        const auto address = gsr::net::NetAddress::loopback(host.engine.net_server().bound_port());
        expect(static_cast<bool>(guest.engine.connect_to_server(address.to_string())), "two players: the guest joins");
        for (int i = 0; i < 3000 && !is_guest_alive(); ++i) run(0.01f);
        expect(is_guest_alive(), "two players: both are in the game");
        run(0.3f); // Until the guest stands where the server put them
    }
    // Both with 100 frames per second. `watch` is called after each of them.
    template <typename Watch>
    void run(gsr::f32 seconds, Watch&& watch) {
        for (int i = static_cast<int>(std::lround(seconds * 100.0f)); i > 0; --i) {
            host.engine.step_frame(host.keys, 0.01f, false);
            guest.engine.step_frame(guest.keys, 0.01f, false);
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            watch();
        }
    }
    void run(gsr::f32 seconds) {
        run(seconds, [] {});
    }
    [[nodiscard]] bool is_guest_alive() {
        const auto* me = guest.engine.net_client().local_player_state();
        return guest.engine.has_loaded_world() && me != nullptr && (me->flags & gsr::net::kStateAlive) != 0u;
    }
    // Where a player is for the server, as it told the other one
    [[nodiscard]] static gsr::Vec3 seen_at(Player& who, Player& by) {
        for (const auto& p : by.engine.net_client().active_players()) {
            if (p.slot == who.engine.net_client().local_slot()) return p.origin_goldsrc;
        }
        return {};
    }
};

} // namespace two_players
