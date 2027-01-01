# GoldSrc Reborn — Next-Gen Smart Bots & Shared AI Core Design

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Baseline: **`v0.11.x`** (powering CS 1.6, HL1 Deathmatch, Hostage AI, Multiplayer Replicated Bots, and since **`v0.11.7`** the HL1 Campaign characters).

This specification defines the architecture of **`engine/ai/`** (`gsr_ai`) and its `engine/world/` integration, GoldSrc Reborn's shared, zero-allocation C++20 AI core powering Counter-Strike 1.6 tactical bots, Fear-driven Hostage AI, Half-Life 1 Deathmatch arena bots, and everybody who fights in the Half-Life 1 Campaign (soldiers, assassins, guards, aliens, and turrets).

## 1. Three-Layer Architecture

1. **World Bridge (`IAIWorldView` & `MotorOutput` → 1:1 `physics::PlayerMove`):**
   - A read-only query interface (BSP hull traces, `R_LightPoint` ambient stealth, smoke queries, visible targets, pickups, wall-attenuated sounds, hazards) paired with a pure `MotorOutput` / `UserCmd`-equivalent command struct (`view_angles`, `forward_move`, `side_move`, `buttons` including crouch/jump/`+use`).
   - Every bot and CS hostage executes locomotion exclusively through **`physics::PlayerMove`** (`#77`, `#95`) — sharing exact `18u` step-up, standing/crouched Hull-1/Hull-3 (`32x32x72` / `32x32x36`) transitions, water buoyancy & `12s` drowning, ladders, GoldSrc fall damage, and moving `func_plat` / `func_tracktrain` carry with the human player.
2. **Shared AI Core (`engine/ai/`, CMake target `gsr_ai`):** Zero-allocation C++20 modules linking only `gsr_core`, `gsr_formats`, and `gsr_physics`:
   - **`nav_graph`:** BSP floor-grounded navigation graph (`64u` grid step, ceiling-aware multi-height indoor/low-headroom probing, `NavSolidFlags` walkable glass/grate vs. traversable `kDoor` / `kBreakable` / `kPlatform` / `kLadder` / `kLongJump` / `kCrouch` / `kNoHostage` edges, indoor entity & teleporter/ladder seeding, `nudge_corner_clearance()`, Hull 1 + floor-continuity `smooth_path()` string-pulling, decaying team danger heatmaps, in-flight path reservation, budgeted CSR A* solver, and load-time `NavSectorCallout` clustering: `Chokepoint`, `SniperNest`, `CoverCluster`, `HighGround`, `ItemStation`, `Bunker`).
   - **`perception`:** 3-point LOS (head, chest, pelvis aligned to GoldSrc Hull 1/Hull 3 with crouched chest-aim Z normalization `#94`), elliptical forward FOV, foveal/peripheral awareness accumulator, `R_LightPoint` ambient darkness stealth + muzzle-flash/flashlight reveal (`#73`), smoke & flashbang `view_dot` directional blinding, wall-attenuated hearing bus (`ReactionQueue` for unsilenced footsteps, gunfire, and reloads around corners), and damped velocity-driven LKP extrapolation.
   - **`human_motor`:** Critically-damped spring aim, 16-slot tracking-lag ring buffer, Ornstein-Uhlenbeck micro-sway, delayed `punchangle` recoil pull-down, CS counter-strafe gate, 2-iteration projectile velocity-lead + self-splash guard, skill-gated Long Jump & air-strafe, `crouch_cover` during reloads, `interact_obstacle` (`+use` on doors/chargers, fire on breakables, Hull 3 vent crouching, ladder climbing), priority `LookArbiter`, and tiered stuck-recovery FSM.
   - **`utility_ai`:** IAUS Utility AI engine with normalized response curves, Dave Mark's compensation factor, `1.18x` active-action inertia, `min_commit_s` commitment hysteresis, and urgent `InterruptBits`.
   - **`squad_blackboard`:** Delayed team/coalition `ThreatRecord[8]` (`150–350 ms`), anti-pattern `DeathMemoryEntry` (`report_bot_death()` / `is_angle_recently_punished()` so bots avoid dry-peeking punished angles and rotate, flank, or pop-flash first), `TacticalSlot` reservations (`Engage1`, `Engage2`, `Flank`, `GrenadeFlush`, and `Trade` shadow double-peeks `1.5–2.5m` behind `Engage1`), `BarkArbiter`, and the HL1 DM **Bounty Coalition** system.
   - **`personality`:** Condition-Zero-calibrated 4-tier difficulty profiles (`Easy 0` → `Expert 3`, `#94`, configurable via `bot_difficulty` / `bots_difficulty` / `bot_diff`) + aggression, teamwork, eco-discipline, weapon preference, and morale (`-3..+3`).
3. **Game-Mode Adapters, Posed Hitboxes & Shot-Time 3D Ballistics:**
   - **Posed StudioMDL OBB Hitboxes & Shot-Time 3D Raycasts (`#72`, `#73`, `#99`):** Evaluated two-layer `Mdl10Model` bone matrices sync into `CsBot` every frame for per-bone OBB hitgroup raycasting (with `#99` gated shield hitboxes, forearm-to-torso penetration, unarmored leg Kevlar exemption, and CS distance falloff). Bots fire physical 3D shot-time raycasts (`cs_match_bot_ballistics.cpp`) with up to `48u` wallbang penetration, multi-pellet shotgun cones, and teammate/hostage body-blocking — zero RNG `hit_prob` dice rolls.
   - **CS 1.6 Tactical & Hostage AI (`cs_tactical_adapter`, `#95`, `#100`):** Round-aware FullBuy/Eco/ForceBuy economy, dropped-rifle eco scavenging, per-weapon reload timers & finite ammo, `<= 96u` LOS C4 plant/defuse & 1v1 fake-defuse mindgames, utility pop-flash/smoke/HE lineups, and Fear/`PlayerMove` Hostage AI (`Idle`, `Following`, `Hesitant`, `Cowering`, `Rescued`, `Dead`) with hull-padded `func_hostage_rescue` zones, `148u` escort pull-in, and `260u` CT-spawn fallback (`#100`).
   - **HL1 Deathmatch Arena Adapter (`dm_arena_adapter`, `#50`, `#75`):** Authentic 9mm Handgun spawn + scavenging across all **14 HL1 weapons**, physical 3D rockets/bolts/M203/grenades & Gauss/Egon beam ribbons, `func_healthcharger`/`func_recharge` wall-station routing, `crossfire` siren bunker rush, and **Anti-Snowball Bounty Coalition**.
   - **Multiplayer Bot Replication & Lag Compensation (`#75`, `v0.11.4`):** Listen/dedicated servers replicate bots via `MsgType::BotSnapshot (15)` (`slot >= kBotSlotBase`), record 64-tick server bot pose rings for lerped `(0.5 * RTT) + cl_interp` multi-hitgroup lag compensation, and include bots in unified human+bot spectator cycling.
   - **HL1 Campaign Characters (`npc_brain.hpp`, `world_sim_brains.cpp`, `world_sim_places.cpp`, `#202`, `#205`, since `v0.11.7`):** Soldiers, assassins, guards, aliens and turrets use the same perception, aim, `SquadBlackboard` and Utility AI as the deathmatch bots, and walk with the movement of the campaign characters. A squad hears about an enemy `150` to `350 ms` after one member has seen them, and two members shoot at a time. Cover and flanks come from the `NavGraph` on maps without `info_node`. They do not use the Bounty Coalition or anything of Counter-Strike. Still open: an own attack for each alien (`v0.11.8`), and fear, anger and difficulty levels (`v0.11.9`).

## 2. CPU Budget & Multi-Rate Staggering

Target: **`< 0.8 ms/frame`** for 16–32 active bots at 120+ FPS.

| Subsystem | Rate | Scheduling |
| :--- | :--- | :--- |
| Aim Spring, Recoil, `PlayerMove` Locomotion, Stuck Watchdog | 60–100 Hz | Every simulation tick |
| Vision & Wall-Attenuated Hearing Perception | 10 Hz | Staggered across bots (`bot_id % N`) + instant damage/gunfire wake |
| IAUS Utility AI Scoring | 5–10 Hz | Staggered + urgent `InterruptBits` wake |
| Budgeted CSR A* Pathfinding | On demand | `10` + `8` solves/tick with O(1) generation-counter scratch reset |
| Squad Blackboard, Cleared Sectors & Danger Decay | 4 Hz | Shared per-team / per-coalition tick |

## 3. Condition-Zero-Calibrated Difficulty Profiles (`#94`)

Even **Expert (3)** bots require `300–400 ms` on dry peeks due to awareness accumulation, reaction delay, and spring-damper turn physics — challenging and human-paced, never 1-frame 360° aimbots.

| Tier | FOV | Base Reaction | Max Turn Speed | Tracking Lag | Micro-Sway | Burst Size | Head-Aim | Counter-Strafe |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Easy (0)** | 84° | 850–1200 ms | 125–165 °/s | 230–300 ms | 2.5–3.3° | 2–4 | 3% | 10% |
| **Normal (1)** | 100° | 480–680 ms | 215–270 °/s | 145–195 ms | 1.35–1.85° | 3–6 | 14% | 42% |
| **Hard (2)** | 114° | 260–380 ms | 335–405 °/s | 85–125 ms | 0.62–0.92° | 3–5 | 34% | 75% |
| **Expert (3)** | 125° | 160–230 ms | 470–540 °/s | 55–85 ms | 0.25–0.42° | 2–4 | 58% | 95% |

These are the values in `engine/ai/src/personality.cpp`. Update this table when you change them there.

## 4. HL1 Deathmatch — Anti-Snowball Bounty Coalition

Strictly gated to Free-For-All Half-Life 1 Deathmatch (`valve`, never active in Counter-Strike): if a single player or bot builds a runaway lead (`>= 8` total frags with `>= 6` frag lead over second place or an active `>= 5` kill streak), `SquadBlackboard` activates a temporary **Bounty Coalition** (`[BOUNTY]` scoreboard badge, delayed LKP sharing, `Engage1`/`Flank`/`Trade` pincer slots, and truce-coordinated sector sweeps).

## 5. Live Debugging: `bot_debug 0..3`, Live PiP Bot Camera & Rust AI Debug Studio (`F4`)

- **`bot_debug 0..3`:** `1` = HUD bot table + 3D paths/LKP; `2` = nearest-first `NavGraph` edges + danger heatmaps + 3D **Sector Callouts**; `3` = per-bot **AI Brain Inspector** (top-3 IAUS scores, `TacticalSlot`, awareness %, death-memory avoidance); plus `bot_debug_hitboxes 1/2` 12-edge posed OBB wireframes and `bot_pose_freeze 1`.
- **Live PiP Bot Camera (`bot_pip 0/1/2`):** Multi-backend secondary 3D sub-viewport (`PipCameraDesc`) with 1st-person self-culling and local player 3D `.mdl` rendering.
- **Interactive AI Debug Studio (`F4` / `bot_tp` / `bot_cmd`):** Full **Bot Puppeteer** suite (`reload`, `crouch`, `jump`, `shoot`, `altfire`, `use`, `weapon`, `throw`, `plant`, `defuse`, `fake_defuse`, `move_here`, `look_me`, `freeze_pose`) bridged across C-ABI FFI (`gsr_ffi_get_ai_studio_snapshot` / `gsr_ffi_send_ai_studio_command`) and `goldsrc_launcher.exe`.
