#include "gsr/formats/wad3.hpp"

#include <cctype>
#include <cstring>
#include <unordered_set>

namespace gsr::formats {

namespace {

constexpr std::size_t kWad3HeaderSize = 12;
constexpr std::size_t kWad3DirEntrySize = 32;
constexpr std::size_t kMiptexHeaderSize = 40; // char[16] + 6 * u32
constexpr std::size_t kMaxWadDecodedTextureBytes = 256ull * 1024ull * 1024ull;

template <typename T>
T read_le(const u8* ptr) noexcept {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

std::string read_fixed_name(const u8* ptr, std::size_t max_len) {
    const char* raw = reinterpret_cast<const char*>(ptr);
    std::size_t len = 0;
    while (len < max_len && raw[len] != '\0') {
        ++len;
    }
    return std::string(raw, len);
}

Result<DecodedTexture> decode_goldsrc_miptex_impl(
    std::span<const u8> miptex_bytes,
    std::string_view name_override
) {
    if (miptex_bytes.size() < kMiptexHeaderSize) {
        return Error{"Miptex buffer too small for header"};
    }

    DecodedTexture tex{};
    tex.name = name_override.empty() ? read_fixed_name(miptex_bytes.data(), 16) : std::string(name_override);
    tex.width = read_le<u32>(miptex_bytes.data() + 16);
    tex.height = read_le<u32>(miptex_bytes.data() + 20);
    const u32 mip0_ofs = read_le<u32>(miptex_bytes.data() + 24);
    const u32 mip3_ofs = read_le<u32>(miptex_bytes.data() + 36);

    if (tex.width == 0 || tex.height == 0 || tex.width > 4096 || tex.height > 4096) {
        return Error{"Invalid miptex dimensions"};
    }
    if (mip0_ofs == 0) {
        return Error{"Miptex has external pixel data (mip0 offset is 0)"};
    }

    const std::size_t pixel_count = static_cast<std::size_t>(tex.width) * static_cast<std::size_t>(tex.height);
    if (mip0_ofs > miptex_bytes.size() || pixel_count > (miptex_bytes.size() - mip0_ofs)) {
        return Error{"Miptex mip0 pixel data exceeds buffer bounds"};
    }

    // Palette immediately follows mip3: u16 color_count (typically 256) + color_count * RGB.
    const std::size_t mip3_w = (tex.width >= 8) ? (tex.width / 8) : 1;
    const std::size_t mip3_h = (tex.height >= 8) ? (tex.height / 8) : 1;
    const std::size_t mip3_sz = mip3_w * mip3_h;
    const std::size_t mip3_ofs_sz = static_cast<std::size_t>(mip3_ofs);

    if (mip3_ofs == 0 ||
        mip3_ofs_sz > miptex_bytes.size() ||
        mip3_sz > (miptex_bytes.size() - mip3_ofs_sz) ||
        (miptex_bytes.size() - mip3_ofs_sz - mip3_sz) < 2u) {
        return Error{"Miptex palette header exceeds buffer bounds"};
    }
    const std::size_t pal_header_ofs = mip3_ofs_sz + mip3_sz;
    const std::size_t pal_rgb_ofs = pal_header_ofs + 2u;
    const u16 raw_colors = read_le<u16>(miptex_bytes.data() + pal_header_ofs);
    if (raw_colors == 0 || raw_colors > 256u) {
        return Error{"Invalid miptex palette color count"};
    }
    const std::size_t pal_colors = static_cast<std::size_t>(raw_colors);
    if ((miptex_bytes.size() - pal_rgb_ofs) < pal_colors * 3u) {
        return Error{"Miptex palette exceeds buffer bounds"};
    }

    const u8* indices = miptex_bytes.data() + mip0_ofs;
    const u8* palette = miptex_bytes.data() + pal_rgb_ofs;

    tex.alpha_masked = (!tex.name.empty() && tex.name[0] == '{');
    tex.rgba8.resize(pixel_count * 4);

    for (std::size_t i = 0; i < pixel_count; ++i) {
        const u8 idx = indices[i];
        if (tex.alpha_masked && idx == 255u) {
            tex.rgba8[i * 4 + 0] = 0u;
            tex.rgba8[i * 4 + 1] = 0u;
            tex.rgba8[i * 4 + 2] = 0u;
            tex.rgba8[i * 4 + 3] = 0u;
        } else {
            const std::size_t safe_idx = (static_cast<std::size_t>(idx) < pal_colors) ? static_cast<std::size_t>(idx) : 0u;
            tex.rgba8[i * 4 + 0] = palette[safe_idx * 3 + 0];
            tex.rgba8[i * 4 + 1] = palette[safe_idx * 3 + 1];
            tex.rgba8[i * 4 + 2] = palette[safe_idx * 3 + 2];
            tex.rgba8[i * 4 + 3] = 255u;
        }
    }

    return tex;
}

} // namespace

std::string to_lower_ascii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (char c : input) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

Result<Wad3Archive> parse_wad3_directory(std::span<const u8> bytes) {
    if (bytes.size() < kWad3HeaderSize) {
        return Error{"WAD3 buffer is too small for header"};
    }

    if (std::memcmp(bytes.data(), kWad3Magic.data(), kWad3Magic.size()) != 0) {
        return Error{"Invalid WAD3 magic signature"};
    }

    const i32 entry_count = read_le<i32>(bytes.data() + 4);
    const i32 dir_offset = read_le<i32>(bytes.data() + 8);
    if (entry_count < 0 || dir_offset < 0) {
        return Error{"WAD3 header contains negative count or offset"};
    }

    const auto ucount = static_cast<std::size_t>(entry_count);
    const auto uoffset = static_cast<std::size_t>(dir_offset);
    if (uoffset > bytes.size() || ucount > ((bytes.size() - uoffset) / kWad3DirEntrySize)) {
        return Error{"WAD3 directory table exceeds buffer size"};
    }

    Wad3Archive archive{};
    archive.entries.reserve(ucount);

    for (std::size_t i = 0; i < ucount; ++i) {
        const u8* ptr = bytes.data() + uoffset + i * kWad3DirEntrySize;
        Wad3Entry entry{};
        entry.file_offset = read_le<u32>(ptr + 0);
        entry.disk_size = read_le<u32>(ptr + 4);
        entry.uncompressed_size = read_le<u32>(ptr + 8);
        entry.type = ptr[12];
        entry.compression = ptr[13];
        entry.name = read_fixed_name(ptr + 16, 16);
        archive.entries.push_back(std::move(entry));
    }

    return archive;
}

Result<DecodedTexture> decode_goldsrc_miptex(std::span<const u8> miptex_bytes) {
    return decode_goldsrc_miptex_impl(miptex_bytes, {});
}

Result<std::vector<DecodedTexture>> decode_wad3_textures(std::span<const u8> wad_bytes) {
    auto dir_res = parse_wad3_directory(wad_bytes);
    if (!dir_res) {
        return dir_res.error();
    }

    std::vector<DecodedTexture> textures;
    textures.reserve(dir_res.value().entries.size());
    std::unordered_set<u32> seen_offsets;
    std::size_t total_decoded_bytes = 0;

    for (const auto& entry : dir_res.value().entries) {
        if (entry.type != kWad3TypeMiptex || entry.compression != 0) {
            continue;
        }
        if (!seen_offsets.insert(entry.file_offset).second) {
            continue;
        }
        const std::size_t ofs = entry.file_offset;
        const std::size_t sz = entry.disk_size;
        if (ofs > wad_bytes.size() || sz > (wad_bytes.size() - ofs)) {
            continue;
        }
        auto tex_res = decode_goldsrc_miptex_impl(wad_bytes.subspan(ofs, sz), entry.name);
        if (tex_res) {
            const std::size_t tex_bytes = tex_res.value().rgba8.size();
            if (tex_bytes > kMaxWadDecodedTextureBytes - total_decoded_bytes) {
                return Error{"WAD3 decoded texture memory exceeds 256 MB limit"};
            }
            total_decoded_bytes += tex_bytes;
            textures.push_back(std::move(tex_res).value());
        }
    }

    return textures;
}

} // namespace gsr::formats
