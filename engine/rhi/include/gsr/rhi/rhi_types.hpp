#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::rhi {

enum class BackendType {
    Auto,
    Vulkan,
    Null
    // Future backends planned:
    // DirectX12,
    // Metal
};

[[nodiscard]] constexpr std::string_view to_string(BackendType backend) noexcept {
    switch (backend) {
        case BackendType::Auto:   return "auto";
        case BackendType::Vulkan: return "vulkan";
        case BackendType::Null:   return "null";
    }
    return "unknown";
}

enum class TextureFormat {
    Undefined,
    RGBA8_UNorm,
    RGBA8_SRGB,
    BGRA8_SRGB,
    D32_SFloat,
    D24_UNorm_S8_UInt
};

// Explicit load/store ops are essential for Android tile-based GPUs (Adreno/Mali)
// to keep transient depth/MSAA buffers in on-chip tile memory.
enum class LoadOp {
    Load,
    Clear,
    DontCare
};

enum class StoreOp {
    Store,
    DontCare
};

struct ClearColor {
    f32 r = 0.0f;
    f32 g = 0.0f;
    f32 b = 0.0f;
    f32 a = 1.0f;
};

struct Extent2D {
    u32 width = 0;
    u32 height = 0;
};

struct RenderPassDesc {
    Extent2D render_area{};
    LoadOp color_load = LoadOp::Clear;
    StoreOp color_store = StoreOp::Store;
    ClearColor clear_color{0.05f, 0.06f, 0.08f, 1.0f};
    LoadOp depth_load = LoadOp::Clear;
    StoreOp depth_store = StoreOp::DontCare; // Tile-GPU friendly default
    f32 clear_depth = 1.0f;
};

struct NativeSurfaceDesc {
    void* window_handle = nullptr;  // HWND (Win32), ANativeWindow* (Android), nullptr (headless)
    void* display_handle = nullptr; // HINSTANCE (Win32), Display* (X11), nullptr (Android)
    std::uintptr_t x11_window = 0;  // X11 Window ID on Linux
    u32 width = 1280;
    u32 height = 720;
};

struct WorldVertexData {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
    f32 lm_uv[2];
    f32 flags;
};

struct WorldTextureData {
    u32 width = 0;
    u32 height = 0;
    std::span<const u8> rgba8;
};

struct WorldBatchData {
    u32 texture_index = 0;
    u32 first_index = 0;
    u32 index_count = 0;
    bool is_sky = false;
};

struct WorldUploadData {
    std::span<const WorldVertexData> vertices;
    std::span<const u32> indices;
    std::span<const WorldBatchData> batches;
    std::vector<WorldTextureData> textures;
    WorldTextureData lightmap_atlas;
};

// 6-sided GoldSrc skybox upload data (order: 0=rt, 1=bk, 2=lf, 3=ft, 4=up, 5=dn).
struct SkyboxUploadData {
    std::array<WorldTextureData, 6> faces;
};

struct StudioUploadData {
    std::span<const WorldVertexData> initial_vertices;
    std::span<const u32> indices;
    std::span<const WorldBatchData> batches;
    std::vector<WorldTextureData> textures;
};

enum class SpriteBlendMode : u8 {
    AlphaBlend = 0,
    Additive = 1
};

struct SpriteVertexData {
    f32 pos[3];
    f32 uv[2];
    f32 color[4];
};
static_assert(sizeof(SpriteVertexData) == 36, "SpriteVertexData must be tightly packed (36 bytes)");

struct SpriteBatchData {
    u32 texture_index = 0;
    u32 first_vertex = 0;
    u32 vertex_count = 0;
    SpriteBlendMode blend = SpriteBlendMode::AlphaBlend;
};

struct SpriteTextureUploadData {
    std::vector<WorldTextureData> textures;
};

struct FrameInput {
    f32 time_seconds = 0.0f;
    f32 camera_yaw = 0.65f;
    f32 camera_pitch = 0.38f;
    f32 camera_distance = 4.2f;
    f32 overbright_scale = 1.85f;
    bool use_free_camera = false;
    Vec3 camera_position{0.0f, 64.0f, 0.0f};
    bool fullbright_mode = false;
    std::span<const WorldBatchData> visible_batches{};
    bool use_visible_batches = false;
    std::span<const WorldVertexData> studio_vertices{};
    std::span<const SpriteVertexData> sprite_vertices{};
    std::span<const SpriteBatchData> sprite_batches{};
};

struct DeviceCreateDesc {
    BackendType backend = BackendType::Auto;
    std::string app_name = "GoldSrc Reborn";
    bool enable_validation = true;
    bool prefer_mobile_tile_optimizations =
#if defined(__ANDROID__)
        true;
#else
        false;
#endif
    NativeSurfaceDesc surface{};
};

struct DeviceInfo {
    BackendType backend = BackendType::Null;
    std::string adapter_name = "Unknown";
    u32 api_major = 0;
    u32 api_minor = 0;
    bool tile_based_gpu = false;
    bool dynamic_rendering_supported = false;
    bool has_swapchain = false;
};

} // namespace gsr::rhi
