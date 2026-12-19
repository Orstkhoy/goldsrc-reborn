#include "zip_archive.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>

namespace gsr::core::zip_detail {

namespace {

constexpr u32 kSigLocalFileHeader = 0x04034B50u;
constexpr u32 kSigCentralDir      = 0x02014B50u;
constexpr u32 kSigEocd            = 0x06054B50u;
constexpr u32 kSigZip64EocdLoc    = 0x07064B50u;
constexpr u32 kSigZip64Eocd       = 0x06064B50u;
constexpr u32 kMaxCentralDirBytes = 64u * 1024u * 1024u; // 64 MiB central directory cap
constexpr u32 kMaxZipEntries      = 262144u;

[[nodiscard]] inline u16 rd16(const u8* p) noexcept {
    return static_cast<u16>(static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8u));
}

[[nodiscard]] inline u32 rd32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8u) |
           (static_cast<u32>(p[2]) << 16u) |
           (static_cast<u32>(p[3]) << 24u);
}

[[nodiscard]] inline u64 rd64(const u8* p) noexcept {
    return static_cast<u64>(rd32(p)) | (static_cast<u64>(rd32(p + 4u)) << 32u);
}

[[nodiscard]] bool read_file_range(
    std::ifstream& stream,
    u64 file_size,
    u64 offset,
    std::size_t length,
    std::vector<u8>& out
) {
    if (offset > file_size || static_cast<u64>(length) > (file_size - offset)) {
        return false;
    }
    if (offset > static_cast<u64>(std::numeric_limits<std::streamoff>::max())) {
        return false;
    }
    out.resize(length);
    if (length == 0u) {
        return true;
    }
    stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream) {
        return false;
    }
    stream.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(length));
    return static_cast<bool>(stream);
}

// ============================================================================
// RFC 1951 Clean-Room Inflate Decoder
// ============================================================================

struct BitReader {
    const u8* data = nullptr;
    std::size_t size = 0u;
    std::size_t byte_pos = 0u;
    u32 bit_buf = 0u;
    u32 bit_cnt = 0u;
    bool eof_error = false;

    void ensure(u32 n) noexcept {
        while (bit_cnt < n && byte_pos < size) {
            bit_buf |= static_cast<u32>(data[byte_pos++]) << bit_cnt;
            bit_cnt += 8u;
        }
    }

    [[nodiscard]] u32 read_bits(u32 n) noexcept {
        if (n == 0u) return 0u;
        ensure(n);
        if (bit_cnt < n) {
            eof_error = true;
            return 0u;
        }
        const u32 mask = (n >= 32u) ? 0xFFFFFFFFu : ((1u << n) - 1u);
        const u32 val = bit_buf & mask;
        bit_buf >>= n;
        bit_cnt -= n;
        return val;
    }

    void align_byte() noexcept {
        const u32 drop = bit_cnt & 7u;
        bit_buf >>= drop;
        bit_cnt -= drop;
    }

    [[nodiscard]] bool read_aligned_bytes(u8* dst, std::size_t count) noexcept {
        align_byte();
        // Drain any whole bytes already buffered in bit_buf first
        while (count > 0u && bit_cnt >= 8u) {
            *dst++ = static_cast<u8>(bit_buf & 0xFFu);
            bit_buf >>= 8u;
            bit_cnt -= 8u;
            --count;
        }
        if (count > (size - byte_pos)) {
            eof_error = true;
            return false;
        }
        if (count > 0u) {
            std::memcpy(dst, data + byte_pos, count);
            byte_pos += count;
        }
        return true;
    }
};

struct HuffmanTable {
    static constexpr u32 kMaxBits = 15u;
    static constexpr u32 kMaxSyms = 288u;

    std::array<u16, kMaxBits + 1u> count{};
    std::array<u16, kMaxSyms> symbols{};

    [[nodiscard]] bool build(std::span<const u8> lengths) noexcept {
        if (lengths.size() > kMaxSyms) {
            return false;
        }
        count.fill(0u);
        for (u8 len : lengths) {
            if (len > kMaxBits) {
                return false;
            }
            ++count[len];
        }
        if (count[0] == lengths.size()) {
            return true; // All zero-length table (valid for unused distance tree)
        }

        // Check over-subscribed tree
        i32 left = 1;
        for (u32 b = 1u; b <= kMaxBits; ++b) {
            left <<= 1;
            left -= static_cast<i32>(count[b]);
            if (left < 0) {
                return false;
            }
        }

        std::array<u16, kMaxBits + 1u> offs{};
        u16 total = 0u;
        for (u32 b = 1u; b <= kMaxBits; ++b) {
            offs[b] = total;
            total = static_cast<u16>(total + count[b]);
        }

        for (std::size_t sym = 0u; sym < lengths.size(); ++sym) {
            const u8 len = lengths[sym];
            if (len != 0u) {
                symbols[offs[len]++] = static_cast<u16>(sym);
            }
        }
        return true;
    }

    [[nodiscard]] i32 decode(BitReader& br) const noexcept {
        i32 code = 0;
        i32 first = 0;
        i32 index = 0;
        for (u32 len = 1u; len <= kMaxBits; ++len) {
            const u32 bit = br.read_bits(1u);
            if (br.eof_error) {
                return -1;
            }
            code |= static_cast<i32>(bit);
            const i32 cnt = static_cast<i32>(count[len]);
            if (code - cnt < first) {
                return static_cast<i32>(symbols[static_cast<std::size_t>(index + (code - first))]);
            }
            index += cnt;
            first = (first + cnt) << 1;
            code <<= 1;
        }
        return -1;
    }
};

[[nodiscard]] bool inflate_huffman_block(
    BitReader& br,
    const HuffmanTable& litlen_tab,
    const HuffmanTable& dist_tab,
    std::vector<u8>& out,
    std::size_t max_output_bytes
) {
    static constexpr std::array<u16, 29> kLenBase = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr std::array<u8, 29> kLenExtra = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr std::array<u16, 30> kDistBase = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static constexpr std::array<u8, 30> kDistExtra = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        const i32 sym = litlen_tab.decode(br);
        if (sym < 0) {
            return false;
        }
        if (sym < 256) {
            if (out.size() >= max_output_bytes) {
                return false;
            }
            out.push_back(static_cast<u8>(sym));
        } else if (sym == 256) {
            return true;
        } else {
            const u32 len_idx = static_cast<u32>(sym - 257);
            if (len_idx >= kLenBase.size()) {
                return false;
            }
            const u32 length = static_cast<u32>(kLenBase[len_idx]) + br.read_bits(kLenExtra[len_idx]);
            if (br.eof_error) {
                return false;
            }
            const i32 dist_sym = dist_tab.decode(br);
            if (dist_sym < 0 || static_cast<std::size_t>(dist_sym) >= kDistBase.size()) {
                return false;
            }
            const u32 dist = static_cast<u32>(kDistBase[static_cast<std::size_t>(dist_sym)]) +
                             br.read_bits(kDistExtra[static_cast<std::size_t>(dist_sym)]);
            if (br.eof_error || dist == 0u || dist > out.size()) {
                return false;
            }
            if (length > (max_output_bytes - out.size())) {
                return false;
            }
            const std::size_t start_out = out.size();
            out.resize(start_out + length);
            u8* dst = out.data() + start_out;
            const u8* src = dst - dist;
            if (dist >= length) {
                std::memcpy(dst, src, length);
            } else {
                for (u32 k = 0u; k < length; ++k) {
                    dst[k] = src[k];
                }
            }
        }
    }
}

} // namespace

Result<std::vector<u8>> inflate_raw_deflate(
    std::span<const u8> compressed,
    std::size_t expected_uncompressed_size,
    std::size_t max_output_bytes
) {
    if (expected_uncompressed_size > max_output_bytes) {
        return Error{"ZIP entry uncompressed size exceeds maximum VFS limit"};
    }

    BitReader br{};
    br.data = compressed.data();
    br.size = compressed.size();

    std::vector<u8> out;
    out.reserve(std::min<std::size_t>(expected_uncompressed_size, max_output_bytes));

    u32 bfinal = 0u;
    do {
        bfinal = br.read_bits(1u);
        const u32 btype = br.read_bits(2u);
        if (br.eof_error) {
            return Error{"Truncated Deflate block header"};
        }

        if (btype == 0u) {
            // Uncompressed stored block
            u8 hdr[4]{};
            if (!br.read_aligned_bytes(hdr, 4u)) {
                return Error{"Truncated Deflate stored block header"};
            }
            const u16 len = rd16(hdr);
            const u16 nlen = rd16(hdr + 2u);
            if (static_cast<u16>(len ^ 0xFFFFu) != nlen) {
                return Error{"Corrupt Deflate stored block length complement"};
            }
            if (len > (max_output_bytes - out.size())) {
                return Error{"Deflate stored block exceeds maximum VFS size"};
            }
            const std::size_t cur = out.size();
            out.resize(cur + len);
            if (len > 0u && !br.read_aligned_bytes(out.data() + cur, len)) {
                return Error{"Truncated Deflate stored block payload"};
            }
        } else if (btype == 1u) {
            // Fixed Huffman codes (RFC 1951 §3.2.6)
            std::array<u8, 288> lit_lens{};
            for (std::size_t i = 0u; i <= 143u; ++i) lit_lens[i] = 8u;
            for (std::size_t i = 144u; i <= 255u; ++i) lit_lens[i] = 9u;
            for (std::size_t i = 256u; i <= 279u; ++i) lit_lens[i] = 7u;
            for (std::size_t i = 280u; i <= 287u; ++i) lit_lens[i] = 8u;
            std::array<u8, 32> dist_lens{};
            dist_lens.fill(5u);

            HuffmanTable lit_tab{};
            HuffmanTable dist_tab{};
            if (!lit_tab.build(lit_lens) || !dist_tab.build(dist_lens)) {
                return Error{"Failed building fixed Deflate Huffman tables"};
            }
            if (!inflate_huffman_block(br, lit_tab, dist_tab, out, max_output_bytes)) {
                return Error{"Corrupt fixed-Huffman Deflate stream"};
            }
        } else if (btype == 2u) {
            // Dynamic Huffman codes (RFC 1951 §3.2.7)
            const u32 hlit = br.read_bits(5u) + 257u;
            const u32 hdist = br.read_bits(5u) + 1u;
            const u32 hclen = br.read_bits(4u) + 4u;
            if (br.eof_error || hlit > 286u || hdist > 30u || hclen > 19u) {
                return Error{"Invalid dynamic-Huffman Deflate header counts"};
            }

            static constexpr std::array<u8, 19> kOrder = {
                16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
            };
            std::array<u8, 19> cl_lens{};
            for (u32 i = 0u; i < hclen; ++i) {
                cl_lens[kOrder[i]] = static_cast<u8>(br.read_bits(3u));
            }
            if (br.eof_error) {
                return Error{"Truncated Deflate code-length alphabet"};
            }
            HuffmanTable cl_tab{};
            if (!cl_tab.build(cl_lens)) {
                return Error{"Invalid Deflate code-length Huffman tree"};
            }

            const u32 total_codes = hlit + hdist;
            std::array<u8, 286u + 30u> all_lens{};
            u32 idx = 0u;
            while (idx < total_codes) {
                const i32 sym = cl_tab.decode(br);
                if (sym < 0) {
                    return Error{"Invalid symbol in Deflate code-length stream"};
                }
                if (sym < 16) {
                    all_lens[idx++] = static_cast<u8>(sym);
                } else if (sym == 16) {
                    if (idx == 0u) {
                        return Error{"Deflate repeat-previous code at index 0"};
                    }
                    const u32 rep = 3u + br.read_bits(2u);
                    if (br.eof_error || idx + rep > total_codes) {
                        return Error{"Deflate repeat-previous exceeds code count"};
                    }
                    const u8 prev = all_lens[idx - 1u];
                    for (u32 r = 0u; r < rep; ++r) {
                        all_lens[idx++] = prev;
                    }
                } else if (sym == 17) {
                    const u32 rep = 3u + br.read_bits(3u);
                    if (br.eof_error || idx + rep > total_codes) {
                        return Error{"Deflate repeat-zero(17) exceeds code count"};
                    }
                    for (u32 r = 0u; r < rep; ++r) {
                        all_lens[idx++] = 0u;
                    }
                } else if (sym == 18) {
                    const u32 rep = 11u + br.read_bits(7u);
                    if (br.eof_error || idx + rep > total_codes) {
                        return Error{"Deflate repeat-zero(18) exceeds code count"};
                    }
                    for (u32 r = 0u; r < rep; ++r) {
                        all_lens[idx++] = 0u;
                    }
                } else {
                    return Error{"Unexpected Deflate code-length symbol"};
                }
            }

            HuffmanTable lit_tab{};
            HuffmanTable dist_tab{};
            if (!lit_tab.build(std::span<const u8>(all_lens.data(), hlit)) ||
                !dist_tab.build(std::span<const u8>(all_lens.data() + hlit, hdist))) {
                return Error{"Failed building dynamic Deflate Huffman tables"};
            }
            if (!inflate_huffman_block(br, lit_tab, dist_tab, out, max_output_bytes)) {
                return Error{"Corrupt dynamic-Huffman Deflate stream"};
            }
        } else {
            return Error{"Invalid Deflate block type 3"};
        }
    } while (bfinal == 0u);

    return out;
}

bool index_zip_archive_file(
    const std::filesystem::path& zip_path,
    u64 max_entry_bytes,
    const std::function<void(std::string_view raw_name, const ZipEntryMeta& meta)>& on_entry
) {
    std::error_code ec;
    const std::uintmax_t raw_sz = std::filesystem::file_size(zip_path, ec);
    if (ec || raw_sz < 22u) {
        return false;
    }
    const u64 file_size = static_cast<u64>(raw_sz);

    std::ifstream stream(zip_path, std::ios::binary);
    if (!stream) {
        return false;
    }

    // Locate End of Central Directory (EOCD) in the last 65,557 bytes
    const std::size_t tail_len = static_cast<std::size_t>(std::min<u64>(file_size, 65557u));
    const u64 tail_ofs = file_size - static_cast<u64>(tail_len);
    std::vector<u8> tail;
    if (!read_file_range(stream, file_size, tail_ofs, tail_len, tail)) {
        return false;
    }

    std::size_t eocd_pos = std::numeric_limits<std::size_t>::max();
    for (std::size_t i = tail_len - 22u + 1u; i-- > 0u;) {
        if (rd32(tail.data() + i) == kSigEocd) {
            const u16 comment_len = rd16(tail.data() + i + 20u);
            if (i + 22u + comment_len == tail_len) {
                eocd_pos = i;
                break;
            }
        }
    }
    if (eocd_pos == std::numeric_limits<std::size_t>::max()) {
        return false;
    }

    const u8* eocd = tail.data() + eocd_pos;
    u64 entry_count = rd16(eocd + 10u);
    u64 cd_size = rd32(eocd + 12u);
    u64 cd_offset = rd32(eocd + 16u);

    // Optional ZIP64 EOCD Locator immediately before EOCD
    if ((entry_count == 0xFFFFu || cd_size == 0xFFFFFFFFu || cd_offset == 0xFFFFFFFFu) &&
        eocd_pos >= 20u && rd32(tail.data() + eocd_pos - 20u) == kSigZip64EocdLoc) {
        const u64 z64_eocd_ofs = rd64(tail.data() + eocd_pos - 12u);
        std::vector<u8> z64;
        if (read_file_range(stream, file_size, z64_eocd_ofs, 56u, z64) &&
            rd32(z64.data()) == kSigZip64Eocd) {
            entry_count = rd64(z64.data() + 32u);
            cd_size = rd64(z64.data() + 40u);
            cd_offset = rd64(z64.data() + 48u);
        }
    }

    if (entry_count == 0u || entry_count > kMaxZipEntries ||
        cd_size == 0u || cd_size > kMaxCentralDirBytes ||
        cd_offset > file_size || cd_size > (file_size - cd_offset)) {
        return false;
    }

    std::vector<u8> cd;
    if (!read_file_range(stream, file_size, cd_offset, static_cast<std::size_t>(cd_size), cd)) {
        return false;
    }

    std::size_t pos = 0u;
    for (u64 i = 0u; i < entry_count && pos + 46u <= cd.size(); ++i) {
        const u8* rec = cd.data() + pos;
        if (rd32(rec) != kSigCentralDir) {
            break;
        }
        const u16 flags = rd16(rec + 8u);
        const u16 method = rd16(rec + 10u);
        u64 comp_sz = rd32(rec + 20u);
        u64 uncomp_sz = rd32(rec + 24u);
        const u16 name_len = rd16(rec + 28u);
        const u16 extra_len = rd16(rec + 30u);
        const u16 comment_len = rd16(rec + 32u);
        u64 local_hdr_ofs = rd32(rec + 42u);

        const std::size_t total_rec = 46u + name_len + extra_len + comment_len;
        if (total_rec > (cd.size() - pos)) {
            break;
        }

        // Parse ZIP64 Extended Information Extra Field (header ID 0x0001) if needed
        if (uncomp_sz == 0xFFFFFFFFu || comp_sz == 0xFFFFFFFFu || local_hdr_ofs == 0xFFFFFFFFu) {
            const u8* ex = rec + 46u + name_len;
            std::size_t epos = 0u;
            while (epos + 4u <= extra_len) {
                const u16 eid = rd16(ex + epos);
                const u16 esz = rd16(ex + epos + 2u);
                epos += 4u;
                if (esz > (extra_len - epos)) break;
                if (eid == 0x0001u) {
                    std::size_t cur = epos;
                    if (uncomp_sz == 0xFFFFFFFFu && cur + 8u <= epos + esz) {
                        uncomp_sz = rd64(ex + cur);
                        cur += 8u;
                    }
                    if (comp_sz == 0xFFFFFFFFu && cur + 8u <= epos + esz) {
                        comp_sz = rd64(ex + cur);
                        cur += 8u;
                    }
                    if (local_hdr_ofs == 0xFFFFFFFFu && cur + 8u <= epos + esz) {
                        local_hdr_ofs = rd64(ex + cur);
                    }
                    break;
                }
                epos += esz;
            }
        }

        const std::string_view raw_name(reinterpret_cast<const char*>(rec + 46u), name_len);
        const bool is_dir = !raw_name.empty() && (raw_name.back() == '/' || raw_name.back() == '\\');
        const bool encrypted = (flags & 1u) != 0u;
        const bool method_ok = (method == 0u || method == 8u);
        if (!is_dir && !encrypted && method_ok &&
            uncomp_sz <= max_entry_bytes &&
            comp_sz <= max_entry_bytes &&
            local_hdr_ofs < file_size) {
            ZipEntryMeta meta{};
            meta.local_header_offset = local_hdr_ofs;
            meta.compressed_size = comp_sz;
            meta.uncompressed_size = uncomp_sz;
            meta.compression_method = method;
            on_entry(raw_name, meta);
        }

        pos += total_rec;
    }

    return true;
}

Result<std::vector<u8>> read_zip_archive_entry(
    const std::filesystem::path& zip_path,
    const ZipEntryMeta& meta,
    u64 max_entry_bytes
) {
    if (meta.uncompressed_size > max_entry_bytes || meta.compressed_size > max_entry_bytes) {
        return Error{"ZIP entry exceeds maximum allowed VFS size: " + zip_path.string()};
    }

    std::error_code ec;
    const std::uintmax_t raw_sz = std::filesystem::file_size(zip_path, ec);
    if (ec || raw_sz < 30u) {
        return Error{"Failed sizing ZIP archive: " + zip_path.string()};
    }
    const u64 file_size = static_cast<u64>(raw_sz);

    std::ifstream stream(zip_path, std::ios::binary);
    if (!stream) {
        return Error{"Failed opening ZIP archive: " + zip_path.string()};
    }

    std::vector<u8> lfh;
    if (!read_file_range(stream, file_size, meta.local_header_offset, 30u, lfh) ||
        rd32(lfh.data()) != kSigLocalFileHeader) {
        return Error{"Invalid ZIP local file header in: " + zip_path.string()};
    }

    const u16 fname_len = rd16(lfh.data() + 26u);
    const u16 extra_len = rd16(lfh.data() + 28u);
    const u64 data_ofs = meta.local_header_offset + 30u + static_cast<u64>(fname_len) + static_cast<u64>(extra_len);

    std::vector<u8> payload;
    if (!read_file_range(stream, file_size, data_ofs, static_cast<std::size_t>(meta.compressed_size), payload)) {
        return Error{"ZIP entry payload out of bounds in: " + zip_path.string()};
    }

    if (meta.compression_method == 0u) {
        return payload;
    }
    if (meta.compression_method == 8u) {
        return inflate_raw_deflate(
            payload,
            static_cast<std::size_t>(meta.uncompressed_size),
            static_cast<std::size_t>(max_entry_bytes)
        );
    }
    return Error{"Unsupported ZIP compression method in: " + zip_path.string()};
}

} // namespace gsr::core::zip_detail
