#include "test_harness.hpp"

#if defined(GSR_TEST_DESKTOP_MENU)
#include "desktop_common.hpp"

namespace {

namespace fs = std::filesystem;
using Menu = gsr::desktop::DesktopMenuController;

bool activate(Menu& menu, gsr::runtime::Engine& engine, std::string_view label,
              const std::function<fs::path()>& picker = nullptr) {
    menu.sync_to_engine(engine);
    const auto items = engine.main_menu_state().items;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (!items[i].starts_with(label)) continue;
        menu.selected = static_cast<int>(i);
        gsr::desktop::CameraInputState cam{};
        (void)menu.activate_selected(engine, cam, picker);
        return true;
    }
    return false;
}

void write_game(const fs::path& dir, std::string_view title) {
    fs::create_directories(dir / "maps");
    std::ofstream(dir / "liblist.gam") << "game \"" << title << "\"\n";
    const auto bsp = gsr::formats::generate_testchamber_bsp30();
    std::ofstream(dir / "maps" / "gsr_menu_test.bsp", std::ios::binary)
        .write(reinterpret_cast<const char*>(bsp.data()), static_cast<std::streamsize>(bsp.size()));
}

// #112: the engine boots into the game's own main menu; CHANGE GAME is a plain, reversible menu page
void test_issue112_no_builtin_launcher() {
    std::error_code ec;
    const fs::path old_cwd = fs::current_path();
    const fs::path tmp = fs::temp_directory_path() / "gsr_desktop_menu_test";
    fs::remove_all(tmp, ec);
    write_game(tmp / "hl" / "valve", "Half-Life");
    write_game(tmp / "hl" / "cstrike", "Counter-Strike");
    fs::current_path(tmp); // The controller persists settings into the working directory

    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "#112: initialize headless engine");
        expect(engine.set_game_folder(tmp / "hl" / "valve") == 1u, "#112: mount synthetic Half-Life folder");

        Menu menu;
        expect(menu.page == Menu::Page::Main && menu.open, "#112: engine boots straight into the main menu");
        menu.sync_to_engine(engine);
        expect(engine.main_menu_state().visible && !engine.main_menu_state().is_dialog,
               "#112: main menu is visible at boot, without a launcher screen");

        // Opening CHANGE GAME and backing out keeps the running game loaded
        expect(static_cast<bool>(engine.load_bundled_testchamber()), "#112: load a world");
        expect(activate(menu, engine, "Change Game"), "#112: main menu offers Change Game");
        expect(menu.page == Menu::Page::ChangeGame && menu.installed_games.size() == 2u,
               "#112: Change Game lists the installed games");
        expect(activate(menu, engine, "BACK") && menu.page == Menu::Page::Main && engine.has_loaded_world(),
               "#112: BACK returns to the main menu without unloading the game");
        expect(activate(menu, engine, "Change Game") && !menu.handle_escape(engine) && menu.page == Menu::Page::Main,
               "#112: ESC leaves Change Game");

        // Choosing another game switches to it
        expect(activate(menu, engine, "Change Game") && activate(menu, engine, "PLAY: Counter-Strike"),
               "#112: Counter-Strike can be selected");
        expect(menu.page == Menu::Page::Main && engine.game_folder_path().filename() == "cstrike" &&
               engine.mod_manifest().kind == gsr::formats::ModKind::CounterStrike,
               "#112: selecting a game switches to its main menu");

        // Without a native folder picker (Linux) the entry explains itself instead of doing nothing
        expect(activate(menu, engine, "Change Game") && activate(menu, engine, "SELECT HALF-LIFE FOLDER") &&
               menu.status_notice.find("--base=") != std::string::npos,
               "#112: missing folder picker points to --base");
        expect(activate(menu, engine, "SELECT HALF-LIFE FOLDER", [&] { return tmp / "hl"; }) &&
               menu.installed_games.size() == 2u, "#112: picked Half-Life folder lists its games");
        engine.shutdown();
    }

    fs::current_path(old_cwd);
    fs::remove_all(tmp, ec);
}

// #151: the menu file of Half-Life marks New Game, Find Servers and Create Server with `notsingle`. That hides them during a
// single player game, not in the main menu.
void test_entries_of_the_main_menu() {
    std::error_code ec;
    const fs::path tmp = fs::temp_directory_path() / "gsr_menu_entries_test";
    fs::remove_all(tmp, ec);
    write_game(tmp / "valve", "Half-Life");
    fs::create_directories(tmp / "valve" / "resource");
    std::ofstream(tmp / "valve" / "resource" / "GameMenu.res") << R"("GameMenu"
{
    "1" { "label" "Back" "command" "ResumeGame" "OnlyInGame" "1" }
    "2" { "label" "Players" "command" "OpenPlayerListDialog" "OnlyInGame" "1" "notsingle" "1" }
    "3" { "label" "Start" "command" "OpenNewGameDialog" "notmulti" "1" "notsingle" "1" }
    "4" { "label" "Load" "command" "OpenLoadGameDialog" "notmulti" "1" }
    "5" { "label" "Find" "command" "OpenServerBrowser" "notsingle" "1" }
    "6" { "label" "Host" "command" "OpenCreateMultiplayerGameDialog" "notsingle" "1" }
    "7" { "label" "New Game" "command" "OpenCreateMultiplayerGameDialog" "notsingle" "1" }
})";
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "#151: engine starts");
        (void)engine.set_game_folder(tmp / "valve");
        engine.unload_world();
        Menu menu;
        const auto shown = [&] {
            menu.open = true;
            menu.sync_to_engine(engine);
            std::string out;
            for (const auto& item : engine.main_menu_state().items) {
                for (const std::string_view own : {"Back", "Players", "Start", "Load", "Find", "Host"}) {
                    if (item == own) out += item + " ";
                }
            }
            return out;
        };
        expect(shown() == "Start Load Find Host ", "#151: the main menu can start a game, find servers and create one");
        expect(activate(menu, engine, "Find") && engine.server_browser_dialog().visible, "#151: Find Servers opens the list");
        engine.server_browser_dialog().visible = false;
        expect(activate(menu, engine, "Host") && engine.create_server_dialog().visible, "#151: Create Server opens its window");
        engine.create_server_dialog().visible = false;
        expect(activate(menu, engine, "New Game") && engine.create_server_dialog().visible && !engine.has_loaded_world(),
               "menu: New Game of Counter-Strike opens Create Server, because its command says so");
        engine.create_server_dialog().visible = false;

        // The Start button of Create Server
        const auto press_start = [&] {
            expect(activate(menu, engine, "Host") && engine.main_menu_state().visible, "menu: Create Server opens over the menu");
            const gsr::f32 w = engine.hud().screen_width();
            const gsr::f32 h = engine.hud().screen_height();
            bool started = false;
            std::string clipboard;
            for (gsr::f32 y = 0.0f; y < h; y += 8.0f) {
                for (gsr::f32 x = 0.0f; x < w; x += 8.0f) {
                    if (gsr::ui::hit_test_create_server_dialog(w, h, engine.create_server_dialog(), x, y).kind !=
                        gsr::ui::CreateServerHitKind::StartButton) continue;
                    (void)engine.handle_vgui_dialog_click(x, y, started, clipboard);
                    return started;
                }
            }
            return false;
        };
        gsr::net::UdpSocket other;
        const bool port_was_free = static_cast<bool>(other.bind(gsr::net::kDefaultPort, false));
        expect(!press_start() && !engine.net_server().is_running(), "menu: no server without a free port");
        (void)menu.follow_connection(engine);
        expect(menu.open && menu.status_notice.find("Could not start the server") != std::string::npos, "menu: and the menu says so");
        other.close();
        if (port_was_free) { // Otherwise a real server runs on this PC
            const bool started = press_start();
            gsr::desktop::CameraInputState cam{};
            menu.enter_game(engine, cam);
            expect(started && engine.net_server().is_running() && engine.has_loaded_world(), "menu: Start starts a server");
            expect(!menu.open && !engine.main_menu_state().visible, "menu: and the menu is gone from the screen");
            engine.disconnect_multiplayer();
        }
        engine.close_motd_dialog();

        expect(static_cast<bool>(engine.load_bundled_testchamber()), "#151: start a single player game");
        expect(shown() == "Back Load ", "#151: a single player game hides what its menu file says");
        expect(static_cast<bool>(engine.host_lan_server(0, 4, "Menu entries")), "#151: start a server");
        expect(shown() == "Back Players Find Host ", "#151: and so does a multiplayer game");
        engine.shutdown();
    }
    fs::remove_all(tmp, ec);
}

} // namespace

void run_desktop_menu_tests() {
    test_issue112_no_builtin_launcher();
    test_entries_of_the_main_menu();
}
#else
void run_desktop_menu_tests() {}
#endif
