#pragma once

#include "upscaler_adapter.hpp"

#include <string>

namespace gsr::rhi::upscalers {

// Opaque Vulkan device bindings for AMD FidelityFX SDK 2.4.
// Uses opaque void* pointers so zero Vulkan headers or symbols leak into upscaler headers.
struct FidelityFxVulkanBindings {
    void* device = nullptr;
    void* physical_device = nullptr;
    void* get_device_proc_addr = nullptr;
    u32 pci_vendor_id = 0u;
    u32 pci_device_id = 0u;
    std::string adapter_name;
};

// Clean-room runtime adapter for AMD FidelityFX SDK 2.4
// (amd_fidelityfx_loader_dx12.dll / amd_fidelityfx_dx12.dll / amd_fidelityfx_vk.dll).
// Compiles with zero vendor SDK headers and zero proprietary binaries in Git.
// Probes and exposes:
//   - FSR Upscaling 4.1.2 (DX12 + Vulkan) with automatic 3.1.6 fallback on non-RDNA4 GPUs
//   - FSR Frame Generation 4.0.2 (HudlessColor pre-UI contract)
//   - FSR Ray Regeneration 1.2.1 strictly gated to DX12 + Windows 11 (build >= 22000) +
//     AMD RDNA 4 / RX 9000+ (PCI vendor 0x1002 + runtime SDK version query)
class FidelityFxAdapter final : public UpscalerAdapter {
public:
    FidelityFxAdapter() = default;
    ~FidelityFxAdapter() override;

    FidelityFxAdapter(const FidelityFxAdapter&) = delete;
    FidelityFxAdapter& operator=(const FidelityFxAdapter&) = delete;

    [[nodiscard]] AdapterKind kind() const noexcept override {
        return AdapterKind::AmdFidelityFx;
    }

    [[nodiscard]] const AdapterCapabilities& capabilities() const noexcept override {
        return caps_;
    }

    // Standard initialization:
    //   - DirectX12: native_device = DX12 device pointer, native_adapter = DXGI adapter1 pointer.
    //   - Vulkan:    native_device = FidelityFxVulkanBindings*, native_adapter = unused (nullptr).
    [[nodiscard]] bool initialize(BackendType backend, void* native_device, void* native_adapter) override;

    [[nodiscard]] bool evaluate(const RayTracingConfig& cfg, const AdapterFrameInputs& inputs) override;
    void free_viewport_resources() override;
    void shutdown() override;

    [[nodiscard]] bool is_loaded() const noexcept { return ffx_module_ != nullptr; }
    [[nodiscard]] bool is_windows_11() const noexcept { return is_windows_11_; }
    [[nodiscard]] bool is_amd_rdna4() const noexcept { return is_amd_rdna4_; }
    [[nodiscard]] bool using_fsr4_upscaler() const noexcept { return using_fsr4_upscaler_; }
    [[nodiscard]] const std::string& upscale_version_name() const noexcept { return upscale_version_name_; }
    [[nodiscard]] const std::string& frame_gen_version_name() const noexcept { return fg_version_name_; }
    [[nodiscard]] const std::string& ray_regen_version_name() const noexcept { return ray_regen_version_name_; }

private:
    bool ensure_upscale_context(Extent2D render_extent, Extent2D display_extent, bool is_hdr);
    bool ensure_denoiser_context(Extent2D render_extent, Extent2D display_extent);
    bool ensure_frame_gen_context(Extent2D display_extent);
    void reset_function_pointers() noexcept;

    AdapterCapabilities caps_{};
    BackendType active_backend_ = BackendType::Null;

    void* ffx_module_ = nullptr; // Opaque OS dynamic module handle
    void* native_device_ = nullptr;
    FidelityFxVulkanBindings vk_bindings_{};

    // Clean-room resolved FidelityFX API 2.x loader functions
    void* fn_create_context_ = nullptr;
    void* fn_destroy_context_ = nullptr;
    void* fn_configure_ = nullptr;
    void* fn_query_ = nullptr;
    void* fn_dispatch_ = nullptr;

    // Active FidelityFX effect contexts (opaque ffxContext handles)
    void* upscale_ctx_ = nullptr;
    void* denoiser_ctx_ = nullptr;
    void* fg_ctx_ = nullptr;

    Extent2D ctx_render_extent_{};
    Extent2D ctx_display_extent_{};
    bool ctx_hdr_ = true;

    // Runtime probed hardware/OS/version state
    u32 adapter_vendor_id_ = 0u;
    u32 adapter_device_id_ = 0u;
    u32 windows_build_number_ = 0u;
    bool is_windows_11_ = false;
    bool is_amd_rdna4_ = false;
    bool using_fsr4_upscaler_ = false;

    u64 upscale_version_id_ = 0u;
    u64 fg_version_id_ = 0u;
    u64 ray_regen_version_id_ = 0u;
    std::string upscale_version_name_;
    std::string fg_version_name_;
    std::string ray_regen_version_name_;
    u32 eval_fail_log_count_ = 0u;
};

} // namespace gsr::rhi::upscalers
