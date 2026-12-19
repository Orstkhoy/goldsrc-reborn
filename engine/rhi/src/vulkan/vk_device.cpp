#include "vulkan/vk_device_internal.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

namespace gsr::rhi::vk_detail {

VulkanDevice::~VulkanDevice() {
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

Result<bool> VulkanDevice::initialize_presentation() {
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

void VulkanDevice::set_vsync(bool enabled) {
    if (vsync_enabled_ != enabled) {
        vsync_enabled_ = enabled;
        needs_recreate_ = true;
        core::log_info("RHI/Vulkan", std::string("VSync ") + (enabled ? "ON (FIFO)" : "OFF (Uncapped FPS)") + " - recreating swapchain.");
    }
}

void VulkanDevice::set_texture_filter(bool linear, f32 anisotropy) {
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

void VulkanDevice::resize(u32 width, u32 height) {
    requested_width_ = width;
    requested_height_ = height;
    needs_recreate_ = true;
    temporal_reset_pending_ = true;
}

void VulkanDevice::set_ray_tracing_config(const RayTracingConfig& cfg) {
    if (rt_config_.mode != cfg.mode ||
        rt_config_.debug_view != cfg.debug_view ||
        rt_config_.denoiser != cfg.denoiser ||
        rt_config_.upscaler != cfg.upscaler ||
        rt_config_.upscaler_quality != cfg.upscaler_quality ||
        rt_config_.frame_gen != cfg.frame_gen) {
        temporal_reset_pending_ = true;
    }
    rt_config_ = cfg;
}

RayTracingStatus VulkanDevice::ray_tracing_status() const noexcept {
    // PR 1 foundation: Vulkan 1.2+ RT capability probe active; Vulkan RayQuery passes arrive in PR 5.
    return build_ray_tracing_status(
        rt_config_,
        info_.rt_caps,
        {display_extent_.width, display_extent_.height},
        false,
        info_.rt_caps.inline_ray_query_supported
            ? "VK RAYQUERY READY (PR5)"
            : "REQUIRES VULKAN 1.2 RAYQUERY"
    );
}

void VulkanDevice::request_temporal_reset() noexcept {
    temporal_reset_pending_ = true;
}

void VulkanDevice::wait_idle() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
    }
}

bool VulkanDevice::create_command_pool_and_sync() {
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

void VulkanDevice::recover_failed_frame_sync(FrameSync& frame) {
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

bool VulkanDevice::recreate_swapchain() {
    wait_idle();
    destroy_swapchain_resources();
    return create_swapchain_and_framebuffers();
}

void VulkanDevice::init_pipeline_cache() {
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

void VulkanDevice::save_and_destroy_pipeline_cache() {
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

} // namespace gsr::rhi::vk_detail

namespace gsr::rhi {

using namespace vk_detail;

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
    if (loader_api_version >= VK_API_VERSION_1_3) {
        app_info.apiVersion = VK_API_VERSION_1_3;
    } else if (loader_api_version >= VK_API_VERSION_1_2) {
        app_info.apiVersion = VK_API_VERSION_1_2;
    } else if (loader_api_version >= VK_API_VERSION_1_1) {
        app_info.apiVersion = VK_API_VERSION_1_1;
    } else {
        app_info.apiVersion = VK_API_VERSION_1_0;
    }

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

    // Non-invasive Vulkan 1.2+ inline RayQuery capability probe (safe on Android 8.0 Vulkan 1.0 drivers).
    info.rt_caps.compiled_vk_rt_shaders = is_vk_rt_shaders_compiled_in();
    info.rt_caps.compiled_dxil_rt_shaders = is_dxil_rt_shaders_compiled_in();
    if (loader_api_version >= VK_API_VERSION_1_2 &&
        props.apiVersion >= VK_API_VERSION_1_2 &&
        vkGetPhysicalDeviceFeatures2 != nullptr &&
        has_device_extension(chosen_gpu, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
        has_device_extension(chosen_gpu, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME)) {
        const bool has_rq_ext = has_device_extension(chosen_gpu, VK_KHR_RAY_QUERY_EXTENSION_NAME);
        const bool has_rtp_ext = has_device_extension(chosen_gpu, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
        if (has_rq_ext || has_rtp_ext) {
            VkPhysicalDeviceVulkan12Features vk12_feats{};
            vk12_feats.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;

            VkPhysicalDeviceAccelerationStructureFeaturesKHR as_feats{};
            as_feats.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
            as_feats.pNext = &vk12_feats;

            VkPhysicalDeviceRayQueryFeaturesKHR rq_feats{};
            rq_feats.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;

            VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtp_feats{};
            rtp_feats.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;

            void* head = &as_feats;
            if (has_rq_ext) {
                rq_feats.pNext = head;
                head = &rq_feats;
            }
            if (has_rtp_ext) {
                rtp_feats.pNext = head;
                head = &rtp_feats;
            }

            VkPhysicalDeviceFeatures2 feats2{};
            feats2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            feats2.pNext = head;
            vkGetPhysicalDeviceFeatures2(chosen_gpu, &feats2);

            const bool bda_ok = (vk12_feats.bufferDeviceAddress == VK_TRUE);
            const bool as_ok = (as_feats.accelerationStructure == VK_TRUE);
            const bool rq_ok = has_rq_ext && (rq_feats.rayQuery == VK_TRUE);
            const bool rtp_ok = has_rtp_ext && (rtp_feats.rayTracingPipeline == VK_TRUE);
            if (bda_ok && as_ok && (rq_ok || rtp_ok)) {
                info.rt_caps.hardware_supported = true;
                info.rt_caps.inline_ray_query_supported = rq_ok;
                info.rt_caps.pipeline_rt_supported = rtp_ok;
            }
        }
    }

    core::log_info(
        "RHI/Vulkan",
        "Initialized Vulkan " + std::to_string(info.api_major) + "." + std::to_string(info.api_minor) +
            " on GPU: " + info.adapter_name +
            (info.tile_based_gpu ? " [Tile-GPU Optimizations Active]" : "") +
            (info.rt_caps.inline_ray_query_supported ? " [VK_KHR_ray_query Capable]" : "")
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
