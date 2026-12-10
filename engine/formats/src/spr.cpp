#include "gsr/formats/spr.hpp"

#include <cstring>

namespace gsr::formats {

namespace {

constexpr std::size_t kSprHeaderSize = 40;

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
    out.tex_format  = static_cast<SprTexFormat>(read_le<i32>(bytes.data() + 12));
    out.max_width   = static_cast<u32>(read_le<i32>(bytes.data() + 20));
    out.max_height  = static_cast<u32>(read_le<i32>(bytes.data() + 24));
    const i32 num_frames = read_le<i32>(bytes.data() + 28);
    if (num_frames <= 0 || num_frames > 1024) {
        return Error{"SPR frame count out of valid range"};
    }

    std::size_t cursor = kSprHeaderSize;
    const u16 pal_count = read_le<u16>(bytes.data() + cursor);
    cursor += 2;
    const std::size_t pal_bytes = static_cast<std::size_t>(pal_count) * 3u;
    if (pal_count == 0 || pal_bytes > bytes.size() - cursor) {
        return Error{"SPR palette truncated"};
    }
    const u8* palette = bytes.data() + cursor;
    cursor += pal_bytes;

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

        f.width = static_cast<u32>(w);
        f.height = static_cast<u32>(h);
        f.rgba8.resize(px_count * 4u);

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
            } else {
                const u8 r = palette[p_idx * 3 + 0];
                const u8 g = palette[p_idx * 3 + 1];
                const u8 b = palette[p_idx * 3 + 2];
                u8 a = 255u;
                if (out.tex_format == SprTexFormat::AlphaTest && idx == 255u) {
                    a = 0u;
                } else if (out.tex_format == SprTexFormat::Additive) {
                    a = (r > g ? (r > b ? r : b) : (g > b ? g : b));
                }
                f.rgba8[i * 4 + 0] = r;
                f.rgba8[i * 4 + 1] = g;
                f.rgba8[i * 4 + 2] = b;
                f.rgba8[i * 4 + 3] = a;
            }
        }
        return f;
    };

    for (i32 fi = 0; fi < num_frames; ++fi) {
        if (4u > bytes.size() - cursor) break;
        const i32 group = read_le<i32>(bytes.data() + cursor);
        cursor += 4;
        if (group == 0) {
            auto fr = decode_single_frame();
            if (!fr) return fr.error();
            out.frames.push_back(std::move(fr).value());
        } else {
            if (4u > bytes.size() - cursor) break;
            const i32 sub_count = read_le<i32>(bytes.data() + cursor);
            cursor += 4;
            const std::size_t intervals_bytes = static_cast<std::size_t>(sub_count > 0 ? sub_count : 0) * 4u;
            if (intervals_bytes > bytes.size() - cursor) break;
            cursor += intervals_bytes;
            for (i32 si = 0; si < sub_count; ++si) {
                auto fr = decode_single_frame();
                if (!fr) return fr.error();
                out.frames.push_back(std::move(fr).value());
            }
        }
    }

    if (out.frames.empty()) {
        return Error{"SPR contained no decodable frames"};
    }
    return out;
}

} // namespace gsr::formats
