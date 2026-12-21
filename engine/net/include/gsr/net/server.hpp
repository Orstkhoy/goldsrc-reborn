#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/netchan.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/net/udp_socket.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/world/weapons.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::net {

struct ServerConfig {
    u16 port = kDefaultPort;
    u32 max_players = 8;
    f32 tickrate = 60.0f;
    f32 updaterate = 0.0f; // 0 = match tickrate; otherwise clamped to [10, tickrate]
    std::string hostname = "GoldSrc Reborn LAN Server";
    std::string map_name = "gsr_testchamber.bsp";
    bool dedicated = false;
    Vec3 spawn_eye_yup{0.0f, 68.0f, 280.0f};
    f32 spawn_yaw = 0.0f;
    GameMode game_mode = GameMode::Deathmatch;
    i16 frag_limit = 20;
    f32 time_limit_seconds = 600.0f;
    bool friendly_fire = false;
    std::string password;
    std::string rcon_password;
    std::vector<std::string> map_cycle;
    bool voice_enabled = true;
    bool alltalk = true;
    std::string game_dir = "valve";
    u8 bot_count = 0;
    bool lan_only = true;
    bool allow_sprint = false;
    NetAddress master_address{};
};

struct SpawnPoint {
    Vec3 eye_yup{};
    f32 yaw = 0.0f;
    TeamId team = TeamId::None;
};

// Authoritative 60 Hz GoldSrc multiplayer server (listen or dedicated) with
// delta-compressed snapshots, lag-compensated hitscan/explosive combat, DM/TDM/Co-op rules,
// challenge-response & password auth, RCON, LAN beacons, and A2S_INFO replies.
class NetServer {
public:
    NetServer();
    ~NetServer() { stop(); }

    NetServer(const NetServer&) = delete;
    NetServer& operator=(const NetServer&) = delete;

    [[nodiscard]] Result<bool> start(const ServerConfig& cfg);
    void stop();

    // Update map metadata & spawn points whenever host changes maps
    void set_map_info(std::string map_name, Vec3 spawn_eye_yup, f32 spawn_yaw);
    void set_bot_count(u8 count) noexcept { config_.bot_count = count; }
    void set_game_dir(std::string dir) { if (!dir.empty()) config_.game_dir = std::move(dir); }
    void register_invite_token(u16 token, f64 expires_at);
    [[nodiscard]] bool validate_invite_token(u16 token, f64 now_seconds) const noexcept;
    void set_spawn_points(std::vector<SpawnPoint> spawns);
    void set_move_params(const physics::PlayerMoveParams& params) noexcept;
    void apply_external_damage(u8 slot, f32 hp_loss);

    // Advances incoming UDP packets, simulates players against `collision`, and broadcasts delta snapshots.
    void tick(const physics::BspCollisionWorld& collision, f64 now_seconds, f32 dt);

    [[nodiscard]] bool is_running() const noexcept { return running_; }
    [[nodiscard]] u16 bound_port() const noexcept { return socket_.local_port(); }
    [[nodiscard]] u32 connected_player_count() const noexcept;
    [[nodiscard]] const ServerConfig& config() const noexcept { return config_; }
    [[nodiscard]] u32 snapshot_sequence() const noexcept { return snapshot_seq_; }
    [[nodiscard]] const MatchNetState& match_state() const noexcept { return match_state_; }

    void broadcast_chat(u8 sender_slot, std::string_view sender_name, std::string_view text,
                        bool team_only = false, TeamId sender_team = TeamId::None);
    void set_world_entity_states(std::vector<WorldEntityNetState> states) {
        world_entities_ = std::move(states);
    }
    void set_npc_states(std::vector<NpcNetState> states) {
        npc_states_ = std::move(states);
    }
    void set_bot_states(std::vector<PlayerNetState> bots) {
        bot_states_ = std::move(bots);
        config_.bot_count = static_cast<u8>(std::min<std::size_t>(bot_states_.size(), 31u));
    }
    [[nodiscard]] const std::vector<PlayerNetState>& bot_states() const noexcept { return bot_states_; }
    [[nodiscard]] std::vector<BotHitEvent> take_bot_hit_events() {
        auto out = std::move(bot_hit_events_);
        bot_hit_events_.clear();
        return out;
    }
    void set_voice_enabled(bool enabled) noexcept { config_.voice_enabled = enabled; }
    void set_alltalk(bool enabled) noexcept { config_.alltalk = enabled; }
    void set_allow_sprint(bool enabled);
    [[nodiscard]] bool voice_enabled() const noexcept { return config_.voice_enabled; }
    [[nodiscard]] bool alltalk() const noexcept { return config_.alltalk; }
    [[nodiscard]] bool allow_sprint() const noexcept { return config_.allow_sprint; }

    // Direct host admin APIs
    bool kick_player(u8 slot, std::string_view reason = "Kicked by server");
    void ban_ip(u32 ipv4_be);
    void unban_all();
    [[nodiscard]] std::string status_report() const;
    void restart_match();
    void trigger_map_change(std::string_view map_name);
    [[nodiscard]] std::optional<std::string> take_pending_map_change();

private:
    struct PosSample {
        f64 time = 0.0;
        Vec3 origin_goldsrc{};
        bool crouching = false;
    };

    struct ChallengeEntry {
        NetAddress address{};
        u32 token = 0;
        f64 issued_at = 0.0;
    };

    struct ClientSlot {
        bool active = false;
        u8 slot_index = 0;
        NetAddress address{};
        NetChannel channel;
        std::string name;
        std::string model_name = "gordon";
        TeamId team = TeamId::None;
        bool spectating = false;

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
        u32 session_token = 0;
        u32 spread_rng = 0x1337BEEFu;

        struct SentSnapshotRecord {
            u32 seq = 0;
            std::vector<PlayerNetState> states;
        };
        static constexpr std::size_t kSentSnapRingSize = 32;
        static constexpr std::size_t kHistorySize = 32;

        std::vector<PosSample> history;
        u32 history_cursor = 0;
        std::vector<SentSnapshotRecord> sent_snaps;
        bool has_baseline = false;
        u32 cmds_this_tick = 0;
        f32 cmd_dt_this_tick = 0.0f;
        f64 chat_window_start = -1.0;
        u32 chat_window_count = 0;
        f64 voice_window_start = -1.0;
        u32 voice_window_samples = 0;
        f64 last_team_change_time = -10.0;
    };

    struct RconRateEntry {
        u32 ipv4_host = 0;
        u32 failures = 0;
        f64 window_start = 0.0;
        f64 locked_until = 0.0;
    };

    void process_incoming(const physics::BspCollisionWorld& collision, f64 now_seconds);
    void handle_oob_packet(const NetAddress& src, std::span<const u8> data, f64 now_seconds);
    void handle_rcon_packet(const NetAddress& src, std::span<const u8> body, f64 now_seconds);
    void handle_client_payload(ClientSlot& cl, const physics::BspCollisionWorld& collision, std::span<const u8> payload, f64 now_seconds);
    void spawn_player(ClientSlot& cl);
    [[nodiscard]] TeamId pick_balanced_team() const noexcept;
    [[nodiscard]] bool is_ip_banned(u32 ipv4_host) const noexcept;
    [[nodiscard]] u32 issue_challenge(const NetAddress& addr, f64 now_seconds);
    [[nodiscard]] bool verify_challenge(const NetAddress& addr, u32 token, f64 now_seconds) noexcept;
    void apply_damage(ClientSlot& shooter, ClientSlot& victim, f32 raw_damage,
                      world::WeaponId weapon, bool headshot,
                      u32& out_total_damage, bool& out_killed);
    void send_hit_confirm(ClientSlot& shooter, u8 victim_slot, u8 damage, bool killed, bool headshot);
    void resolve_hitscan(ClientSlot& shooter, const physics::BspCollisionWorld& collision, const world::WeaponFireEvent& fire_ev, f64 now_seconds);
    void broadcast_snapshots(f64 now_seconds);
    void broadcast_match_state();
    void send_match_state_to(ClientSlot& cl);
    void check_match_rules(f32 dt, f64 now_seconds);
    void send_reliable_to_all(std::span<const u8> bytes);
    [[nodiscard]] PlayerNetState build_player_state(const ClientSlot& cl) const;
    [[nodiscard]] PosSample sample_lag_comp_origin(const ClientSlot& target, f64 query_time) const noexcept;
    [[nodiscard]] std::string execute_rcon_command(std::string_view cmd);

    bool running_ = false;
    ServerConfig config_{};
    UdpSocket socket_;
    std::vector<ClientSlot> clients_;
    std::vector<SpawnPoint> spawn_points_;
    physics::PlayerMoveParams move_params_{};
    std::vector<u32> banned_ips_;
    std::vector<ChallengeEntry> challenges_;
    u32 challenge_rng_ = 0xA5A55A5Au;

    MatchNetState match_state_{};
    f32 intermission_timer_ = 0.0f;
    f64 last_match_state_broadcast_ = -10.0;
    std::size_t map_cycle_index_ = 0;
    std::optional<std::string> pending_map_change_;

    u32 snapshot_seq_ = 0;
    f64 start_time_ = 0.0;
    f64 last_snapshot_time_ = 0.0;
    f64 a2s_window_start_ = -1.0;
    f64 lan_window_start_ = -1.0;
    f64 last_master_heartbeat_ = -100.0;
    struct ActiveInviteToken { u16 token = 0; f64 expires_at = 0.0; };
    std::vector<ActiveInviteToken> invite_tokens_;
    std::vector<RconRateEntry> rcon_rate_limits_;
    u32 a2s_window_count_ = 0;
    u32 lan_window_count_ = 0;
    std::vector<WorldEntityNetState> world_entities_;
    std::vector<NpcNetState> npc_states_;
    std::vector<PlayerNetState> bot_states_;
    std::vector<BotHitEvent> bot_hit_events_;
};

} // namespace gsr::net
