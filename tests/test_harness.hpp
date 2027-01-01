#pragma once

#include "gsr/audio/audio_engine.hpp"
#include "gsr/audio/wav.hpp"
#include "gsr/core/cvar.hpp"
#include "gsr/core/job_system.hpp"
#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/core/vfs.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/goldsrc_aux.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/test_map_gen.hpp"
#include "gsr/formats/tga.hpp"
#include "gsr/formats/wad3.hpp"
#include "gsr/net/bitbuf.hpp"
#include "gsr/net/client.hpp"
#include "gsr/net/netchan.hpp"
#include "gsr/formats/mod_manifest.hpp"
#include "gsr/formats/vgui_resources.hpp"
#include "gsr/net/invite_code.hpp"
#include "gsr/world/cs_match.hpp"
#include "gsr/ai/ai_agent.hpp"
#include "gsr/world/mod_weapons.hpp"
#include "gsr/net/server.hpp"
#include "gsr/net/voice.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/runtime/engine.hpp"
#ifdef GSR_HAS_ENGINE_FFI
#include "gsr/runtime/engine_ffi.h"
#endif
#include "gsr/ui/hud_renderer.hpp"
#include "gsr/world/world_simulation.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>


extern int g_failures;

inline void expect(bool condition, const char* expr) {
    if (!condition) {
        std::cerr << "[FAIL] " << expr << "\n";
        ++g_failures;
    }
}

template <typename T>
inline void append_le(std::vector<gsr::u8>& buf, T value) {
    const std::size_t ofs = buf.size();
    buf.resize(ofs + sizeof(T));
    std::memcpy(buf.data() + ofs, &value, sizeof(T));
}

template <typename T>
inline void write_le(std::vector<gsr::u8>& buf, std::size_t offset, T value) {
    std::memcpy(buf.data() + offset, &value, sizeof(T));
}


inline std::vector<gsr::u8> make_synthetic_miptex(const char* name, gsr::u32 w, gsr::u32 h, gsr::u8 r, gsr::u8 g, gsr::u8 b) {
    std::vector<gsr::u8> data(40, 0);
    const std::size_t nlen = std::min<std::size_t>(std::strlen(name), 15);
    std::memcpy(data.data(), name, nlen);
    write_le<gsr::u32>(data, 16, w);
    write_le<gsr::u32>(data, 20, h);

    const gsr::u32 mip0_ofs = 40;
    const gsr::u32 mip0_sz = w * h;
    const gsr::u32 mip1_ofs = mip0_ofs + mip0_sz;
    const gsr::u32 mip1_sz = std::max(1u, w / 2) * std::max(1u, h / 2);
    const gsr::u32 mip2_ofs = mip1_ofs + mip1_sz;
    const gsr::u32 mip2_sz = std::max(1u, w / 4) * std::max(1u, h / 4);
    const gsr::u32 mip3_ofs = mip2_ofs + mip2_sz;
    const gsr::u32 mip3_sz = std::max(1u, w / 8) * std::max(1u, h / 8);

    write_le<gsr::u32>(data, 24, mip0_ofs);
    write_le<gsr::u32>(data, 28, mip1_ofs);
    write_le<gsr::u32>(data, 32, mip2_ofs);
    write_le<gsr::u32>(data, 36, mip3_ofs);

    data.resize(mip3_ofs + mip3_sz, 1u);
    append_le<gsr::u16>(data, 256u);
    for (int i = 0; i < 256; ++i) {
        data.push_back(i == 1 ? r : 0u);
        data.push_back(i == 1 ? g : 0u);
        data.push_back(i == 1 ? b : 0u);
    }
    return data;
}

void run_core_formats_tests();
void run_fastdl_tests();
void run_world_physics_tests();
void run_blocked_door_tests();
void run_campaign_boss_tests();
void run_campaign_monster_tests();
void run_campaign_script_tests();
void run_campaign_path_tests();
void run_campaign_flyer_tests();
void run_campaign_effect_tests();
void run_campaign_transition_tests();
void run_crate_tests();
void run_campaign_trigger_tests();
void run_campaign_mover_tests();
void run_campaign_hazard_tests();
void run_campaign_train_tests();
void run_tram_ride_tests();
void run_original_movement_tests();
gsr::physics::BspCollisionWorld flat_ground_world(); // solid below z = 0, in test_original_movement.cpp
void run_campaign_turret_tests();
void run_campaign_character_tests();
void run_campaign_place_tests();
void run_campaign_story_tests();
void run_campaign_title_tests();
void run_map_decal_tests();
void run_campaign_scenery_tests();
void run_campaign_delay_tests();
void run_campaign_item_tests();
void run_saved_game_tests();
void run_weapon_anim_tests();
void run_multiplayer_ui_tests();
void run_net_hardening_tests();
void run_ai_bots_tests();
void run_bot_sense_tests();
void run_track4_tests();
void run_hud_vgui_tests();
void run_desktop_menu_tests();
void run_weapon_spread_tests();
void run_join_server_tests();
void run_jump_pad_tests();
void run_other_player_tests();
void run_cs_round_tests();
void run_npc_animation_tests();
void run_soldier_tests();
void run_npc_brain_tests();
void run_water_and_belt_tests();
void run_guest_rule_tests();
void run_console_key_tests();
void run_gameplay_ai_ui_tests();
