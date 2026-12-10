#include "vulkan/vk_device.hpp"

#include "gsr/core/log.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
#include <vulkan/vulkan.h>

#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace gsr::rhi {

namespace {

constexpr u32 kVendorQualcomm    = 0x5143u; // Adreno (tile-based)
constexpr u32 kVendorARM         = 0x13B5u; // Mali (tile-based)
constexpr u32 kVendorImagination = 0x1010u; // PowerVR (tile-based)

bool is_tile_based_vendor(u32 vendor_id) noexcept {
    return vendor_id == kVendorQualcomm ||
           vendor_id == kVendorARM ||
           vendor_id == kVendorImagination;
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

u32 find_graphics_queue_family(VkPhysicalDevice gpu) {
    u32 count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families.data());

    for (u32 i = 0; i < count; ++i) {
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) {
            return i;
        }
    }
    return std::numeric_limits<u32>::max();
}

int score_physical_device(VkPhysicalDevice gpu) {
    if (find_graphics_queue_family(gpu) == std::numeric_limits<u32>::max()) {
        return -1;
    }
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(gpu, &props);

    int score = 10;
    if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
        score += 1000;
    } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
        score += 500;
    }
    return score;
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

class VulkanDevice final : public Device {
public:
    VulkanDevice(
        VkInstance instance,
        VkPhysicalDevice physical_device,
        VkDevice device,
        VkQueue graphics_queue,
        u32 graphics_queue_family,
        DeviceInfo info
    )
        : instance_(instance)
        , physical_device_(physical_device)
        , device_(device)
        , graphics_queue_(graphics_queue)
        , graphics_queue_family_(graphics_queue_family)
        , info_(std::move(info)) {}

    ~VulkanDevice() override {
        wait_idle();
        if (device_ != VK_NULL_HANDLE) {
            vkDestroyDevice(device_, nullptr);
            device_ = VK_NULL_HANDLE;
        }
        if (instance_ != VK_NULL_HANDLE) {
            vkDestroyInstance(instance_, nullptr);
            instance_ = VK_NULL_HANDLE;
        }
        core::log_info("RHI/Vulkan", "Destroyed Vulkan device and instance cleanly.");
    }

    const DeviceInfo& info() const noexcept override { return info_; }
    CommandList* begin_frame() override { return &cmd_list_; }
    void end_frame_and_present() override {}

    void wait_idle() override {
        if (device_ != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(device_);
        }
    }

    [[nodiscard]] VkInstance native_instance() const noexcept { return instance_; }
    [[nodiscard]] VkPhysicalDevice native_physical_device() const noexcept { return physical_device_; }
    [[nodiscard]] VkDevice native_device() const noexcept { return device_; }
    [[nodiscard]] VkQueue graphics_queue() const noexcept { return graphics_queue_; }
    [[nodiscard]] u32 graphics_queue_family() const noexcept { return graphics_queue_family_; }

private:
    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue graphics_queue_ = VK_NULL_HANDLE;
    u32 graphics_queue_family_ = 0;
    DeviceInfo info_;
    VulkanCommandList cmd_list_;
};

} // namespace

Result<std::unique_ptr<Device>> create_vulkan_device(const DeviceCreateDesc& desc) {
    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = desc.app_name.c_str();
    app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.pEngineName = "GoldSrc Reborn";
    app_info.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.apiVersion = VK_API_VERSION_1_1;

    std::vector<const char*> enabled_layers;
    if (desc.enable_validation && has_instance_layer("VK_LAYER_KHRONOS_validation")) {
        enabled_layers.push_back("VK_LAYER_KHRONOS_validation");
    }

    std::vector<const char*> enabled_extensions;
    if (desc.native_window_handle != nullptr) {
        enabled_extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#if defined(__ANDROID__)
        enabled_extensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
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

    u32 gpu_count = 0;
    if (vkEnumeratePhysicalDevices(instance, &gpu_count, nullptr) != VK_SUCCESS || gpu_count == 0) {
        vkDestroyInstance(instance, nullptr);
        return Error{"No Vulkan-capable physical GPUs detected"};
    }

    std::vector<VkPhysicalDevice> gpus(gpu_count);
    if (vkEnumeratePhysicalDevices(instance, &gpu_count, gpus.data()) != VK_SUCCESS) {
        vkDestroyInstance(instance, nullptr);
        return Error{"vkEnumeratePhysicalDevices failed"};
    }

    VkPhysicalDevice chosen_gpu = VK_NULL_HANDLE;
    int best_score = -1;
    for (VkPhysicalDevice gpu : gpus) {
        const int score = score_physical_device(gpu);
        if (score > best_score) {
            best_score = score;
            chosen_gpu = gpu;
        }
    }

    if (chosen_gpu == VK_NULL_HANDLE) {
        vkDestroyInstance(instance, nullptr);
        return Error{"No Vulkan GPU with a graphics queue family found"};
    }

    const u32 queue_family = find_graphics_queue_family(chosen_gpu);
    const f32 queue_priority = 1.0f;

    VkDeviceQueueCreateInfo queue_ci{};
    queue_ci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_ci.queueFamilyIndex = queue_family;
    queue_ci.queueCount = 1;
    queue_ci.pQueuePriorities = &queue_priority;

    VkDeviceCreateInfo device_ci{};
    device_ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_ci.queueCreateInfoCount = 1;
    device_ci.pQueueCreateInfos = &queue_ci;

    VkDevice logical_device = VK_NULL_HANDLE;
    if (const VkResult res = vkCreateDevice(chosen_gpu, &device_ci, nullptr, &logical_device); res != VK_SUCCESS) {
        vkDestroyInstance(instance, nullptr);
        return Error{"vkCreateDevice failed with VkResult " + std::to_string(static_cast<int>(res))};
    }

    VkQueue graphics_queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(logical_device, queue_family, 0, &graphics_queue);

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

    return std::unique_ptr<Device>(std::make_unique<VulkanDevice>(
        instance,
        chosen_gpu,
        logical_device,
        graphics_queue,
        queue_family,
        std::move(info)
    ));
}

} // namespace gsr::rhi

#else

namespace gsr::rhi {

Result<std::unique_ptr<Device>> create_vulkan_device(const DeviceCreateDesc&) {
    return Error{"Vulkan backend was disabled or Vulkan SDK was not found at build time"};
}

} // namespace gsr::rhi

#endif
