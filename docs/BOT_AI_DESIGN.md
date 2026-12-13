# GoldSrc Reborn — Next-Gen Smart Bots & Shared AI Core Design (`v0.10.0` / `v0.11.0`)

This specification defines the architecture for **`v0.10.0 — Next-Gen Smart Bots Overhaul`** and the reusable **`engine/ai/`** Shared AI Core that also powers **`v0.11.0 — Playable HL1 Campaign`** (HECU Marines, Scientists, Barneys, and Xen monsters).

## 1. Three-Layer Architecture

1. **World Bridge (`IAIWorldView` & `MotorOutput`)**: A thin, read-only query interface (BSP hull traces, lightmap/smoke queries, visible targets, pickups, sounds, hazards) paired with a pure `MotorOutput` command struct (`view_angles`, `forward_move`, `side_move`, `buttons`). This keeps `gsr_ai` zero-dependency on `gsr_world` and 100% unit-testable with mock worlds.
2. **Shared AI Core (`engine/ai/`, CMake target `gsr_ai`)**: Zero-allocation C++20 modules linking only `gsr_core`, `gsr_formats`, and `gsr_physics`:
   - `nav_graph`: Spatial-hashed NavGraph (`1,500–4,000+` floor-grounded nodes), edge traversal flags, decaying team danger heatmaps, in-flight path reservation, CSR A* solver, and `< 100 ms` load-time cover/sniper/chokepoint heuristics.
   - `perception`: 3-point LOS, elliptical FOV, foveal/peripheral awareness accumulator, lightmap/smoke/muzzle attenuation, wall-attenuated hearing bus (`ReactionQueue`), and damped LKP extrapolation with corner pre-aim.
   - `human_motor`: Critically-damped spring aim, 16-slot tracking-lag ring buffer, Ornstein-Uhlenbeck micro-sway, delayed `punchangle` recoil pull-down, CS counter-strafe gate, projectile velocity-lead + self-splash guard, priority `LookArbiter`, tiered stuck-recovery FSM, and narrow-corridor avoidance suppression.
   - `utility_ai`: IAUS Utility AI engine with normalized response curves, Dave Mark's compensation factor, `1.18x` active-action inertia, `min_commit_sec` + urgent `InterruptBits`, and multi-rate staggered ticking.
   - `squad_blackboard`: Delayed team/squad `ThreatRecord[8]` (`150–350 ms`), `TacticalSlot` reservations (`Engage1/2`, `Flank`, `GrenadeFlush`, `Trade`), `BarkArbiter`, and the HL1 DM **Bounty Coalition** anti-snowball system.
   - `personality`: 4-tier difficulty profiles (Easy → Expert) + aggression, teamwork, eco-discipline, weapon preference, and morale (`-3..+3`).
3. **Mode Adapters (Phase 3 & `v0.11.0`)**:
   - **CS 1.6 Tactical Adapter**: Round-aware Buy/Eco/Force economy, bombsite/hostage objectives, smoke/flash/HE tactics, counter-strafe gunplay, and CS radio barks.
   - **HL1 Deathmatch Arena Adapter**: Two-tier utility item routing (LTG + opportunistic NBG), decoupled `CombatMover`, projectile lead + self-splash guard, `HazardMonitor` (`crossfire` bunker siren), and **Bounty Coalition** anti-snowball teaming against dominant top fraggers.
   - **HL1 Campaign Adapter (`v0.11.0`)**: HECU Marine squad flanking/grenade-flushing with `HG_*` barks, Scientist/Barney follow/cover AI, and Xen creature instincts.

## 2. CPU Budget & Multi-Rate Staggering

Target: **`< 0.8 ms/frame`** for 16–32 active bots at 120+ FPS.

| Subsystem | Rate | Scheduling |
| :--- | :--- | :--- |
| Aim Spring, Recoil, Movement, Stuck Watchdog | 60–100 Hz | Every tick |
| Vision & Hearing Perception | 10 Hz | Staggered across bots (`bot_id % N`) |
| Utility AI Scoring | 5–10 Hz | Staggered + instant `InterruptBits` wake |
| CSR A* Pathfinding | On demand | Capped at 1–2 solves per frame |
| Squad Blackboard & Danger Decay | 4 Hz | Shared per-team / per-coalition tick |

## 3. Human-Like Difficulty Profiles

Even **Expert (3)** bots require `300–400 ms` on dry peeks due to awareness accumulation, reaction delay, and spring-damper turn physics — sharp and challenging, never 1-frame aimbots.

| Tier | FOV | Base Reaction | Max Turn Speed | Tracking Lag | Micro-Sway | Burst Size | Head-Aim | Counter-Strafe |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Easy (0)** | 90° | 420–580 ms | 220–260 °/s | 130–160 ms | 1.3–1.6° | 6–10 | 10% | 20% |
| **Normal (1)** | 102° | 320–420 ms | 300–350 °/s | 105–130 ms | 0.8–1.1° | 4–7 | 28% | 45% |
| **Hard (2)** | 114° | 240–310 ms | 390–440 °/s | 80–105 ms | 0.45–0.65° | 3–5 | 52% | 75% |
| **Expert (3)** | 125° | 180–230 ms | 480–540 °/s | 60–85 ms | 0.25–0.38° | 2–4 | 75% | 95% |

## 4. HL1 Deathmatch — Anti-Snowball Bounty Coalition

In Free-For-All Half-Life 1 Deathmatch, if a single player builds a runaway lead (e.g., `>= 6` frag lead over second place or an active `>= 5` kill streak with `>= 8` total frags), the `SquadBlackboard` activates a temporary **Bounty Coalition**:
- Participating bots treat the runaway leader as the shared high-priority `bounty_target_id`, sharing delayed LKP reports (`150–350 ms`) and reserving `Engage1` / `Engage2` / `Flank` slots to pinch the leader instead of feeding 1-by-1.
- Bots in the coalition apply a temporary truce factor (strongly deprioritizing other coalition bots unless directly fired upon in self-defense) until the bounty target is eliminated or their lead drops below the deactivation threshold.
- Emits `BarkEvent::BountyTarget` for optional HUD/chat callouts.

## 5. Live Debug Overlay (`bot_debug`)

Controlled via the `bot_debug` console variable (`0` = off, `1` = HUD telemetry + active bot paths/LKPs, `2` = + nearby NavGraph nodes, traversal edges, and danger heatmap). Renders via `HudStatusState::debug_lines` and dynamic 3D sprites across Vulkan, DX12, and Metal.
