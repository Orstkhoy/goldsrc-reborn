# Friends, Presence & Invite System Architecture (`v0.8.14+`)

> **Status:** Architectural Plan & C++20 Foundation Roots (`engine/net/include/gsr/net/friends.hpp`) landed in `v0.8.13`. Full backend, NAT traversal, and UI rollout targeted for **`v0.8.14+`**.

## 1. Goals

1. **Zero-Friction Friend Invites across Android, Windows & Linux:** Invite a friend into your Deathmatch, Team Deathmatch, or Half-Life Campaign Co-op session with a single click or a short shareable code (`GSR-XXXX-XXXX-XXXX`)—without manual port forwarding when using a relay.
2. **Privacy-First & Self-Hostable:** Works completely offline/LAN via direct invite codes, with an optional lightweight self-hostable signaling/presence relay (`gsr-relay`) for Internet play.
3. **Clean Engine Isolation:** All friend/presence/invite logic sits behind `gsr::net::IFriendService` (`engine/net/include/gsr/net/friends.hpp`), keeping `gsr_runtime`, `gsr_world`, and `gsr_rhi` decoupled from any specific identity provider or cloud service.

---

## 2. Core Data Model (Roots Implemented in `v0.8.13`)

Defined in `engine/net/include/gsr/net/friends.hpp`:

- **`FriendPresence`**: `Offline`, `Online`, `InMenu`, `InMatch`, `InCoop`.
- **`FriendProfile`**: `account_id`, `display_name`, `avatar_tag`, `presence`, `current_map`, `join_address`.
- **`LobbyInvite`**: `invite_id`, `from_account_id`, `from_name`, `invite_code`, `server_address`, `map_name`, `game_mode`, `created_at`, `expires_at`.
- **`InviteCode` (`GSR-XXXX-XXXX-XXXX`)**: Crockford Base32 encoding of `(IPv4, UDP port, 16-bit session token)` so players can copy/paste or deep-link (`goldsrc-reborn://join/GSR-...`) into a friend's lobby immediately.
- **`IFriendService` & `LocalFriendService`**: Abstract service contract + local in-memory stub ready to be backed by an authenticated WebSocket/HTTPS presence & signaling service in `v0.8.14`.

---

## 3. Planned `v0.8.14` Rollout Phases

### Phase A — Identity & Friend Graph
- Lightweight player identity (`account_id` + Ed25519 keypair stored locally in user config dir / Android Keystore, optional handle `Player#1234`).
- Friend requests (`Send`, `Accept`, `Decline`, `Block`) persisted locally and synced with the optional presence server.
- Real-time presence heartbeat (`InMenu`, `Playing c1a0 (Co-op)`, `Playing crossfire (TDM 4/8)`).

### Phase B — NAT Traversal & Lobby Relays
- **Direct LAN / Port-Forwarded Mode (Zero Server Needed):** Invite code resolves directly to host `IP:port` + temporary `join_token` (bypasses `sv_password` for invited friends).
- **STUN / UDP Hole Punching:** Signaling relay exchanges reflexive `IP:port` pairs between host and invited friend so both `UdpSocket` endpoints punch through symmetric/cone NATs directly.
- **TURN-style UDP Packet Relay Fallback:** If direct hole punching fails (strict mobile carrier NAT), forward encrypted `NetChannel` datagrams through a lightweight stateless relay with a 64-bit session header.

### Phase C — Desktop & Android UI Integration
- **Friends Drawer (`ESC` → `FRIENDS` / Android Overlay):** Live online/in-game friend list, one-tap **Invite to Game**, and incoming **Join Invite** toast notification (`F1` Accept / `F2` Decline on Desktop; tap banner on Android).
- **Shareable Invite Link / QR Code:** Copy `GSR-XXXX-XXXX-XXXX` to clipboard on Desktop or share via Android `ACTION_SEND` / deep-link intent (`goldsrc-reborn://join/...`).

### Phase D — Security & Abuse Prevention
- Short-lived signed invite tokens (5-minute TTL, bound to host session ID) validated in `NetServer` during the `C2S_GetChallenge` → `C2S_Connect` handshake.
- Rate-limited invite notifications, mute/block lists, and zero exposure of host IP addresses when relay-only privacy mode is enabled.
