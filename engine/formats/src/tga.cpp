#include "gsr/formats/tga.hpp"

#include "gsr/formats/wad3.hpp"

#include <cstring>
#include <string>

namespace gsr::formats {

namespace {

template <typename T>
T read_le(const u8* ptr) noexcept {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

} // namespace

Result<TgaImage> decode_tga(std::span<const u8> bytes) {
    if (bytes.size() < 18) {
        return Error{"TGA buffer too small for header"};
    }

    const u8 id_len = bytes[0];
    const u8 color_map_type = bytes[1];
    const u8 image_type = bytes[2];
    const u16 width = read_le<u16>(bytes.data() + 12);
    const u16 height = read_le<u16>(bytes.data() + 14);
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
    const std::size_t pixel_count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::size_t cursor = 18u + static_cast<std::size_t>(id_len);
    if (cursor > bytes.size()) {
        return Error{"TGA image ID exceeds buffer size"};
    }

    std::vector<u8> raw_rgba(pixel_count * 4u, 255u);

    if (image_type == 2) {
        const std::size_t needed = pixel_count * pixel_bytes;
        if (needed > bytes.size() - cursor) {
            return Error{"TGA pixel payload truncated"};
        }
        for (std::size_t i = 0; i < pixel_count; ++i) {
            const u8* p = bytes.data() + cursor + i * pixel_bytes;
            raw_rgba[i * 4 + 0] = p[2]; // R
            raw_rgba[i * 4 + 1] = p[1]; // G
            raw_rgba[i * 4 + 2] = p[0]; // B
            raw_rgba[i * 4 + 3] = (pixel_bytes == 4) ? p[3] : 255u;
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
                    raw_rgba[out_px * 4 + 0] = r;
                    raw_rgba[out_px * 4 + 1] = g;
                    raw_rgba[out_px * 4 + 2] = b;
                    raw_rgba[out_px * 4 + 3] = a;
                }
            } else {
                const std::size_t needed = count * pixel_bytes;
                if (needed > bytes.size() - cursor) {
                    return Error{"TGA RLE raw packet truncated"};
                }
                for (std::size_t k = 0; k < count && out_px < pixel_count; ++k, ++out_px) {
                    const u8* p = bytes.data() + cursor + k * pixel_bytes;
                    raw_rgba[out_px * 4 + 0] = p[2];
                    raw_rgba[out_px * 4 + 1] = p[1];
                    raw_rgba[out_px * 4 + 2] = p[0];
                    raw_rgba[out_px * 4 + 3] = (pixel_bytes == 4) ? p[3] : 255u;
                }
                cursor += needed;
            }
        }
    }

    // TGA descriptor orientation bits:
    //   bit 4 (0x10): 0 = left-to-right, 1 = right-to-left (horizontal flip)
    //   bit 5 (0x20): 0 = bottom-to-top (vertical flip), 1 = top-to-bottom
    const bool right_origin = (desc & 0x10u) != 0;
    const bool top_origin = (desc & 0x20u) != 0;

    TgaImage out{};
    out.width = width;
    out.height = height;
    if (top_origin && !right_origin) {
        out.rgba8 = std::move(raw_rgba);
    } else {
        out.rgba8.resize(raw_rgba.size());
        const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;
        for (u32 y = 0; y < height; ++y) {
            const u32 src_y = top_origin ? y : (height - 1u - y);
            const u8* src_row = raw_rgba.data() + static_cast<std::size_t>(src_y) * row_bytes;
            u8* dst_row = out.rgba8.data() + static_cast<std::size_t>(y) * row_bytes;
            if (!right_origin) {
                std::memcpy(dst_row, src_row, row_bytes);
            } else {
                for (u32 x = 0; x < width; ++x) {
                    const u32 src_x = width - 1u - x;
                    std::memcpy(
                        dst_row + static_cast<std::size_t>(x) * 4u,
                        src_row + static_cast<std::size_t>(src_x) * 4u,
                        4u
                    );
                }
            }
        }
    }

    return out;
}

Result<SkyboxImages> load_skybox_from_vfs(const core::Vfs& vfs, std::string_view skyname) {
    if (skyname.empty()) {
        return Error{"Skybox name is empty"};
    }

    const std::string lower_sky = to_lower_ascii(skyname);
    SkyboxImages skybox{};

    for (std::size_t i = 0; i < kSkyboxFaceSuffixes.size(); ++i) {
        const std::string suffix(kSkyboxFaceSuffixes[i]);
        const std::string primary_path = "gfx/env/" + std::string(skyname) + suffix + ".tga";
        auto file_res = vfs.read_file(primary_path);
        if (!file_res) {
            const std::string lower_path = "gfx/env/" + lower_sky + suffix + ".tga";
            if (lower_path != primary_path) {
                file_res = vfs.read_file(lower_path);
            }
        }
        if (!file_res) {
            return Error{"Missing skybox face: " + primary_path};
        }

        auto decoded = decode_tga(file_res.value());
        if (!decoded) {
            return Error{"Invalid skybox TGA '" + primary_path + "': " + decoded.error().message};
        }
        skybox.faces[i] = std::move(decoded).value();
    }

    return skybox;
}

} // namespace gsr::formats
