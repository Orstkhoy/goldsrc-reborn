#include "test_harness.hpp"

#include <cstdlib>
#include <string_view>

int g_failures = 0;

int main(int argc, char** argv) {
    gsr::core::set_min_log_level(gsr::core::LogLevel::Warn);

    // Hermetic suites: results must not depend on a local Steam Half-Life / CS 1.6 install
#if defined(_WIN32)
    (void)_putenv_s("GSR_NO_STEAM_AUTODETECT", "1");
#else
    (void)setenv("GSR_NO_STEAM_AUTODETECT", "1", 1);
#endif
    expect(!gsr::runtime::Engine::steam_autodetect_enabled(), "Test suites run with Steam auto-detection disabled");
    expect(gsr::runtime::Engine::discover_steam_halflife_root().empty(), "Test suites never discover a local Steam install");

    std::string_view suite = "all";
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg.starts_with("--suite=")) {
            suite = arg.substr(8u);
        }
    }

    if (suite == "all" || suite == "core_formats") {
        run_core_formats_tests();
        run_fastdl_tests();
    }
    if (suite == "all" || suite == "world_physics") {
        run_world_physics_tests();
        run_blocked_door_tests();
        run_campaign_boss_tests();
        run_campaign_monster_tests();
        run_campaign_script_tests();
        run_campaign_path_tests();
        run_campaign_flyer_tests();
        run_campaign_effect_tests();
        run_campaign_transition_tests();
        run_crate_tests();
        run_weapon_spread_tests();
        run_campaign_trigger_tests();
        run_campaign_mover_tests();
        run_campaign_hazard_tests();
        run_campaign_train_tests();
        run_tram_ride_tests();
        run_original_movement_tests();
        run_npc_animation_tests();
        run_soldier_tests();
        run_npc_brain_tests();
        run_water_and_belt_tests();
        run_campaign_turret_tests();
        run_campaign_character_tests();
        run_campaign_place_tests();
        run_campaign_story_tests();
        run_campaign_title_tests();
        run_map_decal_tests();
        run_campaign_scenery_tests();
        run_campaign_delay_tests();
        run_campaign_item_tests();
        run_saved_game_tests();
        run_weapon_anim_tests();
    }
    if (suite == "all" || suite == "multiplayer_ui") {
        run_multiplayer_ui_tests();
        run_net_hardening_tests();
        run_hud_vgui_tests();
        run_desktop_menu_tests();
        run_join_server_tests();
        run_jump_pad_tests();
        run_other_player_tests();
        run_cs_round_tests();
        run_guest_rule_tests();
        run_console_key_tests();
    }
    if (suite == "all" || suite == "ai_bots") {
        run_ai_bots_tests();
        run_bot_sense_tests();
        run_track4_tests();
        run_gameplay_ai_ui_tests();
    }
    if (suite != "all" && suite != "core_formats" && suite != "world_physics" &&
        suite != "multiplayer_ui" && suite != "ai_bots") {
        std::cerr << "[FAIL] Unknown test suite: " << suite << "\n";
        return 1;
    }

    if (g_failures == 0) {
        std::cout << "[PASS] goldsrc-reborn v0.11.6 tests passed (suite=" << suite << ").\n";
        return 0;
    }
    std::cerr << "[FAIL] " << g_failures << " test assertion(s) failed (suite=" << suite << ").\n";
    return 1;
}
