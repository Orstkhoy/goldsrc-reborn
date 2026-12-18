#include "vulkan/vk_device_internal.hpp"

#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN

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

namespace gsr::rhi::vk_detail {

bool VulkanDevice::create_render_pass() {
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

bool VulkanDevice::create_depth_resources() {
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

bool VulkanDevice::create_swapchain_and_framebuffers() {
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

[[nodiscard]] VkSamplerCreateInfo VulkanDevice::build_diffuse_sampler_info() const noexcept {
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

bool VulkanDevice::create_world_skybox_sprite_pipelines() {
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

    // Set 1 UBO layout for SceneFxUniforms (256B dynamic point lights, fog, NightVision, gamma)
    VkDescriptorSetLayoutBinding fx_binding{
        0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr
    };
    VkDescriptorSetLayoutCreateInfo fx_dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &fx_binding};
    if (vkCreateDescriptorSetLayout(device_, &fx_dsl, nullptr, &scene_fx_desc_layout_) != VK_SUCCESS) return false;

    // 1-sampler layout shared by Skybox and Sprites
    VkDescriptorSetLayoutBinding single_binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo s_dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &single_binding};
    if (vkCreateDescriptorSetLayout(device_, &s_dsl, nullptr, &single_tex_desc_layout_) != VK_SUCCESS) return false;

    if (!ensure_scene_fx_resources()) return false;
    return create_graphics_pipelines();
}

bool VulkanDevice::create_graphics_pipelines() {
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
        const std::array<VkDescriptorSetLayout, 2> world_set_layouts = {world_desc_layout_, scene_fx_desc_layout_};
        VkPipelineLayoutCreateInfo lci{
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0,
            static_cast<u32>(world_set_layouts.size()), world_set_layouts.data(), 1, &pc_range
        };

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
                if (ok) {
                    VkPipelineRasterizationStateCreateInfo drs = trs;
                    drs.depthBiasEnable = VK_TRUE;
                    drs.depthBiasConstantFactor = -1.5f;
                    drs.depthBiasSlopeFactor = -1.5f;
                    tgp.pRasterizationState = &drs;
                    tcb.pAttachments = &alpha_att;
                    ok = vkCreateGraphicsPipelines(device_, pipeline_cache_, 1, &tgp, nullptr, &decal_pipeline_) == VK_SUCCESS;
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

} // namespace gsr::rhi::vk_detail

#endif
