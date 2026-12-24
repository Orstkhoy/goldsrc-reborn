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

} // namespace

void run_desktop_menu_tests() {
    test_issue112_no_builtin_launcher();
}
#else
void run_desktop_menu_tests() {}
#endif
