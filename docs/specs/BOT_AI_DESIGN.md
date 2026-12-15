# GoldSrc Reborn — Next-Gen Smart Bots & Shared AI Core Design

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Baseline: **`v0.10.2.2`** (powering CS 1.6, HL1 Deathmatch, and upcoming **`v0.11.0`** HL1 Campaign NPCs).

This specification defines the architecture of **`engine/ai/`** (`gsr_ai`), GoldSrc Reborn's shared, zero-allocation C++20 AI core powering Counter-Strike 1.6 tactical bots, Half-Life 1 Deathmatch arena bots, and future Half-Life 1 Campaign squad/monster AI (HECU Marines, Scientists, Barneys, and Xen creatures).

## 1. Three-Layer Architecture

1. **World Bridge (`IAIWorldView` & `MotorOutput`):** A read-only query interface (BSP hull traces, lightmap/smoke queries, visible targets, pickups, wall-attenuated sounds, hazards) paired with a pure `MotorOutput` / `UserCmd`-equivalent command struct (`view_angles`, `forward_move`, `side_move`, `buttons` including crouch/jump/`+use`). Keeps `gsr_ai` zero-dependency on `gsr_world` and 100% unit-testable with synthetic worlds.
2. **Shared AI Core (`engine/ai/`, CMake target `gsr_ai`):** Zero-allocation C++20 modules linking only `gsr_core`, `gsr_formats`, and `gsr_physics`:
   - **`nav_graph`:** BSP floor-grounded navigation graph (`64u` grid step, ceiling-aware multi-height indoor/low-headroom probing, `NavSolidFlags` walkable glass/grate vs. traversable `kDoor` / `kBreakable` / `kPlatform` / `kLadder` / `kLongJump` / `kCrouch` edges, indoor entity & teleporter/ladder seeding, `nudge_corner_clearance()`, Hull 1 + floor-continuity `smooth_path()` string-pulling, decaying team danger heatmaps, in-flight path reservation, budgeted CSR A* solver, and load-time `NavSectorCallout` clustering: `Chokepoint`, `SniperNest`, `CoverCluster`, `HighGround`, `ItemStation`, `Bunker`).
   - **`perception`:** 3-point LOS (head, chest, pelvis aligned to GoldSrc Hull 1), elliptical forward FOV, foveal/peripheral awareness accumulator, lightmap/smoke/muzzle-flash attenuation, flashbang `view_dot` directional blinding, wall-attenuated hearing bus (`ReactionQueue` for unsilenced footsteps, gunfire, and reloads around corners), and damped LKP extrapolation with corner pre-aim.
   - **`human_motor`:** Critically-damped spring aim, 16-slot tracking-lag ring buffer, Ornstein-Uhlenbeck micro-sway, delayed `punchangle` recoil pull-down, CS counter-strafe gate, 2-iteration projectile velocity-lead + self-splash guard, skill-gated Long Jump & air-strafe, `crouch_cover` during reloads, `interact_obstacle` (`+use` on doors, fire on breakables, Hull 3 vent crouching, ladder climbing), priority `LookArbiter`, and tiered stuck-recovery FSM.
   - **`utility_ai`:** IAUS Utility AI engine with normalized response curves, Dave Mark's compensation factor, `1.18x` active-action inertia, `min_commit_s` commitment hysteresis, and urgent `InterruptBits`.
   - **`squad_blackboard`:** Delayed team/coalition `ThreatRecord[8]` (`150–350 ms`), anti-pattern `DeathMemoryEntry` (`report_bot_death()` / `is_angle_recently_punished()` so bots avoid dry-peeking punished angles and rotate, flank, or pop-flash first), `TacticalSlot` reservations (`Engage1`, `Engage2`, `Flank`, `GrenadeFlush`, and `Trade` shadow double-peeks `1.5–2.5m` behind `Engage1`), `BarkArbiter` (`Flashing`, `Smoking`, `Rotating`, `Saving`, `BunkerRush`, `TradeSwing`), and the HL1 DM **Bounty Coalition** system.
   - **`personality`:** 4-tier difficulty profiles (Easy → Expert) + aggression, teamwork, eco-discipline, weapon preference, and morale (`-3..+3`) configurable via console and the Windows Rust / Android Compose **Bots & AI** tabs.
3. **Game-Mode Adapters:**
   - **CS 1.6 Tactical Adapter (`cs_tactical_adapter`):** Round-aware FullBuy/Eco/ForceBuy economy, bombsite/hostage objectives, LKP/chokepoint pop-flashes, high-exposure sniper-lane smokes (`compute_lane_exposure_score()`), entrenched-corner HE flushes, fake-defuse vs. stick-defuse C4 mindgames, weapon saving on unwinnable retakes, and CS radio barks.
   - **HL1 Deathmatch Arena Adapter (`dm_arena_adapter`):** Two-tier utility item routing + `DmItemTimerTracker` (Gauss, Gluon, RPG, 100-armor, Medkit respawn timing), decoupled `CombatMover`, tactical ALT-fire (double-barrel SPAS-12, MP5 M203, charged Tau Cannon, scoped Crossbow), `weapon_satchel` chokepoint traps & remote detonation, `HazardMonitor` (`crossfire` airstrike siren bunker rush + blast-door button priority), and **Anti-Snowball Bounty Coalition**.
   - **HL1 Campaign Adapter (`v0.11.0`):** HECU Marine squad flanking/grenade-flushing with `HG_*` barks, Scientist/Barney follow/cover AI, and Xen creature instincts.

## 2. CPU Budget & Multi-Rate Staggering

Target: **`< 0.8 ms/frame`** for 16–32 active bots at 120+ FPS.

| Subsystem | Rate | Scheduling |
| :--- | :--- | :--- |
| Aim Spring, Recoil, Motor Execution, Stuck Watchdog | 60–100 Hz | Every simulation tick |
| Vision & Wall-Attenuated Hearing Perception | 10 Hz | Staggered across bots (`bot_id % N`) + instant damage/gunfire wake |
| IAUS Utility AI Scoring | 5–10 Hz | Staggered + urgent `InterruptBits` wake |
| Budgeted CSR A* Pathfinding | On demand | Capped per tick with O(1) generation-counter scratch reset |
| Squad Blackboard, Cleared Sectors & Danger Decay | 4 Hz | Shared per-team / per-coalition tick |

## 3. Human-Like Difficulty Profiles

Even **Expert (3)** bots require `300–400 ms` on dry peeks due to awareness accumulation, reaction delay, and spring-damper turn physics — sharp and challenging, never 1-frame 360° aimbots.

| Tier | FOV | Base Reaction | Max Turn Speed | Tracking Lag | Micro-Sway | Burst Size | Head-Aim | Counter-Strafe |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Easy (0)** | 90° | 420–580 ms | 220–260 °/s | 130–160 ms | 1.3–1.6° | 6–10 | 10% | 20% |
| **Normal (1)** | 102° | 320–420 ms | 300–350 °/s | 105–130 ms | 0.8–1.1° | 4–7 | 28% | 45% |
| **Hard (2)** | 114° | 240–310 ms | 390–440 °/s | 80–105 ms | 0.45–0.65° | 3–5 | 52% | 75% |
| **Expert (3)** | 125° | 180–230 ms | 480–540 °/s | 60–85 ms | 0.25–0.38° | 2–4 | 75% | 95% |

## 4. HL1 Deathmatch — Anti-Snowball Bounty Coalition

Strictly gated to Free-For-All Half-Life 1 Deathmatch (`valve`, never active in Counter-Strike): if a single player or bot builds a runaway lead (`>= 8` total frags with `>= 6` frag lead over second place or an active `>= 5` kill streak), `SquadBlackboard` activates a temporary **Bounty Coalition**:
- Participating bots treat the runaway leader as the shared `bounty_target_id`, exchanging delayed LKP sightings (`150–350 ms`) and reserving `Engage1` / `Engage2` / `Flank` / `Trade` slots to pinch the leader rather than feeding 1-by-1.
- When the leader is out of sight, coalition bots enforce a strict truce and coordinate cooperative sector sweeps via `report_cleared_sector` / `is_sector_recently_cleared`, committing cleanly to unvisited sector callout waypoints without thrashing until LKP is re-established.
- Emits `BarkEvent::BountyTarget` and displays `[BOUNTY]` + an active coalition banner on the HL1 DM `TAB` scoreboard until the leader is eliminated or falls below the deactivation threshold.

## 5. Live 4-Level Debug & Map-Learning Inspector (`bot_debug 0..3`)

Controlled via `bot_debug` in the console or Launcher **Bots & AI** settings and rendered identically across Vulkan, DirectX 12, and Metal:
- **`bot_debug 0`:** Off.
- **`bot_debug 1`:** HUD bot telemetry table (up to 16 bots: weapon, speed, tactical state, coalition cleared-sector count), Map Learning summary stats, overhead status beacons, active 3D bot path breadcrumbs, and LKP markers.
- **`bot_debug 2`:** Level 1 + nearest-first color-coded `NavGraph` traversal edges (`kLadder`, `kDoor`, `kBreakable`, `kCrouch`, `kLongJump`, `kDrop`), team danger heatmap coloring, and 3D labeled **Sector Callout** pointers (`CHOKE`, `SNIPER`, `COVER`, `BUNKER`, `ITEM`).
- **`bot_debug 3`:** Level 2 + per-bot **AI Brain Inspector** displaying top-3 IAUS Utility scores, active `TacticalSlot`, target awareness %, death-memory avoidance state, and current motor/tactical intent.
