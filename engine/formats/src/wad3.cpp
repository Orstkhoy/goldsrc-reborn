#include "gsr/formats/wad3.hpp"

#include <cctype>
#include <cstring>
#include <unordered_set>

namespace gsr::formats {

namespace {

constexpr std::size_t kWad3HeaderSize = 12;
constexpr std::size_t kWad3DirEntrySize = 32;
constexpr std::size_t kMiptexHeaderSize = 40; // char[16] + 6 * u32
constexpr std::size_t kQpicHeaderSize = 8;    // u32 width + u32 height
constexpr std::size_t kQfontHeaderSize = 16 + 256 * 4; // 4 * u32 + 256 * charinfo(4B) = 1040B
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
    std::string_view name_override,
    bool index_alpha_decal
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

    tex.alpha_masked = !index_alpha_decal && (!tex.name.empty() && tex.name[0] == '{');
    tex.rgba8.resize(pixel_count * 4);

    if (index_alpha_decal) {
        // GoldSrc decals.wad index-alpha: last palette slot stores decal tint RGB; pixel index is alpha [0..255].
        const std::size_t last = pal_colors - 1u;
        const u8 tint_r = palette[last * 3u + 0u];
        const u8 tint_g = palette[last * 3u + 1u];
        const u8 tint_b = palette[last * 3u + 2u];
        for (std::size_t i = 0; i < pixel_count; ++i) {
            const u8 alpha = indices[i];
            tex.rgba8[i * 4 + 0] = tint_r;
            tex.rgba8[i * 4 + 1] = tint_g;
            tex.rgba8[i * 4 + 2] = tint_b;
            tex.rgba8[i * 4 + 3] = alpha;
        }
        return tex;
    }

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

Result<DecodedTexture> decode_goldsrc_miptex(std::span<const u8> miptex_bytes, bool index_alpha_decal) {
    return decode_goldsrc_miptex_impl(miptex_bytes, {}, index_alpha_decal);
}

Result<DecodedTexture> decode_goldsrc_qpic(std::span<const u8> qpic_bytes, std::string_view name) {
    if (qpic_bytes.size() < kQpicHeaderSize + 2u) {
        return Error{"QPIC buffer too small for header"};
    }
    const u32 w = read_le<u32>(qpic_bytes.data() + 0);
    const u32 h = read_le<u32>(qpic_bytes.data() + 4);
    if (w == 0 || h == 0 || w > 4096 || h > 4096) {
        return Error{"Invalid QPIC dimensions"};
    }
    const std::size_t px_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    if (px_count > qpic_bytes.size() - kQpicHeaderSize ||
        (qpic_bytes.size() - kQpicHeaderSize - px_count) < 2u) {
        return Error{"QPIC pixel buffer truncated"};
    }
    const std::size_t pal_hdr_ofs = kQpicHeaderSize + px_count;
    const u16 pal_colors = read_le<u16>(qpic_bytes.data() + pal_hdr_ofs);
    if (pal_colors == 0 || pal_colors > 256u) {
        return Error{"Invalid QPIC palette color count"};
    }
    const std::size_t pal_rgb_ofs = pal_hdr_ofs + 2u;
    if ((qpic_bytes.size() - pal_rgb_ofs) < static_cast<std::size_t>(pal_colors) * 3u) {
        return Error{"QPIC palette truncated"};
    }

    DecodedTexture tex{};
    tex.name = std::string(name);
    tex.width = w;
    tex.height = h;
    tex.alpha_masked = true; // GoldSrc QPIC treats index 255 as transparent
    tex.rgba8.resize(px_count * 4u);

    const u8* indices = qpic_bytes.data() + kQpicHeaderSize;
    const u8* palette = qpic_bytes.data() + pal_rgb_ofs;
    for (std::size_t i = 0; i < px_count; ++i) {
        const u8 idx = indices[i];
        if (idx == 255u) {
            tex.rgba8[i * 4 + 0] = 0u;
            tex.rgba8[i * 4 + 1] = 0u;
            tex.rgba8[i * 4 + 2] = 0u;
            tex.rgba8[i * 4 + 3] = 0u;
        } else {
            const std::size_t safe_idx = (idx < pal_colors) ? static_cast<std::size_t>(idx) : 0u;
            tex.rgba8[i * 4 + 0] = palette[safe_idx * 3 + 0];
            tex.rgba8[i * 4 + 1] = palette[safe_idx * 3 + 1];
            tex.rgba8[i * 4 + 2] = palette[safe_idx * 3 + 2];
            tex.rgba8[i * 4 + 3] = 255u;
        }
    }
    return tex;
}

Result<DecodedWad3Font> decode_goldsrc_qfont(std::span<const u8> qfont_bytes, std::string_view name) {
    if (qfont_bytes.size() < kQfontHeaderSize + 2u) {
        return Error{"QFONT buffer too small for header"};
    }
    const u32 raw_w = read_le<u32>(qfont_bytes.data() + 0);
    const u32 h     = read_le<u32>(qfont_bytes.data() + 4);
    // GoldSrc qfont_t always stores a 256-pixel-wide bitmap row stride even when header.width == 128 or 256;
    // deduce 256 vs header.width from actual buffer size safely.
    u32 w = raw_w;
    if (h == 0 || h > 4096 || (w == 0 && qfont_bytes.size() < kQfontHeaderSize + 256u * h + 2u)) {
        return Error{"Invalid QFONT dimensions"};
    }
    if (w == 0 || (static_cast<std::size_t>(w) * h + kQfontHeaderSize + 2u > qfont_bytes.size())) {
        return Error{"QFONT dimensions exceed buffer"};
    }
    // Check if buffer holds 256-wide stride when raw_w != 256
    if (w != 256u && (kQfontHeaderSize + 256ull * h + 2u + 768u) <= qfont_bytes.size()) {
        const u16 test_pal = read_le<u16>(qfont_bytes.data() + kQfontHeaderSize + 256ull * h);
        if (test_pal == 256u) {
            w = 256u;
        }
    }
    if (w > 4096) {
        return Error{"Invalid QFONT width"};
    }

    DecodedWad3Font out{};
    out.row_count = read_le<u32>(qfont_bytes.data() + 8);
    out.row_height = read_le<u32>(qfont_bytes.data() + 12);
    for (std::size_t g = 0; g < 256u; ++g) {
        const u8* gp = qfont_bytes.data() + 16u + g * 4u;
        out.glyphs[g].start_offset = read_le<u16>(gp + 0);
        out.glyphs[g].char_width = read_le<u16>(gp + 2);
    }

    const std::size_t px_count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    if (px_count > qfont_bytes.size() - kQfontHeaderSize ||
        (qfont_bytes.size() - kQfontHeaderSize - px_count) < 2u) {
        return Error{"QFONT pixel data truncated"};
    }
    const std::size_t pal_hdr_ofs = kQfontHeaderSize + px_count;
    const u16 pal_colors = read_le<u16>(qfont_bytes.data() + pal_hdr_ofs);
    if (pal_colors == 0 || pal_colors > 256u) {
        return Error{"Invalid QFONT palette color count"};
    }
    const std::size_t pal_rgb_ofs = pal_hdr_ofs + 2u;
    if ((qfont_bytes.size() - pal_rgb_ofs) < static_cast<std::size_t>(pal_colors) * 3u) {
        return Error{"QFONT palette truncated"};
    }

    out.atlas.name = std::string(name);
    out.atlas.width = w;
    out.atlas.height = h;
    out.atlas.alpha_masked = true; // GoldSrc qfont_t uses index 0 (or 255) background transparency
    out.atlas.rgba8.resize(px_count * 4u);

    const u8* indices = qfont_bytes.data() + kQfontHeaderSize;
    const u8* palette = qfont_bytes.data() + pal_rgb_ofs;
    for (std::size_t i = 0; i < px_count; ++i) {
        const u8 idx = indices[i];
        if (idx == 0u || idx == 255u) {
            out.atlas.rgba8[i * 4 + 0] = 0u;
            out.atlas.rgba8[i * 4 + 1] = 0u;
            out.atlas.rgba8[i * 4 + 2] = 0u;
            out.atlas.rgba8[i * 4 + 3] = 0u;
        } else {
            const std::size_t safe_idx = (idx < pal_colors) ? static_cast<std::size_t>(idx) : 0u;
            out.atlas.rgba8[i * 4 + 0] = palette[safe_idx * 3 + 0];
            out.atlas.rgba8[i * 4 + 1] = palette[safe_idx * 3 + 1];
            out.atlas.rgba8[i * 4 + 2] = palette[safe_idx * 3 + 2];
            out.atlas.rgba8[i * 4 + 3] = 255u;
        }
    }
    return out;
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
        if ((entry.type != kWad3TypeMiptex && entry.type != kWad3TypeQpic) || entry.compression != 0) {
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
        auto tex_res = (entry.type == kWad3TypeQpic)
            ? decode_goldsrc_qpic(wad_bytes.subspan(ofs, sz), entry.name)
            : decode_goldsrc_miptex_impl(wad_bytes.subspan(ofs, sz), entry.name, false);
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

Result<std::vector<DecodedTexture>> decode_wad3_decal_textures(std::span<const u8> wad_bytes) {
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
        auto tex_res = decode_goldsrc_miptex_impl(wad_bytes.subspan(ofs, sz), entry.name, true);
        if (tex_res) {
            const std::size_t tex_bytes = tex_res.value().rgba8.size();
            if (tex_bytes > kMaxWadDecodedTextureBytes - total_decoded_bytes) {
                return Error{"WAD3 decoded decal memory exceeds 256 MB limit"};
            }
            total_decoded_bytes += tex_bytes;
            textures.push_back(std::move(tex_res).value());
        }
    }

    return textures;
}

Result<std::vector<DecodedWad3Font>> decode_wad3_fonts(std::span<const u8> wad_bytes) {
    auto dir_res = parse_wad3_directory(wad_bytes);
    if (!dir_res) {
        return dir_res.error();
    }

    std::vector<DecodedWad3Font> fonts;
    std::unordered_set<u32> seen_offsets;
    std::size_t total_decoded_bytes = 0;

    for (const auto& entry : dir_res.value().entries) {
        if (entry.type != kWad3TypeFont || entry.compression != 0) {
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
        auto font_res = decode_goldsrc_qfont(wad_bytes.subspan(ofs, sz), entry.name);
        if (font_res) {
            const std::size_t tex_bytes = font_res.value().atlas.rgba8.size();
            if (tex_bytes > kMaxWadDecodedTextureBytes - total_decoded_bytes) {
                return Error{"WAD3 decoded font memory exceeds 256 MB limit"};
            }
            total_decoded_bytes += tex_bytes;
            fonts.push_back(std::move(font_res).value());
        }
    }
    return fonts;
}

} // namespace gsr::formats
