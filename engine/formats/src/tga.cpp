#include "gsr/formats/tga.hpp"

#include <algorithm>
#include <utility>
#include <cstring>

namespace gsr::formats {

namespace {
constexpr std::size_t kMaxTgaDecodedBytes = 128ull * 1024ull * 1024ull;

u16 read_u16_le(const u8* p) noexcept {
    return static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8);
}
} // namespace

Result<TgaImage> decode_tga(std::span<const u8> bytes) {
    if (bytes.size() < 18) {
        return Error{"TGA buffer too small for header"};
    }

    const u8 id_len = bytes[0];
    const u8 color_map_type = bytes[1];
    const u8 image_type = bytes[2];
    const u16 width = read_u16_le(bytes.data() + 12);
    const u16 height = read_u16_le(bytes.data() + 14);
    const u8 bpp = bytes[16];
    const u8 desc = bytes[17];

    if (color_map_type != 0) {
        return Error{"Color-mapped TGA images are not supported"};
    }
    if (image_type != 2 && image_type != 10) {
        return Error{"Unsupported TGA image type (expected uncompressed or RLE TrueColor)"};
    }
    if (bpp != 24 && bpp != 32) {
        return Error{"Unsupported TGA bit depth (expected 24 or 32 bpp)"};
    }
    if (width == 0 || height == 0 || width > 4096 || height > 4096) {
        return Error{"Invalid TGA dimensions"};
    }

    const std::size_t pixel_bytes = static_cast<std::size_t>(bpp / 8);
    const std::size_t pixel_count = static_cast<std::size_t>(width) * height;
    const std::size_t rgba_bytes = pixel_count * 4u;
    if (rgba_bytes > kMaxTgaDecodedBytes) {
        return Error{"TGA decoded image exceeds 128 MB limit"};
    }

    std::size_t cursor = 18u + id_len;
    if (cursor > bytes.size()) {
        return Error{"TGA image ID exceeds buffer size"};
    }

    TgaImage out{};
    out.width = width;
    out.height = height;
    out.rgba8.resize(rgba_bytes, 255u);

    if (image_type == 2) {
        const std::size_t needed = pixel_count * pixel_bytes;
        if (needed > bytes.size() - cursor) {
            return Error{"TGA pixel payload truncated"};
        }
        for (std::size_t i = 0; i < pixel_count; ++i) {
            const u8* p = bytes.data() + cursor + i * pixel_bytes;
            out.rgba8[i * 4 + 0] = p[2]; // R
            out.rgba8[i * 4 + 1] = p[1]; // G
            out.rgba8[i * 4 + 2] = p[0]; // B
            out.rgba8[i * 4 + 3] = (pixel_bytes == 4) ? p[3] : 255u;
        }
    } else {
        // RLE-compressed TrueColor TGA
        std::size_t out_px = 0;
        while (out_px < pixel_count) {
            if (cursor >= bytes.size()) {
                return Error{"TGA RLE stream truncated"};
            }
            const u8 packet = bytes[cursor++];
            const std::size_t count = static_cast<std::size_t>((packet & 0x7Fu) + 1u);
            if ((packet & 0x80u) != 0) {
                if (pixel_bytes > bytes.size() - cursor) {
                    return Error{"TGA RLE run packet truncated"};
                }
                const u8 b = bytes[cursor + 0];
                const u8 g = bytes[cursor + 1];
                const u8 r = bytes[cursor + 2];
                const u8 a = (pixel_bytes == 4) ? bytes[cursor + 3] : 255u;
                cursor += pixel_bytes;
                for (std::size_t k = 0; k < count && out_px < pixel_count; ++k, ++out_px) {
                    out.rgba8[out_px * 4 + 0] = r;
                    out.rgba8[out_px * 4 + 1] = g;
                    out.rgba8[out_px * 4 + 2] = b;
                    out.rgba8[out_px * 4 + 3] = a;
                }
            } else {
                const std::size_t needed = count * pixel_bytes;
                if (needed > bytes.size() - cursor) {
                    return Error{"TGA RLE raw packet truncated"};
                }
                for (std::size_t k = 0; k < count && out_px < pixel_count; ++k, ++out_px) {
                    const u8* p = bytes.data() + cursor + k * pixel_bytes;
                    out.rgba8[out_px * 4 + 0] = p[2];
                    out.rgba8[out_px * 4 + 1] = p[1];
                    out.rgba8[out_px * 4 + 2] = p[0];
                    out.rgba8[out_px * 4 + 3] = (pixel_bytes == 4) ? p[3] : 255u;
                }
                cursor += needed;
            }
        }
    }

    // Legacy 32-bpp TGAs with 0 attribute bits often leave alpha bytes as 0;
    // force opaque alpha if all decoded alpha values are 0.
    if (bpp == 32u && (desc & 0x0Fu) == 0u) {
        bool all_zero_alpha = true;
        for (std::size_t i = 0; i < pixel_count; ++i) {
            if (out.rgba8[i * 4u + 3u] != 0u) {
                all_zero_alpha = false;
                break;
            }
        }
        if (all_zero_alpha) {
            for (std::size_t i = 0; i < pixel_count; ++i) {
                out.rgba8[i * 4u + 3u] = 255u;
            }
        }
    }

    // Handle TGA descriptor origin bits in-place to avoid duplicate buffer allocation:
    // bit 5 (0x20): 0 = bottom-to-top, 1 = top-to-bottom
    // bit 4 (0x10): 0 = left-to-right, 1 = right-to-left
    const bool top_origin = (desc & 0x20u) != 0;
    const bool right_origin = (desc & 0x10u) != 0;
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;

    if (!top_origin) {
        for (u32 y = 0; y < height / 2u; ++y) {
            u8* top_row = out.rgba8.data() + static_cast<std::size_t>(y) * row_bytes;
            u8* bot_row = out.rgba8.data() + static_cast<std::size_t>(height - 1u - y) * row_bytes;
            std::swap_ranges(top_row, top_row + row_bytes, bot_row);
        }
    }
    if (right_origin) {
        for (u32 y = 0; y < height; ++y) {
            u8* row = out.rgba8.data() + static_cast<std::size_t>(y) * row_bytes;
            for (u32 x = 0; x < width / 2u; ++x) {
                u8* left_px = row + static_cast<std::size_t>(x) * 4u;
                u8* right_px = row + static_cast<std::size_t>(width - 1u - x) * 4u;
                std::swap_ranges(left_px, left_px + 4u, right_px);
            }
        }
    }

    return out;
}

void arrange_sky_faces(std::array<TgaImage, 6>& faces) {
    // The files expect their left edge at GoldSrc +Y, our cube has it at -X
    const auto turn = [](TgaImage& img, bool clockwise) {
        if (img.rgba8.size() != static_cast<std::size_t>(img.width) * img.height * 4u) return;
        TgaImage out{img.height, img.width, std::vector<u8>(img.rgba8.size())};
        for (u32 y = 0; y < out.height; ++y) {
            for (u32 x = 0; x < out.width; ++x) {
                const u32 from_x = clockwise ? y : img.width - 1u - y;
                const u32 from_y = clockwise ? img.height - 1u - x : x;
                const std::size_t from = (static_cast<std::size_t>(from_y) * img.width + from_x) * 4u;
                std::copy_n(img.rgba8.begin() + static_cast<std::ptrdiff_t>(from), 4,
                            out.rgba8.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * out.width + x) * 4u));
            }
        }
        img = std::move(out);
    };
    turn(faces[2], false);
    turn(faces[3], true);
}

} // namespace gsr::formats
