> **Archived Historical Document:** The `v0.8.14`–`v0.11.3` account/social Friends layer (`IFriendService`, `RelayFriendService`, `gsr_identity.json`, `gsr_friends.json`, `RelayMsgType 10..14`, VGUI2 Friends dialog/tabs, and invite toasts) was retired in `v0.11.4` and replaced by zero-account stateless **Room Codes** (`GSR-XXXX-XXXX-XXXXX` in `engine/net/include/gsr/net/invite_code.hpp`) across the Server Browser, Windows Rust Launcher, and Android Network tab. For the active multiplayer, stateless Room Code, FastDL, and `gsr_relay` specification, see [**`../specs/MULTIPLAYER_AND_RELAY.md`**](../specs/MULTIPLAYER_AND_RELAY.md), [`../ROADMAP.md`](../ROADMAP.md), and [`../../CHANGELOG.md`](../../CHANGELOG.md).

# Friends, Presence & Invite System Architecture (Historical `v0.8.14`–`v0.11.3`)

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Status: **Archived in `v0.11.4`** (stateless `InviteCode` codec retained in `engine/net/include/gsr/net/invite_code.hpp` — see [`../specs/MULTIPLAYER_AND_RELAY.md`](../specs/MULTIPLAYER_AND_RELAY.md)).

## 1. Goals

1. **Zero-Friction Friend Invites across Windows, macOS, Linux & Android:** Invite a friend into your Deathmatch, Team Deathmatch, CS 1.6, or Co-op session with one click or a short shareable code (`GSR-XXXX-XXXX-XXXXX` / `goldsrc-reborn://join/...`).
2. **Privacy-First & Self-Hostable:** Works offline/LAN via direct invite codes, with an optional zero-dependency self-hostable UDP presence/master/signaling relay (`gsr_relay`) for Internet play.
3. **Clean Engine Isolation & Secret Hygiene:** All friend/presence/invite logic sat behind `gsr::net::IFriendService` (`engine/net/include/gsr/net/friends.hpp`), generating keys from the OS CSPRNG and persisting local identity secrets (`gsr_identity.json`) atomically with owner-only `0600` permissions on POSIX/Android.

---

## 2. Core Data Model & Invite Token Security

Historically defined in `engine/net/include/gsr/net/friends.hpp`:

- **`FriendPresence`:** `Offline`, `Online`, `InMenu`, `InMatch`, `InCoop`.
- **`FriendProfile`:** `account_id`, `display_name`, `avatar_tag`, `presence`, `current_map`, `join_address`.
- **`LobbyInvite`:** `invite_id`, `from_account_id`, `from_name`, `invite_code`, `server_address`, `map_name`, `game_mode`, `created_at`, `expires_at`.
- **`InviteCode` (`GSR-XXXX-XXXX-XXXXX`):** Crockford Base32 encoding of `(IPv4, UDP port, 16-bit session token)` paired with short-lived (5-minute) signed invite tokens (`#GSRTOK:<token>`) verified by `NetServer` via `validate_invite_token()` so invited players can join password-protected lobbies without exposing `sv_password`. *(Retained in `v0.11.4+` via `engine/net/include/gsr/net/invite_code.hpp` using ephemeral per-session CSPRNG secrets.)*
- **`RelayFriendService`:** Persisted local identity (`Name#XXXX`), friend list (`gsr_friends.json`), and requests, verifying `src == relay_addr_` on incoming relay packets.

---

## 3. UI & Relay Integration (Historical)

- **Launcher Friends Tab (`v0.9.6`–`v0.11.3`):** Displayed local identity card with **Edit Name** and **Copy Tag**, an inline **+ Add Friend / Invite Code** bar, incoming request cards, and presence cards.
- **In-Game VGUI2 Dialogs & Invite Toast (`v0.9.3`–`v0.11.3`):** Classic VGUI2 Create Server, 5-tab Find Servers (with Friends tab), in-game Friends overlay, and `[F1]` Accept / `[F2]` Decline invite toasts.
- **`gsr_relay` Hardening (`tools/gsr_relay.cpp`):** Enforced table size caps, per-IP token-bucket rate limiting, and `0x31` master-query amplification guards.
