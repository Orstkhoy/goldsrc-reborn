# GoldSrc Reborn — Release Roadmap

> Back to [**Documentation Hub (`docs/README.md`)**](README.md) · Full historical release notes live in [**`../CHANGELOG.md`**](../CHANGELOG.md).

This roadmap defines the forward-looking scope, tracked GitHub issues, and acceptance gates for upcoming **`goldsrc-reborn`** releases, followed by a newest-first index of shipped milestones.

> **Engineering Invariants (All Releases):**
> - **Strict RHI Isolation:** Zero `Vk*`, `ID3D12*`, or `MTL*` symbols outside `engine/rhi/src/`.
> - **Mobile & TBDR GPU Safety:** Push constants `<= 128 bytes`, zero `discard` in opaque world shaders (Early-Z / HSR intact), explicit `StoreOp::DontCare` on transient depth attachments, runtime `vkEnumerateInstanceVersion` support (`minSdk 26`).
> - **C++/Rust FFI Lockstep:** `python3 tools/check_ffi_abi.py` must pass on every change.
> - **Zero Proprietary Assets:** Never commit Valve or third-party `.bsp`, `.wad`, `.mdl`, `.wav`, `.spr`, `.pak`, `.dll`, or `.so` files.
> - **Green 5-Job CI Before Every Tag:** Linux Release (Vulkan + X11), Linux Debug (`ASan/UBSan`), Windows (MSVC + DX12/Vulkan + Rust Launcher `--self-test`), macOS (`arm64` Metal), and Android (`arm64-v8a` APK) + all parallel `ctest` suites must pass.

---

## 1. Active & Upcoming Releases

### `v0.11.3` — Android Mobile Ray Tracing, Desktop Parity & Comfortable Touch UI *(Active Milestone)*
**Goal:** Bring the Android (`arm64-v8a`) experience into full visual, audio, asset, and menu parity with Desktop while making mobile Vulkan Ray Tracing work end-to-end and touch controls genuinely comfortable.

- **Deliverables:**
  - **Working Mobile & Desktop Vulkan Ray Tracing:** TBDR-safe `<= 4`-attachment MRT G-buffer pass + compute guide finalizer, pre-transform-aware (`ROTATE_90`/`ROTATE_270`) `hudless_color` swapchain composite prior to crisp native-res 3D viewmodels & 2D HUD, narrow storage-format fallbacks, Adreno/Mali `pow` NaN guards, `O(1)` HDR bloom, and built-in spatial RT render scaling (`50%`–`100%`).
  - **Android Engine, Audio & VFS Parity:** Native NDK `AMediaExtractor`/`AMediaCodec` MP3 decoding, SAF staging & VFS mounting for unextracted `.pak` (`pak0.pak`) and `.zip` HD texture packs, CS 1.6 `hostage_entity` asset preloading, `gsr_engine.cfg` / `gsr_config.cfg` persistence, and direct touch pointer/key forwarding into all in-engine Desktop VGUI2 & 6-tab `#11151B` dark-glass menus.
  - **Comfortable Touch HUD & Launcher Overhaul:** `shortEdges` edge-to-edge display-cutout layout, zero overlap with the `v0.11.1` 1:1 HL1/CS 1.6 HUD, pinned multi-touch `PointerId` tracking, `dp`-scaled thumbstick with auto-sprint, 1–5 direct weapon slot strip, hardware `SensorManager` gyroscope aiming, and full RT/Graphics/HUD/Crosshair/Audio/Save settings parity.

---

### `v0.11.4` — Multiplayer Overhaul & Friends System Removal *(Queued Next After Android)*
**Goal:** Upgrade Multiplayer from experimental to daily-driver HL1 DM & CS 1.6 parity across Desktop and Android while stripping out the custom Friends social layer.

- **Deliverables:**
  - **Delete Friends Social Layer:** Remove `RelayFriendService` / `LocalFriendService`, `FriendsDialogState`, `gsr_identity.json` / `gsr_friends.json`, launcher Friends tabs/buttons, invite toasts, and unauthenticated friend/presence packets in `gsr_relay`.
  - **Authoritative CS 1.6 & HL1 Netcode Parity:** Unified 28-weapon CS + 14-weapon HL1 network replication, server-authoritative CS round lifecycle/economy/buy/C4/hostage sync on both `--host` and `--dedicated`, `(0.5 * RTT) + cl_interp` lag compensation with linear pose interpolation, server-authoritative projectiles & pickups, human spectator cycling, `.bsp` CRC32 + FastDL/chunked map downloads, and same-socket STUN + `RelayForward` NAT fallback in `gsr_relay`.

---

### `v0.12.0` — Playable Half-Life 1 Campaign
**Goal:** Playable end-to-end Half-Life 1 singleplayer campaign (`c0a0`–`c5a1`) built on the shared `gsr_ai` core, with reliable scripted sequences, chapter transitions, and authentic progression.

- **Completed Early-Chapter Foundation (`v0.11.2`):**
  - Shipped [`#37`](https://github.com/Orstkhoy/goldsrc-reborn/issues/37) (`c0a0d` 1:1 tram rider carry), [`#38`](https://github.com/Orstkhoy/goldsrc-reborn/issues/38) (`c0a0e` parented tram cabin door & Barney sequence), and [`#65`](https://github.com/Orstkhoy/goldsrc-reborn/issues/65) (`c1a0d` glass-gated HEV Suit pedestal + `HEV_AAx` boot sequence).
- **Deliverables:**
  - Full `scripted_sequence`, `multisource`, `trigger_changelevel`, `info_landmark`, and cross-chapter `GSR_SAVE_V1` Save/Load parity across `c0a0`–`c5a1`.
  - **Campaign Squad & Monster AI (`gsr_ai`):** Squad-coordinated HECU Marine flanking, grenade flush, and cover use (`HG_*` barks); Scientist and Barney ally follow/wait/combat; and Xen monster behaviors (`monster_headcrab`, `monster_zombie`, `monster_houndeye`, `monster_bullchicken`, `monster_alien_slave`, `monster_alien_grunt`, `monster_gargantua`, `monster_nihilanth`).

---

### `v1.0.0` — Production GoldSrc Replacement
**Goal:** Stable, daily-driver replacement for Xash3D-FWGS across Windows, Linux, macOS, and Android.

- **Deliverables:**
  - End-to-end Half-Life 1 campaign parity, Counter-Strike 1.6 LAN/Internet stability, and retail `.pak` + mod compatibility.
  - Signed Android release APK / AAB pipeline, portable Windows x64 bundle, Linux tarball/AppImage, and macOS Apple Silicon app bundle with automated `SHA256SUMS.txt` verification.
  - Sandboxed **WebAssembly (WASM) Mod API** enabling cross-platform custom mod logic across Desktop and Android `arm64-v8a` without per-OS `.dll`/`.so` recompilation.
  - Published 120+ FPS desktop & mobile benchmark suite and complete modder documentation.

---

## 2. Shipped Milestones Index (Newest First)

Detailed per-release changelogs and fixed issue links are maintained in [**`../CHANGELOG.md`**](../CHANGELOG.md):

| Version | Focus & Key Shipped Capabilities |
| :--- | :--- |
| **`v0.11.2`** | **CS 1.6 Blood/Shooting Feel, Round Respawn/Spawns, Bot Difficulty, Smart Hostage AI, Mouse VGUI2 Buy Menu & HL1 Tram/HEV Fixes (`#37`, `#38`, `#65`, `#78`, `#89`, `#92`–`#96`):** Procedural `128x64` crimson/arterial blood decals + `TraceBleed` projection + bullet tagging + torso flinch + kevlar/headshot audio (`#96`), round-end `PlayerMove` respawn reset & win-streak economy (`#92`), strict T/CT team spawn separation (`#89`), `bots_difficulty` aliases + Condition-Zero difficulty curves + crouched chest-aim fix (`#94`), `monster_scientist` submodels + fear/cower/`PlayerMove` hostage AI (`#95`), mouse-driven CS 1.6 VGUI2 Buy Menu + Quick-Buy footer + Win32 cursor relock (`#93`), nose-forward `models/grenade.mdl` MP5 M203 40mm shells (`#78`), 1:1 `c0a0d` tram carry (`#37`), `c0a0e` parented tram cabin doors (`#38`), `c1a0d` glass-gated HEV Suit pedestal (`#65`), and `<= 1,350`-line preflight gate |
| **`v0.11.1`** | **Exact 1:1 Original HL1/CS 1.6 Player HUD & Modern Dark-Glass Menus / Settings Overhaul (`#90`):** Gamma-accurate sRGB `SPR_ADDITIVE` HUD composition, canonical `640x480` quantized scale (`hud_scale`), top-left `(10, 10)` transient weapon buckets unified across HL1 & 28 CS 1.6 `weapon_*.txt` scripts with HLSDK green/amber inline ammo bars, flashlight & pickup-history HUD, `1024x512` 4x4-supersampled proportional mixed-case font, Vulkan/DX12/Metal 2D scissor clipping, modern `#11151B` dark-glass widget kit (sliders, pill toggles, top-Z dropdowns), fixed 7-row `Mouse` tab + Live Crosshair Preview, and 19-action click-to-rebind `Controls` tab |
| **`v0.11.0.1`** | **Bot `PlayerMove` Physics, Original HL1 HUD/Crosshair/Shift & Hazard Course Hotfix (`#85`–`#87`):** Complete 1:1 bot `physics::PlayerMove` migration (`#77`), in-game VGUI2 `OPTIONS -> VIDEO` `GRAPHICS API (RHI)` selector + config persistence (`#79`), authentic `sprites/weapon_*.txt` + `crosshairs.spr` reticles (`#80`), original Half-Life `640hud1..7.spr` 5-bucket weapon selection UI (`#81`), pre-`item_suit` HEV HUD gating (`#62`), vanilla HL1 Always-Run default + `cl_hl1_shift_mode 0/1/2` & server `sv_allow_sprint` (`#82`), `func_pushable` `+use` pulling & swept player/crate collision (`#63`), and `t0a0d` hologram-safe recessed/moving elevator button activation (`#64`) |
| **`v0.11.0`** | **Hardware Ray Tracing, AI Denoising/Upscalers & Native HD Texture Packs (`#83`):** Optional compute Inline RayQuery RT (`r_rt_mode 0/1/2`) across **DirectX 12** (DXR 1.1 / SM 6.5 DXIL), **Vulkan 1.2+** (`GL_EXT_ray_query` / SPIR-V 1.4), and **Apple Metal** (`MTLAccelerationStructure`); physical BSP light + `func_wall` emissive extraction, shadowed direct lighting & 1-bounce diffuse GI, glossy GGX + glass Fresnel RT reflections, volumetrics, ACES HDR bloom/composite, built-in clean-room **SVGF**, runtime-loaded **NVIDIA Streamline 2.14** (`DLSS-RR`, `DLSS-SR`, `DLSS-G` + `Reflex`/`PCL`, `DLSS 5` hook) and **AMD FidelityFX 2.4** (`FSR 4.1.2`/`3.1.6`, `FG`, `Ray Regeneration`) adapters, VGUI2 & Windows Rust Launcher RT/SDK UI, and native `.zip` HD texture pack VFS mounting (`r_hd_textures 0/1`) + offline GPU upscaler tool ([`specs/RAY_TRACING.md`](specs/RAY_TRACING.md)) |
| **`v0.10.5`** | Smart Bot AI, Hitbox & Live PiP Debugger Overhaul (`#72`–`#75`): Multi-backend `bot_pip 0/1/2` sub-viewport, 1st-person bot self-culling + local player 3D model, posed per-bone StudioMDL OBB hitboxes + `bot_debug_hitboxes` + `bot_pose_freeze`, Bot Puppeteer (`bot_tp`/`bot_cmd` + Rust AI Studio), shot-time 3D raycast ballistics + wallbangs + `R_LightPoint` stealth + `UtilityBrain` execution, actor hull collision + water/drowning/fall/hazard/`func_plat` physics, CS 1.6 C4 LOS/1v1 fake-defuse/hostage A*/per-weapon reload/ammo/eco pickup/Tactical Shield, HL1 DM physical projectiles/beams + wall chargers + `crossfire` siren, and `NetServer`/`NetClient` bot snapshot replication |
| **`v0.10.4`** | GoldSrc Engine Parity Overhaul (`#61`, `#66`–`#70`): GoldSrc VFS search chain + flagged CVars + `Cbuf`/`wait` + live `bind`s, StudioMDL OBB hitboxes/controllers/attachments + BSP30 64-lightstyles/`R_LightPoint` + WAD3 fonts/decals, 23-file modular decomposition (`<= 1,350L`), `sv_physics` + CS 1.6 `FireBullets3` wallbangs/recoil/backstab/NVG, controllable `func_tracktrain`/`func_vehicle` & `func_tank*` turrets, 16 GPU dynamic `dlight_t`s + surface-lit decals + `env_fog` + `cl_righthand 0` + Vulkan/DX12/Metal sRGB parity, `CHAN_*` audio + `room_type` DSP reverb + ADPCM/MP3 music bus + CoreAudio, VGUI2 4-tab Options + MOTD + CS Class/Radio menus + `hud_fastswitch 0`, and Console scrollback/Tab-completion |
| **`v0.10.3`** | Authentic HL1 DM bot scavenging & Dynamic Confidence (`#50`), Hull-3 bot crouching & vent traversal, interactive **AI Debug Studio (`F4`)**, and Hazard Course / campaign fixes (`#39`, `#44`–`#49`: empty-handed spawn, `+0`/`+a` wall lights, spinning bridge wheel, breakable crate debris, firing range, elevator `trigger_changelevel`) |
| **`v0.10.2.3`** | Full-engine architecture hardening across Core/Formats/Physics/Audio/UI, 5-stage RHI/shader pass parity, Smart Bot perception & customization (`#42`), netcode/runtime stability, and Windows/Desktop/Android host fixes |
| **`v0.10.2.2`** | Windows launcher in-process relaunch & `--game=valve` direct launch (`#36`), ceiling-aware indoor & walkable-glass `NavGraph` (`#40`), and tracked Tau Cannon / Gluon Gun loop teardown (`#41`) |
| **`v0.10.2.1`** | Windows Direct FFI ABI fix + `--self-test` + `check_ffi_abi.py`, CS coalition isolation (`#32`), DX12/BSP30 black shadowed lightmap fix (`#33`), `sprites/hud.txt` `d_*` kill log (`#34`), and HL1 DM / bot-kill `TAB` scoreboard (`#35`) |
| **`v0.10.2`** | `NavSectorCallout` map learning, `SquadBlackboard` death memory & `Trade` double-peeks, CS utility lineups, HL1 DM item timers/bunker rush/satchel traps, `bot_debug 1/2/3` Brain Inspector, static MSVC CRT & Launcher Bots tabs |
| **`v0.10.1`** | Jetpack Compose Material 3 Android Launcher, Rust `eframe`/`egui` Windows Launcher (`goldsrc_launcher.exe`), and `gsr_engine_ffi` C-ABI Direct FFI |
| **`v0.10.0.2`** | Full-engine security, RCON/relay, DX12/Metal/Vulkan RHI, Hull 2 physics, and real-time audio hardening pass |
| **`v0.10.0.1`** | Authentic HL1 5-bucket weapon HUD & usable Satchel Charge (`#26`, `#28`), HL1 bot weapon sounds & ALT-fire (`#27`), strict DM Bounty Coalition truce/search (`#30`), and mod-switch bot teardown (`#31`) |
| **`v0.10.0`** | **Next-Gen Smart Bots Overhaul:** Shared C++20 `gsr_ai` core (`NavGraph`, 3-point LOS/FOV/hearing, spring aim, IAUS Utility AI, `SquadBlackboard`), CS 1.6 economy/tactics, HL1 DM Bounty Coalition, and `bot_debug` ([`specs/BOT_AI_DESIGN.md`](specs/BOT_AI_DESIGN.md)) |
| **`v0.9.7` – `v0.9.7.1`** | HL1 DM vanilla loadout & `matUnbreakableGlass` (`#21`–`#23`), spectator 3rd-person PVS (`#24`), MP team spawns (`#25`), CS MP physics/teams & Friend Invites (`#8`), CT Tactical Shield (`#18`), bot C4 (`#19`), slope adhesion (`#20`) |
| **`v0.9.6` – `v0.9.6.3`** | Modern 4-tab dark-slate Launcher, `F10` diagnostic bug reporter + GitHub Issue Forms, high-res Win32 frame limiter (`#14`), surf boosters (`#11`, `#16`), 100 Hz MP `UserCmd` parity (`#6`), and HL1 DM bot combat (`#1`–`#5`) |
| **`v0.9.3` – `v0.9.5`** | Classic VGUI2 Create Server & 5-tab Server Browser, Friends & self-hostable `gsr_relay` ([`specs/FRIENDS_AND_INVITES.md`](specs/FRIENDS_AND_INVITES.md)), neutral multi-game launcher, split configs, 100 Hz fixed-step physics, surf teleporters, and MDL chrome |
| **`v0.9.0` – `v0.9.2`** | Native **DirectX 12** (Windows) and **Apple Metal** (macOS `arm64`) RHI backends, in-settings renderer switcher (`r_backend`), `cl_showfps`, `net_graph 0..3`, live resolutions, and 4-platform automated CI/Release |
| **`v0.8.10` – `v0.8.21`** | Universal `liblist.gam` mod auto-loader, 28-weapon Counter-Strike 1.6 runtime, original VGUI2/`hud.txt` UI, offline CS bots, IMA-ADPCM voice chat, Hazard Course & tram transitions, `DEVICE_LOCAL` VRAM & batched mipmap optimizations |
| **`v0.1.0` – `v0.8.9`** | Clean-room C++20/Vulkan engine foundation: BSP v30 + lightmaps, WAD3, skeletal MDL v10, Hull 1/3 collision + `pm_shared` movement, skyboxes, PVS, CVar console, 3D spatial audio, C-ABI compat bridge, 11 HL1 weapons + viewmodels, UDP multiplayer, and `GSR_SAVE_V1` Save/Load |
