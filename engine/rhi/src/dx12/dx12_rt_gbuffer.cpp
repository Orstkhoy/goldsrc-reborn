#include "dx12/dx12_rt_context.hpp"
#include "dx12/dx12_rt_gbuffer_shaders.hpp"

#if defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12

#include "gsr/core/log.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>

namespace gsr::rhi::dx12 {

namespace {

[[nodiscard]] constexpr u32 div_round_up(u32 v, u32 d) noexcept { return (v + d - 1u) / d; }

[[nodiscard]] D3D12_HEAP_PROPERTIES default_heap() noexcept {
    return {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1u, 1u};
}

[[nodiscard]] D3D12_CLEAR_VALUE color_clear(DXGI_FORMAT fmt, f32 r, f32 g, f32 b, f32 a) noexcept {
    D3D12_CLEAR_VALUE cv{};
    cv.Format = fmt;
    cv.Color[0] = r; cv.Color[1] = g; cv.Color[2] = b; cv.Color[3] = a;
    return cv;
}

[[nodiscard]] D3D12_CLEAR_VALUE depth_clear(f32 depth) noexcept {
    D3D12_CLEAR_VALUE cv{};
    cv.Format = DXGI_FORMAT_D32_FLOAT;
    cv.DepthStencil = {depth, 0u};
    return cv;
}

[[nodiscard]] D3D12_RASTERIZER_DESC gbuf_raster(D3D12_CULL_MODE cull) noexcept {
    D3D12_RASTERIZER_DESC rs{};
    rs.FillMode = D3D12_FILL_MODE_SOLID;
    rs.CullMode = cull;
    rs.FrontCounterClockwise = TRUE;
    rs.DepthClipEnable = TRUE;
    return rs;
}

[[nodiscard]] D3D12_DEPTH_STENCIL_DESC gbuf_depth(bool enable, bool write, D3D12_COMPARISON_FUNC func) noexcept {
    D3D12_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = enable ? TRUE : FALSE;
    ds.DepthWriteMask = write ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = func;
    ds.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
    ds.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
    const D3D12_DEPTH_STENCILOP_DESC noop{
        D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS
    };
    ds.FrontFace = noop;
    ds.BackFace = noop;
    return ds;
}

[[nodiscard]] D3D12_BLEND_DESC gbuf_opaque_blend() noexcept {
    D3D12_BLEND_DESC bd{};
    bd.RenderTarget[0] = {
        FALSE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
        D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP,
        D3D12_COLOR_WRITE_ENABLE_ALL
    };
    return bd;
}

// Preserves opaque world normals/albedo/depth/mvec (RT0..4 masked off), MAX-blends ReactiveMask (RT5)
// and TransparencyMask (RT6), and alpha/additive blends SceneColorHDR (RT7).
[[nodiscard]] D3D12_BLEND_DESC gbuf_translucent_blend(bool additive) noexcept {
    D3D12_BLEND_DESC bd{};
    bd.IndependentBlendEnable = TRUE;
    for (auto& rt : bd.RenderTarget) {
        rt = {
            FALSE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
            D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, 0u
        };
    }
    for (u32 i = kRtRtvReactiveMask; i <= kRtRtvTransparencyMask; ++i) {
        bd.RenderTarget[i] = {
            TRUE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_MAX,
            D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_MAX, D3D12_LOGIC_OP_NOOP,
            D3D12_COLOR_WRITE_ENABLE_RED
        };
    }
    bd.RenderTarget[kRtRtvSceneColorHdr] = {
        TRUE, FALSE, D3D12_BLEND_SRC_ALPHA,
        additive ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_OP_ADD,
        D3D12_BLEND_ONE, additive ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA,
        D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL
    };
    return bd;
}

class BarrierBatch {
public:
    void transition(RtTrackedTexture& tex, D3D12_RESOURCE_STATES target) noexcept {
        if (!tex.resource || tex.state == target || count_ >= barriers_.size()) {
            return;
        }
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {tex.resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, tex.state, target};
        barriers_[count_++] = b;
        tex.state = target;
    }

    void transition_many(std::initializer_list<RtTrackedTexture*> list, D3D12_RESOURCE_STATES target) noexcept {
        for (RtTrackedTexture* tex : list) {
            if (tex != nullptr) transition(*tex, target);
        }
    }

    void transition_raw(ID3D12Resource* res, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) noexcept {
        if (res == nullptr || before == after || count_ >= barriers_.size()) {
            return;
        }
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        barriers_[count_++] = b;
    }

    void uav(ID3D12Resource* res) noexcept {
        if (res == nullptr || count_ >= barriers_.size()) {
            return;
        }
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        b.UAV.pResource = res;
        barriers_[count_++] = b;
    }

    void flush(ID3D12GraphicsCommandList* cmd) noexcept {
        if (cmd != nullptr && count_ > 0u) {
            cmd->ResourceBarrier(count_, barriers_.data());
        }
        count_ = 0u;
    }

private:
    std::array<D3D12_RESOURCE_BARRIER, 32> barriers_{};
    UINT count_ = 0u;
};

[[nodiscard]] bool compile_rt_hlsl(
    const char* source,
    const char* entry,
    const char* profile,
    ComPtr<ID3DBlob>& out_blob
) {
    ComPtr<ID3DBlob> err;
    const HRESULT hr = D3DCompile(
        source, std::strlen(source), nullptr, nullptr, nullptr, entry, profile,
        D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0u, &out_blob, &err
    );
    if (FAILED(hr)) {
        if (err && err->GetBufferPointer() != nullptr) {
            core::log_error(
                "RHI/DX12/RT",
                "RT HLSL compile failed (" + std::string(entry) + "): " +
                    std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize())
            );
        }
        return false;
    }
    return true;
}

void write_srv(
    ID3D12Device* dev,
    const RtTrackedTexture& tex,
    D3D12_CPU_DESCRIPTOR_HANDLE dst,
    DXGI_FORMAT fmt_override = DXGI_FORMAT_UNKNOWN
) noexcept {
    if (dev == nullptr || !tex.resource) return;
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Format = (fmt_override != DXGI_FORMAT_UNKNOWN) ? fmt_override : tex.format;
    d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.Texture2D.MipLevels = 1u;
    dev->CreateShaderResourceView(tex.resource.Get(), &d, dst);
}

void write_uav(ID3D12Device* dev, const RtTrackedTexture& tex, D3D12_CPU_DESCRIPTOR_HANDLE dst) noexcept {
    if (dev == nullptr || !tex.resource) return;
    D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
    d.Format = tex.format;
    d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    dev->CreateUnorderedAccessView(tex.resource.Get(), nullptr, &d, dst);
}

} // namespace

D3D12_CPU_DESCRIPTOR_HANDLE Dx12RtContext::rtv_cpu(u32 idx) const noexcept {
    D3D12_CPU_DESCRIPTOR_HANDLE h = rt_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(idx) * static_cast<SIZE_T>(rt_rtv_inc_);
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE Dx12RtContext::dsv_cpu(u32 idx) const noexcept {
    D3D12_CPU_DESCRIPTOR_HANDLE h = rt_dsv_heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(idx) * static_cast<SIZE_T>(rt_dsv_inc_);
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE Dx12RtContext::srv_uav_cpu(u32 idx) const noexcept {
    D3D12_CPU_DESCRIPTOR_HANDLE h = rt_srv_uav_heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(idx) * static_cast<SIZE_T>(rt_srv_uav_inc_);
    return h;
}

D3D12_GPU_DESCRIPTOR_HANDLE Dx12RtContext::srv_uav_gpu(u32 idx) const noexcept {
    D3D12_GPU_DESCRIPTOR_HANDLE h = rt_srv_uav_heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>(idx) * static_cast<UINT64>(rt_srv_uav_inc_);
    return h;
}

bool Dx12RtContext::ensure_descriptor_heaps() {
    if (heaps_ready_) return true;
    if (device_ == nullptr) return false;

    const D3D12_DESCRIPTOR_HEAP_DESC srv_d{
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kRtSrvUavHeapCapacity, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0u
    };
    const D3D12_DESCRIPTOR_HEAP_DESC rtv_d{
        D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kRtRtvHeapCapacity, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0u
    };
    const D3D12_DESCRIPTOR_HEAP_DESC dsv_d{
        D3D12_DESCRIPTOR_HEAP_TYPE_DSV, kRtDsvHeapCapacity, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0u
    };
    if (FAILED(device_->CreateDescriptorHeap(&srv_d, IID_PPV_ARGS(&rt_srv_uav_heap_))) ||
        FAILED(device_->CreateDescriptorHeap(&rtv_d, IID_PPV_ARGS(&rt_rtv_heap_))) ||
        FAILED(device_->CreateDescriptorHeap(&dsv_d, IID_PPV_ARGS(&rt_dsv_heap_)))) {
        return false;
    }
    rt_srv_uav_inc_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    rt_rtv_inc_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    rt_dsv_inc_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

    for (u32 i = 0u; i < kRtMaxFramesInFlight; ++i) {
        if ((!gbuffer_cb_[i] && !create_upload_buffer(sizeof(RtGbufferFrameCB), gbuffer_cb_[i], &gbuffer_cb_mapped_[i])) ||
            (!rt_frame_cb_[i] && !create_upload_buffer(sizeof(RtFrameConstants), rt_frame_cb_[i], &rt_frame_cb_mapped_[i]))) {
            return false;
        }
    }
    heaps_ready_ = true;
    return true;
}

bool Dx12RtContext::create_tracked_texture(
    u32 width,
    u32 height,
    DXGI_FORMAT format,
    D3D12_RESOURCE_FLAGS flags,
    D3D12_RESOURCE_STATES initial_state,
    const D3D12_CLEAR_VALUE* clear_value,
    RtTrackedTexture& out_tex
) {
    out_tex.reset();
    if (device_ == nullptr || width == 0u || height == 0u) return false;
    const D3D12_HEAP_PROPERTIES hp = default_heap();
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = width;
    td.Height = height;
    td.DepthOrArraySize = 1u;
    td.MipLevels = 1u;
    td.Format = format;
    td.SampleDesc.Count = 1u;
    td.Flags = flags;
    if (FAILED(device_->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &td, initial_state, clear_value, IID_PPV_ARGS(&out_tex.resource)))) {
        return false;
    }
    out_tex.state = initial_state;
    out_tex.format = format;
    out_tex.width = width;
    out_tex.height = height;
    return true;
}

void Dx12RtContext::release_targets() noexcept {
    RtTrackedTexture* all[] = {
        &depth_hw_, &vm_depth_hw_, &linear_depth_, &motion_vectors_, &world_normal_roughness_,
        &diffuse_albedo_, &specular_albedo_, &specular_hit_distance_, &reactive_mask_,
        &transparency_mask_, &raw_noisy_diffuse_, &raw_noisy_specular_,
        &svgf_history_diffuse_[0], &svgf_history_diffuse_[1],
        &svgf_history_specular_[0], &svgf_history_specular_[1],
        &svgf_moments_[0], &svgf_moments_[1],
        &svgf_atrous_diffuse_[0], &svgf_atrous_diffuse_[1],
        &svgf_atrous_specular_[0], &svgf_atrous_specular_[1],
        &prev_linear_depth_, &prev_world_normal_roughness_,
        &scene_color_hdr_, &upscaled_color_hdr_, &hudless_color_
    };
    for (RtTrackedTexture* t : all) t->reset();
    render_w_ = render_h_ = display_w_ = display_h_ = 0u;
    svgf_history_parity_ = 0u;
    targets_ready_ = false;
}

bool Dx12RtContext::ensure_targets(
    ID3D12Device5* device,
    u32 render_w,
    u32 render_h,
    u32 display_w,
    u32 display_h
) {
    if (device != nullptr) device_ = device;
    if (device_ == nullptr) return false;

    const u32 rw = std::max<u32>(render_w, 1u);
    const u32 rh = std::max<u32>(render_h, 1u);
    const u32 dw = std::max<u32>(display_w, 1u);
    const u32 dh = std::max<u32>(display_h, 1u);
    if (targets_ready_ && rw == render_w_ && rh == render_h_ && dw == display_w_ && dh == display_h_) {
        return true;
    }

    release_targets();
    if (!ensure_descriptor_heaps() || !ensure_default_fallback_buffers()) {
        return false;
    }

    const D3D12_RESOURCE_FLAGS kRtvUav =
        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const D3D12_RESOURCE_FLAGS kUav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const D3D12_RESOURCE_STATES kSrv = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

    const D3D12_CLEAR_VALUE cv_depth   = depth_clear(1.0f);
    const D3D12_CLEAR_VALUE cv_lindep  = color_clear(DXGI_FORMAT_R32_FLOAT, 16384.0f, 0.0f, 0.0f, 0.0f);
    const D3D12_CLEAR_VALUE cv_mvec    = color_clear(DXGI_FORMAT_R16G16_FLOAT, 0.0f, 0.0f, 0.0f, 0.0f);
    const D3D12_CLEAR_VALUE cv_norm    = color_clear(DXGI_FORMAT_R16G16B16A16_FLOAT, 0.0f, 0.0f, 0.0f, 1.0f);
    const D3D12_CLEAR_VALUE cv_zero16  = color_clear(DXGI_FORMAT_R16G16B16A16_FLOAT, 0.0f, 0.0f, 0.0f, 0.0f);
    const D3D12_CLEAR_VALUE cv_hdr     = color_clear(DXGI_FORMAT_R16G16B16A16_FLOAT, 0.0f, 0.0f, 0.0f, 1.0f);
    const D3D12_CLEAR_VALUE cv_mask    = color_clear(DXGI_FORMAT_R8_UNORM, 0.0f, 0.0f, 0.0f, 0.0f);
    const D3D12_CLEAR_VALUE cv_hudless = color_clear(DXGI_FORMAT_R8G8B8A8_UNORM, 0.0f, 0.0f, 0.0f, 1.0f);

    struct Spec {
        RtTrackedTexture* dst;
        u32 w, h;
        DXGI_FORMAT fmt;
        D3D12_RESOURCE_FLAGS flags;
        D3D12_RESOURCE_STATES init;
        const D3D12_CLEAR_VALUE* cv;
    };
    const std::array<Spec, 27> specs = {{
        {&depth_hw_,                   rw, rh, DXGI_FORMAT_R32_TYPELESS,       D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv_depth},
        {&vm_depth_hw_,                rw, rh, DXGI_FORMAT_R32_TYPELESS,       D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv_depth},
        {&linear_depth_,               rw, rh, DXGI_FORMAT_R32_FLOAT,          kRtvUav, kSrv, &cv_lindep},
        {&motion_vectors_,             rw, rh, DXGI_FORMAT_R16G16_FLOAT,       kRtvUav, kSrv, &cv_mvec},
        {&world_normal_roughness_,     rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kRtvUav, kSrv, &cv_norm},
        {&diffuse_albedo_,             rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kRtvUav, kSrv, &cv_zero16},
        {&specular_albedo_,            rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kRtvUav, kSrv, &cv_zero16},
        {&specular_hit_distance_,      rw, rh, DXGI_FORMAT_R16_FLOAT,          kUav,    kSrv, nullptr},
        {&reactive_mask_,              rw, rh, DXGI_FORMAT_R8_UNORM,           kRtvUav, kSrv, &cv_mask},
        {&transparency_mask_,          rw, rh, DXGI_FORMAT_R8_UNORM,           kRtvUav, kSrv, &cv_mask},
        {&raw_noisy_diffuse_,          rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&raw_noisy_specular_,         rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_history_diffuse_[0],    rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_history_diffuse_[1],    rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_history_specular_[0],   rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_history_specular_[1],   rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_moments_[0],            rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_moments_[1],            rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_atrous_diffuse_[0],     rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_atrous_diffuse_[1],     rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_atrous_specular_[0],    rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&svgf_atrous_specular_[1],    rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&prev_linear_depth_,          rw, rh, DXGI_FORMAT_R32_FLOAT,          kUav,    kSrv, nullptr},
        {&prev_world_normal_roughness_,rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&scene_color_hdr_,            rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, kRtvUav, kSrv, &cv_hdr},
        {&upscaled_color_hdr_,         dw, dh, DXGI_FORMAT_R16G16B16A16_FLOAT, kUav,    kSrv, nullptr},
        {&hudless_color_,              dw, dh, DXGI_FORMAT_R8G8B8A8_UNORM,     kRtvUav, kSrv, &cv_hudless}
    }};

    for (const auto& s : specs) {
        if (!create_tracked_texture(s.w, s.h, s.fmt, s.flags, s.init, s.cv, *s.dst)) {
            release_targets();
            core::log_error("RHI/DX12/RT", "Failed to allocate DX12 RT guide-buffer & SVGF targets.");
            return false;
        }
    }

    render_w_ = rw; render_h_ = rh;
    display_w_ = dw; display_h_ = dh;
    svgf_history_parity_ = 0u;
    populate_all_descriptors();
    (void)ensure_gbuffer_pipelines();
    targets_ready_ = true;

    core::log_info(
        "RHI/DX12/RT",
        "Allocated RT guide buffers & SVGF targets (render=" + std::to_string(rw) + "x" +
            std::to_string(rh) + ", display=" + std::to_string(dw) + "x" + std::to_string(dh) + ")."
    );
    return true;
}

void Dx12RtContext::update_tlas_srv(u32 slot) {
    const u32 s = slot % kRtMaxFramesInFlight;
    if (!heaps_ready_ || device_ == nullptr || !tlas_[s]) return;
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.RaytracingAccelerationStructure.Location = tlas_[s]->GetGPUVirtualAddress();
    // D3D12 requires pResource == nullptr for RAYTRACING_ACCELERATION_STRUCTURE SRVs.
    device_->CreateShaderResourceView(nullptr, &d, srv_uav_cpu(kRtSrvTlasBase + s));
}

void Dx12RtContext::update_tri_surfaces_srv() {
    if (device_ == nullptr || !rt_srv_uav_heap_) return;
    ID3D12Resource* res = (tri_surfaces_gpu_ready_ && tri_surfaces_gpu_)
        ? tri_surfaces_gpu_.Get()
        : tri_surfaces_staging_.Get();
    if (res == nullptr) return;

    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Format = DXGI_FORMAT_UNKNOWN;
    d.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.Buffer.FirstElement = 0u;
    d.Buffer.NumElements = std::max<u32>(tri_surface_count_, 1u);
    d.Buffer.StructureByteStride = sizeof(RtTriangleSurface);
    d.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
    device_->CreateShaderResourceView(res, &d, srv_uav_cpu(kRtTableLighting * kRtPassTableStride + 11u));
}

void Dx12RtContext::populate_all_descriptors() {
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv_d{};
    dsv_d.Format = DXGI_FORMAT_D32_FLOAT;
    dsv_d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(depth_hw_.resource.Get(), &dsv_d, dsv_cpu(kRtDsvWorld));
    device_->CreateDepthStencilView(vm_depth_hw_.resource.Get(), &dsv_d, dsv_cpu(kRtDsvViewmodel));

    const std::array<const RtTrackedTexture*, 9> rtv_list = {
        &world_normal_roughness_, &diffuse_albedo_, &specular_albedo_, &linear_depth_,
        &motion_vectors_, &reactive_mask_, &transparency_mask_, &scene_color_hdr_, &hudless_color_
    };
    for (u32 i = 0u; i < rtv_list.size(); ++i) {
        device_->CreateRenderTargetView(rtv_list[i]->resource.Get(), nullptr, rtv_cpu(i));
    }

    auto write_table = [&](
        u32 tbl,
        const std::array<const RtTrackedTexture*, kRtPassSrvCount>& srvs,
        const std::array<const RtTrackedTexture*, kRtPassUavCount>& uavs,
        DXGI_FORMAT srv0_override = DXGI_FORMAT_UNKNOWN
    ) {
        const u32 base = tbl * kRtPassTableStride;
        for (u32 i = 0u; i < kRtPassSrvCount; ++i) {
            write_srv(device_, *srvs[i], srv_uav_cpu(base + i), (i == 0u) ? srv0_override : DXGI_FORMAT_UNKNOWN);
        }
        for (u32 i = 0u; i < kRtPassUavCount; ++i) {
            write_uav(device_, *uavs[i], srv_uav_cpu(base + kRtPassSrvCount + i));
        }
    };

    write_table(
        kRtTableLighting,
        {&depth_hw_, &linear_depth_, &world_normal_roughness_, &diffuse_albedo_,
         &specular_albedo_, &reactive_mask_, &transparency_mask_, &scene_color_hdr_,
         &motion_vectors_, &prev_linear_depth_, &prev_world_normal_roughness_, &linear_depth_},
        {&raw_noisy_diffuse_, &raw_noisy_specular_, &specular_hit_distance_, &specular_hit_distance_},
        DXGI_FORMAT_R32_FLOAT
    );
    update_tri_surfaces_srv();
    for (u32 p = 0u; p < 2u; ++p) {
        const u32 w = 1u - p;
        write_table(
            (p == 0u) ? kRtTableSvgfTemporalP0 : kRtTableSvgfTemporalP1,
            {&raw_noisy_diffuse_, &raw_noisy_specular_, &linear_depth_, &prev_linear_depth_,
             &world_normal_roughness_, &prev_world_normal_roughness_, &motion_vectors_, &reactive_mask_,
             &specular_hit_distance_, &svgf_history_diffuse_[p], &svgf_history_specular_[p], &svgf_moments_[p]},
            {&svgf_history_diffuse_[w], &svgf_history_specular_[w], &svgf_moments_[w], &svgf_atrous_diffuse_[0]}
        );
    }
    for (u32 h = 0u; h < 2u; ++h) {
        write_table(
            (h == 0u) ? kRtTableSvgfAtrousIter0H0 : kRtTableSvgfAtrousIter0H1,
            {&svgf_history_diffuse_[h], &svgf_history_specular_[h], &linear_depth_, &world_normal_roughness_,
             &diffuse_albedo_, &specular_albedo_, &specular_hit_distance_, &reactive_mask_,
             &svgf_moments_[h], &linear_depth_, &linear_depth_, &linear_depth_},
            {&svgf_atrous_diffuse_[0], &svgf_atrous_specular_[0], &svgf_atrous_diffuse_[0], &svgf_atrous_specular_[0]}
        );
        write_table(
            (h == 0u) ? kRtTableSvgfAtrousIter1H0 : kRtTableSvgfAtrousIter1H1,
            {&svgf_atrous_diffuse_[0], &svgf_atrous_specular_[0], &linear_depth_, &world_normal_roughness_,
             &diffuse_albedo_, &specular_albedo_, &specular_hit_distance_, &reactive_mask_,
             &svgf_moments_[h], &linear_depth_, &linear_depth_, &linear_depth_},
            {&svgf_atrous_diffuse_[1], &svgf_atrous_specular_[1], &svgf_atrous_diffuse_[1], &svgf_atrous_specular_[1]}
        );
        write_table(
            (h == 0u) ? kRtTableSvgfAtrousIter2H0 : kRtTableSvgfAtrousIter2H1,
            {&svgf_atrous_diffuse_[1], &svgf_atrous_specular_[1], &linear_depth_, &world_normal_roughness_,
             &diffuse_albedo_, &specular_albedo_, &specular_hit_distance_, &reactive_mask_,
             &svgf_moments_[h], &linear_depth_, &linear_depth_, &linear_depth_},
            {&svgf_atrous_diffuse_[0], &svgf_atrous_specular_[0], &svgf_atrous_diffuse_[0], &svgf_atrous_specular_[0]}
        );
    }
    write_table(
        kRtTableCompositeSvgf,
        {&linear_depth_, &motion_vectors_, &world_normal_roughness_, &diffuse_albedo_,
         &specular_albedo_, &specular_hit_distance_, &reactive_mask_, &transparency_mask_,
         &raw_noisy_diffuse_, &raw_noisy_specular_, &svgf_atrous_diffuse_[0], &svgf_atrous_specular_[0]},
        {&scene_color_hdr_, &upscaled_color_hdr_, &hudless_color_, &hudless_color_}
    );
    write_table(
        kRtTableCompositeRaw,
        {&linear_depth_, &motion_vectors_, &world_normal_roughness_, &diffuse_albedo_,
         &specular_albedo_, &specular_hit_distance_, &reactive_mask_, &transparency_mask_,
         &raw_noisy_diffuse_, &raw_noisy_specular_, &raw_noisy_diffuse_, &raw_noisy_specular_},
        {&scene_color_hdr_, &upscaled_color_hdr_, &hudless_color_, &hudless_color_}
    );
    write_table(
        kRtTableCompositeUpscaled,
        {&linear_depth_, &motion_vectors_, &world_normal_roughness_, &diffuse_albedo_,
         &specular_albedo_, &specular_hit_distance_, &reactive_mask_, &transparency_mask_,
         &raw_noisy_diffuse_, &raw_noisy_specular_, &upscaled_color_hdr_, &scene_color_hdr_},
        {&hudless_color_, &hudless_color_, &hudless_color_, &hudless_color_}
    );

    const std::array<std::pair<u32, const RtTrackedTexture*>, 15> util_srvs = {{
        {kRtSrvDepthHw, &depth_hw_}, {kRtSrvViewmodelDepthHw, &vm_depth_hw_},
        {kRtSrvLinearDepth, &linear_depth_}, {kRtSrvMotionVectors, &motion_vectors_},
        {kRtSrvWorldNormalRoughness, &world_normal_roughness_}, {kRtSrvDiffuseAlbedo, &diffuse_albedo_},
        {kRtSrvSpecularAlbedo, &specular_albedo_}, {kRtSrvSpecularHitDistance, &specular_hit_distance_},
        {kRtSrvReactiveMask, &reactive_mask_}, {kRtSrvTransparencyMask, &transparency_mask_},
        {kRtSrvRawNoisyDiffuse, &raw_noisy_diffuse_}, {kRtSrvRawNoisySpecular, &raw_noisy_specular_},
        {kRtSrvSceneColorHdr, &scene_color_hdr_}, {kRtSrvUpscaledColorHdr, &upscaled_color_hdr_},
        {kRtSrvHudlessColor, &hudless_color_}
    }};
    for (const auto& [slot, tex] : util_srvs) {
        const DXGI_FORMAT ov = (tex->format == DXGI_FORMAT_R32_TYPELESS) ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_UNKNOWN;
        write_srv(device_, *tex, srv_uav_cpu(slot), ov);
    }
    for (u32 i = 0u; i < kRtMaxFramesInFlight; ++i) update_tlas_srv(i);
}

bool Dx12RtContext::ensure_gbuffer_pipelines() {
    if (gbuffer_pipelines_ready_) return true;
    if (device_ == nullptr) return false;

    D3D12_DESCRIPTOR_RANGE srv0{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 0u, 0u, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    D3D12_DESCRIPTOR_RANGE srv1{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 1u, 0u, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    D3D12_DESCRIPTOR_RANGE smp0{D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1u, 0u, 0u, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    D3D12_DESCRIPTOR_RANGE smp1{D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1u, 1u, 0u, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};

    std::array<D3D12_ROOT_PARAMETER, 7> rp{};
    rp[0] = {D3D12_ROOT_PARAMETER_TYPE_CBV, {}, D3D12_SHADER_VISIBILITY_ALL};
    rp[0].Descriptor = {0u, 0u};
    rp[1] = {D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, {}, D3D12_SHADER_VISIBILITY_ALL};
    rp[1].Constants = {1u, 0u, sizeof(RtGbufferDrawConstants) / 4u};
    rp[2] = {D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, {}, D3D12_SHADER_VISIBILITY_PIXEL};
    rp[2].DescriptorTable = {1u, &srv0};
    rp[3] = {D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, {}, D3D12_SHADER_VISIBILITY_PIXEL};
    rp[3].DescriptorTable = {1u, &srv1};
    rp[4] = {D3D12_ROOT_PARAMETER_TYPE_SRV, {}, D3D12_SHADER_VISIBILITY_PIXEL};
    rp[4].Descriptor = {2u, 0u};
    rp[5] = {D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, {}, D3D12_SHADER_VISIBILITY_PIXEL};
    rp[5].DescriptorTable = {1u, &smp0};
    rp[6] = {D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, {}, D3D12_SHADER_VISIBILITY_PIXEL};
    rp[6].DescriptorTable = {1u, &smp1};

    const D3D12_ROOT_SIGNATURE_DESC rsd{
        static_cast<UINT>(rp.size()), rp.data(), 0u, nullptr,
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT
    };
    ComPtr<ID3DBlob> sig_blob, sig_err;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig_blob, &sig_err)) ||
        FAILED(device_->CreateRootSignature(
            0u, sig_blob->GetBufferPointer(), sig_blob->GetBufferSize(), IID_PPV_ARGS(&gbuffer_root_sig_)))) {
        return false;
    }

    const char* gbuf_hlsl = rt_gbuffer_hlsl_source().c_str();
    ComPtr<ID3DBlob> vs_st, vs_dy, vs_vm, vs_sky, ps_op, ps_at, ps_tr, ps_vm, ps_sky;
    if (!compile_rt_hlsl(gbuf_hlsl, "vs_gbuffer_static", "vs_5_0", vs_st) ||
        !compile_rt_hlsl(gbuf_hlsl, "vs_gbuffer_dynamic", "vs_5_0", vs_dy) ||
        !compile_rt_hlsl(gbuf_hlsl, "vs_gbuffer_viewmodel", "vs_5_0", vs_vm) ||
        !compile_rt_hlsl(gbuf_hlsl, "vs_gbuffer_skybox", "vs_5_0", vs_sky) ||
        !compile_rt_hlsl(gbuf_hlsl, "ps_gbuffer_opaque", "ps_5_0", ps_op) ||
        !compile_rt_hlsl(gbuf_hlsl, "ps_gbuffer_alphatest", "ps_5_0", ps_at) ||
        !compile_rt_hlsl(gbuf_hlsl, "ps_gbuffer_translucent", "ps_5_0", ps_tr) ||
        !compile_rt_hlsl(gbuf_hlsl, "ps_gbuffer_viewmodel", "ps_5_0", ps_vm) ||
        !compile_rt_hlsl(gbuf_hlsl, "ps_gbuffer_skybox", "ps_5_0", ps_sky)) {
        return false;
    }

    const std::array<D3D12_INPUT_ELEMENT_DESC, 6> dyn_layout = {{
        {"POSITION", 0u, DXGI_FORMAT_R32G32B32_FLOAT,    0u, static_cast<UINT>(offsetof(WorldVertexData, pos)),    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"NORMAL",   0u, DXGI_FORMAT_R32G32B32_FLOAT,    0u, static_cast<UINT>(offsetof(WorldVertexData, normal)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 0u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(WorldVertexData, uv)),     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 1u, DXGI_FORMAT_R32G32_FLOAT,       0u, static_cast<UINT>(offsetof(WorldVertexData, lm_uv)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 2u, DXGI_FORMAT_R32_FLOAT,          0u, static_cast<UINT>(offsetof(WorldVertexData, flags)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 3u, DXGI_FORMAT_R32G32B32A32_FLOAT, 1u, 0u,                                                   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
    }};
    const std::array<D3D12_INPUT_ELEMENT_DESC, 2> sky_layout = {{
        {"POSITION", 0u, DXGI_FORMAT_R32G32B32_FLOAT, 0u, 0u,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"TEXCOORD", 0u, DXGI_FORMAT_R32G32_FLOAT,    0u, 12u, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}
    }};

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = gbuffer_root_sig_.Get();
    pso.SampleMask = (std::numeric_limits<UINT>::max)();
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = kRtGbufferMrtCount;
    pso.RTVFormats[kRtRtvWorldNormalRoughness] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pso.RTVFormats[kRtRtvDiffuseAlbedo]        = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pso.RTVFormats[kRtRtvSpecularAlbedo]       = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pso.RTVFormats[kRtRtvLinearDepth]          = DXGI_FORMAT_R32_FLOAT;
    pso.RTVFormats[kRtRtvMotionVectors]        = DXGI_FORMAT_R16G16_FLOAT;
    pso.RTVFormats[kRtRtvReactiveMask]         = DXGI_FORMAT_R8_UNORM;
    pso.RTVFormats[kRtRtvTransparencyMask]     = DXGI_FORMAT_R8_UNORM;
    pso.RTVFormats[kRtRtvSceneColorHdr]        = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pso.SampleDesc.Count = 1u;

    auto make_pso = [&](
        ID3DBlob* vs, ID3DBlob* ps, const D3D12_INPUT_ELEMENT_DESC* layout, UINT layout_cnt,
        D3D12_CULL_MODE cull, D3D12_BLEND_DESC blend, D3D12_DEPTH_STENCIL_DESC depth,
        ComPtr<ID3D12PipelineState>& out_pso
    ) -> bool {
        pso.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pso.InputLayout = {layout, layout_cnt};
        pso.RasterizerState = gbuf_raster(cull);
        pso.BlendState = blend;
        pso.DepthStencilState = depth;
        return SUCCEEDED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&out_pso)));
    };

    const auto op_b = gbuf_opaque_blend();
    const auto d_rw = gbuf_depth(true, true, D3D12_COMPARISON_FUNC_LESS);
    const auto d_ro = gbuf_depth(true, false, D3D12_COMPARISON_FUNC_LESS);
    const auto d_sky = gbuf_depth(true, false, D3D12_COMPARISON_FUNC_LESS_EQUAL);

    bool ok = true;
    ok = ok && make_pso(vs_st.Get(), ps_op.Get(), dyn_layout.data(), 5u, D3D12_CULL_MODE_BACK, op_b, d_rw, pso_gbuf_opaque_static_);
    ok = ok && make_pso(vs_st.Get(), ps_at.Get(), dyn_layout.data(), 5u, D3D12_CULL_MODE_BACK, op_b, d_rw, pso_gbuf_alphatest_static_);
    ok = ok && make_pso(vs_dy.Get(), ps_op.Get(), dyn_layout.data(), 6u, D3D12_CULL_MODE_BACK, op_b, d_rw, pso_gbuf_opaque_dynamic_);
    ok = ok && make_pso(vs_dy.Get(), ps_at.Get(), dyn_layout.data(), 6u, D3D12_CULL_MODE_BACK, op_b, d_rw, pso_gbuf_alphatest_dynamic_);
    ok = ok && make_pso(vs_dy.Get(), ps_op.Get(), dyn_layout.data(), 6u, D3D12_CULL_MODE_NONE, op_b, d_rw, pso_gbuf_nocull_dynamic_);
    ok = ok && make_pso(vs_dy.Get(), ps_at.Get(), dyn_layout.data(), 6u, D3D12_CULL_MODE_NONE, op_b, d_rw, pso_gbuf_alphatest_nocull_dynamic_);
    ok = ok && make_pso(vs_dy.Get(), ps_tr.Get(), dyn_layout.data(), 6u, D3D12_CULL_MODE_NONE, gbuf_translucent_blend(false), d_ro, pso_gbuf_translucent_);
    ok = ok && make_pso(vs_dy.Get(), ps_tr.Get(), dyn_layout.data(), 6u, D3D12_CULL_MODE_NONE, gbuf_translucent_blend(true), d_ro, pso_gbuf_additive_);
    ok = ok && make_pso(vs_sky.Get(), ps_sky.Get(), sky_layout.data(), 2u, D3D12_CULL_MODE_NONE, op_b, d_sky, pso_gbuf_skybox_);
    ok = ok && make_pso(vs_vm.Get(), ps_vm.Get(), dyn_layout.data(), 5u, D3D12_CULL_MODE_NONE, op_b, d_rw, pso_gbuf_viewmodel_);
    gbuffer_pipelines_ready_ = ok;
    return ok;
}

bool Dx12RtContext::create_compute_root_signature() {
    if (rt_compute_root_sig_) return true;
    if (device_ == nullptr) return false;

    D3D12_STATIC_SAMPLER_DESC samplers[2]{};
    for (u32 i = 0u; i < 2u; ++i) {
        samplers[i].Filter = (i == 0u) ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
        samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
        samplers[i].ShaderRegister = i;
        samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }

    D3D12_FEATURE_DATA_ROOT_SIGNATURE feat{D3D_ROOT_SIGNATURE_VERSION_1_1};
    const bool use_v11 = SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_ROOT_SIGNATURE, &feat, sizeof(feat))) &&
                         feat.HighestVersion >= D3D_ROOT_SIGNATURE_VERSION_1_1;

    ComPtr<ID3DBlob> sig_blob, err_blob;
    if (use_v11) {
        const D3D12_DESCRIPTOR_RANGE1 r_srv{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kRtPassSrvCount, 3u, 0u, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE, 0u};
        const D3D12_DESCRIPTOR_RANGE1 r_uav{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, kRtPassUavCount, 0u, 0u, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE, 0u};
        std::array<D3D12_ROOT_PARAMETER1, 7> rp{};
        rp[0] = {D3D12_ROOT_PARAMETER_TYPE_CBV, {}, D3D12_SHADER_VISIBILITY_ALL};
        rp[0].Descriptor = {0u, 0u, D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE};
        rp[1] = {D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, {}, D3D12_SHADER_VISIBILITY_ALL};
        rp[1].Constants = {1u, 0u, sizeof(RtDispatchPushConstants) / 4u};
        rp[2] = {D3D12_ROOT_PARAMETER_TYPE_SRV, {}, D3D12_SHADER_VISIBILITY_ALL};
        rp[2].Descriptor = {0u, 0u, D3D12_ROOT_DESCRIPTOR_FLAG_NONE};
        rp[3] = {D3D12_ROOT_PARAMETER_TYPE_SRV, {}, D3D12_SHADER_VISIBILITY_ALL};
        rp[3].Descriptor = {1u, 0u, D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE};
        rp[4] = {D3D12_ROOT_PARAMETER_TYPE_SRV, {}, D3D12_SHADER_VISIBILITY_ALL};
        rp[4].Descriptor = {2u, 0u, D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE};
        rp[5] = {D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, {}, D3D12_SHADER_VISIBILITY_ALL};
        rp[5].DescriptorTable = {1u, &r_srv};
        rp[6] = {D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, {}, D3D12_SHADER_VISIBILITY_ALL};
        rp[6].DescriptorTable = {1u, &r_uav};

        D3D12_VERSIONED_ROOT_SIGNATURE_DESC vd{};
        vd.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
        vd.Desc_1_1 = {static_cast<UINT>(rp.size()), rp.data(), 2u, samplers, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        if (FAILED(D3D12SerializeVersionedRootSignature(&vd, &sig_blob, &err_blob))) return false;
    } else {
        const D3D12_DESCRIPTOR_RANGE r_srv{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kRtPassSrvCount, 3u, 0u, 0u};
        const D3D12_DESCRIPTOR_RANGE r_uav{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, kRtPassUavCount, 0u, 0u, 0u};
        std::array<D3D12_ROOT_PARAMETER, 7> rp{};
        rp[0] = {D3D12_ROOT_PARAMETER_TYPE_CBV, {}, D3D12_SHADER_VISIBILITY_ALL};             rp[0].Descriptor = {0u, 0u};
        rp[1] = {D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, {}, D3D12_SHADER_VISIBILITY_ALL}; rp[1].Constants = {1u, 0u, sizeof(RtDispatchPushConstants) / 4u};
        rp[2] = {D3D12_ROOT_PARAMETER_TYPE_SRV, {}, D3D12_SHADER_VISIBILITY_ALL};             rp[2].Descriptor = {0u, 0u};
        rp[3] = {D3D12_ROOT_PARAMETER_TYPE_SRV, {}, D3D12_SHADER_VISIBILITY_ALL};             rp[3].Descriptor = {1u, 0u};
        rp[4] = {D3D12_ROOT_PARAMETER_TYPE_SRV, {}, D3D12_SHADER_VISIBILITY_ALL};             rp[4].Descriptor = {2u, 0u};
        rp[5] = {D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, {}, D3D12_SHADER_VISIBILITY_ALL}; rp[5].DescriptorTable = {1u, &r_srv};
        rp[6] = {D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, {}, D3D12_SHADER_VISIBILITY_ALL}; rp[6].DescriptorTable = {1u, &r_uav};

        const D3D12_ROOT_SIGNATURE_DESC rsd{static_cast<UINT>(rp.size()), rp.data(), 2u, samplers, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig_blob, &err_blob))) return false;
    }

    return SUCCEEDED(device_->CreateRootSignature(
        0u, sig_blob->GetBufferPointer(), sig_blob->GetBufferSize(), IID_PPV_ARGS(&rt_compute_root_sig_)
    ));
}

bool Dx12RtContext::build_compute_pipelines(
    std::span<const u8> lighting_dxil,
    std::span<const u8> temporal_dxil,
    std::span<const u8> atrous_dxil,
    std::span<const u8> composite_dxil
) {
    if (device_ == nullptr || !create_compute_root_signature()) {
        return false;
    }
    auto make_cs = [&](std::span<const u8> dxil, ComPtr<ID3D12PipelineState>& out_pso, const char* name) -> bool {
        out_pso.Reset();
        if (dxil.empty()) return true;
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rt_compute_root_sig_.Get();
        d.CS = {dxil.data(), dxil.size()};
        if (FAILED(device_->CreateComputePipelineState(&d, IID_PPV_ARGS(&out_pso)))) {
            core::log_error("RHI/DX12/RT", std::string("Failed to create RT compute PSO: ") + name);
            return false;
        }
        return true;
    };

    bool ok = true;
    if (dxr11_supported_ && !lighting_dxil.empty()) {
        ok = ok && make_cs(lighting_dxil, pso_rt_lighting_, "rt_lighting");
    } else {
        pso_rt_lighting_.Reset();
    }
    ok = ok && make_cs(temporal_dxil, pso_rt_svgf_temporal_, "rt_svgf_temporal");
    ok = ok && make_cs(atrous_dxil, pso_rt_svgf_atrous_, "rt_svgf_atrous");

    if (!composite_dxil.empty()) {
        ok = ok && make_cs(composite_dxil, pso_rt_composite_debug_, "rt_composite_debug");
    } else {
        ComPtr<ID3DBlob> cs_blob;
        if (!compile_rt_hlsl(kRtCompositeDebugCsHlslSource, "main", "cs_5_0", cs_blob)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rt_compute_root_sig_.Get();
        d.CS = {cs_blob->GetBufferPointer(), cs_blob->GetBufferSize()};
        ok = ok && SUCCEEDED(device_->CreateComputePipelineState(&d, IID_PPV_ARGS(&pso_rt_composite_debug_)));
    }
    return ok;
}

void Dx12RtContext::begin_gbuffer_pass(
    ID3D12GraphicsCommandList* cmd,
    u32 frame_idx,
    const RtGbufferFrameCB& frame_cb
) {
    if (cmd == nullptr || !targets_ready_ || !gbuffer_pipelines_ready_) return;
    const u32 slot = frame_idx % kRtMaxFramesInFlight;
    if (gbuffer_cb_mapped_[slot] != nullptr) {
        std::memcpy(gbuffer_cb_mapped_[slot], &frame_cb, sizeof(RtGbufferFrameCB));
    }

    BarrierBatch b;
    b.transition(depth_hw_, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    b.transition_many(
        {&world_normal_roughness_, &diffuse_albedo_, &specular_albedo_, &linear_depth_,
         &motion_vectors_, &reactive_mask_, &transparency_mask_, &scene_color_hdr_},
        D3D12_RESOURCE_STATE_RENDER_TARGET
    );
    b.flush(cmd);

    const f32 clr_norm[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    const f32 clr_zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const f32 clr_far[4]  = {frame_cb.camera_params[0], 0.0f, 0.0f, 0.0f};
    cmd->ClearRenderTargetView(rtv_cpu(kRtRtvWorldNormalRoughness), clr_norm, 0u, nullptr);
    cmd->ClearRenderTargetView(rtv_cpu(kRtRtvDiffuseAlbedo), clr_zero, 0u, nullptr);
    cmd->ClearRenderTargetView(rtv_cpu(kRtRtvSpecularAlbedo), clr_zero, 0u, nullptr);
    cmd->ClearRenderTargetView(rtv_cpu(kRtRtvLinearDepth), clr_far, 0u, nullptr);
    cmd->ClearRenderTargetView(rtv_cpu(kRtRtvMotionVectors), clr_zero, 0u, nullptr);
    cmd->ClearRenderTargetView(rtv_cpu(kRtRtvReactiveMask), clr_zero, 0u, nullptr);
    cmd->ClearRenderTargetView(rtv_cpu(kRtRtvTransparencyMask), clr_zero, 0u, nullptr);
    cmd->ClearRenderTargetView(rtv_cpu(kRtRtvSceneColorHdr), clr_norm, 0u, nullptr);

    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsv_cpu(kRtDsvWorld);
    cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0u, 0u, nullptr);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv0 = rtv_cpu(kRtRtvWorldNormalRoughness);
    cmd->OMSetRenderTargets(kRtGbufferMrtCount, &rtv0, TRUE, &dsv);

    const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<f32>(render_w_), static_cast<f32>(render_h_), 0.0f, 1.0f};
    const D3D12_RECT sc{0, 0, static_cast<LONG>(render_w_), static_cast<LONG>(render_h_)};
    cmd->RSSetViewports(1u, &vp);
    cmd->RSSetScissorRects(1u, &sc);

    cmd->SetGraphicsRootSignature(gbuffer_root_sig_.Get());
    cmd->SetGraphicsRootConstantBufferView(0u, gbuffer_cb_[slot]->GetGPUVirtualAddress());
    if (const D3D12_GPU_VIRTUAL_ADDRESS mat_va = materials_gpu_va(); mat_va != 0u) {
        cmd->SetGraphicsRootShaderResourceView(4u, mat_va);
    }
}

void Dx12RtContext::begin_viewmodel_gbuffer_pass(ID3D12GraphicsCommandList* cmd, u32 frame_idx) {
    if (cmd == nullptr || !targets_ready_ || !gbuffer_pipelines_ready_) return;
    const u32 slot = frame_idx % kRtMaxFramesInFlight;
    BarrierBatch b;
    b.transition(vm_depth_hw_, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    b.flush(cmd);

    const D3D12_CPU_DESCRIPTOR_HANDLE vm_dsv = dsv_cpu(kRtDsvViewmodel);
    cmd->ClearDepthStencilView(vm_dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0u, 0u, nullptr);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv0 = rtv_cpu(kRtRtvWorldNormalRoughness);
    cmd->OMSetRenderTargets(kRtGbufferMrtCount, &rtv0, TRUE, &vm_dsv);
    cmd->SetGraphicsRootSignature(gbuffer_root_sig_.Get());
    cmd->SetGraphicsRootConstantBufferView(0u, gbuffer_cb_[slot]->GetGPUVirtualAddress());
    if (const D3D12_GPU_VIRTUAL_ADDRESS mat_va = materials_gpu_va(); mat_va != 0u) {
        cmd->SetGraphicsRootShaderResourceView(4u, mat_va);
    }
}

void Dx12RtContext::end_gbuffer_pass(ID3D12GraphicsCommandList* cmd) {
    if (cmd == nullptr || !targets_ready_) return;
    BarrierBatch b;
    b.transition_many(
        {&depth_hw_, &vm_depth_hw_, &world_normal_roughness_, &diffuse_albedo_, &specular_albedo_,
         &linear_depth_, &motion_vectors_, &reactive_mask_, &transparency_mask_, &scene_color_hdr_},
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
    );
    b.flush(cmd);
}

namespace {

[[nodiscard]] RtDispatchPushConstants make_rt_push_constants(
    const RtPassDispatchParams& params,
    u32 render_w,
    u32 render_h,
    u32 display_w,
    u32 display_h,
    u32 light_count,
    u32 material_count,
    u32 history_parity,
    bool tlas_ready,
    bool has_sun_light
) noexcept {
    RtDispatchPushConstants pc{};
    pc.render_width = render_w;
    pc.render_height = render_h;
    pc.display_width = display_w;
    pc.display_height = display_h;
    pc.rt_mode = static_cast<u32>(params.config.mode);
    pc.debug_view = static_cast<u32>(params.config.debug_view);
    pc.frame_counter = params.frame_counter;
    pc.light_count = light_count;
    pc.material_count = material_count;
    pc.history_parity = history_parity;
    pc.pre_exposure = std::clamp(params.config.pre_exposure, 1e-4f, 65536.0f);
    pc.camera_near = params.camera_near;
    pc.camera_far = params.camera_far;
    pc.mip_lod_bias = params.mip_lod_bias;
    pc.feature_flags =
        (params.config.shadows ? kRtFlagShadows : 0u) |
        (params.config.reflections ? kRtFlagReflections : 0u) |
        (params.config.ao ? kRtFlagAo : 0u) |
        (params.config.gi ? kRtFlagGi : 0u) |
        (params.config.emissive ? kRtFlagEmissive : 0u) |
        (params.reset_history ? kRtFlagResetHistory : 0u) |
        (tlas_ready ? kRtFlagHasTlas : 0u) |
        (has_sun_light ? kRtFlagHasSun : 0u);
    return pc;
}

struct RtSvgfCompositeTargets {
    u32 render_w = 0u;
    u32 render_h = 0u;
    u32 display_w = 0u;
    u32 display_h = 0u;
    u32* svgf_history_parity = nullptr;
    ID3D12PipelineState* pso_temporal = nullptr;
    ID3D12PipelineState* pso_atrous = nullptr;
    ID3D12PipelineState* pso_composite = nullptr;
    D3D12_GPU_DESCRIPTOR_HANDLE heap_gpu_start{};
    UINT srv_uav_inc = 0u;
    RtTrackedTexture* linear_depth = nullptr;
    RtTrackedTexture* motion_vectors = nullptr;
    RtTrackedTexture* world_normal_roughness = nullptr;
    RtTrackedTexture* diffuse_albedo = nullptr;
    RtTrackedTexture* specular_albedo = nullptr;
    RtTrackedTexture* specular_hit_distance = nullptr;
    RtTrackedTexture* reactive_mask = nullptr;
    RtTrackedTexture* transparency_mask = nullptr;
    RtTrackedTexture* raw_noisy_diffuse = nullptr;
    RtTrackedTexture* raw_noisy_specular = nullptr;
    RtTrackedTexture* svgf_history_diffuse = nullptr;
    RtTrackedTexture* svgf_history_specular = nullptr;
    RtTrackedTexture* svgf_moments = nullptr;
    RtTrackedTexture* svgf_atrous_diffuse = nullptr;
    RtTrackedTexture* svgf_atrous_specular = nullptr;
    RtTrackedTexture* scene_color_hdr = nullptr;
    RtTrackedTexture* upscaled_color_hdr = nullptr;
    RtTrackedTexture* hudless_color = nullptr;
};

void dispatch_svgf_and_composite(
    ID3D12GraphicsCommandList4* cmd,
    const RtPassDispatchParams& params,
    u32 slot,
    bool run_svgf,
    bool pre_upscaler_compose,
    bool lighting_ran,
    RtDispatchPushConstants& pc,
    const RtSvgfCompositeTargets& t
) {
    (void)params;
    (void)slot;
    const u32 rgx = div_round_up(t.render_w, 8u), rgy = div_round_up(t.render_h, 8u);
    const u32 dgx = div_round_up(t.display_w, 8u), dgy = div_round_up(t.display_h, 8u);
    auto bind_tbl = [&](u32 tbl) noexcept {
        const UINT64 base = static_cast<UINT64>(tbl * kRtPassTableStride);
        D3D12_GPU_DESCRIPTOR_HANDLE srv_h = t.heap_gpu_start;
        srv_h.ptr += base * static_cast<UINT64>(t.srv_uav_inc);
        D3D12_GPU_DESCRIPTOR_HANDLE uav_h = srv_h;
        uav_h.ptr += static_cast<UINT64>(kRtPassSrvCount) * static_cast<UINT64>(t.srv_uav_inc);
        cmd->SetComputeRootDescriptorTable(5u, srv_h);
        cmd->SetComputeRootDescriptorTable(6u, uav_h);
    };

    BarrierBatch b;
    const bool do_svgf = run_svgf && lighting_ran && (t.pso_temporal != nullptr) && (t.pso_atrous != nullptr);

    if (do_svgf) {
        const u32 r_idx = (*t.svgf_history_parity) & 1u;
        const u32 w_idx = 1u - r_idx;

        b.transition_many(
            {t.raw_noisy_diffuse, t.raw_noisy_specular, t.specular_hit_distance,
             &t.svgf_history_diffuse[r_idx], &t.svgf_history_specular[r_idx], &t.svgf_moments[r_idx]},
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );
        b.transition_many(
            {&t.svgf_history_diffuse[w_idx], &t.svgf_history_specular[w_idx],
             &t.svgf_moments[w_idx], &t.svgf_atrous_diffuse[0]},
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS
        );
        b.flush(cmd);

        pc.pass_param = 0u;
        pc.history_parity = r_idx;
        cmd->SetPipelineState(t.pso_temporal);
        cmd->SetComputeRoot32BitConstants(1u, sizeof(RtDispatchPushConstants) / 4u, &pc, 0u);
        bind_tbl((r_idx == 0u) ? kRtTableSvgfTemporalP0 : kRtTableSvgfTemporalP1);
        cmd->Dispatch(rgx, rgy, 1u);

        b.uav(t.svgf_history_diffuse[w_idx].resource.Get());
        b.uav(t.svgf_history_specular[w_idx].resource.Get());
        b.uav(t.svgf_moments[w_idx].resource.Get());
        b.uav(t.svgf_atrous_diffuse[0].resource.Get());
        b.transition_many(
            {&t.svgf_history_diffuse[w_idx], &t.svgf_history_specular[w_idx], &t.svgf_moments[w_idx]},
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );
        b.flush(cmd);

        // 5-Iteration Edge-Stopping A-Trous Spatial Filter (steps 1, 2, 4, 8, 16 -> output in atrous[0])
        cmd->SetPipelineState(t.pso_atrous);
        const std::array<u32, 5> steps = {1u, 2u, 4u, 8u, 16u};
        const std::array<u32, 5> tbls = {
            (w_idx == 0u) ? kRtTableSvgfAtrousIter0H0 : kRtTableSvgfAtrousIter0H1,
            (w_idx == 0u) ? kRtTableSvgfAtrousIter1H0 : kRtTableSvgfAtrousIter1H1,
            (w_idx == 0u) ? kRtTableSvgfAtrousIter2H0 : kRtTableSvgfAtrousIter2H1,
            (w_idx == 0u) ? kRtTableSvgfAtrousIter1H0 : kRtTableSvgfAtrousIter1H1,
            (w_idx == 0u) ? kRtTableSvgfAtrousIter2H0 : kRtTableSvgfAtrousIter2H1
        };
        for (u32 iter = 0u; iter < 5u; ++iter) {
            const u32 out_p = (iter & 1u);
            const u32 in_p = 1u - out_p;
            if (iter > 0u) {
                b.transition_many(
                    {&t.svgf_atrous_diffuse[in_p], &t.svgf_atrous_specular[in_p]},
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
                );
            }
            b.transition_many(
                {&t.svgf_atrous_diffuse[out_p], &t.svgf_atrous_specular[out_p]},
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS
            );
            b.flush(cmd);

            pc.pass_param = steps[iter];
            cmd->SetComputeRoot32BitConstants(1u, sizeof(RtDispatchPushConstants) / 4u, &pc, 0u);
            bind_tbl(tbls[iter]);
            cmd->Dispatch(rgx, rgy, 1u);

            b.uav(t.svgf_atrous_diffuse[out_p].resource.Get());
            b.uav(t.svgf_atrous_specular[out_p].resource.Get());
            b.flush(cmd);
        }
        b.transition_many(
            {&t.svgf_atrous_diffuse[0], &t.svgf_atrous_specular[0]},
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );
        b.flush(cmd);

        *t.svgf_history_parity = w_idx;
        pc.feature_flags |= kRtFlagSvgfActive;
    }

    if (t.pso_composite != nullptr) {
        if (pre_upscaler_compose) {
            pc.feature_flags |= kRtFlagPreUpscalerCompose;
        } else {
            pc.feature_flags &= ~kRtFlagPreUpscalerCompose;
        }

        b.transition_many(
            {t.linear_depth, t.motion_vectors, t.world_normal_roughness, t.diffuse_albedo,
             t.specular_albedo, t.specular_hit_distance, t.reactive_mask, t.transparency_mask,
             t.raw_noisy_diffuse, t.raw_noisy_specular, &t.svgf_atrous_diffuse[0], &t.svgf_atrous_specular[0]},
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );
        b.transition_many(
            {t.scene_color_hdr, t.upscaled_color_hdr, t.hudless_color},
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS
        );
        b.flush(cmd);

        pc.pass_param = 0u;
        cmd->SetPipelineState(t.pso_composite);
        cmd->SetComputeRoot32BitConstants(1u, sizeof(RtDispatchPushConstants) / 4u, &pc, 0u);
        bind_tbl(do_svgf ? kRtTableCompositeSvgf : kRtTableCompositeRaw);
        cmd->Dispatch(pre_upscaler_compose ? rgx : dgx, pre_upscaler_compose ? rgy : dgy, 1u);

        b.uav(t.scene_color_hdr->resource.Get());
        b.uav(t.upscaled_color_hdr->resource.Get());
        b.uav(t.hudless_color->resource.Get());
        b.flush(cmd);
    }
}

} // namespace

bool Dx12RtContext::record_rt_passes_pre_upscale(
    ID3D12GraphicsCommandList4* cmd,
    const RtPassDispatchParams& params,
    bool expect_ai_denoiser,
    bool expect_upscaler
) {
    if (cmd == nullptr || !targets_ready_ || !rt_compute_root_sig_) return false;
    const u32 slot = params.frame_idx % kRtMaxFramesInFlight;
    const bool tlas_ready = has_valid_tlas(slot);
    if (params.reset_history) ++stats_.temporal_reset_count;

    RtFrameConstants fc{};
    std::memcpy(fc.view_proj, params.view_proj.m.data(), sizeof(fc.view_proj));
    std::memcpy(fc.inv_view_proj, params.inv_view_proj.m.data(), sizeof(fc.inv_view_proj));
    std::memcpy(fc.prev_view_proj, params.prev_view_proj.m.data(), sizeof(fc.prev_view_proj));
    const f32 pre_exp = std::clamp(params.config.pre_exposure, 1e-4f, 65536.0f);
    const f32 rw = static_cast<f32>(render_w_), rh = static_cast<f32>(render_h_);
    const f32 dw = static_cast<f32>(display_w_), dh = static_cast<f32>(display_h_);
    auto set4 = [](f32 (&dst)[4], f32 x, f32 y, f32 z, f32 w) noexcept { dst[0] = x; dst[1] = y; dst[2] = z; dst[3] = w; };
    set4(fc.camera_pos_near, params.camera_pos.x, params.camera_pos.y, params.camera_pos.z, params.camera_near);
    set4(fc.camera_fwd_far, params.camera_fwd.x, params.camera_fwd.y, params.camera_fwd.z, params.camera_far);
    set4(fc.camera_right_fov, params.camera_right.x, params.camera_right.y, params.camera_right.z, params.camera_fov_y_rad);
    set4(fc.camera_up_aspect, params.camera_up.x, params.camera_up.y, params.camera_up.z, params.camera_aspect);
    set4(fc.sky_ambient_time, sky_ambient_linear_.x, sky_ambient_linear_.y, sky_ambient_linear_.z, params.time_seconds);
    set4(fc.sun_dir_has_sun, sun_direction_yup_.x, sun_direction_yup_.y, sun_direction_yup_.z, has_sun_light_ ? 1.0f : 0.0f);
    set4(fc.sun_color_pre_exp, sun_color_linear_.x, sun_color_linear_.y, sun_color_linear_.z, pre_exp);
    set4(fc.jitter_mvec_scale, params.jitter_pixels.x, params.jitter_pixels.y, 1.0f / rw, 1.0f / rh);
    set4(fc.dims_and_inv, rw, rh, 1.0f / rw, 1.0f / rh);
    set4(fc.display_dims_and_inv, dw, dh, 1.0f / dw, 1.0f / dh);
    if (rt_frame_cb_mapped_[slot] != nullptr) {
        std::memcpy(rt_frame_cb_mapped_[slot], &fc, sizeof(RtFrameConstants));
    }

    RtDispatchPushConstants pc = make_rt_push_constants(
        params, render_w_, render_h_, display_w_, display_h_,
        frame_lights_count_[slot], material_count_, svgf_history_parity_, tlas_ready, has_sun_light_
    );

    ID3D12DescriptorHeap* heaps[1] = {rt_srv_uav_heap_.Get()};
    cmd->SetDescriptorHeaps(1u, heaps);
    cmd->SetComputeRootSignature(rt_compute_root_sig_.Get());
    cmd->SetComputeRootConstantBufferView(0u, rt_frame_cb_[slot]->GetGPUVirtualAddress());
    if (tlas_ready) cmd->SetComputeRootShaderResourceView(2u, tlas_[slot]->GetGPUVirtualAddress());
    if (const auto va = materials_gpu_va(); va != 0u) cmd->SetComputeRootShaderResourceView(3u, va);
    if (const auto va = frame_lights_gpu_va(slot); va != 0u) cmd->SetComputeRootShaderResourceView(4u, va);

    BarrierBatch b;

    // Pass 1: Inline RayQuery RT Lighting (Shadows, Reflections, RTAO, 1-bounce GI)
    bool lighting_ran = false;
    if (pso_rt_lighting_ && dxr11_supported_ && tlas_ready && params.config.mode != RayTracingMode::Off) {
        b.transition_many(
            {&depth_hw_, &linear_depth_, &world_normal_roughness_, &diffuse_albedo_, &specular_albedo_,
             &reactive_mask_, &transparency_mask_, &scene_color_hdr_, &motion_vectors_,
             &prev_linear_depth_, &prev_world_normal_roughness_},
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );
        b.transition_many(
            {&raw_noisy_diffuse_, &raw_noisy_specular_, &specular_hit_distance_},
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS
        );
        b.flush(cmd);

        pc.pass_param = tri_surface_count_;
        const u32 base = kRtTableLighting * kRtPassTableStride;
        cmd->SetPipelineState(pso_rt_lighting_.Get());
        cmd->SetComputeRoot32BitConstants(1u, sizeof(RtDispatchPushConstants) / 4u, &pc, 0u);
        cmd->SetComputeRootDescriptorTable(5u, srv_uav_gpu(base));
        cmd->SetComputeRootDescriptorTable(6u, srv_uav_gpu(base + kRtPassSrvCount));
        cmd->Dispatch(div_round_up(render_w_, 8u), div_round_up(render_h_, 8u), 1u);

        b.uav(raw_noisy_diffuse_.resource.Get());
        b.uav(raw_noisy_specular_.resource.Get());
        b.uav(specular_hit_distance_.resource.Get());
        b.flush(cmd);
        lighting_ran = true;
    }

    const bool run_svgf = !expect_ai_denoiser &&
        (params.active_denoiser == RtDenoiserBackend::Svgf) &&
        lighting_ran && pso_rt_svgf_temporal_ && pso_rt_svgf_atrous_;
    const bool pre_upscaler_compose = (expect_ai_denoiser || expect_upscaler) &&
        (params.config.debug_view == RayTracingDebugView::Off);

    const RtSvgfCompositeTargets targets{
        render_w_, render_h_, display_w_, display_h_, &svgf_history_parity_,
        pso_rt_svgf_temporal_.Get(), pso_rt_svgf_atrous_.Get(), pso_rt_composite_debug_.Get(),
        rt_srv_uav_heap_->GetGPUDescriptorHandleForHeapStart(), rt_srv_uav_inc_,
        &linear_depth_, &motion_vectors_, &world_normal_roughness_, &diffuse_albedo_,
        &specular_albedo_, &specular_hit_distance_, &reactive_mask_, &transparency_mask_,
        &raw_noisy_diffuse_, &raw_noisy_specular_, svgf_history_diffuse_.data(), svgf_history_specular_.data(),
        svgf_moments_.data(), svgf_atrous_diffuse_.data(), svgf_atrous_specular_.data(),
        &scene_color_hdr_, &upscaled_color_hdr_, &hudless_color_
    };
    dispatch_svgf_and_composite(cmd, params, slot, run_svgf, pre_upscaler_compose, lighting_ran, pc, targets);

    if (expect_ai_denoiser || expect_upscaler) {
        b.transition_many(
            {&depth_hw_, &linear_depth_, &motion_vectors_, &world_normal_roughness_,
             &diffuse_albedo_, &specular_albedo_, &specular_hit_distance_,
             &reactive_mask_, &transparency_mask_, &scene_color_hdr_, &hudless_color_},
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        );
        b.transition(upscaled_color_hdr_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        b.flush(cmd);
    }

    return lighting_ran;
}

void Dx12RtContext::record_rt_post_upscaler_tonemap(
    ID3D12GraphicsCommandList4* cmd,
    const RtPassDispatchParams& params
) {
    if (cmd == nullptr || !targets_ready_ || !rt_compute_root_sig_ ||
        !pso_rt_composite_debug_ || params.config.debug_view != RayTracingDebugView::Off) {
        return;
    }
    const u32 slot = params.frame_idx % kRtMaxFramesInFlight;
    const bool tlas_ready = has_valid_tlas(slot);

    ID3D12DescriptorHeap* heaps[1] = {rt_srv_uav_heap_.Get()};
    cmd->SetDescriptorHeaps(1u, heaps);
    cmd->SetComputeRootSignature(rt_compute_root_sig_.Get());
    cmd->SetComputeRootConstantBufferView(0u, rt_frame_cb_[slot]->GetGPUVirtualAddress());
    if (tlas_ready) cmd->SetComputeRootShaderResourceView(2u, tlas_[slot]->GetGPUVirtualAddress());
    if (const auto va = materials_gpu_va(); va != 0u) cmd->SetComputeRootShaderResourceView(3u, va);
    if (const auto va = frame_lights_gpu_va(slot); va != 0u) cmd->SetComputeRootShaderResourceView(4u, va);

    BarrierBatch b;
    b.transition_many(
        {&linear_depth_, &motion_vectors_, &world_normal_roughness_, &diffuse_albedo_,
         &specular_albedo_, &specular_hit_distance_, &reactive_mask_, &transparency_mask_,
         &raw_noisy_diffuse_, &raw_noisy_specular_, &upscaled_color_hdr_, &scene_color_hdr_},
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
    );
    b.transition(hudless_color_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    b.flush(cmd);

    RtDispatchPushConstants pc = make_rt_push_constants(
        params, render_w_, render_h_, display_w_, display_h_,
        frame_lights_count_[slot], material_count_, svgf_history_parity_, tlas_ready, has_sun_light_
    );
    pc.feature_flags |= kRtFlagToneMapUpscaled;
    pc.pass_param = 0u;

    const u32 base = kRtTableCompositeUpscaled * kRtPassTableStride;
    cmd->SetPipelineState(pso_rt_composite_debug_.Get());
    cmd->SetComputeRoot32BitConstants(1u, sizeof(RtDispatchPushConstants) / 4u, &pc, 0u);
    cmd->SetComputeRootDescriptorTable(5u, srv_uav_gpu(base));
    cmd->SetComputeRootDescriptorTable(6u, srv_uav_gpu(base + kRtPassSrvCount));
    cmd->Dispatch(div_round_up(display_w_, 8u), div_round_up(display_h_, 8u), 1u);

    b.uav(hudless_color_.resource.Get());
    b.flush(cmd);
}

void Dx12RtContext::record_rt_svgf_fallback(
    ID3D12GraphicsCommandList4* cmd,
    const RtPassDispatchParams& params
) {
    if (cmd == nullptr || !targets_ready_ || !rt_compute_root_sig_) return;
    const u32 slot = params.frame_idx % kRtMaxFramesInFlight;
    const bool tlas_ready = has_valid_tlas(slot);

    ID3D12DescriptorHeap* heaps[1] = {rt_srv_uav_heap_.Get()};
    cmd->SetDescriptorHeaps(1u, heaps);
    cmd->SetComputeRootSignature(rt_compute_root_sig_.Get());
    cmd->SetComputeRootConstantBufferView(0u, rt_frame_cb_[slot]->GetGPUVirtualAddress());
    if (tlas_ready) cmd->SetComputeRootShaderResourceView(2u, tlas_[slot]->GetGPUVirtualAddress());
    if (const auto va = materials_gpu_va(); va != 0u) cmd->SetComputeRootShaderResourceView(3u, va);
    if (const auto va = frame_lights_gpu_va(slot); va != 0u) cmd->SetComputeRootShaderResourceView(4u, va);

    RtDispatchPushConstants pc = make_rt_push_constants(
        params, render_w_, render_h_, display_w_, display_h_,
        frame_lights_count_[slot], material_count_, svgf_history_parity_, tlas_ready, has_sun_light_
    );

    const RtSvgfCompositeTargets targets{
        render_w_, render_h_, display_w_, display_h_, &svgf_history_parity_,
        pso_rt_svgf_temporal_.Get(), pso_rt_svgf_atrous_.Get(), pso_rt_composite_debug_.Get(),
        rt_srv_uav_heap_->GetGPUDescriptorHandleForHeapStart(), rt_srv_uav_inc_,
        &linear_depth_, &motion_vectors_, &world_normal_roughness_, &diffuse_albedo_,
        &specular_albedo_, &specular_hit_distance_, &reactive_mask_, &transparency_mask_,
        &raw_noisy_diffuse_, &raw_noisy_specular_, svgf_history_diffuse_.data(), svgf_history_specular_.data(),
        svgf_moments_.data(), svgf_atrous_diffuse_.data(), svgf_atrous_specular_.data(),
        &scene_color_hdr_, &upscaled_color_hdr_, &hudless_color_
    };
    dispatch_svgf_and_composite(cmd, params, slot, true, false, true, pc, targets);
}

void Dx12RtContext::record_rt_history_snapshot(ID3D12GraphicsCommandList4* cmd) {
    if (cmd == nullptr || !targets_ready_) return;
    BarrierBatch b;
    b.transition_many({&linear_depth_, &world_normal_roughness_}, D3D12_RESOURCE_STATE_COPY_SOURCE);
    b.transition_many({&prev_linear_depth_, &prev_world_normal_roughness_}, D3D12_RESOURCE_STATE_COPY_DEST);
    b.flush(cmd);
    cmd->CopyResource(prev_linear_depth_.resource.Get(), linear_depth_.resource.Get());
    cmd->CopyResource(prev_world_normal_roughness_.resource.Get(), world_normal_roughness_.resource.Get());
    b.transition_many(
        {&linear_depth_, &prev_linear_depth_, &world_normal_roughness_, &prev_world_normal_roughness_},
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
    );
    b.flush(cmd);
}

void Dx12RtContext::record_rt_passes(ID3D12GraphicsCommandList4* cmd, const RtPassDispatchParams& params) {
    (void)record_rt_passes_pre_upscale(cmd, params, false, false);
    record_rt_history_snapshot(cmd);
}

void Dx12RtContext::copy_hudless_to_backbuffer(
    ID3D12GraphicsCommandList* cmd,
    ID3D12Resource* back_buffer,
    D3D12_RESOURCE_STATES back_buffer_before,
    D3D12_RESOURCE_STATES back_buffer_after
) {
    if (cmd == nullptr || back_buffer == nullptr || !hudless_color_.resource) return;
    BarrierBatch b;
    b.transition(hudless_color_, D3D12_RESOURCE_STATE_COPY_SOURCE);
    b.transition_raw(back_buffer, back_buffer_before, D3D12_RESOURCE_STATE_COPY_DEST);
    b.flush(cmd);
    cmd->CopyResource(back_buffer, hudless_color_.resource.Get());
    b.transition(hudless_color_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    b.transition_raw(back_buffer, D3D12_RESOURCE_STATE_COPY_DEST, back_buffer_after);
    b.flush(cmd);
}

} // namespace gsr::rhi::dx12

#endif // defined(_WIN32) && defined(GSR_HAS_DX12) && GSR_HAS_DX12
