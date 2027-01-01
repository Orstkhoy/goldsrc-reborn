#include "desktop_common.hpp"
#include "play_recorder.hpp"
#include "replay_playback.hpp"

#ifndef GSR_VERSION_LABEL
#define GSR_VERSION_LABEL "v0.11.5.1"
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::atomic<bool> g_dedicated_stop{false};

void handle_dedicated_signal(int) {
    g_dedicated_stop.store(true, std::memory_order_relaxed);
}

// Route HD texture / pack startup commands before Engine::initialize loads initial_map_path,
// while preserving all other startup commands for post-config execution.
void split_pre_world_startup_cmd(
    std::string_view cmd_line,
    std::vector<std::string>& pre_world_cmds,
    std::vector<std::string>& post_world_cmds
) {
    std::vector<std::string> stmts;
    std::string cur;
    bool in_quotes = false;
    for (std::size_t i = 0; i < cmd_line.size(); ++i) {
        const char c = cmd_line[i];
        if (c == '"') {
            in_quotes = !in_quotes;
            cur.push_back(c);
        } else if (!in_quotes && c == ';') {
            if (!cur.empty()) {
                stmts.push_back(std::move(cur));
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) {
        stmts.push_back(std::move(cur));
    }
    if (in_quotes) {
        post_world_cmds.emplace_back(cmd_line);
        return;
    }

    for (std::string& stmt : stmts) {
        std::size_t s = 0;
        while (s < stmt.size() && std::isspace(static_cast<unsigned char>(stmt[s]))) ++s;
        if (s >= stmt.size()) continue;
        std::size_t e = s;
        while (e < stmt.size() && !std::isspace(static_cast<unsigned char>(stmt[e])) && stmt[e] != '"') ++e;
        std::string head;
        head.reserve(e - s);
        for (std::size_t k = s; k < e; ++k) {
            head.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(stmt[k]))));
        }
        if (head == "hd_pack" || head == "r_hd_textures") {
            pre_world_cmds.push_back(std::move(stmt));
        } else {
            post_world_cmds.push_back(std::move(stmt));
        }
    }
}

void print_usage() {
    std::cout
        << "GoldSrc Reborn " GSR_VERSION_LABEL " - GoldSrc-compatible Engine\n"
        << "Usage: goldsrc_reborn [map.bsp] [options]\n"
        << "  --map=<path/to/map.bsp>        Launch directly into a GoldSrc BSP v30 map\n"
        << "  --host                         Host a LAN listen server on startup (UDP 27015)\n"
        << "  --dedicated                    Run a headless 60 Hz dedicated UDP server\n"
        << "  --port=<port>                  UDP port for --host / --dedicated (default: 27015)\n"
        << "  --connect=<ip[:port]>          Connect to a multiplayer server on startup\n"
        << "  --name=<player>                Set multiplayer player name\n"
        << "  --cmd=\"<console commands>\"     Execute GoldSrc console commands on startup\n"
        << "  --exec=<file.cfg>              Execute a GoldSrc .cfg file on startup\n"
        << "  --rhi=<auto|vulkan|dx12|metal|null> Select RHI backend (default: auto)\n"
        << "  --backend=<auto|vulkan|dx12|metal|null> Alias for --rhi\n"
        << "  --game=<mod_dir>               Game/mod directory (default: valve)\n"
        << "  --base=<path>                  Base Half-Life installation path (contains valve/)\n"
        << "  --replay=<file>                Play a goldsrc-gym recording in the window, then hand over control\n"
        << "  --record=<file>                Record how you play, so that goldsrc-gym can learn from it\n"
        << "  --headless                     Run single-frame headless smoke test (no window)\n"
        << "  --no-validation                Disable Vulkan validation layers\n"
        << "  --help                         Show this message\n";
}

} // namespace

using namespace gsr::desktop;

extern "C" int gsr_desktop_entry(int argc, char** argv) {
    gsr::runtime::EngineConfig config{};
    std::vector<std::string> startup_cmds;
    bool headless = false;
    bool dedicated = false;
    bool cli_backend_override = false;
    std::string replay_path;
    std::string record_path;
    gsr::u16 listen_port = gsr::net::kDefaultPort;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else if (arg.starts_with("--rhi=") || arg.starts_with("--backend=")) {
            const std::size_t eq = arg.find('=');
            const std::string_view raw_val = arg.substr(eq + 1);
            if (auto parsed = gsr::rhi::parse_backend_type(raw_val)) {
                config.graphics_backend = *parsed;
                cli_backend_override = true;
                if (*parsed == gsr::rhi::BackendType::Null) {
                    headless = true;
                }
            } else {
                gsr::core::log_warn("Desktop", "Ignoring unknown RHI backend: " + std::string(raw_val) + " (expected auto|vulkan|dx12|metal|null)");
            }
        } else if (arg == "--headless") {
            headless = true;
        } else if (arg == "--dedicated") {
            dedicated = true;
            headless = true;
            cli_backend_override = true;
            config.graphics_backend = gsr::rhi::BackendType::Null;
            config.enable_audio = false;
        } else if (arg == "--host") {
            startup_cmds.emplace_back("host");
        } else if (arg.starts_with("--port=")) {
            try {
                const int parsed = std::stoi(std::string(arg.substr(7)));
                if (parsed >= 1 && parsed <= 65535) {
                    listen_port = static_cast<gsr::u16>(parsed);
                } else {
                    gsr::core::log_warn("Desktop", "Ignoring out-of-range --port value (must be 1..65535)");
                }
            } catch (...) {
                gsr::core::log_warn("Desktop", "Ignoring invalid --port value");
            }
            startup_cmds.push_back("port " + std::to_string(listen_port));
        } else if (arg.starts_with("--connect=")) {
            const std::string_view val = arg.substr(10);
            if (is_safe_cli_connect(val)) {
                startup_cmds.push_back("connect " + std::string(val));
            } else {
                gsr::core::log_warn("Desktop", "Ignoring unsafe --connect value");
            }
        } else if (arg.starts_with("--name=")) {
            const std::string clean_name = sanitize_cli_name(arg.substr(7));
            if (!clean_name.empty()) {
                startup_cmds.push_back("name \"" + clean_name + "\"");
            }
        } else if (arg.starts_with("--map=")) {
            config.initial_map_path = std::string(arg.substr(6));
        } else if (arg.starts_with("--server-dll=")) {
            config.server_library_path = std::string(arg.substr(13));
        } else if (arg.starts_with("--client-dll=")) {
            config.client_library_path = std::string(arg.substr(13));
        } else if (arg.starts_with("--cmd=")) {
            split_pre_world_startup_cmd(arg.substr(6), config.pre_world_commands, startup_cmds);
        } else if (arg.starts_with("--exec=")) {
            const std::string_view val = arg.substr(7);
            if (is_safe_cli_exec(val)) {
                startup_cmds.push_back("exec \"" + std::string(val) + "\"");
            } else {
                gsr::core::log_warn("Desktop", "Ignoring unsafe --exec value");
            }
        } else if (arg.starts_with("--game=")) {
            config.game_dir = std::string(arg.substr(7));
        } else if (arg.starts_with("--base=")) {
            config.base_path = std::string(arg.substr(7));
        } else if (arg.starts_with("--pack=")) {
            std::string pack_path;
            for (char c : arg.substr(7)) {
                if (c != '"' && c != ';' && c != '\r' && c != '\n') {
                    pack_path.push_back(c);
                }
            }
            if (!pack_path.empty()) {
                config.pre_world_commands.push_back("hd_pack \"" + pack_path + "\"");
            }
        } else if (arg.starts_with("--replay=")) {
            replay_path = std::string(arg.substr(9));
        } else if (arg.starts_with("--record=")) {
            record_path = std::string(arg.substr(9));
        } else if (arg == "--no-validation") {
            config.enable_gpu_validation = false;
        } else if (!arg.starts_with("-") && config.initial_map_path.empty()) {
            config.initial_map_path = std::string(arg);
        } else {
            gsr::core::log_warn("Desktop", "Ignoring unknown argument: " + std::string(arg));
        }
    }

    if (!headless && !cli_backend_override) {
        const auto saved_be = read_saved_backend_from_cfg();
        if (saved_be != gsr::rhi::BackendType::Null) {
            config.graphics_backend = saved_be;
        }
    }

    std::optional<ReplayPlayback> replay;
    if (!replay_path.empty() && !headless) {
        std::string error;
        replay = ReplayPlayback::load(replay_path, error);
        if (!replay) {
            gsr::core::log_error("Replay", error);
            return 1;
        }
        config.initial_map_path = config.base_path / config.game_dir / "maps" / (replay->map_name() + ".bsp");
    }

    std::unique_ptr<PlayRecorder> recorder;
    if (!record_path.empty() && !headless && !replay) {
        std::string error;
        recorder = PlayRecorder::create(record_path, error);
        if (!recorder) {
            gsr::core::log_error("Record", error);
            return 1;
        }
    }

    if (!headless) {
#if defined(_WIN32)
        return run_win32_windowed(std::move(config), startup_cmds, replay ? &*replay : nullptr, recorder.get());
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
        return run_x11_windowed(std::move(config), startup_cmds, replay ? &*replay : nullptr, recorder.get());
#endif
    }

    if (dedicated && config.initial_map_path.empty()) {
        config.load_default_testchamber = true;
    }

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Failed to initialize engine: " + init_res.error().message);
        return 1;
    }
    for (const auto& cmd : startup_cmds) engine.execute_command(cmd);
    if (dedicated) {
        if (!engine.has_loaded_world()) {
            auto tc_res = engine.load_bundled_testchamber();
            if (!tc_res) {
                gsr::core::log_error("Dedicated", "Failed to load bundled testchamber: " + tc_res.error().message);
                engine.shutdown();
                return 1;
            }
        }
        gsr::net::ServerConfig scfg{};
        scfg.port = listen_port;
        scfg.dedicated = true;
        scfg.hostname = engine.console().get_string("hostname", "GoldSrc Reborn Dedicated");
        scfg.map_name = engine.loaded_world_info().map_name;
        scfg.spawn_eye_yup = engine.loaded_world_info().spawn_position;
        scfg.spawn_yaw = engine.loaded_world_info().spawn_yaw_radians;
        {
            std::string gm = engine.console().get_string("mp_gamemode", "dm");
            for (char& ch : gm) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            if (gm == "tdm" || gm == "team" || gm == "teamdeathmatch" || gm == "1") {
                scfg.game_mode = gsr::net::GameMode::TeamDeathmatch;
            } else if (gm == "coop" || gm == "co-op" || gm == "2") {
                scfg.game_mode = gsr::net::GameMode::Coop;
            } else {
                scfg.game_mode = gsr::net::GameMode::Deathmatch;
            }
        }
        scfg.frag_limit = static_cast<gsr::i16>(
            std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("mp_fraglimit", 20.0f))), 0, 1000)
        );
        scfg.time_limit_seconds = std::max(0.0f, engine.console().get_float("mp_timelimit", 10.0f)) * 60.0f;
        scfg.friendly_fire = engine.console().get_bool("mp_friendlyfire", false);
        scfg.max_players = static_cast<gsr::u32>(
            std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("maxplayers", 8.0f))), 1, static_cast<int>(gsr::net::kMaxPlayers))
        );
        scfg.tickrate = std::clamp(engine.console().get_float("sv_tickrate", 60.0f), 10.0f, 128.0f);
        scfg.updaterate = std::clamp(engine.console().get_float("sv_updaterate", scfg.tickrate), 10.0f, scfg.tickrate);
        scfg.game_dir = (engine.mod_manifest().kind == gsr::formats::ModKind::CounterStrike) ? "cstrike" : "valve";
        scfg.lan_only = engine.console().get_bool("sv_lan", true);
        scfg.allow_download = engine.console().get_bool("sv_allowdownload", true);
        scfg.download_url = engine.console().get_string("sv_downloadurl", "");
        scfg.cs_freezetime_s = std::clamp(engine.console().get_float("mp_freezetime", 3.0f), 0.0f, 30.0f);
        scfg.cs_roundtime_s = std::clamp(engine.console().get_float("mp_roundtime", 1.75f), 0.25f, 9.0f) * 60.0f;
        scfg.cs_buytime_s = std::clamp(engine.console().get_float("mp_buytime", 1.5f), 0.1f, 9.0f) * 60.0f;
        scfg.cs_c4timer_s = std::clamp(engine.console().get_float("mp_c4timer", 45.0f), 10.0f, 90.0f);
        scfg.cs_startmoney = std::clamp(static_cast<int>(engine.console().get_float("mp_startmoney", 800.0f)), 800, 16000);
        if (auto ma = gsr::net::NetAddress::parse(engine.console().get_string("sv_master", ""), gsr::net::kDefaultRelayPort); ma) {
            scfg.master_address = *ma;
        }
        scfg.password = engine.console().get_string("sv_password", "");
        scfg.rcon_password = engine.console().get_string("rcon_password", "");
        scfg.voice_enabled = engine.console().get_bool("sv_voiceenable", true);
        scfg.alltalk = engine.console().get_bool("sv_alltalk", true);
        scfg.map_cycle = engine.load_active_mapcycle_entries();
        scfg.decal_frequency_s = std::max(0.0f, engine.console().get_float("decalfrequency", 30.0f));
        auto sres = engine.net_server().start(scfg);
        if (!sres) {
            gsr::core::log_error("Dedicated", sres.error().message);
            engine.shutdown();
            return 1;
        }
        engine.net_server().set_map_binary(engine.loaded_map_bsp_bytes());
        engine.tell_server_about_items();
        g_dedicated_stop.store(false, std::memory_order_relaxed);
        std::signal(SIGINT, handle_dedicated_signal);
        std::signal(SIGTERM, handle_dedicated_signal);
        gsr::core::log_info("Dedicated", "Running headless dedicated server on UDP " +
                                             std::to_string(engine.net_server().bound_port()) +
                                             " @ " + std::to_string(static_cast<int>(scfg.tickrate)) + " Hz (Ctrl+C to stop)...");
        using clock = std::chrono::steady_clock;
        const auto t0 = clock::now();
        auto prev_t = t0;
        auto next_tick = t0;
        while (engine.net_server().is_running() && !g_dedicated_stop.load(std::memory_order_relaxed)) {
            const float target_hz = std::clamp(engine.console().get_float("sv_tickrate", scfg.tickrate), 10.0f, 128.0f);
            const auto tick_dur = std::chrono::duration_cast<clock::duration>(
                std::chrono::duration<double>(1.0 / static_cast<double>(target_hz))
            );
            const auto now = clock::now();
            const double now_s = std::chrono::duration<double>(now - t0).count();
            const float dt = std::clamp(std::chrono::duration<float>(now - prev_t).count(), 0.001f, 0.05f);
            prev_t = now;

            engine.world_sim().step(
                engine.loaded_world_info().spawn_position,
                engine.loaded_world_info().spawn_position,
                {0.0f, 0.0f, -1.0f},
                false,
                dt
            );
            const auto rep = engine.world_sim().export_replicated_states();
            std::vector<gsr::net::WorldEntityNetState> net_ents;
            net_ents.reserve(rep.size());
            for (const auto& r : rep) {
                gsr::net::WorldEntityNetState we{};
                we.entity_index = r.entity_index;
                we.state = r.state;
                we.flags = r.broken ? 1u : 0u;
                we.progress_q8 = static_cast<gsr::u8>(std::clamp(std::round(r.progress * 255.0f), 0.0f, 255.0f));
                net_ents.push_back(we);
            }
            engine.net_server().set_world_entity_states(std::move(net_ents));
            engine.net_server().tick(engine.collision(), now_s, dt);
            for (const auto& rcmd : engine.net_server().take_pending_rcon_engine_commands()) {
                engine.execute_command(rcmd);
            }
            if (auto next_map = engine.net_server().take_pending_map_change()) {
                if (is_safe_map_ident(*next_map)) {
                    gsr::core::log_info("Dedicated", "Changing map to: " + *next_map);
                    engine.execute_command("map " + *next_map);
                    const auto& wi = engine.loaded_world_info();
                    engine.net_server().set_map_binary(engine.loaded_map_bsp_bytes());
                    engine.net_server().set_map_info(wi.map_name, wi.spawn_position, wi.spawn_yaw_radians);
                    engine.net_server().restart_match();
                } else {
                    gsr::core::log_warn("Dedicated", "Rejected unsafe pending map change: " + *next_map);
                }
            }
            next_tick += tick_dur;
            const auto after_work = clock::now();
            if (next_tick > after_work) {
                std::this_thread::sleep_until(next_tick);
            } else if ((after_work - next_tick) > std::chrono::milliseconds(250)) {
                next_tick = after_work;
            }
        }
        engine.net_server().stop();
        engine.shutdown();
        return 0;
    }

    engine.tick_once();
    engine.shutdown();
    return 0;
}

#if !defined(GSR_FFI_LIBRARY)
int main(int argc, char** argv) {
    return gsr_desktop_entry(argc, argv);
}
#endif
