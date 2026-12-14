#include "gsr/formats/spr.hpp"

#include <cstring>

namespace gsr::formats {

namespace {

constexpr std::size_t kSprHeaderSize = 40;
constexpr std::size_t kMaxSprDecodedBytes = 128ull * 1024ull * 1024ull;

template <typename T>
T read_le(const u8* ptr) noexcept {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

} // namespace

Result<SprModel> parse_spr2(std::span<const u8> bytes) {
    if (bytes.size() < kSprHeaderSize + 2) {
        return Error{"SPR buffer too small for header and palette"};
    }

    const u32 magic = read_le<u32>(bytes.data() + 0);
    const i32 version = read_le<i32>(bytes.data() + 4);
    if (magic != kSprMagicIdsp || version != kSprVersionGoldSrc) {
        return Error{"Not a valid GoldSrc SPR v2 (IDSP) file"};
    }

    SprModel out{};
    out.sprite_type = read_le<i32>(bytes.data() + 8);
    const i32 raw_fmt = read_le<i32>(bytes.data() + 12);
    if (raw_fmt < 0 || raw_fmt > 3) {
        return Error{"SPR texture format out of valid range"};
    }
    out.tex_format  = static_cast<SprTexFormat>(raw_fmt);
    const i32 raw_max_w = read_le<i32>(bytes.data() + 20);
    const i32 raw_max_h = read_le<i32>(bytes.data() + 24);
    out.max_width   = static_cast<u32>(raw_max_w > 0 ? raw_max_w : 0);
    out.max_height  = static_cast<u32>(raw_max_h > 0 ? raw_max_h : 0);
    const i32 num_frames = read_le<i32>(bytes.data() + 28);
    if (num_frames <= 0 || num_frames > 1024) {
        return Error{"SPR frame count out of valid range"};
    }

    std::size_t cursor = kSprHeaderSize;
    const u16 pal_count = read_le<u16>(bytes.data() + cursor);
    cursor += 2;
    if (pal_count == 0 || pal_count > 256u) {
        return Error{"SPR palette size out of valid range"};
    }
    const std::size_t pal_bytes = static_cast<std::size_t>(pal_count) * 3u;
    if (pal_bytes > bytes.size() - cursor) {
        return Error{"SPR palette truncated"};
    }
    const u8* palette = bytes.data() + cursor;
    cursor += pal_bytes;

    std::size_t total_decoded_bytes = 0;

    auto decode_single_frame = [&]() -> Result<SprFrame> {
        if (16u > bytes.size() - cursor) {
            return Error{"SPR frame header truncated"};
        }
        SprFrame f{};
        f.origin_x = read_le<i32>(bytes.data() + cursor + 0);
        f.origin_y = read_le<i32>(bytes.data() + cursor + 4);
        const i32 w = read_le<i32>(bytes.data() + cursor + 8);
        const i32 h = read_le<i32>(bytes.data() + cursor + 12);
        cursor += 16;

        if (w <= 0 || h <= 0 || w > 2048 || h > 2048) {
            return Error{"SPR frame dimensions invalid"};
        }
        const std::size_t px_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
        if (px_count > bytes.size() - cursor) {
            return Error{"SPR frame pixels truncated"};
        }
        const std::size_t rgba_bytes = px_count * 4u;
        if (rgba_bytes > kMaxSprDecodedBytes - total_decoded_bytes) {
            return Error{"SPR aggregate decoded size exceeds 128 MB limit"};
        }
        total_decoded_bytes += rgba_bytes;

        f.width = static_cast<u32>(w);
        f.height = static_cast<u32>(h);
        f.rgba8.resize(rgba_bytes);

        const u8* src = bytes.data() + cursor;
        cursor += px_count;

        const u8 last_r = (pal_count > 0) ? palette[(pal_count - 1u) * 3u + 0u] : 255u;
        const u8 last_g = (pal_count > 0) ? palette[(pal_count - 1u) * 3u + 1u] : 255u;
        const u8 last_b = (pal_count > 0) ? palette[(pal_count - 1u) * 3u + 2u] : 255u;

        for (std::size_t i = 0; i < px_count; ++i) {
            const u8 idx = src[i];
            const std::size_t p_idx = (idx < pal_count) ? static_cast<std::size_t>(idx) : 0u;
            if (out.tex_format == SprTexFormat::IndexAlpha) {
                f.rgba8[i * 4 + 0] = last_r;
                f.rgba8[i * 4 + 1] = last_g;
                f.rgba8[i * 4 + 2] = last_b;
                f.rgba8[i * 4 + 3] = idx;
            } else if (out.tex_format == SprTexFormat::AlphaTest && idx == 255u) {
                f.rgba8[i * 4 + 0] = 0u;
                f.rgba8[i * 4 + 1] = 0u;
                f.rgba8[i * 4 + 2] = 0u;
                f.rgba8[i * 4 + 3] = 0u;
            } else {
                f.rgba8[i * 4 + 0] = palette[p_idx * 3 + 0];
                f.rgba8[i * 4 + 1] = palette[p_idx * 3 + 1];
                f.rgba8[i * 4 + 2] = palette[p_idx * 3 + 2];
                f.rgba8[i * 4 + 3] = 255u;
            }
        }
        return f;
    };

    constexpr std::size_t kMaxTotalFrames = 1024u;
    for (i32 fi = 0; fi < num_frames; ++fi) {
        if (out.frames.size() >= kMaxTotalFrames) {
            return Error{"SPR total frame count exceeds limit"};
        }
        if (4u > bytes.size() - cursor) {
            return Error{"SPR frame group header truncated"};
        }
        const i32 group = read_le<i32>(bytes.data() + cursor);
        cursor += 4;
        if (group == 0) {
            auto fr = decode_single_frame();
            if (!fr) return fr.error();
            out.frames.push_back(std::move(fr).value());
        } else if (group == 2) {
            // SPR_ANGLED: 8 directional frames immediately following the group type.
            constexpr std::size_t kAngledFrameCount = 8u;
            if (kAngledFrameCount > kMaxTotalFrames - out.frames.size()) {
                return Error{"SPR total frame count exceeds limit"};
            }
            for (std::size_t ai = 0; ai < kAngledFrameCount; ++ai) {
                auto fr = decode_single_frame();
                if (!fr) return fr.error();
                out.frames.push_back(std::move(fr).value());
            }
        } else if (group == 1) {
            if (4u > bytes.size() - cursor) {
                return Error{"SPR group sub-frame count truncated"};
            }
            const i32 sub_count = read_le<i32>(bytes.data() + cursor);
            cursor += 4;
            if (sub_count < 1 || sub_count > 1024) {
                return Error{"SPR group sub-frame count out of valid range"};
            }
            const std::size_t usub = static_cast<std::size_t>(sub_count);
            if (usub > (bytes.size() - cursor) / 4u) {
                return Error{"SPR group frame intervals truncated"};
            }
            if (usub > kMaxTotalFrames - out.frames.size()) {
                return Error{"SPR total frame count exceeds limit"};
            }
            cursor += usub * 4u;
            for (i32 si = 0; si < sub_count; ++si) {
                auto fr = decode_single_frame();
                if (!fr) return fr.error();
                out.frames.push_back(std::move(fr).value());
            }
        } else {
            return Error{"SPR unknown frame group type"};
        }
    }

    if (out.frames.empty()) {
        return Error{"SPR contained no decodable frames"};
    }
    return out;
}

} // namespace gsr::formats
