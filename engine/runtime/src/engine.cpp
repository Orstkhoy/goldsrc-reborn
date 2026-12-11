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
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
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
    if (!data.empty() &&
        !stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) {
        return Error{"Failed reading file: " + path.string()};
    }
    return data;
}

void merge_wad_bytes(
    std::span<const u8> wad_bytes,
    std::string_view label,
    std::unordered_map<std::string, formats::DecodedTexture>& out_textures
) {
    auto tex_res = formats::decode_wad3_textures(wad_bytes);
    if (!tex_res) {
        return;
    }

    std::size_t added = 0;
    for (auto& tex : tex_res.value()) {
        const std::string key = formats::to_lower_ascii(tex.name);
        if (!key.empty() && out_textures.find(key) == out_textures.end()) {
            out_textures.emplace(key, std::move(tex));
            ++added;
        }
    }
    if (added > 0) {
        core::log_info("WAD3", "Loaded " + std::to_string(added) + " textures from " + std::string(label));
    }
}

void scan_wads_in_directory(
    const std::filesystem::path& dir,
    std::unordered_map<std::string, formats::DecodedTexture>& out_textures
) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec) || ec) {
        return;
    }

    ec.clear();
    std::filesystem::directory_iterator it(
        dir,
        std::filesystem::directory_options::skip_permission_denied,
        ec
    );
    if (ec) {
        return;
    }

    const std::filesystem::directory_iterator end_it;
    while (it != end_it) {
        std::error_code entry_ec;
        if (it->is_regular_file(entry_ec) && !entry_ec) {
            const auto path = it->path();
            const std::string ext = formats::to_lower_ascii(path.extension().string());
            if (ext == ".wad") {
                auto bytes_res = read_host_file(path);
                if (bytes_res) {
                    merge_wad_bytes(bytes_res.value(), path.filename().string(), out_textures);
                }
            }
        }
        it.increment(ec);
        if (ec) {
            break;
        }
    }
}

std::optional<std::filesystem::path> resolve_path_case_insensitive(
    const std::filesystem::path& root,
    std::string_view relative_path
) {
    std::error_code ec;
    std::string cleaned(relative_path);
    std::replace(cleaned.begin(), cleaned.end(), '\\', '/');
    while (!cleaned.empty() && cleaned.front() == '/') {
        cleaned.erase(cleaned.begin());
    }
    if (cleaned.empty() || cleaned.find(':') != std::string::npos) {
        return std::nullopt;
    }

    const std::filesystem::path rel = std::filesystem::path(cleaned).lexically_normal();
    if (rel.empty() || rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) {
        return std::nullopt;
    }
    if (*rel.begin() == "..") {
        return std::nullopt;
    }

    const auto direct = root / rel;
    if (std::filesystem::is_regular_file(direct, ec) && !ec) {
        return direct;
    }

    ec.clear();
    std::filesystem::path current = root;
    if (!std::filesystem::is_directory(current, ec) || ec) {
        return std::nullopt;
    }

    for (const auto& part : rel) {
        const std::string wanted = formats::to_lower_ascii(part.string());
        std::filesystem::path exact = current / part;
        ec.clear();
        if (std::filesystem::exists(exact, ec) && !ec) {
            current = std::move(exact);
            continue;
        }

        ec.clear();
        std::filesystem::directory_iterator it(
            current,
            std::filesystem::directory_options::skip_permission_denied,
            ec
        );
        if (ec) {
            return std::nullopt;
        }

        bool matched = false;
        const std::filesystem::directory_iterator end_it;
        while (it != end_it) {
            const auto entry_path = it->path();
            if (formats::to_lower_ascii(entry_path.filename().string()) == wanted) {
                current = entry_path;
                matched = true;
                break;
            }
            it.increment(ec);
            if (ec) {
                break;
            }
        }
        if (!matched) {
            return std::nullopt;
        }
    }

    ec.clear();
    if (std::filesystem::is_regular_file(current, ec) && !ec) {
        return current;
    }
    return std::nullopt;
}

Vec3 vec_add(Vec3 a, Vec3 b) noexcept {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3 vec_scale(Vec3 a, f32 s) noexcept {
    return {a.x * s, a.y * s, a.z * s};
}

bool ends_with_ci(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size()) {
        return false;
    }
    const std::string tail = formats::to_lower_ascii(text.substr(text.size() - suffix.size()));
    return tail == formats::to_lower_ascii(suffix);
}

} // namespace

Engine::Engine() : console_(cvars_) {}

Engine::~Engine() {
    shutdown();
}

void Engine::register_builtin_cvars_and_commands() {
    cvars_.register_cvar(
        core::CVarDesc{
            "sv_gravity",
            "800",
            "World gravity in GoldSrc units/s^2 (default 800)",
            core::cvar_flag(core::CVarFlags::Archive),
            -2000.0f,
            10000.0f
        },
        [this](std::string_view, std::string_view) {
            player_.set_gravity(cvars_.get_float("sv_gravity", 800.0f));
        }
    );

    cvars_.register_cvar(core::CVarDesc{
        "r_fullbright",
        "0",
        "Render world and models without lightmap darkening (0/1)",
        core::cvar_flag(core::CVarFlags::Archive),
        0.0f,
        1.0f
    });

    cvars_.register_cvar(core::CVarDesc{
        "r_overbright",
        "1",
        "Classic GoldSrc lightmap overbright (0=off/1.0x, 1=classic/1.85x, >1=custom scale)",
        core::cvar_flag(core::CVarFlags::Archive),
        0.0f,
        4.0f
    });

    cvars_.register_cvar(core::CVarDesc{
        "cl_showpos",
        "0",
        "Display player position, view angles, and horizontal speed in HUD (0/1)",
        core::cvar_flag(core::CVarFlags::Archive),
        0.0f,
        1.0f
    });

    cvars_.register_cvar(
        core::CVarDesc{
            "r_novis",
            "0",
            "Disable BSP PVS visibility culling (0=PVS on, 1=draw all leaves)",
            0,
            0.0f,
            1.0f
        },
        [this](std::string_view, std::string_view) {
            pvs_dirty_ = true;
        }
    );

    console_.register_command(
        "noclip",
        "Toggle noclip fly-through mode, or pass 0/1",
        [this](std::span<const std::string_view> args, core::Console& con) {
            bool target = !player_.is_noclip();
            if (args.size() >= 2) {
                const std::string arg = formats::to_lower_ascii(args[1]);
                if (arg == "0" || arg == "false" || arg == "off") {
                    target = false;
                } else if (arg == "1" || arg == "true" || arg == "on") {
                    target = true;
                }
            }
            player_.set_noclip(target);
            con.print(target ? "noclip ON" : "noclip OFF");
        }
    );

    console_.register_command(
        "map",
        "Load a GoldSrc BSP map (e.g. map gsr_testchamber or map c1a0)",
        [this](std::span<const std::string_view> args, core::Console& con) {
            if (args.size() < 2 || args[1].empty()) {
                con.print("Usage: map <mapname>");
                return;
            }
            const std::string raw_name(args[1]);
            const std::string lower_name = formats::to_lower_ascii(raw_name);
            if (lower_name == "gsr_testchamber" || lower_name == "gsr_testchamber.bsp") {
                auto res = load_bundled_testchamber();
                if (!res) {
                    con.print("Failed loading gsr_testchamber: " + res.error().message);
                } else {
                    con.print("Loaded bundled map: " + res.value().map_name);
                }
                return;
            }

            const std::string with_ext = ends_with_ci(raw_name, ".bsp") ? raw_name : (raw_name + ".bsp");
            std::vector<std::string> vfs_candidates = {
                "maps/" + with_ext,
                with_ext
            };

            std::vector<std::filesystem::path> search_dirs = {
                base_path_ / game_dir_,
                base_path_ / "valve",
                base_path_
            };

            for (const auto& candidate : vfs_candidates) {
                auto vfs_res = vfs_.read_file(candidate);
                if (vfs_res) {
                    const std::string label = std::filesystem::path(with_ext).filename().string();
                    auto load_res = load_bsp_memory(vfs_res.value(), search_dirs, label);
                    if (!load_res) {
                        con.print("Failed loading map \"" + raw_name + "\": " + load_res.error().message);
                    } else {
                        con.print("Loaded map: " + load_res.value().map_name);
                    }
                    return;
                }
            }

            // Host filesystem fallback (e.g. direct path passed to map command on desktop)
            const std::filesystem::path direct_path(with_ext);
            std::error_code ec;
            if (std::filesystem::is_regular_file(direct_path, ec) && !ec) {
                auto load_res = load_bsp_file(direct_path);
                if (!load_res) {
                    con.print("Failed loading map \"" + raw_name + "\": " + load_res.error().message);
                } else {
                    con.print("Loaded map: " + load_res.value().map_name);
                }
                return;
            }

            con.print("Map not found in VFS or disk: " + with_ext);
        }
    );

    console_.register_command(
        "status",
        "Print loaded map, PVS, skybox, model, sprite, and player state",
        [this](std::span<const std::string_view>, core::Console& con) {
            const Vec3 pos = player_.origin_goldsrc();
            char buf[256];
            std::snprintf(
                buf,
                sizeof(buf),
                "map=%s pos=(%.1f, %.1f, %.1f) speed=%.0f ups mode=%s skybox=%s pvs=%s(leaf=%d vis=%u/%u) mdl=%u spr=%u",
                has_world_ ? world_info_.map_name.c_str() : "<none>",
                static_cast<double>(pos.x),
                static_cast<double>(pos.y),
                static_cast<double>(pos.z),
                static_cast<double>(player_.horizontal_speed_ups()),
                player_.is_noclip() ? "noclip" : "walk",
                world_info_.has_tga_skybox ? "tga6" : "procedural",
                world_info_.has_pvs ? (pvs_culling_active_ ? "active" : "fallback") : "none",
                world_info_.pvs_leaf,
                world_info_.visible_batch_count,
                world_info_.batch_count,
                world_info_.studio_prop_count,
                world_info_.sprite_count
            );
            con.print(buf);
        }
    );
}

f32 Engine::resolve_overbright_scale() const noexcept {
    const f32 val = cvars_.get_float("r_overbright", 1.0f);
    if (!std::isfinite(val) || val <= 0.001f) {
        return 1.0f;
    }
    if (std::fabs(val - 1.0f) < 0.001f) {
        return 1.85f;
    }
    return std::clamp(val, 1.0f, 4.0f);
}

Result<std::vector<u8>> Engine::read_asset(
    std::string_view relative_path,
    const std::vector<std::filesystem::path>& extra_dirs
) const {
    if (auto vfs_res = vfs_.read_file(relative_path); vfs_res) {
        return vfs_res;
    }

    for (const auto& dir : extra_dirs) {
        auto resolved = resolve_path_case_insensitive(dir, relative_path);
        if (resolved) {
            auto host_res = read_host_file(*resolved);
            if (host_res) {
                return host_res;
            }
        }
    }

    return Error{"Asset not found: " + std::string(relative_path)};
}

Result<bool> Engine::initialize(const EngineConfig& config) {
    if (initialized_) {
        return true;
    }

    base_path_ = config.base_path;
    game_dir_ = config.game_dir;

    vfs_.clear_mounts();
    vfs_.mount_directory(config.base_path / "valve", 0);
    if (!config.game_dir.empty() && config.game_dir != "valve") {
        vfs_.mount_directory(config.base_path / config.game_dir, 10);
    }

    console_.bind_vfs(&vfs_);
    register_builtin_cvars_and_commands();
    player_.set_gravity(cvars_.get_float("sv_gravity", 800.0f));

    core::set_log_sink([this](core::LogLevel, std::string_view subsystem, std::string_view message) {
        console_.print("[" + std::string(subsystem) + "] " + std::string(message));
    });

    core::log_info("Engine", "Booting " + config.app_name + " (C++20 / Vulkan-first v0.4.0)");
    core::log_info("Engine", "JobSystem ready with " + std::to_string(jobs_.worker_count()) + " worker threads.");

    rhi::DeviceCreateDesc rhi_desc{};
    rhi_desc.backend = config.graphics_backend;
    rhi_desc.app_name = config.app_name;
    rhi_desc.enable_validation = config.enable_gpu_validation;
    rhi_desc.surface = config.surface;

    auto dev_res = rhi::create_device(rhi_desc);
    if (!dev_res) {
        core::set_log_sink({});
        console_.bind_vfs(nullptr);
        return dev_res.error();
    }

    device_ = std::move(dev_res).value();
    initialized_ = true;
    has_world_ = false;
    pending_spawn_reset_ = false;
    frame_index_ = 0;

    core::log_info(
        "Engine",
        "Active RHI: " + std::string(rhi::to_string(device_->info().backend)) +
            " (" + device_->info().adapter_name + ")"
    );

    exec_startup_configs();

    if (!config.initial_map_path.empty()) {
        auto map_res = load_bsp_file(config.initial_map_path);
        if (!map_res) {
            core::log_warn("Engine", "Failed to load initial map: " + map_res.error().message);
        }
    } else if (!has_world_ && config.load_default_testchamber) {
        auto tc_res = load_bundled_testchamber();
        if (!tc_res) {
            core::log_warn("Engine", "Could not boot bundled testchamber: " + tc_res.error().message);
        }
    }

    return true;
}

void Engine::exec_startup_configs() {
    if (vfs_.exists("config.cfg")) {
        auto cfg_res = console_.exec_file(vfs_, "config.cfg");
        if (cfg_res) {
            core::log_info("Console", "Executed config.cfg (" + std::to_string(cfg_res.value()) + " commands).");
        }
    }
    if (vfs_.exists("autoexec.cfg")) {
        auto auto_res = console_.exec_file(vfs_, "autoexec.cfg");
        if (auto_res) {
            core::log_info("Console", "Executed autoexec.cfg (" + std::to_string(auto_res.value()) + " commands).");
        }
    }
}

void Engine::execute_command(std::string_view command) {
    console_.execute_text(command);
}

void Engine::enqueue_command(std::string command) {
    console_.enqueue_command(std::move(command));
}

u32 Engine::drain_commands() {
    return console_.execute_pending();
}

bool Engine::consume_spawn_reset(f32& out_yaw_rad, f32& out_pitch_rad) noexcept {
    if (!pending_spawn_reset_) {
        return false;
    }
    pending_spawn_reset_ = false;
    out_yaw_rad = world_info_.spawn_yaw_radians;
    out_pitch_rad = 0.0f;
    return true;
}

std::string Engine::format_showpos(f32 yaw_rad, f32 pitch_rad) const {
    const Vec3 pos = player_.origin_goldsrc();
    const f32 rad_to_deg = 180.0f / math::kPi;
    const f32 pitch_deg = -pitch_rad * rad_to_deg;
    const f32 yaw_deg = yaw_rad * rad_to_deg;
    char buf[160];
    std::snprintf(
        buf,
        sizeof(buf),
        "pos:(%.1f %.1f %.1f) ang:(%.1f %.1f) vel:%.0f",
        static_cast<double>(pos.x),
        static_cast<double>(pos.y),
        static_cast<double>(pos.z),
        static_cast<double>(pitch_deg),
        static_cast<double>(yaw_deg),
        static_cast<double>(player_.horizontal_speed_ups())
    );
    return buf;
}

u32 Engine::register_wad_bytes(std::span<const u8> wad_bytes) {
    auto tex_res = formats::decode_wad3_textures(wad_bytes);
    if (!tex_res) {
        return 0;
    }
    u32 added = 0;
    {
        std::scoped_lock lock(wad_mutex_);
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

void Engine::clear_registered_wads() {
    std::scoped_lock lock(wad_mutex_);
    registered_wad_textures_.clear();
}

Result<LoadedWorldInfo> Engine::load_bundled_testchamber() {
    const auto bsp_bytes = formats::generate_testchamber_bsp30();
    return load_bsp_memory(bsp_bytes, {}, "gsr_testchamber.bsp");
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
            wad_dirs.push_back(parent.parent_path()); // e.g. valve/maps/c1a0.bsp -> valve/
        }
    }
    wad_dirs.push_back(base_path_ / game_dir_);
    wad_dirs.push_back(base_path_ / "valve");
    wad_dirs.push_back(base_path_);

    core::log_info("Engine", "Loading GoldSrc BSP map: " + bsp_path.string());
    return load_bsp_memory(bytes_res.value(), wad_dirs, bsp_path.filename().string());
}

Result<LoadedWorldInfo> Engine::load_bsp_memory(
    std::span<const u8> bsp_bytes,
    const std::vector<std::filesystem::path>& wad_search_dirs,
    std::string map_label
) {
    if (!initialized_ || !device_) {
        return Error{"Engine must be initialized before loading a BSP map"};
    }

    // 1. Parse BSP ClipNode collision into a staged world so failed loads never wipe active collision
    physics::BspCollisionWorld staged_collision;
    auto col_res = staged_collision.load_from_bsp30(bsp_bytes);
    const bool has_collision = col_res && col_res.value();

    // 2. Collect WAD textures (registered Android WADs + VFS WADs + host disk WADs)
    std::unordered_map<std::string, formats::DecodedTexture> external_textures;
    {
        std::scoped_lock lock(wad_mutex_);
        external_textures = registered_wad_textures_;
    }
    for (const auto& vfs_wad : vfs_.list_files("", ".wad")) {
        auto wad_res = vfs_.read_file(vfs_wad);
        if (wad_res) {
            merge_wad_bytes(wad_res.value(), vfs_wad, external_textures);
        }
    }
    for (const auto& dir : wad_search_dirs) {
        scan_wads_in_directory(dir, external_textures);
    }

    // 3. Build BSP v30 visual mesh, PVS tree, entities, & lightmap atlas
    auto world_res = formats::build_bsp30_world(bsp_bytes, external_textures);
    if (!world_res) {
        return world_res.error();
    }
    formats::BspWorldMesh mesh = std::move(world_res).value();

    // 4. Upload static BSP world geometry to Vulkan RHI (preserving is_sky flags for TGA skyboxes)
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

    std::vector<rhi::WorldBatchData> gpu_batches;
    gpu_batches.reserve(mesh.batches.size());
    for (const auto& b : mesh.batches) {
        gpu_batches.push_back(rhi::WorldBatchData{b.texture_index, b.first_index, b.index_count, b.is_sky});
    }

    rhi::WorldUploadData upload{};
    upload.vertices = gpu_verts;
    upload.indices = mesh.indices;
    upload.batches = gpu_batches;
    upload.textures.reserve(mesh.textures.size());
    for (const auto& t : mesh.textures) {
        upload.textures.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
    }
    upload.lightmap_atlas = rhi::WorldTextureData{
        mesh.lightmap_width,
        mesh.lightmap_height,
        mesh.lightmap_rgba8
    };

    auto up_res = device_->upload_world(upload);
    if (!up_res) {
        return up_res.error();
    }
    collision_ = std::move(staged_collision);

    // 5. Load 6-sided TGA skybox from worldspawn "skyname" (VFS / Android SAF / disk search dirs)
    bool has_tga_skybox = false;
    const std::string active_skyname = mesh.skyname.empty() ? "desert" : mesh.skyname;
    {
        std::optional<formats::SkyboxImages> sky_images;
        if (auto vfs_sky = formats::load_skybox_from_vfs(vfs_, active_skyname); vfs_sky) {
            sky_images = std::move(vfs_sky).value();
        } else if (!wad_search_dirs.empty()) {
            formats::SkyboxImages disk_sky{};
            bool all_ok = true;
            for (std::size_t f = 0; f < 6; ++f) {
                const std::string rel =
                    "gfx/env/" + active_skyname + std::string(formats::kSkyboxFaceSuffixes[f]) + ".tga";
                auto tga_bytes = read_asset(rel, wad_search_dirs);
                if (!tga_bytes) {
                    all_ok = false;
                    break;
                }
                auto decoded = formats::decode_tga(tga_bytes.value());
                if (!decoded) {
                    all_ok = false;
                    break;
                }
                disk_sky.faces[f] = std::move(decoded).value();
            }
            if (all_ok) {
                sky_images = std::move(disk_sky);
            }
        }

        if (sky_images) {
            rhi::SkyboxUploadData sky_up{};
            for (std::size_t f = 0; f < 6; ++f) {
                sky_up.faces[f] = rhi::WorldTextureData{
                    sky_images->faces[f].width,
                    sky_images->faces[f].height,
                    sky_images->faces[f].rgba8
                };
            }
            auto sky_res = device_->upload_skybox(sky_up);
            if (sky_res && sky_res.value()) {
                has_tga_skybox = true;
                core::log_info("Skybox", "Loaded 6-sided TGA skybox: gfx/env/" + active_skyname + "*.tga");
            } else {
                device_->clear_skybox();
            }
        } else {
            device_->clear_skybox();
        }
    }

    // 6. Load animated MDL v10 studio props (with external *T.mdl support) into dynamic studio VB
    studio_models_.clear();
    studio_instances_.clear();
    studio_frame_vertices_.clear();

    std::unordered_map<std::string, u32> mdl_index_map;
    std::vector<u32> model_tex_bases;
    std::vector<rhi::WorldTextureData> studio_tex_views;
    std::vector<u32> studio_indices;
    std::vector<rhi::WorldBatchData> studio_batches;

    for (const auto& prop : mesh.studio_props) {
        const std::string key = formats::to_lower_ascii(prop.model_path);
        u32 model_idx = 0;
        auto it = mdl_index_map.find(key);
        if (it == mdl_index_map.end()) {
            auto mdl_bytes = read_asset(prop.model_path, wad_search_dirs);
            if (!mdl_bytes) {
                continue;
            }
            std::vector<u8> ext_tex_bytes;
            const std::string ext_path = formats::make_external_texture_mdl_path(prop.model_path);
            if (!ext_path.empty()) {
                auto ext_res = read_asset(ext_path, wad_search_dirs);
                if (ext_res) {
                    ext_tex_bytes = std::move(ext_res).value();
                }
            }
            auto parsed = formats::parse_mdl10(mdl_bytes.value(), ext_tex_bytes);
            if (!parsed || parsed.value().indices.empty() || parsed.value().raw_vertices.empty()) {
                continue;
            }
            model_idx = static_cast<u32>(studio_models_.size());
            const u32 tex_base = static_cast<u32>(studio_tex_views.size());
            studio_models_.push_back(std::move(parsed).value());
            model_tex_bases.push_back(tex_base);
            for (const auto& tex : studio_models_.back().textures) {
                studio_tex_views.push_back(rhi::WorldTextureData{tex.width, tex.height, tex.rgba8});
            }
            mdl_index_map.emplace(key, model_idx);
        } else {
            model_idx = it->second;
        }

        const auto& mdl = studio_models_[model_idx];
        const u32 tex_base = model_tex_bases[model_idx];
        const u32 vert_offset = static_cast<u32>(studio_frame_vertices_.size());

        StudioInstance inst{};
        inst.model_index = model_idx;
        inst.vertex_offset = vert_offset;
        inst.origin_yup = prop.origin_yup;
        inst.yaw_radians = prop.yaw_radians;
        inst.sequence = prop.sequence;
        inst.framerate = prop.framerate;
        studio_instances_.push_back(inst);

        // Evaluate initial t=0 pose for upload_studio_models
        const u32 seq = inst.sequence >= 0 ? static_cast<u32>(inst.sequence) : 0u;
        formats::evaluate_mdl10_pose(mdl, seq, 0.0f, scratch_bones_, true);
        formats::skin_mdl10_vertices(mdl, scratch_bones_, scratch_mdl_verts_, inst.origin_yup, inst.yaw_radians);
        for (const auto& sv : scratch_mdl_verts_) {
            studio_frame_vertices_.push_back(rhi::WorldVertexData{
                {sv.pos[0], sv.pos[1], sv.pos[2]},
                {sv.normal[0], sv.normal[1], sv.normal[2]},
                {sv.uv[0], sv.uv[1]},
                {0.0f, 0.0f},
                5.0f
            });
        }

        for (const auto& batch : mdl.batches) {
            rhi::WorldBatchData wb{};
            wb.texture_index = tex_base + batch.texture_index;
            wb.first_index = static_cast<u32>(studio_indices.size());
            wb.index_count = batch.index_count;
            wb.is_sky = false;
            for (u32 k = 0; k < batch.index_count; ++k) {
                studio_indices.push_back(vert_offset + mdl.indices[batch.first_index + k]);
            }
            studio_batches.push_back(wb);
        }
    }

    if (!studio_instances_.empty() && !studio_frame_vertices_.empty() && !studio_indices.empty()) {
        // Re-anchor texture spans after studio_models_ finished growing (prevents vector reallocation dangling spans!)
        studio_tex_views.clear();
        for (const auto& mdl : studio_models_) {
            for (const auto& tex : mdl.textures) {
                studio_tex_views.push_back(rhi::WorldTextureData{tex.width, tex.height, tex.rgba8});
            }
        }
        rhi::StudioUploadData studio_up{};
        studio_up.initial_vertices = studio_frame_vertices_;
        studio_up.indices = studio_indices;
        studio_up.batches = studio_batches;
        studio_up.textures = std::move(studio_tex_views);
        auto st_res = device_->upload_studio_models(studio_up);
        if (!st_res) {
            core::log_warn("MDL10", "Failed uploading animated studio models: " + st_res.error().message);
            studio_models_.clear();
            studio_instances_.clear();
            studio_frame_vertices_.clear();
            device_->clear_studio_models();
        }
    } else {
        device_->clear_studio_models();
    }

    // 7. Load SPR v2 sprites (env_glow, env_sprite) and upload frame textures
    sprite_resources_.clear();
    sprite_instances_.clear();
    sprite_frame_vertices_.clear();
    sprite_frame_batches_.clear();

    std::unordered_map<std::string, u32> spr_index_map;
    u32 total_sprite_frame_textures = 0;

    for (const auto& ent : mesh.sprite_entities) {
        const std::string key = formats::to_lower_ascii(ent.model_path);
        u32 res_idx = 0;
        auto it = spr_index_map.find(key);
        if (it == spr_index_map.end()) {
            auto spr_bytes = read_asset(ent.model_path, wad_search_dirs);
            if (!spr_bytes) {
                continue;
            }
            auto parsed = formats::parse_spr2(spr_bytes.value());
            if (!parsed || parsed.value().frames.empty()) {
                continue;
            }
            res_idx = static_cast<u32>(sprite_resources_.size());
            SpriteResource res{};
            res.model = std::move(parsed).value();
            res.frame_texture_base = total_sprite_frame_textures;
            total_sprite_frame_textures += static_cast<u32>(res.model.frames.size());
            sprite_resources_.push_back(std::move(res));
            spr_index_map.emplace(key, res_idx);
        } else {
            res_idx = it->second;
        }

        SpriteInstance inst{};
        inst.resource_index = res_idx;
        inst.origin_yup = ent.origin_yup;
        inst.scale = ent.scale > 0.0f ? ent.scale : 1.0f;
        inst.framerate = ent.framerate;
        inst.rendermode = ent.rendermode;
        inst.renderamt = ent.renderamt;
        inst.rendercolor = ent.rendercolor;
        inst.angles = ent.angles;
        inst.is_glow = ent.is_glow;
        sprite_instances_.push_back(inst);
    }

    if (!sprite_instances_.empty() && total_sprite_frame_textures > 0) {
        rhi::SpriteTextureUploadData spr_up{};
        spr_up.textures.reserve(total_sprite_frame_textures);
        for (const auto& res : sprite_resources_) {
            for (const auto& fr : res.model.frames) {
                spr_up.textures.push_back(rhi::WorldTextureData{fr.width, fr.height, fr.rgba8});
            }
        }
        auto sp_res = device_->upload_sprite_textures(spr_up);
        if (!sp_res) {
            core::log_warn("SPR2", "Failed uploading sprite textures: " + sp_res.error().message);
            sprite_resources_.clear();
            sprite_instances_.clear();
            device_->clear_sprite_textures();
        }
    } else {
        device_->clear_sprite_textures();
    }

    // 8. Store BSP PVS data & face draw ranges for per-leaf visibility culling
    world_pvs_ = std::move(mesh.pvs);
    face_draw_ranges_ = std::move(mesh.face_draw_ranges);
    u32 max_face_idx = world_pvs_.world_face_count;
    for (const auto& r : face_draw_ranges_) {
        if (!r.is_submodel && r.bsp_face_index + 1u > max_face_idx) {
            max_face_idx = r.bsp_face_index + 1u;
        }
    }
    face_vis_frame_.assign(max_face_idx, 0u);
    vis_frame_ = 0u;
    pvs_bitset_.clear();
    visible_batches_.clear();
    last_pvs_leaf_ = std::numeric_limits<i32>::min();
    pvs_dirty_ = true;
    pvs_culling_active_ = false;

    // 9. Spawn player with GoldSrc Walk physics enabled when ClipNodes are present
    player_.spawn_at_yup(mesh.spawn_position, mesh.spawn_yaw_radians);
    player_.set_noclip(!has_collision);
    player_.set_gravity(cvars_.get_float("sv_gravity", 800.0f));
    pending_spawn_reset_ = true;

    world_info_.map_name = std::move(map_label);
    world_info_.skyname = active_skyname;
    world_info_.spawn_position = mesh.spawn_position;
    world_info_.spawn_yaw_radians = mesh.spawn_yaw_radians;
    world_info_.vertex_count = static_cast<u32>(mesh.vertices.size());
    world_info_.triangle_count = static_cast<u32>(mesh.indices.size() / 3u);
    world_info_.texture_count = static_cast<u32>(mesh.textures.size());
    world_info_.batch_count = static_cast<u32>(mesh.batches.size());
    world_info_.visible_batch_count = world_info_.batch_count;
    world_info_.studio_prop_count = static_cast<u32>(studio_instances_.size());
    world_info_.sprite_count = static_cast<u32>(sprite_instances_.size());
    world_info_.pvs_leaf = 0;
    world_info_.has_collision = has_collision;
    world_info_.has_pvs = formats::has_valid_pvs(world_pvs_);
    world_info_.has_tga_skybox = has_tga_skybox;
    has_world_ = true;

    core::log_info(
        "Engine",
        "World ready: " + world_info_.map_name +
            " (collision=" + std::string(has_collision ? "Walk/Hull" : "Noclip") +
            ", pvs=" + std::string(world_info_.has_pvs ? "ON" : "OFF") +
            ", skybox=" + std::string(has_tga_skybox ? active_skyname : "procedural") +
            ", props=" + std::to_string(world_info_.studio_prop_count) +
            ", sprites=" + std::to_string(world_info_.sprite_count) + ")"
    );

    return world_info_;
}

void Engine::update_pvs_batches(Vec3 camera_pos_yup, bool novis) {
    if (novis || !formats::has_valid_pvs(world_pvs_) || face_draw_ranges_.empty()) {
        pvs_culling_active_ = false;
        pvs_dirty_ = true;
        world_info_.visible_batch_count = world_info_.batch_count;
        return;
    }

    const i32 leaf = formats::find_bsp_leaf(world_pvs_, camera_pos_yup);
    if (leaf == last_pvs_leaf_ && !pvs_dirty_) {
        return;
    }

    last_pvs_leaf_ = leaf;
    pvs_dirty_ = false;
    world_info_.pvs_leaf = leaf;

    if (leaf <= 0 || static_cast<std::size_t>(leaf) >= world_pvs_.leaves.size() ||
        world_pvs_.leaves[static_cast<std::size_t>(leaf)].vis_offset < 0) {
        // Camera is outside the world (solid leaf 0) or leaf has no vis data: draw everything safely.
        pvs_culling_active_ = false;
        world_info_.visible_batch_count = world_info_.batch_count;
        return;
    }

    formats::decompress_pvs_row(world_pvs_, leaf, pvs_bitset_);

    ++vis_frame_;
    if (vis_frame_ == 0u) {
        std::fill(face_vis_frame_.begin(), face_vis_frame_.end(), 0u);
        vis_frame_ = 1u;
    }

    const i32 max_leaf = std::min(world_pvs_.vis_leafs, static_cast<i32>(world_pvs_.leaves.size()) - 1);
    for (i32 li = 1; li <= max_leaf; ++li) {
        if (!formats::is_leaf_visible(pvs_bitset_, li)) {
            continue;
        }
        const auto& leaf_ref = world_pvs_.leaves[static_cast<std::size_t>(li)];
        const std::size_t first_ms = leaf_ref.first_marksurface;
        const std::size_t count_ms = leaf_ref.num_marksurfaces;
        if (first_ms >= world_pvs_.marksurfaces.size()) {
            continue;
        }
        const std::size_t end_ms = std::min(first_ms + count_ms, world_pvs_.marksurfaces.size());
        for (std::size_t m = first_ms; m < end_ms; ++m) {
            const u32 face_idx = world_pvs_.marksurfaces[m];
            if (face_idx < face_vis_frame_.size()) {
                face_vis_frame_[face_idx] = vis_frame_;
            }
        }
    }

    visible_batches_.clear();
    for (const auto& range : face_draw_ranges_) {
        if (range.index_count == 0u) {
            continue;
        }
        const bool is_vis = range.is_submodel ||
                            (range.bsp_face_index < face_vis_frame_.size() &&
                             face_vis_frame_[range.bsp_face_index] == vis_frame_);
        if (!is_vis) {
            continue;
        }

        if (!visible_batches_.empty()) {
            auto& prev = visible_batches_.back();
            if (prev.texture_index == range.texture_index &&
                prev.is_sky == range.is_sky &&
                prev.first_index + prev.index_count == range.first_index) {
                prev.index_count += range.index_count;
                continue;
            }
        }
        visible_batches_.push_back(rhi::WorldBatchData{
            range.texture_index,
            range.first_index,
            range.index_count,
            range.is_sky
        });
    }

    pvs_culling_active_ = true;
    world_info_.visible_batch_count = static_cast<u32>(visible_batches_.size());
}

void Engine::update_studio_animation(f32 time_seconds) {
    if (studio_instances_.empty()) {
        return;
    }

    for (const auto& inst : studio_instances_) {
        const auto& mdl = studio_models_[inst.model_index];
        const u32 seq = inst.sequence >= 0 ? static_cast<u32>(inst.sequence) : 0u;
        const f32 anim_time = time_seconds * inst.framerate;

        formats::evaluate_mdl10_pose(mdl, seq, anim_time, scratch_bones_, true);
        formats::skin_mdl10_vertices(mdl, scratch_bones_, scratch_mdl_verts_, inst.origin_yup, inst.yaw_radians);

        const std::size_t count = scratch_mdl_verts_.size();
        if (inst.vertex_offset + count > studio_frame_vertices_.size()) {
            continue;
        }
        for (std::size_t i = 0; i < count; ++i) {
            const auto& sv = scratch_mdl_verts_[i];
            studio_frame_vertices_[inst.vertex_offset + i] = rhi::WorldVertexData{
                {sv.pos[0], sv.pos[1], sv.pos[2]},
                {sv.normal[0], sv.normal[1], sv.normal[2]},
                {sv.uv[0], sv.uv[1]},
                {0.0f, 0.0f},
                5.0f
            };
        }
    }
}

void Engine::build_sprite_billboards(const rhi::FrameInput& input) {
    sprite_frame_vertices_.clear();
    sprite_frame_batches_.clear();
    if (sprite_instances_.empty()) {
        return;
    }

    const f32 pitch = std::clamp(input.camera_pitch, -1.52f, 1.52f);
    const f32 yaw = input.camera_yaw;
    const Vec3 cam_fwd = math::normalize({
        std::cos(pitch) * std::sin(yaw),
        std::sin(pitch),
        -std::cos(pitch) * std::cos(yaw)
    });
    const Vec3 world_up{0.0f, 1.0f, 0.0f};
    const Vec3 cam_right = math::normalize(math::cross(cam_fwd, world_up));
    const Vec3 cam_up = math::normalize(math::cross(cam_right, cam_fwd));

    struct PreparedSprite {
        u32 instance_index = 0;
        u32 texture_index = 0;
        u32 frame_index = 0;
        rhi::SpriteBlendMode blend = rhi::SpriteBlendMode::AlphaBlend;
        f32 dist_sq = 0.0f;
    };

    std::vector<PreparedSprite> alpha_sprites;
    std::vector<PreparedSprite> additive_sprites;
    alpha_sprites.reserve(sprite_instances_.size());
    additive_sprites.reserve(sprite_instances_.size());

    for (u32 idx = 0; idx < static_cast<u32>(sprite_instances_.size()); ++idx) {
        const auto& inst = sprite_instances_[idx];
        const auto& res = sprite_resources_[inst.resource_index];
        if (res.model.frames.empty()) {
            continue;
        }
        const u32 frame_idx = formats::select_spr_frame(res.model, input.time_seconds, inst.framerate);
        const bool is_additive =
            inst.is_glow ||
            inst.rendermode == 3 || // kRenderGlow
            inst.rendermode == 5 || // kRenderTransAdd
            res.model.tex_format == formats::SprTexFormat::Additive;

        const Vec3 delta = math::sub(inst.origin_yup, input.camera_position);
        const f32 dist_sq = math::dot(delta, delta);

        PreparedSprite ps{};
        ps.instance_index = idx;
        ps.texture_index = res.frame_texture_base + frame_idx;
        ps.frame_index = frame_idx;
        ps.blend = is_additive ? rhi::SpriteBlendMode::Additive : rhi::SpriteBlendMode::AlphaBlend;
        ps.dist_sq = dist_sq;

        if (is_additive) {
            additive_sprites.push_back(ps);
        } else {
            alpha_sprites.push_back(ps);
        }
    }

    // Sort alpha-blended sprites back-to-front relative to camera
    std::sort(alpha_sprites.begin(), alpha_sprites.end(), [](const PreparedSprite& a, const PreparedSprite& b) {
        return a.dist_sq > b.dist_sq;
    });

    auto emit_quad = [&](const PreparedSprite& ps) {
        const auto& inst = sprite_instances_[ps.instance_index];
        const auto& res = sprite_resources_[inst.resource_index];
        const auto& frame = res.model.frames[ps.frame_index];

        Vec3 axis_r = cam_right;
        Vec3 axis_u = cam_up;

        switch (res.model.orientation) {
            case formats::SprOrientation::VpParallelUpright: {
                axis_u = world_up;
                Vec3 horiz_r{cam_right.x, 0.0f, cam_right.z};
                axis_r = math::normalize(horiz_r);
                break;
            }
            case formats::SprOrientation::FacingUpright: {
                axis_u = world_up;
                Vec3 to_cam = math::sub(input.camera_position, inst.origin_yup);
                to_cam.y = 0.0f;
                const f32 horiz_len_sq = to_cam.x * to_cam.x + to_cam.z * to_cam.z;
                if (horiz_len_sq > 1e-6f) {
                    const Vec3 fwd_u = math::normalize(to_cam);
                    axis_r = math::normalize(math::cross(world_up, fwd_u));
                } else {
                    Vec3 horiz_r{cam_right.x, 0.0f, cam_right.z};
                    const f32 r_len_sq = horiz_r.x * horiz_r.x + horiz_r.z * horiz_r.z;
                    axis_r = (r_len_sq > 1e-6f) ? math::normalize(horiz_r) : Vec3{1.0f, 0.0f, 0.0f};
                }
                break;
            }
            case formats::SprOrientation::Oriented: {
                // Full GoldSrc Z-up AngleVectors(pitch, yaw, roll) -> Vulkan Y-up (no ±90 deg pitch collapse).
                const f32 deg_to_rad = math::kPi / 180.0f;
                const f32 sp = std::sin(inst.angles.x * deg_to_rad);
                const f32 cp = std::cos(inst.angles.x * deg_to_rad);
                const f32 sy = std::sin(inst.angles.y * deg_to_rad);
                const f32 cy = std::cos(inst.angles.y * deg_to_rad);
                const f32 sr = std::sin(inst.angles.z * deg_to_rad);
                const f32 cr = std::cos(inst.angles.z * deg_to_rad);
                const Vec3 right_g{-sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp};
                const Vec3 up_g{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp};
                axis_r = math::normalize(physics::BspCollisionWorld::goldsrc_to_yup(right_g));
                axis_u = math::normalize(physics::BspCollisionWorld::goldsrc_to_yup(up_g));
                break;
            }
            case formats::SprOrientation::VpParallelOriented: {
                const f32 roll = inst.angles.z * (math::kPi / 180.0f);
                const f32 cr = std::cos(roll);
                const f32 sr = std::sin(roll);
                axis_r = vec_add(vec_scale(cam_right, cr), vec_scale(cam_up, sr));
                axis_u = vec_add(vec_scale(cam_right, -sr), vec_scale(cam_up, cr));
                break;
            }
            case formats::SprOrientation::VpParallel:
            default:
                break;
        }

        const f32 left = static_cast<f32>(frame.origin_x) * inst.scale;
        const f32 right_e = (static_cast<f32>(frame.origin_x) + static_cast<f32>(frame.width)) * inst.scale;
        const f32 top = static_cast<f32>(frame.origin_y) * inst.scale;
        const f32 bottom = (static_cast<f32>(frame.origin_y) - static_cast<f32>(frame.height)) * inst.scale;

        const Vec3 p_tl = vec_add(inst.origin_yup, vec_add(vec_scale(axis_r, left), vec_scale(axis_u, top)));
        const Vec3 p_tr = vec_add(inst.origin_yup, vec_add(vec_scale(axis_r, right_e), vec_scale(axis_u, top)));
        const Vec3 p_br = vec_add(inst.origin_yup, vec_add(vec_scale(axis_r, right_e), vec_scale(axis_u, bottom)));
        const Vec3 p_bl = vec_add(inst.origin_yup, vec_add(vec_scale(axis_r, left), vec_scale(axis_u, bottom)));

        const f32 cr = inst.rendercolor.x;
        const f32 cg = inst.rendercolor.y;
        const f32 cb = inst.rendercolor.z;
        const f32 ca = (inst.rendermode == 0) ? 1.0f : std::clamp(inst.renderamt, 0.0f, 1.0f);

        const u32 first_v = static_cast<u32>(sprite_frame_vertices_.size());
        const rhi::SpriteVertexData v_tl{{p_tl.x, p_tl.y, p_tl.z}, {0.0f, 0.0f}, {cr, cg, cb, ca}};
        const rhi::SpriteVertexData v_tr{{p_tr.x, p_tr.y, p_tr.z}, {1.0f, 0.0f}, {cr, cg, cb, ca}};
        const rhi::SpriteVertexData v_br{{p_br.x, p_br.y, p_br.z}, {1.0f, 1.0f}, {cr, cg, cb, ca}};
        const rhi::SpriteVertexData v_bl{{p_bl.x, p_bl.y, p_bl.z}, {0.0f, 1.0f}, {cr, cg, cb, ca}};

        sprite_frame_vertices_.push_back(v_tl);
        sprite_frame_vertices_.push_back(v_tr);
        sprite_frame_vertices_.push_back(v_br);
        sprite_frame_vertices_.push_back(v_tl);
        sprite_frame_vertices_.push_back(v_br);
        sprite_frame_vertices_.push_back(v_bl);

        if (!sprite_frame_batches_.empty()) {
            auto& prev = sprite_frame_batches_.back();
            if (prev.texture_index == ps.texture_index &&
                prev.blend == ps.blend &&
                prev.first_vertex + prev.vertex_count == first_v) {
                prev.vertex_count += 6u;
                return;
            }
        }

        sprite_frame_batches_.push_back(rhi::SpriteBatchData{
            ps.texture_index,
            first_v,
            6u,
            ps.blend
        });
    };

    for (const auto& ps : alpha_sprites) {
        emit_quad(ps);
    }
    for (const auto& ps : additive_sprites) {
        emit_quad(ps);
    }
}

void Engine::step_player(const physics::MoveCommand& cmd, f32 dt) {
    if (!initialized_ || !has_world_) {
        return;
    }
    player_.step(collision_, cmd, dt);
}

void Engine::resize(u32 width, u32 height) {
    if (initialized_ && device_) {
        device_->resize(width, height);
    }
}

bool Engine::render_frame(const rhi::FrameInput& input) {
    if (!initialized_ || !device_) {
        return false;
    }

    (void)console_.execute_pending();

    rhi::FrameInput effective = input;
    effective.fullbright_mode = cvars_.get_bool("r_fullbright", input.fullbright_mode);
    effective.overbright_scale = resolve_overbright_scale();

    if (has_world_) {
        const bool novis = cvars_.get_bool("r_novis", false);
        update_pvs_batches(effective.camera_position, novis);
        if (pvs_culling_active_) {
            effective.use_visible_batches = true;
            effective.visible_batches = visible_batches_;
        }

        update_studio_animation(effective.time_seconds);
        if (!studio_frame_vertices_.empty()) {
            effective.studio_vertices = studio_frame_vertices_;
        }

        build_sprite_billboards(effective);
        if (!sprite_frame_vertices_.empty() && !sprite_frame_batches_.empty()) {
            effective.sprite_vertices = sprite_frame_vertices_;
            effective.sprite_batches = sprite_frame_batches_;
        }
    }

    const bool ok = device_->render_demo_frame(effective);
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

    core::set_log_sink({});
    console_.bind_vfs(nullptr);

    jobs_.wait_idle();
    if (device_) {
        device_->wait_idle();
        device_->clear_sprite_textures();
        device_->clear_studio_models();
        device_->clear_skybox();
        device_.reset();
    }
    collision_.clear();
    world_pvs_ = {};
    face_draw_ranges_.clear();
    face_vis_frame_.clear();
    pvs_bitset_.clear();
    visible_batches_.clear();
    studio_models_.clear();
    studio_instances_.clear();
    studio_frame_vertices_.clear();
    sprite_resources_.clear();
    sprite_instances_.clear();
    sprite_frame_vertices_.clear();
    sprite_frame_batches_.clear();

    initialized_ = false;
    has_world_ = false;
    pvs_culling_active_ = false;
    core::log_info("Engine", "Engine shutdown complete after " + std::to_string(frame_index_) + " frames.");
}

} // namespace gsr::runtime
