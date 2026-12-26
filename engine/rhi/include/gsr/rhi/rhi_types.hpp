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

enum class RayTracingMode : u8 {
    Off = 0,
    Hybrid = 1,
    FullRelight = 2
};

enum class RayTracingDebugView : u8 {
    Off = 0,
    LinearDepth = 1,
    MotionVectors = 2,
    WorldNormals = 3,
    Roughness = 4,
    DiffuseAlbedo = 5,
    SpecularAlbedo = 6,
    SpecularHitDist = 7,
    ReactiveMask = 8,
    RawNoisyRt = 9,
    DenoisedRt = 10
};

enum class RtDenoiserBackend : u8 {
    Auto = 0,
    Off = 1,
    Svgf = 2,
    DlssRayReconstruction = 3,
    FsrRayRegeneration = 4
};

enum class UpscalerBackend : u8 {
    Off = 0,
    Auto = 1,
    DlssSr = 2,
    Fsr = 3,
    DlssNeuralRender = 4
};

enum class UpscalerQuality : u8 {
    NativeAA = 0,
    Quality = 1,
    Balanced = 2,
    Performance = 3,
    UltraPerformance = 4
};

enum class FrameGenMode : u8 {
    Off = 0,
    Auto = 1,
    DlssG = 2,
    FsrFg = 3
};

enum class LowLatencyMode : u8 {
    Off = 0,
    On = 1,
    OnBoost = 2
};

[[nodiscard]] constexpr std::string_view to_string(RayTracingMode mode) noexcept {
    switch (mode) {
        case RayTracingMode::Off:         return "off";
        case RayTracingMode::Hybrid:      return "hybrid";
        case RayTracingMode::FullRelight: return "full";
    }
    return "off";
}

[[nodiscard]] constexpr std::string_view to_string(RtDenoiserBackend denoiser) noexcept {
    switch (denoiser) {
        case RtDenoiserBackend::Auto:                  return "auto";
        case RtDenoiserBackend::Off:                   return "off";
        case RtDenoiserBackend::Svgf:                  return "svgf";
        case RtDenoiserBackend::DlssRayReconstruction: return "dlss_rr";
        case RtDenoiserBackend::FsrRayRegeneration:    return "fsr_rr";
    }
    return "auto";
}

[[nodiscard]] constexpr std::string_view to_string(UpscalerBackend upscaler) noexcept {
    switch (upscaler) {
        case UpscalerBackend::Off:              return "off";
        case UpscalerBackend::Auto:             return "auto";
        case UpscalerBackend::DlssSr:           return "dlss";
        case UpscalerBackend::Fsr:              return "fsr";
        case UpscalerBackend::DlssNeuralRender: return "dlss5";
    }
    return "off";
}

[[nodiscard]] constexpr std::string_view to_string(UpscalerQuality quality) noexcept {
    switch (quality) {
        case UpscalerQuality::NativeAA:         return "native";
        case UpscalerQuality::Quality:          return "quality";
        case UpscalerQuality::Balanced:         return "balanced";
        case UpscalerQuality::Performance:      return "performance";
        case UpscalerQuality::UltraPerformance: return "ultra_performance";
    }
    return "quality";
}

[[nodiscard]] constexpr std::string_view to_string(FrameGenMode fg) noexcept {
    switch (fg) {
        case FrameGenMode::Off:   return "off";
        case FrameGenMode::Auto:  return "auto";
        case FrameGenMode::DlssG: return "dlss_g";
        case FrameGenMode::FsrFg: return "fsr_fg";
    }
    return "off";
}

[[nodiscard]] constexpr std::string_view to_string(LowLatencyMode mode) noexcept {
    switch (mode) {
        case LowLatencyMode::Off:     return "off";
        case LowLatencyMode::On:      return "on";
        case LowLatencyMode::OnBoost: return "boost";
    }
    return "off";
}

[[nodiscard]] RtDenoiserBackend parse_rt_denoiser_backend(std::string_view text) noexcept;
[[nodiscard]] UpscalerBackend parse_upscaler_backend(std::string_view text) noexcept;
[[nodiscard]] UpscalerQuality parse_upscaler_quality(std::string_view text) noexcept;
[[nodiscard]] FrameGenMode parse_frame_gen_mode(std::string_view text) noexcept;
[[nodiscard]] LowLatencyMode parse_low_latency_mode(std::string_view text) noexcept;

struct RayTracingCaps {
    bool hardware_supported = false;
    bool inline_ray_query_supported = false;
    bool pipeline_rt_supported = false;
    u32 dxr_tier = 0u; // 0 = unsupported, 10 = DXR 1.0, 11 = DXR 1.1
    bool dlss_rr_available = false;
    bool dlss_sr_available = false;
    bool dlss_g_available = false;
    bool dlss_nr_available = false;
    bool fsr_upscaler_available = false;
    bool fsr_fg_available = false;
    bool fsr_ray_regen_available = false;
    bool compiled_vk_rt_shaders = false;
    bool compiled_dxil_rt_shaders = false;
};

struct RayTracingConfig {
    RayTracingMode mode = RayTracingMode::Off;
    RayTracingDebugView debug_view = RayTracingDebugView::Off;
    bool shadows = true;
    bool reflections = true;
    bool ao = true;
    bool gi = true;
    bool emissive = true;
    RtDenoiserBackend denoiser = RtDenoiserBackend::Auto;
    UpscalerBackend upscaler = UpscalerBackend::Off;
    UpscalerQuality upscaler_quality = UpscalerQuality::Quality;
    FrameGenMode frame_gen = FrameGenMode::Off;
    LowLatencyMode low_latency = LowLatencyMode::Off;
    f32 pre_exposure = 1.0f;
};

struct RayTracingStatus {
    bool hardware_supported = false;
    bool inline_ray_query_supported = false;
    bool active = false;
    RayTracingMode active_mode = RayTracingMode::Off;
    RtDenoiserBackend active_denoiser = RtDenoiserBackend::Off;
    UpscalerBackend active_upscaler = UpscalerBackend::Off;
    FrameGenMode active_frame_gen = FrameGenMode::Off;
    bool svgf_bypassed_for_ai_denoiser = false;
    Extent2D render_extent{};
    Extent2D display_extent{};
    f32 mip_lod_bias = 0.0f;
    std::string status_label = "OFF";
};

// -----------------------------------------------------------------------------
// PR 2: Ray Tracing Scene Partition, Materials, Lights & Motion Vectors Contract
// -----------------------------------------------------------------------------
enum class RtMaterialClass : u32 {
    Concrete = 0u,
    Metal = 1u,
    Dirt = 2u,
    Vent = 3u,
    Grate = 4u,
    Tile = 5u,
    Water = 6u,
    Wood = 7u,
    Computer = 8u,
    Glass = 9u,
    Flesh = 10u,
    Snow = 11u,
    Sky = 12u,
    Emissive = 13u
};

inline constexpr u32 kRtMatFlagAlphaTested = 1u << 0u;
inline constexpr u32 kRtMatFlagTranslucent = 1u << 1u;
inline constexpr u32 kRtMatFlagAdditive    = 1u << 2u;
inline constexpr u32 kRtMatFlagWater       = 1u << 3u;
inline constexpr u32 kRtMatFlagGlass       = 1u << 4u;
inline constexpr u32 kRtMatFlagChrome      = 1u << 5u;
inline constexpr u32 kRtMatFlagMetal       = 1u << 6u;
inline constexpr u32 kRtMatFlagEmissive    = 1u << 7u;
inline constexpr u32 kRtMatFlagSky         = 1u << 8u;
inline constexpr u32 kRtMatFlagAnimated    = 1u << 9u;
inline constexpr u32 kRtMatFlagScrolling   = 1u << 10u;
inline constexpr u32 kRtMatFlagDecal       = 1u << 11u;
inline constexpr u32 kRtMatFlagViewmodel   = 1u << 12u;

struct alignas(16) RtMaterialData {
    f32 roughness = 0.85f;
    f32 metallic = 0.0f;
    f32 reactive_weight = 0.0f;
    f32 transparency_weight = 0.0f;
    f32 emissive_rgb[3]{0.0f, 0.0f, 0.0f};
    f32 emissive_strength = 0.0f;
    f32 f0_rgb[3]{0.04f, 0.04f, 0.04f};
    u32 surface_flags = 0u;
    u32 material_class = 0u;
    u32 pad[3]{0u, 0u, 0u};
};
static_assert(sizeof(RtMaterialData) == 64, "RtMaterialData must remain 64 bytes across GPU backends");

enum class RtLightType : u32 {
    Point = 0u,
    Spot = 1u,
    DirectionalSun = 2u,
    AreaEmissive = 3u,
    DynamicPoint = 4u,
    FlashlightSpot = 5u
};

inline constexpr u32 kRtLightStyleDynamic = 0xFFFFFFFFu;
inline constexpr u32 kRtMaxFrameLights = 512u;

struct alignas(16) RtLightData {
    f32 position_yup[3]{0.0f, 0.0f, 0.0f};
    f32 radius = 8.0f;
    f32 direction_yup[3]{0.0f, -1.0f, 0.0f};
    f32 range = 512.0f;
    f32 color_linear[3]{1.0f, 1.0f, 1.0f};
    f32 intensity = 1.0f;
    f32 cos_inner_cone = 0.85f;
    f32 cos_outer_cone = 0.70f;
    u32 light_type = 0u;
    u32 lightstyle_index = 0u;
};
static_assert(sizeof(RtLightData) == 64, "RtLightData must remain 64 bytes across GPU backends");

struct alignas(16) RtTriangleSurface {
    u32 packed_normal_oct = 0u;     // lo16/hi16 snorm16 oct-encoded unit Y-up face normal
    u32 packed_albedo_rgba8 = 0u;   // R8G8B8A8 unorm sRGB average texture albedo (a = 255)
    u32 packed_emissive_rgba8 = 0u; // R8G8B8 = emissive color unorm8, A8 = clamp(emissive_strength / 16.0, 0..1)
    u32 material_index = 0u;        // Index into RtMaterialData buffer
};
static_assert(sizeof(RtTriangleSurface) == 16, "RtTriangleSurface must remain 16 bytes across GPU backends");

struct RtDynamicSubmodelSpan {
    u32 model_index = 0u;       // Brush submodel *1..*N (strictly > 0)
    u32 first_vertex = 0u;      // Offset inside world vertex buffer
    u32 vertex_count = 0u;      // Number of vertices in this submodel
    u32 first_index = 0u;       // Offset inside dynamic_submodel_indices
    u32 index_count = 0u;       // Number of indices in this submodel
    u32 texture_index = 0u;     // Representative material index
    bool alpha_masked = false;
    u8 blend_mode = 0u;         // 0 = opaque, 1 = alpha, 2 = additive
    f32 reactive_weight = 0.0f;
    f32 transparency_weight = 0.0f;
};

struct RtVertexMotionSlice {
    u32 first_vertex = 0u;      // Start vertex in world vertex buffer
    u32 vertex_count = 0u;      // Number of vertices updated this frame
    u32 prev_pos_offset = 0u;   // Start index inside RtFrameMotionData::prev_world_slice_positions
};

struct RtViewmodelIsolationInfo {
    bool active_this_frame = false;
    bool isolate_from_world_tlas = true;
    bool isolate_depth_buffer = true;
    bool zero_world_motion_vectors = true;
    f32 reactive_mask_value = 1.0f;
};

struct RtFxReactiveSummary {
    f32 sprite_reactive = 1.0f;
    f32 beam_reactive = 1.0f;
    f32 decal_reactive = 0.95f;
    f32 water_reactive = 0.70f;
    f32 glass_reactive = 0.65f;
    f32 additive_reactive = 0.75f;
    f32 animated_tex_reactive = 0.80f;
    u32 active_dynamic_sprite_verts = 0u;
    u32 active_decal_verts = 0u;
    u32 active_translucent_world_batches = 0u;
};

struct RtWorldSceneUpload;
struct RtFrameMotionData;
struct RtSceneStats;

[[nodiscard]] RtDenoiserBackend resolve_effective_rt_denoiser(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps
) noexcept;
[[nodiscard]] UpscalerBackend resolve_effective_upscaler(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps
) noexcept;
[[nodiscard]] FrameGenMode resolve_effective_frame_gen(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps
) noexcept;
[[nodiscard]] Extent2D compute_upscaler_render_extent(
    Extent2D display_extent,
    UpscalerBackend active_upscaler,
    UpscalerQuality quality
) noexcept;
[[nodiscard]] f32 compute_upscaler_mip_bias(u32 render_width, u32 display_width) noexcept;
[[nodiscard]] u32 compute_jitter_phase_count(u32 render_width, u32 display_width) noexcept;
[[nodiscard]] f32 halton_sequence(u32 index, u32 base) noexcept;
[[nodiscard]] Vec2 halton_jitter_pixels(u32 frame_index, u32 phase_count) noexcept;
[[nodiscard]] RayTracingStatus build_ray_tracing_status(
    const RayTracingConfig& cfg,
    const RayTracingCaps& caps,
    Extent2D display_extent,
    bool pipeline_ready,
    std::string_view unavailable_reason = {}
);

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

// The field of view that all renderers draw, 4:3 horizontal. Low enough for the second zoom of the AWP, 10 degrees (#145).
[[nodiscard]] constexpr f32 drawn_fov_degrees(f32 fov_degrees) noexcept {
    return fov_degrees < 5.0f ? 5.0f : (fov_degrees > 130.0f ? 130.0f : fov_degrees);
}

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

struct RtWorldSceneUpload {
    std::span<const u32> static_world_indices;
    std::span<const WorldBatchData> static_world_batches;
    std::span<const u32> dynamic_submodel_indices;
    std::span<const RtDynamicSubmodelSpan> dynamic_submodels;
    std::span<const RtMaterialData> materials;
    std::span<const RtLightData> static_lights;
    Vec3 sky_ambient_linear{0.08f, 0.09f, 0.11f};
    Vec3 sun_direction_yup{0.35f, 0.85f, 0.38f};
    Vec3 sun_color_linear{0.0f, 0.0f, 0.0f};
    bool has_sun_light = false;
    std::span<const RtTriangleSurface> static_triangle_surfaces;
};

struct RtFrameMotionData {
    std::span<const RtVertexMotionSlice> world_motion_slices;
    std::span<const Vec3> prev_world_slice_positions;
    std::span<const Vec3> prev_dynamic_entity_positions;
    std::span<const RtLightData> frame_lights;
    RtViewmodelIsolationInfo viewmodel_isolation{};
    RtFxReactiveSummary fx_reactive{};
    bool camera_discontinuity_reset = false;
};

struct RtSceneStats {
    u32 static_world_triangles = 0u;
    u32 static_world_batches = 0u;
    u32 dynamic_submodel_count = 0u;
    u32 dynamic_submodel_triangles = 0u;
    u32 material_count = 0u;
    u32 emissive_material_count = 0u;
    u32 static_light_count = 0u;
    u32 frame_light_count = 0u;
    u32 world_motion_slice_count = 0u;
    u32 world_motion_vertex_count = 0u;
    u32 dynamic_entity_motion_vertex_count = 0u;
    u32 temporal_reset_count = 0u;
    bool has_sun_light = false;
    bool viewmodel_isolated = false;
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
    bool has_clip = false;
    u32 clip_x = 0;
    u32 clip_y = 0;
    u32 clip_w = 0;
    u32 clip_h = 0;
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
    RayTracingCaps rt_caps{};
};

} // namespace gsr::rhi
