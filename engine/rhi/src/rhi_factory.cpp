#include <algorithm>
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

TranslucentDrawOrder sort_translucent_back_to_front(
    Vec3 camera_yup,
    std::span<const WorldBatchData> batches
) {
    TranslucentDrawOrder out{};
    struct AlphaEntry {
        std::size_t idx = 0;
        f32 dist_sq = 0.0f;
    };
    std::vector<AlphaEntry> alphas;
    for (std::size_t i = 0; i < batches.size(); ++i) {
        const auto& b = batches[i];
        if (b.blend_mode == 1u) {
            const f32 dx = b.center_yup.x - camera_yup.x;
            const f32 dy = b.center_yup.y - camera_yup.y;
            const f32 dz = b.center_yup.z - camera_yup.z;
            alphas.push_back({i, dx * dx + dy * dy + dz * dz});
        } else if (b.blend_mode == 2u) {
            out.additive_indices.push_back(i);
        }
    }
    std::sort(alphas.begin(), alphas.end(), [](const AlphaEntry& a, const AlphaEntry& b) {
        return a.dist_sq > b.dist_sq;
    });
    out.alpha_indices.reserve(alphas.size());
    for (const auto& a : alphas) {
        out.alpha_indices.push_back(a.idx);
    }
    return out;
}

} // namespace gsr::rhi
