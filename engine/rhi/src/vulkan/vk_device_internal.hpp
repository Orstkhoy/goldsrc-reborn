#pragma once

#include "vulkan/vk_device.hpp"
#include "vulkan/vk_rt_context.hpp"
#include "upscalers/upscaler_registry.hpp"
#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

#if defined(_WIN32)
#include <windows.h>
#elif defined(__ANDROID__)
#include <android/native_window.h>
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
#include <X11/Xlib.h>
#endif

#include <volk.h>


#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>
#include <memory>
#include <span>

namespace gsr::rhi::vk_detail {

constexpr u32 kVendorQualcomm    = 0x5143u; // Adreno (tile-based)
constexpr u32 kVendorARM         = 0x13B5u; // Mali (tile-based)
constexpr u32 kVendorImagination = 0x1010u; // PowerVR (tile-based)
constexpr u32 kMaxFramesInFlight = 2u;
constexpr u32 kAllFrameSlotsMask = (1u << kMaxFramesInFlight) - 1u;

inline bool is_tile_based_vendor(u32 vendor_id) noexcept {
    return vendor_id == kVendorQualcomm ||
           vendor_id == kVendorARM ||
           vendor_id == kVendorImagination;
}

struct SkyboxVertex {
    f32 pos[3];
    f32 uv[2];
};

struct BspPushConstants {
    f32 view_proj[16];
    f32 params[4];
    f32 lightstyles[12];
};
static_assert(sizeof(BspPushConstants) == 128, "BSP push constants must stay <= 128 bytes for mobile Vulkan");

struct SkyboxPushConstants {
    f32 view_proj_rot[16];
    f32 params[4];
};
static_assert(sizeof(SkyboxPushConstants) == 80 && sizeof(SkyboxPushConstants) <= 128, "Skybox push constants must stay <= 128 bytes for mobile Vulkan");

struct SpritePushConstants {
    f32 view_proj[16];
    f32 cam_right[4];
    f32 cam_up[4];
};
static_assert(sizeof(SpritePushConstants) == 96, "Sprite push constants must stay <= 128 bytes for mobile Vulkan");

struct HudPushConstants {
    f32 ortho_pre_rot[16];
    f32 params[4];
};
static_assert(sizeof(HudPushConstants) == 80 && sizeof(HudPushConstants) <= 128, "HUD push constants must stay <= 128 bytes for mobile Vulkan");

inline bool is_srgb_vk_format(VkFormat fmt) noexcept {
    switch (fmt) {
        case VK_FORMAT_R8G8B8A8_SRGB:
        case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
            return true;
        default:
            return false;
    }
}

inline f32 srgb_channel_to_linear(f32 c) noexcept {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline std::array<SkyboxVertex, 36> build_skybox_vertices() {
    // 6 faces in order: 0:+X(rt), 1:-X(lf), 2:+Y(up), 3:-Y(dn), 4:-Z(ft), 5:+Z(bk)
    // UVs oriented for top-left TGA origin.
    return {{
        // 0: +X (right)
        {{ 1,-1,-1},{0,1}}, {{ 1,-1, 1},{1,1}}, {{ 1, 1, 1},{1,0}},
        {{ 1,-1,-1},{0,1}}, {{ 1, 1, 1},{1,0}}, {{ 1, 1,-1},{0,0}},
        // 1: -X (left)
        {{-1,-1, 1},{0,1}}, {{-1,-1,-1},{1,1}}, {{-1, 1,-1},{1,0}},
        {{-1,-1, 1},{0,1}}, {{-1, 1,-1},{1,0}}, {{-1, 1, 1},{0,0}},
        // 2: +Y (up)
        {{-1, 1,-1},{0,1}}, {{ 1, 1,-1},{1,1}}, {{ 1, 1, 1},{1,0}},
        {{-1, 1,-1},{0,1}}, {{ 1, 1, 1},{1,0}}, {{-1, 1, 1},{0,0}},
        // 3: -Y (down)
        {{-1,-1, 1},{0,1}}, {{ 1,-1, 1},{1,1}}, {{ 1,-1,-1},{1,0}},
        {{-1,-1, 1},{0,1}}, {{ 1,-1,-1},{1,0}}, {{-1,-1,-1},{0,0}},
        // 4: -Z (front)
        {{-1,-1,-1},{0,1}}, {{ 1,-1,-1},{1,1}}, {{ 1, 1,-1},{1,0}},
        {{-1,-1,-1},{0,1}}, {{ 1, 1,-1},{1,0}}, {{-1, 1,-1},{0,0}},
        // 5: +Z (back) — left is +X (meets rt's right edge), right is -X (meets lf's left edge)
        {{ 1,-1, 1},{0,1}}, {{-1,-1, 1},{1,1}}, {{-1, 1, 1},{1,0}},
        {{ 1,-1, 1},{0,1}}, {{-1, 1, 1},{1,0}}, {{ 1, 1, 1},{0,0}}
    }};
}

inline bool has_instance_layer(const char* layer_name) {
    u32 count = 0;
    if (vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS || count == 0) {
        return false;
    }
    std::vector<VkLayerProperties> layers(count);
    if (vkEnumerateInstanceLayerProperties(&count, layers.data()) != VK_SUCCESS) {
        return false;
    }
    for (const auto& layer : layers) {
        if (std::strcmp(layer.layerName, layer_name) == 0) {
            return true;
        }
    }
    return false;
}

inline bool has_instance_extension(const char* ext_name) {
    if (ext_name == nullptr || vkEnumerateInstanceExtensionProperties == nullptr) {
        return false;
    }
    u32 count = 0;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS || count == 0) {
        return false;
    }
    std::vector<VkExtensionProperties> exts(count);
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, exts.data()) != VK_SUCCESS) {
        return false;
    }
    for (const auto& ext : exts) {
        if (std::strcmp(ext.extensionName, ext_name) == 0) {
            return true;
        }
    }
    return false;
}

inline void push_unique_extension(std::vector<const char*>& list, const char* ext_name) {
    if (ext_name == nullptr || ext_name[0] == '\0') {
        return;
    }
    for (const char* existing : list) {
        if (existing != nullptr && std::strcmp(existing, ext_name) == 0) {
            return;
        }
    }
    list.push_back(ext_name);
}

template <typename HandleT>
[[nodiscard]] inline void* vk_handle_to_void_ptr(HandleT handle) noexcept {
    if constexpr (std::is_pointer_v<HandleT>) {
        return reinterpret_cast<void*>(handle);
    } else {
        return reinterpret_cast<void*>(static_cast<std::uintptr_t>(handle));
    }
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
        return out;
    }
    const f32 inv_det = 1.0f / det;
    for (std::size_t i = 0; i < 16u; ++i) {
        out.m[i] = inv[i] * inv_det;
    }
    return out;
}

inline bool has_device_extension(VkPhysicalDevice gpu, const char* ext_name) {
    u32 count = 0;
    if (vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr) != VK_SUCCESS || count == 0) {
        return false;
    }
    std::vector<VkExtensionProperties> exts(count);
    if (vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, exts.data()) != VK_SUCCESS) {
        return false;
    }
    for (const auto& ext : exts) {
        if (std::strcmp(ext.extensionName, ext_name) == 0) {
            return true;
        }
    }
    return false;
}

struct QueueSelection {
    u32 graphics = std::numeric_limits<u32>::max();
    u32 present = std::numeric_limits<u32>::max();

    bool valid(bool need_present) const noexcept {
        if (graphics == std::numeric_limits<u32>::max()) {
            return false;
        }
        return !need_present || present != std::numeric_limits<u32>::max();
    }
};

inline QueueSelection find_queue_families(VkPhysicalDevice gpu, VkSurfaceKHR surface) {
    QueueSelection sel{};
    u32 count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families.data());

    for (u32 i = 0; i < count; ++i) {
        const bool is_gfx = (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
        VkBool32 supports_present = VK_FALSE;
        if (surface != VK_NULL_HANDLE) {
            vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &supports_present);
        }

        if (is_gfx && supports_present == VK_TRUE) {
            sel.graphics = i;
            sel.present = i;
            return sel;
        }
        if (is_gfx && sel.graphics == std::numeric_limits<u32>::max()) {
            sel.graphics = i;
        }
        if (supports_present == VK_TRUE && sel.present == std::numeric_limits<u32>::max()) {
            sel.present = i;
        }
    }
    return sel;
}

inline u32 find_memory_type(VkPhysicalDevice gpu, u32 type_bits, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mem_props{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &mem_props);
    for (u32 i = 0; i < mem_props.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) != 0 &&
            (mem_props.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return std::numeric_limits<u32>::max();
}

inline VkFormat choose_depth_format(VkPhysicalDevice gpu) {
    const std::array<VkFormat, 3> candidates = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D16_UNORM
    };
    for (VkFormat fmt : candidates) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(gpu, fmt, &props);
        if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0) {
            return fmt;
        }
    }
    return VK_FORMAT_D16_UNORM;
}

inline VkSurfaceFormatKHR choose_surface_format(const std::vector<VkSurfaceFormatKHR>& formats) {
    for (const auto& f : formats) {
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return f;
        }
    }
    for (const auto& f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB) {
            return f;
        }
    }
    return formats[0];
}

inline VkCompositeAlphaFlagBitsKHR choose_composite_alpha(VkCompositeAlphaFlagsKHR supported) noexcept {
    if (supported & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) {
        return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    }
    if (supported & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) {
        return VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    }
    if (supported & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) {
        return VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    }
    return VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
}

inline bool is_rotated_90_or_270(VkSurfaceTransformFlagBitsKHR transform) noexcept {
    return transform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR ||
           transform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
}

inline math::Mat4 make_pre_transform_matrix(VkSurfaceTransformFlagBitsKHR transform) noexcept {
    switch (transform) {
        case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:
            return math::rotate_z(math::kPi * 0.5f);
        case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR:
            return math::rotate_z(math::kPi);
        case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR:
            return math::rotate_z(-math::kPi * 0.5f);
        default:
            return math::Mat4{};
    }
}

inline bool create_native_surface(VkInstance instance, const NativeSurfaceDesc& desc, VkSurfaceKHR& out_surface) {
    out_surface = VK_NULL_HANDLE;
#if defined(_WIN32)
    if (desc.window_handle == nullptr) {
        return false;
    }
    VkWin32SurfaceCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    ci.hinstance = desc.display_handle ? static_cast<HINSTANCE>(desc.display_handle) : GetModuleHandleW(nullptr);
    ci.hwnd = static_cast<HWND>(desc.window_handle);
    return vkCreateWin32SurfaceKHR(instance, &ci, nullptr, &out_surface) == VK_SUCCESS;
#elif defined(__ANDROID__)
    if (desc.window_handle == nullptr) {
        return false;
    }
    VkAndroidSurfaceCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    ci.window = static_cast<ANativeWindow*>(desc.window_handle);
    return vkCreateAndroidSurfaceKHR(instance, &ci, nullptr, &out_surface) == VK_SUCCESS;
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
    if (desc.display_handle == nullptr || desc.x11_window == 0) {
        return false;
    }
    VkXlibSurfaceCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
    ci.dpy = static_cast<Display*>(desc.display_handle);
    ci.window = static_cast<Window>(desc.x11_window);
    return vkCreateXlibSurfaceKHR(instance, &ci, nullptr, &out_surface) == VK_SUCCESS;
#else
    (void)instance;
    (void)desc;
    return false;
#endif
}

inline bool has_native_surface_request(const NativeSurfaceDesc& desc) noexcept {
#if defined(_WIN32) || defined(__ANDROID__)
    return desc.window_handle != nullptr;
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
    return desc.display_handle != nullptr && desc.x11_window != 0;
#else
    (void)desc;
    return false;
#endif
}

inline VkPresentModeKHR choose_present_mode(VkPhysicalDevice gpu, VkSurfaceKHR surface, bool vsync) {
    if (vsync) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    u32 count = 0;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, nullptr) != VK_SUCCESS || count == 0) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    std::vector<VkPresentModeKHR> modes(count);
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes.data()) != VK_SUCCESS) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    // Uncapped FPS: prefer IMMEDIATE (zero VSync wait), fallback to MAILBOX (uncapped render, tear-free), then FIFO
    for (VkPresentModeKHR m : modes) {
        if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) return m;
    }
    for (VkPresentModeKHR m : modes) {
        if (m == VK_PRESENT_MODE_MAILBOX_KHR) return m;
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

inline const char* present_mode_name(VkPresentModeKHR mode) noexcept {
    switch (mode) {
        case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE (Uncapped)";
        case VK_PRESENT_MODE_MAILBOX_KHR: return "MAILBOX (Uncapped/Triple-Buffered)";
        case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
        default: return "FIFO (VSync)";
    }
}

class VulkanCommandList final : public CommandList {
public:
    void begin() override {}
    void begin_rendering(const RenderPassDesc&) override {}
    void draw(u32, u32, u32, u32) override {}
    void draw_indexed(u32, u32, u32, i32, u32) override {}
    void end_rendering() override {}
    void end() override {}
};

struct GpuTexture {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};


class VulkanDevice final : public Device {
public:
    VulkanDevice(
        VkInstance instance,
        VkSurfaceKHR surface,
        VkPhysicalDevice physical_device,
        VkDevice device,
        VkQueue graphics_queue,
        VkQueue present_queue,
        QueueSelection queues,
        u32 initial_width,
        u32 initial_height,
        f32 max_anisotropy,
        std::string pipeline_cache_path,
        bool vsync,
        u32 effective_api_version,
        bool independent_blend_supported,
        std::unique_ptr<upscalers::UpscalerRegistry> upscalers,
        DeviceInfo info
    )
        : instance_(instance)
        , surface_(surface)
        , physical_device_(physical_device)
        , device_(device)
        , graphics_queue_(graphics_queue)
        , present_queue_(present_queue)
        , queues_(queues)
        , requested_width_(initial_width)
        , requested_height_(initial_height)
        , max_anisotropy_(max_anisotropy)
        , pipeline_cache_path_(std::move(pipeline_cache_path))
        , vsync_enabled_(vsync)
        , independent_blend_supported_(independent_blend_supported)
        , effective_api_version_(effective_api_version)
        , upscalers_(std::move(upscalers))
        , info_(std::move(info)) {}
    ~VulkanDevice() override;
    Result<bool> initialize_presentation();
    void initialize_ray_tracing_and_upscalers(u32 vendor_id, u32 device_id, const u8* device_luid_8bytes);
    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}
    Extent2D display_extent() const noexcept override {
        return {display_extent_.width, display_extent_.height};
    }
    void set_vsync(bool enabled) override;
    bool vsync_enabled() const noexcept override {
        return vsync_enabled_;
    }
    void set_texture_filter(bool linear, f32 anisotropy) override;
    [[nodiscard]] bool texture_filter_linear() const noexcept override {
        return filter_linear_;
    }
    [[nodiscard]] f32 texture_anisotropy() const noexcept override {
        return requested_anisotropy_;
    }
    [[nodiscard]] FrameStats last_frame_stats() const noexcept override {
        return last_frame_stats_;
    }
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
    void resize(u32 width, u32 height) override;
    Result<bool> upload_world(const WorldUploadData& world) override;
    void update_world_indices(std::span<const u32> indices, std::span<const WorldBatchData> batches) override;
    void update_world_vertex_slice(u32 first_vertex, std::span<const WorldVertexData> vertices) override;
    void update_world_lightmap(const WorldTextureData& lightmap_atlas) override;
    Result<bool> upload_skybox(const std::array<WorldTextureData, 6>& faces) override;
    Result<bool> upload_sprites(const SpriteUploadData& sprites) override;
    void update_sprite_vertices(std::span<const SpriteVertexData> vertices) override;
    bool render_demo_frame(const FrameInput& input) override;
    void set_neural_render_config(const NeuralRenderConfig& cfg) override;
    [[nodiscard]] NeuralRenderStatus neural_render_status() const noexcept override;
    void set_ray_tracing_config(const RayTracingConfig& cfg) override;
    RayTracingStatus ray_tracing_status() const noexcept override;
    void upload_rt_world_scene(const RtWorldSceneUpload& scene) override;
    void update_rt_frame_motion(const RtFrameMotionData& motion) override;
    [[nodiscard]] RtSceneStats rt_scene_stats() const noexcept override;
    void request_temporal_reset() noexcept override;
    void wait_idle() override;
private:
    struct FrameSync {
        VkCommandBuffer cmd_buffer = VK_NULL_HANDLE;
        VkSemaphore image_available = VK_NULL_HANDLE;
        VkFence in_flight = VK_NULL_HANDLE;
    };
    struct PendingWorldVertexSlice {
        u32 first_vertex = 0;
        std::vector<WorldVertexData> vertices;
    };
    void flush_dynamic_buffers(u32 frame_slot);
    bool create_command_pool_and_sync();
    void recover_failed_frame_sync(FrameSync& frame);
    bool create_buffer(
        VkDeviceSize size,
        VkBufferUsageFlags usage,
        VkMemoryPropertyFlags props,
        VkBuffer& out_buf,
        VkDeviceMemory& out_mem
    );
    bool upload_rgba8_texture(const WorldTextureData& src, GpuTexture& out_tex);
    bool create_texture_images_batch(
        std::span<const WorldTextureData> textures,
        bool generate_mipmaps,
        std::vector<GpuTexture>& out_textures
    );
    bool create_skybox_vertex_buffer();
    bool create_render_pass();
    bool create_depth_resources();
    bool create_swapchain_and_framebuffers();
    [[nodiscard]] VkSamplerCreateInfo build_diffuse_sampler_info() const noexcept;
    bool create_world_skybox_sprite_pipelines();
    bool create_graphics_pipelines();
    void record_world_buffer_uploads(VkCommandBuffer cmd, u32 frame_slot);
    bool record_frame_commands(VkCommandBuffer cmd, u32 image_index, u32 frame_slot, const FrameInput& input);
    struct RtGbufferPassResources {
        VkRenderPass geom_render_pass = VK_NULL_HANDLE;
        VkRenderPass finalize_render_pass = VK_NULL_HANDLE;
        VkFramebuffer geom_framebuffer = VK_NULL_HANDLE;
        VkFramebuffer finalize_framebuffer = VK_NULL_HANDLE;
        Extent2D fb_extent{};
        VkImageView bound_depth_view = VK_NULL_HANDLE;
        VkImageView bound_classic_view = VK_NULL_HANDLE;
        VkImageView bound_hudless_view = VK_NULL_HANDLE;

        VkPipeline world_opaque = VK_NULL_HANDLE;
        VkPipeline world_opaque_nocull = VK_NULL_HANDLE;
        VkPipeline world_alphatest = VK_NULL_HANDLE;
        VkPipeline world_alphatest_nocull = VK_NULL_HANDLE;
        VkPipeline world_alpha = VK_NULL_HANDLE;
        VkPipeline world_additive = VK_NULL_HANDLE;
        VkPipeline decal = VK_NULL_HANDLE;
        VkPipeline skybox = VK_NULL_HANDLE;
        VkPipeline sprite_additive = VK_NULL_HANDLE;
        VkPipeline sprite_alpha = VK_NULL_HANDLE;

        VkDescriptorSetLayout finalize_desc_layout = VK_NULL_HANDLE;
        VkPipelineLayout finalize_pipeline_layout = VK_NULL_HANDLE;
        VkPipeline finalize_pipeline = VK_NULL_HANDLE;
        VkDescriptorPool desc_pool = VK_NULL_HANDLE;
        VkDescriptorSet finalize_desc_set = VK_NULL_HANDLE;
        VkDescriptorSet hudless_quad_desc_set = VK_NULL_HANDLE;
        VkBuffer hudless_quad_vb = VK_NULL_HANDLE;
        VkDeviceMemory hudless_quad_vb_mem = VK_NULL_HANDLE;
    };
    [[nodiscard]] Extent2D resolve_rt_render_extent(Extent2D disp_ext) const noexcept;
    bool ensure_rt_compute_pipelines();
    bool ensure_rt_gbuffer_pass_resources();
    void destroy_rt_gbuffer_framebuffers();
    void destroy_rt_gbuffer_pass_resources();
    bool record_rt_gbuffer_passes(
        VkCommandBuffer cmd,
        u32 frame_slot,
        const FrameInput& input,
        Extent2D render_extent,
        f32 aspect,
        math::Mat4& out_proj_unrotated,
        math::Mat4& out_view,
        Vec3& out_eye,
        Vec3& out_forward,
        Vec3& out_up,
        f32& out_fov_y_rad,
        FrameStats& stats
    );
    void record_rt_hudless_swapchain_quad(
        VkCommandBuffer cmd,
        const math::Mat4& pre_rot,
        FrameStats& stats
    );
    void sync_pending_rt_vertices();
    void record_rt_post_world_passes(
        VkCommandBuffer cmd,
        u32 frame_slot,
        const FrameInput& input,
        Extent2D render_extent,
        Extent2D display_extent,
        const math::Mat4& proj_unjittered,
        const math::Mat4& view,
        const Vec3& eye,
        const Vec3& forward,
        const Vec3& rolled_up,
        f32 fov_y_rad,
        f32 aspect
    );
    bool recreate_swapchain();
    void destroy_gpu_texture(GpuTexture& tex);
    void destroy_world_resources();
    void destroy_skybox_resources();
    void destroy_dynamic_sprite_resources();
    void destroy_decal_resources();
    void destroy_dynamic_fx_resources();
    void destroy_dynamic_entity_model_textures();
    void destroy_dynamic_entity_resources();
    void destroy_viewmodel_resources();
    bool ensure_scene_fx_resources();
    void destroy_scene_fx_resources();
    bool ensure_hud_base_resources();
    void destroy_hud_resources();
    void destroy_sprite_resources();
    void destroy_swapchain_resources();
    void destroy_graphics_pipelines();
    void destroy_render_resources();
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue graphics_queue_ = VK_NULL_HANDLE;
    VkQueue present_queue_ = VK_NULL_HANDLE;
    QueueSelection queues_{};
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchain_format_ = VK_FORMAT_B8G8R8A8_UNORM;
    bool swapchain_is_srgb_ = false;
    VkFormat depth_format_ = VK_FORMAT_D32_SFLOAT;
    VkExtent2D swapchain_extent_{};
    VkExtent2D display_extent_{1280, 720};
    VkSurfaceTransformFlagBitsKHR pre_transform_ = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    std::vector<VkImageView> swapchain_image_views_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkSemaphore> render_finished_semaphores_;
    std::vector<VkFence> images_in_flight_;
    VkImage depth_image_ = VK_NULL_HANDLE;
    VkDeviceMemory depth_memory_ = VK_NULL_HANDLE;
    VkImageView depth_image_view_ = VK_NULL_HANDLE;
    VkRenderPass render_pass_ = VK_NULL_HANDLE;
    VkSampler diffuse_sampler_ = VK_NULL_HANDLE;
    VkSampler lightmap_sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout world_desc_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout scene_fx_desc_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout single_tex_desc_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout world_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_nocull_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_alphatest_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_alphatest_nocull_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_alpha_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_additive_ = VK_NULL_HANDLE;
    VkPipeline decal_pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool scene_fx_desc_pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kMaxFramesInFlight * 3u> scene_fx_desc_sets_{};
    std::array<VkBuffer, kMaxFramesInFlight * 3u> scene_fx_ubo_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight * 3u> scene_fx_ubo_mem_{};
    std::array<void*, kMaxFramesInFlight * 3u> scene_fx_ubo_mapped_{};
    VkDescriptorPool world_desc_pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> world_desc_sets_;
    std::vector<GpuTexture> world_textures_;
    GpuTexture world_lightmap_{};
    std::array<VkBuffer, kMaxFramesInFlight> world_vb_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight> world_vb_mem_{};
    std::array<void*, kMaxFramesInFlight> world_vb_mapped_{};
    std::array<VkBuffer, kMaxFramesInFlight> world_vb_slice_staging_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight> world_vb_slice_staging_mem_{};
    std::array<void*, kMaxFramesInFlight> world_vb_slice_staging_mapped_{};
    std::array<VkDeviceSize, kMaxFramesInFlight> world_vb_slice_staging_capacity_{};
    bool world_vb_device_local_ = false;
    std::size_t world_vb_capacity_ = 0;
    std::array<std::vector<PendingWorldVertexSlice>, kMaxFramesInFlight> world_vb_pending_slices_{};
    std::array<VkBuffer, kMaxFramesInFlight> world_ib_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight> world_ib_mem_{};
    std::array<void*, kMaxFramesInFlight> world_ib_mapped_{};
    std::array<VkBuffer, kMaxFramesInFlight> world_ib_staging_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight> world_ib_staging_mem_{};
    std::array<void*, kMaxFramesInFlight> world_ib_staging_mapped_{};
    bool world_ib_device_local_ = false;
    std::size_t world_ib_capacity_ = 0;
    std::vector<u32> world_ib_cpu_;
    u32 world_ib_dirty_mask_ = 0u;
    std::vector<WorldBatchData> world_batches_;
    bool has_world_ = false;
    VkPipelineLayout skybox_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline skybox_pipeline_ = VK_NULL_HANDLE;
    VkBuffer skybox_vb_ = VK_NULL_HANDLE;
    VkDeviceMemory skybox_vb_mem_ = VK_NULL_HANDLE;
    VkDescriptorPool skybox_desc_pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 6> skybox_desc_sets_{};
    std::array<GpuTexture, 6> skybox_textures_{};
    bool has_skybox_ = false;
    VkPipelineLayout sprite_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline sprite_pipeline_additive_ = VK_NULL_HANDLE;
    VkPipeline sprite_pipeline_alpha_ = VK_NULL_HANDLE;
    VkBuffer sprite_vb_ = VK_NULL_HANDLE;
    VkDeviceMemory sprite_vb_mem_ = VK_NULL_HANDLE;
    VkDescriptorPool sprite_desc_pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sprite_desc_sets_;
    std::vector<GpuTexture> sprite_textures_;
    std::vector<SpriteBatchData> sprite_batches_;
    u32 sprite_vb_vertex_cap_ = 0u;
    static constexpr std::size_t kUiTextureSlotCount = static_cast<std::size_t>(UiTextureSlot::Count);
    VkPipelineLayout hud_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline hud_pipeline_ = VK_NULL_HANDLE;
    VkPipeline hud_additive_pipeline_ = VK_NULL_HANDLE;
    std::array<VkBuffer, kMaxFramesInFlight> hud_vb_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight> hud_vb_mem_{};
    std::array<void*, kMaxFramesInFlight> hud_vb_mapped_{};
    std::size_t hud_vb_capacity_ = 0;
    std::vector<HudVertexData> hud_cpu_vertices_;
    std::vector<HudDrawBatch> hud_batches_;
    u32 hud_vb_dirty_mask_ = 0u;
    u32 hud_vertex_count_ = 0;
    VkDescriptorPool hud_desc_pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kUiTextureSlotCount> ui_desc_sets_{};
    std::array<GpuTexture, kUiTextureSlotCount> ui_textures_{};
    GpuTexture ui_white_fallback_tex_{};
    std::array<VkBuffer, kMaxFramesInFlight> vm_vb_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight> vm_vb_mem_{};
    std::array<void*, kMaxFramesInFlight> vm_vb_mapped_{};
    std::size_t vm_vb_capacity_ = 0;
    std::vector<WorldVertexData> vm_cpu_vertices_;
    u32 vm_vb_dirty_mask_ = 0u;
    VkBuffer vm_ib_ = VK_NULL_HANDLE;
    VkDeviceMemory vm_ib_mem_ = VK_NULL_HANDLE;
    u32 vm_index_count_ = 0u;
    VkDescriptorPool vm_desc_pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> vm_desc_sets_;
    std::vector<GpuTexture> vm_textures_;
    GpuTexture vm_white_tex_{};
    std::vector<WorldBatchData> vm_batches_;
    bool has_viewmodel_ = false;
    std::array<VkBuffer, kMaxFramesInFlight> dyn_ent_vb_{VK_NULL_HANDLE, VK_NULL_HANDLE};
    std::array<VkDeviceMemory, kMaxFramesInFlight> dyn_ent_vb_mem_{VK_NULL_HANDLE, VK_NULL_HANDLE};
    std::array<void*, kMaxFramesInFlight> dyn_ent_vb_mapped_{nullptr, nullptr};
    std::vector<WorldVertexData> dyn_ent_cpu_vertices_;
    std::vector<WorldBatchData> dyn_ent_batches_;
    u32 dyn_ent_vb_dirty_mask_ = 0u;
    std::size_t dyn_ent_vb_capacity_ = 0;
    u32 dyn_ent_vertex_count_ = 0;
    VkDescriptorPool dyn_ent_model_desc_pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> dyn_ent_model_desc_sets_;
    std::vector<GpuTexture> dyn_ent_model_textures_;
    VkDescriptorPool dyn_ent_desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet dyn_ent_desc_set_ = VK_NULL_HANDLE;
    std::array<VkBuffer, kMaxFramesInFlight> dyn_sprite_vb_{VK_NULL_HANDLE, VK_NULL_HANDLE};
    std::array<VkDeviceMemory, kMaxFramesInFlight> dyn_sprite_vb_mem_{VK_NULL_HANDLE, VK_NULL_HANDLE};
    std::array<void*, kMaxFramesInFlight> dyn_sprite_vb_mapped_{nullptr, nullptr};
    std::size_t dyn_sprite_vb_capacity_ = 0;
    u32 dyn_sprite_vertex_count_ = 0;
    u32 dyn_sprite_vb_dirty_mask_ = 0u;
    std::vector<SpriteVertexData> dyn_sprite_cpu_vertices_;
    GpuTexture dyn_sprite_glow_tex_{};
    VkDescriptorPool dyn_sprite_desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet dyn_sprite_desc_set_ = VK_NULL_HANDLE;
    std::array<VkBuffer, kMaxFramesInFlight> decal_vb_{VK_NULL_HANDLE, VK_NULL_HANDLE};
    std::array<VkDeviceMemory, kMaxFramesInFlight> decal_vb_mem_{VK_NULL_HANDLE, VK_NULL_HANDLE};
    std::array<void*, kMaxFramesInFlight> decal_vb_mapped_{nullptr, nullptr};
    std::size_t decal_vb_capacity_ = 0;
    u32 decal_vertex_count_ = 0;
    u32 decal_vb_dirty_mask_ = 0u;
    std::vector<WorldVertexData> decal_cpu_vertices_;
    GpuTexture decal_tex_{};
    GpuTexture decal_white_tex_{};
    VkDescriptorPool decal_desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet decal_desc_set_ = VK_NULL_HANDLE;
    GpuTexture dyn_ent_tex_{};
    GpuTexture dyn_ent_white_tex_{};
    VkCommandPool command_pool_ = VK_NULL_HANDLE;
    std::array<FrameSync, kMaxFramesInFlight> frames_{};
    u32 current_frame_ = 0;
    void init_pipeline_cache();
    void save_and_destroy_pipeline_cache();
    u32 requested_width_ = 1280;
    u32 requested_height_ = 720;
    f32 max_anisotropy_ = 1.0f;
    bool filter_linear_ = true;
    f32 requested_anisotropy_ = 8.0f;
    std::string pipeline_cache_path_;
    VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
    bool vsync_enabled_ = false;
    bool independent_blend_supported_ = false;
    bool needs_recreate_ = false;
    bool temporal_reset_pending_ = true;
    u32 effective_api_version_ = VK_API_VERSION_1_0;
    RtGbufferPassResources rt_gbuf_{};
    vk::VkRtContext rt_ctx_{};
    std::unique_ptr<upscalers::UpscalerRegistry> upscalers_;
    bool rt_world_verts_synced_ = false;
    bool rt_dyn_ent_verts_synced_ = false;
    std::vector<WorldVertexData> world_vb_cpu_;
    NeuralRenderConfig neural_config_{};
    bool dlss_nr_last_frame_active_ = false;
    u32 total_frame_counter_ = 0u;
    math::Mat4 prev_vp_unjittered_{};
    bool has_prev_vp_ = false;
    RayTracingConfig rt_config_{};
    FrameStats last_frame_stats_{};
    DeviceInfo info_;
    VulkanCommandList cmd_list_;
};

} // namespace gsr::rhi::vk_detail

#endif // defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
