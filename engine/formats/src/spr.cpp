#include "gsr/formats/spr.hpp"

#include <cmath>
#include <cstring>

namespace gsr::formats {

namespace {

constexpr std::size_t kSprHeaderSize = 40;
constexpr std::size_t kSprFrameHeaderSize = 16;
constexpr i32 kSprMaxDimension = 4096;
constexpr i32 kSprMaxFrames = 4096;

template <typename T>
T read_le(const u8* ptr) noexcept {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

Result<SprFrame> decode_spr_frame(
    std::span<const u8> bytes,
    std::size_t& cursor,
    const u8* palette,
    u16 num_colors,
    SprTexFormat tex_format,
    f32 interval
) {
    if (cursor > bytes.size() || kSprFrameHeaderSize > bytes.size() - cursor) {
        return Error{"SPR frame header truncated"};
    }

    const u8* fh = bytes.data() + cursor;
    const i32 origin_x = read_le<i32>(fh + 0);
    const i32 origin_y = read_le<i32>(fh + 4);
    const i32 width    = read_le<i32>(fh + 8);
    const i32 height   = read_le<i32>(fh + 12);
    cursor += kSprFrameHeaderSize;

    if (width <= 0 || height <= 0 || width > kSprMaxDimension || height > kSprMaxDimension) {
        return Error{"Invalid SPR frame dimensions"};
    }

    const std::size_t pixel_count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (pixel_count > bytes.size() - cursor) {
        return Error{"SPR frame pixel payload truncated"};
    }

    const u8* indices = bytes.data() + cursor;
    cursor += pixel_count;

    SprFrame frame{};
    frame.origin_x = origin_x;
    frame.origin_y = origin_y;
    frame.width = static_cast<u32>(width);
    frame.height = static_cast<u32>(height);
    frame.interval = (std::isfinite(interval) && interval > 0.0f) ? interval : 0.1f;
    frame.rgba8.resize(pixel_count * 4u);

    const std::size_t last_color_ofs = static_cast<std::size_t>(num_colors - 1u) * 3u;
    const u8 idx_alpha_r = palette[last_color_ofs + 0];
    const u8 idx_alpha_g = palette[last_color_ofs + 1];
    const u8 idx_alpha_b = palette[last_color_ofs + 2];

    for (std::size_t i = 0; i < pixel_count; ++i) {
        const u8 idx = indices[i];
        const std::size_t dst = i * 4u;

        switch (tex_format) {
            case SprTexFormat::Normal:
            case SprTexFormat::Additive: {
                const std::size_t ci = (idx < num_colors)
                                           ? static_cast<std::size_t>(idx)
                                           : static_cast<std::size_t>(num_colors - 1u);
                frame.rgba8[dst + 0] = palette[ci * 3u + 0];
                frame.rgba8[dst + 1] = palette[ci * 3u + 1];
                frame.rgba8[dst + 2] = palette[ci * 3u + 2];
                frame.rgba8[dst + 3] = 255u;
                break;
            }
            case SprTexFormat::IndexAlpha: {
                frame.rgba8[dst + 0] = idx_alpha_r;
                frame.rgba8[dst + 1] = idx_alpha_g;
                frame.rgba8[dst + 2] = idx_alpha_b;
                frame.rgba8[dst + 3] = idx;
                break;
            }
            case SprTexFormat::AlphaTest: {
                if (idx == 255u) {
                    frame.rgba8[dst + 0] = 0u;
                    frame.rgba8[dst + 1] = 0u;
                    frame.rgba8[dst + 2] = 0u;
                    frame.rgba8[dst + 3] = 0u;
                } else {
                    const std::size_t ci = (idx < num_colors)
                                               ? static_cast<std::size_t>(idx)
                                               : static_cast<std::size_t>(num_colors - 1u);
                    frame.rgba8[dst + 0] = palette[ci * 3u + 0];
                    frame.rgba8[dst + 1] = palette[ci * 3u + 1];
                    frame.rgba8[dst + 2] = palette[ci * 3u + 2];
                    frame.rgba8[dst + 3] = 255u;
                }
                break;
            }
        }
    }

    return frame;
}

} // namespace

Result<SprModel> parse_spr2(std::span<const u8> bytes) {
    if (bytes.size() < kSprHeaderSize) {
        return Error{"SPR buffer too small for dsprite_t header"};
    }

    const u32 magic           = read_le<u32>(bytes.data() + 0);
    const i32 version         = read_le<i32>(bytes.data() + 4);
    const i32 orientation_raw = read_le<i32>(bytes.data() + 8);
    const i32 tex_format_raw  = read_le<i32>(bytes.data() + 12);
    const f32 bounding_radius = read_le<f32>(bytes.data() + 16);
    const i32 max_width       = read_le<i32>(bytes.data() + 20);
    const i32 max_height      = read_le<i32>(bytes.data() + 24);
    const i32 num_frames      = read_le<i32>(bytes.data() + 28);
    // Offset 32: f32 beam_length, Offset 36: i32 sync_type

    if (magic != kSprMagicIdsp) {
        return Error{"Invalid SPR magic signature (expected IDSP)"};
    }
    if (version != kSprVersionGoldSrc) {
        return Error{"Unsupported SPR version (expected GoldSrc version 2)"};
    }
    if (orientation_raw < 0 || orientation_raw > 4) {
        return Error{"Invalid SPR orientation value"};
    }
    if (tex_format_raw < 0 || tex_format_raw > 3) {
        return Error{"Invalid SPR texture format value"};
    }
    if (max_width <= 0 || max_height <= 0 || max_width > kSprMaxDimension || max_height > kSprMaxDimension) {
        return Error{"Invalid SPR header dimensions"};
    }
    if (num_frames < 1 || num_frames > kSprMaxFrames) {
        return Error{"Invalid SPR frame count"};
    }

    std::size_t cursor = kSprHeaderSize;
    if (sizeof(u16) > bytes.size() - cursor) {
        return Error{"SPR buffer truncated before palette count"};
    }
    const u16 num_colors = read_le<u16>(bytes.data() + cursor);
    cursor += sizeof(u16);

    if (num_colors == 0 || num_colors > 256) {
        return Error{"Invalid SPR palette color count"};
    }

    const std::size_t palette_bytes = static_cast<std::size_t>(num_colors) * 3u;
    if (palette_bytes > bytes.size() - cursor) {
        return Error{"SPR palette payload truncated"};
    }
    const u8* palette = bytes.data() + cursor;
    cursor += palette_bytes;

    SprModel model{};
    model.orientation = static_cast<SprOrientation>(orientation_raw);
    model.tex_format = static_cast<SprTexFormat>(tex_format_raw);
    model.bounding_radius = std::isfinite(bounding_radius) ? bounding_radius : 0.0f;
    model.max_width = static_cast<u32>(max_width);
    model.max_height = static_cast<u32>(max_height);
    model.frames.reserve(static_cast<std::size_t>(num_frames));

    for (i32 f = 0; f < num_frames; ++f) {
        if (sizeof(i32) > bytes.size() - cursor) {
            return Error{"SPR frame entry truncated before group type"};
        }
        const i32 group_type = read_le<i32>(bytes.data() + cursor);
        cursor += sizeof(i32);

        if (group_type == 0) {
            // SPR_SINGLE
            if (model.frames.size() >= static_cast<std::size_t>(kSprMaxFrames)) {
                return Error{"SPR total frame count exceeds limit"};
            }
            auto frame_res = decode_spr_frame(bytes, cursor, palette, num_colors, model.tex_format, 0.1f);
            if (!frame_res) {
                return frame_res.error();
            }
            model.frames.push_back(std::move(frame_res).value());
        } else if (group_type == 1) {
            // SPR_GROUP: i32 sub_count + f32[sub_count] intervals + dspriteframe_t[sub_count]
            if (sizeof(i32) > bytes.size() - cursor) {
                return Error{"SPR group truncated before subframe count"};
            }
            const i32 sub_count = read_le<i32>(bytes.data() + cursor);
            cursor += sizeof(i32);

            if (sub_count < 1 || sub_count > kSprMaxFrames) {
                return Error{"Invalid SPR group subframe count"};
            }
            if (static_cast<std::size_t>(sub_count) > static_cast<std::size_t>(kSprMaxFrames) - model.frames.size()) {
                return Error{"SPR total frame count exceeds limit"};
            }
            const std::size_t intervals_bytes = static_cast<std::size_t>(sub_count) * sizeof(f32);
            if (intervals_bytes > bytes.size() - cursor) {
                return Error{"SPR group intervals truncated"};
            }

            std::vector<f32> intervals(static_cast<std::size_t>(sub_count));
            for (i32 s = 0; s < sub_count; ++s) {
                intervals[static_cast<std::size_t>(s)] =
                    read_le<f32>(bytes.data() + cursor + static_cast<std::size_t>(s) * sizeof(f32));
            }
            cursor += intervals_bytes;

            for (i32 s = 0; s < sub_count; ++s) {
                auto frame_res = decode_spr_frame(
                    bytes,
                    cursor,
                    palette,
                    num_colors,
                    model.tex_format,
                    intervals[static_cast<std::size_t>(s)]
                );
                if (!frame_res) {
                    return frame_res.error();
                }
                model.frames.push_back(std::move(frame_res).value());
            }
        } else {
            return Error{"Unsupported SPR frame group type"};
        }
    }

    return model;
}

u32 select_spr_frame(const SprModel& spr, f32 time_seconds, f32 framerate) noexcept {
    const std::size_t count = spr.frames.size();
    if (count <= 1u) {
        return 0u;
    }

    const f32 safe_time = std::isfinite(time_seconds) ? time_seconds : 0.0f;

    if (std::isfinite(framerate) && framerate > 0.0f) {
        const f32 product = safe_time * framerate;
        if (!std::isfinite(product)) {
            return 0u;
        }
        const f64 scaled = std::floor(static_cast<f64>(product));
        const f64 nf = static_cast<f64>(count);
        f64 rem = std::fmod(scaled, nf);
        if (rem < 0.0) {
            rem += nf;
        }
        auto idx = static_cast<u32>(rem);
        if (idx >= static_cast<u32>(count)) {
            idx = 0u;
        }
        return idx;
    }

    f64 total_duration = 0.0;
    for (const auto& frame : spr.frames) {
        const f64 iv = (std::isfinite(frame.interval) && frame.interval > 0.0f)
                           ? static_cast<f64>(frame.interval)
                           : 0.1;
        total_duration += iv;
    }
    if (total_duration <= 0.0) {
        return 0u;
    }

    f64 t = std::fmod(static_cast<f64>(safe_time), total_duration);
    if (t < 0.0) {
        t += total_duration;
    }

    f64 accum = 0.0;
    for (u32 i = 0; i < static_cast<u32>(count); ++i) {
        const f64 iv = (std::isfinite(spr.frames[i].interval) && spr.frames[i].interval > 0.0f)
                           ? static_cast<f64>(spr.frames[i].interval)
                           : 0.1;
        accum += iv;
        if (t < accum) {
            return i;
        }
    }

    return static_cast<u32>(count - 1u);
}

} // namespace gsr::formats
