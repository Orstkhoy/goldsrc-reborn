#include <algorithm>
#include <filesystem>
#include <fstream>
#include "gsr/rhi/rhi_device.hpp"

#include "gsr/core/log.hpp"
#include "vulkan/vk_device.hpp"
#include "dx12/dx12_device.hpp"
#include "metal/metal_device.hpp"

namespace gsr::rhi {

bool is_vulkan_compiled_in() noexcept {
#if defined(GSR_HAS_VULKAN) && GSR_HAS_VULKAN
    return true;
#else
    return false;
#endif
}

bool is_dx12_compiled_in() noexcept {
#if defined(GSR_HAS_DX12) && GSR_HAS_DX12
    return true;
#else
    return false;
#endif
}

bool is_metal_compiled_in() noexcept {
#if defined(GSR_HAS_METAL) && GSR_HAS_METAL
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
    if (desc.backend == BackendType::DirectX12) {
        return create_dx12_device(desc);
    }
    if (desc.backend == BackendType::Metal) {
        return create_metal_device(desc);
    }

    // BackendType::Auto -> Prefer native platform GPU backend (Metal on macOS, Vulkan then DX12 on Windows/Linux/Android)
    if (is_metal_compiled_in()) {
        auto mtl_res = create_metal_device(desc);
        if (mtl_res) {
            return mtl_res;
        }
        core::log_warn("RHI", "Metal initialization failed (" + mtl_res.error().message + "); trying fallback RHI.");
    }
    if (is_vulkan_compiled_in()) {
        auto vk_res = create_vulkan_device(desc);
        if (vk_res) {
            return vk_res;
        }
        core::log_warn("RHI", "Vulkan initialization failed (" + vk_res.error().message + "); trying fallback RHI.");
    }
    if (is_dx12_compiled_in()) {
        auto dx_res = create_dx12_device(desc);
        if (dx_res) {
            return dx_res;
        }
        core::log_warn("RHI", "DirectX 12 initialization failed (" + dx_res.error().message + "); falling back to Null RHI.");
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
    thread_local std::vector<AlphaEntry> alphas;
    alphas.clear();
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

std::vector<u8> load_pipeline_cache_bytes(const std::string& path) {
    if (path.empty()) return {};
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) return {};
    const std::streamoff sz = in.tellg();
    if (sz <= 0 || sz > 32 * 1024 * 1024) return {};
    in.seekg(0, std::ios::beg);
    std::vector<u8> bytes(static_cast<std::size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        return {};
    }
    return bytes;
}

bool save_pipeline_cache_bytes(const std::string& path, std::span<const u8> data) {
    if (path.empty() || data.empty()) return false;
    const std::filesystem::path target_path(path);
    const std::filesystem::path tmp_path(path + ".tmp");
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            std::error_code rm_ec;
            std::filesystem::remove(tmp_path, rm_ec);
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp_path, target_path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp_path, rm_ec);
        return false;
    }
    return true;
}

} // namespace gsr::rhi
