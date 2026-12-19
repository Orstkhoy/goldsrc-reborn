#pragma once

#include "gsr/core/types.hpp"

#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::rhi {

enum class BackendType {
    Auto,
    Vulkan,
    DirectX12,
    Metal,
    Null
};

[[nodiscard]] constexpr std::string_view to_string(BackendType backend) noexcept {
    switch (backend) {
        case BackendType::Auto:      return "auto";
        case BackendType::Vulkan:    return "vulkan";
        case BackendType::DirectX12: return "dx12";
        case BackendType::Metal:     return "metal";
        case BackendType::Null:      return "null";
    }
    return "unknown";
}

[[nodiscard]] constexpr std::string_view backend_display_name(BackendType backend) noexcept {
    switch (backend) {
        case BackendType::Auto:      return "AUTO";
        case BackendType::Vulkan:    return "VULKAN";
        case BackendType::DirectX12: return "DIRECTX 12";
        case BackendType::Metal:     return "METAL";
        case BackendType::Null:      return "NULL";
    }
    return "UNKNOWN";
}

[[nodiscard]] inline std::optional<BackendType> parse_backend_type(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
        text.remove_prefix(1);
        text.remove_suffix(1);
    }
    std::string lower;
    lower.reserve(text.size());
    for (char c : text) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (lower == "auto") return BackendType::Auto;
    if (lower == "vulkan" || lower == "vk") return BackendType::Vulkan;
    if (lower == "dx12" || lower == "d3d12" || lower == "directx12" || lower == "directx 12") {
        return BackendType::DirectX12;
    }
    if (lower == "metal" || lower == "mtl") return BackendType::Metal;
    if (lower == "null") return BackendType::Null;
    return std::nullopt;
}

enum class TextureFormat {
    Undefined,
    RGBA8_UNorm,
    RGBA8_SRGB,
    BGRA8_SRGB,
    D32_SFloat,
    D24_UNorm_S8_UInt
};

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
    StoreOp depth_store = StoreOp::DontCare;
    f32 clear_depth = 1.0f;
};

struct NativeSurfaceDesc {
    void* window_handle = nullptr;
    void* display_handle = nullptr;
    std::uintptr_t x11_window = 0;
    u32 width = 1280;
    u32 height = 720;
};

struct NeuralRenderConfig {
    bool enabled = false;
    f32 intensity = 1.0f;
    f32 local_tone_strength = 1.0f;
    f32 local_structure_strength = 1.0f;
    f32 global_tone_strength = 1.0f;
    u32 style = 0u;  // 0 = Balanced, 1 = Sharp, 2 = Cinematic
    u32 preset = 0u; // 0 = Default, 1 = Model A, 2 = Model B
    bool use_auto_mask = false;
    f32 skin_structure_strength = 1.0f;
};

struct NeuralRenderStatus {
    bool streamline_loaded = false;
    bool dlss_nr_supported = false;
    bool dlss_nr_active = false;
    std::string status_label = "DX12 ONLY";
};

struct FrameStats {
    u32 draw_calls = 0;
    u32 world_batches = 0;
    u32 dyn_batches = 0;
    u32 triangles = 0;
};

inline constexpr u32 kMaxDynamicPointLights = 6u;

inline constexpr u8 kViewMaskMain = 0x01u;
inline constexpr u8 kViewMaskPip  = 0x02u;
inline constexpr u8 kViewMaskAll  = 0x03u;

struct DynamicPointLight {
    Vec3 position_yup{};
    f32 radius = 0.0f;
    Vec3 color{1.0f, 1.0f, 1.0f};
    f32 min_light = 0.0f;
};

struct FogParams {
    bool enabled = false;
    Vec3 color{0.50f, 0.55f, 0.60f};
    f32 density = 0.0f;
    f32 start_dist = 0.0f;
    f32 end_dist = 4096.0f;
};

struct PipCameraDesc {
    bool enabled = false;
    u32 rect_x = 0u;
    u32 rect_y = 0u;
    u32 rect_w = 0u;
    u32 rect_h = 0u;
    Vec3 camera_position{0.0f, 64.0f, 0.0f};
    f32 camera_yaw = 0.0f;
    f32 camera_pitch = 0.0f;
    f32 camera_roll = 0.0f;
    f32 fov_degrees = 90.0f;
};

struct alignas(16) SceneFxUniforms {
    f32 dlight_pos_radius[kMaxDynamicPointLights][4]{};
    f32 dlight_color_min[kMaxDynamicPointLights][4]{};
    f32 fog_color_density[4]{0.50f, 0.55f, 0.60f, 0.0f};
    f32 fog_range_gamma[4]{0.0f, 4096.0f, 1.0f, 0.0f};
    f32 camera_nvg[4]{0.0f, 64.0f, 0.0f, 0.0f};
    f32 fx_params[4]{0.0f, 0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(SceneFxUniforms) == 256, "SceneFxUniforms must remain 256 bytes across Vulkan, DX12, and Metal");

struct FrameInput {
    f32 time_seconds = 0.0f;
    f32 camera_yaw = 0.65f;
    f32 camera_pitch = 0.38f;
    f32 camera_roll = 0.0f;
    f32 camera_distance = 4.2f;
    f32 fov_degrees = 90.0f; // GoldSrc default_fov (4:3 horizontal Hor+ scaling)
    f32 overbright_scale = 1.85f;
    f32 gamma = 2.5f;
    f32 brightness = 0.0f;
    bool use_free_camera = false;
    Vec3 camera_position{0.0f, 64.0f, 0.0f};
    bool fullbright_mode = false;
    bool enable_skybox = true;
    bool draw_viewmodel = true;
    bool muzzle_flash = false;
    bool flashlight_on = false;
    bool nightvision_on = false;
    bool underwater_warp = false;
    bool viewmodel_mirror_x = false;
    Vec3 viewmodel_ambient_rgb{1.0f, 1.0f, 1.0f};
    Vec3 viewmodel_offset{0.0f, 0.0f, 0.0f};
    f32 viewmodel_pitch_kick = 0.0f;
    f32 viewmodel_fov_degrees = 74.0f;
    Vec3 viewmodel_euler_radians{0.0f, 0.0f, 0.0f}; // pitch (X), yaw (Y), roll (Z)
    f32 viewmodel_scale = 1.0f;
    std::array<f32, 12> lightstyles{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    FogParams fog{};
    std::array<DynamicPointLight, kMaxDynamicPointLights> dynamic_lights{};
    u32 dynamic_light_count = 0u;
    PipCameraDesc pip_camera{};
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
    u8 blend_mode = 0;  // 0 = opaque, 1 = alpha, 2 = additive
    f32 alpha = 1.0f;
    Vec3 center_yup{};
    bool alpha_masked = false; // True for '{' / rendermode 4 cutouts & STUDIO_NF_MASKED MDLs
    u8 render_mode = 0u;       // GoldSrc kRenderNormal(0)..kRenderTransAdd(5)
    u8 render_fx = 0u;         // GoldSrc kRenderFxNone(0)..kRenderFxGlowShell(19)
    Vec3 render_color{1.0f, 1.0f, 1.0f};
    u8 view_mask = kViewMaskAll;
};

struct TranslucentDrawOrder {
    std::vector<std::size_t> alpha_indices;    // Sorted farthest-first from camera
    std::vector<std::size_t> additive_indices; // Unsorted additive batches
};

[[nodiscard]] TranslucentDrawOrder sort_translucent_back_to_front(
    Vec3 camera_yup,
    std::span<const WorldBatchData> batches,
    u8 view_mask_filter = kViewMaskAll
);

[[nodiscard]] SceneFxUniforms build_scene_fx_uniforms(const FrameInput& input, bool is_viewmodel) noexcept;
[[nodiscard]] Vec2 pack_studio_ambient_rgb(Vec3 rgb) noexcept;
[[nodiscard]] Vec3 unpack_studio_ambient_rgb(Vec2 lm_uv) noexcept;
[[nodiscard]] f32 evaluate_goldsrc_renderfx_alpha(
    u8 render_fx,
    f32 base_alpha,
    f32 time_seconds,
    Vec3 pos_yup = {},
    Vec3 camera_yup = {}
) noexcept;
[[nodiscard]] Vec3 compute_camera_up_with_roll(
    Vec3 forward,
    f32 roll_radians,
    bool underwater_warp,
    f32 time_seconds
) noexcept;
[[nodiscard]] std::vector<u8> build_procedural_decal_atlas_rgba8(u32& out_width, u32& out_height);

struct WorldUploadData {
    std::span<const WorldVertexData> vertices;
    std::span<const u32> indices;
    std::span<const WorldBatchData> batches;
    std::vector<WorldTextureData> textures;
    WorldTextureData lightmap_atlas;
};

struct SpriteVertexData {
    f32 center[3];
    f32 corner[2];
    f32 uv[2];
    f32 color[4];
};

struct SpriteBatchData {
    u32 texture_index = 0;
    u32 first_vertex = 0;
    u32 vertex_count = 0;
    bool additive = true;
};

struct SpriteUploadData {
    std::span<const SpriteVertexData> vertices;
    std::span<const SpriteBatchData> batches;
    std::vector<WorldTextureData> textures;
};

struct HudVertexData {
    f32 pos[2];
    f32 uv[2];
    f32 color[4];
};

enum class UiTextureSlot : u8 {
    Font = 0,
    Background = 1,
    HudSprites = 2,
    Preview = 3,
    Count = 4
};

struct HudDrawBatch {
    u32 first_vertex = 0;
    u32 vertex_count = 0;
    UiTextureSlot texture = UiTextureSlot::Font;
    bool additive = false;
};

struct ViewmodelUploadData {
    std::span<const WorldVertexData> vertices;
    std::span<const u32> indices;
    std::span<const WorldBatchData> batches;
    std::vector<WorldTextureData> textures;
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
    std::string pipeline_cache_path = "gsr_pipeline_cache.bin";
    bool vsync = false; // v0.8.7: uncapped FPS by default (gl_vsync 0)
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
