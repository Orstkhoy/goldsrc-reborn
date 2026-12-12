#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/netchan.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/net/udp_socket.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::net {

enum class ClientConnState {
    Disconnected,
    Connecting,
    Connected
};

// Interpolated remote player pose for smooth 120 FPS rendering
struct RemotePlayerRenderState {
    u8 slot = 0;
    Vec3 origin_goldsrc{};
    Vec3 origin_yup{};
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    u8 health = 100;
    u8 weapon_id = 1;
    bool alive = true;
    bool crouching = false;
    bool firing = false;
    std::string name;
};

// GoldSrc multiplayer UDP client with client-side movement prediction/reconciliation
// and snapshot interpolation for remote players.
class NetClient {
public:
    NetClient() = default;
    ~NetClient() { disconnect(); }

    NetClient(const NetClient&) = delete;
    NetClient& operator=(const NetClient&) = delete;

    [[nodiscard]] Result<bool> connect(const NetAddress& server_addr, std::string player_name, f64 now_seconds);
    void disconnect();

    // Sends local MoveCommand input to the server and drains incoming snapshots & events.
    void send_user_cmd(const physics::MoveCommand& cmd, u8 weapon_id, f32 dt, f64 now_seconds);
    void poll(f64 now_seconds);

    // Reconciles local predicted PlayerMove against the latest server snapshot when drift occurs.
    void reconcile_local_player(physics::PlayerMove& local_player, const physics::BspCollisionWorld& collision);

    void send_chat(std::string_view text);

    [[nodiscard]] ClientConnState state() const noexcept { return state_; }
    [[nodiscard]] bool is_connected() const noexcept { return state_ == ClientConnState::Connected; }
    [[nodiscard]] u8 local_slot() const noexcept { return local_slot_; }
    [[nodiscard]] u32 ping_ms() const noexcept { return channel_.ping_ms(); }
    [[nodiscard]] u32 snapshots_received() const noexcept { return snapshots_received_; }
    [[nodiscard]] const std::string& server_map() const noexcept { return server_map_; }
    [[nodiscard]] const std::string& server_hostname() const noexcept { return server_hostname_; }
    [[nodiscard]] const std::string& reject_reason() const noexcept { return reject_reason_; }
    [[nodiscard]] const NetAddress& server_address() const noexcept { return server_addr_; }

    // Smoothly interpolated remote players (excluding local slot)
    [[nodiscard]] std::vector<RemotePlayerRenderState> sample_remote_players(f64 now_seconds) const;
    // Full player list (including local player) for TAB Scoreboard
    [[nodiscard]] std::vector<PlayerNetState> active_players() const;
    [[nodiscard]] const PlayerNetState* local_player_state() const noexcept;

    [[nodiscard]] std::vector<ChatMessageEvent> take_chat_events();
    [[nodiscard]] std::vector<KillFeedEvent> take_kill_events();
    [[nodiscard]] std::vector<RemoteWeaponFireEvent> take_weapon_fire_events();
    [[nodiscard]] std::vector<WorldEntityNetState> take_world_entity_states();

private:
    struct PredictedCmd {
        u32 seq = 0;
        physics::MoveCommand cmd{};
        f32 dt = 0.016f;
    };

    void send_connect_handshake(f64 now_seconds);
    void handle_oob(std::span<const u8> data, f64 now_seconds);
    void handle_payload(std::span<const u8> payload, f64 now_seconds);

    ClientConnState state_ = ClientConnState::Disconnected;
    UdpSocket socket_;
    NetAddress server_addr_{};
    NetChannel channel_;
    std::string player_name_ = "Freeman";
    std::string server_map_;
    std::string server_hostname_;
    std::string reject_reason_;

    u8 local_slot_ = 0;
    u8 max_players_ = 8;
    u16 server_tickrate_ = 60;
    u32 out_cmd_seq_ = 0;
    u32 last_snap_seq_ = 0;
    u32 last_acked_cmd_ = 0;
    u32 snapshots_received_ = 0;
    f64 last_connect_attempt_ = 0.0;
    bool has_unreconciled_snap_ = false;

    std::array<PlayerNetState, kMaxPlayers> prev_players_{};
    std::array<PlayerNetState, kMaxPlayers> curr_players_{};
    f64 prev_snap_time_ = 0.0;
    f64 curr_snap_time_ = 0.0;

    std::array<PredictedCmd, 64> pred_ring_{};
    std::vector<ChatMessageEvent> chat_events_;
    std::vector<KillFeedEvent> kill_events_;
    std::vector<RemoteWeaponFireEvent> weapon_events_;
    std::vector<WorldEntityNetState> world_entity_states_;
    bool has_world_entity_states_ = false;
};

// Lightweight non-blocking LAN broadcast & A2S_INFO GoldSrc server browser scanner.
class LanScanner {
public:
    LanScanner() = default;
    ~LanScanner() { stop(); }

    bool start_scan(f64 now_seconds, u16 port = kDefaultPort);
    bool query_a2s_info(const NetAddress& addr, f64 now_seconds);
    void poll(f64 now_seconds);
    void stop();

    [[nodiscard]] const std::vector<ServerBrowserEntry>& results() const noexcept { return results_; }

private:
    UdpSocket socket_;
    f64 query_sent_time_ = 0.0;
    std::vector<ServerBrowserEntry> results_;
};

} // namespace gsr::net
