#include "vulkan/vk_device.hpp"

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

#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
#include "bsp_world_frag_spv.hpp"
#include "bsp_alphatest_frag_spv.hpp"
#include "bsp_trans_frag_spv.hpp"
#include "bsp_world_vert_spv.hpp"
#include "hud_2d_frag_spv.hpp"
#include "hud_2d_vert_spv.hpp"
#include "skybox_frag_spv.hpp"
#include "skybox_vert_spv.hpp"
#include "sprite_frag_spv.hpp"
#include "sprite_vert_spv.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace gsr::rhi {

namespace {

constexpr u32 kVendorQualcomm    = 0x5143u; // Adreno (tile-based)
constexpr u32 kVendorARM         = 0x13B5u; // Mali (tile-based)
constexpr u32 kVendorImagination = 0x1010u; // PowerVR (tile-based)
constexpr u32 kMaxFramesInFlight = 2u;
constexpr u32 kAllFrameSlotsMask = (1u << kMaxFramesInFlight) - 1u;

bool is_tile_based_vendor(u32 vendor_id) noexcept {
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

bool is_srgb_vk_format(VkFormat fmt) noexcept {
    switch (fmt) {
        case VK_FORMAT_R8G8B8A8_SRGB:
        case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
            return true;
        default:
            return false;
    }
}

f32 srgb_channel_to_linear(f32 c) noexcept {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

std::array<SkyboxVertex, 36> build_skybox_vertices() {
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

bool has_instance_layer(const char* layer_name) {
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

bool has_device_extension(VkPhysicalDevice gpu, const char* ext_name) {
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

QueueSelection find_queue_families(VkPhysicalDevice gpu, VkSurfaceKHR surface) {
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

u32 find_memory_type(VkPhysicalDevice gpu, u32 type_bits, VkMemoryPropertyFlags props) {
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

VkFormat choose_depth_format(VkPhysicalDevice gpu) {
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

VkSurfaceFormatKHR choose_surface_format(const std::vector<VkSurfaceFormatKHR>& formats) {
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

VkCompositeAlphaFlagBitsKHR choose_composite_alpha(VkCompositeAlphaFlagsKHR supported) noexcept {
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

bool is_rotated_90_or_270(VkSurfaceTransformFlagBitsKHR transform) noexcept {
    return transform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR ||
           transform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
}

math::Mat4 make_pre_transform_matrix(VkSurfaceTransformFlagBitsKHR transform) noexcept {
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

bool create_native_surface(VkInstance instance, const NativeSurfaceDesc& desc, VkSurfaceKHR& out_surface) {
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

bool has_native_surface_request(const NativeSurfaceDesc& desc) noexcept {
#if defined(_WIN32) || defined(__ANDROID__)
    return desc.window_handle != nullptr;
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
    return desc.display_handle != nullptr && desc.x11_window != 0;
#else
    (void)desc;
    return false;
#endif
}

VkPresentModeKHR choose_present_mode(VkPhysicalDevice gpu, VkSurfaceKHR surface, bool vsync) {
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

const char* present_mode_name(VkPresentModeKHR mode) noexcept {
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
        , info_(std::move(info)) {}

    ~VulkanDevice() override {
        wait_idle();
        destroy_dynamic_fx_resources();
        destroy_dynamic_entity_resources();
        destroy_viewmodel_resources();
        destroy_hud_resources();
        destroy_sprite_resources();
        destroy_skybox_resources();
        destroy_world_resources();
        destroy_swapchain_resources();
        destroy_render_resources();
        save_and_destroy_pipeline_cache();
        if (device_ != VK_NULL_HANDLE) {
            vkDestroyDevice(device_, nullptr);
            device_ = VK_NULL_HANDLE;
        }
        if (surface_ != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(instance_, surface_, nullptr);
            surface_ = VK_NULL_HANDLE;
        }
        if (instance_ != VK_NULL_HANDLE) {
            vkDestroyInstance(instance_, nullptr);
            instance_ = VK_NULL_HANDLE;
        }
        core::log_info("RHI/Vulkan", "Destroyed Vulkan device, world/skybox/sprite resources, swapchain, and instance.");
    }

    Result<bool> initialize_presentation() {
        if (surface_ == VK_NULL_HANDLE) {
            return true;
        }

        depth_format_ = choose_depth_format(physical_device_);

        if (!create_command_pool_and_sync()) {
            return Error{"Failed to create Vulkan command pool or synchronization primitives"};
        }
        if (!create_swapchain_and_framebuffers()) {
            return Error{"Failed to create Vulkan swapchain and framebuffers"};
        }
        if (!create_skybox_vertex_buffer()) {
            return Error{"Failed to upload skybox geometry buffer to Vulkan"};
        }
        init_pipeline_cache();
        if (!create_world_skybox_sprite_pipelines()) {
            return Error{"Failed to create Vulkan BSP world / skybox / sprite graphics pipelines"};
        }

        info_.has_swapchain = true;
        return true;
    }

    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}

    Extent2D display_extent() const noexcept override {
        return {display_extent_.width, display_extent_.height};
    }

    void set_vsync(bool enabled) override {
        if (vsync_enabled_ != enabled) {
            vsync_enabled_ = enabled;
            needs_recreate_ = true;
            core::log_info("RHI/Vulkan", std::string("VSync ") + (enabled ? "ON (FIFO)" : "OFF (Uncapped FPS)") + " - recreating swapchain.");
        }
    }

    bool vsync_enabled() const noexcept override {
        return vsync_enabled_;
    }

    void set_texture_filter(bool linear, f32 anisotropy) override {
        const f32 clamped_aniso = std::clamp(anisotropy, 1.0f, 16.0f);
        if (linear == filter_linear_ && std::abs(clamped_aniso - requested_anisotropy_) < 0.01f) {
            return;
        }
        filter_linear_ = linear;
        requested_anisotropy_ = clamped_aniso;
        if (device_ == VK_NULL_HANDLE || diffuse_sampler_ == VK_NULL_HANDLE) {
            return;
        }

        wait_idle();

        const VkSamplerCreateInfo diff_samp = build_diffuse_sampler_info();
        VkSampler new_sampler = VK_NULL_HANDLE;
        if (vkCreateSampler(device_, &diff_samp, nullptr, &new_sampler) != VK_SUCCESS) {
            core::log_warn("RHI/Vulkan", "Failed to recreate diffuse sampler for live texture filter change.");
            return;
        }

        const VkSampler old_sampler = diffuse_sampler_;
        diffuse_sampler_ = new_sampler;

        std::vector<VkDescriptorImageInfo> infos;
        std::vector<VkDescriptorSet> targets;
        const std::size_t world_count = std::min(world_desc_sets_.size(), world_textures_.size());
        const std::size_t dyn_model_count = std::min(dyn_ent_model_desc_sets_.size(), dyn_ent_model_textures_.size());
        const std::size_t vm_count = std::min(vm_desc_sets_.size(), vm_textures_.size());
        infos.reserve(world_count + dyn_model_count + vm_count + 1u);
        targets.reserve(world_count + dyn_model_count + vm_count + 1u);

        for (std::size_t i = 0; i < world_count; ++i) {
            if (world_desc_sets_[i] != VK_NULL_HANDLE && world_textures_[i].view != VK_NULL_HANDLE) {
                infos.push_back({diffuse_sampler_, world_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
                targets.push_back(world_desc_sets_[i]);
            }
        }
        if (dyn_ent_desc_set_ != VK_NULL_HANDLE && dyn_ent_tex_.view != VK_NULL_HANDLE) {
            infos.push_back({diffuse_sampler_, dyn_ent_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
            targets.push_back(dyn_ent_desc_set_);
        }
        for (std::size_t i = 0; i < dyn_model_count; ++i) {
            if (dyn_ent_model_desc_sets_[i] != VK_NULL_HANDLE && dyn_ent_model_textures_[i].view != VK_NULL_HANDLE) {
                infos.push_back({diffuse_sampler_, dyn_ent_model_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
                targets.push_back(dyn_ent_model_desc_sets_[i]);
            }
        }
        for (std::size_t i = 0; i < vm_count; ++i) {
            if (vm_desc_sets_[i] != VK_NULL_HANDLE && vm_textures_[i].view != VK_NULL_HANDLE) {
                infos.push_back({diffuse_sampler_, vm_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
                targets.push_back(vm_desc_sets_[i]);
            }
        }

        if (!infos.empty()) {
            std::vector<VkWriteDescriptorSet> writes;
            writes.reserve(infos.size());
            for (std::size_t i = 0; i < infos.size(); ++i) {
                writes.push_back(VkWriteDescriptorSet{
                    VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    nullptr,
                    targets[i],
                    0u,
                    0u,
                    1u,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    &infos[i],
                    nullptr,
                    nullptr
                });
            }
            vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0u, nullptr);
        }

        if (old_sampler != VK_NULL_HANDLE) {
            vkDestroySampler(device_, old_sampler, nullptr);
        }

        core::log_info(
            "RHI/Vulkan",
            std::string("Updated texture filter: ") + (filter_linear_ ? "Linear" : "Nearest") +
                ", anisotropy=" + std::to_string(static_cast<u32>(diff_samp.maxAnisotropy)) + "x (" +
                std::to_string(infos.size()) + " descriptor sets rebound)."
        );
    }

    [[nodiscard]] bool texture_filter_linear() const noexcept override {
        return filter_linear_;
    }

    [[nodiscard]] f32 texture_anisotropy() const noexcept override {
        return requested_anisotropy_;
    }

    [[nodiscard]] FrameStats last_frame_stats() const noexcept override {
        return last_frame_stats_;
    }

    Result<bool> upload_hud_font(const WorldTextureData& atlas) override {
        return upload_ui_texture(UiTextureSlot::Font, atlas);
    }

    Result<bool> upload_ui_texture(UiTextureSlot slot, const WorldTextureData& texture) override {
        const std::size_t slot_idx = static_cast<std::size_t>(slot);
        if (slot_idx >= kUiTextureSlotCount) {
            return Error{"Invalid UI texture slot"};
        }
        if (texture.width == 0 || texture.height == 0 || texture.rgba8.empty()) {
            return Error{"Empty UI texture data"};
        }
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || single_tex_desc_layout_ == VK_NULL_HANDLE) {
            return true;
        }

        wait_idle();
        if (!ensure_hud_base_resources()) {
            return Error{"Failed to initialize 2D HUD Vulkan resources"};
        }

        GpuTexture new_tex{};
        if (!upload_rgba8_texture(texture, new_tex)) {
            return Error{"Failed to upload 2D UI texture"};
        }

        destroy_gpu_texture(ui_textures_[slot_idx]);
        ui_textures_[slot_idx] = new_tex;

        VkDescriptorImageInfo img_info{lightmap_sampler_, ui_textures_[slot_idx].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = ui_desc_sets_[slot_idx];
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &img_info;
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        return true;
    }

    void update_hud_vertices(std::span<const HudVertexData> vertices) override {
        if (hud_vb_capacity_ == 0) {
            hud_cpu_vertices_.clear();
            hud_vertex_count_ = 0;
            hud_vb_dirty_mask_ = 0u;
            return;
        }
        const std::size_t count = std::min(vertices.size(), hud_vb_capacity_);
        hud_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(count));
        hud_vertex_count_ = static_cast<u32>(count);
        hud_vb_dirty_mask_ = (count > 0) ? kAllFrameSlotsMask : 0u;
    }

    void update_hud_batches(std::span<const HudDrawBatch> batches) override {
        hud_batches_.assign(batches.begin(), batches.end());
    }

    Result<bool> upload_viewmodel(const ViewmodelUploadData& vm) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || world_desc_layout_ == VK_NULL_HANDLE) {
            return true;
        }
        wait_idle();
        destroy_viewmodel_resources();

        if (vm.vertices.empty() || vm.indices.empty() || vm.textures.empty()) {
            return true;
        }

        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(vm.vertices.size() * sizeof(WorldVertexData));
        const VkDeviceSize ib_size = static_cast<VkDeviceSize>(vm.indices.size() * sizeof(u32));

        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, vm_vb_[i], vm_vb_mem_[i]) ||
                vkMapMemory(device_, vm_vb_mem_[i], 0, vb_size, 0, &vm_vb_mapped_[i]) != VK_SUCCESS) {
                destroy_viewmodel_resources();
                return Error{"Failed to allocate viewmodel vertex buffer"};
            }
            std::memcpy(vm_vb_mapped_[i], vm.vertices.data(), static_cast<std::size_t>(vb_size));
        }
        vm_vb_capacity_ = vm.vertices.size();
        vm_cpu_vertices_.assign(vm.vertices.begin(), vm.vertices.end());
        vm_vb_dirty_mask_ = 0u;

        if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, host_flags, vm_ib_, vm_ib_mem_)) {
            destroy_viewmodel_resources();
            return Error{"Failed to allocate viewmodel index buffer"};
        }
        void* ib_map = nullptr;
        if (vkMapMemory(device_, vm_ib_mem_, 0, ib_size, 0, &ib_map) != VK_SUCCESS) {
            destroy_viewmodel_resources();
            return Error{"Failed to map viewmodel index buffer"};
        }
        std::memcpy(ib_map, vm.indices.data(), static_cast<std::size_t>(ib_size));
        vkUnmapMemory(device_, vm_ib_mem_);
        vm_index_count_ = static_cast<u32>(vm.indices.size());

        // 4x4 white fallback lightmap for binding 1
        static constexpr std::array<u8, 64> kWhite4x4 = {
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255
        };
        if (!upload_rgba8_texture(WorldTextureData{4, 4, kWhite4x4}, vm_white_tex_)) {
            destroy_viewmodel_resources();
            return Error{"Failed to upload viewmodel white texture"};
        }

        if (!create_texture_images_batch(vm.textures, true, vm_textures_)) {
            destroy_viewmodel_resources();
            return Error{"Failed to upload viewmodel skin textures"};
        }

        const u32 tex_count = static_cast<u32>(vm_textures_.size());
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, tex_count * 2u};
        VkDescriptorPoolCreateInfo pool_ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, tex_count, 1, &pool_size};
        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &vm_desc_pool_) != VK_SUCCESS) {
            destroy_viewmodel_resources();
            return Error{"Failed to create viewmodel descriptor pool"};
        }

        std::vector<VkDescriptorSetLayout> layouts(tex_count, world_desc_layout_);
        VkDescriptorSetAllocateInfo alloc_i{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, vm_desc_pool_, tex_count, layouts.data()};
        vm_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
        if (vkAllocateDescriptorSets(device_, &alloc_i, vm_desc_sets_.data()) != VK_SUCCESS) {
            destroy_viewmodel_resources();
            return Error{"Failed to allocate viewmodel descriptor sets"};
        }

        for (u32 i = 0; i < tex_count; ++i) {
            VkDescriptorImageInfo diff_i{diffuse_sampler_, vm_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo lm_i{lightmap_sampler_, vm_white_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            std::array<VkWriteDescriptorSet, 2> w{};
            w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, vm_desc_sets_[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_i, nullptr, nullptr};
            w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, vm_desc_sets_[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_i, nullptr, nullptr};
            vkUpdateDescriptorSets(device_, 2, w.data(), 0, nullptr);
        }

        vm_batches_.assign(vm.batches.begin(), vm.batches.end());
        has_viewmodel_ = true;
        return true;
    }

    void update_viewmodel_vertices(std::span<const WorldVertexData> vertices) override {
        if (!has_viewmodel_ || vm_vb_capacity_ == 0 || vertices.empty()) {
            return;
        }
        const std::size_t n = std::min(vertices.size(), vm_vb_capacity_);
        if (vm_cpu_vertices_.size() < n) {
            vm_cpu_vertices_.resize(n);
        }
        std::memcpy(vm_cpu_vertices_.data(), vertices.data(), n * sizeof(WorldVertexData));
        vm_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    Result<bool> upload_dynamic_entity_textures(std::span<const WorldTextureData> textures) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || world_desc_layout_ == VK_NULL_HANDLE) {
            return true;
        }
        wait_idle();
        destroy_dynamic_entity_model_textures();
        if (textures.empty()) {
            return true;
        }

        static constexpr std::array<u8, 64> kWhite4x4 = {
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
            255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255
        };
        if (dyn_ent_white_tex_.image == VK_NULL_HANDLE) {
            if (!upload_rgba8_texture(WorldTextureData{4, 4, kWhite4x4}, dyn_ent_white_tex_)) {
                return Error{"Failed to upload dynamic entity white lightmap"};
            }
        }

        if (!create_texture_images_batch(textures, true, dyn_ent_model_textures_)) {
            destroy_dynamic_entity_model_textures();
            return Error{"Failed to upload player MDL textures"};
        }

        const u32 tex_count = static_cast<u32>(dyn_ent_model_textures_.size());
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, tex_count * 2u};
        VkDescriptorPoolCreateInfo pool_ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, tex_count, 1u, &pool_size};
        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &dyn_ent_model_desc_pool_) != VK_SUCCESS) {
            destroy_dynamic_entity_model_textures();
            return Error{"Failed to create player MDL descriptor pool"};
        }
        std::vector<VkDescriptorSetLayout> layouts(tex_count, world_desc_layout_);
        VkDescriptorSetAllocateInfo alloc_i{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dyn_ent_model_desc_pool_, tex_count, layouts.data()};
        dyn_ent_model_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
        if (vkAllocateDescriptorSets(device_, &alloc_i, dyn_ent_model_desc_sets_.data()) != VK_SUCCESS) {
            destroy_dynamic_entity_model_textures();
            return Error{"Failed to allocate player MDL descriptor sets"};
        }
        for (u32 i = 0; i < tex_count; ++i) {
            VkDescriptorImageInfo diff_i{diffuse_sampler_, dyn_ent_model_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo lm_i{lightmap_sampler_, dyn_ent_white_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            std::array<VkWriteDescriptorSet, 2> w{};
            w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_ent_model_desc_sets_[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_i, nullptr, nullptr};
            w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_ent_model_desc_sets_[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_i, nullptr, nullptr};
            vkUpdateDescriptorSets(device_, 2, w.data(), 0, nullptr);
        }
        return true;
    }

    void update_dynamic_entities(
        std::span<const WorldVertexData> vertices,
        std::span<const WorldBatchData> batches = {}
    ) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || world_desc_layout_ == VK_NULL_HANDLE) {
            return;
        }
        if (vertices.empty()) {
            dyn_ent_vertex_count_ = 0;
            dyn_ent_batches_.clear();
            return;
        }

        // Lazily initialize double-buffered dynamic entity VB + procedural HEV fallback texture
        if (dyn_ent_vb_[0] == VK_NULL_HANDLE) {
            constexpr std::size_t kMaxDynVerts = 262144u;
            const VkDeviceSize vb_size = static_cast<VkDeviceSize>(kMaxDynVerts * sizeof(WorldVertexData));
            const VkMemoryPropertyFlags host_flags =
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
                if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, dyn_ent_vb_[i], dyn_ent_vb_mem_[i]) ||
                    vkMapMemory(device_, dyn_ent_vb_mem_[i], 0, vb_size, 0, &dyn_ent_vb_mapped_[i]) != VK_SUCCESS) {
                    wait_idle();
                    destroy_dynamic_entity_resources();
                    return;
                }
            }
            dyn_ent_vb_capacity_ = kMaxDynVerts;

            std::vector<u8> skin(64u * 16u * 4u, 255u);
            for (u32 y = 0; y < 16u; ++y) {
                for (u32 x = 0; x < 64u; ++x) {
                    u8 r = 224, g = 122, b = 20;
                    if (x >= 16 && x < 32) { r = 42; g = 46; b = 54; }
                    else if (x >= 32 && x < 48) { r = 64; g = 210; b = 235; }
                    else if (x >= 48) { r = 136; g = 144; b = 156; }
                    const std::size_t idx = (static_cast<std::size_t>(y) * 64u + x) * 4u;
                    skin[idx + 0] = r; skin[idx + 1] = g; skin[idx + 2] = b; skin[idx + 3] = 255u;
                }
            }
            static constexpr std::array<u8, 64> kWhite4x4 = {
                255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
                255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
                255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255,
                255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255
            };
            if (!upload_rgba8_texture(WorldTextureData{64, 16, skin}, dyn_ent_tex_) ||
                (dyn_ent_white_tex_.image == VK_NULL_HANDLE &&
                 !upload_rgba8_texture(WorldTextureData{4, 4, kWhite4x4}, dyn_ent_white_tex_))) {
                wait_idle();
                destroy_dynamic_entity_resources();
                return;
            }

            VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2u};
            VkDescriptorPoolCreateInfo pool_ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1u, 1u, &pool_size};
            if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &dyn_ent_desc_pool_) != VK_SUCCESS) {
                wait_idle();
                destroy_dynamic_entity_resources();
                return;
            }
            VkDescriptorSetAllocateInfo alloc_i{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dyn_ent_desc_pool_, 1u, &world_desc_layout_};
            if (vkAllocateDescriptorSets(device_, &alloc_i, &dyn_ent_desc_set_) != VK_SUCCESS) {
                wait_idle();
                destroy_dynamic_entity_resources();
                return;
            }
            VkDescriptorImageInfo diff_i{diffuse_sampler_, dyn_ent_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo lm_i{lightmap_sampler_, dyn_ent_white_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            std::array<VkWriteDescriptorSet, 2> w{};
            w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_ent_desc_set_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_i, nullptr, nullptr};
            w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_ent_desc_set_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_i, nullptr, nullptr};
            vkUpdateDescriptorSets(device_, 2, w.data(), 0, nullptr);
        }

        const std::size_t n = std::min(vertices.size(), dyn_ent_vb_capacity_);
        dyn_ent_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(n));
        dyn_ent_batches_.assign(batches.begin(), batches.end());
        dyn_ent_vertex_count_ = static_cast<u32>(n);
        dyn_ent_vb_dirty_mask_ = kAllFrameSlotsMask;
    }

    void update_dynamic_sprites(std::span<const SpriteVertexData> vertices) override {
        if (vertices.empty()) {
            dyn_sprite_cpu_vertices_.clear();
            dyn_sprite_vertex_count_ = 0;
            dyn_sprite_vb_dirty_mask_ = 0u;
            return;
        }
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || single_tex_desc_layout_ == VK_NULL_HANDLE) {
            return;
        }
        if (dyn_sprite_vb_[0] == VK_NULL_HANDLE) {
            constexpr std::size_t kMaxDynSprites = 8192u;
            const VkDeviceSize vb_size = static_cast<VkDeviceSize>(kMaxDynSprites * sizeof(SpriteVertexData));
            const VkMemoryPropertyFlags host_flags =
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
                if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags,
                                   dyn_sprite_vb_[i], dyn_sprite_vb_mem_[i]) ||
                    vkMapMemory(device_, dyn_sprite_vb_mem_[i], 0, vb_size, 0, &dyn_sprite_vb_mapped_[i]) != VK_SUCCESS) {
                    wait_idle();
                    destroy_dynamic_sprite_resources();
                    return;
                }
            }
            dyn_sprite_vb_capacity_ = kMaxDynSprites;

            // 32x32 procedural radial glow texture for impact sparks
            constexpr u32 kSz = 32u;
            std::vector<u8> rgba(kSz * kSz * 4u, 0u);
            for (u32 y = 0; y < kSz; ++y) {
                for (u32 x = 0; x < kSz; ++x) {
                    const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                    const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                    const f32 r = std::sqrt(nx * nx + ny * ny);
                    const f32 falloff = std::pow(std::clamp(1.0f - r, 0.0f, 1.0f), 1.8f);
                    const u8 v = static_cast<u8>(std::clamp(falloff * 255.0f, 0.0f, 255.0f));
                    const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
                    rgba[o + 0] = 255u;
                    rgba[o + 1] = 255u;
                    rgba[o + 2] = 255u;
                    rgba[o + 3] = v;
                }
            }
            if (!upload_rgba8_texture(WorldTextureData{kSz, kSz, rgba}, dyn_sprite_glow_tex_)) {
                wait_idle();
                destroy_dynamic_sprite_resources();
                return;
            }
            VkDescriptorPoolSize pool_sz{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u};
            VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1u, 1u, &pool_sz};
            if (vkCreateDescriptorPool(device_, &pci, nullptr, &dyn_sprite_desc_pool_) != VK_SUCCESS) {
                wait_idle();
                destroy_dynamic_sprite_resources();
                return;
            }
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dyn_sprite_desc_pool_, 1u, &single_tex_desc_layout_};
            if (vkAllocateDescriptorSets(device_, &ai, &dyn_sprite_desc_set_) != VK_SUCCESS) {
                wait_idle();
                destroy_dynamic_sprite_resources();
                return;
            }
            VkDescriptorImageInfo img_i{lightmap_sampler_, dyn_sprite_glow_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dyn_sprite_desc_set_, 0, 0, 1,
                                   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_i, nullptr, nullptr};
            vkUpdateDescriptorSets(device_, 1u, &w, 0u, nullptr);
        }

        const std::size_t count = std::min(vertices.size(), dyn_sprite_vb_capacity_);
        dyn_sprite_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(count));
        dyn_sprite_vertex_count_ = static_cast<u32>(count);
        dyn_sprite_vb_dirty_mask_ = (count > 0u) ? kAllFrameSlotsMask : 0u;
    }

    void update_decals(std::span<const WorldVertexData> vertices) override {
        if (vertices.empty()) {
            decal_cpu_vertices_.clear();
            decal_vertex_count_ = 0;
            decal_vb_dirty_mask_ = 0u;
            return;
        }
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE || world_desc_layout_ == VK_NULL_HANDLE) {
            return;
        }
        if (decal_vb_[0] == VK_NULL_HANDLE) {
            constexpr std::size_t kMaxDecalVerts = 256u * 6u;
            const VkDeviceSize vb_size = static_cast<VkDeviceSize>(kMaxDecalVerts * sizeof(WorldVertexData));
            const VkMemoryPropertyFlags host_flags =
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
                if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags,
                                   decal_vb_[i], decal_vb_mem_[i]) ||
                    vkMapMemory(device_, decal_vb_mem_[i], 0, vb_size, 0, &decal_vb_mapped_[i]) != VK_SUCCESS) {
                    wait_idle();
                    destroy_decal_resources();
                    return;
                }
            }
            decal_vb_capacity_ = kMaxDecalVerts;

            // 32x32 procedural charred bullet-hole texture (dark center, soft radial alpha falloff)
            constexpr u32 kSz = 32u;
            std::vector<u8> rgba(kSz * kSz * 4u, 0u);
            for (u32 y = 0; y < kSz; ++y) {
                for (u32 x = 0; x < kSz; ++x) {
                    const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                    const f32 ny = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSz) * 2.0f - 1.0f;
                    const f32 r = std::sqrt(nx * nx + ny * ny);
                    const std::size_t o = (static_cast<std::size_t>(y) * kSz + x) * 4u;
                    if (r < 0.35f) {
                        rgba[o + 0] = 14u; rgba[o + 1] = 12u; rgba[o + 2] = 10u; rgba[o + 3] = 240u;
                    } else if (r < 0.85f) {
                        const f32 t = (r - 0.35f) / 0.50f;
                        const f32 shade = 24.0f + 40.0f * t;
                        const f32 alpha = (1.0f - t) * (1.0f - t) * 210.0f;
                        rgba[o + 0] = static_cast<u8>(shade);
                        rgba[o + 1] = static_cast<u8>(shade * 0.92f);
                        rgba[o + 2] = static_cast<u8>(shade * 0.85f);
                        rgba[o + 3] = static_cast<u8>(std::clamp(alpha, 0.0f, 255.0f));
                    } else {
                        rgba[o + 0] = 0u; rgba[o + 1] = 0u; rgba[o + 2] = 0u; rgba[o + 3] = 0u;
                    }
                }
            }
            const std::array<u8, 4> white = {255u, 255u, 255u, 255u};
            if (!upload_rgba8_texture(WorldTextureData{kSz, kSz, rgba}, decal_tex_) ||
                !upload_rgba8_texture(WorldTextureData{1u, 1u, white}, decal_white_tex_)) {
                wait_idle();
                destroy_decal_resources();
                return;
            }
            VkDescriptorPoolSize pool_sz{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2u};
            VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1u, 1u, &pool_sz};
            if (vkCreateDescriptorPool(device_, &pci, nullptr, &decal_desc_pool_) != VK_SUCCESS) {
                wait_idle();
                destroy_decal_resources();
                return;
            }
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, decal_desc_pool_, 1u, &world_desc_layout_};
            if (vkAllocateDescriptorSets(device_, &ai, &decal_desc_set_) != VK_SUCCESS) {
                wait_idle();
                destroy_decal_resources();
                return;
            }
            VkDescriptorImageInfo diff_i{lightmap_sampler_, decal_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo lm_i{lightmap_sampler_, decal_white_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            std::array<VkWriteDescriptorSet, 2> w{};
            w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, decal_desc_set_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_i, nullptr, nullptr};
            w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, decal_desc_set_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_i, nullptr, nullptr};
            vkUpdateDescriptorSets(device_, static_cast<u32>(w.size()), w.data(), 0u, nullptr);
        }

        const std::size_t count = std::min(vertices.size(), decal_vb_capacity_);
        decal_cpu_vertices_.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(count));
        decal_vertex_count_ = static_cast<u32>(count);
        decal_vb_dirty_mask_ = (count > 0u) ? kAllFrameSlotsMask : 0u;
    }

    void resize(u32 width, u32 height) override {
        requested_width_ = width;
        requested_height_ = height;
        needs_recreate_ = true;
    }

    Result<bool> upload_world(const WorldUploadData& world) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
            return true;
        }
        if (world.vertices.empty() || world.indices.empty() || world.textures.empty()) {
            return Error{"World upload data is empty"};
        }

        wait_idle();
        destroy_world_resources();

        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        const VkMemoryPropertyFlags unified_flags =
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(world.vertices.size() * sizeof(WorldVertexData));
        const VkDeviceSize ib_size = static_cast<VkDeviceSize>(world.indices.size() * sizeof(u32));

        // Fast path 1: Unified / ReBAR DEVICE_LOCAL + HOST_VISIBLE VRAM (zero staging copy overhead on iGPUs, Android & ReBAR!)
        bool vb_unified = true;
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, unified_flags, world_vb_[i], world_vb_mem_[i]) ||
                vkMapMemory(device_, world_vb_mem_[i], 0, vb_size, 0, &world_vb_mapped_[i]) != VK_SUCCESS) {
                vb_unified = false;
                for (u32 j = 0; j < kMaxFramesInFlight; ++j) {
                    if (world_vb_mapped_[j] != nullptr && world_vb_mem_[j] != VK_NULL_HANDLE) { vkUnmapMemory(device_, world_vb_mem_[j]); world_vb_mapped_[j] = nullptr; }
                    if (world_vb_[j] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_vb_[j], nullptr); world_vb_[j] = VK_NULL_HANDLE; }
                    if (world_vb_mem_[j] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_vb_mem_[j], nullptr); world_vb_mem_[j] = VK_NULL_HANDLE; }
                }
                break;
            }
            std::memcpy(world_vb_mapped_[i], world.vertices.data(), static_cast<std::size_t>(vb_size));
        }

        // Fast path 2: Pure DEVICE_LOCAL VRAM for discrete GPUs without ReBAR; fallback to HOST_VISIBLE.
        bool vb_device_local = !vb_unified;
        for (u32 i = 0; vb_device_local && i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(
                    vb_size,
                    VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                    world_vb_[i],
                    world_vb_mem_[i])) {
                vb_device_local = false;
                for (u32 j = 0; j < kMaxFramesInFlight; ++j) {
                    if (world_vb_[j] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_vb_[j], nullptr); world_vb_[j] = VK_NULL_HANDLE; }
                    if (world_vb_mem_[j] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_vb_mem_[j], nullptr); world_vb_mem_[j] = VK_NULL_HANDLE; }
                }
                break;
            }
        }
        if (!vb_unified && !vb_device_local) {
            for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
                if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, world_vb_[i], world_vb_mem_[i])) {
                    destroy_world_resources();
                    return Error{"Failed to allocate BSP world vertex buffer"};
                }
                if (vkMapMemory(device_, world_vb_mem_[i], 0, vb_size, 0, &world_vb_mapped_[i]) != VK_SUCCESS) {
                    destroy_world_resources();
                    return Error{"Failed to map BSP world vertex buffer"};
                }
                std::memcpy(world_vb_mapped_[i], world.vertices.data(), static_cast<std::size_t>(vb_size));
            }
        }
        world_vb_device_local_ = vb_device_local;
        world_vb_capacity_ = world.vertices.size();

        bool ib_unified = true;
        bool ib_device_local = false;
        const VkMemoryPropertyFlags unified_ib_flags =
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, unified_ib_flags, world_ib_[i], world_ib_mem_[i]) ||
                vkMapMemory(device_, world_ib_mem_[i], 0, ib_size, 0, &world_ib_mapped_[i]) != VK_SUCCESS) {
                ib_unified = false;
                for (u32 j = 0; j < kMaxFramesInFlight; ++j) {
                    if (world_ib_mapped_[j] != nullptr && world_ib_mem_[j] != VK_NULL_HANDLE) {
                        vkUnmapMemory(device_, world_ib_mem_[j]);
                        world_ib_mapped_[j] = nullptr;
                    }
                    if (world_ib_[j] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_ib_[j], nullptr); world_ib_[j] = VK_NULL_HANDLE; }
                    if (world_ib_mem_[j] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_ib_mem_[j], nullptr); world_ib_mem_[j] = VK_NULL_HANDLE; }
                }
                break;
            }
            std::memcpy(world_ib_mapped_[i], world.indices.data(), static_cast<std::size_t>(ib_size));
        }
        if (!ib_unified) {
            ib_device_local = true;
            for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
                if (!create_buffer(
                        ib_size,
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                        world_ib_[i],
                        world_ib_mem_[i])) {
                    ib_device_local = false;
                    for (u32 j = 0; j < kMaxFramesInFlight; ++j) {
                        if (world_ib_[j] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_ib_[j], nullptr); world_ib_[j] = VK_NULL_HANDLE; }
                        if (world_ib_mem_[j] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_ib_mem_[j], nullptr); world_ib_mem_[j] = VK_NULL_HANDLE; }
                    }
                    break;
                }
            }
        }
        if (!ib_unified && !ib_device_local) {
            for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
                if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, host_flags, world_ib_[i], world_ib_mem_[i])) {
                    destroy_world_resources();
                    return Error{"Failed to allocate BSP world index buffer"};
                }
                if (vkMapMemory(device_, world_ib_mem_[i], 0, ib_size, 0, &world_ib_mapped_[i]) != VK_SUCCESS) {
                    destroy_world_resources();
                    return Error{"Failed to map BSP world index buffer"};
                }
                std::memcpy(world_ib_mapped_[i], world.indices.data(), static_cast<std::size_t>(ib_size));
            }
        }
        world_ib_device_local_ = ib_device_local;
        world_ib_capacity_ = world.indices.size();
        world_ib_dirty_mask_ = 0u;

        // Upload DEVICE_LOCAL world geometry via one temporary staging buffer and a single copy command buffer.
        if (world_vb_device_local_ || world_ib_device_local_) {
            const VkDeviceSize vb_stage_offset = 0;
            const VkDeviceSize ib_stage_offset = world_vb_device_local_ ? ((vb_size + 3u) & ~VkDeviceSize{3u}) : 0;
            const VkDeviceSize total_stage_size =
                (world_vb_device_local_ ? vb_size : 0) +
                (world_ib_device_local_ ? ((world_vb_device_local_ ? (ib_stage_offset - vb_size) : 0) + ib_size) : 0);

            VkBuffer staging_buf = VK_NULL_HANDLE;
            VkDeviceMemory staging_mem = VK_NULL_HANDLE;
            if (!create_buffer(total_stage_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, host_flags, staging_buf, staging_mem)) {
                destroy_world_resources();
                return Error{"Failed to allocate staging buffer for BSP world geometry"};
            }

            void* stage_mapped = nullptr;
            bool stage_ok = vkMapMemory(device_, staging_mem, 0, total_stage_size, 0, &stage_mapped) == VK_SUCCESS;
            if (stage_ok) {
                auto* dst_bytes = static_cast<u8*>(stage_mapped);
                if (world_vb_device_local_) {
                    std::memcpy(dst_bytes + vb_stage_offset, world.vertices.data(), static_cast<std::size_t>(vb_size));
                }
                if (world_ib_device_local_) {
                    std::memcpy(dst_bytes + ib_stage_offset, world.indices.data(), static_cast<std::size_t>(ib_size));
                }
                vkUnmapMemory(device_, staging_mem);

                VkCommandBufferAllocateInfo cmd_ai{
                    VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u
                };
                VkCommandBuffer cmd = VK_NULL_HANDLE;
                stage_ok = vkAllocateCommandBuffers(device_, &cmd_ai, &cmd) == VK_SUCCESS;
                if (stage_ok) {
                    VkCommandBufferBeginInfo bi{
                        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr
                    };
                    stage_ok = vkBeginCommandBuffer(cmd, &bi) == VK_SUCCESS;
                    if (stage_ok) {
                        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
                            if (world_vb_device_local_) {
                                VkBufferCopy region{vb_stage_offset, 0u, vb_size};
                                vkCmdCopyBuffer(cmd, staging_buf, world_vb_[i], 1u, &region);
                            }
                            if (world_ib_device_local_) {
                                VkBufferCopy region{ib_stage_offset, 0u, ib_size};
                                vkCmdCopyBuffer(cmd, staging_buf, world_ib_[i], 1u, &region);
                            }
                        }
                        stage_ok = vkEndCommandBuffer(cmd) == VK_SUCCESS;
                    }
                    if (stage_ok) {
                        VkSubmitInfo submit{};
                        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                        submit.commandBufferCount = 1u;
                        submit.pCommandBuffers = &cmd;
                        stage_ok = vkQueueSubmit(graphics_queue_, 1u, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
                        if (stage_ok) {
                            vkQueueWaitIdle(graphics_queue_);
                        }
                    }
                    vkFreeCommandBuffers(device_, command_pool_, 1u, &cmd);
                }
            }
            vkDestroyBuffer(device_, staging_buf, nullptr);
            vkFreeMemory(device_, staging_mem, nullptr);

            if (!stage_ok) {
                destroy_world_resources();
                return Error{"Failed to upload BSP world geometry to DEVICE_LOCAL memory"};
            }
        }

        if (!upload_rgba8_texture(world.lightmap_atlas, world_lightmap_)) {
            destroy_world_resources();
            return Error{"Failed to upload BSP lightmap atlas texture"};
        }

        if (!create_texture_images_batch(world.textures, true, world_textures_)) {
            destroy_world_resources();
            return Error{"Failed to upload BSP diffuse textures"};
        }

        const u32 tex_count = static_cast<u32>(world_textures_.size());
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, tex_count * 2u};
        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = tex_count;
        pool_ci.poolSizeCount = 1;
        pool_ci.pPoolSizes = &pool_size;

        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &world_desc_pool_) != VK_SUCCESS) {
            destroy_world_resources();
            return Error{"Failed to create descriptor pool for BSP textures"};
        }

        std::vector<VkDescriptorSetLayout> layouts(tex_count, world_desc_layout_);
        VkDescriptorSetAllocateInfo alloc_info{};
        alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc_info.descriptorPool = world_desc_pool_;
        alloc_info.descriptorSetCount = tex_count;
        alloc_info.pSetLayouts = layouts.data();

        world_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
        if (vkAllocateDescriptorSets(device_, &alloc_info, world_desc_sets_.data()) != VK_SUCCESS) {
            destroy_world_resources();
            return Error{"Failed to allocate descriptor sets for BSP textures"};
        }

        for (u32 i = 0; i < tex_count; ++i) {
            VkDescriptorImageInfo diff_info{diffuse_sampler_, world_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo lm_info{lightmap_sampler_, world_lightmap_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

            std::array<VkWriteDescriptorSet, 2> writes{};
            writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, world_desc_sets_[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &diff_info, nullptr, nullptr};
            writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, world_desc_sets_[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &lm_info, nullptr, nullptr};
            vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0, nullptr);
        }

        world_batches_.assign(world.batches.begin(), world.batches.end());
        has_world_ = true;

        core::log_info(
            "RHI/Vulkan",
            "Uploaded GoldSrc BSP world: " + std::to_string(world.vertices.size()) + " verts, " +
                std::to_string(world.indices.size() / 3) + " tris, " +
                std::to_string(world_batches_.size()) + " texture batches."
        );
        return true;
    }

    void update_world_indices(std::span<const u32> indices, std::span<const WorldBatchData> batches) override {
        if (!has_world_ || world_ib_capacity_ == 0) {
            return;
        }
        if (indices.empty()) {
            world_batches_.clear();
            world_ib_cpu_.clear();
            world_ib_dirty_mask_ = 0u;
            return;
        }
        if (indices.size() > world_ib_capacity_) {
            return;
        }
        world_ib_cpu_.assign(indices.begin(), indices.end());
        world_ib_dirty_mask_ = kAllFrameSlotsMask;
        world_batches_.assign(batches.begin(), batches.end());
    }

    void update_world_vertex_slice(u32 first_vertex, std::span<const WorldVertexData> vertices) override {
        if (!has_world_ || world_vb_capacity_ == 0 || vertices.empty()) {
            return;
        }
        const std::size_t new_start = static_cast<std::size_t>(first_vertex);
        if (new_start > world_vb_capacity_ || vertices.size() > world_vb_capacity_ - new_start) {
            return;
        }
        const std::size_t new_end = new_start + vertices.size();

        for (u32 slot = 0; slot < kMaxFramesInFlight; ++slot) {
            auto& queue = world_vb_pending_slices_[slot];
            bool updated_in_place = false;
            for (std::size_t i = queue.size(); i > 0; --i) {
                auto& entry = queue[i - 1];
                const std::size_t e_start = static_cast<std::size_t>(entry.first_vertex);
                const std::size_t e_end = e_start + entry.vertices.size();
                if (e_start == new_start && e_end == new_end) {
                    std::memcpy(entry.vertices.data(), vertices.data(), vertices.size() * sizeof(WorldVertexData));
                    updated_in_place = true;
                    break;
                }
                if (e_start < new_end && new_start < e_end) {
                    break;
                }
            }
            if (!updated_in_place) {
                std::erase_if(queue, [new_start, new_end](const PendingWorldVertexSlice& entry) {
                    const std::size_t e_start = static_cast<std::size_t>(entry.first_vertex);
                    const std::size_t e_end = e_start + entry.vertices.size();
                    return e_start >= new_start && e_end <= new_end;
                });
                PendingWorldVertexSlice slice{};
                slice.first_vertex = first_vertex;
                slice.vertices.assign(vertices.begin(), vertices.end());
                queue.push_back(std::move(slice));
            }
        }
    }

    Result<bool> upload_skybox(const std::array<WorldTextureData, 6>& faces) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
            return true;
        }

        wait_idle();
        destroy_skybox_resources();

        for (std::size_t i = 0; i < 6; ++i) {
            if (!upload_rgba8_texture(faces[i], skybox_textures_[i])) {
                destroy_skybox_resources();
                return Error{"Failed to upload skybox face texture"};
            }
        }

        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6u};
        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = 6u;
        pool_ci.poolSizeCount = 1;
        pool_ci.pPoolSizes = &pool_size;

        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &skybox_desc_pool_) != VK_SUCCESS) {
            destroy_skybox_resources();
            return Error{"Failed to create skybox descriptor pool"};
        }

        std::array<VkDescriptorSetLayout, 6> layouts;
        layouts.fill(single_tex_desc_layout_);
        VkDescriptorSetAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc.descriptorPool = skybox_desc_pool_;
        alloc.descriptorSetCount = 6u;
        alloc.pSetLayouts = layouts.data();

        if (vkAllocateDescriptorSets(device_, &alloc, skybox_desc_sets_.data()) != VK_SUCCESS) {
            destroy_skybox_resources();
            return Error{"Failed to allocate skybox descriptor sets"};
        }

        for (std::size_t i = 0; i < 6; ++i) {
            // Clamp-to-edge sampler prevents visible corner seams!
            VkDescriptorImageInfo img_info{lightmap_sampler_, skybox_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet write{
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, skybox_desc_sets_[i], 0, 0, 1,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_info, nullptr, nullptr
            };
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }

        has_skybox_ = true;
        return true;
    }

    Result<bool> upload_sprites(const SpriteUploadData& sprites) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
            return true;
        }

        wait_idle();
        destroy_sprite_resources();

        if (sprites.vertices.empty() || sprites.batches.empty() || sprites.textures.empty()) {
            return true;
        }

        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(sprites.vertices.size() * sizeof(SpriteVertexData));

        if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, sprite_vb_, sprite_vb_mem_)) {
            destroy_sprite_resources();
            return Error{"Failed to allocate sprite vertex buffer"};
        }
        void* mapped = nullptr;
        if (vkMapMemory(device_, sprite_vb_mem_, 0, vb_size, 0, &mapped) != VK_SUCCESS) {
            destroy_sprite_resources();
            return Error{"Failed to map sprite vertex buffer"};
        }
        std::memcpy(mapped, sprites.vertices.data(), static_cast<std::size_t>(vb_size));
        vkUnmapMemory(device_, sprite_vb_mem_);
        sprite_vb_vertex_cap_ = static_cast<u32>(sprites.vertices.size());

        sprite_textures_.reserve(sprites.textures.size());
        for (const auto& t : sprites.textures) {
            GpuTexture gpu_tex{};
            if (!upload_rgba8_texture(t, gpu_tex)) {
                destroy_sprite_resources();
                return Error{"Failed to upload sprite texture"};
            }
            sprite_textures_.push_back(gpu_tex);
        }

        const u32 tex_count = static_cast<u32>(sprite_textures_.size());
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, tex_count};
        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = tex_count;
        pool_ci.poolSizeCount = 1;
        pool_ci.pPoolSizes = &pool_size;

        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &sprite_desc_pool_) != VK_SUCCESS) {
            destroy_sprite_resources();
            return Error{"Failed to create sprite descriptor pool"};
        }

        std::vector<VkDescriptorSetLayout> layouts(tex_count, single_tex_desc_layout_);
        VkDescriptorSetAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc.descriptorPool = sprite_desc_pool_;
        alloc.descriptorSetCount = tex_count;
        alloc.pSetLayouts = layouts.data();

        sprite_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
        if (vkAllocateDescriptorSets(device_, &alloc, sprite_desc_sets_.data()) != VK_SUCCESS) {
            destroy_sprite_resources();
            return Error{"Failed to allocate sprite descriptor sets"};
        }

        for (u32 i = 0; i < tex_count; ++i) {
            VkDescriptorImageInfo img_info{lightmap_sampler_, sprite_textures_[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet write{
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sprite_desc_sets_[i], 0, 0, 1,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img_info, nullptr, nullptr
            };
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }

        sprite_batches_.assign(sprites.batches.begin(), sprites.batches.end());
        return true;
    }

    void update_sprite_vertices(std::span<const SpriteVertexData> vertices) override {
        if (surface_ == VK_NULL_HANDLE || sprite_vb_mem_ == VK_NULL_HANDLE ||
            vertices.empty() || vertices.size() > static_cast<std::size_t>(sprite_vb_vertex_cap_)) {
            return;
        }
        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(vertices.size() * sizeof(SpriteVertexData));
        void* mapped = nullptr;
        if (vkMapMemory(device_, sprite_vb_mem_, 0, vb_size, 0, &mapped) == VK_SUCCESS && mapped != nullptr) {
            std::memcpy(mapped, vertices.data(), static_cast<std::size_t>(vb_size));
            vkUnmapMemory(device_, sprite_vb_mem_);
        }
    }

    bool render_demo_frame(const FrameInput& input) override {
        if (surface_ == VK_NULL_HANDLE) {
            return true;
        }
        if (requested_width_ == 0 || requested_height_ == 0) {
            return true;
        }

        if (needs_recreate_ || swapchain_ == VK_NULL_HANDLE) {
            if (!recreate_swapchain()) {
                return false;
            }
        }
        if (swapchain_ == VK_NULL_HANDLE) {
            return true;
        }

        const u32 frame_slot = current_frame_;
        FrameSync& frame = frames_[frame_slot];
        if (vkWaitForFences(device_, 1, &frame.in_flight, VK_TRUE, std::numeric_limits<u64>::max()) != VK_SUCCESS) {
            return false;
        }

        u32 image_index = 0;
        const VkResult acq = vkAcquireNextImageKHR(
            device_,
            swapchain_,
            std::numeric_limits<u64>::max(),
            frame.image_available,
            VK_NULL_HANDLE,
            &image_index
        );

        if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
            if (!recreate_swapchain()) {
                needs_recreate_ = true;
                return false;
            }
            return true;
        }
        if (acq == VK_SUBOPTIMAL_KHR) {
            needs_recreate_ = true;
        } else if (acq != VK_SUCCESS) {
            recover_failed_frame_sync(frame);
            return false;
        }

        if (image_index >= render_finished_semaphores_.size() || image_index >= images_in_flight_.size()) {
            recover_failed_frame_sync(frame);
            return false;
        }

        if (images_in_flight_[image_index] != VK_NULL_HANDLE) {
            if (vkWaitForFences(device_, 1, &images_in_flight_[image_index], VK_TRUE, std::numeric_limits<u64>::max()) != VK_SUCCESS) {
                recover_failed_frame_sync(frame);
                return false;
            }
        }
        images_in_flight_[image_index] = frame.in_flight;

        flush_dynamic_buffers(frame_slot);

        if (vkResetFences(device_, 1, &frame.in_flight) != VK_SUCCESS) {
            recover_failed_frame_sync(frame);
            return false;
        }
        if (vkResetCommandBuffer(frame.cmd_buffer, 0) != VK_SUCCESS) {
            recover_failed_frame_sync(frame);
            return false;
        }
        if (!record_frame_commands(frame.cmd_buffer, image_index, frame_slot, input)) {
            recover_failed_frame_sync(frame);
            return false;
        }

        const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &frame.image_available;
        submit.pWaitDstStageMask = &wait_stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &frame.cmd_buffer;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &render_finished_semaphores_[image_index];

        if (vkQueueSubmit(graphics_queue_, 1, &submit, frame.in_flight) != VK_SUCCESS) {
            recover_failed_frame_sync(frame);
            return false;
        }

        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &render_finished_semaphores_[image_index];
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &image_index;

        const VkResult pres = vkQueuePresentKHR(present_queue_, &present);
        if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR || pres == VK_ERROR_SURFACE_LOST_KHR) {
            needs_recreate_ = true;
        } else if (pres != VK_SUCCESS) {
            return false;
        }

        current_frame_ = (current_frame_ + 1) % kMaxFramesInFlight;
        return true;
    }

    void wait_idle() override {
        if (device_ != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(device_);
        }
    }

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

    void flush_dynamic_buffers(u32 frame_slot) {
        const u32 slot_bit = 1u << frame_slot;

        if ((hud_vb_dirty_mask_ & slot_bit) != 0 && hud_vb_mapped_[frame_slot] != nullptr) {
            const std::size_t count = std::min(hud_cpu_vertices_.size(), hud_vb_capacity_);
            if (count > 0) {
                std::memcpy(hud_vb_mapped_[frame_slot], hud_cpu_vertices_.data(), count * sizeof(HudVertexData));
            }
            hud_vb_dirty_mask_ &= ~slot_bit;
        }

        if ((dyn_sprite_vb_dirty_mask_ & slot_bit) != 0 && dyn_sprite_vb_mapped_[frame_slot] != nullptr) {
            const std::size_t count = std::min(dyn_sprite_cpu_vertices_.size(), dyn_sprite_vb_capacity_);
            if (count > 0) {
                std::memcpy(dyn_sprite_vb_mapped_[frame_slot], dyn_sprite_cpu_vertices_.data(), count * sizeof(SpriteVertexData));
            }
            dyn_sprite_vb_dirty_mask_ &= ~slot_bit;
        }

        if ((decal_vb_dirty_mask_ & slot_bit) != 0 && decal_vb_mapped_[frame_slot] != nullptr) {
            const std::size_t count = std::min(decal_cpu_vertices_.size(), decal_vb_capacity_);
            if (count > 0) {
                std::memcpy(decal_vb_mapped_[frame_slot], decal_cpu_vertices_.data(), count * sizeof(WorldVertexData));
            }
            decal_vb_dirty_mask_ &= ~slot_bit;
        }

        if (has_viewmodel_ && (vm_vb_dirty_mask_ & slot_bit) != 0 && vm_vb_mapped_[frame_slot] != nullptr) {
            const std::size_t count = std::min(vm_cpu_vertices_.size(), vm_vb_capacity_);
            if (count > 0) {
                std::memcpy(vm_vb_mapped_[frame_slot], vm_cpu_vertices_.data(), count * sizeof(WorldVertexData));
            }
            vm_vb_dirty_mask_ &= ~slot_bit;
        }

        if ((dyn_ent_vb_dirty_mask_ & slot_bit) != 0 && dyn_ent_vb_mapped_[frame_slot] != nullptr) {
            const std::size_t count = std::min(dyn_ent_cpu_vertices_.size(), dyn_ent_vb_capacity_);
            if (count > 0) {
                std::memcpy(dyn_ent_vb_mapped_[frame_slot], dyn_ent_cpu_vertices_.data(), count * sizeof(WorldVertexData));
            }
            dyn_ent_vb_dirty_mask_ &= ~slot_bit;
        }

        if (has_world_ && (world_ib_dirty_mask_ & slot_bit) != 0 && world_ib_mapped_[frame_slot] != nullptr) {
            const std::size_t count = std::min(world_ib_cpu_.size(), world_ib_capacity_);
            if (count > 0) {
                std::memcpy(world_ib_mapped_[frame_slot], world_ib_cpu_.data(), count * sizeof(u32));
            }
            world_ib_dirty_mask_ &= ~slot_bit;
        }

        if (has_world_ && world_vb_mapped_[frame_slot] != nullptr) {
            auto& queue = world_vb_pending_slices_[frame_slot];
            auto* dst_base = static_cast<WorldVertexData*>(world_vb_mapped_[frame_slot]);
            for (const auto& slice : queue) {
                const std::size_t first = static_cast<std::size_t>(slice.first_vertex);
                if (!slice.vertices.empty() &&
                    first <= world_vb_capacity_ &&
                    slice.vertices.size() <= world_vb_capacity_ - first) {
                    std::memcpy(
                        dst_base + first,
                        slice.vertices.data(),
                        slice.vertices.size() * sizeof(WorldVertexData)
                    );
                }
            }
            queue.clear();
        }
    }

    bool create_command_pool_and_sync() {
        VkCommandPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool_ci.queueFamilyIndex = queues_.graphics;
        if (vkCreateCommandPool(device_, &pool_ci, nullptr, &command_pool_) != VK_SUCCESS) {
            return false;
        }

        VkCommandBufferAllocateInfo alloc_info{};
        alloc_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc_info.commandPool = command_pool_;
        alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc_info.commandBufferCount = kMaxFramesInFlight;

        std::array<VkCommandBuffer, kMaxFramesInFlight> cmds{};
        if (vkAllocateCommandBuffers(device_, &alloc_info, cmds.data()) != VK_SUCCESS) {
            return false;
        }

        VkSemaphoreCreateInfo sem_ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0};
        VkFenceCreateInfo fence_ci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT};

        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            frames_[i].cmd_buffer = cmds[i];
            if (vkCreateSemaphore(device_, &sem_ci, nullptr, &frames_[i].image_available) != VK_SUCCESS ||
                vkCreateFence(device_, &fence_ci, nullptr, &frames_[i].in_flight) != VK_SUCCESS) {
                return false;
            }
        }
        return true;
    }

    void recover_failed_frame_sync(FrameSync& frame) {
        wait_idle();
        if (frame.in_flight != VK_NULL_HANDLE) {
            for (VkFence& in_flight : images_in_flight_) {
                if (in_flight == frame.in_flight) {
                    in_flight = VK_NULL_HANDLE;
                }
            }
            vkDestroyFence(device_, frame.in_flight, nullptr);
            frame.in_flight = VK_NULL_HANDLE;
        }
        VkFenceCreateInfo fence_ci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT};
        vkCreateFence(device_, &fence_ci, nullptr, &frame.in_flight);

        if (frame.image_available != VK_NULL_HANDLE) {
            vkDestroySemaphore(device_, frame.image_available, nullptr);
            frame.image_available = VK_NULL_HANDLE;
        }
        VkSemaphoreCreateInfo sem_ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0};
        vkCreateSemaphore(device_, &sem_ci, nullptr, &frame.image_available);
    }

    bool create_buffer(
        VkDeviceSize size,
        VkBufferUsageFlags usage,
        VkMemoryPropertyFlags props,
        VkBuffer& out_buf,
        VkDeviceMemory& out_mem
    ) {
        out_buf = VK_NULL_HANDLE;
        out_mem = VK_NULL_HANDLE;

        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ci.size = size;
        ci.usage = usage;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device_, &ci, nullptr, &out_buf) != VK_SUCCESS) {
            out_buf = VK_NULL_HANDLE;
            return false;
        }

        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device_, out_buf, &req);

        const u32 mem_type = find_memory_type(physical_device_, req.memoryTypeBits, props);
        if (mem_type == std::numeric_limits<u32>::max()) {
            vkDestroyBuffer(device_, out_buf, nullptr);
            out_buf = VK_NULL_HANDLE;
            return false;
        }

        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, mem_type};
        if (vkAllocateMemory(device_, &alloc, nullptr, &out_mem) != VK_SUCCESS) {
            vkDestroyBuffer(device_, out_buf, nullptr);
            out_buf = VK_NULL_HANDLE;
            out_mem = VK_NULL_HANDLE;
            return false;
        }

        if (vkBindBufferMemory(device_, out_buf, out_mem, 0) != VK_SUCCESS) {
            vkDestroyBuffer(device_, out_buf, nullptr);
            vkFreeMemory(device_, out_mem, nullptr);
            out_buf = VK_NULL_HANDLE;
            out_mem = VK_NULL_HANDLE;
            return false;
        }
        return true;
    }

    bool upload_rgba8_texture(const WorldTextureData& src, GpuTexture& out_tex) {
        out_tex = {};
        if (src.width == 0 || src.height == 0) {
            return false;
        }
        const u64 pixel_count = static_cast<u64>(src.width) * static_cast<u64>(src.height);
        if (pixel_count > std::numeric_limits<u64>::max() / 4u) {
            return false;
        }
        const VkDeviceSize byte_size = static_cast<VkDeviceSize>(pixel_count * 4u);
        if (byte_size > static_cast<VkDeviceSize>(std::numeric_limits<std::size_t>::max()) ||
            static_cast<VkDeviceSize>(src.rgba8.size()) < byte_size) {
            return false;
        }
        VkBuffer staging_buf = VK_NULL_HANDLE;
        VkDeviceMemory staging_mem = VK_NULL_HANDLE;
        if (!create_buffer(
                byte_size,
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                staging_buf,
                staging_mem)) {
            return false;
        }

        void* mapped = nullptr;
        if (vkMapMemory(device_, staging_mem, 0, byte_size, 0, &mapped) != VK_SUCCESS) {
            vkDestroyBuffer(device_, staging_buf, nullptr);
            vkFreeMemory(device_, staging_mem, nullptr);
            return false;
        }
        std::memcpy(mapped, src.rgba8.data(), static_cast<std::size_t>(byte_size));
        vkUnmapMemory(device_, staging_mem);

        VkImageCreateInfo img_ci{};
        img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        img_ci.imageType = VK_IMAGE_TYPE_2D;
        img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
        img_ci.extent = {src.width, src.height, 1};
        img_ci.mipLevels = 1;
        img_ci.arrayLayers = 1;
        img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
        img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        img_ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        bool ok = vkCreateImage(device_, &img_ci, nullptr, &out_tex.image) == VK_SUCCESS;
        if (ok) {
            VkMemoryRequirements req{};
            vkGetImageMemoryRequirements(device_, out_tex.image, &req);
            const u32 mem_type = find_memory_type(
                physical_device_, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
            );
            ok = (mem_type != std::numeric_limits<u32>::max());
            if (ok) {
                VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, mem_type};
                ok = vkAllocateMemory(device_, &alloc, nullptr, &out_tex.memory) == VK_SUCCESS &&
                     vkBindImageMemory(device_, out_tex.image, out_tex.memory, 0) == VK_SUCCESS;
            }
        }

        if (ok) {
            VkCommandBufferAllocateInfo cmd_ai{
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1
            };
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            ok = vkAllocateCommandBuffers(device_, &cmd_ai, &cmd) == VK_SUCCESS;
            if (ok) {
                VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
                ok = vkBeginCommandBuffer(cmd, &bi) == VK_SUCCESS;
                if (ok) {
                    VkImageMemoryBarrier to_dst{};
                    to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    to_dst.image = out_tex.image;
                    to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                    to_dst.srcAccessMask = 0;
                    to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

                    vkCmdPipelineBarrier(
                        cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        0, 0, nullptr, 0, nullptr, 1, &to_dst
                    );

                    VkBufferImageCopy region{};
                    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                    region.imageExtent = {src.width, src.height, 1};
                    vkCmdCopyBufferToImage(cmd, staging_buf, out_tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

                    VkImageMemoryBarrier to_read = to_dst;
                    to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

                    vkCmdPipelineBarrier(
                        cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                        0, 0, nullptr, 0, nullptr, 1, &to_read
                    );

                    ok = vkEndCommandBuffer(cmd) == VK_SUCCESS;
                }
                if (ok) {
                    VkSubmitInfo submit{};
                    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                    submit.commandBufferCount = 1;
                    submit.pCommandBuffers = &cmd;
                    ok = vkQueueSubmit(graphics_queue_, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
                    if (ok) {
                        vkQueueWaitIdle(graphics_queue_);
                    }
                }
                vkFreeCommandBuffers(device_, command_pool_, 1, &cmd);
            }
        }

        vkDestroyBuffer(device_, staging_buf, nullptr);
        vkFreeMemory(device_, staging_mem, nullptr);

        if (ok) {
            VkImageViewCreateInfo view_ci{};
            view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view_ci.image = out_tex.image;
            view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
            view_ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            ok = vkCreateImageView(device_, &view_ci, nullptr, &out_tex.view) == VK_SUCCESS;
        }

        if (!ok) {
            destroy_gpu_texture(out_tex);
        }

        return ok;
    }

    bool create_texture_images_batch(
        std::span<const WorldTextureData> textures,
        bool generate_mipmaps,
        std::vector<GpuTexture>& out_textures
    ) {
        out_textures.clear();
        if (textures.empty()) {
            return true;
        }

        bool can_blit_mips = false;
        VkFilter blit_filter = VK_FILTER_LINEAR;
        if (generate_mipmaps) {
            VkFormatProperties fmt_props{};
            vkGetPhysicalDeviceFormatProperties(physical_device_, VK_FORMAT_R8G8B8A8_UNORM, &fmt_props);
            const VkFormatFeatureFlags required_blit =
                VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
            can_blit_mips = (fmt_props.optimalTilingFeatures & required_blit) == required_blit;
            if ((fmt_props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) == 0) {
                blit_filter = VK_FILTER_NEAREST;
            }
        }

        struct BatchTexItem {
            u32 width = 0;
            u32 height = 0;
            u32 mip_levels = 1;
            VkDeviceSize byte_size = 0;
            VkDeviceSize staging_offset = 0;
        };

        std::vector<BatchTexItem> items;
        items.reserve(textures.size());
        for (const auto& src : textures) {
            if (src.width == 0 || src.height == 0) {
                return false;
            }
            const u64 pixel_count = static_cast<u64>(src.width) * static_cast<u64>(src.height);
            if (pixel_count > std::numeric_limits<u64>::max() / 4u) {
                return false;
            }
            const VkDeviceSize byte_size = static_cast<VkDeviceSize>(pixel_count * 4u);
            if (byte_size > static_cast<VkDeviceSize>(std::numeric_limits<std::size_t>::max()) ||
                static_cast<VkDeviceSize>(src.rgba8.size()) < byte_size) {
                return false;
            }
            u32 mip_levels = 1u;
            if (can_blit_mips) {
                const u32 max_dim = std::max(src.width, src.height);
                mip_levels = static_cast<u32>(std::floor(std::log2(static_cast<double>(max_dim)))) + 1u;
                if (mip_levels < 1u) {
                    mip_levels = 1u;
                }
            }
            items.push_back(BatchTexItem{src.width, src.height, mip_levels, byte_size, 0u});
        }

        out_textures.resize(textures.size());
        auto cleanup_all = [&]() {
            for (auto& t : out_textures) {
                destroy_gpu_texture(t);
            }
            out_textures.clear();
        };

        constexpr VkDeviceSize kMaxChunkBytes = 64ull * 1024ull * 1024ull;
        std::size_t chunk_start = 0;
        while (chunk_start < items.size()) {
            VkDeviceSize chunk_bytes = 0;
            std::size_t chunk_end = chunk_start;
            while (chunk_end < items.size()) {
                const VkDeviceSize aligned_offset = (chunk_bytes + 3u) & ~VkDeviceSize{3u};
                const VkDeviceSize next_bytes = aligned_offset + items[chunk_end].byte_size;
                if (chunk_end > chunk_start && next_bytes > kMaxChunkBytes) {
                    break;
                }
                items[chunk_end].staging_offset = aligned_offset;
                chunk_bytes = next_bytes;
                ++chunk_end;
            }

            VkBuffer staging_buf = VK_NULL_HANDLE;
            VkDeviceMemory staging_mem = VK_NULL_HANDLE;
            if (!create_buffer(
                    chunk_bytes,
                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                    staging_buf,
                    staging_mem)) {
                cleanup_all();
                return false;
            }

            void* mapped = nullptr;
            if (vkMapMemory(device_, staging_mem, 0, chunk_bytes, 0, &mapped) != VK_SUCCESS) {
                vkDestroyBuffer(device_, staging_buf, nullptr);
                vkFreeMemory(device_, staging_mem, nullptr);
                cleanup_all();
                return false;
            }
            auto* dst_base = static_cast<u8*>(mapped);
            for (std::size_t i = chunk_start; i < chunk_end; ++i) {
                std::memcpy(
                    dst_base + items[i].staging_offset,
                    textures[i].rgba8.data(),
                    static_cast<std::size_t>(items[i].byte_size)
                );
            }
            vkUnmapMemory(device_, staging_mem);

            bool ok = true;
            for (std::size_t i = chunk_start; i < chunk_end && ok; ++i) {
                const auto& item = items[i];
                auto& tex = out_textures[i];

                VkImageCreateInfo img_ci{};
                img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                img_ci.imageType = VK_IMAGE_TYPE_2D;
                img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
                img_ci.extent = {item.width, item.height, 1u};
                img_ci.mipLevels = item.mip_levels;
                img_ci.arrayLayers = 1u;
                img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
                img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
                img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                               (item.mip_levels > 1u ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u);
                img_ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

                ok = vkCreateImage(device_, &img_ci, nullptr, &tex.image) == VK_SUCCESS;
                if (ok) {
                    VkMemoryRequirements req{};
                    vkGetImageMemoryRequirements(device_, tex.image, &req);
                    const u32 mem_type = find_memory_type(
                        physical_device_, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                    );
                    ok = (mem_type != std::numeric_limits<u32>::max());
                    if (ok) {
                        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, mem_type};
                        ok = vkAllocateMemory(device_, &alloc, nullptr, &tex.memory) == VK_SUCCESS &&
                             vkBindImageMemory(device_, tex.image, tex.memory, 0) == VK_SUCCESS;
                    }
                }
            }

            if (ok) {
                VkCommandBufferAllocateInfo cmd_ai{
                    VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u
                };
                VkCommandBuffer cmd = VK_NULL_HANDLE;
                ok = vkAllocateCommandBuffers(device_, &cmd_ai, &cmd) == VK_SUCCESS;
                if (ok) {
                    VkCommandBufferBeginInfo bi{
                        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr
                    };
                    ok = vkBeginCommandBuffer(cmd, &bi) == VK_SUCCESS;
                    if (ok) {
                        const std::size_t chunk_count = chunk_end - chunk_start;
                        std::vector<VkImageMemoryBarrier> init_barriers;
                        init_barriers.reserve(chunk_count);
                        for (std::size_t i = chunk_start; i < chunk_end; ++i) {
                            VkImageMemoryBarrier b{};
                            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                            b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                            b.image = out_textures[i].image;
                            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, items[i].mip_levels, 0u, 1u};
                            b.srcAccessMask = 0;
                            b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                            init_barriers.push_back(b);
                        }
                        vkCmdPipelineBarrier(
                            cmd,
                            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT,
                            0,
                            0, nullptr,
                            0, nullptr,
                            static_cast<u32>(init_barriers.size()),
                            init_barriers.data()
                        );

                        for (std::size_t i = chunk_start; i < chunk_end; ++i) {
                            VkBufferImageCopy region{};
                            region.bufferOffset = items[i].staging_offset;
                            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
                            region.imageExtent = {items[i].width, items[i].height, 1u};
                            vkCmdCopyBufferToImage(
                                cmd, staging_buf, out_textures[i].image,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region
                            );
                        }

                        std::vector<VkImageMemoryBarrier> final_barriers;
                        final_barriers.reserve(chunk_count * 2u);
                        for (std::size_t i = chunk_start; i < chunk_end; ++i) {
                            const auto& item = items[i];
                            VkImage img = out_textures[i].image;
                            if (item.mip_levels > 1u) {
                                i32 mip_w = static_cast<i32>(item.width);
                                i32 mip_h = static_cast<i32>(item.height);
                                for (u32 level = 1u; level < item.mip_levels; ++level) {
                                    VkImageMemoryBarrier to_src{};
                                    to_src.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                                    to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                                    to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                                    to_src.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                    to_src.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                    to_src.image = img;
                                    to_src.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1u, 1u, 0u, 1u};
                                    to_src.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                                    to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                                    vkCmdPipelineBarrier(
                                        cmd,
                                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                                        0, 0, nullptr, 0, nullptr, 1u, &to_src
                                    );

                                    const i32 next_w = std::max(1, mip_w / 2);
                                    const i32 next_h = std::max(1, mip_h / 2);
                                    VkImageBlit blit{};
                                    blit.srcOffsets[0] = {0, 0, 0};
                                    blit.srcOffsets[1] = {mip_w, mip_h, 1};
                                    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1u, 0u, 1u};
                                    blit.dstOffsets[0] = {0, 0, 0};
                                    blit.dstOffsets[1] = {next_w, next_h, 1};
                                    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0u, 1u};

                                    vkCmdBlitImage(
                                        cmd,
                                        img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                        img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                        1u, &blit, blit_filter
                                    );

                                    mip_w = next_w;
                                    mip_h = next_h;
                                }

                                // Levels [0 .. mip_levels - 2] are in TRANSFER_SRC_OPTIMAL
                                VkImageMemoryBarrier src_to_read{};
                                src_to_read.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                                src_to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                                src_to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                                src_to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                src_to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                src_to_read.image = img;
                                src_to_read.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, item.mip_levels - 1u, 0u, 1u};
                                src_to_read.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                                src_to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                                final_barriers.push_back(src_to_read);

                                // Last mip level is in TRANSFER_DST_OPTIMAL
                                VkImageMemoryBarrier dst_to_read{};
                                dst_to_read.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                                dst_to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                                dst_to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                                dst_to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                dst_to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                dst_to_read.image = img;
                                dst_to_read.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, item.mip_levels - 1u, 1u, 0u, 1u};
                                dst_to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                                dst_to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                                final_barriers.push_back(dst_to_read);
                            } else {
                                VkImageMemoryBarrier to_read{};
                                to_read.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                                to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                                to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                                to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                                to_read.image = img;
                                to_read.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
                                to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                                to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                                final_barriers.push_back(to_read);
                            }
                        }

                        vkCmdPipelineBarrier(
                            cmd,
                            VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            0,
                            0, nullptr,
                            0, nullptr,
                            static_cast<u32>(final_barriers.size()),
                            final_barriers.data()
                        );

                        ok = vkEndCommandBuffer(cmd) == VK_SUCCESS;
                    }
                    if (ok) {
                        VkSubmitInfo submit{};
                        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                        submit.commandBufferCount = 1u;
                        submit.pCommandBuffers = &cmd;
                        ok = vkQueueSubmit(graphics_queue_, 1u, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
                        if (ok) {
                            vkQueueWaitIdle(graphics_queue_);
                        }
                    }
                    vkFreeCommandBuffers(device_, command_pool_, 1u, &cmd);
                }
            }

            vkDestroyBuffer(device_, staging_buf, nullptr);
            vkFreeMemory(device_, staging_mem, nullptr);

            for (std::size_t i = chunk_start; i < chunk_end && ok; ++i) {
                VkImageViewCreateInfo view_ci{};
                view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                view_ci.image = out_textures[i].image;
                view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
                view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
                view_ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, items[i].mip_levels, 0u, 1u};
                ok = vkCreateImageView(device_, &view_ci, nullptr, &out_textures[i].view) == VK_SUCCESS;
            }

            if (!ok) {
                cleanup_all();
                return false;
            }

            chunk_start = chunk_end;
        }

        return true;
    }

    bool create_skybox_vertex_buffer() {
        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        const auto sky_verts = build_skybox_vertices();
        const VkDeviceSize sky_sz = static_cast<VkDeviceSize>(sky_verts.size() * sizeof(SkyboxVertex));
        if (!create_buffer(sky_sz, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, skybox_vb_, skybox_vb_mem_)) {
            return false;
        }
        void* mapped = nullptr;
        if (vkMapMemory(device_, skybox_vb_mem_, 0, sky_sz, 0, &mapped) != VK_SUCCESS) return false;
        std::memcpy(mapped, sky_verts.data(), static_cast<std::size_t>(sky_sz));
        vkUnmapMemory(device_, skybox_vb_mem_);
        return true;
    }

    bool create_render_pass() {
        VkAttachmentDescription color_att{};
        color_att.format = swapchain_format_;
        color_att.samples = VK_SAMPLE_COUNT_1_BIT;
        color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color_att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

        VkAttachmentDescription depth_att{};
        depth_att.format = depth_format_;
        depth_att.samples = VK_SAMPLE_COUNT_1_BIT;
        depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth_att.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        depth_att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depth_ref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;
        subpass.pDepthStencilAttachment = &depth_ref;

        VkSubpassDependency dep{};
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        const std::array<VkAttachmentDescription, 2> attachments = {color_att, depth_att};
        VkRenderPassCreateInfo rp_ci{};
        rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rp_ci.attachmentCount = static_cast<u32>(attachments.size());
        rp_ci.pAttachments = attachments.data();
        rp_ci.subpassCount = 1;
        rp_ci.pSubpasses = &subpass;
        rp_ci.dependencyCount = 1;
        rp_ci.pDependencies = &dep;

        return vkCreateRenderPass(device_, &rp_ci, nullptr, &render_pass_) == VK_SUCCESS;
    }

    bool create_depth_resources() {
        VkImageCreateInfo img_ci{};
        img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        img_ci.imageType = VK_IMAGE_TYPE_2D;
        img_ci.format = depth_format_;
        img_ci.extent = {swapchain_extent_.width, swapchain_extent_.height, 1};
        img_ci.mipLevels = 1;
        img_ci.arrayLayers = 1;
        img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
        img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        img_ci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        if (info_.tile_based_gpu) {
            img_ci.usage |= VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
        }
        img_ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (vkCreateImage(device_, &img_ci, nullptr, &depth_image_) != VK_SUCCESS) return false;

        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device_, depth_image_, &req);
        u32 mem_type = std::numeric_limits<u32>::max();
        if (info_.tile_based_gpu) {
            mem_type = find_memory_type(
                physical_device_,
                req.memoryTypeBits,
                VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT
            );
        }
        if (mem_type == std::numeric_limits<u32>::max()) {
            mem_type = find_memory_type(physical_device_, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        }
        if (mem_type == std::numeric_limits<u32>::max()) return false;

        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, mem_type};
        if (vkAllocateMemory(device_, &alloc, nullptr, &depth_memory_) != VK_SUCCESS) return false;
        if (vkBindImageMemory(device_, depth_image_, depth_memory_, 0) != VK_SUCCESS) return false;

        VkImageViewCreateInfo view_ci{};
        view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_ci.image = depth_image_;
        view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_ci.format = depth_format_;
        view_ci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        return vkCreateImageView(device_, &view_ci, nullptr, &depth_image_view_) == VK_SUCCESS;
    }

    bool create_swapchain_and_framebuffers() {
        VkSurfaceCapabilitiesKHR caps{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device_, surface_, &caps) != VK_SUCCESS) return false;

        u32 fmt_count = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &fmt_count, nullptr);
        if (fmt_count == 0) return false;
        std::vector<VkSurfaceFormatKHR> formats(fmt_count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &fmt_count, formats.data());

        const VkSurfaceFormatKHR surface_fmt = choose_surface_format(formats);
        const bool had_render_pass = (render_pass_ != VK_NULL_HANDLE);
        const bool format_changed = had_render_pass && (surface_fmt.format != swapchain_format_);
        const bool pipelines_already_initialized = (world_desc_layout_ != VK_NULL_HANDLE);
        swapchain_format_ = surface_fmt.format;
        if (format_changed) {
            destroy_graphics_pipelines();
            vkDestroyRenderPass(device_, render_pass_, nullptr);
            render_pass_ = VK_NULL_HANDLE;
        }
        if (render_pass_ == VK_NULL_HANDLE && !create_render_pass()) return false;
        if (pipelines_already_initialized &&
            (format_changed || !had_render_pass || world_pipeline_ == VK_NULL_HANDLE)) {
            destroy_graphics_pipelines();
            if (!create_graphics_pipelines()) {
                destroy_graphics_pipelines();
                return false;
            }
        }

        pre_transform_ = caps.currentTransform;
        const bool swapped_axes = is_rotated_90_or_270(pre_transform_);

        // Always determine display_extent_ in true display orientation (e.g. 2400x1080 landscape),
        // then swap to pre-transformed portrait dimensions (1080x2400) for the Vulkan swapchain
        // image when preTransform is ROTATE_90 or ROTATE_270.
        if (swapped_axes) {
            if (requested_width_ > 16 && requested_height_ > 16) {
                display_extent_ = {requested_width_, requested_height_};
                swapchain_extent_.width = std::clamp(display_extent_.height, caps.minImageExtent.width, caps.maxImageExtent.width);
                swapchain_extent_.height = std::clamp(display_extent_.width, caps.minImageExtent.height, caps.maxImageExtent.height);
                display_extent_ = {swapchain_extent_.height, swapchain_extent_.width};
            } else if (caps.currentExtent.width != std::numeric_limits<u32>::max()) {
                // caps.currentExtent is already in pre-transformed swapchain axes; do not swap it again!
                swapchain_extent_ = caps.currentExtent;
                display_extent_ = {swapchain_extent_.height, swapchain_extent_.width};
            } else {
                display_extent_.width = std::clamp(requested_width_, caps.minImageExtent.height, caps.maxImageExtent.height);
                display_extent_.height = std::clamp(requested_height_, caps.minImageExtent.width, caps.maxImageExtent.width);
                swapchain_extent_.width = std::clamp(display_extent_.height, caps.minImageExtent.width, caps.maxImageExtent.width);
                swapchain_extent_.height = std::clamp(display_extent_.width, caps.minImageExtent.height, caps.maxImageExtent.height);
                display_extent_ = {swapchain_extent_.height, swapchain_extent_.width};
            }
        } else {
            if (caps.currentExtent.width != std::numeric_limits<u32>::max()) {
                display_extent_ = caps.currentExtent;
            } else {
                display_extent_.width = std::clamp(requested_width_, caps.minImageExtent.width, caps.maxImageExtent.width);
                display_extent_.height = std::clamp(requested_height_, caps.minImageExtent.height, caps.maxImageExtent.height);
            }
            swapchain_extent_ = display_extent_;
        }

        core::log_info(
            "RHI/Vulkan",
            "Swapchain extent: " + std::to_string(swapchain_extent_.width) + "x" + std::to_string(swapchain_extent_.height) +
                " (display: " + std::to_string(display_extent_.width) + "x" + std::to_string(display_extent_.height) +
                ", preTransform=" + std::to_string(static_cast<u32>(pre_transform_)) + ")"
        );

        if (swapchain_extent_.width == 0 || swapchain_extent_.height == 0) {
            return true;
        }

        u32 image_count = caps.minImageCount + 1;
        if (caps.maxImageCount > 0 && image_count > caps.maxImageCount) {
            image_count = caps.maxImageCount;
        }

        VkSwapchainCreateInfoKHR sc_ci{};
        sc_ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        sc_ci.surface = surface_;
        sc_ci.minImageCount = image_count;
        swapchain_is_srgb_ = is_srgb_vk_format(surface_fmt.format);
        sc_ci.imageFormat = surface_fmt.format;
        sc_ci.imageColorSpace = surface_fmt.colorSpace;
        sc_ci.imageExtent = swapchain_extent_;
        sc_ci.imageArrayLayers = 1;
        sc_ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

        const u32 queue_indices[2] = {queues_.graphics, queues_.present};
        if (queues_.graphics != queues_.present) {
            sc_ci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
            sc_ci.queueFamilyIndexCount = 2;
            sc_ci.pQueueFamilyIndices = queue_indices;
        } else {
            sc_ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        }

        const VkPresentModeKHR chosen_pm = choose_present_mode(physical_device_, surface_, vsync_enabled_);
        sc_ci.preTransform = pre_transform_;
        sc_ci.compositeAlpha = choose_composite_alpha(caps.supportedCompositeAlpha);
        sc_ci.presentMode = chosen_pm;
        sc_ci.clipped = VK_TRUE;
        core::log_info("RHI/Vulkan", std::string("Swapchain present mode: ") + present_mode_name(chosen_pm));

        if (vkCreateSwapchainKHR(device_, &sc_ci, nullptr, &swapchain_) != VK_SUCCESS) return false;

        u32 actual_count = 0;
        if (vkGetSwapchainImagesKHR(device_, swapchain_, &actual_count, nullptr) != VK_SUCCESS || actual_count == 0) {
            destroy_swapchain_resources();
            return false;
        }
        std::vector<VkImage> images(actual_count);
        if (vkGetSwapchainImagesKHR(device_, swapchain_, &actual_count, images.data()) != VK_SUCCESS) {
            destroy_swapchain_resources();
            return false;
        }

        swapchain_image_views_.resize(actual_count, VK_NULL_HANDLE);
        for (u32 i = 0; i < actual_count; ++i) {
            VkImageViewCreateInfo view_ci{};
            view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view_ci.image = images[i];
            view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view_ci.format = swapchain_format_;
            view_ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (vkCreateImageView(device_, &view_ci, nullptr, &swapchain_image_views_[i]) != VK_SUCCESS) {
                destroy_swapchain_resources();
                return false;
            }
        }

        if (!create_depth_resources()) {
            destroy_swapchain_resources();
            return false;
        }

        framebuffers_.resize(actual_count, VK_NULL_HANDLE);
        for (u32 i = 0; i < actual_count; ++i) {
            const std::array<VkImageView, 2> fb_views = {swapchain_image_views_[i], depth_image_view_};
            VkFramebufferCreateInfo fb_ci{};
            fb_ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fb_ci.renderPass = render_pass_;
            fb_ci.attachmentCount = static_cast<u32>(fb_views.size());
            fb_ci.pAttachments = fb_views.data();
            fb_ci.width = swapchain_extent_.width;
            fb_ci.height = swapchain_extent_.height;
            fb_ci.layers = 1;
            if (vkCreateFramebuffer(device_, &fb_ci, nullptr, &framebuffers_[i]) != VK_SUCCESS) {
                destroy_swapchain_resources();
                return false;
            }
        }

        render_finished_semaphores_.assign(actual_count, VK_NULL_HANDLE);
        VkSemaphoreCreateInfo sem_ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0};
        for (u32 i = 0; i < actual_count; ++i) {
            if (vkCreateSemaphore(device_, &sem_ci, nullptr, &render_finished_semaphores_[i]) != VK_SUCCESS) {
                destroy_swapchain_resources();
                return false;
            }
        }
        images_in_flight_.assign(actual_count, VK_NULL_HANDLE);

        needs_recreate_ = false;
        return true;
    }

    [[nodiscard]] VkSamplerCreateInfo build_diffuse_sampler_info() const noexcept {
        VkSamplerCreateInfo diff_samp{};
        diff_samp.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        const VkFilter filter = filter_linear_ ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        diff_samp.magFilter = filter;
        diff_samp.minFilter = filter;
        diff_samp.mipmapMode = filter_linear_ ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        diff_samp.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        diff_samp.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        diff_samp.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        const bool use_aniso = (requested_anisotropy_ > 1.0f && max_anisotropy_ > 1.0f);
        diff_samp.anisotropyEnable = use_aniso ? VK_TRUE : VK_FALSE;
        diff_samp.maxAnisotropy = use_aniso
            ? std::clamp(requested_anisotropy_, 1.0f, max_anisotropy_)
            : 1.0f;
        diff_samp.minLod = 0.0f;
        diff_samp.maxLod = VK_LOD_CLAMP_NONE;
        return diff_samp;
    }

    bool create_world_skybox_sprite_pipelines() {
        const VkSamplerCreateInfo diff_samp = build_diffuse_sampler_info();
        if (vkCreateSampler(device_, &diff_samp, nullptr, &diffuse_sampler_) != VK_SUCCESS) return false;

        VkSamplerCreateInfo clamp_samp{};
        clamp_samp.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        clamp_samp.magFilter = VK_FILTER_LINEAR;
        clamp_samp.minFilter = VK_FILTER_LINEAR;
        clamp_samp.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        clamp_samp.anisotropyEnable = VK_FALSE;
        clamp_samp.maxAnisotropy = 1.0f;
        clamp_samp.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        clamp_samp.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        clamp_samp.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(device_, &clamp_samp, nullptr, &lightmap_sampler_) != VK_SUCCESS) return false;

        // 2-sampler layout for BSP World (diffuse + lightmap)
        std::array<VkDescriptorSetLayoutBinding, 2> world_bindings{};
        world_bindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        world_bindings[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo w_dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, world_bindings.data()};
        if (vkCreateDescriptorSetLayout(device_, &w_dsl, nullptr, &world_desc_layout_) != VK_SUCCESS) return false;

        // 1-sampler layout shared by Skybox and Sprites
        VkDescriptorSetLayoutBinding single_binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo s_dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &single_binding};
        if (vkCreateDescriptorSetLayout(device_, &s_dsl, nullptr, &single_tex_desc_layout_) != VK_SUCCESS) return false;

        return create_graphics_pipelines();
    }

    bool create_graphics_pipelines() {
#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
        const std::array<VkDynamicState, 2> dyn_states = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dyn_states.data()};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr};
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, nullptr, 0, VK_SAMPLE_COUNT_1_BIT, VK_FALSE, 0.0f, nullptr, VK_FALSE, VK_FALSE};

        // 1. BSP World Pipeline
        {
            VkShaderModuleCreateInfo vs_ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, shaders::kBspWorldVertSpv.size() * sizeof(u32), shaders::kBspWorldVertSpv.data()};
            VkShaderModuleCreateInfo fs_ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, shaders::kBspWorldFragSpv.size() * sizeof(u32), shaders::kBspWorldFragSpv.data()};
            VkShaderModule vs_mod = VK_NULL_HANDLE, fs_mod = VK_NULL_HANDLE;
            if (vkCreateShaderModule(device_, &vs_ci, nullptr, &vs_mod) != VK_SUCCESS ||
                vkCreateShaderModule(device_, &fs_ci, nullptr, &fs_mod) != VK_SUCCESS) {
                if (vs_mod) vkDestroyShaderModule(device_, vs_mod, nullptr);
                if (fs_mod) vkDestroyShaderModule(device_, fs_mod, nullptr);
                return false;
            }

            std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
            stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_mod, "main", nullptr};
            stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_mod, "main", nullptr};

            VkVertexInputBindingDescription binding{0, sizeof(WorldVertexData), VK_VERTEX_INPUT_RATE_VERTEX};
            std::array<VkVertexInputAttributeDescription, 5> attrs{};
            attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(WorldVertexData, pos))};
            attrs[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(WorldVertexData, normal))};
            attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT,    static_cast<u32>(offsetof(WorldVertexData, uv))};
            attrs[3] = {3, 0, VK_FORMAT_R32G32_SFLOAT,    static_cast<u32>(offsetof(WorldVertexData, lm_uv))};
            attrs[4] = {4, 0, VK_FORMAT_R32_SFLOAT,       static_cast<u32>(offsetof(WorldVertexData, flags))};
            VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &binding, 5, attrs.data()};

            VkPipelineRasterizationStateCreateInfo rs{};
            rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = VK_CULL_MODE_BACK_BIT;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.lineWidth = 1.0f;

            VkPipelineDepthStencilStateCreateInfo ds{};
            ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            ds.depthTestEnable = VK_TRUE;
            ds.depthWriteEnable = VK_TRUE;
            ds.depthCompareOp = VK_COMPARE_OP_LESS;

            VkPipelineColorBlendAttachmentState cb_att{};
            cb_att.colorWriteMask = 0xFu;
            VkPipelineColorBlendStateCreateInfo cb{};
            cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            cb.attachmentCount = 1;
            cb.pAttachments = &cb_att;

            VkPushConstantRange pc_range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(BspPushConstants)};
            VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &world_desc_layout_, 1, &pc_range};

            bool ok = vkCreatePipelineLayout(device_, &lci, nullptr, &world_pipeline_layout_) == VK_SUCCESS;
            if (ok) {
                VkGraphicsPipelineCreateInfo gp{};
                gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
                gp.stageCount = 2; gp.pStages = stages.data();
                gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
                gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds;
                gp.pColorBlendState = &cb; gp.pDynamicState = &dyn;
                gp.layout = world_pipeline_layout_; gp.renderPass = render_pass_;
                ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &gp, nullptr, &world_pipeline_) == VK_SUCCESS;
                if (ok) {
                    VkPipelineRasterizationStateCreateInfo rs_nocull = rs;
                    rs_nocull.cullMode = VK_CULL_MODE_NONE;
                    gp.pRasterizationState = &rs_nocull;
                    ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &gp, nullptr, &world_pipeline_nocull_) == VK_SUCCESS;
                    gp.pRasterizationState = &rs;
                }
                if (ok) {
                    VkShaderModuleCreateInfo afs_ci{
                        VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0,
                        shaders::kBspAlphaTestFragSpv.size() * sizeof(u32), shaders::kBspAlphaTestFragSpv.data()
                    };
                    VkShaderModule afs_mod = VK_NULL_HANDLE;
                    ok = vkCreateShaderModule(device_, &afs_ci, nullptr, &afs_mod) == VK_SUCCESS;
                    if (ok) {
                        std::array<VkPipelineShaderStageCreateInfo, 2> astages = stages;
                        astages[1].module = afs_mod;
                        gp.pStages = astages.data();
                        ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &gp, nullptr, &world_pipeline_alphatest_) == VK_SUCCESS;
                        if (ok) {
                            VkPipelineRasterizationStateCreateInfo rs_nocull = rs;
                            rs_nocull.cullMode = VK_CULL_MODE_NONE;
                            gp.pRasterizationState = &rs_nocull;
                            ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &gp, nullptr, &world_pipeline_alphatest_nocull_) == VK_SUCCESS;
                            gp.pRasterizationState = &rs;
                        }
                        gp.pStages = stages.data();
                        vkDestroyShaderModule(device_, afs_mod, nullptr);
                    }
                }
            }
            // Translucent Alpha & Additive BSP Brush Pipelines (share world vertex shader & layout)
            if (ok) {
                VkShaderModuleCreateInfo tfs_ci{
                    VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0,
                    shaders::kBspTransFragSpv.size() * sizeof(u32), shaders::kBspTransFragSpv.data()
                };
                VkShaderModule tfs_mod = VK_NULL_HANDLE;
                ok = vkCreateShaderModule(device_, &tfs_ci, nullptr, &tfs_mod) == VK_SUCCESS;
                if (ok) {
                    std::array<VkPipelineShaderStageCreateInfo, 2> tstages = stages;
                    tstages[1].module = tfs_mod;

                    VkPipelineRasterizationStateCreateInfo trs = rs;
                    trs.cullMode = VK_CULL_MODE_NONE;

                    VkPipelineDepthStencilStateCreateInfo tds = ds;
                    tds.depthTestEnable = VK_TRUE;
                    tds.depthWriteEnable = VK_FALSE;

                    VkPipelineColorBlendAttachmentState alpha_att{};
                    alpha_att.blendEnable = VK_TRUE;
                    alpha_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                    alpha_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                    alpha_att.colorBlendOp = VK_BLEND_OP_ADD;
                    alpha_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                    alpha_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                    alpha_att.alphaBlendOp = VK_BLEND_OP_ADD;
                    alpha_att.colorWriteMask = 0xFu;

                    VkPipelineColorBlendStateCreateInfo tcb = cb;
                    tcb.pAttachments = &alpha_att;

                    VkGraphicsPipelineCreateInfo tgp{};
                    tgp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
                    tgp.stageCount = 2; tgp.pStages = tstages.data();
                    tgp.pVertexInputState = &vi; tgp.pInputAssemblyState = &ia; tgp.pViewportState = &vp;
                    tgp.pRasterizationState = &trs; tgp.pMultisampleState = &ms; tgp.pDepthStencilState = &tds;
                    tgp.pColorBlendState = &tcb; tgp.pDynamicState = &dyn;
                    tgp.layout = world_pipeline_layout_; tgp.renderPass = render_pass_;
                    ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &tgp, nullptr, &world_pipeline_alpha_) == VK_SUCCESS;

                    if (ok) {
                        VkPipelineColorBlendAttachmentState add_att = alpha_att;
                        add_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                        add_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                        add_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                        add_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                        tcb.pAttachments = &add_att;
                        ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &tgp, nullptr, &world_pipeline_additive_) == VK_SUCCESS;
                    }
                    vkDestroyShaderModule(device_, tfs_mod, nullptr);
                }
            }
            vkDestroyShaderModule(device_, vs_mod, nullptr);
            vkDestroyShaderModule(device_, fs_mod, nullptr);
            if (!ok) return false;
        }

        // 2. Infinite-Depth 6-Sided Skybox Pipeline
        {
            VkShaderModuleCreateInfo vs_ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, shaders::kSkyboxVertSpv.size() * sizeof(u32), shaders::kSkyboxVertSpv.data()};
            VkShaderModuleCreateInfo fs_ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, shaders::kSkyboxFragSpv.size() * sizeof(u32), shaders::kSkyboxFragSpv.data()};
            VkShaderModule vs_mod = VK_NULL_HANDLE, fs_mod = VK_NULL_HANDLE;
            if (vkCreateShaderModule(device_, &vs_ci, nullptr, &vs_mod) != VK_SUCCESS ||
                vkCreateShaderModule(device_, &fs_ci, nullptr, &fs_mod) != VK_SUCCESS) {
                if (vs_mod) vkDestroyShaderModule(device_, vs_mod, nullptr);
                if (fs_mod) vkDestroyShaderModule(device_, fs_mod, nullptr);
                return false;
            }

            std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
            stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_mod, "main", nullptr};
            stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_mod, "main", nullptr};

            VkVertexInputBindingDescription binding{0, sizeof(SkyboxVertex), VK_VERTEX_INPUT_RATE_VERTEX};
            std::array<VkVertexInputAttributeDescription, 2> attrs{};
            attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(SkyboxVertex, pos))};
            attrs[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT,    static_cast<u32>(offsetof(SkyboxVertex, uv))};
            VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &binding, 2, attrs.data()};

            VkPipelineRasterizationStateCreateInfo rs{};
            rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = VK_CULL_MODE_NONE;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.lineWidth = 1.0f;

            VkPipelineDepthStencilStateCreateInfo ds{};
            ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            ds.depthTestEnable = VK_TRUE;
            ds.depthWriteEnable = VK_FALSE;
            ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

            VkPipelineColorBlendAttachmentState cb_att{};
            cb_att.colorWriteMask = 0xFu;
            VkPipelineColorBlendStateCreateInfo cb{};
            cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            cb.attachmentCount = 1;
            cb.pAttachments = &cb_att;

            VkPushConstantRange pc_range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SkyboxPushConstants)};
            VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &single_tex_desc_layout_, 1, &pc_range};

            bool ok = vkCreatePipelineLayout(device_, &lci, nullptr, &skybox_pipeline_layout_) == VK_SUCCESS;
            if (ok) {
                VkGraphicsPipelineCreateInfo gp{};
                gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
                gp.stageCount = 2; gp.pStages = stages.data();
                gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
                gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds;
                gp.pColorBlendState = &cb; gp.pDynamicState = &dyn;
                gp.layout = skybox_pipeline_layout_; gp.renderPass = render_pass_;
                ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &gp, nullptr, &skybox_pipeline_) == VK_SUCCESS;
            }
            vkDestroyShaderModule(device_, vs_mod, nullptr);
            vkDestroyShaderModule(device_, fs_mod, nullptr);
            if (!ok) return false;
        }

        // 3. Blended Sprite Billboard Pipelines (Additive & Alpha)
        {
            VkShaderModuleCreateInfo vs_ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, shaders::kSpriteVertSpv.size() * sizeof(u32), shaders::kSpriteVertSpv.data()};
            VkShaderModuleCreateInfo fs_ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, shaders::kSpriteFragSpv.size() * sizeof(u32), shaders::kSpriteFragSpv.data()};
            VkShaderModule vs_mod = VK_NULL_HANDLE, fs_mod = VK_NULL_HANDLE;
            if (vkCreateShaderModule(device_, &vs_ci, nullptr, &vs_mod) != VK_SUCCESS ||
                vkCreateShaderModule(device_, &fs_ci, nullptr, &fs_mod) != VK_SUCCESS) {
                if (vs_mod) vkDestroyShaderModule(device_, vs_mod, nullptr);
                if (fs_mod) vkDestroyShaderModule(device_, fs_mod, nullptr);
                return false;
            }

            std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
            stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_mod, "main", nullptr};
            stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_mod, "main", nullptr};

            VkVertexInputBindingDescription binding{0, sizeof(SpriteVertexData), VK_VERTEX_INPUT_RATE_VERTEX};
            std::array<VkVertexInputAttributeDescription, 4> attrs{};
            attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT,    static_cast<u32>(offsetof(SpriteVertexData, center))};
            attrs[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT,       static_cast<u32>(offsetof(SpriteVertexData, corner))};
            attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT,       static_cast<u32>(offsetof(SpriteVertexData, uv))};
            attrs[3] = {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<u32>(offsetof(SpriteVertexData, color))};
            VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &binding, 4, attrs.data()};

            VkPipelineRasterizationStateCreateInfo rs{};
            rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = VK_CULL_MODE_NONE;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.lineWidth = 1.0f;

            VkPipelineDepthStencilStateCreateInfo ds{};
            ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            ds.depthTestEnable = VK_TRUE;
            ds.depthWriteEnable = VK_FALSE;
            ds.depthCompareOp = VK_COMPARE_OP_LESS;

            VkPushConstantRange pc_range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SpritePushConstants)};
            VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &single_tex_desc_layout_, 1, &pc_range};

            bool ok = vkCreatePipelineLayout(device_, &lci, nullptr, &sprite_pipeline_layout_) == VK_SUCCESS;
            if (ok) {
                VkPipelineColorBlendAttachmentState add_att{};
                add_att.blendEnable = VK_TRUE;
                add_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                add_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                add_att.colorBlendOp = VK_BLEND_OP_ADD;
                add_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                add_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                add_att.alphaBlendOp = VK_BLEND_OP_ADD;
                add_att.colorWriteMask = 0xFu;

                VkPipelineColorBlendStateCreateInfo add_cb{};
                add_cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
                add_cb.attachmentCount = 1;
                add_cb.pAttachments = &add_att;

                VkGraphicsPipelineCreateInfo gp{};
                gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
                gp.stageCount = 2; gp.pStages = stages.data();
                gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
                gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds;
                gp.pColorBlendState = &add_cb; gp.pDynamicState = &dyn;
                gp.layout = sprite_pipeline_layout_; gp.renderPass = render_pass_;
                ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &gp, nullptr, &sprite_pipeline_additive_) == VK_SUCCESS;

                if (ok) {
                    add_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                    ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &gp, nullptr, &sprite_pipeline_alpha_) == VK_SUCCESS;
                }
            }
            vkDestroyShaderModule(device_, vs_mod, nullptr);
            vkDestroyShaderModule(device_, fs_mod, nullptr);
            if (!ok) return false;
        }

        // 4. 2D Orthographic HUD & Bitmap Font Pipeline (Alpha-Blended, Depth Disabled)
        {
            VkShaderModuleCreateInfo vs_ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, shaders::kHud2dVertSpv.size() * sizeof(u32), shaders::kHud2dVertSpv.data()};
            VkShaderModuleCreateInfo fs_ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, shaders::kHud2dFragSpv.size() * sizeof(u32), shaders::kHud2dFragSpv.data()};
            VkShaderModule vs_mod = VK_NULL_HANDLE, fs_mod = VK_NULL_HANDLE;
            if (vkCreateShaderModule(device_, &vs_ci, nullptr, &vs_mod) != VK_SUCCESS ||
                vkCreateShaderModule(device_, &fs_ci, nullptr, &fs_mod) != VK_SUCCESS) {
                if (vs_mod) vkDestroyShaderModule(device_, vs_mod, nullptr);
                if (fs_mod) vkDestroyShaderModule(device_, fs_mod, nullptr);
                return false;
            }

            std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
            stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_mod, "main", nullptr};
            stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_mod, "main", nullptr};

            VkVertexInputBindingDescription binding{0, sizeof(HudVertexData), VK_VERTEX_INPUT_RATE_VERTEX};
            std::array<VkVertexInputAttributeDescription, 3> attrs{};
            attrs[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT,       static_cast<u32>(offsetof(HudVertexData, pos))};
            attrs[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT,       static_cast<u32>(offsetof(HudVertexData, uv))};
            attrs[2] = {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<u32>(offsetof(HudVertexData, color))};
            VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &binding, 3, attrs.data()};

            VkPipelineRasterizationStateCreateInfo rs{};
            rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = VK_CULL_MODE_NONE;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.lineWidth = 1.0f;

            VkPipelineDepthStencilStateCreateInfo ds{};
            ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            ds.depthTestEnable = VK_FALSE;
            ds.depthWriteEnable = VK_FALSE;

            VkPipelineColorBlendAttachmentState cb_att{};
            cb_att.blendEnable = VK_TRUE;
            cb_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            cb_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            cb_att.colorBlendOp = VK_BLEND_OP_ADD;
            cb_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            cb_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            cb_att.alphaBlendOp = VK_BLEND_OP_ADD;
            cb_att.colorWriteMask = 0xFu;

            VkPipelineColorBlendStateCreateInfo cb{};
            cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            cb.attachmentCount = 1;
            cb.pAttachments = &cb_att;

            VkPushConstantRange pc_range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(HudPushConstants)};
            VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &single_tex_desc_layout_, 1, &pc_range};

            bool ok = vkCreatePipelineLayout(device_, &lci, nullptr, &hud_pipeline_layout_) == VK_SUCCESS;
            if (ok) {
                VkGraphicsPipelineCreateInfo gp{};
                gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
                gp.stageCount = 2; gp.pStages = stages.data();
                gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
                gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds;
                gp.pColorBlendState = &cb; gp.pDynamicState = &dyn;
                gp.layout = hud_pipeline_layout_; gp.renderPass = render_pass_;
                ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &gp, nullptr, &hud_pipeline_) == VK_SUCCESS;
                if (ok) {
                    VkPipelineColorBlendAttachmentState add_att = cb_att;
                    add_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                    add_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                    add_att.colorBlendOp = VK_BLEND_OP_ADD;
                    add_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                    add_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                    add_att.alphaBlendOp = VK_BLEND_OP_ADD;
                    VkPipelineColorBlendStateCreateInfo add_cb = cb;
                    add_cb.pAttachments = &add_att;
                    gp.pColorBlendState = &add_cb;
                    ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &gp, nullptr, &hud_additive_pipeline_) == VK_SUCCESS;
                }
            }
            vkDestroyShaderModule(device_, vs_mod, nullptr);
            vkDestroyShaderModule(device_, fs_mod, nullptr);
            if (!ok) return false;
        }
#endif
        return true;
    }

    void record_world_buffer_uploads(VkCommandBuffer cmd, u32 frame_slot) {
        if (!has_world_) {
            return;
        }
        const u32 slot_bit = 1u << frame_slot;
        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        std::array<VkBufferMemoryBarrier, 2> barriers{};
        u32 barrier_count = 0u;

        if (world_ib_device_local_ && (world_ib_dirty_mask_ & slot_bit) != 0 && world_ib_[frame_slot] != VK_NULL_HANDLE) {
            const std::size_t count = std::min(world_ib_cpu_.size(), world_ib_capacity_);
            if (count > 0) {
                const VkDeviceSize full_ib_bytes = static_cast<VkDeviceSize>(world_ib_capacity_ * sizeof(u32));
                const VkDeviceSize copy_bytes = static_cast<VkDeviceSize>(count * sizeof(u32));
                if (world_ib_staging_[frame_slot] == VK_NULL_HANDLE) {
                    if (create_buffer(
                            full_ib_bytes,
                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            host_flags,
                            world_ib_staging_[frame_slot],
                            world_ib_staging_mem_[frame_slot])) {
                        if (vkMapMemory(
                                device_,
                                world_ib_staging_mem_[frame_slot],
                                0,
                                full_ib_bytes,
                                0,
                                &world_ib_staging_mapped_[frame_slot]) != VK_SUCCESS) {
                            vkDestroyBuffer(device_, world_ib_staging_[frame_slot], nullptr);
                            vkFreeMemory(device_, world_ib_staging_mem_[frame_slot], nullptr);
                            world_ib_staging_[frame_slot] = VK_NULL_HANDLE;
                            world_ib_staging_mem_[frame_slot] = VK_NULL_HANDLE;
                            world_ib_staging_mapped_[frame_slot] = nullptr;
                        }
                    }
                }
                if (world_ib_staging_mapped_[frame_slot] != nullptr) {
                    std::memcpy(world_ib_staging_mapped_[frame_slot], world_ib_cpu_.data(), static_cast<std::size_t>(copy_bytes));
                    VkBufferCopy region{0u, 0u, copy_bytes};
                    vkCmdCopyBuffer(cmd, world_ib_staging_[frame_slot], world_ib_[frame_slot], 1u, &region);

                    VkBufferMemoryBarrier b{};
                    b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    b.dstAccessMask = VK_ACCESS_INDEX_READ_BIT;
                    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    b.buffer = world_ib_[frame_slot];
                    b.offset = 0u;
                    b.size = copy_bytes;
                    barriers[barrier_count++] = b;
                }
            }
            world_ib_dirty_mask_ &= ~slot_bit;
        }

        if (world_vb_device_local_ && world_vb_[frame_slot] != VK_NULL_HANDLE && !world_vb_pending_slices_[frame_slot].empty()) {
            auto& queue = world_vb_pending_slices_[frame_slot];
            VkDeviceSize total_bytes = 0u;
            for (const auto& slice : queue) {
                const std::size_t first = static_cast<std::size_t>(slice.first_vertex);
                if (!slice.vertices.empty() && first <= world_vb_capacity_ && slice.vertices.size() <= world_vb_capacity_ - first) {
                    total_bytes += static_cast<VkDeviceSize>(slice.vertices.size() * sizeof(WorldVertexData));
                }
            }
            if (total_bytes > 0u) {
                if (total_bytes > world_vb_slice_staging_capacity_[frame_slot]) {
                    if (world_vb_slice_staging_mapped_[frame_slot] != nullptr && world_vb_slice_staging_mem_[frame_slot] != VK_NULL_HANDLE) {
                        vkUnmapMemory(device_, world_vb_slice_staging_mem_[frame_slot]);
                        world_vb_slice_staging_mapped_[frame_slot] = nullptr;
                    }
                    if (world_vb_slice_staging_[frame_slot] != VK_NULL_HANDLE) {
                        vkDestroyBuffer(device_, world_vb_slice_staging_[frame_slot], nullptr);
                        world_vb_slice_staging_[frame_slot] = VK_NULL_HANDLE;
                    }
                    if (world_vb_slice_staging_mem_[frame_slot] != VK_NULL_HANDLE) {
                        vkFreeMemory(device_, world_vb_slice_staging_mem_[frame_slot], nullptr);
                        world_vb_slice_staging_mem_[frame_slot] = VK_NULL_HANDLE;
                    }
                    world_vb_slice_staging_capacity_[frame_slot] = 0u;

                    const VkDeviceSize new_cap = std::max<VkDeviceSize>(total_bytes, 65536u);
                    if (create_buffer(
                            new_cap,
                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            host_flags,
                            world_vb_slice_staging_[frame_slot],
                            world_vb_slice_staging_mem_[frame_slot])) {
                        if (vkMapMemory(
                                device_,
                                world_vb_slice_staging_mem_[frame_slot],
                                0,
                                new_cap,
                                0,
                                &world_vb_slice_staging_mapped_[frame_slot]) == VK_SUCCESS) {
                            world_vb_slice_staging_capacity_[frame_slot] = new_cap;
                        } else {
                            vkDestroyBuffer(device_, world_vb_slice_staging_[frame_slot], nullptr);
                            vkFreeMemory(device_, world_vb_slice_staging_mem_[frame_slot], nullptr);
                            world_vb_slice_staging_[frame_slot] = VK_NULL_HANDLE;
                            world_vb_slice_staging_mem_[frame_slot] = VK_NULL_HANDLE;
                            world_vb_slice_staging_mapped_[frame_slot] = nullptr;
                        }
                    }
                }
                if (world_vb_slice_staging_mapped_[frame_slot] != nullptr) {
                    auto* dst_bytes = static_cast<u8*>(world_vb_slice_staging_mapped_[frame_slot]);
                    std::vector<VkBufferCopy> regions;
                    regions.reserve(queue.size());
                    VkDeviceSize src_offset = 0u;
                    for (const auto& slice : queue) {
                        const std::size_t first = static_cast<std::size_t>(slice.first_vertex);
                        if (!slice.vertices.empty() && first <= world_vb_capacity_ && slice.vertices.size() <= world_vb_capacity_ - first) {
                            const VkDeviceSize bytes = static_cast<VkDeviceSize>(slice.vertices.size() * sizeof(WorldVertexData));
                            std::memcpy(dst_bytes + src_offset, slice.vertices.data(), static_cast<std::size_t>(bytes));
                            regions.push_back(VkBufferCopy{
                                src_offset,
                                static_cast<VkDeviceSize>(first * sizeof(WorldVertexData)),
                                bytes
                            });
                            src_offset += bytes;
                        }
                    }
                    if (!regions.empty()) {
                        vkCmdCopyBuffer(
                            cmd,
                            world_vb_slice_staging_[frame_slot],
                            world_vb_[frame_slot],
                            static_cast<u32>(regions.size()),
                            regions.data()
                        );
                        VkBufferMemoryBarrier b{};
                        b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                        b.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
                        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                        b.buffer = world_vb_[frame_slot];
                        b.offset = 0u;
                        b.size = VK_WHOLE_SIZE;
                        barriers[barrier_count++] = b;
                    }
                }
            }
            queue.clear();
        }

        if (barrier_count > 0u) {
            vkCmdPipelineBarrier(
                cmd,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                0,
                0, nullptr,
                barrier_count, barriers.data(),
                0, nullptr
            );
        }
    }

    bool record_frame_commands(VkCommandBuffer cmd, u32 image_index, u32 frame_slot, const FrameInput& input) {
        VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, 0, nullptr};
        if (vkBeginCommandBuffer(cmd, &begin_info) != VK_SUCCESS) {
            return false;
        }

        record_world_buffer_uploads(cmd, frame_slot);

        FrameStats stats{};

        std::array<VkClearValue, 2> clears{};
        const std::array<f32, 3> raw_clear = has_world_
            ? std::array<f32, 3>{0.14f, 0.19f, 0.27f}
            : std::array<f32, 3>{0.05f, 0.06f, 0.08f};
        clears[0].color = swapchain_is_srgb_
            ? VkClearColorValue{{srgb_channel_to_linear(raw_clear[0]), srgb_channel_to_linear(raw_clear[1]), srgb_channel_to_linear(raw_clear[2]), 1.0f}}
            : VkClearColorValue{{raw_clear[0], raw_clear[1], raw_clear[2], 1.0f}};
        clears[1].depthStencil = {1.0f, 0};

        VkRenderPassBeginInfo rp_begin{};
        rp_begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rp_begin.renderPass = render_pass_;
        rp_begin.framebuffer = framebuffers_[image_index];
        rp_begin.renderArea = {{0, 0}, swapchain_extent_};
        rp_begin.clearValueCount = 2;
        rp_begin.pClearValues = clears.data();

        vkCmdBeginRenderPass(cmd, &rp_begin, VK_SUBPASS_CONTENTS_INLINE);

        VkViewport viewport{0.0f, 0.0f, static_cast<f32>(swapchain_extent_.width), static_cast<f32>(swapchain_extent_.height), 0.0f, 1.0f};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        VkRect2D scissor{{0, 0}, swapchain_extent_};
        vkCmdSetScissor(cmd, 0, 1, &scissor);

        // Use true display orientation aspect ratio (e.g. 2400/1080 on landscape phones)
        // combined with clip-space pre-rotation so pixels remain exactly 1:1 square!
        const f32 disp_w = static_cast<f32>(std::max<u32>(display_extent_.width, 1u));
        const f32 disp_h = static_cast<f32>(std::max<u32>(display_extent_.height, 1u));
        const f32 aspect = disp_w / disp_h;
        const math::Mat4 pre_rot = make_pre_transform_matrix(pre_transform_);

        // GoldSrc Hor+ FOV: default_fov is 4:3 horizontal FOV (90 deg -> ~73.7 deg vertical FOV),
        // giving natural widescreen vision on 16:9 / 21:9 displays without zooming in.
        const f32 hfov_43_rad = std::clamp(input.fov_degrees, 50.0f, 130.0f) * math::kPi / 180.0f;
        const f32 fov_y_rad = 2.0f * std::atan(std::tan(hfov_43_rad * 0.5f) * 0.75f);

        if (has_world_ && world_pipeline_ != VK_NULL_HANDLE) {
            const math::Mat4 proj = math::multiply(
                pre_rot,
                math::perspective_vk(fov_y_rad, aspect, 4.0f, 16384.0f)
            );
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

            const bool draw_skybox = has_skybox_ && input.enable_skybox && skybox_pipeline_ != VK_NULL_HANDLE;
            const f32 srgb_bit = swapchain_is_srgb_ ? 4.0f : 0.0f;
            const f32 opaque_flags_y = (input.fullbright_mode ? 1.0f : 0.0f) + srgb_bit;
            const f32 trans_flags_y = (input.fullbright_mode ? 1.0f : 0.0f) + (input.flashlight_on ? 2.0f : 0.0f) + srgb_bit;

            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &world_vb_[frame_slot], &offset);
            vkCmdBindIndexBuffer(cmd, world_ib_[frame_slot], 0, VK_INDEX_TYPE_UINT32);

            BspPushConstants pc{};
            std::memcpy(pc.view_proj, vp.m.data(), sizeof(pc.view_proj));
            pc.params[0] = input.overbright_scale;
            pc.params[1] = opaque_flags_y;
            pc.params[2] = input.time_seconds;
            pc.params[3] = input.flashlight_on ? 1.0f : 0.0f;
            std::memcpy(pc.lightstyles, input.lightstyles.data(), sizeof(pc.lightstyles));

            vkCmdPushConstants(
                cmd, world_pipeline_layout_,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(BspPushConstants), &pc
            );

            const std::size_t max_world_indices = world_ib_cpu_.empty()
                ? world_ib_capacity_
                : std::min(world_ib_cpu_.size(), world_ib_capacity_);

            auto draw_world_pass = [&](bool want_masked, VkPipeline pipe) {
                if (pipe == VK_NULL_HANDLE) return;
                bool bound = false;
                for (const auto& batch : world_batches_) {
                    if (batch.blend_mode != 0u || batch.alpha_masked != want_masked) continue;
                    if (draw_skybox && batch.is_sky) continue;
                    if (batch.texture_index >= world_desc_sets_.size()) continue;
                    if (batch.index_count == 0u ||
                        batch.first_index > max_world_indices ||
                        batch.index_count > max_world_indices - batch.first_index) {
                        continue;
                    }
                    if (!bound) {
                        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                        bound = true;
                    }
                    vkCmdBindDescriptorSets(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                        0, 1, &world_desc_sets_[batch.texture_index], 0, nullptr
                    );
                    vkCmdDrawIndexed(cmd, batch.index_count, 1, batch.first_index, 0, 0);
                    ++stats.draw_calls;
                    ++stats.world_batches;
                    stats.triangles += batch.index_count / 3u;
                }
            };
            draw_world_pass(false, world_pipeline_);
            draw_world_pass(true, (world_pipeline_alphatest_ != VK_NULL_HANDLE) ? world_pipeline_alphatest_ : world_pipeline_);

            const bool has_dyn_ents =
                dyn_ent_vertex_count_ > 0 && dyn_ent_vb_[frame_slot] != VK_NULL_HANDLE && dyn_ent_desc_set_ != VK_NULL_HANDLE;
            if (has_dyn_ents) {
                const VkPipeline opaque_dyn_pipe =
                    (world_pipeline_nocull_ != VK_NULL_HANDLE) ? world_pipeline_nocull_ : world_pipeline_;
                const VkPipeline masked_dyn_pipe =
                    (world_pipeline_alphatest_nocull_ != VK_NULL_HANDLE) ? world_pipeline_alphatest_nocull_ : opaque_dyn_pipe;
                vkCmdBindVertexBuffers(cmd, 0, 1, &dyn_ent_vb_[frame_slot], &offset);
                if (!dyn_ent_batches_.empty()) {
                    VkPipeline bound_dyn_pipe = VK_NULL_HANDLE;
                    for (const auto& db : dyn_ent_batches_) {
                        if (db.blend_mode != 0u) continue;
                        if (db.index_count == 0u ||
                            db.first_index > dyn_ent_vertex_count_ ||
                            db.index_count > dyn_ent_vertex_count_ - db.first_index) continue;
                        VkDescriptorSet ds = VK_NULL_HANDLE;
                        if (db.texture_index == 0xFFFFFFFFu) {
                            ds = dyn_ent_desc_set_;
                        } else if (db.texture_index < dyn_ent_model_desc_sets_.size()) {
                            ds = dyn_ent_model_desc_sets_[db.texture_index];
                        } else {
                            continue;
                        }
                        const VkPipeline target_pipe = db.alpha_masked ? masked_dyn_pipe : opaque_dyn_pipe;
                        if (target_pipe != bound_dyn_pipe) {
                            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
                            bound_dyn_pipe = target_pipe;
                        }
                        vkCmdBindDescriptorSets(
                            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                            0, 1, &ds, 0, nullptr
                        );
                        vkCmdDraw(cmd, db.index_count, 1, db.first_index, 0);
                        ++stats.draw_calls;
                        ++stats.dyn_batches;
                        stats.triangles += db.index_count / 3u;
                    }
                } else {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, opaque_dyn_pipe);
                    vkCmdBindDescriptorSets(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                        0, 1, &dyn_ent_desc_set_, 0, nullptr
                    );
                    vkCmdDraw(cmd, dyn_ent_vertex_count_, 1, 0, 0);
                    ++stats.draw_calls;
                    ++stats.dyn_batches;
                    stats.triangles += dyn_ent_vertex_count_ / 3u;
                }
            }

            if (draw_skybox) {
                math::Mat4 view_rot = view;
                view_rot.at(3, 0) = 0.0f;
                view_rot.at(3, 1) = 0.0f;
                view_rot.at(3, 2) = 0.0f;
                const math::Mat4 sky_vp = math::multiply(proj, view_rot);

                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skybox_pipeline_);
                vkCmdBindVertexBuffers(cmd, 0, 1, &skybox_vb_, &offset);

                SkyboxPushConstants spc{};
                std::memcpy(spc.view_proj_rot, sky_vp.m.data(), sizeof(spc.view_proj_rot));
                spc.params[0] = swapchain_is_srgb_ ? 1.0f : 0.0f;
                vkCmdPushConstants(
                    cmd, skybox_pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(spc), &spc
                );

                for (u32 face = 0; face < 6u; ++face) {
                    vkCmdBindDescriptorSets(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skybox_pipeline_layout_,
                        0, 1, &skybox_desc_sets_[face], 0, nullptr
                    );
                    vkCmdDraw(cmd, 6u, 1u, face * 6u, 0u);
                    ++stats.draw_calls;
                    stats.triangles += 2u;
                }
            }

            if (world_pipeline_alpha_ != VK_NULL_HANDLE && world_pipeline_additive_ != VK_NULL_HANDLE) {
                const auto trans_order = sort_translucent_back_to_front(eye, world_batches_);
                if (!trans_order.alpha_indices.empty() || !trans_order.additive_indices.empty()) {
                    BspPushConstants trans_pc = pc;
                    trans_pc.params[1] = trans_flags_y;
                    vkCmdBindVertexBuffers(cmd, 0, 1, &world_vb_[frame_slot], &offset);
                    vkCmdBindIndexBuffer(cmd, world_ib_[frame_slot], 0, VK_INDEX_TYPE_UINT32);

                    if (!trans_order.alpha_indices.empty()) {
                        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_alpha_);
                        for (const std::size_t bi : trans_order.alpha_indices) {
                            const auto& batch = world_batches_[bi];
                            if (batch.texture_index >= world_desc_sets_.size()) continue;
                            if (batch.index_count == 0u ||
                                batch.first_index > max_world_indices ||
                                batch.index_count > max_world_indices - batch.first_index) continue;
                            trans_pc.params[3] = batch.alpha;
                            vkCmdPushConstants(
                                cmd, world_pipeline_layout_,
                                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                0, sizeof(BspPushConstants), &trans_pc
                            );
                            vkCmdBindDescriptorSets(
                                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                                0, 1, &world_desc_sets_[batch.texture_index], 0, nullptr
                            );
                            vkCmdDrawIndexed(cmd, batch.index_count, 1, batch.first_index, 0, 0);
                            ++stats.draw_calls;
                            ++stats.world_batches;
                            stats.triangles += batch.index_count / 3u;
                        }
                    }

                    if (!trans_order.additive_indices.empty()) {
                        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_additive_);
                        for (const std::size_t bi : trans_order.additive_indices) {
                            const auto& batch = world_batches_[bi];
                            if (batch.texture_index >= world_desc_sets_.size()) continue;
                            if (batch.index_count == 0u ||
                                batch.first_index > max_world_indices ||
                                batch.index_count > max_world_indices - batch.first_index) continue;
                            trans_pc.params[3] = batch.alpha;
                            vkCmdPushConstants(
                                cmd, world_pipeline_layout_,
                                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                0, sizeof(BspPushConstants), &trans_pc
                            );
                            vkCmdBindDescriptorSets(
                                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                                0, 1, &world_desc_sets_[batch.texture_index], 0, nullptr
                            );
                            vkCmdDrawIndexed(cmd, batch.index_count, 1, batch.first_index, 0, 0);
                            ++stats.draw_calls;
                            ++stats.world_batches;
                            stats.triangles += batch.index_count / 3u;
                        }
                    }
                }

                if (has_dyn_ents && !dyn_ent_batches_.empty()) {
                    const auto dyn_trans = sort_translucent_back_to_front(eye, dyn_ent_batches_);
                    if (!dyn_trans.alpha_indices.empty() || !dyn_trans.additive_indices.empty()) {
                        BspPushConstants dyn_pc = pc;
                        dyn_pc.params[1] = trans_flags_y;
                        vkCmdBindVertexBuffers(cmd, 0, 1, &dyn_ent_vb_[frame_slot], &offset);

                        auto draw_dyn_blended = [&](const std::vector<std::size_t>& order, VkPipeline pipe) {
                            if (order.empty() || pipe == VK_NULL_HANDLE) return;
                            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                            for (const std::size_t bi : order) {
                                const auto& db = dyn_ent_batches_[bi];
                                if (db.index_count == 0u ||
                                    db.first_index > dyn_ent_vertex_count_ ||
                                    db.index_count > dyn_ent_vertex_count_ - db.first_index) continue;
                                VkDescriptorSet ds = VK_NULL_HANDLE;
                                if (db.texture_index == 0xFFFFFFFFu) {
                                    ds = dyn_ent_desc_set_;
                                } else if (db.texture_index < dyn_ent_model_desc_sets_.size()) {
                                    ds = dyn_ent_model_desc_sets_[db.texture_index];
                                } else {
                                    continue;
                                }
                                dyn_pc.params[3] = db.alpha;
                                vkCmdPushConstants(
                                    cmd, world_pipeline_layout_,
                                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                    0, sizeof(BspPushConstants), &dyn_pc
                                );
                                vkCmdBindDescriptorSets(
                                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                                    0, 1, &ds, 0, nullptr
                                );
                                vkCmdDraw(cmd, db.index_count, 1, db.first_index, 0);
                                ++stats.draw_calls;
                                ++stats.dyn_batches;
                                stats.triangles += db.index_count / 3u;
                            }
                        };
                        draw_dyn_blended(dyn_trans.alpha_indices, world_pipeline_alpha_);
                        draw_dyn_blended(dyn_trans.additive_indices, world_pipeline_additive_);
                    }
                }
            }

            if (decal_vertex_count_ > 0u && decal_vb_[frame_slot] != VK_NULL_HANDLE &&
                decal_desc_set_ != VK_NULL_HANDLE && world_pipeline_alpha_ != VK_NULL_HANDLE) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_alpha_);
                vkCmdBindVertexBuffers(cmd, 0, 1, &decal_vb_[frame_slot], &offset);
                BspPushConstants decal_pc = pc;
                decal_pc.params[0] = 1.0f;
                decal_pc.params[1] = trans_flags_y;
                decal_pc.params[3] = 1.0f;
                vkCmdPushConstants(
                    cmd, world_pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(BspPushConstants), &decal_pc
                );
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                    0, 1, &decal_desc_set_, 0, nullptr
                );
                vkCmdDraw(cmd, decal_vertex_count_, 1u, 0u, 0u);
                ++stats.draw_calls;
                stats.triangles += decal_vertex_count_ / 3u;
            }

            // Pass 3: Camera-Facing Blended SPR v2 Sprites + Dynamic Impact Sparks
            const bool has_static_sprites = !sprite_batches_.empty() && sprite_vb_ != VK_NULL_HANDLE;
            const bool has_dyn_sprites = dyn_sprite_vertex_count_ > 0u &&
                                         dyn_sprite_vb_[frame_slot] != VK_NULL_HANDLE &&
                                         dyn_sprite_desc_set_ != VK_NULL_HANDLE;
            if ((has_static_sprites || has_dyn_sprites) && sprite_pipeline_additive_ != VK_NULL_HANDLE) {
                const Vec3 cam_right = math::normalize(math::cross(forward, {0.0f, 1.0f, 0.0f}));
                const Vec3 cam_up = math::normalize(math::cross(cam_right, forward));

                SpritePushConstants spc{};
                std::memcpy(spc.view_proj, vp.m.data(), sizeof(spc.view_proj));
                spc.cam_right[0] = cam_right.x; spc.cam_right[1] = cam_right.y; spc.cam_right[2] = cam_right.z;
                spc.cam_right[3] = swapchain_is_srgb_ ? 1.0f : 0.0f;
                spc.cam_up[0] = cam_up.x;       spc.cam_up[1] = cam_up.y;       spc.cam_up[2] = cam_up.z;

                if (has_static_sprites) {
                    vkCmdBindVertexBuffers(cmd, 0, 1, &sprite_vb_, &offset);
                    for (const auto& sb : sprite_batches_) {
                        if (sb.texture_index >= sprite_desc_sets_.size()) continue;
                        vkCmdBindPipeline(
                            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            sb.additive ? sprite_pipeline_additive_ : sprite_pipeline_alpha_
                        );
                        vkCmdPushConstants(
                            cmd, sprite_pipeline_layout_,
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                            0, sizeof(spc), &spc
                        );
                        vkCmdBindDescriptorSets(
                            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sprite_pipeline_layout_,
                            0, 1, &sprite_desc_sets_[sb.texture_index], 0, nullptr
                        );
                        vkCmdDraw(cmd, sb.vertex_count, 1, sb.first_vertex, 0);
                        ++stats.draw_calls;
                        stats.triangles += sb.vertex_count / 3u;
                    }
                }

                if (has_dyn_sprites) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sprite_pipeline_additive_);
                    vkCmdBindVertexBuffers(cmd, 0, 1, &dyn_sprite_vb_[frame_slot], &offset);
                    vkCmdPushConstants(
                        cmd, sprite_pipeline_layout_,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0, sizeof(spc), &spc
                    );
                    vkCmdBindDescriptorSets(
                        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sprite_pipeline_layout_,
                        0, 1, &dyn_sprite_desc_set_, 0, nullptr
                    );
                    vkCmdDraw(cmd, dyn_sprite_vertex_count_, 1u, 0u, 0u);
                    ++stats.draw_calls;
                    stats.triangles += dyn_sprite_vertex_count_ / 3u;
                }
            }
        }

        // Pass 3.5: First-Person 3D Weapon Viewmodel (Cleared Tile Depth so gun never clips walls!)
        if (has_world_ && input.draw_viewmodel && has_viewmodel_ && world_pipeline_ != VK_NULL_HANDLE && !vm_batches_.empty()) {
            VkClearAttachment depth_clear{};
            depth_clear.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            depth_clear.clearValue.depthStencil = {1.0f, 0};
            VkClearRect clear_rect{};
            clear_rect.rect = {{0, 0}, swapchain_extent_};
            clear_rect.baseArrayLayer = 0;
            clear_rect.layerCount = 1;
            vkCmdClearAttachments(cmd, 1, &depth_clear, 1, &clear_rect);

            const f32 clamped_fov = std::clamp(input.viewmodel_fov_degrees, 30.0f, 120.0f);
            const f32 vm_fov_y = clamped_fov * math::kPi / 180.0f;
            const math::Mat4 vm_proj = math::multiply(pre_rot, math::perspective_vk(vm_fov_y, aspect, 0.5f, 512.0f));
            const f32 sc = std::clamp(input.viewmodel_scale, 0.05f, 5.0f);
            math::Mat4 vm_scale_m{};
            vm_scale_m.at(0, 0) = sc;
            vm_scale_m.at(1, 1) = sc;
            vm_scale_m.at(2, 2) = sc;
            math::Mat4 vm_rot = math::multiply(
                math::rotate_z(input.viewmodel_euler_radians.z),
                math::multiply(
                    math::rotate_y(input.viewmodel_euler_radians.y),
                    math::rotate_x(input.viewmodel_euler_radians.x + input.viewmodel_pitch_kick)
                )
            );
            math::Mat4 vm_model = math::multiply(
                math::translate(input.viewmodel_offset),
                math::multiply(vm_rot, vm_scale_m)
            );
            const math::Mat4 vm_mvp = math::multiply(vm_proj, vm_model);

            BspPushConstants vmpc{};
            std::memcpy(vmpc.view_proj, vm_mvp.m.data(), sizeof(vmpc.view_proj));
            vmpc.params[0] = 1.0f;
            vmpc.params[1] = swapchain_is_srgb_ ? 4.0f : 0.0f;
            vmpc.params[2] = input.time_seconds;
            vmpc.params[3] = input.muzzle_flash ? -1.0f : 0.0f;
            std::memcpy(vmpc.lightstyles, input.lightstyles.data(), sizeof(vmpc.lightstyles));

            const VkPipeline default_vm_pipe =
                (world_pipeline_nocull_ != VK_NULL_HANDLE) ? world_pipeline_nocull_ : world_pipeline_;
            const VkPipeline masked_vm_pipe =
                (world_pipeline_alphatest_nocull_ != VK_NULL_HANDLE) ? world_pipeline_alphatest_nocull_ : default_vm_pipe;
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vm_vb_[frame_slot], &offset);
            vkCmdBindIndexBuffer(cmd, vm_ib_, 0, VK_INDEX_TYPE_UINT32);

            VkPipeline bound_vm_pipe = VK_NULL_HANDLE;
            f32 last_vm_w = 0.0f;
            bool vm_pc_pushed = false;
            const f32 opaque_vm_w = input.muzzle_flash ? -1.0f : 0.0f;
            for (const auto& vb : vm_batches_) {
                if (vb.texture_index >= vm_desc_sets_.size() ||
                    vb.index_count == 0u ||
                    vb.first_index > vm_index_count_ ||
                    vb.index_count > vm_index_count_ - vb.first_index) continue;
                VkPipeline target_pipe = vb.alpha_masked ? masked_vm_pipe : default_vm_pipe;
                f32 target_w = opaque_vm_w;
                if (vb.blend_mode == 1u && world_pipeline_alpha_ != VK_NULL_HANDLE) {
                    target_pipe = world_pipeline_alpha_;
                    target_w = vb.alpha;
                } else if (vb.blend_mode == 2u && world_pipeline_additive_ != VK_NULL_HANDLE) {
                    target_pipe = world_pipeline_additive_;
                    target_w = vb.alpha;
                }
                if (target_pipe != bound_vm_pipe) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
                    bound_vm_pipe = target_pipe;
                }
                if (!vm_pc_pushed || target_w != last_vm_w) {
                    vmpc.params[3] = target_w;
                    vkCmdPushConstants(
                        cmd, world_pipeline_layout_,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0, sizeof(BspPushConstants), &vmpc
                    );
                    last_vm_w = target_w;
                    vm_pc_pushed = true;
                }
                vkCmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_layout_,
                    0, 1, &vm_desc_sets_[vb.texture_index], 0, nullptr
                );
                vkCmdDrawIndexed(cmd, vb.index_count, 1, vb.first_index, 0, 0);
                ++stats.draw_calls;
                stats.triangles += vb.index_count / 3u;
            }
        }

        // Pass 4: 2D Orthographic HUD & Multi-Texture UI Overlay (Pre-Rotation Aware!)
        if (hud_vertex_count_ > 0 && hud_pipeline_ != VK_NULL_HANDLE &&
            hud_vb_[frame_slot] != VK_NULL_HANDLE && ui_desc_sets_[0] != VK_NULL_HANDLE) {
            math::Mat4 ortho{};
            ortho.m.fill(0.0f);
            ortho.at(0, 0) = 2.0f / disp_w;
            ortho.at(1, 1) = 2.0f / disp_h;
            ortho.at(2, 2) = 1.0f;
            ortho.at(3, 0) = -1.0f;
            ortho.at(3, 1) = -1.0f;
            ortho.at(3, 3) = 1.0f;
            const math::Mat4 ortho_rot = math::multiply(pre_rot, ortho);

            HudPushConstants hpc{};
            std::memcpy(hpc.ortho_pre_rot, ortho_rot.m.data(), sizeof(hpc.ortho_pre_rot));
            hpc.params[0] = swapchain_is_srgb_ ? 1.0f : 0.0f;

            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &hud_vb_[frame_slot], &offset);
            vkCmdPushConstants(
                cmd, hud_pipeline_layout_,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(hpc), &hpc
            );

            if (hud_batches_.empty()) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hud_pipeline_);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hud_pipeline_layout_, 0, 1, &ui_desc_sets_[0], 0, nullptr);
                vkCmdDraw(cmd, hud_vertex_count_, 1, 0, 0);
                ++stats.draw_calls;
                stats.triangles += hud_vertex_count_ / 3u;
            } else {
                VkPipeline bound_pipeline = VK_NULL_HANDLE;
                VkDescriptorSet bound_desc = VK_NULL_HANDLE;
                for (const auto& batch : hud_batches_) {
                    if (batch.first_vertex >= hud_vertex_count_ || batch.vertex_count == 0u) {
                        continue;
                    }
                    const u32 max_count = hud_vertex_count_ - batch.first_vertex;
                    const u32 count = std::min(batch.vertex_count, max_count);
                    if (count == 0u) {
                        continue;
                    }

                    const VkPipeline target_pipeline =
                        (batch.additive && hud_additive_pipeline_ != VK_NULL_HANDLE)
                            ? hud_additive_pipeline_
                            : hud_pipeline_;
                    if (target_pipeline != bound_pipeline) {
                        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipeline);
                        bound_pipeline = target_pipeline;
                    }

                    const std::size_t raw_slot = static_cast<std::size_t>(batch.texture);
                    VkDescriptorSet target_desc =
                        (raw_slot < kUiTextureSlotCount && ui_desc_sets_[raw_slot] != VK_NULL_HANDLE)
                            ? ui_desc_sets_[raw_slot]
                            : ui_desc_sets_[0];
                    if (target_desc != bound_desc) {
                        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hud_pipeline_layout_, 0, 1, &target_desc, 0, nullptr);
                        bound_desc = target_desc;
                    }

                    vkCmdDraw(cmd, count, 1, batch.first_vertex, 0);
                    ++stats.draw_calls;
                    stats.triangles += count / 3u;
                }
            }
        }

        vkCmdEndRenderPass(cmd);
        if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
            return false;
        }
        last_frame_stats_ = stats;
        return true;
    }

    bool recreate_swapchain() {
        wait_idle();
        destroy_swapchain_resources();
        return create_swapchain_and_framebuffers();
    }

    void destroy_gpu_texture(GpuTexture& tex) {
        if (tex.view != VK_NULL_HANDLE) vkDestroyImageView(device_, tex.view, nullptr);
        if (tex.image != VK_NULL_HANDLE) vkDestroyImage(device_, tex.image, nullptr);
        if (tex.memory != VK_NULL_HANDLE) vkFreeMemory(device_, tex.memory, nullptr);
        tex = {};
    }

    void destroy_world_resources() {
        has_world_ = false;
        world_batches_.clear();
        world_desc_sets_.clear();
        world_vb_capacity_ = 0;
        world_ib_capacity_ = 0;
        world_ib_cpu_.clear();
        world_ib_dirty_mask_ = 0u;
        for (auto& queue : world_vb_pending_slices_) {
            queue.clear();
        }

        if (world_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, world_desc_pool_, nullptr);
            world_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& t : world_textures_) destroy_gpu_texture(t);
        world_textures_.clear();
        destroy_gpu_texture(world_lightmap_);

        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (world_vb_mapped_[i] != nullptr && world_vb_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, world_vb_mem_[i]);
                world_vb_mapped_[i] = nullptr;
            }
            if (world_ib_mapped_[i] != nullptr && world_ib_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, world_ib_mem_[i]);
                world_ib_mapped_[i] = nullptr;
            }
            if (world_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_vb_[i], nullptr); world_vb_[i] = VK_NULL_HANDLE; }
            if (world_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_vb_mem_[i], nullptr); world_vb_mem_[i] = VK_NULL_HANDLE; }
            if (world_ib_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_ib_[i], nullptr); world_ib_[i] = VK_NULL_HANDLE; }
            if (world_ib_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_ib_mem_[i], nullptr); world_ib_mem_[i] = VK_NULL_HANDLE; }
            if (world_ib_staging_mapped_[i] != nullptr && world_ib_staging_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, world_ib_staging_mem_[i]);
                world_ib_staging_mapped_[i] = nullptr;
            }
            if (world_ib_staging_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_ib_staging_[i], nullptr); world_ib_staging_[i] = VK_NULL_HANDLE; }
            if (world_ib_staging_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_ib_staging_mem_[i], nullptr); world_ib_staging_mem_[i] = VK_NULL_HANDLE; }
            if (world_vb_slice_staging_mapped_[i] != nullptr && world_vb_slice_staging_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, world_vb_slice_staging_mem_[i]);
                world_vb_slice_staging_mapped_[i] = nullptr;
            }
            if (world_vb_slice_staging_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, world_vb_slice_staging_[i], nullptr); world_vb_slice_staging_[i] = VK_NULL_HANDLE; }
            if (world_vb_slice_staging_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, world_vb_slice_staging_mem_[i], nullptr); world_vb_slice_staging_mem_[i] = VK_NULL_HANDLE; }
            world_vb_slice_staging_capacity_[i] = 0u;
        }
        world_vb_device_local_ = false;
        world_ib_device_local_ = false;
    }

    void destroy_skybox_resources() {
        has_skybox_ = false;
        skybox_desc_sets_.fill(VK_NULL_HANDLE);
        if (skybox_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, skybox_desc_pool_, nullptr);
            skybox_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& t : skybox_textures_) destroy_gpu_texture(t);
    }

    void destroy_dynamic_sprite_resources() {
        dyn_sprite_vertex_count_ = 0;
        dyn_sprite_vb_capacity_ = 0;
        dyn_sprite_cpu_vertices_.clear();
        dyn_sprite_vb_dirty_mask_ = 0u;
        dyn_sprite_desc_set_ = VK_NULL_HANDLE;
        if (dyn_sprite_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, dyn_sprite_desc_pool_, nullptr);
            dyn_sprite_desc_pool_ = VK_NULL_HANDLE;
        }
        destroy_gpu_texture(dyn_sprite_glow_tex_);
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (dyn_sprite_vb_mapped_[i] != nullptr && dyn_sprite_vb_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, dyn_sprite_vb_mem_[i]);
                dyn_sprite_vb_mapped_[i] = nullptr;
            }
            if (dyn_sprite_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, dyn_sprite_vb_[i], nullptr); dyn_sprite_vb_[i] = VK_NULL_HANDLE; }
            if (dyn_sprite_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, dyn_sprite_vb_mem_[i], nullptr); dyn_sprite_vb_mem_[i] = VK_NULL_HANDLE; }
        }
    }

    void destroy_decal_resources() {
        decal_vertex_count_ = 0;
        decal_vb_capacity_ = 0;
        decal_cpu_vertices_.clear();
        decal_vb_dirty_mask_ = 0u;
        decal_desc_set_ = VK_NULL_HANDLE;
        if (decal_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, decal_desc_pool_, nullptr);
            decal_desc_pool_ = VK_NULL_HANDLE;
        }
        destroy_gpu_texture(decal_tex_);
        destroy_gpu_texture(decal_white_tex_);
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (decal_vb_mapped_[i] != nullptr && decal_vb_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, decal_vb_mem_[i]);
                decal_vb_mapped_[i] = nullptr;
            }
            if (decal_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, decal_vb_[i], nullptr); decal_vb_[i] = VK_NULL_HANDLE; }
            if (decal_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, decal_vb_mem_[i], nullptr); decal_vb_mem_[i] = VK_NULL_HANDLE; }
        }
    }

    void destroy_dynamic_fx_resources() {
        destroy_dynamic_sprite_resources();
        destroy_decal_resources();
    }

    void destroy_dynamic_entity_model_textures() {
        dyn_ent_model_desc_sets_.clear();
        if (dyn_ent_model_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, dyn_ent_model_desc_pool_, nullptr);
            dyn_ent_model_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& t : dyn_ent_model_textures_) destroy_gpu_texture(t);
        dyn_ent_model_textures_.clear();
    }

    void destroy_dynamic_entity_resources() {
        destroy_dynamic_entity_model_textures();
        dyn_ent_vertex_count_ = 0;
        dyn_ent_vb_capacity_ = 0;
        dyn_ent_cpu_vertices_.clear();
        dyn_ent_batches_.clear();
        dyn_ent_vb_dirty_mask_ = 0u;
        dyn_ent_desc_set_ = VK_NULL_HANDLE;
        if (dyn_ent_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, dyn_ent_desc_pool_, nullptr);
            dyn_ent_desc_pool_ = VK_NULL_HANDLE;
        }
        destroy_gpu_texture(dyn_ent_tex_);
        destroy_gpu_texture(dyn_ent_white_tex_);
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (dyn_ent_vb_mapped_[i] != nullptr && dyn_ent_vb_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, dyn_ent_vb_mem_[i]);
                dyn_ent_vb_mapped_[i] = nullptr;
            }
            if (dyn_ent_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, dyn_ent_vb_[i], nullptr); dyn_ent_vb_[i] = VK_NULL_HANDLE; }
            if (dyn_ent_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, dyn_ent_vb_mem_[i], nullptr); dyn_ent_vb_mem_[i] = VK_NULL_HANDLE; }
        }
    }

    void destroy_viewmodel_resources() {
        has_viewmodel_ = false;
        vm_index_count_ = 0u;
        vm_vb_capacity_ = 0;
        vm_cpu_vertices_.clear();
        vm_vb_dirty_mask_ = 0u;
        vm_batches_.clear();
        vm_desc_sets_.clear();
        if (vm_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, vm_desc_pool_, nullptr);
            vm_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& t : vm_textures_) destroy_gpu_texture(t);
        vm_textures_.clear();
        destroy_gpu_texture(vm_white_tex_);
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (vm_vb_mapped_[i] != nullptr && vm_vb_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, vm_vb_mem_[i]);
                vm_vb_mapped_[i] = nullptr;
            }
            if (vm_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, vm_vb_[i], nullptr); vm_vb_[i] = VK_NULL_HANDLE; }
            if (vm_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, vm_vb_mem_[i], nullptr); vm_vb_mem_[i] = VK_NULL_HANDLE; }
        }
        if (vm_ib_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, vm_ib_, nullptr); vm_ib_ = VK_NULL_HANDLE; }
        if (vm_ib_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, vm_ib_mem_, nullptr); vm_ib_mem_ = VK_NULL_HANDLE; }
    }

    bool ensure_hud_base_resources() {
        if (hud_desc_pool_ != VK_NULL_HANDLE && hud_vb_capacity_ > 0) {
            return true;
        }

        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        constexpr std::size_t kMaxHudVerts = 16384u;
        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(kMaxHudVerts * sizeof(HudVertexData));
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (hud_vb_[i] == VK_NULL_HANDLE) {
                if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, hud_vb_[i], hud_vb_mem_[i]) ||
                    vkMapMemory(device_, hud_vb_mem_[i], 0, vb_size, 0, &hud_vb_mapped_[i]) != VK_SUCCESS) {
                    destroy_hud_resources();
                    return false;
                }
            }
        }
        hud_vb_capacity_ = kMaxHudVerts;

        if (ui_white_fallback_tex_.image == VK_NULL_HANDLE) {
            static constexpr std::array<u8, 4> kWhite1x1 = {255u, 255u, 255u, 255u};
            if (!upload_rgba8_texture(WorldTextureData{1u, 1u, kWhite1x1}, ui_white_fallback_tex_)) {
                destroy_hud_resources();
                return false;
            }
        }

        const u32 slot_count = static_cast<u32>(kUiTextureSlotCount);
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, slot_count};
        VkDescriptorPoolCreateInfo pool_ci{
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, slot_count, 1u, &pool_size
        };
        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &hud_desc_pool_) != VK_SUCCESS) {
            destroy_hud_resources();
            return false;
        }

        std::array<VkDescriptorSetLayout, kUiTextureSlotCount> layouts{};
        layouts.fill(single_tex_desc_layout_);
        VkDescriptorSetAllocateInfo alloc_i{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, hud_desc_pool_, slot_count, layouts.data()
        };
        if (vkAllocateDescriptorSets(device_, &alloc_i, ui_desc_sets_.data()) != VK_SUCCESS) {
            destroy_hud_resources();
            return false;
        }

        VkDescriptorImageInfo fallback_img{
            lightmap_sampler_, ui_white_fallback_tex_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        };
        std::array<VkWriteDescriptorSet, kUiTextureSlotCount> writes{};
        for (std::size_t i = 0; i < kUiTextureSlotCount; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = ui_desc_sets_[i];
            writes[i].dstBinding = 0;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &fallback_img;
        }
        vkUpdateDescriptorSets(device_, slot_count, writes.data(), 0, nullptr);
        return true;
    }

    void destroy_hud_resources() {
        hud_vertex_count_ = 0;
        hud_vb_capacity_ = 0;
        hud_cpu_vertices_.clear();
        hud_batches_.clear();
        hud_vb_dirty_mask_ = 0u;
        ui_desc_sets_.fill(VK_NULL_HANDLE);
        if (hud_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, hud_desc_pool_, nullptr);
            hud_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& tex : ui_textures_) {
            destroy_gpu_texture(tex);
        }
        destroy_gpu_texture(ui_white_fallback_tex_);
        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (hud_vb_mapped_[i] != nullptr && hud_vb_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, hud_vb_mem_[i]);
                hud_vb_mapped_[i] = nullptr;
            }
            if (hud_vb_[i] != VK_NULL_HANDLE) { vkDestroyBuffer(device_, hud_vb_[i], nullptr); hud_vb_[i] = VK_NULL_HANDLE; }
            if (hud_vb_mem_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, hud_vb_mem_[i], nullptr); hud_vb_mem_[i] = VK_NULL_HANDLE; }
        }
    }

    void destroy_sprite_resources() {
        sprite_batches_.clear();
        sprite_vb_vertex_cap_ = 0u;
        sprite_desc_sets_.clear();
        if (sprite_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, sprite_desc_pool_, nullptr);
            sprite_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& t : sprite_textures_) destroy_gpu_texture(t);
        sprite_textures_.clear();
        if (sprite_vb_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, sprite_vb_, nullptr); sprite_vb_ = VK_NULL_HANDLE; }
        if (sprite_vb_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, sprite_vb_mem_, nullptr); sprite_vb_mem_ = VK_NULL_HANDLE; }
    }

    void destroy_swapchain_resources() {
        for (VkSemaphore sem : render_finished_semaphores_) {
            if (sem != VK_NULL_HANDLE) vkDestroySemaphore(device_, sem, nullptr);
        }
        render_finished_semaphores_.clear();
        images_in_flight_.clear();
        for (VkFramebuffer fb : framebuffers_) if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, fb, nullptr);
        framebuffers_.clear();
        if (depth_image_view_ != VK_NULL_HANDLE) { vkDestroyImageView(device_, depth_image_view_, nullptr); depth_image_view_ = VK_NULL_HANDLE; }
        if (depth_image_ != VK_NULL_HANDLE) { vkDestroyImage(device_, depth_image_, nullptr); depth_image_ = VK_NULL_HANDLE; }
        if (depth_memory_ != VK_NULL_HANDLE) { vkFreeMemory(device_, depth_memory_, nullptr); depth_memory_ = VK_NULL_HANDLE; }
        for (VkImageView view : swapchain_image_views_) if (view != VK_NULL_HANDLE) vkDestroyImageView(device_, view, nullptr);
        swapchain_image_views_.clear();
        if (swapchain_ != VK_NULL_HANDLE) { vkDestroySwapchainKHR(device_, swapchain_, nullptr); swapchain_ = VK_NULL_HANDLE; }
    }

    void destroy_graphics_pipelines() {
        if (hud_additive_pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, hud_additive_pipeline_, nullptr); hud_additive_pipeline_ = VK_NULL_HANDLE; }
        if (hud_pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, hud_pipeline_, nullptr); hud_pipeline_ = VK_NULL_HANDLE; }
        if (hud_pipeline_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, hud_pipeline_layout_, nullptr); hud_pipeline_layout_ = VK_NULL_HANDLE; }
        if (sprite_pipeline_additive_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, sprite_pipeline_additive_, nullptr); sprite_pipeline_additive_ = VK_NULL_HANDLE; }
        if (sprite_pipeline_alpha_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, sprite_pipeline_alpha_, nullptr); sprite_pipeline_alpha_ = VK_NULL_HANDLE; }
        if (sprite_pipeline_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, sprite_pipeline_layout_, nullptr); sprite_pipeline_layout_ = VK_NULL_HANDLE; }
        if (skybox_pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, skybox_pipeline_, nullptr); skybox_pipeline_ = VK_NULL_HANDLE; }
        if (skybox_pipeline_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, skybox_pipeline_layout_, nullptr); skybox_pipeline_layout_ = VK_NULL_HANDLE; }
        if (world_pipeline_alpha_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_alpha_, nullptr); world_pipeline_alpha_ = VK_NULL_HANDLE; }
        if (world_pipeline_additive_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_additive_, nullptr); world_pipeline_additive_ = VK_NULL_HANDLE; }
        if (world_pipeline_alphatest_nocull_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_alphatest_nocull_, nullptr); world_pipeline_alphatest_nocull_ = VK_NULL_HANDLE; }
        if (world_pipeline_alphatest_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_alphatest_, nullptr); world_pipeline_alphatest_ = VK_NULL_HANDLE; }
        if (world_pipeline_nocull_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_nocull_, nullptr); world_pipeline_nocull_ = VK_NULL_HANDLE; }
        if (world_pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, world_pipeline_, nullptr); world_pipeline_ = VK_NULL_HANDLE; }
        if (world_pipeline_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, world_pipeline_layout_, nullptr); world_pipeline_layout_ = VK_NULL_HANDLE; }
    }

    void destroy_render_resources() {
        destroy_graphics_pipelines();
        if (skybox_vb_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, skybox_vb_, nullptr); skybox_vb_ = VK_NULL_HANDLE; }
        if (skybox_vb_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, skybox_vb_mem_, nullptr); skybox_vb_mem_ = VK_NULL_HANDLE; }
        if (single_tex_desc_layout_ != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device_, single_tex_desc_layout_, nullptr); single_tex_desc_layout_ = VK_NULL_HANDLE; }
        if (world_desc_layout_ != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device_, world_desc_layout_, nullptr); world_desc_layout_ = VK_NULL_HANDLE; }
        if (diffuse_sampler_ != VK_NULL_HANDLE) { vkDestroySampler(device_, diffuse_sampler_, nullptr); diffuse_sampler_ = VK_NULL_HANDLE; }
        if (lightmap_sampler_ != VK_NULL_HANDLE) { vkDestroySampler(device_, lightmap_sampler_, nullptr); lightmap_sampler_ = VK_NULL_HANDLE; }
        if (render_pass_ != VK_NULL_HANDLE) { vkDestroyRenderPass(device_, render_pass_, nullptr); render_pass_ = VK_NULL_HANDLE; }
        for (auto& f : frames_) {
            if (f.image_available != VK_NULL_HANDLE) vkDestroySemaphore(device_, f.image_available, nullptr);
            if (f.in_flight != VK_NULL_HANDLE) vkDestroyFence(device_, f.in_flight, nullptr);
            f = {};
        }
        if (command_pool_ != VK_NULL_HANDLE) { vkDestroyCommandPool(device_, command_pool_, nullptr); command_pool_ = VK_NULL_HANDLE; }
    }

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

    // Shared Samplers & Layouts
    VkSampler diffuse_sampler_ = VK_NULL_HANDLE;
    VkSampler lightmap_sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout world_desc_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout single_tex_desc_layout_ = VK_NULL_HANDLE;

    // BSP World Resources (double-buffered persistently mapped for race-free PVS + animated MDL updates)
    VkPipelineLayout world_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_nocull_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_alphatest_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_alphatest_nocull_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_alpha_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_additive_ = VK_NULL_HANDLE;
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

    // 6-Sided Skybox Resources
    VkPipelineLayout skybox_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline skybox_pipeline_ = VK_NULL_HANDLE;
    VkBuffer skybox_vb_ = VK_NULL_HANDLE;
    VkDeviceMemory skybox_vb_mem_ = VK_NULL_HANDLE;
    VkDescriptorPool skybox_desc_pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 6> skybox_desc_sets_{};
    std::array<GpuTexture, 6> skybox_textures_{};
    bool has_skybox_ = false;

    // Blended Sprite Billboard Resources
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

    // 2D Orthographic HUD & Multi-Texture UI Resources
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

    // First-Person 3D Viewmodel Resources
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

    // Multiplayer Remote Players & Dynamic Entity Batch Resources (Double-buffered)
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

    // Double-buffered dynamic sparks (additive billboard sprites)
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

    // Double-buffered oriented bullet decals (alpha-blended world quads)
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

    void init_pipeline_cache() {
        if (device_ == VK_NULL_HANDLE || pipeline_cache_ != VK_NULL_HANDLE) return;
        std::vector<u8> cached = load_pipeline_cache_bytes(pipeline_cache_path_);
        if (cached.size() >= sizeof(VkPipelineCacheHeaderVersionOne)) {
            VkPipelineCacheHeaderVersionOne hdr{};
            std::memcpy(&hdr, cached.data(), sizeof(hdr));
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(physical_device_, &props);
            const bool header_ok =
                hdr.headerSize >= 32u &&
                hdr.headerSize <= cached.size() &&
                hdr.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
                hdr.vendorID == props.vendorID &&
                hdr.deviceID == props.deviceID &&
                std::memcmp(hdr.pipelineCacheUUID, props.pipelineCacheUUID, VK_UUID_SIZE) == 0;
            if (!header_ok) {
                core::log_warn("RHI/Vulkan", "Discarding incompatible or corrupt VkPipelineCache from " + pipeline_cache_path_);
                cached.clear();
            }
        } else if (!cached.empty()) {
            core::log_warn("RHI/Vulkan", "Discarding truncated VkPipelineCache from " + pipeline_cache_path_);
            cached.clear();
        }

        VkPipelineCacheCreateInfo pc_ci{};
        pc_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        pc_ci.initialDataSize = cached.size();
        pc_ci.pInitialData = cached.empty() ? nullptr : cached.data();
        if (vkCreatePipelineCache(device_, &pc_ci, nullptr, &pipeline_cache_) == VK_SUCCESS) {
            if (!cached.empty()) {
                core::log_info("RHI/Vulkan", "Loaded VkPipelineCache (" + std::to_string(cached.size()) + " bytes) from " + pipeline_cache_path_);
            }
        } else if (!cached.empty()) {
            core::log_warn("RHI/Vulkan", "vkCreatePipelineCache rejected cached data; falling back to empty cache.");
            pc_ci.initialDataSize = 0;
            pc_ci.pInitialData = nullptr;
            if (vkCreatePipelineCache(device_, &pc_ci, nullptr, &pipeline_cache_) != VK_SUCCESS) {
                pipeline_cache_ = VK_NULL_HANDLE;
            }
        } else {
            pipeline_cache_ = VK_NULL_HANDLE;
        }
    }

    void save_and_destroy_pipeline_cache() {
        if (device_ == VK_NULL_HANDLE || pipeline_cache_ == VK_NULL_HANDLE) return;
        if (!pipeline_cache_path_.empty()) {
            std::size_t data_size = 0;
            if (vkGetPipelineCacheData(device_, pipeline_cache_, &data_size, nullptr) == VK_SUCCESS && data_size > 0) {
                std::vector<u8> data(data_size);
                if (vkGetPipelineCacheData(device_, pipeline_cache_, &data_size, data.data()) == VK_SUCCESS && data_size > 0) {
                    data.resize(data_size);
                    if (save_pipeline_cache_bytes(pipeline_cache_path_, data)) {
                        core::log_info("RHI/Vulkan", "Saved VkPipelineCache (" + std::to_string(data_size) + " bytes) to " + pipeline_cache_path_);
                    }
                }
            }
        }
        vkDestroyPipelineCache(device_, pipeline_cache_, nullptr);
        pipeline_cache_ = VK_NULL_HANDLE;
    }

    u32 requested_width_ = 1280;
    u32 requested_height_ = 720;
    f32 max_anisotropy_ = 1.0f;
    bool filter_linear_ = true;
    f32 requested_anisotropy_ = 8.0f;
    std::string pipeline_cache_path_;
    VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
    bool vsync_enabled_ = false;
    bool needs_recreate_ = false;

    FrameStats last_frame_stats_{};
    DeviceInfo info_;
    VulkanCommandList cmd_list_;
};

} // namespace

Result<std::unique_ptr<Device>> create_vulkan_device(const DeviceCreateDesc& desc) {
    if (volkInitialize() != VK_SUCCESS) {
        return Error{"Vulkan loader (vulkan-1.dll / libvulkan.so) not found on this system"};
    }

    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = desc.app_name.c_str();
    app_info.applicationVersion = VK_MAKE_VERSION(0, 10, 0);
    app_info.pEngineName = "GoldSrc Reborn";
    app_info.engineVersion = VK_MAKE_VERSION(0, 10, 0);
    u32 loader_api_version = VK_API_VERSION_1_0;
    if (vkGetInstanceProcAddr != nullptr) {
        auto enum_ver = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
            vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion")
        );
        if (enum_ver != nullptr) {
            u32 queried = VK_API_VERSION_1_0;
            if (enum_ver(&queried) == VK_SUCCESS) {
                loader_api_version = queried;
            }
        }
    }
    app_info.apiVersion = (loader_api_version >= VK_API_VERSION_1_1)
        ? VK_API_VERSION_1_1
        : VK_API_VERSION_1_0;

    std::vector<const char*> enabled_layers;
    if (desc.enable_validation && has_instance_layer("VK_LAYER_KHRONOS_validation")) {
        enabled_layers.push_back("VK_LAYER_KHRONOS_validation");
    }

    const bool want_surface = has_native_surface_request(desc.surface);
    std::vector<const char*> enabled_extensions;
    if (want_surface) {
        enabled_extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#if defined(_WIN32)
        enabled_extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#elif defined(__ANDROID__)
        enabled_extensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
        enabled_extensions.push_back(VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
#endif
    }

    VkInstanceCreateInfo instance_ci{};
    instance_ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_ci.pApplicationInfo = &app_info;
    instance_ci.enabledLayerCount = static_cast<u32>(enabled_layers.size());
    instance_ci.ppEnabledLayerNames = enabled_layers.empty() ? nullptr : enabled_layers.data();
    instance_ci.enabledExtensionCount = static_cast<u32>(enabled_extensions.size());
    instance_ci.ppEnabledExtensionNames = enabled_extensions.empty() ? nullptr : enabled_extensions.data();

    VkInstance instance = VK_NULL_HANDLE;
    if (const VkResult res = vkCreateInstance(&instance_ci, nullptr, &instance); res != VK_SUCCESS) {
        return Error{"vkCreateInstance failed with VkResult " + std::to_string(static_cast<int>(res))};
    }

    volkLoadInstance(instance);

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (want_surface) {
        if (!create_native_surface(instance, desc.surface, surface)) {
            vkDestroyInstance(instance, nullptr);
            return Error{"Failed to create platform VkSurfaceKHR"};
        }
    }

    u32 gpu_count = 0;
    if (vkEnumeratePhysicalDevices(instance, &gpu_count, nullptr) != VK_SUCCESS || gpu_count == 0) {
        if (surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(instance, surface, nullptr);
        vkDestroyInstance(instance, nullptr);
        return Error{"No Vulkan-capable physical GPUs detected"};
    }

    std::vector<VkPhysicalDevice> gpus(gpu_count);
    if (vkEnumeratePhysicalDevices(instance, &gpu_count, gpus.data()) != VK_SUCCESS) {
        if (surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(instance, surface, nullptr);
        vkDestroyInstance(instance, nullptr);
        return Error{"vkEnumeratePhysicalDevices failed"};
    }

    VkPhysicalDevice chosen_gpu = VK_NULL_HANDLE;
    QueueSelection chosen_queues{};
    int best_score = -1;

    for (VkPhysicalDevice gpu : gpus) {
        if (surface != VK_NULL_HANDLE && !has_device_extension(gpu, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
            continue;
        }
        const QueueSelection q = find_queue_families(gpu, surface);
        if (!q.valid(surface != VK_NULL_HANDLE)) {
            continue;
        }

        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);

        int score = 10;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score += 1000;
        else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score += 500;
        if (q.graphics == q.present) score += 50;

        if (score > best_score) {
            best_score = score;
            chosen_gpu = gpu;
            chosen_queues = q;
        }
    }

    if (chosen_gpu == VK_NULL_HANDLE) {
        if (surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(instance, surface, nullptr);
        vkDestroyInstance(instance, nullptr);
        return Error{"No suitable Vulkan GPU found"};
    }

    std::vector<VkDeviceQueueCreateInfo> queue_cis;
    const f32 queue_priority = 1.0f;
    queue_cis.push_back({VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, chosen_queues.graphics, 1, &queue_priority});
    if (surface != VK_NULL_HANDLE && chosen_queues.present != chosen_queues.graphics) {
        queue_cis.push_back({VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, chosen_queues.present, 1, &queue_priority});
    }

    std::vector<const char*> device_exts;
    if (surface != VK_NULL_HANDLE) {
        device_exts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    VkPhysicalDeviceFeatures supported_features{};
    vkGetPhysicalDeviceFeatures(chosen_gpu, &supported_features);
    VkPhysicalDeviceFeatures enabled_features{};
    if (supported_features.samplerAnisotropy == VK_TRUE) {
        enabled_features.samplerAnisotropy = VK_TRUE;
    }

    VkDeviceCreateInfo device_ci{};
    device_ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_ci.queueCreateInfoCount = static_cast<u32>(queue_cis.size());
    device_ci.pQueueCreateInfos = queue_cis.data();
    device_ci.enabledExtensionCount = static_cast<u32>(device_exts.size());
    device_ci.ppEnabledExtensionNames = device_exts.empty() ? nullptr : device_exts.data();
    device_ci.pEnabledFeatures = &enabled_features;

    VkDevice logical_device = VK_NULL_HANDLE;
    if (const VkResult res = vkCreateDevice(chosen_gpu, &device_ci, nullptr, &logical_device); res != VK_SUCCESS) {
        if (surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(instance, surface, nullptr);
        vkDestroyInstance(instance, nullptr);
        return Error{"vkCreateDevice failed with VkResult " + std::to_string(static_cast<int>(res))};
    }

    volkLoadDevice(logical_device);

    VkQueue graphics_queue = VK_NULL_HANDLE;
    VkQueue present_queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(logical_device, chosen_queues.graphics, 0, &graphics_queue);
    if (surface != VK_NULL_HANDLE) {
        vkGetDeviceQueue(logical_device, chosen_queues.present, 0, &present_queue);
    }

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(chosen_gpu, &props);

    DeviceInfo info{};
    info.backend = BackendType::Vulkan;
    info.adapter_name = props.deviceName;
    info.api_major = VK_VERSION_MAJOR(props.apiVersion);
    info.api_minor = VK_VERSION_MINOR(props.apiVersion);
    info.tile_based_gpu = desc.prefer_mobile_tile_optimizations || is_tile_based_vendor(props.vendorID);
    info.dynamic_rendering_supported = false;

    core::log_info(
        "RHI/Vulkan",
        "Initialized Vulkan " + std::to_string(info.api_major) + "." + std::to_string(info.api_minor) +
            " on GPU: " + info.adapter_name +
            (info.tile_based_gpu ? " [Tile-GPU Optimizations Active]" : "")
    );

    const f32 max_aniso = (enabled_features.samplerAnisotropy == VK_TRUE)
        ? std::min(16.0f, std::max(1.0f, props.limits.maxSamplerAnisotropy))
        : 1.0f;

    auto vk_dev = std::make_unique<VulkanDevice>(
        instance, surface, chosen_gpu, logical_device, graphics_queue, present_queue,
        chosen_queues, desc.surface.width, desc.surface.height, max_aniso,
        desc.pipeline_cache_path, desc.vsync, std::move(info)
    );

    auto pres_res = vk_dev->initialize_presentation();
    if (!pres_res) {
        return pres_res.error();
    }

    return std::unique_ptr<Device>(std::move(vk_dev));
}

} // namespace gsr::rhi

#else

namespace gsr::rhi {

Result<std::unique_ptr<Device>> create_vulkan_device(const DeviceCreateDesc&) {
    return Error{"Vulkan backend was disabled at build time"};
}

} // namespace gsr::rhi

#endif
