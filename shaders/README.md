# Shaders (`goldsrc-reborn`)

All shaders are authored in **HLSL** (Shader Model 6.x) and compiled to **SPIR-V** for the **Vulkan** backend using `dxc` (DirectX Shader Compiler) or `slangc`.

Keeping shaders in HLSL gives us a clean, single-source pipeline today while staying 100% portable if DirectX 12 (`DXIL`) or Metal (`MSL`) backends are added in the future.

## Example Compilation to SPIR-V (Vulkan)

```bash
# Vertex shader
dxc -spirv -T vs_6_0 -E vs_main -fvk-use-dx-layout shaders/world/bsp_world.hlsl -Fo build/bsp_world.vert.spv

# Fragment / Pixel shader
dxc -spirv -T ps_6_0 -E ps_main -fvk-use-dx-layout shaders/world/bsp_world.hlsl -Fo build/bsp_world.frag.spv
```
