#pragma once

#include "gsr/core/types.hpp"
#include "gsr/core/math.hpp"
#include "gsr/rhi/rhi_types.hpp"

#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#endif

namespace gsr::rhi {

struct DlssNrFrameParams {
    u32 width = 0u;
    u32 height = 0u;
    u32 frame_index = 0u;
    math::Mat4 proj{};
    math::Mat4 inv_proj{};
    math::Mat4 clip_to_prev_clip{};
    math::Mat4 prev_clip_to_clip{};
    Vec3 camera_pos{};
    Vec3 camera_up{0.0f, 1.0f, 0.0f};
    Vec3 camera_right{1.0f, 0.0f, 0.0f};
    Vec3 camera_fwd{0.0f, 0.0f, -1.0f};
    f32 camera_near = 4.0f;
    f32 camera_far = 16384.0f;
    f32 camera_fov_y = 1.2f;
    f32 camera_aspect = 16.0f / 9.0f;
    f32 intensity = 1.0f;
    f32 local_tone_strength = 1.0f;
    f32 local_structure_strength = 1.0f;
    f32 global_tone_strength = 1.0f;
    u32 style = 0u;
    u32 preset = 0u;
    bool use_auto_mask = false;
    f32 skin_structure_strength = 1.0f;
    bool reset_history = false;
#if defined(_WIN32)
    ID3D12GraphicsCommandList* cmd_list = nullptr;
    ID3D12Resource* depth_resource = nullptr;
    D3D12_RESOURCE_STATES depth_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    ID3D12Resource* mvec_resource = nullptr;
    D3D12_RESOURCE_STATES mvec_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    ID3D12Resource* input_color_resource = nullptr;
    D3D12_RESOURCE_STATES input_color_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    ID3D12Resource* output_color_resource = nullptr;
    D3D12_RESOURCE_STATES output_color_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
#endif
};

class StreamlineDx12Bridge {
public:
    StreamlineDx12Bridge() = default;
    ~StreamlineDx12Bridge();

    StreamlineDx12Bridge(const StreamlineDx12Bridge&) = delete;
    StreamlineDx12Bridge& operator=(const StreamlineDx12Bridge&) = delete;

#if defined(_WIN32)
    // Dynamically loads sl.interposer.dll, initializes Streamline, binds the DX12
    // device, probes kFeatureDLSS_NR (DLSS 5), and resolves slDLSSNRSetOptions.
    // Call before swapchain creation so manual-hooking swapchain upgrade works cleanly.
    // Safe on any machine; returns false without error if Streamline DLLs are absent.
    bool initialize(ID3D12Device* device, IDXGIAdapter1* adapter);

    // Upgrades a native IDXGISwapChain* in-place to a Streamline proxy so
    // sl.common::presentCommon() runs on every Present / ResizeBuffers call.
    // Caller must release the upgraded swapchain BEFORE calling shutdown().
    bool upgrade_swapchain(void** swapchain_iface);

    // Evaluates DLSS 5 (kFeatureDLSS_NR) for the current frame.
    // Returns true if slEvaluateFeature succeeded and output_color_resource holds the uplifted frame.
    bool evaluate_dlss_nr(const DlssNrFrameParams& params);

    // Releases Streamline viewport resources (call on resize or when toggling DLSS 5 off).
    void free_viewport_resources();
#endif

    void shutdown();

    [[nodiscard]] bool is_streamline_loaded() const noexcept { return sl_initialized_; }
    [[nodiscard]] bool is_dlss_nr_supported() const noexcept { return dlss_nr_supported_; }
    [[nodiscard]] const std::string& status_label() const noexcept { return status_label_; }

private:
#if defined(_WIN32)
    HMODULE sl_module_ = nullptr;
    void* fn_init_ = nullptr;
    void* fn_shutdown_ = nullptr;
    void* fn_set_d3d_device_ = nullptr;
    void* fn_upgrade_interface_ = nullptr;
    void* fn_is_feature_supported_ = nullptr;
    void* fn_get_feature_function_ = nullptr;
    void* fn_get_new_frame_token_ = nullptr;
    void* fn_set_constants_ = nullptr;
    void* fn_set_tag_for_frame_ = nullptr;
    void* fn_evaluate_feature_ = nullptr;
    void* fn_free_resources_ = nullptr;
    void* fn_dlss_nr_set_options_ = nullptr;
    bool resources_allocated_ = false;
    u32 eval_fail_log_count_ = 0u;
#endif
    bool sl_initialized_ = false;
    bool dlss_nr_supported_ = false;
    std::string status_label_ = "NO STREAMLINE DLL";
};

} // namespace gsr::rhi
