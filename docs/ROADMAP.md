# GoldSrc Reborn — Release-by-Release Roadmap

This document defines the exact scope, target modules, and acceptance criteria for every release of **`goldsrc-reborn`** so both human contributors and AI agents can pick up any milestone cleanly and ship incrementally.

> **Engineering Invariants (All Releases):**
> - **Strict RHI Isolation:** Zero `Vk*`, `ID3D12*`, or `MTL*` symbols outside `engine/rhi/src/`.
> - **Mobile GPU Safety:** Push constants `<= 128 bytes`, explicit `StoreOp::DontCare` on transient depth attachments, Vulkan 1.1+ baseline (`minSdk 26`).
> - **Zero Proprietary Assets:** Never commit Valve `.bsp`, `.wad`, `.mdl`, `.wav`, or proprietary `.dll` files. Use clean-room procedural test assets and unit tests.
> - **Green 4-Platform CI Before Every Tag:** Windows (`MSVC + Vulkan + DX12 + Win32`), macOS (`Clang + Metal + Cocoa`), Linux (`GCC + Vulkan + X11`), and Android (`arm64-v8a` APK + Vulkan) + all `ctest` suites must pass.

---

## Shipped Releases

### `v0.1.0` — First Launchable Vulkan Preview *(Shipped)*
- C++20 + CMake modular architecture (`core`, `formats`, `rhi`, `compat`, `runtime`).
- Native Vulkan 1.1+ backend via `KhronosGroup/Vulkan-Headers` + `zeux/volk` (zero SDK/DLL runtime deps).
- Embedded SPIR-V shader pipeline (`glslangValidator` + `cmake/EmbedSpv.cmake`).
- Launchable Windows (`Win32`), Linux (`X11`), and Android (`arm64-v8a` APK) apps rendering a live 3D depth-buffered scene.

### `v0.2.0` — Real GoldSrc BSP v30 World Renderer *(Shipped)*
- Full `BSP v30` geometry, texinfo UV, entity spawn, and `2048x2048` RGB lightmap atlas packer (`engine/formats/src/bsp30.cpp`).
- Full `WAD3` 8-bit paletted texture decoder with `{` alpha-cutout support (`engine/formats/src/wad3.cpp`).
- Batched Vulkan texture + lightmap descriptor pipeline (`shaders/world/bsp_world.*`).
- Desktop WASD fly-cam + `.bsp` drag-and-drop; Android `Open .bsp` SAF picker + dual-thumb controls.

### `v0.3.0` — Playable GoldSrc Physics, MDL10 & Android Folder Picker *(Shipped)*
- Authentic BSP Hull 1 / Hull 3 ClipNode collision (`engine/physics/src/bsp_collision.cpp`).
- Classic GoldSrc `pm_shared` player movement: gravity, friction, 18-unit stair climbing, crouching, wall sliding, and 30 ups air-strafing (`engine/physics/src/player_move.cpp`).
- `MDL v10` studio model parser (`engine/formats/src/mdl10.cpp`), `TGA` decoder (`engine/formats/src/tga.cpp`), animated `!water` UV ripples.
- Original open-source playable `gsr_testchamber.bsp` bundled in every build (`engine/formats/src/test_map_gen.cpp`).
- Android `Game Folder` picker (`ACTION_OPEN_DOCUMENT_TREE`), map list dialog, Jump/Crouch/Walk HUD, live FPS + speed (`ups`) readout.

### `v0.4.0` — Real Skyboxes, Animated Studio Models, Sprites, PVS & Console *(Shipped)*
- 6-sided GoldSrc TGA skybox renderer (`shaders/world/skybox.*`, infinite depth, clamp-to-edge) + procedural Black Mesa desert canyon fallback.
- Animated `MDL v10` RLE `mstudioanimvalue_t` bone decoding + quaternion slerp interpolation + external `*T.mdl` texture pack fallback (`engine/formats/src/mdl10.cpp`).
- `SPR` v2 (`IDSP`) loader + Vulkan additive/alpha camera-facing billboard pipelines (`engine/formats/src/spr.cpp`, `shaders/world/sprite.*`).
- BSP PVS leaf visibility decompression & runtime room culling (`engine/formats/src/bsp30.cpp`).
- Quake/GoldSrc `Console` + `CVar` subsystem (`engine/core/src/cvar.cpp`) with `.cfg` parser, live physics/render CVars, and Android Console dialog + SAF `gfx/env`, `sprites`, `models` scanning.

### `v0.4.1`–`v0.4.2` — Android Pre-Rotation Aspect Ratio Fix & Classic Options *(Shipped)*
- Proper Vulkan surface `preTransform` rotation + swapped swapchain `imageExtent` for true 1:1 square pixels on landscape Android phones.
- GoldSrc Hor+ `default_fov` (`60°–120°`), `sensitivity`, `m_invert_y`, and persisted Android Options menu.

### `v0.5.0` — Low-Latency Spatial Audio & Interactive World Entities *(Shipped)*
- **`gsr_audio` (`engine/audio/`):** RIFF/WAVE PCM (8/16-bit) + GoldSrc `cue` loop decoder, 44.1 kHz 32-voice 3D stereo mixer, native Android AAudio / Windows WaveOut / Linux ALSA / Null backends, plus procedural retro fallbacks.
- **`gsr_world` (`engine/world/`):** Standalone simulation for `func_door`, `func_door_rotating`, `func_button`, `func_plat`, `func_ladder`, `func_water`, `trigger_once`, `trigger_multiple`, `trigger_teleport` + `info_teleport_destination`, `ambient_generic`, live GPU brush animation, and 12-channel GoldSrc dynamic lightstyles (`0..11`).
- **Water, Ladders & Footsteps (`engine/physics/`):** Dynamic solid AABB collision, 3D swimming/buoyancy, ladder climbing, cadence-matched footsteps/jumps/splashes, `E` / Android `USE` button, and Audio Options.

### `v0.6.0`–`v0.6.1` — GoldSrc C-ABI Bridge, 2D HUD & Real Half-Life BSP/WAD3 Fixes *(Shipped)*
- **Server & Client Game Bridges (`engine/compat/`):** Cross-platform `LoadLibrary`/`dlopen` loader, 1024-slot `edict_t` pool, 256 KB string arena, UserMessage dispatch, and `HUD_Redraw` forwarding.
- **Vulkan 2D HUD & Bitmap Font (`engine/ui/`, `shaders/ui/hud_2d.*`):** Single-draw-call pre-rotation-aware 2D HUD + Android lazy background `/valve/` indexing.
- **BSP T-Junction Newell Winding & WAD3 Cache (`v0.6.1`):** Full-polygon Newell normal winding eliminates missing walls on real Half-Life maps (`boot_camp.bsp`, `crossfire.bsp`), and Android WAD caching persists across SAF folder picker lifecycle restarts.

### `v0.7.0` — Playable Weapons, 3D Viewmodels, Health/HEV/Damage, Pickups & Breakables *(Shipped)*
- **5-Weapon Arsenal (`engine/world/src/weapons.cpp`):** Crowbar, 9mm Handgun, .357 Magnum, SPAS-12 Shotgun (6-pellet spread), and MP5 9mm AR with clips, reserve ammo, reloading, recoil kick, walk bobbing, and procedural audio synths.
- **Vulkan Cleared-Depth 3D Viewmodel Pass (Pass 3.5):** Renders authentic `/valve/models/v_*.mdl` animated viewmodels (plus clean-room procedural 3D fallback weapons) without wall clipping inside a single tile-friendly render pass.
- **Working Health, HEV Armor, Damage, Pickups & Breakables:** Fall damage, underwater drowning, `trigger_hurt`, 80% HEV armor absorption, death & respawn, `item_healthkit`, `item_battery`, `weapon_*`/`ammo_*` pickups, `func_healthcharger`/`func_recharge` wall chargers, shootable `func_breakable` crates/glass, and `impulse 101` / `god` commands.
- **Mobile & Desktop Combat Controls + Seamless Skybox:** Android `FIRE`, `RLD`, `WEP` buttons + automatic `/valve/models/v_*.mdl` & weapon WAV preloading; Desktop RMB/Enter Fire, `R` Reload, `1`–`5`/`Q`/Scroll Wheel; fixed GoldSrc skybox face orientation seam (`bk/ft/up/dn/rt/lf`).

### `v0.8.0`–`v0.8.1` — Multiplayer & Authentic Half-Life Starter UI *(Shipped)*
- **Cross-Platform UDP Transport (`engine/net/`):** Non-blocking Winsock2/POSIX UDP sockets, dual-channel reliable/unreliable `NetChannel` with 32-bit ACK history, RTT ping tracking, and automatic multi-fragment reassembly.
- **Authoritative 60 Hz Listen & Dedicated Server (`server.cpp`):** Bit-packed delta-compressed snapshots, lag-compensated Hull-0 hitscan combat, HEV armor/damage/frags/deaths/respawn, LAN broadcast discovery, and standard GoldSrc/Source **`A2S_INFO`** query responses.
- **Client Prediction, Interpolation & 3D Remote Players (`client.cpp`, `vk_device.cpp`):** 64-command client-side prediction + reconciliation, smooth remote player interpolation rendered in a single extra Vulkan draw call (zero render-pass breaks), live Chat, Killfeed, Ping badge, and **`TAB` / Android Scoreboard**.
- **Half-Life PC-Style Starter UI & Persisted `/valve/` Launcher (`v0.8.1`):** Removed the bundled test map from app startup and release packaging; added an authentic Half-Life Main Menu (`NEW GAME` → `c0a0.bsp`, `HAZARD COURSE` → `t0a0.bsp`, `CHAPTERS & MAPS`, `MULTIPLAYER`, `OPTIONS`, `SELECT /valve/ GAME FOLDER`) with persisted Android SAF URI auto-loading, seamless `trigger_changelevel` chapter transitions, and a clean single in-game `MENU` button.

### `v0.8.2` — Campaign World & Rendering Foundations *(Shipped)*
- **Trains, Trams & Map Trigger Logic (`world_simulation.cpp`, `bsp_collision.cpp`, `player_move.cpp`):** Added `func_tracktrain` + `path_track`, `func_train` + `path_corner`, `trigger_auto`, `trigger_relay`, `multi_manager`, `ent_dump`, exact BSP submodel clip-hull collision (`models[N].headnodes[1..3]`), and smooth standing player carry (`PlayerMove::translate_goldsrc`).
- **Translucent & Additive BSP Brushes (`bsp30.cpp`, `bsp_translucent.frag`, `vk_device.cpp`):** Added `rendermode 2` (alpha glass), `rendermode 4` (solid alpha-cutout), and `rendermode 5` (additive light cones) rendered in Pass 2.5 after the skybox with back-to-front alpha sorting.
- **Visible 3D World Pickups (`engine.cpp`, `world_simulation.cpp`):** Static-prop rendering of `/valve/models/w_*.mdl` (with 4×4 colored fallback boxes) that collapse on collection and restore on respawn.
- **Dynamic Impact Sparks & Oriented Bullet Decals (`vk_device.cpp`, `engine.cpp`):** Double-buffered dynamic additive spark sprites with gravity + ricochet audio and a 64-quad oriented bullet-hole decal ring buffer on static world geometry.

### `v0.8.3`–`v0.8.4` — Campaign Polish, NPCs, Save/Load & Physics Fixes *(Shipped)*
- **TrackTrain Yaw-Follow & Smooth Lookahead:** HLSDK `wheels` lookahead interpolation, rotated submodel clip hulls, and rotational player carry on curved tram tracks.
- **Solid Fences, Elevators & Ladders:** Solid collision for `func_wall` / `func_wall_toggle` / `func_conveyor` / `func_pushable` (metal fences, grates, ladder backs) and fixed `func_plat` / `func_platrot` start-at-bottom & hold-at-top behavior.
- **NPCs, External Seqgroups & Save/Load:** `monster_*` NPC spawning with external `*01.mdl`–`*08.mdl` seqgroup loading, hostile AI, friendly `[E] USE` Follow/Wait interaction, authentic per-monster WAV audio, Gordon player model rendering, and `GSR_SAVE_V1` Save/Load (`F6`/`F9`).

### `v0.8.5`–`v0.8.6` — Viewmodel Debugger, PC Menu & Authentic GoldSrc MDL v10 Sequences *(Shipped)*
- **Upgraded Multi-Page PC Menu:** Paginated `LOAD MAP...` browser, `SAVE / LOAD...`, and `SETTINGS & TOOLS...` submenus.
- **Live Viewmodel Debugger:** `vm_debug`, `vm_rot_mode 0..5`, `vm_offset_*`, `vm_pitch/yaw/roll`, `vm_fov`, `vm_dump`, `vm_reset`, and `F7`/`F8` hotkeys.
- **Authentic GoldSrc `mstudioseqdesc_t` Binary Offsets (`v0.8.6`):** Fixed `numframes`, `animindex`, `seqgroup`, and `mstudioseqgroup_t::data` offsets in `mdl10.cpp`, unlocking authentic Half-Life bone animations for all `v_*.mdl` viewmodels, NPCs, and player models.

### `v0.8.7` — FPS Uncapper & Pre-0.9.0 Vulkan Readiness *(Shipped)*
- **FPS Uncapper (`gl_vsync` & `fps_max`):** Dynamic Vulkan swapchain present-mode selection (`VK_PRESENT_MODE_IMMEDIATE_KHR` -> `MAILBOX_KHR` -> `FIFO_KHR` when `gl_vsync 0`), optional sub-millisecond `fps_max` frame pacing, and live toggles in Desktop `SETTINGS & TOOLS...` and Android `Options`.
- **`VkPipelineCache` Disk Persistence:** Loads and saves `gsr_pipeline_cache.bin` across launches for all 9 Vulkan graphics pipelines, eliminating shader hitching (verified with automated round-trip unit tests).
- **Anisotropic Texture Filtering:** Enables `samplerAnisotropy` (up to 8x) on diffuse BSP/model samplers when supported by the GPU for crisp distant textures.

---

### `v0.8.8` — PRE-0.9.0 Completion Gate *(Shipped)*
- **HEV Flashlight & Full 10-Weapon Arsenal + Alt-Fire:** Toggleable HEV spotlight cone in `bsp_world.frag` (`F` / `impulse 100` / Android `FLSH`) with battery drain/recharge, secondary fire (SPAS-12 12-pellet double shot, MP5 M203 explosive grenade, Gauss charged blast), and all 5 remaining HL1 weapons (`weapon_handgrenade`, `weapon_crossbow`, `weapon_rpg`, `weapon_gauss`, `weapon_egon`).
- **RHI Freeze & Legacy Cleanup:** Removed the legacy `v0.1.0` demo cube pipeline (`demo_scene.vert/.frag`, `vertex_buffer_`, `index_buffer_`, `pipeline_`, `pipeline_layout_`) and verified 0 `Vk*` symbol leaks across `engine/runtime/`, `engine/ui/`, and `platform/`.
- **Real PC FPS Look & Desktop Menu Parity:** Locked/hidden-cursor FPS mouse look on Win32 & X11 (`LMB` Fire, `RMB` Alt-Fire, `F` Flashlight, `G` Fullbright, `1`–`0` Weapons, `ESC` Menu) plus `CHAPTERS / MAPS...`, `OPTIONS & TOOLS...`, and `JOIN SERVER (LAN / IP)...` submenus.
- **Android FPS Controls & Dialog Hygiene:** Drag-to-aim while holding `FIRE`, visual left-side thumbstick overlay, `FLSH` HUD button, and lifecycle-safe `showManagedDialog(...)` for all multiplayer/LAN dialogs.
- **Multiplayer Sync Polish:** Automatic `server_map_` loading on `S2C_Accept` and snapshot replication of interactive world brush entities (`func_door`, `func_button`, `func_breakable`, `func_plat`).

### `v0.8.9` — Authentic HL1 Weapons, Projectiles & Landmark Transitions *(Shipped)*
- Authentic Half-Life 1 weapons, alt-fire modes, projectiles (RPG, hand grenade, crossbow bolt, MP5 M203), `path_track` `netname` ("Fire on Pass") gates, and seamless `info_landmark` tram transitions.

### `v0.8.10` — Full-Codebase Hardening & Security Audit Release *(Shipped)*
- **Gameplay, Physics & World:** Fixed explosion/hitscan splash NPC ID mismatch, cross-map save/load state restoration, landmark spawn preservation, passable `func_tracktrain` movement, `func_door` `"angles"`/`"angle"` precedence, NPC line-of-sight & wall/floor collision, `PlayerMove` crease/step/ladder/landing physics, `deserialize_state` bounds validation, and `ent_dump` formatting.
- **Vulkan RHI & Shaders:** Fixed inverted `smoothstep` UB in `bsp_world.frag`, separated flashlight vs. viewmodel muzzle-flash push constant, fixed `vkQueueSubmit` fence-deadlock recovery, guarded in-flight dynamic FX teardown with `wait_idle()`, atomic `VkPipelineCache` persistence with header validation, swapchain format-change render-pass/pipeline recreation, and `bsp_world.hlsl` layout parity.
- **Networking & Multiplayer:** Fixed unreliable delta-snapshot desync via confirmed ACK baselines, capped per-tick `UserCmd` budgets and enforced respawn timer & weapon ownership, prevented `NetChannel` oversized-reliable wedging and sequence-wrap/spoof DoS, fixed client reconciliation velocity preservation (`restore_state_goldsrc`), added client server-timeout detection, and validated/rate-limited `A2S_INFO`.
- **Core, Formats, Audio & Platforms:** Blocked VFS symlink traversal, fixed MDL v10 signed-offset UB & OOM amplification caps, fixed BSP v30 exact `"sky"` matching & `rendermode 4` batch propagation, fixed muted audio voice advancement / Android AAudio device sample rate / Linux ALSA short-write & disconnect recovery, fixed Win32 minimize/focus/COM & X11 focus pointer-warp bugs, and fixed Android JNI Modified UTF-8 sanitization, SAF mod isolation, and LAN-host async race.

### `v0.8.14` — Universal Mod Auto-Loader, MDL-Driven Weapons & Counter-Strike 1.6 Runtime *(Shipped)*
- **Universal Mod Auto-Loader (`engine/formats/include/gsr/formats/mod_manifest.hpp`):** Parses `liblist.gam` (`game`, `fallback_dir`, `startmap`, `mpentity`, `gamedll`) and `sprites/weapon_*.txt`, automatically layering `<mod>/` on top of `/valve/` across Desktop and Android SAF.
- **MDL v10 `mstudioevent_t` Sound Triggers (`mdl10.cpp`):** Parses embedded GoldSrc sequence events (`5004` WAV triggers) and plays authentic reload/clip/bolt sounds directly from `models/v_*.mdl` sequences.
- **Data-Driven `ModArsenal` & Counter-Strike 1.6 Runtime (`engine/world/src/mod_weapons.cpp`):** Full 28-weapon CS 1.6 arsenal (silencers, 3-round burst, dual-stage sniper zoom, knife slash/stab, dynamic crosshair, `$` Buy Menu `B`, `CsRoundManager`) plus automatic `v_*.mdl` weapon discovery for any third-party GoldSrc mod.

### `v0.8.13` — Upgraded Multiplayer & Friends/Invites Architectural Roots *(Shipped)*
- **Game Modes & Match Rules (`engine/net/`):** Added Deathmatch, Team Deathmatch (Red vs. Blue with `mp_friendlyfire` and team scoring), and Co-op modes, configurable `mp_fraglimit` / `mp_timelimit`, intermission + winner banner, automatic `mp_mapcycle` rotation with `MapChange` broadcast, multi-spawn `info_player_deathmatch`/`info_player_coop` anti-telefrag selection, and Spectator mode (`spectate`).
- **Combat, Projectiles & Co-op Sync:** Added networked projectile replication (`ProjectileEvent`), hitmarker confirmation (`HitConfirm` with kill/hit HUD flash & audio), and Co-op NPC state synchronization (`NpcSnapshot`).
- **Networking Polish & Server Admin:** Upgraded client interpolation to a configurable multi-snapshot ring buffer (`cl_interp`) with smooth reconciliation error blending, live `net_graph 1` telemetry HUD, challenge-response handshake (`C2S_GetChallenge`/`S2C_Challenge`), `sv_password`, and RCON (`rcon_password`, `rcon`, `kick`, `ban`, `status`, `mp_restart`, `changelevel`).
- **Multiplayer UI & Chat:** Added in-game chat input bar (`Y` All Chat / `U` Team Chat), team-colored TAB scoreboard (`[RED]`/`[BLU]`/`[SPEC]`), Match HUD bar, and Host Game Lobby configuration.
- **Friends & Invites Roots (`v0.8.14+`):** Published `docs/FRIENDS_AND_INVITES.md` and `engine/net/include/gsr/net/friends.hpp` with `PlayerId`, `FriendRecord`, `PresenceState`, `InviteCode` (`GSR-XXXX-XXXX-XXXX`), `IFriendService`, and `LocalFriendService` + `invite_code` / `join_code` console commands.

### `v0.8.12` — Campaign & Hazard Course Transition, Tram Physics, Range & Entity Overhaul *(Shipped)*
- Fixed `trigger_changelevel` ping-pong lag (`c0a0` <-> `c0a0a`) with exit-gated suppression + transition cooldown, `changetarget` firing, and cross-level `env_global` state persistence.
- Fixed jumping out of moving trams (`func_tracktrain`) via `PlayerMove` base-velocity inheritance on jump and `SV_PushMove`-style moving-solid push resolution.
- Fixed crank + hanging bridge (`t0a0a`) via `momentary_door` `START_OPEN`, `momentary_rot_button` multi-kind/indirect routing with live `frame_delta`, and rotated-hull `func_door_rotating` collision (no more falling through rotated bridges).
- Fixed Weapon Range (`t0a0b2`) and level-change elevators (`t0a0c`) with `button_target`, `trigger_counter`/`game_counter`, multi-input `multisource`, `func_button` `wait=-1`, `func_wall_toggle`, `killtarget`, `func_trackchange`/`func_trackautochange`, and brush-capable `env_render`.
- Added `func_conveyor`, `trigger_push`, `trigger_gravity`, `func_rotating`, `func_pendulum`, `func_breakable` flags/explosions, `func_pushable` trigger/break support, toggleable `trigger_hurt`, looping `ambient_generic` stop handles, `env_explosion`/`env_shake`/`env_fade`/`env_beam`/`env_laser`/`env_spark`, `player_weaponstrip`, smooth `scripted_sequence` walk/run, NPC death triggers, and missing campaign weapon/ammo pickups.

### `v0.8.11` — Hazard Course & Half-Life 1 Campaign Entity Parity *(Shipped)*
- **`sentences.txt`, `scripted_sentence`, `speaker` & Triggered `ambient_generic`:** Added full GoldSrc `sound/sentences.txt` parser and sequential voice clip queue, `speaker` and `scripted_sentence` entities, and proper `ambient_generic` `Start Silent` (`16`), `Not Toggled` one-shot (`32`), and `Play Everywhere` (`1`) handling.
- **Invulnerable Holograms, `env_render` & `scripted_sequence`:** Made `holo.mdl` (`monster_generic`) and `monster_gman` invulnerable, added `env_render` visibility/rendermode control, and added `scripted_sequence` playback (`m_iszIdle`, `m_iszPlay`, `m_fMoveTo`, completion `target`).
- **Long Jump Module (`item_longjump`) & `item_suit`:** Added `item_longjump` (`w_longjump.mdl`) and `item_suit` (`w_suit.mdl`) pickups plus authentic HL1 crouch+forward+jump Long Jump physics (`560` ups forward, `299.33` ups vertical).
- **Elevators, Cranks, Pushables & Master Locks:** Fixed `func_train` stopping at `path_corner` `SF_CORNER_WAITFORTRIG` (`1`) and `func_plat` `SF_PLAT_TOGGLE` (`1`), added `momentary_rot_button` + `momentary_door` + `func_rot_button` crank/valve rotation, `func_pushable` crate pushing, and `multisource` master locks.

### `v0.8.15`–`v0.8.20` — Authentic HL1/CS 1.6 UI, Tactical Bots, Graphics Settings & Fullscreen *(Shipped)*
- Authentic VGUI2/GoldSrc UI loader (`BackgroundLayout.txt`, `GameMenu.res`, `ClientScheme.res`, `sprites/hud.txt`, CS 1.6 Radar, Buy Menu, Team Select, Scoreboard, Voice Chat).
- Animated CS 1.6 bot & hostage `.mdl` models with held `w_*.mdl` weapons, automatic BSP NavGraph A\* pathfinding, difficulty-tuned combat AI, live Graphics Settings menu (`gsr_settings.cfg`), and Win32/X11 borderless fullscreen (`F11` / `Alt+Enter`).

### `v0.8.21` — Major Performance & Optimization Pass *(Shipped)*
- Batched Vulkan texture uploads + hardware `vkCmdBlitImage` mipmaps, `DEVICE_LOCAL` VRAM world buffers, view-frustum culling, cached `.mdl` sequence IDs, dynamic batch merging, zero-alloc MDL10 stack bone evaluation, staggered 13 Hz bot LOS, and `r_speeds 1` live renderer profiler.

### `v0.9.7.1` — Multiplayer, Deathmatch & Spectator Hotfix *(Shipped)*
- **Half-Life 1 Deathmatch Overhaul (🟢 Mostly Playable — `#21`, `#22`, `#23`):** Authentic Crowbar + 9mm Handgun (`17/68`) DM spawn loadout, real HL1 bot weapons & kill-feed names, `sv_cheats 1`-gated `noclip`, indestructible `matUnbreakableGlass` (`rapidcore.bsp`), and CS command isolation (`bot_add_t` / `bot_add_ct`).
- **Spectator 3rd-Person PVS & Multiplayer `host` Fixes (`#24`, `#25`):** Camera-accurate BSP PVS in spectator mode, team-tagged CS 1.6 CT/T spawn points, CS weapon mapping in `NetClient` user commands, and `NetServer::apply_external_damage()` for listen-server host damage/death sync.

### `v0.9.7` — Multiplayer, Friends & CS 1.6 Overhaul *(Shipped)*
- **CS 1.6 Multiplayer Physics, Teams & Launcher Friends (`engine/net/`, `engine/runtime/`, `engine/ui/`, `platform/desktop/main.cpp`):** Synced CS 1.6 `PlayerMoveParams` into `NetServer`, defaulted CS 1.6 servers to team mode with working `M` Team Select, added Launcher **Edit Name**, and fixed Friend Invites (`#8`).
- **CS 1.6 Grenades, Tactical Shield, Buy Menu & HUD (`engine/world/src/mod_weapons.cpp`, `engine/runtime/src/engine.cpp`):** Fixed Flashbang/Smoke grenade throw routing + authentic `w_*.mdl` models, hid Defusal Kit for Terrorists, added CT Tactical Shield (`#18`), and hid `[E] USE` prompt in CS 1.6 (`#17`).
- **Slope Walking & Bot C4 Plant/Defuse (`engine/physics/src/player_move.cpp`, `engine/world/src/cs_match.cpp`):** Added GoldSrc ramp adhesion for walkable slopes (`#20`) and extracted/hardened `step_bot_plant()` / `step_bot_defuse()` (`#19`).

### `v0.9.6.3` — Physics & Map Hotfix *(Shipped)*
- **Windows High-Resolution Frame Limiter (`platform/desktop/main.cpp`):** Replaced coarse Win32 sleep pacing with `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` + spin finish (`#14`).
- **Surf Boosters, `sv_stepsize` & CS 1.6 Acceleration (`engine/physics/`, `engine/world/`, `engine/runtime/`):** Fixed upward `trigger_push` lift & Mario-tower speed cap (`#11`, `#16`), CS 1.6 `sv_accelerate 5.0` (`#11`), and `sv_stepsize` up to `4096` (`#12`).
- **Map & Entity Parity (`engine/world/`):** Fixed `crossfire` nuke `trigger_relay` `triggerstate 0` (`#7`), X/Y-axis `func_door_rotating` drop-gate collision (`#13`), killable `cs_italy` chickens (`#9`), `de_dust2` teammate spawn overlap (`#10`), and bot `trigger_teleport` cage teleportation (`#15`).

### `v0.9.6.2` — Multiplayer Hotfix *(Shipped)*
- **High-FPS Multiplayer Movement & Physics Parity (`engine/runtime/src/engine.cpp`, `engine/net/`):** Replaced per-frame `dt` `UserCmd` sends with a 100 Hz (`10 ms`) fixed-step accumulator and button latching matching GoldSrc `PlayerMove`, fixing movement and physics breakdowns at `240`–`360+` FPS (`#6`).
- **Authentic CS 1.6 & HL1 Remote Player Models (`engine/runtime/src/engine.cpp`):** Resolved per-player CS 1.6 team models (`urban`/`gsg9`/`sas`/`gign` and `terror`/`leet`/`arctic`/`guerilla`) and HL1 `cl_model` through the shared dynamic entity MDL cache instead of hardcoding `gordon.mdl` (`#6`).
- **macOS CI Loopback Test Stability (`tests/core_tests.cpp`):** Stabilized `test_v0813_upgraded_multiplayer` against macOS loopback UDP delivery races and added `test_v0962_multiplayer_hotfix`.

### `v0.9.6.1` — Gameplay Hotfix *(Shipped)*
- Fixed HL1 Deathmatch hitscan bot kills, audible damage feedback, and `/valve/sound/` gunfire/reload/pain audio (`#1`).
- Fixed player & individual bot spawnpoint rotation across `info_player_deathmatch` spawns (`#2`).
- Suppressed `SF_NOTDEATHMATCH` entities and `monster_*` NPCs (stray Barney on `crossfire`) in Deathmatch maps by default via `mp_allowmonsters 0` (`#3`).
- Fixed `ammo_argrenades` / `ammo_mp5grenades` pickups refilling MP5 secondary grenades (`#4`).
- Disabled non-vanilla CS 1.6 crosshair hit/kill indicator by default (`cl_hitmarker 0`) (`#5`).
- Updated `AGENTS.md` with the versioning, release naming, and 4-platform verification workflow.

### `v0.9.6` — Modern Launcher Redesign, Friends Tab, `F10` Bug Reporter & GitHub Issue Forms *(Shipped)*
- **Modern 4-Tab Desktop Launcher & Smooth Anti-Aliased Font (`engine/ui/`, `platform/desktop/main.cpp`):** Upgraded font atlas to a crisp `512x256` smooth anti-aliased stroke atlas; redesigned the Launcher into a full-window dark-slate app with **Library** (hero banner + game cards + Steam auto-detect, `Bundled Test Chamber` removed), **Friends** (profile card, copy tag, inline add/invite code bar, requests, presence cards), **Graphics** (2-column dark-slate cards + reset), and **Bug Report** tabs.
- **In-Game `F10` Bug Reporter & GitHub Infrastructure (`engine/runtime/`, `.github/ISSUE_TEMPLATE/`, `docs/COMPATIBILITY.md`, `CONTRIBUTING.md`):** Captures version, OS, active RHI backend, resolution, map, exact `setpos` coordinates, CVars, and console log to `bug_reports/`; opens pre-filled GitHub Issue URLs; added structured YAML Issue Forms and Compatibility Matrix.
- **Window Title Bar Backend Fix (`platform/desktop/main.cpp`):** Wired Win32/X11 window titles to `Engine::active_backend_display_name()` and Launcher mode instead of hardcoded `[Vulkan]`.

### `v0.9.5` — Neutral Launcher, Split Configs, Mouse Scaling Fix, 100 Hz Physics & 16 HL1/CS 1.6 Fixes *(Shipped)*
- **Neutral Multi-Game Launcher & Split Configs (`platform/desktop/main.cpp`, `engine/ui/`, `engine/runtime/`):** Game-agnostic launcher auto-discovering installed mods (`valve`, `cstrike`, `gearbox`, `bshift`, `tfc`, `liblist.gam`), built-in Launcher Graphics Settings, native per-game UI takeover, clean `Change Game` return, and two-layer config isolation (`gsr_engine.cfg` global vs. `<mod>/gsr_config.cfg` per-game).
- **Fullscreen/Resolution Mouse Coordinate Scaling (`platform/desktop/main.cpp`, `engine/ui/`):** Maps Win32/X11 mouse coordinates into active HUD render resolution and updates HUD extents on resize.
- **100 Hz Fixed-Step GoldSrc Physics (`engine/physics/src/player_move.cpp`):** Fixed `0.01s` physics accumulator with smooth visual interpolation and jump latching for frame-rate-independent movement and surfing.
- **HL1 Campaign, NPCs, Audio, Sprite Weapon HUD & CS 1.6 Spectator (`engine/formats/`, `engine/world/`, `engine/ui/`, `engine/runtime/`):** `MDL v10` `body` bodygroups (4 scientist heads), NPC solid hulls & walking leg animations, `c0a0` tram orientation, `item_suit` pedestal & `c1a0` Barney `multisource` HEV check, eye scanner sounds, `c1a0b` elevator, `c1a0e` button travel, `c1a0c` crystal cart triggers, authentic HL1/CS 1.6 footsteps/jump/land audio, original `sprites/hud.txt` weapon bucket bar, and CS 1.6 Spectator (First-Person / Third-Person Chase / Free Look).

### `v0.9.4` — Major CS 1.6 & HL1 QA Bugfix Pass *(Shipped)*
- **CS 1.6 Surf Teleporters & Grounding (`engine/world/`):** Added `info_target`/`misc_teleporter_dest` destination parsing + yaw application, swept player hull AABB overlap to stop fast surf tunneling (`surf_ski_2`), and `DROP_TO_FLOOR` grounding for world pickups and standing NPCs.
- **MDL Chrome, Projectiles & HUD (`engine/formats/`, `engine/ui/`, `engine/runtime/`):** Implemented GoldSrc `STUDIO_NF_CHROME` sphere-mapped UVs (fixing black `.357` Python & HEV grenade gloves), removed legacy 2D placeholder muzzle flash square, fixed `rpgrocket.mdl`/`crossbow_bolt.mdl` nose-first orientation, and fixed post-death projectile ticking + respawn texture/cache refresh.
- **HL1 Campaign & DM Bots (`engine/world/`, `engine/runtime/`):** Blocked bots on HL1 campaign maps (`c0a*`–`c5a*`, `t0a*`) while enabling full HL1 DM bot AI/combat/respawn (`crossfire`); fixed `c0a0` tram blast doors (`path_track` `message` + ahead-of-train door opening), `c0a0e`/`c1a0` Barney `scripted_sequence` arrival/fallback, and sitting NPC yaw lock.
- **Disconnect & Fullscreen Resolution (`platform/desktop/main.cpp`, `engine/runtime/`):** Added `Engine::unload_world()` for clean `Disconnect` / `Leave Game` return to main menu, and fixed Win32 Fullscreen resolution switching.

### `v0.9.3` — Classic CS 1.6 Create Server, Server Browser, Friends & `gsr_relay` *(Shipped)*
- **Classic CS 1.6 Tabbed Create Server & 5-Tab Server Browser (`engine/ui/src/multiplayer_dialogs.cpp`):** Full VGUI2 `Create Server` (`Server` / `Game` / `CPU Player Options`) and `Find Servers` (`Internet` / `Favorites` / `History` / `LAN` / `Friends`) dialogs with sorting, filtering, persistent Favorites/History (`gsr_favorites.json`, `gsr_history.json`), and GoldSrc + `gsr_relay` master server queries.
- **Finalized Friends, Presence & Invites (`engine/net/src/friends.cpp`, `tools/gsr_relay.cpp`):** Persistent `gsr_identity.json` & `gsr_friends.json`, signed 5-minute invite tokens (`GSR-XXXX-XXXX-XXXXX` / `goldsrc-reborn://join/...`), in-game Friends VGUI2 window, `[F1]`/`[F2]` live invite toast, and zero-dependency self-hostable `gsr_relay` UDP server.
- **DLSS 5 Temporarily Removed:** Experimental Streamline / DLSS 5 integration has been temporarily removed so DirectX 12 runs purely native; neural rendering / DLSS will return in a later milestone.

### `v0.9.0`–`v0.9.2` — Native DirectX 12, Apple Metal & In-Settings Renderer Switcher *(Shipped)*
- **Native DirectX 12 (`engine/rhi/src/dx12/`) & Apple Metal (`engine/rhi/src/metal/`, `platform/desktop/main_macos.mm`):** Full `gsr::rhi::Device` implementations with DXGI 1.6 flip-model tearing, `CAMetalLayer` triple buffering, GPU mipmaps, and automated 4-platform CI & Release packaging.
- **Unified-Memory Fast Path, `cl_showfps 1`, `net_graph 0..3` & Live Resolutions:** Zero-staging Vulkan unified-memory world updates, classic `cl_showfps` + offline/online `net_graph 0..3`, and 8 live resolution presets (`800×600`–`3840×2160`).
- **In-Settings Renderer Selector (`v0.9.1`):** Switch **`AUTO`** / **`DIRECTX 12`** / **`VULKAN`** / **`METAL`** directly in **Settings → Graphics Settings** (`r_backend` persisted in `gsr_settings.cfg`).
- **NVIDIA Streamline DLSS 5 (`v0.9.2`):** Runtime `sl.interposer.dll` / `kFeatureDLSS_NR` bridge on Windows DirectX 12 with offscreen pre-UI scene rendering, fullscreen HLSL depth-reprojection motion vectors (`R16G16_FLOAT`), automatic temporal resets, and in-settings `r_dlss5` toggle.

### `v0.10.2.2` — Multiplayer, Bot NavGraph, Audio & Launcher Hotfix *(Shipped)*
- **Windows Launcher Relaunch & HL1 Direct Launch (`#36`):** Fixed Win32 in-process re-entry teardown (`UnregisterClassW`, Raw Input, timers, cursor), fixed `--game=valve` opening Half-Life's title screen directly instead of the old in-engine launcher, improved inactive tab contrast, and added a 2-launch re-entry check to `--self-test`.
- **Indoor & Walkable-Glass Bot `NavGraph` (`#40`):** Added `NavSolidFlags` walkable glass/door/breakable classification, ceiling-aware low-headroom sweeps, explicit `ladder_volumes()` seeding/linking, indoor entity seeding (`info_node`, teleports, pickups, plats), and nearest-first `collect_debug_edges()` sorting.
- **Tau Cannon ALT & Gluon Gun Audio Loops (`#41`):** Stopped one-shot `'cue '`-marked WAVs from auto-looping infinitely and wired tracked `gauss_charge_voice_` / `egon_beam_voice_` handles with immediate teardown on release, switch, death, menu, or unload.

### `v0.10.2.1` — Bugfix & Stability Hotfix *(Shipped)*
- **Windows Launcher Direct FFI ABI Fix & Safeguards (`platform/windows/launcher/`, `tools/`):** Aligned all 4 `extern "C"` bindings with `engine_ffi.h`, added `--self-test` executed in Windows CI/Release, and added `tools/check_ffi_abi.py` + `tools/bump_version.py`.
- **CS Coalition Isolation & Full Bot Teardown (`#32`):** Strictly gated Bounty Coalition to HL1 DM (`valve`) and cleared bots, `SquadBlackboard`, death memory, and `bot_quota` across unload, map switch, and mod switch.
- **DirectX 12 & BSP30 Lightmap Fix (`#33`):** Mapped shadowed opaque faces in lit BSPs to black (fixing `de_dust2.bsp` slivers), added multi-lightstyle compositing and dynamic atlas height growth, and hardened DX12 `GetCopyableFootprints` + mip-0 clamped lightmap sampling.
- **Authentic Kill Log (`#34`) & Live Scoreboard Updates (`#35`):** Rendered original `sprites/hud.txt` `d_*` weapon + `d_headshot` icons with right-aligned bounds and mod-switch clearing; wired bot kills into sorted scoreboards and enabled the `TAB` scoreboard for Half-Life 1 Deathmatch.

### `v0.10.2` — Smart Bots, Better Paths/NavGraph & Detailed Map Learning *(Shipped)*
- **Anti-Pattern Death Memory & True `Trade` Double-Peeks (`squad_blackboard.*`):** Added `DeathMemoryEntry`, `report_bot_death()`, and `is_angle_recently_punished()` so bots avoid dry-peeking punished angles and rotate, flank, or pop-flash first; added `Trade` shadow-peek coordination (`1.5–2.5m` behind `Engage1`, swinging immediately on damage/death) and rich `BarkEvent` callouts (`Flashing`, `Smoking`, `Rotating`, `Saving`, `BunkerRush`, `TradeSwing`).
- **CS 1.6 Utility Lineups & Clutch Mindgames (`cs_tactical_adapter.*`, `cs_match.cpp`):** Pop-flash LKP/chokepoint corners, smoke high-exposure sniper lanes (`compute_lane_exposure_score()`), HE-flush entrenched corners, fake-defuse vs. stick-defuse based on C4 timer + alive enemy count, and weapon saving when `eco_discipline` deems retake unwinnable.
- **HL1 DM Item Timing, Bunker Rush & Satchel Traps (`dm_arena_adapter.*`, `cs_match.cpp`):** Added `DmItemTimerTracker` for Gauss/Gluon/RPG/100-armor/Medkit respawn timing, `HazardMonitor` `crossfire` siren bunker rush + blast-door button priority, and `weapon_satchel` chokepoint trap placement & remote detonation.
- **Detailed `bot_debug 1/2/3` & Map Learning Inspector (`cs_match.*`):** Level 1 adds Map Learning summary stats; Level 2 adds color-coded `NavGraph` edges, danger heatmap, and labeled Sector Callout pointers (`CHOKE`, `SNIPER`, `COVER`, `BUNKER`, `ITEM`); Level 3 adds the per-bot AI Brain Inspector (top-3 Utility scores, `TacticalSlot`, awareness %, and tactical intent).
- **Windows/Android Launchers:** Statically linked MSVC CRT and added **Bots & AI** configuration UI to both launchers.

### `v0.10.1` — Kotlin Compose Android Launcher & Rust Direct FFI Windows Launcher *(Shipped)*
- **C-ABI Direct FFI (`gsr_engine_ffi`):** Shared library exporting mod probing, headless RHI smoke tests, and in-process desktop launch (`engine_ffi.h`/`engine_ffi.cpp`).
- **Windows Rust Launcher (`platform/windows/launcher/`):** `eframe`/`egui` desktop hub (`goldsrc_launcher.exe`) with Steam auto-discovery, RHI selector, UDP `A2S_INFO` browser, and `gsr.log` Safe Mode recovery.
- **Android Kotlin + Jetpack Compose Launcher (`platform/android/`):** Modular Material 3 Compose UI, Coroutine SAF scanning, Touch Layout Editor, Gamepad/Controller support, and Voice PTT.

### `v0.10.0.2` — Full-Engine Hardening, Security, RHI, Physics & Netcode Hotfix *(Shipped)*
- Cross-engine audit & hardening pass across all 10+ C++20 modules, 4 RHI backends, `gsr_relay`, desktop/Android platforms, and CI/Release workflows.

### `v0.10.0.1` — Smart Bots, Coalition, Weapon Buckets & Satchel Hotfix *(Shipped)*
- Fixed HL1 1–5 weapon bucket keybinds & multi-weapon-per-slot HUD + added usable Satchel Charge (`#26`, `#28`).
- Fixed missing HL1 bot weapon fire sounds (Tau Cannon, Shotgun, Crossbow) and added tactical bot ALT-fire (`#27`).
- Enforced strict DM Bounty Coalition truce out of LOS and during leader respawn + shared cleared-sector cooperative search (`#30`).
- Cleared active bots on game/mod switch, tightened NavGraph hull sweeps + wall-slide/ledge-jump navigation, and upgraded `bot_debug` (`#31`).

### `v0.10.0` — Next-Gen Smart Bots Overhaul *(Shipped)*
- **Shared C++20 AI Core (`engine/ai/`, `gsr_ai`):** Spatial-hashed BSP `NavGraph` (up to `2,400+` nodes, decaying danger heatmaps, CSR A*), 3-point LOS + elliptical FOV + wall-attenuated hearing, critically-damped spring aim with tracking-lag ring buffer & micro-sway, IAUS Utility AI, and delayed `SquadBlackboard` comms (`150–350 ms`).
- **CS 1.6 & HL1 DM Adapters:** Team-aware CS economy planner & distance-banded fire discipline; HL1 DM utility item routing, `trigger_teleport` support, **Anti-Snowball Bounty Coalition**, and live `bot_debug 1`/`2` overlay ([`docs/BOT_AI_DESIGN.md`](BOT_AI_DESIGN.md)).

---

## Upcoming Releases

### `v0.10.3` — Map Vehicles & Mounted Weapons *(Queued)*
- Controllable map vehicles (`func_tracktrain` / `func_traincontrols`, e.g. `subtransit.bsp`) and mounted turrets/cannons (`func_tank`, `func_tankmortar`, `func_tanklaser`, e.g. `crossfire.bsp`).

---

### `v0.11.0` — Playable Half-Life 1 Campaign *(Milestone #3 — Next Up)*
**Goal:** Playable end-to-end Half-Life 1 singleplayer campaign (`c0a0`–`c5a1`) leveraging the `v0.10.0`–`v0.10.2` shared AI core for smarter **HECU Marines, Scientists, Barneys, and Xen monster AI enhancements** alongside full scripted-sequence, trigger, and save/load parity.

- **Deliverables:**
  - Full `scripted_sequence`, `multisource`, `trigger_changelevel`, and chapter-transition reliability across early and late HL1 chapters.
  - **HECU Marines, Scientists, Barneys & Xen Monster AI Enhancements:** Squad-coordinated HECU Marine flanking, grenade flush, and cover use; smarter Scientist and Barney ally following/combat; and Xen monster AI (`monster_headcrab`, `monster_houndeye`, `monster_bullchicken`, `monster_alien_slave`, `monster_alien_grunt`, `monster_nihilanth`) powered by the shared perception, cover, and NavGraph core, plus authentic weapon/HEV/HUD progression.

---

### `v0.12.0` — Modern Visual Enhancements, Upscalers (DLSS / FSR) & Android Handheld Polish
**Goal:** Deliver optional next-gen visuals, cross-vendor upscaling, and flagship Android handheld support.

- **Deliverables:**
  - **Cross-Vendor Upscaling & AA:** DLSS Super Resolution and open-source AMD FSR / CAS sharpening built on the pre-UI + motion-vector pipeline.
  - **Optional Modern Enhanced Visual Mode:** Dynamic flashlight shadow map, optional PBR material pack overrides (`*_norm.png`, `*_rough.png`, `*_metal.png`), and MSAA.
  - **Android Handheld & Mobile Polish:** Android Frame Pacing (**Swappy**) for locked 60/90/120Hz, visual Touch HUD Layout Editor, and full DualSense / Xbox / Backbone controller + gyro aiming.

---

### `v1.0.0` — Production GoldSrc Replacement
**Goal:** Stable, thoroughly tested daily-driver replacement for Xash3D-FWGS across Windows, Linux, and Android.

- **Deliverables:**
  - End-to-end Half-Life 1 singleplayer save/load compatibility & Counter-Strike 1.6 LAN/online stability.
  - Signed Android release APK / AAB pipeline, Windows installer/portable zip, Linux AppImage/tarball.
  - Experimental sandboxed **WebAssembly (WASM) Mod API** so new cross-platform mods run on Android `arm64-v8a` and Desktop without per-platform `.so`/`.dll` recompilation.
  - Full documentation, performance benchmarks (120+ FPS mobile target), and contributor guide.
