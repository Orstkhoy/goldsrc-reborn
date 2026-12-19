#pragma once

#include "gsr/core/math.hpp"
#include "gsr/core/types.hpp"
#include "gsr/rhi/rhi_types.hpp"

#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace gsr::rhi::dx12 {

using Microsoft::WRL::ComPtr;

// ============================================================================
// Constants & Feature Flags (docs/specs/RAY_TRACING.md §3, §4, §5)
// ============================================================================
inline constexpr u32 kRtMaxFramesInFlight    = 3u;
inline constexpr u32 kRtSrvUavHeapCapacity   = 256u;
inline constexpr u32 kRtRtvHeapCapacity      = 16u;
inline constexpr u32 kRtDsvHeapCapacity      = 2u;

inline constexpr u32 kRtPassSrvCount         = 12u; // t3..t14
inline constexpr u32 kRtPassUavCount         = 4u;  // u0..u3
inline constexpr u32 kRtPassTableStride      = kRtPassSrvCount + kRtPassUavCount;

// Dedicated RT RTV descriptor heap layout (contiguous 0..7 for single-range MRT bind)
inline constexpr u32 kRtRtvWorldNormalRoughness = 0u;
inline constexpr u32 kRtRtvDiffuseAlbedo        = 1u;
inline constexpr u32 kRtRtvSpecularAlbedo       = 2u;
inline constexpr u32 kRtRtvLinearDepth          = 3u;
inline constexpr u32 kRtRtvMotionVectors        = 4u;
inline constexpr u32 kRtRtvReactiveMask         = 5u;
inline constexpr u32 kRtRtvTransparencyMask     = 6u;
inline constexpr u32 kRtRtvSceneColorHdr        = 7u;
inline constexpr u32 kRtRtvHudlessColor         = 8u;
inline constexpr u32 kRtGbufferMrtCount         = 8u;

// Dedicated RT DSV descriptor heap layout
inline constexpr u32 kRtDsvWorld                = 0u;
inline constexpr u32 kRtDsvViewmodel            = 1u;

// Prebuilt immutable descriptor-table indices inside rt_srv_uav_heap_ (16 slots each)
inline constexpr u32 kRtTableLighting           = 0u;  // 0..15
inline constexpr u32 kRtTableSvgfTemporalP0     = 1u;  // 16..31  (reads hist 0 -> writes hist 1)
inline constexpr u32 kRtTableSvgfTemporalP1     = 2u;  // 32..47  (reads hist 1 -> writes hist 0)
inline constexpr u32 kRtTableSvgfAtrousIter0H0  = 3u;  // 48..63  (reads hist 0 -> writes atrous 0)
inline constexpr u32 kRtTableSvgfAtrousIter0H1  = 4u;  // 64..79  (reads hist 1 -> writes atrous 0)
inline constexpr u32 kRtTableSvgfAtrousIter1H0  = 5u;  // 80..95  (reads atrous 0 + mom 0 -> writes atrous 1)
inline constexpr u32 kRtTableSvgfAtrousIter1H1  = 6u;  // 96..111 (reads atrous 0 + mom 1 -> writes atrous 1)
inline constexpr u32 kRtTableSvgfAtrousIter2H0  = 7u;  // 112..127(reads atrous 1 + mom 0 -> writes atrous 0)
inline constexpr u32 kRtTableSvgfAtrousIter2H1  = 8u;  // 128..143(reads atrous 1 + mom 1 -> writes atrous 0)
inline constexpr u32 kRtTableCompositeSvgf      = 9u;  // 144..159(reads denoised atrous 0)
inline constexpr u32 kRtTableCompositeRaw       = 10u; // 160..175(reads raw noisy RT)
inline constexpr u32 kRtTableCompositeUpscaled  = 11u; // 176..191(reads upscaled linear HDR)

// Standalone utility SRV slots inside rt_srv_uav_heap_
inline constexpr u32 kRtSrvTlasBase             = 192u; // 192..194 (per-frame TLAS SRVs)
inline constexpr u32 kRtSrvDepthHw              = 196u;
inline constexpr u32 kRtSrvViewmodelDepthHw     = 197u;
inline constexpr u32 kRtSrvLinearDepth          = 198u;
inline constexpr u32 kRtSrvMotionVectors        = 199u;
inline constexpr u32 kRtSrvWorldNormalRoughness = 200u;
inline constexpr u32 kRtSrvDiffuseAlbedo        = 201u;
inline constexpr u32 kRtSrvSpecularAlbedo       = 202u;
inline constexpr u32 kRtSrvSpecularHitDistance  = 203u;
inline constexpr u32 kRtSrvReactiveMask         = 204u;
inline constexpr u32 kRtSrvTransparencyMask     = 205u;
inline constexpr u32 kRtSrvRawNoisyDiffuse      = 206u;
inline constexpr u32 kRtSrvRawNoisySpecular     = 207u;
inline constexpr u32 kRtSrvSceneColorHdr        = 208u;
inline constexpr u32 kRtSrvUpscaledColorHdr     = 209u;
inline constexpr u32 kRtSrvHudlessColor         = 210u;

// Feature flags packed into RtDispatchPushConstants::feature_flags
inline constexpr u32 kRtFlagShadows             = 1u << 0u;
inline constexpr u32 kRtFlagReflections         = 1u << 1u;
inline constexpr u32 kRtFlagAo                  = 1u << 2u;
inline constexpr u32 kRtFlagGi                  = 1u << 3u;
inline constexpr u32 kRtFlagEmissive            = 1u << 4u;
inline constexpr u32 kRtFlagResetHistory        = 1u << 5u;
inline constexpr u32 kRtFlagSvgfActive          = 1u << 6u;
inline constexpr u32 kRtFlagHasTlas             = 1u << 7u;
inline constexpr u32 kRtFlagHasSun              = 1u << 8u;
inline constexpr u32 kRtFlagToneMapUpscaled     = 1u << 9u;
inline constexpr u32 kRtFlagPreUpscalerCompose  = 1u << 10u;

// G-Buffer draw flags packed into RtGbufferDrawConstants::draw_flags
inline constexpr u32 kRtGbufFlagHasMaterial     = 1u << 0u;
inline constexpr u32 kRtGbufFlagDynamicEntity   = 1u << 1u;
inline constexpr u32 kRtGbufFlagViewmodel       = 1u << 2u;
inline constexpr u32 kRtGbufFlagTranslucent     = 1u << 3u;
inline constexpr u32 kRtGbufFlagAdditive        = 1u << 4u;
inline constexpr u32 kRtGbufFlagHasRenderColor  = 1u << 5u;
inline constexpr u32 kRtGbufFlagTransColor      = 1u << 6u;

// ============================================================================
// GPU Constant / Push-Constant Layouts
// ============================================================================

struct alignas(256) RtGbufferFrameCB {
    f32 cur_vp_jittered[16]{};
    f32 cur_vp_unjittered[16]{};
    f32 prev_vp_unjittered[16]{};
    f32 cur_vp_rot_unjittered[16]{};
    f32 prev_vp_rot_unjittered[16]{};
    f32 render_size_inv[4]{1280.0f, 720.0f, 1.0f / 1280.0f, 1.0f / 720.0f};
    f32 camera_pos_near[4]{0.0f, 64.0f, 0.0f, 4.0f};
    f32 camera_params[4]{16384.0f, 1.0f, 1.85f, 0.0f};
    f32 flags_params[4]{0.0f, 0.0f, 0.0f, 0.0f};
    f32 lightstyles[12]{
        1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f
    };
    f32 pad[20]{};
};
static_assert(sizeof(RtGbufferFrameCB) == 512u, "RtGbufferFrameCB must remain 512 bytes (256B aligned)");

struct RtGbufferDrawConstants {
    u32 material_index = 0u;
    u32 draw_flags = 0u;
    f32 alpha_override = 1.0f;
    f32 reactive_override = -1.0f;
    f32 transparency_override = -1.0f;
    f32 render_color[3]{1.0f, 1.0f, 1.0f};
};
static_assert(sizeof(RtGbufferDrawConstants) == 32u, "RtGbufferDrawConstants must be 32 bytes (8 DWORDs)");
static_assert(sizeof(RtGbufferDrawConstants) <= 128u, "Push constants must stay <= 128 bytes");

struct alignas(256) RtFrameConstants {
    f32 view_proj[16]{};
    f32 inv_view_proj[16]{};
    f32 prev_view_proj[16]{};
    f32 camera_pos_near[4]{0.0f, 64.0f, 0.0f, 4.0f};
    f32 camera_fwd_far[4]{0.0f, 0.0f, -1.0f, 16384.0f};
    f32 camera_right_fov[4]{1.0f, 0.0f, 0.0f, 1.2f};
    f32 camera_up_aspect[4]{0.0f, 1.0f, 0.0f, 16.0f / 9.0f};
    f32 sky_ambient_time[4]{0.08f, 0.09f, 0.11f, 0.0f};
    f32 sun_dir_has_sun[4]{0.35f, 0.85f, 0.38f, 0.0f};
    f32 sun_color_pre_exp[4]{0.0f, 0.0f, 0.0f, 1.0f};
    f32 jitter_mvec_scale[4]{0.0f, 0.0f, 1.0f, 1.0f};
    f32 dims_and_inv[4]{1280.0f, 720.0f, 1.0f / 1280.0f, 1.0f / 720.0f};
    f32 display_dims_and_inv[4]{1280.0f, 720.0f, 1.0f / 1280.0f, 1.0f / 720.0f};
    f32 pad[40]{};
};
static_assert(sizeof(RtFrameConstants) == 512u, "RtFrameConstants must remain 512 bytes (256B aligned)");

struct RtDispatchPushConstants {
    u32 render_width = 0u;
    u32 render_height = 0u;
    u32 display_width = 0u;
    u32 display_height = 0u;
    u32 rt_mode = 0u;
    u32 debug_view = 0u;
    u32 feature_flags = 0u;
    u32 pass_param = 0u;
    u32 frame_counter = 0u;
    u32 light_count = 0u;
    u32 material_count = 0u;
    u32 history_parity = 0u;
    f32 pre_exposure = 1.0f;
    f32 camera_near = 4.0f;
    f32 camera_far = 16384.0f;
    f32 mip_lod_bias = 0.0f;
};
static_assert(sizeof(RtDispatchPushConstants) == 64u, "RtDispatchPushConstants must be 64 bytes (16 DWORDs)");
static_assert(sizeof(RtDispatchPushConstants) <= 128u, "Push constants must stay <= 128 bytes");

struct RtPassDispatchParams {
    u32 frame_idx = 0u;
    u32 frame_counter = 0u;
    RayTracingConfig config{};
    RtDenoiserBackend active_denoiser = RtDenoiserBackend::Svgf;
    bool reset_history = false;
    math::Mat4 view_proj{};
    math::Mat4 inv_view_proj{};
    math::Mat4 prev_view_proj{};
    Vec3 camera_pos{};
    Vec3 camera_fwd{0.0f, 0.0f, -1.0f};
    Vec3 camera_right{1.0f, 0.0f, 0.0f};
    Vec3 camera_up{0.0f, 1.0f, 0.0f};
    f32 camera_near = 4.0f;
    f32 camera_far = 16384.0f;
    f32 camera_fov_y_rad = 1.2f;
    f32 camera_aspect = 16.0f / 9.0f;
    f32 time_seconds = 0.0f;
    Vec2 jitter_pixels{};
    f32 mip_lod_bias = 0.0f;
};

struct RtTrackedTexture {
    ComPtr<ID3D12Resource> resource;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    u32 width = 0u;
    u32 height = 0u;

    void reset() noexcept {
        resource.Reset();
        state = D3D12_RESOURCE_STATE_COMMON;
        format = DXGI_FORMAT_UNKNOWN;
        width = 0u;
        height = 0u;
    }
};

// ============================================================================
// Self-Contained DX12 DXR Tier 1.1 Ray Tracing, BLAS/TLAS & G-Buffer Subsystem
// ============================================================================
class Dx12RtContext {
public:
    Dx12RtContext() = default;
    ~Dx12RtContext();

    Dx12RtContext(const Dx12RtContext&) = delete;
    Dx12RtContext& operator=(const Dx12RtContext&) = delete;

    // Lightweight initialization: stores device pointer & capability flag with ZERO VRAM allocated
    // while r_rt_mode == 0 (heaps, guide targets, and pipelines allocate lazily on ensure_targets).
    [[nodiscard]] bool initialize(ID3D12Device5* device, bool dxr11_supported);
    void shutdown();

    // Scene & per-frame motion/light upload hooks (safe to call even while r_rt_mode == 0).
    bool upload_world_scene(
        const RtWorldSceneUpload& scene,
        ID3D12Resource* world_vb,
        u32 world_vb_stride,
        u32 world_vert_count
    );
    void update_frame_motion(const RtFrameMotionData& motion, u32 frame_idx);

    // Records static BLAS build + ALLOW_COMPACTION query/compaction, dynamic brush & entity BLAS
    // refit/rebuild, and per-frame TLAS build with explicit D3D12_RESOURCE_BARRIER_TYPE_UAV barriers.
    void record_accel_builds(
        ID3D12GraphicsCommandList4* cmd,
        u32 frame_idx,
        ID3D12Resource* world_vb,
        u32 world_vb_stride,
        ID3D12Resource* dyn_vb,
        u32 dyn_vert_count
    );

    // Lazy target & descriptor allocation; recreates cleanly on resize or render-scale change.
    [[nodiscard]] bool ensure_targets(
        ID3D12Device5* device,
        u32 render_w,
        u32 render_h,
        u32 display_w,
        u32 display_h
    );
    void release_targets() noexcept;

    // Builds compute root signature + 4 DXIL compute PSOs (embedded SM 5.0 fallback for composite/debug
    // if composite_dxil is empty so r_rt_debug 1..10 works out of the box).
    [[nodiscard]] bool build_compute_pipelines(
        std::span<const u8> lighting_dxil,
        std::span<const u8> temporal_dxil,
        std::span<const u8> atrous_dxil,
        std::span<const u8> composite_dxil
    );

    // Builds SM 5.0 MRT G-buffer root signature & graphics PSOs (opaque/alphatest/static/dynamic/
    // translucent/skybox/viewmodel). Called automatically by ensure_targets().
    [[nodiscard]] bool ensure_gbuffer_pipelines();

    // MRT G-Buffer pass helpers (leaves Dx12Device SRV/sampler heaps active for world/MDL textures).
    void begin_gbuffer_pass(
        ID3D12GraphicsCommandList* cmd,
        u32 frame_idx,
        const RtGbufferFrameCB& frame_cb
    );
    void begin_viewmodel_gbuffer_pass(
        ID3D12GraphicsCommandList* cmd,
        u32 frame_idx
    );
    void end_gbuffer_pass(ID3D12GraphicsCommandList* cmd);

    // Full RT + SVGF (skipped when DLSS-RR / FSR-RR AI denoiser is active) + Composite/Debug passes.
    void record_rt_passes(
        ID3D12GraphicsCommandList4* cmd,
        const RtPassDispatchParams& params
    );
    bool record_rt_passes_pre_upscale(
        ID3D12GraphicsCommandList4* cmd,
        const RtPassDispatchParams& params,
        bool expect_ai_denoiser,
        bool expect_upscaler
    );
    void record_rt_post_upscaler_tonemap(
        ID3D12GraphicsCommandList4* cmd,
        const RtPassDispatchParams& params
    );
    void record_rt_svgf_fallback(
        ID3D12GraphicsCommandList4* cmd,
        const RtPassDispatchParams& params
    );
    void record_rt_history_snapshot(
        ID3D12GraphicsCommandList4* cmd
    );

    // Copies display-resolution HudlessColor to the swapchain backbuffer before Pass 4 (Hud2D).
    void copy_hudless_to_backbuffer(
        ID3D12GraphicsCommandList* cmd,
        ID3D12Resource* back_buffer,
        D3D12_RESOURCE_STATES back_buffer_before,
        D3D12_RESOURCE_STATES back_buffer_after
    );

    [[nodiscard]] RtSceneStats stats() const noexcept;
    [[nodiscard]] bool is_initialized() const noexcept { return device_ != nullptr; }
    [[nodiscard]] bool is_dxr11_supported() const noexcept { return dxr11_supported_; }
    [[nodiscard]] bool targets_allocated() const noexcept { return targets_ready_; }
    [[nodiscard]] bool gbuffer_pipelines_ready() const noexcept { return gbuffer_pipelines_ready_; }
    [[nodiscard]] bool compute_pipelines_ready() const noexcept {
        return rt_compute_root_sig_ != nullptr && pso_rt_composite_debug_ != nullptr;
    }
    [[nodiscard]] bool lighting_pipeline_ready() const noexcept { return pso_rt_lighting_ != nullptr; }
    [[nodiscard]] bool svgf_pipelines_ready() const noexcept {
        return pso_rt_svgf_temporal_ != nullptr && pso_rt_svgf_atrous_ != nullptr;
    }
    [[nodiscard]] bool has_valid_tlas(u32 frame_idx) const noexcept {
        const u32 slot = frame_idx % kRtMaxFramesInFlight;
        return tlas_valid_[slot] && tlas_[slot] != nullptr;
    }

    [[nodiscard]] Extent2D render_extent() const noexcept { return {render_w_, render_h_}; }
    [[nodiscard]] Extent2D display_extent() const noexcept { return {display_w_, display_h_}; }

    // Pipeline & heap accessors for Dx12Device G-buffer recording
    [[nodiscard]] ID3D12RootSignature* gbuffer_root_sig() const noexcept { return gbuffer_root_sig_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_opaque_static() const noexcept { return pso_gbuf_opaque_static_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_opaque_dynamic() const noexcept { return pso_gbuf_opaque_dynamic_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_alphatest_static() const noexcept { return pso_gbuf_alphatest_static_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_alphatest_dynamic() const noexcept { return pso_gbuf_alphatest_dynamic_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_nocull_dynamic() const noexcept { return pso_gbuf_nocull_dynamic_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_alphatest_nocull_dynamic() const noexcept { return pso_gbuf_alphatest_nocull_dynamic_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_translucent() const noexcept { return pso_gbuf_translucent_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_additive() const noexcept { return pso_gbuf_additive_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_skybox() const noexcept { return pso_gbuf_skybox_.Get(); }
    [[nodiscard]] ID3D12PipelineState* pso_gbuffer_viewmodel() const noexcept { return pso_gbuf_viewmodel_.Get(); }

    // Previous-position vertex stream views (Slot 1, stride 16B: float4(prev_xyz, valid_flag))
    [[nodiscard]] D3D12_VERTEX_BUFFER_VIEW world_prev_pos_vbv(u32 frame_idx) const noexcept;
    [[nodiscard]] D3D12_VERTEX_BUFFER_VIEW dyn_prev_pos_vbv(u32 frame_idx) const noexcept;
    [[nodiscard]] bool has_world_prev_pos_stream(u32 frame_idx) const noexcept;
    [[nodiscard]] bool has_dyn_prev_pos_stream(u32 frame_idx) const noexcept;

    // Guide-buffer & output resource accessors (for UpscalerAdapter / Streamline / FidelityFX)
    [[nodiscard]] ID3D12Resource* depth_hw() const noexcept { return depth_hw_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* viewmodel_depth_hw() const noexcept { return vm_depth_hw_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* linear_depth() const noexcept { return linear_depth_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* motion_vectors() const noexcept { return motion_vectors_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* world_normal_roughness() const noexcept { return world_normal_roughness_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* diffuse_albedo() const noexcept { return diffuse_albedo_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* specular_albedo() const noexcept { return specular_albedo_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* specular_hit_distance() const noexcept { return specular_hit_distance_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* reactive_mask() const noexcept { return reactive_mask_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* transparency_mask() const noexcept { return transparency_mask_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* raw_noisy_diffuse() const noexcept { return raw_noisy_diffuse_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* raw_noisy_specular() const noexcept { return raw_noisy_specular_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* scene_color_hdr() const noexcept { return scene_color_hdr_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* upscaled_color_hdr() const noexcept { return upscaled_color_hdr_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* hudless_color() const noexcept { return hudless_color_.resource.Get(); }
    [[nodiscard]] ID3D12Resource* tlas(u32 frame_idx) const noexcept {
        return tlas_[frame_idx % kRtMaxFramesInFlight].Get();
    }
    [[nodiscard]] ID3D12DescriptorHeap* srv_uav_heap() const noexcept { return rt_srv_uav_heap_.Get(); }

private:
    // Shared internal helpers (implemented across dx12_rt_accel.cpp & dx12_rt_gbuffer.cpp)
    [[nodiscard]] bool ensure_descriptor_heaps();
    [[nodiscard]] bool create_upload_buffer(
        UINT64 byte_size,
        ComPtr<ID3D12Resource>& out_res,
        void** out_mapped
    );
    [[nodiscard]] bool create_default_buffer(
        UINT64 byte_size,
        D3D12_RESOURCE_FLAGS flags,
        D3D12_RESOURCE_STATES initial_state,
        ComPtr<ID3D12Resource>& out_res
    );
    [[nodiscard]] bool ensure_scratch_buffer(u32 slot, UINT64 required_bytes);
    [[nodiscard]] bool ensure_frame_lights_buffer(u32 slot, u32 required_lights);
    [[nodiscard]] bool ensure_prev_pos_buffer(
        std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight>& buffers,
        std::array<void*, kRtMaxFramesInFlight>& mapped,
        u32& capacity,
        u32 required_verts
    );
    [[nodiscard]] bool ensure_default_fallback_buffers();
    [[nodiscard]] D3D12_GPU_VIRTUAL_ADDRESS materials_gpu_va() const noexcept;
    [[nodiscard]] D3D12_GPU_VIRTUAL_ADDRESS frame_lights_gpu_va(u32 slot) const noexcept;
    void retire_resource(u32 slot, ComPtr<ID3D12Resource> res);

    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE rtv_cpu(u32 index) const noexcept;
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE dsv_cpu(u32 index) const noexcept;
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE srv_uav_cpu(u32 index) const noexcept;
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE srv_uav_gpu(u32 index) const noexcept;

    [[nodiscard]] bool create_tracked_texture(
        u32 width,
        u32 height,
        DXGI_FORMAT format,
        D3D12_RESOURCE_FLAGS flags,
        D3D12_RESOURCE_STATES initial_state,
        const D3D12_CLEAR_VALUE* clear_value,
        RtTrackedTexture& out_tex
    );
    void populate_all_descriptors();
    void update_tlas_srv(u32 slot);
    void update_tri_surfaces_srv();
    [[nodiscard]] bool create_compute_root_signature();

    // Owned device handle (non-owning raw pointer; lifetime strictly bounded by Dx12Device)
    ID3D12Device5* device_ = nullptr;
    bool dxr11_supported_ = false;
    bool heaps_ready_ = false;
    bool targets_ready_ = false;
    bool gbuffer_pipelines_ready_ = false;

    u32 render_w_ = 0u;
    u32 render_h_ = 0u;
    u32 display_w_ = 0u;
    u32 display_h_ = 0u;
    u32 svgf_history_parity_ = 0u;

    // Dedicated RT descriptor heaps (Dx12Device slots 0..4095 remain 100% untouched)
    ComPtr<ID3D12DescriptorHeap> rt_srv_uav_heap_;
    ComPtr<ID3D12DescriptorHeap> rt_rtv_heap_;
    ComPtr<ID3D12DescriptorHeap> rt_dsv_heap_;
    UINT rt_srv_uav_inc_ = 0u;
    UINT rt_rtv_inc_ = 0u;
    UINT rt_dsv_inc_ = 0u;

    // Guide-buffer, RT output, SVGF ping-pong & pre-UI textures (lazy allocated)
    RtTrackedTexture depth_hw_;
    RtTrackedTexture vm_depth_hw_;
    RtTrackedTexture linear_depth_;
    RtTrackedTexture motion_vectors_;
    RtTrackedTexture world_normal_roughness_;
    RtTrackedTexture diffuse_albedo_;
    RtTrackedTexture specular_albedo_;
    RtTrackedTexture specular_hit_distance_;
    RtTrackedTexture reactive_mask_;
    RtTrackedTexture transparency_mask_;
    RtTrackedTexture raw_noisy_diffuse_;
    RtTrackedTexture raw_noisy_specular_;
    std::array<RtTrackedTexture, 2> svgf_history_diffuse_;
    std::array<RtTrackedTexture, 2> svgf_history_specular_;
    std::array<RtTrackedTexture, 2> svgf_moments_;
    std::array<RtTrackedTexture, 2> svgf_atrous_diffuse_;
    std::array<RtTrackedTexture, 2> svgf_atrous_specular_;
    RtTrackedTexture prev_linear_depth_;
    RtTrackedTexture prev_world_normal_roughness_;
    RtTrackedTexture scene_color_hdr_;
    RtTrackedTexture upscaled_color_hdr_;
    RtTrackedTexture hudless_color_;

    // MRT G-Buffer pipelines + per-frame CBV
    ComPtr<ID3D12RootSignature> gbuffer_root_sig_;
    ComPtr<ID3D12PipelineState> pso_gbuf_opaque_static_;
    ComPtr<ID3D12PipelineState> pso_gbuf_opaque_dynamic_;
    ComPtr<ID3D12PipelineState> pso_gbuf_alphatest_static_;
    ComPtr<ID3D12PipelineState> pso_gbuf_alphatest_dynamic_;
    ComPtr<ID3D12PipelineState> pso_gbuf_nocull_dynamic_;
    ComPtr<ID3D12PipelineState> pso_gbuf_alphatest_nocull_dynamic_;
    ComPtr<ID3D12PipelineState> pso_gbuf_translucent_;
    ComPtr<ID3D12PipelineState> pso_gbuf_additive_;
    ComPtr<ID3D12PipelineState> pso_gbuf_skybox_;
    ComPtr<ID3D12PipelineState> pso_gbuf_viewmodel_;
    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> gbuffer_cb_;
    std::array<void*, kRtMaxFramesInFlight> gbuffer_cb_mapped_{};

    // RT Compute root signature + 4 compute PSOs + per-frame CBV
    ComPtr<ID3D12RootSignature> rt_compute_root_sig_;
    ComPtr<ID3D12PipelineState> pso_rt_lighting_;
    ComPtr<ID3D12PipelineState> pso_rt_svgf_temporal_;
    ComPtr<ID3D12PipelineState> pso_rt_svgf_atrous_;
    ComPtr<ID3D12PipelineState> pso_rt_composite_debug_;
    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> rt_frame_cb_;
    std::array<void*, kRtMaxFramesInFlight> rt_frame_cb_mapped_{};

    // Scene metadata (cached from upload_world_scene)
    std::vector<WorldBatchData> static_world_batches_;
    std::vector<RtDynamicSubmodelSpan> dynamic_submodels_;
    Vec3 sky_ambient_linear_{0.08f, 0.09f, 0.11f};
    Vec3 sun_direction_yup_{0.35f, 0.85f, 0.38f};
    Vec3 sun_color_linear_{0.0f, 0.0f, 0.0f};
    bool has_sun_light_ = false;
    u32 static_index_count_ = 0u;
    u32 dyn_submodel_index_count_ = 0u;
    u32 material_count_ = 0u;
    u32 world_vertex_count_ = 0u;
    u32 world_vb_stride_ = sizeof(WorldVertexData);

    // Structured scene buffers (staging upload + default GPU VRAM copies)
    ComPtr<ID3D12Resource> materials_staging_;
    ComPtr<ID3D12Resource> materials_gpu_;
    UINT64 materials_bytes_ = 0u;
    bool materials_gpu_ready_ = false;

    ComPtr<ID3D12Resource> tri_surfaces_staging_;
    ComPtr<ID3D12Resource> tri_surfaces_gpu_;
    UINT64 tri_surfaces_bytes_ = 0u;
    u32 tri_surface_count_ = 0u;
    bool tri_surfaces_gpu_ready_ = false;

    ComPtr<ID3D12Resource> static_ib_staging_;
    ComPtr<ID3D12Resource> static_ib_gpu_;
    UINT64 static_ib_bytes_ = 0u;

    ComPtr<ID3D12Resource> dyn_submodel_ib_staging_;
    ComPtr<ID3D12Resource> dyn_submodel_ib_gpu_;
    UINT64 dyn_submodel_ib_bytes_ = 0u;
    bool static_buffers_copy_pending_ = false;

    // Per-frame light upload ring
    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> frame_lights_buf_;
    std::array<void*, kRtMaxFramesInFlight> frame_lights_mapped_{};
    std::array<u32, kRtMaxFramesInFlight> frame_lights_capacity_{};
    std::array<u32, kRtMaxFramesInFlight> frame_lights_count_{};

    // Per-frame previous-position motion streams (float4: prev_xyz, valid_flag)
    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> world_prev_pos_buf_;
    std::array<void*, kRtMaxFramesInFlight> world_prev_pos_mapped_{};
    u32 world_prev_pos_capacity_ = 0u;
    std::array<std::vector<RtVertexMotionSlice>, kRtMaxFramesInFlight> prev_dirty_world_slices_;

    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> dyn_prev_pos_buf_;
    std::array<void*, kRtMaxFramesInFlight> dyn_prev_pos_mapped_{};
    u32 dyn_prev_pos_capacity_ = 0u;
    std::array<u32, kRtMaxFramesInFlight> dyn_prev_pos_count_{};

    // Acceleration structures (static compacted BLAS, dynamic brush/entity BLAS, per-frame TLAS)
    ComPtr<ID3D12Resource> static_blas_uncompacted_;
    ComPtr<ID3D12Resource> static_blas_compacted_;
    UINT64 static_blas_uncompacted_bytes_ = 0u;
    UINT64 static_blas_compacted_bytes_ = 0u;
    ComPtr<ID3D12Resource> compaction_size_gpu_;
    ComPtr<ID3D12Resource> compaction_size_readback_;
    bool static_blas_dirty_ = false;
    bool static_blas_compaction_pending_ = false;
    u32 static_blas_compaction_wait_frames_ = 0u;
    bool static_blas_built_ = false;

    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> dyn_brush_blas_;
    std::array<UINT64, kRtMaxFramesInFlight> dyn_brush_blas_bytes_{};
    std::array<bool, kRtMaxFramesInFlight> dyn_brush_blas_built_{};
    std::array<u32, kRtMaxFramesInFlight> dyn_brush_refit_counter_{};

    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> dyn_ent_blas_;
    std::array<UINT64, kRtMaxFramesInFlight> dyn_ent_blas_bytes_{};
    std::array<u32, kRtMaxFramesInFlight> dyn_ent_blas_vert_count_{};
    std::array<u32, kRtMaxFramesInFlight> dyn_ent_refit_counter_{};

    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> tlas_;
    std::array<UINT64, kRtMaxFramesInFlight> tlas_bytes_{};
    std::array<bool, kRtMaxFramesInFlight> tlas_valid_{};
    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> instance_descs_;
    std::array<void*, kRtMaxFramesInFlight> instance_descs_mapped_{};

    // Per-frame DXR scratch ring buffers + deferred safe-retirement queues
    std::array<ComPtr<ID3D12Resource>, kRtMaxFramesInFlight> scratch_ring_;
    std::array<UINT64, kRtMaxFramesInFlight> scratch_ring_bytes_{};
    std::array<std::vector<ComPtr<ID3D12Resource>>, kRtMaxFramesInFlight> retired_resources_;

    // Live RT scene statistics
    RtSceneStats stats_{};
};

} // namespace gsr::rhi::dx12

#endif // defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12
