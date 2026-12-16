#include "dx12/dx12_device.hpp"

#if !defined(_WIN32) || !defined(GSR_HAS_DX12) || !GSR_HAS_DX12

namespace gsr::rhi {

Result<std::unique_ptr<Device>> create_dx12_device(const DeviceCreateDesc& desc) {
    (void)desc;
    return Error{"DirectX 12 backend is only available on Windows builds."};
}

} // namespace gsr::rhi

#else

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

namespace gsr::rhi {

namespace {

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

[[nodiscard]] math::Mat4 make_identity_mat4() noexcept {
    math::Mat4 out{};
    out.m.fill(0.0f);
    out.at(0, 0) = 1.0f;
    out.at(1, 1) = 1.0f;
    out.at(2, 2) = 1.0f;
    out.at(3, 3) = 1.0f;
    return out;
}

[[nodiscard]] math::Mat4 invert_mat4(const math::Mat4& m) noexcept {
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

[[nodiscard]] std::array<SkyboxVertex, 36> build_skybox_vertices() noexcept {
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
[[nodiscard]] math::Mat4 perspective_dx12(f32 fov_y_radians, f32 aspect, f32 z_near, f32 z_far) noexcept {
    math::Mat4 proj = math::perspective_vk(fov_y_radians, aspect, z_near, z_far);
    proj.at(1, 1) = -proj.at(1, 1);
    return proj;
}

[[nodiscard]] std::string wide_to_utf8(const wchar_t* wstr) {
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

[[nodiscard]] D3D12_HEAP_PROPERTIES make_heap_props(D3D12_HEAP_TYPE type) noexcept {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = type;
    hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    hp.CreationNodeMask = 1u;
    hp.VisibleNodeMask = 1u;
    return hp;
}

[[nodiscard]] D3D12_RESOURCE_DESC make_buffer_desc(UINT64 byte_size) noexcept {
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

[[nodiscard]] D3D12_RESOURCE_BARRIER make_transition_barrier(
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

[[nodiscard]] D3D12_RASTERIZER_DESC make_rasterizer_desc(D3D12_CULL_MODE cull_mode) noexcept {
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

[[nodiscard]] D3D12_BLEND_DESC make_blend_desc(u8 mode) noexcept {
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

[[nodiscard]] D3D12_DEPTH_STENCIL_DESC make_depth_desc(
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

// ============================================================================
// Embedded HLSL Shaders (SM 5.0 via D3DCompile)
// ============================================================================

constexpr const char* kWorldHlslSource = R"HLSL(
cbuffer BspConstants : register(b0) {
    column_major float4x4 view_proj;
    float4 params;
    float4 lightstyles[3];
};

Texture2D<float4> g_diffuse : register(t0);
Texture2D<float4> g_lightmap : register(t1);
SamplerState g_diffuse_sampler : register(s0);
SamplerState g_lightmap_sampler : register(s1);

struct VSInput {
    float3 pos    : POSITION;
    float3 normal : NORMAL;
    float2 uv     : TEXCOORD0;
    float2 lm_uv  : TEXCOORD1;
    float  flags  : TEXCOORD2;
};

struct VSOutput {
    float4 clip_pos  : SV_POSITION;
    float3 normal    : NORMAL;
    float2 uv        : TEXCOORD0;
    float2 lm_uv     : TEXCOORD1;
    nointerpolation float flags : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 clip_out  : TEXCOORD4;
};

float3 safe_normalize(float3 v) {
    return length(v) > 1e-5 ? normalize(v) : float3(0.0, 1.0, 0.0);
}

float eval_lightstyle(int idx) {
    int clamped = clamp(idx, 0, 11);
    float4 v = lightstyles[clamped / 4];
    int c = clamped - (clamped / 4) * 4;
    if (c == 0) return v.x;
    if (c == 1) return v.y;
    if (c == 2) return v.z;
    return v.w;
}

float3 eval_flashlight(float4 clip_out, float intensity) {
    if (intensity > 0.01 && clip_out.w > 1.0) {
        float2 ndc = clip_out.xy / clip_out.w;
        float sx = max(length(float3(view_proj._m00, view_proj._m01, view_proj._m02)), 1e-4);
        float sy = max(length(float3(view_proj._m10, view_proj._m11, view_proj._m12)), 1e-4);
        float r = length(float2(ndc.x / sx, ndc.y / sy) * 1.3333333);
        float cone = 1.0 - smoothstep(0.08, 0.58, r);
        float atten = 1.0 - smoothstep(24.0, 560.0, clip_out.w);
        return float3(1.15, 1.12, 1.02) * (cone * atten * intensity);
    }
    return float3(0.0, 0.0, 0.0);
}

VSOutput vs_main(VSInput input) {
    VSOutput output;
    output.clip_pos  = mul(view_proj, float4(input.pos, 1.0));
    output.normal    = input.normal;
    output.uv        = input.uv;
    output.lm_uv     = input.lm_uv;
    output.flags     = input.flags;
    output.world_pos = input.pos;
    output.clip_out  = output.clip_pos;
    return output;
}

float4 ps_opaque(VSOutput input) : SV_TARGET {
    // Flag 3: Sky fallback horizon gradient
    if (input.flags > 2.5 && input.flags < 3.5) {
        float3 dir = safe_normalize(input.world_pos);
        float h = saturate(dir.y * 0.5 + 0.5);
        float3 horizon = float3(0.78, 0.62, 0.45);
        float3 zenith  = float3(0.20, 0.34, 0.58);
        return float4(lerp(horizon, zenith, pow(h, 0.68)), 1.0);
    }

    // Flag 4: Animated GoldSrc !water / !slime sinusoidal UV warp
    if (input.flags > 3.5 && input.flags < 4.5) {
        float t = params.z * 1.8;
        float2 warped_uv = input.uv + float2(
            sin(input.uv.y * 6.2831 + t) * 0.045,
            cos(input.uv.x * 6.2831 + t * 1.15) * 0.045
        );
        float3 water_rgb = g_diffuse.Sample(g_diffuse_sampler, warped_uv).rgb;
        float shimmer = 0.92 + 0.08 * sin(input.world_pos.x * 0.05 + input.world_pos.z * 0.05 + t * 1.6);
        float3 water_lit = water_rgb * shimmer * (float3(1.0, 1.0, 1.0) + eval_flashlight(input.clip_out, max(params.w, 0.0)));
        return float4(saturate(water_lit), 1.0);
    }

    // Flag 5: GoldSrc MDL v10 Studio Model (pure opaque — zero discard!)
    if (input.flags > 4.5 && input.flags < 6.0) {
        float4 skin = g_diffuse.Sample(g_diffuse_sampler, input.uv);
        float ndl = max(dot(safe_normalize(input.normal), normalize(float3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (params.w < -0.01) ? abs(params.w) : 0.0;
        float3 studio_light = float3(0.38, 0.40, 0.44)
                            + float3(0.85, 0.80, 0.72) * ndl
                            + float3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(input.clip_out, max(params.w, 0.0));
        return float4(saturate(skin.rgb * studio_light), 1.0);
    }

    float4 albedo = g_diffuse.Sample(g_diffuse_sampler, input.uv);

    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
    if (params.y < 0.5 && is_lit_world) {
        float3 lm = g_lightmap.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (input.flags >= 10.5) {
            int style_idx = (int)floor(input.flags - 9.5);
            ls = eval_lightstyle(style_idx);
        }
        light = lm * params.x * ls;
    } else if (params.y >= 0.5) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(input.normal), normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }

    light += eval_flashlight(input.clip_out, max(params.w, 0.0));
    return float4(saturate(albedo.rgb * light), 1.0);
}

float4 ps_alphatest(VSOutput input) : SV_TARGET {
    if (input.flags > 4.5 && input.flags < 6.0) {
        float4 skin = g_diffuse.Sample(g_diffuse_sampler, input.uv);
        if (skin.a < 0.5) {
            discard;
        }
        float ndl = max(dot(safe_normalize(input.normal), normalize(float3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (params.w < -0.01) ? abs(params.w) : 0.0;
        float3 studio_light = float3(0.38, 0.40, 0.44)
                            + float3(0.85, 0.80, 0.72) * ndl
                            + float3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(input.clip_out, max(params.w, 0.0));
        return float4(saturate(skin.rgb * studio_light), 1.0);
    }

    float4 albedo = g_diffuse.Sample(g_diffuse_sampler, input.uv);
    if (albedo.a < 0.5) {
        discard;
    }

    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
    if (params.y < 0.5 && is_lit_world) {
        float3 lm = g_lightmap.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (input.flags >= 10.5) {
            int style_idx = (int)floor(input.flags - 9.5);
            ls = eval_lightstyle(style_idx);
        }
        light = lm * params.x * ls;
    } else if (params.y >= 0.5) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(input.normal), normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }

    light += eval_flashlight(input.clip_out, max(params.w, 0.0));
    return float4(saturate(albedo.rgb * light), 1.0);
}

float4 ps_translucent(VSOutput input) : SV_TARGET {
    float2 sample_uv = input.uv;
    float shimmer = 1.0;

    if (input.flags > 3.5 && input.flags < 4.5) {
        float t = params.z * 1.8;
        sample_uv += float2(
            sin(input.uv.y * 6.2831 + t) * 0.045,
            cos(input.uv.x * 6.2831 + t * 1.15) * 0.045
        );
        shimmer = 0.92 + 0.08 * sin(input.world_pos.x * 0.05 + input.world_pos.z * 0.05 + t * 1.6);
    }

    // Flag 5: GoldSrc MDL v10 Studio Model (translucent / additive submodels)
    if (input.flags > 4.5 && input.flags < 6.0) {
        float4 skin = g_diffuse.Sample(g_diffuse_sampler, sample_uv);
        if (skin.a < 0.01) {
            discard;
        }
        float ndl = max(dot(safe_normalize(input.normal), normalize(float3(0.45, 0.85, 0.35))), 0.0);
        float muzzle = (params.w < -0.01) ? abs(params.w) : 0.0;
        float flashlight_amt = (params.y >= 1.5) ? 1.0 : 0.0;
        float3 studio_light = float3(0.38, 0.40, 0.44)
                            + float3(0.85, 0.80, 0.72) * ndl
                            + float3(1.10, 0.78, 0.35) * muzzle;
        studio_light += eval_flashlight(input.clip_out, flashlight_amt);
        float out_alpha = (params.w < -0.01) ? skin.a : (skin.a * params.w);
        return float4(saturate(skin.rgb * studio_light), out_alpha);
    }

    float4 albedo = g_diffuse.Sample(g_diffuse_sampler, sample_uv);

    if (input.flags > 1.5 && input.flags < 2.5 && albedo.a < 0.5) {
        discard;
    }

    bool is_fullbright = (fmod(floor(params.y + 0.5), 2.0) >= 0.5);
    float flashlight_amt = (params.y >= 1.5) ? 1.0 : 0.0;

    float3 light = float3(1.0, 1.0, 1.0);
    bool is_lit_world = (input.flags < 0.5) || (abs(input.flags - 2.0) < 0.5) || (input.flags >= 10.5);
    if (!is_fullbright && is_lit_world) {
        float3 lm = g_lightmap.SampleLevel(g_lightmap_sampler, input.lm_uv, 0.0).rgb;
        float ls = 1.0;
        if (input.flags >= 10.5) {
            int style_idx = (int)floor(input.flags - 9.5);
            ls = eval_lightstyle(style_idx);
        }
        light = lm * params.x * ls;
    } else if (is_fullbright) {
        float ndl = 0.75 + 0.25 * max(dot(safe_normalize(input.normal), normalize(float3(0.4, 0.85, 0.35))), 0.0);
        light = float3(ndl, ndl, ndl);
    }

    light += eval_flashlight(input.clip_out, flashlight_amt);
    return float4(saturate(albedo.rgb * shimmer * light), albedo.a * params.w);
}
)HLSL";

constexpr const char* kSkyboxHlslSource = R"HLSL(
cbuffer SkyboxConstants : register(b0) {
    column_major float4x4 view_proj_rot;
};

Texture2D<float4> g_sky_face : register(t0);
SamplerState g_sky_sampler : register(s0);

struct VSInput {
    float3 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    float2 uv       : TEXCOORD0;
};

VSOutput vs_main(VSInput input) {
    VSOutput output;
    float4 clip = mul(view_proj_rot, float4(input.pos, 1.0));
    output.clip_pos = float4(clip.xy, clip.w, clip.w);
    output.uv = input.uv;
    return output;
}

float4 ps_main(VSOutput input) : SV_TARGET {
    return float4(g_sky_face.Sample(g_sky_sampler, input.uv).rgb, 1.0);
}
)HLSL";

constexpr const char* kSpriteHlslSource = R"HLSL(
cbuffer SpriteConstants : register(b0) {
    column_major float4x4 view_proj;
    float4 cam_right;
    float4 cam_up;
};

Texture2D<float4> g_sprite_tex : register(t0);
SamplerState g_sprite_sampler : register(s0);

struct VSInput {
    float3 center : TEXCOORD0;
    float2 corner : TEXCOORD1;
    float2 uv     : TEXCOORD2;
    float4 color  : COLOR0;
};

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    float2 uv       : TEXCOORD0;
    float4 color    : COLOR0;
};

VSOutput vs_main(VSInput input) {
    VSOutput output;
    float3 world_pos = input.center + cam_right.xyz * input.corner.x + cam_up.xyz * input.corner.y;
    output.clip_pos = mul(view_proj, float4(world_pos, 1.0));
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float4 ps_main(VSOutput input) : SV_TARGET {
    float4 col = g_sprite_tex.Sample(g_sprite_sampler, input.uv) * input.color;
    if (col.a < 0.02) {
        discard;
    }
    return col;
}
)HLSL";

constexpr const char* kHudHlslSource = R"HLSL(
cbuffer HudConstants : register(b0) {
    column_major float4x4 ortho;
};

Texture2D<float4> g_ui_tex : register(t0);
SamplerState g_ui_sampler : register(s0);

struct VSInput {
    float2 pos   : POSITION;
    float2 uv    : TEXCOORD0;
    float4 color : COLOR0;
};

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    float2 uv       : TEXCOORD0;
    float4 color    : COLOR0;
};

VSOutput vs_main(VSInput input) {
    VSOutput output;
    output.clip_pos = mul(ortho, float4(input.pos, 0.0, 1.0));
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float4 ps_main(VSOutput input) : SV_TARGET {
    float4 col = g_ui_tex.Sample(g_ui_sampler, input.uv) * input.color;
    if (col.a < 0.01) {
        discard;
    }
    return col;
}
)HLSL";

constexpr const char* kMvecHlslSource = R"HLSL(
cbuffer MvecConstants : register(b0) {
    column_major float4x4 clip_to_prev_clip;
    float2 inv_dims;
    float has_viewmodel;
    float pad;
};

Texture2D<float> g_depth    : register(t0);
Texture2D<float> g_vm_depth : register(t1);

struct VSOutput {
    float4 pos : SV_POSITION;
};

struct PSOutput {
    float2 mvec  : SV_TARGET0;
    float  depth : SV_TARGET1;
};

VSOutput VSMain(uint vid : SV_VertexID) {
    float2 uv = float2((vid << 1) & 2, vid & 2);
    VSOutput o;
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

PSOutput PSMain(VSOutput i) {
    int2 px = int2(i.pos.xy);
    float world_depth = g_depth.Load(int3(px, 0));
    float vm_depth = (has_viewmodel > 0.5) ? g_vm_depth.Load(int3(px, 0)) : 1.0;

    PSOutput o;
    if (vm_depth < 0.99999) {
        // First-person weapon viewmodel is camera-locked (zero screen-space camera motion)
        // and sits in front of world geometry.
        o.mvec = float2(0.0, 0.0);
        o.depth = lerp(0.001, 0.05, saturate(vm_depth));
        return o;
    }

    float2 cur_uv = (float2(px) + 0.5) * inv_dims;
    float2 cur_ndc = float2(cur_uv.x * 2.0 - 1.0, 1.0 - cur_uv.y * 2.0);
    float4 prev_clip = mul(clip_to_prev_clip, float4(cur_ndc, world_depth, 1.0));
    float denom = abs(prev_clip.w) > 1e-6 ? prev_clip.w : (prev_clip.w < 0.0 ? -1e-6 : 1e-6);
    float2 prev_ndc = prev_clip.xy / denom;
    float2 prev_uv = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);
    o.mvec = prev_uv - cur_uv;
    o.depth = world_depth;
    return o;
}
)HLSL";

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

    ~Dx12Device() override {
        shutdown();
    }

    [[nodiscard]] Result<bool> initialize(const DeviceCreateDesc& desc) {
        extent_ = {
            std::max<u32>(desc.surface.width, 1u),
            std::max<u32>(desc.surface.height, 1u)
        };
        vsync_enabled_ = desc.vsync;
        hwnd_ = static_cast<HWND>(desc.surface.window_handle);

        UINT factory_flags = 0u;
        if (desc.enable_validation) {
            ComPtr<ID3D12Debug> debug_ctrl;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_ctrl)))) {
                debug_ctrl->EnableDebugLayer();
                factory_flags |= DXGI_CREATE_FACTORY_DEBUG;
            }
        }

        if (FAILED(CreateDXGIFactory2(factory_flags, IID_PPV_ARGS(&factory_)))) {
            // Retry without debug flag if Graphics Tools optional feature is unavailable.
            if (factory_flags != 0u) {
                if (FAILED(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory_)))) {
                    return Error{"Failed to create DXGI factory"};
                }
            } else {
                return Error{"Failed to create DXGI factory"};
            }
        }

        // Check variable-refresh / uncapped FPS tearing support.
        {
            BOOL tearing = FALSE;
            ComPtr<IDXGIFactory5> factory5;
            if (SUCCEEDED(factory_.As(&factory5)) &&
                SUCCEEDED(factory5->CheckFeatureSupport(
                    DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)))) {
                allow_tearing_ = (tearing == TRUE);
            }
        }

        // Select best hardware adapter via DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, with EnumAdapters1 and WARP fallbacks.
        ComPtr<IDXGIAdapter1> chosen_adapter;
        ComPtr<IDXGIFactory6> factory6;
        if (SUCCEEDED(factory_.As(&factory6))) {
            for (UINT idx = 0u;; ++idx) {
                ComPtr<IDXGIAdapter1> candidate;
                if (FAILED(factory6->EnumAdapterByGpuPreference(
                        idx, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&candidate)))) {
                    break;
                }
                DXGI_ADAPTER_DESC1 ad{};
                if (FAILED(candidate->GetDesc1(&ad))) {
                    continue;
                }
                if ((ad.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u) {
                    continue;
                }
                if (SUCCEEDED(D3D12CreateDevice(
                        candidate.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr))) {
                    chosen_adapter = candidate;
                    break;
                }
            }
        }

        if (!chosen_adapter) {
            for (UINT idx = 0u;; ++idx) {
                ComPtr<IDXGIAdapter1> candidate;
                if (FAILED(factory_->EnumAdapters1(idx, &candidate))) {
                    break;
                }
                DXGI_ADAPTER_DESC1 ad{};
                if (FAILED(candidate->GetDesc1(&ad))) {
                    continue;
                }
                if ((ad.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u) {
                    continue;
                }
                if (SUCCEEDED(D3D12CreateDevice(
                        candidate.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr))) {
                    chosen_adapter = candidate;
                    break;
                }
            }
        }

        if (!chosen_adapter) {
            if (FAILED(factory_->EnumWarpAdapter(IID_PPV_ARGS(&chosen_adapter)))) {
                return Error{"No compatible DirectX 12 GPU or WARP adapter found"};
            }
        }

        if (FAILED(D3D12CreateDevice(
                chosen_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)))) {
            return Error{"D3D12CreateDevice failed for feature level 11.0"};
        }

        DXGI_ADAPTER_DESC1 adapter_desc{};
        if (SUCCEEDED(chosen_adapter->GetDesc1(&adapter_desc))) {
            info_.adapter_name = wide_to_utf8(adapter_desc.Description);
        } else {
            info_.adapter_name = "DirectX 12 Adapter";
        }
        info_.backend = BackendType::DirectX12;
        info_.api_major = 12u;
        info_.api_minor = 0u;
        info_.tile_based_gpu = false;
        info_.dynamic_rendering_supported = true;
        info_.has_swapchain = (hwnd_ != nullptr);

        // Command Queue
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
        qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        qd.NodeMask = 0u;
        if (FAILED(device_->CreateCommandQueue(&qd, IID_PPV_ARGS(&command_queue_)))) {
            return Error{"Failed to create D3D12 direct command queue"};
        }

        // Fence + Event
        if (FAILED(device_->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) {
            return Error{"Failed to create D3D12 fence"};
        }
        fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (fence_event_ == nullptr) {
            return Error{"Failed to create Win32 fence event"};
        }
        next_fence_value_ = 1u;
        fence_values_.fill(0u);

        // Per-frame command allocators + main graphics command list
        for (u32 i = 0u; i < kFrameCount; ++i) {
            if (FAILED(device_->CreateCommandAllocator(
                    D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&command_allocators_[i])))) {
                return Error{"Failed to create D3D12 frame command allocator"};
            }
        }
        if (FAILED(device_->CreateCommandList(
                0u, D3D12_COMMAND_LIST_TYPE_DIRECT, command_allocators_[0].Get(),
                nullptr, IID_PPV_ARGS(&command_list_)))) {
            return Error{"Failed to create D3D12 graphics command list"};
        }
        command_list_->Close();

        // Dedicated synchronous upload command allocator & list
        if (FAILED(device_->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&upload_allocator_))) ||
            FAILED(device_->CreateCommandList(
                0u, D3D12_COMMAND_LIST_TYPE_DIRECT, upload_allocator_.Get(),
                nullptr, IID_PPV_ARGS(&upload_cmd_list_)))) {
            return Error{"Failed to create D3D12 upload command list"};
        }
        upload_cmd_list_->Close();

        // Descriptor Heaps
        if (!create_descriptor_heaps()) {
            return Error{"Failed to create D3D12 descriptor heaps"};
        }
        update_samplers();

        // DLSS 5 / Streamline temporarily removed in v0.9.3; running pure native DirectX 12.

        // Swapchain & Render Targets (when a Win32 HWND is provided)
        if (hwnd_ != nullptr) {
            if (!create_swapchain_and_targets()) {
                return Error{"Failed to create DXGI swapchain and render targets"};
            }
        }

        // Root Signatures & Pipeline State Objects
        if (!create_pipelines()) {
            return Error{"Failed to compile embedded HLSL shaders or create D3D12 PSOs"};
        }

        // Static Utility Textures & Skybox VB
        if (!create_static_resources()) {
            return Error{"Failed to create D3D12 static textures and skybox geometry"};
        }

        core::log_info(
            "RHI/DX12",
            "Initialized native DirectX 12 device on " + info_.adapter_name +
            (allow_tearing_ ? " (tearing enabled)" : " (standard flip)") +
            " | Native DirectX 12"
        );
        return true;
    }

    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}

    void resize(u32 width, u32 height) override {
        if (width == 0u || height == 0u) {
            return;
        }
        if (swapchain_valid_ && width == extent_.width && height == extent_.height) {
            return;
        }
        if (!swapchain_) {
            extent_ = {width, height};
            return;
        }

        wait_idle();
        swapchain_valid_ = false;
        depth_valid_ = false;
        for (u32 i = 0u; i < kFrameCount; ++i) {
            back_buffers_[i].Reset();
            fence_values_[i] = 0u;
        }
        depth_buffer_.Reset();
        vm_depth_buffer_.Reset();
        dlss_depth_buffer_.Reset();
        scene_color_.Reset();
        scene_uplift_out_.Reset();
        mvec_buffer_.Reset();
        temporal_reset_pending_ = true;

        const UINT flags = allow_tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;
        const HRESULT hr = swapchain_->ResizeBuffers(
            kFrameCount, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, flags
        );
        if (FAILED(hr)) {
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                device_removed_ = true;
                core::log_warn("RHI/DX12", "DX12 device removed/reset during swapchain ResizeBuffers.");
            } else {
                core::log_warn("RHI/DX12", "Swapchain ResizeBuffers failed.");
            }
            return;
        }

        extent_ = {width, height};
        frame_index_ = swapchain_->GetCurrentBackBufferIndex();
        swapchain_valid_ = create_render_target_views();
        depth_valid_ = create_depth_buffer();
        if (!swapchain_valid_ || !depth_valid_ || !create_neural_render_targets()) {
            core::log_warn("RHI/DX12", "Failed to recreate render targets after swapchain resize.");
        }
    }

    Result<bool> upload_world(const WorldUploadData& world) override {
        wait_idle();
        has_world_ = false;
        world_batches_.clear();
        world_textures_.clear();
        world_lightmap_tex_.Reset();
        world_vb_cpu_.clear();
        world_ib_cpu_.clear();

        if (world.vertices.empty() || world.indices.empty()) {
            return true;
        }

        if (world.textures.size() > kMaxWorldTextures) {
            core::log_warn(
                "RHI/DX12",
                "World texture count (" + std::to_string(world.textures.size()) +
                    ") exceeds SRV partition cap (" + std::to_string(kMaxWorldTextures) + "); clamping."
            );
        }
        const std::size_t tex_count = std::min<std::size_t>(world.textures.size(), kMaxWorldTextures);
        if (!upload_rgba8_textures_batch(
                std::span<const WorldTextureData>(world.textures.data(), tex_count),
                kSrvWorldTexBase, world_textures_, true)) {
            return Error{"Failed to upload world textures to DirectX 12"};
        }

        if (world.lightmap_atlas.width > 0u && world.lightmap_atlas.height > 0u &&
            !world.lightmap_atlas.rgba8.empty()) {
            if (!upload_rgba8_texture(world.lightmap_atlas, kSrvWorldLightmap, world_lightmap_tex_)) {
                return Error{"Failed to upload world lightmap atlas to DirectX 12"};
            }
            has_world_lightmap_ = true;
        } else {
            has_world_lightmap_ = false;
        }

        world_vb_cpu_.assign(world.vertices.begin(), world.vertices.end());
        world_ib_cpu_.assign(world.indices.begin(), world.indices.end());
        world_batches_.assign(world.batches.begin(), world.batches.end());

        if (!ensure_upload_buffer_array(
                world_vb_, world_vb_mapped_, world_vb_capacity_,
                world_vb_cpu_.size(), sizeof(WorldVertexData))) {
            return Error{"Failed to allocate DirectX 12 world vertex buffers"};
        }
        if (!ensure_upload_buffer_array(
                world_ib_, world_ib_mapped_, world_ib_capacity_,
                world_ib_cpu_.size(), sizeof(u32))) {
            return Error{"Failed to allocate DirectX 12 world index buffers"};
        }

        const std::size_t vb_bytes = world_vb_cpu_.size() * sizeof(WorldVertexData);
        const std::size_t ib_bytes = world_ib_cpu_.size() * sizeof(u32);
        for (u32 i = 0u; i < kFrameCount; ++i) {
            std::memcpy(world_vb_mapped_[i], world_vb_cpu_.data(), vb_bytes);
            std::memcpy(world_ib_mapped_[i], world_ib_cpu_.data(), ib_bytes);
            world_vb_dirty_min_[i] = std::numeric_limits<u32>::max();
            world_vb_dirty_max_[i] = 0u;
        }
        world_ib_dirty_mask_ = 0u;
        has_world_ = true;
        return true;
    }

    void update_world_indices(
        std::span<const u32> indices,
        std::span<const WorldBatchData> batches
    ) override {
        if (!has_world_) {
            return;
        }
        world_batches_.assign(batches.begin(), batches.end());
        world_ib_cpu_.assign(indices.begin(), indices.end());
        if (world_ib_cpu_.empty()) {
            world_ib_dirty_mask_ = 0u;
            return;
        }
        if (world_ib_cpu_.size() > world_ib_capacity_) {
            wait_idle();
            const std::size_t new_cap = std::max(world_ib_cpu_.size(), world_ib_capacity_ * 2u);
            if (!ensure_upload_buffer_array(
                    world_ib_, world_ib_mapped_, world_ib_capacity_, new_cap, sizeof(u32))) {
                return;
            }
        }
        world_ib_dirty_mask_ = kAllFrameSlotsMask;
    }

    void update_world_vertex_slice(
        u32 first_vertex,
        std::span<const WorldVertexData> vertices
    ) override {
        if (!has_world_ || vertices.empty() || first_vertex >= world_vb_cpu_.size()) {
            return;
        }
        const std::size_t avail = world_vb_cpu_.size() - static_cast<std::size_t>(first_vertex);
        const std::size_t count = std::min(vertices.size(), avail);
        std::memcpy(
            world_vb_cpu_.data() + first_vertex,
            vertices.data(),
            count * sizeof(WorldVertexData)
        );
        const u32 end_vertex = first_vertex + static_cast<u32>(count);
        for (u32 i = 0u; i < kFrameCount; ++i) {
            world_vb_dirty_min_[i] = std::min(world_vb_dirty_min_[i], first_vertex);
            world_vb_dirty_max_[i] = std::max(world_vb_dirty_max_[i], end_vertex);
        }
    }

    Result<bool> upload_skybox(const std::array<WorldTextureData, 6>& faces) override {
        wait_idle();
        has_skybox_ = false;
        for (u32 i = 0u; i < 6u; ++i) {
            skybox_textures_[i].Reset();
        }
        std::vector<ComPtr<ID3D12Resource>> sky_batch;
        if (!upload_rgba8_textures_batch(
                std::span<const WorldTextureData>(faces.data(), faces.size()),
                kSrvSkyboxBase, sky_batch, false) || sky_batch.size() != 6u) {
            return Error{"Failed to upload skybox face textures to DirectX 12"};
        }
        for (u32 i = 0u; i < 6u; ++i) {
            skybox_textures_[i] = std::move(sky_batch[i]);
        }
        has_skybox_ = true;
        return true;
    }

    Result<bool> upload_sprites(const SpriteUploadData& sprites) override {
        wait_idle();
        sprite_batches_.clear();
        sprite_textures_.clear();
        sprite_vb_.Reset();
        sprite_vertex_count_ = 0u;

        if (sprites.vertices.empty() || sprites.batches.empty()) {
            return true;
        }

        if (sprites.textures.size() > kMaxSpriteTextures) {
            core::log_warn(
                "RHI/DX12",
                "Sprite texture count (" + std::to_string(sprites.textures.size()) +
                    ") exceeds SRV partition cap (" + std::to_string(kMaxSpriteTextures) + "); clamping."
            );
        }
        const std::size_t tex_count = std::min<std::size_t>(sprites.textures.size(), kMaxSpriteTextures);
        if (!upload_rgba8_textures_batch(
                std::span<const WorldTextureData>(sprites.textures.data(), tex_count),
                kSrvSpriteTexBase, sprite_textures_, false)) {
            return Error{"Failed to upload sprite textures to DirectX 12"};
        }

        const UINT64 byte_size = static_cast<UINT64>(sprites.vertices.size() * sizeof(SpriteVertexData));
        void* mapped = nullptr;
        if (!create_upload_buffer(byte_size, sprite_vb_, &mapped)) {
            return Error{"Failed to allocate DirectX 12 sprite vertex buffer"};
        }
        std::memcpy(mapped, sprites.vertices.data(), static_cast<std::size_t>(byte_size));
        sprite_vb_->Unmap(0u, nullptr);

        sprite_vertex_count_ = static_cast<u32>(sprites.vertices.size());
        sprite_batches_.assign(sprites.batches.begin(), sprites.batches.end());
        return true;
    }

    void update_sprite_vertices(std::span<const SpriteVertexData> vertices) override {
        if (!sprite_vb_ || vertices.empty() || vertices.size() > static_cast<std::size_t>(sprite_vertex_count_)) {
            return;
        }
        void* mapped = nullptr;
        const D3D12_RANGE read_none{0u, 0u};
        if (SUCCEEDED(sprite_vb_->Map(0u, &read_none, &mapped)) && mapped != nullptr) {
            std::memcpy(mapped, vertices.data(), vertices.size() * sizeof(SpriteVertexData));
            sprite_vb_->Unmap(0u, nullptr);
        }
    }

    Result<bool> upload_hud_font(const WorldTextureData& atlas) override {
        return upload_ui_texture(UiTextureSlot::Font, atlas);
    }

    Result<bool> upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) override {
        const std::size_t slot_idx = static_cast<std::size_t>(slot);
        if (slot_idx >= kUiTextureSlotCount) {
            return Error{"Invalid UI texture slot"};
        }
        if (texture.width == 0u || texture.height == 0u || texture.rgba8.empty()) {
            return Error{"Empty UI texture data"};
        }

        wait_idle();
        ui_textures_[slot_idx].Reset();
        if (!upload_rgba8_texture(
                texture,
                kSrvUiTexBase + static_cast<u32>(slot_idx),
                ui_textures_[slot_idx])) {
            ui_texture_valid_[slot_idx] = false;
            return Error{"Failed to upload UI texture to DirectX 12"};
        }
        ui_texture_valid_[slot_idx] = true;
        return true;
    }

    void update_hud_vertices(std::span<const HudVertexData> vertices) override {
        if (vertices.empty()) {
            hud_cpu_vertices_.clear();
            hud_vertex_count_ = 0u;
            hud_vb_dirty_mask_ = 0u;
            return;
        }
        if (vertices.size() > hud_vb_capacity_) {
            wait_idle();
            const std::size_t new_cap = std::max<std::size_t>(vertices.size(), std::max<std::size_t>(hud_vb_capacity_ * 2u, 65536u));
            if (!ensure_upload_buffer_array(
                    hud_vb_, hud_vb_mapped_, hud_vb_capacity_, new_cap, sizeof(HudVertexData))) {
                return;
            }
        }
        hud_cpu_vertices_.assign(vertices.begin(), vertices.end());
        hud_vertex_count_ = static_cast<u32>(hud_cpu_vertices_.size());
        hud_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    void update_hud_batches(std::span<const HudDrawBatch> batches) override {
        hud_batches_.assign(batches.begin(), batches.end());
    }

    Result<bool> upload_viewmodel(const ViewmodelUploadData& vm) override {
        wait_idle();
        has_viewmodel_ = false;
        vm_batches_.clear();
        vm_textures_.clear();
        vm_ib_.Reset();
        vm_cpu_vertices_.clear();
        vm_vb_dirty_mask_ = 0u;

        if (vm.vertices.empty() || vm.indices.empty() || vm.batches.empty()) {
            return true;
        }

        if (vm.textures.size() > kMaxVmTextures) {
            core::log_warn(
                "RHI/DX12",
                "Viewmodel texture count (" + std::to_string(vm.textures.size()) +
                    ") exceeds SRV partition cap (" + std::to_string(kMaxVmTextures) + "); clamping."
            );
        }
        const std::size_t tex_count = std::min<std::size_t>(vm.textures.size(), kMaxVmTextures);
        if (!upload_rgba8_textures_batch(
                std::span<const WorldTextureData>(vm.textures.data(), tex_count),
                kSrvVmTexBase, vm_textures_, true)) {
            return Error{"Failed to upload viewmodel skin textures to DirectX 12"};
        }

        if (!ensure_upload_buffer_array(
                vm_vb_, vm_vb_mapped_, vm_vb_capacity_,
                vm.vertices.size(), sizeof(WorldVertexData))) {
            return Error{"Failed to allocate DirectX 12 viewmodel vertex buffers"};
        }
        vm_cpu_vertices_.assign(vm.vertices.begin(), vm.vertices.end());
        const std::size_t vb_bytes = vm_cpu_vertices_.size() * sizeof(WorldVertexData);
        for (u32 i = 0u; i < kFrameCount; ++i) {
            std::memcpy(vm_vb_mapped_[i], vm_cpu_vertices_.data(), vb_bytes);
        }

        const UINT64 ib_bytes = static_cast<UINT64>(vm.indices.size() * sizeof(u32));
        void* mapped_ib = nullptr;
        if (!create_upload_buffer(ib_bytes, vm_ib_, &mapped_ib)) {
            return Error{"Failed to allocate DirectX 12 viewmodel index buffer"};
        }
        std::memcpy(mapped_ib, vm.indices.data(), static_cast<std::size_t>(ib_bytes));
        vm_ib_->Unmap(0u, nullptr);
        vm_index_count_ = static_cast<u32>(vm.indices.size());

        vm_batches_.assign(vm.batches.begin(), vm.batches.end());
        has_viewmodel_ = true;
        return true;
    }

    void update_viewmodel_vertices(std::span<const WorldVertexData> vertices) override {
        if (!has_viewmodel_ || vertices.empty() || vm_vb_capacity_ == 0u) {
            return;
        }
        const std::size_t count = std::min(vertices.size(), vm_vb_capacity_);
        vm_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(count));
        vm_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    Result<bool> upload_dynamic_entity_textures(std::span<const WorldTextureData> textures) override {
        wait_idle();
        dyn_ent_textures_.clear();
        if (textures.size() > kMaxDynEntTextures) {
            core::log_warn(
                "RHI/DX12",
                "Dynamic entity texture count (" + std::to_string(textures.size()) +
                    ") exceeds SRV partition cap (" + std::to_string(kMaxDynEntTextures) + "); clamping."
            );
        }
        const std::size_t tex_count = std::min<std::size_t>(textures.size(), kMaxDynEntTextures);
        if (!upload_rgba8_textures_batch(
                std::span<const WorldTextureData>(textures.data(), tex_count),
                kSrvDynEntTexBase, dyn_ent_textures_, true)) {
            return Error{"Failed to upload dynamic entity textures to DirectX 12"};
        }
        return true;
    }

    void update_dynamic_entities(
        std::span<const WorldVertexData> vertices,
        std::span<const WorldBatchData> batches = {}
    ) override {
        if (vertices.empty()) {
            dyn_ent_cpu_vertices_.clear();
            dyn_ent_batches_.clear();
            dyn_ent_vertex_count_ = 0u;
            dyn_ent_vb_dirty_mask_ = 0u;
            return;
        }
        if (vertices.size() > dyn_ent_vb_capacity_) {
            wait_idle();
            const std::size_t new_cap = std::max<std::size_t>(
                vertices.size(), std::max<std::size_t>(dyn_ent_vb_capacity_ * 2u, 262144u)
            );
            if (!ensure_upload_buffer_array(
                    dyn_ent_vb_, dyn_ent_vb_mapped_, dyn_ent_vb_capacity_,
                    new_cap, sizeof(WorldVertexData))) {
                return;
            }
        }
        dyn_ent_cpu_vertices_.assign(vertices.begin(), vertices.end());
        dyn_ent_batches_.assign(batches.begin(), batches.end());
        dyn_ent_vertex_count_ = static_cast<u32>(dyn_ent_cpu_vertices_.size());
        dyn_ent_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    void update_dynamic_sprites(std::span<const SpriteVertexData> vertices) override {
        if (vertices.empty()) {
            dyn_sprite_cpu_vertices_.clear();
            dyn_sprite_vertex_count_ = 0u;
            dyn_sprite_vb_dirty_mask_ = 0u;
            return;
        }
        if (vertices.size() > dyn_sprite_vb_capacity_) {
            wait_idle();
            const std::size_t new_cap = std::max<std::size_t>(
                vertices.size(), std::max<std::size_t>(dyn_sprite_vb_capacity_ * 2u, 8192u)
            );
            if (!ensure_upload_buffer_array(
                    dyn_sprite_vb_, dyn_sprite_vb_mapped_, dyn_sprite_vb_capacity_,
                    new_cap, sizeof(SpriteVertexData))) {
                return;
            }
        }
        dyn_sprite_cpu_vertices_.assign(vertices.begin(), vertices.end());
        dyn_sprite_vertex_count_ = static_cast<u32>(dyn_sprite_cpu_vertices_.size());
        dyn_sprite_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    void update_decals(std::span<const WorldVertexData> vertices) override {
        if (vertices.empty()) {
            decal_cpu_vertices_.clear();
            decal_vertex_count_ = 0u;
            decal_vb_dirty_mask_ = 0u;
            return;
        }
        if (vertices.size() > decal_vb_capacity_) {
            wait_idle();
            const std::size_t new_cap = std::max<std::size_t>(
                vertices.size(), std::max<std::size_t>(decal_vb_capacity_ * 2u, 256u * 6u)
            );
            if (!ensure_upload_buffer_array(
                    decal_vb_, decal_vb_mapped_, decal_vb_capacity_,
                    new_cap, sizeof(WorldVertexData))) {
                return;
            }
        }
        decal_cpu_vertices_.assign(vertices.begin(), vertices.end());
        decal_vertex_count_ = static_cast<u32>(decal_cpu_vertices_.size());
        decal_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    Extent2D display_extent() const noexcept override { return extent_; }

    void set_vsync(bool enabled) override {
        vsync_enabled_ = enabled;
    }

    bool vsync_enabled() const noexcept override { return vsync_enabled_; }

    void set_texture_filter(bool linear, f32 anisotropy) override {
        const f32 clamped_aniso = std::clamp(anisotropy, 1.0f, 16.0f);
        if (linear == texture_filter_linear_ && std::abs(clamped_aniso - texture_anisotropy_) < 0.01f) {
            return;
        }
        texture_filter_linear_ = linear;
        texture_anisotropy_ = clamped_aniso;
        if (device_ && sampler_heap_) {
            wait_idle();
            update_samplers();
        }
    }

    bool texture_filter_linear() const noexcept override { return texture_filter_linear_; }
    f32 texture_anisotropy() const noexcept override { return texture_anisotropy_; }
    FrameStats last_frame_stats() const noexcept override { return last_frame_stats_; }

    void set_neural_render_config(const NeuralRenderConfig& cfg) override {
        if (neural_config_.enabled && !cfg.enabled) {
            wait_idle();
        }
        if (!neural_config_.enabled && cfg.enabled) {
            temporal_reset_pending_ = true;
        }
        neural_config_ = cfg;
    }

    NeuralRenderStatus neural_render_status() const noexcept override {
        NeuralRenderStatus st{};
        st.streamline_loaded = false;
        st.dlss_nr_supported = false;
        st.dlss_nr_active = false;
        st.status_label = "TEMPORARILY REMOVED";
        return st;
    }

    void request_temporal_reset() noexcept override {
        temporal_reset_pending_ = true;
    }

    void wait_idle() override {
        if (!command_queue_ || !fence_ || fence_event_ == nullptr) {
            return;
        }
        const UINT64 signal_val = next_fence_value_++;
        if (SUCCEEDED(command_queue_->Signal(fence_.Get(), signal_val))) {
            if (fence_->GetCompletedValue() < signal_val) {
                if (SUCCEEDED(fence_->SetEventOnCompletion(signal_val, fence_event_))) {
                    WaitForSingleObject(fence_event_, INFINITE);
                }
            }
        }
    }

    bool render_demo_frame(const FrameInput& input) override {
        if (device_removed_) {
            last_frame_stats_ = {};
            return false;
        }
        if (!swapchain_ || !command_list_ || !command_queue_ || !swapchain_valid_ || !depth_valid_) {
            last_frame_stats_ = {};
            return true;
        }

        const u32 slot = frame_index_;
        wait_for_fence_value(fence_values_[slot]);

        // Flush dirty CPU staging arrays into the current frame slot's upload buffers.
        flush_frame_buffers(slot);

        if (FAILED(command_allocators_[slot]->Reset())) {
            return false;
        }
        if (FAILED(command_list_->Reset(command_allocators_[slot].Get(), nullptr))) {
            return false;
        }

        ID3D12GraphicsCommandList* cmd = command_list_.Get();
        ID3D12Resource* back_buffer = back_buffers_[slot].Get();
        if (back_buffer == nullptr) {
            cmd->Close();
            return false;
        }

        constexpr bool use_dlss5 = kUseDlss5;
        dlss_nr_last_frame_active_ = false;

        const D3D12_CPU_DESCRIPTOR_HANDLE bb_rtv = get_rtv_handle(slot);
        const D3D12_CPU_DESCRIPTOR_HANDLE scene_rtv = use_dlss5 ? get_rtv_handle(kRtvSceneColor) : bb_rtv;
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = get_dsv_handle(kDsvWorld);

        if (!use_dlss5) {
            const D3D12_RESOURCE_BARRIER to_rt = make_transition_barrier(
                back_buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET
            );
            cmd->ResourceBarrier(1u, &to_rt);
        }

        const f32 clear_color[4] = {
            has_world_ ? 0.14f : 0.05f,
            has_world_ ? 0.19f : 0.06f,
            has_world_ ? 0.27f : 0.08f,
            1.0f
        };
        cmd->ClearRenderTargetView(scene_rtv, clear_color, 0u, nullptr);
        cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0u, 0u, nullptr);
        cmd->OMSetRenderTargets(1u, &scene_rtv, FALSE, &dsv);

        const f32 disp_w = static_cast<f32>(std::max<u32>(extent_.width, 1u));
        const f32 disp_h = static_cast<f32>(std::max<u32>(extent_.height, 1u));
        const f32 aspect = disp_w / disp_h;

        D3D12_VIEWPORT viewport{};
        viewport.TopLeftX = 0.0f;
        viewport.TopLeftY = 0.0f;
        viewport.Width = disp_w;
        viewport.Height = disp_h;
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        cmd->RSSetViewports(1u, &viewport);

        D3D12_RECT scissor{0, 0, static_cast<LONG>(extent_.width), static_cast<LONG>(extent_.height)};
        cmd->RSSetScissorRects(1u, &scissor);

        ID3D12DescriptorHeap* heaps[2] = {srv_heap_.Get(), sampler_heap_.Get()};
        cmd->SetDescriptorHeaps(2u, heaps);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        FrameStats stats{};

        const f32 hfov_43_rad = std::clamp(input.fov_degrees, 50.0f, 130.0f) * math::kPi / 180.0f;
        const f32 fov_y_rad = 2.0f * std::atan(std::tan(hfov_43_rad * 0.5f) * 0.75f);

        math::Mat4 cur_proj = make_identity_mat4();
        math::Mat4 cur_vp = make_identity_mat4();
        Vec3 cur_eye{};
        Vec3 cur_fwd{0.0f, 0.0f, -1.0f};
        Vec3 cur_right{1.0f, 0.0f, 0.0f};
        Vec3 cur_up{0.0f, 1.0f, 0.0f};

        if (has_world_ && pso_world_opaque_) {
            const math::Mat4 proj = perspective_dx12(fov_y_rad, aspect, 4.0f, 16384.0f);
            const f32 pitch = std::clamp(input.camera_pitch, -1.52f, 1.52f);
            const Vec3 forward{
                std::cos(pitch) * std::sin(input.camera_yaw),
                std::sin(pitch),
                -std::cos(pitch) * std::cos(input.camera_yaw)
            };
            const Vec3 eye = input.camera_position;
            const Vec3 target{eye.x + forward.x, eye.y + forward.y, eye.z + forward.z};
            const math::Mat4 view = math::look_at(eye, target, {0.0f, 1.0f, 0.0f});
            const math::Mat4 vp = math::multiply(proj, view);
            cur_proj = proj;
            cur_vp = vp;
            cur_eye = eye;
            cur_fwd = math::normalize(forward);
            cur_right = math::normalize(math::cross(cur_fwd, Vec3{0.0f, 1.0f, 0.0f}));
            cur_up = math::normalize(math::cross(cur_right, cur_fwd));

            const bool draw_skybox = has_skybox_ && input.enable_skybox && pso_skybox_;

            const D3D12_VERTEX_BUFFER_VIEW world_vbv{
                world_vb_[slot]->GetGPUVirtualAddress(),
                static_cast<UINT>(world_vb_cpu_.size() * sizeof(WorldVertexData)),
                static_cast<UINT>(sizeof(WorldVertexData))
            };
            const D3D12_INDEX_BUFFER_VIEW world_ibv{
                world_ib_[slot]->GetGPUVirtualAddress(),
                static_cast<UINT>(world_ib_cpu_.size() * sizeof(u32)),
                DXGI_FORMAT_R32_UINT
            };

            BspRootConstants pc{};
            std::memcpy(pc.view_proj, vp.m.data(), sizeof(pc.view_proj));
            pc.params[0] = input.overbright_scale;
            pc.params[1] = input.fullbright_mode ? 1.0f : 0.0f;
            pc.params[2] = input.time_seconds;
            pc.params[3] = input.flashlight_on ? 1.0f : 0.0f;
            std::memcpy(pc.lightstyles, input.lightstyles.data(), sizeof(pc.lightstyles));

            const u32 lm_srv = has_world_lightmap_ ? kSrvWorldLightmap : kSrvWhite;

            cmd->SetGraphicsRootSignature(world_root_sig_.Get());
            cmd->IASetVertexBuffers(0u, 1u, &world_vbv);
            cmd->IASetIndexBuffer(&world_ibv);
            cmd->SetGraphicsRoot32BitConstants(0u, 32u, &pc, 0u);
            cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(lm_srv));
            cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
            cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerLightmap));

            auto draw_dx12_world = [&](bool want_masked, ID3D12PipelineState* pso) {
                if (!pso) return;
                bool bound = false;
                for (const auto& batch : world_batches_) {
                    if (batch.blend_mode != 0u || batch.alpha_masked != want_masked) continue;
                    if (draw_skybox && batch.is_sky) continue;
                    if (batch.texture_index >= world_textures_.size() ||
                        batch.index_count == 0u ||
                        batch.first_index > world_ib_cpu_.size() ||
                        batch.index_count > world_ib_cpu_.size() - batch.first_index) {
                        continue;
                    }
                    if (!bound) {
                        cmd->SetPipelineState(pso);
                        bound = true;
                    }
                    cmd->SetGraphicsRootDescriptorTable(
                        1u, get_srv_gpu_handle(kSrvWorldTexBase + batch.texture_index)
                    );
                    cmd->DrawIndexedInstanced(batch.index_count, 1u, batch.first_index, 0, 0u);
                    ++stats.draw_calls;
                    ++stats.world_batches;
                    stats.triangles += batch.index_count / 3u;
                }
            };
            draw_dx12_world(false, pso_world_opaque_.Get());
            draw_dx12_world(true, pso_world_alphatest_ ? pso_world_alphatest_.Get() : pso_world_opaque_.Get());

            const bool has_dyn_ents = (dyn_ent_vertex_count_ > 0u && dyn_ent_vb_[slot]);
            if (has_dyn_ents) {
                const D3D12_VERTEX_BUFFER_VIEW dyn_vbv{
                    dyn_ent_vb_[slot]->GetGPUVirtualAddress(),
                    static_cast<UINT>(dyn_ent_vertex_count_ * sizeof(WorldVertexData)),
                    static_cast<UINT>(sizeof(WorldVertexData))
                };
                cmd->IASetVertexBuffers(0u, 1u, &dyn_vbv);
                cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(kSrvWhite));

                if (!dyn_ent_batches_.empty()) {
                    ID3D12PipelineState* bound_pso = nullptr;
                    for (const auto& db : dyn_ent_batches_) {
                        if (db.blend_mode != 0u) continue;
                        if (db.index_count == 0u ||
                            db.first_index > dyn_ent_vertex_count_ ||
                            db.index_count > dyn_ent_vertex_count_ - db.first_index) {
                            continue;
                        }
                        u32 srv_idx = kSrvHevFallback;
                        if (db.texture_index == 0xFFFFFFFFu) {
                            srv_idx = kSrvHevFallback;
                        } else if (db.texture_index < dyn_ent_textures_.size()) {
                            srv_idx = kSrvDynEntTexBase + db.texture_index;
                        } else {
                            continue;
                        }
                        ID3D12PipelineState* target_pso =
                            (db.alpha_masked && pso_world_alphatest_nocull_)
                                ? pso_world_alphatest_nocull_.Get()
                                : pso_world_nocull_.Get();
                        if (target_pso != bound_pso) {
                            cmd->SetPipelineState(target_pso);
                            bound_pso = target_pso;
                        }
                        cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(srv_idx));
                        cmd->DrawInstanced(db.index_count, 1u, db.first_index, 0u);
                        ++stats.draw_calls;
                        ++stats.dyn_batches;
                        stats.triangles += db.index_count / 3u;
                    }
                } else {
                    cmd->SetPipelineState(pso_world_nocull_.Get());
                    cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvHevFallback));
                    cmd->DrawInstanced(dyn_ent_vertex_count_, 1u, 0u, 0u);
                    ++stats.draw_calls;
                    ++stats.dyn_batches;
                    stats.triangles += dyn_ent_vertex_count_ / 3u;
                }
            }

            if (draw_skybox && skybox_vb_) {
                math::Mat4 view_rot = view;
                view_rot.at(3, 0) = 0.0f;
                view_rot.at(3, 1) = 0.0f;
                view_rot.at(3, 2) = 0.0f;
                const math::Mat4 sky_vp = math::multiply(proj, view_rot);

                SkyboxRootConstants spc{};
                std::memcpy(spc.view_proj_rot, sky_vp.m.data(), sizeof(spc.view_proj_rot));

                const D3D12_VERTEX_BUFFER_VIEW sky_vbv{
                    skybox_vb_->GetGPUVirtualAddress(),
                    static_cast<UINT>(36u * sizeof(SkyboxVertex)),
                    static_cast<UINT>(sizeof(SkyboxVertex))
                };

                cmd->SetGraphicsRootSignature(skybox_root_sig_.Get());
                cmd->SetPipelineState(pso_skybox_.Get());
                cmd->IASetVertexBuffers(0u, 1u, &sky_vbv);
                cmd->SetGraphicsRoot32BitConstants(0u, 16u, &spc, 0u);
                cmd->SetGraphicsRootDescriptorTable(2u, get_sampler_gpu_handle(kSamplerClampLinear));

                for (u32 face = 0u; face < 6u; ++face) {
                    cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvSkyboxBase + face));
                    cmd->DrawInstanced(6u, 1u, face * 6u, 0u);
                    ++stats.draw_calls;
                    stats.triangles += 2u;
                }
            }

            {
                const auto trans_order = sort_translucent_back_to_front(eye, world_batches_);
                if (!trans_order.alpha_indices.empty() || !trans_order.additive_indices.empty()) {
                    BspRootConstants trans_pc = pc;
                    trans_pc.params[1] = (input.fullbright_mode ? 1.0f : 0.0f) + (input.flashlight_on ? 2.0f : 0.0f);

                    cmd->SetGraphicsRootSignature(world_root_sig_.Get());
                    cmd->IASetVertexBuffers(0u, 1u, &world_vbv);
                    cmd->IASetIndexBuffer(&world_ibv);
                    cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(lm_srv));
                    cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
                    cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerLightmap));

                    if (!trans_order.alpha_indices.empty()) {
                        cmd->SetPipelineState(pso_world_alpha_.Get());
                        for (const std::size_t bi : trans_order.alpha_indices) {
                            const auto& batch = world_batches_[bi];
                            if (batch.texture_index >= world_textures_.size() ||
                                batch.index_count == 0u ||
                                batch.first_index > world_ib_cpu_.size() ||
                                batch.index_count > world_ib_cpu_.size() - batch.first_index) {
                                continue;
                            }
                            trans_pc.params[3] = batch.alpha;
                            cmd->SetGraphicsRoot32BitConstants(0u, 32u, &trans_pc, 0u);
                            cmd->SetGraphicsRootDescriptorTable(
                                1u, get_srv_gpu_handle(kSrvWorldTexBase + batch.texture_index)
                            );
                            cmd->DrawIndexedInstanced(batch.index_count, 1u, batch.first_index, 0, 0u);
                            ++stats.draw_calls;
                            ++stats.world_batches;
                            stats.triangles += batch.index_count / 3u;
                        }
                    }

                    if (!trans_order.additive_indices.empty()) {
                        cmd->SetPipelineState(pso_world_additive_.Get());
                        for (const std::size_t bi : trans_order.additive_indices) {
                            const auto& batch = world_batches_[bi];
                            if (batch.texture_index >= world_textures_.size() ||
                                batch.index_count == 0u ||
                                batch.first_index > world_ib_cpu_.size() ||
                                batch.index_count > world_ib_cpu_.size() - batch.first_index) {
                                continue;
                            }
                            trans_pc.params[3] = batch.alpha;
                            cmd->SetGraphicsRoot32BitConstants(0u, 32u, &trans_pc, 0u);
                            cmd->SetGraphicsRootDescriptorTable(
                                1u, get_srv_gpu_handle(kSrvWorldTexBase + batch.texture_index)
                            );
                            cmd->DrawIndexedInstanced(batch.index_count, 1u, batch.first_index, 0, 0u);
                            ++stats.draw_calls;
                            ++stats.world_batches;
                            stats.triangles += batch.index_count / 3u;
                        }
                    }
                }

                if (has_dyn_ents && !dyn_ent_batches_.empty()) {
                    const auto dyn_trans = sort_translucent_back_to_front(eye, dyn_ent_batches_);
                    if (!dyn_trans.alpha_indices.empty() || !dyn_trans.additive_indices.empty()) {
                        const D3D12_VERTEX_BUFFER_VIEW dyn_vbv{
                            dyn_ent_vb_[slot]->GetGPUVirtualAddress(),
                            static_cast<UINT>(dyn_ent_vertex_count_ * sizeof(WorldVertexData)),
                            static_cast<UINT>(sizeof(WorldVertexData))
                        };
                        BspRootConstants dyn_pc = pc;
                        dyn_pc.params[1] = (input.fullbright_mode ? 1.0f : 0.0f) + (input.flashlight_on ? 2.0f : 0.0f);
                        cmd->SetGraphicsRootSignature(world_root_sig_.Get());
                        cmd->IASetVertexBuffers(0u, 1u, &dyn_vbv);
                        cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(kSrvWhite));
                        cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
                        cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerLightmap));

                        auto draw_dx12_dyn_blended = [&](const std::vector<std::size_t>& order, ID3D12PipelineState* pso) {
                            if (order.empty() || !pso) return;
                            cmd->SetPipelineState(pso);
                            for (const std::size_t bi : order) {
                                const auto& db = dyn_ent_batches_[bi];
                                if (db.index_count == 0u ||
                                    db.first_index > dyn_ent_vertex_count_ ||
                                    db.index_count > dyn_ent_vertex_count_ - db.first_index) {
                                    continue;
                                }
                                u32 srv_idx = kSrvHevFallback;
                                if (db.texture_index == 0xFFFFFFFFu) {
                                    srv_idx = kSrvHevFallback;
                                } else if (db.texture_index < dyn_ent_textures_.size()) {
                                    srv_idx = kSrvDynEntTexBase + db.texture_index;
                                } else {
                                    continue;
                                }
                                dyn_pc.params[3] = db.alpha;
                                cmd->SetGraphicsRoot32BitConstants(0u, 32u, &dyn_pc, 0u);
                                cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(srv_idx));
                                cmd->DrawInstanced(db.index_count, 1u, db.first_index, 0u);
                                ++stats.draw_calls;
                                ++stats.dyn_batches;
                                stats.triangles += db.index_count / 3u;
                            }
                        };
                        draw_dx12_dyn_blended(dyn_trans.alpha_indices, pso_world_alpha_.Get());
                        draw_dx12_dyn_blended(dyn_trans.additive_indices, pso_world_additive_.Get());
                    }
                }
            }

            // Pass 2.75: Oriented Bullet Impact Decals
            if (decal_vertex_count_ > 0u && decal_vb_[slot]) {
                const D3D12_VERTEX_BUFFER_VIEW decal_vbv{
                    decal_vb_[slot]->GetGPUVirtualAddress(),
                    static_cast<UINT>(decal_vertex_count_ * sizeof(WorldVertexData)),
                    static_cast<UINT>(sizeof(WorldVertexData))
                };
                BspRootConstants decal_pc = pc;
                decal_pc.params[0] = 1.0f;
                decal_pc.params[1] = (input.fullbright_mode ? 1.0f : 0.0f) + (input.flashlight_on ? 2.0f : 0.0f);
                decal_pc.params[3] = 1.0f;

                cmd->SetGraphicsRootSignature(world_root_sig_.Get());
                cmd->SetPipelineState(pso_world_alpha_.Get());
                cmd->IASetVertexBuffers(0u, 1u, &decal_vbv);
                cmd->SetGraphicsRoot32BitConstants(0u, 32u, &decal_pc, 0u);
                cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvDecal));
                cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(kSrvWhite));
                cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerClampLinear));
                cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerClampLinear));
                cmd->DrawInstanced(decal_vertex_count_, 1u, 0u, 0u);
                ++stats.draw_calls;
                stats.triangles += decal_vertex_count_ / 3u;
            }

            // Pass 3: Camera-Facing Billboard Sprites + Dynamic Sparks
            const bool has_static_sprites = !sprite_batches_.empty() && sprite_vb_ && sprite_vertex_count_ > 0u;
            const bool has_dyn_sprites = dyn_sprite_vertex_count_ > 0u && dyn_sprite_vb_[slot];
            if (has_static_sprites || has_dyn_sprites) {
                const Vec3 cam_right = math::normalize(math::cross(forward, {0.0f, 1.0f, 0.0f}));
                const Vec3 cam_up = math::normalize(math::cross(cam_right, forward));

                SpriteRootConstants spc{};
                std::memcpy(spc.view_proj, vp.m.data(), sizeof(spc.view_proj));
                spc.cam_right[0] = cam_right.x;
                spc.cam_right[1] = cam_right.y;
                spc.cam_right[2] = cam_right.z;
                spc.cam_up[0] = cam_up.x;
                spc.cam_up[1] = cam_up.y;
                spc.cam_up[2] = cam_up.z;

                cmd->SetGraphicsRootSignature(sprite_root_sig_.Get());
                cmd->SetGraphicsRoot32BitConstants(0u, 24u, &spc, 0u);
                cmd->SetGraphicsRootDescriptorTable(2u, get_sampler_gpu_handle(kSamplerClampLinear));

                if (has_static_sprites) {
                    const D3D12_VERTEX_BUFFER_VIEW sprite_vbv{
                        sprite_vb_->GetGPUVirtualAddress(),
                        static_cast<UINT>(sprite_vertex_count_ * sizeof(SpriteVertexData)),
                        static_cast<UINT>(sizeof(SpriteVertexData))
                    };
                    cmd->IASetVertexBuffers(0u, 1u, &sprite_vbv);
                    for (const auto& sb : sprite_batches_) {
                        if (sb.texture_index >= sprite_textures_.size()) {
                            continue;
                        }
                        cmd->SetPipelineState(
                            sb.additive ? pso_sprite_additive_.Get() : pso_sprite_alpha_.Get()
                        );
                        cmd->SetGraphicsRootDescriptorTable(
                            1u, get_srv_gpu_handle(kSrvSpriteTexBase + sb.texture_index)
                        );
                        cmd->DrawInstanced(sb.vertex_count, 1u, sb.first_vertex, 0u);
                        ++stats.draw_calls;
                        stats.triangles += sb.vertex_count / 3u;
                    }
                }

                if (has_dyn_sprites) {
                    const D3D12_VERTEX_BUFFER_VIEW dyn_sprite_vbv{
                        dyn_sprite_vb_[slot]->GetGPUVirtualAddress(),
                        static_cast<UINT>(dyn_sprite_vertex_count_ * sizeof(SpriteVertexData)),
                        static_cast<UINT>(sizeof(SpriteVertexData))
                    };
                    cmd->SetPipelineState(pso_sprite_additive_.Get());
                    cmd->IASetVertexBuffers(0u, 1u, &dyn_sprite_vbv);
                    cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvDynSpriteGlow));
                    cmd->DrawInstanced(dyn_sprite_vertex_count_, 1u, 0u, 0u);
                    ++stats.draw_calls;
                    stats.triangles += dyn_sprite_vertex_count_ / 3u;
                }
            }
        }

        // Pass 3.5: First-Person 3D Weapon Viewmodel (Dedicated Depth Buffer to Preserve World Depth)
        bool drew_viewmodel = false;
        if (has_world_ && input.draw_viewmodel && has_viewmodel_ && !vm_batches_.empty() && vm_vb_[slot] && vm_ib_) {
            drew_viewmodel = true;
            const D3D12_CPU_DESCRIPTOR_HANDLE vm_dsv =
                vm_depth_buffer_ ? get_dsv_handle(kDsvViewmodel) : dsv;
            cmd->OMSetRenderTargets(1u, &scene_rtv, FALSE, &vm_dsv);
            cmd->ClearDepthStencilView(vm_dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0u, 0u, nullptr);

            const f32 clamped_fov = std::clamp(input.viewmodel_fov_degrees, 30.0f, 120.0f);
            const f32 vm_fov_y = clamped_fov * math::kPi / 180.0f;
            const math::Mat4 vm_proj = perspective_dx12(vm_fov_y, aspect, 0.5f, 512.0f);
            const f32 sc = std::clamp(input.viewmodel_scale, 0.05f, 5.0f);
            math::Mat4 vm_scale_m{};
            vm_scale_m.at(0, 0) = sc;
            vm_scale_m.at(1, 1) = sc;
            vm_scale_m.at(2, 2) = sc;
            const math::Mat4 vm_rot = math::multiply(
                math::rotate_z(input.viewmodel_euler_radians.z),
                math::multiply(
                    math::rotate_y(input.viewmodel_euler_radians.y),
                    math::rotate_x(input.viewmodel_euler_radians.x + input.viewmodel_pitch_kick)
                )
            );
            const math::Mat4 vm_model = math::multiply(
                math::translate(input.viewmodel_offset),
                math::multiply(vm_rot, vm_scale_m)
            );
            const math::Mat4 vm_mvp = math::multiply(vm_proj, vm_model);

            BspRootConstants vmpc{};
            std::memcpy(vmpc.view_proj, vm_mvp.m.data(), sizeof(vmpc.view_proj));
            vmpc.params[0] = 1.0f;
            vmpc.params[1] = 0.0f;
            vmpc.params[2] = input.time_seconds;
            const f32 opaque_vm_w = input.muzzle_flash ? -1.0f : 0.0f;
            vmpc.params[3] = opaque_vm_w;
            std::memcpy(vmpc.lightstyles, input.lightstyles.data(), sizeof(vmpc.lightstyles));

            const D3D12_VERTEX_BUFFER_VIEW vm_vbv{
                vm_vb_[slot]->GetGPUVirtualAddress(),
                static_cast<UINT>(vm_cpu_vertices_.size() * sizeof(WorldVertexData)),
                static_cast<UINT>(sizeof(WorldVertexData))
            };
            const D3D12_INDEX_BUFFER_VIEW vm_ibv{
                vm_ib_->GetGPUVirtualAddress(),
                static_cast<UINT>(vm_index_count_ * sizeof(u32)),
                DXGI_FORMAT_R32_UINT
            };

            cmd->SetGraphicsRootSignature(world_root_sig_.Get());
            cmd->IASetVertexBuffers(0u, 1u, &vm_vbv);
            cmd->IASetIndexBuffer(&vm_ibv);
            cmd->SetGraphicsRootDescriptorTable(2u, get_srv_gpu_handle(kSrvWhite));
            cmd->SetGraphicsRootDescriptorTable(3u, get_sampler_gpu_handle(kSamplerWorldDiffuse));
            cmd->SetGraphicsRootDescriptorTable(4u, get_sampler_gpu_handle(kSamplerClampLinear));

            ID3D12PipelineState* bound_vm_pso = nullptr;
            f32 last_vm_w = 0.0f;
            bool vm_pc_pushed = false;
            for (const auto& vb : vm_batches_) {
                if (vb.texture_index >= vm_textures_.size() ||
                    vb.index_count == 0u ||
                    vb.first_index > vm_index_count_ ||
                    vb.index_count > vm_index_count_ - vb.first_index) {
                    continue;
                }
                ID3D12PipelineState* target_pso =
                    (vb.alpha_masked && pso_world_alphatest_nocull_)
                        ? pso_world_alphatest_nocull_.Get()
                        : pso_world_nocull_.Get();
                f32 target_w = opaque_vm_w;
                if (vb.blend_mode == 1u) {
                    target_pso = pso_world_alpha_.Get();
                    target_w = vb.alpha;
                } else if (vb.blend_mode == 2u) {
                    target_pso = pso_world_additive_.Get();
                    target_w = vb.alpha;
                }
                if (target_pso != bound_vm_pso) {
                    cmd->SetPipelineState(target_pso);
                    bound_vm_pso = target_pso;
                }
                if (!vm_pc_pushed || target_w != last_vm_w) {
                    vmpc.params[3] = target_w;
                    cmd->SetGraphicsRoot32BitConstants(0u, 32u, &vmpc, 0u);
                    last_vm_w = target_w;
                    vm_pc_pushed = true;
                }
                cmd->SetGraphicsRootDescriptorTable(
                    1u, get_srv_gpu_handle(kSrvVmTexBase + vb.texture_index)
                );
                cmd->DrawIndexedInstanced(vb.index_count, 1u, vb.first_index, 0, 0u);
                ++stats.draw_calls;
                stats.triangles += vb.index_count / 3u;
            }
        }

        // Pass 4: 2D Orthographic HUD & VGUI2 Overlay (Top-Left Origin -> DX12 NDC)
        if (use_dlss5) {
            const bool reset_hist = temporal_reset_pending_ || !has_prev_vp_;
            const math::Mat4 inv_cur_vp = invert_mat4(cur_vp);
            const math::Mat4 clip_to_prev = reset_hist ? make_identity_mat4() : math::multiply(prev_vp_, inv_cur_vp);
            const math::Mat4 prev_to_clip = reset_hist ? make_identity_mat4() : invert_mat4(clip_to_prev);

            // 1. World & Viewmodel Depth -> SRV, Mvec & Merged DLSS Depth -> RT
            D3D12_RESOURCE_BARRIER pre_mvec[4] = {
                make_transition_barrier(depth_buffer_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                make_transition_barrier(vm_depth_buffer_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                make_transition_barrier(mvec_buffer_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                        D3D12_RESOURCE_STATE_RENDER_TARGET),
                make_transition_barrier(dlss_depth_buffer_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                        D3D12_RESOURCE_STATE_RENDER_TARGET),
            };
            cmd->ResourceBarrier(4u, pre_mvec);

            const D3D12_CPU_DESCRIPTOR_HANDLE mvec_rtvs[2] = {
                get_rtv_handle(kRtvMvec),
                get_rtv_handle(kRtvDlssDepth),
            };
            cmd->OMSetRenderTargets(2u, mvec_rtvs, FALSE, nullptr);
            cmd->SetGraphicsRootSignature(mvec_root_sig_.Get());
            cmd->SetPipelineState(pso_mvec_.Get());
            MvecRootConstants mpc{};
            std::memcpy(mpc.clip_to_prev_clip, clip_to_prev.m.data(), sizeof(mpc.clip_to_prev_clip));
            mpc.inv_width = 1.0f / disp_w;
            mpc.inv_height = 1.0f / disp_h;
            mpc.has_viewmodel = drew_viewmodel ? 1.0f : 0.0f;
            cmd->SetGraphicsRoot32BitConstants(0u, 20u, &mpc, 0u);
            cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvSceneDepth));
            cmd->DrawInstanced(3u, 1u, 0u, 0u);

            // 2. Restore hardware DSVs -> DEPTH_WRITE and transition Mvec, DLSS Depth, SceneColor, UpliftOutput for Streamline
            D3D12_RESOURCE_BARRIER pre_sl[6] = {
                make_transition_barrier(depth_buffer_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                        D3D12_RESOURCE_STATE_DEPTH_WRITE),
                make_transition_barrier(vm_depth_buffer_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                        D3D12_RESOURCE_STATE_DEPTH_WRITE),
                make_transition_barrier(mvec_buffer_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                make_transition_barrier(dlss_depth_buffer_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                make_transition_barrier(scene_color_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                make_transition_barrier(scene_uplift_out_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
            };
            cmd->ResourceBarrier(6u, pre_sl);

            const bool sl_ok = false;
            dlss_nr_last_frame_active_ = sl_ok;

            // 3. Copy uplifted (or fallback raw scene) color to swapchain backbuffer
            if (sl_ok) {
                D3D12_RESOURCE_BARRIER to_copy[2] = {
                    make_transition_barrier(scene_uplift_out_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                            D3D12_RESOURCE_STATE_COPY_SOURCE),
                    make_transition_barrier(back_buffer, D3D12_RESOURCE_STATE_PRESENT,
                                            D3D12_RESOURCE_STATE_COPY_DEST),
                };
                cmd->ResourceBarrier(2u, to_copy);
                cmd->CopyResource(back_buffer, scene_uplift_out_.Get());
            } else {
                D3D12_RESOURCE_BARRIER to_copy[3] = {
                    make_transition_barrier(scene_uplift_out_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                            D3D12_RESOURCE_STATE_COPY_SOURCE),
                    make_transition_barrier(scene_color_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                            D3D12_RESOURCE_STATE_COPY_SOURCE),
                    make_transition_barrier(back_buffer, D3D12_RESOURCE_STATE_PRESENT,
                                            D3D12_RESOURCE_STATE_COPY_DEST),
                };
                cmd->ResourceBarrier(3u, to_copy);
                cmd->CopyResource(back_buffer, scene_color_.Get());
                const D3D12_RESOURCE_BARRIER restore_sc = make_transition_barrier(
                    scene_color_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
                );
                cmd->ResourceBarrier(1u, &restore_sc);
            }

            // 4. Restore backbuffer -> RT for crisp 2D HUD, plus scene_color_ for next frame
            D3D12_RESOURCE_BARRIER post_sl[2] = {
                make_transition_barrier(back_buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                        D3D12_RESOURCE_STATE_RENDER_TARGET),
                make_transition_barrier(scene_color_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                        D3D12_RESOURCE_STATE_RENDER_TARGET),
            };
            cmd->ResourceBarrier(2u, post_sl);

            // Re-bind descriptor heaps & state after Streamline evaluation
            cmd->SetDescriptorHeaps(2u, heaps);
            cmd->RSSetViewports(1u, &viewport);
            cmd->RSSetScissorRects(1u, &scissor);
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            cmd->OMSetRenderTargets(1u, &bb_rtv, FALSE, nullptr);

            prev_vp_ = cur_vp;
            has_prev_vp_ = true;
            temporal_reset_pending_ = false;
        } else if (has_world_) {
            prev_vp_ = cur_vp;
            has_prev_vp_ = true;
        }

        if (hud_vertex_count_ > 0u && hud_vb_[slot] && ui_texture_valid_[0]) {
            math::Mat4 ortho{};
            ortho.m.fill(0.0f);
            ortho.at(0, 0) = 2.0f / disp_w;
            ortho.at(1, 1) = -2.0f / disp_h;
            ortho.at(2, 2) = 1.0f;
            ortho.at(3, 0) = -1.0f;
            ortho.at(3, 1) = 1.0f;
            ortho.at(3, 3) = 1.0f;

            HudRootConstants hpc{};
            std::memcpy(hpc.ortho, ortho.m.data(), sizeof(hpc.ortho));

            const D3D12_VERTEX_BUFFER_VIEW hud_vbv{
                hud_vb_[slot]->GetGPUVirtualAddress(),
                static_cast<UINT>(hud_vertex_count_ * sizeof(HudVertexData)),
                static_cast<UINT>(sizeof(HudVertexData))
            };

            cmd->SetGraphicsRootSignature(hud_root_sig_.Get());
            cmd->IASetVertexBuffers(0u, 1u, &hud_vbv);
            cmd->SetGraphicsRoot32BitConstants(0u, 16u, &hpc, 0u);
            cmd->SetGraphicsRootDescriptorTable(2u, get_sampler_gpu_handle(kSamplerClampLinear));

            if (hud_batches_.empty()) {
                cmd->SetPipelineState(pso_hud_alpha_.Get());
                cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(kSrvUiTexBase));
                cmd->DrawInstanced(hud_vertex_count_, 1u, 0u, 0u);
                ++stats.draw_calls;
                stats.triangles += hud_vertex_count_ / 3u;
            } else {
                ID3D12PipelineState* bound_hud_pso = nullptr;
                u32 bound_srv = std::numeric_limits<u32>::max();
                for (const auto& batch : hud_batches_) {
                    if (batch.first_vertex >= hud_vertex_count_ || batch.vertex_count == 0u) {
                        continue;
                    }
                    const u32 count = std::min(batch.vertex_count, hud_vertex_count_ - batch.first_vertex);
                    if (count == 0u) {
                        continue;
                    }
                    ID3D12PipelineState* target_pso =
                        batch.additive ? pso_hud_additive_.Get() : pso_hud_alpha_.Get();
                    if (target_pso != bound_hud_pso) {
                        cmd->SetPipelineState(target_pso);
                        bound_hud_pso = target_pso;
                    }
                    const std::size_t raw_slot = static_cast<std::size_t>(batch.texture);
                    const u32 target_srv =
                        (raw_slot < kUiTextureSlotCount && ui_texture_valid_[raw_slot])
                            ? (kSrvUiTexBase + static_cast<u32>(raw_slot))
                            : kSrvUiTexBase;
                    if (target_srv != bound_srv) {
                        cmd->SetGraphicsRootDescriptorTable(1u, get_srv_gpu_handle(target_srv));
                        bound_srv = target_srv;
                    }
                    cmd->DrawInstanced(count, 1u, batch.first_vertex, 0u);
                    ++stats.draw_calls;
                    stats.triangles += count / 3u;
                }
            }
        }

        const D3D12_RESOURCE_BARRIER to_present = make_transition_barrier(
            back_buffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT
        );
        cmd->ResourceBarrier(1u, &to_present);

        if (FAILED(cmd->Close())) {
            return false;
        }

        ID3D12CommandList* lists[1] = {cmd};
        command_queue_->ExecuteCommandLists(1u, lists);

        const UINT64 signal_val = next_fence_value_++;
        command_queue_->Signal(fence_.Get(), signal_val);
        fence_values_[slot] = signal_val;

        BOOL fullscreen = FALSE;
        if (FAILED(swapchain_->GetFullscreenState(&fullscreen, nullptr))) {
            fullscreen = FALSE;
        }
        const UINT sync_interval = vsync_enabled_ ? 1u : 0u;
        const UINT present_flags = (!vsync_enabled_ && allow_tearing_ && fullscreen == FALSE)
            ? DXGI_PRESENT_ALLOW_TEARING
            : 0u;
        const HRESULT present_hr = swapchain_->Present(sync_interval, present_flags);
        if (present_hr == DXGI_ERROR_DEVICE_REMOVED || present_hr == DXGI_ERROR_DEVICE_RESET) {
            device_removed_ = true;
            swapchain_valid_ = false;
            core::log_warn("RHI/DX12", "DX12 device removed/reset during Present.");
            return false;
        }
        if (FAILED(present_hr) && present_hr != DXGI_STATUS_OCCLUDED) {
            core::log_warn("RHI/DX12", "Swapchain Present returned failure.");
            return false;
        }

        frame_index_ = swapchain_->GetCurrentBackBufferIndex();
        last_frame_stats_ = stats;
        return true;
    }

private:
    void shutdown() {
        wait_idle();
        // Release swapchain (which may be a Streamline proxy) BEFORE slShutdown / FreeLibrary.
        for (u32 i = 0u; i < kFrameCount; ++i) {
            back_buffers_[i].Reset();
        }
        swapchain_.Reset();
        unmap_buffer_array(world_vb_, world_vb_mapped_);
        unmap_buffer_array(world_ib_, world_ib_mapped_);
        unmap_buffer_array(hud_vb_, hud_vb_mapped_);
        unmap_buffer_array(vm_vb_, vm_vb_mapped_);
        unmap_buffer_array(dyn_ent_vb_, dyn_ent_vb_mapped_);
        unmap_buffer_array(dyn_sprite_vb_, dyn_sprite_vb_mapped_);
        unmap_buffer_array(decal_vb_, decal_vb_mapped_);
        if (fence_event_ != nullptr) {
            CloseHandle(fence_event_);
            fence_event_ = nullptr;
        }
    }

    static void unmap_buffer_array(
        std::array<ComPtr<ID3D12Resource>, kFrameCount>& buffers,
        std::array<void*, kFrameCount>& mapped
    ) noexcept {
        for (u32 i = 0u; i < kFrameCount; ++i) {
            if (buffers[i] && mapped[i] != nullptr) {
                buffers[i]->Unmap(0u, nullptr);
            }
            mapped[i] = nullptr;
            buffers[i].Reset();
        }
    }

    void wait_for_fence_value(UINT64 target_value) {
        if (target_value == 0u || !fence_ || fence_event_ == nullptr) {
            return;
        }
        if (fence_->GetCompletedValue() < target_value) {
            if (SUCCEEDED(fence_->SetEventOnCompletion(target_value, fence_event_))) {
                WaitForSingleObject(fence_event_, INFINITE);
            }
        }
    }

    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE get_rtv_handle(u32 index) const noexcept {
        D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(rtv_descriptor_size_);
        return h;
    }

    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE get_dsv_handle(u32 index) const noexcept {
        D3D12_CPU_DESCRIPTOR_HANDLE h = dsv_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(dsv_descriptor_size_);
        return h;
    }

    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE get_srv_cpu_handle(u32 index) const noexcept {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(srv_descriptor_size_);
        return h;
    }

    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE get_srv_gpu_handle(u32 index) const noexcept {
        D3D12_GPU_DESCRIPTOR_HANDLE h = srv_heap_->GetGPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<UINT64>(index) * static_cast<UINT64>(srv_descriptor_size_);
        return h;
    }

    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE get_sampler_cpu_handle(u32 index) const noexcept {
        D3D12_CPU_DESCRIPTOR_HANDLE h = sampler_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(sampler_descriptor_size_);
        return h;
    }

    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE get_sampler_gpu_handle(u32 index) const noexcept {
        D3D12_GPU_DESCRIPTOR_HANDLE h = sampler_heap_->GetGPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<UINT64>(index) * static_cast<UINT64>(sampler_descriptor_size_);
        return h;
    }

    [[nodiscard]] bool create_descriptor_heaps() {
        D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
        rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtv_desc.NumDescriptors = kRtvHeapCapacity;
        rtv_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (FAILED(device_->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv_heap_)))) {
            return false;
        }
        rtv_descriptor_size_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

        D3D12_DESCRIPTOR_HEAP_DESC dsv_desc{};
        dsv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        dsv_desc.NumDescriptors = kDsvHeapCapacity;
        dsv_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (FAILED(device_->CreateDescriptorHeap(&dsv_desc, IID_PPV_ARGS(&dsv_heap_)))) {
            return false;
        }
        dsv_descriptor_size_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

        D3D12_DESCRIPTOR_HEAP_DESC srv_desc{};
        srv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        srv_desc.NumDescriptors = kSrvHeapCapacity;
        srv_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(device_->CreateDescriptorHeap(&srv_desc, IID_PPV_ARGS(&srv_heap_)))) {
            return false;
        }
        srv_descriptor_size_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        D3D12_DESCRIPTOR_HEAP_DESC samp_desc{};
        samp_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
        samp_desc.NumDescriptors = kSamplerHeapCapacity;
        samp_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(device_->CreateDescriptorHeap(&samp_desc, IID_PPV_ARGS(&sampler_heap_)))) {
            return false;
        }
        sampler_descriptor_size_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        return true;
    }

    void update_samplers() {
        // Slot 0: World diffuse sampler (wrap, dynamic linear/nearest + anisotropy)
        D3D12_SAMPLER_DESC world_sd{};
        if (!texture_filter_linear_) {
            world_sd.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
            world_sd.MaxAnisotropy = 1u;
        } else if (texture_anisotropy_ > 1.0f) {
            world_sd.Filter = D3D12_FILTER_ANISOTROPIC;
            world_sd.MaxAnisotropy = static_cast<UINT>(std::clamp(texture_anisotropy_, 1.0f, 16.0f));
        } else {
            world_sd.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            world_sd.MaxAnisotropy = 1u;
        }
        world_sd.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        world_sd.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        world_sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        world_sd.MipLODBias = 0.0f;
        world_sd.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        world_sd.MinLOD = 0.0f;
        world_sd.MaxLOD = D3D12_FLOAT32_MAX;
        device_->CreateSampler(&world_sd, get_sampler_cpu_handle(kSamplerWorldDiffuse));

        // Slot 1: Clamp-to-edge linear sampler (skybox, sprites, decals, UI)
        D3D12_SAMPLER_DESC clamp_sd{};
        clamp_sd.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        clamp_sd.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        clamp_sd.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        clamp_sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        clamp_sd.MipLODBias = 0.0f;
        clamp_sd.MaxAnisotropy = 1u;
        clamp_sd.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        clamp_sd.MinLOD = 0.0f;
        clamp_sd.MaxLOD = D3D12_FLOAT32_MAX;
        device_->CreateSampler(&clamp_sd, get_sampler_cpu_handle(kSamplerClampLinear));

        // Slot 2: Dedicated mip-0 clamp bilinear sampler for BSP lightmaps (#33)
        D3D12_SAMPLER_DESC lm_sd{};
        lm_sd.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        lm_sd.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        lm_sd.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        lm_sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        lm_sd.MipLODBias = 0.0f;
        lm_sd.MaxAnisotropy = 1u;
        lm_sd.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        lm_sd.MinLOD = 0.0f;
        lm_sd.MaxLOD = 0.0f;
        device_->CreateSampler(&lm_sd, get_sampler_cpu_handle(kSamplerLightmap));
    }

    [[nodiscard]] bool create_swapchain_and_targets() {
        DXGI_SWAP_CHAIN_DESC1 sc_desc{};
        sc_desc.Width = extent_.width;
        sc_desc.Height = extent_.height;
        sc_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sc_desc.Stereo = FALSE;
        sc_desc.SampleDesc.Count = 1u;
        sc_desc.SampleDesc.Quality = 0u;
        sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sc_desc.BufferCount = kFrameCount;
        sc_desc.Scaling = DXGI_SCALING_STRETCH;
        sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sc_desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
        sc_desc.Flags = allow_tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;

        ComPtr<IDXGISwapChain1> sc1;
        if (FAILED(factory_->CreateSwapChainForHwnd(
                command_queue_.Get(), hwnd_, &sc_desc, nullptr, nullptr, &sc1))) {
            return false;
        }
        factory_->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
        if (FAILED(sc1.As(&swapchain_))) {
            return false;
        }
        frame_index_ = swapchain_->GetCurrentBackBufferIndex();
        swapchain_valid_ = create_render_target_views();
        depth_valid_ = create_depth_buffer();
        return swapchain_valid_ && depth_valid_ && create_neural_render_targets();
    }

    [[nodiscard]] bool create_render_target_views() {
        for (u32 i = 0u; i < kFrameCount; ++i) {
            if (FAILED(swapchain_->GetBuffer(i, IID_PPV_ARGS(&back_buffers_[i])))) {
                return false;
            }
            device_->CreateRenderTargetView(back_buffers_[i].Get(), nullptr, get_rtv_handle(i));
        }
        return true;
    }

    [[nodiscard]] bool create_depth_buffer() {
        const D3D12_HEAP_PROPERTIES hp = make_heap_props(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC dd{};
        dd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        dd.Alignment = 0u;
        dd.Width = extent_.width;
        dd.Height = extent_.height;
        dd.DepthOrArraySize = 1u;
        dd.MipLevels = 1u;
        dd.Format = DXGI_FORMAT_R32_TYPELESS;
        dd.SampleDesc.Count = 1u;
        dd.SampleDesc.Quality = 0u;
        dd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        dd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

        D3D12_CLEAR_VALUE clear_val{};
        clear_val.Format = DXGI_FORMAT_D32_FLOAT;
        clear_val.DepthStencil.Depth = 1.0f;
        clear_val.DepthStencil.Stencil = 0u;

        if (FAILED(device_->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &dd,
                D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear_val,
                IID_PPV_ARGS(&depth_buffer_)))) {
            return false;
        }

        D3D12_DEPTH_STENCIL_VIEW_DESC dsv_desc{};
        dsv_desc.Format = DXGI_FORMAT_D32_FLOAT;
        dsv_desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        dsv_desc.Flags = D3D12_DSV_FLAG_NONE;
        device_->CreateDepthStencilView(
            depth_buffer_.Get(), &dsv_desc, get_dsv_handle(kDsvWorld)
        );

        D3D12_SHADER_RESOURCE_VIEW_DESC depth_srv{};
        depth_srv.Format = DXGI_FORMAT_R32_FLOAT;
        depth_srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        depth_srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        depth_srv.Texture2D.MipLevels = 1u;
        device_->CreateShaderResourceView(
            depth_buffer_.Get(), &depth_srv, get_srv_cpu_handle(kSrvSceneDepth)
        );

        if constexpr (kUseDlss5) {
            // Dedicated viewmodel depth buffer so Pass 3.5 never clears world depth needed by DLSS 5.
            if (FAILED(device_->CreateCommittedResource(
                    &hp, D3D12_HEAP_FLAG_NONE, &dd,
                    D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear_val,
                    IID_PPV_ARGS(&vm_depth_buffer_)))) {
                return false;
            }
            device_->CreateDepthStencilView(
                vm_depth_buffer_.Get(), &dsv_desc, get_dsv_handle(kDsvViewmodel)
            );
            device_->CreateShaderResourceView(
                vm_depth_buffer_.Get(), &depth_srv, get_srv_cpu_handle(kSrvVmDepth)
            );
        }
        return true;
    }

    [[nodiscard]] bool create_neural_render_targets() {
        if constexpr (!kUseDlss5) {
            return true;
        }
        const D3D12_HEAP_PROPERTIES hp = make_heap_props(D3D12_HEAP_TYPE_DEFAULT);

        // 1. Pre-UI Scene Color (R8G8B8A8_UNORM, RTV + UAV)
        D3D12_RESOURCE_DESC sc_desc{};
        sc_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        sc_desc.Width = extent_.width;
        sc_desc.Height = extent_.height;
        sc_desc.DepthOrArraySize = 1u;
        sc_desc.MipLevels = 1u;
        sc_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sc_desc.SampleDesc.Count = 1u;
        sc_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        sc_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

        if (FAILED(device_->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &sc_desc,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                IID_PPV_ARGS(&scene_color_)))) {
            return false;
        }
        device_->CreateRenderTargetView(scene_color_.Get(), nullptr, get_rtv_handle(kRtvSceneColor));

        // 2. DLSS 5 Neural Uplift Output (R8G8B8A8_UNORM, UAV + RTV)
        if (FAILED(device_->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &sc_desc,
                D3D12_RESOURCE_STATE_COPY_SOURCE, nullptr,
                IID_PPV_ARGS(&scene_uplift_out_)))) {
            return false;
        }

        // 3. Per-Pixel Motion Vectors (R16G16_FLOAT, RTV)
        D3D12_RESOURCE_DESC mv_desc = sc_desc;
        mv_desc.Format = DXGI_FORMAT_R16G16_FLOAT;
        mv_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(device_->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &mv_desc,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr,
                IID_PPV_ARGS(&mvec_buffer_)))) {
            return false;
        }
        device_->CreateRenderTargetView(mvec_buffer_.Get(), nullptr, get_rtv_handle(kRtvMvec));

        // 4. Merged World+Viewmodel Depth for DLSS 5 (typed R32_FLOAT, RTV)
        D3D12_RESOURCE_DESC dd_desc = sc_desc;
        dd_desc.Format = DXGI_FORMAT_R32_FLOAT;
        dd_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(device_->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &dd_desc,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr,
                IID_PPV_ARGS(&dlss_depth_buffer_)))) {
            return false;
        }
        device_->CreateRenderTargetView(dlss_depth_buffer_.Get(), nullptr, get_rtv_handle(kRtvDlssDepth));
        return true;
    }

    [[nodiscard]] bool compile_hlsl(
        const char* source,
        const char* entry_point,
        const char* target,
        ComPtr<ID3DBlob>& out_blob
    ) {
        const UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
        ComPtr<ID3DBlob> err_blob;
        const HRESULT hr = D3DCompile(
            source,
            std::strlen(source),
            nullptr,
            nullptr,
            nullptr,
            entry_point,
            target,
            flags,
            0u,
            &out_blob,
            &err_blob
        );
        if (FAILED(hr)) {
            if (err_blob && err_blob->GetBufferPointer() != nullptr) {
                const std::string msg(
                    static_cast<const char*>(err_blob->GetBufferPointer()),
                    err_blob->GetBufferSize()
                );
                core::log_error("RHI/DX12", "HLSL compile error (" + std::string(entry_point) + "): " + msg);
            }
            return false;
        }
        return true;
    }

    [[nodiscard]] bool create_root_signature_common(
        u32 num_32bit_constants,
        bool dual_srv_and_sampler,
        ComPtr<ID3D12RootSignature>& out_sig
    ) {
        D3D12_DESCRIPTOR_RANGE srv0_range{};
        srv0_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srv0_range.NumDescriptors = 1u;
        srv0_range.BaseShaderRegister = 0u;
        srv0_range.RegisterSpace = 0u;
        srv0_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_DESCRIPTOR_RANGE srv1_range{};
        srv1_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srv1_range.NumDescriptors = 1u;
        srv1_range.BaseShaderRegister = 1u;
        srv1_range.RegisterSpace = 0u;
        srv1_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_DESCRIPTOR_RANGE samp0_range{};
        samp0_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        samp0_range.NumDescriptors = 1u;
        samp0_range.BaseShaderRegister = 0u;
        samp0_range.RegisterSpace = 0u;
        samp0_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_DESCRIPTOR_RANGE samp1_range{};
        samp1_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        samp1_range.NumDescriptors = 1u;
        samp1_range.BaseShaderRegister = 1u;
        samp1_range.RegisterSpace = 0u;
        samp1_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        std::array<D3D12_ROOT_PARAMETER, 5> params{};
        UINT param_count = 0u;

        // Param 0: Root Constants (b0)
        params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[param_count].Constants.ShaderRegister = 0u;
        params[param_count].Constants.RegisterSpace = 0u;
        params[param_count].Constants.Num32BitValues = num_32bit_constants;
        params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        ++param_count;

        // Param 1: SRV t0
        params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
        params[param_count].DescriptorTable.pDescriptorRanges = &srv0_range;
        params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        ++param_count;

        if (dual_srv_and_sampler) {
            // Param 2: SRV t1
            params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
            params[param_count].DescriptorTable.pDescriptorRanges = &srv1_range;
            params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            ++param_count;

            // Param 3: Sampler s0
            params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
            params[param_count].DescriptorTable.pDescriptorRanges = &samp0_range;
            params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            ++param_count;

            // Param 4: Sampler s1
            params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
            params[param_count].DescriptorTable.pDescriptorRanges = &samp1_range;
            params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            ++param_count;
        } else {
            // Param 2: Sampler s0
            params[param_count].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[param_count].DescriptorTable.NumDescriptorRanges = 1u;
            params[param_count].DescriptorTable.pDescriptorRanges = &samp0_range;
            params[param_count].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            ++param_count;
        }

        D3D12_ROOT_SIGNATURE_DESC rsd{};
        rsd.NumParameters = param_count;
        rsd.pParameters = params.data();
        rsd.NumStaticSamplers = 0u;
        rsd.pStaticSamplers = nullptr;
        rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> sig_blob;
        ComPtr<ID3DBlob> err_blob;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig_blob, &err_blob))) {
            return false;
        }
        return SUCCEEDED(device_->CreateRootSignature(
            0u, sig_blob->GetBufferPointer(), sig_blob->GetBufferSize(), IID_PPV_ARGS(&out_sig)
        ));
    }

    [[nodiscard]] bool create_pipelines() {
        // Root Signatures
        if (!create_root_signature_common(32u, true, world_root_sig_) ||
            !create_root_signature_common(16u, false, skybox_root_sig_) ||
            !create_root_signature_common(24u, false, sprite_root_sig_) ||
            !create_root_signature_common(16u, false, hud_root_sig_)) {
            return false;
        }

        // Compile embedded HLSL shaders
        ComPtr<ID3DBlob> world_vs, world_ps_opaque, world_ps_alphatest, world_ps_trans;
        ComPtr<ID3DBlob> sky_vs, sky_ps;
        ComPtr<ID3DBlob> sprite_vs, sprite_ps;
        ComPtr<ID3DBlob> hud_vs, hud_ps;

        if (!compile_hlsl(kWorldHlslSource, "vs_main", "vs_5_0", world_vs) ||
            !compile_hlsl(kWorldHlslSource, "ps_opaque", "ps_5_0", world_ps_opaque) ||
            !compile_hlsl(kWorldHlslSource, "ps_alphatest", "ps_5_0", world_ps_alphatest) ||
            !compile_hlsl(kWorldHlslSource, "ps_translucent", "ps_5_0", world_ps_trans) ||
            !compile_hlsl(kSkyboxHlslSource, "vs_main", "vs_5_0", sky_vs) ||
            !compile_hlsl(kSkyboxHlslSource, "ps_main", "ps_5_0", sky_ps) ||
            !compile_hlsl(kSpriteHlslSource, "vs_main", "vs_5_0", sprite_vs) ||
            !compile_hlsl(kSpriteHlslSource, "ps_main", "ps_5_0", sprite_ps) ||
            !compile_hlsl(kHudHlslSource, "vs_main", "vs_5_0", hud_vs) ||
            !compile_hlsl(kHudHlslSource, "ps_main", "ps_5_0", hud_ps)) {
            return false;
        }

        // 1. World BSP PSOs (opaque, nocull, alpha, additive)
        const std::array<D3D12_INPUT_ELEMENT_DESC, 5> world_layout = {{
            {"POSITION", 0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, static_cast<UINT>(offsetof(WorldVertexData, pos)),    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"NORMAL",   0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, static_cast<UINT>(offsetof(WorldVertexData, normal)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"TEXCOORD", 0u, DXGI_FORMAT_R32G32_FLOAT,    0u, static_cast<UINT>(offsetof(WorldVertexData, uv)),     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"TEXCOORD", 1u, DXGI_FORMAT_R32G32_FLOAT,    0u, static_cast<UINT>(offsetof(WorldVertexData, lm_uv)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"TEXCOORD", 2u, DXGI_FORMAT_R32_FLOAT,       0u, static_cast<UINT>(offsetof(WorldVertexData, flags)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
        }};

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = world_root_sig_.Get();
        pso.VS = {world_vs->GetBufferPointer(), world_vs->GetBufferSize()};
        pso.PS = {world_ps_opaque->GetBufferPointer(), world_ps_opaque->GetBufferSize()};
        pso.BlendState = make_blend_desc(0u);
        pso.SampleMask = std::numeric_limits<UINT>::max();
        pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_BACK);
        pso.DepthStencilState = make_depth_desc(true, true, D3D12_COMPARISON_FUNC_LESS);
        pso.InputLayout = {world_layout.data(), static_cast<UINT>(world_layout.size())};
        pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets = 1u;
        pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pso.SampleDesc.Count = 1u;

        if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_opaque_)))) {
            return false;
        }

        pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
        if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_nocull_)))) {
            return false;
        }

        pso.PS = {world_ps_alphatest->GetBufferPointer(), world_ps_alphatest->GetBufferSize()};
        pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_BACK);
        if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_alphatest_)))) {
            return false;
        }
        pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
        if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_alphatest_nocull_)))) {
            return false;
        }

        pso.PS = {world_ps_trans->GetBufferPointer(), world_ps_trans->GetBufferSize()};
        pso.DepthStencilState = make_depth_desc(true, false, D3D12_COMPARISON_FUNC_LESS);
        pso.BlendState = make_blend_desc(1u);
        if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_alpha_)))) {
            return false;
        }

        pso.BlendState = make_blend_desc(2u);
        if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_world_additive_)))) {
            return false;
        }

        // 2. Skybox PSO
        const std::array<D3D12_INPUT_ELEMENT_DESC, 2> sky_layout = {{
            {"POSITION", 0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, static_cast<UINT>(offsetof(SkyboxVertex, pos)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"TEXCOORD", 0u, DXGI_FORMAT_R32G32_FLOAT,    0u, static_cast<UINT>(offsetof(SkyboxVertex, uv)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
        }};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC sky_pso{};
        sky_pso.pRootSignature = skybox_root_sig_.Get();
        sky_pso.VS = {sky_vs->GetBufferPointer(), sky_vs->GetBufferSize()};
        sky_pso.PS = {sky_ps->GetBufferPointer(), sky_ps->GetBufferSize()};
        sky_pso.BlendState = make_blend_desc(0u);
        sky_pso.SampleMask = std::numeric_limits<UINT>::max();
        sky_pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
        sky_pso.DepthStencilState = make_depth_desc(true, false, D3D12_COMPARISON_FUNC_LESS_EQUAL);
        sky_pso.InputLayout = {sky_layout.data(), static_cast<UINT>(sky_layout.size())};
        sky_pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        sky_pso.NumRenderTargets = 1u;
        sky_pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        sky_pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        sky_pso.SampleDesc.Count = 1u;

        if (FAILED(device_->CreateGraphicsPipelineState(&sky_pso, IID_PPV_ARGS(&pso_skybox_)))) {
            return false;
        }

        // 3. Billboard Sprite PSOs (alpha & additive)
        const std::array<D3D12_INPUT_ELEMENT_DESC, 4> sprite_layout = {{
            {"TEXCOORD", 0u, DXGI_FORMAT_R32G32B32_FLOAT,    0u, static_cast<UINT>(offsetof(SpriteVertexData, center)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"TEXCOORD", 1u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(SpriteVertexData, corner)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"TEXCOORD", 2u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(SpriteVertexData, uv)),     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"COLOR",    0u, DXGI_FORMAT_R32G32B32A32_FLOAT, 0u, static_cast<UINT>(offsetof(SpriteVertexData, color)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
        }};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC sp_pso{};
        sp_pso.pRootSignature = sprite_root_sig_.Get();
        sp_pso.VS = {sprite_vs->GetBufferPointer(), sprite_vs->GetBufferSize()};
        sp_pso.PS = {sprite_ps->GetBufferPointer(), sprite_ps->GetBufferSize()};
        sp_pso.BlendState = make_blend_desc(1u);
        sp_pso.SampleMask = std::numeric_limits<UINT>::max();
        sp_pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
        sp_pso.DepthStencilState = make_depth_desc(true, false, D3D12_COMPARISON_FUNC_LESS);
        sp_pso.InputLayout = {sprite_layout.data(), static_cast<UINT>(sprite_layout.size())};
        sp_pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        sp_pso.NumRenderTargets = 1u;
        sp_pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        sp_pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        sp_pso.SampleDesc.Count = 1u;

        if (FAILED(device_->CreateGraphicsPipelineState(&sp_pso, IID_PPV_ARGS(&pso_sprite_alpha_)))) {
            return false;
        }
        sp_pso.BlendState = make_blend_desc(2u);
        if (FAILED(device_->CreateGraphicsPipelineState(&sp_pso, IID_PPV_ARGS(&pso_sprite_additive_)))) {
            return false;
        }

        // 4. 2D HUD / VGUI2 PSOs (alpha & additive)
        const std::array<D3D12_INPUT_ELEMENT_DESC, 3> hud_layout = {{
            {"POSITION", 0u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(HudVertexData, pos)),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"TEXCOORD", 0u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(HudVertexData, uv)),    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
            {"COLOR",    0u, DXGI_FORMAT_R32G32B32A32_FLOAT, 0u, static_cast<UINT>(offsetof(HudVertexData, color)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
        }};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC hud_pso{};
        hud_pso.pRootSignature = hud_root_sig_.Get();
        hud_pso.VS = {hud_vs->GetBufferPointer(), hud_vs->GetBufferSize()};
        hud_pso.PS = {hud_ps->GetBufferPointer(), hud_ps->GetBufferSize()};
        hud_pso.BlendState = make_blend_desc(1u);
        hud_pso.SampleMask = std::numeric_limits<UINT>::max();
        hud_pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
        hud_pso.DepthStencilState = make_depth_desc(false, false, D3D12_COMPARISON_FUNC_ALWAYS);
        hud_pso.InputLayout = {hud_layout.data(), static_cast<UINT>(hud_layout.size())};
        hud_pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        hud_pso.NumRenderTargets = 1u;
        hud_pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        hud_pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        hud_pso.SampleDesc.Count = 1u;

        if (FAILED(device_->CreateGraphicsPipelineState(&hud_pso, IID_PPV_ARGS(&pso_hud_alpha_)))) {
            return false;
        }
        hud_pso.BlendState = make_blend_desc(2u);
        if (FAILED(device_->CreateGraphicsPipelineState(&hud_pso, IID_PPV_ARGS(&pso_hud_additive_)))) {
            return false;
        }

        // Motion Vector + Merged Depth Fullscreen Pass (for DLSS 5 / Streamline)
        if constexpr (kUseDlss5) {
            D3D12_DESCRIPTOR_RANGE depth_range{};
            depth_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            depth_range.NumDescriptors = 2u; // t0 = world depth, t1 = viewmodel depth
            depth_range.BaseShaderRegister = 0u;
            depth_range.RegisterSpace = 0u;
            depth_range.OffsetInDescriptorsFromTableStart = 0u;

            D3D12_ROOT_PARAMETER mvec_params[2]{};
            mvec_params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            mvec_params[0].Constants.ShaderRegister = 0u;
            mvec_params[0].Constants.RegisterSpace = 0u;
            mvec_params[0].Constants.Num32BitValues = 20u;
            mvec_params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

            mvec_params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            mvec_params[1].DescriptorTable.NumDescriptorRanges = 1u;
            mvec_params[1].DescriptorTable.pDescriptorRanges = &depth_range;
            mvec_params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

            D3D12_ROOT_SIGNATURE_DESC mvec_rs{};
            mvec_rs.NumParameters = 2u;
            mvec_rs.pParameters = mvec_params;
            mvec_rs.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
            ComPtr<ID3DBlob> mvec_sig_blob;
            ComPtr<ID3DBlob> mvec_sig_err;
            if (FAILED(D3D12SerializeRootSignature(&mvec_rs, D3D_ROOT_SIGNATURE_VERSION_1, &mvec_sig_blob, &mvec_sig_err)) ||
                FAILED(device_->CreateRootSignature(0u, mvec_sig_blob->GetBufferPointer(), mvec_sig_blob->GetBufferSize(), IID_PPV_ARGS(&mvec_root_sig_)))) {
                return false;
            }

            ComPtr<ID3DBlob> mvec_vs;
            ComPtr<ID3DBlob> mvec_ps;
            if (!compile_hlsl(kMvecHlslSource, "VSMain", "vs_5_0", mvec_vs) ||
                !compile_hlsl(kMvecHlslSource, "PSMain", "ps_5_0", mvec_ps)) {
                return false;
            }

            D3D12_GRAPHICS_PIPELINE_STATE_DESC mvec_pso{};
            mvec_pso.pRootSignature = mvec_root_sig_.Get();
            mvec_pso.VS = {mvec_vs->GetBufferPointer(), mvec_vs->GetBufferSize()};
            mvec_pso.PS = {mvec_ps->GetBufferPointer(), mvec_ps->GetBufferSize()};
            mvec_pso.BlendState = make_blend_desc(0u);
            mvec_pso.SampleMask = UINT_MAX;
            mvec_pso.RasterizerState = make_rasterizer_desc(D3D12_CULL_MODE_NONE);
            mvec_pso.DepthStencilState = make_depth_desc(false, false, D3D12_COMPARISON_FUNC_ALWAYS);
            mvec_pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            mvec_pso.NumRenderTargets = 2u;
            mvec_pso.RTVFormats[0] = DXGI_FORMAT_R16G16_FLOAT;
            mvec_pso.RTVFormats[1] = DXGI_FORMAT_R32_FLOAT;
            mvec_pso.DSVFormat = DXGI_FORMAT_UNKNOWN;
            mvec_pso.SampleDesc.Count = 1u;
            if (FAILED(device_->CreateGraphicsPipelineState(&mvec_pso, IID_PPV_ARGS(&pso_mvec_)))) {
                return false;
            }
        }

        return true;
    }

    [[nodiscard]] bool create_static_resources() {
        // 1. 1x1 white texture
        const std::array<u8, 4> white = {255u, 255u, 255u, 255u};
        if (!upload_rgba8_texture(WorldTextureData{1u, 1u, white}, kSrvWhite, white_tex_)) {
            return false;
        }

        // 2. 32x32 procedural radial glow texture for dynamic impact sparks
        {
            constexpr u32 kSz = 32u;
            std::vector<u8> rgba(kSz * kSz * 4u, 0u);
            for (u32 y = 0u; y < kSz; ++y) {
                for (u32 x = 0u; x < kSz; ++x) {
                    const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                    const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                    const f32 r = std::sqrt(nx * nx + ny * ny);
                    const f32 falloff = std::pow(std::clamp(1.0f - r, 0.0f, 1.0f), 1.8f);
                    const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
                    rgba[o + 0] = 255u;
                    rgba[o + 1] = 255u;
                    rgba[o + 2] = 255u;
                    rgba[o + 3] = static_cast<u8>(std::clamp(falloff * 255.0f, 0.0f, 255.0f));
                }
            }
            if (!upload_rgba8_texture(WorldTextureData{kSz, kSz, rgba}, kSrvDynSpriteGlow, dyn_sprite_glow_tex_)) {
                return false;
            }
        }

        // 3. 32x32 procedural charred bullet-hole decal texture
        {
            constexpr u32 kSz = 32u;
            std::vector<u8> rgba(kSz * kSz * 4u, 0u);
            for (u32 y = 0u; y < kSz; ++y) {
                for (u32 x = 0u; x < kSz; ++x) {
                    const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                    const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                    const f32 r = std::sqrt(nx * nx + ny * ny);
                    const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
                    if (r < 0.35f) {
                        rgba[o + 0] = 14u;
                        rgba[o + 1] = 12u;
                        rgba[o + 2] = 10u;
                        rgba[o + 3] = 240u;
                    } else if (r < 0.85f) {
                        const f32 t = (r - 0.35f) / 0.50f;
                        const f32 shade = 24.0f + 40.0f * t;
                        const f32 alpha = (1.0f - t) * (1.0f - t) * 210.0f;
                        rgba[o + 0] = static_cast<u8>(shade);
                        rgba[o + 1] = static_cast<u8>(shade * 0.92f);
                        rgba[o + 2] = static_cast<u8>(shade * 0.85f);
                        rgba[o + 3] = static_cast<u8>(std::clamp(alpha, 0.0f, 255.0f));
                    }
                }
            }
            if (!upload_rgba8_texture(WorldTextureData{kSz, kSz, rgba}, kSrvDecal, decal_tex_)) {
                return false;
            }
        }

        // 4. 64x16 procedural HEV fallback texture for dynamic entities
        {
            std::vector<u8> skin(64u * 16u * 4u, 255u);
            for (u32 y = 0u; y < 16u; ++y) {
                for (u32 x = 0u; x < 64u; ++x) {
                    u8 r = 224u;
                    u8 g = 122u;
                    u8 b = 20u;
                    if (x >= 16u && x < 32u) {
                        r = 42u; g = 46u; b = 54u;
                    } else if (x >= 32u && x < 48u) {
                        r = 64u; g = 210u; b = 235u;
                    } else if (x >= 48u) {
                        r = 136u; g = 144u; b = 156u;
                    }
                    const std::size_t idx = (static_cast<std::size_t>(y) * 64u + x) * 4u;
                    skin[idx + 0] = r;
                    skin[idx + 1] = g;
                    skin[idx + 2] = b;
                    skin[idx + 3] = 255u;
                }
            }
            if (!upload_rgba8_texture(WorldTextureData{64u, 16u, skin}, kSrvHevFallback, hev_fallback_tex_)) {
                return false;
            }
        }

        // 5. Skybox 36-vertex unit cube buffer
        const auto sky_verts = build_skybox_vertices();
        const UINT64 sky_bytes = static_cast<UINT64>(sky_verts.size() * sizeof(SkyboxVertex));
        void* mapped = nullptr;
        if (!create_upload_buffer(sky_bytes, skybox_vb_, &mapped)) {
            return false;
        }
        std::memcpy(mapped, sky_verts.data(), static_cast<std::size_t>(sky_bytes));
        skybox_vb_->Unmap(0u, nullptr);
        return true;
    }

    [[nodiscard]] bool create_upload_buffer(
        UINT64 byte_size,
        ComPtr<ID3D12Resource>& out_res,
        void** out_mapped
    ) {
        const D3D12_HEAP_PROPERTIES hp = make_heap_props(D3D12_HEAP_TYPE_UPLOAD);
        const D3D12_RESOURCE_DESC bd = make_buffer_desc(std::max<UINT64>(byte_size, 256u));
        if (FAILED(device_->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&out_res)))) {
            return false;
        }
        if (out_mapped != nullptr) {
            const D3D12_RANGE read_range{0u, 0u};
            if (FAILED(out_res->Map(0u, &read_range, out_mapped))) {
                out_res.Reset();
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool ensure_upload_buffer_array(
        std::array<ComPtr<ID3D12Resource>, kFrameCount>& buffers,
        std::array<void*, kFrameCount>& mapped,
        std::size_t& capacity,
        std::size_t required_elements,
        std::size_t element_stride
    ) {
        if (required_elements <= capacity && buffers[0]) {
            return true;
        }
        unmap_buffer_array(buffers, mapped);
        capacity = 0u;
        const std::size_t alloc_count = std::max<std::size_t>(required_elements, 1u);
        const UINT64 byte_size = static_cast<UINT64>(alloc_count * element_stride);
        for (u32 i = 0u; i < kFrameCount; ++i) {
            if (!create_upload_buffer(byte_size, buffers[i], &mapped[i])) {
                unmap_buffer_array(buffers, mapped);
                return false;
            }
        }
        capacity = alloc_count;
        return true;
    }

    static void generate_rgba8_mip_level(
        const u8* prev_pixels,
        u32 prev_w,
        u32 prev_h,
        std::vector<u8>& out_pixels,
        u32& out_w,
        u32& out_h
    ) {
        out_w = std::max<u32>(prev_w >> 1u, 1u);
        out_h = std::max<u32>(prev_h >> 1u, 1u);
        out_pixels.resize(static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h) * 4u);
        for (u32 y = 0u; y < out_h; ++y) {
            const u32 sy0 = std::min(y * 2u, prev_h - 1u);
            const u32 sy1 = std::min(y * 2u + 1u, prev_h - 1u);
            for (u32 x = 0u; x < out_w; ++x) {
                const u32 sx0 = std::min(x * 2u, prev_w - 1u);
                const u32 sx1 = std::min(x * 2u + 1u, prev_w - 1u);
                const u8* p00 = prev_pixels + (static_cast<std::size_t>(sy0) * prev_w + sx0) * 4u;
                const u8* p10 = prev_pixels + (static_cast<std::size_t>(sy0) * prev_w + sx1) * 4u;
                const u8* p01 = prev_pixels + (static_cast<std::size_t>(sy1) * prev_w + sx0) * 4u;
                const u8* p11 = prev_pixels + (static_cast<std::size_t>(sy1) * prev_w + sx1) * 4u;
                u8* dst = out_pixels.data() + (static_cast<std::size_t>(y) * out_w + x) * 4u;
                for (u32 c = 0u; c < 4u; ++c) {
                    dst[c] = static_cast<u8>((static_cast<u32>(p00[c]) + p10[c] + p01[c] + p11[c] + 2u) >> 2u);
                }
            }
        }
    }

    [[nodiscard]] bool encode_rgba8_texture_upload(
        const WorldTextureData& tex,
        u32 srv_slot,
        bool generate_mips,
        ComPtr<ID3D12Resource>& out_texture,
        ComPtr<ID3D12Resource>& out_staging,
        ID3D12GraphicsCommandList* cmd_list
    ) {
        static constexpr std::array<u8, 4> kFallbackPixel = {255u, 255u, 255u, 255u};
        u32 w = tex.width;
        u32 h = tex.height;
        const u8* src_pixels = tex.rgba8.data();
        bool valid_tex = (w > 0u && h > 0u && src_pixels != nullptr);
        if (valid_tex) {
            const u64 w64 = static_cast<u64>(w);
            const u64 h64 = static_cast<u64>(h);
            if (w64 > (std::numeric_limits<u64>::max)() / 4u ||
                h64 > ((std::numeric_limits<u64>::max)() / 4u) / w64) {
                valid_tex = false;
            } else {
                const u64 needed_bytes = w64 * h64 * 4u;
                if (static_cast<u64>(tex.rgba8.size()) < needed_bytes) {
                    valid_tex = false;
                }
            }
        }
        if (!valid_tex) {
            w = 1u;
            h = 1u;
            src_pixels = kFallbackPixel.data();
        }

        const u32 max_dim = std::max(w, h);
        const u32 mip_levels = (generate_mips && max_dim > 1u)
            ? static_cast<u32>(std::floor(std::log2(static_cast<double>(max_dim)))) + 1u
            : 1u;

        const D3D12_HEAP_PROPERTIES default_hp = make_heap_props(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Alignment = 0u;
        td.Width = w;
        td.Height = h;
        td.DepthOrArraySize = 1u;
        td.MipLevels = static_cast<UINT16>(mip_levels);
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1u;
        td.SampleDesc.Quality = 0u;
        td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        td.Flags = D3D12_RESOURCE_FLAG_NONE;

        if (FAILED(device_->CreateCommittedResource(
                &default_hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&out_texture)))) {
            return false;
        }

        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(mip_levels);
        std::vector<UINT> num_rows(mip_levels, 0u);
        std::vector<UINT64> row_sizes(mip_levels, 0u);
        UINT64 total_upload_size = 0u;
        device_->GetCopyableFootprints(
            &td,
            0u,
            mip_levels,
            0u,
            footprints.data(),
            num_rows.data(),
            row_sizes.data(),
            &total_upload_size
        );
        if (total_upload_size == 0u) {
            out_texture.Reset();
            return false;
        }

        void* mapped = nullptr;
        if (!create_upload_buffer(total_upload_size, out_staging, &mapped)) {
            out_texture.Reset();
            return false;
        }

        auto* dst_base = static_cast<u8*>(mapped);
        std::vector<u8> mip_prev;
        std::vector<u8> mip_curr;
        const u8* cur_src = src_pixels;
        u32 cur_w = w;
        u32 cur_h = h;

        for (u32 m = 0u; m < mip_levels; ++m) {
            if (m > 0u) {
                generate_rgba8_mip_level(cur_src, cur_w, cur_h, mip_curr, cur_w, cur_h);
                mip_prev.swap(mip_curr);
                cur_src = mip_prev.data();
            }
            const auto& fp = footprints[m];
            const UINT64 src_row_bytes = static_cast<UINT64>(cur_w) * 4u;
            const UINT64 copy_bytes = std::min<UINT64>(src_row_bytes, row_sizes[m]);
            const UINT rows_to_copy = std::min<UINT>(num_rows[m], cur_h);
            u8* dst_bytes = dst_base + static_cast<std::size_t>(fp.Offset);
            for (UINT row = 0u; row < rows_to_copy; ++row) {
                u8* dst_row = dst_bytes + static_cast<std::size_t>(row) * static_cast<std::size_t>(fp.Footprint.RowPitch);
                std::memcpy(
                    dst_row,
                    cur_src + static_cast<std::size_t>(row) * static_cast<std::size_t>(src_row_bytes),
                    static_cast<std::size_t>(copy_bytes)
                );
                if (fp.Footprint.RowPitch > copy_bytes) {
                    std::memset(
                        dst_row + static_cast<std::size_t>(copy_bytes),
                        0,
                        static_cast<std::size_t>(fp.Footprint.RowPitch - copy_bytes)
                    );
                }
            }

            D3D12_TEXTURE_COPY_LOCATION dst_loc{};
            dst_loc.pResource = out_texture.Get();
            dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst_loc.SubresourceIndex = m;

            D3D12_TEXTURE_COPY_LOCATION src_loc{};
            src_loc.pResource = out_staging.Get();
            src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src_loc.PlacedFootprint = fp;

            cmd_list->CopyTextureRegion(&dst_loc, 0u, 0u, 0u, &src_loc, nullptr);
        }
        out_staging->Unmap(0u, nullptr);

        const D3D12_RESOURCE_BARRIER barrier = make_transition_barrier(
            out_texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
        );
        cmd_list->ResourceBarrier(1u, &barrier);

        D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
        srv_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv_desc.Texture2D.MostDetailedMip = 0u;
        srv_desc.Texture2D.MipLevels = mip_levels;
        srv_desc.Texture2D.PlaneSlice = 0u;
        srv_desc.Texture2D.ResourceMinLODClamp = 0.0f;

        device_->CreateShaderResourceView(out_texture.Get(), &srv_desc, get_srv_cpu_handle(srv_slot));
        return true;
    }

    [[nodiscard]] bool upload_rgba8_textures_batch(
        std::span<const WorldTextureData> textures,
        u32 srv_base,
        std::vector<ComPtr<ID3D12Resource>>& out_textures,
        bool generate_mips
    ) {
        out_textures.clear();
        if (textures.empty()) {
            return true;
        }
        if (FAILED(upload_allocator_->Reset()) ||
            FAILED(upload_cmd_list_->Reset(upload_allocator_.Get(), nullptr))) {
            return false;
        }
        out_textures.resize(textures.size());
        std::vector<ComPtr<ID3D12Resource>> staging_buffers(textures.size());
        for (std::size_t i = 0u; i < textures.size(); ++i) {
            if (!encode_rgba8_texture_upload(
                    textures[i],
                    srv_base + static_cast<u32>(i),
                    generate_mips,
                    out_textures[i],
                    staging_buffers[i],
                    upload_cmd_list_.Get())) {
                upload_cmd_list_->Close();
                out_textures.clear();
                return false;
            }
        }
        if (FAILED(upload_cmd_list_->Close())) {
            out_textures.clear();
            return false;
        }
        ID3D12CommandList* lists[1] = {upload_cmd_list_.Get()};
        command_queue_->ExecuteCommandLists(1u, lists);
        wait_idle();
        return true;
    }

    [[nodiscard]] bool upload_rgba8_texture(
        const WorldTextureData& tex,
        u32 srv_slot,
        ComPtr<ID3D12Resource>& out_texture,
        bool generate_mips = false
    ) {
        if (FAILED(upload_allocator_->Reset()) ||
            FAILED(upload_cmd_list_->Reset(upload_allocator_.Get(), nullptr))) {
            return false;
        }
        ComPtr<ID3D12Resource> staging;
        if (!encode_rgba8_texture_upload(
                tex, srv_slot, generate_mips, out_texture, staging, upload_cmd_list_.Get())) {
            upload_cmd_list_->Close();
            return false;
        }
        if (FAILED(upload_cmd_list_->Close())) {
            out_texture.Reset();
            return false;
        }
        ID3D12CommandList* lists[1] = {upload_cmd_list_.Get()};
        command_queue_->ExecuteCommandLists(1u, lists);
        wait_idle();
        return true;
    }

    void flush_frame_buffers(u32 slot) {
        const u32 slot_bit = 1u << slot;

        // World vertex slice updates
        if (has_world_ && world_vb_mapped_[slot] != nullptr &&
            world_vb_dirty_min_[slot] < world_vb_dirty_max_[slot]) {
            const u32 first = world_vb_dirty_min_[slot];
            const u32 end = std::min<u32>(world_vb_dirty_max_[slot], static_cast<u32>(world_vb_cpu_.size()));
            if (first < end) {
                auto* dst = static_cast<WorldVertexData*>(world_vb_mapped_[slot]);
                std::memcpy(
                    dst + first,
                    world_vb_cpu_.data() + first,
                    static_cast<std::size_t>(end - first) * sizeof(WorldVertexData)
                );
            }
            world_vb_dirty_min_[slot] = std::numeric_limits<u32>::max();
            world_vb_dirty_max_[slot] = 0u;
        }

        // World index updates
        if (has_world_ && (world_ib_dirty_mask_ & slot_bit) != 0u && world_ib_mapped_[slot] != nullptr) {
            if (!world_ib_cpu_.empty()) {
                std::memcpy(
                    world_ib_mapped_[slot],
                    world_ib_cpu_.data(),
                    world_ib_cpu_.size() * sizeof(u32)
                );
            }
            world_ib_dirty_mask_ &= ~slot_bit;
        }

        // Dynamic entity vertices
        if ((dyn_ent_vb_dirty_mask_ & slot_bit) != 0u && dyn_ent_vb_mapped_[slot] != nullptr) {
            if (!dyn_ent_cpu_vertices_.empty()) {
                std::memcpy(
                    dyn_ent_vb_mapped_[slot],
                    dyn_ent_cpu_vertices_.data(),
                    dyn_ent_cpu_vertices_.size() * sizeof(WorldVertexData)
                );
            }
            dyn_ent_vb_dirty_mask_ &= ~slot_bit;
        }

        // Viewmodel vertices
        if (has_viewmodel_ && (vm_vb_dirty_mask_ & slot_bit) != 0u && vm_vb_mapped_[slot] != nullptr) {
            if (!vm_cpu_vertices_.empty()) {
                std::memcpy(
                    vm_vb_mapped_[slot],
                    vm_cpu_vertices_.data(),
                    vm_cpu_vertices_.size() * sizeof(WorldVertexData)
                );
            }
            vm_vb_dirty_mask_ &= ~slot_bit;
        }

        // Dynamic sprite vertices
        if ((dyn_sprite_vb_dirty_mask_ & slot_bit) != 0u && dyn_sprite_vb_mapped_[slot] != nullptr) {
            if (!dyn_sprite_cpu_vertices_.empty()) {
                std::memcpy(
                    dyn_sprite_vb_mapped_[slot],
                    dyn_sprite_cpu_vertices_.data(),
                    dyn_sprite_cpu_vertices_.size() * sizeof(SpriteVertexData)
                );
            }
            dyn_sprite_vb_dirty_mask_ &= ~slot_bit;
        }

        // Decal vertices
        if ((decal_vb_dirty_mask_ & slot_bit) != 0u && decal_vb_mapped_[slot] != nullptr) {
            if (!decal_cpu_vertices_.empty()) {
                std::memcpy(
                    decal_vb_mapped_[slot],
                    decal_cpu_vertices_.data(),
                    decal_cpu_vertices_.size() * sizeof(WorldVertexData)
                );
            }
            decal_vb_dirty_mask_ &= ~slot_bit;
        }

        // HUD vertices
        if ((hud_vb_dirty_mask_ & slot_bit) != 0u && hud_vb_mapped_[slot] != nullptr) {
            if (!hud_cpu_vertices_.empty()) {
                std::memcpy(
                    hud_vb_mapped_[slot],
                    hud_cpu_vertices_.data(),
                    hud_cpu_vertices_.size() * sizeof(HudVertexData)
                );
            }
            hud_vb_dirty_mask_ &= ~slot_bit;
        }
    }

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

    // Core D3D12 objects
    ComPtr<IDXGIFactory4> factory_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> command_queue_;
    ComPtr<IDXGISwapChain3> swapchain_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> back_buffers_;
    ComPtr<ID3D12Resource> depth_buffer_;
    ComPtr<ID3D12Resource> vm_depth_buffer_;
    std::array<ComPtr<ID3D12CommandAllocator>, kFrameCount> command_allocators_;
    ComPtr<ID3D12GraphicsCommandList> command_list_;
    ComPtr<ID3D12CommandAllocator> upload_allocator_;
    ComPtr<ID3D12GraphicsCommandList> upload_cmd_list_;

    // Synchronization
    ComPtr<ID3D12Fence> fence_;
    HANDLE fence_event_ = nullptr;
    UINT64 next_fence_value_ = 1u;
    std::array<UINT64, kFrameCount> fence_values_{};
    u32 frame_index_ = 0u;

    // Descriptor heaps
    ComPtr<ID3D12DescriptorHeap> rtv_heap_;
    ComPtr<ID3D12DescriptorHeap> dsv_heap_;
    ComPtr<ID3D12DescriptorHeap> srv_heap_;
    ComPtr<ID3D12DescriptorHeap> sampler_heap_;
    UINT rtv_descriptor_size_ = 0u;
    UINT dsv_descriptor_size_ = 0u;
    UINT srv_descriptor_size_ = 0u;
    UINT sampler_descriptor_size_ = 0u;

    // Root signatures & PSOs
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
    ComPtr<ID3D12PipelineState> pso_skybox_;
    ComPtr<ID3D12PipelineState> pso_sprite_alpha_;
    ComPtr<ID3D12PipelineState> pso_sprite_additive_;
    ComPtr<ID3D12PipelineState> pso_hud_alpha_;
    ComPtr<ID3D12PipelineState> pso_hud_additive_;
    ComPtr<ID3D12RootSignature> mvec_root_sig_;
    ComPtr<ID3D12PipelineState> pso_mvec_;

    // DLSS 5 (3D-Guided Neural Rendering) & Streamline resources
    NeuralRenderConfig neural_config_{};
    ComPtr<ID3D12Resource> scene_color_;
    ComPtr<ID3D12Resource> scene_uplift_out_;
    ComPtr<ID3D12Resource> mvec_buffer_;
    ComPtr<ID3D12Resource> dlss_depth_buffer_;
    math::Mat4 prev_vp_ = make_identity_mat4();
    bool has_prev_vp_ = false;
    bool temporal_reset_pending_ = true;
    bool dlss_nr_last_frame_active_ = false;
    u32 total_frame_counter_ = 0u;

    // Static utility textures
    ComPtr<ID3D12Resource> white_tex_;
    ComPtr<ID3D12Resource> dyn_sprite_glow_tex_;
    ComPtr<ID3D12Resource> decal_tex_;
    ComPtr<ID3D12Resource> hev_fallback_tex_;

    // World BSP resources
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

    // Skybox resources
    bool has_skybox_ = false;
    ComPtr<ID3D12Resource> skybox_vb_;
    std::array<ComPtr<ID3D12Resource>, 6> skybox_textures_;

    // Static sprites
    ComPtr<ID3D12Resource> sprite_vb_;
    u32 sprite_vertex_count_ = 0u;
    std::vector<SpriteBatchData> sprite_batches_;
    std::vector<ComPtr<ID3D12Resource>> sprite_textures_;

    // HUD / VGUI2 resources
    std::array<ComPtr<ID3D12Resource>, kUiTextureSlotCount> ui_textures_;
    std::array<bool, kUiTextureSlotCount> ui_texture_valid_{};
    std::vector<HudVertexData> hud_cpu_vertices_;
    std::vector<HudDrawBatch> hud_batches_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> hud_vb_;
    std::array<void*, kFrameCount> hud_vb_mapped_{};
    std::size_t hud_vb_capacity_ = 0u;
    u32 hud_vertex_count_ = 0u;
    u32 hud_vb_dirty_mask_ = 0u;

    // Viewmodel resources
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

    // Dynamic entities
    std::vector<ComPtr<ID3D12Resource>> dyn_ent_textures_;
    std::vector<WorldVertexData> dyn_ent_cpu_vertices_;
    std::vector<WorldBatchData> dyn_ent_batches_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> dyn_ent_vb_;
    std::array<void*, kFrameCount> dyn_ent_vb_mapped_{};
    std::size_t dyn_ent_vb_capacity_ = 0u;
    u32 dyn_ent_vertex_count_ = 0u;
    u32 dyn_ent_vb_dirty_mask_ = 0u;

    // Dynamic sprites
    std::vector<SpriteVertexData> dyn_sprite_cpu_vertices_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> dyn_sprite_vb_;
    std::array<void*, kFrameCount> dyn_sprite_vb_mapped_{};
    std::size_t dyn_sprite_vb_capacity_ = 0u;
    u32 dyn_sprite_vertex_count_ = 0u;
    u32 dyn_sprite_vb_dirty_mask_ = 0u;

    // Decals
    std::vector<WorldVertexData> decal_cpu_vertices_;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> decal_vb_;
    std::array<void*, kFrameCount> decal_vb_mapped_{};
    std::size_t decal_vb_capacity_ = 0u;
    u32 decal_vertex_count_ = 0u;
    u32 decal_vb_dirty_mask_ = 0u;
};

} // namespace

Result<std::unique_ptr<Device>> create_dx12_device(const DeviceCreateDesc& desc) {
    auto dev = std::make_unique<Dx12Device>();
    auto init_res = dev->initialize(desc);
    if (!init_res) {
        return init_res.error();
    }
    return std::unique_ptr<Device>(std::move(dev));
}

} // namespace gsr::rhi

#endif
