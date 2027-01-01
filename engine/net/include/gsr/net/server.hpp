#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/netchan.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/net/udp_socket.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"
#include "gsr/world/mod_weapons.hpp"
#include "gsr/world/weapons.hpp"

#include <array>
#include <functional>
#include <optional>
#include <span>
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

    // CS 1.6 Authoritative Round & Economy Director
    bool cs_round_mode = false; // Auto-enabled when game_dir == "cstrike" or set true
    f32 cs_freezetime_s = 3.0f;
    f32 cs_roundtime_s = 105.0f;
    f32 cs_buytime_s = 90.0f;
    f32 cs_c4timer_s = 45.0f;
    int cs_startmoney = 800;

    // Map Integrity, In-Band Chunked Transfer (sv_allowdownload) & HTTP FastDL (sv_downloadurl)
    bool allow_download = true;
    std::string download_url;

    // Spraypaint cooldown (decalfrequency)
    f32 decal_frequency_s = 30.0f;
};

// Parses classic GoldSrc mapcycle.txt text (1 map per line; ignores //, #, ; comments & blank lines).
[[nodiscard]] std::vector<std::string> parse_mapcycle_text(std::string_view content);

struct SpawnPoint {
    Vec3 eye_yup{};
    f32 yaw = 0.0f;
    TeamId team = TeamId::None;
};

// Authoritative GoldSrc multiplayer server (listen or dedicated) with delta-compressed snapshots,
// lerped (0.5*RTT + cl_interp) multi-hitgroup lag compensation (players + bots), authoritative CS 1.6
// round/economy rules, in-flight projectiles & DM pickup respawns, same-socket STUN / RelayForward tunneling,
// and CRC32-verified chunked map downloads + FastDL metadata.
class NetServer {
public:
    NetServer();
    ~NetServer() { stop(); }

    NetServer(const NetServer&) = delete;
    NetServer& operator=(const NetServer&) = delete;

    [[nodiscard]] Result<bool> start(const ServerConfig& cfg);
    void stop();

    // Update map metadata, binary payload (for CRC32 + sv_allowdownload), pickups, bombsites & spawns
    void set_map_info(std::string map_name, Vec3 spawn_eye_yup, f32 spawn_yaw);
    void set_map_binary(std::span<const u8> bsp_bytes);
    void set_allow_download(bool allow) noexcept { config_.allow_download = allow; }
    void set_download_url(std::string url) { config_.download_url = std::move(url); }
    void set_decal_frequency(f32 sec) noexcept { config_.decal_frequency_s = (sec >= 0.0f) ? sec : 0.0f; }
    void set_map_cycle(std::vector<std::string> cycle);
    [[nodiscard]] std::string next_map_name() const;
    [[nodiscard]] const std::string& nominated_map() const noexcept { return nominated_map_; }
    [[nodiscard]] u32 map_crc32() const noexcept { return map_crc32_; }
    [[nodiscard]] u32 map_size_bytes() const noexcept { return static_cast<u32>(map_bsp_bytes_.size()); }
    void set_map_pickups(std::vector<ServerPickupDef> pickups);
    // What the map does to a player: its zones, and the floor that a teleport sends them to. Without it, the server would pull
    // everybody back who uses a jump pad or a teleport.
    using TeleportQuery = std::function<std::optional<Vec3>(const physics::PlayerMove&)>;
    void set_map_rules(physics::ZoneQuery zones, TeleportQuery teleport) {
        zones_ = std::move(zones);
        teleport_ = std::move(teleport);
    }
    void set_bombsite_centers(std::vector<Vec3> sites_goldsrc);
    // What happens in the match of the host: its bots plant and defuse, and its hostages are freed
    void report_bomb_planted(Vec3 pos_goldsrc);
    void report_bomb_exploded();
    void report_round_won(u8 winner_team, std::string_view reason);

    void set_bot_count(u8 count) noexcept { config_.bot_count = count; }
    void set_game_dir(std::string dir);
    void register_invite_token(u16 token, f64 expires_at);
    [[nodiscard]] bool validate_invite_token(u16 token, f64 now_seconds) const noexcept;
    void set_spawn_points(std::vector<SpawnPoint> spawns);
    void set_move_params(const physics::PlayerMoveParams& params) noexcept;
    void apply_external_damage(u8 slot, f32 hp_loss);

    // Advances incoming UDP packets, simulates players/projectiles/pickups/CS rounds, and broadcasts snapshots.
    void tick(const physics::BspCollisionWorld& collision, f64 now_seconds, f32 dt);

    [[nodiscard]] bool is_running() const noexcept { return running_; }
    [[nodiscard]] u16 bound_port() const noexcept { return socket_.local_port(); }
    [[nodiscard]] std::optional<NetAddress> stun_reflexive_address() const noexcept {
        return has_stun_reflexive_ ? std::optional<NetAddress>(stun_reflexive_addr_) : std::nullopt;
    }
    [[nodiscard]] u32 connected_player_count() const noexcept;
    [[nodiscard]] const ServerConfig& config() const noexcept { return config_; }
    [[nodiscard]] u32 snapshot_sequence() const noexcept { return snapshot_seq_; }
    [[nodiscard]] const MatchNetState& match_state() const noexcept { return match_state_; }
    [[nodiscard]] const CsRoundNetState& cs_round_state() const noexcept { return cs_round_; }
    [[nodiscard]] bool is_cs_mode() const noexcept { return cs_mode_active_; }

    void broadcast_chat(u8 sender_slot, std::string_view sender_name, std::string_view text,
                        bool team_only = false, TeamId sender_team = TeamId::None,
                        u8 extra_chat_flags = 0u);
    void set_world_entity_states(std::vector<WorldEntityNetState> states) {
        world_entities_ = std::move(states);
    }
    void set_npc_states(std::vector<NpcNetState> states) {
        npc_states_ = std::move(states);
    }
    void set_bot_states(std::vector<PlayerNetState> bots, f64 now_seconds = -1.0);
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
    bool unban_ip(u32 ipv4_be);
    void unban_all();
    [[nodiscard]] std::string status_report() const;
    void restart_match();
    void trigger_map_change(std::string_view map_name);
    [[nodiscard]] std::optional<std::string> take_pending_map_change();
    [[nodiscard]] std::vector<std::string> take_pending_rcon_engine_commands();

private:
    static constexpr std::size_t kHistorySize = 64;
    static constexpr std::size_t kMaxBotHistorySlots = 32;

    struct PosSample {
        f64 time = 0.0;
        Vec3 origin_goldsrc{};
        f32 yaw = 0.0f;
        bool crouching = false;
    };

    struct ChallengeEntry {
        NetAddress address{};
        u32 token = 0;
        f64 issued_at = 0.0;
    };

    struct ServerProjectile {
        u8 owner_slot = 0;
        u8 weapon_net_id = 5;
        world::ProjectileKind kind = world::ProjectileKind::HandGrenade;
        Vec3 pos_g{};
        Vec3 vel_g{};
        Vec3 wall_normal_g{};
        f32 damage = 100.0f;
        f32 splash_radius = 200.0f;
        f32 fuse_s = 2.5f;
        f32 arm_timer_s = 0.0f;
        bool armed = false;
        bool bounce = true;
        bool detonate_on_touch = false;
    };

    struct ServerPickupRuntime {
        ServerPickupDef def{};
        bool available = true;
        f32 respawn_timer_s = 0.0f;
    };

    struct ClientSlot {
        bool active = false;
        u8 slot_index = 0;
        NetAddress address{};
        NetAddress relay_via{};
        bool uses_relay = false;
        NetChannel channel;
        std::string name;
        std::string model_name = "gordon";
        TeamId team = TeamId::None;
        bool spectating = false;

        physics::PlayerMove move;
        world::WeaponArsenal weapons;
        world::ModArsenal cs_weapons;
        u8 active_net_wid = 1;
        bool has_helmet = false;
        bool has_defuser = false;
        bool has_c4 = false;
        bool loadout_dirty = true;
        f32 c4_action_progress_s = 0.0f;

        f32 yaw = 0.0f;
        f32 pitch = 0.0f;
        f32 health = 100.0f;
        f32 armor = 25.0f;
        bool dead = false;
        f32 respawn_timer = 0.0f;
        i16 frags = 0;
        i16 deaths = 0;
        u8 last_buttons = 0;
        u8 client_interp_ms = 50;
        u32 last_cmd_seq = 0;
        u32 last_acked_snap = 0;
        u32 session_token = 0;
        u32 spread_rng = 0x1337BEEFu;

        struct SentSnapshotRecord {
            u32 seq = 0;
            std::vector<PlayerNetState> states;
        };
        static constexpr std::size_t kSentSnapRingSize = 32;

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
        f64 last_spray_time = -100.0;
        bool rtv_voted = false;
    };

    struct AuthRateEntry {
        u32 ipv4_host = 0;
        u32 failures = 0;
        f64 window_start = 0.0;
        f64 locked_until = 0.0;
    };

    bool send_raw_to(const NetAddress& dst, std::span<const u8> bytes, const NetAddress& relay_via = {}, bool via_relay = false);
    void process_incoming(const physics::BspCollisionWorld& collision, f64 now_seconds);
    void handle_oob_packet(const NetAddress& src, std::span<const u8> data, f64 now_seconds,
                           const NetAddress& relay_via = {}, bool via_relay = false);
    void handle_rcon_packet(const NetAddress& src, std::span<const u8> body, f64 now_seconds,
                            const NetAddress& relay_via = {}, bool via_relay = false);
    void handle_client_payload(ClientSlot& cl, const physics::BspCollisionWorld& collision, std::span<const u8> payload, f64 now_seconds);
    void spawn_player(ClientSlot& cl, bool preserve_cs_loadout = false);
    [[nodiscard]] TeamId pick_balanced_team() const noexcept;
    [[nodiscard]] bool is_ip_banned(u32 ipv4_host) const noexcept;
    [[nodiscard]] u32 issue_challenge(const NetAddress& addr, f64 now_seconds);
    [[nodiscard]] bool verify_challenge(const NetAddress& addr, u32 token, f64 now_seconds) noexcept;

    void apply_damage(ClientSlot& shooter, ClientSlot& victim, f32 raw_damage,
                      u8 net_weapon_id, bool headshot, i32 hitgroup, f32 armor_penetration,
                      u32& out_total_damage, bool& out_killed);
    void send_hit_confirm(ClientSlot& shooter, u8 victim_slot, u8 damage, bool killed, bool headshot);
    void resolve_hitscan(ClientSlot& shooter, const physics::BspCollisionWorld& collision,
                         const world::WeaponFireEvent& fire_ev, u8 net_weapon_id,
                         f32 armor_penetration, f32 range_modifier, bool silenced, f64 now_seconds);
    void resolve_cs_fire(ClientSlot& shooter, const physics::BspCollisionWorld& collision,
                         const world::ModFireEvent& cs_ev, f64 now_seconds);

    // Authoritative CS 1.6 round/buy/C4 director (server_cs_rules.cpp)
    void init_cs_round_director();
    void start_new_cs_round(bool full_reset);
    void end_cs_round(u8 winner_team, std::string_view reason);
    void step_cs_round_director(const physics::BspCollisionWorld& collision, f32 dt, f64 now_seconds);
    [[nodiscard]] bool is_client_in_buy_zone(const ClientSlot& cl) const noexcept;
    void handle_buy_request(ClientSlot& cl, BuyActionKind kind, std::string_view classname);
    void send_loadout_sync(ClientSlot& cl);
    void broadcast_cs_round_state();
    void send_cs_round_state_to(ClientSlot& cl);

    // Authoritative server projectiles, DM pickup respawns & chunked map transfer (server_projectiles.cpp)
    void spawn_server_projectile(ClientSlot& shooter, u8 net_weapon_id, world::ProjectileKind kind,
                                 Vec3 eye_g, Vec3 dir_g, f32 speed, f32 damage, f32 splash_r, f32 fuse_s);
    void detonate_client_satchels(ClientSlot& shooter);
    void send_projectile(const ServerProjectile& sp, Vec3 at_g, bool is_gone);
    [[nodiscard]] std::optional<Vec3> laser_dot_of(const ClientSlot& shooter, const physics::BspCollisionWorld& collision) const;
    void step_server_projectiles(const physics::BspCollisionWorld& collision, f32 dt);
    void step_server_pickups(f32 dt);
    void send_all_pickup_states_to(ClientSlot& cl);
    void handle_map_chunk_request(ClientSlot& cl, u32 chunk_index);

    void broadcast_snapshots(f64 now_seconds);
    void broadcast_match_state();
    void send_match_state_to(ClientSlot& cl);
    void check_match_rules(f32 dt, f64 now_seconds);
    void send_reliable_to_all(std::span<const u8> bytes);
    [[nodiscard]] PlayerNetState build_player_state(const ClientSlot& cl) const;
    [[nodiscard]] static PosSample lerp_history_ring(const std::vector<PosSample>& ring, PosSample fallback, f64 query_time) noexcept;
    [[nodiscard]] PosSample sample_lag_comp_origin(const ClientSlot& target, f64 query_time) const noexcept;
    [[nodiscard]] PosSample sample_bot_lag_comp_origin(std::size_t bot_idx, const PlayerNetState& fallback, f64 query_time) const noexcept;
    void handle_chat_command(ClientSlot& cl, std::string_view raw_text);
    void evaluate_rtv_threshold();
    [[nodiscard]] std::string format_timeleft_str() const;
    [[nodiscard]] std::string execute_rcon_command(std::string_view cmd);

    bool running_ = false;
    bool cs_mode_active_ = false;
    ServerConfig config_{};
    UdpSocket socket_;
    NetAddress stun_reflexive_addr_{};
    bool has_stun_reflexive_ = false;
    std::vector<ClientSlot> clients_;
    std::vector<SpawnPoint> spawn_points_;
    std::vector<Vec3> bombsite_centers_g_;
    physics::PlayerMoveParams move_params_{};
    std::vector<u32> banned_ips_;
    std::vector<ChallengeEntry> challenges_;
    u32 challenge_rng_ = 0xA5A55A5Au;

    MatchNetState match_state_{};
    CsRoundNetState cs_round_{};
    f32 buy_timer_remaining_s_ = 0.0f;
    u8 t_loss_streak_ = 0;
    u8 ct_loss_streak_ = 0;
    u8 planted_by_slot_ = 255;

    f32 intermission_timer_ = 0.0f;
    f64 last_match_state_broadcast_ = -10.0;
    f64 last_tick_now_s_ = 0.0;
    std::size_t map_cycle_index_ = 0;
    std::string nominated_map_;
    std::optional<std::string> pending_map_change_;
    std::vector<std::string> pending_rcon_engine_commands_;

    std::vector<u8> map_bsp_bytes_;
    u32 map_crc32_ = 0;
    std::vector<ServerProjectile> active_projectiles_;
    std::vector<ServerPickupRuntime> server_pickups_;
    physics::ZoneQuery zones_;
    TeleportQuery teleport_;

    u32 snapshot_seq_ = 0;
    f64 start_time_ = 0.0;
    f64 last_snapshot_time_ = 0.0;
    f64 a2s_window_start_ = -1.0;
    f64 lan_window_start_ = -1.0;
    f64 last_master_heartbeat_ = -100.0;
    struct ActiveInviteToken { u16 token = 0; f64 expires_at = 0.0; };
    std::vector<ActiveInviteToken> invite_tokens_;
    using AuthRateTable = std::vector<AuthRateEntry>;
    [[nodiscard]] static bool auth_locked(const AuthRateTable& table, u32 ipv4_host, f64 now_seconds) noexcept;
    static void record_auth_failure(AuthRateTable& table, u32 ipv4_host, f64 now_seconds, u32 max_failures);
    static void clear_auth_failures(AuthRateTable& table, u32 ipv4_host) noexcept;
    AuthRateTable rcon_rate_limits_;
    AuthRateTable join_rate_limits_; // Wrong passwords and Room Code tokens
    u32 a2s_window_count_ = 0;
    u32 lan_window_count_ = 0;
    std::vector<WorldEntityNetState> world_entities_;
    std::vector<NpcNetState> npc_states_;
    std::vector<PlayerNetState> bot_states_;
    std::array<std::vector<PosSample>, kMaxBotHistorySlots> bot_history_{};
    std::array<u32, kMaxBotHistorySlots> bot_history_cursor_{};
    std::vector<BotHitEvent> bot_hit_events_;
};

} // namespace gsr::net
