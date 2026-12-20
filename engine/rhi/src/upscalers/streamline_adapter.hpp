#pragma once

#include "upscaler_adapter.hpp"

#include <string>
#include <vector>

namespace gsr::rhi::upscalers {

// Opaque Vulkan device & queue bindings for Streamline manual hooking.
// All fields use opaque pointers / integer indices so zero graphics API symbols
// ever appear in upscaler headers.
struct StreamlineVulkanBindings {
    void* instance = nullptr;
    void* physical_device = nullptr;
    void* device = nullptr;
    u32 compute_queue_family = 0u;
    u32 compute_queue_index = 0u;
    u32 graphics_queue_family = 0u;
    u32 graphics_queue_index = 0u;
    u32 optical_flow_queue_family = 0u;
    u32 optical_flow_queue_index = 0u;
    bool use_native_optical_flow = false;
};

// Aggregated Vulkan instance/device extension and queue requirements queried from
// Streamline before instance/device creation (manual hooking mode keeps volk intact).
struct StreamlineVulkanRequirements {
    u32 min_api_version = 0u;
    u32 extra_graphics_queues = 0u;
    u32 extra_compute_queues = 0u;
    u32 extra_optical_flow_queues = 0u;
    std::vector<std::string> instance_extensions;
    std::vector<std::string> device_extensions;
    bool features_supported_on_os = false;
};

// Clean-room runtime adapter for NVIDIA Streamline 2.14+ (sl.interposer.dll).
// Compiles with zero vendor SDK headers and zero proprietary binaries in Git.
// Dynamically probes and dispatches:
//   - sl.dlss_d  (DLSS Ray Reconstruction — replaces built-in SVGF)
//   - sl.dlss    (DLSS Super Resolution)
//   - sl.dlss_g  + sl.reflex (Frame Generation + Low Latency via HudlessColor)
//   - kFeatureDLSS_NR (capability-gated DLSS 5 on RTX 50 + signed SDK DLLs)
class StreamlineAdapter final : public UpscalerAdapter {
public:
    StreamlineAdapter() = default;
    ~StreamlineAdapter() override;

    StreamlineAdapter(const StreamlineAdapter&) = delete;
    StreamlineAdapter& operator=(const StreamlineAdapter&) = delete;

    [[nodiscard]] AdapterKind kind() const noexcept override {
        return AdapterKind::NvidiaStreamline;
    }

    [[nodiscard]] const AdapterCapabilities& capabilities() const noexcept override {
        return caps_;
    }

    // Standard single-phase initialization:
    //   - DirectX12: native_device = DX12 device pointer, native_adapter = DXGI adapter1 pointer.
    //   - Vulkan:    native_device = StreamlineVulkanBindings*, native_adapter = optional 8-byte LUID*.
    [[nodiscard]] bool initialize(BackendType backend, void* native_device, void* native_adapter) override;

    // Two-phase Vulkan manual-hooking helpers (keeps volk dispatch tables untouched):
    //   1. Call preload_for_vulkan(reqs) BEFORE creating the Vulkan instance/device.
    //   2. Enable the returned extensions/queues, then call attach_vulkan_device(...).
    [[nodiscard]] bool preload_for_vulkan(StreamlineVulkanRequirements& out_reqs);
    [[nodiscard]] bool attach_vulkan_device(
        const StreamlineVulkanBindings& bindings,
        const void* adapter_luid_8bytes = nullptr
    );

    // Upgrades a native swapchain interface pointer in-place for Streamline Present hooks
    // (required for DLSS-G frame generation and DLSS-NR presentCommon).
    // Caller must release the upgraded swapchain BEFORE calling shutdown().
    [[nodiscard]] bool upgrade_swapchain(void** swapchain_iface);

    // Applies NVIDIA Reflex low-latency pacing for the current frame when available.
    [[nodiscard]] bool apply_low_latency(LowLatencyMode mode, u32 frame_index);
    // Emits official Streamline PCL/Reflex lifecycle marker (0=SimStart, 1=SimEnd, 2=SubmitStart,
    // 3=SubmitEnd, 4=PresentStart, 5=PresentEnd) required by DLSS-G frame pacing.
    void set_pcl_marker(u32 marker, u32 frame_index);

    // Updates optional DLSS 5 (kFeatureDLSS_NR) tuning parameters.
    void set_neural_render_config(const NeuralRenderConfig& cfg) noexcept {
        nr_config_ = cfg;
    }

    [[nodiscard]] bool evaluate(const RayTracingConfig& cfg, const AdapterFrameInputs& inputs) override;
    // Tags finalized display-res HudlessColor AFTER tonemap so DLSS-G interpolates the current frame.
    void tag_hudless_for_present(
        void* native_cmd_list,
        void* hudless_color,
        Extent2D display_extent,
        u32 frame_index
    );
    void free_viewport_resources() override;
    void shutdown() override;

    [[nodiscard]] bool is_initialized() const noexcept { return sl_initialized_; }
    [[nodiscard]] bool sl_common_version_valid() const noexcept { return sl_common_v214_ok_; }
    [[nodiscard]] bool last_dlss_rr_executed() const noexcept { return last_dlss_rr_executed_; }
    [[nodiscard]] bool last_dlss_sr_executed() const noexcept { return last_dlss_sr_executed_; }
    [[nodiscard]] bool last_dlss_nr_executed() const noexcept { return last_dlss_nr_executed_; }
    [[nodiscard]] bool last_dlss_g_executed() const noexcept { return last_dlss_g_executed_; }
    [[nodiscard]] bool is_dlss_nr_requested() const noexcept { return nr_config_.enabled; }

private:
    bool load_and_init_core(BackendType backend);
    void probe_supported_features(const void* adapter_luid_8bytes, u32 vendor_id, void* vk_physical_device = nullptr);
    void reset_function_pointers() noexcept;

    AdapterCapabilities caps_{};
    BackendType active_backend_ = BackendType::Null;
    NeuralRenderConfig nr_config_{};

    void* sl_module_ = nullptr; // Opaque OS dynamic module handle
    void* fn_init_ = nullptr;
    void* fn_shutdown_ = nullptr;
    void* fn_set_d3d_device_ = nullptr;
    void* fn_set_vulkan_info_ = nullptr;
    void* fn_upgrade_interface_ = nullptr;
    void* fn_is_feature_supported_ = nullptr;
    void* fn_get_feature_requirements_ = nullptr;
    void* fn_get_feature_function_ = nullptr;
    void* fn_get_new_frame_token_ = nullptr;
    void* fn_set_constants_ = nullptr;
    void* fn_set_tag_ = nullptr;
    void* fn_set_tag_for_frame_ = nullptr;
    void* fn_evaluate_feature_ = nullptr;
    void* fn_free_resources_ = nullptr;

    // Resolved feature-specific entry points (via slGetFeatureFunction)
    void* fn_dlss_set_options_ = nullptr;
    void* fn_dlssd_set_options_ = nullptr;
    void* fn_dlssg_set_options_ = nullptr;
    void* fn_reflex_set_options_ = nullptr;
    void* fn_reflex_sleep_ = nullptr;
    void* fn_pcl_set_marker_ = nullptr;
    void* fn_dlss_nr_set_options_ = nullptr;

    bool sl_initialized_ = false;
    bool sl_common_v214_ok_ = false;
    bool has_dlss_nr_plugin_ = false;
    bool use_frame_based_tagging_ = false;
    bool resources_allocated_ = false;
    bool swapchain_upgraded_ = false;
    bool last_dlss_rr_executed_ = false;
    bool last_dlss_sr_executed_ = false;
    bool last_dlss_nr_executed_ = false;
    bool last_dlss_g_executed_ = false;
    u64 last_fg_options_key_ = 0u;
    u32 eval_fail_log_count_ = 0u;
    LowLatencyMode last_reflex_mode_ = LowLatencyMode::Off;
};

} // namespace gsr::rhi::upscalers
