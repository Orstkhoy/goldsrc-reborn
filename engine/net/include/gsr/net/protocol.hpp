#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/net_weapons.hpp"
#include "gsr/net/udp_socket.hpp"
#include "gsr/world/weapons.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace gsr::net {

inline constexpr u32 kOobMagic = 0xFFFFFFFFu;
inline constexpr u16 kDefaultPort = 27015u;
inline constexpr u8 kGsrProtocolVersion = 48u; // Aligned with GoldSrc protocol 48
inline constexpr u32 kMaxPlayers = 16u;
inline constexpr std::size_t kMaxDatagramBytes = 1400u;
inline constexpr std::size_t kMaxFragmentPayload = 1152u;
inline constexpr std::size_t kMapDownloadChunkBytes = 1024u;
inline constexpr std::size_t kMaxMapDownloadBytes = 32u * 1024u * 1024u; // 32 MiB cap

enum class GameMode : u8 {
    Deathmatch = 0,
    TeamDeathmatch = 1,
    Coop = 2
};

enum class TeamId : u8 {
    None = 0,
    Red = 1,
    Blue = 2,
    Spectator = 3
};

// Out-of-band (connectionless) packet types prefixed with 0xFFFFFFFF
enum class OobType : u8 {
    A2S_InfoQuery     = 'T', // Standard Source/GoldSrc "Source Engine Query\0"
    S2A_InfoResponse  = 'I', // Standard Source/GoldSrc A2S_INFO reply (0x49)
    GsrLanDiscover    = 0x61,
    GsrLanReply       = 0x62,
    C2S_Connect       = 0x63,
    S2C_Accept        = 0x64,
    S2C_Reject        = 0x65,
    C2S_Disconnect    = 0x66,
    C2S_GetChallenge  = 0x67,
    S2C_Challenge     = 0x68,
    C2S_Rcon          = 0x69,
    S2C_RconReply     = 0x6A
};

// Connected NetChannel message IDs
enum class MsgType : u8 {
    Nop             = 0,
    ServerInfo      = 1,
    UserCmd         = 2,
    Snapshot        = 3,
    Chat            = 4,
    KillEvent       = 5,
    WeaponFire      = 6,
    Disconnect      = 7,
    MapChange       = 8,
    MatchState      = 9,
    ProjectileEvent = 10,
    HitConfirm      = 11,
    TeamSelect      = 12,
    Spectate        = 13,
    NpcSnapshot     = 14,
    BotSnapshot     = 15,
    BuyRequest      = 16,
    LoadoutSync     = 17,
    CsRoundState    = 18,
    PickupState     = 19,
    SprayEvent      = 20,
    VoiceData       = 21,
    MapChunkReq     = 22,
    MapChunkData    = 23
};

inline constexpr u8 kBotSlotBase = 16u; // Virtual slot IDs for replicated server bots (16..47)

struct BotHitEvent {
    i32 bot_id = -1;
    u8 attacker_slot = 0;
    f32 damage = 0.0f;
    bool headshot = false;
    u8 weapon_id = 0;
    Vec3 hit_pos_g{};
    i32 hitgroup = 2; // GoldSrc hitgroup (1=Head, 2=Chest, 3=Stomach, 4/5=Arms, 6/7=Legs)
};

using PacketType = MsgType;

enum PlayerButtonBits : u8 {
    kBtnJump    = 1u << 0u,
    kBtnCrouch  = 1u << 1u,
    kBtnUse     = 1u << 2u,
    kBtnFire    = 1u << 3u,
    kBtnReload  = 1u << 4u,
    kBtnSprint  = 1u << 5u,
    kBtnAltFire = 1u << 6u
};

enum PlayerStateFlags : u8 {
    kStateAlive      = 1u << 0u,
    kStateCrouch     = 1u << 1u,
    kStateOnGround   = 1u << 2u,
    kStateFiring     = 1u << 3u,
    kStateReload     = 1u << 4u,
    kStateSpectating = 1u << 5u
};

enum class BuyActionKind : u8 {
    WeaponByClassname = 0,
    PrimaryAmmo       = 1,
    SecondaryAmmo     = 2,
    Kevlar            = 3,
    AssaultSuit       = 4,
    DefuseKit         = 5,
    DropActive        = 6
};

enum EquipSyncFlags : u8 {
    kEquipHelmet    = 1u << 0u,
    kEquipDefuser   = 1u << 1u,
    kEquipHasC4     = 1u << 2u,
    kEquipInBuyZone = 1u << 3u
};

struct NetOwnedWeaponSlot {
    u8 net_weapon_id = 1;
    i16 clip = 0;
    i16 reserve = 0;
    u8 alt_flags = 0; // bit 0 = silenced, bit 1 = burst_mode
};

struct NetLoadoutSync {
    u16 money = 800;
    u8 armor = 0;
    u8 equip_flags = 0;
    u8 active_weapon_id = 1;
    std::vector<NetOwnedWeaponSlot> weapons;
};

enum class CsNetRoundPhase : u8 {
    Disabled = 0,
    Freeze   = 1,
    Live     = 2,
    RoundEnd = 3
};

struct CsRoundNetState {
    CsNetRoundPhase phase = CsNetRoundPhase::Disabled;
    f32 phase_timer_s = 0.0f;
    u16 t_wins = 0;
    u16 ct_wins = 0;
    bool bomb_planted = false;
    f32 bomb_timer_s = 0.0f;
    u8 winner_team = 0; // 0=None/Draw, 1=Terrorists (Red), 2=CTs (Blue)
    Vec3 bomb_pos_goldsrc{};
};

struct ServerPickupDef {
    std::string classname;
    Vec3 origin_goldsrc{};
    f32 respawn_seconds = 20.0f;
};

struct ServerPickupNetEvent {
    u16 pickup_index = 0;
    bool available = true;
};

struct SprayNetEvent {
    u8 sender_slot = 0;
    u8 logo_id = 0;
    Vec3 pos_goldsrc{};
    Vec3 normal_goldsrc{};
};

struct MapTransferStatus {
    bool active = false;
    bool completed = false;
    bool failed = false;
    std::string map_name;
    u32 received_bytes = 0;
    u32 total_bytes = 0;
    u32 expected_crc32 = 0;
    std::string error_message;
};

struct NetUserCmd {
    u32 seq = 0;
    u32 ack_snapshot = 0;
    f32 forward = 0.0f;
    f32 right = 0.0f;
    f32 up = 0.0f;
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    u8 buttons = 0;
    u8 weapon_id = 1;
    u16 dt_ms = 16;
    u8 interp_ms = 50;
};

struct PlayerNetState {
    u8 slot = 0;
    bool active = false;
    Vec3 origin_goldsrc{};
    Vec3 velocity_goldsrc{};
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    u8 health = 100;
    u8 armor = 25;
    u8 weapon_id = 1;
    u8 flags = kStateAlive;
    i16 frags = 0;
    i16 deaths = 0;
    u16 ping_ms = 0;
    std::string name;
    TeamId team = TeamId::None;
    std::string model_name = "gordon";
};

struct WorldEntityNetState {
    u16 entity_index = 0;
    u8 state = 0;       // BrushState (Closed/Opening/Open/Closing)
    u8 flags = 0;       // bit 0 = broken
    u8 progress_q8 = 0; // progress [0..1] quantized to [0..255]
};

struct NetSnapshot {
    u32 seq = 0;
    u32 ack_cmd = 0;
    f32 server_time = 0.0f;
    std::vector<PlayerNetState> players;
};

constexpr u32 kGsrRelayMagic = 0x52534731u; // "1GSR" lightweight master/STUN/tunnel relay header
constexpr u16 kDefaultRelayPort = 27011u;

enum class RelayMsgType : u8 {
    MasterHeartbeat  = 1,
    MasterQuery      = 2,
    MasterList       = 3,
    StunPing         = 20,
    StunPong         = 21,
    HolePunchRequest = 22,
    HolePunchPeer    = 23,
    RelayForward     = 24,
};

struct ServerBrowserEntry {
    NetAddress address{};
    std::string hostname;
    std::string map_name;
    std::string game_dir = "valve";
    u8 players = 0;
    u8 max_players = 8;
    u8 bot_count = 0;
    u16 ping_ms = 0;
    bool is_goldsrc_a2s = false;
    GameMode game_mode = GameMode::Deathmatch;
    bool password_protected = false;
};

enum ChatWireFlags : u8 {
    kChatFlagTeamOnly   = 1u << 0u,
    kChatFlagSenderDead = 1u << 1u,
    kChatFlagSenderSpec = 1u << 2u,
    kChatFlagCsMode     = 1u << 3u
};

struct ChatMessageEvent {
    u8 sender_slot = 255;
    std::string sender_name;
    std::string text;
    bool team_only = false;
    TeamId sender_team = TeamId::None;
    bool sender_dead = false;
    bool sender_spectating = false;
    bool is_cs_mode = false;
};

[[nodiscard]] inline std::string format_hud_chat_line(const ChatMessageEvent& ch) {
    std::string out;
    if (ch.sender_slot < kMaxPlayers) {
        if (ch.sender_spectating || ch.sender_team == TeamId::Spectator) {
            out += "*SPEC* ";
        } else if (ch.sender_dead) {
            out += "*DEAD* ";
        }
    }
    if (ch.team_only) {
        if (ch.is_cs_mode) {
            if (ch.sender_team == TeamId::Red) out += "(Terrorist) ";
            else if (ch.sender_team == TeamId::Blue) out += "(Counter-Terrorist) ";
            else if (ch.sender_team == TeamId::Spectator) out += "(Spectator) ";
            else out += "(TEAM) ";
        } else {
            out += "(TEAM) ";
        }
    }
    out += ch.sender_name;
    out += ": ";
    out += ch.text;
    return out;
}

struct KillFeedEvent {
    u8 killer_slot = 255;
    u8 victim_slot = 255;
    u8 weapon_id = 1;
    std::string killer_name;
    std::string victim_name;
    bool headshot = false;
};

struct RemoteWeaponFireEvent {
    u8 shooter_slot = 0;
    u8 weapon_id = 1;
    Vec3 origin_yup{};
    bool alt_fire = false;
    bool silenced = false;
    Vec3 dir_goldsrc{};
    u8 projectile_kind = 0;
};

struct MatchNetState {
    GameMode game_mode = GameMode::Deathmatch;
    f32 time_remaining_s = 0.0f;
    i16 frag_limit = 20;
    i16 red_score = 0;
    i16 blue_score = 0;
    bool intermission = false;
    bool allow_sprint = false;
    std::string winner_name;
};

struct HitConfirmEvent {
    u8 victim_slot = 0;
    u8 damage = 0;
    bool killed = false;
    bool headshot = false;
};

struct MapChangeEvent {
    std::string map_name;
    u32 map_crc32 = 0;
    u32 map_size_bytes = 0;
    bool allow_download = false;
    std::string download_url;
};

struct NpcNetState {
    i32 id = 0;
    Vec3 origin_goldsrc{};
    f32 yaw = 0.0f;
    u16 health = 0;
    u8 alive = 1;
    u8 state = 0;
};

// Added to `projectile_kind`: this one is gone, and it was here. A rocket or grenade explodes when that comes.
inline constexpr u8 kProjectileIsGone = 0x80;

struct NetProjectileEvent {
    u8 shooter_slot = 0;
    u8 projectile_kind = 0;
    Vec3 origin_goldsrc{};
    Vec3 velocity_goldsrc{};
    f32 damage = 80.0f;
    f32 splash_radius = 160.0f;
};

struct NetGraphStats {
    u32 ping_ms = 0;
    f32 packet_loss_pct = 0.0f;
    f32 in_kbps = 0.0f;
    f32 out_kbps = 0.0f;
    f32 interp_ms = 50.0f;
    f32 snap_rate_hz = 20.0f;
    u32 buffered_snaps = 0;
};

} // namespace gsr::net
