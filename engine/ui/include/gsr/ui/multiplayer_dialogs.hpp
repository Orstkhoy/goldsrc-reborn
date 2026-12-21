#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/friends.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/ui/hud_renderer.hpp"

#include <string>
#include <vector>

namespace gsr::ui {

// =============================================================================
// 1. Classic CS 1.6 Tabbed "Create Server" Dialog
// =============================================================================

struct CreateServerDialogState {
    bool visible = false;
    bool is_cstrike = false;
    int active_tab = 0; // 0 = Server, 1 = Game, 2 = CPU Player Options

    // Server tab
    std::vector<std::string> maps; // Index 0 is "< Random Map >"
    int selected_map_index = 0;
    bool map_dropdown_open = false;
    int map_scroll_offset = 0;
    bool include_bots = true;
    int bot_count = 6;       // 0..31
    int bot_difficulty = 1;  // 0=Easy, 1=Normal, 2=Hard, 3=Expert

    // Game tab
    std::string hostname = "GoldSrc Reborn Server";
    int max_players = 16;    // 2..32
    std::string password;
    int game_mode = 0;       // 0=Classic CS, 1=Deathmatch, 2=Team DM, 3=Co-op
    int time_limit_min = 20; // mp_timelimit
    int win_limit = 16;      // mp_winlimit / mp_fraglimit
    f32 round_time_min = 2.0f; // mp_roundtime
    int freeze_time_sec = 3; // mp_freezetime
    int start_money = 800;   // mp_startmoney
    bool friendly_fire = false;
    bool lan_only = true;    // sv_lan
    bool allow_sprint = false; // sv_allow_sprint

    // CPU Player Options tab
    int bot_weapon_mode = 0; // 0=All Weapons, 1=Knives Only, 2=Pistols Only
    bool bot_auto_balance = true;
    bool bot_chatter = true;
    bool bot_join_after_player = true;
    bool bot_stop = false;
    bool bot_freeze = false;

    // Active text field focus: 0=none, 1=hostname, 2=password, 3=bot_count
    int focused_field = 0;
};

enum class CreateServerHitKind : u8 {
    None = 0,
    CloseButton,
    TabServer,
    TabGame,
    TabCpuOptions,
    MapDropdownToggle,
    MapDropdownItem,
    IncludeBotsCheckbox,
    BotCountMinus,
    BotCountPlus,
    BotCountField,
    DifficultyEasy,
    DifficultyNormal,
    DifficultyHard,
    DifficultyExpert,
    HostnameField,
    PasswordField,
    MaxPlayersMinus,
    MaxPlayersPlus,
    GameModeCycle,
    TimeLimitMinus,
    TimeLimitPlus,
    WinLimitMinus,
    WinLimitPlus,
    RoundTimeMinus,
    RoundTimePlus,
    FreezeTimeMinus,
    FreezeTimePlus,
    StartMoneyCycle,
    FriendlyFireCheckbox,
    LanOnlyCheckbox,
    AllowSprintCheckbox,
    BotWeaponsAll,
    BotWeaponsKnives,
    BotWeaponsPistols,
    BotAutoBalanceCheckbox,
    BotChatterCheckbox,
    BotJoinAfterPlayerCheckbox,
    BotStopCheckbox,
    BotFreezeCheckbox,
    StartButton,
    CancelButton,
};

struct CreateServerHit {
    CreateServerHitKind kind = CreateServerHitKind::None;
    int index = -1; // Used for MapDropdownItem
};

// =============================================================================
// 2. Classic CS 1.6 Tabbed "Find Servers" Server Browser
// =============================================================================

struct ServerBrowserRow {
    std::string address;
    std::string hostname;
    std::string game_dir = "valve";
    std::string map_name;
    u8 players = 0;
    u8 max_players = 16;
    u8 bot_count = 0;
    u16 ping_ms = 0;
    bool password_protected = false;
    bool is_favorite = false;
    std::string friend_name; // Populated on Friends tab
};

enum class ServerSortColumn : u8 {
    Lock = 0,
    Hostname,
    Game,
    Players,
    Map,
    Latency,
};

struct ServerBrowserDialogState {
    bool visible = false;
    int active_tab = 3; // 0=Internet, 1=Favorites, 2=History, 3=LAN, 4=Friends
    ServerSortColumn sort_column = ServerSortColumn::Latency;
    bool sort_ascending = true;

    // Filters
    std::string map_filter;
    int max_latency_ms = 0; // 0=All, 50, 100, 150, 250
    bool filter_not_full = false;
    bool filter_has_players = false;
    bool filter_no_password = false;

    std::vector<ServerBrowserRow> rows;
    int selected_row = -1;
    int scroll_offset = 0;
    std::string status_text;
    bool refreshing = false;

    // Popups
    bool add_ip_popup_open = false;
    std::string add_ip_input;
    bool password_popup_open = false;
    std::string password_input;
    std::string pending_connect_address;

    // Focused text input: 0=none, 1=map_filter, 2=add_ip_input, 3=password_input
    int focused_field = 0;
};

enum class ServerBrowserHitKind : u8 {
    None = 0,
    CloseButton,
    TabInternet,
    TabFavorites,
    TabHistory,
    TabLan,
    TabFriends,
    SortColLock,
    SortColName,
    SortColGame,
    SortColPlayers,
    SortColMap,
    SortColLatency,
    ServerRow,
    FilterMapField,
    FilterLatencyCycle,
    FilterNotFullCheckbox,
    FilterHasPlayersCheckbox,
    FilterNoPasswordCheckbox,
    RefreshAllButton,
    QuickRefreshButton,
    AddServerButton,
    ToggleFavoriteButton,
    ConnectButton,
    PopupInputField,
    PopupOkButton,
    PopupCancelButton,
};

struct ServerBrowserHit {
    ServerBrowserHitKind kind = ServerBrowserHitKind::None;
    int row_index = -1;
};

// =============================================================================
// 3. Friends, Presence & Invite VGUI2 Dialog + Live Invite Toast
// =============================================================================

struct FriendsDialogState {
    bool visible = false;
    int active_tab = 0; // 0=Friends, 1=Requests, 2=Join Code

    std::string local_handle;
    bool relay_connected = false;
    std::string active_invite_code; // Non-empty when hosting a server

    std::vector<net::FriendProfile> friends;
    std::vector<net::FriendRequest> incoming_requests;
    int selected_index = -1;

    std::string add_friend_input;
    std::string join_code_input;
    std::string status_text;

    // Focused text input: 0=none, 1=add_friend_input, 2=join_code_input
    int focused_field = 0;
};

enum class FriendsHitKind : u8 {
    None = 0,
    CloseButton,
    TabFriends,
    TabRequests,
    TabJoinCode,
    CopyInviteCodeButton,
    FriendRow,
    InviteFriendButton,
    JoinFriendButton,
    RemoveFriendButton,
    AddFriendField,
    AddFriendButton,
    AcceptRequestButton,
    DeclineRequestButton,
    JoinCodeField,
    JoinByCodeButton,
};

struct FriendsHit {
    FriendsHitKind kind = FriendsHitKind::None;
    int index = -1;
};

struct InviteToastState {
    bool visible = false;
    std::string invite_id;
    std::string from_name;
    std::string map_name;
    std::string server_address;
    std::string invite_code;
    f32 remaining_seconds = 0.0f;
};

enum class InviteToastHit : u8 {
    None = 0,
    Accept,
    Decline,
};

// =============================================================================
// Rendering, Filtering/Sorting & Hit-Testing API
// =============================================================================

void filter_and_sort_server_rows(const ServerBrowserDialogState& state,
                                 std::vector<ServerBrowserRow>& out_rows);

void draw_create_server_dialog(HudRenderer& hud, const CreateServerDialogState& state);
[[nodiscard]] CreateServerHit hit_test_create_server_dialog(
    f32 screen_w, f32 screen_h, const CreateServerDialogState& state, f32 mx, f32 my) noexcept;

void draw_server_browser_dialog(HudRenderer& hud, const ServerBrowserDialogState& state);
[[nodiscard]] ServerBrowserHit hit_test_server_browser_dialog(
    f32 screen_w, f32 screen_h, const ServerBrowserDialogState& state, f32 mx, f32 my) noexcept;

void draw_friends_dialog(HudRenderer& hud, const FriendsDialogState& state);
[[nodiscard]] FriendsHit hit_test_friends_dialog(
    f32 screen_w, f32 screen_h, const FriendsDialogState& state, f32 mx, f32 my) noexcept;

void draw_invite_toast(HudRenderer& hud, const InviteToastState& toast);
[[nodiscard]] InviteToastHit hit_test_invite_toast(
    f32 screen_w, f32 screen_h, const InviteToastState& toast, f32 mx, f32 my) noexcept;

} // namespace gsr::ui
