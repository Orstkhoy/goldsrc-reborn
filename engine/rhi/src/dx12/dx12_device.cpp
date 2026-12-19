#include "dx12/dx12_device_internal.hpp"
#if defined(GSR_HAS_DXIL_SHADERS) && GSR_HAS_DXIL_SHADERS
#include "rt_lighting_dxil.hpp"
#include "rt_svgf_temporal_dxil.hpp"
#include "rt_svgf_atrous_dxil.hpp"
#include "rt_composite_debug_dxil.hpp"
#endif

#if !defined(_WIN32) || !defined(GSR_HAS_DX12) || !GSR_HAS_DX12

namespace gsr::rhi {

Result<std::unique_ptr<Device>> create_dx12_device(const DeviceCreateDesc& desc) {
    (void)desc;
    return Error{"DirectX 12 backend is only available on Windows builds."};
}

} // namespace gsr::rhi

#else

namespace gsr::rhi::dx12_detail {

Dx12Device::~Dx12Device() {
    shutdown();
}

[[nodiscard]] Result<bool> Dx12Device::initialize(const DeviceCreateDesc& desc) {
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

    // Probe DXR hardware support (ID3D12Device5 + D3D12_RAYTRACING_TIER_1_1 for Inline RayQuery).
    info_.rt_caps = {};
    info_.rt_caps.compiled_dxil_rt_shaders = is_dxil_rt_shaders_compiled_in();
    info_.rt_caps.compiled_vk_rt_shaders = is_vk_rt_shaders_compiled_in();
    if (SUCCEEDED(device_.As(&device5_))) {
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 opts5{};
        if (SUCCEEDED(device_->CheckFeatureSupport(
                D3D12_FEATURE_D3D12_OPTIONS5, &opts5, sizeof(opts5)))) {
            if (opts5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1) {
                info_.rt_caps.hardware_supported = true;
                info_.rt_caps.inline_ray_query_supported = true;
                info_.rt_caps.pipeline_rt_supported = true;
                info_.rt_caps.dxr_tier = 11u;
            } else if (opts5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_0) {
                info_.rt_caps.hardware_supported = true;
                info_.rt_caps.inline_ray_query_supported = false;
                info_.rt_caps.pipeline_rt_supported = true;
                info_.rt_caps.dxr_tier = 10u;
            }
        }
    }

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
    (void)command_list_.As(&command_list4_);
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

    // Initialize runtime Streamline/FidelityFX upscaler probe BEFORE swapchain creation
    // so Streamline hooks the DX12 device and can upgrade the DXGI swapchain.
    upscalers_.initialize(BackendType::DirectX12, device_.Get(), chosen_adapter.Get(), info_.rt_caps);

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

    // Initialize zero-VRAM-idle DX12 DXR 1.1 RT context
    (void)rt_ctx_.initialize(device5_.Get(), info_.rt_caps.inline_ray_query_supported);

    const char* dxr_label = (info_.rt_caps.dxr_tier >= 11u)
        ? " | DXR Tier 1.1 (Inline RayQuery)"
        : ((info_.rt_caps.dxr_tier >= 10u) ? " | DXR Tier 1.0 (No Inline RayQuery)" : " | No Hardware DXR");
    core::log_info(
        "RHI/DX12",
        "Initialized native DirectX 12 device on " + info_.adapter_name +
        (allow_tearing_ ? " (tearing enabled)" : " (standard flip)") +
        " | Native DirectX 12" + dxr_label + " | " + upscalers_.diagnostic_summary()
    );
    return true;
}

void Dx12Device::resize(u32 width, u32 height) {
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
    rt_ctx_.release_targets();
    upscalers_.free_viewport_resources();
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

void Dx12Device::set_vsync(bool enabled) {
    vsync_enabled_ = enabled;
}

void Dx12Device::set_texture_filter(bool linear, f32 anisotropy) {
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

void Dx12Device::set_neural_render_config(const NeuralRenderConfig& cfg) {
    if (neural_config_.enabled != cfg.enabled) {
        wait_idle();
        upscalers_.free_viewport_resources();
        temporal_reset_pending_ = true;
    }
    neural_config_ = cfg;
    upscalers_.set_neural_render_config(cfg);
}

NeuralRenderStatus Dx12Device::neural_render_status() const noexcept {
    return upscalers_.neural_render_status(dlss_nr_last_frame_active_);
}

void Dx12Device::set_ray_tracing_config(const RayTracingConfig& cfg) {
    const bool mode_turned_off = (rt_config_.mode != RayTracingMode::Off && cfg.mode == RayTracingMode::Off);
    const bool structural_change =
        (rt_config_.mode != cfg.mode ||
         rt_config_.debug_view != cfg.debug_view ||
         rt_config_.denoiser != cfg.denoiser ||
         rt_config_.upscaler != cfg.upscaler ||
         rt_config_.upscaler_quality != cfg.upscaler_quality ||
         rt_config_.frame_gen != cfg.frame_gen);
    if (structural_change) {
        temporal_reset_pending_ = true;
        // Drain all in-flight GPU frames BEFORE any target reallocation or Streamline/FSR viewport free!
        // Prevents 0x0000087D (DXGI_ERROR_DEVICE_REMOVED) when toggling RT/denoiser/upscaler settings live.
        if (rt_ctx_.targets_allocated() || rt_config_.mode != RayTracingMode::Off) {
            wait_idle();
            upscalers_.free_viewport_resources();
        }
    }
    rt_config_ = cfg;
    if (mode_turned_off && rt_ctx_.targets_allocated()) {
        rt_ctx_.release_targets();
        upscalers_.free_viewport_resources();
    } else if (cfg.mode != RayTracingMode::Off &&
               info_.rt_caps.inline_ray_query_supported &&
               !rt_compute_psos_loaded_ &&
               rt_ctx_.is_initialized()) {
        const bool gbuf_ok = rt_ctx_.ensure_gbuffer_pipelines();
#if defined(GSR_HAS_DXIL_SHADERS) && GSR_HAS_DXIL_SHADERS
        const bool cs_ok = rt_ctx_.build_compute_pipelines(
            std::span<const u8>(gsr::shaders::kRtLightingDxil.data(), gsr::shaders::kRtLightingDxil.size()),
            std::span<const u8>(gsr::shaders::kRtSvgfTemporalDxil.data(), gsr::shaders::kRtSvgfTemporalDxil.size()),
            std::span<const u8>(gsr::shaders::kRtSvgfAtrousDxil.data(), gsr::shaders::kRtSvgfAtrousDxil.size()),
            std::span<const u8>(gsr::shaders::kRtCompositeDebugDxil.data(), gsr::shaders::kRtCompositeDebugDxil.size())
        );
#else
        const bool cs_ok = rt_ctx_.build_compute_pipelines({}, {}, {}, {});
#endif
        rt_compute_psos_loaded_ = gbuf_ok && cs_ok;
        if (rt_compute_psos_loaded_) {
            core::log_info("RHI/DX12/RT", "Compiled DXR Tier 1.1 RT compute PSOs (lighting/SVGF/composite) + 10 MRT G-buffer PSOs.");
        } else {
            core::log_warn("RHI/DX12/RT", "Failed to compile one or more DX12 RT/G-buffer PSOs; staying in raster fallback.");
        }
    }
}

RayTracingStatus Dx12Device::ray_tracing_status() const noexcept {
    const bool ready = info_.rt_caps.inline_ray_query_supported &&
                       command_list4_ != nullptr &&
                       (rt_config_.mode == RayTracingMode::Off ||
                        (rt_compute_psos_loaded_ &&
                         rt_ctx_.lighting_pipeline_ready() &&
                         rt_ctx_.svgf_pipelines_ready() &&
                         rt_ctx_.compute_pipelines_ready() &&
                         rt_ctx_.gbuffer_pipelines_ready()));
    return build_ray_tracing_status(
        rt_config_,
        info_.rt_caps,
        extent_,
        ready,
        info_.rt_caps.inline_ray_query_supported
            ? (ready ? "DXR 1.1 ACTIVE" : "DX12 RT PSO INIT FAILED")
            : "REQUIRES DXR TIER 1.1 GPU"
    );
}

void Dx12Device::upload_rt_world_scene(const RtWorldSceneUpload& scene) {
    if (!rt_ctx_.is_initialized()) {
        return;
    }
    (void)rt_ctx_.upload_world_scene(
        scene,
        world_vb_[0].Get(),
        static_cast<u32>(sizeof(WorldVertexData)),
        static_cast<u32>(world_vb_cpu_.size())
    );
    temporal_reset_pending_ = true;
}

void Dx12Device::update_rt_frame_motion(const RtFrameMotionData& motion) {
    if (!rt_ctx_.is_initialized()) {
        return;
    }
    rt_ctx_.update_frame_motion(motion, frame_index_);
    if (motion.camera_discontinuity_reset) {
        temporal_reset_pending_ = true;
    }
}

RtSceneStats Dx12Device::rt_scene_stats() const noexcept {
    return rt_ctx_.stats();
}

void Dx12Device::request_temporal_reset() noexcept {
    temporal_reset_pending_ = true;
}

void Dx12Device::wait_idle() {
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

void Dx12Device::shutdown() {
    wait_idle();
    rt_ctx_.shutdown();
    rt_compute_psos_loaded_ = false;
    // Release swapchain (which may be a Streamline proxy) BEFORE slShutdown / FreeLibrary.
    for (u32 i = 0u; i < kFrameCount; ++i) {
        back_buffers_[i].Reset();
    }
    swapchain_.Reset();
    upscalers_.shutdown();
    command_list4_.Reset();
    unmap_buffer_array(world_vb_, world_vb_mapped_);
    unmap_buffer_array(world_ib_, world_ib_mapped_);
    unmap_buffer_array(hud_vb_, hud_vb_mapped_);
    unmap_buffer_array(vm_vb_, vm_vb_mapped_);
    unmap_buffer_array(dyn_ent_vb_, dyn_ent_vb_mapped_);
    unmap_buffer_array(dyn_sprite_vb_, dyn_sprite_vb_mapped_);
    unmap_buffer_array(decal_vb_, decal_vb_mapped_);
    unmap_buffer_array(scene_fx_cb_, scene_fx_cb_mapped_);
    if (fence_event_ != nullptr) {
        CloseHandle(fence_event_);
        fence_event_ = nullptr;
    }
    device5_.Reset();
}

void Dx12Device::unmap_buffer_array(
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

void Dx12Device::wait_for_fence_value(UINT64 target_value) {
    if (target_value == 0u || !fence_ || fence_event_ == nullptr) {
        return;
    }
    if (fence_->GetCompletedValue() < target_value) {
        if (SUCCEEDED(fence_->SetEventOnCompletion(target_value, fence_event_))) {
            WaitForSingleObject(fence_event_, INFINITE);
        }
    }
}

[[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE Dx12Device::get_rtv_handle(u32 index) const noexcept {
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(rtv_descriptor_size_);
    return h;
}

[[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE Dx12Device::get_dsv_handle(u32 index) const noexcept {
    D3D12_CPU_DESCRIPTOR_HANDLE h = dsv_heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(dsv_descriptor_size_);
    return h;
}

[[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE Dx12Device::get_srv_cpu_handle(u32 index) const noexcept {
    D3D12_CPU_DESCRIPTOR_HANDLE h = srv_heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(srv_descriptor_size_);
    return h;
}

[[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE Dx12Device::get_srv_gpu_handle(u32 index) const noexcept {
    D3D12_GPU_DESCRIPTOR_HANDLE h = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>(index) * static_cast<UINT64>(srv_descriptor_size_);
    return h;
}

[[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE Dx12Device::get_sampler_cpu_handle(u32 index) const noexcept {
    D3D12_CPU_DESCRIPTOR_HANDLE h = sampler_heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(sampler_descriptor_size_);
    return h;
}

[[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE Dx12Device::get_sampler_gpu_handle(u32 index) const noexcept {
    D3D12_GPU_DESCRIPTOR_HANDLE h = sampler_heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>(index) * static_cast<UINT64>(sampler_descriptor_size_);
    return h;
}

[[nodiscard]] bool Dx12Device::create_descriptor_heaps() {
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

void Dx12Device::update_samplers() {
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

[[nodiscard]] bool Dx12Device::create_swapchain_and_targets() {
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
    // Upgrade DXGI swapchain to Streamline proxy when Streamline is active so
    // sl.common::presentCommon() runs on Present / ResizeBuffers (enables DLSS 5 & DLSS-G).
    IDXGISwapChain3* raw_sc = swapchain_.Get();
    void* proxy_sc = static_cast<void*>(raw_sc);
    if (upscalers_.upgrade_swapchain(&proxy_sc) && proxy_sc != nullptr && proxy_sc != raw_sc) {
        swapchain_.Attach(static_cast<IDXGISwapChain3*>(proxy_sc));
        core::log_info("RHI/DX12", "Upgraded DXGI swapchain for Streamline Present hooks (DLSS 5 / DLSS-G ready).");
    }
    frame_index_ = swapchain_->GetCurrentBackBufferIndex();
    swapchain_valid_ = create_render_target_views();
    depth_valid_ = create_depth_buffer();
    return swapchain_valid_ && depth_valid_ && create_neural_render_targets();
}

[[nodiscard]] bool Dx12Device::create_render_target_views() {
    for (u32 i = 0u; i < kFrameCount; ++i) {
        if (FAILED(swapchain_->GetBuffer(i, IID_PPV_ARGS(&back_buffers_[i])))) {
            return false;
        }
        device_->CreateRenderTargetView(back_buffers_[i].Get(), nullptr, get_rtv_handle(i));
    }
    return true;
}

[[nodiscard]] bool Dx12Device::create_depth_buffer() {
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

[[nodiscard]] bool Dx12Device::create_neural_render_targets() {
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

} // namespace gsr::rhi::dx12_detail

namespace gsr::rhi {

Result<std::unique_ptr<Device>> create_dx12_device(const DeviceCreateDesc& desc) {
    auto dev = std::make_unique<dx12_detail::Dx12Device>();
    auto init_res = dev->initialize(desc);
    if (!init_res) {
        return init_res.error();
    }
    return std::unique_ptr<Device>(std::move(dev));
}

} // namespace gsr::rhi

#endif
