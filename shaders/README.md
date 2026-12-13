# Shaders (`goldsrc-reborn`)

`goldsrc-reborn` ships native shaders for all three GPU backends isolated inside `engine/rhi/src/`:

- **Vulkan (`shaders/world/`):** Authored in **GLSL 450** (`.vert` / `.frag`) and compiled at build time via `gsr_compile_shader(...)` in `CMakeLists.txt` using `glslangValidator` or `glslc`, then embedded as `constexpr std::array<uint32_t, N>` headers via `cmake/EmbedSpv.cmake`.
- **DirectX 12 (`engine/rhi/src/dx12/`):** Native HLSL shaders compiled for the Windows DX12 backend.
- **Apple Metal (`engine/rhi/src/metal/`):** Native MSL shaders compiled for the macOS `arm64` Metal backend.

## Adding or Modifying a Vulkan Shader
1. Add or edit the GLSL 450 `.vert` / `.frag` source under `shaders/world/`.
2. Register new shaders with `gsr_compile_shader(...)` in `CMakeLists.txt`.
3. Keep push constant blocks `<= 128 bytes` (`static_assert(sizeof(...) <= 128)`) for Android Mali/Adreno compatibility.
4. Mirror any vertex/uniform layout changes in the DX12 and Metal backends to keep visual parity across all 4 platforms.
