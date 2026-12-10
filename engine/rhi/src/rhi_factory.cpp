#include "gsr/rhi/rhi_device.hpp"

#include "gsr/core/log.hpp"
#include "vulkan/vk_device.hpp"

namespace gsr::rhi {

bool is_vulkan_compiled_in() noexcept {
#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
    return true;
#else
    return false;
#endif
}

Result<std::unique_ptr<Device>> create_device(const DeviceCreateDesc& desc) {
    if (desc.backend == BackendType::Null) {
        return create_null_device(desc);
    }

    if (desc.backend == BackendType::Vulkan) {
        return create_vulkan_device(desc);
    }

    // BackendType::Auto -> Prefer Vulkan, fall back gracefully to Null if headless/unavailable.
    if (is_vulkan_compiled_in()) {
        auto vk_res = create_vulkan_device(desc);
        if (vk_res) {
            return vk_res;
        }
        core::log_warn("RHI", "Vulkan initialization failed (" + vk_res.error().message + "); falling back to Null RHI.");
    } else {
        core::log_warn("RHI", "Vulkan SDK was not available at build time; using Null RHI.");
    }

    return create_null_device(desc);
}

} // namespace gsr::rhi
