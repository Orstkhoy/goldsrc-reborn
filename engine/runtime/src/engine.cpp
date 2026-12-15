#include "gsr/runtime/engine.hpp"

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
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <unordered_map>

namespace gsr::runtime {

namespace {

Result<std::vector<u8>> read_host_file(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return Error{"Could not open file: " + path.string()};
    }
    const auto sz = stream.tellg();
    if (sz < 0) {
        return Error{"Could not determine size of file: " + path.string()};
    }
    std::vector<u8> data(static_cast<std::size_t>(sz));
    stream.seekg(0, std::ios::beg);
    if (!data.empty() && !stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) {
        return Error{"Failed reading file: " + path.string()};
    }
    return data;
}

std::string normalize_rel_key(std::string_view path) {
    std::string out = formats::to_lower_ascii(path);
    std::replace(out.begin(), out.end(), '\\', '/');
    while (!out.empty() && out.front() == '/') out.erase(out.begin());
    return out;
}

void scan_wads_in_directory(
    const std::filesystem::path& dir,
    std::unordered_map<std::string, formats::DecodedTexture>& out_textures
) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec) || ec) {
        return;
    }

    std::filesystem::directory_iterator it(
        dir,
        std::filesystem::directory_options::skip_permission_denied,
        ec
    );
    const std::filesystem::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto& entry = *it;
        std::error_code entry_ec;
        if (!entry.is_regular_file(entry_ec) || entry_ec) continue;
        const std::string ext = formats::to_lower_ascii(entry.path().extension().string());
        if (ext != ".wad") continue;

        auto bytes_res = read_host_file(entry.path());
        if (!bytes_res) continue;

        auto tex_res = formats::decode_wad3_textures(bytes_res.value());
        if (!tex_res) continue;

        std::size_t added = 0;
        for (auto& tex : tex_res.value()) {
            const std::string key = formats::to_lower_ascii(tex.name);
            if (!key.empty() && out_textures.find(key) == out_textures.end()) {
                out_textures.emplace(key, std::move(tex));
                ++added;
            }
        }
        core::log_info("WAD3", "Loaded " + std::to_string(added) + " textures from " + entry.path().filename().string());
    }
}

std::optional<std::vector<u8>> load_asset_bytes(
    const std::string& relative_path,
    const std::vector<std::filesystem::path>& dirs,
    const std::unordered_map<std::string, std::vector<u8>>& mem_assets
) {
    const std::string key = normalize_rel_key(relative_path);
    if (const auto it = mem_assets.find(key); it != mem_assets.end()) {
        return it->second;
    }

    std::error_code ec;
    for (const auto& dir : dirs) {
        const auto candidate = dir / key;
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
            auto r = read_host_file(candidate);
            if (r) return r.value();
        }
    }
    return std::nullopt;
}

// Generates a crisp procedural 6-sided Black Mesa canyon/desert skybox when no external TGA exists.
std::array<formats::TgaImage, 6> generate_procedural_desert_skybox() {
    constexpr u32 kSize = 128;
    std::array<formats::TgaImage, 6> faces{};

    auto sample_sky = [](Vec3 dir) -> Vec3 {
        const f32 len = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        const Vec3 d{dir.x / len, dir.y / len, dir.z / len};

        const f32 up = std::clamp(d.y, -1.0f, 1.0f);
        const Vec3 zenith{0.16f, 0.30f, 0.56f};
        const Vec3 horizon{0.84f, 0.62f, 0.42f};
        const Vec3 ground{0.34f, 0.25f, 0.19f};

        Vec3 col{};
        if (up >= 0.0f) {
            const f32 t = std::pow(up, 0.58f);
            col = {
                horizon.x + (zenith.x - horizon.x) * t,
                horizon.y + (zenith.y - horizon.y) * t,
                horizon.z + (zenith.z - horizon.z) * t
            };
            // Subtle high-altitude clouds
            const f32 cloud = std::sin(d.x * 7.5f + d.z * 4.2f) * std::cos(d.z * 6.0f - d.x * 3.1f);
            const f32 cloud_mask = std::clamp((cloud - 0.18f) * 1.4f, 0.0f, 1.0f) * std::clamp(up * 2.5f, 0.0f, 1.0f);
            col.x += (0.95f - col.x) * cloud_mask * 0.28f;
            col.y += (0.88f - col.y) * cloud_mask * 0.28f;
            col.z += (0.80f - col.z) * cloud_mask * 0.28f;

            // Desert sun glow
            const Vec3 sun{0.58f, 0.34f, -0.74f};
            const f32 sdot = std::max(0.0f, d.x * sun.x + d.y * sun.y + d.z * sun.z);
            const f32 glow = std::pow(sdot, 18.0f) * 0.65f + std::pow(sdot, 180.0f) * 1.1f;
            col.x = std::min(1.0f, col.x + glow * 1.0f);
            col.y = std::min(1.0f, col.y + glow * 0.82f);
            col.z = std::min(1.0f, col.z + glow * 0.52f);
        } else {
            const f32 t = std::clamp(-up * 4.0f, 0.0f, 1.0f);
            col = {
                horizon.x + (ground.x - horizon.x) * t,
                horizon.y + (ground.y - horizon.y) * t,
                horizon.z + (ground.z - horizon.z) * t
            };
        }

        // Distant mesa canyon silhouette along horizon
        const f32 angle = std::atan2(d.z, d.x);
        const f32 mesa_h = 0.055f + 0.032f * std::sin(angle * 3.0f) + 0.018f * std::cos(angle * 7.0f + 1.2f);
        if (up < mesa_h && up > -0.15f) {
            col = {0.26f, 0.18f, 0.14f};
        }
        return col;
    };

    // Match build_skybox_vertices face order: 0:+X, 1:-X, 2:+Y, 3:-Y, 4:-Z, 5:+Z
    for (u32 f = 0; f < 6u; ++f) {
        faces[f].width = kSize;
        faces[f].height = kSize;
        faces[f].rgba8.resize(static_cast<std::size_t>(kSize) * kSize * 4u);

        for (u32 y = 0; y < kSize; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSize);
            const f32 ny = 1.0f - 2.0f * v; // top=+1, bottom=-1
            for (u32 x = 0; x < kSize; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSize);
                const f32 nx = 2.0f * u - 1.0f; // left=-1, right=+1
                Vec3 dir{};
                switch (f) {
                    case 0: dir = { 1.0f, ny, nx};  break; // +X (rt)
                    case 1: dir = {-1.0f, ny, -nx}; break; // -X (lf)
                    case 2: dir = { nx,  1.0f, ny}; break; // +Y (up)
                    case 3: dir = { nx, -1.0f, -ny}; break; // -Y (dn)
                    case 4: dir = { nx,  ny, -1.0f}; break; // -Z (ft)
                    default: dir = {-nx, ny,  1.0f}; break; // +Z (bk)
                }
                const Vec3 rgb = sample_sky(dir);
                const std::size_t idx = (static_cast<std::size_t>(y) * kSize + x) * 4u;
                faces[f].rgba8[idx + 0] = static_cast<u8>(std::clamp(rgb.x * 255.0f, 0.0f, 255.0f));
                faces[f].rgba8[idx + 1] = static_cast<u8>(std::clamp(rgb.y * 255.0f, 0.0f, 255.0f));
                faces[f].rgba8[idx + 2] = static_cast<u8>(std::clamp(rgb.z * 255.0f, 0.0f, 255.0f));
                faces[f].rgba8[idx + 3] = 255u;
            }
        }
    }
    return faces;
}

formats::DecodedTexture generate_glow_sprite_texture() {
    constexpr u32 kS = 64;
    formats::DecodedTexture tex{};
    tex.name = "gsr_glow";
    tex.width = kS;
    tex.height = kS;
    tex.rgba8.resize(static_cast<std::size_t>(kS) * kS * 4u);

    for (u32 y = 0; y < kS; ++y) {
        for (u32 x = 0; x < kS; ++x) {
            const f32 dx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kS) * 2.0f - 1.0f;
            const f32 dy = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kS) * 2.0f - 1.0f;
            const f32 r = std::sqrt(dx * dx + dy * dy);
            const f32 glow = std::pow(std::clamp(1.0f - r, 0.0f, 1.0f), 2.4f);
            const std::size_t idx = (static_cast<std::size_t>(y) * kS + x) * 4u;
            tex.rgba8[idx + 0] = static_cast<u8>(std::clamp(glow * 255.0f, 0.0f, 255.0f));
            tex.rgba8[idx + 1] = static_cast<u8>(std::clamp(glow * 210.0f, 0.0f, 255.0f));
            tex.rgba8[idx + 2] = static_cast<u8>(std::clamp(glow * 140.0f, 0.0f, 255.0f));
            tex.rgba8[idx + 3] = static_cast<u8>(std::clamp(glow * 235.0f, 0.0f, 255.0f));
        }
    }
    return tex;
}

class EngineServerHost final : public compat::IServerHost {
public:
    EngineServerHost(
        physics::BspCollisionWorld& collision,
        std::function<u32(const audio::PlayDesc&)> play_sound_fn,
        core::Console& console,
        std::string& pending_changelevel
    )
        : collision_(collision)
        , play_sound_fn_(std::move(play_sound_fn))
        , console_(console)
        , pending_changelevel_(pending_changelevel) {}

    compat::ServerTraceHit trace_hull(Vec3 start_g, Vec3 end_g, u32 hull_index) override {
        const auto tr = collision_.trace_hull(start_g, end_g, hull_index);
        compat::ServerTraceHit hit{};
        hit.all_solid = tr.all_solid;
        hit.start_solid = tr.start_solid;
        hit.in_open = tr.in_open;
        hit.in_water = tr.in_water;
        hit.fraction = tr.fraction;
        hit.end_pos = tr.end_pos;
        hit.plane_normal = tr.plane_normal;
        hit.plane_dist = tr.plane_dist;
        return hit;
    }

    i32 point_contents(Vec3 point_g) override {
        return collision_.point_contents(point_g, 0u);
    }

    void emit_sound(const std::string& sample, Vec3 origin_g, f32 volume, f32 pitch, bool spatial) override {
        audio::SoundPlayDesc desc{};
        desc.clip_name = sample;
        desc.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(origin_g);
        desc.spatial = spatial;
        desc.volume = volume;
        desc.pitch = pitch;
        if (play_sound_fn_) {
            (void)play_sound_fn_(desc);
        }
    }

    void register_cvar(const std::string& name, const std::string& value) override {
        if (!console_.find_cvar(name)) {
            console_.register_cvar(name, value, "Game DLL CVar");
        }
    }

    f32 get_cvar_float(const std::string& name) override {
        return console_.get_float(name, 0.0f);
    }

    std::string get_cvar_string(const std::string& name) override {
        return console_.get_string(name, "");
    }

    void set_cvar_string(const std::string& name, const std::string& value) override {
        console_.set_cvar(name, value);
    }

    void console_print(const std::string& text) override {
        console_.print(text);
    }

    void request_changelevel(const std::string& map_name) override {
        pending_changelevel_ = map_name;
    }

private:
    physics::BspCollisionWorld& collision_;
    std::function<u32(const audio::PlayDesc&)> play_sound_fn_;
    core::Console& console_;
    std::string& pending_changelevel_;
};

class EngineClientHost final : public compat::IClientHost {
public:
    EngineClientHost(
        ui::HudRenderer& hud,
        std::function<u32(const audio::PlayDesc&)> play_sound_fn,
        core::Console& console,
        f32& last_time
    )
        : hud_(hud)
        , play_sound_fn_(std::move(play_sound_fn))
        , console_(console)
        , last_time_(last_time) {}

    u32 screen_width() const noexcept override { return static_cast<u32>(hud_.screen_width()); }
    u32 screen_height() const noexcept override { return static_cast<u32>(hud_.screen_height()); }
    f32 client_time() const noexcept override { return last_time_; }

    void draw_fill_rgba(f32 x, f32 y, f32 w, f32 h, u8 r, u8 g, u8 b, u8 a) override {
        hud_.draw_rect(x, y, w, h,
                       static_cast<f32>(r) / 255.0f,
                       static_cast<f32>(g) / 255.0f,
                       static_cast<f32>(b) / 255.0f,
                       static_cast<f32>(a) / 255.0f);
    }

    void draw_text(f32 x, f32 y, std::string_view text, f32 r, f32 g, f32 b, f32 a) override {
        hud_.draw_text(x, y, 1.0f, text, r, g, b, a);
    }

    void draw_sprite_rect(i32 /*sprite_handle*/, i32 /*frame*/, f32 x, f32 y, f32 w, f32 h, f32 r, f32 g, f32 b, bool /*additive*/) override {
        hud_.draw_rect(x, y, std::max(1.0f, w), std::max(1.0f, h), r, g, b, 0.85f);
    }

    i32 load_hud_sprite(const std::string& /*path*/, i32& out_w, i32& out_h, i32& out_frames) override {
        out_w = 16;
        out_h = 16;
        out_frames = 1;
        return 1;
    }

    void play_sound_by_name(const std::string& name, f32 volume) override {
        audio::SoundPlayDesc desc{};
        desc.clip_name = name;
        desc.volume = volume;
        if (play_sound_fn_) {
            (void)play_sound_fn_(desc);
        }
    }

    void execute_client_cmd(const std::string& cmd) override {
        console_.execute_line(cmd);
    }

    void console_print(const std::string& text) override {
        console_.print(text);
    }

    f32 get_cvar_float(const std::string& name) override {
        return console_.get_float(name, 0.0f);
    }

    std::string get_cvar_string(const std::string& name) override {
        return console_.get_string(name, "");
    }

    void set_cvar_float(const std::string& name, f32 value) override {
        console_.set_cvar(name, std::to_string(value));
    }

private:
    ui::HudRenderer& hud_;
    std::function<u32(const audio::PlayDesc&)> play_sound_fn_;
    core::Console& console_;
    f32& last_time_;
};

} // namespace

Engine::Engine() = default;

Engine::~Engine() {
    shutdown();
}

void Engine::register_default_cvars_and_commands() {
    console_.register_cvar("sv_gravity", "800", "World gravity (units/s^2)");
    console_.register_cvar("sv_maxspeed", "320", "Maximum player ground speed");
    console_.register_cvar("sv_friction", "4", "Ground friction factor");
    console_.register_cvar("sv_accelerate", "10", "Ground acceleration");
    console_.register_cvar("sv_airaccelerate", "10", "Air-strafing acceleration");
    console_.register_cvar("default_fov", "90", "GoldSrc field of view (degrees, 60-120)");
    console_.register_cvar("sensitivity", "1.0", "Look sensitivity multiplier");
    console_.register_cvar("m_invert_y", "0", "Invert vertical look axis (0/1)");
    console_.register_cvar("r_backend", "auto", "Preferred graphics API on next launch (auto|dx12|vulkan|metal)");
    console_.register_cvar("sv_lan", "1", "LAN-only server mode (1 = LAN only, 0 = register with master server)");
    console_.register_cvar("sv_master", "127.0.0.1:27011", "Master server address (host:port) for Internet server browser & heartbeats");
    console_.register_cvar("sv_relay", "", "Optional gsr_relay address (host:port) for online Friends presence & invites");
    console_.register_cvar("mp_roundtime", "2.0", "CS round duration in minutes");
    console_.register_cvar("mp_freezetime", "3", "CS round start freeze time in seconds");
    console_.register_cvar("mp_startmoney", "800", "CS starting player money");
    console_.register_cvar("mp_winlimit", "16", "Round win limit for CS matches");
    console_.register_cvar("r_fullscreen", "0", "Desktop fullscreen mode (0 = Windowed, 1 = Borderless Fullscreen)");
    console_.register_cvar("r_width", "1280", "Desktop window width in pixels");
    console_.register_cvar("r_height", "720", "Desktop window height in pixels");
    console_.register_cvar("cl_showfps", "0", "Show top-left GoldSrc FPS counter (0/1)");
    console_.register_cvar("r_texture_filter", "1", "Texture filtering mode (0 = Retro Nearest, 1 = Linear)");
    console_.register_cvar("r_anisotropy", "8", "Anisotropic texture filtering level (1..16)");
    console_.register_cvar("r_dynamic", "1", "Enable dynamic lights such as flashlight and muzzle flash (0/1)");
    console_.register_cvar("r_speeds", "0", "Show live renderer performance stats (CPU ms, draws, tris, culled) (0/1)");
    console_.register_cvar("r_fullbright", "0", "Disable lightmaps and render fullbright (0/1)");
    console_.register_cvar("r_overbright", "1.85", "GoldSrc lightmap overbright multiplier");
    console_.register_cvar("r_pvs", "1", "Enable BSP PVS leaf visibility culling (0/1)");
    console_.register_cvar("r_skybox", "1", "Render 6-sided TGA/procedural skybox (0/1)");
    console_.register_cvar("gl_vsync", "0", "Enable VSync (0 = Uncapped FPS, 1 = Locked to display refresh)");
    console_.register_cvar("fps_max", "0", "Maximum framerate cap (0 = Uncapped, or >= 10 FPS)");
    console_.register_cvar("cl_showpos", "1", "Show live speed/FPS telemetry");
    console_.register_cvar("volume", "0.80", "Master audio volume (0.0-1.0)");
    console_.register_cvar("snd_mute", "0", "Mute all audio output (0/1)");
    console_.register_cvar("snd_footsteps", "1", "Enable footstep, jump, and splash audio (0/1)");
    console_.register_cvar("hud_draw", "1", "Render 2D GoldSrc HUD overlay (0/1)");
    console_.register_cvar("crosshair", "1", "Render center crosshair (0/1)");
    console_.register_cvar("r_drawviewmodel", "1", "Render first-person 3D weapon viewmodel (0/1)");
    console_.register_cvar("vm_debug", "0", "Show live Viewmodel Debugger HUD overlay (0/1)");
    console_.register_cvar("vm_rot_mode", "1", "Viewmodel axis preset (0..5: 1=Authentic GoldSrc StudioDrawViewModel)");
    console_.register_cvar("vm_offset_x", "0.0", "Viewmodel camera-space X offset");
    console_.register_cvar("vm_offset_y", "-1.0", "Viewmodel camera-space Y offset");
    console_.register_cvar("vm_offset_z", "0.0", "Viewmodel camera-space Z offset");
    console_.register_cvar("vm_pitch", "0.0", "Viewmodel extra pitch in degrees");
    console_.register_cvar("vm_yaw", "0.0", "Viewmodel extra yaw in degrees");
    console_.register_cvar("vm_roll", "0.0", "Viewmodel extra roll in degrees");
    console_.register_cvar("vm_scale", "1.0", "Viewmodel uniform scale");
    console_.register_cvar("vm_fov", "74.0", "Viewmodel vertical FOV in degrees");
    console_.register_cvar("name", "Freeman", "Multiplayer player name");
    console_.register_cvar("hostname", "GoldSrc Reborn LAN", "Hosted multiplayer server name");
    console_.register_cvar("maxplayers", "8", "Maximum players on hosted server (1-16)");
    console_.register_cvar("sv_tickrate", "60", "Authoritative server tickrate (Hz)");
    console_.register_cvar("port", "27015", "Multiplayer UDP listen port");
    console_.register_cvar("mp_gamemode", "dm", "Multiplayer game mode: dm, tdm, or coop");
    console_.register_cvar("mp_fraglimit", "20", "Multiplayer match frag limit (0 = unlimited)");
    console_.register_cvar("mp_timelimit", "10", "Multiplayer match time limit in minutes (0 = unlimited)");
    console_.register_cvar("mp_friendlyfire", "0", "Enable friendly fire in Team Deathmatch (0/1)");
    console_.register_cvar("mp_allowmonsters", "0", "Allow monster_* NPCs in Deathmatch maps (0/1)");
    console_.register_cvar("cl_hitmarker", "0", "Show crosshair hit/kill indicator (0 = authentic HL1/CS 1.6)");
    console_.register_cvar("mp_mapcycle", "", "Comma-separated map rotation list (e.g. crossfire,boot_camp,bounce)");
    console_.register_cvar("sv_password", "", "Optional password required to join hosted server");
    console_.register_cvar("rcon_password", "", "Optional remote console (RCON) admin password");
    console_.register_cvar("cl_interp", "0.05", "Client snapshot interpolation delay in seconds (0.01-0.25)");
    console_.register_cvar("cl_model", "gordon", "Multiplayer player model name");
    console_.register_cvar("net_graph", "0", "Show live GoldSrc NetGraph HUD (0=Off, 1=Compact+Graph, 2=Full+Graph, 3=Text Only)");
    console_.register_cvar("cl_righthand", "1", "Render first-person viewmodel right-handed (1) or left-handed (0)");
    console_.register_cvar("cl_dynamiccrosshair", "1", "Expand crosshair dynamically with movement and recoil (0/1)");
    console_.register_cvar("mp_startmoney", "800", "Counter-Strike starting cash ($800-$16000)");
    console_.register_cvar("sv_restart", "0", "Restart the CS match after N seconds");
    console_.register_cvar("sv_restartround", "0", "Restart the CS round after N seconds");
    console_.register_cvar("mp_freezetime", "3", "CS round freeze time in seconds");
    console_.register_cvar("mp_roundtime", "2.5", "CS round time in minutes");
    console_.register_cvar("mp_buytime", "1.5", "CS buy time in minutes");
    console_.register_cvar("mp_c4timer", "45", "CS C4 bomb timer in seconds");
    console_.register_cvar("mp_autoteambalance", "1", "Auto-balance teams (0/1)");
    console_.register_cvar("mp_limitteams", "2", "Maximum team player imbalance");
    console_.register_cvar("mp_maxrounds", "0", "Maximum rounds per map (0 = unlimited)");
    console_.register_cvar("mp_winlimit", "0", "Round wins required to win map (0 = unlimited)");
    console_.register_cvar("mp_tkpunish", "0", "Punish team killers next round (0/1)");
    console_.register_cvar("mp_forcechasecam", "0", "Force spectator chase camera mode");
    console_.register_cvar("sv_stopspeed", "100", "Minimum stopping speed when applying ground friction");
    console_.register_cvar("sv_cheats", "0", "Allow cheat commands such as impulse 101 in CS (0/1)");
    console_.register_cvar("sv_alltalk", "0", "Allow all players to hear voice chat (0/1)");
    console_.register_cvar("sv_stepsize", "18", "Maximum stair step-up height in units");
    console_.register_cvar("sv_lan", "1", "LAN-only server mode (0/1)");
    console_.register_cvar("cl_crosshair_color", "50 250 50", "CS crosshair RGB color");
    console_.register_cvar("cl_crosshair_size", "auto", "CS crosshair size (auto/small/medium/large)");
    console_.register_cvar("cl_crosshair_translucent", "1", "Translucent CS crosshair (0/1)");
    console_.register_cvar("hud_fastswitch", "1", "Immediately switch weapons when pressing slot keys (0/1)");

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
        std::string clean = formats::to_lower_ascii(target);
        if (clean.starts_with("maps/")) clean.erase(0, 5);
        if (clean.ends_with(".bsp")) clean.erase(clean.size() - 4);
        if (!game_folder_path_.empty()) {
            const auto candidate = game_folder_path_ / "maps" / (clean + ".bsp");
            if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
                auto r = load_bsp_file(candidate);
                if (!r) console_.print("Error loading map: " + r.error().message);
                return;
            }
        }
        // Defer to platform SAF map loader on Android if not found on local disk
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
    }, "Print current engine and map telemetry");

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

    console_.register_command("status", [this](const std::vector<std::string>&) {
        if (net_server_.is_running()) {
            console_.print(net_server_.status_report());
        } else {
            console_.print(multiplayer_status_summary());
        }
    }, "Print current server/multiplayer status");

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
        u8 team = 0u;
        if (is_cs && args.size() >= 2) {
            const std::string t = formats::to_lower_ascii(args[1]);
            if (t == "t" || t == "1" || t == "terrorist") team = world::kCsTeamT;
            else if (t == "ct" || t == "2" || t == "counter-terrorist") team = world::kCsTeamCT;
        }
        const bool spawn_alive = !is_cs || cs_round_.is_freeze_time() || cs_round_elapsed_s_ < 15.0f || cs_match_.bots().empty();
        const i32 id = cs_match_.add_bot(team, cs_player_team_, spawn_alive);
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
        console_.print("Bots restricted to knives only.");
    }, "Restrict offline bots to knives only");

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
        std::string body;
        for (std::size_t i = 2; i < args.size(); ++i) {
            if (i > 2) body.push_back(' ');
            body += args[i];
        }
        console_aliases_[name] = body;
        console_.register_command(name, [this, name](const std::vector<std::string>&) {
            if (auto it = console_aliases_.find(name); it != console_aliases_.end()) {
                console_.execute_line(it->second);
            }
        }, "User console alias");
    }, "Create or inspect a GoldSrc console alias");

    console_.register_command("bind", [this](const std::vector<std::string>& args) {
        if (args.size() < 2) {
            console_.print("Key bindings (" + std::to_string(key_binds_.size()) + "):");
            for (const auto& [k, v] : key_binds_) {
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
        key_binds_[key] = cmd;
    }, "Bind a key to a GoldSrc console command");

    console_.register_command("mod_info", [this](const std::vector<std::string>&) {
        console_.print("Mod: " + mod_manifest_.game_title + " (dir=" + mod_manifest_.mod_dir_name +
                       ", fallback=" + mod_manifest_.fallback_dir +
                       ", weapons=" + std::to_string(mod_arsenal_.catalog().size()) + ")");
    }, "Display detected GoldSrc mod manifest and discovered weapons");
}

Result<bool> Engine::initialize(const EngineConfig& config) {
    if (initialized_) {
        return true;
    }

    base_path_ = config.base_path;
    game_dir_ = config.game_dir;
    register_default_cvars_and_commands();

    core::log_info("Engine", "Booting " + config.app_name + " (C++20 / Vulkan-first " GSR_VERSION_LABEL ")");
    core::log_info("Engine", "JobSystem ready with " + std::to_string(jobs_.worker_count()) + " worker threads.");

    const auto audio_mode = (!config.enable_audio || config.graphics_backend == rhi::BackendType::Null)
                                ? audio::AudioBackendType::Null
                                : audio::AudioBackendType::Auto;
    audio_.initialize(audio_mode);
    audio_.set_master_volume(console_.get_float("volume", 0.8f));
    audio_.set_muted(console_.get_bool("snd_mute", false));

    vfs_.clear_mounts();
    vfs_.mount_directory(config.base_path / "valve", 0);
    if (!config.game_dir.empty() && config.game_dir != "valve") {
        vfs_.mount_directory(config.base_path / config.game_dir, 10);
    }

    // Auto-detect an existing Half-Life /valve/ folder if present in base_path (or standard Steam path on Windows)
    {
        std::error_code ec;
        std::vector<std::filesystem::path> candidates = {
            config.base_path / config.game_dir,
            config.base_path / "valve",
            config.base_path
        };
#if defined(_WIN32)
        candidates.emplace_back("C:/Program Files (x86)/Steam/steamapps/common/Half-Life/valve");
        candidates.emplace_back("C:/Program Files/Steam/steamapps/common/Half-Life/valve");
#endif
        for (const auto& cand : candidates) {
            if (std::filesystem::is_directory(cand / "maps", ec) && !ec) {
                (void)set_game_folder(cand);
                break;
            }
        }
    }

    // Automatically run autoexec.cfg if present in VFS
    if (auto cfg_res = vfs_.read_file("autoexec.cfg"); cfg_res) {
        const std::string_view text(reinterpret_cast<const char*>(cfg_res.value().data()), cfg_res.value().size());
        console_.execute_config(text);
    }

    rhi::DeviceCreateDesc rhi_desc{};
    rhi_desc.backend = config.graphics_backend;
    rhi_desc.app_name = config.app_name;
    rhi_desc.enable_validation = config.enable_gpu_validation;
    rhi_desc.surface = config.surface;

    auto dev_res = rhi::create_device(rhi_desc);
    if (!dev_res) {
        audio_.shutdown();
        return dev_res.error();
    }

    device_ = std::move(dev_res).value();
    auto play_sound_cb = [this](const audio::PlayDesc& desc) -> u32 {
        return play_sound_auto(desc);
    };
    server_host_ = std::make_unique<EngineServerHost>(collision_, play_sound_cb, console_, pending_changelevel_);
    client_host_ = std::make_unique<EngineClientHost>(hud_, play_sound_cb, console_, last_frame_time_);

    const auto& font = hud_.font_atlas();
    (void)device_->upload_hud_font(rhi::WorldTextureData{font.width, font.height, font.rgba8});
    load_original_ui_resources();

    initialized_ = true;
    has_world_ = false;
    frame_index_ = 0;

    if (!config.server_library_path.empty()) {
        auto sr = load_server_library(config.server_library_path);
        if (!sr) core::log_warn("Engine", "Server DLL load warning: " + sr.error().message);
    }
    if (!config.client_library_path.empty()) {
        auto cr = load_client_library(config.client_library_path);
        if (!cr) core::log_warn("Engine", "Client DLL load warning: " + cr.error().message);
    }

    core::log_info(
        "Engine",
        "Active RHI: " + std::string(rhi::to_string(device_->info().backend)) +
            " (" + device_->info().adapter_name + ")"
    );

    if (!config.initial_map_path.empty()) {
        auto map_res = load_bsp_file(config.initial_map_path);
        if (!map_res) {
            core::log_warn("Engine", "Failed to load initial map: " + map_res.error().message);
        }
    } else if (config.load_default_testchamber) {
        auto tc_res = load_bundled_testchamber();
        if (!tc_res) {
            core::log_warn("Engine", "Could not boot bundled testchamber: " + tc_res.error().message);
        }
    }

    return true;
}

Result<bool> Engine::load_server_library(const std::filesystem::path& library_path) {
    if (!initialized_ || !server_host_) {
        return Error{"Engine must be initialized before loading server library"};
    }
    return server_bridge_.load_library(library_path, server_host_.get());
}

Result<bool> Engine::load_client_library(const std::filesystem::path& library_path) {
    if (!initialized_ || !client_host_) {
        return Error{"Engine must be initialized before loading client library"};
    }
    return client_bridge_.load_library(library_path, client_host_.get());
}

bool Engine::execute_command(std::string_view line) {
    return console_.execute_line(line);
}

void Engine::console_append_char(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc >= 32u && uc < 127u && console_input_.size() < 256u) {
        console_input_.push_back(c);
    }
}

void Engine::console_backspace() {
    if (!console_input_.empty()) {
        console_input_.pop_back();
    }
}

void Engine::console_submit_input() {
    if (console_input_.empty()) {
        return;
    }
    const std::string cmd = std::move(console_input_);
    console_input_.clear();
    console_.print("] " + cmd);
    (void)execute_command(cmd);
}

void Engine::console_clear_input() {
    console_input_.clear();
}

u32 Engine::register_wad_bytes(std::span<const u8> wad_bytes) {
    auto tex_res = formats::decode_wad3_textures(wad_bytes);
    if (!tex_res) {
        return 0;
    }
    u32 added = 0;
    {
        std::scoped_lock lock(asset_mutex_);
        for (auto& tex : tex_res.value()) {
            const std::string key = formats::to_lower_ascii(tex.name);
            if (!key.empty()) {
                registered_wad_textures_[key] = std::move(tex);
                ++added;
            }
        }
    }
    core::log_info("WAD3", "Registered " + std::to_string(added) + " textures from external WAD buffer.");
    return added;
}

void Engine::register_external_asset(std::string relative_path, std::vector<u8> bytes) {
    const std::string key = normalize_rel_key(relative_path);
    if (key.empty() || bytes.empty()) return;
    if (key.size() > 4 && key.substr(key.size() - 4) == ".wav") {
        (void)audio_.load_wav_bytes(key, bytes);
    }
    std::scoped_lock lock(asset_mutex_);
    missing_sound_cache_.clear();
    registered_assets_[key] = std::move(bytes);
    if (key.find("models/v_") != std::string::npos) {
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
}

void Engine::unregister_external_asset(std::string_view relative_path) {
    const std::string key = normalize_rel_key(relative_path);
    if (key.empty()) return;
    std::scoped_lock lock(asset_mutex_);
    if (registered_assets_.erase(key) > 0u) {
        if (key.find("models/v_") != std::string::npos) {
            uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
        }
    }
}

void Engine::clear_registered_assets() {
    {
        std::scoped_lock lock(asset_mutex_);
        missing_sound_cache_.clear();
        registered_wad_textures_.clear();
        registered_assets_.clear();
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
    audio_.clear_external_clips();
}

Result<LoadedWorldInfo> Engine::load_bundled_testchamber() {
    const auto bsp_bytes = formats::generate_testchamber_bsp30();
    return load_bsp_memory(bsp_bytes, {}, "gsr_testchamber.bsp");
}

u32 Engine::set_game_folder(const std::filesystem::path& folder_path) {
    std::error_code ec;
    std::filesystem::path resolved = folder_path;
    if (std::filesystem::is_directory(folder_path / "valve", ec) && !ec &&
        !std::filesystem::is_directory(folder_path / "maps", ec)) {
        resolved = folder_path / "valve";
    }
    if (!std::filesystem::is_directory(resolved, ec) || ec) {
        return 0;
    }

    // v0.10.2.1 (#32/#34): Always clear bots, SquadBlackboard, death memory, coalition, scores & kill log on mod switch!
    cs_match_.clear();
    cs_round_.reset();
    console_.set_cvar("bot_quota", "0");
    local_cs_kills_ = 0;
    local_cs_deaths_ = 0;
    local_kill_streak_ = 0;
    clear_kill_feed();
    projectiles_.clear();
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    weapons_.clear_active_satchels();
    audio_.stop_all();
    audio_.clear_external_clips();
    sentences_loaded_ = false;
    sentences_map_.clear();
    world_mdl_cache_.clear();
    {
        std::scoped_lock lock(asset_mutex_);
        remote_player_mdl_dirty_ = true;
    }

    game_folder_path_ = resolved;
    base_path_ = resolved.has_parent_path() ? resolved.parent_path() : resolved;
    game_dir_ = resolved.filename().string();

    mod_manifest_ = formats::detect_mod_manifest(resolved);
    cs_match_.set_deathmatch_mode(false);
    cs_match_.set_bounty_coalition_enabled(mod_manifest_.kind == formats::ModKind::HalfLife);

    vfs_.clear_mounts();
    vfs_.mount_directory(resolved, 10);
    active_asset_dirs_.clear();
    active_asset_dirs_.push_back(resolved);
    if (!mod_manifest_.fallback_root.empty() &&
        std::filesystem::is_directory(mod_manifest_.fallback_root, ec) && !ec) {
        vfs_.mount_directory(mod_manifest_.fallback_root, 5);
        active_asset_dirs_.push_back(mod_manifest_.fallback_root);
    }
    if (resolved.has_parent_path()) {
        active_asset_dirs_.push_back(resolved.parent_path());
    }

    discovered_maps_.clear();
    const auto maps_dir = resolved / "maps";
    if (std::filesystem::is_directory(maps_dir, ec) && !ec) {
        for (const auto& entry : std::filesystem::directory_iterator(maps_dir, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec) || ec) continue;
            if (formats::to_lower_ascii(entry.path().extension().string()) == ".bsp") {
                discovered_maps_.push_back(entry.path());
            }
        }
        std::sort(discovered_maps_.begin(), discovered_maps_.end(), [](const auto& a, const auto& b) {
            return formats::to_lower_ascii(a.filename().string()) < formats::to_lower_ascii(b.filename().string());
        });
    }

    refresh_mod_from_assets();

    core::log_info("Engine", "Mounted game folder: " + resolved.string() +
                                 " [Mod=" + mod_manifest_.game_title +
                                 ", maps=" + std::to_string(discovered_maps_.size()) +
                                 ", mod_weapons=" + std::to_string(mod_arsenal_.catalog().size()) + "]");
    return static_cast<u32>(discovered_maps_.size());
}

Result<LoadedWorldInfo> Engine::start_new_game() {
    auto find_map = [&](std::string_view stem) -> std::optional<std::filesystem::path> {
        const std::string target = formats::to_lower_ascii(stem) + ".bsp";
        for (const auto& p : discovered_maps_) {
            if (formats::to_lower_ascii(p.filename().string()) == target) {
                return p;
            }
        }
        return std::nullopt;
    };

    if (auto c0 = find_map("c0a0")) return load_bsp_file(*c0);
    if (auto c1 = find_map("c1a0")) return load_bsp_file(*c1);
    if (!discovered_maps_.empty()) return load_bsp_file(discovered_maps_.front());
    return Error{"No Half-Life maps found — select your /valve/ game folder first"};
}

Result<LoadedWorldInfo> Engine::start_hazard_course() {
    for (const auto& p : discovered_maps_) {
        if (formats::to_lower_ascii(p.filename().string()) == "t0a0.bsp") {
            return load_bsp_file(p);
        }
    }
    return Error{"Hazard Course (t0a0.bsp) not found in /valve/maps/"};
}

std::string Engine::consume_external_changelevel() {
    std::string out = std::move(external_changelevel_request_);
    external_changelevel_request_.clear();
    return out;
}

Result<LoadedWorldInfo> Engine::load_bsp_file(const std::filesystem::path& bsp_path) {
    auto bytes_res = read_host_file(bsp_path);
    if (!bytes_res) {
        return bytes_res.error();
    }

    std::vector<std::filesystem::path> wad_dirs;
    const auto parent = bsp_path.parent_path();
    if (!parent.empty()) {
        wad_dirs.push_back(parent);
        if (parent.has_parent_path()) {
            wad_dirs.push_back(parent.parent_path());
        }
    }
    wad_dirs.push_back(base_path_ / game_dir_);
    wad_dirs.push_back(base_path_ / "valve");
    wad_dirs.push_back(base_path_);

    core::log_info("Engine", "Loading GoldSrc BSP map: " + bsp_path.string());
    return load_bsp_memory(bytes_res.value(), wad_dirs, bsp_path.filename().string());
}

bool Engine::load_and_upload_skybox(
    const std::string& skyname,
    const std::vector<std::filesystem::path>& dirs
) {
    // Match cube face layout: 0:+X=rt, 1:-X=lf, 2:+Y=up, 3:-Y=dn, 4:-Z=ft, 5:+Z=bk
    static constexpr std::array<const char*, 6> kSuffixes = {"rt", "lf", "up", "dn", "ft", "bk"};
    const std::string base = skyname.empty() ? "desert" : formats::to_lower_ascii(skyname);

    std::unordered_map<std::string, std::vector<u8>> mem_assets;
    {
        std::scoped_lock lock(asset_mutex_);
        mem_assets = registered_assets_;
    }

    std::array<formats::TgaImage, 6> faces{};
    bool loaded_all = true;
    for (std::size_t i = 0; i < 6; ++i) {
        const std::string rel = "gfx/env/" + base + kSuffixes[i] + ".tga";
        auto raw = load_asset_bytes(rel, dirs, mem_assets);
        if (!raw) {
            loaded_all = false;
            break;
        }
        auto img = formats::decode_tga(raw.value());
        if (!img) {
            loaded_all = false;
            break;
        }
        faces[i] = std::move(img).value();
    }

    if (!loaded_all) {
        faces = generate_procedural_desert_skybox();
    } else {
        core::log_info("Skybox", "Loaded 6-sided GoldSrc TGA skybox: gfx/env/" + base + "*.tga");
    }

    std::array<rhi::WorldTextureData, 6> upload_faces{};
    for (std::size_t i = 0; i < 6; ++i) {
        upload_faces[i] = rhi::WorldTextureData{faces[i].width, faces[i].height, faces[i].rgba8};
    }
    (void)device_->upload_skybox(upload_faces);
    return loaded_all;
}

u32 Engine::load_and_upload_sprites(
    const std::vector<formats::BspSpritePlacement>& placements,
    const std::vector<std::filesystem::path>& dirs,
    bool is_testchamber
) {
    std::unordered_map<std::string, std::vector<u8>> mem_assets;
    {
        std::scoped_lock lock(asset_mutex_);
        mem_assets = registered_assets_;
    }

    std::vector<formats::DecodedTexture> sprite_textures;
    std::vector<rhi::SpriteVertexData> sprite_verts;
    std::vector<rhi::SpriteBatchData> sprite_batches;
    std::unordered_map<std::string, u32> tex_map;

    auto emit_quad = [&](Vec3 center, f32 half_w, f32 half_h, Vec3 col, f32 alpha) {
        const f32 c[4] = {col.x, col.y, col.z, alpha};
        const rhi::SpriteVertexData v0{{center.x, center.y, center.z}, {-half_w, -half_h}, {0, 1}, {c[0], c[1], c[2], c[3]}};
        const rhi::SpriteVertexData v1{{center.x, center.y, center.z}, { half_w, -half_h}, {1, 1}, {c[0], c[1], c[2], c[3]}};
        const rhi::SpriteVertexData v2{{center.x, center.y, center.z}, { half_w,  half_h}, {1, 0}, {c[0], c[1], c[2], c[3]}};
        const rhi::SpriteVertexData v3{{center.x, center.y, center.z}, {-half_w,  half_h}, {0, 0}, {c[0], c[1], c[2], c[3]}};
        sprite_verts.push_back(v0);
        sprite_verts.push_back(v1);
        sprite_verts.push_back(v2);
        sprite_verts.push_back(v0);
        sprite_verts.push_back(v2);
        sprite_verts.push_back(v3);
    };

    u32 count = 0;
    for (const auto& sp : placements) {
        const std::string key = normalize_rel_key(sp.sprite_path);
        u32 tex_idx = 0;
        if (const auto it = tex_map.find(key); it != tex_map.end()) {
            tex_idx = it->second;
        } else {
            auto raw = load_asset_bytes(key, dirs, mem_assets);
            if (!raw) continue;
            auto parsed = formats::parse_spr2(raw.value());
            if (!parsed || parsed.value().frames.empty()) continue;
            const auto& f0 = parsed.value().frames[0];
            formats::DecodedTexture dt{};
            dt.name = key;
            dt.width = f0.width;
            dt.height = f0.height;
            dt.rgba8 = f0.rgba8;
            tex_idx = static_cast<u32>(sprite_textures.size());
            sprite_textures.push_back(std::move(dt));
            tex_map.emplace(key, tex_idx);
        }

        const auto& dt = sprite_textures[tex_idx];
        const f32 hw = static_cast<f32>(dt.width) * 0.5f * sp.scale;
        const f32 hh = static_cast<f32>(dt.height) * 0.5f * sp.scale;
        const u32 first_v = static_cast<u32>(sprite_verts.size());
        const Vec3 tint = (sp.color_rgb.x <= 0.0f && sp.color_rgb.y <= 0.0f && sp.color_rgb.z <= 0.0f)
                              ? Vec3{1.0f, 1.0f, 1.0f}
                              : sp.color_rgb;
        const f32 alpha = std::isfinite(sp.alpha) ? std::clamp(sp.alpha, 0.0f, 1.0f) : 1.0f;
        emit_quad(sp.origin_yup, hw, hh, tint, alpha);
        sprite_batches.push_back(rhi::SpriteBatchData{tex_idx, first_v, 6u, sp.additive});
        ++count;
    }

    // Add warm overhead Black Mesa ceiling beacon halo sprites inside our bundled testchamber
    if (is_testchamber && count == 0) {
        sprite_textures.push_back(generate_glow_sprite_texture());
        const u32 first_v = static_cast<u32>(sprite_verts.size());
        emit_quad({0.0f, 128.0f, 0.0f}, 42.0f, 42.0f, {1.0f, 0.72f, 0.28f}, 0.85f);
        emit_quad({350.0f, 165.0f, -150.0f}, 36.0f, 36.0f, {0.45f, 0.85f, 1.0f}, 0.80f);
        sprite_batches.push_back(rhi::SpriteBatchData{0u, first_v, 12u, true});
        count = 2;
    }

    rhi::SpriteUploadData up{};
    up.vertices = sprite_verts;
    up.batches = sprite_batches;
    up.textures.reserve(sprite_textures.size());
    for (const auto& t : sprite_textures) {
        up.textures.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
    }
    (void)device_->upload_sprites(up);
    return count;
}

Result<LoadedWorldInfo> Engine::load_bsp_memory(
    std::span<const u8> bsp_bytes,
    const std::vector<std::filesystem::path>& wad_search_dirs,
    std::string map_label
) {
    if (!initialized_ || !device_) {
        return Error{"Engine must be initialized before loading a BSP map"};
    }

    std::unordered_map<std::string, formats::DecodedTexture> external_textures;
    std::unordered_map<std::string, std::vector<u8>> mem_assets;
    {
        std::scoped_lock lock(asset_mutex_);
        external_textures = registered_wad_textures_;
        mem_assets = registered_assets_;
    }
    for (const auto& dir : wad_search_dirs) {
        scan_wads_in_directory(dir, external_textures);
    }

    auto world_res = formats::build_bsp30_world(bsp_bytes, external_textures);
    if (!world_res) {
        return world_res.error();
    }
    formats::BspWorldMesh mesh = std::move(world_res).value();

    physics::BspCollisionWorld next_collision;
    auto col_res = next_collision.load_from_bsp30(bsp_bytes);
    const bool has_collision = col_res && col_res.value();

    // Load animated MDL v10 studio props (with sibling *T.mdl skin fallback!)
    std::vector<AnimatedStudioInstance> next_studios;
    std::unordered_map<std::string, formats::Mdl10Model> mdl_cache;
    std::unordered_map<std::string, u32> mdl_tex_base;
    auto get_mdl_tex_base = [&](const std::string& key, const formats::Mdl10Model& mdl) -> u32 {
        if (const auto tit = mdl_tex_base.find(key); tit != mdl_tex_base.end()) {
            return tit->second;
        }
        const u32 base = static_cast<u32>(mesh.textures.size());
        for (const auto& t : mdl.textures) {
            mesh.textures.push_back(t);
        }
        mdl_tex_base.emplace(key, base);
        return base;
    };
    for (const auto& prop : mesh.studio_props) {
        const std::string key = normalize_rel_key(prop.model_path);
        auto it = mdl_cache.find(key);
        if (it == mdl_cache.end()) {
            auto mdl_bytes = load_asset_bytes(key, wad_search_dirs, mem_assets);
            if (!mdl_bytes) continue;

            // Check for sibling *T.mdl external texture model (e.g. scientist.mdl -> scientistt.mdl)
            std::vector<u8> tex_mdl_bytes;
            if (key.size() > 4) {
                const std::string t_key = key.substr(0, key.size() - 4) + "t.mdl";
                if (auto tb = load_asset_bytes(t_key, wad_search_dirs, mem_assets); tb) {
                    tex_mdl_bytes = std::move(*tb);
                }
            }

            auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes);
            if (!parsed || parsed.value().indices.empty()) continue;
            it = mdl_cache.emplace(key, std::move(parsed).value()).first;
        }

        const auto& mdl = it->second;
        const u32 tex_base = get_mdl_tex_base(key, mdl);

        AnimatedStudioInstance inst{};
        inst.model = mdl;
        inst.origin_yup = prop.origin_yup;
        inst.yaw_radians = prop.yaw_radians;
        inst.vertex_offset = static_cast<u32>(mesh.vertices.size());

        const f32 cy = std::cos(prop.yaw_radians);
        const f32 sy = std::sin(prop.yaw_radians);
        for (const auto& v : mdl.vertices) {
            const f32 rx = v.pos[0] * cy + v.pos[2] * sy + prop.origin_yup.x;
            const f32 ry = v.pos[1] + prop.origin_yup.y;
            const f32 rz = -v.pos[0] * sy + v.pos[2] * cy + prop.origin_yup.z;
            const f32 nx = v.normal[0] * cy + v.normal[2] * sy;
            const f32 ny = v.normal[1];
            const f32 nz = -v.normal[0] * sy + v.normal[2] * cy;

            mesh.vertices.push_back(formats::BspRenderVertex{
                {rx, ry, rz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f
            });
        }

        for (const auto& batch : mdl.batches) {
            const u32 world_first = static_cast<u32>(mesh.indices.size());
            const u32 inst_first = static_cast<u32>(inst.indices.size());
            for (u32 k = 0; k < batch.index_count; ++k) {
                const u32 idx_val = inst.vertex_offset + mdl.indices[batch.first_index + k];
                mesh.indices.push_back(idx_val);
                inst.indices.push_back(idx_val);
            }
            mesh.batches.push_back(formats::BspDrawBatch{tex_base + batch.texture_index, world_first, batch.index_count, false, false});
            inst.batches.push_back(rhi::WorldBatchData{tex_base + batch.texture_index, inst_first, batch.index_count, false});
        }

        next_studios.push_back(std::move(inst));
    }

    // 3D World Pickups (w_*.mdl via static-prop path, or 4x4 colored box fallback when /valve/ is absent)
    struct PendingPickupBinding {
        Vec3 origin_goldsrc{};
        u32 first_vertex = 0;
        u32 vertex_count = 0;
    };
    std::vector<PendingPickupBinding> pickup_bindings;
    std::vector<StaticPropRenderEntry> next_pickup_props;
    std::array<u32, 4> fallback_box_tex = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX}; // 0=health,1=battery,2=weapon,3=ammo

    auto get_fallback_pickup_tex = [&](int cat) -> u32 {
        if (fallback_box_tex[static_cast<std::size_t>(cat)] != UINT32_MAX) {
            return fallback_box_tex[static_cast<std::size_t>(cat)];
        }
        static constexpr std::array<std::array<u8, 4>, 4> kColors = {{
            {{52, 204, 78, 255}},   // 0: health (green)
            {{235, 178, 42, 255}},  // 1: battery (amber)
            {{152, 160, 172, 255}}, // 2: weapons (gray)
            {{156, 106, 60, 255}}   // 3: ammo (brown)
        }};
        formats::DecodedTexture tex{};
        tex.name = "pickup_fallback_" + std::to_string(cat);
        tex.width = 4;
        tex.height = 4;
        tex.rgba8.resize(4u * 4u * 4u);
        const auto& c = kColors[static_cast<std::size_t>(cat)];
        for (std::size_t px = 0; px < 16u; ++px) {
            tex.rgba8[px * 4 + 0] = c[0];
            tex.rgba8[px * 4 + 1] = c[1];
            tex.rgba8[px * 4 + 2] = c[2];
            tex.rgba8[px * 4 + 3] = c[3];
        }
        const u32 idx = static_cast<u32>(mesh.textures.size());
        mesh.textures.push_back(std::move(tex));
        fallback_box_tex[static_cast<std::size_t>(cat)] = idx;
        return idx;
    };

    auto append_fallback_pickup_box = [&](Vec3 org_yup, u32 tex_idx, StaticPropRenderEntry& entry) {
        const f32 hx = 8.0f, hy = 6.0f, hz = 8.0f;
        const f32 cx = org_yup.x, cy = org_yup.y + hy + 2.0f, cz = org_yup.z;
        const u32 base_v = static_cast<u32>(mesh.vertices.size());
        struct FaceDef { f32 n[3]; f32 v[4][3]; };
        static constexpr FaceDef kFaces[6] = {
            {{ 0, 1, 0}, {{-1, 1,-1}, { 1, 1,-1}, { 1, 1, 1}, {-1, 1, 1}}},
            {{ 0,-1, 0}, {{-1,-1, 1}, { 1,-1, 1}, { 1,-1,-1}, {-1,-1,-1}}},
            {{ 1, 0, 0}, {{ 1,-1,-1}, { 1,-1, 1}, { 1, 1, 1}, { 1, 1,-1}}},
            {{-1, 0, 0}, {{-1,-1, 1}, {-1,-1,-1}, {-1, 1,-1}, {-1, 1, 1}}},
            {{ 0, 0, 1}, {{-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1}, {-1, 1, 1}}},
            {{ 0, 0,-1}, {{ 1,-1,-1}, {-1,-1,-1}, {-1, 1,-1}, { 1, 1,-1}}}
        };
        static constexpr f32 kUvs[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
        const u32 world_first = static_cast<u32>(mesh.indices.size());
        const u32 entry_first = static_cast<u32>(entry.indices.size());
        for (int f = 0; f < 6; ++f) {
            const u32 fv = base_v + static_cast<u32>(f * 4);
            for (int k = 0; k < 4; ++k) {
                mesh.vertices.push_back(formats::BspRenderVertex{
                    {cx + kFaces[f].v[k][0] * hx, cy + kFaces[f].v[k][1] * hy, cz + kFaces[f].v[k][2] * hz},
                    {kFaces[f].n[0], kFaces[f].n[1], kFaces[f].n[2]},
                    {kUvs[k][0], kUvs[k][1]},
                    {0.0f, 0.0f},
                    5.0f
                });
            }
            const u32 tris[6] = {fv, fv + 1, fv + 2, fv, fv + 2, fv + 3};
            for (u32 idx : tris) {
                mesh.indices.push_back(idx);
                entry.indices.push_back(idx);
            }
        }
        mesh.batches.push_back(formats::BspDrawBatch{tex_idx, world_first, 36u, false, false, 0u, 1.0f, org_yup});
        entry.batches.push_back(rhi::WorldBatchData{tex_idx, entry_first, 36u, false, 0u, 1.0f, org_yup});
    };

    for (const auto& ent : mesh.entities) {
        const std::string& cls = ent.classname;
        const char* mdl_rel = nullptr;
        int fallback_cat = -1;
        if (cls == "item_healthkit") { mdl_rel = "models/w_medkit.mdl"; fallback_cat = 0; }
        else if (cls == "item_battery") { mdl_rel = "models/w_battery.mdl"; fallback_cat = 1; }
        else if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") { mdl_rel = "models/w_9mmhandgun.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_357" || cls == "weapon_python") { mdl_rel = "models/w_357.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_shotgun") { mdl_rel = "models/w_shotgun.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_9mmar" || cls == "weapon_mp5") { mdl_rel = "models/w_9mmar.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_crowbar") { mdl_rel = "models/w_crowbar.mdl"; fallback_cat = 2; }
        else if (cls == "ammo_9mmclip" || cls == "ammo_glockclip") { mdl_rel = "models/w_9mmclip.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_9mmar" || cls == "ammo_mp5clip") { mdl_rel = "models/w_9mmarclip.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_357") { mdl_rel = "models/w_357ammobox.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_buckshot") { mdl_rel = "models/w_shotbox.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_9mmbox") { mdl_rel = "models/w_chainammo.mdl"; fallback_cat = 3; }
        else if (cls == "item_longjump") { mdl_rel = "models/w_longjump.mdl"; fallback_cat = 1; }
        else if (cls == "item_suit") { mdl_rel = "models/w_suit.mdl"; fallback_cat = 1; }
        else if (cls == "weapon_handgrenade") { mdl_rel = "models/w_grenade.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_crossbow") { mdl_rel = "models/w_crossbow.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_rpg") { mdl_rel = "models/w_rpg.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_gauss") { mdl_rel = "models/w_gauss.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_egon") { mdl_rel = "models/w_egon.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_satchel") { mdl_rel = "models/w_satchel.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_tripmine") { mdl_rel = "models/w_tripmine.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_snark") { mdl_rel = "models/w_sqknest.mdl"; fallback_cat = 2; }
        else if (cls == "weapon_hornetgun") { mdl_rel = "models/w_hgun.mdl"; fallback_cat = 2; }
        else if (cls == "ammo_argrenades" || cls == "ammo_mp5grenades") { mdl_rel = "models/w_argrenade.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_crossbow") { mdl_rel = "models/w_crossbow_clip.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_rpgclip") { mdl_rel = "models/w_rpgammo.mdl"; fallback_cat = 3; }
        else if (cls == "ammo_gaussclip" || cls == "ammo_egonclip") { mdl_rel = "models/w_gaussammo.mdl"; fallback_cat = 3; }
        if (mdl_rel == nullptr) continue;

        const auto org_it = ent.kv.find("origin");
        if (org_it == ent.kv.end()) continue;
        Vec3 org_g{};
        {
            std::istringstream iss(org_it->second);
            if (!(iss >> org_g.x >> org_g.y >> org_g.z)) continue;
        }
        if (has_collision && cls != "item_suit") {
            const Vec3 start_g{org_g.x, org_g.y, org_g.z + 4.0f};
            const Vec3 end_g{org_g.x, org_g.y, org_g.z - 256.0f};
            const auto tr = next_collision.trace_hull(start_g, end_g, 0u);
            if (!tr.start_solid && !tr.all_solid && tr.fraction < 1.0f) {
                org_g.z = tr.end_pos.z + 1.0f;
            }
        }
        const Vec3 org_yup = physics::BspCollisionWorld::goldsrc_to_yup(org_g);
        f32 yaw_rad = 0.0f;
        if (const auto ang_it = ent.kv.find("angle"); ang_it != ent.kv.end()) {
            try { yaw_rad = std::stof(ang_it->second) * math::kPi / 180.0f; } catch (...) {}
        }

        const u32 first_v = static_cast<u32>(mesh.vertices.size());
        StaticPropRenderEntry prop_entry{};

        const std::string key = normalize_rel_key(mdl_rel);
        auto mit = mdl_cache.find(key);
        if (mit == mdl_cache.end()) {
            if (auto mdl_bytes = load_asset_bytes(key, wad_search_dirs, mem_assets); mdl_bytes) {
                std::vector<u8> tex_mdl_bytes;
                if (key.size() > 4) {
                    const std::string t_key = key.substr(0, key.size() - 4) + "t.mdl";
                    if (auto tb = load_asset_bytes(t_key, wad_search_dirs, mem_assets); tb) {
                        tex_mdl_bytes = std::move(*tb);
                    }
                }
                if (auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes);
                    parsed && !parsed.value().indices.empty()) {
                    mit = mdl_cache.emplace(key, std::move(parsed).value()).first;
                }
            }
        }

        if (mit != mdl_cache.end()) {
            const auto& mdl = mit->second;
            const u32 tex_base = get_mdl_tex_base(key, mdl);
            f32 mdl_min_y = 0.0f;
            if (!mdl.vertices.empty()) {
                mdl_min_y = mdl.vertices[0].pos[1];
                for (const auto& v : mdl.vertices) {
                    if (v.pos[1] < mdl_min_y) mdl_min_y = v.pos[1];
                }
            }
            const f32 base_y = (mdl_min_y < 0.0f) ? (org_yup.y - mdl_min_y) : org_yup.y;
            const f32 cy = std::cos(yaw_rad);
            const f32 sy = std::sin(yaw_rad);
            for (const auto& v : mdl.vertices) {
                const f32 rx = v.pos[0] * cy + v.pos[2] * sy + org_yup.x;
                const f32 ry = v.pos[1] + base_y;
                const f32 rz = -v.pos[0] * sy + v.pos[2] * cy + org_yup.z;
                const f32 nx = v.normal[0] * cy + v.normal[2] * sy;
                const f32 ny = v.normal[1];
                const f32 nz = -v.normal[0] * sy + v.normal[2] * cy;
                mesh.vertices.push_back(formats::BspRenderVertex{
                    {rx, ry, rz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f
                });
            }
            for (const auto& batch : mdl.batches) {
                const u32 world_first = static_cast<u32>(mesh.indices.size());
                const u32 entry_first = static_cast<u32>(prop_entry.indices.size());
                for (u32 k = 0; k < batch.index_count; ++k) {
                    const u32 idx_val = first_v + mdl.indices[batch.first_index + k];
                    mesh.indices.push_back(idx_val);
                    prop_entry.indices.push_back(idx_val);
                }
                mesh.batches.push_back(formats::BspDrawBatch{tex_base + batch.texture_index, world_first, batch.index_count, false, false, 0u, 1.0f, org_yup});
                prop_entry.batches.push_back(rhi::WorldBatchData{tex_base + batch.texture_index, entry_first, batch.index_count, false, 0u, 1.0f, org_yup});
            }
        } else {
            append_fallback_pickup_box(org_yup, get_fallback_pickup_tex(fallback_cat), prop_entry);
        }

        const u32 v_count = static_cast<u32>(mesh.vertices.size()) - first_v;
        if (v_count > 0u) {
            pickup_bindings.push_back({org_g, first_v, v_count});
            next_pickup_props.push_back(std::move(prop_entry));
        }
    }

    // Stage world simulation so NPCs (monster_*) can be bound to studio meshes without mutating active state on upload failure
    std::size_t dm_spawn_ent_count = 0u;
    for (const auto& ent : mesh.entities) {
        if (ent.classname == "info_player_deathmatch") ++dm_spawn_ent_count;
    }
    const bool is_dm_map = (mod_manifest_.kind == formats::ModKind::CounterStrike) ||
                           (!is_hl1_campaign_map(map_label) && dm_spawn_ent_count >= 2u);
    world::WorldSimulation next_world_sim;
    next_world_sim.load_from_world(mesh, is_dm_map, console_.get_bool("mp_allowmonsters", false));
    if (has_collision) {
        next_world_sim.ground_entities(next_collision);
    }

    // Append visible 3D NPC / Monster models (authentic /valve/models/*.mdl or procedural fallback)
    std::array<u32, 3> fallback_npc_tex_idx = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    auto get_fallback_npc_tex = [&](int cat) -> u32 {
        if (fallback_npc_tex_idx[cat] != UINT32_MAX) return fallback_npc_tex_idx[cat];
        formats::DecodedTexture dt{};
        dt.name = "gsr_npc_fallback_" + std::to_string(cat);
        dt.width = 4; dt.height = 4;
        dt.rgba8.resize(4u * 4u * 4u, 255u);
        u8 r = 196, g = 60, b = 52; // 0 = Hostile (crimson)
        if (cat == 1) { r = 225; g = 230; b = 235; }      // 1 = Scientist (white lab coat)
        else if (cat == 2) { r = 60; g = 104; b = 178; }  // 2 = Barney / GMan (blue suit)
        for (std::size_t px = 0; px < 16u; ++px) {
            dt.rgba8[px * 4u + 0] = r; dt.rgba8[px * 4u + 1] = g;
            dt.rgba8[px * 4u + 2] = b; dt.rgba8[px * 4u + 3] = 255u;
        }
        const u32 idx = static_cast<u32>(mesh.textures.size());
        mesh.textures.push_back(std::move(dt));
        fallback_npc_tex_idx[cat] = idx;
        return idx;
    };

    for (const auto& npc : next_world_sim.npcs()) {
        if (npc.model_path.empty()) continue;
        const std::string mdl_key = normalize_rel_key(npc.model_path);
        const Vec3 org_yup = physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc);

        AnimatedStudioInstance inst{};
        inst.origin_yup = org_yup;
        inst.yaw_radians = npc.yaw_radians;
        inst.npc_id = npc.id;
        inst.vertex_offset = static_cast<u32>(mesh.vertices.size());

        bool loaded_mdl = false;
        const std::string npc_cache_key = (npc.body > 0)
            ? (mdl_key + "#b" + std::to_string(npc.body))
            : mdl_key;
        auto npc_mit = mdl_cache.find(npc_cache_key);
        if (npc_mit == mdl_cache.end()) {
            if (auto mdl_bytes = load_asset_bytes(mdl_key, wad_search_dirs, mem_assets); mdl_bytes) {
                std::vector<u8> tex_mdl_bytes;
                std::vector<std::vector<u8>> seq_storage;
                std::vector<std::span<const u8>> seq_spans;
                if (mdl_key.size() > 4) {
                    const std::string stem = mdl_key.substr(0, mdl_key.size() - 4);
                    const std::string t_key = stem + "t.mdl";
                    if (auto tb = load_asset_bytes(t_key, wad_search_dirs, mem_assets); tb) {
                        tex_mdl_bytes = std::move(*tb);
                    }
                    for (int sg = 1; sg <= 8; ++sg) {
                        const std::string sg_key = stem + (sg < 10 ? "0" : "") + std::to_string(sg) + ".mdl";
                        if (auto sb = load_asset_bytes(sg_key, wad_search_dirs, mem_assets); sb) {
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
                if (auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes, seq_spans, npc.body);
                    parsed && !parsed.value().vertices.empty() && !parsed.value().indices.empty()) {
                    npc_mit = mdl_cache.emplace(npc_cache_key, std::move(parsed).value()).first;
                }
            }
        }
        if (npc_mit != mdl_cache.end()) {
            inst.model = npc_mit->second;
            const u32 tex_base = get_mdl_tex_base(mdl_key, inst.model);
            const f32 cy = std::cos(inst.yaw_radians);
            const f32 sy = std::sin(inst.yaw_radians);
            for (const auto& v : inst.model.vertices) {
                formats::BspRenderVertex rv{};
                rv.pos[0] = v.pos[0] * cy + v.pos[2] * sy + org_yup.x;
                rv.pos[1] = v.pos[1] + org_yup.y;
                rv.pos[2] = -v.pos[0] * sy + v.pos[2] * cy + org_yup.z;
                rv.normal[0] = v.normal[0] * cy + v.normal[2] * sy;
                rv.normal[1] = v.normal[1];
                rv.normal[2] = -v.normal[0] * sy + v.normal[2] * cy;
                rv.uv[0] = v.uv[0]; rv.uv[1] = v.uv[1];
                rv.flags = 5.0f;
                mesh.vertices.push_back(rv);
            }
            for (const auto& mb : inst.model.batches) {
                const u32 batch_first_world = static_cast<u32>(mesh.indices.size());
                const u32 batch_first_local = static_cast<u32>(inst.indices.size());
                for (u32 k = 0; k < mb.index_count; ++k) {
                    const u32 idx = inst.vertex_offset + inst.model.indices[mb.first_index + k];
                    mesh.indices.push_back(idx);
                    inst.indices.push_back(idx);
                }
                const u32 t_idx = tex_base + mb.texture_index;
                mesh.batches.push_back(formats::BspDrawBatch{t_idx, batch_first_world, mb.index_count, false});
                inst.batches.push_back(rhi::WorldBatchData{t_idx, batch_first_local, mb.index_count, false});
            }
            loaded_mdl = true;
        }

        if (!loaded_mdl) {
            // Procedural colored silhouette box in local space (width=2*radius, height=npc.height)
            const int cat = (npc.faction == world::NpcFaction::Hostile)
                ? 0
                : ((npc.classname.find("scientist") != std::string::npos) ? 1 : 2);
            const u32 t_idx = get_fallback_npc_tex(cat);
            const f32 hr = std::max(8.0f, npc.radius * 0.75f);
            const f32 hh = std::max(16.0f, npc.height);
            auto emit_q = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n) {
                const u32 v0 = static_cast<u32>(inst.fallback_local_verts.size());
                auto mk = [&](Vec3 p, f32 u, f32 v) {
                    formats::BspRenderVertex rv{};
                    rv.pos[0] = p.x; rv.pos[1] = p.y; rv.pos[2] = p.z;
                    rv.normal[0] = n.x; rv.normal[1] = n.y; rv.normal[2] = n.z;
                    rv.uv[0] = u; rv.uv[1] = v;
                    rv.flags = 5.0f;
                    return rv;
                };
                inst.fallback_local_verts.push_back(mk(a, 0, 0));
                inst.fallback_local_verts.push_back(mk(b, 1, 0));
                inst.fallback_local_verts.push_back(mk(c, 1, 1));
                inst.fallback_local_verts.push_back(mk(d, 0, 1));
                const u32 wv0 = inst.vertex_offset + v0;
                const u32 qidx[6] = {wv0, wv0 + 1, wv0 + 2, wv0, wv0 + 2, wv0 + 3};
                for (u32 qi : qidx) {
                    mesh.indices.push_back(qi);
                    inst.indices.push_back(qi);
                }
            };
            const u32 batch_first_world = static_cast<u32>(mesh.indices.size());
            const u32 batch_first_local = static_cast<u32>(inst.indices.size());
            emit_q({-hr, hh,  hr}, { hr, hh,  hr}, { hr, hh, -hr}, {-hr, hh, -hr}, { 0,  1,  0});
            emit_q({-hr, 0.0f,-hr},{ hr, 0.0f,-hr},{ hr, 0.0f, hr},{-hr, 0.0f, hr},{ 0, -1,  0});
            emit_q({ hr, 0.0f, hr},{ hr, 0.0f,-hr},{ hr, hh,  -hr},{ hr, hh,  hr}, { 1,  0,  0});
            emit_q({-hr, 0.0f,-hr},{-hr, 0.0f, hr},{-hr, hh,   hr},{-hr, hh, -hr}, {-1,  0,  0});
            emit_q({-hr, 0.0f, hr},{ hr, 0.0f, hr},{ hr, hh,   hr},{-hr, hh,  hr}, { 0,  0,  1});
            emit_q({ hr, 0.0f,-hr},{-hr, 0.0f,-hr},{-hr, hh,  -hr},{ hr, hh, -hr}, { 0,  0, -1});
            const u32 icnt = static_cast<u32>(inst.indices.size()) - batch_first_local;
            for (const auto& lv : inst.fallback_local_verts) {
                formats::BspRenderVertex rv = lv;
                rv.pos[0] += org_yup.x; rv.pos[1] += org_yup.y; rv.pos[2] += org_yup.z;
                mesh.vertices.push_back(rv);
            }
            mesh.batches.push_back(formats::BspDrawBatch{t_idx, batch_first_world, icnt, false});
            inst.batches.push_back(rhi::WorldBatchData{t_idx, batch_first_local, icnt, false});
        }

        if (!inst.indices.empty()) {
            next_studios.push_back(std::move(inst));
        }
    }

    std::vector<rhi::WorldVertexData> gpu_verts;
    gpu_verts.reserve(mesh.vertices.size());
    for (const auto& v : mesh.vertices) {
        gpu_verts.push_back(rhi::WorldVertexData{
            {v.pos[0], v.pos[1], v.pos[2]},
            {v.normal[0], v.normal[1], v.normal[2]},
            {v.uv[0], v.uv[1]},
            {v.lm_uv[0], v.lm_uv[1]},
            v.flags
        });
    }

    std::vector<u32> next_world_indices = mesh.indices;
    std::vector<rhi::WorldBatchData> next_world_batches;
    next_world_batches.reserve(mesh.batches.size());
    for (const auto& b : mesh.batches) {
        next_world_batches.push_back(rhi::WorldBatchData{
            b.texture_index, b.first_index, b.index_count, b.is_sky, b.blend_mode, b.alpha, b.center_yup
        });
    }

    rhi::WorldUploadData upload{};
    upload.vertices = gpu_verts;
    upload.indices = next_world_indices;
    upload.batches = next_world_batches;
    upload.textures.reserve(mesh.textures.size());
    for (const auto& t : mesh.textures) {
        upload.textures.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
    }
    upload.lightmap_atlas = rhi::WorldTextureData{
        mesh.lightmap_width,
        mesh.lightmap_height,
        mesh.lightmap_rgba8
    };

    device_->request_temporal_reset();
    auto up_res = device_->upload_world(upload);
    if (!up_res) {
        return up_res.error();
    }

    // Commit staged world data only after GPU upload succeeds
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    audio_.stop_all();
    world_sim_ = std::move(next_world_sim);
    collision_ = std::move(next_collision);
    animated_studios_ = std::move(next_studios);
    static_pickup_props_ = std::move(next_pickup_props);
    full_world_indices_ = std::move(next_world_indices);
    full_world_batches_ = std::move(next_world_batches);
    pending_changelevel_.clear();

    world_pvs_ = std::move(mesh.pvs);
    last_pvs_leaf_ = -1;
    last_pvs_enabled_ = console_.get_bool("r_pvs", true);
    if (!wad_search_dirs.empty()) {
        active_asset_dirs_ = wad_search_dirs;
    }

    const bool custom_sky = load_and_upload_skybox(mesh.skyname, wad_search_dirs);
    const bool is_tc = (map_label == "gsr_testchamber.bsp");
    const u32 sprite_cnt = load_and_upload_sprites(mesh.sprites, wad_search_dirs, is_tc);

    player_.spawn_at_yup(mesh.spawn_position, mesh.spawn_yaw_radians);
    player_.set_noclip(!has_collision);
    projectiles_.clear();
    beam_trails_.clear();
    explosions_.clear();
    world_mdl_cache_.clear();
    dyn_tex_atlas_dirty_ = true;
    rpg_laser_dot_visible_ = false;
    {
        std::scoped_lock lock(asset_mutex_);
        missing_sound_cache_.clear();
    }
    const bool is_transition = pending_transition_.active;
    struct TransitionGuard {
        PendingTransition& tr;
        ~TransitionGuard() { tr.active = false; }
    } transition_guard{pending_transition_};
    if (!is_transition) {
        const bool is_cs_mod = (mod_manifest_.kind == formats::ModKind::CounterStrike);
        health_f_ = 100.0f;
        suit_f_ = is_cs_mod ? 0.0f : 25.0f;
        hud_health_ = 100;
        hud_suit_ = is_cs_mod ? 0 : 25;
        if (is_cs_mod) {
            cs_has_helmet_ = false;
            cs_has_defuse_kit_ = false;
        }
        drown_timer_ = 0.0f;
        player_dead_ = false;
        flashlight_on_ = false;
        flashlight_battery_ = 100.0f;
        flash_rgba_[3] = 0.0f;
        weapons_.reset_default_loadout();
    }
    {
        std::scoped_lock lock(asset_mutex_);
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
    upload_active_viewmodel();

    // Clear transient impact FX (sparks & decals) for new map
    sparks_.clear();
    bullet_decals_.clear();
    decal_write_idx_ = 0;
    decals_dirty_ = false;
    if (device_) {
        device_->update_dynamic_sprites({});
        device_->update_decals({});
    }

    // Cache parsed entities for ent_dump inspection
    loaded_entities_ = mesh.entities;

    // World simulation was loaded pre-upload for NPC mesh binding; now bind pickup meshes & apply any pending save
    for (const auto& pb : pickup_bindings) {
        if (static_cast<std::size_t>(pb.first_vertex) + pb.vertex_count <= mesh.vertices.size()) {
            std::vector<formats::BspRenderVertex> base_v(
                mesh.vertices.begin() + pb.first_vertex,
                mesh.vertices.begin() + pb.first_vertex + pb.vertex_count
            );
            world_sim_.bind_pickup_mesh(pb.origin_goldsrc, pb.first_vertex, std::move(base_v));
        }
    }
    collision_.set_water_volumes(world_sim_.water_volumes());
    collision_.set_ladder_volumes(world_sim_.ladder_volumes());
    collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());

    // Apply seamless Half-Life landmark & tram transition if triggered via trigger_changelevel
    bool landmark_applied = false;
    if (is_transition) {
        const PendingTransition tr = pending_transition_;
        Vec3 new_player_origin_g{};
        if (world_sim_.apply_landmark_transition(tr.req, new_player_origin_g)) {
            landmark_applied = true;
            player_.restore_state_goldsrc(new_player_origin_g, tr.player_vel_g, tr.noclip, tr.crouching);
            world_info_.spawn_position = player_.eye_position_yup();
            world_info_.spawn_yaw_radians = tr.yaw_rad;
            collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());
            if (device_) {
                for (const auto& slice : world_sim_.take_dirty_vertex_slices()) {
                    scratch_gpu_verts_.resize(slice.vertices.size());
                    for (std::size_t i = 0; i < slice.vertices.size(); ++i) {
                        const auto& v = slice.vertices[i];
                        scratch_gpu_verts_[i] = rhi::WorldVertexData{
                            {v.pos[0], v.pos[1], v.pos[2]},
                            {v.normal[0], v.normal[1], v.normal[2]},
                            {v.uv[0], v.uv[1]},
                            {v.lm_uv[0], v.lm_uv[1]},
                            v.flags
                        };
                    }
                    device_->update_world_vertex_slice(slice.first_vertex, scratch_gpu_verts_);
                }
            }
            trigger_screen_flash(0.0f, 0.0f, 0.0f, 0.30f);
        }
    }

    world_info_.map_name = map_label;

    // Apply deferred Save/Load state when loading a save that required switching maps
    if (!pending_save_state_.empty() &&
        (pending_save_map_.empty() || formats::to_lower_ascii(pending_save_map_) == formats::to_lower_ascii(map_label))) {
        std::string saved = std::move(pending_save_state_);
        pending_save_state_.clear();
        pending_save_map_.clear();
        (void)deserialize_save_state(saved);
    }

    // Load /valve/sound/sentences.txt (HL1 Hazard Course & Campaign voice sentences)
    sentence_queue_.clear();
    sentence_wait_timer_ = 0.0f;
    if (!sentences_loaded_) {
        if (auto sraw = load_asset_bytes("sound/sentences.txt", wad_search_dirs, mem_assets); sraw) {
            std::string sdata(reinterpret_cast<const char*>(sraw->data()), sraw->size());
            std::istringstream sstream(sdata);
            std::string sline;
            while (std::getline(sstream, sline)) {
                if (!sline.empty() && sline.back() == '\r') sline.pop_back();
                const auto comment = sline.find("//");
                if (comment != std::string::npos) sline.resize(comment);
                {
                    std::string cleaned;
                    cleaned.reserve(sline.size());
                    int paren_depth = 0;
                    for (char ch : sline) {
                        if (ch == '(') {
                            ++paren_depth;
                            cleaned.push_back(' ');
                        } else if (ch == ')') {
                            if (paren_depth > 0) --paren_depth;
                            cleaned.push_back(' ');
                        } else if (paren_depth == 0) {
                            cleaned.push_back(ch);
                        }
                    }
                    sline = std::move(cleaned);
                }
                std::istringstream ls(sline);
                std::string key;
                if (!(ls >> key) || key.empty()) continue;
                std::string folder = "vox";
                std::vector<std::string> clips;
                std::string tok;
                while (ls >> tok) {
                    if (tok.empty()) continue;
                    // Normalize slashes
                    for (char& ch : tok) {
                        if (ch == '\\') ch = '/';
                    }
                    const auto slash = tok.rfind('/');
                    if (slash != std::string::npos) {
                        folder = tok.substr(0, slash);
                        tok = tok.substr(slash + 1);
                    }
                    if (tok.empty() || tok[0] == ',') continue;
                    std::string clip_rel = folder + "/" + tok;
                    if (!formats::to_lower_ascii(clip_rel).ends_with(".wav")) {
                        clip_rel += ".wav";
                    }
                    clips.push_back(std::move(clip_rel));
                }
                if (!clips.empty()) {
                    sentences_map_[formats::to_lower_ascii(key)] = std::move(clips);
                }
            }
            sentences_loaded_ = !sentences_map_.empty();
        }
    }

    ambient_voices_.clear();
    shake_timer_ = 0.0f;
    shake_amplitude_ = 0.0f;

    // Preload all ambient_generic WAV files from disk/SAF; only auto-start non-silent looping emitters
    for (const auto& amb : world_sim_.ambient_emitters()) {
        if (!audio_.has_clip(amb.sound_path)) {
            const std::string rel = amb.sound_path.starts_with("sound/")
                                        ? amb.sound_path
                                        : ("sound/" + amb.sound_path);
            if (auto raw = load_asset_bytes(rel, wad_search_dirs, mem_assets); raw) {
                (void)audio_.load_wav_bytes(amb.sound_path, raw.value());
            }
        }
        if (amb.playing && !amb.start_silent && !amb.is_one_shot && audio_.has_clip(amb.sound_path)) {
            audio::SoundPlayDesc desc{};
            desc.clip_name = amb.sound_path;
            desc.position_yup = amb.position_yup;
            desc.spatial = !amb.play_everywhere;
            desc.volume = amb.volume;
            desc.max_distance = amb.max_distance;
            desc.loop = true;
            const u32 h = play_sound_auto(desc);
            if (h != 0u && amb.id > 0) {
                ambient_voices_[amb.id] = h;
            }
        }
    }

    // Preload weapon/item/debris/player/plat/NPC WAV files from disk/SAF if mounted
    static constexpr std::array<const char*, 15> kCombatSounds = {
        "weapons/cbar_miss1.wav", "weapons/cbar_hit1.wav",
        "weapons/pl_gun3.wav", "weapons/357_shot1.wav",
        "weapons/sbarrel1.wav", "weapons/hks1.wav",
        "weapons/reload1.wav", "weapons/ric1.wav",
        "items/smallmedkit1.wav", "items/gunpickup2.wav",
        "items/suitchargeok1.wav", "debris/bustcrate1.wav",
        "debris/bustglass1.wav", "player/pl_pain2.wav",
        "plats/platmove1.wav"
    };
    auto preload_clip = [&](const std::string& clip) {
        if (clip.empty()) return;
        const std::string rel = std::string("sound/") + clip;
        if (auto raw = load_asset_bytes(rel, wad_search_dirs, mem_assets); raw) {
            (void)audio_.load_wav_bytes(clip, raw.value());
        }
    };
    for (const char* clip : kCombatSounds) {
        preload_clip(clip);
    }
    for (const auto& npc : world_sim_.npcs()) {
        preload_clip(npc.sound_use);
        preload_clip(npc.sound_follow);
        preload_clip(npc.sound_attack);
        preload_clip(npc.sound_pain);
        preload_clip(npc.sound_die);
    }

    // Activate map inside ServerBridge DLL if one is loaded
    if (server_bridge_.is_loaded()) {
        std::vector<std::pair<std::string, std::unordered_map<std::string, std::string>>> raw_ents;
        raw_ents.reserve(mesh.entities.size());
        for (const auto& e : mesh.entities) {
            raw_ents.emplace_back(e.classname, e.kv);
        }
        server_bridge_.activate_map(map_label, raw_ents);
    }

    if (!landmark_applied) {
        world_info_.spawn_position = mesh.spawn_position;
        world_info_.spawn_yaw_radians = mesh.spawn_yaw_radians;
    }
    world_info_.vertex_count = static_cast<u32>(mesh.vertices.size());
    world_info_.triangle_count = static_cast<u32>(full_world_indices_.size() / 3u);
    world_info_.texture_count = static_cast<u32>(mesh.textures.size());
    world_info_.batch_count = static_cast<u32>(full_world_batches_.size());
    world_info_.studio_prop_count = static_cast<u32>(animated_studios_.size());
    world_info_.sprite_count = sprite_cnt;
    world_info_.interactive_entity_count = world_sim_.interactive_entity_count();
    world_info_.has_collision = has_collision;
    world_info_.has_pvs = world_pvs_.valid();
    world_info_.has_custom_skybox = custom_sky;
    has_world_ = true;

    // Extract multiplayer & CS 1.6 team spawn points (CT = info_player_start, T = info_player_deathmatch)
    mp_spawn_points_.clear();
    ct_spawns_.clear();
    t_spawns_.clear();
    ct_spawn_cursor_ = 0;
    t_spawn_cursor_ = 0;
    dm_spawn_cursor_ = 0;
    last_dm_spawn_idx_ = -1;
    for (const auto& e : mesh.entities) {
        const bool is_dm = (e.classname == "info_player_deathmatch");
        const bool is_coop = (e.classname == "info_player_coop");
        const bool is_sp = (e.classname == "info_player_start");
        if (!is_dm && !is_coop && !is_sp) continue;
        auto oit = e.kv.find("origin");
        if (oit == e.kv.end()) continue;
        f32 gx = 0.0f, gy = 0.0f, gz = 0.0f;
        if (std::sscanf(oit->second.c_str(), "%f %f %f", &gx, &gy, &gz) != 3) continue;
        f32 angle_deg = 0.0f;
        if (auto ait = e.kv.find("angle"); ait != e.kv.end()) {
            try { angle_deg = std::stof(ait->second); } catch (...) {}
        }
        net::SpawnPoint sp{};
        sp.eye_yup = {gx, gz + 28.0f, -gy};
        sp.yaw = (90.0f - angle_deg) * (math::kPi / 180.0f);
        if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
            sp.team = is_sp ? net::TeamId::Blue : (is_dm ? net::TeamId::Red : net::TeamId::None);
        } else {
            sp.team = net::TeamId::None;
        }
        mp_spawn_points_.push_back(sp);
        if (is_sp) {
            ct_spawns_.push_back({sp.eye_yup, sp.yaw});
        } else if (is_dm) {
            t_spawns_.push_back({sp.eye_yup, sp.yaw});
        }
    }
    // v0.10.2.1 (#32/#34): Clear bots, AI SquadBlackboard, coalition state, scores & kill log on map change
    cs_match_.clear();
    console_.set_cvar("bot_quota", "0");
    if (!is_transition) {
        clear_kill_feed();
        local_cs_kills_ = 0;
        local_cs_deaths_ = 0;
        local_kill_streak_ = 0;
    }
    cs_match_.load_from_bsp_entities(loaded_entities_, mesh);
    if (has_collision) {
        cs_match_.build_nav_graph(collision_);
    }
    if (mod_manifest_.kind == formats::ModKind::CounterStrike && !is_transition) {
        cs_match_.set_deathmatch_mode(false);
        cs_match_.set_bounty_coalition_enabled(false);
        cs_spectating_ = false;
        cs_round_.set_freeze_time(console_.get_float("mp_freezetime", 3.0f));
        cs_round_.set_round_time(console_.get_float("mp_roundtime", 2.5f) * 60.0f);
        cs_round_.set_c4_timer(console_.get_float("mp_c4timer", 45.0f));
        cs_round_.reset();
        if (mod_arsenal_.is_active()) {
            mod_arsenal_.set_money(static_cast<int>(console_.get_float("mp_startmoney", 800.0f)));
        }
        const int quota = static_cast<int>(console_.get_float("bot_quota", 0.0f));
        if (quota > 0) {
            cs_match_.set_bot_difficulty(static_cast<int>(console_.get_float("bot_difficulty", 1.0f)));
            cs_match_.set_bot_quota(quota, cs_player_team_);
        }
        reset_cs_round_spawn(true);
    } else if (is_hl1_campaign_map(world_info_.map_name)) {
        // Never allow multiplayer bots inside Half-Life 1 single-player campaign chapters
        cs_match_.set_deathmatch_mode(false);
        cs_match_.set_bounty_coalition_enabled(false);
        (void)cs_match_.kick_bots("all");
        console_.set_cvar("bot_quota", "0");
    } else {
        // Half-Life 1 Deathmatch: FFA bot mode with HL1 sounds & rotating DM spawnpoints
        // Bounty Coalition is strictly gated to Half-Life 1 (valve) Deathmatch (#32).
        cs_match_.set_deathmatch_mode(true);
        cs_match_.set_bounty_coalition_enabled(mod_manifest_.kind == formats::ModKind::HalfLife);
        const std::string map_l = formats::to_lower_ascii(world_info_.map_name);
        if (!is_transition && map_l != "gsr_testchamber.bsp") {
            weapons_.reset_deathmatch_loadout();
            upload_active_viewmodel();
        }
        if (!t_spawns_.empty()) {
            last_dm_spawn_idx_ = 0;
            dm_spawn_cursor_ = 1u % static_cast<u32>(t_spawns_.size());
        }
        const int quota = static_cast<int>(console_.get_float("bot_quota", 0.0f));
        if (quota > 0) {
            cs_match_.set_bot_difficulty(static_cast<int>(console_.get_float("bot_difficulty", 1.0f)));
            cs_match_.set_bot_quota(quota, cs_player_team_);
            cs_match_.reset_bots_for_new_round(true, false);
        }
    }

    if (net_server_.is_running()) {
        net_server_.set_map_info(world_info_.map_name, world_info_.spawn_position, world_info_.spawn_yaw_radians);
        net_server_.set_spawn_points(mp_spawn_points_);
    }

    core::log_info(
        "Engine",
        "World ready: " + world_info_.map_name +
            " (collision=" + std::string(has_collision ? "Walk/Hull" : "Noclip") +
            ", pvs=" + std::string(world_info_.has_pvs ? "ON" : "N/A") +
            ", skybox=" + std::string(custom_sky ? "TGA" : "Procedural") +
            ", entities=" + std::to_string(world_info_.interactive_entity_count) +
            ", props=" + std::to_string(world_info_.studio_prop_count) +
            ", sprites=" + std::to_string(sprite_cnt) + ")"
    );

    return world_info_;
}

void Engine::update_pvs_if_needed(Vec3 camera_yup) {
    if (!has_world_ || !device_ || !world_pvs_.valid()) {
        return;
    }

    const bool pvs_on = console_.get_bool("r_pvs", true);
    const i32 leaf = pvs_on ? world_pvs_.find_leaf_yup(camera_yup) : 0;

    if (pvs_on == last_pvs_enabled_ && leaf == last_pvs_leaf_) {
        return;
    }
    last_pvs_enabled_ = pvs_on;
    last_pvs_leaf_ = leaf;

    if (!pvs_on || leaf <= 0) {
        device_->update_world_indices(full_world_indices_, full_world_batches_);
        return;
    }

    scratch_pvs_indices_.clear();
    scratch_pvs_bsp_batches_.clear();
    if (!world_pvs_.build_visible_geometry(leaf, scratch_pvs_indices_, scratch_pvs_bsp_batches_)) {
        device_->update_world_indices(full_world_indices_, full_world_batches_);
        return;
    }

    scratch_pvs_gpu_batches_.clear();
    scratch_pvs_gpu_batches_.reserve(scratch_pvs_bsp_batches_.size() + animated_studios_.size() * 2u);
    for (const auto& b : scratch_pvs_bsp_batches_) {
        scratch_pvs_gpu_batches_.push_back(rhi::WorldBatchData{
            b.texture_index, b.first_index, b.index_count, b.is_sky, b.blend_mode, b.alpha, b.center_yup
        });
    }

    // Append animated studio props so they remain visible alongside PVS-culled world
    for (const auto& inst : animated_studios_) {
        for (const auto& sb : inst.batches) {
            const u32 first = static_cast<u32>(scratch_pvs_indices_.size());
            scratch_pvs_indices_.insert(
                scratch_pvs_indices_.end(),
                inst.indices.begin() + sb.first_index,
                inst.indices.begin() + sb.first_index + sb.index_count
            );
            scratch_pvs_gpu_batches_.push_back(rhi::WorldBatchData{sb.texture_index, first, sb.index_count, false});
        }
    }

    // Append static 3D world pickups so PVS never drops them
    for (const auto& pp : static_pickup_props_) {
        for (const auto& sb : pp.batches) {
            const u32 first = static_cast<u32>(scratch_pvs_indices_.size());
            scratch_pvs_indices_.insert(
                scratch_pvs_indices_.end(),
                pp.indices.begin() + sb.first_index,
                pp.indices.begin() + sb.first_index + sb.index_count
            );
            scratch_pvs_gpu_batches_.push_back(rhi::WorldBatchData{sb.texture_index, first, sb.index_count, false});
        }
    }

    device_->update_world_indices(scratch_pvs_indices_, scratch_pvs_gpu_batches_);
}

void Engine::update_animated_studios(f32 time_seconds) {
    if (!has_world_ || !device_ || animated_studios_.empty()) {
        return;
    }

    const auto& npcs = world_sim_.npcs();
    auto find_seq = [](const formats::Mdl10Model& mdl, std::initializer_list<const char*> kws) -> std::optional<u32> {
        // Pass 1: match keyword among sequences that actually have decoded animation data
        for (u32 i = 0; i < static_cast<u32>(mdl.sequences.size()); ++i) {
            if (!mdl.sequences[i].has_anim_data) continue;
            const std::string lower = formats::to_lower_ascii(mdl.sequences[i].name);
            for (const char* kw : kws) {
                if (lower.find(kw) != std::string::npos) return i;
            }
        }
        // Pass 2: fallback to first sequence with valid animation data (never freeze on unloaded seqgroup)
        for (u32 i = 0; i < static_cast<u32>(mdl.sequences.size()); ++i) {
            if (mdl.sequences[i].has_anim_data) return i;
        }
        return std::nullopt;
    };

    for (auto& inst : animated_studios_) {
        u32 seq_idx = 0u;
        f32 pose_time = time_seconds;
        bool npc_dead = false;

        bool npc_visible = true;
        if (inst.npc_id >= 0) {
            for (const auto& npc : npcs) {
                if (npc.id != inst.npc_id) continue;
                npc_visible = npc.visible;
                inst.origin_yup = physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc);
                inst.yaw_radians = npc.yaw_radians;
                npc_dead = !npc.alive;
                pose_time = npc.playing_script ? npc.sequence_time : npc.anim_time;
                if (!inst.model.sequences.empty()) {
                    bool matched_script = false;
                    if (!npc.active_sequence_name.empty()) {
                        const std::string want = formats::to_lower_ascii(npc.active_sequence_name);
                        for (u32 si = 0; si < static_cast<u32>(inst.model.sequences.size()); ++si) {
                            if (!inst.model.sequences[si].has_anim_data) continue;
                            if (formats::to_lower_ascii(inst.model.sequences[si].name) == want) {
                                seq_idx = si;
                                matched_script = true;
                                break;
                            }
                        }
                        if (!matched_script) {
                            for (u32 si = 0; si < static_cast<u32>(inst.model.sequences.size()); ++si) {
                                if (!inst.model.sequences[si].has_anim_data) continue;
                                if (formats::to_lower_ascii(inst.model.sequences[si].name).find(want) != std::string::npos) {
                                    seq_idx = si;
                                    matched_script = true;
                                    break;
                                }
                            }
                        }
                        if (matched_script && npc.playing_script) {
                            const auto& sq = inst.model.sequences[seq_idx];
                            const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1)
                                ? static_cast<f32>(sq.num_frames - 1) / sq.fps
                                : 0.25f;
                            if (dur > 0.0f && npc.sequence_time >= dur) {
                                pose_time = dur;
                                world_sim_.notify_npc_script_finished(npc.id);
                            }
                        }
                    }
                    if (!matched_script) {
                        if (npc.playing_script && npc.sequence_time >= 1.5f) {
                            world_sim_.notify_npc_script_finished(npc.id);
                        }
                        if (npc.state == world::NpcState::Dead || !npc.alive) {
                            seq_idx = find_seq(inst.model, {"die", "death", "dead"}).value_or(0u);
                            const auto& sq = inst.model.sequences[seq_idx];
                            const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1)
                                ? static_cast<f32>(sq.num_frames - 1) / sq.fps
                                : 0.0f;
                            pose_time = std::min(npc.anim_time, dur);
                        } else if (npc.state == world::NpcState::Attack) {
                            seq_idx = find_seq(inst.model, {"attack", "shoot", "bite", "jump", "claw", "zap"}).value_or(0u);
                        } else if (npc.state == world::NpcState::Chase) {
                            seq_idx = find_seq(inst.model, {"run", "walk", "scurry"}).value_or(0u);
                        } else if (npc.moving) {
                            seq_idx = find_seq(inst.model, {"walk", "run", "scurry", "limp"}).value_or(0u);
                        } else {
                            seq_idx = find_seq(inst.model, {"idle", "stand"}).value_or(0u);
                        }
                    }
                }
                break;
            }
        }
        if (!npc_visible) {
            if (!inst.model.sequences.empty()) {
                scratch_gpu_verts_.resize(inst.model.vertices.size());
            } else {
                scratch_gpu_verts_.resize(inst.fallback_local_verts.size());
            }
            for (auto& gv : scratch_gpu_verts_) {
                gv.pos[0] = 0.0f; gv.pos[1] = -99999.0f; gv.pos[2] = 0.0f;
            }
            device_->update_world_vertex_slice(inst.vertex_offset, scratch_gpu_verts_);
            continue;
        }

        const f32 cy = std::cos(inst.yaw_radians);
        const f32 sy = std::sin(inst.yaw_radians);

        if (!inst.model.sequences.empty()) {
            if (!npc_dead && seq_idx < inst.model.sequences.size()) {
                const auto& sq = inst.model.sequences[seq_idx];
                const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1) ? static_cast<f32>(sq.num_frames) / sq.fps : 0.0f;
                if (dur > 1e-3f) pose_time = std::fmod(std::max(0.0f, pose_time), dur);
            }
            formats::evaluate_mdl10_pose(inst.model, seq_idx, pose_time, scratch_pose_verts_);
            scratch_gpu_verts_.resize(scratch_pose_verts_.size());
            for (std::size_t i = 0; i < scratch_pose_verts_.size(); ++i) {
                const auto& v = scratch_pose_verts_[i];
                scratch_gpu_verts_[i] = rhi::WorldVertexData{
                    {v.pos[0] * cy + v.pos[2] * sy + inst.origin_yup.x,
                     v.pos[1] + inst.origin_yup.y,
                     -v.pos[0] * sy + v.pos[2] * cy + inst.origin_yup.z},
                    {v.normal[0] * cy + v.normal[2] * sy,
                     v.normal[1],
                     -v.normal[0] * sy + v.normal[2] * cy},
                    {v.uv[0], v.uv[1]},
                    {0.0f, 0.0f},
                    5.0f
                };
            }
            device_->update_world_vertex_slice(inst.vertex_offset, scratch_gpu_verts_);
        } else if (!inst.fallback_local_verts.empty()) {
            scratch_gpu_verts_.resize(inst.fallback_local_verts.size());
            const f32 scale_y = npc_dead ? 0.18f : 1.0f;
            for (std::size_t i = 0; i < inst.fallback_local_verts.size(); ++i) {
                const auto& v = inst.fallback_local_verts[i];
                scratch_gpu_verts_[i] = rhi::WorldVertexData{
                    {v.pos[0] * cy + v.pos[2] * sy + inst.origin_yup.x,
                     v.pos[1] * scale_y + inst.origin_yup.y,
                     -v.pos[0] * sy + v.pos[2] * cy + inst.origin_yup.z},
                    {v.normal[0] * cy + v.normal[2] * sy,
                     v.normal[1],
                     -v.normal[0] * sy + v.normal[2] * cy},
                    {v.uv[0], v.uv[1]},
                    {0.0f, 0.0f},
                    5.0f
                };
            }
            device_->update_world_vertex_slice(inst.vertex_offset, scratch_gpu_verts_);
        }
    }
}

void Engine::toggle_flashlight() {
    if (player_dead_) return;
    if (!flashlight_on_ && flashlight_battery_ <= 1.0f) {
        flashlight_on_ = false;
        return;
    }
    flashlight_on_ = !flashlight_on_;
    const std::string sfx = audio_.has_clip("items/flashlight1.wav")
        ? "items/flashlight1.wav"
        : "buttons/button9.wav";
    play_sound_auto({sfx, {}, false, 0.65f, flashlight_on_ ? 1.05f : 0.92f});
}

void Engine::refresh_mod_from_assets() {
    std::vector<std::string> v_mdls;
    std::vector<std::string> weapon_txts;
    std::vector<std::string> wavs;
    std::error_code ec;

    auto scan_dir = [&](const std::filesystem::path& root) {
        if (root.empty() || !std::filesystem::is_directory(root, ec) || ec) return;
        const auto models_dir = root / "models";
        if (std::filesystem::is_directory(models_dir, ec) && !ec) {
            for (const auto& e : std::filesystem::directory_iterator(models_dir, ec)) {
                if (ec || !e.is_regular_file(ec)) continue;
                const std::string fn = formats::to_lower_ascii(e.path().filename().string());
                if (fn.rfind("v_", 0) == 0 && fn.size() > 6 && fn.substr(fn.size() - 4) == ".mdl") {
                    v_mdls.push_back("models/" + fn);
                }
            }
        }
        const auto spr_dir = root / "sprites";
        if (std::filesystem::is_directory(spr_dir, ec) && !ec) {
            for (const auto& e : std::filesystem::directory_iterator(spr_dir, ec)) {
                if (ec || !e.is_regular_file(ec)) continue;
                const std::string fn = formats::to_lower_ascii(e.path().filename().string());
                if (fn.rfind("weapon_", 0) == 0 && fn.size() > 11 && fn.substr(fn.size() - 4) == ".txt") {
                    weapon_txts.push_back(fn.substr(0, fn.size() - 4));
                }
            }
        }
        const auto snd_dir = root / "sound" / "weapons";
        if (std::filesystem::is_directory(snd_dir, ec) && !ec) {
            for (const auto& e : std::filesystem::directory_iterator(snd_dir, ec)) {
                if (ec || !e.is_regular_file(ec)) continue;
                const std::string fn = formats::to_lower_ascii(e.path().filename().string());
                if (fn.size() > 4 && fn.substr(fn.size() - 4) == ".wav") {
                    wavs.push_back("weapons/" + fn);
                }
            }
        }
    };
    scan_dir(game_folder_path_);

    // Also inspect Android SAF in-memory registered assets (including liblist.gam!)
    {
        std::scoped_lock lock(asset_mutex_);
        auto lit = registered_assets_.find("liblist.gam");
        if (lit != registered_assets_.end() && !lit->second.empty()) {
            const std::string_view ltxt(reinterpret_cast<const char*>(lit->second.data()), lit->second.size());
            mod_manifest_ = formats::parse_liblist_gam(ltxt, game_dir_.empty() ? "valve" : game_dir_);
            mod_manifest_.mod_root = game_folder_path_;
        }
        for (const auto& [k, bytes] : registered_assets_) {
            (void)bytes;
            if (k.rfind("models/v_", 0) == 0 && k.size() > 13 && k.substr(k.size() - 4) == ".mdl") {
                v_mdls.push_back(k);
            } else if (k.rfind("sprites/weapon_", 0) == 0 && k.size() > 19 && k.substr(k.size() - 4) == ".txt") {
                weapon_txts.push_back(k.substr(8, k.size() - 12));
            } else if (k.rfind("sound/weapons/", 0) == 0 && k.size() > 18 && k.substr(k.size() - 4) == ".wav") {
                wavs.push_back(k.substr(6));
            }
        }
    }

    // If CS viewmodels are present even without liblist.gam, auto-detect Counter-Strike!
    if (mod_manifest_.kind == formats::ModKind::HalfLife) {
        for (const auto& vm : v_mdls) {
            if (vm == "models/v_ak47.mdl" || vm == "models/v_m4a1.mdl" || vm == "models/v_awp.mdl" || vm == "models/v_deagle.mdl") {
                mod_manifest_.kind = formats::ModKind::CounterStrike;
                mod_manifest_.game_title = "Counter-Strike";
                mod_manifest_.mod_dir_name = "cstrike";
                break;
            }
        }
    }

    audio_.clear_external_clips();
    sentences_loaded_ = false;
    sentences_map_.clear();
    world_mdl_cache_.clear();
    {
        std::scoped_lock lock(asset_mutex_);
        missing_sound_cache_.clear();
        remote_player_mdl_dirty_ = true;
    }

    // Auto-execute mounted mod config files (server.cfg, game.cfg, listenserver.cfg)
    for (const char* cfg_name : {"server.cfg", "game.cfg", "listenserver.cfg"}) {
        if (auto cfg_bytes = read_ui_asset_bytes(cfg_name); !cfg_bytes.empty()) {
            const std::string_view cfg_txt(reinterpret_cast<const char*>(cfg_bytes.data()), cfg_bytes.size());
            (void)console_.execute_config(cfg_txt);
        }
    }

    if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
        auto catalog = world::discover_mod_weapons(world::ModProfile::CounterStrike, v_mdls, weapon_txts, wavs);
        mod_arsenal_.configure(world::ModProfile::CounterStrike, std::move(catalog));
        mod_arsenal_.reset_loadout(cs_player_team_);
        mod_arsenal_.set_money(static_cast<int>(console_.get_float("mp_startmoney", 800.0f)));
        hud_suit_ = 0;
        suit_f_ = 0.0f;
        cs_has_helmet_ = false;
        cs_has_defuse_kit_ = false;
        cs_round_.set_freeze_time(console_.get_float("mp_freezetime", 3.0f));
        cs_round_.set_round_time(console_.get_float("mp_roundtime", 2.5f) * 60.0f);
        cs_round_.set_c4_timer(console_.get_float("mp_c4timer", 45.0f));
        cs_round_.reset();
    } else if (mod_manifest_.kind != formats::ModKind::HalfLife && (!v_mdls.empty() || !weapon_txts.empty())) {
        auto catalog = world::discover_mod_weapons(world::ModProfile::GenericGoldSrc, v_mdls, weapon_txts, wavs);
        mod_arsenal_.configure(world::ModProfile::GenericGoldSrc, std::move(catalog));
        mod_arsenal_.reset_loadout(cs_player_team_);
    } else {
        mod_arsenal_.configure(world::ModProfile::HalfLife, {});
    }
    uploaded_vm_path_.clear();
    uploaded_vm_weapon_ = world::WeaponId::Count;
    upload_active_viewmodel();
    load_original_ui_resources();
}

std::optional<std::vector<u8>> Engine::read_registered_asset(std::string_view rel_path) {
    const std::string key = normalize_rel_key(rel_path);
    if (key.empty()) return std::nullopt;
    {
        std::scoped_lock lock(asset_mutex_);
        if (const auto it = registered_assets_.find(key); it != registered_assets_.end()) {
            return it->second;
        }
    }
    std::error_code ec;
    for (const auto& dir : active_asset_dirs_) {
        const auto candidate = dir / key;
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
            auto r = read_host_file(candidate);
            if (r) return r.value();
        }
    }
    return std::nullopt;
}

std::vector<u8> Engine::read_ui_asset_bytes(std::string_view rel_path) {
    std::string norm;
    norm.reserve(rel_path.size());
    for (char c : rel_path) {
        if (c == '\\') norm.push_back('/');
        else norm.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    while (!norm.empty() && norm.front() == '/') norm.erase(norm.begin());

    // 1. Check Android SAF / in-memory registered assets first
    {
        std::scoped_lock lock(asset_mutex_);
        if (auto it = registered_assets_.find(norm); it != registered_assets_.end() && !it->second.empty()) {
            return it->second;
        }
    }

    // 2. Check active mod folder, then sibling /valve/ fallback
    std::vector<std::filesystem::path> dirs;
    if (!game_folder_path_.empty()) {
        dirs.push_back(game_folder_path_);
        const auto parent = game_folder_path_.parent_path();
        if (!parent.empty()) {
            const auto valve_dir = parent / "valve";
            if (valve_dir != game_folder_path_) dirs.push_back(valve_dir);
        }
    }
    for (const auto& d : active_asset_dirs_) {
        if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) {
            dirs.push_back(d);
        }
    }

    std::error_code ec;
    for (const auto& root : dirs) {
        if (root.empty() || !std::filesystem::is_directory(root, ec) || ec) continue;
        // Direct case-exact lookup first
        std::filesystem::path cand = root / std::filesystem::path(rel_path);
        if (!std::filesystem::is_regular_file(cand, ec) || ec) {
            cand = root / std::filesystem::path(norm);
        }
        if (!std::filesystem::is_regular_file(cand, ec) || ec) {
            // Case-insensitive segment walk for Linux filesystems with mixed-case Valve assets (e.g., ClientScheme.res, GameMenu.res, UI/)
            std::filesystem::path cur = root;
            bool ok = true;
            std::size_t pos = 0;
            while (pos < norm.size()) {
                std::size_t slash = norm.find('/', pos);
                std::string seg = (slash == std::string::npos) ? norm.substr(pos) : norm.substr(pos, slash - pos);
                pos = (slash == std::string::npos) ? norm.size() : (slash + 1u);
                if (seg.empty()) continue;
                bool matched = false;
                if (std::filesystem::is_directory(cur, ec) && !ec) {
                    for (const auto& ent : std::filesystem::directory_iterator(cur, ec)) {
                        if (ec) break;
                        if (formats::to_lower_ascii(ent.path().filename().string()) == seg) {
                            cur = ent.path();
                            matched = true;
                            break;
                        }
                    }
                }
                if (!matched) { ok = false; break; }
            }
            if (ok && std::filesystem::is_regular_file(cur, ec) && !ec) {
                cand = cur;
            }
        }
        if (std::filesystem::is_regular_file(cand, ec) && !ec) {
            std::ifstream f(cand, std::ios::binary);
            if (f) {
                f.seekg(0, std::ios::end);
                const auto sz = f.tellg();
                if (sz > 0 && sz <= 16 * 1024 * 1024) {
                    std::vector<u8> buf(static_cast<std::size_t>(sz));
                    f.seekg(0, std::ios::beg);
                    if (f.read(reinterpret_cast<char*>(buf.data()), sz)) {
                        return buf;
                    }
                }
            }
        }
    }
    return {};
}

namespace {

std::string normalize_sound_clip_path(std::string_view clip_path) {
    std::string norm;
    norm.reserve(clip_path.size());
    for (char c : clip_path) {
        if (c == '\\') norm.push_back('/');
        else norm.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    while (!norm.empty() && (norm.front() == '/' || norm.front() == '*' || norm.front() == '!' || norm.front() == '#')) {
        norm.erase(norm.begin());
    }
    if (norm.rfind("sound/", 0u) == 0u) {
        norm.erase(0u, 6u);
    }
    return norm;
}

} // namespace

bool Engine::ensure_sound_loaded(std::string_view clip_path) {
    const std::string norm = normalize_sound_clip_path(clip_path);
    if (norm.empty()) {
        return false;
    }
    if (audio_.has_clip(norm)) {
        return true;
    }
    {
        std::scoped_lock lock(asset_mutex_);
        if (missing_sound_cache_.count(norm) > 0u) {
            return false;
        }
    }

    std::vector<std::string> candidates;
    candidates.reserve(6u);
    candidates.push_back(norm);

    // Smart CS 1.6 / GoldSrc mod filename fallbacks when exact WAV variant is absent
    auto push_unique = [&](std::string cand) {
        if (!cand.empty() && std::find(candidates.begin(), candidates.end(), cand) == candidates.end()) {
            candidates.push_back(std::move(cand));
        }
    };
    if (norm == "weapons/usp_unsil-1.wav") {
        push_unique("weapons/usp1.wav");
        push_unique("weapons/usp_unsil-2.wav");
        push_unique("weapons/usp2.wav");
    } else if (norm == "weapons/m4a1_unsil-1.wav") {
        push_unique("weapons/m4a1-1.wav");
        push_unique("weapons/m4a1_unsil-2.wav");
        push_unique("weapons/m4a1-2.wav");
    } else if (const auto pos = norm.find("_unsil-1.wav"); pos != std::string::npos) {
        const std::string prefix = norm.substr(0u, pos);
        push_unique(prefix + "-1.wav");
        push_unique(prefix + "1.wav");
        push_unique(prefix + "_unsil-2.wav");
    }

    if (norm.size() > 6u && norm.compare(norm.size() - 6u, 6u, "-1.wav") == 0) {
        const std::string stem = norm.substr(0u, norm.size() - 6u);
        push_unique(stem + "-2.wav");
        push_unique(stem + "1.wav");
        push_unique(stem + "2.wav");
    } else if (norm.size() > 6u && norm.compare(norm.size() - 6u, 6u, "-2.wav") == 0) {
        const std::string stem = norm.substr(0u, norm.size() - 6u);
        push_unique(stem + "-1.wav");
        push_unique(stem + "1.wav");
    } else if (norm.size() > 5u && norm.compare(norm.size() - 5u, 5u, "1.wav") == 0) {
        const std::string stem = norm.substr(0u, norm.size() - 5u);
        push_unique(stem + "-1.wav");
        push_unique(stem + "2.wav");
    }

    for (const std::string& cand : candidates) {
        std::vector<u8> bytes = read_ui_asset_bytes("sound/" + cand);
        if (bytes.empty()) {
            if (auto vb = vfs_.read_file("sound/" + cand); vb && !vb.value().empty()) {
                bytes = std::move(vb.value());
            }
        }
        if (!bytes.empty() && audio_.load_wav_bytes(norm, bytes)) {
            return true;
        }
    }

    {
        std::scoped_lock lock(asset_mutex_);
        missing_sound_cache_.insert(norm);
    }
    return false;
}

u32 Engine::play_sound_auto(const audio::PlayDesc& desc) {
    const std::string norm = normalize_sound_clip_path(desc.clip_name);
    if (norm.empty()) {
        return 0u;
    }
    (void)ensure_sound_loaded(norm);
    audio::PlayDesc resolved = desc;
    resolved.clip_name = norm;
    return audio_.play(resolved);
}

void Engine::set_main_menu_state(ui::MainMenuState menu) {
    main_menu_state_ = std::move(menu);
    if (main_menu_state_.visible) {
        stop_weapon_loop_sounds(false);
    }
}

void Engine::toggle_console_overlay() {
    console_overlay_open_ = !console_overlay_open_;
    if (console_overlay_open_) {
        stop_weapon_loop_sounds(false);
    }
}

void Engine::stop_weapon_loop_sounds(bool play_egon_off_sfx) {
    if (gauss_charge_voice_ != 0u) {
        audio_.stop_voice(gauss_charge_voice_);
        gauss_charge_voice_ = 0u;
    }
    if (egon_beam_voice_ != 0u) {
        audio_.stop_voice(egon_beam_voice_);
        egon_beam_voice_ = 0u;
        if (play_egon_off_sfx && ensure_sound_loaded("weapons/egon_off1.wav")) {
            audio::PlayDesc off_desc{};
            off_desc.clip_name = "weapons/egon_off1.wav";
            off_desc.spatial = false;
            off_desc.volume = 0.72f;
            off_desc.pitch = 1.0f;
            off_desc.loop = false;
            (void)play_sound_auto(off_desc);
        }
    }
}

void Engine::update_weapon_loop_sounds() {
    const bool allow_hl_loops = has_world_ && !mod_arsenal_.is_active() && !player_dead_ &&
                                !main_menu_state_.visible && !console_overlay_open_;
    const bool want_gauss = allow_hl_loops &&
                            weapons_.active_weapon() == world::WeaponId::Gauss &&
                            weapons_.is_gauss_charging();
    const bool want_egon = allow_hl_loops &&
                           weapons_.active_weapon() == world::WeaponId::Egon &&
                           weapons_.is_egon_firing();

    if (want_gauss) {
        const f32 pitch = 1.0f + std::clamp(weapons_.gauss_charge(), 0.0f, 1.0f) * 1.45f;
        if (gauss_charge_voice_ == 0u || !audio_.is_voice_active(gauss_charge_voice_)) {
            std::string clip;
            if (ensure_sound_loaded("weapons/gauss_spin.wav")) {
                clip = "weapons/gauss_spin.wav";
            } else if (ensure_sound_loaded("ambience/pulsemachine.wav")) {
                clip = "ambience/pulsemachine.wav";
            } else {
                clip = "ambience/labdrone1.wav";
            }
            audio::PlayDesc desc{};
            desc.clip_name = std::move(clip);
            desc.spatial = false;
            desc.volume = 0.72f;
            desc.pitch = pitch;
            desc.loop = true;
            gauss_charge_voice_ = play_sound_auto(desc);
        } else {
            audio_.set_voice_pitch(gauss_charge_voice_, pitch);
        }
    } else if (gauss_charge_voice_ != 0u) {
        audio_.stop_voice(gauss_charge_voice_);
        gauss_charge_voice_ = 0u;
    }

    if (want_egon) {
        if (egon_beam_voice_ == 0u || !audio_.is_voice_active(egon_beam_voice_)) {
            if (egon_beam_voice_ == 0u && ensure_sound_loaded("weapons/egon_windup2.wav")) {
                audio::PlayDesc windup{};
                windup.clip_name = "weapons/egon_windup2.wav";
                windup.spatial = false;
                windup.volume = 0.78f;
                windup.pitch = 1.0f;
                windup.loop = false;
                (void)play_sound_auto(windup);
            }
            const bool has_egon_run = ensure_sound_loaded("weapons/egon_run3.wav");
            audio::PlayDesc desc{};
            desc.clip_name = has_egon_run ? "weapons/egon_run3.wav" : "ambience/labdrone1.wav";
            desc.spatial = false;
            desc.volume = 0.80f;
            desc.pitch = has_egon_run ? 1.0f : 1.80f;
            desc.loop = true;
            egon_beam_voice_ = play_sound_auto(desc);
        }
    } else if (egon_beam_voice_ != 0u) {
        audio_.stop_voice(egon_beam_voice_);
        egon_beam_voice_ = 0u;
        if (allow_hl_loops && weapons_.active_weapon() == world::WeaponId::Egon &&
            ensure_sound_loaded("weapons/egon_off1.wav")) {
            audio::PlayDesc off_desc{};
            off_desc.clip_name = "weapons/egon_off1.wav";
            off_desc.spatial = false;
            off_desc.volume = 0.72f;
            off_desc.pitch = 1.0f;
            off_desc.loop = false;
            (void)play_sound_auto(off_desc);
        }
    }
}

void Engine::play_ui_sound(bool click) {
    if (click) {
        if (ensure_sound_loaded("ui/buttonclick.wav")) {
            play_sound_auto({"ui/buttonclick.wav", {}, false, 0.72f, 1.0f});
        } else if (ensure_sound_loaded("buttons/button9.wav")) {
            play_sound_auto({"buttons/button9.wav", {}, false, 0.55f, 1.0f});
        }
    } else {
        if (ensure_sound_loaded("ui/buttonrollover.wav")) {
            play_sound_auto({"ui/buttonrollover.wav", {}, false, 0.55f, 1.0f});
        }
    }
}

void Engine::load_original_ui_resources() {
    const bool is_cs = (mod_manifest_.kind == formats::ModKind::CounterStrike);

    // 1. VGUI2 Color Scheme (resource/ClientScheme.res -> resource/TrackerScheme.res)
    vgui_scheme_ = formats::default_vgui_scheme(is_cs);
    if (auto bytes = read_ui_asset_bytes("resource/ClientScheme.res"); !bytes.empty()) {
        const std::string_view txt(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        vgui_scheme_ = formats::parse_client_scheme_res(txt, is_cs);
    } else if (auto tbytes = read_ui_asset_bytes("resource/TrackerScheme.res"); !tbytes.empty()) {
        const std::string_view txt(reinterpret_cast<const char*>(tbytes.data()), tbytes.size());
        vgui_scheme_ = formats::parse_client_scheme_res(txt, is_cs);
    }
    hud_.set_vgui_scheme(vgui_scheme_);

    // 2. Original Main Menu definition (resource/GameMenu.res)
    game_menu_entries_.clear();
    if (auto bytes = read_ui_asset_bytes("resource/GameMenu.res"); !bytes.empty()) {
        const std::string_view txt(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        game_menu_entries_ = formats::parse_game_menu_res(txt);
    }
    if (game_menu_entries_.empty()) {
        game_menu_entries_ = formats::default_game_menu_entries(is_cs);
    }

    // 3. Original Main Menu Background (resource/BackgroundLayout.txt + stitched 800_*_loading.tga)
    bool bg_loaded = false;
    if (device_) {
        if (auto layout_bytes = read_ui_asset_bytes("resource/BackgroundLayout.txt"); !layout_bytes.empty()) {
            const std::string_view ltxt(reinterpret_cast<const char*>(layout_bytes.data()), layout_bytes.size());
            const auto tiles = formats::parse_background_layout(ltxt);
            if (!tiles.empty()) {
                auto stitched = formats::stitch_background_tiles(tiles, [&](std::string_view p) {
                    return read_ui_asset_bytes(p);
                });
                if (stitched.ok() && stitched.value().width > 0 && stitched.value().height > 0) {
                    const auto& img = stitched.value();
                    if (device_->upload_ui_texture(rhi::UiTextureSlot::Background,
                                                   rhi::WorldTextureData{img.width, img.height, img.rgba8}).ok()) {
                        bg_loaded = true;
                    }
                }
            }
        }
    }
    hud_.set_has_background_texture(bg_loaded);

    // 4. Original GoldSrc HUD Sprite Atlas (sprites/hud.txt + 640hud*.spr + radar640.spr)
    hud_.set_hud_sprite_entries({});
    if (device_) {
        if (auto hud_bytes = read_ui_asset_bytes("sprites/hud.txt"); !hud_bytes.empty()) {
            const std::string_view htxt(reinterpret_cast<const char*>(hud_bytes.data()), hud_bytes.size());
            const auto defs = formats::parse_hud_sprite_defs(htxt);
            if (!defs.empty()) {
                auto atlas = formats::build_hud_sprite_atlas(defs, [&](std::string_view p) {
                    return read_ui_asset_bytes(p);
                });
                if (atlas.ok() && atlas.value().width > 0 && atlas.value().height > 0) {
                    auto& a = atlas.value();
                    if (device_->upload_ui_texture(rhi::UiTextureSlot::HudSprites,
                                                   rhi::WorldTextureData{a.width, a.height, a.rgba8}).ok()) {
                        hud_.set_hud_sprite_entries(std::move(a.entries));
                    }
                }
            }
        }
    }

    // 5. Authentic UI Sounds (sound/UI/buttonrollover.wav & buttonclick.wav)
    for (const char* sfx : {"sound/ui/buttonrollover.wav", "sound/ui/buttonclick.wav", "sound/ui/buttonclickrelease.wav"}) {
        if (auto wav = read_ui_asset_bytes(sfx); !wav.empty()) {
            const std::string clip_name = std::string(sfx).substr(6); // strip "sound/"
            (void)audio_.load_wav_bytes(clip_name, wav);
        }
    }
    uploaded_preview_path_.clear();
    hud_.set_has_preview_texture(false);
}

void Engine::update_buy_preview_texture(std::string_view weapon_classname) {
    if (!device_) return;
    std::string short_name(weapon_classname);
    if (short_name.rfind("weapon_", 0) == 0) short_name = short_name.substr(7);
    const std::string path = "gfx/vgui/" + short_name + ".tga";
    if (path == uploaded_preview_path_) return;
    uploaded_preview_path_ = path;
    if (auto bytes = read_ui_asset_bytes(path); !bytes.empty()) {
        if (auto tga = formats::decode_tga(bytes); tga.ok() && tga.value().width > 0 && tga.value().height > 0) {
            const auto& img = tga.value();
            if (device_->upload_ui_texture(rhi::UiTextureSlot::Preview,
                                           rhi::WorldTextureData{img.width, img.height, img.rgba8}).ok()) {
                hud_.set_has_preview_texture(true);
                return;
            }
        }
    }
    hud_.set_has_preview_texture(false);
}

namespace {
int cs_weapon_buy_category(const world::DynamicWeaponDef& d) noexcept {
    if (d.hud_slot == 2) return 1; // Pistols
    if (d.classname == "weapon_m3" || d.classname == "weapon_xm1014") return 2; // Shotguns
    if (d.classname == "weapon_mp5navy" || d.classname == "weapon_tmp" ||
        d.classname == "weapon_mac10" || d.classname == "weapon_p90" ||
        d.classname == "weapon_ump45") return 3; // SMG
    if (d.classname == "weapon_m249") return 5; // Machine Guns
    if (d.classname == "weapon_shield") return 8; // CT Tactical Shield (Equipment)
    if (d.hud_slot == 1) return 4; // Rifles
    return 8; // Equipment / Grenades
}
} // namespace

void Engine::toggle_buy_menu() noexcept {
    if (!mod_arsenal_.is_active() || mod_arsenal_.profile() != world::ModProfile::CounterStrike) {
        buy_menu_open_ = false;
        return;
    }
    team_menu_open_ = false;
    if (!buy_menu_open_) {
        std::string reason;
        if (!can_buy_now(reason)) {
            console_.print(reason);
            return;
        }
    }
    buy_menu_open_ = !buy_menu_open_;
    buy_menu_category_ = 0;
    buy_menu_selected_ = 0;
}

void Engine::buy_menu_move(int delta) noexcept {
    if (!buy_menu_open_) return;
    int n = 9;
    if (buy_menu_category_ >= 1 && buy_menu_category_ <= 5) {
        const auto all = mod_arsenal_.buy_catalog(cs_player_team_);
        int count = 0;
        for (const auto* d : all) {
            if (cs_weapon_buy_category(*d) == buy_menu_category_) ++count;
        }
        n = std::max(1, count + 1); // +1 for 0. Back
    } else if (buy_menu_category_ == 8) {
        n = (cs_player_team_ == 2) ? 8 : 6; // CT: 7 items + Back; T: 5 items + Back
    }
    buy_menu_selected_ = (buy_menu_selected_ + delta + n) % n;
}

bool Engine::can_buy_now(std::string& out_reason) const {
    if (mod_manifest_.kind != formats::ModKind::CounterStrike) return true;
    if (player_dead_) {
        out_reason = "You cannot buy while dead.";
        return false;
    }
    if (!console_.get_bool("mp_buyanywhere", false) && !cs_match_.buy_zones().empty()) {
        if (!cs_match_.is_in_buyzone(player_.origin_goldsrc(), cs_player_team_)) {
            out_reason = "You are not in a buy zone!";
            return false;
        }
    }
    const f32 buytime_s = std::max(0.0f, console_.get_float("mp_buytime", 1.5f) * 60.0f);
    if (buytime_s > 0.0f && cs_round_elapsed_s_ > buytime_s) {
        out_reason = std::to_string(static_cast<int>(std::round(buytime_s))) + " seconds have passed. You can't buy anything now!";
        return false;
    }
    return true;
}

bool Engine::buy_menu_select_number(int num) {
    if (!buy_menu_open_) return false;
    if (num != 0) {
        std::string reason;
        if (!can_buy_now(reason)) {
            buy_menu_open_ = false;
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            console_.print(reason);
            return false;
        }
    }
    if (num == 0) {
        if (buy_menu_category_ != 0) {
            buy_menu_category_ = 0;
            buy_menu_selected_ = 0;
            play_ui_sound(true);
        } else {
            buy_menu_open_ = false;
        }
        return true;
    }

    if (buy_menu_category_ == 0) {
        if (num >= 1 && num <= 5) {
            buy_menu_category_ = num;
            buy_menu_selected_ = 0;
            play_ui_sound(true);
            return true;
        }
        if (num == 6 || num == 7) {
            // Primary (6 -> slot 1) or Secondary (7 -> slot 2) Ammo refill ($60)
            const int cost = 60;
            const u8 slot = (num == 6) ? 1u : 2u;
            if (mod_arsenal_.money() >= cost && mod_arsenal_.refill_slot_ammo(slot)) {
                mod_arsenal_.set_money(mod_arsenal_.money() - cost);
                play_sound_auto({"items/9mmclip1.wav", {}, false, 0.70f, 1.0f});
                return true;
            }
            play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            return false;
        }
        if (num == 8) {
            buy_menu_category_ = 8;
            buy_menu_selected_ = 0;
            play_ui_sound(true);
            return true;
        }
        return false;
    }

    if (buy_menu_category_ == 8) {
        // Equipment: 1=Kevlar ($650), 2=Kevlar+Helmet ($1000 / $350 upgrade), 3=Flashbang ($200), 4=HE ($300), 5=Smoke ($300), 6=Defuse Kit ($200)
        if (num == 1 && hud_suit_ < 100 && mod_arsenal_.money() >= 650) {
            mod_arsenal_.set_money(mod_arsenal_.money() - 650);
            hud_suit_ = 100;
            suit_f_ = 100.0f;
            last_bought_vest_ = true;
            buy_menu_open_ = false;
            play_sound_auto({"items/ammopickup2.wav", {}, false, 0.72f, 1.0f});
            return true;
        }
        if (num == 2 && (!cs_has_helmet_ || hud_suit_ < 100)) {
            const int cost = (hud_suit_ >= 100 && !cs_has_helmet_) ? 350 : 1000;
            if (mod_arsenal_.money() >= cost) {
                mod_arsenal_.set_money(mod_arsenal_.money() - cost);
                hud_suit_ = 100;
                suit_f_ = 100.0f;
                cs_has_helmet_ = true;
                last_bought_helmet_ = true;
                buy_menu_open_ = false;
                play_sound_auto({"items/ammopickup2.wav", {}, false, 0.72f, 1.0f});
                return true;
            }
        }
        if (num == 3) return mod_arsenal_.buy_weapon("weapon_flashbang", cs_player_team_) && ((buy_menu_open_ = false), upload_active_viewmodel(), true);
        if (num == 4) return mod_arsenal_.buy_weapon("weapon_hegrenade", cs_player_team_) && ((buy_menu_open_ = false), upload_active_viewmodel(), true);
        if (num == 5) return mod_arsenal_.buy_weapon("weapon_smokegrenade", cs_player_team_) && ((buy_menu_open_ = false), upload_active_viewmodel(), true);
        if (num == 6 && cs_player_team_ == 2 && !cs_has_defuse_kit_ && mod_arsenal_.money() >= 200) {
            mod_arsenal_.set_money(mod_arsenal_.money() - 200);
            cs_has_defuse_kit_ = true;
            last_bought_defuser_ = true;
            buy_menu_open_ = false;
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
            return true;
        }
        if (num == 7 && cs_player_team_ == 2 && mod_arsenal_.buy_weapon("weapon_shield", cs_player_team_)) {
            last_bought_primary_ = "weapon_shield";
            buy_menu_open_ = false;
            buy_menu_category_ = 0;
            upload_active_viewmodel();
            play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
            return true;
        }
        play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
        return false;
    }

    // Categories 1..5: pick Nth weapon in that category
    const auto all = mod_arsenal_.buy_catalog(cs_player_team_);
    int idx = 0;
    for (const auto* d : all) {
        if (cs_weapon_buy_category(*d) != buy_menu_category_) continue;
        ++idx;
        if (idx == num) {
            const bool ok = mod_arsenal_.buy_weapon(d->classname, cs_player_team_);
            if (ok) {
                if (d->hud_slot == 1u) last_bought_primary_ = d->classname;
                else if (d->hud_slot == 2u) last_bought_secondary_ = d->classname;
                buy_menu_open_ = false;
                buy_menu_category_ = 0;
                upload_active_viewmodel();
                play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
            } else {
                play_sound_auto({"buttons/button10.wav", {}, false, 0.65f, 1.0f});
            }
            return ok;
        }
    }
    return false;
}

bool Engine::buy_menu_confirm() {
    if (!buy_menu_open_) return false;
    if (buy_menu_category_ == 0) {
        if (buy_menu_selected_ == 8) return buy_menu_select_number(0);
        return buy_menu_select_number(buy_menu_selected_ + 1);
    }
    if (buy_menu_category_ == 8) {
        const int eq_count = (cs_player_team_ == 2) ? 7 : 5;
        if (buy_menu_selected_ >= eq_count) return buy_menu_select_number(0);
        return buy_menu_select_number(buy_menu_selected_ + 1);
    }
    const auto all = mod_arsenal_.buy_catalog(cs_player_team_);
    int count = 0;
    for (const auto* d : all) {
        if (cs_weapon_buy_category(*d) == buy_menu_category_) ++count;
    }
    if (buy_menu_selected_ >= count) return buy_menu_select_number(0);
    return buy_menu_select_number(buy_menu_selected_ + 1);
}

void Engine::toggle_team_menu() noexcept {
    if (mod_manifest_.kind != formats::ModKind::CounterStrike) {
        team_menu_open_ = false;
        return;
    }
    buy_menu_open_ = false;
    team_menu_open_ = !team_menu_open_;
    team_menu_selected_ = (cs_player_team_ == 1) ? 0 : 1;
}

void Engine::team_menu_move(int delta) noexcept {
    if (!team_menu_open_) return;
    team_menu_selected_ = (team_menu_selected_ + delta + 4) % 4;
}

void Engine::team_menu_select(int option) {
    const u8 prev_team = cs_player_team_;
    u8 next_team = prev_team;
    bool to_spec = false;
    if (option == 1) {
        next_team = 1;
    } else if (option == 2) {
        next_team = 2;
    } else if (option == 5) {
        next_team = (prev_team == 1) ? 2 : 1;
    } else if (option == 6) {
        to_spec = true;
    } else {
        return;
    }
    team_menu_open_ = false;
    const bool was_spec = cs_spectating_;
    const bool team_changed = (to_spec != was_spec) || (!to_spec && next_team != prev_team);
    cs_spectating_ = to_spec;
    if (!to_spec) {
        cs_player_team_ = next_team;
    }
    if (net_client_.is_connected()) {
        const net::TeamId tid = to_spec
            ? net::TeamId::Spectator
            : ((next_team == 2u) ? net::TeamId::Blue : net::TeamId::Red);
        net_client_.send_team_select(tid);
        if (!to_spec) {
            mod_arsenal_.reset_loadout(cs_player_team_);
            upload_active_viewmodel();
        }
        console_.print(to_spec ? "Joined Spectator." : (next_team == 2u ? "Joined Counter-Terrorists." : "Joined Terrorists."));
        play_ui_sound(true);
        return;
    }
    if (team_changed && has_world_ && !player_dead_) {
        // Authentic CS 1.6: switching teams while alive slays the player & drops carried weapon/C4
        if (cs_match_.player_has_c4()) {
            const Vec3 p_g = player_.origin_goldsrc();
            cs_match_.drop_weapon("weapon_c4", "C4 Explosive", "models/w_c4.mdl", p_g, 0, 1, true, 0.75f, &collision_);
            cs_match_.set_player_has_c4(false);
            (void)mod_arsenal_.remove_weapon("weapon_c4");
        }
        cs_has_helmet_ = false;
        cs_has_defuse_kit_ = false;
        const bool prev_god = god_mode_;
        god_mode_ = false;
        apply_damage(10000.0f, true);
        god_mode_ = prev_god;
        console_.print(to_spec ? "Joined Spectator — you have been slain." : "Switched teams — you will respawn next round.");
        play_ui_sound(true);
        return;
    }
    if (to_spec) {
        play_ui_sound(true);
        return;
    }
    cs_has_helmet_ = false;
    cs_has_defuse_kit_ = false;
    mod_arsenal_.reset_loadout(cs_player_team_);
    upload_active_viewmodel();
    play_ui_sound(true);
}

void Engine::select_weapon(world::WeaponId id) {
    if (mod_arsenal_.is_active()) {
        stop_weapon_loop_sounds(false);
        const u8 slot_num = static_cast<u8>(static_cast<u32>(id) + 1u);
        if (slot_num >= 1u && slot_num <= 5u) {
            (void)mod_arsenal_.select_slot(slot_num);
        }
        upload_active_viewmodel();
        return;
    }
    const world::WeaponId prev = weapons_.active_weapon();
    weapons_.select_weapon(id);
    if (weapons_.active_weapon() != prev) {
        stop_weapon_loop_sounds(false);
    }
    upload_active_viewmodel();
}

void Engine::select_weapon_slot(u8 slot_num) {
    if (slot_num < 1u || slot_num > 5u) {
        return;
    }
    if (mod_arsenal_.is_active()) {
        stop_weapon_loop_sounds(false);
        (void)mod_arsenal_.select_slot(slot_num);
    } else {
        const world::WeaponId prev = weapons_.active_weapon();
        (void)weapons_.select_slot(slot_num);
        if (weapons_.active_weapon() != prev) {
            stop_weapon_loop_sounds(false);
        }
    }
    upload_active_viewmodel();
}

void Engine::cycle_weapon(int direction) {
    if (mod_arsenal_.is_active()) {
        stop_weapon_loop_sounds(false);
        mod_arsenal_.cycle_weapon(direction);
        upload_active_viewmodel();
        return;
    }
    const world::WeaponId prev = weapons_.active_weapon();
    weapons_.cycle_weapon(direction);
    if (weapons_.active_weapon() != prev) {
        stop_weapon_loop_sounds(false);
    }
    upload_active_viewmodel();
}

bool Engine::drop_active_weapon() {
    if (!mod_arsenal_.is_active()) {
        return false;
    }
    std::string dropped_cls, dropped_name, dropped_wm;
    int dropped_clip = 0, dropped_res = 0;
    bool dropped_c4 = false;
    if (const auto* adef = mod_arsenal_.active_def(); adef != nullptr) {
        dropped_cls = adef->classname;
        dropped_name = adef->display_name;
        dropped_wm = adef->worldmodel_path;
        dropped_c4 = (adef->classname == "weapon_c4");
    }
    if (const auto* aslot = mod_arsenal_.active_slot_state(); aslot != nullptr) {
        dropped_clip = aslot->clip;
        dropped_res = aslot->reserve;
    }
    if (!mod_arsenal_.drop_active()) {
        return false;
    }
    stop_weapon_loop_sounds(false);
    if (!dropped_cls.empty() && mod_manifest_.kind == formats::ModKind::CounterStrike) {
        const Vec3 p_g = player_.origin_goldsrc();
        const Vec3 fwd_yup{std::sin(last_view_yaw_), 0.0f, -std::cos(last_view_yaw_)};
        const Vec3 fwd_g = physics::BspCollisionWorld::yup_to_goldsrc(fwd_yup);
        const Vec3 drop_pos_g{p_g.x + fwd_g.x * 36.0f, p_g.y + fwd_g.y * 36.0f, p_g.z - 16.0f};
        cs_match_.drop_weapon(dropped_cls, dropped_name, dropped_wm, drop_pos_g, dropped_clip, dropped_res, dropped_c4, 0.75f, &collision_);
        if (dropped_c4) {
            cs_match_.set_player_has_c4(false);
        }
    }
    upload_active_viewmodel();
    play_sound_auto({"items/gunpickup2.wav", {}, false, 0.65f, 0.90f});
    return true;
}

bool Engine::switch_last_weapon() {
    if (!mod_arsenal_.is_active()) {
        return false;
    }
    if (!mod_arsenal_.select_last_weapon()) {
        return false;
    }
    stop_weapon_loop_sounds(false);
    upload_active_viewmodel();
    return true;
}

void Engine::reset_cs_round_spawn(bool reset_loadout) {
    Vec3 spawn_eye = world_info_.spawn_position;
    f32 spawn_yaw = world_info_.spawn_yaw_radians;
    if (cs_player_team_ == 2u && !ct_spawns_.empty()) {
        const auto& sp = ct_spawns_[ct_spawn_cursor_++ % ct_spawns_.size()];
        spawn_eye = sp.eye_yup;
        spawn_yaw = sp.yaw_rad;
    } else if (cs_player_team_ == 1u && !t_spawns_.empty()) {
        const auto& sp = t_spawns_[t_spawn_cursor_++ % t_spawns_.size()];
        spawn_eye = sp.eye_yup;
        spawn_yaw = sp.yaw_rad;
    }

    const bool was_dead = player_dead_;
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    player_.spawn_at_yup(spawn_eye, spawn_yaw);
    restored_view_yaw_ = spawn_yaw;
    restored_view_pitch_ = 0.0f;
    has_restored_view_angles_ = true;

    hud_health_ = cs_spectating_ ? 0 : 100;
    health_f_ = cs_spectating_ ? 0.0f : 100.0f;
    player_dead_ = cs_spectating_;
    drown_timer_ = 0.0f;
    flashlight_on_ = false;
    flash_rgba_[3] = 0.0f;

    if (was_dead || reset_loadout) {
        hud_suit_ = 0;
        suit_f_ = 0.0f;
        cs_has_helmet_ = false;
        cs_has_defuse_kit_ = false;
        if (mod_arsenal_.is_active()) {
            const int preserved_money = mod_arsenal_.money();
            mod_arsenal_.reset_loadout(cs_player_team_);
            mod_arsenal_.set_money(preserved_money);
        }
        {
            std::scoped_lock lock(asset_mutex_);
            uploaded_vm_path_.clear();
            uploaded_vm_weapon_ = world::WeaponId::Count;
            remote_player_mdl_dirty_ = true;
        }
        upload_active_viewmodel();
    }

    // Reset C4, hostages, dropped weapons, grenades & offline CS bots for the new round
    cs_match_.set_c4_timer_duration(console_.get_float("mp_c4timer", 45.0f));
    const bool give_c4 = (!cs_spectating_ && cs_player_team_ == world::kCsTeamT && cs_match_.has_bomb_sites());
    cs_match_.reset_bomb_state(give_c4);
    if (give_c4 && mod_arsenal_.is_active()) {
        mod_arsenal_.give_weapon("weapon_c4", false);
    }
    cs_round_elapsed_s_ = 0.0f;
    flash_blind_timer_ = 0.0f;
    flash_blind_max_ = 0.0f;
    explosions_.clear();
    if (reset_loadout) {
        local_cs_kills_ = 0;
        local_cs_deaths_ = 0;
        local_kill_streak_ = 0;
    }
    const auto& last_rev = cs_round_.last_event();
    const u8 win_team = last_rev.round_ended ? (last_rev.ct_won ? world::kCsTeamCT : world::kCsTeamT) : world::kCsTeamNone;
    cs_match_.reset_bots_for_new_round(reset_loadout, static_cast<int>(console_.get_float("mp_startmoney", 800.0f)), win_team);
}

void Engine::push_local_voice_pcm(std::span<const i16> pcm_16k) {
    if (!voice_ptt_active_ || pcm_16k.empty()) return;
    if (!console_.get_bool("voice_enable", true)) return;
    if (net_client_.is_connected()) {
        net_client_.send_voice_pcm(pcm_16k);
    }
}

void Engine::clear_kill_feed() noexcept {
    kill_feed_.clear();
    kill_feed_entries_.clear();
}

void Engine::push_kill_feed_entry(const world::CsKillFeedEntry& kf) {
    const bool is_cs = (mod_manifest_.kind == formats::ModKind::CounterStrike);
    const std::string_view weapon_key = !kf.weapon_classname.empty()
        ? std::string_view(kf.weapon_classname)
        : std::string_view(kf.weapon);
    const auto info = ui::resolve_death_notice_weapon(weapon_key, is_cs);

    TimedKillFeedEntry te{};
    te.entry.killer = kf.killer;
    te.entry.victim = kf.victim;
    te.entry.weapon_sprite = info.sprite_name;
    te.entry.weapon_alt_sprite = info.alt_sprite;
    te.entry.weapon_fallback = info.short_label;
    te.entry.headshot = kf.headshot;
    te.entry.killer_team = is_cs ? kf.killer_team : 0u;
    te.entry.victim_team = is_cs ? kf.victim_team : 0u;
    te.entry.alpha = 1.0f;
    te.age_s = 0.0f;

    kill_feed_entries_.push_back(std::move(te));
    while (kill_feed_entries_.size() > 5u) {
        kill_feed_entries_.erase(kill_feed_entries_.begin());
    }

    kill_feed_.push_back(kf.formatted);
    while (kill_feed_.size() > 8u) {
        kill_feed_.erase(kill_feed_.begin());
    }
    console_.print("[KILL] " + kf.formatted);
}

void Engine::tick_kill_feed(f32 dt) noexcept {
    if (kill_feed_entries_.empty() || dt <= 0.0f) return;
    for (auto it = kill_feed_entries_.begin(); it != kill_feed_entries_.end();) {
        it->age_s += dt;
        if (it->age_s >= kKillFeedLifetimeS) {
            it = kill_feed_entries_.erase(it);
        } else {
            const f32 remain = kKillFeedLifetimeS - it->age_s;
            it->entry.alpha = (remain < kKillFeedFadeOutS)
                ? std::clamp(remain / kKillFeedFadeOutS, 0.0f, 1.0f)
                : 1.0f;
            ++it;
        }
    }
    if (kill_feed_entries_.empty()) {
        kill_feed_.clear();
    }
}

void Engine::apply_cs_match_events(const world::CsMatchEvents& ev) {
    for (const auto& snd : ev.sounds) {
        const Vec3 pos_y = snd.spatial ? physics::BspCollisionWorld::goldsrc_to_yup(snd.pos_g) : Vec3{};
        audio::PlayDesc desc{snd.sound_path, pos_y, snd.spatial, snd.volume, 1.0f};
        desc.loop = false;
        if (play_sound_auto(desc) == 0u) {
            if (snd.sound_path.rfind("weapons/", 0) == 0) {
                audio::PlayDesc fb{"weapons/hks1.wav", pos_y, snd.spatial, snd.volume, 1.0f};
                fb.loop = false;
                (void)play_sound_auto(fb);
            } else if (snd.sound_path.rfind("player/", 0) == 0) {
                audio::PlayDesc fb{"player/pl_pain2.wav", pos_y, snd.spatial, snd.volume, 1.0f};
                fb.loop = false;
                (void)play_sound_auto(fb);
            }
        }
    }
    for (const auto& msg : ev.hud_messages) {
        console_.print(msg);
    }
    for (const auto& kf : ev.kill_feed) {
        push_kill_feed_entry(kf);
    }
    if (ev.cash_delta != 0 && mod_arsenal_.is_active()) {
        mod_arsenal_.add_money(ev.cash_delta);
    }
    if (ev.hostage_rescued_reward > 0 && mod_arsenal_.is_active()) {
        mod_arsenal_.add_money(ev.hostage_rescued_reward);
    }
    for (const auto& pk : ev.picked_up_weapons) {
        if (mod_arsenal_.is_active()) {
            mod_arsenal_.give_weapon_with_ammo(pk.classname, pk.clip, pk.reserve, false);
            upload_active_viewmodel();
        }
        play_sound_auto({"items/gunpickup2.wav", {}, false, 0.72f, 1.0f});
    }
    for (const auto& pos_g : ev.he_explosion_positions_g) {
        spawn_explosion_fx(pos_g, 125.0f, false);
    }
    if (ev.screen_shake > 0.0f) {
        shake_timer_ = std::max(shake_timer_, 0.85f);
        shake_amplitude_ = std::max(shake_amplitude_, ev.screen_shake * 10.0f);
    }
    if (ev.flash_blind_intensity > 0.05f) {
        const f32 dur = std::max(1.2f, ev.flash_blind_duration_s);
        flash_blind_timer_ = std::max(flash_blind_timer_, dur);
        flash_blind_max_ = std::max(flash_blind_max_, dur);
        trigger_screen_flash(1.0f, 1.0f, 1.0f, std::clamp(ev.flash_blind_intensity, 0.35f, 1.0f));
    }
    if (ev.player_he_kills != 0) {
        local_cs_kills_ += ev.player_he_kills;
        if (ev.player_he_kills > 0) local_kill_streak_ += ev.player_he_kills;
    }
    if (ev.player_damaged && ev.player_damage > 0.0f && !player_dead_) {
        const bool was_alive = !player_dead_;
        apply_cs_damage(ev.player_damage, ev.player_armor_penetration, ev.player_attacker_headshot);
        if (was_alive && player_dead_) {
            if (ev.player_attacker_bot_id >= 0) {
                world::CsMatchEvents kill_ev{};
                cs_match_.record_bot_kill_on_player(
                    ev.player_attacker_bot_id,
                    console_.get_string("name", "Player"),
                    cs_player_team_,
                    ev.player_attacker_weapon,
                    ev.player_attacker_weapon_classname,
                    ev.player_attacker_headshot,
                    kill_ev
                );
                for (const auto& kf : kill_ev.kill_feed) {
                    push_kill_feed_entry(kf);
                }
            } else if (!ev.player_attacker_weapon.empty()) {
                world::CsKillFeedEntry self_kf{};
                self_kf.killer = console_.get_string("name", "Player");
                self_kf.victim = self_kf.killer;
                self_kf.weapon = ev.player_attacker_weapon;
                self_kf.weapon_classname = ev.player_attacker_weapon_classname;
                self_kf.killer_team = cs_player_team_;
                self_kf.victim_team = cs_player_team_;
                self_kf.formatted = self_kf.killer + " [" + self_kf.weapon + "] " + self_kf.victim;
                push_kill_feed_entry(self_kf);
            }
        }
    }
    if (ev.bomb_planted) {
        if (mod_arsenal_.remove_weapon("weapon_c4")) {
            upload_active_viewmodel();
        }
        (void)cs_round_.plant_bomb();
        play_sound_auto({"radio/bombpl.wav", {}, false, 0.85f, 1.0f});
    }
    if (ev.bomb_defused) {
        if (cs_round_.defuse_bomb()) {
            const auto& rev = cs_round_.last_event();
            const int award = (cs_player_team_ == world::kCsTeamCT) ? rev.ct_money_award : rev.t_money_award;
            mod_arsenal_.add_money(award);
            play_sound_auto({"radio/bombdef.wav", {}, false, 0.85f, 1.0f});
        }
    }
    if (ev.bomb_exploded) {
        spawn_explosion_fx(ev.bomb_explode_pos_g, 320.0f, true);
        if (cs_round_.force_round_end(false, "Target Successfully Bombed!")) {
            const auto& rev = cs_round_.last_event();
            const int award = (cs_player_team_ == world::kCsTeamCT) ? rev.ct_money_award : rev.t_money_award;
            mod_arsenal_.add_money(award);
            play_sound_auto({"radio/terwin.wav", {}, false, 0.85f, 1.0f});
        }
    }
    if (ev.all_hostages_rescued) {
        if (cs_round_.force_round_end(true, "All Hostages Have Been Rescued!")) {
            const auto& rev = cs_round_.last_event();
            const int award = (cs_player_team_ == world::kCsTeamCT) ? rev.ct_money_award : rev.t_money_award;
            mod_arsenal_.add_money(award);
            play_sound_auto({"radio/ctwin.wav", {}, false, 0.85f, 1.0f});
        }
    }
}

void Engine::spawn_impact_sparks(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc, int count) {
    const Vec3 pos_y = physics::BspCollisionWorld::goldsrc_to_yup(hit_pos_goldsrc);
    Vec3 n_y = physics::BspCollisionWorld::goldsrc_to_yup(normal_goldsrc);
    const f32 nlen = std::sqrt(n_y.x * n_y.x + n_y.y * n_y.y + n_y.z * n_y.z);
    if (nlen > 1e-4f) {
        n_y = {n_y.x / nlen, n_y.y / nlen, n_y.z / nlen};
    } else {
        n_y = {0.0f, 1.0f, 0.0f};
    }

    auto next_rand = [&]() -> f32 {
        spread_rng_ = spread_rng_ * 1664525u + 1013904223u;
        return (static_cast<f32>((spread_rng_ >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
    };

    const int n_spawn = std::clamp(count, 4, 24);
    for (int i = 0; i < n_spawn; ++i) {
        if (sparks_.size() >= 256u) {
            sparks_.erase(sparks_.begin());
        }
        const f32 speed = 90.0f + (next_rand() * 0.5f + 0.5f) * 140.0f;
        const f32 life = 0.22f + (next_rand() * 0.5f + 0.5f) * 0.22f;
        SparkParticle sp{};
        sp.pos_yup = {pos_y.x + n_y.x * 0.5f, pos_y.y + n_y.y * 0.5f, pos_y.z + n_y.z * 0.5f};
        sp.vel_yup = {
            (n_y.x + next_rand() * 0.75f) * speed,
            (n_y.y + 0.35f + next_rand() * 0.65f) * speed,
            (n_y.z + next_rand() * 0.75f) * speed
        };
        sp.life = life;
        sp.max_life = life;
        sparks_.push_back(sp);
    }
}

void Engine::spawn_bullet_decal(Vec3 hit_pos_goldsrc, Vec3 normal_goldsrc) {
    Vec3 n_g = normal_goldsrc;
    const f32 nlen = std::sqrt(n_g.x * n_g.x + n_g.y * n_g.y + n_g.z * n_g.z);
    if (nlen < 1e-4f) return;
    n_g = {n_g.x / nlen, n_g.y / nlen, n_g.z / nlen};

    // Place oriented quad 0.1 units off the surface along plane_normal
    const Vec3 center_g{
        hit_pos_goldsrc.x + n_g.x * 0.1f,
        hit_pos_goldsrc.y + n_g.y * 0.1f,
        hit_pos_goldsrc.z + n_g.z * 0.1f
    };
    const Vec3 c_y = physics::BspCollisionWorld::goldsrc_to_yup(center_g);
    const Vec3 n_y = math::normalize(physics::BspCollisionWorld::goldsrc_to_yup(n_g));

    // Build orthonormal tangent basis (u, v) on the hit plane
    const Vec3 ref_up = (std::abs(n_y.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 u = math::normalize(math::cross(ref_up, n_y));
    const Vec3 v = math::cross(n_y, u);

    constexpr f32 kHalf = 3.5f;
    auto make_vert = [&](f32 sx, f32 sy, f32 tu, f32 tv) -> rhi::WorldVertexData {
        return rhi::WorldVertexData{
            {
                c_y.x + (u.x * sx + v.x * sy) * kHalf,
                c_y.y + (u.y * sx + v.y * sy) * kHalf,
                c_y.z + (u.z * sx + v.z * sy) * kHalf
            },
            {n_y.x, n_y.y, n_y.z},
            {tu, tv},
            {0.0f, 0.0f},
            1.0f // Fullbright so the dark bullet-hole texture renders cleanly with alpha blend
        };
    };

    const rhi::WorldVertexData v0 = make_vert(-1.0f, -1.0f, 0.0f, 1.0f);
    const rhi::WorldVertexData v1 = make_vert( 1.0f, -1.0f, 1.0f, 1.0f);
    const rhi::WorldVertexData v2 = make_vert( 1.0f,  1.0f, 1.0f, 0.0f);
    const rhi::WorldVertexData v3 = make_vert(-1.0f,  1.0f, 0.0f, 0.0f);
    const std::array<rhi::WorldVertexData, 6> quad = {v0, v1, v2, v0, v2, v3};

    if (bullet_decals_.size() < kMaxBulletDecals) {
        bullet_decals_.push_back(quad);
    } else {
        bullet_decals_[decal_write_idx_ % kMaxBulletDecals] = quad;
    }
    decal_write_idx_ = (decal_write_idx_ + 1u) % kMaxBulletDecals;
    decals_dirty_ = true;
}

void Engine::spawn_explosion_fx(Vec3 pos_goldsrc, f32 radius, bool is_c4) {
    ActiveExplosion ex{};
    ex.pos_yup = physics::BspCollisionWorld::goldsrc_to_yup(pos_goldsrc);
    ex.age = 0.0f;
    ex.duration = is_c4 ? 1.85f : 1.05f;
    ex.max_radius = std::clamp(radius, 64.0f, 360.0f);
    ex.is_c4 = is_c4;
    if (explosions_.size() >= 24u) {
        explosions_.erase(explosions_.begin());
    }
    explosions_.push_back(ex);
    spawn_impact_sparks(pos_goldsrc, {0.0f, 0.0f, 1.0f}, is_c4 ? 24 : 18);
    shake_timer_ = std::max(shake_timer_, is_c4 ? 1.35f : 0.55f);
    shake_amplitude_ = std::max(shake_amplitude_, is_c4 ? 14.0f : 6.0f);
    trigger_screen_flash(1.0f, is_c4 ? 0.62f : 0.72f, 0.22f, is_c4 ? 0.42f : 0.18f);
}

void Engine::detonate_explosion(Vec3 pos_goldsrc, Vec3 normal_goldsrc, f32 damage, f32 radius) {
    (void)normal_goldsrc;
    spawn_explosion_fx(pos_goldsrc, std::max(96.0f, radius * 0.65f), false);
    const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(pos_goldsrc);
    const std::string exp_sfx = ensure_sound_loaded("weapons/explode3.wav")
        ? "weapons/explode3.wav"
        : "weapons/cbar_hit1.wav";
    play_sound_auto({exp_sfx, hit_y, true, 0.95f, 0.95f});
    trigger_screen_flash(1.0f, 0.72f, 0.28f, 0.16f);

    if (radius > 1.0f) {
        auto has_blast_los = [&](Vec3 target_g) -> bool {
            const Vec3 start_g{pos_goldsrc.x, pos_goldsrc.y, pos_goldsrc.z + 4.0f};
            const auto tr = collision_.trace_hull(start_g, target_g, 0u);
            return tr.fraction >= 0.96f;
        };
        // Splash damage to NPCs (wall-occluded)
        for (std::size_t ni = 0; ni < world_sim_.npcs().size(); ++ni) {
            const auto& npc = world_sim_.npcs()[ni];
            if (!npc.alive) continue;
            const Vec3 npc_mid{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.5f};
            const Vec3 d{npc_mid.x - pos_goldsrc.x, npc_mid.y - pos_goldsrc.y, npc_mid.z - pos_goldsrc.z};
            const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (dist < radius && has_blast_los(npc_mid)) {
                const f32 falloff = 1.0f - (dist / radius);
                (void)world_sim_.damage_npc(npc.id, damage * falloff);
            }
        }
        // Splash damage to offline bots (HL1 DM crossfire & CS bots, wall-occluded)
        if (!cs_match_.bots().empty()) {
            world::CsMatchEvents bev{};
            for (const auto& bot : cs_match_.bots()) {
                if (!bot.alive) continue;
                const Vec3 bmid{bot.pos_g.x, bot.pos_g.y, bot.pos_g.z};
                const Vec3 d{bmid.x - pos_goldsrc.x, bmid.y - pos_goldsrc.y, bmid.z - pos_goldsrc.z};
                const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                if (dist < radius && has_blast_los(bmid)) {
                    const f32 falloff = 1.0f - (dist / radius);
                    const bool killed = cs_match_.damage_bot(
                        bot.id, damage * falloff, false,
                        console_.get_string("name", "Player"), "Explosion", bev, 0.85f,
                        cs_player_team_, &collision_, "weapon_handgrenade"
                    );
                    if (killed) {
                        ++local_cs_kills_;
                        ++local_kill_streak_;
                    }
                }
            }
            apply_cs_match_events(bev);
        }
        // Splash damage to breakable brushes within blast radius
        for (const auto& box : world_sim_.collect_solid_boxes()) {
            const Vec3 bc{
                0.5f * (box.mins_goldsrc.x + box.maxs_goldsrc.x),
                0.5f * (box.mins_goldsrc.y + box.maxs_goldsrc.y),
                0.5f * (box.mins_goldsrc.z + box.maxs_goldsrc.z)
            };
            const Vec3 d{bc.x - pos_goldsrc.x, bc.y - pos_goldsrc.y, bc.z - pos_goldsrc.z};
            const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (dist < radius) {
                const f32 falloff = 1.0f - (dist / radius);
                (void)world_sim_.damage_entity(box.entity_id, damage * falloff);
            }
        }
        // Self-damage + rocket-jump pushback if player is inside blast radius (wall-occluded)
        const Vec3 po = player_.origin_goldsrc();
        const Vec3 dp{po.x - pos_goldsrc.x, po.y - pos_goldsrc.y, po.z - pos_goldsrc.z};
        const f32 pdist = std::sqrt(dp.x * dp.x + dp.y * dp.y + dp.z * dp.z);
        if (pdist < radius * 0.85f && has_blast_los(po)) {
            const f32 falloff = 1.0f - (pdist / (radius * 0.85f));
            apply_damage(damage * 0.45f * falloff, false);
            if (pdist > 1.0f) {
                const f32 push = 320.0f * falloff;
                player_.add_velocity_goldsrc({dp.x / pdist * push, dp.y / pdist * push, (dp.z / pdist + 0.35f) * push});
            }
        }
    }
}

void Engine::step_projectiles(f32 dt, Vec3 eye_goldsrc, Vec3 look_dir_goldsrc) {
    // Update RPG red laser dot target in world
    rpg_laser_dot_visible_ = false;
    Vec3 laser_target_g{};
    if (!player_dead_ && weapons_.active_weapon() == world::WeaponId::Rpg && weapons_.rpg_laser_on()) {
        const Vec3 end_g{
            eye_goldsrc.x + look_dir_goldsrc.x * 4096.0f,
            eye_goldsrc.y + look_dir_goldsrc.y * 4096.0f,
            eye_goldsrc.z + look_dir_goldsrc.z * 4096.0f
        };
        const auto tr = collision_.trace_hull(eye_goldsrc, end_g, 0u);
        laser_target_g = tr.end_pos;
        rpg_laser_dot_yup_ = physics::BspCollisionWorld::goldsrc_to_yup(laser_target_g);
        rpg_laser_dot_visible_ = true;
    }

    if (projectiles_.empty()) return;

    std::size_t write = 0;
    for (std::size_t i = 0; i < projectiles_.size(); ++i) {
        ActiveProjectile pr = projectiles_[i];
        pr.age += dt;
        pr.fuse -= dt;

        // Gravity & guidance by projectile type
        if (pr.kind == world::ProjectileKind::Mp5Grenade) {
            pr.vel_g.z -= 800.0f * dt;
        } else if (pr.kind == world::ProjectileKind::HandGrenade ||
                   pr.kind == world::ProjectileKind::SatchelCharge) {
            pr.vel_g.z -= 600.0f * dt;
        } else if (pr.kind == world::ProjectileKind::CrossbowBolt) {
            pr.vel_g.z -= 120.0f * dt;
        } else if (pr.kind == world::ProjectileKind::RpgRocket) {
            // HL1 exact: rocket accelerates to 1200 u/s and steers toward the active laser dot!
            const f32 cur_spd = std::sqrt(pr.vel_g.x * pr.vel_g.x + pr.vel_g.y * pr.vel_g.y + pr.vel_g.z * pr.vel_g.z);
            Vec3 dir = (cur_spd > 1e-3f) ? Vec3{pr.vel_g.x / cur_spd, pr.vel_g.y / cur_spd, pr.vel_g.z / cur_spd} : look_dir_goldsrc;
            const f32 spd = std::min(1200.0f, cur_spd + 1400.0f * dt);
            if (rpg_laser_dot_visible_ && pr.age > 0.12f) {
                Vec3 to{laser_target_g.x - pr.pos_g.x, laser_target_g.y - pr.pos_g.y, laser_target_g.z - pr.pos_g.z};
                const f32 td = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
                if (td > 8.0f) {
                    to = {to.x / td, to.y / td, to.z / td};
                    const f32 steer = std::min(1.0f, dt * 5.5f);
                    dir = {dir.x + (to.x - dir.x) * steer, dir.y + (to.y - dir.y) * steer, dir.z + (to.z - dir.z) * steer};
                    const f32 dl = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
                    if (dl > 1e-4f) dir = {dir.x / dl, dir.y / dl, dir.z / dl};
                }
            }
            pr.vel_g = {dir.x * spd, dir.y * spd, dir.z * spd};
            // Emit glowing rocket exhaust sparks behind flying RPG
            if (sparks_.size() < 240u) {
                SparkParticle ex{};
                ex.pos_yup = physics::BspCollisionWorld::goldsrc_to_yup({
                    pr.pos_g.x - dir.x * 14.0f,
                    pr.pos_g.y - dir.y * 14.0f,
                    pr.pos_g.z - dir.z * 14.0f
                });
                ex.vel_yup = {0.0f, 18.0f, 0.0f};
                ex.life = 0.24f;
                ex.max_life = 0.24f;
                sparks_.push_back(ex);
            }
        }

        const Vec3 next_g{
            pr.pos_g.x + pr.vel_g.x * dt,
            pr.pos_g.y + pr.vel_g.y * dt,
            pr.pos_g.z + pr.vel_g.z * dt
        };

        const auto tr = collision_.trace_hull(pr.pos_g, next_g, 0u);
        f32 npc_frac = 1.0f;
        Vec3 npc_hit_pos{};
        const i32 hit_npc = world_sim_.raycast_npc(pr.pos_g, next_g, npc_frac, npc_hit_pos);

        bool dead = false;
        if (hit_npc >= 0 && npc_frac <= tr.fraction) {
            if (pr.kind == world::ProjectileKind::CrossbowBolt) {
                (void)world_sim_.damage_npc(hit_npc, pr.damage);
                spawn_impact_sparks(npc_hit_pos, {0.0f, 0.0f, 1.0f}, 6);
                play_sound_auto({"weapons/xbow_hitbod1.wav", physics::BspCollisionWorld::goldsrc_to_yup(npc_hit_pos), true, 0.85f, 1.0f});
                dead = true;
            } else if (pr.kind == world::ProjectileKind::HandGrenade ||
                       pr.kind == world::ProjectileKind::SatchelCharge) {
                // Bounce slightly off NPC
                pr.pos_g = npc_hit_pos;
                pr.vel_g = {-pr.vel_g.x * 0.35f, -pr.vel_g.y * 0.35f, pr.vel_g.z * 0.35f};
            } else {
                detonate_explosion(npc_hit_pos, {0.0f, 0.0f, 1.0f}, pr.damage, pr.splash_radius);
                dead = true;
            }
        } else if (tr.fraction < 1.0f) {
            if (pr.kind == world::ProjectileKind::SatchelCharge) {
                // Satchel Charge lands and rests on the surface until remotely detonated!
                pr.pos_g = {
                    tr.end_pos.x + tr.plane_normal.x * 2.0f,
                    tr.end_pos.y + tr.plane_normal.y * 2.0f,
                    tr.end_pos.z + tr.plane_normal.z * 2.0f
                };
                if (tr.plane_normal.z > 0.7f) {
                    pr.vel_g = {0.0f, 0.0f, 0.0f};
                } else {
                    pr.vel_g.x *= 0.25f;
                    pr.vel_g.y *= 0.25f;
                    pr.vel_g.z *= 0.25f;
                }
            } else if (pr.kind == world::ProjectileKind::HandGrenade) {
                // HL1 bouncing grenade!
                pr.pos_g = {
                    tr.end_pos.x + tr.plane_normal.x * 2.0f,
                    tr.end_pos.y + tr.plane_normal.y * 2.0f,
                    tr.end_pos.z + tr.plane_normal.z * 2.0f
                };
                const f32 vn = pr.vel_g.x * tr.plane_normal.x + pr.vel_g.y * tr.plane_normal.y + pr.vel_g.z * tr.plane_normal.z;
                pr.vel_g.x -= 1.55f * vn * tr.plane_normal.x;
                pr.vel_g.y -= 1.55f * vn * tr.plane_normal.y;
                pr.vel_g.z -= 1.55f * vn * tr.plane_normal.z;
                pr.vel_g.x *= 0.72f;
                pr.vel_g.y *= 0.72f;
                pr.vel_g.z *= 0.65f;
                if (std::abs(vn) > 60.0f) {
                    play_sound_auto({"weapons/g_bounce1.wav", physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g), true, 0.7f, 1.0f});
                }
            } else if (pr.kind == world::ProjectileKind::CrossbowBolt) {
                if (tr.hit_entity_id >= 0) {
                    (void)world_sim_.damage_entity(tr.hit_entity_id, pr.damage);
                }
                spawn_impact_sparks(tr.end_pos, tr.plane_normal, 6);
                spawn_bullet_decal(tr.end_pos, tr.plane_normal);
                play_sound_auto({"weapons/xbow_hit1.wav", physics::BspCollisionWorld::goldsrc_to_yup(tr.end_pos), true, 0.7f, 1.0f});
                dead = true;
            } else {
                detonate_explosion(tr.end_pos, tr.plane_normal, pr.damage, pr.splash_radius);
                dead = true;
            }
        } else {
            pr.pos_g = next_g;
        }

        if (!dead && pr.fuse <= 0.0f) {
            if (pr.kind == world::ProjectileKind::HandGrenade ||
                pr.kind == world::ProjectileKind::Mp5Grenade ||
                pr.kind == world::ProjectileKind::RpgRocket) {
                detonate_explosion(pr.pos_g, {0.0f, 0.0f, 1.0f}, pr.damage, pr.splash_radius);
            }
            dead = true;
        }

        if (!dead) {
            projectiles_[write++] = pr;
        }
    }
    projectiles_.resize(write);
}

void Engine::step_sparks_and_decals(f32 dt) {
    if (!sparks_.empty()) {
        std::size_t write = 0;
        for (std::size_t i = 0; i < sparks_.size(); ++i) {
            SparkParticle& sp = sparks_[i];
            sp.life -= dt;
            if (sp.life <= 0.0f) continue;
            sp.vel_yup.y -= 420.0f * dt;
            sp.pos_yup.x += sp.vel_yup.x * dt;
            sp.pos_yup.y += sp.vel_yup.y * dt;
            sp.pos_yup.z += sp.vel_yup.z * dt;
            sparks_[write++] = sp;
        }
        sparks_.resize(write);
    }

    if (device_) {
        scratch_spark_verts_.clear();
        if (!sparks_.empty()) {
            scratch_spark_verts_.reserve(sparks_.size() * 6u);
            for (const auto& sp : sparks_) {
                const f32 frac = std::clamp(sp.life / std::max(sp.max_life, 1e-3f), 0.0f, 1.0f);
                const f32 sz = 2.2f + 2.0f * frac;
                const f32 r = 1.0f;
                const f32 g = 0.55f + 0.40f * frac;
                const f32 b = 0.15f + 0.35f * frac;
                const f32 a = frac;
                const rhi::SpriteVertexData c0{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, {-sz, -sz}, {0.0f, 1.0f}, {r, g, b, a}};
                const rhi::SpriteVertexData c1{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, { sz, -sz}, {1.0f, 1.0f}, {r, g, b, a}};
                const rhi::SpriteVertexData c2{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, { sz,  sz}, {1.0f, 0.0f}, {r, g, b, a}};
                const rhi::SpriteVertexData c3{{sp.pos_yup.x, sp.pos_yup.y, sp.pos_yup.z}, {-sz,  sz}, {0.0f, 0.0f}, {r, g, b, a}};
                scratch_spark_verts_.push_back(c0);
                scratch_spark_verts_.push_back(c1);
                scratch_spark_verts_.push_back(c2);
                scratch_spark_verts_.push_back(c0);
                scratch_spark_verts_.push_back(c2);
                scratch_spark_verts_.push_back(c3);
            }
        }
        auto emit_sprite = [&](Vec3 pos_y, f32 sz, f32 r, f32 g, f32 b, f32 a) {
            const rhi::SpriteVertexData c0{{pos_y.x, pos_y.y, pos_y.z}, {-sz, -sz}, {0.0f, 1.0f}, {r, g, b, a}};
            const rhi::SpriteVertexData c1{{pos_y.x, pos_y.y, pos_y.z}, { sz, -sz}, {1.0f, 1.0f}, {r, g, b, a}};
            const rhi::SpriteVertexData c2{{pos_y.x, pos_y.y, pos_y.z}, { sz,  sz}, {1.0f, 0.0f}, {r, g, b, a}};
            const rhi::SpriteVertexData c3{{pos_y.x, pos_y.y, pos_y.z}, {-sz,  sz}, {0.0f, 0.0f}, {r, g, b, a}};
            scratch_spark_verts_.push_back(c0); scratch_spark_verts_.push_back(c1); scratch_spark_verts_.push_back(c2);
            scratch_spark_verts_.push_back(c0); scratch_spark_verts_.push_back(c2); scratch_spark_verts_.push_back(c3);
        };
        // Rocket thruster glow only (actual 3D projectile bodies render in update_remote_player_meshes!)
        for (const auto& pr : projectiles_) {
            if (pr.kind == world::ProjectileKind::RpgRocket) {
                const Vec3 py = physics::BspCollisionWorld::goldsrc_to_yup(pr.pos_g);
                emit_sprite(py, 9.5f, 1.0f, 0.68f, 0.22f, 0.92f);
            }
        }
        // Render animated multi-layer 3D explosions (HL1 RPG, M203, Hand Grenade, CS HE Grenade & CS C4)
        if (!explosions_.empty()) {
            std::size_t ew = 0;
            for (std::size_t i = 0; i < explosions_.size(); ++i) {
                ActiveExplosion ex = explosions_[i];
                ex.age += dt;
                if (ex.age >= ex.duration) continue;
                const f32 t = std::clamp(ex.age / std::max(ex.duration, 1e-3f), 0.0f, 1.0f);
                const f32 expand = std::sqrt(t);
                const f32 base_r = ex.max_radius * (0.28f + 0.72f * expand);
                const f32 fade = std::clamp(1.0f - t, 0.0f, 1.0f);
                const f32 core_a = std::clamp(1.0f - t * 1.45f, 0.0f, 1.0f);
                // White-hot center core
                if (core_a > 0.02f) {
                    emit_sprite({ex.pos_yup.x, ex.pos_yup.y + base_r * 0.18f, ex.pos_yup.z},
                                base_r * 0.55f, 1.0f, 0.96f, 0.82f, core_a);
                }
                // Expanding fiery fireball lobes + rising smoke ring
                const int lobes = ex.is_c4 ? 14 : 9;
                for (int k = 0; k < lobes; ++k) {
                    const f32 ang = (static_cast<f32>(k) / static_cast<f32>(lobes)) * (2.0f * math::kPi) + t * 0.6f;
                    const f32 ring_r = base_r * (0.35f + 0.38f * static_cast<f32>(k % 3) * 0.5f);
                    const f32 lift = base_r * (0.15f + 0.48f * t) + static_cast<f32>(k % 3) * (ex.is_c4 ? 18.0f : 9.0f);
                    const Vec3 lp{
                        ex.pos_yup.x + std::cos(ang) * ring_r,
                        ex.pos_yup.y + lift,
                        ex.pos_yup.z + std::sin(ang) * ring_r
                    };
                    if (t < 0.58f) {
                        const f32 fa = std::clamp(1.0f - t / 0.58f, 0.0f, 1.0f);
                        emit_sprite(lp, base_r * 0.46f, 1.0f, 0.45f + 0.35f * fa, 0.08f, fa * 0.92f);
                    }
                    // Rising warm-to-dark smoke puff
                    emit_sprite({lp.x, lp.y + base_r * 0.25f * t, lp.z},
                                base_r * 0.52f, 0.38f * fade + 0.16f, 0.26f * fade + 0.14f, 0.16f, fade * 0.55f);
                }
                explosions_[ew++] = ex;
            }
            explosions_.resize(ew);
        }
        // Render deployed CS Smoke Grenades as soft billowing translucent smoke puffs (no opaque box!)
        for (const auto& g : cs_match_.grenades()) {
            if (g.detonated && g.kind == world::CsGrenade::Kind::Smoke && g.smoke_life_s > 0.0f) {
                const Vec3 gy = physics::BspCollisionWorld::goldsrc_to_yup(g.pos_g);
                const f32 life_fade = std::clamp(g.smoke_life_s / 3.0f, 0.0f, 1.0f);
                const f32 grow = std::clamp((world::CsMatchSystem::kSmokeLifeS - g.smoke_life_s) / 1.2f, 0.25f, 1.0f);
                constexpr int kPuffs = 10;
                for (int k = 0; k < kPuffs; ++k) {
                    const f32 ang = (static_cast<f32>(k) / static_cast<f32>(kPuffs)) * (2.0f * math::kPi);
                    const f32 rad = (k == 0 ? 0.0f : (38.0f + 22.0f * static_cast<f32>(k % 3))) * grow;
                    const f32 hy = (28.0f + 24.0f * static_cast<f32>(k % 3)) * grow;
                    emit_sprite({gy.x + std::cos(ang) * rad, gy.y + hy, gy.z + std::sin(ang) * rad},
                                68.0f * grow, 0.72f, 0.74f, 0.76f, 0.38f * life_fade);
                }
            }
        }
        // Blinking red LED on planted C4
        if (cs_match_.c4_planted()) {
            const bool blink = (std::fmod(last_frame_time_ * 3.5f, 1.0f) < 0.35f);
            if (blink) {
                const Vec3 c4_y = physics::BspCollisionWorld::goldsrc_to_yup(cs_match_.c4_pos_g());
                emit_sprite({c4_y.x, c4_y.y + 6.0f, c4_y.z}, 5.5f, 1.0f, 0.10f, 0.08f, 0.95f);
            }
        }
        if (rpg_laser_dot_visible_) {
            emit_sprite(rpg_laser_dot_yup_, 4.2f, 1.0f, 0.08f, 0.05f, 0.98f);
        }
        if (!beam_trails_.empty()) {
            std::size_t bw = 0;
            for (std::size_t i = 0; i < beam_trails_.size(); ++i) {
                BeamTrail bt = beam_trails_[i];
                bt.life -= dt;
                if (bt.life <= 0.0f) continue;
                const f32 frac = std::clamp(bt.life / std::max(bt.max_life, 1e-3f), 0.0f, 1.0f);
                constexpr int kSegs = 12;
                for (int s = 1; s <= kSegs; ++s) {
                    const f32 u = static_cast<f32>(s) / static_cast<f32>(kSegs);
                    const Vec3 p_y{
                        bt.start_yup.x + (bt.end_yup.x - bt.start_yup.x) * u,
                        bt.start_yup.y + (bt.end_yup.y - bt.start_yup.y) * u,
                        bt.start_yup.z + (bt.end_yup.z - bt.start_yup.z) * u
                    };
                    emit_sprite(p_y, 3.0f + 2.5f * frac, bt.r, bt.g, bt.b, frac);
                }
                beam_trails_[bw++] = bt;
            }
            beam_trails_.resize(bw);
        }
        // v0.10.0 Phase 2: Live 3D Bot Debug Overlay (bot_debug 1 = active paths + LKP/aim, 2 = +waypoints)
        const int bot_dbg_mode = static_cast<int>(console_.get_float("bot_debug", 0.0f));
        if (bot_dbg_mode > 0 && !cs_match_.bots().empty()) {
            for (const auto& b : cs_match_.bots()) {
                if (!b.alive) continue;
                const f32 tr = (b.team == world::kCsTeamT) ? 1.0f : 0.25f;
                const f32 tg = (b.team == world::kCsTeamT) ? 0.35f : 0.75f;
                const f32 tb = (b.team == world::kCsTeamT) ? 0.20f : 1.0f;

                // Overhead status beacon (Red=COMBAT, Orange=STUCK, Gold=COALITION, TeamColor=NAV)
                {
                    const bool is_stuck = (b.stuck_timer > 0.35f);
                    const bool is_coalition = cs_match_.is_bounty_coalition_active() &&
                                              cs_match_.ai_squad(0u).bounty().target_entity_id != b.id;
                    const f32 br = b.cached_enemy_visible ? 1.0f : (is_stuck ? 1.0f : (is_coalition ? 1.0f : tr));
                    const f32 bg = b.cached_enemy_visible ? 0.15f : (is_stuck ? 0.50f : (is_coalition ? 0.85f : tg));
                    const f32 bb = b.cached_enemy_visible ? 0.15f : (is_stuck ? 0.05f : (is_coalition ? 0.10f : tb));
                    const Vec3 head_y = physics::BspCollisionWorld::goldsrc_to_yup({b.pos_g.x, b.pos_g.y, b.pos_g.z + 78.0f});
                    emit_sprite(head_y, is_stuck ? 6.4f : 4.8f, br, bg, bb, 0.95f);
                }

                // Active path nodes with 3-point segment breadcrumbs
                for (std::size_t pi = b.nav_path_idx; pi < b.nav_path.size(); ++pi) {
                    const Vec3 wp_g = b.nav_path[pi];
                    const Vec3 wp_y = physics::BspCollisionWorld::goldsrc_to_yup({wp_g.x, wp_g.y, wp_g.z + 16.0f});
                    emit_sprite(wp_y, 3.8f, tr, tg, tb, 0.88f);
                    if (pi + 1u < b.nav_path.size()) {
                        const Vec3 nxt_g = b.nav_path[pi + 1u];
                        for (f32 frac : {0.25f, 0.50f, 0.75f}) {
                            const Vec3 mid_y = physics::BspCollisionWorld::goldsrc_to_yup({
                                wp_g.x + (nxt_g.x - wp_g.x) * frac,
                                wp_g.y + (nxt_g.y - wp_g.y) * frac,
                                wp_g.z + (nxt_g.z - wp_g.z) * frac + 16.0f
                            });
                            emit_sprite(mid_y, 2.0f, tr, tg, tb, 0.58f);
                        }
                    }
                }
                // Last-known threat / investigate marker (yellow/orange)
                if (b.cached_enemy_visible || b.investigate_timer > 0.0f) {
                    const Vec3 mk_g = b.cached_enemy_visible ? b.cached_enemy_pos_g : b.investigate_pos_g;
                    const Vec3 mk_y = physics::BspCollisionWorld::goldsrc_to_yup({mk_g.x, mk_g.y, mk_g.z + 40.0f});
                    emit_sprite(mk_y, 5.2f, 1.0f, 0.88f, 0.15f, 0.92f);
                }
            }
        }
        if (bot_dbg_mode >= 2 && !cs_match_.ai_nav_graph().empty()) {
            std::vector<ai::NavDebugEdge> nav_edges;
            const Vec3 cam_g = player_.origin_goldsrc();
            cs_match_.ai_nav_graph().collect_debug_edges(cam_g, 768.0f, nav_edges);
            const std::size_t max_draw = std::min<std::size_t>(nav_edges.size(), 180u);
            for (std::size_t ei = 0; ei < max_draw; ++ei) {
                const auto& e = nav_edges[ei];
                const f32 dng = std::clamp(e.max_danger * 0.5f, 0.0f, 1.0f);
                const bool special = ((e.flags & (ai::NavEdgeFlags::kCrouch | ai::NavEdgeFlags::kLadder | ai::NavEdgeFlags::kJump)) != 0u);
                const f32 r = special ? 0.25f : (0.15f + 0.85f * dng);
                const f32 g = special ? 0.95f : (0.85f * (1.0f - dng));
                const f32 b = special ? 0.35f : (0.90f * (1.0f - dng));
                const Vec3 mid_y = physics::BspCollisionWorld::goldsrc_to_yup({
                    0.5f * (e.a_g.x + e.b_g.x),
                    0.5f * (e.a_g.y + e.b_g.y),
                    0.5f * (e.a_g.z + e.b_g.z) + 8.0f
                });
                emit_sprite(mid_y, 2.4f, r, g, b, 0.72f);
            }
        }
        device_->update_dynamic_sprites(scratch_spark_verts_);

        if (decals_dirty_) {
            scratch_decal_verts_.clear();
            scratch_decal_verts_.reserve(bullet_decals_.size() * 6u);
            for (const auto& q : bullet_decals_) {
                scratch_decal_verts_.insert(scratch_decal_verts_.end(), q.begin(), q.end());
            }
            device_->update_decals(scratch_decal_verts_);
            decals_dirty_ = false;
        }
    }
}

void Engine::trigger_screen_flash(f32 r, f32 g, f32 b, f32 a) noexcept {
    flash_rgba_[0] = r;
    flash_rgba_[1] = g;
    flash_rgba_[2] = b;
    flash_rgba_[3] = std::max(flash_rgba_[3], a);
}

void Engine::apply_damage(f32 amount, bool bypass_armor) {
    if (amount <= 0.0f || god_mode_ || player_dead_) {
        return;
    }

    f32 hp_loss = amount;
    if (!bypass_armor && suit_f_ > 0.0f) {
        // Authentic Half-Life HEV suit absorbs 80% of damage at 0.5 suit per absorbed damage point
        const f32 desired_absorb = amount * 0.80f;
        const f32 max_absorb = suit_f_ * 2.0f;
        const f32 absorbed = std::min(desired_absorb, max_absorb);
        suit_f_ = std::max(0.0f, suit_f_ - absorbed * 0.5f);
        hp_loss = amount - absorbed;
    }

    health_f_ = std::max(0.0f, health_f_ - hp_loss);
    hud_health_ = static_cast<int>(std::ceil(health_f_));
    hud_suit_ = static_cast<int>(std::ceil(suit_f_));
    if (net_server_.is_running() && net_client_.is_connected()) {
        net_server_.apply_external_damage(net_client_.local_slot(), hp_loss);
    }
    trigger_screen_flash(0.92f, 0.08f, 0.06f, std::clamp(amount / 65.0f, 0.22f, 0.65f));
    play_sound_auto({"player/pl_pain2.wav", {}, false, 0.78f, 1.0f});

    if (health_f_ <= 0.0f) {
        player_dead_ = true;
        buy_menu_open_ = false;
        flashlight_on_ = false;
        hud_health_ = 0;
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        if (mod_manifest_.kind == formats::ModKind::CounterStrike || cs_match_.is_deathmatch_mode()) {
            ++local_cs_deaths_;
        }
        local_kill_streak_ = 0;
        console_.print("Player died — press Jump or Fire to respawn.");
    }
}

world::WeaponId Engine::active_net_weapon_id() const noexcept {
    if (!mod_arsenal_.is_active()) {
        return weapons_.active_weapon();
    }
    const auto* d = mod_arsenal_.active_def();
    if (!d) return world::WeaponId::Handgun9mm;
    const std::string& cls = d->classname;
    if (cls == "weapon_knife" || cls == "weapon_c4" || cls == "weapon_shield") {
        return world::WeaponId::Crowbar;
    }
    if (cls == "weapon_hegrenade" || cls == "weapon_flashbang" || cls == "weapon_smokegrenade") {
        return world::WeaponId::HandGrenade;
    }
    if (cls == "weapon_m3" || cls == "weapon_xm1014") {
        return world::WeaponId::Shotgun;
    }
    if (cls == "weapon_awp" || cls == "weapon_scout" || cls == "weapon_deagle" ||
        cls == "weapon_g3sg1" || cls == "weapon_sg550") {
        return world::WeaponId::Magnum357;
    }
    if (d->automatic) {
        return world::WeaponId::Mp5;
    }
    return world::WeaponId::Handgun9mm;
}

void Engine::apply_cs_damage(f32 amount, f32 armor_penetration, bool headshot) {
    if (amount <= 0.0f || god_mode_ || player_dead_) return;
    f32 hp_loss = amount;
    const bool armored = (suit_f_ > 0.0f) && (!headshot || cs_has_helmet_);
    if (armored) {
        const f32 ratio = std::clamp(armor_penetration, 0.45f, 1.0f);
        const f32 desired_hp = amount * ratio;
        const f32 desired_armor = (amount - desired_hp) * 0.5f;
        if (desired_armor <= suit_f_) {
            suit_f_ -= desired_armor;
            hp_loss = desired_hp;
        } else {
            const f32 absorbed = suit_f_ * 2.0f;
            suit_f_ = 0.0f;
            hp_loss = std::max(0.0f, amount - absorbed);
        }
    }
    health_f_ = std::max(0.0f, health_f_ - hp_loss);
    hud_health_ = static_cast<int>(std::ceil(health_f_));
    hud_suit_ = static_cast<int>(std::ceil(suit_f_));
    if (net_server_.is_running() && net_client_.is_connected()) {
        net_server_.apply_external_damage(net_client_.local_slot(), hp_loss);
    }
    trigger_screen_flash(0.92f, 0.08f, 0.06f, std::clamp(amount / 65.0f, 0.22f, 0.65f));
    play_sound_auto({"player/pl_pain2.wav", {}, false, 0.78f, 1.0f});
    if (health_f_ <= 0.0f) {
        player_dead_ = true;
        buy_menu_open_ = false;
        flashlight_on_ = false;
        hud_health_ = 0;
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        ++local_cs_deaths_;
        local_kill_streak_ = 0;
    }
}

void Engine::respawn_player() {
    if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
        reset_cs_round_spawn(false);
        play_sound_auto({"items/suitchargeok1.wav", {}, false, 0.7f, 1.0f});
        return;
    }
    player_dead_ = false;
    health_f_ = 100.0f;
    suit_f_ = 25.0f;
    hud_health_ = 100;
    hud_suit_ = 25;
    drown_timer_ = 0.0f;
    flashlight_on_ = false;
    flashlight_battery_ = 100.0f;
    flash_rgba_[3] = 0.0f;
    Vec3 spawn_pos = world_info_.spawn_position;
    f32 spawn_yaw = world_info_.spawn_yaw_radians;
    if (!is_hl1_campaign_map(world_info_.map_name)) {
        if (t_spawns_.size() > 1u) {
            const std::size_t n = t_spawns_.size();
            std::size_t best_idx = (dm_spawn_cursor_++) % n;
            if (static_cast<int>(best_idx) == last_dm_spawn_idx_) {
                best_idx = (best_idx + 1u) % n;
            }
            if (!cs_match_.bots().empty()) {
                f32 best_min_dist = -1.0f;
                for (std::size_t k = 0; k < n; ++k) {
                    const std::size_t idx = (best_idx + k) % n;
                    if (static_cast<int>(idx) == last_dm_spawn_idx_) continue;
                    const Vec3 cand_g = physics::BspCollisionWorld::yup_to_goldsrc(t_spawns_[idx].eye_yup);
                    f32 min_d = 1e9f;
                    for (const auto& b : cs_match_.bots()) {
                        if (!b.alive) continue;
                        const f32 dx = b.pos_g.x - cand_g.x;
                        const f32 dy = b.pos_g.y - cand_g.y;
                        const f32 dz = b.pos_g.z - cand_g.z;
                        const f32 d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (d < min_d) min_d = d;
                    }
                    if (min_d > best_min_dist) {
                        best_min_dist = min_d;
                        best_idx = idx;
                    }
                }
            }
            last_dm_spawn_idx_ = static_cast<int>(best_idx);
            dm_spawn_cursor_ = static_cast<u32>((best_idx + 1u) % n);
            spawn_pos = t_spawns_[best_idx].eye_yup;
            spawn_yaw = t_spawns_[best_idx].yaw_rad;
        } else if (mp_spawn_points_.size() > 1u) {
            const std::size_t n = mp_spawn_points_.size();
            std::size_t idx = (dm_spawn_cursor_++) % n;
            if (static_cast<int>(idx) == last_dm_spawn_idx_) {
                idx = (idx + 1u) % n;
            }
            last_dm_spawn_idx_ = static_cast<int>(idx);
            dm_spawn_cursor_ = static_cast<u32>((idx + 1u) % n);
            spawn_pos = mp_spawn_points_[idx].eye_yup;
            spawn_yaw = mp_spawn_points_[idx].yaw;
        }
    }
    player_.spawn_at_yup(spawn_pos, spawn_yaw);
    stop_weapon_loop_sounds(false);
    beam_trails_.clear();
    explosions_.clear();
    rpg_laser_dot_visible_ = false;
    const std::string resp_map_l = formats::to_lower_ascii(world_info_.map_name);
    if (cs_match_.is_deathmatch_mode() && resp_map_l != "gsr_testchamber.bsp") {
        weapons_.reset_deathmatch_loadout();
    } else {
        weapons_.reset_default_loadout();
    }
    {
        std::scoped_lock lock(asset_mutex_);
        uploaded_vm_path_.clear();
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
    dyn_tex_atlas_dirty_ = true;
    upload_active_viewmodel();
    play_sound_auto({"items/suitchargeok1.wav", {}, false, 0.7f, 1.0f});
}

Result<bool> Engine::host_lan_server(u16 port, u32 max_players, std::string hostname) {
    disconnect_multiplayer();

    net::ServerConfig scfg{};
    scfg.port = port;
    scfg.max_players = max_players;
    scfg.tickrate = console_.get_float("sv_tickrate", 60.0f);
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

Result<bool> Engine::connect_to_server(std::string_view address_text, std::string_view password) {
    disconnect_multiplayer();
    auto parsed = net::NetAddress::parse(address_text, net::kDefaultPort);
    if (!parsed) {
        return Error{"Could not parse server address: " + std::string(address_text)};
    }
    net_client_.set_interp_delay(console_.get_float("cl_interp", 0.05f));
    std::string pw = password.empty() ? console_.get_string("sv_password", "") : std::string(password);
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
    scoreboard_open_ = false;
    chat_input_open_ = false;
    chat_input_buffer_.clear();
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

void Engine::unload_world() {
    disconnect_multiplayer();
    server_bridge_.deactivate_map();
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();
    for (const auto& [aid, vid] : ambient_voices_) {
        audio_.stop_voice(vid);
    }
    ambient_voices_.clear();
    audio_.stop_all();
    sentence_queue_.clear();
    sentence_wait_timer_ = 0.0f;
    world_sim_.clear();
    collision_.clear();
    cs_match_.clear();
    console_.set_cvar("bot_quota", "0");
    cs_round_.reset();
    local_cs_kills_ = 0;
    local_cs_deaths_ = 0;
    local_kill_streak_ = 0;
    loaded_entities_.clear();
    animated_studios_.clear();
    static_pickup_props_.clear();
    world_mdl_cache_.clear();
    dyn_tex_atlas_dirty_ = false;
    remote_player_mdl_loaded_ = false;
    full_world_indices_.clear();
    full_world_batches_.clear();
    world_pvs_ = {};
    sparks_.clear();
    bullet_decals_.clear();
    decal_write_idx_ = 0;
    decals_dirty_ = false;
    projectiles_.clear();
    beam_trails_.clear();
    explosions_.clear();
    weapons_.clear_active_satchels();
    chat_lines_.clear();
    clear_kill_feed();
    ct_spawns_.clear();
    t_spawns_.clear();
    mp_spawn_points_.clear();
    scoreboard_open_ = false;
    chat_input_open_ = false;
    hitmarker_timer_ = 0.0f;
    shake_timer_ = 0.0f;
    shake_amplitude_ = 0.0f;
    flash_blind_timer_ = 0.0f;
    drown_timer_ = 0.0f;
    pending_save_state_.clear();
    pending_save_map_.clear();
    rpg_laser_dot_visible_ = false;
    pending_changelevel_.clear();
    pending_transition_ = {};
    external_changelevel_request_.clear();
    last_auto_loaded_server_map_.clear();
    buy_menu_open_ = false;
    team_menu_open_ = false;
    player_dead_ = false;
    cs_spectating_ = false;
    flashlight_on_ = false;
    flash_rgba_[3] = 0.0f;
    world_info_ = {};
    has_world_ = false;
    if (device_) {
        device_->update_dynamic_entities({});
        device_->update_decals({});
    }
    core::log_info("Engine", "Unloaded world and returned to main menu.");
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
    if (!device_ || !remote_player_mdl_dirty_) return;
    remote_player_mdl_dirty_ = false;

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

const Engine::CachedWorldMdl* Engine::get_or_load_world_mdl(std::string_view rel_path) {
    if (rel_path.empty()) return nullptr;
    const std::string key = normalize_rel_key(rel_path);
    if (auto it = world_mdl_cache_.find(key); it != world_mdl_cache_.end()) {
        return it->second.valid ? &it->second : nullptr;
    }
    CachedWorldMdl entry{};
    if (auto bytes = read_registered_asset(key); bytes) {
        std::vector<u8> t_bytes;
        if (key.size() > 4) {
            const std::string t_key = key.substr(0, key.size() - 4) + "t.mdl";
            if (auto tb = read_registered_asset(t_key); tb) {
                t_bytes = std::move(*tb);
            }
        }
        if (auto parsed = formats::parse_mdl10(bytes.value(), t_bytes);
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
            auto find_cached_seq = [&](std::initializer_list<const char*> kws) -> u32 {
                for (const char* kw : kws) {
                    for (u32 i = 0; i < static_cast<u32>(entry.model.sequences.size()); ++i) {
                        const std::string lower = formats::to_lower_ascii(entry.model.sequences[i].name);
                        if (lower.find(kw) != std::string::npos) return i;
                    }
                }
                return 0u;
            };
            entry.seq_idle   = find_cached_seq({"idle1", "ref_aim_rifle", "ref_aim_onehanded", "idle"});
            entry.seq_run    = find_cached_seq({"run", "walk", "ref_aim_rifle"});
            entry.seq_walk   = find_cached_seq({"walk", "run", "idle1", "idle"});
            entry.seq_crouch = find_cached_seq({"crouch_aim_rifle", "crouch_idle", "crouch_run", "crouch"});
            entry.seq_shoot  = find_cached_seq({"ref_shoot_rifle", "ref_shoot_mp5", "ref_shoot_onehanded", "shoot", "run"});
            entry.seq_reload = find_cached_seq({"ref_reload_rifle", "ref_reload_onehanded", "reload", "idle1", "idle"});
            entry.seq_plant  = find_cached_seq({"crouch_aim_c4", "crouch_idle", "crouch"});
            entry.seq_dead   = find_cached_seq({"death1", "death2", "death3", "head", "gutshot", "die"});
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

    // Pre-load per-player MDLs (CS 1.6 team models or HL1 player models) before building the shared texture atlas
    for (const auto& rp : remotes) {
        if (!rp.alive || rp.spectating) continue;
        (void)resolve_remote_player_mdl(rp);
    }

    auto resolve_bot_mdl = [&](const world::CsBot& bot) -> const CachedWorldMdl* {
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

    // Pre-load all needed bot, hostage, weapon, C4, grenade, and projectile MDLs
    // BEFORE rebuilding the shared dynamic entity texture atlas once.
    for (const auto& bot : cs_match_.bots()) {
        if (!bot.alive && bot.death_timer >= 3.5f) continue;
        (void)resolve_bot_mdl(bot);
        if (bot.alive && !bot.weapon_worldmodel.empty()) {
            (void)get_or_load_world_mdl(bot.weapon_worldmodel);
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

    auto emit_animated_mdl = [&](const CachedWorldMdl* wm, Vec3 feet_y, f32 yaw_goldsrc, u32 seq, f32 anim_time) -> bool {
        if (!wm || !wm->valid || wm->model.batches.empty()) return false;
        formats::evaluate_mdl10_pose(wm->model, seq, anim_time, scratch_remote_pose_);
        if (scratch_remote_pose_.empty()) return false;
        const f32 cy = std::cos(yaw_goldsrc);
        const f32 sy = std::sin(yaw_goldsrc);
        const f32 base_y = feet_y.y - wm->rest_min_y;
        for (const auto& mb : wm->model.batches) {
            const u32 first_v = static_cast<u32>(scratch_remote_verts_.size());
            for (u32 k = 0; k < mb.index_count; ++k) {
                const u32 idx = wm->model.indices[mb.first_index + k];
                if (idx >= scratch_remote_pose_.size()) continue;
                const auto& v = scratch_remote_pose_[idx];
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
                scratch_remote_batches_.push_back(rhi::WorldBatchData{
                    wm->tex_base + mb.texture_index, first_v, vcnt, false
                });
            }
        }
        return true;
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
                scratch_remote_batches_.push_back(rhi::WorldBatchData{
                    wm->tex_base + mb.texture_index, first_v, vcnt, false
                });
            }
        }
        return true;
    };

    // Render Multiplayer Remote Players (mod & team-appropriate MDLs via shared dynamic texture atlas)
    if (!remotes.empty()) {
        const auto active_players = net_client_.active_players();
        const u32 remote_fb_start = static_cast<u32>(scratch_remote_verts_.size());
        for (const auto& rp : remotes) {
            if (!rp.alive || rp.spectating) continue;
            if (!is_sphere_visible(rp.origin_yup, 72.0f)) {
                ++last_culled_entities_;
                continue;
            }
            const f32 half_h = rp.crouching ? 18.0f : 36.0f;
            const Vec3 feet_yup{rp.origin_yup.x, rp.origin_yup.y - half_h, rp.origin_yup.z};

            f32 horiz_speed_sq = 0.0f;
            for (const auto& ap : active_players) {
                if (ap.slot == rp.slot) {
                    horiz_speed_sq = ap.velocity_goldsrc.x * ap.velocity_goldsrc.x +
                                     ap.velocity_goldsrc.y * ap.velocity_goldsrc.y;
                    break;
                }
            }
            const bool is_moving = (horiz_speed_sq > 25.0f);
            if (const CachedWorldMdl* wm = resolve_remote_player_mdl(rp)) {
                const u32 seq = rp.crouching ? wm->seq_crouch
                              : (rp.firing ? wm->seq_shoot : (is_moving ? wm->seq_run : wm->seq_idle));
                if (emit_animated_mdl(wm, feet_yup, rp.yaw, seq, static_cast<f32>(net_clock_s_))) {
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

    // Render Offline Counter-Strike Bots (frustum-culled, cached sequences, real animated CS 1.6 CT/T .mdl + held w_*.mdl!)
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
        if (bmdl && bmdl->valid && !bmdl->model.batches.empty()) {
            u32 seq = bmdl->seq_idle;
            f32 anim_t = bot.anim_phase;
            switch (bot.anim_state) {
                case world::CsBotAnimState::Dead:
                    seq = bmdl->seq_dead;
                    anim_t = bot.death_timer;
                    break;
                case world::CsBotAnimState::Plant:
                case world::CsBotAnimState::Defuse:
                    seq = bmdl->seq_plant;
                    break;
                case world::CsBotAnimState::Crouch:
                    seq = bmdl->seq_crouch;
                    break;
                case world::CsBotAnimState::Shoot:
                    seq = bmdl->seq_shoot;
                    break;
                case world::CsBotAnimState::Reload:
                    seq = bmdl->seq_reload;
                    break;
                case world::CsBotAnimState::Run:
                    seq = bmdl->seq_run;
                    break;
                case world::CsBotAnimState::Idle:
                default:
                    seq = bmdl->seq_idle;
                    break;
            }
            drew_mdl = emit_animated_mdl(bmdl, feet_y, bot.yaw_rad, seq, anim_t);
        }
        if (!drew_mdl && bot.alive) {
            const u32 sv = static_cast<u32>(scratch_remote_verts_.size());
            const f32 yaw_box = bot.yaw_rad - (math::kPi * 0.5f);
            const f32 body_u0 = (bot.team == world::kCsTeamCT) ? 0.54f : 0.04f;
            const f32 body_u1 = (bot.team == world::kCsTeamCT) ? 0.72f : 0.22f;
            const f32 crouch_s = bot.crouching ? 0.68f : 1.0f;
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
        // Attach living bot's equipped w_*.mdl weapon in their right hand
        if (bot.alive && !bot.weapon_worldmodel.empty()) {
            if (const CachedWorldMdl* wmdl = get_or_load_world_mdl(bot.weapon_worldmodel)) {
                const f32 cy = std::cos(bot.yaw_rad);
                const f32 sy = std::sin(bot.yaw_rad);
                // Forward in Y-up is (cy, 0, -sy); right is (sy, 0, cy)
                const f32 hand_y = feet_y.y + (bot.crouching ? 29.0f : 44.0f);
                const Vec3 hand_pos{
                    feet_y.x + cy * 11.0f + sy * 6.5f,
                    hand_y,
                    feet_y.z - sy * 11.0f + cy * 6.5f
                };
                (void)emit_world_mdl(wmdl, hand_pos, bot.yaw_rad);
            }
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
        const u32 ti = scratch_remote_batches_[i].texture_index;
        for (std::size_t j = i + 1u; j < scratch_remote_batches_.size(); ++j) {
            if (scratch_remote_batches_[j].texture_index == ti) {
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
                scratch_merged_batches_.back().texture_index == b.texture_index &&
                scratch_merged_batches_.back().blend_mode == b.blend_mode &&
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

bool Engine::should_mirror_viewmodel_x() const noexcept {
    const bool want_right = console_.get_bool("cl_righthand", true);
    // Original CS 1.6 v_*.mdl viewmodels are authored left-handed and mirrored when cl_righthand=1;
    // Half-Life 1 v_*.mdl viewmodels are authored right-handed and mirrored when cl_righthand=0.
    if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
        return want_right;
    }
    return !want_right;
}

void Engine::upload_active_viewmodel() {
    if (!initialized_ || !device_) {
        return;
    }
    const bool use_mod = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    const world::WeaponId active = weapons_.active_weapon();
    const std::string desired_vm_path = use_mod
        ? mod_arsenal_.active_def()->viewmodel_path
        : std::string(world::weapon_spec(active).viewmodel_path);
    const bool want_righthand = console_.get_bool("cl_righthand", true);
    {
        std::scoped_lock lock(asset_mutex_);
        if (want_righthand == uploaded_vm_righthand_) {
            if (!use_mod && active == uploaded_vm_weapon_ && uploaded_vm_path_ == desired_vm_path) {
                return;
            }
            if (use_mod && uploaded_vm_path_ == desired_vm_path && !desired_vm_path.empty()) {
                return;
            }
        }
        uploaded_vm_weapon_ = active;
        uploaded_vm_path_ = desired_vm_path;
        uploaded_vm_righthand_ = want_righthand;
    }
    active_vm_is_mdl_ = false;
    active_vm_mdl_ = {};
    vm_last_event_seq_ = -1;
    vm_last_event_frame_ = -1;

    // Try authentic mod or /valve/ models/v_*.mdl (+ optional *t.mdl) first
    const std::string key = normalize_rel_key(desired_vm_path);
    if (auto mdl_bytes = read_registered_asset(key); mdl_bytes) {
        std::vector<u8> tex_mdl_bytes;
        if (key.size() > 4) {
            const std::string t_key = key.substr(0, key.size() - 4) + "t.mdl";
            if (auto tb = read_registered_asset(t_key); tb) {
                tex_mdl_bytes = std::move(*tb);
            }
        }
        if (auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes);
            parsed && !parsed.value().indices.empty()) {
            active_vm_mdl_ = std::move(parsed).value();
            active_vm_is_mdl_ = true;

            const bool mirror_x = should_mirror_viewmodel_x();
            active_vm_rot_mode_ = std::clamp(static_cast<int>(console_.get_float("vm_rot_mode", 1.0f)), 0, 5);
            auto xf_vm = [&](const formats::MdlVertex& v) -> rhi::WorldVertexData {
                f32 px = v.pos[0], py = v.pos[1], pz = v.pos[2];
                f32 nx = v.normal[0], ny = v.normal[1], nz = v.normal[2];
                if (active_vm_rot_mode_ == 1) {
                    px = v.pos[2]; pz = -v.pos[0]; nx = v.normal[2]; nz = -v.normal[0];
                } else if (active_vm_rot_mode_ == 2) {
                    px = -v.pos[2]; pz = v.pos[0]; nx = -v.normal[2]; nz = v.normal[0];
                } else if (active_vm_rot_mode_ == 3) {
                    px = -v.pos[0]; pz = -v.pos[2]; nx = -v.normal[0]; nz = -v.normal[2];
                } else if (active_vm_rot_mode_ == 4) {
                    py = -v.pos[2]; pz = v.pos[1]; ny = -v.normal[2]; nz = v.normal[1];
                } else if (active_vm_rot_mode_ == 5) {
                    py = v.pos[2]; pz = -v.pos[1]; ny = v.normal[2]; nz = -v.normal[1];
                }
                if (mirror_x) {
                    px = -px;
                    nx = -nx;
                }
                return rhi::WorldVertexData{{px, py, pz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f};
            };

            scratch_vm_gpu_.clear();
            scratch_vm_gpu_.reserve(active_vm_mdl_.vertices.size());
            for (const auto& v : active_vm_mdl_.vertices) {
                scratch_vm_gpu_.push_back(xf_vm(v));
            }

            std::vector<u32> vm_indices = active_vm_mdl_.indices;
            if (mirror_x) {
                for (std::size_t i = 0; i + 2 < vm_indices.size(); i += 3) {
                    std::swap(vm_indices[i + 1], vm_indices[i + 2]);
                }
            }

            std::vector<rhi::WorldBatchData> batches;
            batches.reserve(active_vm_mdl_.batches.size());
            for (const auto& b : active_vm_mdl_.batches) {
                batches.push_back(rhi::WorldBatchData{b.texture_index, b.first_index, b.index_count, false});
            }

            rhi::ViewmodelUploadData up{};
            up.vertices = scratch_vm_gpu_;
            up.indices = vm_indices;
            up.batches = batches;
            up.textures.reserve(active_vm_mdl_.textures.size());
            for (const auto& t : active_vm_mdl_.textures) {
                up.textures.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
            }
            (void)device_->upload_viewmodel(up);
            core::log_info("Viewmodel", "Uploaded GoldSrc MDL v10 viewmodel: " + key);
            return;
        }
    }

    // Fallback: clean-room procedural 3D weapon mesh oriented down Vulkan -Z
    const auto proc = world::build_procedural_viewmodel(active);
    scratch_vm_gpu_.clear();
    scratch_vm_gpu_.reserve(proc.vertices.size());
    const bool proc_mirror = !want_righthand;
    for (const auto& v : proc.vertices) {
        scratch_vm_gpu_.push_back(rhi::WorldVertexData{
            {proc_mirror ? -v.pos[0] : v.pos[0], v.pos[1], v.pos[2]},
            {proc_mirror ? -v.normal[0] : v.normal[0], v.normal[1], v.normal[2]},
            {v.uv[0], v.uv[1]},
            {v.lm_uv[0], v.lm_uv[1]},
            v.flags
        });
    }
    std::vector<u32> proc_indices = proc.indices;
    if (proc_mirror) {
        for (std::size_t i = 0; i + 2 < proc_indices.size(); i += 3) {
            std::swap(proc_indices[i + 1], proc_indices[i + 2]);
        }
    }
    std::array<rhi::WorldBatchData, 1> batch{{{0u, 0u, static_cast<u32>(proc_indices.size()), false}}};
    rhi::ViewmodelUploadData up{};
    up.vertices = scratch_vm_gpu_;
    up.indices = proc_indices;
    up.batches = batch;
    up.textures.push_back(rhi::WorldTextureData{proc.texture.width, proc.texture.height, proc.texture.rgba8});
    (void)device_->upload_viewmodel(up);
}

void Engine::update_viewmodel_animation() {
    if (!initialized_ || !device_ || !active_vm_is_mdl_ || active_vm_mdl_.sequences.empty()) {
        return;
    }

    const bool use_mod = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    u32 seq_idx = 0u;
    bool is_idle = false;
    f32 vm_t = 0.0f;

    if (use_mod) {
        const auto mstate = mod_arsenal_.anim_state();
        const bool sil = mod_arsenal_.is_silenced();
        vm_t = mod_arsenal_.anim_time();
        i32 found = -1;
        switch (mstate) {
            case world::ModAnimState::Attack:
                found = sil
                    ? formats::find_mdl_sequence(active_vm_mdl_, {"shoot1", "shoot2", "shoot", "fire", "midslash1", "slash1", "attack"})
                    : formats::find_mdl_sequence(active_vm_mdl_, {"shoot1_unsil", "shoot_unsil", "shoot1", "shoot", "fire", "midslash1", "slash1", "attack"});
                break;
            case world::ModAnimState::AttackAlt:
                found = formats::find_mdl_sequence(active_vm_mdl_, {"stab", "stab_miss", "shoot2", "alt", "attack2", "shoot1"});
                break;
            case world::ModAnimState::Reload:
                found = sil
                    ? formats::find_mdl_sequence(active_vm_mdl_, {"reload", "insert"})
                    : formats::find_mdl_sequence(active_vm_mdl_, {"reload_unsil", "reload", "insert"});
                break;
            case world::ModAnimState::Draw:
                found = sil
                    ? formats::find_mdl_sequence(active_vm_mdl_, {"draw", "deploy"})
                    : formats::find_mdl_sequence(active_vm_mdl_, {"draw_unsil", "draw", "deploy"});
                break;
            case world::ModAnimState::AddSilencer:
                found = formats::find_mdl_sequence(active_vm_mdl_, {"add_silencer", "silencer"});
                break;
            case world::ModAnimState::DetachSilencer:
                found = formats::find_mdl_sequence(active_vm_mdl_, {"detach_silencer", "unsil"});
                break;
            case world::ModAnimState::Idle:
            default:
                is_idle = true;
                found = sil
                    ? formats::find_mdl_sequence(active_vm_mdl_, {"idle1", "idle"})
                    : formats::find_mdl_sequence(active_vm_mdl_, {"idle_unsil", "idle1", "idle"});
                break;
        }
        seq_idx = (found >= 0) ? static_cast<u32>(found) : 0u;
    } else {
        const int state = weapons_.anim_state();
        vm_t = weapons_.anim_time();
        i32 found = -1;
        if (state == 1) {
            found = formats::find_mdl_sequence(active_vm_mdl_, {"shoot", "fire", "attack", "swing"});
            seq_idx = (found >= 0) ? static_cast<u32>(found) : (active_vm_mdl_.sequences.size() > 1 ? 1u : 0u);
        } else if (state == 2) {
            found = formats::find_mdl_sequence(active_vm_mdl_, {"reload"});
            seq_idx = (found >= 0) ? static_cast<u32>(found) : 0u;
        } else if (state == 3) {
            found = formats::find_mdl_sequence(active_vm_mdl_, {"draw", "deploy"});
            seq_idx = (found >= 0) ? static_cast<u32>(found) : 0u;
        } else {
            is_idle = true;
            found = formats::find_mdl_sequence(active_vm_mdl_, {"idle"});
            seq_idx = (found >= 0) ? static_cast<u32>(found) : 0u;
        }
    }

    if (seq_idx < active_vm_mdl_.sequences.size()) {
        const auto& sq = active_vm_mdl_.sequences[seq_idx];
        const f32 dur = (sq.fps > 1e-3f && sq.num_frames > 1) ? static_cast<f32>(sq.num_frames) / sq.fps : 0.0f;
        if (is_idle && dur > 1e-3f) {
            vm_t = std::fmod(std::max(0.0f, vm_t), dur);
        }
        // Fire embedded GoldSrc mstudioevent_t sound triggers (event 5004) as frames cross them!
        const i32 cur_frame = static_cast<i32>(std::floor(std::max(0.0f, vm_t) * std::max(1.0f, sq.fps)));
        if (static_cast<i32>(seq_idx) != vm_last_event_seq_ || cur_frame < vm_last_event_frame_) {
            vm_last_event_seq_ = static_cast<i32>(seq_idx);
            vm_last_event_frame_ = -1;
        }
        for (const auto& ev : sq.events) {
            if (ev.frame > vm_last_event_frame_ && ev.frame <= cur_frame) {
                if (ev.event == 5004 && !ev.options.empty()) {
                    play_sound_auto({ev.options, {}, false, 0.72f, 1.0f});
                }
            }
        }
        vm_last_event_frame_ = cur_frame;
    }
    formats::evaluate_mdl10_pose(active_vm_mdl_, seq_idx, vm_t, scratch_vm_pose_);
    scratch_vm_gpu_.resize(scratch_vm_pose_.size());
    const bool mirror_x = should_mirror_viewmodel_x();
    active_vm_rot_mode_ = std::clamp(static_cast<int>(console_.get_float("vm_rot_mode", 1.0f)), 0, 5);
    for (std::size_t i = 0; i < scratch_vm_pose_.size(); ++i) {
        const auto& v = scratch_vm_pose_[i];
        f32 px = v.pos[0], py = v.pos[1], pz = v.pos[2];
        f32 nx = v.normal[0], ny = v.normal[1], nz = v.normal[2];
        if (active_vm_rot_mode_ == 1) {
            px = v.pos[2]; pz = -v.pos[0]; nx = v.normal[2]; nz = -v.normal[0];
        } else if (active_vm_rot_mode_ == 2) {
            px = -v.pos[2]; pz = v.pos[0]; nx = -v.normal[2]; nz = v.normal[0];
        } else if (active_vm_rot_mode_ == 3) {
            px = -v.pos[0]; pz = -v.pos[2]; nx = -v.normal[0]; nz = -v.normal[2];
        } else if (active_vm_rot_mode_ == 4) {
            py = -v.pos[2]; pz = v.pos[1]; ny = -v.normal[2]; nz = v.normal[1];
        } else if (active_vm_rot_mode_ == 5) {
            py = v.pos[2]; pz = -v.pos[1]; ny = v.normal[2]; nz = -v.normal[1];
        }
        if (mirror_x) {
            px = -px;
            nx = -nx;
        }
        scratch_vm_gpu_[i] = rhi::WorldVertexData{{px, py, pz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f};
    }
    device_->update_viewmodel_vertices(scratch_vm_gpu_);
}

void Engine::step_player(const physics::MoveCommand& cmd, f32 dt) {
    if (!initialized_ || !has_world_) {
        return;
    }
    if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
    dt = std::min(dt, 0.05f);
    last_view_yaw_ = cmd.yaw;
    last_view_pitch_ = cmd.pitch;

    // Decay screen tint flash (damage red / heal green / pickup amber) and hitmarker
    if (flash_rgba_[3] > 0.0f) {
        flash_rgba_[3] = std::max(0.0f, flash_rgba_[3] - dt * 1.45f);
    }
    if (hitmarker_timer_ > 0.0f) {
        hitmarker_timer_ = std::max(0.0f, hitmarker_timer_ - dt);
    }
    tick_kill_feed(dt);
    net_clock_s_ += static_cast<f64>(std::clamp(dt, 0.001f, 0.05f));
    lan_scanner_.poll(net_clock_s_);
    master_client_.poll(net_clock_s_);
    friends_.poll(net_clock_s_);
    if (net_server_.is_running()) {
        net_server_.set_bot_count(static_cast<u8>(std::clamp<std::size_t>(cs_match_.bots().size(), 0u, 31u)));
    }
    if (invite_toast_.visible) {
        invite_toast_.remaining_seconds -= dt;
        if (invite_toast_.remaining_seconds <= 0.0f) {
            invite_toast_.visible = false;
        }
    } else {
        const auto invs = friends_.pending_invites();
        if (!invs.empty()) {
            const auto& inv = invs.front();
            invite_toast_.visible = true;
            invite_toast_.invite_id = inv.invite_id;
            invite_toast_.from_name = inv.from_name.empty() ? inv.from_account_id : inv.from_name;
            invite_toast_.map_name = inv.map_name.empty() ? "Lobby" : inv.map_name;
            invite_toast_.server_address = inv.server_address;
            invite_toast_.invite_code = inv.invite_code;
            invite_toast_.remaining_seconds = 15.0f;
        }
    }
    if (net_server_.is_running()) {
        const auto rep = world_sim_.export_replicated_states();
        std::vector<net::WorldEntityNetState> net_ents;
        net_ents.reserve(rep.size());
        for (const auto& r : rep) {
            net::WorldEntityNetState we{};
            we.entity_index = r.entity_index;
            we.state = r.state;
            we.flags = r.broken ? 1u : 0u;
            we.progress_q8 = static_cast<u8>(std::clamp(std::round(r.progress * 255.0f), 0.0f, 255.0f));
            net_ents.push_back(we);
        }
        net_server_.set_world_entity_states(std::move(net_ents));
        net_server_.tick(collision_, net_clock_s_, dt);
        if (auto next_map = net_server_.take_pending_map_change()) {
            pending_changelevel_ = *next_map;
        }
    }

    audio_.set_master_volume(console_.get_float("volume", 0.8f));
    audio_.set_muted(console_.get_bool("snd_mute", false));

    const bool is_cs_mode = (mod_manifest_.kind == formats::ModKind::CounterStrike && mod_arsenal_.is_active());
    if (is_cs_mode) {
        // Handle sv_restart / sv_restartround CVar trigger
        const f32 req_restart = std::max(console_.get_float("sv_restart", 0.0f),
                                         console_.get_float("sv_restartround", 0.0f));
        if (req_restart > 0.0f) {
            cs_restart_timer_ = std::clamp(req_restart, 0.1f, 60.0f);
            console_.set_cvar("sv_restart", "0");
            console_.set_cvar("sv_restartround", "0");
            console_.print("The game will restart in " + std::to_string(static_cast<int>(std::ceil(cs_restart_timer_))) + " SECOND(S)");
        }
        if (cs_restart_timer_ > 0.0f) {
            cs_restart_timer_ -= dt;
            if (cs_restart_timer_ <= 0.0f) {
                cs_restart_timer_ = 0.0f;
                cs_round_.set_freeze_time(console_.get_float("mp_freezetime", 3.0f));
                cs_round_.set_round_time(console_.get_float("mp_roundtime", 2.5f) * 60.0f);
                cs_round_.set_c4_timer(console_.get_float("mp_c4timer", 45.0f));
                cs_round_.reset();
                mod_arsenal_.set_money(static_cast<int>(console_.get_float("mp_startmoney", 800.0f)));
                reset_cs_round_spawn(true);
                console_.print("Game Commencing!");
            }
        }

        // Sync CS round CVars and step round state machine (runs even while dead so round resets!)
        cs_round_.set_freeze_time(console_.get_float("mp_freezetime", 3.0f));
        cs_round_.set_round_time(console_.get_float("mp_roundtime", 2.5f) * 60.0f);
        // Keep CsRoundManager's C4 timer slightly above CsMatchSystem so CsMatchSystem is the single authoritative detonator
        if (!cs_match_.c4_planted()) {
            cs_round_.set_c4_timer(console_.get_float("mp_c4timer", 45.0f) + 2.0f);
        }
        const int ct_bots_alive = cs_match_.alive_ct_bots();
        const int t_bots_alive = cs_match_.alive_t_bots();
        const bool has_bots = !cs_match_.bots().empty();
        const bool ct_alive = (!cs_spectating_ && cs_player_team_ == 2u && !player_dead_) || (ct_bots_alive > 0) || (!has_bots && (cs_spectating_ || cs_player_team_ != 2u));
        const bool t_alive = (!cs_spectating_ && cs_player_team_ == 1u && !player_dead_) || (t_bots_alive > 0) || (!has_bots && (cs_spectating_ || cs_player_team_ != 1u));
        if (cs_round_.step(dt, ct_alive, t_alive, cs_match_.has_hostages())) {
            const auto& rev = cs_round_.last_event();
            if (rev.round_ended) {
                const int award = (cs_player_team_ == 2u) ? rev.ct_money_award : rev.t_money_award;
                mod_arsenal_.add_money(award);
                if (!rev.banner.empty()) {
                    console_.print(rev.banner + " (+$" + std::to_string(award) + ")");
                }
                play_sound_auto({rev.ct_won ? "radio/ctwin.wav" : "radio/terwin.wav", {}, false, 0.80f, 1.0f});
            } else if (rev.new_round_started) {
                reset_cs_round_spawn(false);
                play_sound_auto({"radio/locknload.wav", {}, false, 0.75f, 1.0f});
            } else if (rev.freeze_ended) {
                play_sound_auto({"radio/com_go.wav", {}, false, 0.75f, 1.0f});
            }
        }
    }

    if (is_cs_mode && cs_round_.is_live()) {
        cs_round_elapsed_s_ += dt;
    }
    if (flash_blind_timer_ > 0.0f) {
        flash_blind_timer_ = std::max(0.0f, flash_blind_timer_ - dt);
        const f32 frac = (flash_blind_max_ > 1e-3f) ? std::clamp(flash_blind_timer_ / flash_blind_max_, 0.0f, 1.0f) : 0.0f;
        flash_rgba_[0] = 1.0f;
        flash_rgba_[1] = 1.0f;
        flash_rgba_[2] = 1.0f;
        flash_rgba_[3] = std::clamp(frac * 1.45f, 0.0f, 1.0f);
    }

    if (player_dead_) {
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        // Keep C4 countdown/detonation, bots, hostages, grenades & explosions ticking while dead!
        if (is_cs_mode) {
            const Vec3 p_g = player_.origin_goldsrc();
            const Vec3 p_eye_g = physics::BspCollisionWorld::yup_to_goldsrc(player_.eye_position_yup());
            const bool ff = console_.get_bool("mp_friendlyfire", false);
            world::CsMatchEvents mev{};
            cs_match_.step_player_c4(p_g, cs_player_team_, false, false, false, dt, mev, &collision_, false);
            cs_match_.step_hostages(p_g, collision_, dt, mev, false, cs_player_team_);
            cs_match_.step_grenades(collision_, p_eye_g, {1.0f, 0.0f, 0.0f}, dt, mev, ff);
            cs_match_.step_bots(collision_, p_g, p_eye_g, cs_player_team_, false, cs_round_.is_freeze_time(), dt, mev);
            for (std::size_t bi = 0; bi < cs_match_.bots().size(); ++bi) {
                const auto& b = cs_match_.bots()[bi];
                if (!b.alive) continue;
                if (auto tp = world_sim_.check_teleport_overlap(b.pos_g, 16.0f, 36.0f)) {
                    cs_match_.teleport_bot(bi, tp->first, tp->second);
                }
            }
            apply_cs_match_events(mev);
        }
        if (!is_cs_mode) {
            if (!cs_match_.bots().empty() && !is_hl1_campaign_map(world_info_.map_name)) {
                const Vec3 p_g = player_.origin_goldsrc();
                const Vec3 p_eye_g = physics::BspCollisionWorld::yup_to_goldsrc(player_.eye_position_yup());
                world::CsMatchEvents mev{};
                cs_match_.step_bots(collision_, p_g, p_eye_g, cs_player_team_, false, false, dt, mev);
                apply_cs_match_events(mev);
            }
            step_projectiles(dt, physics::BspCollisionWorld::yup_to_goldsrc(player_.eye_position_yup()), {1.0f, 0.0f, 0.0f});
        }
        step_sparks_and_decals(dt);
        {
            const f32 cp_dead = std::cos(cmd.pitch);
            const Vec3 dead_look{cp_dead * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp_dead * std::cos(cmd.yaw)};
            world_sim_.step(player_.origin_goldsrc(), player_.eye_position_yup(), dead_look, false, dt, &collision_, false);
            step_world_sound_fx_and_sentences(dt);
        }
        if (net_client_.state() != net::ClientConnState::Disconnected) {
            constexpr f32 kNetCmdStep = 0.01f; // 100 Hz fixed-step matching PlayerMove
            if (cmd.jump) net_cmd_pending_buttons_ |= net::kBtnJump;
            if (cmd.fire) net_cmd_pending_buttons_ |= net::kBtnFire;
            if (cmd.alt_fire) net_cmd_pending_buttons_ |= net::kBtnAltFire;
            if (cmd.use) net_cmd_pending_buttons_ |= net::kBtnUse;
            if (cmd.reload) net_cmd_pending_buttons_ |= net::kBtnReload;
            net_cmd_accum_s_ = std::min(net_cmd_accum_s_ + dt, kNetCmdStep * 4.0f);
            while (net_cmd_accum_s_ >= kNetCmdStep) {
                net_cmd_accum_s_ -= kNetCmdStep;
                physics::MoveCommand net_cmd = cmd;
                net_cmd.jump = net_cmd.jump || ((net_cmd_pending_buttons_ & net::kBtnJump) != 0u);
                net_cmd.fire = net_cmd.fire || ((net_cmd_pending_buttons_ & net::kBtnFire) != 0u);
                net_cmd.alt_fire = net_cmd.alt_fire || ((net_cmd_pending_buttons_ & net::kBtnAltFire) != 0u);
                net_cmd.use = net_cmd.use || ((net_cmd_pending_buttons_ & net::kBtnUse) != 0u);
                net_cmd.reload = net_cmd.reload || ((net_cmd_pending_buttons_ & net::kBtnReload) != 0u);
                net_cmd_pending_buttons_ = 0u;
                net_client_.send_user_cmd(net_cmd, static_cast<u8>(active_net_weapon_id()), kNetCmdStep, net_clock_s_);
            }
            if (net_server_.is_running()) {
                net_server_.tick(collision_, net_clock_s_, 0.0f);
            }
            net_client_.poll(net_clock_s_);
            if (net_client_.is_connected()) {
                net_client_.tick(dt);
                if (console_.get_bool("voice_enable", true)) {
                    for (const auto& vp : net_client_.consume_voice_packets()) {
                        audio_.push_voice_pcm(vp.pcm_16k.data(), vp.pcm_16k.size(), 16000u, vp.sender_slot);
                    }
                } else {
                    (void)net_client_.consume_voice_packets();
                }
                drain_net_client_events();
            }
            if (const auto* ls = net_client_.local_player_state(); ls != nullptr) {
                hud_health_ = static_cast<int>(ls->health);
                hud_suit_ = static_cast<int>(ls->armor);
                health_f_ = static_cast<f32>(hud_health_);
                suit_f_ = static_cast<f32>(hud_suit_);
                if ((ls->flags & net::kStateAlive) != 0u) {
                    player_dead_ = false;
                    net_client_.reconcile_local_player(player_, collision_);
                }
            }
        } else if ((cmd.jump || cmd.fire) && !cs_spectating_ && !(is_cs_mode && !cs_match_.bots().empty())) {
            respawn_player();
        }
        if (step_compat_bridges_and_changelevel(cmd, dt)) {
            return;
        }

        // CS 1.6 Spectator Camera Controller (Space: cycle mode, LMB/RMB: cycle target, WASD in Free Look)
        spec_cam_active_ = (is_cs_mode && (cs_spectating_ || !cs_match_.bots().empty()));
        if (spec_cam_active_) {
            if (cmd.jump && !spec_prev_jump_) {
                cycle_spectator_cam_mode();
            }
            if (cmd.fire && !spec_prev_fire_) {
                cycle_spectator_target(+1);
            }
            if (cmd.alt_fire && !spec_prev_alt_fire_) {
                cycle_spectator_target(-1);
            }
            spec_prev_jump_ = cmd.jump;
            spec_prev_fire_ = cmd.fire;
            spec_prev_alt_fire_ = cmd.alt_fire;

            const auto& bots = cs_match_.bots();
            const world::CsBot* target = nullptr;
            if (!bots.empty()) {
                if (spec_target_idx_ < 0 || spec_target_idx_ >= static_cast<int>(bots.size()) ||
                    !bots[static_cast<std::size_t>(spec_target_idx_)].alive) {
                    for (std::size_t bi = 0; bi < bots.size(); ++bi) {
                        if (bots[bi].alive) {
                            spec_target_idx_ = static_cast<int>(bi);
                            break;
                        }
                    }
                }
                if (spec_target_idx_ >= 0 && spec_target_idx_ < static_cast<int>(bots.size())) {
                    target = &bots[static_cast<std::size_t>(spec_target_idx_)];
                }
            }

            if (spec_cam_mode_ == SpectatorCamMode::FreeLook || target == nullptr) {
                const f32 speed = cmd.crouch ? 240.0f : 560.0f;
                const f32 cp = std::cos(cmd.pitch);
                const Vec3 fwd{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};
                const Vec3 right{std::cos(cmd.yaw), 0.0f, std::sin(cmd.yaw)};
                if (spec_cam_eye_yup_.x == 0.0f && spec_cam_eye_yup_.y == 0.0f && spec_cam_eye_yup_.z == 0.0f) {
                    spec_cam_eye_yup_ = player_.eye_position_yup();
                }
                spec_cam_eye_yup_.x += (fwd.x * cmd.forward + right.x * cmd.right) * speed * dt;
                spec_cam_eye_yup_.y += (fwd.y * cmd.forward + right.y * cmd.right) * speed * dt;
                spec_cam_eye_yup_.z += (fwd.z * cmd.forward + right.z * cmd.right) * speed * dt;
                spec_cam_yaw_ = cmd.yaw;
                spec_cam_pitch_ = cmd.pitch;
                spec_target_name_.clear();
                spec_target_hp_ = 0;
                spec_target_team_ = 0;
            } else {
                spec_target_name_ = target->name;
                spec_target_hp_ = static_cast<int>(std::max(0.0f, target->health));
                spec_target_team_ = target->team;
                const Vec3 bot_eye_g{target->pos_g.x, target->pos_g.y, target->pos_g.z + 28.0f};
                const Vec3 bot_eye_yup = physics::BspCollisionWorld::goldsrc_to_yup(bot_eye_g);
                if (spec_cam_mode_ == SpectatorCamMode::FirstPerson) {
                    spec_cam_eye_yup_ = bot_eye_yup;
                    spec_cam_yaw_ = target->yaw_rad;
                    spec_cam_pitch_ = 0.0f;
                } else {
                    // Third-Person Chase Cam (player mouse orbits around bot, wall-clamped via trace_hull)
                    const f32 cp = std::cos(cmd.pitch);
                    const Vec3 look_yup{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};
                    const f32 chase_dist = 92.0f;
                    const Vec3 desired_yup{
                        bot_eye_yup.x - look_yup.x * chase_dist,
                        bot_eye_yup.y - look_yup.y * chase_dist + 12.0f,
                        bot_eye_yup.z - look_yup.z * chase_dist
                    };
                    const Vec3 desired_g = physics::BspCollisionWorld::yup_to_goldsrc(desired_yup);
                    const auto tr = collision_.trace_hull(bot_eye_g, desired_g, 0u);
                    const Vec3 clamped_g = (tr.fraction < 1.0f && !tr.all_solid)
                        ? Vec3{
                            bot_eye_g.x + (desired_g.x - bot_eye_g.x) * std::max(0.15f, tr.fraction - 0.08f),
                            bot_eye_g.y + (desired_g.y - bot_eye_g.y) * std::max(0.15f, tr.fraction - 0.08f),
                            bot_eye_g.z + (desired_g.z - bot_eye_g.z) * std::max(0.15f, tr.fraction - 0.08f)
                          }
                        : desired_g;
                    spec_cam_eye_yup_ = physics::BspCollisionWorld::goldsrc_to_yup(clamped_g);
                    spec_cam_yaw_ = cmd.yaw;
                    spec_cam_pitch_ = cmd.pitch;
                }
            }
            audio_.update_listener(spec_cam_eye_yup_, spec_cam_yaw_, spec_cam_pitch_);
        } else {
            audio_.update_listener(player_.eye_position_yup(), cmd.yaw, cmd.pitch);
        }
        return;
    }
    spec_cam_active_ = false;

    physics::MoveParams mp{};
    mp.gravity          = console_.get_float("sv_gravity", 800.0f);
    mp.sv_gravity       = mp.gravity;
    mp.max_speed        = console_.get_float("sv_maxspeed", 320.0f);
    mp.friction         = console_.get_float("sv_friction", 4.0f);
    mp.sv_friction      = mp.friction;
    const f32 raw_accel = console_.get_float("sv_accelerate", 10.0f);
    // Vanilla Counter-Strike 1.6 uses sv_accelerate 5 (HL1 uses 10)
    mp.accelerate       = (is_cs_mode && std::abs(raw_accel - 10.0f) < 0.01f) ? 5.0f : raw_accel;
    mp.sv_accelerate    = mp.accelerate;
    mp.air_accelerate   = console_.get_float("sv_airaccelerate", 10.0f);
    mp.sv_airaccelerate = mp.air_accelerate;
    mp.sv_stopspeed     = console_.get_float("sv_stopspeed", 100.0f);
    mp.sv_stepsize      = console_.get_float("sv_stepsize", 18.0f);
    mp.cs_movement      = is_cs_mode;
    mp.frozen           = is_cs_mode && (cs_round_.is_freeze_time() || cs_match_.planting_active() || cs_match_.defusing_active());
    mp.auto_bhop        = console_.get_bool("sv_autobunnyhopping", false);
    mp.weapon_max_speed = mod_arsenal_.is_active() ? mod_arsenal_.active_max_speed() : 250.0f;
    player_.set_params(mp);

    const f32 cp = std::cos(cmd.pitch);
    const Vec3 look_dir_yup{cp * std::sin(cmd.yaw), std::sin(cmd.pitch), -cp * std::cos(cmd.yaw)};

    // Detect moving brush entity under the player's feet BEFORE advancing world movers
    i32 ground_entity_id = -1;
    if (!player_.is_noclip() && player_.is_on_ground()) {
        const Vec3 p_org = player_.origin_goldsrc();
        const u32 hull = player_.is_crouching() ? 3u : 1u;
        const auto ground_tr = collision_.trace_hull(p_org, {p_org.x, p_org.y, p_org.z - 2.0f}, hull);
        if (ground_tr.fraction < 1.0f && ground_tr.hit_entity_id > 0) {
            ground_entity_id = ground_tr.hit_entity_id;
        }
    }

    // Step world movers (trams, trains, plats, doors) BEFORE player_.step
    world_sim_.step(player_.origin_goldsrc(), player_.eye_position_yup(), look_dir_yup, cmd.use, dt, &collision_, player_.is_crouching());

    // Carry the standing player smoothly (translation + tangential rotation) with the moving platform/tram
    Vec3 last_carry{0.0f, 0.0f, 0.0f};
    if (ground_entity_id > 0 && !player_.is_noclip() && player_.is_on_ground()) {
        Vec3 carry = world_sim_.entity_frame_delta(ground_entity_id);
        const f32 dyaw = world_sim_.entity_yaw_delta(ground_entity_id);
        if (std::abs(dyaw) > 1e-6f) {
            const Vec3 new_pivot = world_sim_.entity_world_pivot(ground_entity_id);
            const Vec3 old_pivot{new_pivot.x - carry.x, new_pivot.y - carry.y, new_pivot.z - carry.z};
            const Vec3 p_org = player_.origin_goldsrc();
            const f32 rx = p_org.x - old_pivot.x;
            const f32 ry = p_org.y - old_pivot.y;
            const f32 c = std::cos(dyaw);
            const f32 s = std::sin(dyaw);
            carry.x += (rx * c - ry * s) - rx;
            carry.y += (rx * s + ry * c) - ry;
        }
        last_carry = carry;
        if (std::abs(carry.x) > 1e-6f || std::abs(carry.y) > 1e-6f || std::abs(carry.z) > 1e-6f) {
            player_.translate_goldsrc(carry);
            if (dt > 1e-4f) {
                player_.set_base_velocity_goldsrc({carry.x / dt, carry.y / dt, carry.z / dt});
            }
        } else {
            player_.clear_base_velocity();
        }
    } else if (player_.is_on_ground()) {
        player_.clear_base_velocity();
    }

    // Apply trigger_gravity and trigger_push / func_conveyor forces
    player_.set_gravity_scale(world_sim_.player_gravity_scale());
    for (const auto& push : world_sim_.take_push_events()) {
        if (player_.is_noclip()) continue;
        if (push.additive) {
            player_.apply_trigger_push_goldsrc(push.velocity_goldsrc, dt, push.once_impulse);
        } else {
            player_.translate_goldsrc({
                push.velocity_goldsrc.x * dt,
                push.velocity_goldsrc.y * dt,
                push.velocity_goldsrc.z * dt
            });
        }
    }

    const auto dynamic_solids = world_sim_.collect_solid_boxes();
    collision_.set_dynamic_solids(dynamic_solids);

    // SV_PushMove: if a moving tram/door/platform swept into an airborne or standing player, push cleanly
    if (!player_.is_noclip()) {
        if (std::abs(last_carry.x) > 1e-6f || std::abs(last_carry.y) > 1e-6f || std::abs(last_carry.z) > 1e-6f) {
            (void)player_.resolve_moving_solid_push(collision_, last_carry);
        } else {
            for (const auto& box : dynamic_solids) {
                const Vec3 fd = world_sim_.entity_frame_delta(box.entity_id);
                if (fd.x * fd.x + fd.y * fd.y + fd.z * fd.z > 1e-6f) {
                    if (player_.resolve_moving_solid_push(collision_, fd)) {
                        break;
                    }
                }
            }
        }
    }

    player_.step(collision_, cmd, dt);

    const auto& ev = player_.last_events();
    const bool footsteps_on = console_.get_bool("snd_footsteps", true);
    if (footsteps_on) {
        static constexpr const char* kStepWavs[4] = {
            "player/pl_step1.wav", "player/pl_step2.wav", "player/pl_step3.wav", "player/pl_step4.wav"
        };
        static constexpr const char* kLadderWavs[4] = {
            "player/pl_ladder1.wav", "player/pl_ladder2.wav", "player/pl_ladder3.wav", "player/pl_ladder4.wav"
        };
        static constexpr const char* kWadeWavs[4] = {
            "player/pl_wade1.wav", "player/pl_wade2.wav", "player/pl_wade3.wav", "player/pl_wade4.wav"
        };
        if (ev.jumped) {
            // Authentic GoldSrc HL1 / CS 1.6 uses subtle concrete push-off step on jump (no synthetic boing)
            const u32 idx = (++footstep_toggle_) & 3u;
            play_sound_auto({kStepWavs[idx], {}, false, 0.40f, 1.04f});
        }
        if (ev.landed) {
            if (ev.land_speed > 580.0f) {
                play_sound_auto({((++footstep_toggle_) & 1u) ? "player/pl_fallpain1.wav" : "player/pl_fallpain3.wav", {}, false, 0.85f, 1.0f});
            } else {
                const f32 vol = std::clamp(ev.land_speed / 460.0f, 0.35f, 0.85f);
                const u32 idx = (++footstep_toggle_) & 3u;
                play_sound_auto({kStepWavs[idx], {}, false, vol, 0.92f});
            }
        }
        if (ev.entered_water || ev.exited_water) {
            play_sound_auto({ev.entered_water ? "player/pl_splash1.wav" : "player/pl_splash2.wav", {}, false, 0.72f, 1.0f});
        }
        if (ev.footstep) {
            const u32 idx = (++footstep_toggle_) & 3u;
            play_sound_auto({kStepWavs[idx], {}, false, 0.48f, (idx & 1u) ? 0.98f : 1.03f});
        }
        if (ev.ladder_step) {
            const u32 idx = (++footstep_toggle_) & 3u;
            play_sound_auto({kLadderWavs[idx], {}, false, 0.54f, (idx & 1u) ? 0.97f : 1.04f});
        }
        if (ev.water_step) {
            const u32 idx = (++footstep_toggle_) & 3u;
            play_sound_auto({kWadeWavs[idx], {}, false, 0.52f, 1.0f});
        }
    }

    // Authentic GoldSrc fall damage (> 580 ups impact speed, bypassed in noclip/water)
    if (ev.landed && !player_.is_noclip() && player_.water_level() == 0 && ev.land_speed > 580.0f) {
        const f32 fall_dmg = (ev.land_speed - 580.0f) * (100.0f / (1024.0f - 580.0f));
        if (fall_dmg >= 1.0f) {
            apply_damage(fall_dmg, true);
        }
    }

    // Underwater drowning (after 12 seconds submerged)
    if (player_.water_level() >= 3 && !player_.is_noclip()) {
        drown_timer_ += dt;
        if (drown_timer_ >= 12.0f) {
            drown_timer_ = 10.0f;
            apply_damage(5.0f, true);
        }
    } else {
        drown_timer_ = 0.0f;
    }

    // HEV Flashlight battery drain / recharge
    if (flashlight_on_) {
        flashlight_battery_ = std::max(0.0f, flashlight_battery_ - 6.5f * dt);
        if (suit_f_ > 0.0f) {
            suit_f_ = std::max(0.0f, suit_f_ - 0.35f * dt);
            hud_suit_ = static_cast<i32>(std::round(suit_f_));
        }
        if (flashlight_battery_ <= 0.0f) {
            flashlight_on_ = false;
        }
    } else if (flashlight_battery_ < 100.0f) {
        flashlight_battery_ = std::min(100.0f, flashlight_battery_ + 10.0f * dt);
    }

    const Vec3 eye_yup = player_.eye_position_yup();

    // v0.9.4 Half-Life 1 Deathmatch Offline Bots (strictly disabled on HL1 single-player campaign maps)
    if (!is_cs_mode) {
        if (is_hl1_campaign_map(world_info_.map_name)) {
            if (!cs_match_.bots().empty()) {
                (void)cs_match_.kick_bots("all");
                console_.set_cvar("bot_quota", "0");
            }
        } else {
            const int want_quota = std::clamp(static_cast<int>(console_.get_float("bot_quota", 0.0f)), 0, world::CsMatchSystem::kMaxBots);
            if (want_quota != cs_match_.bot_settings().bot_quota) {
                cs_match_.set_bot_quota(want_quota, cs_player_team_);
            }
            if (!cs_match_.bots().empty()) {
                cs_match_.set_bot_difficulty(static_cast<int>(console_.get_float("bot_difficulty", 1.0f)));
                cs_match_.set_bot_stop(console_.get_bool("bot_stop", false));
                cs_match_.set_bot_freeze(console_.get_bool("bot_freeze", false));
                const Vec3 p_g = player_.origin_goldsrc();
                const Vec3 p_eye_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);
                world::CsMatchEvents mev{};
                // v0.10.0 Phase 3: Sync live HL1 DM pickups & player stats for item routing + Bounty Coalition
                {
                    std::vector<ai::PickupView> dm_pks;
                    const auto& w_pickups = world_sim_.pickups();
                    dm_pks.reserve(w_pickups.size());
                    for (std::size_t pi = 0; pi < w_pickups.size(); ++pi) {
                        const auto& pk = w_pickups[pi];
                        ai::PickupView pv{};
                        pv.entity_id = static_cast<i32>(pi);
                        pv.origin_g = pk.origin_goldsrc;
                        pv.available = (pk.respawn_timer <= 0.0f);
                        pv.is_charger = false;
                        if (pk.kind == world::PickupKind::Health) pv.health_value = static_cast<f32>(pk.amount);
                        else if (pk.kind == world::PickupKind::Battery || pk.kind == world::PickupKind::Suit) pv.armor_value = static_cast<f32>(pk.amount);
                        else if (pk.kind == world::PickupKind::Weapon) pv.weapon_value = 40.0f;
                        else pv.ammo_value = static_cast<f32>(pk.amount);
                        dm_pks.push_back(pv);
                    }
                    cs_match_.set_dm_pickups(std::move(dm_pks));
                    cs_match_.set_player_match_stats(local_cs_kills_, local_kill_streak_, console_.get_string("name", "Player"));
                }
                cs_match_.step_bots(collision_, p_g, p_eye_g, cs_player_team_, !player_dead_, false, dt, mev);
                for (std::size_t bi = 0; bi < cs_match_.bots().size(); ++bi) {
                    const auto& b = cs_match_.bots()[bi];
                    if (!b.alive) continue;
                    if (const auto tp = world_sim_.check_teleport_overlap(b.pos_g)) {
                        cs_match_.teleport_bot(bi, tp->first, tp->second);
                    }
                }
                apply_cs_match_events(mev);
                // Individual bots auto-respawn after 3s at rotating DM spawnpoints inside cs_match_.step_bots()
            }
        }
    }

    // v0.8.17 Counter-Strike Offline Bots, C4 Plant/Defuse, Hostages, Grenades & Weapon Pickups
    if (is_cs_mode) {
        if (cs_match_.is_deathmatch_mode()) {
            cs_match_.set_deathmatch_mode(false);
        }
        if (cs_match_.is_bounty_coalition_enabled()) {
            cs_match_.set_bounty_coalition_enabled(false);
        }
        const int want_quota = std::clamp(static_cast<int>(console_.get_float("bot_quota", 0.0f)), 0, world::CsMatchSystem::kMaxBots);
        if (want_quota != cs_match_.bot_settings().bot_quota) {
            cs_match_.set_bot_quota(want_quota, cs_player_team_);
        }
        cs_match_.set_bot_difficulty(static_cast<int>(console_.get_float("bot_difficulty", 1.0f)));
        cs_match_.set_bot_stop(console_.get_bool("bot_stop", false));
        cs_match_.set_bot_freeze(console_.get_bool("bot_freeze", false));
        const Vec3 p_g = player_.origin_goldsrc();
        const Vec3 p_eye_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);
        const Vec3 p_fwd_g = physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup);
        world::CsMatchEvents mev{};
        const auto* active_d = mod_arsenal_.is_active() ? mod_arsenal_.active_def() : nullptr;
        const bool holding_c4_fire = (active_d != nullptr && active_d->classname == "weapon_c4" && cmd.fire && !buy_menu_open_);
        const bool ff = console_.get_bool("mp_friendlyfire", false);
        cs_match_.step_player_c4(p_g, cs_player_team_, holding_c4_fire, cmd.use, cs_has_defuse_kit_, dt, mev, &collision_, player_.is_on_ground());
        if (cmd.use && !prev_use_pressed_) {
            (void)cs_match_.try_use_hostage(p_g, cs_player_team_, mev);
        }
        cs_match_.step_hostages(p_g, collision_, dt, mev, !player_dead_, cs_player_team_);
        cs_match_.step_grenades(collision_, p_eye_g, p_fwd_g, dt, mev, ff);
        bool has_primary = false, has_pistol = false;
        if (mod_arsenal_.is_active()) {
            for (u32 idx : mod_arsenal_.owned_weapons()) {
                const u8 sl = mod_arsenal_.catalog()[idx].hud_slot;
                if (sl == 1u) has_primary = true;
                else if (sl == 2u) has_pistol = true;
            }
        }
        (void)cs_match_.try_pickup_weapons(p_g, cs_player_team_, has_primary, has_pistol, dt, mev);
        cs_match_.step_bots(
            collision_,
            p_g,
            p_eye_g,
            cs_player_team_,
            !player_dead_,
            cs_round_.is_freeze_time(),
            dt,
            mev
        );
        for (std::size_t bi = 0; bi < cs_match_.bots().size(); ++bi) {
            const auto& b = cs_match_.bots()[bi];
            if (!b.alive) continue;
            if (auto tp = world_sim_.check_teleport_overlap(b.pos_g, 16.0f, 36.0f)) {
                cs_match_.teleport_bot(bi, tp->first, tp->second);
            }
        }
        apply_cs_match_events(mev);
    }
    prev_use_pressed_ = cmd.use;


    // Step weapons (ModArsenal for CS/mods, WeaponArsenal for Half-Life 1)
    world::WeaponFireEvent fire_ev{};
    std::string aux_sound;
    bool fired = false;
    std::string pre_step_mod_cls;
    if (mod_arsenal_.is_active()) {
        if (const auto* pre_d = mod_arsenal_.active_def()) {
            pre_step_mod_cls = pre_d->classname;
        }
        world::ModFireEvent mev{};
        const bool cs_block_weapons = buy_menu_open_ || (is_cs_mode && (cs_round_.is_freeze_time() || cs_match_.planting_active() || cs_match_.defusing_active()));
        fired = mod_arsenal_.step(
            cmd.fire && !cs_block_weapons,
            cmd.reload && !cs_block_weapons,
            cmd.alt_fire && !cs_block_weapons,
            player_.horizontal_speed_ups(),
            player_.is_on_ground(),
            dt,
            mev,
            aux_sound
        );
        if (fired) {
            fire_ev.projectile = mev.is_grenade ? world::ProjectileKind::HandGrenade : world::ProjectileKind::Hitscan;
            fire_ev.melee = mev.melee;
            fire_ev.is_alt_fire = mev.is_alt_fire;
            fire_ev.explosive = mev.is_grenade;
            fire_ev.splash_radius = mev.is_grenade ? 260.0f : 0.0f;
            fire_ev.projectile_speed = mev.is_grenade ? 620.0f : 0.0f;
            fire_ev.fuse_seconds = mev.is_grenade ? 2.2f : 0.0f;
            fire_ev.pellets = mev.pellets;
            fire_ev.damage_per_pellet = mev.damage;
            fire_ev.spread = mev.spread;
            fire_ev.range = mev.range;
            fire_ev.recoil_kick = mev.recoil_kick;
            fire_ev.fire_sound = mev.fire_sound;
            fire_ev.hit_sound = mev.hit_sound;
        }
    } else {
        fired = weapons_.step(
            cmd.fire,
            cmd.reload,
            player_.horizontal_speed_ups(),
            player_.is_on_ground(),
            dt,
            fire_ev,
            aux_sound,
            cmd.alt_fire
        );
    }
    if (!aux_sound.empty()) {
        play_sound_auto({aux_sound, {}, false, 0.72f, 1.0f});
    }
    update_weapon_loop_sounds();
    if (fired) {
        const Vec3 right_yup{std::cos(cmd.yaw), 0.0f, std::sin(cmd.yaw)};
        const Vec3 up_yup{
            -std::sin(cmd.pitch) * std::sin(cmd.yaw),
            std::cos(cmd.pitch),
            std::sin(cmd.pitch) * std::cos(cmd.yaw)
        };
        const Vec3 eye_g = physics::BspCollisionWorld::yup_to_goldsrc(eye_yup);

        bool hit_anything = false;
        auto next_spread = [&]() -> f32 {
            spread_rng_ = spread_rng_ * 1664525u + 1013904223u;
            return (static_cast<f32>((spread_rng_ >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
        };

        const Vec3 look_g = physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup);
        if (fire_ev.self_zap) {
            apply_damage(50.0f, false);
            trigger_screen_flash(0.95f, 0.75f, 0.20f, 0.45f);
        }
        if (fire_ev.pushback_speed > 1.0f) {
            player_.add_velocity_goldsrc({
                -look_g.x * fire_ev.pushback_speed,
                -look_g.y * fire_ev.pushback_speed,
                -look_g.z * fire_ev.pushback_speed
            });
        }
        const std::string active_mod_cls = !pre_step_mod_cls.empty()
            ? pre_step_mod_cls
            : ((mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr)
                ? mod_arsenal_.active_def()->classname
                : std::string{});
        const bool is_cs_nade = is_cs_mode && (
            active_mod_cls == "weapon_hegrenade" ||
            active_mod_cls == "weapon_flashbang" ||
            active_mod_cls == "weapon_smokegrenade"
        );
        if (is_cs_mode && !fire_ev.melee && !is_cs_nade && !mod_arsenal_.is_silenced()) {
            cs_match_.alert_sound(eye_g, cs_player_team_, 1100.0f);
        }
        if (fire_ev.detonate_satchels) {
            std::vector<ActiveProjectile> remaining;
            remaining.reserve(projectiles_.size());
            for (const auto& pr : projectiles_) {
                if (pr.kind == world::ProjectileKind::SatchelCharge) {
                    detonate_explosion(pr.pos_g, {0.0f, 0.0f, 1.0f}, pr.damage, pr.splash_radius);
                } else {
                    remaining.push_back(pr);
                }
            }
            projectiles_ = std::move(remaining);
        } else if (is_cs_nade) {
            auto gkind = world::CsGrenade::Kind::HE;
            if (active_mod_cls == "weapon_flashbang") gkind = world::CsGrenade::Kind::Flashbang;
            else if (active_mod_cls == "weapon_smokegrenade") gkind = world::CsGrenade::Kind::Smoke;
            cs_match_.throw_grenade(gkind, eye_g, look_g, cs_player_team_, -1, &collision_);
        } else if (fire_ev.projectile != world::ProjectileKind::Hitscan) {
            ActiveProjectile pr{};
            pr.kind = fire_ev.projectile;
            pr.pos_g = {eye_g.x + look_g.x * 20.0f, eye_g.y + look_g.y * 20.0f, eye_g.z + look_g.z * 20.0f};
            const f32 lob_z = (pr.kind == world::ProjectileKind::HandGrenade || pr.kind == world::ProjectileKind::Mp5Grenade) ? 110.0f : 0.0f;
            pr.vel_g = {
                look_g.x * fire_ev.projectile_speed,
                look_g.y * fire_ev.projectile_speed,
                look_g.z * fire_ev.projectile_speed + lob_z
            };
            pr.fuse = fire_ev.fuse_seconds;
            pr.damage = fire_ev.damage_per_pellet;
            pr.splash_radius = fire_ev.splash_radius;
            projectiles_.push_back(pr);
        } else for (int p = 0; p < fire_ev.pellets; ++p) {
            const f32 sx = (fire_ev.pellets > 1 || fire_ev.spread > 0.0f) ? (next_spread() * fire_ev.spread) : 0.0f;
            const f32 sy = (fire_ev.pellets > 1 || fire_ev.spread > 0.0f) ? (next_spread() * fire_ev.spread) : 0.0f;
            Vec3 dir_y{
                look_dir_yup.x + right_yup.x * sx + up_yup.x * sy,
                look_dir_yup.y + right_yup.y * sx + up_yup.y * sy,
                look_dir_yup.z + right_yup.z * sx + up_yup.z * sy
            };
            const f32 len = std::sqrt(dir_y.x * dir_y.x + dir_y.y * dir_y.y + dir_y.z * dir_y.z);
            if (len > 1e-5f) {
                dir_y = {dir_y.x / len, dir_y.y / len, dir_y.z / len};
            }
            const Vec3 dir_g = physics::BspCollisionWorld::yup_to_goldsrc(dir_y);
            const Vec3 end_g{
                eye_g.x + dir_g.x * fire_ev.range,
                eye_g.y + dir_g.y * fire_ev.range,
                eye_g.z + dir_g.z * fire_ev.range
            };

            const auto tr = collision_.trace_hull(eye_g, end_g, 0u);
            f32 npc_frac = 1.0f;
            Vec3 npc_hit_pos{};
            const i32 hit_npc_id = world_sim_.raycast_npc(eye_g, end_g, npc_frac, npc_hit_pos);
            const bool allow_bot_ff = is_cs_mode ? console_.get_bool("mp_friendlyfire", false) : true;
            const world::CsRaycastHit cs_hit = (is_cs_mode || !cs_match_.bots().empty())
                ? cs_match_.raycast_hit_bot_or_hostage(eye_g, end_g, cs_player_team_, allow_bot_ff)
                : world::CsRaycastHit{};
            bool did_impact = false;
            i32 direct_npc_hit_id = -1;
            Vec3 impact_pos_g = end_g;
            Vec3 impact_normal_g{0.0f, 0.0f, 1.0f};
            if (cs_hit.hit && cs_hit.fraction <= tr.fraction && cs_hit.fraction <= npc_frac) {
                hit_anything = true;
                did_impact = true;
                impact_pos_g = cs_hit.hit_pos_g;
                world::CsMatchEvents hit_ev{};
                if (cs_hit.is_hostage) {
                    (void)cs_match_.damage_hostage(cs_hit.target_id, fire_ev.damage_per_pellet, hit_ev);
                } else {
                    const std::string wname = (mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr)
                        ? mod_arsenal_.active_def()->display_name
                        : std::string(weapons_.active_spec().display_name);
                    const std::string wcls = (mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr)
                        ? mod_arsenal_.active_def()->classname
                        : std::string(weapons_.active_spec().classname);
                    const f32 apen = (mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr)
                        ? mod_arsenal_.active_def()->armor_penetration
                        : 0.75f;
                    bool is_teammate = false;
                    if (is_cs_mode) {
                        for (const auto& b : cs_match_.bots()) {
                            if (b.id == cs_hit.target_id) { is_teammate = (b.team == cs_player_team_); break; }
                        }
                    }
                    const f32 hit_dmg = fire_ev.damage_per_pellet * (cs_hit.headshot ? 2.0f : 1.0f);
                    const bool killed = cs_match_.damage_bot(
                        cs_hit.target_id,
                        hit_dmg,
                        cs_hit.headshot,
                        console_.get_string("name", "Player"),
                        wname,
                        hit_ev,
                        apen,
                        cs_player_team_,
                        &collision_,
                        wcls
                    );
                    if (console_.get_bool("cl_hitmarker", false)) {
                        hitmarker_timer_ = killed ? 0.32f : 0.18f;
                        hitmarker_kill_ = killed;
                    }
                    if (killed) {
                        if (is_teammate) {
                            --local_cs_kills_;
                            if (is_cs_mode && mod_arsenal_.is_active()) mod_arsenal_.add_money(-3300);
                        } else {
                            ++local_cs_kills_;
                            ++local_kill_streak_;
                            if (is_cs_mode && mod_arsenal_.is_active()) mod_arsenal_.add_money(300);
                        }
                    }
                }
                apply_cs_match_events(hit_ev);
                spawn_impact_sparks(cs_hit.hit_pos_g, {0.0f, 0.0f, 1.0f}, cs_hit.headshot ? 9 : 5);
            } else if (hit_npc_id >= 0 && npc_frac <= tr.fraction) {
                hit_anything = true;
                did_impact = true;
                direct_npc_hit_id = hit_npc_id;
                impact_pos_g = npc_hit_pos;
                (void)world_sim_.damage_npc(hit_npc_id, fire_ev.damage_per_pellet);
                spawn_impact_sparks(npc_hit_pos, {0.0f, 0.0f, 1.0f}, 5);
            } else if (tr.fraction < 1.0f) {
                hit_anything = true;
                did_impact = true;
                impact_pos_g = tr.end_pos;
                impact_normal_g = tr.plane_normal;
                spawn_impact_sparks(tr.end_pos, tr.plane_normal, fire_ev.pellets > 1 ? 4 : 6);
                if (!fire_ev.melee && !world_sim_.is_entity_moving(tr.hit_entity_id)) {
                    spawn_bullet_decal(tr.end_pos, tr.plane_normal);
                }
                if (!fire_ev.melee && p == 0) {
                    const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(tr.end_pos);
                    const std::string impact_sfx = ensure_sound_loaded("weapons/ric1.wav")
                                                       ? "weapons/ric1.wav"
                                                       : "weapons/cbar_hit1.wav";
                    play_sound_auto({impact_sfx, hit_y, true, 0.35f, 1.35f});
                }
                if (tr.hit_entity_id >= 0) {
                    (void)world_sim_.damage_entity(tr.hit_entity_id, fire_ev.damage_per_pellet);
                }
            }
            if (fire_ev.is_beam) {
                const bool is_egon = (fire_ev.weapon == world::WeaponId::Egon);
                BeamTrail bt{};
                bt.start_yup = {eye_yup.x + right_yup.x * 5.0f - up_yup.x * 4.0f,
                                eye_yup.y + right_yup.y * 5.0f - up_yup.y * 4.0f,
                                eye_yup.z + right_yup.z * 5.0f - up_yup.z * 4.0f};
                bt.end_yup = physics::BspCollisionWorld::goldsrc_to_yup(impact_pos_g);
                bt.r = is_egon ? 0.30f : 1.00f;
                bt.g = is_egon ? 0.80f : 0.85f;
                bt.b = is_egon ? 1.00f : 0.22f;
                bt.life = is_egon ? 0.11f : 0.16f;
                bt.max_life = bt.life;
                beam_trails_.push_back(bt);
            }
            if (did_impact && fire_ev.explosive && fire_ev.splash_radius > 1.0f) {
                spawn_impact_sparks(impact_pos_g, impact_normal_g, 14);
                const Vec3 hit_y = physics::BspCollisionWorld::goldsrc_to_yup(impact_pos_g);
                const std::string exp_sfx = ensure_sound_loaded("weapons/explode3.wav")
                    ? "weapons/explode3.wav"
                    : "weapons/cbar_hit1.wav";
                play_sound_auto({exp_sfx, hit_y, true, 0.90f, 0.95f});
                for (std::size_t ni = 0; ni < world_sim_.npcs().size(); ++ni) {
                    const auto& npc = world_sim_.npcs()[ni];
                    if (!npc.alive || npc.id == direct_npc_hit_id) continue;
                    const Vec3 d{
                        npc.origin_goldsrc.x - impact_pos_g.x,
                        npc.origin_goldsrc.y - impact_pos_g.y,
                        (npc.origin_goldsrc.z + npc.height * 0.5f) - impact_pos_g.z
                    };
                    const f32 dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                    if (dist < fire_ev.splash_radius) {
                        const f32 falloff = 1.0f - (dist / fire_ev.splash_radius);
                        (void)world_sim_.damage_npc(npc.id, fire_ev.damage_per_pellet * falloff);
                    }
                }
            }
        }

        if (fire_ev.weapon != world::WeaponId::Egon) {
            const std::string& sfx = (fire_ev.melee && hit_anything && !fire_ev.hit_sound.empty())
                                         ? fire_ev.hit_sound
                                         : fire_ev.fire_sound;
            audio::PlayDesc shot_desc{sfx, {}, false, 0.85f, 1.0f};
            shot_desc.loop = false;
            play_sound_auto(shot_desc);
        }
    }

    // Step dynamic impact sparks (gravity + billboard emission) and upload oriented bullet decals
    step_projectiles(dt, physics::BspCollisionWorld::yup_to_goldsrc(eye_yup), physics::BspCollisionWorld::yup_to_goldsrc(look_dir_yup));
    step_sparks_and_decals(dt);

    // Apply hazard damage events (trigger_hurt)
    for (const auto& dmg : world_sim_.take_damage_events()) {
        apply_damage(dmg.amount, dmg.bypass_armor);
    }

    // Apply pickup & wall-charger events (healthkits, HEV batteries, weapons, ammo)
    for (const auto& pk : world_sim_.take_pickup_events()) {
        if (pk.kind == world::PickupKind::Health) {
            if (health_f_ < 100.0f) {
                health_f_ = std::min(100.0f, health_f_ + static_cast<f32>(pk.amount));
                hud_health_ = static_cast<int>(std::ceil(health_f_));
                trigger_screen_flash(0.18f, 0.90f, 0.35f, 0.24f);
            }
        } else if (pk.kind == world::PickupKind::Battery) {
            if (suit_f_ < 100.0f) {
                suit_f_ = std::min(100.0f, suit_f_ + static_cast<f32>(pk.amount));
                hud_suit_ = static_cast<int>(std::ceil(suit_f_));
                trigger_screen_flash(0.95f, 0.72f, 0.16f, 0.24f);
            }
        } else if (pk.kind == world::PickupKind::Weapon) {
            if (weapons_.give_weapon(pk.weapon, pk.amount)) {
                trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.22f);
            }
        } else if (pk.kind == world::PickupKind::Ammo) {
            if (weapons_.give_ammo(pk.weapon, pk.amount)) {
                trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.18f);
            }
        } else if (pk.kind == world::PickupKind::Mp5GrenadeAmmo) {
            if (weapons_.give_mp5_grenades(pk.amount)) {
                trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.18f);
            }
        } else if (pk.kind == world::PickupKind::LongJump) {
            player_.set_has_longjump(true);
            trigger_screen_flash(0.95f, 0.76f, 0.22f, 0.26f);
        } else if (pk.kind == world::PickupKind::Suit) {
            has_suit_ = true;
            world_sim_.set_player_has_suit(true);
            if (suit_f_ < 25.0f) {
                suit_f_ = 25.0f;
                hud_suit_ = 25;
            }
            trigger_screen_flash(0.95f, 0.72f, 0.16f, 0.26f);
        }
    }

    for (const auto& tp : world_sim_.take_teleport_events()) {
        player_.teleport_to_yup(tp.dest_eye_yup);
        if (tp.set_yaw) {
            restored_view_yaw_ = tp.dest_yaw_radians;
            restored_view_pitch_ = 0.0f;
            has_restored_view_angles_ = true;
        }
    }

    step_world_sound_fx_and_sentences(dt);

    // Handle trigger_changelevel with seamless Half-Life landmark & tram preservation!
    if (auto cl_req = world_sim_.take_changelevel_request(); !cl_req.map_name.empty()) {
        pending_transition_.active = true;
        pending_transition_.req = cl_req;
        pending_transition_.player_vel_g = player_.velocity_goldsrc();
        pending_transition_.noclip = player_.is_noclip();
        pending_transition_.crouching = player_.is_crouching();
        pending_transition_.yaw_rad = cmd.yaw;

        const std::string bsp_rel = "maps/" + formats::to_lower_ascii(cl_req.map_name) + ".bsp";
        if (auto bytes = read_registered_asset(bsp_rel); bytes) {
            core::log_info("Engine", "trigger_changelevel -> " + bsp_rel +
                (cl_req.has_landmark ? (" (landmark=" + cl_req.landmark_name + ")") : ""));
            const auto dirs = active_asset_dirs_;
            (void)load_bsp_memory(bytes.value(), dirs, cl_req.map_name + ".bsp");
            return;
        } else {
            // Defer to platform loader (e.g. Android SAF assetUriIndex) while keeping pending_transition_ armed!
            external_changelevel_request_ = formats::to_lower_ascii(cl_req.map_name);
        }
    }

    if (step_compat_bridges_and_changelevel(cmd, dt)) {
        return;
    }

    // Sync multiplayer voice settings & drain incoming ADPCM voice packets into AudioEngine
    audio_.set_voice_scale(console_.get_float("voice_scale", 1.0f));
    if (net_server_.is_running()) {
        net_server_.set_move_params(player_.params());
        net_server_.set_voice_enabled(console_.get_bool("sv_voiceenable", true));
        net_server_.set_alltalk(console_.get_bool("sv_alltalk", false));
    }
    if (net_client_.is_connected()) {
        net_client_.tick(dt);
        if (console_.get_bool("voice_enable", true)) {
            for (const auto& vp : net_client_.consume_voice_packets()) {
                audio_.push_voice_pcm(vp.pcm_16k.data(), vp.pcm_16k.size(), 16000u, vp.sender_slot);
            }
        } else {
            (void)net_client_.consume_voice_packets();
        }
    }

    // Multiplayer Client Sync (100 Hz fixed-step 10ms UserCmds matching GoldSrc physics at any FPS)
    if (net_client_.state() != net::ClientConnState::Disconnected) {
        constexpr f32 kNetCmdStep = 0.01f; // 100 Hz exact 10 ms step (prevents high-FPS movement breakdown)
        if (cmd.jump) net_cmd_pending_buttons_ |= net::kBtnJump;
        if (cmd.fire) net_cmd_pending_buttons_ |= net::kBtnFire;
        if (cmd.alt_fire) net_cmd_pending_buttons_ |= net::kBtnAltFire;
        if (cmd.use) net_cmd_pending_buttons_ |= net::kBtnUse;
        if (cmd.reload) net_cmd_pending_buttons_ |= net::kBtnReload;
        net_cmd_accum_s_ = std::min(net_cmd_accum_s_ + dt, kNetCmdStep * 4.0f);
        while (net_cmd_accum_s_ >= kNetCmdStep) {
            net_cmd_accum_s_ -= kNetCmdStep;
            physics::MoveCommand net_cmd = cmd;
            net_cmd.jump = net_cmd.jump || ((net_cmd_pending_buttons_ & net::kBtnJump) != 0u);
            net_cmd.fire = net_cmd.fire || ((net_cmd_pending_buttons_ & net::kBtnFire) != 0u);
            net_cmd.alt_fire = net_cmd.alt_fire || ((net_cmd_pending_buttons_ & net::kBtnAltFire) != 0u);
            net_cmd.use = net_cmd.use || ((net_cmd_pending_buttons_ & net::kBtnUse) != 0u);
            net_cmd.reload = net_cmd.reload || ((net_cmd_pending_buttons_ & net::kBtnReload) != 0u);
            net_cmd_pending_buttons_ = 0u;
            net_client_.send_user_cmd(net_cmd, static_cast<u8>(active_net_weapon_id()), kNetCmdStep, net_clock_s_);
        }
        if (net_server_.is_running()) {
            net_server_.tick(collision_, net_clock_s_, 0.0f);
        }
        net_client_.poll(net_clock_s_);

        // Auto-load server map on connect if client is on a different map
        if (net_client_.is_connected() && !net_client_.server_map().empty()) {
            const std::string& srv_map = net_client_.server_map();
            const std::string srv_map_l = formats::to_lower_ascii(srv_map);
            if (srv_map_l != formats::to_lower_ascii(world_info_.map_name) &&
                srv_map_l != formats::to_lower_ascii(last_auto_loaded_server_map_)) {
                last_auto_loaded_server_map_ = srv_map;
                std::string target_l = srv_map_l;
                if (target_l.size() < 4 || target_l.substr(target_l.size() - 4) != ".bsp") {
                    target_l += ".bsp";
                }
                bool loaded_local = false;
                for (const auto& mp : discovered_maps_) {
                    if (formats::to_lower_ascii(mp.filename().string()) == target_l) {
                        if (load_bsp_file(mp)) {
                            loaded_local = true;
                        }
                        break;
                    }
                }
                if (!loaded_local) {
                    external_changelevel_request_ = srv_map;
                }
            }
        } else if (!net_client_.is_connected()) {
            last_auto_loaded_server_map_.clear();
        }

        // Apply replicated interactive world brush entities on remote clients
        if (!net_server_.is_running()) {
            const auto net_ents = net_client_.take_world_entity_states();
            if (!net_ents.empty()) {
                std::vector<world::ReplicatedBrushState> rep;
                rep.reserve(net_ents.size());
                for (const auto& we : net_ents) {
                    rep.push_back({
                        we.entity_index,
                        we.state,
                        (we.flags & 1u) != 0u,
                        static_cast<f32>(we.progress_q8) / 255.0f
                    });
                }
                world_sim_.apply_replicated_states(rep);
            }
        }

        net_client_.reconcile_local_player(player_, collision_);

        if (const auto* ls = net_client_.local_player_state(); ls != nullptr) {
            const int prev_hp = hud_health_;
            hud_health_ = static_cast<int>(ls->health);
            hud_suit_ = static_cast<int>(ls->armor);
            health_f_ = static_cast<f32>(hud_health_);
            suit_f_ = static_cast<f32>(hud_suit_);
            player_dead_ = (ls->flags & net::kStateAlive) == 0u;
            if (player_dead_) {
                stop_weapon_loop_sounds(false);
                weapons_.cancel_active_actions();
            }
            if (hud_health_ < prev_hp) {
                trigger_screen_flash(0.92f, 0.08f, 0.06f, 0.35f);
                play_sound_auto({"player/pl_pain2.wav", {}, false, 0.78f, 1.0f});
            }
        }

        drain_net_client_events();
    }

    audio_.update_listener(player_.eye_position_yup(), cmd.yaw, cmd.pitch);
}

void Engine::step_world_sound_fx_and_sentences(f32 dt) {
    for (const auto& sev : world_sim_.take_sound_events()) {
        if (sev.stop && sev.ambient_id > 0) {
            if (auto it = ambient_voices_.find(sev.ambient_id); it != ambient_voices_.end()) {
                audio_.stop_voice(it->second);
                ambient_voices_.erase(it);
            }
            continue;
        }
        if (ensure_sound_loaded(sev.sound_path)) {
            if (sev.ambient_id > 0 && sev.loop) {
                if (auto it = ambient_voices_.find(sev.ambient_id); it != ambient_voices_.end()) {
                    audio_.stop_voice(it->second);
                    ambient_voices_.erase(it);
                }
            }
            audio::SoundPlayDesc desc{};
            desc.clip_name = sev.sound_path;
            desc.position_yup = sev.position_yup;
            desc.spatial = sev.spatial;
            desc.volume = sev.volume;
            desc.pitch = sev.pitch;
            desc.loop = sev.loop;
            const u32 h = play_sound_auto(desc);
            if (h != 0u && sev.ambient_id > 0 && sev.loop) {
                ambient_voices_[sev.ambient_id] = h;
            }
        }
    }

    // Handle world FX events (env_explosion, env_shake, env_fade, env_beam/env_laser, env_spark)
    if (shake_timer_ > 0.0f) {
        shake_timer_ = std::max(0.0f, shake_timer_ - dt);
        if (shake_timer_ <= 0.0f) {
            shake_amplitude_ = 0.0f;
        }
    }
    for (const auto& fx : world_sim_.take_fx_events()) {
        const Vec3 pos_g = physics::BspCollisionWorld::yup_to_goldsrc(fx.position_yup);
        if (fx.kind == world::WorldFxKind::Explosion) {
            spawn_impact_sparks(pos_g, {0.0f, 0.0f, 1.0f}, 16);
            const std::string exp_sfx = ensure_sound_loaded("weapons/explode3.wav")
                ? "weapons/explode3.wav"
                : "weapons/cbar_hit1.wav";
            play_sound_auto({exp_sfx, fx.position_yup, true, 0.95f, 0.95f});
            shake_timer_ = std::max(shake_timer_, 0.65f);
            shake_amplitude_ = std::max(shake_amplitude_, std::clamp(fx.magnitude * 0.08f, 2.0f, 12.0f));
            if (fx.radius > 1.0f && fx.magnitude > 0.0f) {
                const Vec3 p_g = player_.origin_goldsrc();
                const f32 pd = std::sqrt(
                    (p_g.x - pos_g.x) * (p_g.x - pos_g.x) +
                    (p_g.y - pos_g.y) * (p_g.y - pos_g.y) +
                    (p_g.z - pos_g.z) * (p_g.z - pos_g.z)
                );
                if (pd < fx.radius) {
                    apply_damage(fx.magnitude * (1.0f - pd / fx.radius), false);
                }
                for (const auto& npc : world_sim_.npcs()) {
                    if (!npc.alive) continue;
                    const f32 nd = std::sqrt(
                        (npc.origin_goldsrc.x - pos_g.x) * (npc.origin_goldsrc.x - pos_g.x) +
                        (npc.origin_goldsrc.y - pos_g.y) * (npc.origin_goldsrc.y - pos_g.y) +
                        (npc.origin_goldsrc.z - pos_g.z) * (npc.origin_goldsrc.z - pos_g.z)
                    );
                    if (nd < fx.radius) {
                        (void)world_sim_.damage_npc(npc.id, fx.magnitude * (1.0f - nd / fx.radius));
                    }
                }
            }
        } else if (fx.kind == world::WorldFxKind::Shake) {
            shake_timer_ = std::max(shake_timer_, std::max(0.25f, fx.duration));
            shake_amplitude_ = std::max(shake_amplitude_, std::clamp(fx.magnitude, 1.0f, 16.0f));
        } else if (fx.kind == world::WorldFxKind::Fade) {
            trigger_screen_flash(
                static_cast<f32>(fx.color_r) / 255.0f,
                static_cast<f32>(fx.color_g) / 255.0f,
                static_cast<f32>(fx.color_b) / 255.0f,
                std::clamp(static_cast<f32>(fx.color_a) / 255.0f, 0.15f, 0.95f)
            );
        } else if (fx.kind == world::WorldFxKind::Beam) {
            BeamTrail bt{};
            bt.start_yup = fx.position_yup;
            bt.end_yup = fx.end_position_yup;
            bt.r = static_cast<f32>(fx.color_r) / 255.0f;
            bt.g = static_cast<f32>(fx.color_g) / 255.0f;
            bt.b = static_cast<f32>(fx.color_b) / 255.0f;
            bt.life = (fx.duration > 0.01f) ? fx.duration : 0.25f;
            bt.max_life = bt.life;
            beam_trails_.push_back(bt);
        } else if (fx.kind == world::WorldFxKind::Spark) {
            spawn_impact_sparks(pos_g, {0.0f, 0.0f, 1.0f}, 8);
            if (ensure_sound_loaded("buttons/spark1.wav")) {
                play_sound_auto({"buttons/spark1.wav", fx.position_yup, true, 0.75f, 1.0f});
            }
        }
    }

    if (world_sim_.take_weapon_strip_event()) {
        stop_weapon_loop_sounds(false);
        weapons_.cancel_active_actions();
        for (int wi = 0; wi < static_cast<int>(world::WeaponId::Count); ++wi) {
            const auto wid = static_cast<world::WeaponId>(wi);
            weapons_.set_slot_state(wid, wid == world::WeaponId::Crowbar, 0, 0);
        }
        weapons_.set_mp5_grenades(0);
        weapons_.select_weapon(world::WeaponId::Crowbar);
        upload_active_viewmodel();
    }

    for (const auto& sv : world_sim_.take_sentence_events()) {
        const std::string key = formats::to_lower_ascii(sv.sentence);
        const auto it = sentences_map_.find(key);
        if (it != sentences_map_.end()) {
            for (const auto& clip : it->second) {
                if (sentence_queue_.size() >= 64u) break;
                sentence_queue_.push_back({clip, sv.position_yup, sv.volume, sv.spatial});
            }
        }
    }
    if (sentence_wait_timer_ > 0.0f) {
        sentence_wait_timer_ = std::max(0.0f, sentence_wait_timer_ - dt);
    }
    if (sentence_wait_timer_ <= 0.0f && !sentence_queue_.empty()) {
        const auto next_clip = std::move(sentence_queue_.front());
        sentence_queue_.pop_front();
        if (ensure_sound_loaded(next_clip.clip_path)) {
            const std::string norm = normalize_sound_clip_path(next_clip.clip_path);
            audio::SoundPlayDesc desc{};
            desc.clip_name = norm;
            desc.position_yup = next_clip.position_yup;
            desc.spatial = next_clip.spatial;
            desc.volume = next_clip.volume;
            desc.max_distance = 1400.0f;
            (void)play_sound_auto(desc);
            const f32 measured = audio_.clip_duration_seconds(norm);
            const f32 dur_s = (measured > 0.0f) ? measured : 0.45f;
            sentence_wait_timer_ = std::max(0.08f, dur_s + 0.04f);
        }
    }

    // Push any moved or shattered brush entity vertices (doors, buttons, plats, breakables) to GPU
    if (device_) {
        for (const auto& slice : world_sim_.take_dirty_vertex_slices()) {
            scratch_gpu_verts_.resize(slice.vertices.size());
            for (std::size_t i = 0; i < slice.vertices.size(); ++i) {
                const auto& v = slice.vertices[i];
                scratch_gpu_verts_[i] = rhi::WorldVertexData{
                    {v.pos[0], v.pos[1], v.pos[2]},
                    {v.normal[0], v.normal[1], v.normal[2]},
                    {v.uv[0], v.uv[1]},
                    {v.lm_uv[0], v.lm_uv[1]},
                    v.flags
                };
            }
            device_->update_world_vertex_slice(slice.first_vertex, scratch_gpu_verts_);
        }
    }
}

bool Engine::step_compat_bridges_and_changelevel(const physics::MoveCommand& cmd, f32 dt) {
    // Tick GoldSrc C-ABI Server & Client game bridges if loaded
    if (server_bridge_.is_loaded()) {
        const Vec3 angles_deg{
            -cmd.pitch * 180.0f / math::kPi,
            90.0f - cmd.yaw * 180.0f / math::kPi,
            0.0f
        };
        server_bridge_.tick(dt, player_.origin_goldsrc(), angles_deg);

        for (const auto& msg : server_bridge_.take_user_messages()) {
            if (msg.name == "Health" && !msg.payload.empty()) {
                hud_health_ = static_cast<int>(msg.payload[0]);
                health_f_ = static_cast<f32>(hud_health_);
                if (hud_health_ == 0) {
                    player_dead_ = true;
                    flashlight_on_ = false;
                    stop_weapon_loop_sounds(false);
                    weapons_.cancel_active_actions();
                }
            } else if (msg.name == "Battery" && !msg.payload.empty()) {
                if (msg.payload.size() >= 2u) {
                    const i16 val = static_cast<i16>(
                        static_cast<u16>(msg.payload[0]) | (static_cast<u16>(msg.payload[1]) << 8u)
                    );
                    hud_suit_ = static_cast<int>(val);
                } else {
                    hud_suit_ = static_cast<int>(msg.payload[0]);
                }
                suit_f_ = static_cast<f32>(hud_suit_);
            }
            if (client_bridge_.is_loaded()) {
                client_bridge_.dispatch_user_message(msg.name, msg.payload);
            }
        }
    }

    if (!pending_changelevel_.empty()) {
        const std::string srv_map = std::move(pending_changelevel_);
        pending_changelevel_.clear();
        std::string clean_map = normalize_rel_key(srv_map);
        if (clean_map.starts_with("maps/")) {
            clean_map.erase(0, 5);
        }
        if (clean_map.ends_with(".bsp")) {
            clean_map.erase(clean_map.size() - 4);
        }
        if (!clean_map.empty()) {
            const std::string bsp_rel = "maps/" + clean_map + ".bsp";
            const std::string label = clean_map + ".bsp";

            std::optional<std::vector<u8>> bytes = read_registered_asset(bsp_rel);
            if (!bytes) {
                if (auto vfs_res = vfs_.read_file(bsp_rel); vfs_res) {
                    bytes = std::move(vfs_res).value();
                }
            }
            if (bytes) {
                core::log_info("Engine", "Changelevel -> " + bsp_rel);
                const auto dirs = active_asset_dirs_;
                auto res = load_bsp_memory(bytes.value(), dirs, label);
                if (!res) {
                    core::log_warn("Engine", "Changelevel failed for " + bsp_rel + ": " + res.error().message);
                } else {
                    return true;
                }
            } else {
                core::log_warn("Engine", "Changelevel target not found: " + bsp_rel);
            }
        }
    }

    if (client_bridge_.is_loaded()) {
        const Vec3 angles_deg{
            -cmd.pitch * 180.0f / math::kPi,
            90.0f - cmd.yaw * 180.0f / math::kPi,
            0.0f
        };
        client_bridge_.frame(
            static_cast<f64>(dt),
            player_.origin_goldsrc(),
            angles_deg,
            console_.get_float("default_fov", 90.0f)
        );
    }
    return false;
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

void Engine::resize(u32 width, u32 height) {
    if (initialized_ && device_) {
        device_->resize(width, height);
    }
    hud_.set_screen_size(static_cast<f32>(std::max(1u, width)), static_cast<f32>(std::max(1u, height)));
}

bool Engine::render_frame(const rhi::FrameInput& input) {
    if (!initialized_ || !device_) {
        return false;
    }
    if (main_menu_state_.visible || console_overlay_open_) {
        stop_weapon_loop_sounds(false);
    }

    const bool want_vsync = console_.get_bool("gl_vsync", false);
    if (device_->vsync_enabled() != want_vsync) {
        device_->set_vsync(want_vsync);
    }
    const bool want_linear = console_.get_bool("r_texture_filter", true);
    const f32 want_aniso = std::clamp(console_.get_float("r_anisotropy", 8.0f), 1.0f, 16.0f);
    if (device_->texture_filter_linear() != want_linear ||
        std::abs(device_->texture_anisotropy() - want_aniso) > 0.25f) {
        device_->set_texture_filter(want_linear, want_aniso);
    }
    {
        rhi::NeuralRenderConfig nr_cfg{};
        nr_cfg.enabled = false;
        device_->set_neural_render_config(nr_cfg);
    }

    rhi::FrameInput effective = input;
    effective.fov_degrees = console_.get_float("default_fov", 90.0f);
    effective.overbright_scale = std::clamp(console_.get_float("r_overbright", 1.85f), 0.5f, 3.0f);
    effective.enable_skybox = console_.get_bool("r_skybox", true);
    effective.lightstyles = world::evaluate_goldsrc_lightstyles(effective.time_seconds);
    if (console_.get_bool("r_fullbright", false)) {
        effective.fullbright_mode = true;
    }

    const auto cpu_frame_start = std::chrono::steady_clock::now();
    if (has_wall_frame_tp_) {
        const f32 wall_ms = std::chrono::duration<f32, std::milli>(cpu_frame_start - last_wall_frame_tp_).count();
        const f32 clamped_ms = std::clamp(wall_ms, 0.05f, 250.0f);
        const f32 inst_fps = 1000.0f / clamped_ms;
        smoothed_wall_fps_ = (smoothed_wall_fps_ <= 0.1f) ? inst_fps : (smoothed_wall_fps_ * 0.90f + inst_fps * 0.10f);
        if (frametime_ring_count_ < frametime_ring_ms_.size()) {
            frametime_ring_ms_[frametime_ring_count_++] = clamped_ms;
        } else {
            for (std::size_t k = 1u; k < frametime_ring_ms_.size(); ++k) {
                frametime_ring_ms_[k - 1u] = frametime_ring_ms_[k];
            }
            frametime_ring_ms_.back() = clamped_ms;
        }
    }
    last_wall_frame_tp_ = cpu_frame_start;
    has_wall_frame_tp_ = true;
    const auto disp_pre = device_->display_extent();
    const f32 aspect_pre = static_cast<f32>(std::max(1u, disp_pre.width)) /
                           static_cast<f32>(std::max(1u, disp_pre.height));
    // Apply CS 1.6 Spectator Camera override BEFORE PVS culling so 3rd-person / Free Look
    // computes BSP leaf visibility from the actual spectator camera position (#24).
    if (spec_cam_active_ && has_world_) {
        effective.use_free_camera = true;
        effective.camera_position = spec_cam_eye_yup_;
        effective.camera_yaw = spec_cam_yaw_;
        effective.camera_pitch = spec_cam_pitch_;
    }

    update_pvs_if_needed(effective.camera_position);
    update_animated_studios(effective.time_seconds);
    update_remote_player_meshes(effective, aspect_pre);
    upload_active_viewmodel();
    update_viewmodel_animation();
    last_frame_time_ = effective.time_seconds;

    // Populate 3D first-person viewmodel bob, recoil kick & reload dip (ModArsenal or HL1 WeaponArsenal)
    const bool mod_wep = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    const f32 bob_ph = mod_wep ? mod_arsenal_.bob_phase() : weapons_.bob_phase();
    const f32 bob_am = mod_wep ? mod_arsenal_.bob_amplitude() : weapons_.bob_amplitude();
    const f32 rec_off = mod_wep ? mod_arsenal_.recoil_offset() : weapons_.recoil_offset();
    const bool is_rld = mod_wep ? mod_arsenal_.is_reloading() : weapons_.is_reloading();
    const bool mflash = mod_wep ? mod_arsenal_.muzzle_flash_active() : weapons_.muzzle_flash_active();
    const f32 bob_x = std::cos(bob_ph) * bob_am * 0.42f;
    const f32 bob_y = -std::abs(std::sin(bob_ph)) * bob_am * 0.34f;
    const f32 reload_dip = is_rld ? -1.4f : 0.0f;
    const f32 recoil_z = rec_off * 26.0f;
    const f32 zoom_fov = mod_wep ? mod_arsenal_.zoom_fov() : weapons_.zoom_fov();
    if (zoom_fov > 1.0f && zoom_fov < 89.0f && !player_dead_) {
        effective.fov_degrees = zoom_fov;
    }
    const bool is_hl1_magnum = (!mod_wep && weapons_.active_weapon() == world::WeaponId::Magnum357);
    const bool sniper_scoped = (zoom_fov > 1.0f && zoom_fov <= 42.0f && !player_dead_ && !is_hl1_magnum);
    effective.draw_viewmodel = console_.get_bool("r_drawviewmodel", true) && !player_dead_ && !sniper_scoped;
    const bool dynamic_lights = console_.get_bool("r_dynamic", true);
    effective.muzzle_flash = mflash && dynamic_lights;
    effective.flashlight_on = flashlight_on_ && !player_dead_ && dynamic_lights;
    const f32 rh_sign = console_.get_bool("cl_righthand", true) ? 1.0f : -1.0f;
    const f32 vm_ox = console_.get_float("vm_offset_x", 0.0f) * rh_sign;
    const f32 vm_oy = console_.get_float("vm_offset_y", -1.0f);
    const f32 vm_oz = console_.get_float("vm_offset_z", 0.0f);
    effective.viewmodel_offset = {bob_x + vm_ox, bob_y + reload_dip + (active_vm_is_mdl_ ? vm_oy : 0.0f), recoil_z + vm_oz};
    effective.viewmodel_pitch_kick = rec_off * 2.2f;
    effective.viewmodel_fov_degrees = console_.get_float("vm_fov", 74.0f);
    constexpr f32 kDeg2Rad = math::kPi / 180.0f;
    effective.viewmodel_euler_radians = {
        console_.get_float("vm_pitch", 0.0f) * kDeg2Rad,
        console_.get_float("vm_yaw", 0.0f) * kDeg2Rad,
        console_.get_float("vm_roll", 0.0f) * kDeg2Rad
    };
    effective.viewmodel_scale = console_.get_float("vm_scale", 1.0f);

    // Build 2D Orthographic GoldSrc HUD, PC Main Menu & optional Console Overlay
    const auto disp = device_->display_extent();
    hud_.begin_frame(static_cast<f32>(std::max(1u, disp.width)), static_cast<f32>(std::max(1u, disp.height)));
    if (has_world_ && console_.get_bool("hud_draw", true)) {
        ui::HudStatusState st{};
        st.health = hud_health_;
        st.suit = hud_suit_;
        st.is_scoped = sniper_scoped;
        st.is_dead = player_dead_;
        st.mp_spectating = cs_spectating_ || spec_cam_active_;
        if (spec_cam_active_) {
            st.spectator_mode_label = (spec_cam_mode_ == SpectatorCamMode::FirstPerson)
                ? "FIRST PERSON"
                : ((spec_cam_mode_ == SpectatorCamMode::ThirdPerson) ? "CHASE CAM" : "FREE LOOK");
            st.spectator_target_name = spec_target_name_;
            st.spectator_target_hp = spec_target_hp_;
            st.spectator_target_team = spec_target_team_;
        }
        if (mod_wep) {
            const auto* mdef = mod_arsenal_.active_def();
            const auto* mslot = mod_arsenal_.active_slot_state();
            st.ammo_clip = mslot ? mslot->clip : 0;
            st.ammo_reserve = mslot ? mslot->reserve : 0;
            st.is_melee = mdef->melee;
            st.has_clip = (mdef->clip_size > 0);
            st.secondary_ammo = -1;
            st.charge_ratio = 0.0f;
            st.is_reloading = mod_arsenal_.is_reloading();
            st.muzzle_flash = mod_arsenal_.muzzle_flash_active();
            st.weapon_name = mdef->display_name;
            if (console_.get_bool("cl_dynamiccrosshair", true)) {
                st.crosshair_gap_px = mod_arsenal_.crosshair_gap();
            }
            if (mod_arsenal_.profile() == world::ModProfile::CounterStrike) {
                st.is_cstrike = true;
                st.has_helmet = cs_has_helmet_;
                st.has_defuse_kit = cs_has_defuse_kit_;
                st.player_team = cs_player_team_;
                st.player_yaw_rad = effective.camera_yaw;
                st.crosshair_green = true;
                st.show_money = true;
                st.money_amount = mod_arsenal_.money();
                if (mod_arsenal_.is_silenced()) st.weapon_mode_tag = "SILENCED";
                else if (mod_arsenal_.is_burst_mode()) st.weapon_mode_tag = "BURST (3X)";
                else if (zoom_fov > 1.0f && zoom_fov <= 20.0f) st.weapon_mode_tag = "ZOOM 6X";
                else if (zoom_fov > 1.0f && zoom_fov < 80.0f) st.weapon_mode_tag = "ZOOM 2X";
                const auto& rs = cs_round_.state();
                const int sec = std::max(0, static_cast<int>(std::ceil(rs.phase_timer_s)));
                st.cs_round_time_s = sec;
                st.cs_ct_score = rs.ct_score;
                st.cs_t_score = rs.t_score;
                st.cs_round_banner = rs.winner_banner;
                st.cs_bomb_planted = rs.bomb_planted || cs_match_.c4_planted();
                const Vec3 p_g = player_.origin_goldsrc();
                st.in_buyzone = console_.get_bool("mp_buyanywhere", false) || cs_match_.is_in_buyzone(p_g, cs_player_team_);
                st.in_bomb_site = cs_match_.is_in_bomb_site(p_g);
                st.has_c4 = cs_match_.player_has_c4();
                if (cs_match_.planting_active()) {
                    st.action_progress = cs_match_.plant_progress();
                    st.action_progress_label = "PLANTING C4...";
                } else if (cs_match_.defusing_active()) {
                    st.action_progress = cs_match_.defuse_progress();
                    st.action_progress_label = cs_has_defuse_kit_ ? "DEFUSING C4 (KIT)..." : "DEFUSING C4...";
                }
                for (const auto& h : cs_match_.hostages()) {
                    if (h.rescued) {
                        ++st.hostages_rescued;
                    } else if (h.alive) {
                        ++st.hostages_remaining;
                        st.radar_blips.push_back(ui::HudRadarBlip{
                            h.origin_g.x - p_g.x,
                            h.origin_g.y - p_g.y,
                            2u
                        });
                    }
                }
                for (const auto& bot : cs_match_.bots()) {
                    if (!bot.alive) continue;
                    if (bot.team == cs_player_team_) {
                        st.radar_blips.push_back(ui::HudRadarBlip{
                            bot.pos_g.x - p_g.x,
                            bot.pos_g.y - p_g.y,
                            0u
                        });
                    }
                }
                if (cs_match_.c4_planted()) {
                    st.radar_blips.push_back(ui::HudRadarBlip{
                        cs_match_.c4_pos_g().x - p_g.x,
                        cs_match_.c4_pos_g().y - p_g.y,
                        1u
                    });
                } else {
                    for (const auto& dw : cs_match_.dropped_weapons()) {
                        if (dw.is_c4) {
                            st.radar_blips.push_back(ui::HudRadarBlip{
                                dw.pos_g.x - p_g.x,
                                dw.pos_g.y - p_g.y,
                                1u
                            });
                        }
                    }
                }
                st.team_menu_open = team_menu_open_;
                st.team_menu_selected = team_menu_selected_;
                if (buy_menu_open_) {
                    st.buy_menu_open = true;
                    st.buy_menu_selected = buy_menu_selected_;
                    const std::string team_tag = (cs_player_team_ == 1) ? "TERRORIST" : "COUNTER-TERRORIST";
                    if (buy_menu_category_ == 0) {
                        st.buy_menu_title = "BUY MENU  ($" + std::to_string(mod_arsenal_.money()) + " - " + team_tag + ")";
                        st.buy_menu_items = {
                            "1. PISTOLS",
                            "2. SHOTGUNS",
                            "3. SMG",
                            "4. RIFLES",
                            "5. MACHINE GUNS",
                            "6. PRIMARY AMMO  ($60)",
                            "7. SECONDARY AMMO  ($60)",
                            "8. EQUIPMENT",
                            "0. EXIT"
                        };
                        st.buy_preview_name = "SELECT CATEGORY";
                        st.buy_preview_price = "$" + std::to_string(mod_arsenal_.money()) + " AVAILABLE";
                        st.buy_preview_clip = "PRESS 1-8 TO BUY";
                        hud_.set_has_preview_texture(false);
                    } else if (buy_menu_category_ == 8) {
                        st.buy_menu_title = "EQUIPMENT  ($" + std::to_string(mod_arsenal_.money()) + ")";
                        st.buy_menu_items = {
                            "1. KEVLAR VEST  ($650)",
                            "2. KEVLAR + HELMET  ($1000)",
                            "3. FLASHBANG  ($200)",
                            "4. HE GRENADE  ($300)",
                            "5. SMOKE GRENADE  ($300)"
                        };
                        if (cs_player_team_ == 2) {
                            st.buy_menu_items.push_back("6. DEFUSAL KIT  ($200)");
                            st.buy_menu_items.push_back("7. TACTICAL SHIELD  ($2200)");
                        }
                        st.buy_menu_items.push_back("0. BACK");
                        const int eq_count = (cs_player_team_ == 2) ? 7 : 5;
                        st.buy_preview_name = (buy_menu_selected_ >= 0 && buy_menu_selected_ < eq_count)
                            ? st.buy_menu_items[static_cast<std::size_t>(buy_menu_selected_)]
                            : "BACK TO CATEGORIES";
                        st.buy_preview_price = "$" + std::to_string(mod_arsenal_.money()) + " AVAILABLE";
                        hud_.set_has_preview_texture(false);
                    } else {
                        static constexpr const char* kCatNames[] = {"", "PISTOLS", "SHOTGUNS", "SMG", "RIFLES", "MACHINE GUNS"};
                        st.buy_menu_title = std::string(kCatNames[buy_menu_category_]) + "  ($" + std::to_string(mod_arsenal_.money()) + ")";
                        const auto bcat = mod_arsenal_.buy_catalog(cs_player_team_);
                        std::vector<const world::DynamicWeaponDef*> filtered;
                        for (const auto* d : bcat) {
                            if (cs_weapon_buy_category(*d) == buy_menu_category_) filtered.push_back(d);
                        }
                        for (std::size_t i = 0; i < filtered.size(); ++i) {
                            st.buy_menu_items.push_back(
                                std::to_string(i + 1) + ". " + filtered[i]->display_name +
                                "  ($" + std::to_string(filtered[i]->price) + ")"
                            );
                        }
                        st.buy_menu_items.push_back("0. BACK");
                        if (buy_menu_selected_ >= 0 && static_cast<std::size_t>(buy_menu_selected_) < filtered.size()) {
                            const auto* sel = filtered[static_cast<std::size_t>(buy_menu_selected_)];
                            st.buy_preview_name = sel->display_name;
                            st.buy_preview_price = "$" + std::to_string(sel->price);
                            st.buy_preview_clip = std::to_string(sel->clip_size) + " / " + std::to_string(sel->max_reserve);
                            st.buy_preview_caliber = std::to_string(static_cast<int>(sel->damage)) + " DMG";
                            st.buy_preview_origin = (sel->alt_mode == world::WeaponAltMode::SilencerToggle ? "SUPPRESSOR" : (sel->alt_mode == world::WeaponAltMode::BurstToggle ? "3-ROUND BURST" : ((sel->alt_mode == world::WeaponAltMode::SingleZoom || sel->alt_mode == world::WeaponAltMode::DualZoom) ? "OPTICAL SCOPE" : "STANDARD")));
                            update_buy_preview_texture(sel->classname);
                        } else {
                            hud_.set_has_preview_texture(false);
                        }
                    }
                }
            }
            // Populate authentic 1..5 multi-weapon buckets + legacy flat bar for CS 1.6
            const auto owned = mod_arsenal_.owned_weapons();
            for (u8 s = 1; s <= 5; ++s) {
                bool added_flat = false;
                for (u32 idx : owned) {
                    const auto& d = mod_arsenal_.catalog()[idx];
                    if (d.hud_slot == s) {
                        std::string spr = d.classname;
                        if (spr.rfind("weapon_", 0) == 0) spr = spr.substr(7);
                        f32 ratio = 1.0f;
                        if (!d.melee && d.clip_size > 0) {
                            const auto* sl = mod_arsenal_.slot_state(idx);
                            if (sl) {
                                const int tot = sl->clip + sl->reserve;
                                const int cap = std::max(1, d.clip_size + d.max_reserve);
                                ratio = std::clamp(static_cast<f32>(tot) / static_cast<f32>(cap), 0.0f, 1.0f);
                            }
                        }
                        const bool is_act = (idx == mod_arsenal_.active_index());
                        if (is_act) {
                            st.active_weapon_bucket = static_cast<int>(s - 1u);
                        }
                        st.weapon_buckets[static_cast<std::size_t>(s - 1u)].push_back(
                            ui::HudStatusState::WeaponBucketItem{d.display_name.substr(0, 12), spr, ratio, is_act}
                        );
                        if (!added_flat) {
                            if (is_act) {
                                st.active_slot_bar_index = static_cast<int>(st.weapon_slots_bar.size());
                            }
                            st.weapon_slots_bar.push_back("[" + std::to_string(s) + "] " + d.display_name.substr(0, 10));
                            st.weapon_slots_sprites.push_back(spr);
                            st.weapon_slots_ammo_ratio.push_back(ratio);
                            added_flat = true;
                        }
                    }
                }
            }
        } else {
            const auto& spec = weapons_.active_spec();
            const auto& slot = weapons_.slot(weapons_.active_weapon());
            st.ammo_clip = slot.clip;
            st.ammo_reserve = slot.reserve;
            st.is_melee = spec.melee;
            st.has_clip = (spec.clip_size > 0);
            st.secondary_ammo = (weapons_.active_weapon() == world::WeaponId::Mp5) ? weapons_.mp5_grenades() : -1;
            st.charge_ratio = weapons_.gauss_charge();
            st.is_reloading = weapons_.is_reloading();
            st.muzzle_flash = weapons_.muzzle_flash_active();
            st.weapon_name = spec.display_name;

            // Populate authentic HL1 1..5 multi-weapon buckets (all owned weapons grouped under their slot key!)
            static constexpr std::pair<world::WeaponId, const char*> kHl1Buckets[] = {
                {world::WeaponId::Crowbar, "weapon_crowbar"},
                {world::WeaponId::Handgun9mm, "weapon_9mmhandgun"},
                {world::WeaponId::Magnum357, "weapon_357"},
                {world::WeaponId::Mp5, "weapon_9mmar"},
                {world::WeaponId::Shotgun, "weapon_shotgun"},
                {world::WeaponId::Crossbow, "weapon_crossbow"},
                {world::WeaponId::Rpg, "weapon_rpg"},
                {world::WeaponId::Gauss, "weapon_gauss"},
                {world::WeaponId::Egon, "weapon_egon"},
                {world::WeaponId::HandGrenade, "weapon_handgrenade"},
                {world::WeaponId::Satchel, "weapon_satchel"},
            };
            for (const auto& [wid, spr_name] : kHl1Buckets) {
                const auto& wsl = weapons_.slot(wid);
                if (!wsl.owned) continue;
                const auto& wsp = world::weapon_spec(wid);
                f32 ratio = 1.0f;
                if (!wsp.melee && (wsp.clip_size > 0 || wsp.max_reserve > 0)) {
                    const int tot = std::max(0, wsl.clip) + std::max(0, wsl.reserve);
                    const int cap = std::max(1, wsp.clip_size + wsp.max_reserve);
                    ratio = std::clamp(static_cast<f32>(tot) / static_cast<f32>(cap), 0.0f, 1.0f);
                }
                const bool is_act = (wid == weapons_.active_weapon());
                const std::size_t b_idx = (wsp.hud_slot >= 1u && wsp.hud_slot <= 5u)
                                              ? static_cast<std::size_t>(wsp.hud_slot - 1u)
                                              : 0u;
                if (is_act) {
                    st.active_weapon_bucket = static_cast<int>(b_idx);
                    st.active_slot_bar_index = static_cast<int>(st.weapon_slots_bar.size());
                }
                st.weapon_buckets[b_idx].push_back(
                    ui::HudStatusState::WeaponBucketItem{std::string(wsp.display_name).substr(0, 12), spr_name, ratio, is_act}
                );
                st.weapon_slots_bar.push_back(std::string(wsp.display_name).substr(0, 12));
                st.weapon_slots_sprites.push_back(spr_name);
                st.weapon_slots_ammo_ratio.push_back(ratio);
            }
        }
        st.flash_r = flash_rgba_[0];
        st.flash_g = flash_rgba_[1];
        st.flash_b = flash_rgba_[2];
        st.flash_a = flash_rgba_[3];
        st.show_crosshair = console_.get_bool("crosshair", true) && !player_dead_;
        st.show_use_prompt = (mod_manifest_.kind != formats::ModKind::CounterStrike) && world_sim_.has_nearby_usable() && !player_dead_;
        st.on_ladder = player_.is_on_ladder();
        st.water_level = player_.water_level();
        st.noclip = player_.is_noclip();
        st.map_label = world_info_.map_name;
        st.is_multiplayer = net_client_.is_connected();
        st.chat_lines = chat_lines_;
        st.kill_feed = kill_feed_;
        st.kill_feed_entries.reserve(kill_feed_entries_.size());
        for (const auto& tke : kill_feed_entries_) {
            st.kill_feed_entries.push_back(tke.entry);
        }
        const bool is_hl1_dm = !st.is_cstrike && !is_hl1_campaign_map(world_info_.map_name);
        const bool bounty_active = cs_match_.is_bounty_coalition_active();
        const i32 bounty_target_id = bounty_active ? cs_match_.ai_squad(0u).bounty().target_entity_id : -1;
        st.bounty_coalition_active = bounty_active;
        st.show_scoreboard = scoreboard_open_ && (net_client_.is_connected() || st.is_cstrike || is_hl1_dm);
        st.voice_transmitting = voice_ptt_active_ && console_.get_bool("voice_enable", true);
        if (net_client_.is_connected()) {
            st.voice_speakers = net_client_.active_voice_speakers();
        }
        if (st.show_scoreboard && !net_client_.is_connected()) {
            st.scoreboard.push_back(ui::HudScoreEntry{
                console_.get_string("name", "Player"),
                local_cs_kills_, local_cs_deaths_, 0,
                st.is_cstrike ? cs_player_team_ : world::kCsTeamNone,
                true, player_dead_, false,
                bounty_active && bounty_target_id == 0
            });
            for (const auto& bot : cs_match_.bots()) {
                st.scoreboard.push_back(ui::HudScoreEntry{
                    bot.name, bot.kills, bot.deaths, 0,
                    st.is_cstrike ? bot.team : world::kCsTeamNone,
                    false, !bot.alive, true,
                    bounty_active && bounty_target_id == bot.id
                });
            }
            ui::sort_scoreboard_entries(st.scoreboard);
        }
        st.hitmarker_alpha = console_.get_bool("cl_hitmarker", false)
            ? std::clamp(hitmarker_timer_ / 0.25f, 0.0f, 1.0f)
            : 0.0f;
        st.hitmarker_kill = hitmarker_kill_;
        st.chat_input_open = chat_input_open_;
        st.chat_input_team = chat_input_team_;
        st.chat_input_text = chat_input_buffer_;
        if (st.is_multiplayer) {
            st.ping_ms = static_cast<int>(net_client_.ping_ms());
            const auto& ms = net_client_.match_state();
            if (ms.game_mode == net::GameMode::TeamDeathmatch) st.mp_mode_label = "TDM";
            else if (ms.game_mode == net::GameMode::Coop) st.mp_mode_label = "COOP";
            else st.mp_mode_label = "DM";
            st.mp_time_remaining_s = ms.time_remaining_s;
            st.mp_frag_limit = static_cast<int>(ms.frag_limit);
            st.mp_red_score = static_cast<int>(ms.red_score);
            st.mp_blue_score = static_cast<int>(ms.blue_score);
            st.mp_intermission = ms.intermission;
            st.mp_winner_name = ms.winner_name;
            if (const auto* ls = net_client_.local_player_state(); ls != nullptr) {
                st.frags = static_cast<int>(ls->frags);
                st.deaths = static_cast<int>(ls->deaths);
                st.mp_spectating = (ls->flags & net::kStateSpectating) != 0u;
                if (st.is_cstrike && !st.mp_spectating) {
                    if (ls->team == net::TeamId::Red) cs_player_team_ = 1u;
                    else if (ls->team == net::TeamId::Blue) cs_player_team_ = 2u;
                }
            }

            if (st.show_scoreboard) {
                for (const auto& p : net_client_.active_players()) {
                    st.scoreboard.push_back(ui::HudScoreEntry{
                        p.name, p.frags, p.deaths, static_cast<int>(p.ping_ms),
                        static_cast<u8>(p.team),
                        p.slot == net_client_.local_slot(),
                        false, false, false
                    });
                }
                if (net_server_.is_running()) {
                    for (const auto& bot : cs_match_.bots()) {
                        st.scoreboard.push_back(ui::HudScoreEntry{
                            bot.name, bot.kills, bot.deaths, 0,
                            st.is_cstrike ? bot.team : world::kCsTeamNone,
                            false, !bot.alive, true,
                            bounty_active && bounty_target_id == bot.id
                        });
                    }
                }
                ui::sort_scoreboard_entries(st.scoreboard);
            }
        }
        if (console_.get_bool("vm_debug", false)) {
            auto fmt1 = [](f32 v) {
                char b[24];
                std::snprintf(b, sizeof(b), "%.1f", v);
                return std::string(b);
            };
            st.debug_lines.push_back(
                "VM DEBUG: " + st.weapon_name +
                " (" + std::string(active_vm_is_mdl_ ? "MDL" : "PROC") + ") | F7 ROT | F8 DUMP"
            );
            if (!scratch_vm_gpu_.empty()) {
                f32 mnx = 1e9f, mny = 1e9f, mnz = 1e9f, mxx = -1e9f, mxy = -1e9f, mxz = -1e9f;
                for (const auto& v : scratch_vm_gpu_) {
                    mnx = std::min(mnx, v.pos[0]); mxx = std::max(mxx, v.pos[0]);
                    mny = std::min(mny, v.pos[1]); mxy = std::max(mxy, v.pos[1]);
                    mnz = std::min(mnz, v.pos[2]); mxz = std::max(mxz, v.pos[2]);
                }
                st.debug_lines.push_back(
                    "BBOX X[" + fmt1(mnx) + ".." + fmt1(mxx) +
                    "] Y[" + fmt1(mny) + ".." + fmt1(mxy) +
                    "] Z[" + fmt1(mnz) + ".." + fmt1(mxz) + "]"
                );
            }
            st.debug_lines.push_back(
                "ROT_MODE=" + std::to_string(active_vm_rot_mode_) +
                "  FOV=" + fmt1(effective.viewmodel_fov_degrees) +
                "  SCALE=" + fmt1(effective.viewmodel_scale) +
                "  OFS=(" + fmt1(vm_ox) + "," + fmt1(vm_oy) + "," + fmt1(vm_oz) + ")"
            );
            st.debug_lines.push_back(
                "EULER P=" + fmt1(console_.get_float("vm_pitch", 0.0f)) +
                " Y=" + fmt1(console_.get_float("vm_yaw", 0.0f)) +
                " R=" + fmt1(console_.get_float("vm_roll", 0.0f)) +
                " | ~ CONSOLE: vm_offset_y / vm_pitch / vm_yaw / vm_reset"
            );
        }
        const int hud_bot_dbg = static_cast<int>(console_.get_float("bot_debug", 0.0f));
        if (hud_bot_dbg > 0) {
            const auto& bots = cs_match_.bots();
            int alive_t = 0, alive_ct = 0;
            for (const auto& b : bots) {
                if (!b.alive) continue;
                if (b.team == world::kCsTeamT) ++alive_t; else ++alive_ct;
            }
            st.debug_lines.push_back(
                "BOT DEBUG (lvl=" + std::to_string(hud_bot_dbg) +
                ") | BOTS=" + std::to_string(bots.size()) +
                " (T:" + std::to_string(alive_t) + " CT:" + std::to_string(alive_ct) +
                ") | NAV_NODES=" + std::to_string(cs_match_.nav_node_count()) +
                " | DIFF=" + std::to_string(cs_match_.bot_settings().bot_difficulty)
            );
            const bool coal_active = cs_match_.is_bounty_coalition_active();
            const i32 coal_target = coal_active ? cs_match_.ai_squad(0u).bounty().target_entity_id : -1;
            if (coal_active) {
                std::array<ai::ClearedSectorRecord, ai::SquadBlackboard::kMaxClearedSectors> clr{};
                const std::size_t n_clr = cs_match_.ai_squad(0u).collect_cleared_sectors(
                    static_cast<f32>(net_clock_s_), clr, 12.0f
                );
                st.debug_lines.push_back(
                    "COALITION ACTIVE -> TARGET=" + std::to_string(coal_target) +
                    " (FRAGS=" + std::to_string(cs_match_.ai_squad(0u).bounty().target_frags) +
                    " LEAD=+" + std::to_string(cs_match_.ai_squad(0u).bounty().target_lead) +
                    " CLEARED_SECTORS=" + std::to_string(n_clr) + ")"
                );
            }
            int shown = 0;
            for (const auto& b : bots) {
                if (!b.alive || shown >= 16) continue;
                const f32 spd_xy = std::sqrt(b.vel_g.x * b.vel_g.x + b.vel_g.y * b.vel_g.y);
                const char* state_lbl = "NAV";
                if (b.reload_timer > 0.0f) state_lbl = "RELOAD";
                else if (b.cached_enemy_visible) state_lbl = (coal_active && b.id != coal_target) ? "HUNT-LOS" : "COMBAT";
                else if (coal_active && b.id != coal_target) state_lbl = "SEARCH";
                else if (b.investigate_timer > 0.0f) state_lbl = "SOUND";
                char line[192];
                std::snprintf(
                    line, sizeof(line),
                    "#%-2d %-9.9s %-10.10s HP:%3.0f SPD:%3.0f WP:%2zu/%-2zu %-8s%s",
                    b.id,
                    b.name.c_str(),
                    b.weapon_name.c_str(),
                    b.health,
                    spd_xy,
                    b.nav_path_idx,
                    b.nav_path.size(),
                    state_lbl,
                    b.stuck_timer > 0.35f ? " [STUCK]" : ""
                );
                st.debug_lines.emplace_back(line);
                ++shown;
            }
        }
        st.show_fps_counter = console_.get_bool("cl_showfps", false);
        st.current_fps = smoothed_wall_fps_;
        const std::string_view backend_sv = rhi::to_string(device_->info().backend);
        const int ng_mode = std::clamp(static_cast<int>(console_.get_float("net_graph", 0.0f) + 0.5f), 0, 3);
        if (ng_mode > 0) {
            const auto fstats = device_->last_frame_stats();
            st.show_net_graph = true;
            st.net_graph_mode = ng_mode;
            st.net_graph_frametimes_ms = frametime_ring_ms_;
            st.net_graph_sample_count = frametime_ring_count_;
            char l1[144], l2[144], l3[144];
            const f32 disp_fps = (smoothed_wall_fps_ > 0.1f) ? smoothed_wall_fps_ : ((cpu_frame_ms_ > 0.01f) ? (1000.0f / cpu_frame_ms_) : 0.0f);
            std::snprintf(l1, sizeof(l1), "FPS: %.0f  MS: %.2f  RHI: %.*s%s",
                          disp_fps, cpu_frame_ms_,
                          static_cast<int>(backend_sv.size()), backend_sv.data(),
                          "");
            if (net_client_.is_connected()) {
                const auto ng = net_client_.net_graph_stats();
                std::snprintf(l2, sizeof(l2), "IN:%.1fKB/s OUT:%.1fKB/s PING:%ums LOSS:%.1f%%",
                              ng.in_kbps, ng.out_kbps, ng.ping_ms, ng.packet_loss_pct);
                std::snprintf(l3, sizeof(l3), "INTERP:%.0fms SNAP:%.0fHz(%u) DRAWS:%u TRIS:%.1fk",
                              ng.interp_ms, ng.snap_rate_hz, ng.buffered_snaps,
                              fstats.draw_calls, static_cast<f32>(fstats.triangles) * 0.001f);
            } else {
                std::snprintf(l2, sizeof(l2), "LOCAL  BOTS:%zu  DRAWS:%u  TRIS:%.1fk",
                              cs_match_.bots().size(), fstats.draw_calls,
                              static_cast<f32>(fstats.triangles) * 0.001f);
                std::snprintf(l3, sizeof(l3), "WORLD:%u  DYN:%u  CULLED:%u",
                              fstats.world_batches, fstats.dyn_batches, last_culled_entities_);
            }
            st.net_graph_line1 = l1;
            st.net_graph_line2 = l2;
            st.net_graph_line3 = l3;
        }
        if (console_.get_bool("r_speeds", false)) {
            const auto fstats = device_->last_frame_stats();
            char rbuf[192];
            std::snprintf(
                rbuf, sizeof(rbuf),
                "R_SPEEDS [%.*s%s]: %.2fms | DRAWS: %u (W:%u D:%u) | TRIS: %.1fk | CULLED: %u",
                static_cast<int>(backend_sv.size()), backend_sv.data(),
                "",
                cpu_frame_ms_,
                fstats.draw_calls,
                fstats.world_batches,
                fstats.dyn_batches,
                static_cast<f32>(fstats.triangles) * 0.001f,
                last_culled_entities_
            );
            st.debug_lines.push_back(rbuf);
        }
        hud_.draw_goldsrc_hud(st);

        if (client_bridge_.is_loaded()) {
            client_bridge_.redraw(effective.time_seconds);
        }
    }
    if (launcher_state_.visible) {
        hud_.draw_launcher(launcher_state_);
    } else if (main_menu_state_.visible) {
        hud_.draw_main_menu(main_menu_state_);
    }
    if (create_server_dialog_.visible) {
        ui::draw_create_server_dialog(hud_, create_server_dialog_);
    }
    if (server_browser_dialog_.visible) {
        ui::draw_server_browser_dialog(hud_, server_browser_dialog_);
    }
    if (friends_dialog_.visible) {
        ui::draw_friends_dialog(hud_, friends_dialog_);
    }
    if (invite_toast_.visible) {
        ui::draw_invite_toast(hud_, invite_toast_);
    }
    if (console_overlay_open_) {
        hud_.draw_console_overlay(console_.history(), console_input_);
    }

    const auto& hud_v = hud_.vertices();
    scratch_hud_verts_.clear();
    scratch_hud_verts_.reserve(hud_v.size());
    for (const auto& v : hud_v) {
        scratch_hud_verts_.push_back(rhi::HudVertexData{
            {v.pos[0], v.pos[1]},
            {v.uv[0], v.uv[1]},
            {v.color[0], v.color[1], v.color[2], v.color[3]}
        });
    }
    device_->update_hud_vertices(scratch_hud_verts_);
    const auto& hud_b = hud_.batches();
    scratch_hud_batches_.clear();
    scratch_hud_batches_.reserve(hud_b.size());
    for (const auto& b : hud_b) {
        scratch_hud_batches_.push_back(rhi::HudDrawBatch{
            b.first_vertex,
            b.vertex_count,
            static_cast<rhi::UiTextureSlot>(b.texture),
            b.additive
        });
    }
    device_->update_hud_batches(scratch_hud_batches_);

    const bool ok = device_->render_demo_frame(effective);
    const f32 frame_ms = std::chrono::duration<f32, std::milli>(
        std::chrono::steady_clock::now() - cpu_frame_start
    ).count();
    cpu_frame_ms_ = (cpu_frame_ms_ <= 0.001f) ? frame_ms : (cpu_frame_ms_ * 0.88f + frame_ms * 0.12f);
    if (ok) {
        ++frame_index_;
    }
    return ok;
}

void Engine::tick_once() {
    rhi::FrameInput input{};
    input.time_seconds = static_cast<f32>(frame_index_) * (1.0f / 60.0f);
    input.use_free_camera = has_world_;
    input.camera_position = player_.eye_position_yup();
    (void)render_frame(input);
}

void Engine::shutdown() {
    if (!initialized_) {
        return;
    }

    lan_scanner_.stop();
    master_client_.stop();
    disconnect_multiplayer();
    jobs_.wait_idle();
    client_bridge_.unload();
    server_bridge_.unload();
    client_host_.reset();
    server_host_.reset();
    stop_weapon_loop_sounds(false);
    audio_.shutdown();
    loaded_entities_.clear();
    sparks_.clear();
    bullet_decals_.clear();
    decal_write_idx_ = 0;
    decals_dirty_ = false;
    world_sim_.clear();
    if (device_) {
        device_->wait_idle();
        device_.reset();
    }
    collision_.clear();
    animated_studios_.clear();
    static_pickup_props_.clear();
    full_world_indices_.clear();
    full_world_batches_.clear();
    world_pvs_ = {};
    pending_changelevel_.clear();
    projectiles_.clear();
    beam_trails_.clear();
    rpg_laser_dot_visible_ = false;
    pending_transition_ = {};
    pending_save_state_.clear();
    pending_save_map_.clear();
    chat_lines_.clear();
    clear_kill_feed();
    external_changelevel_request_.clear();
    last_auto_loaded_server_map_.clear();
    flashlight_on_ = false;
    flashlight_battery_ = 100.0f;
    console_input_.clear();
    {
        std::scoped_lock lock(asset_mutex_);
        uploaded_vm_weapon_ = world::WeaponId::Count;
        remote_player_mdl_dirty_ = true;
    }
    active_vm_is_mdl_ = false;
    active_vm_mdl_ = {};
    initialized_ = false;
    has_world_ = false;
    core::log_info("Engine", "Engine shutdown complete after " + std::to_string(frame_index_) + " frames.");
}


std::string Engine::serialize_save_state() const {
    std::ostringstream oss;
    oss << "GSR_SAVE_V1\n";
    oss << "map " << (world_info_.map_name.empty() ? "gsr_testchamber.bsp" : world_info_.map_name) << '\n';
    const Vec3 pos = player_.origin_goldsrc();
    const Vec3 vel = player_.velocity_goldsrc();
    oss << "player_pos " << pos.x << ' ' << pos.y << ' ' << pos.z << '\n';
    oss << "player_vel " << vel.x << ' ' << vel.y << ' ' << vel.z << '\n';
    oss << "player_view " << last_view_yaw_ << ' ' << last_view_pitch_ << '\n';
    oss << "player_flags " << (player_.is_noclip() ? 1 : 0) << ' '
        << (player_.is_crouching() ? 1 : 0) << ' '
        << (player_dead_ ? 1 : 0) << '\n';
    oss << "vitals " << health_f_ << ' ' << suit_f_ << '\n';
    oss << "has_suit " << (has_suit_ ? 1 : 0) << '\n';
    oss << "flashlight " << (flashlight_on_ ? 1 : 0) << ' ' << flashlight_battery_ << '\n';
    oss << "secondary_ammo " << weapons_.mp5_grenades() << '\n';
    oss << "active_weapon " << static_cast<int>(weapons_.active_weapon()) << '\n';
    for (int i = 0; i < static_cast<int>(world::WeaponId::Count); ++i) {
        const auto& sl = weapons_.slot(static_cast<world::WeaponId>(i));
        oss << "weapon " << i << ' ' << (sl.owned ? 1 : 0) << ' ' << sl.clip << ' ' << sl.reserve << '\n';
    }
    std::string world_str;
    world_sim_.serialize_state(world_str);
    oss << world_str;
    return oss.str();
}

Result<bool> Engine::deserialize_save_state(std::string_view data) {
    std::istringstream iss{std::string(data)};
    std::string header;
    if (!std::getline(iss, header) || header.rfind("GSR_SAVE_V1", 0) != 0) {
        return Error{"Invalid or unsupported save file format"};
    }

    std::string saved_map;
    Vec3 pos = player_.origin_goldsrc();
    Vec3 vel = player_.velocity_goldsrc();
    f32 yaw = last_view_yaw_, pitch = last_view_pitch_;
    int noclip = player_.is_noclip() ? 1 : 0;
    int crouch = player_.is_crouching() ? 1 : 0;
    int dead = player_dead_ ? 1 : 0;
    f32 hp = health_f_, suit = suit_f_;
    int has_suit_val = has_suit_ ? 1 : 0;
    int fl_on = flashlight_on_ ? 1 : 0;
    f32 fl_bat = flashlight_battery_;
    int sec_ammo = weapons_.mp5_grenades();
    int active_w = static_cast<int>(weapons_.active_weapon());

    std::string line;
    std::string world_lines;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        std::string tag;
        ls >> tag;
        if (tag == "map") {
            ls >> saved_map;
        } else if (tag == "player_pos") {
            ls >> pos.x >> pos.y >> pos.z;
        } else if (tag == "player_vel") {
            ls >> vel.x >> vel.y >> vel.z;
        } else if (tag == "player_view") {
            ls >> yaw >> pitch;
        } else if (tag == "player_flags") {
            ls >> noclip >> crouch >> dead;
        } else if (tag == "vitals") {
            ls >> hp >> suit;
        } else if (tag == "has_suit") {
            ls >> has_suit_val;
        } else if (tag == "flashlight") {
            ls >> fl_on >> fl_bat;
        } else if (tag == "secondary_ammo") {
            ls >> sec_ammo;
        } else if (tag == "active_weapon") {
            ls >> active_w;
        } else if (tag == "weapon") {
            int idx = 0, owned = 0, clip = 0, res = 0;
            if (ls >> idx >> owned >> clip >> res && idx >= 0 && idx < static_cast<int>(world::WeaponId::Count)) {
                weapons_.set_slot_state(static_cast<world::WeaponId>(idx), owned != 0, clip, res);
            }
        } else {
            world_lines += line;
            world_lines += '\n';
        }
    }

    if (!saved_map.empty() && !world_info_.map_name.empty() &&
        formats::to_lower_ascii(saved_map) != formats::to_lower_ascii(world_info_.map_name)) {
        return Error{"Save file is for map '" + saved_map + "', not '" + world_info_.map_name + "'"};
    }

    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
        !std::isfinite(vel.x) || !std::isfinite(vel.y) || !std::isfinite(vel.z) ||
        !std::isfinite(yaw) || !std::isfinite(pitch) ||
        !std::isfinite(hp) || !std::isfinite(suit) || !std::isfinite(fl_bat)) {
        return Error{"Corrupted save state: non-finite numeric value"};
    }

    player_.restore_state_goldsrc(pos, vel, noclip != 0, crouch != 0);
    last_view_yaw_ = yaw;
    last_view_pitch_ = pitch;
    restored_view_yaw_ = yaw;
    restored_view_pitch_ = pitch;
    has_restored_view_angles_ = true;

    health_f_ = std::clamp(hp, 0.0f, 100.0f);
    suit_f_ = std::clamp(suit, 0.0f, 100.0f);
    hud_health_ = static_cast<int>(std::round(health_f_));
    hud_suit_ = static_cast<int>(std::round(suit_f_));
    has_suit_ = (has_suit_val != 0);
    player_dead_ = (dead != 0) || (health_f_ <= 0.0f);
    flashlight_on_ = !player_dead_ && (fl_on != 0);
    flashlight_battery_ = std::clamp(fl_bat, 0.0f, 100.0f);
    weapons_.set_mp5_grenades(std::max(0, sec_ammo));
    drown_timer_ = 0.0f;
    stop_weapon_loop_sounds(false);
    weapons_.cancel_active_actions();

    projectiles_.clear();
    beam_trails_.clear();
    sparks_.clear();
    bullet_decals_.clear();
    decal_write_idx_ = 0;
    decals_dirty_ = false;
    explosions_.clear();

    if (active_w >= 0 && active_w < static_cast<int>(world::WeaponId::Count)) {
        weapons_.select_weapon(static_cast<world::WeaponId>(active_w));
        upload_active_viewmodel();
    }

    world_sim_.deserialize_state(world_lines);
    collision_.set_dynamic_solids(world_sim_.collect_solid_boxes());
    if (device_) {
        device_->update_dynamic_sprites({});
        device_->update_decals({});
        for (const auto& slice : world_sim_.take_dirty_vertex_slices()) {
            std::vector<rhi::WorldVertexData> gv;
            gv.reserve(slice.vertices.size());
            for (const auto& v : slice.vertices) {
                gv.push_back(rhi::WorldVertexData{
                    {v.pos[0], v.pos[1], v.pos[2]},
                    {v.normal[0], v.normal[1], v.normal[2]},
                    {v.uv[0], v.uv[1]},
                    {v.lm_uv[0], v.lm_uv[1]},
                    v.flags
                });
            }
            device_->update_world_vertex_slice(slice.first_vertex, gv);
        }
    }
    trigger_screen_flash(0.25f, 0.72f, 0.95f, 0.25f);
    return true;
}

bool Engine::take_restored_view_angles(f32& out_yaw_rad, f32& out_pitch_rad) noexcept {
    if (!has_restored_view_angles_) return false;
    out_yaw_rad = restored_view_yaw_;
    out_pitch_rad = restored_view_pitch_;
    has_restored_view_angles_ = false;
    return true;
}

Result<bool> Engine::save_game(std::string_view slot) {
    if (!has_world_) {
        return Error{"No map loaded to save"};
    }
    std::string clean_slot;
    for (char c : slot) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            clean_slot.push_back(c);
        }
    }
    if (clean_slot.empty()) clean_slot = "quicksave";

    std::error_code ec;
    std::filesystem::create_directories(save_dir_, ec);
    const std::filesystem::path file_path = save_dir_ / (clean_slot + ".gsrsave");
    std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return Error{"Could not write save file: " + file_path.string()};
    }
    const std::string payload = serialize_save_state();
    ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    if (!ofs.good()) {
        return Error{"I/O error writing save file"};
    }
    trigger_screen_flash(0.95f, 0.72f, 0.20f, 0.22f);
    core::log_info("SaveLoad", "Saved game to " + file_path.string());
    return true;
}

bool Engine::has_save_slot(std::string_view slot) const {
    std::string clean_slot;
    for (char c : slot) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            clean_slot.push_back(c);
        }
    }
    if (clean_slot.empty()) clean_slot = "quicksave";
    std::error_code ec;
    return std::filesystem::is_regular_file(save_dir_ / (clean_slot + ".gsrsave"), ec);
}

Result<bool> Engine::load_game(std::string_view slot) {
    std::string clean_slot;
    for (char c : slot) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            clean_slot.push_back(c);
        }
    }
    if (clean_slot.empty()) clean_slot = "quicksave";

    const std::filesystem::path file_path = save_dir_ / (clean_slot + ".gsrsave");
    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs) {
        return Error{"Save slot not found: " + clean_slot};
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string payload = ss.str();

    // Check if save targets a different map than currently loaded
    std::string saved_map;
    {
        std::istringstream iss(payload);
        std::string line;
        while (std::getline(iss, line)) {
            if (line.rfind("map ", 0) == 0) {
                saved_map = line.substr(4);
                break;
            }
        }
    }

    if (!saved_map.empty() &&
        (!has_world_ || formats::to_lower_ascii(saved_map) != formats::to_lower_ascii(world_info_.map_name))) {
        pending_save_state_ = payload;
        pending_save_map_ = saved_map;
        // Try loading directly from discovered maps on Desktop, else request external changelevel (Android SAF)
        const std::string target_l = formats::to_lower_ascii(saved_map);
        for (const auto& mp : discovered_maps_) {
            if (formats::to_lower_ascii(mp.filename().string()) == target_l) {
                auto lr = load_bsp_file(mp);
                if (lr) return true;
            }
        }
        if (target_l == "gsr_testchamber.bsp") {
            auto lr = load_bundled_testchamber();
            if (lr) return true;
        }
        external_changelevel_request_ = saved_map;
        return true;
    }

    return deserialize_save_state(payload);
}

} // namespace gsr::runtime
