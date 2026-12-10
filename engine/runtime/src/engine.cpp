#include "gsr/runtime/engine.hpp"

#include "gsr/core/log.hpp"
#include "gsr/formats/bsp30.hpp"
#include "gsr/formats/wad3.hpp"

#include <fstream>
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

void scan_wads_in_directory(
    const std::filesystem::path& dir,
    std::unordered_map<std::string, formats::DecodedTexture>& out_textures
) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec) || ec) {
        return;
    }

    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec) || ec) continue;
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

} // namespace

Engine::Engine() = default;

Engine::~Engine() {
    shutdown();
}

Result<bool> Engine::initialize(const EngineConfig& config) {
    if (initialized_) {
        return true;
    }

    base_path_ = config.base_path;
    game_dir_ = config.game_dir;

    core::log_info("Engine", "Booting " + config.app_name + " (C++20 / Vulkan-first)");
    core::log_info("Engine", "JobSystem ready with " + std::to_string(jobs_.worker_count()) + " worker threads.");

    vfs_.clear_mounts();
    vfs_.mount_directory(config.base_path / "valve", 0);
    if (!config.game_dir.empty() && config.game_dir != "valve") {
        vfs_.mount_directory(config.base_path / config.game_dir, 10);
    }

    rhi::DeviceCreateDesc rhi_desc{};
    rhi_desc.backend = config.graphics_backend;
    rhi_desc.app_name = config.app_name;
    rhi_desc.enable_validation = config.enable_gpu_validation;
    rhi_desc.surface = config.surface;

    auto dev_res = rhi::create_device(rhi_desc);
    if (!dev_res) {
        return dev_res.error();
    }

    device_ = std::move(dev_res).value();
    initialized_ = true;
    has_world_ = false;
    frame_index_ = 0;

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
    }

    return true;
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
    return load_bsp_memory(bytes_res.value(), wad_dirs);
}

Result<LoadedWorldInfo> Engine::load_bsp_memory(
    std::span<const u8> bsp_bytes,
    const std::vector<std::filesystem::path>& wad_search_dirs
) {
    if (!initialized_ || !device_) {
        return Error{"Engine must be initialized before loading a BSP map"};
    }

    std::unordered_map<std::string, formats::DecodedTexture> external_textures;
    for (const auto& dir : wad_search_dirs) {
        scan_wads_in_directory(dir, external_textures);
    }

    auto world_res = formats::build_bsp30_world(bsp_bytes, external_textures);
    if (!world_res) {
        return world_res.error();
    }
    const formats::BspWorldMesh& mesh = world_res.value();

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
        gpu_batches.push_back(rhi::WorldBatchData{b.texture_index, b.first_index, b.index_count});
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

    world_info_.spawn_position = mesh.spawn_position;
    world_info_.spawn_yaw_radians = mesh.spawn_yaw_radians;
    world_info_.vertex_count = static_cast<u32>(mesh.vertices.size());
    world_info_.triangle_count = static_cast<u32>(mesh.indices.size() / 3u);
    world_info_.texture_count = static_cast<u32>(mesh.textures.size());
    world_info_.batch_count = static_cast<u32>(mesh.batches.size());
    has_world_ = true;

    return world_info_;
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
    const bool ok = device_->render_demo_frame(input);
    if (ok) {
        ++frame_index_;
    }
    return ok;
}

void Engine::tick_once() {
    rhi::FrameInput input{};
    input.time_seconds = static_cast<f32>(frame_index_) * (1.0f / 60.0f);
    (void)render_frame(input);
}

void Engine::shutdown() {
    if (!initialized_) {
        return;
    }

    jobs_.wait_idle();
    if (device_) {
        device_->wait_idle();
        device_.reset();
    }
    initialized_ = false;
    has_world_ = false;
    core::log_info("Engine", "Engine shutdown complete after " + std::to_string(frame_index_) + " frames.");
}

} // namespace gsr::runtime
