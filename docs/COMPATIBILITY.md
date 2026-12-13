# GoldSrc Reborn — Compatibility Matrix

Current tested status for **Half-Life 1**, **Counter-Strike 1.6**, and classic GoldSrc mods on **`v0.9.6`**.
Found something broken? Press **`F10`** in-game or use the Launcher's **Bug Report** tab to submit a pre-filled report!

## Platforms & Renderers

| Platform | Default Backend | Optional Backend | Status |
| --- | --- | --- | --- |
| **Windows x64** | DirectX 12 | Vulkan 1.1+ | Playable (CI + Release) |
| **macOS (`arm64`)** | Apple Metal | Vulkan (MoltenVK) | Playable (CI + Release) |
| **Linux x64** | Vulkan 1.1+ | — | Playable (CI + Release) |
| **Android (`arm64-v8a`)** | Vulkan 1.1+ | — | Playable (APK Release) |

## Half-Life 1 (`valve`)

| Area / Chapter | Status | Notes |
| --- | --- | --- |
| **Black Mesa Inbound (`c0a0`–`c0a0e`)** | Playable | Tram orientation, blast doors, Barney reception script |
| **Anomalous Materials (`c1a0`–`c1a0e`)** | Playable | HEV suit pedestal, Barney suit gate, 4 scientist heads, NPC collisions & walking, eye scanner sounds, elevator, button, crystal cart |
| **Hazard Course (`t0a0`)** | Playable | Long Jump Module, ladders, water, crouching, target range |
| **Deathmatch (`crossfire`, `boot_camp`)** | Playable | Full weapon arsenal, projectiles, bots, LAN & UDP multiplayer |
| **Later Campaign Chapters (`c1a1`–`c5a1`)** | In Progress | Core entities & NPCs work; report specific trigger/scripted issues via `F10` |

## Counter-Strike 1.6 (`cstrike`)

| Mode / Feature | Status | Notes |
| --- | --- | --- |
| **Bomb Defusal (`de_dust2`, `de_inferno`, etc.)** | Playable | Buy menu, C4 plant/defuse, round economy, bots with A* nav |
| **Hostage Rescue (`cs_office`, `cs_italy`, etc.)** | Playable | Hostage follow & rescue zones |
| **Surf / KZ (`surf_ski_2`, etc.)** | Playable | 100 Hz fixed-step air-accel & swept `trigger_teleport` |
| **Spectator Mode** | Playable | First-Person, wall-clamped Third-Person Chase Cam, Free Look |
| **Create Server / Server Browser / Friends** | Playable | Classic VGUI2 dialogs, LAN + `gsr_relay` master & invite codes |
