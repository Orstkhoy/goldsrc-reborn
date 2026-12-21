#include "gsr/runtime/engine.hpp"

#include "gsr/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <random>

namespace gsr::runtime {

namespace {

void append_text_char(std::string& s, char ch, std::size_t max_len, bool digits_only = false) {
    if (s.size() >= max_len) return;
    if (digits_only && (ch < '0' || ch > '9')) return;
    if (static_cast<unsigned char>(ch) >= 32u && static_cast<unsigned char>(ch) < 127u) {
        s.push_back(ch);
    }
}

void pop_text_char(std::string& s) {
    if (!s.empty()) s.pop_back();
}

} // namespace

bool Engine::is_any_vgui_dialog_open() const noexcept {
    return create_server_dialog_.visible || server_browser_dialog_.visible ||
           friends_dialog_.visible || options_dialog_.visible || motd_dialog_.visible;
}

void Engine::open_create_server_dialog() {
    server_browser_dialog_.visible = false;
    friends_dialog_.visible = false;
    options_dialog_.visible = false;
    motd_dialog_.visible = false;

    auto& d = create_server_dialog_;
    d.visible = true;
    d.is_cstrike = (mod_manifest_.kind == formats::ModKind::CounterStrike);
    d.map_dropdown_open = false;
    d.focused_field = 0;

    d.maps.clear();
    d.maps.push_back("< Random Map >");
    for (const auto& mp : discovered_maps_) {
        d.maps.push_back(mp.stem().string());
    }
    if (d.selected_map_index < 0 || d.selected_map_index >= static_cast<int>(d.maps.size())) {
        d.selected_map_index = (d.maps.size() > 1u) ? 1 : 0;
    }

    // Sync from live CVars
    d.hostname = console_.get_string("hostname", d.is_cstrike ? "Counter-Strike 1.6 Reborn" : "GoldSrc Reborn Server");
    d.password = console_.get_string("sv_password", "");
    d.lan_only = console_.get_bool("sv_lan", true);
    d.allow_sprint = console_.get_bool("sv_allow_sprint", false);
    d.time_limit_min = std::clamp(static_cast<int>(std::lround(console_.get_float("mp_timelimit", 20.0f))), 0, 120);
    d.win_limit = std::clamp(static_cast<int>(std::lround(console_.get_float("mp_winlimit", 16.0f))), 0, 100);
    d.round_time_min = std::clamp(console_.get_float("mp_roundtime", 2.0f), 1.0f, 9.0f);
    d.freeze_time_sec = std::clamp(static_cast<int>(std::lround(console_.get_float("mp_freezetime", 3.0f))), 0, 15);
    d.start_money = std::clamp(static_cast<int>(std::lround(console_.get_float("mp_startmoney", 800.0f))), 800, 16000);
    d.friendly_fire = console_.get_bool("mp_friendlyfire", false);
}

void Engine::open_server_browser_dialog(int initial_tab) {
    create_server_dialog_.visible = false;
    friends_dialog_.visible = false;
    options_dialog_.visible = false;
    motd_dialog_.visible = false;

    auto& sb = server_browser_dialog_;
    sb.visible = true;
    sb.active_tab = std::clamp(initial_tab, 0, 4);
    sb.selected_row = -1;
    sb.scroll_offset = 0;
    sb.add_ip_popup_open = false;
    sb.password_popup_open = false;
    sb.focused_field = 0;

    if (sb.active_tab == 0) {
        scan_internet_servers((mod_manifest_.kind == formats::ModKind::CounterStrike) ? "cstrike" : "");
        sb.status_text = "Querying master server...";
    } else if (sb.active_tab == 3) {
        start_lan_scan();
        sb.status_text = "Scanning LAN (UDP 27015)...";
    } else if (sb.active_tab == 1 || sb.active_tab == 2) {
        std::vector<net::NetAddress> addrs;
        const auto& src = (sb.active_tab == 1) ? server_list_store_.favorites() : server_list_store_.history();
        for (const auto& s : src) {
            if (auto a = net::NetAddress::parse(s.address, net::kDefaultPort); a) {
                addrs.push_back(*a);
            }
        }
        probe_server_addresses(addrs);
        sb.status_text = "Pinging saved servers...";
    } else if (sb.active_tab == 4) {
        std::vector<net::NetAddress> addrs;
        for (const auto& fr : friends_.friends()) {
            if (!fr.join_address.empty()) {
                if (auto a = net::NetAddress::parse(fr.join_address, net::kDefaultPort); a) {
                    addrs.push_back(*a);
                }
            }
        }
        probe_server_addresses(addrs);
        sb.status_text = "Checking friends' servers...";
    }
    refresh_server_browser_rows();
}

void Engine::refresh_server_browser_rows() {
    auto& sb = server_browser_dialog_;
    if (!sb.visible) return;

    sb.rows.clear();
    sb.refreshing = master_client_.is_querying();

    auto to_row = [&](const net::ServerBrowserEntry& e, std::string friend_name = {}) {
        ui::ServerBrowserRow r{};
        r.address = e.address.to_string();
        r.hostname = e.hostname.empty() ? r.address : e.hostname;
        r.game_dir = e.game_dir.empty() ? "valve" : e.game_dir;
        r.map_name = e.map_name;
        r.players = e.players;
        r.max_players = e.max_players;
        r.bot_count = e.bot_count;
        r.ping_ms = e.ping_ms;
        r.password_protected = e.password_protected;
        r.is_favorite = server_list_store_.is_favorite(r.address);
        r.friend_name = std::move(friend_name);
        return r;
    };

    if (sb.active_tab == 3) {
        // LAN tab
        for (const auto& e : lan_scanner_.results()) {
            sb.rows.push_back(to_row(e));
        }
    } else if (sb.active_tab == 0) {
        // Internet tab
        for (const auto& e : master_client_.results()) {
            sb.rows.push_back(to_row(e));
        }
    } else if (sb.active_tab == 1 || sb.active_tab == 2) {
        // Favorites or History: merge live A2S responses with persisted metadata
        const auto& saved = (sb.active_tab == 1) ? server_list_store_.favorites() : server_list_store_.history();
        const auto live = master_client_.results();
        for (const auto& s : saved) {
            auto it = std::find_if(live.begin(), live.end(), [&](const net::ServerBrowserEntry& e) {
                return e.address.to_string() == s.address;
            });
            if (it != live.end()) {
                sb.rows.push_back(to_row(*it));
            } else {
                ui::ServerBrowserRow r{};
                r.address = s.address;
                r.hostname = s.hostname.empty() ? s.address : s.hostname;
                r.game_dir = s.game_dir;
                r.map_name = s.map_name.empty() ? "-" : s.map_name;
                r.players = 0;
                r.max_players = 0;
                r.ping_ms = 999;
                r.is_favorite = server_list_store_.is_favorite(s.address);
                sb.rows.push_back(std::move(r));
            }
        }
    } else if (sb.active_tab == 4) {
        // Friends tab
        const auto live = master_client_.results();
        for (const auto& fr : friends_.friends()) {
            if (fr.join_address.empty()) continue;
            auto it = std::find_if(live.begin(), live.end(), [&](const net::ServerBrowserEntry& e) {
                return e.address.to_string() == fr.join_address;
            });
            if (it != live.end()) {
                sb.rows.push_back(to_row(*it, fr.display_name));
            } else {
                ui::ServerBrowserRow r{};
                r.address = fr.join_address;
                r.hostname = fr.display_name + "'s Server";
                r.game_dir = (mod_manifest_.kind == formats::ModKind::CounterStrike) ? "cstrike" : "valve";
                r.map_name = fr.current_map.empty() ? "-" : fr.current_map;
                r.players = 1;
                r.max_players = 16;
                r.ping_ms = 50;
                r.friend_name = fr.display_name;
                sb.rows.push_back(std::move(r));
            }
        }
    }
}

void Engine::open_friends_dialog(int initial_tab) {
    create_server_dialog_.visible = false;
    server_browser_dialog_.visible = false;
    options_dialog_.visible = false;
    motd_dialog_.visible = false;

    auto& fd = friends_dialog_;
    fd.visible = true;
    fd.active_tab = std::clamp(initial_tab, 0, 2);
    fd.focused_field = 0;
    sync_friends_dialog_state();
}

void Engine::sync_friends_dialog_state() {
    auto& fd = friends_dialog_;
    fd.local_handle = friends_.identity().account_id;
    fd.relay_connected = friends_.is_relay_connected();
    fd.friends = friends_.friends();
    fd.incoming_requests = friends_.incoming_requests();
    if (net_server_.is_running()) {
        if (active_invite_code_.empty()) {
            (void)generate_active_invite_code();
        }
        fd.active_invite_code = active_invite_code_;
    } else {
        fd.active_invite_code.clear();
    }
}

bool Engine::handle_vgui_dialog_click(f32 mx, f32 my, bool& out_started_game, std::string& out_clipboard_text) {
    out_started_game = false;
    out_clipboard_text.clear();

    // 1. Incoming Invite Toast (highest priority)
    if (invite_toast_.visible) {
        const auto thit = ui::hit_test_invite_toast(
            hud_.screen_width(), hud_.screen_height(), invite_toast_, mx, my);
        if (thit == ui::InviteToastHit::Accept) {
            const auto accepted = friends_.accept_invite(invite_toast_.invite_id);
            invite_toast_.visible = false;
            if (accepted) {
                Result<bool> r = !accepted->invite_code.empty()
                    ? join_by_invite_code(accepted->invite_code)
                    : connect_to_server(accepted->server_address);
                if (r) {
                    create_server_dialog_.visible = false;
                    server_browser_dialog_.visible = false;
                    friends_dialog_.visible = false;
                    options_dialog_.visible = false;
                    motd_dialog_.visible = false;
                    out_started_game = true;
                }
            }
            return true;
        }
        if (thit == ui::InviteToastHit::Decline) {
            (void)friends_.decline_invite(invite_toast_.invite_id);
            invite_toast_.visible = false;
            return true;
        }
    }

    // 2. Create Server Dialog
    if (create_server_dialog_.visible) {
        auto& d = create_server_dialog_;
        const auto hit = ui::hit_test_create_server_dialog(
            hud_.screen_width(), hud_.screen_height(), d, mx, my);
        using K = ui::CreateServerHitKind;
        switch (hit.kind) {
            case K::CloseButton:
            case K::CancelButton:
                d.visible = false;
                d.map_dropdown_open = false;
                return true;
            case K::TabServer: d.active_tab = 0; d.focused_field = 0; return true;
            case K::TabGame:   d.active_tab = 1; d.focused_field = 0; d.map_dropdown_open = false; return true;
            case K::TabCpuOptions: d.active_tab = 2; d.focused_field = 0; d.map_dropdown_open = false; return true;
            case K::MapDropdownToggle: d.map_dropdown_open = !d.map_dropdown_open; return true;
            case K::MapDropdownItem:
                if (hit.index >= 0 && hit.index < static_cast<int>(d.maps.size())) {
                    d.selected_map_index = hit.index;
                }
                d.map_dropdown_open = false;
                return true;
            case K::IncludeBotsCheckbox: d.include_bots = !d.include_bots; return true;
            case K::BotCountMinus: d.bot_count = std::clamp(d.bot_count - 1, 0, 31); return true;
            case K::BotCountPlus:  d.bot_count = std::clamp(d.bot_count + 1, 0, 31); return true;
            case K::BotCountField: d.focused_field = 3; return true;
            case K::DifficultyEasy:   d.bot_difficulty = 0; return true;
            case K::DifficultyNormal: d.bot_difficulty = 1; return true;
            case K::DifficultyHard:   d.bot_difficulty = 2; return true;
            case K::DifficultyExpert: d.bot_difficulty = 3; return true;
            case K::HostnameField: d.focused_field = 1; return true;
            case K::PasswordField: d.focused_field = 2; return true;
            case K::GameModeCycle: d.game_mode = (d.game_mode + 1) % 4; return true;
            case K::MaxPlayersMinus: d.max_players = std::clamp(d.max_players - 2, 2, 32); return true;
            case K::MaxPlayersPlus:  d.max_players = std::clamp(d.max_players + 2, 2, 32); return true;
            case K::TimeLimitMinus: d.time_limit_min = std::clamp(d.time_limit_min - 5, 0, 120); return true;
            case K::TimeLimitPlus:  d.time_limit_min = std::clamp(d.time_limit_min + 5, 0, 120); return true;
            case K::WinLimitMinus:  d.win_limit = std::clamp(d.win_limit - 2, 0, 100); return true;
            case K::WinLimitPlus:   d.win_limit = std::clamp(d.win_limit + 2, 0, 100); return true;
            case K::RoundTimeMinus: d.round_time_min = std::clamp(d.round_time_min - 0.5f, 1.0f, 9.0f); return true;
            case K::RoundTimePlus:  d.round_time_min = std::clamp(d.round_time_min + 0.5f, 1.0f, 9.0f); return true;
            case K::FreezeTimeMinus: d.freeze_time_sec = std::clamp(d.freeze_time_sec - 1, 0, 15); return true;
            case K::FreezeTimePlus:  d.freeze_time_sec = std::clamp(d.freeze_time_sec + 1, 0, 15); return true;
            case K::StartMoneyCycle: {
                static constexpr int kMoneys[4] = {800, 1600, 4000, 16000};
                int next = 0;
                for (int i = 0; i < 4; ++i) {
                    if (kMoneys[i] == d.start_money) { next = (i + 1) % 4; break; }
                }
                d.start_money = kMoneys[next];
                return true;
            }
            case K::FriendlyFireCheckbox: d.friendly_fire = !d.friendly_fire; return true;
            case K::LanOnlyCheckbox: d.lan_only = !d.lan_only; return true;
            case K::AllowSprintCheckbox: d.allow_sprint = !d.allow_sprint; return true;
            case K::BotWeaponsAll:    d.bot_weapon_mode = 0; return true;
            case K::BotWeaponsKnives: d.bot_weapon_mode = 1; return true;
            case K::BotWeaponsPistols: d.bot_weapon_mode = 2; return true;
            case K::BotAutoBalanceCheckbox: d.bot_auto_balance = !d.bot_auto_balance; return true;
            case K::BotChatterCheckbox:     d.bot_chatter = !d.bot_chatter; return true;
            case K::BotJoinAfterPlayerCheckbox: d.bot_join_after_player = !d.bot_join_after_player; return true;
            case K::BotStopCheckbox:   d.bot_stop = !d.bot_stop; return true;
            case K::BotFreezeCheckbox: d.bot_freeze = !d.bot_freeze; return true;
            case K::StartButton: {
                // Apply CVars from Create Server dialog
                console_.set_cvar("hostname", d.hostname.empty() ? "GoldSrc Reborn Server" : d.hostname);
                console_.set_cvar("sv_password", d.password);
                console_.set_cvar("sv_lan", d.lan_only ? "1" : "0");
                console_.set_cvar("sv_allow_sprint", d.allow_sprint ? "1" : "0");
                console_.set_cvar("mp_timelimit", std::to_string(d.time_limit_min));
                console_.set_cvar("mp_winlimit", std::to_string(d.win_limit));
                console_.set_cvar("mp_fraglimit", std::to_string(d.win_limit));
                console_.set_cvar("mp_roundtime", std::to_string(d.round_time_min));
                console_.set_cvar("mp_freezetime", std::to_string(d.freeze_time_sec));
                console_.set_cvar("mp_startmoney", std::to_string(d.start_money));
                console_.set_cvar("mp_friendlyfire", d.friendly_fire ? "1" : "0");
                const char* mode_str = (d.game_mode == 3) ? "coop" : (d.game_mode == 2 ? "tdm" : "dm");
                console_.set_cvar("mp_gamemode", mode_str);

                // Pick selected or random map
                if (!discovered_maps_.empty()) {
                    std::size_t map_idx = 0;
                    if (d.selected_map_index == 0) {
                        std::random_device rd;
                        map_idx = rd() % discovered_maps_.size();
                    } else {
                        map_idx = static_cast<std::size_t>(
                            std::clamp(d.selected_map_index - 1, 0, static_cast<int>(discovered_maps_.size()) - 1));
                    }
                    (void)load_bsp_file(discovered_maps_[map_idx]);
                } else if (!has_loaded_world()) {
                    (void)load_bundled_testchamber();
                }

                // Configure CS Bots
                const int desired_quota = d.include_bots ? d.bot_count : 0;
                console_.set_cvar("bot_difficulty", std::to_string(d.bot_difficulty));
                console_.set_cvar("bot_quota", std::to_string(desired_quota));
                cs_match_.set_bot_difficulty(d.bot_difficulty);
                cs_match_.set_bot_knives_only(d.bot_weapon_mode == 1);
                cs_match_.set_bot_pistols_only(d.bot_weapon_mode == 2);
                cs_match_.set_bot_stop(d.bot_stop);
                cs_match_.set_bot_freeze(d.bot_freeze);
                cs_match_.set_bot_quota(desired_quota, 2u);

                // Start authoritative server & generate active invite code
                auto r = host_lan_server(net::kDefaultPort, static_cast<u32>(d.max_players));
                if (r) {
                    (void)generate_active_invite_code();
                    d.visible = false;
                    out_started_game = true;
                }
                return true;
            }
            default:
                d.map_dropdown_open = false;
                return true;
        }
    }

    // 3. Server Browser Dialog
    if (server_browser_dialog_.visible) {
        auto& sb = server_browser_dialog_;
        const auto hit = ui::hit_test_server_browser_dialog(
            hud_.screen_width(), hud_.screen_height(), sb, mx, my);
        using K = ui::ServerBrowserHitKind;

        std::vector<ui::ServerBrowserRow> filtered;
        ui::filter_and_sort_server_rows(sb, filtered);

        auto connect_row = [&](const ui::ServerBrowserRow& row, std::string_view pw) {
            auto r = connect_to_server(row.address, pw);
            if (r) {
                sb.visible = false;
                sb.password_popup_open = false;
                out_started_game = true;
            } else {
                sb.status_text = "Connect failed: " + r.error().message;
            }
        };

        switch (hit.kind) {
            case K::CloseButton: sb.visible = false; return true;
            case K::TabInternet:  open_server_browser_dialog(0); return true;
            case K::TabFavorites: open_server_browser_dialog(1); return true;
            case K::TabHistory:   open_server_browser_dialog(2); return true;
            case K::TabLan:       open_server_browser_dialog(3); return true;
            case K::TabFriends:   open_server_browser_dialog(4); return true;
            case K::SortColLock:
            case K::SortColName:
            case K::SortColGame:
            case K::SortColPlayers:
            case K::SortColMap:
            case K::SortColLatency: {
                const auto col = static_cast<ui::ServerSortColumn>(
                    static_cast<u8>(hit.kind) - static_cast<u8>(K::SortColLock));
                if (sb.sort_column == col) sb.sort_ascending = !sb.sort_ascending;
                else { sb.sort_column = col; sb.sort_ascending = true; }
                return true;
            }
            case K::ServerRow:
                if (hit.row_index >= 0 && hit.row_index < static_cast<int>(filtered.size())) {
                    sb.selected_row = hit.row_index;
                }
                return true;
            case K::FilterMapField: sb.focused_field = 1; return true;
            case K::FilterLatencyCycle: {
                static constexpr int kLats[5] = {0, 50, 100, 150, 250};
                int next = 0;
                for (int i = 0; i < 5; ++i) {
                    if (kLats[i] == sb.max_latency_ms) { next = (i + 1) % 5; break; }
                }
                sb.max_latency_ms = kLats[next];
                return true;
            }
            case K::FilterNotFullCheckbox:    sb.filter_not_full = !sb.filter_not_full; return true;
            case K::FilterHasPlayersCheckbox: sb.filter_has_players = !sb.filter_has_players; return true;
            case K::FilterNoPasswordCheckbox: sb.filter_no_password = !sb.filter_no_password; return true;
            case K::RefreshAllButton:
            case K::QuickRefreshButton:
                open_server_browser_dialog(sb.active_tab);
                return true;
            case K::AddServerButton:
                sb.add_ip_popup_open = true;
                sb.add_ip_input.clear();
                sb.focused_field = 2;
                return true;
            case K::ToggleFavoriteButton:
                if (sb.selected_row >= 0 && sb.selected_row < static_cast<int>(filtered.size())) {
                    const auto& row = filtered[static_cast<std::size_t>(sb.selected_row)];
                    if (server_list_store_.is_favorite(row.address)) {
                        (void)server_list_store_.remove_favorite(row.address);
                        sb.status_text = "Removed from Favorites.";
                    } else {
                        net::SavedServerEntry se{};
                        se.address = row.address;
                        se.hostname = row.hostname;
                        se.map_name = row.map_name;
                        se.game_dir = row.game_dir;
                        (void)server_list_store_.add_favorite(se);
                        sb.status_text = "Added to Favorites.";
                    }
                    refresh_server_browser_rows();
                }
                return true;
            case K::ConnectButton:
                if (sb.selected_row >= 0 && sb.selected_row < static_cast<int>(filtered.size())) {
                    const auto& row = filtered[static_cast<std::size_t>(sb.selected_row)];
                    if (row.password_protected) {
                        sb.password_popup_open = true;
                        sb.password_input.clear();
                        sb.pending_connect_address = row.address;
                        sb.focused_field = 3;
                    } else {
                        connect_row(row, "");
                    }
                }
                return true;
            case K::PopupCancelButton:
                sb.add_ip_popup_open = false;
                sb.password_popup_open = false;
                sb.focused_field = 0;
                return true;
            case K::PopupOkButton:
                if (sb.add_ip_popup_open) {
                    if (auto a = net::NetAddress::parse(sb.add_ip_input, net::kDefaultPort); a) {
                        net::SavedServerEntry se{};
                        se.address = a->to_string();
                        se.hostname = se.address;
                        (void)server_list_store_.add_favorite(se);
                        sb.add_ip_popup_open = false;
                        open_server_browser_dialog(1);
                        sb.status_text = "Added " + se.address + " to Favorites.";
                    } else {
                        sb.status_text = "Invalid IP:Port format.";
                    }
                } else if (sb.password_popup_open) {
                    ui::ServerBrowserRow tmp{};
                    tmp.address = sb.pending_connect_address;
                    connect_row(tmp, sb.password_input);
                }
                return true;
            default:
                return true;
        }
    }

    // 4. Friends Dialog
    if (friends_dialog_.visible) {
        auto& fd = friends_dialog_;
        const auto hit = ui::hit_test_friends_dialog(
            hud_.screen_width(), hud_.screen_height(), fd, mx, my);
        using K = ui::FriendsHitKind;
        switch (hit.kind) {
            case K::CloseButton: fd.visible = false; return true;
            case K::TabFriends:  fd.active_tab = 0; fd.focused_field = 0; return true;
            case K::TabRequests: fd.active_tab = 1; fd.focused_field = 0; return true;
            case K::TabJoinCode: fd.active_tab = 2; fd.focused_field = 2; return true;
            case K::CopyInviteCodeButton:
                if (!fd.active_invite_code.empty()) {
                    out_clipboard_text = fd.active_invite_code;
                    fd.status_text = "Copied invite code: " + fd.active_invite_code;
                }
                return true;
            case K::FriendRow:
                fd.selected_index = hit.index;
                return true;
            case K::AddFriendField: fd.focused_field = 1; return true;
            case K::AddFriendButton:
                if (!fd.add_friend_input.empty()) {
                    if (friends_.send_friend_request(fd.add_friend_input)) {
                        fd.status_text = "Added / sent request to " + fd.add_friend_input;
                        fd.add_friend_input.clear();
                        sync_friends_dialog_state();
                    }
                }
                return true;
            case K::InviteFriendButton:
                if (fd.selected_index >= 0 && fd.selected_index < static_cast<int>(fd.friends.size())) {
                    if (!net_server_.is_running()) {
                        fd.status_text = "Start a server first (Create Server) to invite friends.";
                    } else {
                        const auto& fr = fd.friends[static_cast<std::size_t>(fd.selected_index)];
                        net::LobbyInvite inv{};
                        inv.invite_code = generate_active_invite_code();
                        inv.server_address = net::detect_local_ipv4() + ":" + std::to_string(net_server_.bound_port());
                        inv.map_name = world_info_.map_name;
                        (void)friends_.send_invite(fr.account_id, inv);
                        out_clipboard_text = inv.invite_code;
                        fd.status_text = "Invited " + fr.display_name + " (code copied: " + inv.invite_code + ")";
                    }
                }
                return true;
            case K::JoinFriendButton:
                if (fd.selected_index >= 0 && fd.selected_index < static_cast<int>(fd.friends.size())) {
                    const auto& fr = fd.friends[static_cast<std::size_t>(fd.selected_index)];
                    if (!fr.join_address.empty()) {
                        auto r = connect_to_server(fr.join_address);
                        if (r) {
                            fd.visible = false;
                            out_started_game = true;
                        } else {
                            fd.status_text = "Join failed: " + r.error().message;
                        }
                    } else {
                        fd.status_text = fr.display_name + " is not in a joinable match.";
                    }
                }
                return true;
            case K::RemoveFriendButton:
                if (fd.selected_index >= 0 && fd.selected_index < static_cast<int>(fd.friends.size())) {
                    const std::string aid = fd.friends[static_cast<std::size_t>(fd.selected_index)].account_id;
                    (void)friends_.remove_friend(aid);
                    fd.selected_index = -1;
                    fd.status_text = "Removed " + aid;
                    sync_friends_dialog_state();
                }
                return true;
            case K::AcceptRequestButton:
                if (hit.index >= 0 && hit.index < static_cast<int>(fd.incoming_requests.size())) {
                    const std::string from = fd.incoming_requests[static_cast<std::size_t>(hit.index)].from_account_id;
                    (void)friends_.accept_friend_request(from);
                    fd.status_text = "Accepted friend request from " + from;
                    sync_friends_dialog_state();
                }
                return true;
            case K::DeclineRequestButton:
                if (hit.index >= 0 && hit.index < static_cast<int>(fd.incoming_requests.size())) {
                    const std::string from = fd.incoming_requests[static_cast<std::size_t>(hit.index)].from_account_id;
                    (void)friends_.decline_friend_request(from);
                    sync_friends_dialog_state();
                }
                return true;
            case K::JoinCodeField: fd.focused_field = 2; return true;
            case K::JoinByCodeButton: {
                auto r = join_by_invite_code(fd.join_code_input);
                if (r) {
                    fd.visible = false;
                    out_started_game = true;
                } else {
                    fd.status_text = r.error().message;
                }
                return true;
            }
            default:
                return true;
        }
    }

    // 5. Modern Multi-Tab Settings / Options Dialog
    if (options_dialog_.visible) {
        auto& od = options_dialog_;
        od.hover_mx = mx;
        od.hover_my = my;

        // If waiting for a keybind capture and user clicked Mouse1, bind mouse1 unless clicking Close/Cancel!
        if (od.capturing_bind_row >= 0) {
            const auto pre = ui::hit_test_options_dialog(hud_.screen_width(), hud_.screen_height(), od, mx, my);
            if (pre.kind != ui::OptionsHitKind::CloseButton && pre.kind != ui::OptionsHitKind::CancelButton) {
                (void)handle_vgui_dialog_bind_capture("mouse1");
                return true;
            }
            od.capturing_bind_row = -1;
        }

        const auto hit = ui::hit_test_options_dialog(
            hud_.screen_width(), hud_.screen_height(), od, mx, my);
        using K = ui::OptionsHitKind;
        auto switch_tab = [&](int tab_id) {
            od.active_tab = tab_id;
            od.selected_row = 0;
            od.focused_field = 0;
            od.scroll_offset = 0;
            od.open_dropdown_row = -1;
            od.dragging_slider_row = -1;
            od.capturing_bind_row = -1;
            if (tab_id == 5) sync_options_keybinds();
            play_ui_sound(true);
        };
        switch (hit.kind) {
            case K::CloseButton:
            case K::CancelButton:
                od.visible = false;
                od.focused_field = 0;
                od.open_dropdown_row = -1;
                od.dragging_slider_row = -1;
                od.capturing_bind_row = -1;
                play_ui_sound(true);
                return true;
            case K::TabAudio:       switch_tab(0); return true;
            case K::TabVideo:       switch_tab(1); return true;
            case K::TabMouse:       switch_tab(2); return true;
            case K::TabMultiplayer: switch_tab(3); return true;
            case K::TabRayTracing:  switch_tab(4); return true;
            case K::TabControls:    switch_tab(5); return true;
            case K::RowSlider:
                if (hit.row_index >= 0) {
                    od.open_dropdown_row = -1;
                    od.dragging_slider_row = hit.row_index;
                    set_options_dialog_slider(hit.row_index, hit.slider_norm);
                }
                return true;
            case K::RowToggle:
                if (hit.row_index >= 0) {
                    od.open_dropdown_row = -1;
                    adjust_options_dialog_row(hit.row_index, +1);
                }
                return true;
            case K::RowDropdown:
                if (hit.row_index >= 0) {
                    od.selected_row = hit.row_index;
                    od.focused_field = 0;
                    od.open_dropdown_row = (od.open_dropdown_row == hit.row_index) ? -1 : hit.row_index;
                    play_ui_sound(true);
                }
                return true;
            case K::DropdownItem:
                select_options_dialog_dropdown_item(hit.row_index, hit.option_index);
                od.open_dropdown_row = -1;
                return true;
            case K::DropdownDismiss:
                od.open_dropdown_row = -1;
                return true;
            case K::RowKeybind:
                if (hit.row_index >= 0) {
                    od.selected_row = hit.row_index;
                    od.capturing_bind_row = hit.row_index;
                    play_ui_sound(true);
                }
                return true;
            case K::ResetDefaultsButton:
                reset_default_key_binds();
                sync_options_keybinds();
                od.capturing_bind_row = -1;
                play_ui_sound(true);
                return true;
            case K::RowMinus:
                if (hit.row_index >= 0) adjust_options_dialog_row(hit.row_index, -1);
                return true;
            case K::RowPlus:
                if (hit.row_index >= 0) adjust_options_dialog_row(hit.row_index, +1);
                return true;
            case K::RowSelect:
                if (hit.row_index >= 0) {
                    od.selected_row = hit.row_index;
                    od.open_dropdown_row = -1;
                    od.focused_field = (od.active_tab == 3 && hit.row_index == 0) ? 1 : 0;
                }
                return true;
            case K::ApplyButton:
                od.open_dropdown_row = -1;
                apply_options_dialog_to_cvars();
                play_ui_sound(true);
                return true;
            case K::OkButton:
                od.open_dropdown_row = -1;
                apply_options_dialog_to_cvars();
                od.visible = false;
                od.focused_field = 0;
                play_ui_sound(true);
                return true;
            default:
                od.focused_field = 0;
                od.open_dropdown_row = -1;
                return true;
        }
    }

    // 6. Server / Map MOTD Briefing Dialog
    if (motd_dialog_.visible) {
        auto& md = motd_dialog_;
        const auto hit = ui::hit_test_motd_dialog(
            hud_.screen_width(), hud_.screen_height(), md, mx, my);
        using K = ui::MotdHitKind;
        switch (hit) {
            case K::CloseButton:
            case K::OkButton:
                md.visible = false;
                play_ui_sound(true);
                return true;
            case K::ScrollUp:
                md.scroll_offset = std::max(0, md.scroll_offset - 3);
                return true;
            case K::ScrollDown: {
                const int max_s = std::max(0, static_cast<int>(md.lines.size()) - 10);
                md.scroll_offset = std::min(max_s, md.scroll_offset + 3);
                return true;
            }
            default:
                return true;
        }
    }

    return false;
}

bool Engine::handle_vgui_dialog_char(char ch) {
    if (create_server_dialog_.visible) {
        auto& d = create_server_dialog_;
        if (d.focused_field == 1) append_text_char(d.hostname, ch, 40);
        else if (d.focused_field == 2) append_text_char(d.password, ch, 24);
        else if (d.focused_field == 3 && ch >= '0' && ch <= '9') {
            d.bot_count = std::clamp(d.bot_count * 10 + (ch - '0'), 0, 31);
        }
        return true;
    }
    if (server_browser_dialog_.visible) {
        auto& sb = server_browser_dialog_;
        if (sb.add_ip_popup_open) append_text_char(sb.add_ip_input, ch, 32);
        else if (sb.password_popup_open) append_text_char(sb.password_input, ch, 24);
        else if (sb.focused_field == 1) append_text_char(sb.map_filter, ch, 24);
        return true;
    }
    if (friends_dialog_.visible) {
        auto& fd = friends_dialog_;
        if (fd.focused_field == 1) append_text_char(fd.add_friend_input, ch, 40);
        else if (fd.focused_field == 2) append_text_char(fd.join_code_input, ch, 48);
        return true;
    }
    if (options_dialog_.visible) {
        auto& od = options_dialog_;
        if (od.focused_field == 1) append_text_char(od.player_name, ch, 32);
        return true;
    }
    if (motd_dialog_.visible) {
        return true;
    }
    return false;
}

bool Engine::handle_vgui_dialog_key(bool is_escape, bool is_enter, bool is_backspace,
                                    bool is_f1, bool is_f2, bool& out_started_game) {
    out_started_game = false;

    if (invite_toast_.visible && (is_f1 || is_f2)) {
        if (is_f1) {
            const auto accepted = friends_.accept_invite(invite_toast_.invite_id);
            invite_toast_.visible = false;
            if (accepted) {
                Result<bool> r = !accepted->invite_code.empty()
                    ? join_by_invite_code(accepted->invite_code)
                    : connect_to_server(accepted->server_address);
                if (r) {
                    create_server_dialog_.visible = false;
                    server_browser_dialog_.visible = false;
                    friends_dialog_.visible = false;
                    options_dialog_.visible = false;
                    motd_dialog_.visible = false;
                    out_started_game = true;
                }
            }
        } else {
            (void)friends_.decline_invite(invite_toast_.invite_id);
            invite_toast_.visible = false;
        }
        return true;
    }

    if (!is_any_vgui_dialog_open()) return false;

    if (is_escape) {
        if (options_dialog_.visible) {
            if (options_dialog_.capturing_bind_row >= 0) {
                options_dialog_.capturing_bind_row = -1;
                play_ui_sound(false);
                return true;
            }
            if (options_dialog_.open_dropdown_row >= 0) {
                options_dialog_.open_dropdown_row = -1;
                return true;
            }
        }
        if (server_browser_dialog_.visible &&
            (server_browser_dialog_.add_ip_popup_open || server_browser_dialog_.password_popup_open)) {
            server_browser_dialog_.add_ip_popup_open = false;
            server_browser_dialog_.password_popup_open = false;
            return true;
        }
        create_server_dialog_.visible = false;
        server_browser_dialog_.visible = false;
        friends_dialog_.visible = false;
        options_dialog_.visible = false;
        motd_dialog_.visible = false;
        return true;
    }

    if (is_backspace) {
        if (create_server_dialog_.visible) {
            auto& d = create_server_dialog_;
            if (d.focused_field == 1) pop_text_char(d.hostname);
            else if (d.focused_field == 2) pop_text_char(d.password);
            else if (d.focused_field == 3) d.bot_count /= 10;
        } else if (server_browser_dialog_.visible) {
            auto& sb = server_browser_dialog_;
            if (sb.add_ip_popup_open) pop_text_char(sb.add_ip_input);
            else if (sb.password_popup_open) pop_text_char(sb.password_input);
            else if (sb.focused_field == 1) pop_text_char(sb.map_filter);
        } else if (friends_dialog_.visible) {
            auto& fd = friends_dialog_;
            if (fd.focused_field == 1) pop_text_char(fd.add_friend_input);
            else if (fd.focused_field == 2) pop_text_char(fd.join_code_input);
        } else if (options_dialog_.visible) {
            auto& od = options_dialog_;
            if (od.focused_field == 1) pop_text_char(od.player_name);
        }
        return true;
    }

    if (is_enter) {
        std::string clip;
        if (server_browser_dialog_.visible &&
            (server_browser_dialog_.add_ip_popup_open || server_browser_dialog_.password_popup_open)) {
            // Confirm popup via synthetic click? Handle directly:
            auto& sb = server_browser_dialog_;
            if (sb.add_ip_popup_open) {
                if (auto a = net::NetAddress::parse(sb.add_ip_input, net::kDefaultPort); a) {
                    net::SavedServerEntry se{};
                    se.address = a->to_string();
                    se.hostname = se.address;
                    (void)server_list_store_.add_favorite(se);
                    sb.add_ip_popup_open = false;
                    open_server_browser_dialog(1);
                }
            } else if (sb.password_popup_open) {
                if (connect_to_server(sb.pending_connect_address, sb.password_input)) {
                    sb.password_popup_open = false;
                    sb.visible = false;
                    out_started_game = true;
                }
            }
            return true;
        }
        if (options_dialog_.visible) {
            apply_options_dialog_to_cvars();
            options_dialog_.visible = false;
            options_dialog_.focused_field = 0;
            play_ui_sound(true);
            return true;
        }
        if (motd_dialog_.visible) {
            motd_dialog_.visible = false;
            play_ui_sound(true);
            return true;
        }
        (void)clip;
        return true;
    }

    return true;
}

bool Engine::handle_vgui_dialog_mouse_move(f32 mx, f32 my) noexcept {
    if (!is_any_vgui_dialog_open()) return false;
    if (options_dialog_.visible) {
        auto& od = options_dialog_;
        od.hover_mx = mx;
        od.hover_my = my;
        if (od.dragging_slider_row >= 0) {
            const f32 norm = ui::compute_options_slider_drag_norm(
                hud_.screen_width(), hud_.screen_height(), od, od.dragging_slider_row, mx);
            set_options_dialog_slider(od.dragging_slider_row, norm);
        }
        return true;
    }
    return false;
}

bool Engine::handle_vgui_dialog_mouse_up() noexcept {
    if (options_dialog_.visible && options_dialog_.dragging_slider_row >= 0) {
        options_dialog_.dragging_slider_row = -1;
        return true;
    }
    return false;
}

bool Engine::handle_vgui_dialog_wheel(int delta) noexcept {
    if (delta == 0 || !is_any_vgui_dialog_open()) return false;
    const int step = (delta > 0) ? -1 : 1; // wheel up scrolls toward 0
    if (options_dialog_.visible) {
        auto& od = options_dialog_;
        if (od.capturing_bind_row >= 0) {
            (void)handle_vgui_dialog_bind_capture(delta > 0 ? "mwheelup" : "mwheeldown");
            return true;
        }
        od.open_dropdown_row = -1;
        const int total = ui::options_tab_row_count(od, od.active_tab);
        const int max_vis = (od.active_tab == 2) ? 7 : 8;
        const int max_scroll = std::max(0, total - max_vis);
        od.scroll_offset = std::clamp(od.scroll_offset + step * 2, 0, max_scroll);
        return true;
    }
    if (server_browser_dialog_.visible) {
        auto& sb = server_browser_dialog_;
        const int max_scroll = std::max(0, static_cast<int>(sb.rows.size()) - 8);
        sb.scroll_offset = std::clamp(sb.scroll_offset + step * 2, 0, max_scroll);
        return true;
    }
    if (motd_dialog_.visible) {
        auto& md = motd_dialog_;
        const int max_scroll = std::max(0, static_cast<int>(md.lines.size()) - 10);
        md.scroll_offset = std::clamp(md.scroll_offset + step * 3, 0, max_scroll);
        return true;
    }
    return false;
}

bool Engine::handle_vgui_dialog_bind_capture(std::string_view key_name) {
    if (!options_dialog_.visible || options_dialog_.capturing_bind_row < 0) return false;
    auto& od = options_dialog_;
    const int row = od.capturing_bind_row;
    od.capturing_bind_row = -1;
    if (key_name.empty() || key_name == "esc" || key_name == "escape" || key_name == "`" || key_name == "~") {
        play_ui_sound(false);
        return true;
    }
    if (row >= 0 && static_cast<std::size_t>(row) < od.keybinds.size()) {
        const std::string cmd = od.keybinds[static_cast<std::size_t>(row)].command;
        // Remove previous keys bound to this exact command so the new primary key displays cleanly
        std::vector<std::string> to_unbind;
        for (const auto& [k, existing_cmd] : key_binds_) {
            if (existing_cmd == cmd) to_unbind.push_back(k);
        }
        for (const auto& k : to_unbind) {
            (void)unbind_key(k);
        }
        bind_key(key_name, cmd);
        sync_options_keybinds();
        play_ui_sound(true);
    }
    return true;
}

} // namespace gsr::runtime
