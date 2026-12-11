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
#include "bsp_world_vert_spv.hpp"
#include "demo_scene_frag_spv.hpp"
#include "demo_scene_vert_spv.hpp"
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

bool is_tile_based_vendor(u32 vendor_id) noexcept {
    return vendor_id == kVendorQualcomm ||
           vendor_id == kVendorARM ||
           vendor_id == kVendorImagination;
}

struct DemoVertex {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
    f32 color[3];
};

struct DemoPushConstants {
    f32 mvp[16];
    f32 light_dir_obj[4];
    f32 params[4];
};
static_assert(sizeof(DemoPushConstants) == 96, "Push constants must stay <= 128 bytes for mobile Vulkan");

struct BspPushConstants {
    f32 view_proj[16];
    f32 params[4];
};
static_assert(sizeof(BspPushConstants) == 80, "BSP push constants must stay <= 128 bytes for mobile Vulkan");

struct SkyboxVertex {
    f32 pos[3];
    f32 uv[2];
};
static_assert(sizeof(SkyboxVertex) == 20, "SkyboxVertex must remain tightly packed");

struct SkyboxPushConstants {
    f32 view_proj_rot[16];
};
static_assert(sizeof(SkyboxPushConstants) == 64, "Skybox push constants must stay <= 128 bytes for mobile Vulkan");

struct SpritePushConstants {
    f32 view_proj[16];
};
static_assert(sizeof(SpritePushConstants) == 64, "Sprite push constants must stay <= 128 bytes for mobile Vulkan");

struct DemoGeometry {
    std::vector<DemoVertex> vertices;
    std::vector<u16> indices;
    u32 cube_index_offset = 0;
    u32 cube_index_count = 0;
    u32 floor_index_offset = 0;
    u32 floor_index_count = 0;
};

DemoGeometry build_demo_geometry() {
    DemoGeometry geo{};

    auto push_quad = [&](
        Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3,
        Vec3 n, Vec3 col, f32 uv_scale = 1.0f
    ) {
        const u16 base = static_cast<u16>(geo.vertices.size());
        geo.vertices.push_back({{p0.x, p0.y, p0.z}, {n.x, n.y, n.z}, {0.0f, 0.0f}, {col.x, col.y, col.z}});
        geo.vertices.push_back({{p1.x, p1.y, p1.z}, {n.x, n.y, n.z}, {uv_scale, 0.0f}, {col.x, col.y, col.z}});
        geo.vertices.push_back({{p2.x, p2.y, p2.z}, {n.x, n.y, n.z}, {uv_scale, uv_scale}, {col.x, col.y, col.z}});
        geo.vertices.push_back({{p3.x, p3.y, p3.z}, {n.x, n.y, n.z}, {0.0f, uv_scale}, {col.x, col.y, col.z}});
        geo.indices.push_back(base + 0);
        geo.indices.push_back(base + 1);
        geo.indices.push_back(base + 2);
        geo.indices.push_back(base + 0);
        geo.indices.push_back(base + 2);
        geo.indices.push_back(base + 3);
    };

    geo.cube_index_offset = 0;
    constexpr f32 h = 0.85f;
    const Vec3 amber{0.92f, 0.50f, 0.08f};
    push_quad({-h, -h,  h}, { h, -h,  h}, { h,  h,  h}, {-h,  h,  h}, { 0,  0,  1}, amber);
    push_quad({ h, -h, -h}, {-h, -h, -h}, {-h,  h, -h}, { h,  h, -h}, { 0,  0, -1}, amber);
    push_quad({ h, -h,  h}, { h, -h, -h}, { h,  h, -h}, { h,  h,  h}, { 1,  0,  0}, amber);
    push_quad({-h, -h, -h}, {-h, -h,  h}, {-h,  h,  h}, {-h,  h, -h}, {-1,  0,  0}, amber);
    push_quad({-h,  h,  h}, { h,  h,  h}, { h,  h, -h}, {-h,  h, -h}, { 0,  1,  0}, amber);
    push_quad({-h, -h, -h}, { h, -h, -h}, { h, -h,  h}, {-h, -h,  h}, { 0, -1,  0}, amber);
    geo.cube_index_count = static_cast<u32>(geo.indices.size());

    geo.floor_index_offset = geo.cube_index_count;
    constexpr f32 f = 7.5f;
    constexpr f32 fy = -1.25f;
    const Vec3 concrete{0.26f, 0.28f, 0.31f};
    push_quad({-f, fy,  f}, { f, fy,  f}, { f, fy, -f}, {-f, fy, -f}, {0, 1, 0}, concrete, 2.0f);
    geo.floor_index_count = static_cast<u32>(geo.indices.size()) - geo.floor_index_offset;

    return geo;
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
        , info_(std::move(info)) {}

    ~VulkanDevice() override {
        wait_idle();
        destroy_sprite_resources();
        destroy_studio_resources();
        destroy_skybox_resources();
        destroy_world_resources();
        destroy_swapchain_resources();
        destroy_render_resources();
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
        core::log_info("RHI/Vulkan", "Destroyed Vulkan device, world resources, swapchain, and instance cleanly.");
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
        if (!create_demo_geometry_buffers()) {
            return Error{"Failed to upload demo 3D geometry buffers to Vulkan"};
        }
        if (!create_demo_pipeline()) {
            return Error{"Failed to create Vulkan demo graphics pipeline"};
        }
        if (!create_world_pipeline_and_samplers()) {
            return Error{"Failed to create Vulkan BSP world graphics pipeline"};
        }
        if (!create_fallback_white_texture()) {
            return Error{"Failed to create Vulkan 1x1 fallback white texture"};
        }
        if (!create_skybox_geometry_buffers()) {
            return Error{"Failed to upload skybox cube geometry buffers to Vulkan"};
        }
        if (!create_skybox_pipeline()) {
            return Error{"Failed to create Vulkan skybox graphics pipeline"};
        }
        if (!create_sprite_pipelines()) {
            return Error{"Failed to create Vulkan sprite graphics pipelines"};
        }

        info_.has_swapchain = true;
        return true;
    }

    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}

    void resize(u32 width, u32 height) override {
        requested_width_ = width;
        requested_height_ = height;
        needs_recreate_ = true;
    }

    Result<bool> upload_world(const WorldUploadData& world) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
            return true; // Headless mode
        }
        if (world.vertices.empty() || world.indices.empty() || world.textures.empty()) {
            return Error{"World upload data is empty"};
        }

        wait_idle();
        destroy_world_resources();

        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(world.vertices.size() * sizeof(WorldVertexData));
        const VkDeviceSize ib_size = static_cast<VkDeviceSize>(world.indices.size() * sizeof(u32));

        if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, world_vb_, world_vb_mem_)) {
            destroy_world_resources();
            return Error{"Failed to allocate BSP world vertex buffer"};
        }
        void* mapped = nullptr;
        if (vkMapMemory(device_, world_vb_mem_, 0, vb_size, 0, &mapped) != VK_SUCCESS) {
            destroy_world_resources();
            return Error{"Failed to map BSP world vertex buffer"};
        }
        std::memcpy(mapped, world.vertices.data(), static_cast<std::size_t>(vb_size));
        vkUnmapMemory(device_, world_vb_mem_);

        if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, host_flags, world_ib_, world_ib_mem_)) {
            destroy_world_resources();
            return Error{"Failed to allocate BSP world index buffer"};
        }
        if (vkMapMemory(device_, world_ib_mem_, 0, ib_size, 0, &mapped) != VK_SUCCESS) {
            destroy_world_resources();
            return Error{"Failed to map BSP world index buffer"};
        }
        std::memcpy(mapped, world.indices.data(), static_cast<std::size_t>(ib_size));
        vkUnmapMemory(device_, world_ib_mem_);

        // Upload Lightmap Atlas
        if (!upload_rgba8_texture(world.lightmap_atlas, world_lightmap_)) {
            destroy_world_resources();
            return Error{"Failed to upload BSP lightmap atlas texture"};
        }

        // Upload Diffuse Textures
        world_textures_.reserve(world.textures.size());
        for (const auto& t : world.textures) {
            GpuTexture gpu_tex{};
            if (!upload_rgba8_texture(t, gpu_tex)) {
                destroy_world_resources();
                return Error{"Failed to upload BSP diffuse texture"};
            }
            world_textures_.push_back(gpu_tex);
        }

        // Allocate 1 Descriptor Set per unique diffuse texture
        const u32 tex_count = static_cast<u32>(world_textures_.size());
        VkDescriptorPoolSize pool_size{};
        pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        pool_size.descriptorCount = tex_count * 2u;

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
            VkDescriptorImageInfo diff_info{};
            diff_info.sampler = diffuse_sampler_;
            diff_info.imageView = world_textures_[i].view;
            diff_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkDescriptorImageInfo lm_info{};
            lm_info.sampler = lightmap_sampler_;
            lm_info.imageView = world_lightmap_.view;
            lm_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            std::array<VkWriteDescriptorSet, 2> writes{};
            writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[0].dstSet = world_desc_sets_[i];
            writes[0].dstBinding = 0;
            writes[0].descriptorCount = 1;
            writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[0].pImageInfo = &diff_info;

            writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[1].dstSet = world_desc_sets_[i];
            writes[1].dstBinding = 1;
            writes[1].descriptorCount = 1;
            writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[1].pImageInfo = &lm_info;

            vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0, nullptr);
        }

        world_batches_.assign(world.batches.begin(), world.batches.end());
        has_world_ = true;

        core::log_info(
            "RHI/Vulkan",
            "Uploaded GoldSrc BSP world: " + std::to_string(world.vertices.size()) + " verts, " +
                std::to_string(world.indices.size() / 3) + " tris, " +
                std::to_string(world_batches_.size()) + " texture batches, " +
                std::to_string(world.lightmap_atlas.width) + "x" + std::to_string(world.lightmap_atlas.height) + " lightmap atlas."
        );

        return true;
    }

    Result<bool> upload_skybox(const SkyboxUploadData& skybox) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
            return true; // Headless mode
        }

        for (const auto& face : skybox.faces) {
            if (face.width == 0 || face.height == 0 ||
                face.rgba8.size() < static_cast<std::size_t>(face.width) * face.height * 4u) {
                return Error{"Skybox face texture data is invalid or incomplete"};
            }
        }

        wait_idle();
        destroy_skybox_resources();

        for (std::size_t i = 0; i < skybox.faces.size(); ++i) {
            if (!upload_rgba8_texture(skybox.faces[i], skybox_textures_[i])) {
                destroy_skybox_resources();
                return Error{"Failed to upload skybox face texture"};
            }
        }

        VkDescriptorPoolSize pool_size{};
        pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        pool_size.descriptorCount = 6u;

        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = 6u;
        pool_ci.poolSizeCount = 1u;
        pool_ci.pPoolSizes = &pool_size;

        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &skybox_desc_pool_) != VK_SUCCESS) {
            destroy_skybox_resources();
            return Error{"Failed to create descriptor pool for skybox"};
        }

        const std::array<VkDescriptorSetLayout, 6> layouts = {
            single_tex_desc_layout_, single_tex_desc_layout_, single_tex_desc_layout_,
            single_tex_desc_layout_, single_tex_desc_layout_, single_tex_desc_layout_
        };
        VkDescriptorSetAllocateInfo alloc_info{};
        alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc_info.descriptorPool = skybox_desc_pool_;
        alloc_info.descriptorSetCount = 6u;
        alloc_info.pSetLayouts = layouts.data();

        if (vkAllocateDescriptorSets(device_, &alloc_info, skybox_desc_sets_.data()) != VK_SUCCESS) {
            destroy_skybox_resources();
            return Error{"Failed to allocate descriptor sets for skybox"};
        }

        for (std::size_t i = 0; i < 6u; ++i) {
            VkDescriptorImageInfo img_info{};
            img_info.sampler = lightmap_sampler_; // CLAMP_TO_EDGE for seamless skybox corners
            img_info.imageView = skybox_textures_[i].view;
            img_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = skybox_desc_sets_[i];
            write.dstBinding = 0;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = &img_info;

            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }

        has_skybox_ = true;
        core::log_info(
            "RHI/Vulkan",
            "Uploaded 6-sided TGA skybox (" + std::to_string(skybox.faces[0].width) + "x" +
                std::to_string(skybox.faces[0].height) + " per face)."
        );
        return true;
    }

    void clear_skybox() override {
        if (surface_ == VK_NULL_HANDLE || device_ == VK_NULL_HANDLE) {
            has_skybox_ = false;
            return;
        }
        wait_idle();
        destroy_skybox_resources();
    }

    Result<bool> upload_studio_models(const StudioUploadData& studio) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
            return true; // Headless mode
        }
        if (studio.initial_vertices.empty() || studio.indices.empty() || studio.batches.empty()) {
            clear_studio_models();
            return true;
        }
        if (studio.textures.empty()) {
            return Error{"Studio model upload data has no textures"};
        }

        wait_idle();
        destroy_studio_resources();

        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(studio.initial_vertices.size() * sizeof(WorldVertexData));
        const VkDeviceSize ib_size = static_cast<VkDeviceSize>(studio.indices.size() * sizeof(u32));

        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, studio_vb_[i], studio_vb_mem_[i])) {
                destroy_studio_resources();
                return Error{"Failed to allocate dynamic studio model vertex buffer"};
            }
            if (vkMapMemory(device_, studio_vb_mem_[i], 0, vb_size, 0, &studio_vb_mapped_[i]) != VK_SUCCESS) {
                destroy_studio_resources();
                return Error{"Failed to map dynamic studio model vertex buffer"};
            }
            std::memcpy(studio_vb_mapped_[i], studio.initial_vertices.data(), static_cast<std::size_t>(vb_size));
        }

        if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, host_flags, studio_ib_, studio_ib_mem_)) {
            destroy_studio_resources();
            return Error{"Failed to allocate studio model index buffer"};
        }
        void* mapped_ib = nullptr;
        if (vkMapMemory(device_, studio_ib_mem_, 0, ib_size, 0, &mapped_ib) != VK_SUCCESS) {
            destroy_studio_resources();
            return Error{"Failed to map studio model index buffer"};
        }
        std::memcpy(mapped_ib, studio.indices.data(), static_cast<std::size_t>(ib_size));
        vkUnmapMemory(device_, studio_ib_mem_);

        studio_textures_.reserve(studio.textures.size());
        for (const auto& t : studio.textures) {
            GpuTexture gpu_tex{};
            if (!upload_rgba8_texture(t, gpu_tex)) {
                destroy_studio_resources();
                return Error{"Failed to upload studio model skin texture"};
            }
            studio_textures_.push_back(gpu_tex);
        }

        const u32 tex_count = static_cast<u32>(studio_textures_.size());
        VkDescriptorPoolSize pool_size{};
        pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        pool_size.descriptorCount = tex_count * 2u;

        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = tex_count;
        pool_ci.poolSizeCount = 1u;
        pool_ci.pPoolSizes = &pool_size;

        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &studio_desc_pool_) != VK_SUCCESS) {
            destroy_studio_resources();
            return Error{"Failed to create descriptor pool for studio models"};
        }

        std::vector<VkDescriptorSetLayout> layouts(tex_count, world_desc_layout_);
        VkDescriptorSetAllocateInfo alloc_info{};
        alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc_info.descriptorPool = studio_desc_pool_;
        alloc_info.descriptorSetCount = tex_count;
        alloc_info.pSetLayouts = layouts.data();

        studio_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
        if (vkAllocateDescriptorSets(device_, &alloc_info, studio_desc_sets_.data()) != VK_SUCCESS) {
            destroy_studio_resources();
            return Error{"Failed to allocate descriptor sets for studio models"};
        }

        const VkImageView lm_fallback_view =
            (fallback_white_tex_.view != VK_NULL_HANDLE) ? fallback_white_tex_.view : world_lightmap_.view;
        if (lm_fallback_view == VK_NULL_HANDLE) {
            destroy_studio_resources();
            return Error{"Missing fallback lightmap texture for studio model descriptors"};
        }

        for (u32 i = 0; i < tex_count; ++i) {
            VkDescriptorImageInfo diff_info{};
            diff_info.sampler = diffuse_sampler_;
            diff_info.imageView = studio_textures_[i].view;
            diff_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkDescriptorImageInfo lm_info{};
            lm_info.sampler = lightmap_sampler_;
            lm_info.imageView = lm_fallback_view;
            lm_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            std::array<VkWriteDescriptorSet, 2> writes{};
            writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[0].dstSet = studio_desc_sets_[i];
            writes[0].dstBinding = 0;
            writes[0].descriptorCount = 1;
            writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[0].pImageInfo = &diff_info;

            writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[1].dstSet = studio_desc_sets_[i];
            writes[1].dstBinding = 1;
            writes[1].descriptorCount = 1;
            writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[1].pImageInfo = &lm_info;

            vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()), writes.data(), 0, nullptr);
        }

        studio_batches_.assign(studio.batches.begin(), studio.batches.end());
        studio_vertex_count_ = studio.initial_vertices.size();
        has_studio_ = true;

        core::log_info(
            "RHI/Vulkan",
            "Uploaded animated MDL studio models: " + std::to_string(studio_vertex_count_) + " verts, " +
                std::to_string(studio.indices.size() / 3u) + " tris, " +
                std::to_string(studio_batches_.size()) + " batches, " +
                std::to_string(studio_textures_.size()) + " skins."
        );
        return true;
    }

    void clear_studio_models() override {
        if (surface_ == VK_NULL_HANDLE || device_ == VK_NULL_HANDLE) {
            has_studio_ = false;
            studio_vertex_count_ = 0;
            studio_batches_.clear();
            return;
        }
        wait_idle();
        destroy_studio_resources();
    }

    Result<bool> upload_sprite_textures(const SpriteTextureUploadData& sprites) override {
        if (surface_ == VK_NULL_HANDLE || command_pool_ == VK_NULL_HANDLE) {
            return true; // Headless mode
        }
        if (sprites.textures.empty()) {
            clear_sprite_textures();
            return true;
        }

        wait_idle();
        destroy_sprite_resources();

        sprite_textures_.reserve(sprites.textures.size());
        for (const auto& t : sprites.textures) {
            GpuTexture gpu_tex{};
            if (!upload_rgba8_texture(t, gpu_tex)) {
                destroy_sprite_resources();
                return Error{"Failed to upload SPR v2 sprite texture"};
            }
            sprite_textures_.push_back(gpu_tex);
        }

        const u32 tex_count = static_cast<u32>(sprite_textures_.size());
        VkDescriptorPoolSize pool_size{};
        pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        pool_size.descriptorCount = tex_count;

        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = tex_count;
        pool_ci.poolSizeCount = 1u;
        pool_ci.pPoolSizes = &pool_size;

        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &sprite_desc_pool_) != VK_SUCCESS) {
            destroy_sprite_resources();
            return Error{"Failed to create descriptor pool for sprites"};
        }

        std::vector<VkDescriptorSetLayout> layouts(tex_count, single_tex_desc_layout_);
        VkDescriptorSetAllocateInfo alloc_info{};
        alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc_info.descriptorPool = sprite_desc_pool_;
        alloc_info.descriptorSetCount = tex_count;
        alloc_info.pSetLayouts = layouts.data();

        sprite_desc_sets_.resize(tex_count, VK_NULL_HANDLE);
        if (vkAllocateDescriptorSets(device_, &alloc_info, sprite_desc_sets_.data()) != VK_SUCCESS) {
            destroy_sprite_resources();
            return Error{"Failed to allocate descriptor sets for sprites"};
        }

        for (u32 i = 0; i < tex_count; ++i) {
            VkDescriptorImageInfo img_info{};
            img_info.sampler = lightmap_sampler_; // CLAMP_TO_EDGE prevents sprite edge bleeding
            img_info.imageView = sprite_textures_[i].view;
            img_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = sprite_desc_sets_[i];
            write.dstBinding = 0;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = &img_info;

            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }

        has_sprites_ = true;
        core::log_info(
            "RHI/Vulkan",
            "Uploaded " + std::to_string(tex_count) + " SPR v2 sprite texture(s)."
        );
        return true;
    }

    void clear_sprite_textures() override {
        if (surface_ == VK_NULL_HANDLE || device_ == VK_NULL_HANDLE) {
            has_sprites_ = false;
            return;
        }
        wait_idle();
        destroy_sprite_resources();
    }

    bool render_demo_frame(const FrameInput& input) override {
        if (surface_ == VK_NULL_HANDLE) {
            return true;
        }
        if (requested_width_ == 0 || requested_height_ == 0) {
            return true; // Window minimized
        }

        if (needs_recreate_ || swapchain_ == VK_NULL_HANDLE) {
            if (!recreate_swapchain()) {
                return false;
            }
        }
        if (swapchain_ == VK_NULL_HANDLE) {
            return true;
        }

        FrameSync& frame = frames_[current_frame_];
        vkWaitForFences(device_, 1, &frame.in_flight, VK_TRUE, std::numeric_limits<u64>::max());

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
            recreate_swapchain();
            return true;
        }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
            return false;
        }

        // Safe to update per-frame-in-flight dynamic VBs after sync.in_flight fence signaled.
        if (has_studio_ &&
            !input.studio_vertices.empty() &&
            input.studio_vertices.size() == studio_vertex_count_ &&
            studio_vb_mapped_[current_frame_] != nullptr) {
            std::memcpy(
                studio_vb_mapped_[current_frame_],
                input.studio_vertices.data(),
                input.studio_vertices.size() * sizeof(WorldVertexData)
            );
        }

        sprite_vb_count_[current_frame_] = 0;
        if (has_sprites_ && !input.sprite_vertices.empty() && !input.sprite_batches.empty()) {
            if (ensure_sprite_vb_capacity(current_frame_, input.sprite_vertices.size())) {
                std::memcpy(
                    sprite_vb_mapped_[current_frame_],
                    input.sprite_vertices.data(),
                    input.sprite_vertices.size() * sizeof(SpriteVertexData)
                );
                sprite_vb_count_[current_frame_] = static_cast<u32>(input.sprite_vertices.size());
            }
        }

        vkResetFences(device_, 1, &frame.in_flight);
        vkResetCommandBuffer(frame.cmd_buffer, 0);
        record_frame_commands(frame.cmd_buffer, image_index, input);

        const VkSemaphore render_finished_sem = swapchain_render_finished_[image_index];

        const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &frame.image_available;
        submit.pWaitDstStageMask = &wait_stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &frame.cmd_buffer;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &render_finished_sem;

        if (vkQueueSubmit(graphics_queue_, 1, &submit, frame.in_flight) != VK_SUCCESS) {
            return false;
        }

        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &render_finished_sem;
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &image_index;

        const VkResult pres = vkQueuePresentKHR(present_queue_, &present);
        if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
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

        VkSemaphoreCreateInfo sem_ci{};
        sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

        VkFenceCreateInfo fence_ci{};
        fence_ci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence_ci.flags = VK_FENCE_CREATE_SIGNALED_BIT;

        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            frames_[i].cmd_buffer = cmds[i];
            if (vkCreateSemaphore(device_, &sem_ci, nullptr, &frames_[i].image_available) != VK_SUCCESS ||
                vkCreateFence(device_, &fence_ci, nullptr, &frames_[i].in_flight) != VK_SUCCESS) {
                return false;
            }
        }
        return true;
    }

    bool create_buffer(
        VkDeviceSize size,
        VkBufferUsageFlags usage,
        VkMemoryPropertyFlags props,
        VkBuffer& out_buf,
        VkDeviceMemory& out_mem
    ) {
        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ci.size = size;
        ci.usage = usage;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device_, &ci, nullptr, &out_buf) != VK_SUCCESS) {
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

        VkMemoryAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = mem_type;
        if (vkAllocateMemory(device_, &alloc, nullptr, &out_mem) != VK_SUCCESS) {
            vkDestroyBuffer(device_, out_buf, nullptr);
            out_buf = VK_NULL_HANDLE;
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

    bool ensure_sprite_vb_capacity(u32 frame_idx, std::size_t required_verts) {
        if (required_verts <= sprite_vb_capacity_[frame_idx] &&
            sprite_vb_[frame_idx] != VK_NULL_HANDLE &&
            sprite_vb_mapped_[frame_idx] != nullptr) {
            return true;
        }

        const std::size_t old_cap = sprite_vb_capacity_[frame_idx];
        if (sprite_vb_mapped_[frame_idx] != nullptr && sprite_vb_mem_[frame_idx] != VK_NULL_HANDLE) {
            vkUnmapMemory(device_, sprite_vb_mem_[frame_idx]);
            sprite_vb_mapped_[frame_idx] = nullptr;
        }
        if (sprite_vb_[frame_idx] != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, sprite_vb_[frame_idx], nullptr);
            sprite_vb_[frame_idx] = VK_NULL_HANDLE;
        }
        if (sprite_vb_mem_[frame_idx] != VK_NULL_HANDLE) {
            vkFreeMemory(device_, sprite_vb_mem_[frame_idx], nullptr);
            sprite_vb_mem_[frame_idx] = VK_NULL_HANDLE;
        }
        sprite_vb_capacity_[frame_idx] = 0;

        const std::size_t new_cap = std::max<std::size_t>(
            required_verts,
            std::max<std::size_t>(256u, old_cap * 2u)
        );
        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(new_cap * sizeof(SpriteVertexData));
        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

        if (!create_buffer(
                vb_size,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                host_flags,
                sprite_vb_[frame_idx],
                sprite_vb_mem_[frame_idx])) {
            return false;
        }
        if (vkMapMemory(device_, sprite_vb_mem_[frame_idx], 0, vb_size, 0, &sprite_vb_mapped_[frame_idx]) != VK_SUCCESS) {
            vkDestroyBuffer(device_, sprite_vb_[frame_idx], nullptr);
            vkFreeMemory(device_, sprite_vb_mem_[frame_idx], nullptr);
            sprite_vb_[frame_idx] = VK_NULL_HANDLE;
            sprite_vb_mem_[frame_idx] = VK_NULL_HANDLE;
            sprite_vb_mapped_[frame_idx] = nullptr;
            return false;
        }

        sprite_vb_capacity_[frame_idx] = new_cap;
        return true;
    }

    bool upload_rgba8_texture(const WorldTextureData& src, GpuTexture& out_tex) {
        if (src.width == 0 || src.height == 0 ||
            src.rgba8.size() < static_cast<std::size_t>(src.width) * src.height * 4u) {
            return false;
        }

        const VkDeviceSize byte_size = static_cast<VkDeviceSize>(src.width) * src.height * 4u;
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
                VkMemoryAllocateInfo alloc{};
                alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                alloc.allocationSize = req.size;
                alloc.memoryTypeIndex = mem_type;
                ok = vkAllocateMemory(device_, &alloc, nullptr, &out_tex.memory) == VK_SUCCESS &&
                     vkBindImageMemory(device_, out_tex.image, out_tex.memory, 0) == VK_SUCCESS;
            }
        }

        if (ok) {
            VkCommandBufferAllocateInfo cmd_ai{};
            cmd_ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cmd_ai.commandPool = command_pool_;
            cmd_ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cmd_ai.commandBufferCount = 1;

            VkCommandBuffer cmd = VK_NULL_HANDLE;
            ok = vkAllocateCommandBuffers(device_, &cmd_ai, &cmd) == VK_SUCCESS;
            if (ok) {
                VkCommandBufferBeginInfo bi{};
                bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkBeginCommandBuffer(cmd, &bi);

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
                    cmd,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &to_dst
                );

                VkBufferImageCopy region{};
                region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                region.imageExtent = {src.width, src.height, 1};
                vkCmdCopyBufferToImage(
                    cmd, staging_buf, out_tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region
                );

                VkImageMemoryBarrier to_read = to_dst;
                to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

                vkCmdPipelineBarrier(
                    cmd,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &to_read
                );

                vkEndCommandBuffer(cmd);

                VkSubmitInfo submit{};
                submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &cmd;
                ok = vkQueueSubmit(graphics_queue_, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
                vkQueueWaitIdle(graphics_queue_);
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

    bool create_fallback_white_texture() {
        static constexpr std::array<u8, 4> kWhitePixel = {255u, 255u, 255u, 255u};
        WorldTextureData white{};
        white.width = 1;
        white.height = 1;
        white.rgba8 = kWhitePixel;
        return upload_rgba8_texture(white, fallback_white_tex_);
    }

    bool create_skybox_geometry_buffers() {
        // Exact GoldSrc Z-up to Vulkan Y-up skybox cube mapping (top-left TGA UV (0,0)):
        // Order: 0=rt, 1=bk, 2=lf, 3=ft, 4=up, 5=dn.
        static constexpr std::array<SkyboxVertex, 24> kSkyboxVertices = {{
            // Face 0 (rt)
            {{ 1.0f,  1.0f, -1.0f}, {0.0f, 0.0f}},
            {{ 1.0f,  1.0f,  1.0f}, {1.0f, 0.0f}},
            {{ 1.0f, -1.0f,  1.0f}, {1.0f, 1.0f}},
            {{ 1.0f, -1.0f, -1.0f}, {0.0f, 1.0f}},
            // Face 1 (bk)
            {{-1.0f,  1.0f, -1.0f}, {0.0f, 0.0f}},
            {{ 1.0f,  1.0f, -1.0f}, {1.0f, 0.0f}},
            {{ 1.0f, -1.0f, -1.0f}, {1.0f, 1.0f}},
            {{-1.0f, -1.0f, -1.0f}, {0.0f, 1.0f}},
            // Face 2 (lf)
            {{-1.0f,  1.0f,  1.0f}, {0.0f, 0.0f}},
            {{-1.0f,  1.0f, -1.0f}, {1.0f, 0.0f}},
            {{-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f}},
            {{-1.0f, -1.0f,  1.0f}, {0.0f, 1.0f}},
            // Face 3 (ft)
            {{ 1.0f,  1.0f,  1.0f}, {0.0f, 0.0f}},
            {{-1.0f,  1.0f,  1.0f}, {1.0f, 0.0f}},
            {{-1.0f, -1.0f,  1.0f}, {1.0f, 1.0f}},
            {{ 1.0f, -1.0f,  1.0f}, {0.0f, 1.0f}},
            // Face 4 (up)
            {{-1.0f,  1.0f, -1.0f}, {0.0f, 0.0f}},
            {{-1.0f,  1.0f,  1.0f}, {1.0f, 0.0f}},
            {{ 1.0f,  1.0f,  1.0f}, {1.0f, 1.0f}},
            {{ 1.0f,  1.0f, -1.0f}, {0.0f, 1.0f}},
            // Face 5 (dn)
            {{ 1.0f, -1.0f, -1.0f}, {0.0f, 0.0f}},
            {{ 1.0f, -1.0f,  1.0f}, {1.0f, 0.0f}},
            {{-1.0f, -1.0f,  1.0f}, {1.0f, 1.0f}},
            {{-1.0f, -1.0f, -1.0f}, {0.0f, 1.0f}}
        }};

        std::array<u16, 36> indices{};
        for (u16 f = 0; f < 6u; ++f) {
            const u16 base = static_cast<u16>(f * 4u);
            const std::size_t ofs = static_cast<std::size_t>(f) * 6u;
            indices[ofs + 0] = static_cast<u16>(base + 0u);
            indices[ofs + 1] = static_cast<u16>(base + 1u);
            indices[ofs + 2] = static_cast<u16>(base + 2u);
            indices[ofs + 3] = static_cast<u16>(base + 0u);
            indices[ofs + 4] = static_cast<u16>(base + 2u);
            indices[ofs + 5] = static_cast<u16>(base + 3u);
        }

        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(kSkyboxVertices.size() * sizeof(SkyboxVertex));
        const VkDeviceSize ib_size = static_cast<VkDeviceSize>(indices.size() * sizeof(u16));
        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

        if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, skybox_vb_, skybox_vb_mem_)) {
            return false;
        }
        void* mapped = nullptr;
        if (vkMapMemory(device_, skybox_vb_mem_, 0, vb_size, 0, &mapped) != VK_SUCCESS) {
            return false;
        }
        std::memcpy(mapped, kSkyboxVertices.data(), static_cast<std::size_t>(vb_size));
        vkUnmapMemory(device_, skybox_vb_mem_);

        if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, host_flags, skybox_ib_, skybox_ib_mem_)) {
            return false;
        }
        if (vkMapMemory(device_, skybox_ib_mem_, 0, ib_size, 0, &mapped) != VK_SUCCESS) {
            return false;
        }
        std::memcpy(mapped, indices.data(), static_cast<std::size_t>(ib_size));
        vkUnmapMemory(device_, skybox_ib_mem_);

        return true;
    }

    bool create_demo_geometry_buffers() {
        const DemoGeometry geo = build_demo_geometry();
        cube_index_offset_ = geo.cube_index_offset;
        cube_index_count_ = geo.cube_index_count;
        floor_index_offset_ = geo.floor_index_offset;
        floor_index_count_ = geo.floor_index_count;

        const VkDeviceSize vb_size = static_cast<VkDeviceSize>(geo.vertices.size() * sizeof(DemoVertex));
        const VkDeviceSize ib_size = static_cast<VkDeviceSize>(geo.indices.size() * sizeof(u16));
        const VkMemoryPropertyFlags host_flags =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

        if (!create_buffer(vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_flags, vertex_buffer_, vertex_memory_)) {
            return false;
        }
        void* mapped = nullptr;
        if (vkMapMemory(device_, vertex_memory_, 0, vb_size, 0, &mapped) != VK_SUCCESS) {
            return false;
        }
        std::memcpy(mapped, geo.vertices.data(), static_cast<std::size_t>(vb_size));
        vkUnmapMemory(device_, vertex_memory_);

        if (!create_buffer(ib_size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, host_flags, index_buffer_, index_memory_)) {
            return false;
        }
        if (vkMapMemory(device_, index_memory_, 0, ib_size, 0, &mapped) != VK_SUCCESS) {
            return false;
        }
        std::memcpy(mapped, geo.indices.data(), static_cast<std::size_t>(ib_size));
        vkUnmapMemory(device_, index_memory_);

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
        depth_att.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE; // Mobile tile-GPU friendly!
        depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        depth_att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference color_ref{};
        color_ref.attachment = 0;
        color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        VkAttachmentReference depth_ref{};
        depth_ref.attachment = 1;
        depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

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
        img_ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (vkCreateImage(device_, &img_ci, nullptr, &depth_image_) != VK_SUCCESS) {
            return false;
        }

        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device_, depth_image_, &req);

        const u32 mem_type = find_memory_type(
            physical_device_,
            req.memoryTypeBits,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        );
        if (mem_type == std::numeric_limits<u32>::max()) {
            return false;
        }

        VkMemoryAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = mem_type;
        if (vkAllocateMemory(device_, &alloc, nullptr, &depth_memory_) != VK_SUCCESS) {
            return false;
        }
        if (vkBindImageMemory(device_, depth_image_, depth_memory_, 0) != VK_SUCCESS) {
            return false;
        }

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
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device_, surface_, &caps) != VK_SUCCESS) {
            return false;
        }

        u32 fmt_count = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &fmt_count, nullptr);
        if (fmt_count == 0) {
            return false;
        }
        std::vector<VkSurfaceFormatKHR> formats(fmt_count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &fmt_count, formats.data());

        const VkSurfaceFormatKHR surface_fmt = choose_surface_format(formats);
        swapchain_format_ = surface_fmt.format;

        // Create the render pass as soon as formats are known so pipelines can build even if the initial
        // surface extent is 0x0 (e.g. window launched minimized).
        if (render_pass_ == VK_NULL_HANDLE && !create_render_pass()) {
            return false;
        }

        if (caps.currentExtent.width != std::numeric_limits<u32>::max()) {
            swapchain_extent_ = caps.currentExtent;
        } else {
            swapchain_extent_.width = std::clamp(requested_width_, caps.minImageExtent.width, caps.maxImageExtent.width);
            swapchain_extent_.height = std::clamp(requested_height_, caps.minImageExtent.height, caps.maxImageExtent.height);
        }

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

        sc_ci.preTransform = caps.currentTransform;
        sc_ci.compositeAlpha = choose_composite_alpha(caps.supportedCompositeAlpha);
        sc_ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        sc_ci.clipped = VK_TRUE;

        if (vkCreateSwapchainKHR(device_, &sc_ci, nullptr, &swapchain_) != VK_SUCCESS) {
            return false;
        }

        u32 actual_count = 0;
        vkGetSwapchainImagesKHR(device_, swapchain_, &actual_count, nullptr);
        std::vector<VkImage> images(actual_count);
        vkGetSwapchainImagesKHR(device_, swapchain_, &actual_count, images.data());

        swapchain_image_views_.resize(actual_count, VK_NULL_HANDLE);
        for (u32 i = 0; i < actual_count; ++i) {
            VkImageViewCreateInfo view_ci{};
            view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view_ci.image = images[i];
            view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view_ci.format = swapchain_format_;
            view_ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (vkCreateImageView(device_, &view_ci, nullptr, &swapchain_image_views_[i]) != VK_SUCCESS) {
                return false;
            }
        }

        if (render_pass_ == VK_NULL_HANDLE && !create_render_pass()) {
            return false;
        }
        if (!create_depth_resources()) {
            return false;
        }

        framebuffers_.resize(actual_count, VK_NULL_HANDLE);
        swapchain_render_finished_.resize(actual_count, VK_NULL_HANDLE);
        VkSemaphoreCreateInfo sem_ci{};
        sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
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
            if (vkCreateFramebuffer(device_, &fb_ci, nullptr, &framebuffers_[i]) != VK_SUCCESS ||
                vkCreateSemaphore(device_, &sem_ci, nullptr, &swapchain_render_finished_[i]) != VK_SUCCESS) {
                return false;
            }
        }

        needs_recreate_ = false;
        return true;
    }

    bool create_demo_pipeline() {
#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
        VkShaderModuleCreateInfo vs_ci{};
        vs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        vs_ci.codeSize = shaders::kDemoSceneVertSpv.size() * sizeof(u32);
        vs_ci.pCode = shaders::kDemoSceneVertSpv.data();

        VkShaderModuleCreateInfo fs_ci{};
        fs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        fs_ci.codeSize = shaders::kDemoSceneFragSpv.size() * sizeof(u32);
        fs_ci.pCode = shaders::kDemoSceneFragSpv.data();

        VkShaderModule vs_mod = VK_NULL_HANDLE;
        VkShaderModule fs_mod = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device_, &vs_ci, nullptr, &vs_mod) != VK_SUCCESS ||
            vkCreateShaderModule(device_, &fs_ci, nullptr, &fs_mod) != VK_SUCCESS) {
            if (vs_mod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, vs_mod, nullptr);
            if (fs_mod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, fs_mod, nullptr);
            return false;
        }

        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_mod, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_mod, "main", nullptr};

        VkVertexInputBindingDescription binding{0, sizeof(DemoVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        std::array<VkVertexInputAttributeDescription, 4> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(DemoVertex, pos))};
        attrs[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(DemoVertex, normal))};
        attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT,    static_cast<u32>(offsetof(DemoVertex, uv))};
        attrs[3] = {3, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(DemoVertex, color))};

        VkPipelineVertexInputStateCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &binding;
        vi.vertexAttributeDescriptionCount = static_cast<u32>(attrs.size());
        vi.pVertexAttributeDescriptions = attrs.data();

        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo vp{};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = 1;
        vp.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_BACK_BIT;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS;

        VkPipelineColorBlendAttachmentState cb_att{};
        cb_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 1;
        cb.pAttachments = &cb_att;

        const std::array<VkDynamicState, 2> dyn_states = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount = static_cast<u32>(dyn_states.size());
        dyn.pDynamicStates = dyn_states.data();

        VkPushConstantRange pc_range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DemoPushConstants)};
        VkPipelineLayoutCreateInfo layout_ci{};
        layout_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layout_ci.pushConstantRangeCount = 1;
        layout_ci.pPushConstantRanges = &pc_range;

        bool ok = vkCreatePipelineLayout(device_, &layout_ci, nullptr, &pipeline_layout_) == VK_SUCCESS;
        if (ok) {
            VkGraphicsPipelineCreateInfo gp_ci{};
            gp_ci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            gp_ci.stageCount = static_cast<u32>(stages.size());
            gp_ci.pStages = stages.data();
            gp_ci.pVertexInputState = &vi;
            gp_ci.pInputAssemblyState = &ia;
            gp_ci.pViewportState = &vp;
            gp_ci.pRasterizationState = &rs;
            gp_ci.pMultisampleState = &ms;
            gp_ci.pDepthStencilState = &ds;
            gp_ci.pColorBlendState = &cb;
            gp_ci.pDynamicState = &dyn;
            gp_ci.layout = pipeline_layout_;
            gp_ci.renderPass = render_pass_;
            gp_ci.subpass = 0;

            ok = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp_ci, nullptr, &pipeline_) == VK_SUCCESS;
        }

        vkDestroyShaderModule(device_, vs_mod, nullptr);
        vkDestroyShaderModule(device_, fs_mod, nullptr);
        return ok;
#else
        return true;
#endif
    }

    bool create_world_pipeline_and_samplers() {
        VkSamplerCreateInfo diff_samp{};
        diff_samp.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        diff_samp.magFilter = VK_FILTER_LINEAR;
        diff_samp.minFilter = VK_FILTER_LINEAR;
        diff_samp.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        diff_samp.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        diff_samp.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        if (vkCreateSampler(device_, &diff_samp, nullptr, &diffuse_sampler_) != VK_SUCCESS) {
            return false;
        }

        VkSamplerCreateInfo lm_samp = diff_samp;
        lm_samp.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        lm_samp.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        lm_samp.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(device_, &lm_samp, nullptr, &lightmap_sampler_) != VK_SUCCESS) {
            return false;
        }

        std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
        bindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        bindings[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};

        VkDescriptorSetLayoutCreateInfo dsl_ci{};
        dsl_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dsl_ci.bindingCount = static_cast<u32>(bindings.size());
        dsl_ci.pBindings = bindings.data();
        if (vkCreateDescriptorSetLayout(device_, &dsl_ci, nullptr, &world_desc_layout_) != VK_SUCCESS) {
            return false;
        }

        // Single-texture descriptor layout shared by skybox and sprite pipelines (set 0, binding 0).
        VkDescriptorSetLayoutBinding single_binding{
            0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr
        };
        VkDescriptorSetLayoutCreateInfo single_dsl_ci{};
        single_dsl_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        single_dsl_ci.bindingCount = 1;
        single_dsl_ci.pBindings = &single_binding;
        if (vkCreateDescriptorSetLayout(device_, &single_dsl_ci, nullptr, &single_tex_desc_layout_) != VK_SUCCESS) {
            return false;
        }

#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
        VkShaderModuleCreateInfo vs_ci{};
        vs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        vs_ci.codeSize = shaders::kBspWorldVertSpv.size() * sizeof(u32);
        vs_ci.pCode = shaders::kBspWorldVertSpv.data();

        VkShaderModuleCreateInfo fs_ci{};
        fs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        fs_ci.codeSize = shaders::kBspWorldFragSpv.size() * sizeof(u32);
        fs_ci.pCode = shaders::kBspWorldFragSpv.data();

        VkShaderModule vs_mod = VK_NULL_HANDLE;
        VkShaderModule fs_mod = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device_, &vs_ci, nullptr, &vs_mod) != VK_SUCCESS ||
            vkCreateShaderModule(device_, &fs_ci, nullptr, &fs_mod) != VK_SUCCESS) {
            if (vs_mod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, vs_mod, nullptr);
            if (fs_mod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, fs_mod, nullptr);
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

        VkPipelineVertexInputStateCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &binding;
        vi.vertexAttributeDescriptionCount = static_cast<u32>(attrs.size());
        vi.pVertexAttributeDescriptions = attrs.data();

        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo vp{};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = 1;
        vp.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_BACK_BIT;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS;

        VkPipelineColorBlendAttachmentState cb_att{};
        cb_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 1;
        cb.pAttachments = &cb_att;

        const std::array<VkDynamicState, 2> dyn_states = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount = static_cast<u32>(dyn_states.size());
        dyn.pDynamicStates = dyn_states.data();

        VkPushConstantRange pc_range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(BspPushConstants)};
        VkPipelineLayoutCreateInfo layout_ci{};
        layout_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layout_ci.setLayoutCount = 1;
        layout_ci.pSetLayouts = &world_desc_layout_;
        layout_ci.pushConstantRangeCount = 1;
        layout_ci.pPushConstantRanges = &pc_range;

        bool ok = vkCreatePipelineLayout(device_, &layout_ci, nullptr, &world_pipeline_layout_) == VK_SUCCESS;
        if (ok) {
            VkGraphicsPipelineCreateInfo gp_ci{};
            gp_ci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            gp_ci.stageCount = static_cast<u32>(stages.size());
            gp_ci.pStages = stages.data();
            gp_ci.pVertexInputState = &vi;
            gp_ci.pInputAssemblyState = &ia;
            gp_ci.pViewportState = &vp;
            gp_ci.pRasterizationState = &rs;
            gp_ci.pMultisampleState = &ms;
            gp_ci.pDepthStencilState = &ds;
            gp_ci.pColorBlendState = &cb;
            gp_ci.pDynamicState = &dyn;
            gp_ci.layout = world_pipeline_layout_;
            gp_ci.renderPass = render_pass_;
            gp_ci.subpass = 0;

            ok = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp_ci, nullptr, &world_pipeline_) == VK_SUCCESS;
        }

        vkDestroyShaderModule(device_, vs_mod, nullptr);
        vkDestroyShaderModule(device_, fs_mod, nullptr);
        return ok;
#else
        return true;
#endif
    }

    bool create_skybox_pipeline() {
#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
        VkShaderModuleCreateInfo vs_ci{};
        vs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        vs_ci.codeSize = shaders::kSkyboxVertSpv.size() * sizeof(u32);
        vs_ci.pCode = shaders::kSkyboxVertSpv.data();

        VkShaderModuleCreateInfo fs_ci{};
        fs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        fs_ci.codeSize = shaders::kSkyboxFragSpv.size() * sizeof(u32);
        fs_ci.pCode = shaders::kSkyboxFragSpv.data();

        VkShaderModule vs_mod = VK_NULL_HANDLE;
        VkShaderModule fs_mod = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device_, &vs_ci, nullptr, &vs_mod) != VK_SUCCESS ||
            vkCreateShaderModule(device_, &fs_ci, nullptr, &fs_mod) != VK_SUCCESS) {
            if (vs_mod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, vs_mod, nullptr);
            if (fs_mod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, fs_mod, nullptr);
            return false;
        }

        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_mod, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_mod, "main", nullptr};

        VkVertexInputBindingDescription binding{0, sizeof(SkyboxVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        std::array<VkVertexInputAttributeDescription, 2> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(SkyboxVertex, pos))};
        attrs[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT,    static_cast<u32>(offsetof(SkyboxVertex, uv))};

        VkPipelineVertexInputStateCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &binding;
        vi.vertexAttributeDescriptionCount = static_cast<u32>(attrs.size());
        vi.pVertexAttributeDescriptions = attrs.data();

        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo vp{};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = 1;
        vp.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_FALSE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

        VkPipelineColorBlendAttachmentState cb_att{};
        cb_att.blendEnable = VK_FALSE;
        cb_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 1;
        cb.pAttachments = &cb_att;

        const std::array<VkDynamicState, 2> dyn_states = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount = static_cast<u32>(dyn_states.size());
        dyn.pDynamicStates = dyn_states.data();

        VkPushConstantRange pc_range{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SkyboxPushConstants)};
        VkPipelineLayoutCreateInfo layout_ci{};
        layout_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layout_ci.setLayoutCount = 1;
        layout_ci.pSetLayouts = &single_tex_desc_layout_;
        layout_ci.pushConstantRangeCount = 1;
        layout_ci.pPushConstantRanges = &pc_range;

        bool ok = vkCreatePipelineLayout(device_, &layout_ci, nullptr, &skybox_pipeline_layout_) == VK_SUCCESS;
        if (ok) {
            VkGraphicsPipelineCreateInfo gp_ci{};
            gp_ci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            gp_ci.stageCount = static_cast<u32>(stages.size());
            gp_ci.pStages = stages.data();
            gp_ci.pVertexInputState = &vi;
            gp_ci.pInputAssemblyState = &ia;
            gp_ci.pViewportState = &vp;
            gp_ci.pRasterizationState = &rs;
            gp_ci.pMultisampleState = &ms;
            gp_ci.pDepthStencilState = &ds;
            gp_ci.pColorBlendState = &cb;
            gp_ci.pDynamicState = &dyn;
            gp_ci.layout = skybox_pipeline_layout_;
            gp_ci.renderPass = render_pass_;
            gp_ci.subpass = 0;

            ok = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp_ci, nullptr, &skybox_pipeline_) == VK_SUCCESS;
        }

        vkDestroyShaderModule(device_, vs_mod, nullptr);
        vkDestroyShaderModule(device_, fs_mod, nullptr);
        return ok;
#else
        return true;
#endif
    }

    bool create_sprite_pipelines() {
#if defined(GSR_HAS_SHADERS) && GSR_HAS_SHADERS
        VkShaderModuleCreateInfo vs_ci{};
        vs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        vs_ci.codeSize = shaders::kSpriteVertSpv.size() * sizeof(u32);
        vs_ci.pCode = shaders::kSpriteVertSpv.data();

        VkShaderModuleCreateInfo fs_ci{};
        fs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        fs_ci.codeSize = shaders::kSpriteFragSpv.size() * sizeof(u32);
        fs_ci.pCode = shaders::kSpriteFragSpv.data();

        VkShaderModule vs_mod = VK_NULL_HANDLE;
        VkShaderModule fs_mod = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device_, &vs_ci, nullptr, &vs_mod) != VK_SUCCESS ||
            vkCreateShaderModule(device_, &fs_ci, nullptr, &fs_mod) != VK_SUCCESS) {
            if (vs_mod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, vs_mod, nullptr);
            if (fs_mod != VK_NULL_HANDLE) vkDestroyShaderModule(device_, fs_mod, nullptr);
            return false;
        }

        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_mod, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_mod, "main", nullptr};

        VkVertexInputBindingDescription binding{0, sizeof(SpriteVertexData), VK_VERTEX_INPUT_RATE_VERTEX};
        std::array<VkVertexInputAttributeDescription, 3> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT,    static_cast<u32>(offsetof(SpriteVertexData, pos))};
        attrs[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT,       static_cast<u32>(offsetof(SpriteVertexData, uv))};
        attrs[2] = {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<u32>(offsetof(SpriteVertexData, color))};

        VkPipelineVertexInputStateCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &binding;
        vi.vertexAttributeDescriptionCount = static_cast<u32>(attrs.size());
        vi.pVertexAttributeDescriptions = attrs.data();

        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo vp{};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = 1;
        vp.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_FALSE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS;

        const std::array<VkDynamicState, 2> dyn_states = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount = static_cast<u32>(dyn_states.size());
        dyn.pDynamicStates = dyn_states.data();

        VkPushConstantRange pc_range{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SpritePushConstants)};
        VkPipelineLayoutCreateInfo layout_ci{};
        layout_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layout_ci.setLayoutCount = 1;
        layout_ci.pSetLayouts = &single_tex_desc_layout_;
        layout_ci.pushConstantRangeCount = 1;
        layout_ci.pPushConstantRanges = &pc_range;

        bool ok = vkCreatePipelineLayout(device_, &layout_ci, nullptr, &sprite_pipeline_layout_) == VK_SUCCESS;
        if (ok) {
            VkPipelineColorBlendAttachmentState alpha_att{};
            alpha_att.blendEnable = VK_TRUE;
            alpha_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            alpha_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            alpha_att.colorBlendOp = VK_BLEND_OP_ADD;
            alpha_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            alpha_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            alpha_att.alphaBlendOp = VK_BLEND_OP_ADD;
            alpha_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

            VkPipelineColorBlendStateCreateInfo alpha_cb{};
            alpha_cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            alpha_cb.attachmentCount = 1;
            alpha_cb.pAttachments = &alpha_att;

            VkGraphicsPipelineCreateInfo gp_ci{};
            gp_ci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            gp_ci.stageCount = static_cast<u32>(stages.size());
            gp_ci.pStages = stages.data();
            gp_ci.pVertexInputState = &vi;
            gp_ci.pInputAssemblyState = &ia;
            gp_ci.pViewportState = &vp;
            gp_ci.pRasterizationState = &rs;
            gp_ci.pMultisampleState = &ms;
            gp_ci.pDepthStencilState = &ds;
            gp_ci.pColorBlendState = &alpha_cb;
            gp_ci.pDynamicState = &dyn;
            gp_ci.layout = sprite_pipeline_layout_;
            gp_ci.renderPass = render_pass_;
            gp_ci.subpass = 0;

            ok = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp_ci, nullptr, &sprite_alpha_pipeline_) == VK_SUCCESS;

            if (ok) {
                VkPipelineColorBlendAttachmentState add_att{};
                add_att.blendEnable = VK_TRUE;
                add_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                add_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                add_att.colorBlendOp = VK_BLEND_OP_ADD;
                add_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                add_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                add_att.alphaBlendOp = VK_BLEND_OP_ADD;
                add_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

                VkPipelineColorBlendStateCreateInfo add_cb{};
                add_cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
                add_cb.attachmentCount = 1;
                add_cb.pAttachments = &add_att;

                gp_ci.pColorBlendState = &add_cb;
                ok = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp_ci, nullptr, &sprite_additive_pipeline_) == VK_SUCCESS;
            }
        }

        vkDestroyShaderModule(device_, vs_mod, nullptr);
        vkDestroyShaderModule(device_, fs_mod, nullptr);
        return ok;
#else
        return true;
#endif
    }

    void record_frame_commands(VkCommandBuffer cmd, u32 image_index, const FrameInput& input) {
        VkCommandBufferBeginInfo begin_info{};
        begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        vkBeginCommandBuffer(cmd, &begin_info);

        const bool has_sprite_draws =
            has_sprites_ &&
            sprite_vb_[current_frame_] != VK_NULL_HANDLE &&
            sprite_vb_count_[current_frame_] > 0 &&
            !input.sprite_batches.empty();
        const bool draw_world_scene = has_world_ || has_studio_ || has_skybox_ || has_sprite_draws;

        std::array<VkClearValue, 2> clears{};
        if (draw_world_scene) {
            clears[0].color = {{0.14f, 0.19f, 0.27f, 1.0f}};
        } else {
            clears[0].color = {{0.05f, 0.06f, 0.08f, 1.0f}};
        }
        clears[1].depthStencil = {1.0f, 0};

        VkRenderPassBeginInfo rp_begin{};
        rp_begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rp_begin.renderPass = render_pass_;
        rp_begin.framebuffer = framebuffers_[image_index];
        rp_begin.renderArea.offset = {0, 0};
        rp_begin.renderArea.extent = swapchain_extent_;
        rp_begin.clearValueCount = static_cast<u32>(clears.size());
        rp_begin.pClearValues = clears.data();

        vkCmdBeginRenderPass(cmd, &rp_begin, VK_SUBPASS_CONTENTS_INLINE);

        VkViewport viewport{};
        viewport.width = static_cast<f32>(swapchain_extent_.width);
        viewport.height = static_cast<f32>(swapchain_extent_.height);
        viewport.maxDepth = 1.0f;
        vkCmdSetViewport(cmd, 0, 1, &viewport);

        VkRect2D scissor{{0, 0}, swapchain_extent_};
        vkCmdSetScissor(cmd, 0, 1, &scissor);

        const f32 aspect = static_cast<f32>(swapchain_extent_.width) /
                           static_cast<f32>(std::max<u32>(swapchain_extent_.height, 1u));

        if (draw_world_scene) {
            const math::Mat4 proj = math::perspective_vk(75.0f * math::kPi / 180.0f, aspect, 4.0f, 16384.0f);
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

            BspPushConstants bsp_pc{};
            std::memcpy(bsp_pc.view_proj, vp.m.data(), sizeof(bsp_pc.view_proj));
            bsp_pc.params[0] = input.overbright_scale;
            bsp_pc.params[1] = input.fullbright_mode ? 1.0f : 0.0f;
            bsp_pc.params[2] = input.time_seconds;
            bsp_pc.params[3] = 0.0f;

            const bool render_skybox =
                has_skybox_ &&
                skybox_pipeline_ != VK_NULL_HANDLE &&
                skybox_vb_ != VK_NULL_HANDLE &&
                skybox_ib_ != VK_NULL_HANDLE;

            bool world_pipeline_bound = false;

            // 1. Opaque / alpha-masked / liquid BSP world (skip SKY batches when TGA skybox is active)
            if (has_world_ && world_pipeline_ != VK_NULL_HANDLE) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_);
                vkCmdPushConstants(
                    cmd, world_pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(BspPushConstants), &bsp_pc
                );
                world_pipeline_bound = true;

                const VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &world_vb_, &offset);
                vkCmdBindIndexBuffer(cmd, world_ib_, 0, VK_INDEX_TYPE_UINT32);

                const std::span<const WorldBatchData> active_batches =
                    input.use_visible_batches
                        ? input.visible_batches
                        : std::span<const WorldBatchData>(world_batches_);

                u32 bound_tex = std::numeric_limits<u32>::max();
                for (const auto& batch : active_batches) {
                    if (render_skybox && batch.is_sky) {
                        continue; // Keep depth = 1.0 so the 6-sided skybox draws behind SKY portals
                    }
                    if (batch.index_count == 0 || batch.texture_index >= world_desc_sets_.size()) {
                        continue;
                    }
                    if (batch.texture_index != bound_tex) {
                        vkCmdBindDescriptorSets(
                            cmd,
                            VK_PIPELINE_BIND_POINT_GRAPHICS,
                            world_pipeline_layout_,
                            0, 1, &world_desc_sets_[batch.texture_index],
                            0, nullptr
                        );
                        bound_tex = batch.texture_index;
                    }
                    vkCmdDrawIndexed(cmd, batch.index_count, 1, batch.first_index, 0, 0);
                }
            }

            // 2. Animated MDL v10 studio models (reusing world_pipeline_ + per-frame dynamic VB)
            if (has_studio_ &&
                world_pipeline_ != VK_NULL_HANDLE &&
                studio_vb_[current_frame_] != VK_NULL_HANDLE &&
                studio_ib_ != VK_NULL_HANDLE &&
                !studio_batches_.empty()) {
                if (!world_pipeline_bound) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline_);
                    vkCmdPushConstants(
                        cmd, world_pipeline_layout_,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                        0, sizeof(BspPushConstants), &bsp_pc
                    );
                    world_pipeline_bound = true;
                }

                const VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &studio_vb_[current_frame_], &offset);
                vkCmdBindIndexBuffer(cmd, studio_ib_, 0, VK_INDEX_TYPE_UINT32);

                u32 bound_studio_tex = std::numeric_limits<u32>::max();
                for (const auto& batch : studio_batches_) {
                    if (batch.index_count == 0 || batch.texture_index >= studio_desc_sets_.size()) {
                        continue;
                    }
                    if (batch.texture_index != bound_studio_tex) {
                        vkCmdBindDescriptorSets(
                            cmd,
                            VK_PIPELINE_BIND_POINT_GRAPHICS,
                            world_pipeline_layout_,
                            0, 1, &studio_desc_sets_[batch.texture_index],
                            0, nullptr
                        );
                        bound_studio_tex = batch.texture_index;
                    }
                    vkCmdDrawIndexed(cmd, batch.index_count, 1, batch.first_index, 0, 0);
                }
            }

            // 3. 6-sided TGA skybox (depth = 1.0 with LESS_OR_EQUAL, rotation-only view matrix)
            if (render_skybox) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skybox_pipeline_);
                const VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &skybox_vb_, &offset);
                vkCmdBindIndexBuffer(cmd, skybox_ib_, 0, VK_INDEX_TYPE_UINT16);

                math::Mat4 view_rot = view;
                view_rot.at(3, 0) = 0.0f;
                view_rot.at(3, 1) = 0.0f;
                view_rot.at(3, 2) = 0.0f;
                view_rot.at(3, 3) = 1.0f;
                const math::Mat4 vp_rot = math::multiply(proj, view_rot);

                SkyboxPushConstants sky_pc{};
                std::memcpy(sky_pc.view_proj_rot, vp_rot.m.data(), sizeof(sky_pc.view_proj_rot));
                vkCmdPushConstants(
                    cmd,
                    skybox_pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT,
                    0,
                    sizeof(SkyboxPushConstants),
                    &sky_pc
                );

                for (u32 face = 0; face < 6u; ++face) {
                    if (skybox_desc_sets_[face] == VK_NULL_HANDLE) {
                        continue;
                    }
                    vkCmdBindDescriptorSets(
                        cmd,
                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                        skybox_pipeline_layout_,
                        0, 1, &skybox_desc_sets_[face],
                        0, nullptr
                    );
                    vkCmdDrawIndexed(cmd, 6u, 1u, face * 6u, 0, 0);
                }
            }

            // 4. Alpha-blended & additive SPR v2 billboards (drawn last inside render_pass_)
            if (has_sprite_draws &&
                sprite_alpha_pipeline_ != VK_NULL_HANDLE &&
                sprite_additive_pipeline_ != VK_NULL_HANDLE) {
                const VkDeviceSize offset = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &sprite_vb_[current_frame_], &offset);

                SpritePushConstants sprite_pc{};
                std::memcpy(sprite_pc.view_proj, vp.m.data(), sizeof(sprite_pc.view_proj));

                VkPipeline bound_sprite_pipe = VK_NULL_HANDLE;
                u32 bound_sprite_tex = std::numeric_limits<u32>::max();
                bool sprite_pc_pushed = false;
                const u32 max_verts = sprite_vb_count_[current_frame_];

                for (const auto& batch : input.sprite_batches) {
                    if (batch.vertex_count == 0 || batch.texture_index >= sprite_desc_sets_.size()) {
                        continue;
                    }
                    if (batch.first_vertex > max_verts ||
                        batch.vertex_count > max_verts - batch.first_vertex) {
                        continue;
                    }

                    const VkPipeline target_pipe =
                        (batch.blend == SpriteBlendMode::Additive)
                            ? sprite_additive_pipeline_
                            : sprite_alpha_pipeline_;
                    if (target_pipe != bound_sprite_pipe) {
                        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
                        bound_sprite_pipe = target_pipe;
                        if (!sprite_pc_pushed) {
                            vkCmdPushConstants(
                                cmd,
                                sprite_pipeline_layout_,
                                VK_SHADER_STAGE_VERTEX_BIT,
                                0,
                                sizeof(SpritePushConstants),
                                &sprite_pc
                            );
                            sprite_pc_pushed = true;
                        }
                    }

                    if (batch.texture_index != bound_sprite_tex) {
                        vkCmdBindDescriptorSets(
                            cmd,
                            VK_PIPELINE_BIND_POINT_GRAPHICS,
                            sprite_pipeline_layout_,
                            0, 1, &sprite_desc_sets_[batch.texture_index],
                            0, nullptr
                        );
                        bound_sprite_tex = batch.texture_index;
                    }

                    vkCmdDraw(cmd, batch.vertex_count, 1, batch.first_vertex, 0);
                }
            }
        } else if (pipeline_ != VK_NULL_HANDLE) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertex_buffer_, &offset);
            vkCmdBindIndexBuffer(cmd, index_buffer_, 0, VK_INDEX_TYPE_UINT16);

            const math::Mat4 proj = math::perspective_vk(60.0f * math::kPi / 180.0f, aspect, 0.1f, 64.0f);
            const f32 pitch = std::clamp(input.camera_pitch, -1.1f, 1.25f);
            const f32 dist = std::clamp(input.camera_distance, 2.2f, 10.0f);
            const Vec3 eye{
                std::cos(pitch) * std::sin(input.camera_yaw) * dist,
                std::sin(pitch) * dist + 0.35f,
                std::cos(pitch) * std::cos(input.camera_yaw) * dist
            };
            const math::Mat4 view = math::look_at(eye, {0.0f, -0.1f, 0.0f}, {0.0f, 1.0f, 0.0f});
            const math::Mat4 vp = math::multiply(proj, view);

            // Floor
            {
                DemoPushConstants pc{};
                std::memcpy(pc.mvp, vp.m.data(), sizeof(pc.mvp));
                pc.light_dir_obj[0] = 0.45f;
                pc.light_dir_obj[1] = 0.85f;
                pc.light_dir_obj[2] = 0.35f;
                pc.params[0] = input.time_seconds;
                pc.params[1] = 1.15f;
                vkCmdPushConstants(
                    cmd, pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(DemoPushConstants), &pc
                );
                vkCmdDrawIndexed(cmd, floor_index_count_, 1, floor_index_offset_, 0, 0);
            }

            // Hazard Crate
            {
                const f32 spin = input.time_seconds * 0.75f;
                const f32 bob = std::sin(input.time_seconds * 1.8f) * 0.14f;
                const math::Mat4 model = math::multiply(
                    math::translate({0.0f, bob, 0.0f}),
                    math::multiply(math::rotate_y(spin), math::rotate_x(0.22f * std::sin(input.time_seconds * 0.9f)))
                );
                const math::Mat4 mvp = math::multiply(vp, model);
                const f32 cs = std::cos(-spin);
                const f32 sn = std::sin(-spin);

                DemoPushConstants pc{};
                std::memcpy(pc.mvp, mvp.m.data(), sizeof(pc.mvp));
                pc.light_dir_obj[0] = 0.55f * cs + 0.45f * sn;
                pc.light_dir_obj[1] = 0.80f;
                pc.light_dir_obj[2] = -0.55f * sn + 0.45f * cs;
                pc.params[0] = input.time_seconds;
                pc.params[1] = 1.15f;
                vkCmdPushConstants(
                    cmd, pipeline_layout_,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0, sizeof(DemoPushConstants), &pc
                );
                vkCmdDrawIndexed(cmd, cube_index_count_, 1, cube_index_offset_, 0, 0);
            }
        }

        vkCmdEndRenderPass(cmd);
        vkEndCommandBuffer(cmd);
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

        if (world_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, world_desc_pool_, nullptr);
            world_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& t : world_textures_) {
            destroy_gpu_texture(t);
        }
        world_textures_.clear();
        destroy_gpu_texture(world_lightmap_);

        if (world_vb_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, world_vb_, nullptr);
            world_vb_ = VK_NULL_HANDLE;
        }
        if (world_vb_mem_ != VK_NULL_HANDLE) {
            vkFreeMemory(device_, world_vb_mem_, nullptr);
            world_vb_mem_ = VK_NULL_HANDLE;
        }
        if (world_ib_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, world_ib_, nullptr);
            world_ib_ = VK_NULL_HANDLE;
        }
        if (world_ib_mem_ != VK_NULL_HANDLE) {
            vkFreeMemory(device_, world_ib_mem_, nullptr);
            world_ib_mem_ = VK_NULL_HANDLE;
        }
    }

    void destroy_skybox_resources() {
        has_skybox_ = false;
        skybox_desc_sets_.fill(VK_NULL_HANDLE);

        if (skybox_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, skybox_desc_pool_, nullptr);
            skybox_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& t : skybox_textures_) {
            destroy_gpu_texture(t);
        }
    }

    void destroy_studio_resources() {
        has_studio_ = false;
        studio_vertex_count_ = 0;
        studio_batches_.clear();
        studio_desc_sets_.clear();

        if (studio_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, studio_desc_pool_, nullptr);
            studio_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& t : studio_textures_) {
            destroy_gpu_texture(t);
        }
        studio_textures_.clear();

        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (studio_vb_mapped_[i] != nullptr && studio_vb_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, studio_vb_mem_[i]);
                studio_vb_mapped_[i] = nullptr;
            }
            if (studio_vb_[i] != VK_NULL_HANDLE) {
                vkDestroyBuffer(device_, studio_vb_[i], nullptr);
                studio_vb_[i] = VK_NULL_HANDLE;
            }
            if (studio_vb_mem_[i] != VK_NULL_HANDLE) {
                vkFreeMemory(device_, studio_vb_mem_[i], nullptr);
                studio_vb_mem_[i] = VK_NULL_HANDLE;
            }
        }
        if (studio_ib_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, studio_ib_, nullptr);
            studio_ib_ = VK_NULL_HANDLE;
        }
        if (studio_ib_mem_ != VK_NULL_HANDLE) {
            vkFreeMemory(device_, studio_ib_mem_, nullptr);
            studio_ib_mem_ = VK_NULL_HANDLE;
        }
    }

    void destroy_sprite_resources() {
        has_sprites_ = false;
        sprite_desc_sets_.clear();

        if (sprite_desc_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, sprite_desc_pool_, nullptr);
            sprite_desc_pool_ = VK_NULL_HANDLE;
        }
        for (auto& t : sprite_textures_) {
            destroy_gpu_texture(t);
        }
        sprite_textures_.clear();

        for (u32 i = 0; i < kMaxFramesInFlight; ++i) {
            if (sprite_vb_mapped_[i] != nullptr && sprite_vb_mem_[i] != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, sprite_vb_mem_[i]);
                sprite_vb_mapped_[i] = nullptr;
            }
            if (sprite_vb_[i] != VK_NULL_HANDLE) {
                vkDestroyBuffer(device_, sprite_vb_[i], nullptr);
                sprite_vb_[i] = VK_NULL_HANDLE;
            }
            if (sprite_vb_mem_[i] != VK_NULL_HANDLE) {
                vkFreeMemory(device_, sprite_vb_mem_[i], nullptr);
                sprite_vb_mem_[i] = VK_NULL_HANDLE;
            }
            sprite_vb_capacity_[i] = 0;
            sprite_vb_count_[i] = 0;
        }
    }

    void destroy_swapchain_resources() {
        for (VkSemaphore sem : swapchain_render_finished_) {
            if (sem != VK_NULL_HANDLE) vkDestroySemaphore(device_, sem, nullptr);
        }
        swapchain_render_finished_.clear();

        for (VkFramebuffer fb : framebuffers_) {
            if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, fb, nullptr);
        }
        framebuffers_.clear();

        if (depth_image_view_ != VK_NULL_HANDLE) {
            vkDestroyImageView(device_, depth_image_view_, nullptr);
            depth_image_view_ = VK_NULL_HANDLE;
        }
        if (depth_image_ != VK_NULL_HANDLE) {
            vkDestroyImage(device_, depth_image_, nullptr);
            depth_image_ = VK_NULL_HANDLE;
        }
        if (depth_memory_ != VK_NULL_HANDLE) {
            vkFreeMemory(device_, depth_memory_, nullptr);
            depth_memory_ = VK_NULL_HANDLE;
        }

        for (VkImageView view : swapchain_image_views_) {
            if (view != VK_NULL_HANDLE) vkDestroyImageView(device_, view, nullptr);
        }
        swapchain_image_views_.clear();

        if (swapchain_ != VK_NULL_HANDLE) {
            vkDestroySwapchainKHR(device_, swapchain_, nullptr);
            swapchain_ = VK_NULL_HANDLE;
        }
    }

    void destroy_render_resources() {
        if (sprite_additive_pipeline_ != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, sprite_additive_pipeline_, nullptr);
            sprite_additive_pipeline_ = VK_NULL_HANDLE;
        }
        if (sprite_alpha_pipeline_ != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, sprite_alpha_pipeline_, nullptr);
            sprite_alpha_pipeline_ = VK_NULL_HANDLE;
        }
        if (sprite_pipeline_layout_ != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device_, sprite_pipeline_layout_, nullptr);
            sprite_pipeline_layout_ = VK_NULL_HANDLE;
        }
        if (skybox_pipeline_ != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, skybox_pipeline_, nullptr);
            skybox_pipeline_ = VK_NULL_HANDLE;
        }
        if (skybox_pipeline_layout_ != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device_, skybox_pipeline_layout_, nullptr);
            skybox_pipeline_layout_ = VK_NULL_HANDLE;
        }
        if (skybox_vb_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, skybox_vb_, nullptr);
            skybox_vb_ = VK_NULL_HANDLE;
        }
        if (skybox_vb_mem_ != VK_NULL_HANDLE) {
            vkFreeMemory(device_, skybox_vb_mem_, nullptr);
            skybox_vb_mem_ = VK_NULL_HANDLE;
        }
        if (skybox_ib_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, skybox_ib_, nullptr);
            skybox_ib_ = VK_NULL_HANDLE;
        }
        if (skybox_ib_mem_ != VK_NULL_HANDLE) {
            vkFreeMemory(device_, skybox_ib_mem_, nullptr);
            skybox_ib_mem_ = VK_NULL_HANDLE;
        }
        destroy_gpu_texture(fallback_white_tex_);
        if (single_tex_desc_layout_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device_, single_tex_desc_layout_, nullptr);
            single_tex_desc_layout_ = VK_NULL_HANDLE;
        }
        if (world_pipeline_ != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, world_pipeline_, nullptr);
            world_pipeline_ = VK_NULL_HANDLE;
        }
        if (world_pipeline_layout_ != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device_, world_pipeline_layout_, nullptr);
            world_pipeline_layout_ = VK_NULL_HANDLE;
        }
        if (world_desc_layout_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device_, world_desc_layout_, nullptr);
            world_desc_layout_ = VK_NULL_HANDLE;
        }
        if (diffuse_sampler_ != VK_NULL_HANDLE) {
            vkDestroySampler(device_, diffuse_sampler_, nullptr);
            diffuse_sampler_ = VK_NULL_HANDLE;
        }
        if (lightmap_sampler_ != VK_NULL_HANDLE) {
            vkDestroySampler(device_, lightmap_sampler_, nullptr);
            lightmap_sampler_ = VK_NULL_HANDLE;
        }
        if (pipeline_ != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, pipeline_, nullptr);
            pipeline_ = VK_NULL_HANDLE;
        }
        if (pipeline_layout_ != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device_, pipeline_layout_, nullptr);
            pipeline_layout_ = VK_NULL_HANDLE;
        }
        if (render_pass_ != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, render_pass_, nullptr);
            render_pass_ = VK_NULL_HANDLE;
        }
        if (vertex_buffer_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, vertex_buffer_, nullptr);
            vertex_buffer_ = VK_NULL_HANDLE;
        }
        if (vertex_memory_ != VK_NULL_HANDLE) {
            vkFreeMemory(device_, vertex_memory_, nullptr);
            vertex_memory_ = VK_NULL_HANDLE;
        }
        if (index_buffer_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, index_buffer_, nullptr);
            index_buffer_ = VK_NULL_HANDLE;
        }
        if (index_memory_ != VK_NULL_HANDLE) {
            vkFreeMemory(device_, index_memory_, nullptr);
            index_memory_ = VK_NULL_HANDLE;
        }
        for (auto& f : frames_) {
            if (f.image_available != VK_NULL_HANDLE) vkDestroySemaphore(device_, f.image_available, nullptr);
            if (f.in_flight != VK_NULL_HANDLE) vkDestroyFence(device_, f.in_flight, nullptr);
            f = {};
        }
        if (command_pool_ != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, command_pool_, nullptr);
            command_pool_ = VK_NULL_HANDLE;
        }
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
    VkFormat depth_format_ = VK_FORMAT_D32_SFLOAT;
    VkExtent2D swapchain_extent_{};
    std::vector<VkImageView> swapchain_image_views_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkSemaphore> swapchain_render_finished_;

    VkImage depth_image_ = VK_NULL_HANDLE;
    VkDeviceMemory depth_memory_ = VK_NULL_HANDLE;
    VkImageView depth_image_view_ = VK_NULL_HANDLE;

    VkRenderPass render_pass_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;

    VkBuffer vertex_buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory vertex_memory_ = VK_NULL_HANDLE;
    VkBuffer index_buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory index_memory_ = VK_NULL_HANDLE;
    u32 cube_index_offset_ = 0;
    u32 cube_index_count_ = 0;
    u32 floor_index_offset_ = 0;
    u32 floor_index_count_ = 0;

    // BSP World Rendering Resources
    VkSampler diffuse_sampler_ = VK_NULL_HANDLE;
    VkSampler lightmap_sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout world_desc_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout single_tex_desc_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout world_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline world_pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool world_desc_pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> world_desc_sets_;
    std::vector<GpuTexture> world_textures_;
    GpuTexture world_lightmap_{};
    GpuTexture fallback_white_tex_{};
    VkBuffer world_vb_ = VK_NULL_HANDLE;
    VkDeviceMemory world_vb_mem_ = VK_NULL_HANDLE;
    VkBuffer world_ib_ = VK_NULL_HANDLE;
    VkDeviceMemory world_ib_mem_ = VK_NULL_HANDLE;
    std::vector<WorldBatchData> world_batches_;
    bool has_world_ = false;

    // 6-Sided TGA Skybox Rendering Resources
    VkPipelineLayout skybox_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline skybox_pipeline_ = VK_NULL_HANDLE;
    VkBuffer skybox_vb_ = VK_NULL_HANDLE;
    VkDeviceMemory skybox_vb_mem_ = VK_NULL_HANDLE;
    VkBuffer skybox_ib_ = VK_NULL_HANDLE;
    VkDeviceMemory skybox_ib_mem_ = VK_NULL_HANDLE;
    VkDescriptorPool skybox_desc_pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 6> skybox_desc_sets_{};
    std::array<GpuTexture, 6> skybox_textures_{};
    bool has_skybox_ = false;

    // Animated MDL v10 Studio Model Resources
    VkDescriptorPool studio_desc_pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> studio_desc_sets_;
    std::vector<GpuTexture> studio_textures_;
    std::array<VkBuffer, kMaxFramesInFlight> studio_vb_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight> studio_vb_mem_{};
    std::array<void*, kMaxFramesInFlight> studio_vb_mapped_{};
    VkBuffer studio_ib_ = VK_NULL_HANDLE;
    VkDeviceMemory studio_ib_mem_ = VK_NULL_HANDLE;
    std::vector<WorldBatchData> studio_batches_;
    std::size_t studio_vertex_count_ = 0;
    bool has_studio_ = false;

    // SPR v2 Billboard Sprite Resources
    VkPipelineLayout sprite_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline sprite_alpha_pipeline_ = VK_NULL_HANDLE;
    VkPipeline sprite_additive_pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool sprite_desc_pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sprite_desc_sets_;
    std::vector<GpuTexture> sprite_textures_;
    std::array<VkBuffer, kMaxFramesInFlight> sprite_vb_{};
    std::array<VkDeviceMemory, kMaxFramesInFlight> sprite_vb_mem_{};
    std::array<void*, kMaxFramesInFlight> sprite_vb_mapped_{};
    std::array<std::size_t, kMaxFramesInFlight> sprite_vb_capacity_{};
    std::array<u32, kMaxFramesInFlight> sprite_vb_count_{};
    bool has_sprites_ = false;

    VkCommandPool command_pool_ = VK_NULL_HANDLE;
    std::array<FrameSync, kMaxFramesInFlight> frames_{};
    u32 current_frame_ = 0;

    u32 requested_width_ = 1280;
    u32 requested_height_ = 720;
    bool needs_recreate_ = false;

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
    app_info.applicationVersion = VK_MAKE_VERSION(0, 4, 0);
    app_info.pEngineName = "GoldSrc Reborn";
    app_info.engineVersion = VK_MAKE_VERSION(0, 4, 0);
    app_info.apiVersion = VK_API_VERSION_1_1;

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
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            score += 1000;
        } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
            score += 500;
        }
        if (q.graphics == q.present) {
            score += 50;
        }

        if (score > best_score) {
            best_score = score;
            chosen_gpu = gpu;
            chosen_queues = q;
        }
    }

    if (chosen_gpu == VK_NULL_HANDLE) {
        if (surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(instance, surface, nullptr);
        vkDestroyInstance(instance, nullptr);
        return Error{"No suitable Vulkan GPU found (missing graphics/present queue or swapchain extension)"};
    }

    std::vector<VkDeviceQueueCreateInfo> queue_cis;
    const f32 queue_priority = 1.0f;

    VkDeviceQueueCreateInfo gfx_q{};
    gfx_q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    gfx_q.queueFamilyIndex = chosen_queues.graphics;
    gfx_q.queueCount = 1;
    gfx_q.pQueuePriorities = &queue_priority;
    queue_cis.push_back(gfx_q);

    if (surface != VK_NULL_HANDLE && chosen_queues.present != chosen_queues.graphics) {
        VkDeviceQueueCreateInfo pres_q{};
        pres_q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        pres_q.queueFamilyIndex = chosen_queues.present;
        pres_q.queueCount = 1;
        pres_q.pQueuePriorities = &queue_priority;
        queue_cis.push_back(pres_q);
    }

    std::vector<const char*> device_exts;
    if (surface != VK_NULL_HANDLE) {
        device_exts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    VkDeviceCreateInfo device_ci{};
    device_ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_ci.queueCreateInfoCount = static_cast<u32>(queue_cis.size());
    device_ci.pQueueCreateInfos = queue_cis.data();
    device_ci.enabledExtensionCount = static_cast<u32>(device_exts.size());
    device_ci.ppEnabledExtensionNames = device_exts.empty() ? nullptr : device_exts.data();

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
    info.dynamic_rendering_supported = (info.api_major > 1) || (info.api_major == 1 && info.api_minor >= 3);

    core::log_info(
        "RHI/Vulkan",
        "Initialized Vulkan " + std::to_string(info.api_major) + "." + std::to_string(info.api_minor) +
            " on GPU: " + info.adapter_name +
            (info.tile_based_gpu ? " [Tile-GPU Optimizations Active]" : "")
    );

    auto vk_dev = std::make_unique<VulkanDevice>(
        instance,
        surface,
        chosen_gpu,
        logical_device,
        graphics_queue,
        present_queue,
        chosen_queues,
        desc.surface.width,
        desc.surface.height,
        std::move(info)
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
