# GoldSrc Reborn — Authoritative Multiplayer, Stateless Room Codes & `gsr_relay` Architecture

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Baseline: **`v0.11.x`** · Applies to `engine/net/`, `engine/audio/`, `engine/runtime/`, and `tools/gsr_relay.cpp` · Historical background: [**`../archive/FRIENDS_AND_INVITES.md`**](../archive/FRIENDS_AND_INVITES.md).

This specification defines GoldSrc Reborn's clean-room C++20 UDP multiplayer architecture across **Half-Life 1 Deathmatch / Co-op** and **Counter-Strike 1.6** on **Windows**, **Linux**, **macOS**, and **Android**.

---

## 1. Design Goals & Security Boundaries

1. **Daily-Driver HL1 & CS 1.6 Authoritative Netcode:** Both listen servers (`--host` / in-game **Create Server**) and drift-compensated headless dedicated servers (`--dedicated`, `sv_tickrate` `20..128 Hz`) run the same authoritative `gsr::net::NetServer` simulation.
2. **Zero-Account Stateless Room Codes (`invite_code.hpp`):** Any hosted lobby can generate a shareable **`GSR-XXXX-XXXX-XXXXX`** code (or `goldsrc-reborn://join/GSR-...` deep link) using OS CSPRNG ephemeral secrets — zero persistent accounts, zero local credential files, and zero social-graph attack surface.
3. **Self-Hostable NAT Traversal (`gsr_relay`):** Works out of the box on LAN via broadcast + `A2S_INFO`, and traverses home routers over the Internet using same-socket STUN, UDP hole-punching, and registered-host-gated `RelayForward` UDP tunneling.
4. **Hardened Wire Parsing:** Deterministic concatenated `BitReader`/`BitWriter` message framing, challenge-response connect handshakes, constant-time password & RCON verification with per-IP lockout, strict `.bsp` path-traversal sanitization (`sanitize_download_map_basename`), and mandatory IEEE 802.3 `CRC32` map verification.

---

## 2. Transport Layer (`NetChannel` — `engine/net/include/gsr/net/netchan.hpp`)

`NetChannel` implements a Quake/GoldSrc-inspired dual-channel UDP transport over a single non-blocking `UdpSocket`:

- **18-Byte Connected Packet Header:**
  `wire_seq (u32, bit 31 = has_reliable) | remote_ack (u32) | remote_ack_bits (u32) | remote_rel_ack (u32) | frag_idx (u8) | total_frags (u8)`
- **Reliable + Unreliable Multiplexing:** Reliable control messages (`Chat`, `KillEvent`, `MapChange`, `MatchState`, `CsRoundState`, `LoadoutSync`, `PickupState`, `SprayEvent`, `MapChunkReq`/`MapChunkData`) batch up to `4 * 1,152 B` with `180 ms` stop-and-wait retransmission alongside unreliable high-rate `UserCmd`, `Snapshot`, `BotSnapshot`, `NpcSnapshot`, `WeaponFire`, and `VoiceData` frames.
- **Multi-Fragment Reassembly:** Payloads exceeding `kMaxFragmentPayload` (`1,152 B`) split up to `16` fragments and reassemble atomically before dispatch.
- **Rolling 3-Second `NetGraph` Packet-Loss Window:** `NetChannel` maintains a `6 x 0.5s` rolling bucket ring tracking both inbound sequence gaps and retired outbound packets against the 32-bit `remote_ack_bits` horizon (`rolling_loss_pct`), decaying cleanly back to `0.0%` after 3 loss-free seconds (`net_graph 1..3`).
- **Transparent `RelayForward` Envelope:** When direct UDP is blocked by symmetric NAT, `send_via_optional_relay()` wraps connected and OOB datagrams (`<= 1,350 B`) inside a `1GSR` `RelayForward (24)` header without altering upper-layer protocol code.

---

## 3. Connection Handshake & Stateless Room Codes (`invite_code.hpp`)

1. **Challenge-Response Anti-Spoofing:**
   - Client sends `OobType::C2S_GetChallenge (0x67)` (`0xFFFFFFFF` prefix).
   - Server issues a CSPRNG-salted 30-second single-use token via `S2C_Challenge (0x68)`.
   - Client replies with `C2S_Connect (0x63)` carrying `kGsrProtocolVersion (48)`, player name, challenge token, password (or `#GSRTOK:<u16>`), and player model.
   - Server replies with `S2C_Accept (0x64)` including assigned slot, tickrate, map name, `.bsp` `CRC32`, `.bsp` byte size, `sv_allowdownload`, and `sv_downloadurl`.
   - A client that gets no answer for 12 seconds gives up, and `Engine::take_connection_notice()` says why a connection failed or ended.
   - Joining needs no loaded map. The platform hosts call `Engine::step_frame()` on every frame, which keeps the network running in the main menu, behind the in-game menu and in a minimized window, and loads the map of the server.
2. **Stateless Room Codes (`GSR-XXXX-XXXX-XXXXX`):**
   - Header-only `engine/net/include/gsr/net/invite_code.hpp` packs `(IPv4 host u32, UDP port u16, 16-bit invite token u16)` into 64 bits and encodes it as 13 Crockford Base32 characters (`4-4-5`).
   - Hosted servers generate a 256-bit OS CSPRNG ephemeral secret (`BCryptGenRandom`, `getrandom`, or `arc4random_buf`) in RAM only, derive a 5-minute time-bucketed 16-bit token (`derive_invite_token`), and register it via `NetServer::register_invite_token()`.
   - When `sv_lan 0` and `gsr_relay` STUN succeeds, Room Codes automatically encode the server's reflexive public `IPv4:port`; otherwise they encode the detected LAN `IPv4:port`.
   - Supported natively across VGUI2 **Server Browser** (`Copy Room Code` / `Join by Code`), Windows Rust Launcher (`goldsrc_launcher.exe`), Android Compose **Network** tab, and console (`room_code`, `invite_code`, `join_code <code>`, `connect <code>`).

---

## 4. Authoritative Simulation, Unified 44-Weapon Registry & Lag Compensation

- **Unified 44-Weapon Registry (`net_weapons.hpp`):**
  - Assigns every weapon a deterministic wire ID: **`0..13`** for all **14 Half-Life 1 weapons** (in wire order: `Crowbar`, `9mm Handgun`, `.357`, `Shotgun`, `MP5`, `Hand Grenade`, `Crossbow`, `RPG`, `Gauss`, `Egon`, `Satchel`, `Hornet Gun`, `Tripmine`, `Snark`) and **`14..43`** for all **30 Counter-Strike 1.6 weapons & equipment** (including `C4` and `CT Tactical Shield`).
  - Powers 3rd-person bone-merged `p_*.mdl` remote weapon models, `sprites/hud.txt` `d_*` kill-feed icons, silenced/unsilenced 3D gunfire audio, and `LoadoutSync` inventory replication.
- **100 Hz Client Prediction & Smooth Reconciliation:**
  - Clients step `physics::PlayerMove` locally at 100 Hz (`10 ms` `UserCmd` slices), ring-buffer 64 predicted commands, replay unacknowledged moves on snapshot drift (`> 4u`), and exponentially decay visual step offsets over `~80 ms` (`sample_reconcile_offset_goldsrc`). Remote players interpolate via Hermite cubic splines at `now - cl_interp`.
- **Authoritative CS 1.6 Match Director (`server_cs_rules.cpp`):**
  - Drives `Freeze` -> `Live` -> `RoundEnd` phases (`CsRoundState`), enforces buy-zone & `mp_buytime` checks on `BuyRequest`, tracks `$800..$16,000` cash + `$1,400..$3,400` loss-streak economy, replicates Kevlar/Helmet/Defuse Kit/C4 flags via `LoadoutSync`, and resolves team elimination and 3s C4 plant / 5s kit (10s no-kit) defuse / 45s detonation wins.
  - The server alone counts the rounds (`#206`). The host and all guests take phase, clock and score from `CsRoundState`, and clear the map when a new round starts. A host tells its server when its bots plant or defuse the bomb and when hostages are free, and `sv_restart` restarts the match for everybody.
- **Interpolated Multi-Hitgroup Lag Compensation (`server_gameplay.cpp`, `server_internal.hpp`):**
  - `NetServer` records 64-tick pose history rings for both human clients and replicated server bots (`kBotSlotBase = 16`).
  - On hitscan fire, the server rewinds target poses by `clamp(0.5 * RTT + cl_interp, 0 ms, 250 ms)` using linear pose & yaw interpolation (skipping `> 256u` teleport discontinuities) and traces yaw-oriented GoldSrc sub-boxes (`Head`, `Chest`, `Stomach`, `Left/Right Arm` with CS 1.6 forearm-to-torso penetration, `Left/Right Leg` with unarmored Kevlar exemption, and `Shield` strictly gated to active shield carriers).
- **Authoritative Projectiles & Pickups (`server_projectiles.cpp`):**
  - Simulates rockets, M203 grenades, hand grenades, crossbow bolts, satchel charges, hornets, tripmines, and snarks on the server (`ProjectileEvent`) alongside 20s/30s Deathmatch weapon, ammo, medkit, and battery pickup respawns (`PickupState`).

---

## 5. Voice Chat, Map Voting (`RTV`), Sprays, Spectator & RCON

- **Cross-Platform 16 kHz IMA-ADPCM Voice Chat (`voice.hpp`, `audio_capture_desktop.cpp`, `VoiceCaptureManager.kt`):**
  - Captures 16 kHz 16-bit mono PCM natively on **Windows** (`waveIn`), **Linux** (`dlopen("libasound.so.2")`), **macOS** (`AudioQueueNewInput`), and **Android** (`AudioRecord`), compresses 20 ms (`320`-sample) frames 4:1 via IMA-ADPCM (`~32 kbps`), enforces `sv_voiceenable` / `sv_alltalk` team & spectator routing on `NetServer`, and displays active speaker nameplates on the HUD.
- **Map Rotation, `mapcycle.txt` & Rock-the-Vote:**
  - `--host` and `--dedicated` automatically load `mp_mapcycle` or `mapcycle.txt` (`parse_mapcycle_text`) and respond to in-game chat/console commands `rtv` (`60%` active human player threshold), `nominate <map>`, `nextmap`, and `timeleft`.
- **Chat Prefixes, `impulse 201` Sprays & Unified Spectator:**
  - Player chat carries packed status flags for `*DEAD*`, `*SPEC*`, and `(Terrorist)` / `(Counter-Terrorist)` / `(TEAM)` prefixes with `hud_saytext_time` (`6.0s` default) HUD expiration.
  - Classic `impulse 201` (`T` default, `spray` command) projects `36x36u` Row-2 stencil logos (`cl_logo 0..3` + `tempdecal.wad` `{LOGO` detection) replicated via `MsgType::SprayEvent (20)` under per-client `decalfrequency` rate-limiting.
  - Multiplayer spectator mode (`spectate` / dead CS camera) cycles across both live remote human players and bots in 1st-Person, wall-clamped 3rd-Person Orbit Chase, and Free-Look modes.
- **Authenticated RCON (`OobType::C2S_Rcon`):**
  - Constant-time `rcon_password` auth with 5-attempt / 60s per-IP lockout supporting `status`, `restart` / `mp_restartgame`, `changelevel <map>`, `say`, `kick <slot|name>`, `ban <ip>`, `unban <ip|all>`, `mp_timelimit`, `mp_fraglimit`, `mp_friendlyfire`, `sv_alltalk`, `sv_password`, `decalfrequency`, `maps`, `nextmap`, `timeleft`, and queued `bot_quota` / `bot_add` / `bot_kick` commands.

---

## 6. Map Integrity (`CRC32`), HTTP FastDL & Chunked UDP Map Transfer

1. When `NetServer` loads a `.bsp`, it caches the binary buffer and computes its IEEE 802.3 `CRC32` (`crc32_ieee`).
2. On `S2C_Accept` or `MsgType::MapChange`, if a remote client lacks the `.bsp` (or local `CRC32` mismatches) and `cl_allowdownload 1` is enabled:
   - **HTTP FastDL (`sv_downloadurl`):** Attempts `GET <sv_downloadurl>/maps/<clean_map>.bsp` (`client_transfer_relay.cpp`, `32 MiB` cap), verifies `CRC32`, writes to `<mod>/downloads/maps/<clean_map>.bsp`, and loads the map.
   - **In-Band Reliable UDP Fallback (`sv_allowdownload 1`):** Streams `1,024 B` chunks via 4-chunk pipelined `MapChunkReq (22)` / `MapChunkData (23)` messages, verifies `CRC32`, caches to `<mod>/downloads/maps/`, and enters the match automatically.

---

## 7. Self-Hostable Master, STUN & Tunnel Relay (`tools/gsr_relay.cpp`)

`gsr_relay` (core logic in `engine/net/src/relay_server.cpp`) is a standalone, single-binary C++20 UDP daemon (default port `27011`, magic `0x52534731` `"1GSR"`) with zero database dependencies:

| `RelayMsgType` | ID | Direction | Purpose & Hardening |
| :--- | :---: | :--- | :--- |
| `MasterHeartbeat` | `1` | Server → Relay | Registers/refreshes a public game server at the endpoint the heartbeat came from (`sv_lan 0`, `90s` TTL, `2,048` servers, `16` per IP). |
| `MasterQuery` / `MasterList` | `2` / `3` | Client ↔ Relay | Queries active servers filtered by `game_dir` (amplification-capped, per-IP token-bucket rate-limited). |
| `StunPing` / `StunPong` | `20` / `21` | Peer ↔ Relay | Echoes the caller's reflexive public `IPv4:port` on the **exact bound game UDP socket**. |
| `HolePunchRequest` / `HolePunchPeer` | `22` / `23` | Client → Relay → Host | Triggers simultaneous outbound UDP hole-punch probes from the registered host's game socket. |
| `RelayForward` | `24` | Peer ↔ Relay ↔ Peer | Symmetric-NAT fallback UDP tunnel (`<= 1,350 B` inner datagram), limited to peers contacting a registered host and that host answering them within `60s`, and rate-limited (`360 pkt/s`, `256 KiB/s` per IP). Servers and clients accept relay messages only from their own configured relay. |
