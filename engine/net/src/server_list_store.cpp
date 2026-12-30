#include "gsr/net/server_list_store.hpp"

#include "gsr/net/bitbuf.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <sstream>

namespace gsr::net {

namespace {

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (static_cast<unsigned char>(c) >= 0x20u) out.push_back(c);
                break;
        }
    }
    return out;
}

std::size_t find_json_object_end(std::string_view text, std::size_t open_pos) noexcept {
    bool in_string = false;
    int depth = 0;
    for (std::size_t i = open_pos; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\' && i + 1 < text.size()) {
                ++i;
            } else if (c == '"') {
                in_string = false;
            }
        } else {
            if (c == '"') {
                in_string = true;
            } else if (c == '{') {
                ++depth;
            } else if (c == '}') {
                --depth;
                if (depth == 0) {
                    return i;
                }
            }
        }
    }
    return std::string_view::npos;
}

std::string read_json_string_at(std::string_view obj, std::size_t quote_pos, std::size_t& out_next) {
    std::size_t pos = quote_pos + 1;
    std::string out;
    while (pos < obj.size()) {
        const char c = obj[pos++];
        if (c == '\\' && pos < obj.size()) {
            const char esc = obj[pos++];
            switch (esc) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default:  out.push_back(esc);  break;
            }
        } else if (c == '"') {
            break;
        } else {
            out.push_back(c);
        }
    }
    out_next = pos;
    return out;
}

std::size_t find_json_key_value_pos(std::string_view obj, std::string_view key) noexcept {
    std::size_t pos = 0;
    while (pos < obj.size()) {
        if (obj[pos] != '"') {
            ++pos;
            continue;
        }
        std::size_t after_key = pos;
        const std::string tok = read_json_string_at(obj, pos, after_key);
        std::size_t colon = after_key;
        while (colon < obj.size() && (obj[colon] == ' ' || obj[colon] == '\t' || obj[colon] == '\r' || obj[colon] == '\n')) {
            ++colon;
        }
        if (colon < obj.size() && obj[colon] == ':' && tok == key) {
            std::size_t val_pos = colon + 1;
            while (val_pos < obj.size() && (obj[val_pos] == ' ' || obj[val_pos] == '\t' || obj[val_pos] == '\r' || obj[val_pos] == '\n')) {
                ++val_pos;
            }
            return val_pos;
        }
        pos = after_key;
    }
    return std::string_view::npos;
}

std::string extract_json_string(std::string_view obj, std::string_view key) {
    const std::size_t val_pos = find_json_key_value_pos(obj, key);
    if (val_pos == std::string_view::npos || val_pos >= obj.size() || obj[val_pos] != '"') {
        return {};
    }
    std::size_t dummy = 0;
    return read_json_string_at(obj, val_pos, dummy);
}

i64 extract_json_i64(std::string_view obj, std::string_view key) {
    std::size_t pos = find_json_key_value_pos(obj, key);
    if (pos == std::string_view::npos || pos >= obj.size()) return 0;
    bool neg = false;
    if (obj[pos] == '-') {
        neg = true;
        ++pos;
    }
    i64 val = 0;
    while (pos < obj.size() && obj[pos] >= '0' && obj[pos] <= '9') {
        val = val * 10 + (obj[pos] - '0');
        ++pos;
    }
    return neg ? -val : val;
}

std::vector<SavedServerEntry> parse_saved_list_json(std::string_view text) {
    std::vector<SavedServerEntry> out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto open = text.find('{', pos);
        if (open == std::string_view::npos) break;
        const auto close = find_json_object_end(text, open);
        if (close == std::string_view::npos) break;
        const std::string_view obj = text.substr(open, close - open + 1);
        SavedServerEntry e{};
        e.address = extract_json_string(obj, "address");
        e.hostname = extract_json_string(obj, "hostname");
        e.map_name = extract_json_string(obj, "map_name");
        e.game_dir = extract_json_string(obj, "game_dir");
        if (e.game_dir.empty()) e.game_dir = "valve";
        e.last_played_epoch = extract_json_i64(obj, "last_played_epoch");
        if (!e.address.empty()) {
            out.push_back(std::move(e));
        }
        pos = close + 1;
    }
    return out;
}

bool write_saved_list_json(const std::filesystem::path& file_path,
                           const std::vector<SavedServerEntry>& entries) {
    std::error_code ec;
    if (file_path.has_parent_path()) {
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }
    std::ofstream f(file_path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << "[\n";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        f << "  {\"address\":\"" << json_escape(e.address)
          << "\",\"hostname\":\"" << json_escape(e.hostname)
          << "\",\"map_name\":\"" << json_escape(e.map_name)
          << "\",\"game_dir\":\"" << json_escape(e.game_dir)
          << "\",\"last_played_epoch\":" << e.last_played_epoch << "}";
        if (i + 1 < entries.size()) f << ",";
        f << "\n";
    }
    f << "]\n";
    return static_cast<bool>(f);
}

u64 addr_key(const NetAddress& a) noexcept {
    return (static_cast<u64>(a.ipv4_host) << 16u) | static_cast<u64>(a.port);
}

} // namespace

// =============================================================================
// ServerListStore
// =============================================================================

bool ServerListStore::load(const std::filesystem::path& config_dir) {
    favorites_.clear();
    history_.clear();
    bool any = false;
    if (std::ifstream f(config_dir / "gsr_favorites.json", std::ios::binary); f) {
        std::ostringstream ss;
        ss << f.rdbuf();
        favorites_ = parse_saved_list_json(ss.str());
        any = true;
    }
    if (std::ifstream f(config_dir / "gsr_history.json", std::ios::binary); f) {
        std::ostringstream ss;
        ss << f.rdbuf();
        history_ = parse_saved_list_json(ss.str());
        any = true;
    }
    return any;
}

bool ServerListStore::save(const std::filesystem::path& config_dir) const {
    const bool ok1 = write_saved_list_json(config_dir / "gsr_favorites.json", favorites_);
    const bool ok2 = write_saved_list_json(config_dir / "gsr_history.json", history_);
    return ok1 && ok2;
}

bool ServerListStore::add_favorite(const SavedServerEntry& entry) {
    if (entry.address.empty()) return false;
    auto it = std::find_if(favorites_.begin(), favorites_.end(), [&](const SavedServerEntry& s) {
        return s.address == entry.address;
    });
    if (it != favorites_.end()) {
        if (!entry.hostname.empty()) it->hostname = entry.hostname;
        if (!entry.map_name.empty()) it->map_name = entry.map_name;
        if (!entry.game_dir.empty()) it->game_dir = entry.game_dir;
        return true;
    }
    favorites_.push_back(entry);
    return true;
}

bool ServerListStore::remove_favorite(std::string_view address) {
    const auto before = favorites_.size();
    favorites_.erase(
        std::remove_if(favorites_.begin(), favorites_.end(), [&](const SavedServerEntry& s) {
            return s.address == address;
        }),
        favorites_.end()
    );
    return favorites_.size() != before;
}

bool ServerListStore::is_favorite(std::string_view address) const noexcept {
    return std::any_of(favorites_.begin(), favorites_.end(), [&](const SavedServerEntry& s) {
        return s.address == address;
    });
}

void ServerListStore::record_history(const SavedServerEntry& entry) {
    if (entry.address.empty()) return;
    SavedServerEntry copy = entry;
    if (copy.last_played_epoch == 0) {
        copy.last_played_epoch = static_cast<i64>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
    }
    history_.erase(
        std::remove_if(history_.begin(), history_.end(), [&](const SavedServerEntry& s) {
            return s.address == copy.address;
        }),
        history_.end()
    );
    history_.insert(history_.begin(), std::move(copy));
    if (history_.size() > kMaxHistoryEntries) {
        history_.resize(kMaxHistoryEntries);
    }
}

// =============================================================================
// MasterServerClient
// =============================================================================

bool MasterServerClient::start_internet_query(const std::vector<NetAddress>& masters,
                                              std::string_view game_dir_filter,
                                              f64 now_seconds) {
    results_.clear();
    probe_queue_.clear();
    probe_sent_times_.clear();
    master_answered_ = false;
    if (!socket_.is_open()) {
        if (!socket_.open_ephemeral(false)) return false;
    }
    querying_ = true;
    query_start_time_ = now_seconds;

    // 1. Classic Valve/GoldSrc Master Server query:
    //    '1' (0x31) + region (0xFF = Rest of world / all) + "0.0.0.0:0\0" + filter\0
    std::vector<u8> valve_query;
    valve_query.push_back(0x31u);
    valve_query.push_back(0xFFu);
    const char* seed = "0.0.0.0:0";
    valve_query.insert(valve_query.end(), seed, seed + std::strlen(seed) + 1);
    std::string filter;
    if (!game_dir_filter.empty()) {
        filter = "\\gamedir\\" + std::string(game_dir_filter);
    }
    valve_query.insert(valve_query.end(), filter.begin(), filter.end());
    valve_query.push_back(0u);

    // 2. gsr-relay Master Server query: kGsrRelayMagic + RelayMsgType::MasterQuery + game_dir_filter
    BitWriter relay_q(64);
    relay_q.write_u32(kGsrRelayMagic);
    relay_q.write_u8(static_cast<u8>(RelayMsgType::MasterQuery));
    relay_q.write_string(game_dir_filter, 32);

    bool sent_any = false;
    for (const auto& m : masters) {
        if (m.ipv4_host == 0u || m.port == 0u) continue;
        sent_any |= socket_.send_to(m, valve_query);
        sent_any |= socket_.send_to(m, relay_q.span());
    }
    return sent_any;
}

bool MasterServerClient::start_direct_probe(const std::vector<NetAddress>& servers, f64 now_seconds) {
    results_.clear();
    probe_queue_.clear();
    probe_sent_times_.clear();
    master_answered_ = false;
    if (!socket_.is_open()) {
        if (!socket_.open_ephemeral(false)) return false;
    }
    querying_ = !servers.empty();
    query_start_time_ = now_seconds;
    for (const auto& s : servers) {
        enqueue_probe(s);
    }
    return true;
}

void MasterServerClient::enqueue_probe(const NetAddress& addr) {
    if (addr.ipv4_host == 0u || addr.port == 0u) return;
    const u64 k = addr_key(addr);
    if (probe_sent_times_.find(k) != probe_sent_times_.end()) return;
    for (const auto& existing : probe_queue_) {
        if (addr_key(existing) == k) return;
    }
    probe_queue_.push_back(addr);
}

void MasterServerClient::send_a2s_probe(const NetAddress& addr, f64 now_seconds) {
    BitWriter a2s(64);
    a2s.write_u32(kOobMagic);
    a2s.write_u8(static_cast<u8>(OobType::A2S_InfoQuery));
    a2s.write_cstr("Source Engine Query");
    (void)socket_.send_to(addr, a2s.span());
    probe_sent_times_[addr_key(addr)] = now_seconds;
}

std::vector<NetAddress> MasterServerClient::parse_goldsrc_master_reply(std::span<const u8> data) {
    std::vector<NetAddress> out;
    // Standard reply starts with FF FF FF FF 66 0A followed by 6-byte (4-byte IPv4 BE + 2-byte port BE) entries
    if (data.size() < 12u) return out;
    if (data[0] != 0xFFu || data[1] != 0xFFu || data[2] != 0xFFu || data[3] != 0xFFu ||
        data[4] != 0x66u || data[5] != 0x0Au) {
        return out;
    }
    for (std::size_t off = 6u; off + 6u <= data.size(); off += 6u) {
        const u32 ip = (static_cast<u32>(data[off + 0]) << 24u) |
                       (static_cast<u32>(data[off + 1]) << 16u) |
                       (static_cast<u32>(data[off + 2]) << 8u)  |
                        static_cast<u32>(data[off + 3]);
        const u16 port = static_cast<u16>((static_cast<u16>(data[off + 4]) << 8u) |
                                           static_cast<u16>(data[off + 5]));
        if (ip == 0u && port == 0u) break; // Sentinel 0.0.0.0:0 terminates batch
        NetAddress a{};
        a.ipv4_host = ip;
        a.port = port;
        out.push_back(a);
    }
    return out;
}

std::vector<NetAddress> MasterServerClient::parse_gsr_relay_master_reply(std::span<const u8> data) {
    std::vector<NetAddress> out;
    if (data.size() < 7u) return out;
    BitReader r(data);
    const u32 magic = r.read_u32();
    const u8 type = r.read_u8();
    if (!r.ok() || magic != kGsrRelayMagic || type != static_cast<u8>(RelayMsgType::MasterList)) {
        return out;
    }
    const u16 count = r.read_u16();
    for (u16 i = 0; i < count && r.remaining() >= 6u; ++i) {
        NetAddress a{};
        a.ipv4_host = r.read_u32();
        a.port = r.read_u16();
        if (a.ipv4_host != 0u && a.port != 0u) {
            out.push_back(a);
        }
    }
    return out;
}

void MasterServerClient::poll(f64 now_seconds) {
    if (!socket_.is_open()) return;

    // Stagger outbound A2S_INFO probes (up to 12 per frame)
    int sent_this_tick = 0;
    while (!probe_queue_.empty() && sent_this_tick < 12) {
        const NetAddress target = probe_queue_.front();
        probe_queue_.pop_front();
        send_a2s_probe(target, now_seconds);
        ++sent_this_tick;
    }

    std::array<u8, 2048> buf{};
    NetAddress src{};
    int processed = 0;
    while (processed < 64) {
        const auto n_opt = socket_.try_recv_from(src, buf);
        if (!n_opt) break;
        const std::size_t n = *n_opt;
        if (n == 0u) continue;
        ++processed;

        const std::span<const u8> pkt(buf.data(), n);

        // 1. Check classic GoldSrc master server reply
        if (n >= 12u && buf[0] == 0xFFu && buf[1] == 0xFFu && buf[2] == 0xFFu && buf[3] == 0xFFu &&
            buf[4] == 0x66u && buf[5] == 0x0Au) {
            master_answered_ = true;
            for (const auto& addr : parse_goldsrc_master_reply(pkt)) {
                enqueue_probe(addr);
            }
            continue;
        }

        // 2. Check gsr-relay master server reply
        if (n >= 7u) {
            const u32 maybe_magic = static_cast<u32>(buf[0]) |
                                    (static_cast<u32>(buf[1]) << 8u) |
                                    (static_cast<u32>(buf[2]) << 16u) |
                                    (static_cast<u32>(buf[3]) << 24u);
            if (maybe_magic == kGsrRelayMagic && buf[4] == static_cast<u8>(RelayMsgType::MasterList)) {
                master_answered_ = true;
                for (const auto& addr : parse_gsr_relay_master_reply(pkt)) {
                    enqueue_probe(addr);
                }
                continue;
            }
        }

        // 3. Check S2A_INFO response
        if (n < 5u) continue;
        const u32 magic = static_cast<u32>(buf[0]) |
                          (static_cast<u32>(buf[1]) << 8u) |
                          (static_cast<u32>(buf[2]) << 16u) |
                          (static_cast<u32>(buf[3]) << 24u);
        if (magic != kOobMagic || buf[4] != static_cast<u8>(OobType::S2A_InfoResponse)) continue;

        BitReader r(std::span<const u8>(buf.data() + 5, n - 5));
        const u8 proto = r.read_u8();
        ServerBrowserEntry entry{};
        entry.address = src;
        entry.is_goldsrc_a2s = true;
        entry.hostname = r.read_cstr();
        entry.map_name = r.read_cstr();
        entry.game_dir = r.read_cstr();
        const std::string game_desc = r.read_cstr();
        const u16 app_id = r.read_u16();
        entry.players = r.read_u8();
        entry.max_players = r.read_u8();
        (void)proto;
        (void)game_desc;
        (void)app_id;
        if (!r.ok()) continue;
        if (entry.game_dir.empty()) entry.game_dir = "valve";
        if (r.remaining() >= 4u) {
            entry.bot_count = r.read_u8();
            (void)r.read_u8(); // server_type
            (void)r.read_u8(); // environment
            entry.password_protected = (r.read_u8() != 0u);
        }

        f64 sent_t = query_start_time_;
        if (auto it = probe_sent_times_.find(addr_key(src)); it != probe_sent_times_.end()) {
            sent_t = it->second;
        }
        entry.ping_ms = static_cast<u16>(std::clamp((now_seconds - sent_t) * 1000.0, 1.0, 9999.0));

        auto it = std::find_if(results_.begin(), results_.end(), [&](const ServerBrowserEntry& e) {
            return e.address == entry.address;
        });
        if (it != results_.end()) {
            *it = std::move(entry);
        } else {
            results_.push_back(std::move(entry));
        }
    }

    if (querying_ && probe_queue_.empty() && (now_seconds - query_start_time_) > 5.0) {
        querying_ = false;
    }
}

void MasterServerClient::stop() {
    socket_.close();
    querying_ = false;
    probe_queue_.clear();
    probe_sent_times_.clear();
}

} // namespace gsr::net
