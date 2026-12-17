#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/mdl10.hpp"
#include "gsr/formats/spr.hpp"
#include "gsr/formats/test_map_gen.hpp"
#include "gsr/formats/tga.hpp"
#include "gsr/formats/wad3.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace gsr::runtime {

using namespace engine_detail;

void Engine::register_default_cvars_and_commands() {
    using core::FCVAR_ARCHIVE;
    using core::FCVAR_CHEAT;
    using core::FCVAR_PRINTABLEONLY;
    using core::FCVAR_PROTECTED;
    using core::FCVAR_SERVER;
    using core::FCVAR_SPONLY;
    using core::FCVAR_UNLOGGED;
    using core::FCVAR_USERINFO;

    reset_default_key_binds();

    console_.register_cvar("sv_gravity", "800", "World gravity (units/s^2)", FCVAR_SERVER);
    console_.register_cvar("sv_maxspeed", "320", "Maximum player ground speed", FCVAR_SERVER);
    console_.register_cvar("sv_friction", "4", "Ground friction factor", FCVAR_SERVER);
    console_.register_cvar("sv_accelerate", "10", "Ground acceleration", FCVAR_SERVER);
    console_.register_cvar("sv_airaccelerate", "10", "Air-strafing acceleration", FCVAR_SERVER);
    console_.register_cvar_bounded("default_fov", "90", 60.0f, 130.0f, "GoldSrc field of view (degrees, 60-130)", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("sensitivity", "1.0", 0.01f, 50.0f, "Look sensitivity multiplier", FCVAR_ARCHIVE);
    console_.register_cvar("m_invert_y", "0", "Invert vertical look axis (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("cl_yawspeed", "210", 10.0f, 1000.0f, "Keyboard +left/+right yaw turn speed (deg/s)", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("cl_pitchspeed", "225", 10.0f, 1000.0f, "Keyboard +lookup/+lookdown pitch speed (deg/s)", FCVAR_ARCHIVE);
    console_.register_cvar("r_backend", "auto", "Preferred graphics API on next launch (auto|dx12|vulkan|metal)", FCVAR_ARCHIVE);
    console_.register_cvar("sv_lan", "1", "LAN-only server mode (1 = LAN only, 0 = register with master server)", FCVAR_SERVER);
    console_.register_cvar("sv_master", "127.0.0.1:27011", "Master server address (host:port) for Internet server browser & heartbeats", FCVAR_ARCHIVE);
    console_.register_cvar("sv_relay", "", "Optional gsr_relay address (host:port) for online Friends presence & invites", FCVAR_ARCHIVE);
    console_.register_cvar("r_fullscreen", "0", "Desktop fullscreen mode (0 = Windowed, 1 = Borderless Fullscreen)", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("r_width", "1280", 320.0f, 7680.0f, "Desktop window width in pixels", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("r_height", "720", 240.0f, 4320.0f, "Desktop window height in pixels", FCVAR_ARCHIVE);
    console_.register_cvar("cl_showfps", "0", "Show top-left GoldSrc FPS counter (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("r_texture_filter", "1", "Texture filtering mode (0 = Retro Nearest, 1 = Linear)", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("r_anisotropy", "8", 1.0f, 16.0f, "Anisotropic texture filtering level (1..16)", FCVAR_ARCHIVE);
    console_.register_cvar("r_dynamic", "1", "Enable dynamic lights such as flashlight and muzzle flash (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("r_speeds", "0", "Show live renderer performance stats (CPU ms, draws, tris, culled) (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("r_fullbright", "0", "Disable lightmaps and render fullbright (0/1)", FCVAR_SPONLY);
    console_.register_cvar_bounded("r_overbright", "1.85", 0.5f, 4.0f, "GoldSrc lightmap overbright multiplier", FCVAR_ARCHIVE);
    console_.register_cvar("r_pvs", "1", "Enable BSP PVS leaf visibility culling (0/1)");
    console_.register_cvar("r_skybox", "1", "Render 6-sided TGA/procedural skybox (0/1)");
    console_.register_cvar("gl_vsync", "0", "Enable VSync (0 = Uncapped FPS, 1 = Locked to display refresh)", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("fps_max", "0", 0.0f, 1000.0f, "Maximum framerate cap (0 = Uncapped, or >= 10 FPS)", FCVAR_ARCHIVE);
    console_.register_cvar("cl_showpos", "1", "Show live speed/FPS telemetry", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("volume", "0.80", 0.0f, 1.0f, "Master audio volume (0.0-1.0)", FCVAR_ARCHIVE);
    console_.register_cvar("snd_mute", "0", "Mute all audio output (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("snd_footsteps", "1", "Enable footstep, jump, and splash audio (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("hud_draw", "1", "Render 2D GoldSrc HUD overlay (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("crosshair", "1", "Render center crosshair (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("r_drawviewmodel", "1", "Render first-person 3D weapon viewmodel (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("vm_debug", "0", "Show live Viewmodel Debugger HUD overlay (0/1)");
    console_.register_cvar("vm_rot_mode", "1", "Viewmodel axis preset (0..5: 1=Authentic GoldSrc StudioDrawViewModel)");
    console_.register_cvar("vm_offset_x", "0.0", "Viewmodel camera-space X offset");
    console_.register_cvar("vm_offset_y", "-1.0", "Viewmodel camera-space Y offset");
    console_.register_cvar("vm_offset_z", "0.0", "Viewmodel camera-space Z offset");
    console_.register_cvar("vm_pitch", "0.0", "Viewmodel extra pitch in degrees");
    console_.register_cvar("vm_yaw", "0.0", "Viewmodel extra yaw in degrees");
    console_.register_cvar("vm_roll", "0.0", "Viewmodel extra roll in degrees");
    console_.register_cvar("vm_scale", "1.0", "Viewmodel uniform scale");
    console_.register_cvar_bounded("vm_fov", "74.0", 40.0f, 120.0f, "Viewmodel vertical FOV in degrees", FCVAR_ARCHIVE);
    console_.register_cvar("name", "Freeman", "Multiplayer player name", FCVAR_ARCHIVE | FCVAR_USERINFO | FCVAR_PRINTABLEONLY);
    console_.register_cvar("hostname", "GoldSrc Reborn LAN", "Hosted multiplayer server name", FCVAR_SERVER | FCVAR_PRINTABLEONLY);
    console_.register_cvar_bounded("maxplayers", "8", 1.0f, 32.0f, "Maximum players on hosted server (1-32)", FCVAR_SERVER);
    console_.register_cvar_bounded("sv_tickrate", "60", 20.0f, 128.0f, "Authoritative server tickrate (Hz)", FCVAR_SERVER);
    console_.register_cvar_bounded("sv_updaterate", "30", 10.0f, 128.0f, "Server snapshot broadcast rate (Hz)", FCVAR_SERVER);
    console_.register_cvar("port", "27015", "Multiplayer UDP listen port");
    console_.register_cvar("mp_gamemode", "dm", "Multiplayer game mode: dm, tdm, or coop", FCVAR_SERVER);
    console_.register_cvar("mp_fraglimit", "20", "Multiplayer match frag limit (0 = unlimited)", FCVAR_SERVER);
    console_.register_cvar("mp_timelimit", "10", "Multiplayer match time limit in minutes (0 = unlimited)", FCVAR_SERVER);
    console_.register_cvar("mp_friendlyfire", "0", "Enable friendly fire in Team Deathmatch (0/1)", FCVAR_SERVER);
    console_.register_cvar("mp_allowmonsters", "0", "Allow monster_* NPCs in Deathmatch maps (0/1)", FCVAR_SERVER);
    console_.register_cvar("cl_hitmarker", "0", "Show crosshair hit/kill indicator (0 = authentic HL1/CS 1.6)", FCVAR_ARCHIVE);
    console_.register_cvar("mp_mapcycle", "", "Comma-separated map rotation list (e.g. crossfire,boot_camp,bounce)", FCVAR_SERVER);
    console_.register_cvar("sv_password", "", "Optional password required to join hosted server", FCVAR_SERVER | FCVAR_PROTECTED | FCVAR_UNLOGGED);
    console_.register_cvar("rcon_password", "", "Optional remote console (RCON) admin password", FCVAR_PROTECTED | FCVAR_UNLOGGED);
    console_.register_cvar_bounded("cl_interp", "0.05", 0.01f, 0.25f, "Client snapshot interpolation delay in seconds (0.01-0.25)", FCVAR_ARCHIVE);
    console_.register_cvar("cl_model", "gordon", "Multiplayer player model name", FCVAR_ARCHIVE | FCVAR_USERINFO | FCVAR_PRINTABLEONLY);
    console_.register_cvar_bounded("net_graph", "0", 0.0f, 3.0f, "Show live GoldSrc NetGraph HUD (0=Off, 1=Compact+Graph, 2=Full+Graph, 3=Text Only)", FCVAR_ARCHIVE);
    console_.register_cvar("cl_righthand", "1", "Render first-person viewmodel right-handed (1) or left-handed (0)", FCVAR_ARCHIVE);
    console_.register_cvar("cl_dynamiccrosshair", "1", "Expand crosshair dynamically with movement and recoil (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar_bounded("mp_startmoney", "800", 800.0f, 16000.0f, "Counter-Strike starting cash ($800-$16000)", FCVAR_SERVER);
    console_.register_cvar("sv_restart", "0", "Restart the CS match after N seconds", FCVAR_SERVER);
    console_.register_cvar("sv_restartround", "0", "Restart the CS round after N seconds", FCVAR_SERVER);
    console_.register_cvar("mp_freezetime", "3", "CS round freeze time in seconds", FCVAR_SERVER);
    console_.register_cvar("mp_roundtime", "2.5", "CS round time in minutes", FCVAR_SERVER);
    console_.register_cvar("mp_buytime", "1.5", "CS buy time in minutes", FCVAR_SERVER);
    console_.register_cvar("mp_c4timer", "45", "CS C4 bomb timer in seconds", FCVAR_SERVER);
    console_.register_cvar("mp_autoteambalance", "1", "Auto-balance teams (0/1)", FCVAR_SERVER);
    console_.register_cvar("mp_limitteams", "2", "Maximum team player imbalance", FCVAR_SERVER);
    console_.register_cvar("mp_maxrounds", "0", "Maximum rounds per map (0 = unlimited)", FCVAR_SERVER);
    console_.register_cvar("mp_winlimit", "0", "Round wins required to win map (0 = unlimited)", FCVAR_SERVER);
    console_.register_cvar("mp_tkpunish", "0", "Punish team killers next round (0/1)", FCVAR_SERVER);
    console_.register_cvar("mp_forcechasecam", "0", "Force spectator chase camera mode", FCVAR_SERVER);
    console_.register_cvar("sv_stopspeed", "100", "Minimum stopping speed when applying ground friction", FCVAR_SERVER);
    console_.register_cvar("sv_cheats", "0", "Allow cheat commands such as impulse 101 in CS (0/1)", FCVAR_SERVER);
    console_.register_cvar("sv_alltalk", "0", "Allow all players to hear voice chat (0/1)", FCVAR_SERVER);
    console_.register_cvar("sv_stepsize", "18", "Maximum stair step-up height in units", FCVAR_SERVER);
    console_.register_cvar_bounded("host_timescale", "1.0", 0.05f, 10.0f, "Simulation timescale multiplier (requires sv_cheats 1)", FCVAR_CHEAT | FCVAR_SPONLY);
    console_.register_cvar("bot_aggression", "-1", "Override bot aggression (0.0-1.0, or -1 for per-bot defaults)", FCVAR_ARCHIVE);
    console_.register_cvar("bot_teamwork", "-1", "Override bot teamwork (0.0-1.0, or -1 for per-bot defaults)", FCVAR_ARCHIVE);
    console_.register_cvar("bot_custom_names", "", "Comma-separated custom bot names", FCVAR_ARCHIVE);
    console_.register_cvar("cl_crosshair_color", "50 250 50", "CS crosshair RGB color", FCVAR_ARCHIVE);
    console_.register_cvar("cl_crosshair_size", "auto", "CS crosshair size (auto/small/medium/large)", FCVAR_ARCHIVE);
    console_.register_cvar("cl_crosshair_translucent", "1", "Translucent CS crosshair (0/1)", FCVAR_ARCHIVE);
    console_.register_cvar("hud_fastswitch", "1", "Immediately switch weapons when pressing slot keys (0/1)", FCVAR_ARCHIVE);

    console_.set_cvar_change_callback("volume", [this](const core::CVar& cv, std::string_view) {
        audio_.set_master_volume(cv.float_value);
    });
    console_.set_cvar_change_callback("snd_mute", [this](const core::CVar& cv, std::string_view) {
        audio_.set_muted(cv.as_bool());
    });

    console_.register_command("noclip", [this](const std::vector<std::string>& args) {
        const bool want_off = (args.size() >= 2 && (args[1] == "0" || args[1] == "false"));
        if (!want_off && !is_noclip() && !console_.get_bool("sv_cheats", false)) {
            console_.print("noclip requires sv_cheats 1.");
            return;
        }
        if (args.size() >= 2) {
            set_noclip(args[1] != "0" && args[1] != "false");
        } else {
            set_noclip(!is_noclip());
        }
        console_.print(std::string("noclip ") + (is_noclip() ? "ON" : "OFF"));
    }, "Toggle noclip flight mode (requires sv_cheats 1)");

    console_.register_command("map", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: map <mapname | path/to/map.bsp>");
            return;
        }
        std::string target = args[1];
        std::error_code ec;
        if (std::filesystem::is_regular_file(target, ec) && !ec) {
            auto r = load_bsp_file(target);
            if (!r) console_.print("Error loading map: " + r.error().message);
            return;
        }
        std::string clean = normalize_rel_key(target);
        if (clean.starts_with("maps/")) clean.erase(0, 5);
        if (clean.ends_with(".bsp")) clean.erase(clean.size() - 4);
        const std::string vfs_bsp = "maps/" + clean + ".bsp";
        if (auto host_bsp = vfs_.resolve_host_path(vfs_bsp); host_bsp) {
            auto r = load_bsp_file(*host_bsp);
            if (!r) console_.print("Error loading map: " + r.error().message);
            return;
        }
        for (const auto& dir : active_asset_dirs_) {
            const auto ci_cand = resolve_case_insensitive_in_dir(dir, vfs_bsp);
            if (!ci_cand.empty()) {
                auto r = load_bsp_file(ci_cand);
                if (!r) console_.print("Error loading map: " + r.error().message);
                return;
            }
        }
        if (auto mem_bsp = read_registered_asset(vfs_bsp); mem_bsp && !mem_bsp->empty()) {
            auto r = load_bsp_memory(*mem_bsp, active_asset_dirs_, clean + ".bsp");
            if (!r) console_.print("Error loading map: " + r.error().message);
            return;
        }
        // Defer to platform SAF map loader on Android if not found on local disk / VFS / PAK
        external_changelevel_request_ = clean;
        console_.print("Requesting map: " + clean + ".bsp");
    }, "Load a GoldSrc BSP v30 map from /valve/maps/");

    console_.register_command("exec", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: exec <config.cfg>");
            return;
        }
        std::vector<u8> raw_bytes;
        if (auto vb = vfs_.read_file(args[1]); vb && !vb.value().empty()) {
            raw_bytes = std::move(vb.value());
        } else if (auto hb = read_host_file(args[1]); hb && !hb.value().empty()) {
            raw_bytes = std::move(hb.value());
        } else {
            raw_bytes = read_ui_asset_bytes(args[1]);
        }
        if (raw_bytes.empty()) {
            console_.print("Could not exec: " + args[1]);
            return;
        }
        const std::string_view text(reinterpret_cast<const char*>(raw_bytes.data()), raw_bytes.size());
        const u32 count = console_.execute_config(text);
        console_.print("Executed " + std::to_string(count) + " lines from " + args[1]);
    }, "Execute a GoldSrc .cfg file");

    console_.register_command("status", [this](const std::vector<std::string>&) {
        console_.print(
            "Map: " + world_info_.map_name +
            " | Tris: " + std::to_string(world_info_.triangle_count) +
            " | PVS: " + (world_info_.has_pvs ? "available" : "none") +
            " | Entities: " + std::to_string(world_info_.interactive_entity_count) +
            " | Props: " + std::to_string(world_info_.studio_prop_count) +
            " | Sprites: " + std::to_string(world_info_.sprite_count) +
            " | Audio: " + std::string(audio_.backend_name())
        );
        if (net_server_.is_running()) {
            console_.print(net_server_.status_report());
        } else {
            console_.print(multiplayer_status_summary());
        }
    }, "Print current engine, map, and multiplayer status");

    console_.register_command("ent_fire", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: ent_fire <targetname>");
            return;
        }
        world_sim_.fire_target(args[1]);
        console_.print("Fired target: " + args[1]);
    }, "Trigger interactive map entities by targetname");

    console_.register_command("save", [this](const std::vector<std::string>& args) {
        const std::string slot = (args.size() >= 2 && !args[1].empty()) ? args[1] : "quicksave";
        auto res = save_game(slot);
        if (res) {
            console_.print("Saved game to slot '" + slot + "'.");
        } else {
            console_.print("save failed: " + res.error().message);
        }
    });

    console_.register_command("load", [this](const std::vector<std::string>& args) {
        const std::string slot = (args.size() >= 2 && !args[1].empty()) ? args[1] : "quicksave";
        auto res = load_game(slot);
        if (res) {
            console_.print("Loaded game from slot '" + slot + "'.");
        } else {
            console_.print("load failed: " + res.error().message);
        }
    });

    console_.register_command("vm_reset", [this](const std::vector<std::string>&) {
        console_.set_cvar("vm_rot_mode", "1");
        console_.set_cvar("vm_offset_x", "0.0");
        console_.set_cvar("vm_offset_y", "-1.0");
        console_.set_cvar("vm_offset_z", "0.0");
        console_.set_cvar("vm_pitch", "0.0");
        console_.set_cvar("vm_yaw", "0.0");
        console_.set_cvar("vm_roll", "0.0");
        console_.set_cvar("vm_scale", "1.0");
        console_.set_cvar("vm_fov", "74.0");
        console_.print("vm_reset: restored default viewmodel transform CVars.");
    });

    console_.register_command("vm_dump", [this](const std::vector<std::string>&) {
        const auto& spec = weapons_.active_spec();
        const int rm = static_cast<int>(console_.get_float("vm_rot_mode", 1.0f));
        auto fmt = [](f32 v) {
            char b[32];
            std::snprintf(b, sizeof(b), "%.2f", v);
            return std::string(b);
        };
        std::string hdr = std::string("vm_dump: ") + spec.display_name + " (" + spec.viewmodel_path +
                          ") mdl=" + (active_vm_is_mdl_ ? "YES" : "PROCEDURAL") +
                          " bones=" + std::to_string(active_vm_mdl_.bones.size()) +
                          " seqs=" + std::to_string(active_vm_mdl_.sequences.size()) +
                          " verts=" + std::to_string(scratch_vm_gpu_.size());
        console_.print(hdr);
        core::log_info("VMDebug", hdr);
        if (!scratch_vm_gpu_.empty()) {
            f32 mnx = 1e9f, mny = 1e9f, mnz = 1e9f, mxx = -1e9f, mxy = -1e9f, mxz = -1e9f;
            for (const auto& v : scratch_vm_gpu_) {
                mnx = std::min(mnx, v.pos[0]); mxx = std::max(mxx, v.pos[0]);
                mny = std::min(mny, v.pos[1]); mxy = std::max(mxy, v.pos[1]);
                mnz = std::min(mnz, v.pos[2]); mxz = std::max(mxz, v.pos[2]);
            }
            std::string bb = "  GPU BBox: X[" + fmt(mnx) + ".." + fmt(mxx) +
                             "] Y[" + fmt(mny) + ".." + fmt(mxy) +
                             "] Z[" + fmt(mnz) + ".." + fmt(mxz) + "]";
            console_.print(bb);
            core::log_info("VMDebug", bb);
        }
        if (!active_vm_mdl_.bones.empty()) {
            const auto& b0 = active_vm_mdl_.bones[0];
            std::string b0s = "  Bone0 '" + b0.name + "' rest pos=(" + fmt(b0.value[0]) + "," +
                              fmt(b0.value[1]) + "," + fmt(b0.value[2]) + ") rot=(" +
                              fmt(b0.value[3]) + "," + fmt(b0.value[4]) + "," + fmt(b0.value[5]) + ")";
            console_.print(b0s);
            core::log_info("VMDebug", b0s);
        }
        std::string cv = "  CVars: vm_rot_mode=" + std::to_string(rm) +
                         " ofs=(" + fmt(console_.get_float("vm_offset_x", 0.0f)) + "," +
                         fmt(console_.get_float("vm_offset_y", -1.0f)) + "," +
                         fmt(console_.get_float("vm_offset_z", 0.0f)) + ") euler=(" +
                         fmt(console_.get_float("vm_pitch", 0.0f)) + "," +
                         fmt(console_.get_float("vm_yaw", 0.0f)) + "," +
                         fmt(console_.get_float("vm_roll", 0.0f)) + ") fov=" +
                         fmt(console_.get_float("vm_fov", 74.0f)) + " scale=" +
                         fmt(console_.get_float("vm_scale", 1.0f));
        console_.print(cv);
        core::log_info("VMDebug", cv);
    });

    console_.register_command("ent_dump", [this](const std::vector<std::string>& args) {
        if (loaded_entities_.empty()) {
            console_.print("ent_dump: no entities loaded.");
            return;
        }
        const std::string filter = (args.size() >= 2) ? formats::to_lower_ascii(args[1]) : std::string{};
        u32 matched = 0;
        for (std::size_t i = 0; i < loaded_entities_.size(); ++i) {
            const auto& e = loaded_entities_[i];
            if (!filter.empty() && formats::to_lower_ascii(e.classname).find(filter) == std::string::npos) {
                continue;
            }
            std::vector<std::pair<std::string, std::string>> pairs(e.kv.begin(), e.kv.end());
            std::sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            std::string line = "[" + std::to_string(i) + "] " + e.classname;
            for (const auto& [k, v] : pairs) {
                if (k == "classname") continue;
                line += " | " + k + "=\"" + v + "\"";
            }
            console_.print(line);
            core::log_info("EntDump", line);
            ++matched;
        }
        console_.print("ent_dump: " + std::to_string(matched) + " / " + std::to_string(loaded_entities_.size()) + " entities.");
    }, "Print classname and all key/values for loaded map entities (optional classname filter)");

    console_.register_command("play", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: play <sound/path.wav>");
            return;
        }
        audio::SoundPlayDesc desc{};
        desc.clip_name = args[1];
        desc.volume = 0.9f;
        if (play_sound_auto(desc) == 0) {
            console_.print("Sound clip not found: " + args[1]);
        }
    }, "Play a registered sound clip");

    console_.register_command("load_server", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: load_server <path/to/hl.dll|libhl.so>");
            return;
        }
        auto r = load_server_library(args[1]);
        console_.print(r ? ("Loaded server DLL: " + args[1]) : ("Failed: " + r.error().message));
    }, "Load a GoldSrc server game library via C-ABI bridge");

    console_.register_command("load_client", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: load_client <path/to/client.dll|libclient.so>");
            return;
        }
        auto r = load_client_library(args[1]);
        console_.print(r ? ("Loaded client DLL: " + args[1]) : ("Failed: " + r.error().message));
    }, "Load a GoldSrc client game library via C-ABI bridge");

    console_.register_command("impulse", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: impulse <100 | 101>");
            return;
        }
        if (args[1] == "100") {
            toggle_flashlight();
        } else if (args[1] == "101") {
            if (mod_manifest_.kind == formats::ModKind::CounterStrike && mod_arsenal_.is_active()) {
                if (!console_.get_bool("sv_cheats", false)) {
                    console_.print("impulse 101 requires sv_cheats 1 in Counter-Strike.");
                    return;
                }
                mod_arsenal_.set_money(16000);
                play_sound_auto({"items/gunpickup2.wav", {}, false, 0.85f, 1.0f});
                trigger_screen_flash(0.20f, 0.85f, 0.30f, 0.28f);
                console_.print("impulse 101: Granted $16,000!");
                return;
            }
            health_f_ = 100.0f;
            suit_f_ = 100.0f;
            hud_health_ = 100;
            hud_suit_ = 100;
            flashlight_battery_ = 100.0f;
            player_dead_ = false;
            weapons_.set_mp5_grenades(10);
            for (u32 i = 0; i < static_cast<u32>(world::WeaponId::Count); ++i) {
                const auto id = static_cast<world::WeaponId>(i);
                const auto& sp = world::weapon_spec(id);
                weapons_.give_weapon(id, sp.max_reserve);
            }
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.85f, 1.0f});
            trigger_screen_flash(1.0f, 0.72f, 0.16f, 0.32f);
            console_.print("impulse 101: Full 10-weapon arsenal, ammo, 100 HP & 100 HEV granted!");
        }
    }, "GoldSrc impulse (100 = flashlight, 101 = full arsenal + HEV)");

    console_.register_command("god", [this](const std::vector<std::string>&) {
        god_mode_ = !god_mode_;
        console_.print(std::string("godmode ") + (god_mode_ ? "ON" : "OFF"));
    }, "Toggle player invulnerability");

    console_.register_command("hurt", [this](const std::vector<std::string>& args) {
        f32 dmg = 25.0f;
        if (args.size() >= 2) {
            try { dmg = std::stof(args[1]); } catch (...) {}
        }
        if (!std::isfinite(dmg) || dmg <= 0.0f) {
            console_.print("Usage: hurt <positive damage amount>");
            return;
        }
        dmg = std::clamp(dmg, 0.0f, 10000.0f);
        apply_damage(dmg, false);
        console_.print("Applied " + std::to_string(static_cast<int>(dmg)) + " damage (HP=" +
                       std::to_string(hud_health_) + ", HEV=" + std::to_string(hud_suit_) + ")");
    }, "Test damage and HEV armor absorption");

    console_.register_command("weapon", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: weapon <1..5>");
            return;
        }
        int slot = 1;
        try { slot = std::stoi(args[1]); } catch (...) {}
        if (slot >= 1 && slot <= 5) {
            select_weapon_slot(static_cast<u8>(slot));
        } else if (slot >= 6 && slot <= static_cast<int>(world::WeaponId::Count)) {
            select_weapon(static_cast<world::WeaponId>(slot - 1));
        }
    }, "Switch active weapon slot (1=Crowbar, 2=9mm, 3=.357, 4=Shotgun, 5=MP5)");

    console_.register_command("host", [this](const std::vector<std::string>& args) {
        u16 port = static_cast<u16>(std::clamp(static_cast<int>(console_.get_float("port", 27015.0f)), 1024, 65535));
        if (args.size() >= 2) {
            try { port = static_cast<u16>(std::clamp(std::stoi(args[1]), 1, 65535)); } catch (...) {}
        }
        const u32 maxp = static_cast<u32>(std::clamp(static_cast<int>(console_.get_float("maxplayers", 8.0f)), 1, 16));
        auto r = host_lan_server(port, maxp, console_.get_string("hostname", "GoldSrc Reborn LAN"));
        console_.print(r ? ("Hosting LAN server on " + net::detect_local_ipv4() + ":" + std::to_string(net_server_.bound_port()))
                         : ("Host failed: " + r.error().message));
    }, "Host a local LAN listen server (host [port])");

    console_.register_command("connect", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: connect <ip[:port]> [password]");
            return;
        }
        const std::string_view pw = (args.size() >= 3) ? std::string_view(args[2]) : std::string_view{};
        auto r = connect_to_server(args[1], pw);
        console_.print(r ? ("Connecting to " + args[1] + "...")
                         : ("Connect failed: " + r.error().message));
    }, "Connect to a GoldSrc Reborn LAN or non-VAC server");

    console_.register_command("disconnect", [this](const std::vector<std::string>&) {
        unload_world();
        console_.print("Disconnected from game.");
    }, "Leave the current game/server and return to the main menu");

    console_.register_command("say", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) return;
        std::string msg;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (i > 1) msg += ' ';
            msg += args[i];
        }
        send_chat_message(msg, false);
    }, "Send a multiplayer chat message");

    console_.register_command("say_team", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) return;
        std::string msg;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (i > 1) msg += ' ';
            msg += args[i];
        }
        send_chat_message(msg, true);
    }, "Send a team-only multiplayer chat message");

    console_.register_command("team", [this](const std::vector<std::string>& args) {
        if (!net_client_.is_connected()) {
            console_.print("Not connected to a multiplayer server.");
            return;
        }
        if (args.size() < 2) {
            console_.print("Usage: team <red|blue|spec|none>");
            return;
        }
        const std::string t = formats::to_lower_ascii(args[1]);
        net::TeamId tid = net::TeamId::None;
        if (t == "red" || t == "1") tid = net::TeamId::Red;
        else if (t == "blue" || t == "blu" || t == "2") tid = net::TeamId::Blue;
        else if (t == "spec" || t == "spectator" || t == "3") tid = net::TeamId::Spectator;
        net_client_.send_team_select(tid);
        console_.print("Requested team change: " + t);
    }, "Switch multiplayer team (red, blue, spec, none)");

    console_.register_command("spectate", [this](const std::vector<std::string>& args) {
        if (!net_client_.is_connected()) {
            console_.print("Not connected to a multiplayer server.");
            return;
        }
        bool en = true;
        if (args.size() >= 2) {
            en = (args[1] != "0" && args[1] != "off" && args[1] != "false");
        } else if (const auto* ls = net_client_.local_player_state(); ls != nullptr) {
            en = (ls->flags & net::kStateSpectating) == 0u;
        }
        net_client_.send_spectate(en);
        console_.print(std::string("Spectator mode ") + (en ? "ON" : "OFF"));
    }, "Toggle multiplayer spectator mode");

    console_.register_command("rcon", [this](const std::vector<std::string>& args) {
        if (!net_client_.is_connected()) {
            console_.print("Not connected to a multiplayer server.");
            return;
        }
        if (args.size() < 2) {
            console_.print("Usage: rcon <command...>");
            return;
        }
        std::string rcmd;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (i > 1) rcmd += ' ';
            rcmd += args[i];
        }
        net_client_.send_rcon(console_.get_string("rcon_password", ""), rcmd);
    }, "Send an authenticated RCON admin command to the server");

    console_.register_command("kick", [this](const std::vector<std::string>& args) {
        if (!net_server_.is_running() || args.size() < 2) {
            console_.print("Usage (host): kick <slot>");
            return;
        }
        try {
            const u8 slot = static_cast<u8>(std::clamp(std::stoi(args[1]), 0, 15));
            const bool ok = net_server_.kick_player(slot, "Kicked by host");
            console_.print(ok ? ("Kicked slot " + std::to_string(slot)) : "Slot not active.");
        } catch (...) {
            console_.print("Invalid slot number.");
        }
    }, "Kick a connected player slot (host only)");

    console_.register_command("mp_restart", [this](const std::vector<std::string>&) {
        if (!net_server_.is_running()) {
            console_.print("Only the host can restart the match.");
            return;
        }
        net_server_.restart_match();
        console_.print("Match restarted.");
    }, "Restart the active multiplayer match (host only)");

    console_.register_command("invite_code", [this](const std::vector<std::string>&) {
        if (!net_server_.is_running()) {
            console_.print("Host a server first to generate a lobby invite code.");
            return;
        }
        auto ip_parsed = net::NetAddress::parse(net::detect_local_ipv4(), net_server_.bound_port());
        const u32 ip_host = ip_parsed ? ip_parsed->ipv4_host : 0x7F000001u;
        const std::string code = net::encode_invite_code(ip_host, net_server_.bound_port(), 0x0813u);
        console_.print("Lobby Invite Code: " + code + "  (share with friends: join_code " + code + ")");
    }, "Generate a shareable GSR invite code for the hosted lobby");

    console_.register_command("join_code", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: join_code <GSR-XXXX-XXXX-XXXXX>");
            return;
        }
        net::NetAddress target{};
        u16 token = 0;
        if (!net::decode_invite_code(args[1], target, token)) {
            console_.print("Invalid invite code.");
            return;
        }
        auto r = connect_to_server(target.to_string());
        console_.print(r ? ("Joining invite " + target.to_string() + "...")
                         : ("Join failed: " + r.error().message));
    }, "Join a server using a GSR invite code");

    console_.register_command("lan_scan", [this](const std::vector<std::string>&) {
        start_lan_scan(net::kDefaultPort);
        console_.print("Scanning LAN (UDP 27015) for GoldSrc Reborn servers...");
    }, "Broadcast a LAN discovery ping");

    console_.register_command("scores", [this](const std::vector<std::string>&) {
        toggle_scoreboard();
    }, "Toggle multiplayer scoreboard overlay");

    console_.register_command("buy", [this](const std::vector<std::string>& args) {
        if (!mod_arsenal_.is_active()) {
            console_.print("Buy menu is active when a Counter-Strike or mod folder is loaded.");
            return;
        }
        if (args.size() < 2) {
            toggle_buy_menu();
            return;
        }
        std::string reason;
        if (!can_buy_now(reason)) {
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            console_.print(reason);
            return;
        }
        std::string item = formats::to_lower_ascii(args[1]);
        if (item == "vest") {
            if (hud_suit_ < 100 && mod_arsenal_.money() >= 650) {
                mod_arsenal_.add_money(-650);
                hud_suit_ = 100; suit_f_ = 100.0f;
                last_bought_vest_ = true;
                play_sound_auto({"items/ammopickup2.wav", {}, false, 0.72f, 1.0f});
                console_.print("Purchased Kevlar Vest (Cash: $" + std::to_string(mod_arsenal_.money()) + ")");
            } else {
                play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            }
            return;
        }
        if (item == "vesthelm") {
            const int cost = (hud_suit_ >= 100 && !cs_has_helmet_) ? 350 : 1000;
            if ((!cs_has_helmet_ || hud_suit_ < 100) && mod_arsenal_.money() >= cost) {
                mod_arsenal_.add_money(-cost);
                hud_suit_ = 100; suit_f_ = 100.0f; cs_has_helmet_ = true;
                last_bought_helmet_ = true;
                play_sound_auto({"items/ammopickup2.wav", {}, false, 0.72f, 1.0f});
                console_.print("Purchased Kevlar + Helmet (Cash: $" + std::to_string(mod_arsenal_.money()) + ")");
            } else {
                play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            }
            return;
        }
        if (item == "defuser") {
            if (cs_player_team_ == 2u && !cs_has_defuse_kit_ && mod_arsenal_.money() >= 200) {
                mod_arsenal_.add_money(-200);
                cs_has_defuse_kit_ = true;
                last_bought_defuser_ = true;
                play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
                console_.print("Purchased Defuse Kit (Cash: $" + std::to_string(mod_arsenal_.money()) + ")");
            } else {
                play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            }
            return;
        }
        if (item == "mp5") item = "weapon_mp5navy";
        else if (item == "hegren") item = "weapon_hegrenade";
        else if (item == "flash") item = "weapon_flashbang";
        else if (item == "sgren") item = "weapon_smokegrenade";
        else if (item.rfind("weapon_", 0) != 0) item = "weapon_" + item;
        if (mod_arsenal_.buy_weapon(item, cs_player_team_)) {
            if (const auto* d = mod_arsenal_.active_def()) {
                if (d->hud_slot == 1u) last_bought_primary_ = d->classname;
                else if (d->hud_slot == 2u) last_bought_secondary_ = d->classname;
            }
            upload_active_viewmodel();
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
            console_.print("Purchased " + item + " (Cash: $" + std::to_string(mod_arsenal_.money()) + ")");
        } else {
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            console_.print("Cannot buy " + item + " (insufficient cash, wrong team, or unknown weapon).");
        }
    }, "Open CS Buy Menu or buy a weapon (buy [ak47|m4a1|awp|deagle|...])");

    console_.register_command("give_mod", [this](const std::vector<std::string>& args) {
        if (!mod_arsenal_.is_active() || args.size() < 2) {
            console_.print("Usage: give_mod <weapon_classname>");
            return;
        }
        std::string item = formats::to_lower_ascii(args[1]);
        if (item.rfind("weapon_", 0) != 0) item = "weapon_" + item;
        if (mod_arsenal_.give_weapon(item, true)) {
            upload_active_viewmodel();
            console_.print("Equipped " + item);
        } else {
            console_.print("Unknown mod weapon: " + item);
        }
    }, "Give and equip a discovered mod weapon");

    console_.register_command("cs_team", [this](const std::vector<std::string>& args) {
        if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
            console_.print("cs_team is only available in Counter-Strike.");
            return;
        }
        if (args.size() < 2) {
            console_.print(std::string("Current CS team: ") + (cs_player_team_ == 1 ? "Terrorist" : "Counter-Terrorist"));
            return;
        }
        const std::string t = formats::to_lower_ascii(args[1]);
        const int opt = (t == "t" || t == "terrorist" || t == "1") ? 1 : 2;
        team_menu_select(opt);
    }, "Switch Counter-Strike team (cs_team <ct|t>)");

    console_.register_command("changelevel", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: changelevel <mapname>");
            return;
        }
        console_.execute_line("map " + args[1]);
    }, "Change the active map");

    console_.register_command("buyammo1", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active()) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        constexpr int kAmmoCost = 60;
        if (mod_arsenal_.money() >= kAmmoCost && mod_arsenal_.refill_slot_ammo(1u)) {
            mod_arsenal_.add_money(-kAmmoCost);
            play_sound_auto({"items/9mmclip1.wav", {}, false, 0.70f, 1.0f});
        } else {
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
        }
    }, "Buy primary weapon ammunition ($60)");

    console_.register_command("buyammo2", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active()) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        constexpr int kAmmoCost = 60;
        if (mod_arsenal_.money() >= kAmmoCost && mod_arsenal_.refill_slot_ammo(2u)) {
            mod_arsenal_.add_money(-kAmmoCost);
            play_sound_auto({"items/9mmclip1.wav", {}, false, 0.70f, 1.0f});
        } else {
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
        }
    }, "Buy secondary weapon ammunition ($60)");

    console_.register_command("buyequip", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active() || mod_arsenal_.profile() != world::ModProfile::CounterStrike) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        team_menu_open_ = false;
        buy_menu_open_ = true;
        buy_menu_category_ = 8;
        buy_menu_selected_ = 0;
        play_ui_sound(true);
    }, "Open CS Equipment Buy Menu");

    console_.register_command("rebuy", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active() || mod_arsenal_.profile() != world::ModProfile::CounterStrike) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        bool bought_any = false;
        if (last_bought_helmet_ && mod_arsenal_.money() >= 1000 && (!cs_has_helmet_ || hud_suit_ < 100)) {
            mod_arsenal_.add_money(-1000);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            cs_has_helmet_ = true;
            bought_any = true;
        } else if (last_bought_vest_ && mod_arsenal_.money() >= 650 && hud_suit_ < 100) {
            mod_arsenal_.add_money(-650);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            bought_any = true;
        }
        if (!last_bought_primary_.empty() && mod_arsenal_.buy_weapon(last_bought_primary_, cs_player_team_)) {
            bought_any = true;
        }
        if (!last_bought_secondary_.empty() && mod_arsenal_.buy_weapon(last_bought_secondary_, cs_player_team_)) {
            bought_any = true;
        }
        if (last_bought_defuser_ && cs_player_team_ == 2u && !cs_has_defuse_kit_ && mod_arsenal_.money() >= 200) {
            mod_arsenal_.add_money(-200);
            cs_has_defuse_kit_ = true;
            bought_any = true;
        }
        if (bought_any) {
            upload_active_viewmodel();
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
        }
    }, "Rebuy previous round CS equipment and weapons");

    console_.register_command("autobuy", [this](const std::vector<std::string>&) {
        if (!mod_arsenal_.is_active() || mod_arsenal_.profile() != world::ModProfile::CounterStrike) return;
        std::string reason;
        if (!can_buy_now(reason)) { play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f}); return; }
        bool bought_any = false;
        if (mod_arsenal_.money() >= 1000 && (!cs_has_helmet_ || hud_suit_ < 100)) {
            mod_arsenal_.add_money(-1000);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            cs_has_helmet_ = true;
            last_bought_helmet_ = true;
            bought_any = true;
        } else if (mod_arsenal_.money() >= 650 && hud_suit_ < 100) {
            mod_arsenal_.add_money(-650);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            last_bought_vest_ = true;
            bought_any = true;
        }
        const std::array<const char*, 3> pri_order = (cs_player_team_ == 2u)
            ? std::array<const char*, 3>{"weapon_m4a1", "weapon_famas", "weapon_mp5navy"}
            : std::array<const char*, 3>{"weapon_ak47", "weapon_galil", "weapon_mp5navy"};
        for (const char* w : pri_order) {
            if (mod_arsenal_.buy_weapon(w, cs_player_team_)) {
                last_bought_primary_ = w;
                bought_any = true;
                break;
            }
        }
        if (cs_player_team_ == 2u && !cs_has_defuse_kit_ && mod_arsenal_.money() >= 200) {
            mod_arsenal_.add_money(-200);
            cs_has_defuse_kit_ = true;
            last_bought_defuser_ = true;
            bought_any = true;
        }
        if (bought_any) {
            mod_arsenal_.refill_all_ammo();
            upload_active_viewmodel();
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
        }
    }, "Automatically buy optimal CS armor and primary weapon");

    console_.register_command("chooseteam", [this](const std::vector<std::string>&) {
        if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
            console_.print("chooseteam is only available in Counter-Strike.");
            return;
        }
        toggle_team_menu();
    }, "Open the Counter-Strike team selection menu");

    console_.register_command("jointeam", [this](const std::vector<std::string>& args) {
        if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
            console_.print("jointeam is only available in Counter-Strike.");
            return;
        }
        if (args.size() < 2) {
            toggle_team_menu();
            return;
        }
        int opt = 0;
        const std::string t = formats::to_lower_ascii(args[1]);
        if (t == "1" || t == "t" || t == "terrorist") opt = 1;
        else if (t == "2" || t == "ct" || t == "counter-terrorist") opt = 2;
        else if (t == "5" || t == "auto") opt = 5;
        else if (t == "6" || t == "spec" || t == "spectator") opt = 6;
        if (opt != 0) {
            team_menu_select(opt);
        }
    }, "Join a Counter-Strike team (1=T, 2=CT, 5=Auto, 6=Spectator)");

    console_.register_command("drop", [this](const std::vector<std::string>&) {
        (void)drop_active_weapon();
    }, "Drop the currently equipped weapon");

    console_.register_command("lastinv", [this](const std::vector<std::string>&) {
        (void)switch_last_weapon();
    }, "Switch to the last equipped weapon");

    for (int s = 1; s <= 5; ++s) {
        console_.register_command("slot" + std::to_string(s), [this, s](const std::vector<std::string>&) {
            if (buy_menu_open_) {
                (void)buy_menu_select_number(s);
                return;
            }
            if (team_menu_open_) {
                team_menu_select(s);
                return;
            }
            select_weapon_slot(static_cast<u8>(s));
        }, "Select HUD weapon slot " + std::to_string(s));
    }
    for (int s = 6; s <= 10; ++s) {
        console_.register_command("slot" + std::to_string(s), [this, s](const std::vector<std::string>&) {
            const int num = (s == 10) ? 0 : s;
            if (buy_menu_open_) {
                (void)buy_menu_select_number(num);
                return;
            }
            if (team_menu_open_) {
                team_menu_select(num);
                return;
            }
            if (s == 10) {
                select_weapon(world::WeaponId::Egon);
            } else {
                select_weapon(static_cast<world::WeaponId>(s - 1));
            }
        }, "Select HUD menu/weapon slot " + std::to_string(s));
    }

    console_.register_command("invnext", [this](const std::vector<std::string>&) {
        cycle_weapon(1);
    }, "Select next weapon");

    console_.register_command("invprev", [this](const std::vector<std::string>&) {
        cycle_weapon(-1);
    }, "Select previous weapon");

    // v0.8.17 Offline CS 1.6 Bots, Buyzone & Multiplayer Voice Chat CVars / Commands
    console_.register_cvar("bot_quota", "0", "Number of offline CS bots to maintain");
    console_.register_cvar("bot_difficulty", "1", "CS bot difficulty (0=Easy, 1=Normal, 2=Hard, 3=Expert)");
    console_.register_cvar("bot_stop", "0", "Freeze CS bot movement and combat");
    console_.register_cvar("bot_freeze", "0", "Freeze CS bot movement while allowing aim");
    console_.register_cvar("bot_debug", "0", "Bot AI debug overlay (0=Off, 1=HUD+Paths/LKP, 2=+NavGraph)");
    console_.register_cvar("ai_debug_studio", "0", "Rust AI Debug Studio 3D overlays & Bot Camera bridge (0=Off, 1=On, F4)");

    console_.register_command("ai_studio", [this](const std::vector<std::string>&) {
        toggle_ai_debug_studio();
    }, "Toggle the interactive AI Debug Studio (F4)");

    console_.register_command("ai_studio_cam", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            ai_debug_studio_cycle_cam();
            return;
        }
        const std::string m = formats::to_lower_ascii(args[1]);
        if (m == "player" || m == "0") ai_studio_cam_mode_ = AiStudioCamMode::Player;
        else if (m == "pov" || m == "1st" || m == "1") ai_studio_cam_mode_ = AiStudioCamMode::BotFirstPerson;
        else if (m == "chase" || m == "3rd" || m == "2") ai_studio_cam_mode_ = AiStudioCamMode::BotChase;
        else if (m == "free" || m == "3") ai_studio_cam_mode_ = AiStudioCamMode::FreeCam;
    }, "Set AI Debug Studio camera mode (player|pov|chase|free)");

    console_.register_command("ai_studio_bot", [this](const std::vector<std::string>& args) {
        if (args.size() < 2 || args[1] == "next") {
            ai_debug_studio_cycle_bot(1);
        } else if (args[1] == "prev") {
            ai_debug_studio_cycle_bot(-1);
        } else {
            ai_studio_bot_idx_ = std::max(0, std::atoi(args[1].c_str()));
        }
    }, "Select bot in AI Debug Studio (next|prev|<slot>)");

    console_.register_command("ai_studio_conf", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) return;
        const std::string v = formats::to_lower_ascii(args[1]);
        const i32 bid = (ai_studio_bot_idx_ >= 0 && ai_studio_bot_idx_ < static_cast<int>(cs_match_.bots().size()))
            ? cs_match_.bots()[static_cast<std::size_t>(ai_studio_bot_idx_)].id
            : -1;
        if (v == "auto" || v == "reset" || v == "-1") {
            cs_match_.set_bot_confidence_override(bid, -1.0f);
        } else {
            const f32 raw = static_cast<f32>(std::atof(v.c_str()));
            const f32 norm = (raw > 1.0f) ? (raw / 100.0f) : raw;
            cs_match_.set_bot_confidence_override(bid, std::clamp(norm, 0.0f, 1.0f));
        }
    }, "Override selected bot Dynamic Confidence (auto | 0..100)");

    console_.register_command("ai_studio_ping", [this](const std::vector<std::string>&) {
        const Vec3 src_g = ai_studio_cam_active_
            ? physics::BspCollisionWorld::yup_to_goldsrc(ai_studio_cam_eye_yup_)
            : player_.origin_goldsrc();
        const u8 ping_team = (mod_manifest_.kind == formats::ModKind::CounterStrike)
            ? cs_player_team_
            : world::kCsTeamNone;
        cs_match_.emit_ai_sound(&collision_, ai::SoundEvent{
            src_g, 0, ping_team, ai::SoundKind::GunshotRifle, 1200.0f, 0.0f
        });
        console_.print("AI Studio: Injected test gunshot sound ping at camera.");
    }, "Inject a test sound event at the active camera to test bot hearing");
    console_.register_cvar("mp_buyanywhere", "0", "Allow buying outside CS buy zones");
    console_.register_cvar("sv_autobunnyhopping", "0", "Allow automatic bunnyhopping when holding jump (0/1)");
    console_.register_cvar("sv_voiceenable", "1", "Enable server voice chat relay");
    console_.register_cvar("voice_enable", "1", "Enable client voice chat playback and transmission");
    console_.register_cvar("voice_scale", "1.0", "Voice chat output volume multiplier");

    console_.register_command("bot_add", [this](const std::vector<std::string>& args) {
        const bool is_cs = (mod_manifest_.kind == formats::ModKind::CounterStrike);
        if (!is_cs && is_hl1_campaign_map(world_info_.map_name)) {
            console_.print("Bots are disabled in Half-Life single-player campaign maps.");
            return;
        }
        if (!is_cs && !cs_match_.is_deathmatch_mode()) {
            cs_match_.set_deathmatch_mode(true);
        }
        u8 team = world::kCsTeamNone;
        if (is_cs && args.size() >= 2) {
            const std::string t = formats::to_lower_ascii(args[1]);
            if (t == "t" || t == "1" || t == "terrorist") team = world::kCsTeamT;
            else if (t == "ct" || t == "2" || t == "counter-terrorist") team = world::kCsTeamCT;
        }
        const bool spawn_alive = !is_cs || cs_round_.is_freeze_time() || cs_round_elapsed_s_ < 15.0f || cs_match_.bots().empty();
        const u8 local_team = is_cs ? cs_player_team_ : world::kCsTeamNone;
        const i32 id = cs_match_.add_bot(team, local_team, spawn_alive);
        if (id > 0) {
            const int n = static_cast<int>(cs_match_.bots().size());
            console_.set_cvar("bot_quota", std::to_string(n));
            console_.print(std::string(is_cs ? "Added CS bot #" : "Added Deathmatch bot #") +
                           std::to_string(id) + " (total=" + std::to_string(n) + ")");
        }
    }, "Add an offline bot (CS: optional t/ct; HL1 DM: FFA bot)");

    console_.register_command("bot_add_t", [this](const std::vector<std::string>&) {
        if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
            console_.print("bot_add_t is a Counter-Strike command. Use 'bot_add' in Half-Life Deathmatch.");
            return;
        }
        const bool spawn_alive = cs_round_.is_freeze_time() || cs_round_elapsed_s_ < 15.0f || cs_match_.bots().empty();
        const i32 id = cs_match_.add_bot(world::kCsTeamT, cs_player_team_, spawn_alive);
        if (id > 0) {
            const int n = static_cast<int>(cs_match_.bots().size());
            console_.set_cvar("bot_quota", std::to_string(n));
            console_.print("Added Terrorist bot #" + std::to_string(id));
        }
    }, "Add an offline Terrorist bot (Counter-Strike only)");

    console_.register_command("bot_add_ct", [this](const std::vector<std::string>&) {
        if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
            console_.print("bot_add_ct is a Counter-Strike command. Use 'bot_add' in Half-Life Deathmatch.");
            return;
        }
        const bool spawn_alive = cs_round_.is_freeze_time() || cs_round_elapsed_s_ < 15.0f || cs_match_.bots().empty();
        const i32 id = cs_match_.add_bot(world::kCsTeamCT, cs_player_team_, spawn_alive);
        if (id > 0) {
            const int n = static_cast<int>(cs_match_.bots().size());
            console_.set_cvar("bot_quota", std::to_string(n));
            console_.print("Added Counter-Terrorist bot #" + std::to_string(id));
        }
    }, "Add an offline Counter-Terrorist bot (Counter-Strike only)");

    console_.register_command("bot_kick", [this](const std::vector<std::string>& args) {
        const std::string filt = args.size() >= 2 ? args[1] : "";
        const int removed = cs_match_.kick_bots(filt);
        const int n = static_cast<int>(cs_match_.bots().size());
        console_.set_cvar("bot_quota", std::to_string(n));
        console_.print("Kicked " + std::to_string(removed) + " bot(s).");
    }, "Kick offline bots (all, t, ct, or name)");

    console_.register_command("bot_kill", [this](const std::vector<std::string>&) {
        const int killed = cs_match_.kill_all_bots();
        console_.print("Slain " + std::to_string(killed) + " bot(s).");
    }, "Slay all living offline bots");

    console_.register_command("bot_knives_only", [this](const std::vector<std::string>&) {
        cs_match_.set_bot_knives_only(true);
        cs_match_.set_bot_pistols_only(false);
        const bool is_cs = (mod_manifest_.kind == formats::ModKind::CounterStrike);
        console_.print(is_cs ? "Bots restricted to knives only." : "Bots restricted to crowbars only.");
    }, "Restrict offline bots to melee only (CS: knives, HL1 DM: crowbars)");

    console_.register_command("bot_pistols_only", [this](const std::vector<std::string>&) {
        cs_match_.set_bot_knives_only(false);
        cs_match_.set_bot_pistols_only(true);
        console_.print("Bots restricted to pistols only.");
    }, "Restrict offline bots to pistols only");

    console_.register_command("bot_all_weapons", [this](const std::vector<std::string>&) {
        cs_match_.set_bot_knives_only(false);
        cs_match_.set_bot_pistols_only(false);
        console_.print("Bots allowed to use all weapons.");
    }, "Allow offline bots to buy and use all weapons");

    console_.register_command("+voicerecord", [this](const std::vector<std::string>&) {
        set_voice_push_to_talk(true);
    }, "Begin push-to-talk voice transmission");

    console_.register_command("-voicerecord", [this](const std::vector<std::string>&) {
        set_voice_push_to_talk(false);
    }, "End push-to-talk voice transmission");

    console_.register_command("kill", [this](const std::vector<std::string>&) {
        const bool prev_god = god_mode_;
        god_mode_ = false;
        apply_damage(10000.0f, true);
        god_mode_ = prev_god;
    }, "Commit suicide");

    console_.register_command("alias", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Defined aliases (" + std::to_string(console_aliases_.size()) + "):");
            for (const auto& [k, v] : console_aliases_) {
                console_.print("  " + k + " = \"" + v + "\"");
            }
            return;
        }
        const std::string name = formats::to_lower_ascii(args[1]);
        if (args.size() == 2) {
            auto it = console_aliases_.find(name);
            console_.print(it != console_aliases_.end() ? (name + " = \"" + it->second + "\"") : ("Unknown alias: " + name));
            return;
        }
        if (console_.has_command(name) && console_aliases_.find(name) == console_aliases_.end()) {
            console_.print("Cannot alias built-in command: " + name);
            return;
        }
        std::string body;
        for (std::size_t i = 2; i < args.size(); ++i) {
            if (i > 2) body.push_back(' ');
            body += args[i];
        }
        console_aliases_[name] = body;
        console_.register_command(name, [this, name](const std::vector<std::string>&) {
            constexpr int kMaxAliasDepth = 16;
            if (alias_exec_depth_ >= kMaxAliasDepth) {
                console_.print("Alias recursion limit reached for '" + name + "'.");
                return;
            }
            if (auto it = console_aliases_.find(name); it != console_aliases_.end()) {
                const std::string cmd_copy = it->second;
                ++alias_exec_depth_;
                console_.execute_line(cmd_copy);
                --alias_exec_depth_;
            }
        }, "User console alias");
    }, "Create or inspect a GoldSrc console alias");

    // GoldSrc +/- hold action command pairs
    auto reg_hold_pair = [this](const char* name, int BoundActionState::* field, const char* desc) {
        console_.register_command(std::string("+") + name, [this, field](const std::vector<std::string>&) {
            ++(bound_actions_.*field);
        }, std::string("Begin ") + desc);
        console_.register_command(std::string("-") + name, [this, field](const std::vector<std::string>&) {
            int& ref = bound_actions_.*field;
            if (ref > 0) --ref;
        }, std::string("End ") + desc);
    };
    reg_hold_pair("forward",   &BoundActionState::forward,    "moving forward");
    reg_hold_pair("back",      &BoundActionState::back,       "moving backward");
    reg_hold_pair("moveleft",  &BoundActionState::moveleft,   "strafing left");
    reg_hold_pair("moveright", &BoundActionState::moveright,  "strafing right");
    reg_hold_pair("moveup",    &BoundActionState::moveup,     "swimming/flying up");
    reg_hold_pair("movedown",  &BoundActionState::movedown,   "swimming/flying down");
    reg_hold_pair("jump",      &BoundActionState::jump,       "jumping");
    reg_hold_pair("duck",      &BoundActionState::duck,       "crouching");
    reg_hold_pair("speed",     &BoundActionState::speed,      "walking / speed modifier");
    reg_hold_pair("use",       &BoundActionState::use,        "using world entity");
    reg_hold_pair("attack",    &BoundActionState::attack,     "primary weapon fire");
    reg_hold_pair("attack2",   &BoundActionState::attack2,    "secondary weapon fire");
    reg_hold_pair("reload",    &BoundActionState::reload,     "weapon reload");
    reg_hold_pair("left",      &BoundActionState::turn_left,  "turning view left");
    reg_hold_pair("right",     &BoundActionState::turn_right, "turning view right");
    reg_hold_pair("lookup",    &BoundActionState::look_up,    "looking up");
    reg_hold_pair("lookdown",  &BoundActionState::look_down,  "looking down");

    console_.register_command("+showscores", [this](const std::vector<std::string>&) {
        set_scoreboard_visible(true);
    }, "Show multiplayer/match scoreboard");
    console_.register_command("-showscores", [this](const std::vector<std::string>&) {
        set_scoreboard_visible(false);
    }, "Hide multiplayer/match scoreboard");

    console_.register_command("messagemode", [this](const std::vector<std::string>&) {
        if (is_multiplayer_connected() || is_hosting_server()) {
            clear_held_key_binds();
            open_chat_input(false);
        }
    }, "Open multiplayer global chat prompt");
    console_.register_command("messagemode2", [this](const std::vector<std::string>&) {
        if (is_multiplayer_connected() || is_hosting_server()) {
            clear_held_key_binds();
            open_chat_input(true);
        }
    }, "Open multiplayer team chat prompt");

    console_.register_command("bind", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Key bindings (" + std::to_string(key_binds_.size()) + "):");
            std::vector<std::pair<std::string, std::string>> sorted(key_binds_.begin(), key_binds_.end());
            std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (const auto& [k, v] : sorted) {
                console_.print("  \"" + k + "\" = \"" + v + "\"");
            }
            return;
        }
        const std::string key = formats::to_lower_ascii(args[1]);
        if (args.size() == 2) {
            auto it = key_binds_.find(key);
            console_.print(it != key_binds_.end() ? ("\"" + key + "\" = \"" + it->second + "\"") : ("\"" + key + "\" is not bound"));
            return;
        }
        std::string cmd;
        for (std::size_t i = 2; i < args.size(); ++i) {
            if (i > 2) cmd.push_back(' ');
            cmd += args[i];
        }
        bind_key(key, cmd);
    }, "Bind a key to a GoldSrc console command");

    console_.register_command("unbind", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Usage: unbind <key>");
            return;
        }
        if (!unbind_key(args[1])) {
            console_.print("\"" + formats::to_lower_ascii(args[1]) + "\" is not bound");
        }
    }, "Unbind a key");

    console_.register_command("unbindall", [this](const std::vector<std::string>&) {
        unbind_all_keys();
    }, "Unbind all keys");

    console_.register_command("binddefaults", [this](const std::vector<std::string>&) {
        reset_default_key_binds();
        console_.print("Restored default GoldSrc key bindings.");
    }, "Restore default GoldSrc key bindings");

    console_.register_command("writecfg", [this](const std::vector<std::string>& args) {
        std::string fname = (args.size() >= 2 && !args[1].empty()) ? args[1] : "gsr_config.cfg";
        if (fname.find('.') == std::string::npos) {
            fname += ".cfg";
        }
        const std::string payload = serialize_config_cfg();
        const std::span<const u8> bytes(reinterpret_cast<const u8*>(payload.data()), payload.size());
        if (auto wres = vfs_.write_file(fname, bytes); wres) {
            console_.print("Wrote configuration to " + fname);
        } else {
            console_.print("Failed writing " + fname + ": " + wres.error().message);
        }
    }, "Write archived CVars and key bindings to a .cfg file in the active mod directory");

    console_.register_command("cvarlist", [this](const std::vector<std::string>& args) {
        const std::string filter = (args.size() >= 2) ? formats::to_lower_ascii(args[1]) : std::string{};
        std::vector<core::CVar> list;
        console_.with_cvar_map([&](const auto& m) {
            for (const auto& [name, cv] : m) {
                if (filter.empty() || name.find(filter) != std::string::npos) {
                    list.push_back(cv);
                }
            }
        });
        std::sort(list.begin(), list.end(), [](const core::CVar& a, const core::CVar& b) { return a.name < b.name; });
        for (const auto& cv : list) {
            const std::string val = cv.has_flag(core::FCVAR_PROTECTED)
                                        ? (cv.value.empty() ? "" : "***PROTECTED***")
                                        : cv.value;
            std::string tags;
            if (cv.has_flag(core::FCVAR_ARCHIVE))  tags += "a";
            if (cv.has_flag(core::FCVAR_SERVER))   tags += "s";
            if (cv.has_flag(core::FCVAR_USERINFO)) tags += "u";
            if (cv.has_flag(core::FCVAR_CHEAT))    tags += "c";
            console_.print("  " + cv.name + " = \"" + val + "\"" + (tags.empty() ? "" : (" [" + tags + "]")));
        }
        console_.print("Total matching CVars: " + std::to_string(list.size()));
    }, "List registered CVars and flags");

    console_.register_command("cmdlist", [this](const std::vector<std::string>& args) {
        const std::string filter = (args.size() >= 2) ? formats::to_lower_ascii(args[1]) : std::string{};
        const auto names = console_.list_command_names();
        std::size_t shown = 0;
        for (const auto& n : names) {
            if (filter.empty() || n.find(filter) != std::string::npos) {
                console_.print("  " + n);
                ++shown;
            }
        }
        console_.print("Total matching commands: " + std::to_string(shown));
    }, "List registered console commands");

    console_.register_command("mod_info", [this](const std::vector<std::string>&) {
        console_.print("Mod: " + mod_manifest_.game_title + " (dir=" + mod_manifest_.mod_dir_name +
                       ", fallback=" + mod_manifest_.fallback_dir +
                       ", weapons=" + std::to_string(mod_arsenal_.catalog().size()) + ")");
    }, "Display detected GoldSrc mod manifest and discovered weapons");
}


namespace {

std::string normalize_bind_key_name(std::string_view key_name) {
    std::string k = formats::to_lower_ascii(key_name);
    while (!k.empty() && std::isspace(static_cast<unsigned char>(k.front()))) k.erase(k.begin());
    while (!k.empty() && std::isspace(static_cast<unsigned char>(k.back()))) k.pop_back();
    if (k == "control" || k == "lctrl" || k == "rctrl") return "ctrl";
    if (k == "lshift" || k == "rshift") return "shift";
    if (k == "lalt" || k == "ralt") return "alt";
    if (k == "return" || k == "kp_enter") return "enter";
    if (k == "up") return "uparrow";
    if (k == "down") return "downarrow";
    if (k == "left") return "leftarrow";
    if (k == "right") return "rightarrow";
    if (k == "escape") return "esc";
    return k;
}

std::string build_release_command_for_bind(std::string_view bound_cmd) {
    std::string release_line;
    std::string cur;
    bool in_quotes = false;
    auto flush_sub = [&](std::string_view sub) {
        std::size_t i = 0;
        while (i < sub.size() && std::isspace(static_cast<unsigned char>(sub[i]))) ++i;
        if (i < sub.size() && sub[i] == '+') {
            if (!release_line.empty()) release_line += "; ";
            release_line.push_back('-');
            release_line.append(sub.substr(i + 1u));
        }
    };
    for (std::size_t i = 0; i < bound_cmd.size(); ++i) {
        const char c = bound_cmd[i];
        if (c == '"') {
            in_quotes = !in_quotes;
            cur.push_back(c);
        } else if (!in_quotes && c == ';') {
            flush_sub(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) {
        flush_sub(cur);
    }
    return release_line;
}

} // namespace

void Engine::reset_default_key_binds() {
    clear_held_key_binds();
    key_binds_.clear();
    key_binds_["w"]          = "+forward";
    key_binds_["uparrow"]    = "+forward";
    key_binds_["s"]          = "+back";
    key_binds_["downarrow"]  = "+back";
    key_binds_["a"]          = "+moveleft";
    key_binds_["leftarrow"]  = "+moveleft";
    key_binds_["d"]          = "+moveright";
    key_binds_["rightarrow"] = "+moveright";
    key_binds_["space"]      = "+jump";
    key_binds_["ctrl"]       = "+duck";
    key_binds_["c"]          = "+duck";
    key_binds_["shift"]      = "+speed";
    key_binds_["e"]          = "+use";
    key_binds_["r"]          = "+reload";
    key_binds_["mouse1"]     = "+attack";
    key_binds_["enter"]      = "+attack";
    key_binds_["mouse2"]     = "+attack2";
    key_binds_["mwheelup"]   = "invprev";
    key_binds_["mwheeldown"] = "invnext";
    key_binds_["tab"]        = "+showscores";
    key_binds_["k"]          = "+voicerecord";
    key_binds_["f"]          = "impulse 100";
    key_binds_["b"]          = "buy";
    key_binds_["m"]          = "chooseteam";
    key_binds_["g"]          = "drop";
    key_binds_["q"]          = "lastinv";
    key_binds_["y"]          = "messagemode";
    key_binds_["u"]          = "messagemode2";
    key_binds_["v"]          = "noclip";
    key_binds_["1"]          = "slot1";
    key_binds_["2"]          = "slot2";
    key_binds_["3"]          = "slot3";
    key_binds_["4"]          = "slot4";
    key_binds_["5"]          = "slot5";
    key_binds_["6"]          = "slot6";
    key_binds_["7"]          = "slot7";
    key_binds_["8"]          = "slot8";
    key_binds_["9"]          = "slot9";
    key_binds_["0"]          = "slot10";
    key_binds_["f6"]         = "save quicksave";
    key_binds_["f9"]         = "load quicksave";
}

void Engine::bind_key(std::string_view key_name, std::string_view command) {
    const std::string key = normalize_bind_key_name(key_name);
    if (key.empty()) return;
    if (held_bound_keys_.erase(key) > 0u) {
        if (const auto old_it = key_binds_.find(key); old_it != key_binds_.end()) {
            const std::string rel = build_release_command_for_bind(old_it->second);
            if (!rel.empty()) (void)console_.execute_line(rel);
        }
    }
    key_binds_[key] = std::string(command);
}

bool Engine::unbind_key(std::string_view key_name) {
    const std::string key = normalize_bind_key_name(key_name);
    if (key.empty()) return false;
    const auto it = key_binds_.find(key);
    if (it == key_binds_.end()) return false;
    if (held_bound_keys_.erase(key) > 0u) {
        const std::string rel = build_release_command_for_bind(it->second);
        if (!rel.empty()) (void)console_.execute_line(rel);
    }
    key_binds_.erase(it);
    return true;
}

void Engine::unbind_all_keys() {
    clear_held_key_binds();
    key_binds_.clear();
}

std::string Engine::get_key_binding(std::string_view key_name) const {
    const std::string key = normalize_bind_key_name(key_name);
    const auto it = key_binds_.find(key);
    return (it != key_binds_.end()) ? it->second : std::string{};
}

std::string Engine::serialize_key_bindings() const {
    std::vector<std::pair<std::string, std::string>> sorted(key_binds_.begin(), key_binds_.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string out;
    for (const auto& [k, v] : sorted) {
        out += "bind \"";
        out += k;
        out += "\" \"";
        for (char c : v) {
            if (c != '"' && c != '\r' && c != '\n') out.push_back(c);
        }
        out += "\"\n";
    }
    return out;
}

std::string Engine::serialize_config_cfg() const {
    std::string out = "// Generated by GoldSrc Reborn\nunbindall\n";
    out += serialize_key_bindings();
    out += console_.serialize_archived_cvars();
    return out;
}

bool Engine::handle_key_event(std::string_view key_name, bool pressed) {
    const std::string key = normalize_bind_key_name(key_name);
    if (key.empty()) return false;

    const auto it = key_binds_.find(key);
    if (it == key_binds_.end() || it->second.empty()) {
        if (!pressed) {
            held_bound_keys_.erase(key);
        }
        return false;
    }

    if (pressed) {
        if (!held_bound_keys_.insert(key).second) {
            return true; // Ignore OS auto-repeat while key is already held
        }
        const std::string cmd_copy = it->second;
        (void)console_.execute_line(cmd_copy);
        return true;
    }

    if (held_bound_keys_.erase(key) == 0u) {
        return false;
    }
    const std::string release_cmd = build_release_command_for_bind(it->second);
    if (!release_cmd.empty()) {
        (void)console_.execute_line(release_cmd);
    }
    return true;
}

bool Engine::handle_mouse_wheel(int delta) {
    if (delta == 0) return false;
    const std::string_view key = (delta > 0) ? "mwheelup" : "mwheeldown";
    held_bound_keys_.erase(std::string(key));
    if (!handle_key_event(key, true)) {
        return false;
    }
    pending_wheel_releases_.emplace_back(key);
    return true;
}

void Engine::clear_held_key_binds() noexcept {
    held_bound_keys_.clear();
    pending_wheel_releases_.clear();
    bound_actions_ = BoundActionState{};
    bound_view_dyaw_rad_ = 0.0f;
    bound_view_dpitch_rad_ = 0.0f;
    scoreboard_open_ = false;
    voice_ptt_active_ = false;
}

bool Engine::take_bound_view_angle_delta(f32& out_dyaw_rad, f32& out_dpitch_rad) noexcept {
    if (std::abs(bound_view_dyaw_rad_) <= 1e-6f && std::abs(bound_view_dpitch_rad_) <= 1e-6f) {
        out_dyaw_rad = 0.0f;
        out_dpitch_rad = 0.0f;
        return false;
    }
    out_dyaw_rad = bound_view_dyaw_rad_;
    out_dpitch_rad = bound_view_dpitch_rad_;
    bound_view_dyaw_rad_ = 0.0f;
    bound_view_dpitch_rad_ = 0.0f;
    return true;
}

bool Engine::execute_command(std::string_view line) {
    return console_.execute_line(line);
}

void Engine::console_append_char(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc >= 32u && uc < 127u && console_input_.size() < 256u) {
        console_input_.push_back(c);
        console_history_cursor_ = -1;
    }
}

void Engine::console_backspace() {
    if (!console_input_.empty()) {
        console_input_.pop_back();
        console_history_cursor_ = -1;
    }
}

void Engine::console_autocomplete_input() {
    if (console_input_.empty()) {
        return;
    }
    std::size_t first = 0;
    while (first < console_input_.size() && std::isspace(static_cast<unsigned char>(console_input_[first]))) ++first;
    if (console_input_.find(' ', first) != std::string::npos) {
        return;
    }
    const std::string prefix = console_input_.substr(first);
    const auto matches = console_.autocomplete(prefix);
    if (matches.empty()) {
        return;
    }
    if (matches.size() == 1u) {
        console_input_ = matches.front() + " ";
        return;
    }
    std::string lcp = matches.front();
    for (std::size_t i = 1; i < matches.size(); ++i) {
        std::size_t k = 0;
        while (k < lcp.size() && k < matches[i].size() && lcp[k] == matches[i][k]) ++k;
        lcp.resize(k);
    }
    if (lcp.size() > prefix.size()) {
        console_input_ = lcp;
    }
    std::string summary;
    const std::size_t cap = std::min<std::size_t>(matches.size(), 12u);
    for (std::size_t i = 0; i < cap; ++i) {
        if (i > 0) summary += "  ";
        summary += matches[i];
    }
    if (matches.size() > cap) {
        summary += "  (+" + std::to_string(matches.size() - cap) + " more)";
    }
    console_.print("] " + prefix + "* -> " + summary);
}

void Engine::console_history_navigate(int delta) {
    const auto hist = console_.input_history();
    if (hist.empty() || delta == 0) {
        return;
    }
    const int n = static_cast<int>(hist.size());
    if (console_history_cursor_ < 0) {
        console_history_cursor_ = (delta < 0) ? (n - 1) : 0;
    } else {
        console_history_cursor_ = std::clamp(console_history_cursor_ + delta, 0, n);
    }
    if (console_history_cursor_ >= 0 && console_history_cursor_ < n) {
        console_input_ = hist[static_cast<std::size_t>(console_history_cursor_)];
    } else {
        console_input_.clear();
        console_history_cursor_ = -1;
    }
}

void Engine::console_submit_input() {
    if (console_input_.empty()) {
        return;
    }
    const std::string cmd = std::move(console_input_);
    console_input_.clear();
    console_history_cursor_ = -1;
    console_.record_input_history(cmd);
    console_.print("] " + cmd);
    (void)execute_command(cmd);
}

void Engine::console_clear_input() {
    console_input_.clear();
    console_history_cursor_ = -1;
}


} // namespace gsr::runtime
