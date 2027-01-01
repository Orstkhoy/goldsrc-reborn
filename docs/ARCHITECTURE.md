# GoldSrc Reborn — Technical Architecture

> See the [**Documentation Hub (`docs/README.md`)**](README.md) for subsystem specifications ([`specs/BOT_AI_DESIGN.md`](specs/BOT_AI_DESIGN.md), [`specs/SHADERS_AND_RHI.md`](specs/SHADERS_AND_RHI.md), [`specs/RAY_TRACING.md`](specs/RAY_TRACING.md), [`specs/MULTIPLAYER_AND_RELAY.md`](specs/MULTIPLAYER_AND_RELAY.md)).

## 1. Why Rewrite Instead of Patching Xash3D-FWGS?

Xash3D-FWGS is an extraordinary preservation project, but its core inherits a 1990s single-threaded C architecture with global mutable state and OpenGL/GLES2-centric rendering abstractions. Modern GPUs — especially **mobile tile-based GPUs (Adreno, Mali, Xclipse)** and modern desktop APIs — reward a fundamentally different design:

| Area | Classic Xash3D-FWGS | GoldSrc Reborn |
| --- | --- | --- |
| **Graphics API** | OpenGL / GLES2 / GL4ES | Thin `gsr::rhi` with native **Vulkan 1.1/1.2+** (1.0 fallback), **DirectX 12**, **Apple Metal**, and **Null** backends |
| **Ray Tracing & Upscaling** | None | Optional Compute Inline `RayQuery` RT (`r_rt_mode 1/2`), clean-room **SVGF**, and runtime-loaded **NVIDIA Streamline DLSS** & **AMD FidelityFX FSR** adapters ([`specs/RAY_TRACING.md`](specs/RAY_TRACING.md)) |
| **Shaders** | Fixed-function / legacy GLSL | GLSL 450/460 → embedded SPIR-V (Vulkan), HLSL/DXIL (DX12), and MSL (Metal) ([`specs/SHADERS_AND_RHI.md`](specs/SHADERS_AND_RHI.md)) |
| **Threading** | Mostly single-threaded main loop | Deterministic Game Thread + **Job System** (`gsr_core`) & real-time lock-free audio mixing / 16 kHz mic capture |
| **BSP Drawing** | Per-texture/lightmap CPU state sorting | `(texture, rendermode)`-batched world geometry + Early-Z opaque / `{` alpha-test split + PVS culling + 64-lightstyle atlas + `.zip` HD texture packs |
| **AI & Bots** | External metamod/bot DLLs | Native zero-allocation C++20 **Shared AI Core (`gsr_ai`)** + 1:1 `PlayerMove` physics & posed OBB hitboxes ([`specs/BOT_AI_DESIGN.md`](specs/BOT_AI_DESIGN.md)) |
| **Multiplayer** | Legacy Quakeworld/Netchan C globals | Modular C++20 `NetChannel` + authoritative CS 1.6/HL1 `NetServer`, lerped multi-hitgroup lag comp, stateless `GSR-` Room Codes, FastDL, and `gsr_relay` NAT tunneling ([`specs/MULTIPLAYER_AND_RELAY.md`](specs/MULTIPLAYER_AND_RELAY.md)) |
| **Android** | GLES wrapper + legacy JNI glue | `#11151B` Dark-Glass Compose Launcher + Direct VGUI2 Touch + Gyro + Native **Vulkan TBDR RT + SAF `.pak`/`.zip` VFS + NDK `AMediaCodec` MP3** |
| **Game DLLs** | Tightly coupled global pointers | Strictly isolated **C-ABI Compatibility Layer** (`engine/compat`) |

---

## 2. Multi-Backend RHI (`gsr::rhi`) & Hardware Ray Tracing

All GPU calls stay strictly behind `gsr::rhi::Device` (`engine/rhi/include/gsr/rhi/`), isolating backend implementations and optional vendor upscaler adapters cleanly inside `engine/rhi/src/` (see [`specs/SHADERS_AND_RHI.md`](specs/SHADERS_AND_RHI.md) and [`specs/RAY_TRACING.md`](specs/RAY_TRACING.md)):
- **Vulkan (`engine/rhi/src/vulkan/`)**: Loaded dynamically via `volk` (`KhronosGroup/Vulkan-Headers` `v1.3.296`) with zero LunarG SDK requirement — powers **Linux**, **Android** (`minSdk 26`, including 2x `<= 4`-MRT Table-50-compliant Mobile TBDR Ray Tracing G-buffer passes), and optional **Windows** / **macOS (MoltenVK)**.
- **DirectX 12 (`engine/rhi/src/dx12/`)**: Native Windows x64 default backend with `D3D12_HEAP_TYPE_DEFAULT` static VRAM geometry, DXR Tier 1.1 `RayQuery` RT (offline-compiled SM 6.5 DXIL), and runtime renderer switching in the Launcher and VGUI2 Video Options.
- **Apple Metal (`engine/rhi/src/metal/`)**: Native macOS `arm64` default backend (paused until `v1.0.0`, not built in CI) with `MTLStorageModeMemoryless` tile depth, `MTLAccelerationStructure` / `metal::raytracing::intersector` RT, and Cocoa integration.
- **Null (`engine/rhi/src/null/`)**: Headless backend enabling fast automated CI tests (`gsr_core_tests` under Release and Linux Debug `ASan/UBSan`) and `--dedicated` server/relay tooling without a GPU.

### Key `gsr::rhi` Design Principles
- **Explicit Render Passes & Hardware Early-Z**: Every color and depth attachment declares explicit `LoadOp` and `StoreOp`. Opaque BSP geometry contains zero fragment `discard` instructions (separating `{` alpha cutouts into a dedicated alpha-test pipeline), preserving hardware Early-Z and mobile TBDR Hidden Surface Removal while `StoreOp::DontCare` keeps transient depth in tile SRAM.
- **Canonical Skybox-Before-Translucents & Pre-UI RT Composite Order**: Opaque world, alpha-tested cutouts, and opaque dynamic models render before the skybox (`depth = 1.0`), followed by back-to-front translucent/additive world brushes and sprites. When `r_rt_mode > 0`, linear-HDR RT lighting/denoising composites into `hudless_color` *before* crisp native-resolution 3D weapon viewmodels (`v_*.mdl`), Live PiP Bot Cameras, and hardware-scissored 2D GoldSrc/VGUI2 UI.
- **Push Constants `<= 128 bytes`**: Enforced via `static_assert` for universal compatibility with Android Mali and Adreno GPUs.
- **Persistent Pipeline Cache**: Saves `VkPipelineCache` to disk to eliminate gameplay shader-compilation stutter.

---

## 3. Android & Mobile Performance Strategy

1. **Native Vulkan (`minSdk 26`) & Mobile TBDR Ray Tracing:** Queries `vkEnumerateInstanceVersion` dynamically (gracefully running Vulkan 1.0/1.1 raster on older drivers and enabling `VK_KHR_ray_query` inline RT with 2x `<= 4`-attachment TBDR G-buffer passes and spatial RT scaling on Vulkan 1.2+ mobile GPUs).
2. **Pre-Rotation Awareness:** Applies display pre-rotation (`ROTATE_90` / `ROTATE_270` / `ROTATE_180`) in swapchain projection and RT `hudless_color` composition to avoid Android SurfaceFlinger rotation blits.
3. **100 Hz Fixed-Step GoldSrc Physics (`gsr_physics`):** Decouples `PlayerMove` from display refresh rate with smooth visual eye interpolation so jumping, air acceleration, and surfing feel identical at 30, 100, 120, or 1000+ FPS across human players, bots, and hostages.
4. **Layered VFS (Loose Directories + `.pak` + `.zip`/`.pk3` HD Packs + Android SAF):** Mounts retail Half-Life `pak0.pak` archives (`gsrpak://` O(1) map loading), `<mod>_downloads`/`_addon`/`_hd` search chains, `.zip` TrueColor HD texture packs, and Android Storage Access Framework trees transparently through `gsr::core::Vfs`.

---

## 4. Platform Launchers & C-ABI Direct FFI (`gsr_engine_ffi`)

GoldSrc Reborn ships dedicated native platform hosts alongside its shared C++20 engine core:
- **C-ABI Direct FFI (`engine/runtime/include/gsr/runtime/engine_ffi.h`, `engine_ffi.cpp`):** Exports a stable 7-function, 9-struct `extern "C"` boundary (`gsr_ffi_version`, `gsr_ffi_default_launch_options`, `gsr_ffi_probe_mod`, `gsr_ffi_run_headless_smoke`, `gsr_ffi_launch_desktop`, `gsr_ffi_get_ai_studio_snapshot`, `gsr_ffi_send_ai_studio_command`) compiled into `gsr_engine_ffi` (`.dll`/`.so`/`.dylib`) and verified on every build by `python3 tools/check_ffi_abi.py`.
- **Windows Rust Launcher (`platform/windows/launcher/`, `goldsrc_launcher.exe`):** Standalone `eframe`/`egui` desktop hub (plus `F4` interactive **AI Debug Studio** & Bot Puppeteer) linking `gsr_engine_ffi.dll` for Steam Registry/`libraryfolders.vdf` mod discovery, RHI/RT/Upscaler/HD Pack configuration, bot profile setup, `A2S_INFO` server browsing + stateless `GSR-` Room Code joining, headless RHI smoke checks, and `--self-test` CI validation.
- **Desktop Native Hosts (`platform/desktop/`):** Shared menu/CLI/dedicated controller backing Win32 (`platform_win32.cpp`), Linux X11 (`platform_x11.cpp`), and macOS Cocoa/Metal (`main_macos.mm`) with full `MOUSE1..MOUSE5` & wheel parity and native 16 kHz microphone voice capture (`audio_capture_desktop.cpp`).
- **Android Jetpack Compose Host (`platform/android/`):** `#11151B` dark-glass Compose landscape launcher (`LauncherHub`, `LauncherViewModel`, `SafRepository`, `GameHostScreen`, `EngineVguiTouchBridgeLayer`, `GyroAimManager`, `GamepadHandler`, `VoiceCaptureManager`) bridging directly into in-engine VGUI2 menus and `android_main.cpp` via JNI.

---

## 5. GoldSrc Compatibility Boundary (`engine/compat`)

Classic GoldSrc mods expect C function pointer tables (`enginefuncs_t`, `cl_enginefunc_t`, `studio_api_t`) initialized via `GiveFnptrsToDll` followed by `GetEntityAPI2` / `GetEntityAPI`. In `goldsrc-reborn`, those legacy structs live **exclusively** inside `engine/compat` (verified against a clean-room synthetic C-ABI shared library built from `tests/test_game_dll.cpp`) and translate calls into the modern 64-bit/ARM64 C++20 engine core.

---

## 6. Source File Organization & `<= 1,350`-Line Modularity Invariant

Every source/header file across `engine/`, `platform/`, `tools/`, and `tests/` is capped at **`<= 1,350` lines** (`python3 tools/preflight.py --clippy`), and new C++ functions at 300 lines, keeping subsystems modular, easy to navigate, and fast to compile in parallel across all CI jobs:
- **Runtime (`engine/runtime/src/`):** `engine.cpp`, `engine_commands.cpp`, `engine_cs_commands.cpp`, `engine_cs_rounds.cpp` (rounds of Counter-Strike, alone and on a server), `engine_keybinds.cpp`, `engine_world_load.cpp`, `engine_world_assets.cpp`, `engine_lighting_fx.cpp`, `engine_story.cpp` (titles, map music, autosaves), `engine_audio_ui.cpp`, `engine_combat.cpp`, `engine_combat_damage.cpp`, `engine_ballistics.cpp`, `engine_viewmodel.cpp` (first-person animations and weapon sounds), `engine_net_diag.cpp`, `engine_other_players.cpp` (rockets, beams, bullets and blood of the others on a server), `engine_guest_rules.cpp` (what a guest on a server may not do), `engine_remote_mdl_cache.cpp`, `engine_remote_models.cpp`, `engine_npc_fx.cpp` (bullets, grenades and voices of soldiers), `npc_animation.cpp` (picks the animation of a character by its mark in the model), `engine_frame.cpp`, `engine_render.cpp`, `engine_rt_scene.cpp`, `engine_ai_studio.cpp`, `engine_bot_debug.cpp`, `engine_vgui_menus.cpp`, `dialog_controller.cpp`, `engine_mp_features.cpp`, and `engine_ffi.cpp`.
- **World Simulation, Arsenal & Bots (`engine/world/src/`, `engine/ai/src/`):** `world_simulation.cpp` (the step in order), `world_events.hpp` (its kinds, events and small records), `world_sim_interaction.cpp` (use, touch, pickups), `world_sim_npcs.cpp` (walking, whose turn it is), `world_sim_monsters.cpp` (what each `monster_*` is, and how it sees and fights), `npc_brain.hpp` and `world_sim_brains.cpp` (the AI of the deathmatch bots for the characters of the campaign: senses, aim, squads and decisions), `world_sim_places.cpp` (cover, flanks, and ways in the path network of the bots), `world_sim_soldiers.cpp` (how soldiers fight, and what the dead drop), `world_sim_bosses.cpp` (tentacle, Gonarch, Nihilanth), `world_sim_flyers.cpp` (Apache, Osprey, birds), `world_sim_effects.cpp` (bubbles, funnels, soda cans), `world_sim_scripts.cpp` (scripted sequences, `monstermaker`, `trigger_camera` and `player_loadsaved`), `world_sim_water.cpp` (water that rises and falls), `world_sim_zones.cpp` (pushes, belts, gravity and teleports for the engine, the server and its corrections), `world_sim_paths.cpp` (ways around corners along `info_node`, doors that characters open), `world_sim_transitions.cpp` (who and what crosses a level change), `world_sim_story.cpp` (titles, music, autosaves, debris shooters), `world_sim_scenery.cpp` (plants, cockroaches, furniture and lone models), `world_sim_state.cpp`, `world_sim_restore.cpp` (back to the start of a round or to a saved game), `world_sim_load.cpp`, `world_sim_load_brushes.cpp`, `world_sim_doors.cpp` (doors blocked by the player), `world_sim_pushables.cpp`, `world_sim_trains.cpp`, `world_sim_triggers.cpp`, `world_sim_vehicles.cpp`, `weapons.cpp` (all 14 HL1 weapons), `mod_weapons*.cpp` (30 CS 1.6 weapons/equipment), `cs_spread.cpp` (accuracy of the CS 1.6 guns), `weapon_anim.cpp` (viewmodel sequences, third-person poses, sound variants), `hl1_dm_bot_weapons.cpp`, and `cs_match*.cpp` (14 modular files for nav, DM, objectives, tactical, puppeteer and the bots: `cs_match_bots.cpp` runs their step in order, with senses, decisions, combat, locomotion, physics and ballistics in `cs_match_bot_*.cpp`), backed by `engine/ai/src/`.
- **Networking & Audio (`engine/net/src/`, `engine/audio/src/`):** `udp_socket.cpp`, `netchan.cpp`, `server.cpp`, `server_gameplay.cpp`, `server_cs_rules.cpp`, `server_projectiles.cpp`, `client.cpp`, `client_transfer_relay.cpp`, `relay_server.cpp`, `server_list_store.cpp`, plus header-only `invite_code.hpp`, `net_weapons.hpp`, and `voice.hpp`; `audio_engine.cpp`, `audio_dsp.cpp`, `audio_capture_desktop.cpp`, `wav.cpp`, and `mp3_decode.cpp`.
- **UI (`engine/ui/src/`):** `ui_font.cpp`, `ui_widgets.cpp`, `hud_renderer.cpp`, `hud_goldsrc.cpp`, `hud_hl1_weapons.cpp`, `hud_menus.cpp`, `multiplayer_dialogs.cpp`, `vgui_options_menus.cpp`, and `rt_options_model.cpp`.
- **Desktop Host (`platform/desktop/`):** `main.cpp`, `desktop_common.hpp`, `desktop_menu.cpp`, `desktop_menu_actions.cpp`, `platform_win32.cpp`, `platform_x11.cpp`, `replay_playback.cpp` (`--replay`), `play_recorder.cpp` (`--record`), `main_macos.mm`, and `macos_menu.mm`.
- **Developer Tools (`tools/`):** `gsr_relay.cpp`, `export_testmap.cpp` (writes the test chamber as a map file) and `qa_worker/` (`gsr_qa_worker`, the windowless engine that [`goldsrc-gym`](https://github.com/Orstkhoy/goldsrc-gym) plays).
