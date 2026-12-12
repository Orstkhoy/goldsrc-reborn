#pragma once

#include "gsr/core/types.hpp"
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

// Out-of-band (connectionless) packet types prefixed with 0xFFFFFFFF
enum class OobType : u8 {
    A2S_InfoQuery     = 'T', // Standard Source/GoldSrc "Source Engine Query\0"
    S2A_InfoResponse  = 'I', // Standard Source/GoldSrc A2S_INFO reply (0x49)
    GsrLanDiscover    = 0x61,
    GsrLanReply       = 0x62,
    C2S_Connect       = 0x63,
    S2C_Accept        = 0x64,
    S2C_Reject        = 0x65,
    C2S_Disconnect    = 0x66
};

// Connected NetChannel message IDs
enum class MsgType : u8 {
    Nop          = 0,
    ServerInfo   = 1,
    UserCmd      = 2,
    Snapshot     = 3,
    Chat         = 4,
    KillEvent    = 5,
    WeaponFire   = 6,
    Disconnect   = 7
};

enum PlayerButtonBits : u8 {
    kBtnJump   = 1u << 0u,
    kBtnCrouch = 1u << 1u,
    kBtnUse    = 1u << 2u,
    kBtnFire   = 1u << 3u,
    kBtnReload = 1u << 4u,
    kBtnSprint = 1u << 5u
};

enum PlayerStateFlags : u8 {
    kStateAlive    = 1u << 0u,
    kStateCrouch   = 1u << 1u,
    kStateOnGround = 1u << 2u,
    kStateFiring   = 1u << 3u,
    kStateReload   = 1u << 4u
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

struct ServerBrowserEntry {
    NetAddress address{};
    std::string hostname;
    std::string map_name;
    u8 players = 0;
    u8 max_players = 8;
    u16 ping_ms = 0;
    bool is_goldsrc_a2s = false;
};

struct ChatMessageEvent {
    u8 sender_slot = 255;
    std::string sender_name;
    std::string text;
};

struct KillFeedEvent {
    u8 killer_slot = 255;
    u8 victim_slot = 255;
    u8 weapon_id = 1;
    std::string killer_name;
    std::string victim_name;
};

struct RemoteWeaponFireEvent {
    u8 shooter_slot = 0;
    u8 weapon_id = 1;
    Vec3 origin_yup{};
};

} // namespace gsr::net
