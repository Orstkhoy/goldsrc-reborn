# Shaders (`goldsrc-reborn`)

`goldsrc-reborn` ships native shaders across all three hardware RHI backends (`Vulkan`, `DirectX 12`, and `Apple Metal`).

For the full 6-stage pipeline draw order, Early-Z opaque vs. `{` alpha-cutout separation, `<= 128 B` push-constant rules, mip-0 lightmap sampling, and `_SRGB` swapchain output specification, see [**`../docs/specs/SHADERS_AND_RHI.md`**](../docs/specs/SHADERS_AND_RHI.md).

## Source Locations
- **Vulkan GLSL 450 (`shaders/world/`, `shaders/ui/`):** Compiled to SPIR-V at build time via `gsr_compile_shader(...)` in `CMakeLists.txt` (`glslangValidator` or `glslc`) and embedded into C++20 `constexpr std::array<uint32_t, N>` headers via `cmake/EmbedSpv.cmake`.
- **DirectX 12 HLSL (`engine/rhi/src/dx12/dx12_device.cpp`):** Native HLSL shaders for the Windows x64 DirectX 12 backend.
- **Apple Metal MSL (`engine/rhi/src/metal/metal_device.mm`):** Native Metal Shading Language shaders for the macOS `arm64` Metal backend.
