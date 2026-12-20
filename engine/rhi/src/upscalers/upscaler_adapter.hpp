#pragma once

#include "gsr/core/math.hpp"
#include "gsr/core/types.hpp"
#include "gsr/rhi/rhi_types.hpp"

#include <string>

namespace gsr::rhi::upscalers {

// Private clean-room runtime adapter interface for optional vendor denoiser /
// upscaler / frame-generation DLL plugins (NVIDIA Streamline & AMD FidelityFX SDK 2.4).
//
// Invariants (docs/specs/RAY_TRACING.md):
//   - Strictly internal to engine/rhi/src/; zero vendor headers or graphics API types
//     are exposed outside engine/rhi/src/.
//   - Zero proprietary DLLs are committed to Git; adapters dynamically load signed
//     user-supplied DLLs at runtime and fall back cleanly to built-in SVGF / native.
//   - Built-in SVGF is NEVER stacked with NVIDIA DLSS-RR or AMD FSR Ray Regeneration.

enum class AdapterKind : u8 {
    BuiltInSvgf = 0,
    NvidiaStreamline = 1,
    AmdFidelityFx = 2
};

struct AdapterCapabilities {
    bool loaded = false;
    bool super_resolution = false;
    bool ray_reconstruction = false; // NVIDIA sl.dlss_d or AMD FSR Ray Regeneration 1.2.1
    bool frame_generation = false;   // NVIDIA sl.dlss_g or AMD FSR FG 4.0.2
    bool low_latency = false;        // NVIDIA sl.reflex
    bool neural_rendering = false;   // Capability-gated kFeatureDLSS_NR (RTX 50 + approved DLLs)
    bool supports_dx12 = false;
    bool supports_vulkan = false;
    std::string version_label;
    std::string status_label = "NOT LOADED";
};

// Opaque backend-neutral frame guide handles (ID3D12Resource* on DX12, VkImage on Vulkan).
struct AdapterFrameInputs {
    Extent2D render_extent{};
    Extent2D display_extent{};
    u32 frame_index = 0u;
    f32 delta_time_seconds = 1.0f / 60.0f;
    f32 pre_exposure = 1.0f;
    Vec2 jitter_pixels{};        // Halton (2, 3) sub-pixel offset in [-0.5, +0.5]
    Vec2 mvec_scale{1.0f, 1.0f}; // Adapter maps render-pixel velocity to vendor convention
    bool reset_history = false;
    bool is_hdr_input = true;

    math::Mat4 proj{};
    math::Mat4 inv_proj{};
    math::Mat4 view{};
    math::Mat4 clip_to_prev_clip{};
    math::Mat4 prev_clip_to_clip{};
    Vec3 camera_pos{};
    Vec3 camera_fwd{0.0f, 0.0f, -1.0f};
    Vec3 camera_right{1.0f, 0.0f, 0.0f};
    Vec3 camera_up{0.0f, 1.0f, 0.0f};
    f32 camera_near = 4.0f;
    f32 camera_far = 16384.0f;
    f32 camera_fov_y_radians = 1.2f;
    f32 camera_aspect = 16.0f / 9.0f;

    // Opaque native command list + guide texture handles (owned by active RHI backend)
    void* native_cmd_list = nullptr;
    void* color_input = nullptr;          // SceneColorHDR (RGBA16F) or RawNoisyRT
    void* color_output = nullptr;         // UpscaledColorHDR (RGBA16F)
    void* depth_hw = nullptr;             // DepthHw (D32F / R32_TYPELESS)
    void* linear_depth = nullptr;         // LinearDepth (R32F)
    void* motion_vectors = nullptr;       // MotionVectors (RG16F)
    void* world_normal_roughness = nullptr; // WorldNormalRoughness (RGBA16F)
    void* diffuse_albedo = nullptr;       // DiffuseAlbedo (RGBA16F)
    void* specular_albedo = nullptr;      // SpecularAlbedo (RGBA16F)
    void* specular_hit_distance = nullptr;  // SpecularHitDistance (R16F)
    void* reactive_mask = nullptr;        // ReactiveMask (R8_UNORM)
    void* transparency_mask = nullptr;    // TransparencyMask (R8_UNORM)
    void* hudless_color = nullptr;        // HudlessColor (pre-UI post-tonemap for Frame Gen)
};

class UpscalerAdapter {
public:
    virtual ~UpscalerAdapter() = default;

    [[nodiscard]] virtual AdapterKind kind() const noexcept = 0;
    [[nodiscard]] virtual const AdapterCapabilities& capabilities() const noexcept = 0;

    // Initializes adapter against native graphics handles (opaque void* to preserve RHI isolation).
    // On Vulkan, Streamline adapters MUST use eUseManualHooking + slGetFeatureRequirements +
    // slSetVulkanInfo before vkCreateInstance/vkCreateDevice so volk dispatch tables stay intact.
    [[nodiscard]] virtual bool initialize(BackendType backend, void* native_device, void* native_adapter) = 0;
    [[nodiscard]] virtual bool evaluate(const RayTracingConfig& cfg, const AdapterFrameInputs& inputs) = 0;
    virtual void free_viewport_resources() = 0;
    virtual void shutdown() = 0;
};

} // namespace gsr::rhi::upscalers
