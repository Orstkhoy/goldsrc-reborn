# Pre-Release Playtest Checklist

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Paired with [**Release Playbook (`RELEASE_PLAYBOOK.md`)**](RELEASE_PLAYBOOK.md).

Run this 6-part smoke checklist before cutting any `v0.11.x` or `v0.12.x` release tag.

## 1. Windows Rust Launcher, Desktop Host & Renderer/RT Switching
- [ ] `goldsrc_launcher.exe --self-test` exits `0` cleanly (FFI version match, headless Null RHI smoke, and 2-launch re-entry check).
- [ ] Steam Half-Life (`valve`, including unextracted `pak0.pak` installs) and Counter-Strike 1.6 (`cstrike`) auto-discover in **Library**, non-destructively importing classic `config.cfg`/`userconfig.cfg` binds & sensitivity when `gsr_config.cfg` is not yet present.
- [ ] Launching Half-Life (`--game=valve`), exiting to Desktop/Launcher, and relaunching CS 1.6 (`--game=cstrike`) switches **DirectX 12 / Vulkan**, **Ray Tracing (`r_rt_mode 0/1/2`)**, **SVGF / DLSS / FSR**, and `.zip` HD texture packs (`r_hd_textures 0/1`) cleanly.
- [ ] **Server Browser** LAN/Internet discovery probes servers without aborting on Windows `WSAECONNRESET` (`10054`), `MOUSE4`/`MOUSE5` capture cleanly in VGUI2 **Controls** across Windows and Linux X11, and **Bots & AI** settings apply on launch.

## 2. Half-Life 1 Deathmatch (`valve` — `crossfire.bsp` & `rapidcore.bsp`)
- [ ] Player spawns with vanilla **Crowbar + 9mm Handgun (`17/68`)** across rotating `info_player_deathmatch` points; all **14 HL1 weapons** (including **Hornet Gun**, **Laser Tripmine**, and **Snark**), 1:1 `640hud` weapon buckets, `T` (`impulse 201`) spraypaint decals, and `TAB` scoreboard (`BOT` / `[BOUNTY]`) work.
- [ ] Tau Cannon ALT-charge and Gluon Gun beam loops stop immediately on fire release, weapon switch, ammo depletion, death, console/menu open, or map unload (`#41`).
- [ ] Bots respect forward FOV, react to unsilenced footsteps/gunfire around corners, traverse indoor corridors/walkable glass/doors/ladders on 1:1 `PlayerMove`, scavenge weapons/chargers, and coordinate calm sector sweeps under Bounty Coalition (`#40`, `#42`, `#50`, `#77`).
- [ ] `rapidcore.bsp` `matUnbreakableGlass` stays intact, Satchel Charges and Tripmines place and detonate cleanly, and `crossfire.bsp` airstrike button triggers bunker rush and shuts off post-blast `trigger_hurt`.

## 3. Counter-Strike 1.6 Offline & Surf (`cstrike` — `de_dust2.bsp`, `cs_office.bsp` & `surf_ski_2.bsp`)
- [ ] Unshielded enemies never trigger phantom shield blocks, forearm rays penetrate into torso hitgroups, Kevlar never reduces leg damage, pistol/SMG/rifle range falloff applies smoothly, and dropped USP/M4A1/FAMAS/Glock preserve silencer/burst state + CT `item_thighpack` (`#99`).
- [ ] Hostages follow CTs via `PlayerMove`, cower under nearby gunfire (`#95`), and rescue reliably inside hull-padded `func_hostage_rescue` zones or within `260u` of CT spawns when no zone entity exists (`#100`).
- [ ] `Shift` silent-walks (`52%` speed), `B` VGUI2 Buy Menu and `M` Team Select accept both keyboard (`1`–`8`, `0`, `F1`/`F2`/`,`/`.` quick-buy) and mouse/touch clicks (`#93`), and 100 Hz surf physics behave identically at 60 FPS and 240+ FPS.
- [ ] Scoped AWP/Scout shows one centered mil-dot reticle in a round lens (`#110`), `de_dust2` crates do not glow with `r_rt_mode 1/2` (`#109`), and guns dropped by killed bots stay until the round ends (`#111`).
- [ ] The first shot of a standing player goes where it is aimed with every gun, both zoom steps of the Scout and AWP differ, the scope has one pair of lines that meets on the target, and the mouse is slower while zoomed in (`#145`).
- [ ] A new round starts without bullet holes, blood and soot from the round before, sprayed logos stay, and a player who survives in the scope or in a reload starts normally. On a server the host and a guest have the same clock and score (`#206`).
- [ ] Every CS 1.6 and HL1 weapon draws, fires and reloads with its own animation and sound, grenades pull their pin, shotguns load shell by shell (`#124`), and bots hold each gun in its own pose (`#125`).

## 4. Half-Life 1 Campaign & Hazard Course Smoke (`t0a0`, `c0a0`–`c1a0e`)
- [ ] `t0a0` Hazard Course: Pre-suit HEV HUD stays hidden (`#62`), `+use`-pullable `func_pushable` crates (`#63`), Gina hologram `sentences.txt` VOX queue, `t0a0d` elevator button (`#64`), crouch/long-jump module, ladders, and range targets work.
- [ ] `c0a0`–`c1a0e`: `c0a0d` 1:1 tram rider carry (`#37`), `c0a0e` parented tram cabin door & Barney sequence (`#38`), `c1a0d` glass-gated HEV Suit pedestal (`#65`), and Quicksave (`F6`) / Quickload (`F9`) work cleanly.
- [ ] Soldiers need a moment to notice you, reload, throw grenades, take cover, and shoot two at a time (`c1a3a`, `#202`, `#205`).
- [ ] Save, switch a lamp and break a crate, then load: the lamp, the sounds and the crate with its item are as they were saved (`#207`).

## 5. Authoritative Multiplayer, Stateless Room Codes & `F10` Diagnostics
- [ ] Hosting (`--host` / **Create Server**) or running `--dedicated` generates a 1-click **`GSR-XXXX-XXXX-XXXXX` Room Code** (`Copy Room Code` / `Join by Code` in Server Browser, Windows Rust Launcher, and Android Network tab) and syncs authoritative CS 1.6 rounds/economy/buy/C4, lag-compensated hitgroups, `impulse 201` sprays, `mapcycle.txt` + `rtv`/`nominate`, `*DEAD*`/`(Terrorist)` chat prefixes, and human+bot spectator cycling.
- [ ] Joining from the main menu, with no map loaded, works with a room code, an address and the server list. A wrong address leads back to the menu with a reason, and the host can open the menu or minimize the window without stopping the game (`#146`).
- [ ] Native Desktop (`K` `+voicerecord` via Win32/ALSA) and Android (`MIC`) 16 kHz Push-to-Talk voice chat transmit clearly with HUD speaker nameplates, `net_graph 1..3` shows rolling 3-second packet loss, and missing custom `.bsp` maps download + verify `CRC32` via FastDL or chunked UDP.
- [ ] Pressing **`F10`** writes `bug_reports/gsr_bug_<map>_<timestamp>.txt` and opens `.github/ISSUE_TEMPLATE/bug_report.yml` with pre-populated diagnostics.

## 6. Android (`arm64-v8a` `#11151B` Compose Launcher + Direct VGUI2 Touch + TBDR RT)
- [ ] `#11151B` dark-glass Compose hub scans `/valve/` & `/cstrike/` via SAF (mounting `pak0.pak` `gsrpak://` maps, `.zip` HD texture packs, and NDK `AMediaCodec` `.mp3` tracks) and persists `gsr_engine.cfg` / `gsr_config.cfg`.
- [ ] Direct VGUI2 touch taps/drags/two-finger wheel operate the 6-tab VGUI2 Options and CS 1.6 Buy/Team/Class/Radio menus cleanly, all 4 HUD corners remain unobstructed, pinned `PointerId` multi-touch + hardware Gyroscope aiming feel responsive, and Vulkan 1.2+ devices toggle Mobile TBDR Ray Tracing (`r_rt_mode 0/1/2`) without artifacts.
