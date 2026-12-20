#pragma once

#include "dx12/dx12_device.hpp"
#include "dx12/dx12_rt_context.hpp"
#include "upscalers/upscaler_registry.hpp"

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

#if defined(_MSC_VER)
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#endif

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <span>

namespace gsr::rhi::dx12_detail {

using Microsoft::WRL::ComPtr;

constexpr u32 kFrameCount = 3u;
constexpr u32 kAllFrameSlotsMask = (1u << kFrameCount) - 1u;
constexpr std::size_t kUiTextureSlotCount = static_cast<std::size_t>(UiTextureSlot::Count);

// Deterministic, leak-free SRV descriptor heap partitioning (total = 4096 slots).
constexpr u32 kSrvHeapCapacity       = 4096u;
constexpr u32 kSrvWhite              = 0u;
constexpr u32 kSrvDynSpriteGlow      = 1u;
constexpr u32 kSrvDecal              = 2u;
constexpr u32 kSrvHevFallback        = 3u;
constexpr u32 kSrvUiTexBase          = 4u;    // 4..7   (UiTextureSlot::Count = 4)
constexpr u32 kSrvSkyboxBase         = 8u;    // 8..13  (6 faces)
constexpr u32 kSrvWorldLightmap      = 14u;   // 14
constexpr u32 kSrvSceneDepth         = 15u;   // 15 (R32_FLOAT view of R32_TYPELESS world depth)
constexpr u32 kSrvVmDepth            = 16u;   // 16 (R32_FLOAT view of R32_TYPELESS viewmodel depth)
constexpr u32 kSrvWorldTexBase       = 64u;   // 64..2047  (1984 world textures)

constexpr u32 kDsvWorld              = 0u;    // World + entities depth buffer (preserved for DLSS 5)
constexpr u32 kDsvViewmodel          = 1u;    // First-person weapon viewmodel depth buffer
constexpr u32 kDsvHeapCapacity       = 2u;

constexpr u32 kRtvSceneColor         = kFrameCount;      // Offscreen pre-UI scene color for DLSS 5
constexpr u32 kRtvMvec               = kFrameCount + 1u; // Screen-space motion vectors (R16G16_FLOAT)
constexpr u32 kRtvDlssDepth          = kFrameCount + 2u; // Merged world+viewmodel depth (R32_FLOAT)
constexpr u32 kRtvHeapCapacity       = kFrameCount + 3u;
constexpr u32 kMaxWorldTextures      = 1984u;
constexpr u32 kSrvSpriteTexBase      = 2048u; // 2048..2559 (512 static sprite textures)
constexpr u32 kMaxSpriteTextures     = 512u;
constexpr u32 kSrvVmTexBase          = 2560u; // 2560..3071 (512 viewmodel skins)
constexpr u32 kMaxVmTextures         = 512u;
constexpr u32 kSrvDynEntTexBase      = 3072u; // 3072..4095 (1024 dynamic entity skins)
constexpr u32 kMaxDynEntTextures     = 1024u;

constexpr u32 kSamplerHeapCapacity   = 4u;
constexpr u32 kSamplerWorldDiffuse   = 0u; // Wrap + dynamic linear/nearest + anisotropy
constexpr u32 kSamplerClampLinear    = 1u; // Clamp-to-edge linear (skybox, UI, sprites, decals)
constexpr u32 kSamplerLightmap       = 2u; // Dedicated mip-0 clamp bilinear sampler for BSP lightmaps (#33)

struct SkyboxVertex {
    f32 pos[3];
    f32 uv[2];
};

struct BspRootConstants {
    f32 view_proj[16];
    f32 params[4];
    f32 lightstyles[12];
};
static_assert(sizeof(BspRootConstants) == 128u, "BspRootConstants must be 32 DWORDs (128 bytes)");

struct SkyboxRootConstants {
    f32 view_proj_rot[16];
};
static_assert(sizeof(SkyboxRootConstants) == 64u, "SkyboxRootConstants must be 16 DWORDs (64 bytes)");

struct SpriteRootConstants {
    f32 view_proj[16];
    f32 cam_right[4];
    f32 cam_up[4];
};
static_assert(sizeof(SpriteRootConstants) == 96u, "SpriteRootConstants must be 24 DWORDs (96 bytes)");

struct HudRootConstants {
    f32 ortho[16];
};
static_assert(sizeof(HudRootConstants) == 64u, "HudRootConstants must be 16 DWORDs (64 bytes)");

struct MvecRootConstants {
    f32 clip_to_prev_clip[16];
    f32 inv_width;
    f32 inv_height;
    f32 has_viewmodel;
    f32 pad1;
};
static_assert(sizeof(MvecRootConstants) == 80u, "MvecRootConstants must be 20 DWORDs (80 bytes)");

[[nodiscard]] inline math::Mat4 make_identity_mat4() noexcept {
    math::Mat4 out{};
    out.m.fill(0.0f);
    out.at(0, 0) = 1.0f;
    out.at(1, 1) = 1.0f;
    out.at(2, 2) = 1.0f;
    out.at(3, 3) = 1.0f;
    return out;
}

[[nodiscard]] inline math::Mat4 invert_mat4(const math::Mat4& m) noexcept {
    const f32* a = m.m.data();
    f32 inv[16]{};
    inv[0]  =  a[5]*a[10]*a[15] - a[5]*a[11]*a[14] - a[9]*a[6]*a[15] + a[9]*a[7]*a[14] + a[13]*a[6]*a[11] - a[13]*a[7]*a[10];
    inv[4]  = -a[4]*a[10]*a[15] + a[4]*a[11]*a[14] + a[8]*a[6]*a[15] - a[8]*a[7]*a[14] - a[12]*a[6]*a[11] + a[12]*a[7]*a[10];
    inv[8]  =  a[4]*a[9]*a[15]  - a[4]*a[11]*a[13] - a[8]*a[5]*a[15] + a[8]*a[7]*a[13] + a[12]*a[5]*a[11] - a[12]*a[7]*a[9];
    inv[12] = -a[4]*a[9]*a[14]  + a[4]*a[10]*a[13] + a[8]*a[5]*a[14] - a[8]*a[6]*a[13] - a[12]*a[5]*a[10] + a[12]*a[6]*a[9];
    inv[1]  = -a[1]*a[10]*a[15] + a[1]*a[11]*a[14] + a[9]*a[2]*a[15] - a[9]*a[3]*a[14] - a[13]*a[2]*a[11] + a[13]*a[3]*a[10];
    inv[5]  =  a[0]*a[10]*a[15] - a[0]*a[11]*a[14] - a[8]*a[2]*a[15] + a[8]*a[3]*a[14] + a[12]*a[2]*a[11] - a[12]*a[3]*a[10];
    inv[9]  = -a[0]*a[9]*a[15]  + a[0]*a[11]*a[13] + a[8]*a[1]*a[15] - a[8]*a[3]*a[13] - a[12]*a[1]*a[11] + a[12]*a[3]*a[9];
    inv[13] =  a[0]*a[9]*a[14]  - a[0]*a[10]*a[13] - a[8]*a[1]*a[14] + a[8]*a[2]*a[13] + a[12]*a[1]*a[10] - a[12]*a[2]*a[9];
    inv[2]  =  a[1]*a[6]*a[15]  - a[1]*a[7]*a[14]  - a[5]*a[2]*a[15] + a[5]*a[3]*a[14] + a[13]*a[2]*a[7]  - a[13]*a[3]*a[6];
    inv[6]  = -a[0]*a[6]*a[15]  + a[0]*a[7]*a[14]  + a[4]*a[2]*a[15] - a[4]*a[3]*a[14] - a[12]*a[2]*a[7]  + a[12]*a[3]*a[6];
    inv[10] =  a[0]*a[5]*a[15]  - a[0]*a[7]*a[13]  - a[4]*a[1]*a[15] + a[4]*a[3]*a[13] + a[12]*a[1]*a[7]  - a[12]*a[3]*a[5];
    inv[14] = -a[0]*a[5]*a[14]  + a[0]*a[6]*a[13]  + a[4]*a[1]*a[14] - a[4]*a[2]*a[13] - a[12]*a[1]*a[6]  + a[12]*a[2]*a[5];
    inv[3]  = -a[1]*a[6]*a[11]  + a[1]*a[7]*a[10]  + a[5]*a[2]*a[11] - a[5]*a[3]*a[10] - a[9]*a[2]*a[7]   + a[9]*a[3]*a[6];
    inv[7]  =  a[0]*a[6]*a[11]  - a[0]*a[7]*a[10]  - a[4]*a[2]*a[11] + a[4]*a[3]*a[10] + a[8]*a[2]*a[7]   - a[8]*a[3]*a[6];
    inv[11] = -a[0]*a[5]*a[11]  + a[0]*a[7]*a[9]   + a[4]*a[1]*a[11] - a[4]*a[3]*a[9]  - a[8]*a[1]*a[7]   + a[8]*a[3]*a[5];
    inv[15] =  a[0]*a[5]*a[10]  - a[0]*a[6]*a[9]   - a[4]*a[1]*a[10] + a[4]*a[2]*a[9]  + a[8]*a[1]*a[6]   - a[8]*a[2]*a[5];
    const f32 det = a[0]*inv[0] + a[1]*inv[4] + a[2]*inv[8] + a[3]*inv[12];
    math::Mat4 out{};
    if (std::abs(det) < 1e-12f) {
        return make_identity_mat4();
    }
    const f32 inv_det = 1.0f / det;
    for (int i = 0; i < 16; ++i) {
        out.m[static_cast<std::size_t>(i)] = inv[i] * inv_det;
    }
    return out;
}

[[nodiscard]] inline std::array<SkyboxVertex, 36> build_skybox_vertices() noexcept {
    // 6 faces in order: 0:+X(rt), 1:-X(lf), 2:+Y(up), 3:-Y(dn), 4:-Z(ft), 5:+Z(bk)
    return {{
        // 0: +X (right)
        {{ 1.0f,-1.0f,-1.0f},{0.0f,1.0f}}, {{ 1.0f,-1.0f, 1.0f},{1.0f,1.0f}}, {{ 1.0f, 1.0f, 1.0f},{1.0f,0.0f}},
        {{ 1.0f,-1.0f,-1.0f},{0.0f,1.0f}}, {{ 1.0f, 1.0f, 1.0f},{1.0f,0.0f}}, {{ 1.0f, 1.0f,-1.0f},{0.0f,0.0f}},
        // 1: -X (left)
        {{-1.0f,-1.0f, 1.0f},{0.0f,1.0f}}, {{-1.0f,-1.0f,-1.0f},{1.0f,1.0f}}, {{-1.0f, 1.0f,-1.0f},{1.0f,0.0f}},
        {{-1.0f,-1.0f, 1.0f},{0.0f,1.0f}}, {{-1.0f, 1.0f,-1.0f},{1.0f,0.0f}}, {{-1.0f, 1.0f, 1.0f},{0.0f,0.0f}},
        // 2: +Y (up)
        {{-1.0f, 1.0f,-1.0f},{0.0f,1.0f}}, {{ 1.0f, 1.0f,-1.0f},{1.0f,1.0f}}, {{ 1.0f, 1.0f, 1.0f},{1.0f,0.0f}},
        {{-1.0f, 1.0f,-1.0f},{0.0f,1.0f}}, {{ 1.0f, 1.0f, 1.0f},{1.0f,0.0f}}, {{-1.0f, 1.0f, 1.0f},{0.0f,0.0f}},
        // 3: -Y (down)
        {{-1.0f,-1.0f, 1.0f},{0.0f,1.0f}}, {{ 1.0f,-1.0f, 1.0f},{1.0f,1.0f}}, {{ 1.0f,-1.0f,-1.0f},{1.0f,0.0f}},
        {{-1.0f,-1.0f, 1.0f},{0.0f,1.0f}}, {{ 1.0f,-1.0f,-1.0f},{1.0f,0.0f}}, {{-1.0f,-1.0f,-1.0f},{0.0f,0.0f}},
        // 4: -Z (front)
        {{-1.0f,-1.0f,-1.0f},{0.0f,1.0f}}, {{ 1.0f,-1.0f,-1.0f},{1.0f,1.0f}}, {{ 1.0f, 1.0f,-1.0f},{1.0f,0.0f}},
        {{-1.0f,-1.0f,-1.0f},{0.0f,1.0f}}, {{ 1.0f, 1.0f,-1.0f},{1.0f,0.0f}}, {{-1.0f, 1.0f,-1.0f},{0.0f,0.0f}},
        // 5: +Z (back)
        {{ 1.0f,-1.0f, 1.0f},{0.0f,1.0f}}, {{-1.0f,-1.0f, 1.0f},{1.0f,1.0f}}, {{-1.0f, 1.0f, 1.0f},{1.0f,0.0f}},
        {{ 1.0f,-1.0f, 1.0f},{0.0f,1.0f}}, {{-1.0f, 1.0f, 1.0f},{1.0f,0.0f}}, {{ 1.0f, 1.0f, 1.0f},{0.0f,0.0f}}
    }};
}

// Right-handed perspective projection for DirectX 12 NDC:
// Y points UP (+1 top, -1 bottom), Z in [0, 1].
// Matches math::perspective_vk with clip-space Y un-inverted for DX12.
[[nodiscard]] inline math::Mat4 perspective_dx12(f32 fov_y_radians, f32 aspect, f32 z_near, f32 z_far) noexcept {
    math::Mat4 proj = math::perspective_vk(fov_y_radians, aspect, z_near, z_far);
    proj.at(1, 1) = -proj.at(1, 1);
    return proj;
}

[[nodiscard]] inline std::string wide_to_utf8(const wchar_t* wstr) {
    if (wstr == nullptr || wstr[0] == L'\0') {
        return "DirectX 12 Adapter";
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return "DirectX 12 Adapter";
    }
    std::string out(static_cast<std::size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

[[nodiscard]] inline D3D12_HEAP_PROPERTIES make_heap_props(D3D12_HEAP_TYPE type) noexcept {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = type;
    hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    hp.CreationNodeMask = 1u;
    hp.VisibleNodeMask = 1u;
    return hp;
}

[[nodiscard]] inline D3D12_RESOURCE_DESC make_buffer_desc(UINT64 byte_size) noexcept {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Alignment = 0u;
    desc.Width = byte_size;
    desc.Height = 1u;
    desc.DepthOrArraySize = 1u;
    desc.MipLevels = 1u;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1u;
    desc.SampleDesc.Quality = 0u;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    return desc;
}

[[nodiscard]] inline D3D12_RESOURCE_BARRIER make_transition_barrier(
    ID3D12Resource* resource,
    D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after
) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

[[nodiscard]] inline D3D12_RASTERIZER_DESC make_rasterizer_desc(D3D12_CULL_MODE cull_mode) noexcept {
    D3D12_RASTERIZER_DESC rs{};
    rs.FillMode = D3D12_FILL_MODE_SOLID;
    rs.CullMode = cull_mode;
    rs.FrontCounterClockwise = TRUE;
    rs.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
    rs.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
    rs.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
    rs.DepthClipEnable = TRUE;
    rs.MultisampleEnable = FALSE;
    rs.AntialiasedLineEnable = FALSE;
    rs.ForcedSampleCount = 0u;
    rs.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
    return rs;
}

[[nodiscard]] inline D3D12_BLEND_DESC make_blend_desc(u8 mode) noexcept {
    // mode: 0 = opaque, 1 = alpha, 2 = additive
    D3D12_BLEND_DESC bd{};
    bd.AlphaToCoverageEnable = FALSE;
    bd.IndependentBlendEnable = FALSE;
    D3D12_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[0];
    rt.LogicOpEnable = FALSE;
    rt.LogicOp = D3D12_LOGIC_OP_NOOP;
    rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    if (mode == 1u) {
        rt.BlendEnable = TRUE;
        rt.SrcBlend = D3D12_BLEND_SRC_ALPHA;
        rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D12_BLEND_ONE;
        rt.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    } else if (mode == 2u) {
        rt.BlendEnable = TRUE;
        rt.SrcBlend = D3D12_BLEND_SRC_ALPHA;
        rt.DestBlend = D3D12_BLEND_ONE;
        rt.BlendOp = D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D12_BLEND_ONE;
        rt.DestBlendAlpha = D3D12_BLEND_ONE;
        rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    } else {
        rt.BlendEnable = FALSE;
        rt.SrcBlend = D3D12_BLEND_ONE;
        rt.DestBlend = D3D12_BLEND_ZERO;
        rt.BlendOp = D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D12_BLEND_ONE;
        rt.DestBlendAlpha = D3D12_BLEND_ZERO;
        rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    }
    return bd;
}

[[nodiscard]] inline D3D12_DEPTH_STENCIL_DESC make_depth_desc(
    bool depth_enable,
    bool depth_write,
    D3D12_COMPARISON_FUNC depth_func
) noexcept {
    D3D12_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = depth_enable ? TRUE : FALSE;
    ds.DepthWriteMask = depth_write ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = depth_func;
    ds.StencilEnable = FALSE;
    ds.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
    ds.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
    const D3D12_DEPTH_STENCILOP_DESC noop_op{
        D3D12_STENCIL_OP_KEEP,
        D3D12_STENCIL_OP_KEEP,
        D3D12_STENCIL_OP_KEEP,
        D3D12_COMPARISON_FUNC_ALWAYS
    };
    ds.FrontFace = noop_op;
    ds.BackFace = noop_op;
    return ds;
}


class Dx12CommandList final : public CommandList {
public:
    void begin() override {}
    void begin_rendering(const RenderPassDesc& desc) override { (void)desc; }
    void draw(u32 vertex_count, u32 instance_count, u32 first_vertex, u32 first_instance) override {
        (void)vertex_count;
        (void)instance_count;
        (void)first_vertex;
        (void)first_instance;
    }
    void draw_indexed(u32 index_count, u32 instance_count, u32 first_index, i32 vertex_offset, u32 first_instance) override {
        (void)index_count;
        (void)instance_count;
        (void)first_index;
        (void)vertex_offset;
        (void)first_instance;
    }
    void end_rendering() override {}
    void end() override {}
};


class Dx12Device final : public Device {
public:
    Dx12Device() = default;
    ~Dx12Device() override;
    [[nodiscard]] Result<bool> initialize(const DeviceCreateDesc& desc);
    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}
    void resize(u32 width, u32 height) override;
    Result<bool> upload_world(const WorldUploadData& world) override;
    void update_world_indices(
        std::span<const u32> indices,
        std::span<const WorldBatchData> batches
    ) override;
    void update_world_vertex_slice(
        u32 first_vertex,
        std::span<const WorldVertexData> vertices
    ) override;
    void update_world_lightmap(const WorldTextureData& lightmap_atlas) override;
    Result<bool> upload_skybox(const std::array<WorldTextureData, 6>& faces) override;
    Result<bool> upload_sprites(const SpriteUploadData& sprites) override;
    void update_sprite_vertices(std::span<const SpriteVertexData> vertices) override;
    Result<bool> upload_hud_font(const WorldTextureData& atlas) override;
    Result<bool> upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) override;
    void update_hud_vertices(std::span<const HudVertexData> vertices) override;
    void update_hud_batches(std::span<const HudDrawBatch> batches) override;
    Result<bool> upload_viewmodel(const ViewmodelUploadData& vm) override;
    void update_viewmodel_vertices(std::span<const WorldVertexData> vertices) override;
    Result<bool> upload_dynamic_entity_textures(std::span<const WorldTextureData> textures) override;
    void update_dynamic_entities(
        std::span<const WorldVertexData> vertices,
        std::span<const WorldBatchData> batches = {}
    ) override;
    void update_dynamic_sprites(std::span<const SpriteVertexData> vertices) override;
    void update_decals(std::span<const WorldVertexData> vertices) override;
    Extent2D display_extent() const noexcept override { return extent_; }
    void set_vsync(bool enabled) override;
    bool vsync_enabled() const noexcept override { return vsync_enabled_; }
    void set_texture_filter(bool linear, f32 anisotropy) override;
    bool texture_filter_linear() const noexcept override { return texture_filter_linear_; }
    f32 texture_anisotropy() const noexcept override { return texture_anisotropy_; }
    FrameStats last_frame_stats() const noexcept override { return last_frame_stats_; }
    void set_neural_render_config(const NeuralRenderConfig& cfg) override;
    NeuralRenderStatus neural_render_status() const noexcept override;
    void set_ray_tracing_config(const RayTracingConfig& cfg) override;
    RayTracingStatus ray_tracing_status() const noexcept override;
    void upload_rt_world_scene(const RtWorldSceneUpload& scene) override;
    void update_rt_frame_motion(const RtFrameMotionData& motion) override;
    RtSceneStats rt_scene_stats() const noexcept override;
    void request_temporal_reset() noexcept override;
    void wait_idle() override;
    bool render_demo_frame(const FrameInput& input) override;
private:
    void shutdown();
    static void unmap_buffer_array(
        std::array<ComPtr<ID3D12Resource>, kFrameCount>& buffers,
        std::array<void*, kFrameCount>& mapped
    ) noexcept;
    void wait_for_fence_value(UINT64 target_value);
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE get_rtv_handle(u32 index) const noexcept;
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE get_dsv_handle(u32 index) const noexcept;
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE get_srv_cpu_handle(u32 index) const noexcept;
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE get_srv_gpu_handle(u32 index) const noexcept;
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE get_sampler_cpu_handle(u32 index) const noexcept;
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE get_sampler_gpu_handle(u32 index) const noexcept;
    [[nodiscard]] bool create_descriptor_heaps();
    void update_samplers();
    [[nodiscard]] bool create_swapchain_and_targets();
    [[nodiscard]] bool create_render_target_views();
    [[nodiscard]] bool create_depth_buffer();
    [[nodiscard]] bool create_neural_render_targets();
    [[nodiscard]] bool compile_hlsl(
        const char* source,
        const char* entry_point,
        const char* target,
        ComPtr<ID3DBlob>& out_blob
    );
    [[nodiscard]] bool create_root_signature_common(
        u32 num_32bit_constants,
        bool dual_srv_and_sampler,
        ComPtr<ID3D12RootSignature>& out_sig
    );
    [[nodiscard]] bool create_pipelines();
    [[nodiscard]] bool create_static_resources();
    [[nodiscard]] bool create_upload_buffer(
        UINT64 byte_size,
        ComPtr<ID3D12Resource>& out_res,
        void** out_mapped
    );
    [[nodiscard]] bool ensure_upload_buffer_array(
        std::array<ComPtr<ID3D12Resource>, kFrameCount>& buffers,
        std::array<void*, kFrameCount>& mapped,
        std::size_t& capacity,
        std::size_t required_elements,
        std::size_t element_stride
    );
    static void generate_rgba8_mip_level(
        const u8* prev_pixels,
        u32 prev_w,
        u32 prev_h,
        std::vector<u8>& out_pixels,
        u32& out_w,
        u32& out_h
    );
    [[nodiscard]] bool encode_rgba8_texture_upload(
        const WorldTextureData& tex,
        u32 srv_slot,
        bool generate_mips,
        ComPtr<ID3D12Resource>& out_texture,
        ComPtr<ID3D12Resource>& out_staging,
        ID3D12GraphicsCommandList* cmd_list
    );
    [[nodiscard]] bool upload_rgba8_textures_batch(
        std::span<const WorldTextureData> textures,
        u32 srv_base,
        std::vector<ComPtr<ID3D12Resource>>& out_textures,
        bool generate_mips
    );
    [[nodiscard]] bool upload_rgba8_texture(
        const WorldTextureData& tex,
        u32 srv_slot,
        ComPtr<ID3D12Resource>& out_texture,
        bool generate_mips = false
    );
    void flush_frame_buffers(u32 slot);
    [[nodiscard]] bool record_rt_scene_frame(
        ID3D12GraphicsCommandList* cmd,
        ID3D12Resource* back_buffer,
        u32 slot,
        const FrameInput& input,
        FrameStats& stats
    );
    DeviceInfo info_{};
    Dx12CommandList cmd_list_{};
    Extent2D extent_{1280u, 720u};
    HWND hwnd_ = nullptr;
    static constexpr bool kUseDlss5 = false;
    bool vsync_enabled_ = false;
    bool allow_tearing_ = false;
    bool swapchain_valid_ = false;
    bool depth_valid_ = false;
    bool device_removed_ = false;
    bool texture_filter_linear_ = true;
    f32 texture_anisotropy_ = 8.0f;
    FrameStats last_frame_stats_{};
    ComPtr<IDXGIFactory4> factory_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12Device5> device5_;
    ComPtr<ID3D12CommandQueue> command_queue_;
    ComPtr<IDXGISwapChain3> swapchain_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> back_buffers_;
    ComPtr<ID3D12Resource> depth_buffer_;
    ComPtr<ID3D12Resource> vm_depth_buffer_;
    std::array<ComPtr<ID3D12CommandAllocator>, kFrameCount> command_allocators_;
    ComPtr<ID3D12GraphicsCommandList> command_list_;
    ComPtr<ID3D12GraphicsCommandList4> command_list4_;
    dx12::Dx12RtContext rt_ctx_{};
    upscalers::UpscalerRegistry upscalers_{};
    bool rt_compute_psos_loaded_ = false;
    math::Mat4 prev_vp_rot_unjittered_ = make_identity_mat4();
    ComPtr<ID3D12CommandAllocator> upload_allocator_;
    ComPtr<ID3D12GraphicsCommandList> upload_cmd_list_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE fence_event_ = nullptr;
    UINT64 next_fence_value_ = 1u;
    std::array<UINT64, kFrameCount> fence_values_{};
    u32 frame_index_ = 0u;
    ComPtr<ID3D12DescriptorHeap> rtv_heap_;
    ComPtr<ID3D12DescriptorHeap> dsv_heap_;
    ComPtr<ID3D12DescriptorHeap> srv_heap_;
    ComPtr<ID3D12DescriptorHeap> sampler_heap_;
    UINT rtv_descriptor_size_ = 0u;
    UINT dsv_descriptor_size_ = 0u;
    UINT srv_descriptor_size_ = 0u;
    UINT sampler_descriptor_size_ = 0u;
    ComPtr<ID3D12RootSignature> world_root_sig_;
    ComPtr<ID3D12RootSignature> skybox_root_sig_;
    ComPtr<ID3D12RootSignature> sprite_root_sig_;
    ComPtr<ID3D12RootSignature> hud_root_sig_;
    ComPtr<ID3D12PipelineState> pso_world_opaque_;
    ComPtr<ID3D12PipelineState> pso_world_nocull_;
    ComPtr<ID3D12PipelineState> pso_world_alphatest_;
    ComPtr<ID3D12PipelineState> pso_world_alphatest_nocull_;
    ComPtr<ID3D12PipelineState> pso_world_alpha_;
    ComPtr<ID3D12PipelineState> pso_world_additive_;
    ComPtr<ID3D12PipelineState> pso_decal_;
    ComPtr<ID3D12PipelineState> pso_skybox_;
    ComPtr<ID3D12PipelineState> pso_sprite_alpha_;
    ComPtr<ID3D12PipelineState> pso_sprite_additive_;
    ComPtr<ID3D12PipelineState> pso_hud_alpha_;
    ComPtr<ID3D12PipelineState> pso_hud_additive_;
    ComPtr<ID3D12RootSignature> mvec_root_sig_;
    ComPtr<ID3D12PipelineState> pso_mvec_;
    NeuralRenderConfig neural_config_{};
    RayTracingConfig rt_config_{};
    ComPtr<ID3D12Resource> scene_color_;
    ComPtr<ID3D12Resource> scene_uplift_out_;
    ComPtr<ID3D12Resource> mvec_buffer_;
    ComPtr<ID3D12Resource> dlss_depth_buffer_;
    math::Mat4 prev_vp_ = make_identity_mat4();
    bool has_prev_vp_ = false;
    bool temporal_reset_pending_ = true;
    bool dlss_nr_last_frame_active_ = false;
    u32 total_frame_counter_ = 0u;
    ComPtr<ID3D12Resource> white_tex_;
    ComPtr<ID3D12Resource> dyn_sprite_glow_tex_;
    ComPtr<ID3D12Resource> decal_tex_;
    ComPtr<ID3D12Resource> hev_fallback_tex_;
    bool has_world_ = false;
    bool has_world_lightmap_ = false;
    std::vector<ComPtr<ID3D12Resource>> world_textures_;
    ComPtr<ID3D12Resource> world_lightmap_tex_;
    std::vector<WorldVertexData> world_vb_cpu_;
    std::vector<u32> world_ib_cpu_;
    std::vector<WorldBatchData> world_batches_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> world_vb_;
    std::array<void*, kFrameCount> world_vb_mapped_{};
    std::size_t world_vb_capacity_ = 0u;
    std::array<u32, kFrameCount> world_vb_dirty_min_{};
    std::array<u32, kFrameCount> world_vb_dirty_max_{};
    std::array<ComPtr<ID3D12Resource>, kFrameCount> world_ib_;
    std::array<void*, kFrameCount> world_ib_mapped_{};
    std::size_t world_ib_capacity_ = 0u;
    u32 world_ib_dirty_mask_ = 0u;
    bool has_skybox_ = false;
    ComPtr<ID3D12Resource> skybox_vb_;
    std::array<ComPtr<ID3D12Resource>, 6> skybox_textures_;
    ComPtr<ID3D12Resource> sprite_vb_;
    u32 sprite_vertex_count_ = 0u;
    std::vector<SpriteBatchData> sprite_batches_;
    std::vector<ComPtr<ID3D12Resource>> sprite_textures_;
    std::array<ComPtr<ID3D12Resource>, kUiTextureSlotCount> ui_textures_;
    std::array<bool, kUiTextureSlotCount> ui_texture_valid_{};
    std::vector<HudVertexData> hud_cpu_vertices_;
    std::vector<HudDrawBatch> hud_batches_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> hud_vb_;
    std::array<void*, kFrameCount> hud_vb_mapped_{};
    std::size_t hud_vb_capacity_ = 0u;
    u32 hud_vertex_count_ = 0u;
    u32 hud_vb_dirty_mask_ = 0u;
    bool has_viewmodel_ = false;
    std::vector<ComPtr<ID3D12Resource>> vm_textures_;
    std::vector<WorldVertexData> vm_cpu_vertices_;
    std::vector<WorldBatchData> vm_batches_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> vm_vb_;
    std::array<void*, kFrameCount> vm_vb_mapped_{};
    std::size_t vm_vb_capacity_ = 0u;
    u32 vm_vb_dirty_mask_ = 0u;
    ComPtr<ID3D12Resource> vm_ib_;
    u32 vm_index_count_ = 0u;
    std::vector<ComPtr<ID3D12Resource>> dyn_ent_textures_;
    std::vector<WorldVertexData> dyn_ent_cpu_vertices_;
    std::vector<WorldBatchData> dyn_ent_batches_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> dyn_ent_vb_;
    std::array<void*, kFrameCount> dyn_ent_vb_mapped_{};
    std::size_t dyn_ent_vb_capacity_ = 0u;
    u32 dyn_ent_vertex_count_ = 0u;
    u32 dyn_ent_vb_dirty_mask_ = 0u;
    std::vector<SpriteVertexData> dyn_sprite_cpu_vertices_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> dyn_sprite_vb_;
    std::array<void*, kFrameCount> dyn_sprite_vb_mapped_{};
    std::size_t dyn_sprite_vb_capacity_ = 0u;
    u32 dyn_sprite_vertex_count_ = 0u;
    u32 dyn_sprite_vb_dirty_mask_ = 0u;
    std::vector<WorldVertexData> decal_cpu_vertices_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> scene_fx_cb_;
    std::array<void*, kFrameCount> scene_fx_cb_mapped_{};
    std::array<ComPtr<ID3D12Resource>, kFrameCount> decal_vb_;
    std::array<void*, kFrameCount> decal_vb_mapped_{};
    std::size_t decal_vb_capacity_ = 0u;
    u32 decal_vertex_count_ = 0u;
    u32 decal_vb_dirty_mask_ = 0u;
};

} // namespace gsr::rhi::dx12_detail

#endif // defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12
