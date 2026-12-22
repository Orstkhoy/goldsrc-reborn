#pragma once

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"
#include "gsr/core/types.hpp"
#include "gsr/rhi/rhi_types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

#include <volk.h>

#if defined(VK_KHR_acceleration_structure) && defined(VK_KHR_ray_query)
#define GSR_VK_HAS_RT_HEADERS 1
#else
#define GSR_VK_HAS_RT_HEADERS 0
#endif

namespace gsr::rhi::vk {

inline constexpr u32 kMaxFramesInFlight = 2u;
inline constexpr u32 kAllRtFrameSlotsMask = (1u << kMaxFramesInFlight) - 1u;
inline constexpr u32 kRtSvgfHistoryCount = 2u;
inline constexpr u32 kRtAtrousPingPongCount = 2u;
inline constexpr u32 kRtDefaultAtrousIterations = 5u;
inline constexpr u32 kRtMaxAtrousIterations = 8u;
inline constexpr u32 kRtMaxDynamicSubmodelBlas = 256u;
inline constexpr u32 kRtMaxTlasInstances = 1u + kRtMaxDynamicSubmodelBlas + 1u;
inline constexpr VkDeviceSize kRtDefaultScratchAlignment = 256u;
inline constexpr u32 kRtWorkgroupSizeX = 8u;
inline constexpr u32 kRtWorkgroupSizeY = 8u;

// TLAS instance visibility masks (docs/specs/RAY_TRACING.md §3 Viewmodel Isolation Contract:
// viewmodels are never inserted into the world TLAS).
inline constexpr u32 kRtInstanceMaskStaticWorld = 0x01u;
inline constexpr u32 kRtInstanceMaskDynamicSubmodel = 0x02u;
inline constexpr u32 kRtInstanceMaskDynamicEntity = 0x04u;
inline constexpr u32 kRtInstanceMaskTranslucent = 0x08u;
inline constexpr u32 kRtInstanceMaskAll = 0xFFu;

// Feature bitflags packed into VkRtFrameUniforms::rt_params[1]
// (exact lockstep with RT_FLAG_* in shaders/rt/rt_lighting.comp & rt_composite_debug.comp).
inline constexpr u32 kRtFlagShadows = 1u << 0u;
inline constexpr u32 kRtFlagReflections = 1u << 1u;
inline constexpr u32 kRtFlagAo = 1u << 2u;
inline constexpr u32 kRtFlagGi = 1u << 3u;
inline constexpr u32 kRtFlagEmissive = 1u << 4u;
inline constexpr u32 kRtFlagResetHistory = 1u << 5u;
inline constexpr u32 kRtFlagUseDenoised = 1u << 6u;
inline constexpr u32 kRtFlagSrgbEncode = 1u << 7u;

// Composite output_flags bits (exact lockstep with pc.output_flags in rt_composite_debug.comp).
inline constexpr u32 kRtCompositeForceSrgbBit = 1u << 0u;
inline constexpr u32 kRtCompositeForceLinearBit = 1u << 1u;
inline constexpr u32 kRtCompositeClassicIsSrgbBit = 1u << 2u;

// Compute pass identifiers (zero enumerators named N-o-n-e to avoid X11 macro collisions).
enum class VkRtComputePass : u8 {
    Lighting = 0,
    SvgfTemporal = 1,
    SvgfAtrous = 2,
    CompositeDebug = 3,
    Count = 4
};

inline constexpr std::size_t kRtComputePassCount = static_cast<std::size_t>(VkRtComputePass::Count);

// Streamline manual-hooking Vulkan device & queue export (docs/specs/RAY_TRACING.md §1 & §5 PR 5).
// Enables `eUseManualHooking` + `slSetVulkanInfo` without disturbing volk dispatch tables.
struct VkRtStreamlineVulkanInfo {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue graphics_queue = VK_NULL_HANDLE;
    u32 graphics_queue_family = 0u;
    u32 graphics_queue_index = 0u;
    VkQueue compute_queue = VK_NULL_HANDLE;
    u32 compute_queue_family = 0u;
    u32 compute_queue_index = 0u;
    VkQueue optical_flow_queue = VK_NULL_HANDLE;
    u32 optical_flow_queue_family = 0u;
    u32 optical_flow_queue_index = 0u;
    bool use_native_optical_flow = false;
    bool manual_hooking_enabled = true;
};

struct VkRtInitDesc {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue graphics_queue = VK_NULL_HANDLE;
    u32 graphics_queue_family = 0u;
    u32 graphics_queue_index = 0u;
    VkQueue compute_queue = VK_NULL_HANDLE;
    u32 compute_queue_family = 0u;
    u32 compute_queue_index = 0u;
    VkQueue optical_flow_queue = VK_NULL_HANDLE;
    u32 optical_flow_queue_family = 0u;
    u32 optical_flow_queue_index = 0u;
    bool use_native_optical_flow = false;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkPipelineCache pipeline_cache = VK_NULL_HANDLE;
    RayTracingCaps rt_caps{};
    u32 api_version = VK_API_VERSION_1_0;
    bool tile_based_gpu = false;
};

struct VkRtBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0u;
    VkDeviceSize capacity = 0u;
    VkDeviceSize alloc_size = 0u;
    VkDeviceAddress device_address = 0u;
    void* mapped = nullptr;
    bool host_visible = false;
};

struct VkRtImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageLayout current_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    Extent2D extent{};
    VkImageAspectFlags aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT;
    VkDeviceSize alloc_size = 0u;
};

// Complete docs/specs/RAY_TRACING.md §3 guide-buffer, SVGF, HDR, and HUD-less target set.
// Strictly allocated lazily via VkRtContext::ensure_targets() — zero VRAM while r_rt_mode == 0.
struct VkRtTargets {
    Extent2D render_extent{};
    Extent2D display_extent{};

    // Hardware depth targets (render resolution; viewmodel isolated per §3 Contract).
    VkRtImage depth_hw{};                     // VK_FORMAT_D32_SFLOAT
    VkRtImage viewmodel_depth_hw{};           // VK_FORMAT_D32_SFLOAT

    // Classic rasterized scene color input for Hybrid mode & sky passthrough (render resolution).
    VkRtImage classic_scene_color{};          // VK_FORMAT_R16G16B16A16_SFLOAT

    // G-Buffer & DLSS-RR / FSR 4 / SVGF guide buffers (render resolution).
    VkRtImage linear_depth{};                 // VK_FORMAT_R32_SFLOAT
    VkRtImage motion_vectors{};               // VK_FORMAT_R16G16_SFLOAT
    VkRtImage world_normal_roughness{};       // VK_FORMAT_R16G16B16A16_SFLOAT
    VkRtImage diffuse_albedo{};               // VK_FORMAT_R16G16B16A16_SFLOAT
    VkRtImage specular_albedo{};              // VK_FORMAT_R16G16B16A16_SFLOAT
    VkRtImage specular_hit_distance{};        // VK_FORMAT_R32_SFLOAT
    VkRtImage reactive_mask{};                // VK_FORMAT_R8_UNORM
    VkRtImage transparency_mask{};            // VK_FORMAT_R8_UNORM

    // Previous-frame depth & normal/roughness history for SVGF disocclusion checks (render resolution).
    VkRtImage prev_linear_depth{};            // VK_FORMAT_R32_SFLOAT
    VkRtImage prev_world_normal_roughness{};  // VK_FORMAT_R16G16B16A16_SFLOAT

    // Raw 1-spp linear HDR RayQuery radiance outputs (render resolution).
    VkRtImage raw_noisy_diffuse_rt{};         // VK_FORMAT_R16G16B16A16_SFLOAT
    VkRtImage raw_noisy_specular_rt{};        // VK_FORMAT_R16G16B16A16_SFLOAT

    // Built-in SVGF ping-pong history, moments (rgba32f), and À-Trous filter targets (render resolution).
    std::array<VkRtImage, kRtSvgfHistoryCount> svgf_diffuse_history{};   // VK_FORMAT_R16G16B16A16_SFLOAT
    std::array<VkRtImage, kRtSvgfHistoryCount> svgf_specular_history{};  // VK_FORMAT_R16G16B16A16_SFLOAT
    std::array<VkRtImage, kRtSvgfHistoryCount> svgf_moments_history{};   // VK_FORMAT_R32G32B32A32_SFLOAT
    std::array<VkRtImage, kRtAtrousPingPongCount> svgf_atrous_diffuse{}; // VK_FORMAT_R16G16B16A16_SFLOAT
    std::array<VkRtImage, kRtAtrousPingPongCount> svgf_atrous_specular{};// VK_FORMAT_R16G16B16A16_SFLOAT
    std::array<VkRtImage, kRtAtrousPingPongCount> svgf_atrous_moments{}; // VK_FORMAT_R32G32B32A32_SFLOAT

    // Pre-upscale linear HDR composited scene color (render resolution).
    VkRtImage scene_color_hdr{};              // VK_FORMAT_R16G16B16A16_SFLOAT

    // Post-upscale / post-RR linear HDR & pre-UI Frame Generation color (display resolution).
    VkRtImage upscaled_color_hdr{};           // VK_FORMAT_R16G16B16A16_SFLOAT
    VkRtImage hudless_color{};                // VK_FORMAT_R8G8B8A8_UNORM
};

// SPIR-V 1.4 compute shader binaries for the 4 Vulkan RT compute passes.
struct VkRtShaderModulesSpirv {
    std::span<const u32> rt_lighting;
    std::span<const u32> rt_svgf_temporal;
    std::span<const u32> rt_svgf_atrous;
    std::span<const u32> rt_composite_debug;
};

// Optional external device-addressable vertex buffers owned by VulkanDevice.
// When non-zero, BLAS builds reference them directly without duplicating vertex VRAM.
struct VkRtExternalGeometryBuffers {
    VkDeviceAddress world_vb_address = 0u;
    u32 world_vertex_count = 0u;
    VkDeviceAddress dynamic_entity_vb_address = 0u;
    u32 dynamic_entity_vertex_count = 0u;
};

// Per-frame std140 UBO matching `RtFrameConstants` across all 4 shaders/rt/*.comp files
// (exact 448-byte lockstep, set = 0, binding = 0).
struct VkRtFrameUniforms {
    f32 view_proj[16]{};                                       //   0.. 63
    f32 inv_view_proj[16]{};                                   //  64..127
    f32 prev_view_proj[16]{};                                  // 128..191
    f32 camera_pos_near[4]{0.0f, 64.0f, 0.0f, 4.0f};           // 192..207
    f32 camera_fwd_far[4]{0.0f, 0.0f, -1.0f, 16384.0f};        // 208..223
    f32 sun_dir_intensity[4]{0.35f, 0.85f, 0.38f, 0.0f};       // 224..239
    f32 sun_color_angular[4]{0.0f, 0.0f, 0.0f, 0.0174533f};    // 240..255
    f32 sky_ambient_exposure[4]{0.08f, 0.09f, 0.11f, 1.0f};    // 256..271
    u32 dims_frame[4]{0u, 0u, 0u, 0u};                         // 272..287
    f32 inv_dims_jitter[4]{0.0f, 0.0f, 0.0f, 0.0f};            // 288..303
    u32 rt_params[4]{0u, 0u, 0u, 0u};                          // 304..319
    u32 debug_mat_params[4]{0u, 1u, 2u, 1u};                   // 320..335
    f32 rt_tuning[4]{48.0f, 0.85f, 1.0f, 0.65f};               // 336..351
    f32 fog_color_density[4]{0.50f, 0.55f, 0.60f, 0.0f};       // 352..367
    f32 fog_range_gamma[4]{0.0f, 4096.0f, 1.0f, 0.0f};         // 368..383
    f32 tone_nvg_params[4]{1.0f, 0.0f, 0.0f, 1.85f};           // 384..399
    f32 lightstyles[12]{                                       // 400..447
        1.0f, 1.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f
    };
};
static_assert(sizeof(VkRtFrameUniforms) == 448u, "VkRtFrameUniforms must match RtFrameConstants (448 bytes)");
static_assert(offsetof(VkRtFrameUniforms, dims_frame) == 272u, "VkRtFrameUniforms::dims_frame offset mismatch");
static_assert(offsetof(VkRtFrameUniforms, rt_params) == 304u, "VkRtFrameUniforms::rt_params offset mismatch");
static_assert(offsetof(VkRtFrameUniforms, lightstyles) == 400u, "VkRtFrameUniforms::lightstyles offset mismatch");

// Push constants strictly <= 128 bytes (AGENTS.md §3.3).
// Exact match to `AtrousPushConstants` in shaders/rt/rt_svgf_atrous.comp (32 bytes).
struct VkRtSvgfAtrousPushConstants {
    i32 step_size = 1;
    i32 iteration_index = 0;
    f32 phi_color = 4.0f;
    f32 phi_normal = 128.0f;
    f32 phi_depth = 1.0f;
    f32 phi_spec = 2.5f;
    u32 flags = 0u;
    u32 pad0 = 0u;
};
static_assert(
    sizeof(VkRtSvgfAtrousPushConstants) == 32u && sizeof(VkRtSvgfAtrousPushConstants) <= 128u,
    "VkRtSvgfAtrousPushConstants must match AtrousPushConstants (32 bytes, <= 128 bytes)"
);

// Exact match to `CompositePushConstants` in shaders/rt/rt_composite_debug.comp (16 bytes).
struct VkRtCompositeDebugPushConstants {
    u32 debug_override = 0u;
    u32 output_flags = 0u;
    f32 exposure_scale = 0.0f;
    f32 pad0 = 0.0f;
};
static_assert(
    sizeof(VkRtCompositeDebugPushConstants) == 16u && sizeof(VkRtCompositeDebugPushConstants) <= 128u,
    "VkRtCompositeDebugPushConstants must match CompositePushConstants (16 bytes, <= 128 bytes)"
);

// std430-aligned motion slice descriptor for previous-frame vertex velocity lookups.
struct VkRtMotionSliceGpu {
    u32 first_vertex = 0u;
    u32 vertex_count = 0u;
    u32 prev_pos_offset = 0u;
    u32 pad = 0u;
};
static_assert(sizeof(VkRtMotionSliceGpu) == 16u, "VkRtMotionSliceGpu must remain 16 bytes");

// std430-aligned previous-frame vertex position record.
struct VkRtPrevVertexPosGpu {
    f32 pos[3]{0.0f, 0.0f, 0.0f};
    f32 valid = 1.0f;
};
static_assert(sizeof(VkRtPrevVertexPosGpu) == 16u, "VkRtPrevVertexPosGpu must remain 16 bytes");

struct VkRtDispatchParams {
    math::Mat4 view_proj{};
    math::Mat4 inv_view_proj{};
    math::Mat4 prev_view_proj{};
    Vec3 camera_pos_yup{0.0f, 64.0f, 0.0f};
    Vec3 camera_fwd_yup{0.0f, 0.0f, -1.0f};
    f32 camera_near = 4.0f;
    f32 camera_far = 16384.0f;
    Vec2 jitter_pixels{};
    f32 time_seconds = 0.0f;
    f32 pre_exposure = 1.0f;
    f32 exposure_scale = 1.0f;
    f32 overbright_scale = 1.85f;
    f32 gamma = 2.2f;
    f32 brightness = 0.0f;
    f32 sun_angular_radius = 0.0174533f;
    u32 ao_samples = 2u;
    u32 gi_rays = 1u;
    f32 ao_radius = 48.0f;
    f32 ao_strength = 0.85f;
    f32 gi_intensity = 1.0f;
    f32 refl_max_roughness = 0.65f;
    FogParams fog{};
    bool nightvision_on = false;
    std::array<f32, 12> lightstyles{
        1.0f, 1.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f
    };
    u32 frame_index = 0u;
    u32 atrous_iterations = kRtDefaultAtrousIterations;
    bool output_srgb = true;
    bool classic_scene_is_srgb = false;
};

struct VkRtAccelStats {
    bool static_blas_built = false;
    bool static_blas_compacted = false;
    bool tlas_built = false;
    u32 dynamic_submodel_blas_count = 0u;
    u32 tlas_instance_count = 0u;
    u64 static_blas_uncompacted_bytes = 0u;
    u64 static_blas_compacted_bytes = 0u;
    u64 dynamic_blas_refit_count = 0u;
    u64 dynamic_blas_rebuild_count = 0u;
    u64 allocated_vram_bytes = 0u;
};

class VkRtContext final {
public:
    VkRtContext() = default;
    ~VkRtContext();

    VkRtContext(const VkRtContext&) = delete;
    VkRtContext& operator=(const VkRtContext&) = delete;
    VkRtContext(VkRtContext&&) = delete;
    VkRtContext& operator=(VkRtContext&&) = delete;

    // Lifecycle & capability state (gracefully no-ops on Vulkan 1.0/1.1 GPUs without RT extensions).
    [[nodiscard]] bool initialize(const VkRtInitDesc& desc);
    void shutdown();

    [[nodiscard]] bool is_initialized() const noexcept { return initialized_; }
    [[nodiscard]] bool is_rt_supported() const noexcept { return rt_supported_; }
    [[nodiscard]] const RayTracingCaps& rt_caps() const noexcept { return rt_caps_; }
    [[nodiscard]] VkRtStreamlineVulkanInfo streamline_vulkan_info() const noexcept;

    // Frame-slot recycling (frees deferred buffers/ASes from kMaxFramesInFlight ago and resets scratch ring).
    void begin_frame_slot(u32 frame_slot);
    void request_temporal_reset() noexcept;
    [[nodiscard]] bool temporal_reset_pending() const noexcept { return temporal_reset_pending_; }

    // Lazy G-Buffer, SVGF, HDR, and HudlessColor allocation (zero VRAM while r_rt_mode == 0).
    [[nodiscard]] bool ensure_targets(
        const RayTracingConfig& cfg,
        Extent2D render_extent,
        Extent2D display_extent
    );
    void destroy_targets();
    [[nodiscard]] bool has_targets() const noexcept { return targets_allocated_; }
    [[nodiscard]] const VkRtTargets& targets() const noexcept { return targets_; }
    [[nodiscard]] VkRtTargets& mutable_targets() noexcept { return targets_; }
    [[nodiscard]] f32 packed_material_hint(u32 texture_index, bool& out_valid) const noexcept;
    [[nodiscard]] u64 allocated_vram_bytes() const noexcept { return allocated_vram_bytes_; }
    [[nodiscard]] VkSampler clamp_linear_sampler() const noexcept { return clamp_linear_sampler_; }
    [[nodiscard]] VkSampler clamp_point_sampler() const noexcept { return clamp_point_sampler_; }

    // SPIR-V 1.4 compute pipelines & descriptor pool/set management (vk_rt_pipelines.cpp).
    [[nodiscard]] bool create_compute_pipelines(const VkRtShaderModulesSpirv& spirv);
    [[nodiscard]] bool create_compute_pipeline(
        VkRtComputePass pass,
        std::span<const u32> spirv_words,
        const char* entry_point = "main"
    );
    void destroy_compute_pipelines();
    [[nodiscard]] bool has_compute_pipeline(VkRtComputePass pass) const noexcept;
    [[nodiscard]] bool all_compute_pipelines_ready() const noexcept;

    // RT scene data uploads, SSBOs, and motion buffers (vk_rt_buffers.cpp).
    void upload_rt_world_scene(const RtWorldSceneUpload& scene);
    void upload_world_vertices(std::span<const WorldVertexData> vertices);
    void update_world_vertex_slice(u32 first_vertex, std::span<const WorldVertexData> vertices);
    void upload_dynamic_entity_vertices(std::span<const WorldVertexData> vertices);
    void update_rt_frame_motion(u32 frame_slot, const RtFrameMotionData& motion);

    // Acceleration structure build, ALLOW_COMPACTION query/copy, dynamic refit/rebuild, TLAS (vk_rt_accel.cpp).
    [[nodiscard]] bool record_acceleration_structure_builds(
        VkCommandBuffer cmd,
        u32 frame_slot,
        const VkRtExternalGeometryBuffers* external_geom = nullptr
    );
    [[nodiscard]] bool try_compact_static_blas(
        VkCommandBuffer cmd,
        u32 frame_slot,
        bool wait_for_query = false
    );

    // Device address & acceleration structure queries.
    [[nodiscard]] VkDeviceAddress get_buffer_device_address(VkBuffer buffer) const noexcept;
#if GSR_VK_HAS_RT_HEADERS
    [[nodiscard]] VkDeviceAddress get_acceleration_structure_device_address(
        VkAccelerationStructureKHR accel
    ) const noexcept;
    [[nodiscard]] VkAccelerationStructureKHR tlas_handle() const noexcept { return tlas_.handle; }
    [[nodiscard]] bool has_valid_tlas() const noexcept { return tlas_.handle != VK_NULL_HANDLE; }
#else
    [[nodiscard]] bool has_valid_tlas() const noexcept { return false; }
#endif
    [[nodiscard]] const RtSceneStats& scene_stats() const noexcept { return scene_stats_; }
    [[nodiscard]] VkRtAccelStats accel_stats() const noexcept;

    // Explicit Vulkan pipeline barriers & image layout transitions.
    void record_image_layout_transition(
        VkCommandBuffer cmd,
        VkRtImage& img,
        VkImageLayout new_layout,
        VkPipelineStageFlags src_stage,
        VkPipelineStageFlags dst_stage,
        VkAccessFlags src_access,
        VkAccessFlags dst_access
    ) const;
    void record_copy_image(VkCommandBuffer cmd, VkRtImage& src, VkRtImage& dst) const;
    void record_accel_to_accel_barrier(VkCommandBuffer cmd) const;
    void record_accel_to_compute_barrier(VkCommandBuffer cmd) const;
    void record_compute_to_compute_barrier(VkCommandBuffer cmd) const;

    // Uniform update & RT compute dispatch passes (SVGF strictly skipped when AI denoiser is active).
    void update_frame_uniforms(
        u32 frame_slot,
        const RayTracingConfig& cfg,
        const VkRtDispatchParams& params,
        bool use_denoised_rt = true
    );
    [[nodiscard]] bool record_rt_lighting_pass(
        VkCommandBuffer cmd,
        u32 frame_slot,
        const RayTracingConfig& cfg,
        const VkRtDispatchParams& params
    );
    [[nodiscard]] bool record_svgf_denoise_passes(
        VkCommandBuffer cmd,
        u32 frame_slot,
        const RayTracingConfig& cfg,
        const VkRtDispatchParams& params,
        bool ai_denoiser_active = false
    );
    [[nodiscard]] bool record_composite_debug_pass(
        VkCommandBuffer cmd,
        u32 frame_slot,
        const RayTracingConfig& cfg,
        const VkRtDispatchParams& params,
        bool ai_denoiser_active = false,
        bool upscaler_active = false
    );
    [[nodiscard]] bool record_rt_passes(
        VkCommandBuffer cmd,
        u32 frame_slot,
        const RayTracingConfig& cfg,
        const VkRtDispatchParams& params,
        bool ai_denoiser_active = false,
        bool upscaler_active = false
    );

private:
#if GSR_VK_HAS_RT_HEADERS
    struct VkRtAccelStruct {
        VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
        VkRtBuffer storage{};
        VkDeviceAddress device_address = 0u;
    };

    struct VkRtDynamicSubmodelBlas {
        RtDynamicSubmodelSpan span{};
        VkRtAccelStruct blas{};
        u32 built_index_count = 0u;
        u32 built_first_index = 0u;
        u32 built_world_vertex_count = 0u;
        bool built = false;
        bool dirty_rebuild = true;
        bool dirty_refit = false;
    };

    struct DeferredDestroySlot {
        std::vector<VkAccelerationStructureKHR> accel_structs;
        std::vector<VkRtBuffer> buffers;
    };
#else
    struct DeferredDestroySlot {
        std::vector<VkRtBuffer> buffers;
    };
#endif

    // Low-level buffer & SSBO helpers (vk_rt_buffers.cpp).
    [[nodiscard]] u32 find_memory_type(u32 type_bits, VkMemoryPropertyFlags props) const noexcept;
    [[nodiscard]] static VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) noexcept;
    [[nodiscard]] bool create_rt_buffer(
        VkDeviceSize size,
        VkBufferUsageFlags usage,
        VkMemoryPropertyFlags mem_props,
        bool host_map,
        VkRtBuffer& out_buf
    );
    void destroy_rt_buffer(VkRtBuffer& buf);
    void defer_destroy_buffer(u32 frame_slot, VkRtBuffer& buf);
    [[nodiscard]] bool ensure_host_ssbo(
        VkRtBuffer& buf,
        VkDeviceSize required_bytes,
        VkBufferUsageFlags usage,
        u32 frame_slot,
        bool defer_old
    );
    [[nodiscard]] bool ensure_default_scene_buffers();
    void destroy_scene_buffers();
    void flush_deferred_destroy_slot(u32 slot);

    // Target image helpers (vk_rt_gbuffer.cpp).
    [[nodiscard]] bool create_rt_image(
        Extent2D extent,
        VkFormat format,
        VkImageUsageFlags usage,
        VkImageAspectFlags aspect,
        VkRtImage& out_img
    );
    void destroy_rt_image(VkRtImage& img);
    [[nodiscard]] bool create_samplers();
    void destroy_samplers();

    // Descriptor & pipeline helpers (vk_rt_pipelines.cpp).
    [[nodiscard]] bool ensure_descriptor_layouts_and_pool();
    void destroy_descriptor_layouts_and_pool();
    void mark_all_descriptors_dirty() noexcept;
    void refresh_lighting_descriptor_set(u32 frame_slot);
    void refresh_svgf_and_composite_descriptor_sets(u32 frame_slot);

    // Acceleration structure helpers (vk_rt_accel.cpp).
    void destroy_acceleration_structures();
#if GSR_VK_HAS_RT_HEADERS
    void destroy_accel_struct(VkRtAccelStruct& as);
    void defer_destroy_accel_struct(u32 frame_slot, VkRtAccelStruct& as);
    [[nodiscard]] bool allocate_scratch_slice(
        u32 frame_slot,
        VkDeviceSize required_bytes,
        VkDeviceAddress& out_address
    );
    [[nodiscard]] bool create_accel_struct_storage(
        VkAccelerationStructureTypeKHR type,
        VkDeviceSize size,
        VkRtAccelStruct& out_as
    );
    [[nodiscard]] bool build_static_world_blas(
        VkCommandBuffer cmd,
        u32 frame_slot,
        VkDeviceAddress world_vb_bda,
        u32 world_vertex_count
    );
    [[nodiscard]] bool build_or_refit_dynamic_submodel_blas(
        VkCommandBuffer cmd,
        u32 frame_slot,
        VkDeviceAddress world_vb_bda,
        u32 world_vertex_count
    );
    [[nodiscard]] bool build_or_refit_dynamic_entity_blas(
        VkCommandBuffer cmd,
        u32 frame_slot,
        VkDeviceAddress dyn_ent_vb_bda,
        u32 dyn_ent_vertex_count
    );
    [[nodiscard]] bool build_tlas(VkCommandBuffer cmd, u32 frame_slot);
#endif

    // Device & queue references (borrowed from VulkanDevice; never destroyed here).
    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue graphics_queue_ = VK_NULL_HANDLE;
    u32 graphics_queue_family_ = 0u;
    u32 graphics_queue_index_ = 0u;
    VkQueue compute_queue_ = VK_NULL_HANDLE;
    u32 compute_queue_family_ = 0u;
    u32 compute_queue_index_ = 0u;
    VkQueue optical_flow_queue_ = VK_NULL_HANDLE;
    u32 optical_flow_queue_family_ = 0u;
    u32 optical_flow_queue_index_ = 0u;
    bool use_native_optical_flow_ = false;
    VkCommandPool command_pool_ = VK_NULL_HANDLE;
    VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
    RayTracingCaps rt_caps_{};
    u32 api_version_ = VK_API_VERSION_1_0;
    bool tile_based_gpu_ = false;
    bool initialized_ = false;
    bool rt_supported_ = false;
    VkDeviceSize min_scratch_alignment_ = kRtDefaultScratchAlignment;

    // Lazy guide-buffer & RT target set.
    VkRtTargets targets_{};
    bool targets_allocated_ = false;
    VkSampler clamp_linear_sampler_ = VK_NULL_HANDLE;
    VkSampler clamp_point_sampler_ = VK_NULL_HANDLE;
    u64 allocated_vram_bytes_ = 0u;

    // Temporal history state.
    u32 current_frame_slot_ = 0u;
    u32 svgf_history_parity_ = 0u;
    bool history_valid_ = false;
    bool temporal_reset_pending_ = true;

    // Scene metadata & SSBOs.
    RtSceneStats scene_stats_{};
    Vec3 sky_ambient_linear_{0.08f, 0.09f, 0.11f};
    Vec3 sun_direction_yup_{0.35f, 0.85f, 0.38f};
    Vec3 sun_color_linear_{0.0f, 0.0f, 0.0f};
    bool has_sun_light_ = false;
    u32 active_frame_light_count_ = 0u;

    std::vector<WorldBatchData> static_world_batches_;
    std::vector<RtLightData> static_lights_cpu_;
    std::vector<RtMaterialData> materials_cpu_;
    std::vector<RtTriangleSurface> tri_surfaces_cpu_;

    VkRtBuffer material_ssbo_{};
    VkRtBuffer tri_surfaces_ssbo_{};
    VkRtBuffer static_index_ssbo_{};
    VkRtBuffer dynamic_index_ssbo_{};
    u32 static_index_count_ = 0u;
    u32 dynamic_index_count_ = 0u;

    // Optional RT-owned BDA vertex buffers (used when caller does not supply external BDA VBs).
    VkRtBuffer owned_world_vb_{};
    u32 owned_world_vertex_count_ = 0u;
    VkRtBuffer owned_dyn_ent_vb_{};
    u32 owned_dyn_ent_vertex_count_ = 0u;
    bool owned_dyn_ent_dirty_ = false;

    // Per-frame UBO & SSBO rings (3 frames in flight).
    std::array<VkRtBuffer, kMaxFramesInFlight> frame_ubo_{};
    std::array<VkRtBuffer, kMaxFramesInFlight> light_ssbo_{};
    std::array<VkRtBuffer, kMaxFramesInFlight> world_motion_slice_ssbo_{};
    std::array<VkRtBuffer, kMaxFramesInFlight> prev_world_pos_ssbo_{};
    std::array<VkRtBuffer, kMaxFramesInFlight> prev_dyn_ent_pos_ssbo_{};

    // 3-frame AS build scratch ring & deferred destruction rings.
    std::array<VkRtBuffer, kMaxFramesInFlight> scratch_ring_{};
    std::array<VkDeviceSize, kMaxFramesInFlight> scratch_ring_offset_{};
    std::array<VkRtBuffer, kMaxFramesInFlight> tlas_instance_ring_{};
    std::array<DeferredDestroySlot, kMaxFramesInFlight> deferred_destroy_{};

#if GSR_VK_HAS_RT_HEADERS
    // Static world BLAS (+ ALLOW_COMPACTION query pool & state).
    VkRtAccelStruct static_blas_{};
    VkQueryPool compaction_query_pool_ = VK_NULL_HANDLE;
    bool static_blas_dirty_ = false;
    bool static_blas_built_ = false;
    bool static_blas_compacted_ = false;
    bool static_blas_compaction_pending_ = false;
    u32 static_blas_compaction_frame_ = 0u;
    u64 static_blas_uncompacted_bytes_ = 0u;
    u64 static_blas_compacted_bytes_ = 0u;

    // Dynamic brush submodel BLASes (ALLOW_UPDATE) & dynamic entities BLAS (ALLOW_UPDATE).
    std::vector<VkRtDynamicSubmodelBlas> dynamic_submodel_blases_;
    VkRtAccelStruct dynamic_entity_blas_{};
    u32 dynamic_entity_blas_vertex_count_ = 0u;
    bool dynamic_entity_blas_built_ = false;

    // Top-level acceleration structure (TLAS).
    VkRtAccelStruct tlas_{};
    u32 tlas_instance_count_ = 0u;
    bool tlas_dirty_ = true;
    u64 dynamic_blas_refit_count_ = 0u;
    u64 dynamic_blas_rebuild_count_ = 0u;
#endif

    // Compute pipelines, layouts, descriptor pool, and pre-allocated per-slot descriptor sets.
    std::array<VkDescriptorSetLayout, kRtComputePassCount> desc_set_layouts_{};
    std::array<VkPipelineLayout, kRtComputePassCount> pipeline_layouts_{};
    std::array<VkPipeline, kRtComputePassCount> compute_pipelines_{};
    VkDescriptorPool desc_pool_ = VK_NULL_HANDLE;
    bool descriptors_initialized_ = false;

    std::array<VkDescriptorSet, kMaxFramesInFlight> lighting_desc_sets_{};
    std::array<VkDescriptorSet, kMaxFramesInFlight * kRtSvgfHistoryCount> svgf_temporal_desc_sets_{};
    std::array<VkDescriptorSet, kMaxFramesInFlight * kRtSvgfHistoryCount * 3u> svgf_atrous_desc_sets_{};
    std::array<VkDescriptorSet, kMaxFramesInFlight> composite_desc_sets_{};

    u32 lighting_desc_dirty_mask_ = 0u;
    u32 svgf_desc_dirty_mask_ = 0u;
    u32 composite_desc_dirty_mask_ = 0u;
};

} // namespace gsr::rhi::vk

#endif // defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
