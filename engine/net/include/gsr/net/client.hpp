#pragma once

#include "gsr/core/math.hpp"
#include "gsr/core/types.hpp"
#include "gsr/net/netchan.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/net/udp_socket.hpp"
#include "gsr/net/voice.hpp"
#include "gsr/physics/bsp_collision.hpp"
#include "gsr/physics/player_move.hpp"

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::net {

enum class ClientConnState {
    Disconnected,
    Connecting,
    Connected
};

// Interpolated remote player pose for smooth 120+ FPS rendering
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
    TeamId team = TeamId::None;
    std::string model_name = "gordon";
    bool spectating = false;

    // `yaw` is the view of a person, but the direction on the map for a bot. Models stand along the second one.
    [[nodiscard]] f32 model_yaw() const noexcept { return slot >= kBotSlotBase ? yaw : math::kPi * 0.5f - yaw; }
    [[nodiscard]] f32 view_yaw() const noexcept { return slot >= kBotSlotBase ? math::kPi * 0.5f - yaw : yaw; }
};

struct ReceivedVoicePacket {
    u8 sender_slot = 0;
    std::string speaker_name;
    std::vector<i16> pcm_16k;
};

// Blocking HTTP FastDL helper (`sv_downloadurl`) with 32 MiB cap, overall deadline and IEEE CRC32 verification.
// The URL comes from the remote server: use `FastDlTask` on the game thread, which never blocks a frame.
[[nodiscard]] bool fetch_fastdl_map_http(
    std::string_view base_url,
    std::string_view clean_map_basename,
    u32 expected_crc32,
    std::vector<u8>& out_bytes,
    std::string& out_error,
    f64 max_seconds = 120.0,
    const std::atomic<bool>* cancel = nullptr
);

// Runs one FastDL request on a background thread. Destroying the task abandons the request without waiting for it.
class FastDlTask {
public:
    FastDlTask(std::string base_url, std::string clean_map_basename, u32 expected_crc32, f64 max_seconds = 120.0);
    ~FastDlTask();
    FastDlTask(const FastDlTask&) = delete;
    FastDlTask& operator=(const FastDlTask&) = delete;

    [[nodiscard]] bool finished() const noexcept;
    // Valid once finished(): true and the verified bytes, or false and a reason.
    [[nodiscard]] bool take_result(std::vector<u8>& out_bytes, std::string& out_error);
    [[nodiscard]] const std::string& map_name() const noexcept { return map_name_; }

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
    std::string map_name_;
};

// GoldSrc multiplayer UDP client with client-side movement prediction/smooth reconciliation,
// timestamped snapshot ring interpolation, challenge-response auth, same-socket STUN / Hole-Punch /
// RelayForward symmetric-NAT tunneling, CRC32-verified map downloads, and NetGraph telemetry.
class NetClient {
public:
    NetClient();
    ~NetClient() { disconnect(); }

    NetClient(const NetClient&) = delete;
    NetClient& operator=(const NetClient&) = delete;

    void configure_relay(NetAddress relay_addr, bool force_tunnel = false) noexcept;
    [[nodiscard]] bool is_using_relay_tunnel() const noexcept { return using_relay_tunnel_; }
    [[nodiscard]] std::optional<NetAddress> stun_reflexive_address() const noexcept {
        return has_stun_reflexive_ ? std::optional<NetAddress>(stun_reflexive_addr_) : std::nullopt;
    }

    [[nodiscard]] Result<bool> connect(
        const NetAddress& server_addr,
        std::string player_name,
        f64 now_seconds,
        std::string password = {},
        std::string player_model = "gordon"
    );
    void disconnect();

    // Sends local MoveCommand input to the server and drains incoming snapshots & events.
    void send_user_cmd(const physics::MoveCommand& cmd, u8 weapon_id, f32 dt, f64 now_seconds,
                       std::optional<Vec3> predicted_origin_goldsrc = std::nullopt);
    void poll(f64 now_seconds);

    // Reconciles local predicted PlayerMove against the latest server snapshot when drift occurs.
    void reconcile_local_player(physics::PlayerMove& local_player, const physics::BspCollisionWorld& collision,
                                const physics::ZoneQuery& zones = {});

    // Decays and returns the smooth reconciliation visual offset (GoldSrc units) over ~80 ms.
    [[nodiscard]] Vec3 sample_reconcile_offset_goldsrc(f32 dt) noexcept;

    void set_interp_delay(f32 sec) noexcept;
    [[nodiscard]] f32 interp_delay() const noexcept { return interp_delay_; }

    void send_chat(std::string_view text, bool team_only = false);
    void send_team_select(TeamId team);
    void send_spectate(bool enabled);
    void send_buy_request(BuyActionKind kind, std::string_view classname = {});
    void send_spray(u8 logo_id, Vec3 pos_goldsrc, Vec3 normal_goldsrc);
    void send_rcon(std::string_view password, std::string_view cmd);
    void send_voice_pcm(std::span<const i16> pcm_16k);
    void tick(f32 dt) noexcept;

    // Map CRC32 / FastDL / Chunked In-Band UDP Download APIs
    [[nodiscard]] u32 server_map_crc32() const noexcept { return server_map_crc32_; }
    [[nodiscard]] u32 server_map_size_bytes() const noexcept { return server_map_size_; }
    [[nodiscard]] bool server_allows_download() const noexcept { return server_allow_download_; }
    [[nodiscard]] const std::string& server_download_url() const noexcept { return server_download_url_; }
    bool begin_inband_map_download(std::string_view map_name, u32 expected_size, u32 expected_crc32);
    void cancel_map_download() noexcept;
    [[nodiscard]] const MapTransferStatus& map_transfer_status() const noexcept { return map_dl_status_; }
    [[nodiscard]] bool take_completed_map_download(std::string& out_clean_filename, std::vector<u8>& out_bytes);

    [[nodiscard]] ClientConnState state() const noexcept { return state_; }
    [[nodiscard]] bool is_connected() const noexcept { return state_ == ClientConnState::Connected; }
    [[nodiscard]] u8 local_slot() const noexcept { return local_slot_; }
    [[nodiscard]] u32 ping_ms() const noexcept { return channel_.ping_ms(); }
    [[nodiscard]] u32 snapshots_received() const noexcept { return snapshots_received_; }
    [[nodiscard]] const std::string& server_map() const noexcept { return server_map_; }
    [[nodiscard]] const std::string& server_hostname() const noexcept { return server_hostname_; }
    [[nodiscard]] const std::string& reject_reason() const noexcept { return reject_reason_; }
    [[nodiscard]] const NetAddress& server_address() const noexcept { return server_addr_; }
    [[nodiscard]] const MatchNetState& match_state() const noexcept { return match_state_; }
    [[nodiscard]] const CsRoundNetState& cs_round_state() const noexcept { return cs_round_state_; }
    [[nodiscard]] NetGraphStats net_graph_stats() const noexcept;

    // Smoothly interpolated remote players (excluding local slot)
    [[nodiscard]] std::vector<RemotePlayerRenderState> sample_remote_players(f64 now_seconds) const;
    // Full player list (including local player) for TAB Scoreboard
    [[nodiscard]] std::vector<PlayerNetState> active_players() const;
    [[nodiscard]] const std::vector<PlayerNetState>& bot_states() const noexcept { return bot_states_; }
    [[nodiscard]] const PlayerNetState* local_player_state() const noexcept;

    [[nodiscard]] std::vector<ChatMessageEvent> take_chat_events();
    [[nodiscard]] std::vector<KillFeedEvent> take_kill_events();
    [[nodiscard]] std::vector<RemoteWeaponFireEvent> take_weapon_fire_events();
    [[nodiscard]] std::vector<WorldEntityNetState> take_world_entity_states();
    [[nodiscard]] std::optional<MapChangeEvent> take_map_change_event();
    [[nodiscard]] std::vector<HitConfirmEvent> take_hit_confirm_events();
    [[nodiscard]] std::vector<NetProjectileEvent> take_projectile_events();
    [[nodiscard]] std::vector<NpcNetState> take_npc_states();
    [[nodiscard]] std::optional<NetLoadoutSync> take_loadout_sync();
    [[nodiscard]] std::vector<ServerPickupNetEvent> take_pickup_events();
    [[nodiscard]] std::vector<SprayNetEvent> take_spray_events();
    [[nodiscard]] std::vector<std::string> take_rcon_replies();
    [[nodiscard]] std::vector<ReceivedVoicePacket> consume_voice_packets();
    [[nodiscard]] std::vector<std::string> active_voice_speakers() const;

private:
    struct PredictedCmd {
        u32 seq = 0;
        physics::MoveCommand cmd{};
        f32 dt = 0.016f;
        Vec3 predicted_origin_goldsrc{};
        bool has_predicted_origin = false;
    };

    struct TimedSnapshot {
        u32 seq = 0;
        f64 recv_time = 0.0;
        f32 server_time = 0.0f;
        std::vector<PlayerNetState> players;
    };

    static constexpr std::size_t kSnapRingSize = 32;
    static constexpr std::size_t kPredRingSize = 64;

    bool send_raw_to_server(std::span<const u8> bytes);
    void send_stun_and_hole_punch();
    bool unwrap_relay_datagram(const NetAddress& raw_src, std::span<const u8>& inout_datagram);
    void send_challenge_request(f64 now_seconds);
    void send_connect_handshake(f64 now_seconds);
    void handle_oob(std::span<const u8> data, f64 now_seconds);
    void handle_payload(std::span<const u8> payload, f64 now_seconds);
    void handle_map_chunk_data(u32 chunk_idx, u32 total_bytes, u32 crc32, std::span<const u8> chunk);
    void pump_map_download_requests(f64 now_seconds);
    void update_bandwidth_stats(f64 now_seconds) noexcept;

    ClientConnState state_ = ClientConnState::Disconnected;
    UdpSocket socket_;
    NetAddress server_addr_{};
    NetAddress relay_addr_{};
    bool force_relay_tunnel_ = false;
    bool using_relay_tunnel_ = false;
    NetAddress stun_reflexive_addr_{};
    bool has_stun_reflexive_ = false;
    NetChannel channel_;
    std::string player_name_ = "Freeman";
    std::string player_password_;
    std::string player_model_ = "gordon";
    std::string server_map_;
    std::string server_hostname_;
    std::string reject_reason_;
    f64 connect_start_time_ = 0.0;

    u32 server_map_crc32_ = 0;
    u32 server_map_size_ = 0;
    bool server_allow_download_ = false;
    std::string server_download_url_;

    // Chunked UDP map transfer state
    MapTransferStatus map_dl_status_{};
    std::string map_dl_clean_name_;
    std::vector<u8> map_dl_buffer_;
    std::vector<u8> map_dl_chunk_received_;
    u32 map_dl_total_chunks_ = 0;
    u32 map_dl_next_req_chunk_ = 0;
    f64 map_dl_last_req_time_ = 0.0;
    bool map_dl_ready_to_consume_ = false;

    u32 challenge_token_ = 0;
    bool challenge_received_ = false;
    u32 connect_retries_ = 0;

    u8 local_slot_ = 0;
    u8 max_players_ = 8;
    u16 server_tickrate_ = 60;
    u32 out_cmd_seq_ = 0;
    u32 last_snap_seq_ = 0;
    u32 last_acked_cmd_ = 0;
    u32 snapshots_received_ = 0;
    f64 last_connect_attempt_ = 0.0;
    bool has_unreconciled_snap_ = false;

    f32 interp_delay_ = 0.05f;
    Vec3 smooth_err_goldsrc_{};

    std::vector<PlayerNetState> curr_players_;
    std::vector<TimedSnapshot> snap_ring_;
    std::vector<PredictedCmd> pred_ring_;

    MatchNetState match_state_{};
    CsRoundNetState cs_round_state_{};
    std::optional<NetLoadoutSync> latest_loadout_sync_;
    std::vector<ServerPickupNetEvent> pickup_events_;
    std::vector<SprayNetEvent> spray_events_;
    std::optional<MapChangeEvent> map_change_event_;
    std::vector<ChatMessageEvent> chat_events_;
    std::vector<KillFeedEvent> kill_events_;
    std::vector<RemoteWeaponFireEvent> weapon_events_;
    std::vector<HitConfirmEvent> hit_confirm_events_;
    std::vector<NetProjectileEvent> projectile_events_;
    std::vector<NpcNetState> npc_states_;
    bool has_npc_states_ = false;
    std::vector<PlayerNetState> bot_states_;
    std::vector<std::string> rcon_replies_;
    std::vector<WorldEntityNetState> world_entity_states_;
    bool has_world_entity_states_ = false;

    // NetGraph telemetry window
    f64 bw_window_start_ = 0.0;
    u64 bw_last_bytes_in_ = 0;
    u64 bw_last_bytes_out_ = 0;
    u32 bw_last_snaps_ = 0;
    f32 in_kbps_ = 0.0f;
    f32 out_kbps_ = 0.0f;
    f32 snap_rate_hz_ = 20.0f;

    // Voice chat state (IMA-ADPCM encoder + bounded jitter/receive queue + HUD speaker timers)
    VoiceCodecState voice_encode_state_{};
    u16 voice_out_seq_ = 0;
    f64 last_poll_time_ = 0.0;
    std::vector<ReceivedVoicePacket> incoming_voice_;
    std::array<f32, kMaxPlayers> speaker_activity_{};
    std::array<u16, kMaxPlayers> voice_last_seq_{};
    std::array<bool, kMaxPlayers> voice_has_seq_{};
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

    [[nodiscard]] bool is_scanning() const noexcept { return scanning_; }
    [[nodiscard]] const std::vector<ServerBrowserEntry>& results() const noexcept { return results_; }

private:
    UdpSocket socket_;
    f64 query_sent_time_ = 0.0;
    bool scanning_ = false;
    std::vector<ServerBrowserEntry> results_;
};

} // namespace gsr::net
