# Friends, Presence & Invite System Architecture

> **Status:** **Implemented (`v0.9.3` core + `v0.9.6` modern Launcher Friends tab)** across `engine/net/src/friends.cpp`, `tools/gsr_relay.cpp`, `engine/ui/src/multiplayer_dialogs.cpp`, `engine/ui/src/hud_renderer.cpp`, and `engine/runtime/src/dialog_controller.cpp`.

## 1. Goals

1. **Zero-Friction Friend Invites across Windows, macOS, Linux & Android:** Invite a friend into your Deathmatch, Team Deathmatch, CS 1.6, or Co-op session with a single click or a short shareable code (`GSR-XXXX-XXXX-XXXXX`)—without manual port forwarding when using a relay.
2. **Privacy-First & Self-Hostable:** Works offline/LAN via direct invite codes, with an optional lightweight self-hostable signaling/presence relay (`gsr_relay`) for Internet play.
3. **Clean Engine Isolation:** All friend/presence/invite logic sits behind `gsr::net::IFriendService` (`engine/net/include/gsr/net/friends.hpp`), keeping `gsr_runtime`, `gsr_world`, and `gsr_rhi` decoupled from any specific identity provider or cloud service.

---

## 2. Core Data Model

Defined in `engine/net/include/gsr/net/friends.hpp`:

- **`FriendPresence`**: `Offline`, `Online`, `InMenu`, `InMatch`, `InCoop`.
- **`FriendProfile`**: `account_id`, `display_name`, `avatar_tag`, `presence`, `current_map`, `join_address`.
- **`LobbyInvite`**: `invite_id`, `from_account_id`, `from_name`, `invite_code`, `server_address`, `map_name`, `game_mode`, `created_at`, `expires_at`.
- **`InviteCode` (`GSR-XXXX-XXXX-XXXXX`)**: Crockford Base32 encoding of `(IPv4, UDP port, 16-bit session token)` so players can copy/paste or join a friend's lobby immediately.
- **`RelayFriendService`**: Persists local identity (`Player#XXXX`), friends, and requests, and syncs live presence/invites with `gsr_relay`.

---

## 3. UI & Networking Integration

- **Modern Launcher Friends Tab (`v0.9.6`):** Displays your local identity card with one-click **Copy Tag**, an inline **+ Add Friend / Invite Code** bar, incoming friend request cards (**Accept** / **Decline**), and live presence cards with **Join** / **Invite** / **Remove** actions.
- **In-Game Multiplayer Dialogs (`v0.9.3`):** Classic VGUI2 Create Server, Find Servers, and Friends overlays accessible while in-game.
- **Future Enhancements:** Full STUN/UDP hole punching, encrypted TURN-style relay fallback for strict mobile carrier NATs, and QR/deep-link invites on Android.
