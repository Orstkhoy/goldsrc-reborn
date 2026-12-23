# Cross-Backend Shaders & Multi-API RHI Specification

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · See [**`RAY_TRACING.md`**](RAY_TRACING.md) for the Hybrid Raster + Compute Inline `RayQuery` & Mobile TBDR G-buffer contract · Applies to `engine/rhi/` (**Vulkan**, **DirectX 12**, **Apple Metal**, **Null**) and `shaders/`.

## 1. Strict RHI Boundary & Invariants

1. **Zero Graphics-API Leaks:** No `Vk*`, `vk*`, `ID3D12*`, `D3D12_*`, `MTL*`, or vendor upscaler symbols may appear outside `engine/rhi/src/`. Enforced automatically in `tools/preflight.py` and `.github/workflows/ci.yml`.
2. **No External Vulkan SDK Dependency:** Vulkan headers (`KhronosGroup/Vulkan-Headers` `v1.3.296`) and function loading (`zeux/volk`) are fetched via CMake. Always `#include <volk.h>` — never `<vulkan/vulkan.h>`. On startup, query `vkEnumerateInstanceVersion` dynamically so Android 8.0–8.1 (`minSdk 26`) Vulkan 1.0 drivers initialize cleanly alongside Vulkan 1.1/1.2+ desktop and mobile drivers.
3. **Push-Constant Budget (`<= 128 bytes`):** Mobile Adreno and Mali GPUs only guarantee 128 bytes of push constants (`maxPushConstantsSize = 128`). Every push-constant / root-constant / Metal constant block must enforce `static_assert(sizeof(...) <= 128)`.
4. **Tile-Based Mobile GPU (TBDR) Hygiene:** Transient depth attachments use `StoreOp::DontCare` (`VK_ATTACHMENT_STORE_OP_DONT_CARE` / `MTLStorageModeMemoryless`) so depth stays in on-chip tile SRAM without costly DRAM writebacks, and mobile RenderPasses stay `<= 4` color attachments (Vulkan Table 50).

---

## 2. Canonical Draw & Pipeline Order (All 3 GPU Backends)

Vulkan (`vk_frame_record.cpp`), DirectX 12 (`dx12_frame_record.cpp`), and Apple Metal (`metal_frame_record.mm`) execute the exact same logical draw order every frame (across both the primary viewport and optional secondary Live PiP Bot Camera sub-viewport `PipCameraDesc`) so depth testing, skyboxes, alpha cutouts, translucent glass/sprites, decals, viewmodels, and scissored 2D UI behave identically across Windows, Linux, macOS, and Android:

| Stage | Pipeline / Pass | Depth Test / Write | Blending | Purpose & Key Rules |
| :---: | :--- | :--- | :--- | :--- |
| **1** | **`WorldOpaque`** (`bsp_world`) | `LESS_OR_EQUAL` / **Write ON** | Opaque | Solid BSP walls, floors, ceilings, opaque `!water`, and opaque dynamic `.mdl` entities. **Zero `discard`/`clip()`** in fragment shader so hardware Early-Z / TBDR HSR runs at full rate. |
| **2** | **`WorldAlphaTest`** (`bsp_world_alphatest`) | `LESS_OR_EQUAL` / **Write ON** | Opaque + `alpha < 0.5` discard | `{`-prefixed `rendermode 4` grates, fences, and ladders split into separate `(texture_id, rendermode)` batches at BSP load time, receiving full lightmaps + flashlight. |
| **3** | **`SkyboxOpaque`** (`skybox`) | `LESS_OR_EQUAL` (`z = 1.0`) / **Write OFF** | Opaque | 6-sided GoldSrc TGA skybox cubemap faces (`clamp-to-edge`) filling unoccluded background pixels before any alpha-blended geometry draws. |
| **4** | **`TranslucentAndAdditive`** (`bsp_translucent`, `sprite`, decals, dynamic alpha/additive `.mdl`) | `LESS_OR_EQUAL` / **Write OFF** | Alpha (`SRC_ALPHA, ONE_MINUS_SRC_ALPHA`) or Additive (`SRC_ALPHA, ONE` / `ONE, ONE`) | Back-to-front sorted `rendermode 2` glass/water, `rendermode 5` light cones, translucent/additive dynamic entities/smoke/explosions, surface-lit `128x128` (`4x4`) procedural impact/blood/spraypaint decals, and 3D sprites/beams/sparks. |
| **5** | **`Viewmodel3D`** | Isolated / Cleared depth / **Write ON** | Opaque / Alpha / Additive | First-person `v_*.mdl` weapon viewmodel rendered after an in-pass depth clear (and *after* RT `hudless_color` composition when `r_rt_mode > 0`) so barrels never clip into walls or smear temporal RT history. |
| **6** | **`Hud2D`** (`hud_2d` alpha & additive + per-batch hardware scissor) | **Test OFF** / **Write OFF** | Alpha & Gamma-Accurate `SPR_ADDITIVE` (`640hud*.spr`) | Orthographic `#11151B` dark-glass VGUI2 menus (with per-batch `HudDrawBatch` `clip_x/y/w/h` hardware scissor clipping, rotation-aware on Android), console, radar, kill log, scoreboard, and 1:1 `640x480`-scaled GoldSrc HUD sprites. |

---

## 3. Cross-Backend Shader Parity Rules

When modifying any shader under `shaders/world/`, `shaders/ui/`, or `shaders/rt/` (Vulkan GLSL → SPIR-V via `cmake/EmbedSpv.cmake`), mirror the exact math in DirectX 12 HLSL (`dx12_shaders.hpp` / `shaders/rt/*.hlsl`) and Apple Metal MSL (`metal_shaders.hpp` / `metal_rt_shaders.hpp`):

- **Mip-0 Clamped Lightmap Sampling:** Sample the BSP 4-style (`0..63`) lightmap atlas explicitly at LOD `0` (`textureLod(..., 0.0)` in GLSL, `SampleLevel(..., 0.0f)` in HLSL, `level(0.0f)` in MSL) with a dedicated clamp-to-edge linear sampler to prevent mipmap bleeding across lightmap atlas charts.
- **Overbright, `_SRGB` Swapchain Output & Gamma-Accurate `SPR_ADDITIVE` HUD:** Classic GoldSrc diffuse textures and overbright (`r_overbright`) lightmaps blend directly in gamma space. When rendering `SPR_ADDITIVE` (`640hud*.spr`) onto an `*_SRGB` swapchain, `hud_2d.frag` converts `srgb_to_linear(col.rgb * col.a)` so GoldSrc amber `(255, 160, 0)` digits and weapon silhouettes retain exact CRT hue and scanline contrast without red-shift or highlight blowout.
- **Adreno/Mali `pow` NaN Safety:** Guard every `pow(base, exp)` across world and RT shaders with `pow(max(base, 1e-6), exp)` so `pow(0.0, y)` never emits `NaN` blocks into bloom or temporal history on mobile drivers.
- **Procedural `128x128` (`4x4` Tile) Surface-Lit Decal Atlas (`build_procedural_decal_atlas_rgba8`):** Rows `0..1` provide material bullet craters (concrete, metal, wood), explosion scorch starbursts, and crimson/arterial blood splatters; Row `2` provides 4 classic GoldSrc `impulse 201` spraypaint stencil emblems (`cl_logo 0..3`).
- **Circular Aspect-Corrected HEV Flashlight (`eval_flashlight`) & `flat` Varyings:** Normalize cone radius consistently across aspect ratios and mark per-vertex integer/bitflag varyings `flat` (GLSL/MSL) / `nointerpolation` (HLSL).
