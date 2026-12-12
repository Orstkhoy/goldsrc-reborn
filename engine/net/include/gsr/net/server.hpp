#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/netchan.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/net/udp_socket.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/world/weapons.hpp"

#include <array>
#include <string>
#include <vector>

namespace gsr::net {

struct ServerConfig {
    u16 port = kDefaultPort;
    u32 max_players = 8;
    f32 tickrate = 60.0f;
    std::string hostname = "GoldSrc Reborn LAN Server";
    std::string map_name = "gsr_testchamber.bsp";
    bool dedicated = false;
    Vec3 spawn_eye_yup{0.0f, 68.0f, 280.0f};
    f32 spawn_yaw = 0.0f;
};

// Authoritative 60 Hz GoldSrc multiplayer server (listen or dedicated) with
// delta-compressed snapshots, lag-compensated hitscan combat, LAN beacons, and A2S_INFO replies.
class NetServer {
public:
    NetServer() = default;
    ~NetServer() { stop(); }

    NetServer(const NetServer&) = delete;
    NetServer& operator=(const NetServer&) = delete;

    [[nodiscard]] Result<bool> start(const ServerConfig& cfg);
    void stop();

    // Update map metadata & spawn points whenever host changes maps
    void set_map_info(std::string map_name, Vec3 spawn_eye_yup, f32 spawn_yaw);

    // Advances incoming UDP packets, simulates players against `collision`, and broadcasts delta snapshots.
    void tick(const physics::BspCollisionWorld& collision, f64 now_seconds, f32 dt);

    [[nodiscard]] bool is_running() const noexcept { return running_; }
    [[nodiscard]] u16 bound_port() const noexcept { return socket_.local_port(); }
    [[nodiscard]] u32 connected_player_count() const noexcept;
    [[nodiscard]] const ServerConfig& config() const noexcept { return config_; }
    [[nodiscard]] u32 snapshot_sequence() const noexcept { return snapshot_seq_; }

    void broadcast_chat(u8 sender_slot, std::string_view sender_name, std::string_view text);
    void set_world_entity_states(std::vector<WorldEntityNetState> states) {
        world_entities_ = std::move(states);
    }

private:
    struct PosSample {
        f64 time = 0.0;
        Vec3 origin_goldsrc{};
        bool crouching = false;
    };

    struct ClientSlot {
        bool active = false;
        u8 slot_index = 0;
        NetAddress address{};
        NetChannel channel;
        std::string name;

        physics::PlayerMove move;
        world::WeaponArsenal weapons;
        f32 yaw = 0.0f;
        f32 pitch = 0.0f;
        f32 health = 100.0f;
        f32 armor = 25.0f;
        bool dead = false;
        f32 respawn_timer = 0.0f;
        i16 frags = 0;
        i16 deaths = 0;
        u8 last_buttons = 0;
        u32 last_cmd_seq = 0;
        u32 last_acked_snap = 0;
        u32 spread_rng = 0x1337BEEFu;

        struct SentSnapshotRecord {
            u32 seq = 0;
            std::array<PlayerNetState, kMaxPlayers> states{};
        };
        static constexpr std::size_t kSentSnapRingSize = 32;

        std::array<PosSample, 32> history{};
        u32 history_cursor = 0;
        std::array<PlayerNetState, kMaxPlayers> last_sent_states{};
        std::array<SentSnapshotRecord, kSentSnapRingSize> sent_snaps{};
        bool has_baseline = false;
        u32 cmds_this_tick = 0;
        f32 cmd_dt_this_tick = 0.0f;
    };

    void process_incoming(const physics::BspCollisionWorld& collision, f64 now_seconds);
    void handle_oob_packet(const NetAddress& src, std::span<const u8> data, f64 now_seconds);
    void handle_client_payload(ClientSlot& cl, const physics::BspCollisionWorld& collision, std::span<const u8> payload, f64 now_seconds);
    void spawn_player(ClientSlot& cl);
    void resolve_hitscan(ClientSlot& shooter, const physics::BspCollisionWorld& collision, const world::WeaponFireEvent& fire_ev, f64 now_seconds);
    void broadcast_snapshots(f64 now_seconds);
    void send_reliable_to_all(std::span<const u8> bytes);
    [[nodiscard]] PlayerNetState build_player_state(const ClientSlot& cl) const;
    [[nodiscard]] PosSample sample_lag_comp_origin(const ClientSlot& target, f64 query_time) const noexcept;

    bool running_ = false;
    ServerConfig config_{};
    UdpSocket socket_;
    std::array<ClientSlot, kMaxPlayers> clients_{};
    u32 snapshot_seq_ = 0;
    f64 start_time_ = 0.0;
    f64 last_snapshot_time_ = 0.0;
    f64 a2s_window_start_ = -1.0;
    u32 a2s_window_count_ = 0;
    std::vector<WorldEntityNetState> world_entities_;
};

} // namespace gsr::net
