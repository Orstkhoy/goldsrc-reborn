# Shaders (`goldsrc-reborn`)

`goldsrc-reborn` ships native shaders across all three hardware RHI backends (`Vulkan`, `DirectX 12`, and `Apple Metal`).

For the full 6-stage pipeline draw order, Early-Z opaque vs. `{` alpha-cutout separation, `<= 128 B` push-constant rules, mip-0 lightmap sampling, and `_SRGB` swapchain output specification, see [**`../docs/specs/SHADERS_AND_RHI.md`**](../docs/specs/SHADERS_AND_RHI.md). For the Hybrid Raster + Compute Inline `RayQuery` pipeline (DX12 SM 6.5 DXIL + Vulkan 1.2 SPIR-V 1.4), see [**`../docs/specs/RAY_TRACING.md`**](../docs/specs/RAY_TRACING.md).

## Source Locations
- **Vulkan Raster GLSL 450 (`shaders/world/`, `shaders/ui/`):** Compiled to SPIR-V 1.0 at build time via `gsr_compile_shader(...)` in `CMakeLists.txt` (`glslangValidator` or `glslc`, `--target-env vulkan1.0`) and embedded into C++20 `constexpr std::array<uint32_t, N>` headers via `cmake/EmbedSpv.cmake`.
- **Vulkan RT Compute GLSL 460 (`shaders/rt/*.comp`):** Compiled to SPIR-V 1.4 (`--target-env vulkan1.2`, `GL_EXT_ray_query`) via `gsr_compile_vk_rt_shader(...)` and `cmake/EmbedSpv.cmake`.
- **DirectX 12 Raster HLSL (`engine/rhi/src/dx12/dx12_shaders.hpp`):** Embedded SM 5.0 HLSL shaders compiled at runtime via `D3DCompile`.
- **DirectX 12 RT Compute HLSL (`shaders/rt/*.hlsl`):** Compiled offline via Windows SDK `dxc.exe` (`-T cs_6_5`, DXR Tier 1.1 `RayQuery`) via `gsr_compile_dxil_shader(...)` and embedded into C++20 `constexpr std::array<uint8_t, N>` headers via `cmake/EmbedDxil.cmake`.
- **Apple Metal MSL (`engine/rhi/src/metal/metal_shaders.hpp`):** Native Metal Shading Language shaders for the macOS `arm64` Metal backend.
