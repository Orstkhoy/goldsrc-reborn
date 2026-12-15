# Friends, Presence & Invite System Architecture

> Back to [**Documentation Hub (`docs/README.md`)**](../README.md) · Status: **Implemented** across `engine/net/src/friends.cpp`, `engine/net/src/server.cpp`, `tools/gsr_relay.cpp`, `engine/ui/src/multiplayer_dialogs.cpp`, `engine/ui/src/hud_menus.cpp`, and `engine/runtime/src/dialog_controller.cpp`.

## 1. Goals

1. **Zero-Friction Friend Invites across Windows, macOS, Linux & Android:** Invite a friend into your Deathmatch, Team Deathmatch, CS 1.6, or Co-op session with one click or a short shareable code (`GSR-XXXX-XXXX-XXXXX` / `goldsrc-reborn://join/...`).
2. **Privacy-First & Self-Hostable:** Works offline/LAN via direct invite codes, with an optional zero-dependency self-hostable UDP presence/master/signaling relay (`gsr_relay`) for Internet play.
3. **Clean Engine Isolation & Secret Hygiene:** All friend/presence/invite logic sits behind `gsr::net::IFriendService` (`engine/net/include/gsr/net/friends.hpp`), generating keys from the OS CSPRNG and persisting local identity secrets (`gsr_identity.json`) atomically with owner-only `0600` permissions on POSIX/Android.

---

## 2. Core Data Model & Invite Token Security

Defined in `engine/net/include/gsr/net/friends.hpp`:

- **`FriendPresence`:** `Offline`, `Online`, `InMenu`, `InMatch`, `InCoop`.
- **`FriendProfile`:** `account_id`, `display_name`, `avatar_tag`, `presence`, `current_map`, `join_address`.
- **`LobbyInvite`:** `invite_id`, `from_account_id`, `from_name`, `invite_code`, `server_address`, `map_name`, `game_mode`, `created_at`, `expires_at`.
- **`InviteCode` (`GSR-XXXX-XXXX-XXXXX`):** Crockford Base32 encoding of `(IPv4, UDP port, 16-bit session token)` paired with short-lived (5-minute) signed invite tokens (`#GSRTOK:<token>`) verified by `NetServer` via `validate_invite_token()` so invited friends can join password-protected lobbies without exposing `sv_password`.
- **`RelayFriendService`:** Persists local identity (`Name#XXXX`, editable inline via **Edit Name** in the Launcher Friends card and synced to the `name` CVar), friend list (`gsr_friends.json`), and requests, verifying `src == relay_addr_` on incoming relay packets.

---

## 3. UI & Relay Integration

- **Launcher Friends Tab (`v0.9.6` / `v0.9.7`):** Displays your local identity card with **Edit Name** and one-click **Copy Tag**, an inline **+ Add Friend / Invite Code** bar (`Name#XXXX` or `GSR-` code), incoming request cards (**Accept** / **Decline**), and live presence cards with **Join** / **Invite** / **Remove** actions.
- **In-Game VGUI2 Dialogs & Invite Toast (`v0.9.3`):** Classic VGUI2 Create Server, 5-tab Find Servers (including **Friends** tab), in-game Friends overlay, and non-intrusive `[F1]` Accept / `[F2]` Decline invite toasts.
- **`gsr_relay` Hardening (`tools/gsr_relay.cpp`):** Enforces table size caps, per-IP token-bucket rate limiting, MTU-capped `FriendsQuery` responses, and `0x31` master-query amplification guards.
