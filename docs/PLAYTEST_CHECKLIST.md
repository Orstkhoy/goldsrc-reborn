# Pre-Release Playtest Checklist

Run this quick 10-point smoke test on a desktop build before tagging any release (`v0.9.x` or `v0.9.x.y`).

## 1. Launcher & Startup
- [ ] Launcher opens cleanly with Steam Half-Life / CS 1.6 auto-detected in **Library**.
- [ ] **Friends** tab displays your identity (`Name#XXXX`), allows editing nickname, and copies/pastes `GSR-` invite codes cleanly.
- [ ] **Graphics** tab switches resolution, fullscreen/windowed, and renderer (`Vulkan` / `DirectX 12` / `Metal`) without cursor offset bugs.

## 2. Half-Life 1 Deathmatch (`valve` / `crossfire.bsp`)
- [ ] Spawns rotate across `info_player_deathmatch` points; no stray campaign NPCs (`monster_barney`) appear.
- [ ] Hitscan weapons kill bots cleanly with audible gunfire, pain, and death audio.
- [ ] MP5 grenade crates refill MP5 secondary grenades (not hand grenades); bunker nuke turns off cleanly after explosion.

## 3. Counter-Strike 1.6 Offline (`cstrike` / `de_dust2.bsp` or `cs_assault.bsp`)
- [ ] Shift walks (CS 1.6 speed `250` ups), no vanilla-breaking hitmarker (`cl_hitmarker 0`), buy menu & bots work.
- [ ] Surf map teleporters and crouch-jumping feel consistent at 60 FPS and 240+ FPS.

## 4. Multiplayer (LAN / Relay)
- [ ] Hosting and joining a CS 1.6 match keeps CS 1.6 physics (no HL1 sprint), team selection works, scoreboard separates CT/T/Spectator, and remote players render with CS 1.6 team models.
- [ ] `F10` bug capture writes a diagnostic snapshot and opens the GitHub Issue Form with version/map/cvars prefilled.
