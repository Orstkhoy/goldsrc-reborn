#include "vulkan/vk_device_internal.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

#if defined(GSR_HAS_VK_RT_SHADERS) && GSR_HAS_VK_RT_SHADERS
#include "rt_lighting_comp_spv.hpp"
#include "rt_svgf_temporal_comp_spv.hpp"
#include "rt_svgf_atrous_comp_spv.hpp"
#include "rt_composite_debug_comp_spv.hpp"
#endif

namespace gsr::rhi::vk_detail {

VulkanDevice::~VulkanDevice() {
    wait_idle();
    destroy_rt_gbuffer_pass_resources();
    rt_ctx_.shutdown();
    if (upscalers_) {
        upscalers_->shutdown();
    }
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

void VulkanDevice::initialize_ray_tracing_and_upscalers(
    u32 vendor_id,
    u32 device_id,
    const u8* device_luid_8bytes
) {
    vk::VkRtInitDesc rt_init{};
    rt_init.instance = instance_;
    rt_init.physical_device = physical_device_;
    rt_init.device = device_;
    rt_init.graphics_queue = graphics_queue_;
    rt_init.graphics_queue_family = queues_.graphics;
    rt_init.graphics_queue_index = 0u;
    rt_init.compute_queue = graphics_queue_;
    rt_init.compute_queue_family = queues_.graphics;
    rt_init.compute_queue_index = 0u;
    rt_init.command_pool = command_pool_;
    rt_init.pipeline_cache = pipeline_cache_;
    rt_init.rt_caps = info_.rt_caps;
    rt_init.api_version = effective_api_version_;
    rt_init.tile_based_gpu = info_.tile_based_gpu;
    (void)rt_ctx_.initialize(rt_init);

    if (!upscalers_) {
        upscalers_ = std::make_unique<upscalers::UpscalerRegistry>();
    }

    const vk::VkRtStreamlineVulkanInfo sl_info = rt_ctx_.streamline_vulkan_info();
    upscalers::StreamlineVulkanBindings sl_bindings{};
    sl_bindings.instance = vk_handle_to_void_ptr(sl_info.instance);
    sl_bindings.physical_device = vk_handle_to_void_ptr(sl_info.physical_device);
    sl_bindings.device = vk_handle_to_void_ptr(sl_info.device);
    sl_bindings.graphics_queue_family = sl_info.graphics_queue_family;
    sl_bindings.graphics_queue_index = sl_info.graphics_queue_index;
    sl_bindings.compute_queue_family = sl_info.compute_queue_family;
    sl_bindings.compute_queue_index = sl_info.compute_queue_index;
    sl_bindings.optical_flow_queue_family = sl_info.optical_flow_queue_family;
    sl_bindings.optical_flow_queue_index = sl_info.optical_flow_queue_index;
    sl_bindings.use_native_optical_flow = sl_info.use_native_optical_flow;

    upscalers::FidelityFxVulkanBindings ffx_bindings{};
    ffx_bindings.device = vk_handle_to_void_ptr(device_);
    ffx_bindings.physical_device = vk_handle_to_void_ptr(physical_device_);
    ffx_bindings.get_device_proc_addr =
        reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(vkGetDeviceProcAddr));
    ffx_bindings.pci_vendor_id = vendor_id;
    ffx_bindings.pci_device_id = device_id;
    ffx_bindings.adapter_name = info_.adapter_name;

    upscalers_->attach_vulkan(sl_bindings, ffx_bindings, device_luid_8bytes, info_.rt_caps);
}

bool VulkanDevice::ensure_rt_compute_pipelines() {
    if (rt_ctx_.all_compute_pipelines_ready()) {
        return true;
    }
    if (!info_.rt_caps.inline_ray_query_supported ||
        !rt_ctx_.is_initialized() ||
        !rt_ctx_.is_rt_supported()) {
        return false;
    }

    vk::VkRtShaderModulesSpirv spirv{};
#if defined(GSR_HAS_VK_RT_SHADERS) && GSR_HAS_VK_RT_SHADERS
    spirv.rt_lighting = gsr::shaders::kRtLightingCompSpv;
    spirv.rt_svgf_temporal = gsr::shaders::kRtSvgfTemporalCompSpv;
    spirv.rt_svgf_atrous = gsr::shaders::kRtSvgfAtrousCompSpv;
    spirv.rt_composite_debug = gsr::shaders::kRtCompositeDebugCompSpv;
#endif

    const bool ok = rt_ctx_.create_compute_pipelines(spirv);
    if (ok) {
        core::log_info(
            "RHI/VulkanRT",
            "Compiled Vulkan 1.2+ SPIR-V 1.4 RT compute pipelines (rt_lighting, rt_svgf_temporal, rt_svgf_atrous, rt_composite_debug)."
        );
    } else {
        core::log_warn(
            "RHI/VulkanRT",
            "Failed to create one or more Vulkan RT compute pipelines; staying in classic raster fallback."
        );
    }
    return ok;
}

void VulkanDevice::sync_pending_rt_vertices() {
    if (rt_config_.mode == RayTracingMode::Off || !rt_ctx_.is_rt_supported()) {
        return;
    }
    if (!rt_world_verts_synced_ && !world_vb_cpu_.empty()) {
        rt_ctx_.upload_world_vertices(world_vb_cpu_);
        rt_world_verts_synced_ = true;
    }
    if (!rt_dyn_ent_verts_synced_ && !dyn_ent_cpu_vertices_.empty()) {
        rt_ctx_.upload_dynamic_entity_vertices(dyn_ent_cpu_vertices_);
        rt_dyn_ent_verts_synced_ = true;
    }
}

void VulkanDevice::resize(u32 width, u32 height) {
    requested_width_ = width;
    requested_height_ = height;
    needs_recreate_ = true;
    temporal_reset_pending_ = true;
    has_prev_vp_ = false;
    rt_ctx_.request_temporal_reset();
    if (surface_ == VK_NULL_HANDLE) {
        display_extent_ = {width, height};
        if (rt_ctx_.has_targets()) {
            wait_idle();
            destroy_rt_gbuffer_framebuffers();
            rt_ctx_.destroy_targets();
        }
        if (upscalers_) {
            upscalers_->free_viewport_resources();
        }
    }
}

void VulkanDevice::set_neural_render_config(const NeuralRenderConfig& cfg) {
    if (neural_config_.enabled && !cfg.enabled) {
        wait_idle();
    }
    if (!neural_config_.enabled && cfg.enabled) {
        temporal_reset_pending_ = true;
        has_prev_vp_ = false;
        rt_ctx_.request_temporal_reset();
    }
    neural_config_ = cfg;
    if (upscalers_) {
        upscalers_->set_neural_render_config(cfg);
    }
}

NeuralRenderStatus VulkanDevice::neural_render_status() const noexcept {
    if (upscalers_) {
        return upscalers_->neural_render_status(dlss_nr_last_frame_active_);
    }
    return {};
}

void VulkanDevice::set_ray_tracing_config(const RayTracingConfig& cfg) {
    const bool mode_turned_off = (rt_config_.mode != RayTracingMode::Off && cfg.mode == RayTracingMode::Off);
    if (rt_config_.mode != cfg.mode ||
        rt_config_.debug_view != cfg.debug_view ||
        rt_config_.denoiser != cfg.denoiser ||
        rt_config_.upscaler != cfg.upscaler ||
        rt_config_.upscaler_quality != cfg.upscaler_quality ||
        rt_config_.frame_gen != cfg.frame_gen) {
        temporal_reset_pending_ = true;
        has_prev_vp_ = false;
        rt_ctx_.request_temporal_reset();
    }
    rt_config_ = cfg;

    if (mode_turned_off) {
        wait_idle();
        destroy_rt_gbuffer_framebuffers();
        rt_ctx_.destroy_targets();
        if (upscalers_) {
            upscalers_->free_viewport_resources();
        }
        dlss_nr_last_frame_active_ = false;
    } else if (cfg.mode != RayTracingMode::Off &&
               info_.rt_caps.inline_ray_query_supported &&
               rt_ctx_.is_initialized()) {
        if (!rt_ctx_.all_compute_pipelines_ready()) {
            (void)ensure_rt_compute_pipelines();
        }
        sync_pending_rt_vertices();
    }
}

Extent2D VulkanDevice::resolve_rt_render_extent(Extent2D disp_ext) const noexcept {
    const auto sel = upscalers::UpscalerRegistry::resolve_selection(rt_config_, info_.rt_caps);
    if (sel.effective_upscaler != UpscalerBackend::Off) {
        return compute_upscaler_render_extent(disp_ext, sel.effective_upscaler, rt_config_.upscaler_quality);
    }
    if (rt_config_.upscaler == UpscalerBackend::Auto &&
        rt_config_.upscaler_quality != UpscalerQuality::NativeAA) {
        return compute_upscaler_render_extent(disp_ext, UpscalerBackend::Fsr, rt_config_.upscaler_quality);
    }
    return disp_ext;
}

RayTracingStatus VulkanDevice::ray_tracing_status() const noexcept {
    const bool ready =
        info_.rt_caps.inline_ray_query_supported &&
        rt_ctx_.is_rt_supported() &&
        (rt_config_.mode == RayTracingMode::Off || rt_ctx_.all_compute_pipelines_ready());
    const Extent2D disp{display_extent_.width, display_extent_.height};
    RayTracingStatus st = build_ray_tracing_status(
        rt_config_,
        info_.rt_caps,
        disp,
        ready,
        info_.rt_caps.inline_ray_query_supported
            ? (ready ? "VK RAYQUERY ACTIVE" : "VK RT PIPELINE INIT FAILED")
            : "REQUIRES VULKAN 1.2 RAYQUERY"
    );
    if (rt_config_.mode != RayTracingMode::Off) {
        st.render_extent = resolve_rt_render_extent(disp);
    }
    return st;
}

void VulkanDevice::upload_rt_world_scene(const RtWorldSceneUpload& scene) {
    rt_ctx_.upload_rt_world_scene(scene);
    temporal_reset_pending_ = true;
    has_prev_vp_ = false;
    if (rt_config_.mode != RayTracingMode::Off) {
        sync_pending_rt_vertices();
    }
}

void VulkanDevice::update_rt_frame_motion(const RtFrameMotionData& motion) {
    rt_ctx_.update_rt_frame_motion(current_frame_, motion);
    if (motion.camera_discontinuity_reset) {
        temporal_reset_pending_ = true;
        has_prev_vp_ = false;
    }
}

RtSceneStats VulkanDevice::rt_scene_stats() const noexcept {
    return rt_ctx_.scene_stats();
}

void VulkanDevice::request_temporal_reset() noexcept {
    temporal_reset_pending_ = true;
    has_prev_vp_ = false;
    rt_ctx_.request_temporal_reset();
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
    rt_ctx_.destroy_targets();
    if (upscalers_) {
        upscalers_->free_viewport_resources();
    }
    has_prev_vp_ = false;
    temporal_reset_pending_ = true;
    rt_ctx_.request_temporal_reset();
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

    // Phase 1 Streamline manual hooking preload BEFORE vkCreateInstance (keeps volk dispatch intact).
    auto upscalers = std::make_unique<upscalers::UpscalerRegistry>();
    upscalers::StreamlineVulkanRequirements sl_reqs{};
    const bool sl_preloaded = upscalers->preload_vulkan(sl_reqs);

    const bool want_surface = has_native_surface_request(desc.surface);
    std::vector<const char*> enabled_extensions;
    if (want_surface) {
        push_unique_extension(enabled_extensions, VK_KHR_SURFACE_EXTENSION_NAME);
#if defined(_WIN32)
        push_unique_extension(enabled_extensions, VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#elif defined(__ANDROID__)
        push_unique_extension(enabled_extensions, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
        push_unique_extension(enabled_extensions, VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
#endif
    }
    if (sl_preloaded) {
        for (const std::string& ext : sl_reqs.instance_extensions) {
            if (has_instance_extension(ext.c_str())) {
                push_unique_extension(enabled_extensions, ext.c_str());
            }
        }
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

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(chosen_gpu, &props);

    std::vector<const char*> device_exts;
    if (surface != VK_NULL_HANDLE) {
        push_unique_extension(device_exts, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    // Probe Vulkan 1.2+ inline RayQuery extensions & features BEFORE vkCreateDevice.
    // On Vulkan 1.0/1.1 GPUs (e.g. Android 8.0 Mali/Adreno), zero RT extensions/features are enabled.
    RayTracingCaps rt_caps{};
    rt_caps.compiled_vk_rt_shaders = is_vk_rt_shaders_compiled_in();
    rt_caps.compiled_dxil_rt_shaders = is_dxil_rt_shaders_compiled_in();

    bool enable_vk_rt = false;
#if defined(VK_KHR_acceleration_structure) && defined(VK_KHR_ray_query)
    VkPhysicalDeviceVulkan12Features enabled_vk12_feats{};
    enabled_vk12_feats.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR enabled_as_feats{};
    enabled_as_feats.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    VkPhysicalDeviceRayQueryFeaturesKHR enabled_rq_feats{};
    enabled_rq_feats.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;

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
                rt_caps.hardware_supported = true;
                rt_caps.inline_ray_query_supported = rq_ok;
                rt_caps.pipeline_rt_supported = rtp_ok;
            }
            if (bda_ok && as_ok && rq_ok) {
                enable_vk_rt = true;
                push_unique_extension(device_exts, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
                push_unique_extension(device_exts, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
                push_unique_extension(device_exts, VK_KHR_RAY_QUERY_EXTENSION_NAME);
                if (has_device_extension(chosen_gpu, VK_KHR_SPIRV_1_4_EXTENSION_NAME)) {
                    push_unique_extension(device_exts, VK_KHR_SPIRV_1_4_EXTENSION_NAME);
                }
                if (has_device_extension(chosen_gpu, VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME)) {
                    push_unique_extension(device_exts, VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME);
                }
                enabled_vk12_feats.bufferDeviceAddress = VK_TRUE;
                enabled_as_feats.accelerationStructure = VK_TRUE;
                enabled_as_feats.pNext = &enabled_vk12_feats;
                enabled_rq_feats.rayQuery = VK_TRUE;
                enabled_rq_feats.pNext = &enabled_as_feats;
            }
        }
    }
#endif

    if (sl_preloaded) {
        for (const std::string& ext : sl_reqs.device_extensions) {
            if (has_device_extension(chosen_gpu, ext.c_str())) {
                push_unique_extension(device_exts, ext.c_str());
            }
        }
    }

    VkPhysicalDeviceFeatures supported_features{};
    vkGetPhysicalDeviceFeatures(chosen_gpu, &supported_features);
    VkPhysicalDeviceFeatures enabled_features{};
    if (supported_features.samplerAnisotropy == VK_TRUE) {
        enabled_features.samplerAnisotropy = VK_TRUE;
    }
    if (supported_features.independentBlend == VK_TRUE) {
        enabled_features.independentBlend = VK_TRUE;
    }

    VkDeviceCreateInfo device_ci{};
    device_ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
#if defined(VK_KHR_acceleration_structure) && defined(VK_KHR_ray_query)
    if (enable_vk_rt) {
        device_ci.pNext = &enabled_rq_feats;
    }
#else
    (void)enable_vk_rt;
#endif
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

    std::array<u8, 8> device_luid{};
    bool has_device_luid = false;
    if (loader_api_version >= VK_API_VERSION_1_1 &&
        props.apiVersion >= VK_API_VERSION_1_1 &&
        vkGetPhysicalDeviceProperties2 != nullptr) {
        VkPhysicalDeviceIDProperties id_props{};
        id_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
        VkPhysicalDeviceProperties2 props2{};
        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props2.pNext = &id_props;
        vkGetPhysicalDeviceProperties2(chosen_gpu, &props2);
        if (id_props.deviceLUIDValid == VK_TRUE) {
            std::memcpy(device_luid.data(), id_props.deviceLUID, sizeof(device_luid));
            has_device_luid = true;
        }
    }

    DeviceInfo info{};
    info.backend = BackendType::Vulkan;
    info.adapter_name = props.deviceName;
    info.api_major = VK_VERSION_MAJOR(props.apiVersion);
    info.api_minor = VK_VERSION_MINOR(props.apiVersion);
    info.tile_based_gpu = desc.prefer_mobile_tile_optimizations || is_tile_based_vendor(props.vendorID);
    info.dynamic_rendering_supported = false;
    info.rt_caps = rt_caps;

    const u32 effective_api_version = std::min(app_info.apiVersion, props.apiVersion);
    const f32 max_aniso = (enabled_features.samplerAnisotropy == VK_TRUE)
        ? std::min(16.0f, std::max(1.0f, props.limits.maxSamplerAnisotropy))
        : 1.0f;

    auto vk_dev = std::make_unique<VulkanDevice>(
        instance, surface, chosen_gpu, logical_device, graphics_queue, present_queue,
        chosen_queues, desc.surface.width, desc.surface.height, max_aniso,
        desc.pipeline_cache_path, desc.vsync, effective_api_version,
        enabled_features.independentBlend == VK_TRUE,
        std::move(upscalers), std::move(info)
    );

    auto pres_res = vk_dev->initialize_presentation();
    if (!pres_res) {
        return pres_res.error();
    }

    // Works for both windowed and headless (surface == VK_NULL_HANDLE) Vulkan devices; zero VRAM while r_rt_mode == 0.
    vk_dev->initialize_ray_tracing_and_upscalers(
        props.vendorID,
        props.deviceID,
        has_device_luid ? device_luid.data() : nullptr
    );

    const DeviceInfo& final_info = vk_dev->info();
    core::log_info(
        "RHI/Vulkan",
        "Initialized Vulkan " + std::to_string(final_info.api_major) + "." + std::to_string(final_info.api_minor) +
            " on GPU: " + final_info.adapter_name +
            (final_info.tile_based_gpu ? " [Tile-GPU Optimizations Active]" : "") +
            (final_info.rt_caps.inline_ray_query_supported ? " [VK_KHR_ray_query Enabled]" : "")
    );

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
