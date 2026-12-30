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
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <unordered_map>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace gsr::runtime {

using namespace engine_detail;

void Engine::push_local_voice_pcm(std::span<const i16> pcm_16k) {
    if (!voice_ptt_active_ || pcm_16k.empty()) return;
    if (!console_.get_bool("voice_enable", true)) return;
    if (net_client_.is_connected()) {
        net_client_.send_voice_pcm(pcm_16k);
    }
}


Result<bool> Engine::host_lan_server(u16 port, u32 max_players, std::string hostname) {
    disconnect_multiplayer();

    net::ServerConfig scfg{};
    scfg.port = port;
    scfg.max_players = max_players;
    scfg.tickrate = std::clamp(console_.get_float("sv_tickrate", 60.0f), 10.0f, 128.0f);
    scfg.updaterate = std::clamp(console_.get_float("sv_updaterate", 30.0f), 10.0f, scfg.tickrate);
    scfg.hostname = hostname.empty() ? console_.get_string("hostname", "GoldSrc Reborn LAN") : std::move(hostname);
    scfg.map_name = world_info_.map_name.empty() ? "gsr_testchamber.bsp" : world_info_.map_name;
    scfg.spawn_eye_yup = world_info_.spawn_position;
    scfg.spawn_yaw = world_info_.spawn_yaw_radians;

    const std::string mode_str = formats::to_lower_ascii(console_.get_string("mp_gamemode", "dm"));
    if (mod_manifest_.kind == formats::ModKind::CounterStrike && mode_str != "coop" && mode_str != "2") {
        // CS 1.6 is always team-based (T vs CT) so players never default to Spectator/TeamNone (#8)
        scfg.game_mode = net::GameMode::TeamDeathmatch;
    } else if (mode_str == "tdm" || mode_str == "team" || mode_str == "1") {
        scfg.game_mode = net::GameMode::TeamDeathmatch;
    } else if (mode_str == "coop" || mode_str == "2") {
        scfg.game_mode = net::GameMode::Coop;
    } else {
        scfg.game_mode = net::GameMode::Deathmatch;
    }
    scfg.frag_limit = static_cast<i16>(std::clamp(static_cast<int>(console_.get_float("mp_fraglimit", 20.0f)), 0, 500));
    scfg.time_limit_seconds = std::clamp(console_.get_float("mp_timelimit", 10.0f), 0.0f, 180.0f) * 60.0f;
    scfg.friendly_fire = console_.get_bool("mp_friendlyfire", false);
    scfg.password = console_.get_string("sv_password", "");
    scfg.rcon_password = console_.get_string("rcon_password", "");
    scfg.game_dir = (mod_manifest_.kind == formats::ModKind::CounterStrike) ? "cstrike" : "valve";
    scfg.bot_count = static_cast<u8>(std::clamp<std::size_t>(cs_match_.bots().size(), 0u, 31u));
    scfg.lan_only = console_.get_bool("sv_lan", true);
    scfg.allow_sprint = console_.get_bool("sv_allow_sprint", false);
    scfg.allow_download = console_.get_bool("sv_allowdownload", true);
    scfg.download_url = console_.get_string("sv_downloadurl", "");
    scfg.cs_freezetime_s = std::clamp(console_.get_float("mp_freezetime", 3.0f), 0.0f, 30.0f);
    scfg.cs_roundtime_s = std::clamp(console_.get_float("mp_roundtime", 1.75f), 0.25f, 9.0f) * 60.0f;
    scfg.cs_buytime_s = std::clamp(console_.get_float("mp_buytime", 1.5f), 0.1f, 9.0f) * 60.0f;
    scfg.cs_c4timer_s = std::clamp(console_.get_float("mp_c4timer", 45.0f), 10.0f, 90.0f);
    scfg.cs_startmoney = std::clamp(static_cast<int>(console_.get_float("mp_startmoney", 800.0f)), 800, 16000);
    if (auto ma = net::NetAddress::parse(console_.get_string("sv_master", ""), net::kDefaultRelayPort); ma) {
        scfg.master_address = *ma;
    }

    scfg.map_cycle = load_active_mapcycle_entries();
    scfg.decal_frequency_s = std::max(0.0f, console_.get_float("decalfrequency", 30.0f));

    auto sres = net_server_.start(scfg);
    if (!sres) {
        return sres.error();
    }
    if (!loaded_map_bsp_bytes_.empty()) {
        net_server_.set_map_binary(loaded_map_bsp_bytes_);
    }
    {
        std::vector<Vec3> sites_g;
        for (const auto& bs : cs_match_.bomb_sites()) sites_g.push_back(bs.center_g);
        net_server_.set_bombsite_centers(std::move(sites_g));
    }
    if (!mp_spawn_points_.empty()) {
        net_server_.set_spawn_points(mp_spawn_points_);
    }
    net_server_.set_move_params(player_.params());
    tell_server_about_items();

    const u16 actual_port = net_server_.bound_port();
    net_client_.set_interp_delay(console_.get_float("cl_interp", 0.05f));
    net_client_.configure_relay(net::NetAddress{}, false);
    std::string connect_model = console_.get_string("cl_model", "gordon");
    if (mod_manifest_.kind == formats::ModKind::CounterStrike &&
        (connect_model.empty() || formats::to_lower_ascii(connect_model) == "gordon")) {
        connect_model = (cs_player_team_ == world::kCsTeamT) ? "leet" : "urban";
    }
    net_cmd_accum_s_ = 0.0f;
    net_cmd_pending_buttons_ = 0u;
    auto cres = net_client_.connect(
        net::NetAddress::loopback(actual_port),
        console_.get_string("name", "Freeman"),
        net_clock_s_,
        scfg.password,
        std::move(connect_model)
    );
    if (!cres) {
        net_server_.stop();
        return cres.error();
    }

    const std::string local_ip = net::detect_local_ipv4();
    (void)generate_active_invite_code();
    chat_lines_.push_back("HOSTING LAN ON " + local_ip + ":" + std::to_string(actual_port) + " (ROOM CODE: " + active_invite_code_ + ")");
    return true;
}

static bool is_numeric_ipv4_host(std::string_view text) noexcept {
    const auto colon = text.rfind(':');
    const std::string_view host = (colon != std::string_view::npos) ? text.substr(0, colon) : text;
    if (host.empty()) return false;
    int dots = 0;
    for (char c : host) {
        if (c == '.') ++dots;
        else if (c < '0' || c > '9') return false;
    }
    return dots == 3;
}

void Engine::poll_async_dns_connect() {
    if (!async_dns_) return;
    std::optional<net::NetAddress> resolved;
    std::string addr_text;
    std::string pw;
    {
        std::scoped_lock lk(async_dns_->mu);
        if (!async_dns_->done) return;
        resolved = async_dns_->addr;
        addr_text = async_dns_->address_text;
        pw = async_dns_->password;
    }
    async_dns_.reset();
    if (!resolved) {
        console_.print("Could not resolve server address: " + addr_text);
        chat_lines_.push_back("DNS FAILED: " + addr_text);
        connection_notice_ = "Could not find the server " + addr_text;
        return;
    }
    net_client_.set_interp_delay(console_.get_float("cl_interp", 0.05f));
    {
        std::string rstr = console_.get_string("cl_relay_addr", "");
        if (rstr.empty() && !console_.get_bool("sv_lan", true)) {
            rstr = console_.get_string("sv_master", "");
        }
        if (auto ra = net::NetAddress::parse(rstr, net::kDefaultRelayPort); ra) {
            net_client_.configure_relay(*ra, console_.get_bool("cl_use_relay", false));
        } else {
            net_client_.configure_relay(net::NetAddress{}, false);
        }
    }
    std::string connect_model = console_.get_string("cl_model", "gordon");
    if (mod_manifest_.kind == formats::ModKind::CounterStrike &&
        (connect_model.empty() || formats::to_lower_ascii(connect_model) == "gordon")) {
        connect_model = (cs_player_team_ == world::kCsTeamT) ? "leet" : "urban";
    }
    net_cmd_accum_s_ = 0.0f;
    net_cmd_pending_buttons_ = 0u;
    auto res = net_client_.connect(
        *resolved,
        console_.get_string("name", "Freeman"),
        net_clock_s_,
        std::move(pw),
        std::move(connect_model)
    );
    if (!res) {
        console_.print("Connect failed: " + res.error().message);
        connection_notice_ = "Connect failed: " + res.error().message;
        return;
    }
    net::SavedServerEntry hist{};
    hist.address = resolved->to_string();
    hist.hostname = addr_text;
    hist.map_name = world_info_.map_name;
    hist.game_dir = (mod_manifest_.kind == formats::ModKind::CounterStrike) ? "cstrike" : "valve";
    server_list_store_.record_history(hist);
    chat_lines_.push_back("CONNECTING TO " + resolved->to_string() + "...");
}

Result<bool> Engine::connect_to_server(std::string_view address_text, std::string_view password) {
    // Seamlessly accept stateless GSR-XXXX-XXXX-XXXXX room codes and goldsrc-reborn://join/ links anywhere!
    {
        net::NetAddress invite_addr{};
        u16 invite_tok = 0;
        if (net::parse_invite_link(address_text, invite_addr, invite_tok)) {
            const std::string tok_pw = password.empty()
                ? ("#GSRTOK:" + std::to_string(invite_tok))
                : std::string(password);
            return connect_to_server(invite_addr.to_string(), tok_pw);
        }
    }
    disconnect_multiplayer();
    god_mode_ = false; // Cheats stay at home
    player_.set_noclip(false);
    std::string pw = password.empty() ? console_.get_string("sv_password", "") : std::string(password);
    if (!is_numeric_ipv4_host(address_text)) {
        auto state = std::make_shared<AsyncDnsState>();
        state->address_text = std::string(address_text);
        state->password = std::move(pw);
        async_dns_ = state;
        chat_lines_.push_back("RESOLVING " + state->address_text + "...");
        std::thread([state]() {
            auto parsed = net::NetAddress::parse(state->address_text, net::kDefaultPort);
            std::scoped_lock lk(state->mu);
            state->addr = parsed;
            state->done = true;
        }).detach();
        return true;
    }
    auto parsed = net::NetAddress::parse(address_text, net::kDefaultPort);
    if (!parsed) {
        return Error{"Could not parse server address: " + std::string(address_text)};
    }
    net_client_.set_interp_delay(console_.get_float("cl_interp", 0.05f));
    {
        std::string rstr = console_.get_string("cl_relay_addr", "");
        if (rstr.empty() && !console_.get_bool("sv_lan", true)) {
            rstr = console_.get_string("sv_master", "");
        }
        if (auto ra = net::NetAddress::parse(rstr, net::kDefaultRelayPort); ra) {
            net_client_.configure_relay(*ra, console_.get_bool("cl_use_relay", false));
        } else {
            net_client_.configure_relay(net::NetAddress{}, false);
        }
    }
    std::string connect_model = console_.get_string("cl_model", "gordon");
    if (mod_manifest_.kind == formats::ModKind::CounterStrike &&
        (connect_model.empty() || formats::to_lower_ascii(connect_model) == "gordon")) {
        connect_model = (cs_player_team_ == world::kCsTeamT) ? "leet" : "urban";
    }
    net_cmd_accum_s_ = 0.0f;
    net_cmd_pending_buttons_ = 0u;
    auto res = net_client_.connect(
        *parsed,
        console_.get_string("name", "Freeman"),
        net_clock_s_,
        std::move(pw),
        std::move(connect_model)
    );
    if (!res) return res.error();
    net::SavedServerEntry hist{};
    hist.address = parsed->to_string();
    hist.hostname = parsed->to_string();
    hist.map_name = world_info_.map_name;
    hist.game_dir = (mod_manifest_.kind == formats::ModKind::CounterStrike) ? "cstrike" : "valve";
    server_list_store_.record_history(hist);
    chat_lines_.push_back("CONNECTING TO " + parsed->to_string() + "...");
    return true;
}

void Engine::disconnect_multiplayer() {
    set_voice_push_to_talk(false);
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    net_client_.disconnect();
    net_server_.stop();
    had_connection_ = false;
    connection_notice_.clear();
    net_cmd_accum_s_ = 0.0f;
    net_cmd_pending_buttons_ = 0u;
    async_dns_.reset();
    scoreboard_open_ = false;
    chat_input_open_ = false;
    chat_input_buffer_.clear();
    spec_cam_active_ = false;
    buy_menu_open_ = false;
    flash_blind_timer_ = 0.0f;
    flash_blind_max_ = 0.0f;
    clear_kill_feed();
    active_invite_code_.clear();
    if (device_) {
        device_->update_dynamic_entities({});
    }
}

std::vector<InstalledModInfo> Engine::discover_installed_mods(const std::filesystem::path& root_or_mod_dir) {
    std::vector<InstalledModInfo> mods;
    std::error_code ec;
    if (root_or_mod_dir.empty() || !std::filesystem::exists(root_or_mod_dir, ec)) {
        return mods;
    }

    auto count_maps = [](const std::filesystem::path& mod_dir) -> std::size_t {
        std::error_code mec;
        std::size_t n = 0;
        const auto maps_dir = mod_dir / "maps";
        if (std::filesystem::is_directory(maps_dir, mec)) {
            for (const auto& entry : std::filesystem::directory_iterator(maps_dir, mec)) {
                if (entry.is_regular_file(mec)) {
                    const auto ext = formats::to_lower_ascii(entry.path().extension().string());
                    if (ext == ".bsp") ++n;
                }
            }
        }
        return n;
    };

    auto parse_game_title = [](const std::filesystem::path& mod_dir, const std::string& fallback_name) -> std::string {
        std::ifstream f(mod_dir / "liblist.gam");
        if (f) {
            std::string line;
            while (std::getline(f, line)) {
                const auto low = formats::to_lower_ascii(line);
                if (low.find("game ") == 0 || low.find("game\t") == 0) {
                    const auto q1 = line.find('"');
                    if (q1 != std::string::npos) {
                        const auto q2 = line.find('"', q1 + 1);
                        if (q2 != std::string::npos && q2 > q1 + 1) {
                            return line.substr(q1 + 1, q2 - q1 - 1);
                        }
                    }
                }
            }
        }
        const auto low_dir = formats::to_lower_ascii(fallback_name);
        if (low_dir == "valve") return "Half-Life";
        if (low_dir == "cstrike") return "Counter-Strike 1.6";
        if (low_dir == "czero") return "Counter-Strike: Condition Zero";
        if (low_dir == "gearbox") return "Half-Life: Opposing Force";
        if (low_dir == "bshift") return "Half-Life: Blue Shift";
        if (low_dir == "tfc") return "Team Fortress Classic";
        if (low_dir == "dod") return "Day of Defeat";
        if (low_dir == "dmc") return "Deathmatch Classic";
        if (low_dir == "ricochet") return "Ricochet";
        return fallback_name;
    };

    auto is_mod_dir = [&](const std::filesystem::path& p) -> bool {
        if (!std::filesystem::is_directory(p, ec)) return false;
        const std::string name_low = formats::to_lower_ascii(p.filename().string());
        if (name_low.empty() || name_low[0] == '.' || name_low == "platform" ||
            name_low == "valve_hd" || name_low == "cstrike_hd" ||
            name_low == "valve_addon" || name_low == "cstrike_addon" ||
            name_low == "valve_downloads" || name_low == "cstrike_downloads" ||
            name_low == "gldrv" || name_low == "logs" || name_low == "config" ||
            name_low == "save" || name_low == "steamapps") {
            return false;
        }
        if (std::filesystem::exists(p / "liblist.gam", ec)) return true;
        if (name_low == "valve" || name_low == "cstrike" || name_low == "czero" ||
            name_low == "gearbox" || name_low == "bshift" || name_low == "tfc" || name_low == "dod") {
            return std::filesystem::is_directory(p / "maps", ec) || std::filesystem::exists(p / "halflife.wad", ec);
        }
        return false;
    };

    // Determine HL root directory (if user pointed directly at valve/ or cstrike/, step up to parent)
    std::filesystem::path scan_root = root_or_mod_dir;
    if (is_mod_dir(root_or_mod_dir) && root_or_mod_dir.has_parent_path()) {
        const auto parent = root_or_mod_dir.parent_path();
        if (std::filesystem::exists(parent / "valve", ec) || std::filesystem::exists(parent / "cstrike", ec)) {
            scan_root = parent;
        }
    }

    if (std::filesystem::is_directory(scan_root, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(scan_root, ec)) {
            if (!is_mod_dir(entry.path())) continue;
            InstalledModInfo info{};
            info.dir_name = entry.path().filename().string();
            info.display_name = parse_game_title(entry.path(), info.dir_name);
            info.folder_path = entry.path();
            info.map_count = count_maps(entry.path());
            mods.push_back(std::move(info));
        }
    }

    if (mods.empty() && is_mod_dir(root_or_mod_dir)) {
        InstalledModInfo info{};
        info.dir_name = root_or_mod_dir.filename().string();
        info.display_name = parse_game_title(root_or_mod_dir, info.dir_name);
        info.folder_path = root_or_mod_dir;
        info.map_count = count_maps(root_or_mod_dir);
        mods.push_back(std::move(info));
    }

    // Sort priority: Half-Life (valve), Counter-Strike (cstrike), then official expansions, then alphabetical
    auto priority = [](const std::string& d) -> int {
        const auto low = formats::to_lower_ascii(d);
        if (low == "valve") return 0;
        if (low == "cstrike") return 1;
        if (low == "czero") return 2;
        if (low == "gearbox") return 3;
        if (low == "bshift") return 4;
        if (low == "tfc") return 5;
        if (low == "dod") return 6;
        return 10;
    };
    std::sort(mods.begin(), mods.end(), [&](const InstalledModInfo& a, const InstalledModInfo& b) {
        const int pa = priority(a.dir_name);
        const int pb = priority(b.dir_name);
        if (pa != pb) return pa < pb;
        return formats::to_lower_ascii(a.display_name) < formats::to_lower_ascii(b.display_name);
    });
    return mods;
}

void Engine::cycle_spectator_cam_mode() noexcept {
    const u8 next = static_cast<u8>((static_cast<u8>(spec_cam_mode_) + 1u) % 3u);
    spec_cam_mode_ = static_cast<SpectatorCamMode>(next);
    if (device_) {
        device_->request_temporal_reset();
    }
    rt_has_prev_camera_ = false;
}

// cycle_spectator_target moved to engine_mp_features.cpp (supports both remote humans & bots)


bool Engine::steam_autodetect_enabled() noexcept {
#if defined(_WIN32)
    // Read the live process block: gsr_engine_ffi.dll owns a separate static CRT with its own getenv() snapshot.
    return ::GetEnvironmentVariableA("GSR_NO_STEAM_AUTODETECT", nullptr, 0u) == 0u;
#else
    const char* v = std::getenv("GSR_NO_STEAM_AUTODETECT");
    return v == nullptr || *v == '\0';
#endif
}

std::filesystem::path Engine::discover_steam_halflife_root() {
    if (!steam_autodetect_enabled()) return {};
    std::error_code ec;
    std::vector<std::filesystem::path> candidates;
#if defined(_WIN32)
    candidates.emplace_back("C:/Program Files (x86)/Steam/steamapps/common/Half-Life");
    candidates.emplace_back("C:/Program Files/Steam/steamapps/common/Half-Life");
    candidates.emplace_back("D:/SteamLibrary/steamapps/common/Half-Life");
    candidates.emplace_back("E:/SteamLibrary/steamapps/common/Half-Life");
    candidates.emplace_back("D:/Steam/steamapps/common/Half-Life");
    const std::filesystem::path vdf = "C:/Program Files (x86)/Steam/steamapps/libraryfolders.vdf";
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME")) {
        candidates.emplace_back(std::filesystem::path(home) / "Library/Application Support/Steam/steamapps/common/Half-Life");
    }
    const std::filesystem::path vdf = std::getenv("HOME")
        ? (std::filesystem::path(std::getenv("HOME")) / "Library/Application Support/Steam/steamapps/libraryfolders.vdf")
        : std::filesystem::path{};
#else
    if (const char* home = std::getenv("HOME")) {
        candidates.emplace_back(std::filesystem::path(home) / ".local/share/Steam/steamapps/common/Half-Life");
        candidates.emplace_back(std::filesystem::path(home) / ".steam/steam/steamapps/common/Half-Life");
        candidates.emplace_back(std::filesystem::path(home) / ".var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common/Half-Life");
    }
    const std::filesystem::path vdf = std::getenv("HOME")
        ? (std::filesystem::path(std::getenv("HOME")) / ".local/share/Steam/steamapps/libraryfolders.vdf")
        : std::filesystem::path{};
#endif
    if (!vdf.empty() && std::filesystem::exists(vdf, ec)) {
        std::ifstream f(vdf);
        std::string line;
        while (std::getline(f, line)) {
            if (line.find("\"path\"") != std::string::npos) {
                const auto q1 = line.find('"', line.find("\"path\"") + 6);
                if (q1 != std::string::npos) {
                    const auto q2 = line.find('"', q1 + 1);
                    if (q2 != std::string::npos && q2 > q1 + 1) {
                        std::string p = line.substr(q1 + 1, q2 - q1 - 1);
                        std::string clean;
                        for (std::size_t i = 0; i < p.size(); ++i) {
                            if (p[i] == '\\' && i + 1 < p.size() && p[i + 1] == '\\') {
                                clean.push_back('/');
                                ++i;
                            } else {
                                clean.push_back(p[i]);
                            }
                        }
                        candidates.emplace_back(std::filesystem::path(clean) / "steamapps/common/Half-Life");
                    }
                }
            }
        }
    }
    for (const auto& c : candidates) {
        if (std::filesystem::is_directory(c / "valve", ec) || std::filesystem::is_directory(c / "cstrike", ec)) {
            return c;
        }
    }
    return {};
}

std::string Engine::active_backend_display_name() const {
    switch (active_graphics_backend()) {
        case rhi::BackendType::DirectX12: return "DirectX 12";
        case rhi::BackendType::Vulkan:    return "Vulkan";
        case rhi::BackendType::Metal:     return "Metal";
        default:                          return "Null";
    }
}

std::string Engine::format_system_diagnostics(std::string_view version_label) const {
    std::ostringstream oss;
#if defined(_WIN32)
    constexpr const char* kPlat = "Windows x64";
#elif defined(__APPLE__)
    constexpr const char* kPlat = "macOS (Apple Silicon)";
#elif defined(__ANDROID__)
    constexpr const char* kPlat = "Android (arm64-v8a)";
#else
    constexpr const char* kPlat = "Linux x64";
#endif
    const auto ext = device_ ? device_->display_extent() : rhi::Extent2D{0u, 0u};
    const Vec3 pos = player_.origin_goldsrc();
    oss << "Version: " << version_label << "\n";
    oss << "Platform: " << kPlat << "\n";
    oss << "Active Backend: " << active_backend_display_name() << "\n";
    oss << "Resolution: " << ext.width << "x" << ext.height
        << (console_.get_bool("r_fullscreen", false) ? " (Fullscreen)" : " (Windowed)") << "\n";
    const std::string gdir = game_folder_path_.empty() ? std::string("valve") : game_folder_path_.filename().string();
    oss << "Game/Mod: " << gdir << "\n";
    oss << "Map: " << (has_world_ ? world_info_.map_name : "(Launcher / Main Menu)") << "\n";
    if (has_world_) {
        oss << "Coordinates: setpos " << static_cast<int>(pos.x) << " "
            << static_cast<int>(pos.y) << " " << static_cast<int>(pos.z) << "\n";
    }
    oss << "CVars: gl_vsync=" << (console_.get_bool("gl_vsync", false) ? "1" : "0")
        << " fps_max=" << console_.get_int("fps_max", 0)
        << " default_fov=" << static_cast<int>(console_.get_float("default_fov", 90.0f))
        << " r_texture_filter=" << (console_.get_bool("r_texture_filter", true) ? "1" : "0")
        << " r_anisotropy=" << static_cast<int>(console_.get_float("r_anisotropy", 8.0f)) << "\n";
    return oss.str();
}

std::filesystem::path Engine::capture_bug_report(std::string_view summary, std::string_view version_label) const {
    std::error_code ec;
    const std::filesystem::path dir = "bug_reports";
    std::filesystem::create_directories(dir, ec);

    const auto now = std::chrono::system_clock::now();
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    std::string map_tag = has_world_ ? world_info_.map_name : "launcher";
    for (char& ch : map_tag) {
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_' && ch != '-') ch = '_';
    }
    const std::filesystem::path out_path = dir / ("gsr_bug_" + map_tag + "_" + std::to_string(secs) + ".txt");

    std::ofstream f(out_path);
    if (!f) return {};
    f << "=== GoldSrc Reborn Diagnostic Bug Report ===\n";
    if (!summary.empty()) {
        f << "Summary: " << summary << "\n";
    }
    f << format_system_diagnostics(version_label);
    f << "\n=== Recent Console Log ===\n";
    const auto& hist = console_.history();
    const std::size_t start = (hist.size() > 60u) ? (hist.size() - 60u) : 0u;
    for (std::size_t i = start; i < hist.size(); ++i) {
        f << hist[i] << "\n";
    }
    return out_path;
}

std::string Engine::build_github_bug_url(std::string_view summary, std::string_view version_label) const {
    auto url_encode = [](std::string_view in) -> std::string {
        static constexpr char kHex[] = "0123456789ABCDEF";
        std::string out;
        out.reserve(in.size() * 2u);
        for (unsigned char c : in) {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
                out.push_back(static_cast<char>(c));
            } else if (c == ' ') {
                out.push_back('+');
            } else {
                out.push_back('%');
                out.push_back(kHex[(c >> 4u) & 0x0Fu]);
                out.push_back(kHex[c & 0x0Fu]);
            }
        }
        return out;
    };

#if defined(_WIN32)
    const std::string plat = "Windows x64";
#elif defined(__APPLE__)
    const std::string plat = "macOS (Apple Silicon)";
#elif defined(__ANDROID__)
    const std::string plat = "Android (arm64-v8a)";
#else
    const std::string plat = "Linux x64";
#endif
    std::string game_opt = "GoldSrc Reborn Launcher";
    const std::string gdir = game_folder_path_.empty() ? std::string{} : game_folder_path_.filename().string();
    if (has_world_ || !gdir.empty()) {
        const auto gd = formats::to_lower_ascii(gdir);
        if (gd == "valve") game_opt = "Half-Life (valve)";
        else if (gd == "cstrike") game_opt = "Counter-Strike 1.6 (cstrike)";
        else if (gd == "gearbox") game_opt = "Half-Life: Opposing Force (gearbox)";
        else if (gd == "bshift") game_opt = "Half-Life: Blue Shift (bshift)";
        else if (gd == "tfc") game_opt = "Team Fortress Classic (tfc)";
        else if (!gd.empty()) game_opt = "Custom Mod";
    }
    std::string map_field = has_world_ ? world_info_.map_name : "Launcher";
    if (has_world_) {
        const Vec3 pos = player_.origin_goldsrc();
        map_field += " (setpos " + std::to_string(static_cast<int>(pos.x)) + " " +
                     std::to_string(static_cast<int>(pos.y)) + " " +
                     std::to_string(static_cast<int>(pos.z)) + ")";
    }
    const std::string diag = format_system_diagnostics(version_label);
    std::string url = "https://github.com/Orstkhoy/goldsrc-reborn/issues/new?template=bug_report.yml";
    url += "&game=" + url_encode(game_opt);
    url += "&platform=" + url_encode(plat);
    url += "&backend=" + url_encode(active_backend_display_name());
    url += "&version=" + url_encode(version_label);
    url += "&map=" + url_encode(map_field);
    url += "&diagnostics=" + url_encode(diag);
    if (!summary.empty()) {
        url += "&title=" + url_encode(std::string("[Bug]: ") + std::string(summary));
    }
    return url;
}

bool Engine::is_hl1_campaign_map(std::string_view map_name) noexcept {
    if (map_name.empty()) return false;
    std::string base = formats::to_lower_ascii(std::filesystem::path(map_name).filename().string());
    if (base.size() >= 4u && base.substr(base.size() - 4u) == ".bsp") {
        base.resize(base.size() - 4u);
    }
    if (base.size() >= 3u) {
        const char c0 = base[0];
        const char c1 = base[1];
        const char c2 = base[2];
        if ((c0 == 'c' && c1 >= '0' && c1 <= '5' && c2 == 'a') ||
            (c0 == 't' && c1 == '0' && c2 == 'a')) {
            return true;
        }
    }
    return false;
}


void Engine::send_chat_message(std::string_view text, bool team_only) {
    if (text.empty()) return;
    if (net_client_.is_connected()) {
        net_client_.send_chat(text, team_only);
    } else {
        chat_lines_.push_back(console_.get_string("name", "Freeman") + ": " + std::string(text));
        if (chat_lines_.size() > 16u) chat_lines_.erase(chat_lines_.begin());
    }
}

void Engine::open_chat_input(bool team_only) noexcept {
    chat_input_open_ = true;
    chat_input_team_ = team_only;
    chat_input_buffer_.clear();
}

void Engine::chat_input_append_char(char ch) {
    if (!chat_input_open_) return;
    if (chat_input_buffer_.size() < 96u && static_cast<unsigned char>(ch) >= 32u && static_cast<unsigned char>(ch) <= 126u) {
        chat_input_buffer_.push_back(ch);
    }
}

void Engine::chat_input_backspace() {
    if (chat_input_open_ && !chat_input_buffer_.empty()) {
        chat_input_buffer_.pop_back();
    }
}

void Engine::chat_input_submit() {
    if (!chat_input_open_) return;
    const std::string msg = chat_input_buffer_;
    const bool team_only = chat_input_team_;
    chat_input_open_ = false;
    chat_input_buffer_.clear();
    if (!msg.empty()) {
        send_chat_message(msg, team_only);
    }
}

void Engine::chat_input_cancel() noexcept {
    chat_input_open_ = false;
    chat_input_buffer_.clear();
}

void Engine::start_lan_scan(u16 port) {
    (void)lan_scanner_.start_scan(net_clock_s_, port);
}

void Engine::scan_internet_servers(std::string_view game_dir_filter) {
    std::vector<net::NetAddress> masters;
    const std::string master_str = console_.get_string("sv_master", "127.0.0.1:27011");
    if (auto m = net::NetAddress::parse(master_str, net::kDefaultRelayPort); m) {
        masters.push_back(*m);
    }
    const std::string relay_str = console_.get_string("sv_relay", "");
    if (!relay_str.empty()) {
        if (auto r = net::NetAddress::parse(relay_str, net::kDefaultRelayPort); r) {
            masters.push_back(*r);
        }
    }
    (void)master_client_.start_internet_query(masters, game_dir_filter, net_clock_s_);
}

void Engine::probe_server_addresses(const std::vector<net::NetAddress>& addrs) {
    (void)master_client_.start_direct_probe(addrs, net_clock_s_);
}

void Engine::load_multiplayer_stores(const std::filesystem::path& config_dir) {
    (void)server_list_store_.load(config_dir);
}

void Engine::save_multiplayer_stores(const std::filesystem::path& config_dir) const {
    (void)server_list_store_.save(config_dir);
}

std::string Engine::generate_active_invite_code() {
    if (!net_server_.is_running()) return {};
    if (ephemeral_room_secret_.empty()) {
        ephemeral_room_secret_ = net::generate_ephemeral_room_secret();
    }
    const u16 port = net_server_.bound_port();
    net::NetAddress host_addr{};
    if (!net_server_.config().lan_only && net_server_.stun_reflexive_address().has_value()) {
        host_addr = *net_server_.stun_reflexive_address();
    } else if (auto local = net::NetAddress::parse(net::detect_local_ipv4(), port); local) {
        host_addr = *local;
    } else {
        host_addr = net::NetAddress::loopback(port);
    }
    const u64 bucket = static_cast<u64>(std::max(0.0, net_clock_s_) / 300.0);
    const u16 token = net::derive_invite_token(ephemeral_room_secret_, port, bucket);
    net_server_.register_invite_token(token, net_clock_s_ + 300.0);
    active_invite_code_ = net::encode_invite_code(host_addr.ipv4_host, host_addr.port, token);
    room_code_address_ = host_addr;
    return active_invite_code_;
}

Result<bool> Engine::join_by_invite_code(std::string_view code_or_link) {
    net::NetAddress target{};
    u16 token = 0;
    if (!net::parse_invite_link(code_or_link, target, token)) {
        return Error{"Invalid invite code or goldsrc-reborn://join link."};
    }
    return connect_to_server(target.to_string(), "#GSRTOK:" + std::to_string(token));
}

std::string Engine::multiplayer_status_summary() const {
    if (net_server_.is_running()) {
        std::string out = "Hosting " + net::detect_local_ipv4() + ":" + std::to_string(net_server_.bound_port()) +
                          " (" + std::to_string(net_server_.connected_player_count()) + "/" +
                          std::to_string(net_server_.config().max_players) + " players)";
        if (!active_invite_code_.empty()) {
            out += " | Code: " + active_invite_code_;
        }
        return out;
    }
    if (net_client_.is_connected()) {
        return "Connected to " + net_client_.server_hostname() + " (" +
               std::to_string(net_client_.ping_ms()) + " ms)";
    }
    if (net_client_.state() == net::ClientConnState::Connecting) {
        return "Connecting to " + net_client_.server_address().to_string() + "...";
    }
    if (async_dns_) {
        return "Looking for " + async_dns_->address_text + "...";
    }
    return "Offline (LAN IP: " + net::detect_local_ipv4() + ")";
}

std::filesystem::path Engine::downloaded_maps_dir() const {
    const std::filesystem::path root = !game_folder_path_.empty() ? game_folder_path_ : std::filesystem::temp_directory_path();
    return root / "downloads" / "maps";
}

bool Engine::save_and_load_downloaded_map(const std::string& clean_name, std::span<const u8> bytes) {
    std::error_code ec;
    std::filesystem::create_directories(downloaded_maps_dir(), ec);
    const std::filesystem::path path = downloaded_maps_dir() / clean_name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out || !load_bsp_file(path)) return false;
    last_auto_loaded_server_map_ = net_client_.server_map();
    chat_lines_.push_back("DOWNLOADED & LOADED " + clean_name);
    return true;
}

// The current server map is missing locally: try the verified cache, then FastDL, then in-band UDP.
void Engine::begin_server_map_download(const std::string& server_map) {
    const std::string clean = net::sanitize_download_map_basename(server_map);
    if (clean.empty() || net_server_.is_running() || !console_.get_bool("cl_allowdownload", true)) {
        external_changelevel_request_ = server_map;
        return;
    }
    const std::filesystem::path cached = downloaded_maps_dir() / clean;
    std::error_code ec;
    if (std::filesystem::exists(cached, ec)) {
        std::ifstream cf(cached, std::ios::binary);
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
        if (!bytes.empty() && (net_client_.server_map_crc32() == 0u || net::crc32_ieee(bytes) == net_client_.server_map_crc32()) &&
            load_bsp_file(cached)) {
            return;
        }
    }
    if (!net_client_.server_download_url().empty()) {
        fastdl_task_ = std::make_unique<net::FastDlTask>(net_client_.server_download_url(), clean, net_client_.server_map_crc32());
        chat_lines_.push_back("DOWNLOADING MAP " + clean + "...");
        return;
    }
    begin_inband_map_download(clean);
}

void Engine::begin_inband_map_download(const std::string& clean_name) {
    if (net_client_.server_allows_download() && net_client_.server_map_size_bytes() > 0u &&
        net_client_.begin_inband_map_download(clean_name, net_client_.server_map_size_bytes(), net_client_.server_map_crc32())) {
        chat_lines_.push_back("DOWNLOADING MAP " + clean_name + "...");
        return;
    }
    external_changelevel_request_ = net_client_.server_map();
}

void Engine::step_server_map_download() {
    if (!fastdl_task_ || !fastdl_task_->finished()) return;
    const auto task = std::move(fastdl_task_);
    std::vector<u8> bytes;
    std::string error;
    if (task->take_result(bytes, error) && save_and_load_downloaded_map(task->map_name(), bytes)) return;
    core::log_warn("NetClient", "FastDL failed (" + (error.empty() ? std::string("map did not load") : error) + "), trying the game server.");
    begin_inband_map_download(task->map_name());
}

// Loads the map of the server we are connected to, and downloads it first if it is missing.
void Engine::follow_server_map() {
    if (!net_client_.is_connected()) {
        fastdl_task_.reset();
        last_auto_loaded_server_map_.clear();
        return;
    }
    const std::string srv_map = net_client_.server_map();
    if (srv_map.empty()) return;
    const std::string srv_map_l = formats::to_lower_ascii(srv_map);
    if (srv_map_l != formats::to_lower_ascii(world_info_.map_name) &&
        srv_map_l != formats::to_lower_ascii(last_auto_loaded_server_map_)) {
        last_auto_loaded_server_map_ = srv_map;
        const std::string target_l = srv_map_l.ends_with(".bsp") ? srv_map_l : srv_map_l + ".bsp";
        const auto local = std::find_if(discovered_maps_.begin(), discovered_maps_.end(), [&](const auto& mp) {
            return formats::to_lower_ascii(mp.filename().string()) == target_l;
        });
        const bool loaded_local = local != discovered_maps_.end() && load_bsp_file(std::filesystem::path(*local));
        fastdl_task_.reset();
        if (!loaded_local) {
            begin_server_map_download(srv_map);
        }
    }
    step_server_map_download();
}

void Engine::step_frame(const physics::MoveCommand& cmd, f32 dt, bool menu_open) {
    if (!initialized_) return;
    if (has_world_ && (!menu_open || is_multiplayer_active())) {
        step_player(cmd, dt);
    } else {
        step_network_only(dt);
    }
    note_connection_end();
}

void Engine::step_network_only(f32 dt) {
    // No minimum: a menu with 5,000 frames per second would make the clock run five times too fast
    net_clock_s_ += static_cast<f64>(std::isfinite(dt) ? std::clamp(dt, 0.0f, 0.05f) : 0.0f);
    poll_server_lists();
    poll_async_dns_connect();
    if (has_world_ || net_client_.state() == net::ClientConnState::Disconnected) return;
    // Joining from the main menu: keeps the connection alive until the map of the server is loaded
    net_client_.send_user_cmd({}, active_net_weapon_code(), 0.01f, net_clock_s_);
    net_client_.poll(net_clock_s_);
    follow_server_map();
    drain_net_client_events();
    if (has_world_) {
        restored_view_yaw_ = world_info_.spawn_yaw_radians;
        restored_view_pitch_ = 0.0f;
        has_restored_view_angles_ = true;
    }
}

// The server decides about health, armor, ammo and the long jump module. So it has to know what lies on the map.
void Engine::tell_server_about_items() {
    std::vector<net::ServerPickupDef> items;
    for (const auto& pk : world_sim_.pickups()) {
        std::string name;
        if (!pk.in_crate) switch (pk.kind) {
            case world::PickupKind::Health:   name = "item_healthkit"; break;
            case world::PickupKind::Battery:  name = "item_battery"; break;
            case world::PickupKind::LongJump: name = "item_longjump"; break;
            case world::PickupKind::Weapon:   name = net::net_weapon_classname(static_cast<u8>(pk.weapon)); break;
            case world::PickupKind::Ammo:
            case world::PickupKind::Mp5GrenadeAmmo: name = "ammo_any"; break;
            default: break; // The place in the list is the number of the item, so it stays
        }
        items.push_back({std::move(name), pk.origin_goldsrc, 20.0f});
    }
    net_server_.set_map_pickups(std::move(items));
}

// Shows servers in the open server list as soon as they answer, and keeps the selected one selected.
void Engine::poll_server_lists() {
    lan_scanner_.poll(net_clock_s_);
    master_client_.poll(net_clock_s_);
    auto& sb = server_browser_dialog_;
    if (!sb.visible) return;
    const std::size_t found = lan_scanner_.results().size() + master_client_.results().size();
    const bool searching = is_searching_servers();
    if (found == listed_servers_ && sb.refreshing == searching) return;
    listed_servers_ = found;
    const bool search_ended = sb.refreshing && !searching;

    std::vector<ui::ServerBrowserRow> shown;
    ui::filter_and_sort_server_rows(sb, shown);
    const bool has_selection = sb.selected_row >= 0 && sb.selected_row < static_cast<int>(shown.size());
    const std::string selected = has_selection ? shown[static_cast<std::size_t>(sb.selected_row)].address : std::string{};
    refresh_server_browser_rows();
    ui::filter_and_sort_server_rows(sb, shown);
    const auto it = std::find_if(shown.begin(), shown.end(), [&](const auto& r) { return r.address == selected; });
    sb.selected_row = (has_selection && it != shown.end()) ? static_cast<int>(it - shown.begin()) : -1;
    if (search_ended) show_server_search_result();
}

void Engine::note_connection_end() {
    const bool has_connection = net_client_.state() != net::ClientConnState::Disconnected;
    if (had_connection_ && !has_connection && !net_client_.reject_reason().empty()) {
        connection_notice_ = net_client_.reject_reason();
        console_.print(connection_notice_);
    }
    had_connection_ = has_connection;
}

std::optional<std::string> Engine::take_connection_notice() {
    if (connection_notice_.empty()) return std::nullopt;
    return std::exchange(connection_notice_, std::string{});
}

void Engine::drain_net_client_events() {
    net_client_.set_interp_delay(console_.get_float("cl_interp", 0.05f));
    if (auto mc = net_client_.take_map_change_event(); mc && !net_server_.is_running()) {
        last_auto_loaded_server_map_.clear();
        external_changelevel_request_ = mc->map_name;
    }
    for (const auto& ch : net_client_.take_chat_events()) {
        const std::string line = net::format_hud_chat_line(ch);
        chat_lines_.push_back(line);
        if (chat_lines_.size() > 16u) chat_lines_.erase(chat_lines_.begin());
        console_.print("[CHAT] " + line);
    }
    for (const auto& se : net_client_.take_spray_events()) {
        spawn_spray_decal(se.pos_goldsrc, se.normal_goldsrc, se.logo_id);
        const Vec3 hit_yup = physics::BspCollisionWorld::goldsrc_to_yup(se.pos_goldsrc);
        if (!play_sound_auto({"player/sprayer.wav", hit_yup, true, 0.80f, 1.0f})) {
            (void)play_sound_auto({"weapons/cbar_miss1.wav", hit_yup, true, 0.45f, 1.45f});
        }
    }
    {
        std::string dl_name;
        std::vector<u8> dl_bytes;
        if (!net_server_.is_running() && net_client_.take_completed_map_download(dl_name, dl_bytes)) {
            (void)save_and_load_downloaded_map(dl_name, dl_bytes);
        }
    }
    if (auto ls = net_client_.take_loadout_sync(); ls && !net_server_.is_running()) {
        hud_suit_ = static_cast<int>(ls->armor);
        suit_f_ = static_cast<f32>(ls->armor);
        cs_has_helmet_ = (ls->equip_flags & net::kEquipHelmet) != 0u;
        cs_has_defuse_kit_ = (ls->equip_flags & net::kEquipDefuser) != 0u;
        if (mod_arsenal_.is_active()) {
            mod_arsenal_.set_money(static_cast<int>(ls->money));
            std::vector<world::ModArsenal::SyncedWeapon> synced;
            synced.reserve(ls->weapons.size());
            for (const auto& sl : ls->weapons) {
                synced.push_back({net::net_weapon_classname(sl.net_weapon_id), sl.clip, sl.reserve,
                                  (sl.alt_flags & 1u) != 0u, (sl.alt_flags & 2u) != 0u});
            }
            mod_arsenal_.sync_loadout(synced, net::net_weapon_classname(ls->active_weapon_id));
            upload_active_viewmodel();
        }
    }
    for (const auto& item : net_client_.take_pickup_events()) world_sim_.set_item_there(item.pickup_index, item.available);
    for (const auto& kf : net_client_.take_kill_events()) {
        const auto& wm = net::net_weapon_meta(kf.weapon_id);
        const std::string hs = kf.headshot ? " [HS]" : "";
        world::CsKillFeedEntry entry{};
        entry.killer = kf.killer_name;
        entry.victim = kf.victim_name;
        entry.weapon = wm.display_name;
        entry.weapon_classname = wm.classname;
        entry.headshot = kf.headshot;
        entry.formatted = kf.killer_name + " [" + std::string(wm.display_name) + "]" + hs + " " + kf.victim_name;
        push_kill_feed_entry(entry);
    }
    for (const auto& hc : net_client_.take_hit_confirm_events()) {
        if (console_.get_bool("cl_hitmarker", false)) {
            hitmarker_timer_ = hc.killed ? 0.32f : 0.18f;
            hitmarker_kill_ = hc.killed;
            play_sound_auto({hc.killed ? "buttons/blip2.wav" : "buttons/blip1.wav", {}, false, 0.55f, hc.killed ? 1.25f : 1.0f});
        }
    }
    for (const auto& pr : net_client_.take_projectile_events()) {
        if (pr.shooter_slot != net_client_.local_slot()) {
            ActiveProjectile ap{};
            ap.kind = static_cast<world::ProjectileKind>(pr.projectile_kind);
            ap.pos_g = pr.origin_goldsrc;
            ap.vel_g = pr.velocity_goldsrc;
            ap.damage = 0.0f; // Authoritative server handles MP damage; visual/audio only on remote
            ap.splash_radius = pr.splash_radius;
            ap.fuse = 2.5f;
            projectiles_.push_back(ap);
        }
    }
    for (const auto& rr : net_client_.take_rcon_replies()) {
        console_.print("[RCON] " + rr);
    }
    for (const auto& wf : net_client_.take_weapon_fire_events()) {
        const char* snd = net::net_weapon_fire_sound(wf.weapon_id, wf.silenced);
        audio::PlayDesc desc{snd, wf.origin_yup, true, 0.80f, 1.0f};
        desc.loop = false;
        (void)play_weapon_sound(desc);
    }
}


} // namespace gsr::runtime
