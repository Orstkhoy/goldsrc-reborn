# Pre-Release Playtest Checklist

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Paired with [**Release Playbook (`RELEASE_PLAYBOOK.md`)**](RELEASE_PLAYBOOK.md).

Run this 6-part smoke checklist before cutting any `v0.10.x` or `v0.10.x.y` release tag.

## 1. Windows Rust Launcher & Desktop Host Startup
- [ ] `goldsrc_launcher.exe --self-test` exits `0` cleanly (FFI version match, headless Null RHI smoke, and 2-launch re-entry check).
- [ ] Steam Half-Life (`valve`, including unextracted `pak0.pak` installs) and Counter-Strike 1.6 (`cstrike`) auto-discover in **Library** without UI stalls on mouse movement.
- [ ] Launching Half-Life (`--game=valve`), exiting to Desktop/Launcher, and relaunching CS 1.6 (`--game=cstrike`) opens each game's native title screen directly and switches **DirectX 12 / Vulkan / Metal** cleanly.
- [ ] **Server Browser** LAN discovery probes localhost/LAN without aborting on Windows `WSAECONNRESET` (`10054`), and **Bots & AI** settings (`bot_quota`, `bot_difficulty`, `bot_debug`) apply on launch.

## 2. Half-Life 1 Deathmatch (`valve` — `crossfire.bsp` & `rapidcore.bsp`)
- [ ] Player spawns with vanilla **Crowbar + 9mm Handgun (`17/68`)** across rotating `info_player_deathmatch` points; no stray campaign NPCs (`monster_barney`) appear; `1`–`5` multi-weapon bucket HUD and `TAB` scoreboard (`BOT` / `[BOUNTY]`) render properly.
- [ ] Tau Cannon ALT-charge and Gluon Gun beam loops stop immediately on fire release, weapon switch, ammo depletion, death, console/menu open, or map unload (`#41`).
- [ ] Bots respect forward FOV (cannot see players silently behind them), react and turn toward unsilenced footsteps/gunfire around corners, traverse indoor corridors/walkable glass/doors/ladders, and execute calm cooperative sector sweeps when Bounty Coalition activates (`#40`, `#42`).
- [ ] `rapidcore.bsp` `matUnbreakableGlass` stays intact, Satchel Charges place (`RMB`/`LMB`) and detonate cleanly, and `crossfire.bsp` airstrike button triggers bunker rush and shuts off post-blast `trigger_hurt`.

## 3. Counter-Strike 1.6 Offline & Surf (`cstrike` — `de_dust2.bsp` & `surf_ski_2.bsp`)
- [ ] `Shift` silent-walks (`52%` speed, silent footsteps), `cl_hitmarker` defaults to `0`, `B` Buy Menu and `M` Team Select accept both keyboard (`1`–`8`, `0`) and mouse/touch clicks, and `d_*` `sprites/hud.txt` kill feed icons right-align without overlapping spectator banners.
- [ ] `bot_debug 1`, `bot_debug 2` (nearest-first indoor edges + Sector Callouts), and `bot_debug 3` (per-bot AI Brain Inspector) render across Vulkan, DX12, and Metal without frame spikes at 16–32 bots.
- [ ] Surf air-acceleration (`sv_accelerate 5.0`), booster ramps, and swept `trigger_teleport` jails behave identically at 60 FPS and 240+ FPS.

## 4. Half-Life 1 Campaign & Hazard Course Smoke (`t0a0`, `c0a0`–`c1a0e`)
- [ ] `t0a0` Hazard Course: Gina hologram `sentences.txt` voice queue, crouch/long-jump module, ladders, water swimming, crank bridge (`t0a0a`), and range targets (`t0a0b2`) work.
- [ ] `c0a0`–`c1a0e`: Tram tracks smoothly with `wheels` lookahead and blast doors, Quicksave (`F6`) / Quickload (`F9`) validates and restores state cleanly, and no bots auto-spawn on campaign chapters.

## 5. Multiplayer, Friends/Relay & `F10` Diagnostics
- [ ] Listen server + remote `NetClient` session maintains smooth local movement prediction (zero camera hard-snaps or 2x listen-server speedhack budget), syncs CS team models/damage, and exchanges `K` Push-to-Talk voice chat.
- [ ] Friends tab edits nickname, copies `Name#XXXX`, and joins a passworded lobby via signed `GSR-XXXX-XXXX-XXXXX` invite token.
- [ ] Pressing **`F10`** writes `bug_reports/gsr_bug_<map>_<timestamp>.txt` and opens `.github/ISSUE_TEMPLATE/bug_report.yml` with `game`, `platform`, `backend`, `version`, `map`, and `diagnostics` pre-populated.

## 6. Android (`arm64-v8a` Compose Launcher + NDK Vulkan)
- [ ] Jetpack Compose 5-tab landscape hub scans `/valve/` & `/cstrike/` via SAF with live progress, survives device rotation / `Activity` recreation without losing touch input or leaking `MainActivity`, and pauses 3D rendering behind opaque menus.
- [ ] Tapping HUD buttons (`FIRE`, `ALT`, `JMP`, `CRCH`, `USE`, `BUY`) does not drag camera look unless dragging intentionally on `FIRE`/look zone, and hardware controllers map LT/RT and right-stick sensitivity cleanly.
