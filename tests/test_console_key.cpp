// The key that opens the console: ^ or ~, the one left of 1, or any other that the player chooses in the options.

#include "test_harness.hpp"

using namespace gsr;

namespace {

int row_of(runtime::Engine& engine, std::string_view command) {
    const auto& rows = engine.options_dialog().keybinds;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].command == command) return static_cast<int>(i);
    }
    return -1;
}

void start(runtime::Engine& engine) {
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    expect(static_cast<bool>(engine.initialize(cfg)), "console key: the engine starts");
}

void test_change_the_key() {
    runtime::Engine engine;
    start(engine);
    expect(engine.is_console_key("`") && engine.is_console_key("^") && engine.is_console_key("~") && !engine.is_console_key("f10"),
           "console key: ^ and ~ are the same key, and it opens the console");

    engine.open_options_dialog(5);
    const int row = row_of(engine, "toggleconsole");
    expect(row >= 0 && engine.options_dialog().keybinds[static_cast<std::size_t>(row)].bound_key == "^ / ~", "console key: it is in the options");
    if (row < 0) return;
    engine.options_dialog().capturing_bind_row = row;
    expect(engine.handle_vgui_dialog_bind_capture("f10"), "console key: the player chooses another key");
    expect(engine.is_console_key("f10") && !engine.is_console_key("^"), "console key: now that one opens the console, and ^ does not");

    // After a restart
    runtime::Engine again;
    start(again);
    std::istringstream config(engine.serialize_key_bindings());
    for (std::string line; std::getline(config, line);) again.execute_command(line);
    expect(again.is_console_key("f10") && !again.is_console_key("^"), "console key: the choice is saved, and the old key stays free");

    again.open_options_dialog(5);
    again.options_dialog().capturing_bind_row = row_of(again, "toggleconsole");
    expect(again.handle_vgui_dialog_bind_capture("`") && again.is_console_key("^"), "console key: ^ can be chosen again");
}

void test_a_letter_as_console_key() {
    runtime::Engine engine;
    start(engine);
    engine.execute_command("bind c toggleconsole; bind ^ \"+jump\"");
    expect(engine.is_console_key("c") && !engine.is_console_key("^"), "console key: a letter works, and ^ can do something else");
    engine.toggle_console_overlay();
    expect(!engine.is_console_key("c"), "console key: in the open console, that letter only types");
    engine.toggle_console_overlay();
    engine.execute_command("toggleconsole");
    expect(engine.is_console_overlay_open(), "console key: there is a command for it");
}

} // namespace

void run_console_key_tests() {
    test_change_the_key();
    test_a_letter_as_console_key();
}
