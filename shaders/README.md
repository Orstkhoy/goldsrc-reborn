# Shaders (`goldsrc-reborn`)

`goldsrc-reborn` ships native shaders across all three hardware RHI backends (`Vulkan`, `DirectX 12`, and `Apple Metal`).

For the full 6-stage pipeline draw order, Early-Z opaque vs. `{` alpha-cutout separation, `<= 128 B` push-constant rules, mip-0 lightmap sampling, per-batch 2D hardware scissor clipping, and gamma-accurate `SPR_ADDITIVE` `_SRGB` swapchain composition, see [**`../docs/specs/SHADERS_AND_RHI.md`**](../docs/specs/SHADERS_AND_RHI.md). For the shipped Hybrid Raster + Compute Inline `RayQuery` pipeline (DX12 SM 6.5 DXIL, Vulkan 1.2 SPIR-V 1.4 + Mobile TBDR SPIR-V 1.0 G-buffer passes, and Apple Metal `intersector`), see [**`../docs/specs/RAY_TRACING.md`**](../docs/specs/RAY_TRACING.md).

## Source Locations
- **Vulkan Raster GLSL 450 (`shaders/world/`, `shaders/ui/`):** Compiled to SPIR-V 1.0 at build time via `gsr_compile_shader(...)` in `CMakeLists.txt` (`glslangValidator` or `glslc`, `--target-env vulkan1.0`) and embedded into C++20 `constexpr std::array<uint32_t, N>` headers via `cmake/EmbedSpv.cmake`.
- **Vulkan Mobile TBDR & Desktop RT G-Buffer GLSL 450 (`shaders/rt/rt_gbuffer_*.vert`, `shaders/rt/rt_gbuffer_*.frag`):** Six SPIR-V 1.0 vertex/fragment shaders driving the two Table-50-compliant `<= 4`-MRT G-buffer & `rt_gbuffer_finalize` RenderPasses across Android TBDR and Linux/Windows Vulkan (`vk_rt_gbuffer_pass.cpp`).
- **Vulkan RT Compute GLSL 460 (`shaders/rt/*.comp`):** Compiled to SPIR-V 1.4 (`--target-env vulkan1.2`, `GL_EXT_ray_query`) via `gsr_compile_vk_rt_shader(...)` and `cmake/EmbedSpv.cmake` (`rt_lighting.comp`, `rt_svgf_temporal.comp`, `rt_svgf_atrous.comp`, `rt_composite_debug.comp`, `rt_canary.comp`).
- **DirectX 12 Raster HLSL (`engine/rhi/src/dx12/dx12_shaders.hpp`):** Embedded SM 5.0 HLSL world, skybox, sprite, G-buffer, and scissored 2D HUD shaders compiled via `D3DCompile`.
- **DirectX 12 RT Compute HLSL (`shaders/rt/*.hlsl`):** Compiled offline via Windows SDK `dxc.exe` (`-T cs_6_5`, DXR Tier 1.1 `RayQuery`) via `gsr_compile_dxil_shader(...)` and embedded into C++20 `constexpr std::array<uint8_t, N>` headers via `cmake/EmbedDxil.cmake`.
- **Apple Metal MSL (`engine/rhi/src/metal/metal_shaders.hpp`, `engine/rhi/src/metal/metal_rt_shaders.hpp`):** Native Metal Shading Language raster and `metal::raytracing::intersector` compute RT shaders for the macOS `arm64` Metal backend.
