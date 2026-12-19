# Cross-Backend Shaders & Multi-API RHI Specification

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · See [**`RAY_TRACING.md`**](RAY_TRACING.md) for the Hybrid Raster + Compute Inline `RayQuery` & G-buffer contract · Applies to `engine/rhi/` (**Vulkan**, **DirectX 12**, **Apple Metal**, **Null**) and `shaders/`.

## 1. Strict RHI Boundary & Invariants

1. **Zero Graphics-API Leaks:** No `Vk*`, `vk*`, `ID3D12*`, `D3D12_*`, or `MTL*` symbols may appear outside `engine/rhi/src/`. Enforced automatically in `.github/workflows/ci.yml`.
2. **No External Vulkan SDK Dependency:** Vulkan headers (`KhronosGroup/Vulkan-Headers` `v1.3.296`) and function loading (`zeux/volk`) are fetched via CMake. Always `#include <volk.h>` — never `<vulkan/vulkan.h>`. On startup, query `vkEnumerateInstanceVersion` dynamically so Android 8.0–8.1 (`minSdk 26`) Vulkan 1.0 drivers initialize cleanly alongside Vulkan 1.1+ desktop/mobile drivers.
3. **Push-Constant Budget (`<= 128 bytes`):** Mobile Adreno and Mali GPUs only guarantee 128 bytes of push constants (`maxPushConstantsSize = 128`). Every push-constant / root-constant / Metal constant block must enforce `static_assert(sizeof(...) <= 128)`.
4. **Tile-Based Mobile GPU (TBDR) Hygiene:** Transient depth attachments use `StoreOp::DontCare` (`VK_ATTACHMENT_STORE_OP_DONT_CARE` / `MTLStorageModeMemoryless`) so depth stays in on-chip tile SRAM without costly DRAM writebacks.

---

## 2. Canonical Draw & Pipeline Order (All 3 GPU Backends)

Vulkan (`vk_device.cpp`), DirectX 12 (`dx12_device.cpp`), and Apple Metal (`metal_device.mm`) must execute the exact same logical draw order every frame so depth testing, skyboxes, alpha cutouts, translucent glass/sprites, viewmodels, and 2D UI behave identically across Windows, Linux, macOS, and Android:

| Stage | Pipeline / Pass | Depth Test / Write | Blending | Purpose & Key Rules |
| :---: | :--- | :--- | :--- | :--- |
| **1** | **`WorldOpaque`** (`bsp_world`) | `LESS_OR_EQUAL` / **Write ON** | Opaque | Solid BSP walls, floors, ceilings, opaque `!water`, and opaque dynamic `.mdl` entities. **Zero `discard`/`clip()`** in fragment shader so hardware Early-Z / TBDR HSR runs at full rate. |
| **2** | **`WorldAlphaTest`** (`bsp_world_alphatest`) | `LESS_OR_EQUAL` / **Write ON** | Opaque + `alpha < 0.5` discard | `{`-prefixed `rendermode 4` grates, fences, and ladders split into separate `(texture_id, rendermode)` batches at BSP load time, receiving full lightmaps + flashlight. |
| **3** | **`SkyboxOpaque`** (`skybox`) | `LESS_OR_EQUAL` (`z = 1.0`) / **Write OFF** | Opaque | 6-sided GoldSrc TGA skybox cubemap faces (`clamp-to-edge`) filling unoccluded background pixels before any alpha-blended geometry draws. |
| **4** | **`TranslucentAndAdditive`** (`bsp_translucent`, `sprite`, dynamic alpha/additive `.mdl`) | `LESS_OR_EQUAL` / **Write OFF** | Alpha (`SRC_ALPHA, ONE_MINUS_SRC_ALPHA`) or Additive (`SRC_ALPHA, ONE` / `ONE, ONE` alpha) | Back-to-front sorted `rendermode 2` glass/water, `rendermode 5` light cones, translucent/additive dynamic entities/smoke/explosions,bullet decals, and 3D sprites/sparks — never overwritten by skybox. |
| **5** | **`Viewmodel3D`** | Cleared depth / **Write ON** | Opaque / Alpha / Additive | First-person `v_*.mdl` weapon viewmodel rendered after an in-pass depth clear so barrels never clip into nearby walls. |
| **6** | **`Hud2D`** (`hud_2d` alpha & additive) | **Test OFF** / **Write OFF** | Alpha & Additive (`640hud*.spr`) | Orthographic VGUI2 menus, console, radar, kill log, scoreboard, and glowing GoldSrc HUD sprites. |

---

## 3. Cross-Backend Shader Parity Rules

When modifying any shader under `shaders/world/` or `shaders/ui/` (Vulkan GLSL 450 → SPIR-V via `cmake/EmbedSpv.cmake`), mirror the exact math in DirectX 12 HLSL (`engine/rhi/src/dx12/dx12_device.cpp`) and Apple Metal MSL (`engine/rhi/src/metal/metal_device.mm`):

- **Mip-0 Clamped Lightmap Sampling:** Sample the BSP lightmap atlas explicitly at LOD `0` (`textureLod(..., 0.0)` in GLSL, `SampleLevel(..., 0.0f)` in HLSL, `level(0.0f)` in MSL) with a dedicated clamp-to-edge linear sampler to prevent mipmap bleeding across lightmap atlas charts. Shadowed opaque faces in lit BSPs map to the reserved pure-black atlas texel; unlit maps and additive/glass faces fall back to fullbright white.
- **Overbright & `_SRGB` Swapchain Output:** Classic GoldSrc diffuse textures and overbright (`r_overbright`) lightmaps blend directly in gamma space. Never mark WAD3 or lightmap textures as `_SRGB`. If the platform display surface only exposes an `*_SRGB` swapchain format (such as certain Wayland compositors or Android drivers), convert final shader output with `srgb_to_linear()` so hardware linear-to-sRGB writeback produces identical contrast without double-gamma washout.
- **Circular Aspect-Corrected HEV Flashlight (`eval_flashlight`):** Normalize screen/view-space cone radius consistently across aspect ratios and evaluate flashlight contribution on both opaque and translucent `!water` surfaces as well as world geometry and dynamic studio models.
- **Integer / Flag Varyings:** Mark per-vertex integer/bitflag varyings `flat` (GLSL/MSL) / `nointerpolation` (HLSL).
