#pragma once

#include "gsr/core/types.hpp"

#include <string>
#include <string_view>

namespace gsr::rhi {

enum class BackendType {
    Auto,
    Vulkan,
    Null
    // Future backends planned:
    // DirectX12,
    // Metal
};

[[nodiscard]] constexpr std::string_view to_string(BackendType backend) noexcept {
    switch (backend) {
        case BackendType::Auto:   return "auto";
        case BackendType::Vulkan: return "vulkan";
        case BackendType::Null:   return "null";
    }
    return "unknown";
}

enum class TextureFormat {
    Undefined,
    RGBA8_UNorm,
    RGBA8_SRGB,
    BGRA8_SRGB,
    D32_SFloat,
    D24_UNorm_S8_UInt
};

// Explicit load/store ops are essential for Android tile-based GPUs (Adreno/Mali)
// to keep transient depth/MSAA buffers in on-chip tile memory.
enum class LoadOp {
    Load,
    Clear,
    DontCare
};

enum class StoreOp {
    Store,
    DontCare
};

struct ClearColor {
    f32 r = 0.0f;
    f32 g = 0.0f;
    f32 b = 0.0f;
    f32 a = 1.0f;
};

struct Extent2D {
    u32 width = 0;
    u32 height = 0;
};

struct RenderPassDesc {
    Extent2D render_area{};
    LoadOp color_load = LoadOp::Clear;
    StoreOp color_store = StoreOp::Store;
    ClearColor clear_color{0.08f, 0.09f, 0.11f, 1.0f};
    LoadOp depth_load = LoadOp::Clear;
    StoreOp depth_store = StoreOp::DontCare; // Tile-GPU friendly default
    f32 clear_depth = 1.0f;
};

struct DeviceCreateDesc {
    BackendType backend = BackendType::Auto;
    std::string app_name = "GoldSrc Reborn";
    bool enable_validation = true;
    bool prefer_mobile_tile_optimizations =
#if defined(__ANDROID__)
        true;
#else
        false;
#endif
    void* native_window_handle = nullptr; // ANativeWindow* on Android, HWND/wl_surface on Desktop
};

struct DeviceInfo {
    BackendType backend = BackendType::Null;
    std::string adapter_name = "Unknown";
    u32 api_major = 0;
    u32 api_minor = 0;
    bool tile_based_gpu = false;
    bool dynamic_rendering_supported = false;
};

} // namespace gsr::rhi
