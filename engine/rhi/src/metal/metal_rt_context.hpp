#pragma once

#include "metal/metal_device_internal.hpp"

#if defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL

#include <array>
#include <cstddef>
#include <vector>

namespace gsr::rhi::metal_detail {

// Per-frame uniform buffer bound via MTLBuffer (larger than 128-byte push-constant budget).
// Exact layout match with MSL RtFrameUniforms in metal_rt_shaders.hpp.
struct alignas(16) RtFrameUniforms {
    f32 inv_view_proj[16]{};
    f32 view_proj[16]{};
    f32 prev_view_proj[16]{};
    f32 camera_pos_near[4]{0.0f, 0.0f, 0.0f, 4.0f};
    f32 camera_fwd_far[4]{0.0f, 0.0f, -1.0f, 16384.0f};
    f32 sky_ambient_pre_exp[4]{0.08f, 0.09f, 0.11f, 1.0f};
    f32 sun_dir_enabled[4]{0.35f, 0.85f, 0.38f, 0.0f};
    f32 sun_color_ao_radius[4]{0.0f, 0.0f, 0.0f, 56.0f};
    f32 lightstyles[12]{
        1.0f, 1.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f
    };
    u32 dims_frame[4]{1u, 1u, 1u, 1u};
    u32 counts_flags[4]{0u, 0u, 0u, 0u};
    u32 scene_counts[4]{0u, 0u, 0u, 0u};
    f32 tonemap_params[4]{1.0f, 1.0f, 0.0f, 0.65f};
    f32 svgf_params[4]{0.10f, 0.20f, 128.0f, 1.0f};
};
static_assert(sizeof(RtFrameUniforms) == 400u, "RtFrameUniforms must match MSL layout (400 bytes)");

// Compact per-pass push constants bound via setBytes:length:atIndex: (strictly <= 128 bytes).
struct alignas(16) RtPassPushConstants {
    u32 atrous_step_size = 1u;
    u32 debug_view = 0u;
    u32 pass_flags = 0u;
    u32 pad = 0u;
    f32 phi_color = 4.0f;
    f32 phi_normal = 128.0f;
    f32 phi_depth = 1.0f;
    f32 history_clamp_k = 1.5f;
};
static_assert(sizeof(RtPassPushConstants) == 32u, "RtPassPushConstants must be 32 bytes");
static_assert(sizeof(RtPassPushConstants) <= 128u, "Push constants must remain <= 128 bytes");

struct MetalRtDispatchInputs {
    id<MTLCommandBuffer> command_buffer = nil;
    u32 frame_slot = 0u;
    Extent2D render_extent{};
    Extent2D display_extent{};
    RayTracingConfig config{};
    RayTracingCaps caps{};
    FrameInput frame_input{};
    math::Mat4 view_proj{};
    math::Mat4 inv_view_proj{};
    math::Mat4 prev_view_proj{};
    Vec3 camera_forward{0.0f, 0.0f, -1.0f};
    f32 camera_near = 4.0f;
    f32 camera_far = 16384.0f;
    id<MTLBuffer> world_vb = nil;
    u32 world_vertex_count = 0u;
    id<MTLBuffer> dyn_ent_vb = nil;
    u32 dyn_ent_vertex_count = 0u;
    id<MTLTexture> raster_scene_input = nil; // Optional external raster HDR input (falls back to internal SceneColorHDR)
    u32 atrous_iterations = 4u;
};

// Apple Silicon M1+ inline Ray Tracing + SVGF + HDR Composite/Debug context.
//
// Invariants (docs/specs/RAY_TRACING.md):
//   - Zero GPU VRAM allocated while r_rt_mode == 0 (lazy allocation + release_targets()).
//   - All MTL* symbols remain strictly inside engine/rhi/src/metal/.
//   - Static world BLAS uses compaction (writeCompactedAccelerationStructureSize +
//     copyAndCompactAccelerationStructure); dynamic brush submodels & entities use
//     MTLAccelerationStructureUsageRefit + 3-frame scratch & TLAS rings.
class MetalRtContext {
public:
    static constexpr u32 kRtFramesInFlight = kMaxFramesInFlight;

    MetalRtContext() = default;
    ~MetalRtContext();

    MetalRtContext(const MetalRtContext&) = delete;
    MetalRtContext& operator=(const MetalRtContext&) = delete;

    // Stores device/queue references only -- allocates ZERO VRAM while r_rt_mode == 0.
    bool initialize(
        id<MTLDevice> device,
        id<MTLCommandQueue> command_queue,
        bool hardware_rt_supported,
        bool tile_based_gpu
    );

    // Releases all GPU textures, pipelines, BLAS/TLAS, scratch rings, and scene buffers.
    void shutdown();

    // Releases render/display-resolution guide, SVGF, HDR, and HudlessColor textures
    // so dropping back to r_rt_mode == 0 frees VRAM immediately.
    void release_targets();

    // Lazily compiles embedded MSL 2.4+ ray tracing kernels into MTLComputePipelineStates.
    bool ensure_pipelines();

    // Lazily allocates or resizes all RAY_TRACING.md Section 3 MTLTexture targets.
    bool ensure_targets(Extent2D render_extent, Extent2D display_extent);

    // Records static/dynamic RT scene partitions, materials, and lights; builds & compacts
    // the static world BLAS immediately if RT targets are active, or defers until first RT frame.
    bool upload_world_scene(
        const RtWorldSceneUpload& scene,
        id<MTLBuffer> world_vb,
        std::size_t world_vertex_count
    );

    // Updates per-frame dynamic lights, viewmodel isolation metadata, and camera cut reset.
    void update_frame_motion(const RtFrameMotionData& motion);

    // Requests a 1-frame SVGF temporal history reset on map change, respawn, resize, or mode toggle.
    void request_temporal_reset() noexcept;

    // Encodes dynamic BLAS refit/build, TLAS build, inline ray-tracing lighting pass,
    // mutually-exclusive built-in SVGF denoiser, and Linear HDR composite / r_rt_debug views.
    // Returns true when an RT frame was encoded; returns false when r_rt_mode == 0 or unavailable.
    bool encode_rt_frame(const MetalRtDispatchInputs& inputs);

    [[nodiscard]] bool is_supported() const noexcept { return hardware_rt_supported_; }
    [[nodiscard]] bool is_tile_based_gpu() const noexcept { return tile_based_gpu_; }
    [[nodiscard]] bool is_pipeline_ready() const noexcept { return pipelines_ready_; }
    [[nodiscard]] bool targets_allocated() const noexcept { return targets_allocated_; }
    [[nodiscard]] bool has_static_blas() const noexcept { return static_cast<bool>(static_world_blas_); }
    [[nodiscard]] Extent2D allocated_render_extent() const noexcept { return render_extent_; }
    [[nodiscard]] Extent2D allocated_display_extent() const noexcept { return display_extent_; }
    [[nodiscard]] u64 compacted_static_blas_bytes() const noexcept { return compacted_static_blas_bytes_; }
    [[nodiscard]] u64 estimated_target_vram_bytes() const noexcept { return estimated_target_vram_bytes_; }
    [[nodiscard]] const RtSceneStats& stats() const noexcept { return scene_stats_; }

    // Guide-buffer & output texture accessors for MetalDevice G-buffer / Hud2D integration.
    [[nodiscard]] id<MTLTexture> depth_hw() const noexcept { return depth_hw_.get(); }
    [[nodiscard]] id<MTLTexture> viewmodel_depth_hw() const noexcept { return viewmodel_depth_hw_.get(); }
    [[nodiscard]] id<MTLTexture> linear_depth() const noexcept { return linear_depth_[history_idx_].get(); }
    [[nodiscard]] id<MTLTexture> motion_vectors() const noexcept { return motion_vectors_.get(); }
    [[nodiscard]] id<MTLTexture> world_normal_roughness() const noexcept { return world_normal_roughness_[history_idx_].get(); }
    [[nodiscard]] id<MTLTexture> diffuse_albedo() const noexcept { return diffuse_albedo_.get(); }
    [[nodiscard]] id<MTLTexture> specular_albedo() const noexcept { return specular_albedo_.get(); }
    [[nodiscard]] id<MTLTexture> specular_hit_distance() const noexcept { return specular_hit_distance_.get(); }
    [[nodiscard]] id<MTLTexture> reactive_mask() const noexcept { return reactive_mask_.get(); }
    [[nodiscard]] id<MTLTexture> transparency_mask() const noexcept { return transparency_mask_.get(); }
    [[nodiscard]] id<MTLTexture> raw_noisy_diffuse() const noexcept { return raw_noisy_diffuse_.get(); }
    [[nodiscard]] id<MTLTexture> raw_noisy_specular() const noexcept { return raw_noisy_specular_.get(); }
    [[nodiscard]] id<MTLTexture> scene_color_hdr() const noexcept { return scene_color_hdr_.get(); }
    [[nodiscard]] id<MTLTexture> upscaled_color_hdr() const noexcept { return upscaled_color_hdr_.get(); }
    [[nodiscard]] id<MTLTexture> hudless_color() const noexcept { return hudless_color_.get(); }

private:
    ObjCPtr<id<MTLTexture>> create_private_texture(
        MTLPixelFormat format,
        u32 width,
        u32 height,
        MTLTextureUsage usage
    ) const;

    bool ensure_shared_buffer(
        ObjCPtr<id<MTLBuffer>>& buf,
        std::size_t& capacity_bytes,
        std::size_t required_bytes
    ) const;

    bool ensure_private_buffer(
        ObjCPtr<id<MTLBuffer>>& buf,
        std::size_t& capacity_bytes,
        std::size_t required_bytes
    ) const;

    bool ensure_ring_buffers();
    bool sync_static_scene_and_blas(id<MTLBuffer> world_vb, u32 world_vertex_count);
    bool build_and_compact_static_world_blas(id<MTLBuffer> world_vb, u32 world_vertex_count);
    bool encode_dynamic_blas_and_tlas(
        id<MTLCommandBuffer> cmd_buf,
        u32 slot,
        id<MTLBuffer> world_vb,
        u32 world_vertex_count,
        id<MTLBuffer> dyn_ent_vb,
        u32 dyn_ent_vertex_count,
        u32& out_instance_count
    );

    u32 upload_frame_lights(u32 slot);

    ObjCPtr<id<MTLDevice>> device_;
    ObjCPtr<id<MTLCommandQueue>> command_queue_;
    bool hardware_rt_supported_ = false;
    bool tile_based_gpu_ = false;
    bool pipelines_ready_ = false;
    bool targets_allocated_ = false;
    bool temporal_reset_pending_ = true;
    bool static_scene_dirty_ = false;

    Extent2D render_extent_{};
    Extent2D display_extent_{};
    u32 history_idx_ = 0u;
    u32 frame_index_ = 0u;
    u64 compacted_static_blas_bytes_ = 0u;
    u64 estimated_target_vram_bytes_ = 0u;
    RtSceneStats scene_stats_{};

    // Lazily compiled compute pipelines (MSL 2.4+ / metal::raytracing).
    ObjCPtr<id<MTLComputePipelineState>> rt_lighting_pso_;
    ObjCPtr<id<MTLComputePipelineState>> svgf_temporal_pso_;
    ObjCPtr<id<MTLComputePipelineState>> svgf_atrous_pso_;
    ObjCPtr<id<MTLComputePipelineState>> composite_debug_pso_;

    // RAY_TRACING.md Section 3 G-Buffer / Guide / SVGF / HDR / Pre-UI textures (lazy).
    ObjCPtr<id<MTLTexture>> depth_hw_;
    ObjCPtr<id<MTLTexture>> viewmodel_depth_hw_;
    std::array<ObjCPtr<id<MTLTexture>>, 2u> linear_depth_{};
    ObjCPtr<id<MTLTexture>> motion_vectors_;
    std::array<ObjCPtr<id<MTLTexture>>, 2u> world_normal_roughness_{};
    ObjCPtr<id<MTLTexture>> diffuse_albedo_;
    ObjCPtr<id<MTLTexture>> specular_albedo_;
    ObjCPtr<id<MTLTexture>> specular_hit_distance_;
    ObjCPtr<id<MTLTexture>> reactive_mask_;
    ObjCPtr<id<MTLTexture>> transparency_mask_;
    ObjCPtr<id<MTLTexture>> raw_noisy_diffuse_;
    ObjCPtr<id<MTLTexture>> raw_noisy_specular_;
    std::array<ObjCPtr<id<MTLTexture>>, 2u> svgf_temporal_diffuse_{};
    std::array<ObjCPtr<id<MTLTexture>>, 2u> svgf_temporal_specular_{};
    std::array<ObjCPtr<id<MTLTexture>>, 2u> svgf_moments_{};
    std::array<ObjCPtr<id<MTLTexture>>, 2u> svgf_atrous_diffuse_{};
    std::array<ObjCPtr<id<MTLTexture>>, 2u> svgf_atrous_specular_{};
    ObjCPtr<id<MTLTexture>> scene_color_hdr_;
    ObjCPtr<id<MTLTexture>> upscaled_color_hdr_;
    ObjCPtr<id<MTLTexture>> hudless_color_;

    // CPU-side scene cache (allows zero-VRAM deferred GPU upload when r_rt_mode == 0).
    std::vector<u32> static_world_indices_cpu_;
    std::vector<u32> static_tri_materials_cpu_;
    std::vector<u32> dyn_submodel_indices_cpu_;
    std::vector<u32> dyn_submodel_tri_materials_cpu_;
    std::vector<RtMaterialData> materials_cpu_;
    std::vector<RtLightData> static_lights_cpu_;
    std::vector<RtLightData> frame_lights_cpu_;
    Vec3 sky_ambient_linear_{0.08f, 0.09f, 0.11f};
    Vec3 sun_direction_yup_{0.35f, 0.85f, 0.38f};
    Vec3 sun_color_linear_{0.0f, 0.0f, 0.0f};
    bool has_sun_light_ = false;
    u32 static_tri_count_ = 0u;
    u32 dyn_submodel_tri_count_ = 0u;

    // Static GPU scene buffers & compacted static world BLAS.
    // Stored as id<MTLResource> (macOS 10.11+) and bridged to id<MTLAccelerationStructure>
    // inside @available(macOS 11.0, iOS 14.0, *) blocks for deployment-target hygiene.
    ObjCPtr<id<MTLBuffer>> dummy_zero_buf_;
    ObjCPtr<id<MTLBuffer>> materials_buf_;
    std::size_t materials_buf_cap_ = 0u;
    ObjCPtr<id<MTLBuffer>> static_indices_buf_;
    std::size_t static_indices_buf_cap_ = 0u;
    ObjCPtr<id<MTLBuffer>> static_tri_materials_buf_;
    std::size_t static_tri_materials_buf_cap_ = 0u;
    ObjCPtr<id<MTLBuffer>> dyn_submodel_indices_buf_;
    std::size_t dyn_submodel_indices_buf_cap_ = 0u;
    ObjCPtr<id<MTLBuffer>> dyn_submodel_tri_materials_buf_;
    std::size_t dyn_submodel_tri_materials_buf_cap_ = 0u;
    ObjCPtr<id<MTLResource>> static_world_blas_;

    // 3-frame dynamic BLAS (refit-capable), TLAS, instance descriptor, uniform, light & scratch rings.
    std::array<ObjCPtr<id<MTLResource>>, kRtFramesInFlight> dyn_submodel_blas_{};
    std::array<u32, kRtFramesInFlight> dyn_submodel_blas_tri_count_{};
    std::array<bool, kRtFramesInFlight> dyn_submodel_blas_built_{};

    std::array<ObjCPtr<id<MTLResource>>, kRtFramesInFlight> dyn_entity_blas_{};
    std::array<u32, kRtFramesInFlight> dyn_entity_blas_tri_count_{};
    std::array<bool, kRtFramesInFlight> dyn_entity_blas_built_{};

    std::array<ObjCPtr<id<MTLResource>>, kRtFramesInFlight> tlas_{};
    std::array<std::size_t, kRtFramesInFlight> tlas_size_bytes_{};
    std::array<ObjCPtr<id<MTLBuffer>>, kRtFramesInFlight> tlas_instance_buf_{};
    std::array<std::size_t, kRtFramesInFlight> tlas_instance_cap_{};
    std::array<ObjCPtr<id<MTLBuffer>>, kRtFramesInFlight> scratch_ring_buf_{};
    std::array<std::size_t, kRtFramesInFlight> scratch_ring_cap_{};
    std::array<ObjCPtr<id<MTLBuffer>>, kRtFramesInFlight> uniform_ring_buf_{};
    std::array<ObjCPtr<id<MTLBuffer>>, kRtFramesInFlight> frame_lights_ring_buf_{};
};

} // namespace gsr::rhi::metal_detail

#endif // defined(__APPLE__) && defined(GSR_HAS_METAL) && GSR_HAS_METAL
