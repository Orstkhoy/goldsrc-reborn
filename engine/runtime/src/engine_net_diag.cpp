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
    if (auto ma = net::NetAddress::parse(console_.get_string("sv_master", ""), net::kDefaultRelayPort); ma) {
        scfg.master_address = *ma;
    }

    const std::string cycle_str = console_.get_string("mp_mapcycle", "");
    if (!cycle_str.empty()) {
        std::size_t pos = 0;
        while (pos < cycle_str.size()) {
            const std::size_t comma = cycle_str.find(',', pos);
            std::string entry = (comma == std::string::npos) ? cycle_str.substr(pos) : cycle_str.substr(pos, comma - pos);
            while (!entry.empty() && entry.front() == ' ') entry.erase(entry.begin());
            while (!entry.empty() && entry.back() == ' ') entry.pop_back();
            if (!entry.empty()) scfg.map_cycle.push_back(std::move(entry));
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
    }

    auto sres = net_server_.start(scfg);
    if (!sres) {
        return sres.error();
    }
    if (!mp_spawn_points_.empty()) {
        net_server_.set_spawn_points(mp_spawn_points_);
    }
    net_server_.set_move_params(player_.params());

    const u16 actual_port = net_server_.bound_port();
    net_client_.set_interp_delay(console_.get_float("cl_interp", 0.05f));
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
    friends_.set_presence(
        scfg.game_mode == net::GameMode::Coop ? net::FriendPresence::InCoop : net::FriendPresence::InMatch,
        scfg.map_name,
        local_ip + ":" + std::to_string(actual_port)
    );
    chat_lines_.push_back("HOSTING LAN ON " + local_ip + ":" + std::to_string(actual_port));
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
        return;
    }
    net_client_.set_interp_delay(console_.get_float("cl_interp", 0.05f));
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
        return;
    }
    friends_.set_presence(net::FriendPresence::InMatch, world_info_.map_name, resolved->to_string());
    net::SavedServerEntry hist{};
    hist.address = resolved->to_string();
    hist.hostname = addr_text;
    hist.map_name = world_info_.map_name;
    hist.game_dir = (mod_manifest_.kind == formats::ModKind::CounterStrike) ? "cstrike" : "valve";
    server_list_store_.record_history(hist);
    chat_lines_.push_back("CONNECTING TO " + resolved->to_string() + "...");
}

Result<bool> Engine::connect_to_server(std::string_view address_text, std::string_view password) {
    disconnect_multiplayer();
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
    friends_.set_presence(net::FriendPresence::InMatch, world_info_.map_name, parsed->to_string());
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
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    net_client_.disconnect();
    net_server_.stop();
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
    friends_.set_presence(net::FriendPresence::InMenu);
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
}

void Engine::cycle_spectator_target(int delta) noexcept {
    const auto& bots = cs_match_.bots();
    if (bots.empty()) {
        spec_target_idx_ = 0;
        return;
    }
    const int n = static_cast<int>(bots.size());
    const int step = (delta >= 0) ? 1 : -1;
    int cur = spec_target_idx_;
    if (cur < 0 || cur >= n) cur = 0;
    for (int i = 0; i < n; ++i) {
        cur = (cur + step + n) % n;
        if (bots[static_cast<std::size_t>(cur)].alive) {
            spec_target_idx_ = cur;
            return;
        }
    }
    spec_target_idx_ = (spec_target_idx_ + step + n) % n;
}


std::filesystem::path Engine::discover_steam_halflife_root() {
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
    (void)friends_.load_from_disk(config_dir);
    const std::string pname = console_.get_string("name", "");
    if (!pname.empty() && friends_.identity().display_name == "Player") {
        friends_.set_display_name(pname);
    }
    const std::string relay_str = console_.get_string("sv_relay", "");
    if (!relay_str.empty()) {
        if (auto ra = net::NetAddress::parse(relay_str, net::kDefaultRelayPort); ra) {
            friends_.set_relay_address(*ra);
        }
    }
}

void Engine::save_multiplayer_stores(const std::filesystem::path& config_dir) const {
    (void)server_list_store_.save(config_dir);
    (void)friends_.save_to_disk(config_dir);
}

std::string Engine::generate_active_invite_code() {
    if (!net_server_.is_running()) return {};
    const u16 port = net_server_.bound_port();
    net::NetAddress host_addr{};
    if (friends_.reflexive_address().ipv4_host != 0u) {
        host_addr = friends_.reflexive_address();
        host_addr.port = port;
    } else if (auto local = net::NetAddress::parse(net::detect_local_ipv4(), port); local) {
        host_addr = *local;
    } else {
        host_addr = net::NetAddress::loopback(port);
    }
    const u64 bucket = static_cast<u64>(std::max(0.0, net_clock_s_) / 300.0);
    const u16 token = net::derive_invite_token(friends_.identity().secret_key_hex, port, bucket);
    net_server_.register_invite_token(token, net_clock_s_ + 300.0);
    active_invite_code_ = net::encode_invite_code(host_addr.ipv4_host, host_addr.port, token);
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
        return "Hosting " + net::detect_local_ipv4() + ":" + std::to_string(net_server_.bound_port()) +
               " (" + std::to_string(net_server_.connected_player_count()) + "/" +
               std::to_string(net_server_.config().max_players) + " players)";
    }
    if (net_client_.is_connected()) {
        return "Connected to " + net_client_.server_hostname() + " (" +
               std::to_string(net_client_.ping_ms()) + " ms)";
    }
    if (net_client_.state() == net::ClientConnState::Connecting) {
        return "Connecting to " + net_client_.server_address().to_string() + "...";
    }
    return "Offline (LAN IP: " + net::detect_local_ipv4() + ")";
}

std::vector<std::string> Engine::resolve_remote_player_model_candidates(
    bool is_cs_mode, net::TeamId team, u8 slot, std::string_view requested_model
) {
    static constexpr std::array<const char*, 4> kCsCtModels = {"urban", "gsg9", "sas", "gign"};
    static constexpr std::array<const char*, 4> kCsTModels  = {"terror", "leet", "arctic", "guerilla"};
    static constexpr std::array<const char*, 4> kHlModels   = {"gordon", "helmet", "barney", "gina"};

    std::vector<std::string> out;
    auto push_model = [&](std::string_view name) {
        if (name.empty()) return;
        std::string clean;
        clean.reserve(name.size());
        for (char c : name) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') {
                clean.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            }
        }
        if (clean.empty()) return;
        std::string path = "models/player/" + clean + "/" + clean + ".mdl";
        for (const auto& existing : out) {
            if (existing == path) return;
        }
        out.push_back(std::move(path));
    };

    const std::string req_lower = formats::to_lower_ascii(requested_model);
    if (is_cs_mode) {
        auto is_cs_model = [](std::string_view m) -> bool {
            return m == "urban" || m == "gsg9" || m == "sas" || m == "gign" ||
                   m == "terror" || m == "leet" || m == "arctic" || m == "guerilla" || m == "vip";
        };
        // Prefer team-appropriate CS 1.6 models; honor explicit CS model only if it belongs to CS 1.6
        const bool is_ct = (team == net::TeamId::Blue) || (team == net::TeamId::None && (slot % 2u == 0u));
        const auto& primary_pool = is_ct ? kCsCtModels : kCsTModels;
        const auto& secondary_pool = is_ct ? kCsTModels : kCsCtModels;
        if (is_cs_model(req_lower)) {
            const bool req_is_ct = (req_lower == "urban" || req_lower == "gsg9" || req_lower == "sas" || req_lower == "gign" || req_lower == "vip");
            if (team == net::TeamId::None || req_is_ct == is_ct) {
                push_model(req_lower);
            }
        }
        const std::size_t start_idx = static_cast<std::size_t>(slot % 4u);
        for (std::size_t k = 0; k < primary_pool.size(); ++k) {
            push_model(primary_pool[(start_idx + k) % primary_pool.size()]);
        }
        for (std::size_t k = 0; k < secondary_pool.size(); ++k) {
            push_model(secondary_pool[(start_idx + k) % secondary_pool.size()]);
        }
        out.emplace_back("models/player.mdl");
    } else {
        if (!req_lower.empty()) {
            push_model(req_lower);
        }
        const std::size_t start_idx = static_cast<std::size_t>(slot % kHlModels.size());
        for (std::size_t k = 0; k < kHlModels.size(); ++k) {
            push_model(kHlModels[(start_idx + k) % kHlModels.size()]);
        }
        out.emplace_back("models/player.mdl");
    }
    return out;
}

void Engine::ensure_remote_player_model_loaded() {
    if (!device_) return;
    {
        std::scoped_lock lock(asset_mutex_);
        if (!remote_player_mdl_dirty_) return;
        remote_player_mdl_dirty_ = false;
    }

    static constexpr std::array<const char*, 4> kPlayerModelPaths = {
        "models/player/gordon/gordon.mdl",
        "models/player/helmet/helmet.mdl",
        "models/player/barney/barney.mdl",
        "models/player.mdl"
    };
    for (const char* path : kPlayerModelPaths) {
        const std::string key = normalize_rel_key(path);
        if (auto bytes = read_registered_asset(key); bytes) {
            std::vector<u8> tex_bytes;
            if (key.size() > 4) {
                const std::string tkey = key.substr(0, key.size() - 4) + "t.mdl";
                if (auto tb = read_registered_asset(tkey); tb) {
                    tex_bytes = std::move(*tb);
                }
            }
            if (auto parsed = formats::parse_mdl10(bytes.value(), tex_bytes);
                parsed && !parsed.value().vertices.empty() && !parsed.value().indices.empty() &&
                !parsed.value().textures.empty()) {
                remote_player_mdl_ = std::move(parsed).value();
                std::vector<rhi::WorldTextureData> texs;
                texs.reserve(remote_player_mdl_.textures.size());
                for (const auto& t : remote_player_mdl_.textures) {
                    texs.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
                }
                if (device_->upload_dynamic_entity_textures(texs)) {
                    remote_player_mdl_loaded_ = true;
                    dyn_tex_atlas_dirty_ = true;
                    core::log_info("PlayerModel", "Loaded authentic Half-Life player MDL: " + key);
                    return;
                }
            }
        }
    }
    remote_player_mdl_loaded_ = false;
}

Engine::MdlWeaponGrip Engine::classify_weapon_grip(
    std::string_view weapon_classname, std::string_view weapon_worldmodel
) noexcept {
    const std::string cls = formats::to_lower_ascii(weapon_classname);
    const std::string wm  = formats::to_lower_ascii(weapon_worldmodel);
    if (cls.empty() && wm.empty()) {
        return MdlWeaponGrip::Unarmed;
    }
    auto has_any = [&](std::initializer_list<std::string_view> tokens) -> bool {
        for (const auto tok : tokens) {
            if ((!cls.empty() && cls.find(tok) != std::string::npos) ||
                (!wm.empty() && wm.find(tok) != std::string::npos)) {
                return true;
            }
        }
        return false;
    };
    if (has_any({"crowbar", "knife", "wrench", "spanner"})) {
        return MdlWeaponGrip::Melee;
    }
    if (has_any({"c4", "backpack", "grenade", "hegrenade", "flashbang", "smokegrenade", "satchel", "tripmine", "snark", "squeak"})) {
        return MdlWeaponGrip::ThrowableOrC4;
    }
    if (has_any({"rpg", "gauss", "egon", "hornet", "hgun", "m249"})) {
        return MdlWeaponGrip::HeavyOrRpg;
    }
    if (has_any({"shotgun", "_m3", "weapon_m3", "xm1014"})) {
        return MdlWeaponGrip::Shotgun;
    }
    if (has_any({"crossbow", "awp", "scout", "g3sg1", "sg550"})) {
        return MdlWeaponGrip::SniperOrCrossbow;
    }
    if (has_any({"9mmhandgun", "glock", "usp", "deagle", "p228", "fiveseven", "elite", "357", "python", "eagle"})) {
        return MdlWeaponGrip::OneHanded;
    }
    return MdlWeaponGrip::RifleOrMp5;
}

std::vector<std::string> Engine::resolve_held_weapon_model_candidates(
    std::string_view weapon_classname, std::string_view weapon_worldmodel
) {
    std::vector<std::string> out;
    auto push_unique = [&](std::string path) {
        if (path.empty()) return;
        for (char& ch : path) {
            if (ch == '\\') ch = '/';
            else ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        for (const auto& existing : out) {
            if (existing == path) return;
        }
        out.push_back(std::move(path));
    };

    const std::string cls = formats::to_lower_ascii(weapon_classname);
    // 1. Canonical GoldSrc third-person bone-merged p_*.mdl mappings (Half-Life 1 & Counter-Strike 1.6)
    if (cls == "weapon_crowbar") {
        push_unique("models/p_crowbar.mdl");
    } else if (cls == "weapon_knife") {
        push_unique("models/p_knife.mdl");
        push_unique("models/p_crowbar.mdl");
    } else if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") {
        push_unique("models/p_9mmhandgun.mdl");
        push_unique("models/p_glock.mdl");
        push_unique("models/p_glock18.mdl");
    } else if (cls == "weapon_glock18") {
        push_unique("models/p_glock18.mdl");
        push_unique("models/p_9mmhandgun.mdl");
    } else if (cls == "weapon_usp") {
        push_unique("models/p_usp.mdl");
    } else if (cls == "weapon_deagle") {
        push_unique("models/p_deagle.mdl");
    } else if (cls == "weapon_p228") {
        push_unique("models/p_p228.mdl");
    } else if (cls == "weapon_fiveseven") {
        push_unique("models/p_fiveseven.mdl");
    } else if (cls == "weapon_elite") {
        push_unique("models/p_elite.mdl");
    } else if (cls == "weapon_357" || cls == "weapon_python") {
        push_unique("models/p_357.mdl");
    } else if (cls == "weapon_shotgun") {
        push_unique("models/p_shotgun.mdl");
    } else if (cls == "weapon_m3") {
        push_unique("models/p_m3.mdl");
    } else if (cls == "weapon_xm1014") {
        push_unique("models/p_xm1014.mdl");
    } else if (cls == "weapon_9mmar" || cls == "weapon_mp5") {
        push_unique("models/p_9mmar.mdl");
        push_unique("models/p_mp5.mdl");
    } else if (cls == "weapon_mp5navy") {
        push_unique("models/p_mp5.mdl");
        push_unique("models/p_9mmar.mdl");
    } else if (cls == "weapon_crossbow") {
        push_unique("models/p_crossbow.mdl");
    } else if (cls == "weapon_rpg") {
        push_unique("models/p_rpg.mdl");
    } else if (cls == "weapon_gauss") {
        push_unique("models/p_gauss.mdl");
    } else if (cls == "weapon_egon") {
        push_unique("models/p_egon.mdl");
    } else if (cls == "weapon_hornetgun") {
        push_unique("models/p_hgun.mdl");
    } else if (cls == "weapon_handgrenade") {
        push_unique("models/p_grenade.mdl");
    } else if (cls == "weapon_satchel") {
        push_unique("models/p_satchel.mdl");
    } else if (cls == "weapon_tripmine") {
        push_unique("models/p_tripmine.mdl");
    } else if (cls == "weapon_snark") {
        push_unique("models/p_squeak.mdl");
    } else if (cls == "weapon_c4") {
        push_unique("models/p_c4.mdl");
    } else if (cls.rfind("weapon_", 0) == 0 && cls.size() > 7u) {
        push_unique("models/p_" + cls.substr(7u) + ".mdl");
    }

    // 2. Derive models/p_<stem>.mdl from models/w_<stem>.mdl
    if (!weapon_worldmodel.empty()) {
        std::string wm = formats::to_lower_ascii(weapon_worldmodel);
        for (char& ch : wm) {
            if (ch == '\\') ch = '/';
        }
        const auto pos = wm.find("/w_");
        if (pos != std::string::npos) {
            std::string p_cand = wm;
            p_cand[pos + 1u] = 'p';
            push_unique(std::move(p_cand));
        } else if (wm.rfind("w_", 0) == 0) {
            push_unique("models/p_" + wm.substr(2u));
        }
    }

    // 3. Fallback to w_*.mdl worldmodels only when p_*.mdl is absent on disk
    if (!weapon_worldmodel.empty()) {
        push_unique(std::string(weapon_worldmodel));
    }
    if (cls == "weapon_crowbar") push_unique("models/w_crowbar.mdl");
    else if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") push_unique("models/w_9mmhandgun.mdl");
    else if (cls == "weapon_357") push_unique("models/w_357.mdl");
    else if (cls == "weapon_shotgun") push_unique("models/w_shotgun.mdl");
    else if (cls == "weapon_9mmar") push_unique("models/w_9mmar.mdl");
    else if (cls == "weapon_crossbow") push_unique("models/w_crossbow.mdl");
    else if (cls == "weapon_rpg") push_unique("models/w_rpg.mdl");
    else if (cls == "weapon_gauss") push_unique("models/w_gauss.mdl");
    else if (cls == "weapon_egon") push_unique("models/w_egon.mdl");
    else if (cls == "weapon_handgrenade") push_unique("models/w_grenade.mdl");
    else if (cls == "weapon_satchel") push_unique("models/w_satchel.mdl");
    else if (cls == "weapon_c4") push_unique("models/w_c4.mdl");
    else if (cls.rfind("weapon_", 0) == 0 && cls.size() > 7u && cls != "weapon_knife") {
        push_unique("models/w_" + cls.substr(7u) + ".mdl");
    }

    return out;
}

const Engine::CachedWorldMdl* Engine::resolve_held_weapon_mdl(
    std::string_view weapon_classname, std::string_view weapon_worldmodel, bool& out_is_p_model
) {
    out_is_p_model = false;
    const auto candidates = resolve_held_weapon_model_candidates(weapon_classname, weapon_worldmodel);
    for (const auto& cand : candidates) {
        if (const CachedWorldMdl* wm = get_or_load_world_mdl(cand)) {
            out_is_p_model = (cand.find("/p_") != std::string::npos || cand.rfind("p_", 0) == 0);
            return wm;
        }
    }
    return nullptr;
}

const Engine::CachedWorldMdl* Engine::get_or_load_world_mdl(std::string_view rel_path) {
    if (rel_path.empty()) return nullptr;
    const std::string key = normalize_rel_key(rel_path);
    if (auto it = world_mdl_cache_.find(key); it != world_mdl_cache_.end()) {
        return it->second.valid ? &it->second : nullptr;
    }
    CachedWorldMdl entry{};
    if (auto bytes = read_registered_asset(key); bytes) {
        std::vector<u8> t_bytes;
        std::vector<std::vector<u8>> seq_storage;
        std::vector<std::span<const u8>> seq_spans;
        if (key.size() > 4) {
            const std::string stem = key.substr(0, key.size() - 4);
            const std::string t_key = stem + "t.mdl";
            if (auto tb = read_registered_asset(t_key); tb) {
                t_bytes = std::move(*tb);
            }
            for (int sg = 1; sg <= 8; ++sg) {
                const std::string sg_key = stem + (sg < 10 ? "0" : "") + std::to_string(sg) + ".mdl";
                if (auto sb = read_registered_asset(sg_key); sb) {
                    seq_storage.push_back(std::move(*sb));
                } else {
                    break;
                }
            }
            seq_spans.reserve(seq_storage.size());
            for (const auto& buf : seq_storage) {
                seq_spans.emplace_back(buf);
            }
        }
        if (auto parsed = formats::parse_mdl10(bytes.value(), t_bytes, seq_spans);
            parsed && !parsed.value().indices.empty()) {
            entry.model = std::move(parsed).value();
            f32 min_y = 0.0f;
            if (!entry.model.vertices.empty()) {
                min_y = entry.model.vertices[0].pos[1];
                for (const auto& v : entry.model.vertices) {
                    if (v.pos[1] < min_y) min_y = v.pos[1];
                }
            }
            entry.rest_min_y = min_y;

            auto find_seq = [&](std::initializer_list<std::string_view> hints, u32 fallback = 0u) -> u32 {
                const i32 found = formats::find_mdl_sequence(entry.model, hints);
                return (found >= 0) ? static_cast<u32>(found) : fallback;
            };

            entry.seq_idle        = find_seq({"look_idle", "idle1", "idle", "deep_idle", "ref_aim_mp5", "ref_aim_rifle"});
            entry.seq_walk        = find_seq({"walk", "walk2handed", "run", "idle1", "idle"}, entry.seq_idle);
            entry.seq_run         = find_seq({"run", "run2", "walk", "idle1"}, entry.seq_walk);
            entry.seq_crouch_idle = find_seq({"crouch_idle", "crouch_aim_mp5", "crouch_aim_rifle", "crouch_aim_onehanded", "crouch"}, entry.seq_idle);
            entry.seq_crouch_walk = find_seq({"crouch", "crawl", "crouch_walk", "crouch_run", "crouch_idle"}, entry.seq_crouch_idle);
            entry.seq_crouch      = entry.seq_crouch_idle;
            entry.seq_shoot       = find_seq({"ref_shoot_rifle", "ref_shoot_mp5", "ref_shoot_ak47", "ref_shoot_carbine", "ref_shoot_onehanded"}, entry.seq_idle);
            entry.seq_reload      = find_seq({"ref_reload_rifle", "ref_reload_mp5", "ref_reload_ak47", "ref_reload_carbine", "ref_reload_onehanded"}, entry.seq_idle);
            entry.seq_plant       = find_seq({"crouch_aim_c4", "crouch_shoot_c4", "ref_aim_c4", "crouch_idle"}, entry.seq_crouch_idle);
            entry.seq_dead        = find_seq({"die_simple", "die_backwards", "die_forwards", "death1", "death2", "death3", "head", "gutshot"}, entry.seq_idle);

            auto build_grip = [&](
                std::initializer_list<std::string_view> st_aim,
                std::initializer_list<std::string_view> st_shoot,
                std::initializer_list<std::string_view> st_reload,
                std::initializer_list<std::string_view> cr_aim,
                std::initializer_list<std::string_view> cr_shoot,
                std::initializer_list<std::string_view> cr_reload
            ) -> MdlGripSeqSet {
                MdlGripSeqSet gs{};
                gs.stand_aim     = find_seq(st_aim, entry.seq_idle);
                gs.stand_shoot   = find_seq(st_shoot, gs.stand_aim);
                gs.stand_reload  = find_seq(st_reload, gs.stand_aim);
                gs.crouch_aim    = find_seq(cr_aim, entry.seq_crouch_idle);
                gs.crouch_shoot  = find_seq(cr_shoot, gs.crouch_aim);
                gs.crouch_reload = find_seq(cr_reload, gs.crouch_aim);
                return gs;
            };

            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::Unarmed)] = MdlGripSeqSet{
                entry.seq_idle, entry.seq_idle, entry.seq_idle,
                entry.seq_crouch_idle, entry.seq_crouch_idle, entry.seq_crouch_idle
            };
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::Melee)] = build_grip(
                {"ref_aim_crowbar", "ref_aim_knife", "ref_aim_onehanded"},
                {"ref_shoot_crowbar", "ref_shoot_knife", "ref_shoot_onehanded"},
                {"ref_aim_crowbar", "ref_aim_knife"},
                {"crouch_aim_crowbar", "crouch_aim_knife", "crouch_aim_onehanded"},
                {"crouch_shoot_crowbar", "crouch_shoot_knife", "crouch_shoot_onehanded"},
                {"crouch_aim_crowbar", "crouch_aim_knife"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::OneHanded)] = build_grip(
                {"ref_aim_onehanded", "ref_aim_python", "ref_aim_dualpistols"},
                {"ref_shoot_onehanded", "ref_shoot_python", "ref_shoot_dualpistols"},
                {"ref_reload_onehanded", "ref_reload_python", "ref_reload_dualpistols", "ref_reload_mp5", "ref_reload_rifle"},
                {"crouch_aim_onehanded", "crouch_aim_python", "crouch_aim_dualpistols"},
                {"crouch_shoot_onehanded", "crouch_shoot_python", "crouch_shoot_dualpistols"},
                {"crouch_reload_onehanded", "ref_reload_onehanded", "crouch_aim_onehanded"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::Shotgun)] = build_grip(
                {"ref_aim_shotgun", "ref_aim_rifle", "ref_aim_mp5"},
                {"ref_shoot_shotgun", "ref_shoot_rifle", "ref_shoot_mp5"},
                {"ref_reload_shotgun", "ref_reload_rifle", "ref_reload_mp5"},
                {"crouch_aim_shotgun", "crouch_aim_rifle", "crouch_aim_mp5"},
                {"crouch_shoot_shotgun", "crouch_shoot_rifle", "crouch_shoot_mp5"},
                {"crouch_reload_shotgun", "ref_reload_shotgun", "crouch_aim_shotgun"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::RifleOrMp5)] = build_grip(
                {"ref_aim_mp5", "ref_aim_rifle", "ref_aim_ak47", "ref_aim_carbine"},
                {"ref_shoot_mp5", "ref_shoot_rifle", "ref_shoot_ak47", "ref_shoot_carbine"},
                {"ref_reload_mp5", "ref_reload_rifle", "ref_reload_ak47", "ref_reload_carbine"},
                {"crouch_aim_mp5", "crouch_aim_rifle", "crouch_aim_ak47", "crouch_aim_carbine"},
                {"crouch_shoot_mp5", "crouch_shoot_rifle", "crouch_shoot_ak47", "crouch_shoot_carbine"},
                {"crouch_reload_mp5", "crouch_reload_rifle", "ref_reload_mp5", "ref_reload_rifle"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::SniperOrCrossbow)] = build_grip(
                {"ref_aim_bow", "ref_aim_crossbow", "ref_aim_awp", "ref_aim_rifle", "ref_aim_mp5"},
                {"ref_shoot_bow", "ref_shoot_crossbow", "ref_shoot_awp", "ref_shoot_rifle", "ref_shoot_mp5"},
                {"ref_reload_bow", "ref_reload_crossbow", "ref_reload_awp", "ref_reload_rifle", "ref_reload_mp5"},
                {"crouch_aim_bow", "crouch_aim_crossbow", "crouch_aim_awp", "crouch_aim_rifle", "crouch_aim_mp5"},
                {"crouch_shoot_bow", "crouch_shoot_crossbow", "crouch_shoot_awp", "crouch_shoot_rifle", "crouch_shoot_mp5"},
                {"crouch_reload_bow", "crouch_reload_awp", "ref_reload_rifle"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::HeavyOrRpg)] = build_grip(
                {"ref_aim_rpg", "ref_aim_gauss", "ref_aim_egon", "ref_aim_m249", "ref_aim_mp5", "ref_aim_rifle"},
                {"ref_shoot_rpg", "ref_shoot_gauss", "ref_shoot_egon", "ref_shoot_m249", "ref_shoot_mp5", "ref_shoot_rifle"},
                {"ref_reload_rpg", "ref_reload_m249", "ref_reload_mp5", "ref_reload_rifle"},
                {"crouch_aim_rpg", "crouch_aim_gauss", "crouch_aim_egon", "crouch_aim_m249", "crouch_aim_mp5", "crouch_aim_rifle"},
                {"crouch_shoot_rpg", "crouch_shoot_gauss", "crouch_shoot_egon", "crouch_shoot_m249", "crouch_shoot_mp5", "crouch_shoot_rifle"},
                {"crouch_reload_rpg", "crouch_reload_m249", "ref_reload_rpg", "ref_reload_m249"}
            );
            entry.grip_seqs[static_cast<std::size_t>(MdlWeaponGrip::ThrowableOrC4)] = build_grip(
                {"ref_aim_c4", "ref_aim_grenade", "ref_aim_squeak", "ref_aim_trip", "ref_aim_onehanded"},
                {"ref_shoot_c4", "ref_shoot_grenade", "ref_shoot_squeak", "ref_shoot_trip", "ref_shoot_onehanded"},
                {"ref_aim_c4", "ref_aim_grenade", "ref_aim_squeak"},
                {"crouch_aim_c4", "crouch_aim_grenade", "crouch_aim_squeak", "crouch_aim_trip", "crouch_aim_onehanded"},
                {"crouch_shoot_c4", "crouch_shoot_grenade", "crouch_shoot_squeak", "crouch_shoot_trip", "crouch_shoot_onehanded"},
                {"crouch_aim_c4", "crouch_aim_grenade"}
            );

            entry.valid = true;
            dyn_tex_atlas_dirty_ = true;
        }
    }
    auto [it, _] = world_mdl_cache_.emplace(key, std::move(entry));
    return it->second.valid ? &it->second : nullptr;
}

void Engine::rebuild_dynamic_entity_texture_atlas() {
    if (!device_ || !dyn_tex_atlas_dirty_) return;
    dyn_tex_atlas_dirty_ = false;
    std::vector<rhi::WorldTextureData> all_tex;
    if (remote_player_mdl_loaded_) {
        for (const auto& t : remote_player_mdl_.textures) {
            all_tex.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
        }
    }
    for (auto& [k, entry] : world_mdl_cache_) {
        if (!entry.valid) continue;
        entry.tex_base = static_cast<u32>(all_tex.size());
        for (const auto& t : entry.model.textures) {
            all_tex.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
        }
    }
    if (!all_tex.empty()) {
        (void)device_->upload_dynamic_entity_textures(all_tex);
    }
}

void Engine::update_remote_player_meshes(const rhi::FrameInput& cam, f32 aspect) {
    last_culled_entities_ = 0u;
    if (!device_) return;
    const bool has_cs_entities =
        !cs_match_.bots().empty() || !cs_match_.hostages().empty() ||
        cs_match_.c4_planted() || !cs_match_.dropped_weapons().empty() ||
        !cs_match_.grenades().empty() || !projectiles_.empty();
    if (!net_client_.is_connected() && !has_cs_entities) {
        if (!scratch_remote_verts_.empty()) {
            scratch_remote_verts_.clear();
            device_->update_dynamic_entities({});
        }
        return;
    }

    const auto remotes = net_client_.is_connected()
        ? net_client_.sample_remote_players(net_clock_s_)
        : decltype(net_client_.sample_remote_players(0.0)){};
    scratch_remote_verts_.clear();
    if (remotes.empty() && !has_cs_entities) {
        device_->update_dynamic_entities({});
        return;
    }

    auto emit_box = [&](Vec3 base_yup, f32 yaw, Vec3 mn, Vec3 mx, f32 u0, f32 u1) {
        const f32 cy = std::cos(yaw);
        const f32 sy = std::sin(yaw);
        auto xf = [&](Vec3 p) -> Vec3 {
            return {
                p.x * cy + p.z * sy + base_yup.x,
                p.y + base_yup.y,
                -p.x * sy + p.z * cy + base_yup.z
            };
        };
        auto xfn = [&](Vec3 n) -> Vec3 {
            return {n.x * cy + n.z * sy, n.y, -n.x * sy + n.z * cy};
        };
        auto quad = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n) {
            const Vec3 pa = xf(a), pb = xf(b), pc = xf(c), pd = xf(d);
            const Vec3 wn = xfn(n);
            const rhi::WorldVertexData va{{pa.x, pa.y, pa.z}, {wn.x, wn.y, wn.z}, {u0, 0}, {0, 0}, 5.0f};
            const rhi::WorldVertexData vb{{pb.x, pb.y, pb.z}, {wn.x, wn.y, wn.z}, {u1, 0}, {0, 0}, 5.0f};
            const rhi::WorldVertexData vc{{pc.x, pc.y, pc.z}, {wn.x, wn.y, wn.z}, {u1, 1}, {0, 0}, 5.0f};
            const rhi::WorldVertexData vd{{pd.x, pd.y, pd.z}, {wn.x, wn.y, wn.z}, {u0, 1}, {0, 0}, 5.0f};
            scratch_remote_verts_.push_back(va);
            scratch_remote_verts_.push_back(vb);
            scratch_remote_verts_.push_back(vc);
            scratch_remote_verts_.push_back(va);
            scratch_remote_verts_.push_back(vc);
            scratch_remote_verts_.push_back(vd);
        };
        quad({mn.x, mx.y, mx.z}, {mx.x, mx.y, mx.z}, {mx.x, mx.y, mn.z}, {mn.x, mx.y, mn.z}, {0, 1, 0});
        quad({mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mn.y, mx.z}, {mn.x, mn.y, mx.z}, {0, -1, 0});
        quad({mx.x, mn.y, mx.z}, {mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z}, {mx.x, mx.y, mx.z}, {1, 0, 0});
        quad({mn.x, mn.y, mn.z}, {mn.x, mn.y, mx.z}, {mn.x, mx.y, mx.z}, {mn.x, mx.y, mn.z}, {-1, 0, 0});
        quad({mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}, {0, 0, 1});
        quad({mx.x, mn.y, mn.z}, {mn.x, mn.y, mn.z}, {mn.x, mx.y, mn.z}, {mx.x, mx.y, mn.z}, {0, 0, -1});
    };

    scratch_remote_batches_.clear();

    auto push_fallback_batch = [&](u32 start_v) {
        const u32 cnt = static_cast<u32>(scratch_remote_verts_.size()) - start_v;
        if (cnt > 0u) {
            scratch_remote_batches_.push_back(rhi::WorldBatchData{0xFFFFFFFFu, start_v, cnt, false});
        }
    };

    const bool is_cs_mode = (mod_manifest_.kind == formats::ModKind::CounterStrike);
    auto resolve_remote_player_mdl = [&](const net::RemotePlayerRenderState& rp) -> const CachedWorldMdl* {
        const auto candidates = resolve_remote_player_model_candidates(is_cs_mode, rp.team, rp.slot, rp.model_name);
        for (const auto& path : candidates) {
            if (const CachedWorldMdl* wm = get_or_load_world_mdl(path)) {
                return wm;
            }
        }
        return nullptr;
    };

    auto remote_weapon_classname = [&](const net::RemotePlayerRenderState& rp) -> const char* {
        const auto wid = static_cast<world::WeaponId>(rp.weapon_id);
        if (is_cs_mode) {
            const bool is_ct = (rp.team == net::TeamId::Blue) || (rp.team == net::TeamId::None && (rp.slot % 2u == 0u));
            switch (wid) {
                case world::WeaponId::Crowbar:     return "weapon_knife";
                case world::WeaponId::Handgun9mm:  return is_ct ? "weapon_usp" : "weapon_glock18";
                case world::WeaponId::Magnum357:   return "weapon_deagle";
                case world::WeaponId::Shotgun:     return "weapon_m3";
                case world::WeaponId::Mp5:         return is_ct ? "weapon_m4a1" : "weapon_ak47";
                case world::WeaponId::HandGrenade: return "weapon_hegrenade";
                case world::WeaponId::Crossbow:    return "weapon_awp";
                case world::WeaponId::Satchel:     return "weapon_c4";
                default:                           return is_ct ? "weapon_m4a1" : "weapon_ak47";
            }
        }
        switch (wid) {
            case world::WeaponId::Crowbar:     return "weapon_crowbar";
            case world::WeaponId::Handgun9mm:  return "weapon_9mmhandgun";
            case world::WeaponId::Magnum357:   return "weapon_357";
            case world::WeaponId::Shotgun:     return "weapon_shotgun";
            case world::WeaponId::Mp5:         return "weapon_9mmar";
            case world::WeaponId::HandGrenade: return "weapon_handgrenade";
            case world::WeaponId::Crossbow:    return "weapon_crossbow";
            case world::WeaponId::Rpg:         return "weapon_rpg";
            case world::WeaponId::Gauss:       return "weapon_gauss";
            case world::WeaponId::Egon:        return "weapon_egon";
            case world::WeaponId::Satchel:     return "weapon_satchel";
            case world::WeaponId::Count:       break;
        }
        return "weapon_9mmhandgun";
    };

    // Pre-load per-player MDLs & third-person p_*.mdl weapons before building the shared texture atlas
    for (const auto& rp : remotes) {
        if (!rp.alive || rp.spectating) continue;
        (void)resolve_remote_player_mdl(rp);
        bool dummy_p = false;
        (void)resolve_held_weapon_mdl(remote_weapon_classname(rp), {}, dummy_p);
    }

    auto resolve_bot_mdl = [&](const world::CsBot& bot) -> const CachedWorldMdl* {
        if (!is_cs_mode) {
            static constexpr std::array<const char*, 7> kHlBotModels = {
                "models/player/gordon/gordon.mdl",
                "models/player/helmet/helmet.mdl",
                "models/player/gina/gina.mdl",
                "models/player/hgrunt/hgrunt.mdl",
                "models/player/robo/robo.mdl",
                "models/player/barney/barney.mdl",
                "models/player/zombie/zombie.mdl"
            };
            const std::size_t start_idx = static_cast<std::size_t>(
                (static_cast<u32>(bot.id >= 0 ? bot.id : 0) + bot.model_variant) % kHlBotModels.size()
            );
            for (std::size_t k = 0; k < kHlBotModels.size(); ++k) {
                if (const CachedWorldMdl* wm = get_or_load_world_mdl(kHlBotModels[(start_idx + k) % kHlBotModels.size()])) {
                    return wm;
                }
            }
            if (const CachedWorldMdl* wm = get_or_load_world_mdl("models/player.mdl")) return wm;
            return nullptr;
        }
        static constexpr std::array<const char*, 4> kCtModels = {
            "models/player/urban/urban.mdl",
            "models/player/gsg9/gsg9.mdl",
            "models/player/sas/sas.mdl",
            "models/player/gign/gign.mdl"
        };
        static constexpr std::array<const char*, 4> kTModels = {
            "models/player/terror/terror.mdl",
            "models/player/leet/leet.mdl",
            "models/player/arctic/arctic.mdl",
            "models/player/guerilla/guerilla.mdl"
        };
        const auto& pool = (bot.team == world::kCsTeamCT) ? kCtModels : kTModels;
        const std::size_t start_idx = static_cast<std::size_t>(bot.model_variant % 4u);
        for (std::size_t k = 0; k < pool.size(); ++k) {
            if (const CachedWorldMdl* wm = get_or_load_world_mdl(pool[(start_idx + k) % pool.size()])) {
                return wm;
            }
        }
        if (const CachedWorldMdl* wm = get_or_load_world_mdl("models/player.mdl")) return wm;
        return nullptr;
    };

    auto resolve_hostage_mdl = [&](const world::CsHostage& h) -> const CachedWorldMdl* {
        if (!h.model_path.empty()) {
            if (const CachedWorldMdl* wm = get_or_load_world_mdl(h.model_path)) return wm;
        }
        if (const CachedWorldMdl* wm = get_or_load_world_mdl("models/hostage.mdl")) return wm;
        if (const CachedWorldMdl* wm = get_or_load_world_mdl("models/scientist.mdl")) return wm;
        return nullptr;
    };

    // Pre-load all needed bot, hostage, third-person p_*.mdl weapon, C4, grenade, and projectile MDLs
    // BEFORE rebuilding the shared dynamic entity texture atlas once.
    for (const auto& bot : cs_match_.bots()) {
        if (!bot.alive && bot.death_timer >= 3.5f) continue;
        (void)resolve_bot_mdl(bot);
        if (bot.alive && (!bot.weapon_classname.empty() || !bot.weapon_worldmodel.empty())) {
            bool dummy_p = false;
            (void)resolve_held_weapon_mdl(bot.weapon_classname, bot.weapon_worldmodel, dummy_p);
        }
    }
    for (const auto& h : cs_match_.hostages()) {
        if (!h.alive || h.rescued) continue;
        (void)resolve_hostage_mdl(h);
    }
    const CachedWorldMdl* c4_mdl = cs_match_.c4_planted() ? get_or_load_world_mdl("models/w_c4.mdl") : nullptr;
    for (const auto& dw : cs_match_.dropped_weapons()) {
        if (!dw.worldmodel_path.empty()) (void)get_or_load_world_mdl(dw.worldmodel_path);
        else if (dw.is_c4) (void)get_or_load_world_mdl("models/w_c4.mdl");
    }
    for (const auto& g : cs_match_.grenades()) {
        if (!g.detonated) {
            const char* gm = (g.kind == world::CsGrenade::Kind::Flashbang) ? "models/w_flashbang.mdl"
                           : (g.kind == world::CsGrenade::Kind::Smoke ? "models/w_smokegrenade.mdl" : "models/w_hegrenade.mdl");
            (void)get_or_load_world_mdl(gm);
        }
    }
    for (const auto& pr : projectiles_) {
        if (pr.kind == world::ProjectileKind::RpgRocket) (void)get_or_load_world_mdl("models/rpgrocket.mdl");
        else if (pr.kind == world::ProjectileKind::HandGrenade || pr.kind == world::ProjectileKind::Mp5Grenade) (void)get_or_load_world_mdl("models/w_grenade.mdl");
        else if (pr.kind == world::ProjectileKind::CrossbowBolt) (void)get_or_load_world_mdl("models/crossbow_bolt.mdl");
        else if (pr.kind == world::ProjectileKind::SatchelCharge) (void)get_or_load_world_mdl("models/w_satchel.mdl");
    }
    rebuild_dynamic_entity_texture_atlas();

    // Fast view-frustum sphere culling (Y-up camera basis matching VulkanDevice projection)
    const f32 cam_cy = std::cos(cam.camera_yaw);
    const f32 cam_sy = std::sin(cam.camera_yaw);
    const f32 cam_cp = std::cos(cam.camera_pitch);
    const f32 cam_sp = std::sin(cam.camera_pitch);
    const Vec3 cam_fwd{cam_sy * cam_cp, cam_sp, -cam_cy * cam_cp};
    const Vec3 cam_right{cam_cy, 0.0f, cam_sy};
    const Vec3 cam_up{-cam_sy * cam_sp, cam_cp, cam_cy * cam_sp};
    const f32 half_fov_rad = std::clamp(cam.fov_degrees, 30.0f, 130.0f) * 0.5f * (math::kPi / 180.0f);
    const f32 tan_v = std::tan(half_fov_rad) * 1.18f; // generous +18% margin so weapons/limbs never pop
    const f32 tan_h = tan_v * std::max(0.5f, aspect);
    auto is_sphere_visible = [&](Vec3 center_y, f32 radius) -> bool {
        if (!cam.use_free_camera) return true;
        const Vec3 d{center_y.x - cam.camera_position.x,
                     center_y.y - cam.camera_position.y,
                     center_y.z - cam.camera_position.z};
        const f32 z = d.x * cam_fwd.x + d.y * cam_fwd.y + d.z * cam_fwd.z;
        if (z < -radius || z > 6000.0f + radius) return false;
        const f32 z_pos = std::max(1.0f, z);
        const f32 x = d.x * cam_right.x + d.y * cam_right.y + d.z * cam_right.z;
        if (std::abs(x) > z_pos * tan_h + radius * 1.45f) return false;
        const f32 y = d.x * cam_up.x + d.y * cam_up.y + d.z * cam_up.z;
        if (std::abs(y) > z_pos * tan_v + radius * 1.45f) return false;
        return true;
    };

    auto emit_posed_batches = [&](const CachedWorldMdl* wm, const std::vector<formats::MdlVertex>& posed_verts,
                                  Vec3 feet_y, f32 base_y, f32 yaw_goldsrc) -> bool {
        if (!wm || !wm->valid || wm->model.batches.empty() || posed_verts.empty()) return false;
        const f32 cy = std::cos(yaw_goldsrc);
        const f32 sy = std::sin(yaw_goldsrc);
        for (const auto& mb : wm->model.batches) {
            const u32 first_v = static_cast<u32>(scratch_remote_verts_.size());
            for (u32 k = 0; k < mb.index_count; ++k) {
                const u32 idx = wm->model.indices[mb.first_index + k];
                if (idx >= posed_verts.size()) continue;
                const auto& v = posed_verts[idx];
                scratch_remote_verts_.push_back(rhi::WorldVertexData{
                    {v.pos[0] * cy + v.pos[2] * sy + feet_y.x,
                     v.pos[1] + base_y,
                     -v.pos[0] * sy + v.pos[2] * cy + feet_y.z},
                    {v.normal[0] * cy + v.normal[2] * sy,
                     v.normal[1],
                     -v.normal[0] * sy + v.normal[2] * cy},
                    {v.uv[0], v.uv[1]},
                    {0.0f, 0.0f},
                    5.0f
                });
            }
            const u32 vcnt = static_cast<u32>(scratch_remote_verts_.size()) - first_v;
            if (vcnt > 0u) {
                const bool masked = (mb.texture_index < wm->model.textures.size()) &&
                                    wm->model.textures[mb.texture_index].alpha_masked;
                scratch_remote_batches_.push_back(rhi::WorldBatchData{
                    wm->tex_base + mb.texture_index, first_v, vcnt, false, 0u, 1.0f, feet_y, masked
                });
            }
        }
        return true;
    };

    auto emit_animated_mdl = [&](const CachedWorldMdl* wm, Vec3 feet_y, f32 yaw_goldsrc, u32 seq, f32 anim_time) -> bool {
        if (!wm || !wm->valid || wm->model.batches.empty()) return false;
        formats::evaluate_mdl10_pose(wm->model, seq, anim_time, scratch_remote_pose_, 0.5f);
        return emit_posed_batches(wm, scratch_remote_pose_, feet_y, feet_y.y - wm->rest_min_y, yaw_goldsrc);
    };

    auto emit_layered_character_mdl = [&](
        const CachedWorldMdl* wm,
        Vec3 feet_y,
        f32 yaw_goldsrc,
        u32 gait_seq,
        f32 gait_time_s,
        u32 upper_seq,
        f32 upper_time_s,
        f32 pitch_blend_01,
        bool prefer_upper_when_unsplit
    ) -> bool {
        scratch_remote_bones_.clear();
        if (!wm || !wm->valid || wm->model.batches.empty()) return false;
        formats::evaluate_mdl10_layered_pose(
            wm->model,
            gait_seq,
            gait_time_s,
            upper_seq,
            upper_time_s,
            pitch_blend_01,
            prefer_upper_when_unsplit,
            scratch_remote_pose_,
            &scratch_remote_bones_
        );
        return emit_posed_batches(wm, scratch_remote_pose_, feet_y, feet_y.y - wm->rest_min_y, yaw_goldsrc);
    };

    auto emit_world_mdl = [&](const CachedWorldMdl* wm, Vec3 pos_y, f32 yaw, f32 pitch = 0.0f, bool goldsrc_plus_x_forward = false) -> bool {
        if (!wm || !wm->valid || wm->model.batches.empty()) return false;
        const f32 cy = std::cos(yaw), sy = std::sin(yaw);
        const f32 cp = std::cos(pitch), sp = std::sin(pitch);
        for (const auto& mb : wm->model.batches) {
            const u32 first_v = static_cast<u32>(scratch_remote_verts_.size());
            for (u32 k = 0; k < mb.index_count; ++k) {
                const u32 idx = wm->model.indices[mb.first_index + k];
                if (idx >= wm->model.vertices.size()) continue;
                const auto& v = wm->model.vertices[idx];
                // GoldSrc projectile MDLs (rpgrocket.mdl, crossbow_bolt.mdl) point along +X in Y-up space;
                // pre-rotate -90 deg around Y (x' = z, z' = -x) so their nose aligns with -Z before pitch & yaw.
                const f32 lx = goldsrc_plus_x_forward ? v.pos[2] : v.pos[0];
                const f32 ly = v.pos[1];
                const f32 lz = goldsrc_plus_x_forward ? -v.pos[0] : v.pos[2];
                const f32 lnx = goldsrc_plus_x_forward ? v.normal[2] : v.normal[0];
                const f32 lny = v.normal[1];
                const f32 lnz = goldsrc_plus_x_forward ? -v.normal[0] : v.normal[2];
                const f32 py1 = ly * cp - lz * sp;
                const f32 pz1 = ly * sp + lz * cp;
                const f32 wx = lx * cy + pz1 * sy + pos_y.x;
                const f32 wy = py1 + pos_y.y;
                const f32 wz = -lx * sy + pz1 * cy + pos_y.z;
                const f32 ny1 = lny * cp - lnz * sp;
                const f32 nz1 = lny * sp + lnz * cp;
                scratch_remote_verts_.push_back(rhi::WorldVertexData{
                    {wx, wy, wz},
                    {lnx * cy + nz1 * sy, ny1, -lnx * sy + nz1 * cy},
                    {v.uv[0], v.uv[1]},
                    {0.0f, 0.0f},
                    5.0f
                });
            }
            const u32 vcnt = static_cast<u32>(scratch_remote_verts_.size()) - first_v;
            if (vcnt > 0u) {
                const bool masked = (mb.texture_index < wm->model.textures.size()) &&
                                    wm->model.textures[mb.texture_index].alpha_masked;
                scratch_remote_batches_.push_back(rhi::WorldBatchData{
                    wm->tex_base + mb.texture_index, first_v, vcnt, false, 0u, 1.0f, pos_y, masked
                });
            }
        }
        return true;
    };

    auto emit_held_weapon_mdl = [&](
        const CachedWorldMdl* char_mdl,
        bool char_bones_valid,
        Vec3 feet_y,
        f32 yaw_goldsrc,
        bool crouching,
        std::string_view weapon_classname,
        std::string_view weapon_worldmodel
    ) {
        bool is_p_model = false;
        const CachedWorldMdl* wmdl = resolve_held_weapon_mdl(weapon_classname, weapon_worldmodel, is_p_model);
        if (!wmdl || !wmdl->valid || wmdl->model.batches.empty()) return;

        // 1. Authentic GoldSrc STUDIO_MERGE: skin p_*.mdl directly against the character's evaluated Bip01 R Hand matrices!
        if (char_bones_valid && char_mdl != nullptr && !scratch_remote_bones_.empty()) {
            if (formats::evaluate_mdl10_merged_pose(
                    wmdl->model, char_mdl->model, scratch_remote_bones_, scratch_attachment_pose_)) {
                (void)emit_posed_batches(
                    wmdl, scratch_attachment_pose_, feet_y, feet_y.y - char_mdl->rest_min_y, yaw_goldsrc
                );
                return;
            }
            // 2. Fallback when only a non-rigged w_*.mdl exists: anchor directly to evaluated Bip01 R Hand bone!
            Vec3 hand_model_yup{};
            if (formats::find_mdl10_hand_anchor_yup(char_mdl->model, scratch_remote_bones_, hand_model_yup)) {
                const f32 cy = std::cos(yaw_goldsrc);
                const f32 sy = std::sin(yaw_goldsrc);
                const f32 base_y = feet_y.y - char_mdl->rest_min_y;
                const Vec3 hand_world_y{
                    hand_model_yup.x * cy + hand_model_yup.z * sy + feet_y.x,
                    hand_model_yup.y + base_y,
                    -hand_model_yup.x * sy + hand_model_yup.z * cy + feet_y.z
                };
                (void)emit_world_mdl(wmdl, hand_world_y, yaw_goldsrc);
                return;
            }
        }

        // 3. Last-resort procedural anchor when no character MDL skeleton was available
        const f32 cy = std::cos(yaw_goldsrc);
        const f32 sy = std::sin(yaw_goldsrc);
        const f32 hand_y = feet_y.y + (crouching ? 24.0f : 44.0f);
        const Vec3 hand_pos{
            feet_y.x + cy * 11.0f + sy * 6.5f,
            hand_y,
            feet_y.z - sy * 11.0f + cy * 6.5f
        };
        (void)emit_world_mdl(wmdl, hand_pos, yaw_goldsrc);
    };

    const f32 remote_dt = (last_remote_anim_clock_s_ > 0.0 && net_clock_s_ >= last_remote_anim_clock_s_)
        ? static_cast<f32>(std::clamp(net_clock_s_ - last_remote_anim_clock_s_, 0.0, 0.1))
        : 0.016f;
    last_remote_anim_clock_s_ = net_clock_s_;

    // Render Multiplayer Remote Players (two-layer gait + weapon-aim/shoot + STUDIO_MERGE p_*.mdl in hand)
    if (!remotes.empty()) {
        const auto active_players = net_client_.active_players();
        const u32 remote_fb_start = static_cast<u32>(scratch_remote_verts_.size());
        for (const auto& rp : remotes) {
            if (!rp.alive || rp.spectating) continue;
            f32 horiz_speed = 0.0f;
            bool is_reloading = false;
            for (const auto& ap : active_players) {
                if (ap.slot == rp.slot) {
                    horiz_speed = std::hypot(ap.velocity_goldsrc.x, ap.velocity_goldsrc.y);
                    is_reloading = (ap.flags & net::kStateReload) != 0u;
                    break;
                }
            }

            auto& trk = remote_anim_trackers_[rp.slot % net::kMaxPlayers];
            trk.upper_time_s = std::min(trk.upper_time_s + remote_dt, 60.0f);
            if (trk.shoot_hold_s > 0.0f) {
                trk.shoot_hold_s = std::max(0.0f, trk.shoot_hold_s - remote_dt);
            }
            if (rp.firing && !trk.prev_firing) {
                trk.upper_time_s = 0.0f;
                trk.shoot_hold_s = 0.26f;
            } else if (rp.firing && trk.shoot_hold_s <= 0.02f) {
                trk.upper_time_s = 0.0f;
                trk.shoot_hold_s = 0.14f;
            }
            trk.prev_firing = rp.firing;
            if (horiz_speed > 12.0f) {
                const f32 ref_spd = rp.crouching ? 85.0f : (horiz_speed < 145.0f ? 115.0f : 220.0f);
                trk.gait_time_s = std::fmod(trk.gait_time_s + remote_dt * std::clamp(horiz_speed / ref_spd, 0.45f, 1.20f), 1000.0f);
            } else {
                trk.gait_time_s = std::fmod(trk.gait_time_s + remote_dt, 1000.0f);
            }

            if (!is_sphere_visible(rp.origin_yup, 72.0f)) {
                ++last_culled_entities_;
                continue;
            }
            const f32 half_h = rp.crouching ? 18.0f : 36.0f;
            const Vec3 feet_yup{rp.origin_yup.x, rp.origin_yup.y - half_h, rp.origin_yup.z};
            const char* rp_wcls = remote_weapon_classname(rp);
            const f32 rp_pitch_01 = std::clamp(0.5f + rp.pitch / (math::kPi * 0.5f), 0.0f, 1.0f);

            if (const CachedWorldMdl* wm = resolve_remote_player_mdl(rp)) {
                const bool is_moving = (horiz_speed > 15.0f);
                const bool is_walking = (is_moving && !rp.crouching && horiz_speed < 145.0f);
                const u32 gait_seq = rp.crouching
                    ? (is_moving ? wm->seq_crouch_walk : wm->seq_crouch_idle)
                    : (is_walking ? wm->seq_walk : (is_moving ? wm->seq_run : wm->seq_idle));
                const auto grip = classify_weapon_grip(rp_wcls);
                const auto& gset = wm->grip_seqs[static_cast<std::size_t>(grip)];
                const bool shooting_now = rp.firing || (trk.shoot_hold_s > 0.0f);
                const u32 upper_seq = rp.crouching
                    ? (is_reloading ? gset.crouch_reload : (shooting_now ? gset.crouch_shoot : gset.crouch_aim))
                    : (is_reloading ? gset.stand_reload  : (shooting_now ? gset.stand_shoot  : gset.stand_aim));
                const f32 upper_t = (shooting_now || is_reloading) ? trk.upper_time_s : trk.gait_time_s;
                if (emit_layered_character_mdl(
                        wm, feet_yup, rp.yaw, gait_seq, trk.gait_time_s, upper_seq, upper_t,
                        rp_pitch_01, shooting_now || is_reloading)) {
                    emit_held_weapon_mdl(wm, true, feet_yup, rp.yaw, rp.crouching, rp_wcls, {});
                    continue;
                }
            }
            // Procedural fallback if no player MDL was found on disk
            const f32 sy = rp.crouching ? 0.62f : 1.0f;
            emit_box(feet_yup, rp.yaw, {-9.0f, 0.0f, -5.0f}, {-2.0f, 30.0f * sy, 5.0f}, 0.28f, 0.46f);
            emit_box(feet_yup, rp.yaw, { 2.0f, 0.0f, -5.0f}, { 9.0f, 30.0f * sy, 5.0f}, 0.28f, 0.46f);
            emit_box(feet_yup, rp.yaw, {-11.0f, 30.0f * sy, -7.0f}, {11.0f, 56.0f * sy, 7.0f}, 0.04f, 0.22f);
            emit_box(feet_yup, rp.yaw, {-4.0f, 40.0f * sy, -8.0f}, {4.0f, 49.0f * sy, -6.5f}, 0.54f, 0.72f);
            emit_box(feet_yup, rp.yaw, {-6.5f, 56.0f * sy, -6.5f}, {6.5f, 70.0f * sy, 6.5f}, 0.04f, 0.22f);
            emit_box(feet_yup, rp.yaw, {-5.5f, 61.0f * sy, -7.5f}, {5.5f, 66.5f * sy, -5.8f}, 0.54f, 0.72f);
            emit_box(feet_yup, rp.yaw, {11.0f, 38.0f * sy, -10.0f}, {15.5f, 52.0f * sy, 4.0f}, 0.04f, 0.22f);
            emit_box(feet_yup, rp.yaw, {11.5f, 43.0f * sy, -24.0f}, {14.5f, 47.0f * sy, -6.0f}, 0.78f, 0.96f);
            emit_box(feet_yup, rp.yaw, {-15.5f, 34.0f * sy, -6.0f}, {-11.0f, 52.0f * sy, 4.0f}, 0.04f, 0.22f);
        }
        push_fallback_batch(remote_fb_start);
    }

    // Render Bots (frustum-culled, two-layer gait + weapon-grip aim/shoot/reload + STUDIO_MERGE p_*.mdl in hand!)
    for (const auto& bot : cs_match_.bots()) {
        if (!bot.alive && bot.death_timer >= 3.5f) continue;
        const Vec3 center_y = physics::BspCollisionWorld::goldsrc_to_yup(bot.pos_g);
        if (!is_sphere_visible(center_y, 72.0f)) {
            ++last_culled_entities_;
            continue;
        }
        const Vec3 feet_y{center_y.x, center_y.y - 36.0f, center_y.z};
        const CachedWorldMdl* bmdl = resolve_bot_mdl(bot);
        bool drew_mdl = false;
        bool has_char_bones = false;
        if (bmdl && bmdl->valid && !bmdl->model.batches.empty()) {
            if (!bot.alive || bot.anim_state == world::CsBotAnimState::Dead) {
                drew_mdl = emit_animated_mdl(bmdl, feet_y, bot.yaw_rad, bmdl->seq_dead, bot.death_timer);
            } else if (bot.anim_state == world::CsBotAnimState::Plant ||
                       bot.anim_state == world::CsBotAnimState::Defuse) {
                drew_mdl = emit_layered_character_mdl(
                    bmdl, feet_y, bot.yaw_rad,
                    bmdl->seq_crouch_idle, bot.anim_phase,
                    bmdl->seq_plant, bot.anim_phase,
                    0.35f, true
                );
                has_char_bones = drew_mdl;
            } else {
                const f32 horiz_spd = std::hypot(bot.vel_g.x, bot.vel_g.y);
                const bool is_moving = (horiz_spd > 15.0f || bot.anim_state == world::CsBotAnimState::Run);
                const u32 gait_seq = bot.crouching
                    ? (is_moving ? bmdl->seq_crouch_walk : bmdl->seq_crouch_idle)
                    : (bot.walking_gait ? bmdl->seq_walk : (is_moving ? bmdl->seq_run : bmdl->seq_idle));

                const auto grip = classify_weapon_grip(bot.weapon_classname, bot.weapon_worldmodel);
                const auto& gset = bmdl->grip_seqs[static_cast<std::size_t>(grip)];
                const bool reloading = (bot.anim_state == world::CsBotAnimState::Reload || bot.reload_timer > 0.0f);
                const bool shooting = (!reloading && (bot.anim_state == world::CsBotAnimState::Shoot || bot.shoot_pose_hold_s > 0.0f));
                const u32 upper_seq = bot.crouching
                    ? (reloading ? gset.crouch_reload : (shooting ? gset.crouch_shoot : gset.crouch_aim))
                    : (reloading ? gset.stand_reload  : (shooting ? gset.stand_shoot  : gset.stand_aim));
                const f32 upper_t = (reloading || shooting) ? bot.upper_anim_time_s : bot.anim_phase;
                const f32 pitch_01 = std::clamp(0.5f + bot.aim_pitch_rad / (math::kPi * 0.5f), 0.0f, 1.0f);

                drew_mdl = emit_layered_character_mdl(
                    bmdl, feet_y, bot.yaw_rad,
                    gait_seq, bot.anim_phase,
                    upper_seq, upper_t,
                    pitch_01, reloading || shooting
                );
                has_char_bones = drew_mdl;
            }
        }
        if (!drew_mdl && bot.alive) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            const f32 yaw_box = bot.yaw_rad - (math::kPi * 0.5f);
            const f32 body_u0 = (!is_cs_mode) ? 0.78f : ((bot.team == world::kCsTeamCT) ? 0.54f : 0.04f);
            const f32 body_u1 = (!is_cs_mode) ? 0.96f : ((bot.team == world::kCsTeamCT) ? 0.72f : 0.22f);
            const f32 crouch_s = bot.crouching ? 0.52f : 1.0f;
            const f32 leg_sw = (bot.anim_state == world::CsBotAnimState::Run) ? std::sin(bot.anim_phase * 8.0f) * 3.0f : 0.0f;
            emit_box(feet_y, yaw_box, {-8.5f, 0.0f, -4.5f + leg_sw}, {-2.0f, 30.0f * crouch_s, 4.5f + leg_sw}, 0.28f, 0.46f);
            emit_box(feet_y, yaw_box, { 2.0f, 0.0f, -4.5f - leg_sw}, { 8.5f, 30.0f * crouch_s, 4.5f - leg_sw}, 0.28f, 0.46f);
            emit_box(feet_y, yaw_box, {-11.0f, 30.0f * crouch_s, -6.5f}, {11.0f, 56.0f * crouch_s, 6.5f}, body_u0, body_u1);
            emit_box(feet_y, yaw_box, {-6.0f, 56.0f * crouch_s, -6.0f}, {6.0f, 69.0f * crouch_s, 6.0f}, body_u0, body_u1);
            emit_box(feet_y, yaw_box, {-5.0f, 60.5f * crouch_s, -7.0f}, {5.0f, 65.5f * crouch_s, -5.5f}, 0.78f, 0.96f);
            emit_box(feet_y, yaw_box, {11.0f, 38.0f * crouch_s, -10.0f}, {15.0f, 52.0f * crouch_s, 4.0f}, body_u0, body_u1);
            emit_box(feet_y, yaw_box, {11.5f, 43.0f * crouch_s, -25.0f}, {14.2f, 46.5f * crouch_s, -5.0f}, 0.78f, 0.96f);
            emit_box(feet_y, yaw_box, {-15.0f, 36.0f * crouch_s, -6.0f}, {-11.0f, 52.0f * crouch_s, 4.0f}, body_u0, body_u1);
            push_fallback_batch(sv);
        }
        // Attach living bot's equipped p_*.mdl weapon bone-merged into Bip01 R Hand (with w_*.mdl hand-bone fallback)
        if (bot.alive && (!bot.weapon_classname.empty() || !bot.weapon_worldmodel.empty())) {
            const std::string_view active_cls =
                (bot.anim_state == world::CsBotAnimState::Plant) ? std::string_view("weapon_c4")
                                                                 : std::string_view(bot.weapon_classname);
            emit_held_weapon_mdl(bmdl, has_char_bones, feet_y, bot.yaw_rad, bot.crouching, active_cls, bot.weapon_worldmodel);
        }
    }

    // Render Hostages (frustum-culled, cached sequences, authentic models/hostage.mdl or models/scientist.mdl!)
    for (const auto& h : cs_match_.hostages()) {
        if (!h.alive || h.rescued) continue;
        const Vec3 center_y = physics::BspCollisionWorld::goldsrc_to_yup(h.origin_g);
        if (!is_sphere_visible(center_y, 70.0f)) {
            ++last_culled_entities_;
            continue;
        }
        const Vec3 feet_y{center_y.x, center_y.y - 36.0f, center_y.z};
        const CachedWorldMdl* hmdl = resolve_hostage_mdl(h);
        bool drew_mdl = false;
        if (hmdl && hmdl->valid && !hmdl->model.batches.empty()) {
            const bool moving = (h.following_player || h.following_bot_id >= 0);
            const u32 seq = moving ? hmdl->seq_walk : hmdl->seq_idle;
            drew_mdl = emit_animated_mdl(hmdl, feet_y, h.yaw_rad, seq, h.anim_phase);
        }
        if (!drew_mdl) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            const f32 yaw_box = h.yaw_rad - (math::kPi * 0.5f);
            emit_box(feet_y, yaw_box, {-7.5f, 0.0f, -4.0f}, {-1.5f, 29.0f, 4.0f}, 0.28f, 0.46f);
            emit_box(feet_y, yaw_box, { 1.5f, 0.0f, -4.0f}, { 7.5f, 29.0f, 4.0f}, 0.28f, 0.46f);
            emit_box(feet_y, yaw_box, {-9.5f, 29.0f, -5.5f}, {9.5f, 54.0f, 5.5f}, 0.78f, 0.96f);
            emit_box(feet_y, yaw_box, {-5.5f, 54.0f, -5.5f}, {5.5f, 66.0f, 5.5f}, 0.04f, 0.22f);
            push_fallback_batch(sv);
        }
    }

    // Render Planted C4 Explosive (authentic models/w_c4.mdl or detailed C4 pack fallback)
    if (cs_match_.c4_planted()) {
        const Vec3 c4_y = physics::BspCollisionWorld::goldsrc_to_yup(cs_match_.c4_pos_g());
        if (!emit_world_mdl(c4_mdl, c4_y, 0.0f)) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            emit_box(c4_y, 0.0f, {-7.0f, 0.0f, -4.5f}, {7.0f, 3.8f, 4.5f}, 0.28f, 0.46f);
            emit_box(c4_y, 0.0f, {-3.5f, 3.8f, -2.5f}, {3.5f, 4.8f, 2.5f}, 0.78f, 0.96f);
            emit_box(c4_y, 0.0f, {-1.2f, 4.8f, -1.2f}, {1.2f, 5.6f, 1.2f}, 0.04f, 0.22f);
            push_fallback_batch(sv);
        }
    }

    // Render Dropped Weapons & C4 (frustum-culled, authentic models/w_*.mdl or gun silhouette fallback)
    for (const auto& dw : cs_match_.dropped_weapons()) {
        const Vec3 dw_y = physics::BspCollisionWorld::goldsrc_to_yup(dw.pos_g);
        if (!is_sphere_visible(dw_y, 32.0f)) {
            ++last_culled_entities_;
            continue;
        }
        const std::string wm_path = !dw.worldmodel_path.empty() ? dw.worldmodel_path : (dw.is_c4 ? "models/w_c4.mdl" : "");
        const CachedWorldMdl* wm = wm_path.empty() ? nullptr : get_or_load_world_mdl(wm_path);
        const f32 yaw = static_cast<f32>(dw.id) * 1.15f;
        if (!emit_world_mdl(wm, dw_y, yaw)) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            if (dw.is_c4) {
                emit_box(dw_y, yaw, {-7.0f, 0.0f, -4.5f}, {7.0f, 3.8f, 4.5f}, 0.04f, 0.22f);
            } else {
                // Rifle/Pistol silhouette: receiver + barrel + magazine + stock
                emit_box(dw_y, yaw, {-9.0f, 0.5f, -1.5f}, {7.0f, 3.8f, 1.5f}, 0.28f, 0.46f);
                emit_box(dw_y, yaw, { 7.0f, 1.8f, -0.8f}, {17.0f, 3.2f, 0.8f}, 0.78f, 0.96f);
                emit_box(dw_y, yaw, {-15.0f, 0.5f, -1.2f}, {-9.0f, 3.2f, 1.2f}, 0.04f, 0.22f);
                emit_box(dw_y, yaw, {-1.5f, 0.0f, -1.0f}, {1.5f, 2.0f, 1.0f}, 0.28f, 0.46f);
            }
            push_fallback_batch(sv);
        }
    }

    // Render Flying CS Grenades (authentic models/w_*.mdl or cylindrical grenade fallback; smoke clouds render as translucent sprites!)
    for (const auto& g : cs_match_.grenades()) {
        if (g.detonated) continue;
        const Vec3 gy = physics::BspCollisionWorld::goldsrc_to_yup(g.pos_g);
        const char* gm = (g.kind == world::CsGrenade::Kind::Flashbang) ? "models/w_flashbang.mdl"
                       : (g.kind == world::CsGrenade::Kind::Smoke ? "models/w_smokegrenade.mdl" : "models/w_hegrenade.mdl");
        const CachedWorldMdl* wm = get_or_load_world_mdl(gm);
        if (!emit_world_mdl(wm, gy, g.fuse_s * 6.0f)) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            emit_box(gy, g.fuse_s * 6.0f, {-2.2f, -3.2f, -2.2f}, {2.2f, 3.2f, 2.2f}, 0.28f, 0.46f);
            emit_box(gy, g.fuse_s * 6.0f, {-1.2f, 3.2f, -1.2f}, {1.2f, 4.8f, 1.2f}, 0.78f, 0.96f);
            push_fallback_batch(sv);
        }
    }

    // Render Flying Half-Life 1 Projectiles (3D RPG Rocket, M203 Grenade, Hand Grenade, Crossbow Bolt!)
    for (const auto& pr : projectiles_) {
        const Vec3 py = physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g);
        const Vec3 vy = physics::BspCollisionWorld::goldsrc_to_yup(pr.vel_g);
        const f32 horiz = std::sqrt(vy.x * vy.x + vy.z * vy.z);
        const f32 yaw = std::atan2(-vy.x, -vy.z);
        const f32 pitch = std::atan2(vy.y, std::max(horiz, 1e-3f));
        const bool plus_x_mdl = (pr.kind == world::ProjectileKind::RpgRocket || pr.kind == world::ProjectileKind::CrossbowBolt);
        const char* pm = (pr.kind == world::ProjectileKind::RpgRocket) ? "models/rpgrocket.mdl"
                       : (pr.kind == world::ProjectileKind::SatchelCharge) ? "models/w_satchel.mdl"
                       : ((pr.kind == world::ProjectileKind::HandGrenade || pr.kind == world::ProjectileKind::Mp5Grenade)
                              ? "models/w_grenade.mdl"
                              : "models/crossbow_bolt.mdl");
        const CachedWorldMdl* wm = get_or_load_world_mdl(pm);
        if (!emit_world_mdl(wm, py, yaw, pitch, plus_x_mdl)) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            if (pr.kind == world::ProjectileKind::RpgRocket) {
                // Shaped 3D RPG Rocket: olive body + orange warhead cone + tail fins
                emit_box(py, yaw, {-2.2f, -2.2f, -10.0f}, {2.2f, 2.2f, 8.0f}, 0.28f, 0.46f);
                emit_box(py, yaw, {-1.5f, -1.5f, -15.0f}, {1.5f, 1.5f, -10.0f}, 0.04f, 0.22f);
                emit_box(py, yaw, {-5.5f, -0.6f, 5.0f}, {5.5f, 0.6f, 10.0f}, 0.78f, 0.96f);
                emit_box(py, yaw, {-0.6f, -5.5f, 5.0f}, {0.6f, 5.5f, 10.0f}, 0.78f, 0.96f);
            } else if (pr.kind == world::ProjectileKind::CrossbowBolt) {
                emit_box(py, yaw, {-0.7f, -0.7f, -12.0f}, {0.7f, 0.7f, 12.0f}, 0.04f, 0.22f);
            } else {
                // 3D Hand / M203 Grenade body + top fuse spoon
                emit_box(py, pr.age * 7.0f, {-2.5f, -3.5f, -2.5f}, {2.5f, 3.5f, 2.5f}, 0.28f, 0.46f);
                emit_box(py, pr.age * 7.0f, {-1.2f, 3.5f, -1.2f}, {1.2f, 5.2f, 1.2f}, 0.78f, 0.96f);
            }
            push_fallback_batch(sv);
        }
    }

    // Smart batch merging: only sort & compact when at least two batches share a texture_index
    bool has_dup_tex = false;
    for (std::size_t i = 0; !has_dup_tex && i < scratch_remote_batches_.size(); ++i) {
        if (scratch_remote_batches_[i].blend_mode != 0u) continue;
        const u32 ti = scratch_remote_batches_[i].texture_index;
        const bool am = scratch_remote_batches_[i].alpha_masked;
        for (std::size_t j = i + 1u; j < scratch_remote_batches_.size(); ++j) {
            if (scratch_remote_batches_[j].blend_mode == 0u &&
                scratch_remote_batches_[j].texture_index == ti &&
                scratch_remote_batches_[j].alpha_masked == am) {
                has_dup_tex = true;
                break;
            }
        }
    }
    if (has_dup_tex) {
        std::sort(
            scratch_remote_batches_.begin(),
            scratch_remote_batches_.end(),
            [](const rhi::WorldBatchData& a, const rhi::WorldBatchData& b) {
                if (a.blend_mode != b.blend_mode) return a.blend_mode < b.blend_mode;
                if (a.alpha_masked != b.alpha_masked) return !a.alpha_masked;
                if (a.texture_index != b.texture_index) return a.texture_index < b.texture_index;
                return a.first_index < b.first_index;
            }
        );
        scratch_merged_verts_.clear();
        scratch_merged_verts_.reserve(scratch_remote_verts_.size());
        scratch_merged_batches_.clear();
        for (const auto& b : scratch_remote_batches_) {
            if (b.index_count == 0u || b.first_index + b.index_count > scratch_remote_verts_.size()) continue;
            const u32 dst_first = static_cast<u32>(scratch_merged_verts_.size());
            scratch_merged_verts_.insert(
                scratch_merged_verts_.end(),
                scratch_remote_verts_.begin() + b.first_index,
                scratch_remote_verts_.begin() + b.first_index + b.index_count
            );
            if (!scratch_merged_batches_.empty() &&
                b.blend_mode == 0u &&
                scratch_merged_batches_.back().blend_mode == 0u &&
                scratch_merged_batches_.back().alpha_masked == b.alpha_masked &&
                scratch_merged_batches_.back().texture_index == b.texture_index &&
                scratch_merged_batches_.back().is_sky == b.is_sky) {
                scratch_merged_batches_.back().index_count += b.index_count;
            } else {
                rhi::WorldBatchData mb = b;
                mb.first_index = dst_first;
                scratch_merged_batches_.push_back(mb);
            }
        }
        device_->update_dynamic_entities(scratch_merged_verts_, scratch_merged_batches_);
    } else {
        device_->update_dynamic_entities(scratch_remote_verts_, scratch_remote_batches_);
    }
}


void Engine::drain_net_client_events() {
    net_client_.set_interp_delay(console_.get_float("cl_interp", 0.05f));
    if (auto mc = net_client_.take_map_change_event(); mc && !net_server_.is_running()) {
        last_auto_loaded_server_map_.clear();
        external_changelevel_request_ = mc->map_name;
    }
    for (const auto& ch : net_client_.take_chat_events()) {
        const std::string prefix = ch.team_only ? "[TEAM] " : "";
        const std::string line = prefix + ch.sender_name + ": " + ch.text;
        chat_lines_.push_back(line);
        if (chat_lines_.size() > 16u) chat_lines_.erase(chat_lines_.begin());
        console_.print("[CHAT] " + line);
    }
    for (const auto& kf : net_client_.take_kill_events()) {
        const auto& sp = world::weapon_spec(static_cast<world::WeaponId>(kf.weapon_id));
        const std::string hs = kf.headshot ? " [HS]" : "";
        world::CsKillFeedEntry entry{};
        entry.killer = kf.killer_name;
        entry.victim = kf.victim_name;
        entry.weapon = sp.display_name;
        entry.weapon_classname = sp.classname;
        entry.headshot = kf.headshot;
        entry.formatted = kf.killer_name + " [" + sp.display_name + "]" + hs + " " + kf.victim_name;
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
        const auto& sp = world::weapon_spec(static_cast<world::WeaponId>(wf.weapon_id));
        audio::PlayDesc desc{sp.fire_sound, wf.origin_yup, true, 0.80f, 1.0f};
        desc.loop = false;
        play_sound_auto(desc);
    }
}


} // namespace gsr::runtime
