#pragma once

#include "gsr/core/types.hpp"
#include "gsr/net/protocol.hpp"
#include "gsr/net/udp_socket.hpp"

#include <deque>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gsr::net {

struct SavedServerEntry {
    std::string address;      // "IP:PORT"
    std::string hostname;
    std::string map_name;
    std::string game_dir = "valve";
    i64 last_played_epoch = 0;
};

// Persistent Favorites (gsr_favorites.json) and History (gsr_history.json) store.
class ServerListStore {
public:
    bool load(const std::filesystem::path& config_dir);
    bool save(const std::filesystem::path& config_dir) const;

    bool add_favorite(const SavedServerEntry& entry);
    bool remove_favorite(std::string_view address);
    [[nodiscard]] bool is_favorite(std::string_view address) const noexcept;
    [[nodiscard]] const std::vector<SavedServerEntry>& favorites() const noexcept { return favorites_; }

    void record_history(const SavedServerEntry& entry);
    void clear_history() noexcept { history_.clear(); }
    [[nodiscard]] const std::vector<SavedServerEntry>& history() const noexcept { return history_; }

    static constexpr std::size_t kMaxHistoryEntries = 64u;

private:
    std::vector<SavedServerEntry> favorites_;
    std::vector<SavedServerEntry> history_;
};

// Non-blocking Master Server & staggered A2S_INFO prober for the Internet/Favorites/History tabs.
// Supports both classic Valve/GoldSrc Master Server protocol (0x31 -> 0xFF*4 0x66 0x0A)
// and lightweight self-hosted gsr-relay master queries (kGsrRelayMagic).
class MasterServerClient {
public:
    MasterServerClient() = default;
    ~MasterServerClient() { stop(); }

    // Queries one or more master server endpoints (e.g., "127.0.0.1:27011" or "hl1master.steampowered.com:27010").
    bool start_internet_query(const std::vector<NetAddress>& masters,
                              std::string_view game_dir_filter,
                              f64 now_seconds);

    // Probes a fixed list of server addresses (used for Favorites, History, and Friends tabs).
    bool start_direct_probe(const std::vector<NetAddress>& servers, f64 now_seconds);

    // Advances non-blocking UDP recv + staggered A2S_INFO sends (up to 12/tick).
    void poll(f64 now_seconds);
    void stop();

    [[nodiscard]] bool is_querying() const noexcept { return querying_; }
    // True once a master server has sent its list, even an empty one.
    [[nodiscard]] bool has_master_answered() const noexcept { return master_answered_; }
    [[nodiscard]] const std::vector<ServerBrowserEntry>& results() const noexcept { return results_; }
    [[nodiscard]] std::size_t pending_probes() const noexcept { return probe_queue_.size(); }

    // Exposed for unit testing classic GoldSrc master list packet parsing.
    static std::vector<NetAddress> parse_goldsrc_master_reply(std::span<const u8> data);
    static std::vector<NetAddress> parse_gsr_relay_master_reply(std::span<const u8> data);

private:
    void enqueue_probe(const NetAddress& addr);
    void send_a2s_probe(const NetAddress& addr, f64 now_seconds);

    UdpSocket socket_;
    bool querying_ = false;
    bool master_answered_ = false;
    f64 query_start_time_ = 0.0;
    std::deque<NetAddress> probe_queue_;
    std::unordered_map<u64, f64> probe_sent_times_;
    std::vector<ServerBrowserEntry> results_;
};

} // namespace gsr::net
