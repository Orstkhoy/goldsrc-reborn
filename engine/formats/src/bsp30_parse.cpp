#include "gsr/formats/bsp30.hpp"
#include "bsp30_internal.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <system_error>

namespace gsr::formats::bsp_detail {

// `world_items` is an older way to place an item: `type` says which one. Some maps place the HEV suit like this (#65).
static void name_world_item(ParsedEntity& ent) {
    const auto cls = ent.kv.find("classname");
    const auto type = ent.kv.find("type");
    if (cls == ent.kv.end() || type == ent.kv.end() || cls->second != "world_items") return;
    if (type->second == "42") cls->second = "item_antidote";
    else if (type->second == "43") cls->second = "item_security";
    else if (type->second == "44") cls->second = "item_battery";
    else if (type->second == "45") cls->second = "item_suit";
}

std::vector<ParsedEntity> parse_entity_lump(std::string_view text) {
    std::vector<ParsedEntity> entities;
    std::size_t i = 0;
    const std::size_t n = text.size();

    auto skip_ws = [&]() {
        while (i < n && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n' || text[i] == '\0')) {
            ++i;
        }
    };

    auto read_quoted = [&]() -> std::string {
        skip_ws();
        if (i >= n || text[i] != '"') {
            return {};
        }
        ++i;
        const std::size_t start = i;
        while (i < n && text[i] != '"') {
            ++i;
        }
        std::string out(text.substr(start, i - start));
        if (i < n && text[i] == '"') {
            ++i;
        }
        return out;
    };

    while (i < n) {
        skip_ws();
        if (i >= n || text[i] != '{') {
            ++i;
            continue;
        }
        ++i;
        ParsedEntity ent{};
        while (i < n) {
            skip_ws();
            if (i >= n) break;
            if (text[i] == '}') {
                ++i;
                break;
            }
            if (text[i] != '"') {
                ++i;
                continue;
            }
            std::string key = to_lower_ascii(read_quoted());
            std::string val = read_quoted();
            if (!key.empty()) {
                ent.kv.emplace(std::move(key), std::move(val));
            }
        }
        if (!ent.kv.empty()) {
            name_world_item(ent);
            entities.push_back(std::move(ent));
        }
    }
    return entities;
}

f32 sanitize_f32(f32 v, f32 fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

Vec3 sanitize_vec3(Vec3 v, Vec3 fallback) noexcept {
    return (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) ? v : fallback;
}

bool parse_strict_u32(std::string_view sv, u32& out) noexcept {
    if (sv.empty()) {
        return false;
    }
    u64 val = 0;
    for (char c : sv) {
        if (c < '0' || c > '9') {
            return false;
        }
        val = val * 10u + static_cast<u64>(c - '0');
        if (val > static_cast<u64>(std::numeric_limits<u32>::max())) {
            return false;
        }
    }
    out = static_cast<u32>(val);
    return true;
}

bool parse_c_f32(std::string_view sv, f32& out) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    if (sv.empty()) {
        return false;
    }
    bool negative = false;
    if (sv.front() == '-') {
        negative = true;
        sv.remove_prefix(1);
    } else if (sv.front() == '+') {
        sv.remove_prefix(1);
    }
    if (sv.empty()) {
        return false;
    }
    f64 val = 0.0;
#if defined(__ANDROID__)
    bool any_digit = false;
    std::size_t i = 0;
    while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
        val = val * 10.0 + static_cast<double>(sv[i] - '0');
        any_digit = true;
        ++i;
    }
    if (i < sv.size() && sv[i] == '.') {
        ++i;
        double frac_scale = 0.1;
        while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
            val += static_cast<double>(sv[i] - '0') * frac_scale;
            frac_scale *= 0.1;
            any_digit = true;
            ++i;
        }
    }
    if (!any_digit) {
        return false;
    }
    if (i < sv.size() && (sv[i] == 'e' || sv[i] == 'E')) {
        ++i;
        bool exp_neg = false;
        if (i < sv.size() && (sv[i] == '-' || sv[i] == '+')) {
            exp_neg = (sv[i] == '-');
            ++i;
        }
        int exp_val = 0;
        bool any_exp = false;
        while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
            if (exp_val < 10000) {
                exp_val = exp_val * 10 + (sv[i] - '0');
            }
            any_exp = true;
            ++i;
        }
        if (any_exp) {
            val *= std::pow(10.0, exp_neg ? -exp_val : exp_val);
        }
    }
    if (!std::isfinite(val)) {
        return false;
    }
#else
    const char* begin = sv.data();
    const char* end = sv.data() + sv.size();
    const auto [ptr, ec] = std::from_chars(begin, end, val, std::chars_format::general);
    if (ec != std::errc{} || ptr == begin) {
        return false;
    }
#endif
    const f32 fval = static_cast<f32>(negative ? -val : val);
    if (!std::isfinite(fval)) {
        return false;
    }
    out = fval;
    return true;
}

bool parse_c_i32(std::string_view sv, i32& out) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    if (sv.empty()) {
        return false;
    }
    if (sv.front() == '+') {
        sv.remove_prefix(1);
    }
    if (sv.empty()) {
        return false;
    }
    i32 val = 0;
    const char* begin = sv.data();
    const char* end = sv.data() + sv.size();
    const auto [ptr, ec] = std::from_chars(begin, end, val);
    if (ec != std::errc{} || ptr == begin) {
        return false;
    }
    out = val;
    return true;
}

bool parse_vec3_string(std::string_view s, Vec3& out) noexcept {
    std::size_t pos = 0;
    const std::size_t n = s.size();
    f32 vals[3]{};
    for (int k = 0; k < 3; ++k) {
        while (pos < n && std::isspace(static_cast<unsigned char>(s[pos]))) {
            ++pos;
        }
        if (pos >= n) {
            return false;
        }
        const std::size_t start = pos;
        while (pos < n && !std::isspace(static_cast<unsigned char>(s[pos]))) {
            ++pos;
        }
        if (!parse_c_f32(s.substr(start, pos - start), vals[k])) {
            return false;
        }
    }
    out = {vals[0], vals[1], vals[2]};
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

bool is_invisible_tool_texture(const std::string& lower_name) {
    return lower_name == "aaatrigger" ||
           lower_name == "clip" ||
           lower_name == "origin" ||
           lower_name == "hint" ||
           lower_name == "skip" ||
           lower_name == "null" ||
           lower_name == "bevel" ||
           lower_name == "nodraw";
}

bool is_sky_texture(const std::string& lower_name) {
    return lower_name == "sky";
}

bool is_liquid_texture(const std::string& lower_name) {
    return !lower_name.empty() && (lower_name[0] == '!' || lower_name[0] == '*');
}

u32 hash_face_tile_seed(Vec3 center_goldsrc, std::size_t face_idx) noexcept {
    u32 h = 2166136261u;
    auto mix = [&](u32 v) {
        h ^= v;
        h *= 16777619u;
    };
    mix(static_cast<u32>(static_cast<i32>(std::floor(center_goldsrc.x / 64.0f))));
    mix(static_cast<u32>(static_cast<i32>(std::floor(center_goldsrc.y / 64.0f))));
    mix(static_cast<u32>(static_cast<i32>(std::floor(center_goldsrc.z / 64.0f))));
    mix(static_cast<u32>(face_idx));
    return h;
}

DecodedTexture make_fallback_texture(const std::string& name, u32 width, u32 height) {
    DecodedTexture tex{};
    tex.name = name.empty() ? "missing" : name;
    tex.width = (width > 0 && width <= 512) ? width : 64u;
    tex.height = (height > 0 && height <= 512) ? height : 64u;
    tex.rgba8.resize(static_cast<std::size_t>(tex.width) * tex.height * 4u);

    // Subtle deterministic hash tint per texture name so untextured maps remain legible
    u32 hash = 2166136261u;
    for (char c : tex.name) {
        hash ^= static_cast<u8>(c);
        hash *= 16777619u;
    }
    const u8 base_r = static_cast<u8>(110 + (hash & 0x3Fu));
    const u8 base_g = static_cast<u8>(110 + ((hash >> 8) & 0x3Fu));
    const u8 base_b = static_cast<u8>(110 + ((hash >> 16) & 0x3Fu));

    for (u32 y = 0; y < tex.height; ++y) {
        for (u32 x = 0; x < tex.width; ++x) {
            const bool checker = (((x / 16u) + (y / 16u)) & 1u) != 0;
            const bool edge = (x == 0 || y == 0);
            const f32 shade = edge ? 0.65f : (checker ? 0.92f : 1.04f);
            const std::size_t idx = (static_cast<std::size_t>(y) * tex.width + x) * 4u;
            tex.rgba8[idx + 0] = static_cast<u8>(std::min(255.0f, base_r * shade));
            tex.rgba8[idx + 1] = static_cast<u8>(std::min(255.0f, base_g * shade));
            tex.rgba8[idx + 2] = static_cast<u8>(std::min(255.0f, base_b * shade));
            tex.rgba8[idx + 3] = 255u;
        }
    }
    return tex;
}

} // namespace gsr::formats::bsp_detail

namespace gsr::formats {

using namespace bsp_detail;

Result<BspHeader> parse_bsp30_header(std::span<const u8> bytes) {
    constexpr std::size_t kHeaderSize = sizeof(i32) + kBspLumpCount * sizeof(i32) * 2;
    if (bytes.size() < kHeaderSize) {
        return Error{"BSP buffer is too small to contain a valid GoldSrc header"};
    }

    BspHeader header{};
    header.version = read_le<i32>(bytes.data());
    if (header.version != kBspVersionGoldSrc) {
        return Error{"Unsupported BSP version (expected 30 for GoldSrc)"};
    }

    std::size_t cursor = sizeof(i32);
    for (std::size_t i = 0; i < kBspLumpCount; ++i) {
        const i32 offset = read_le<i32>(bytes.data() + cursor);
        const i32 length = read_le<i32>(bytes.data() + cursor + sizeof(i32));
        cursor += sizeof(i32) * 2;

        if (offset < 0 || length < 0) {
            return Error{"BSP lump entry has negative offset or length"};
        }

        const auto uoffset = static_cast<std::size_t>(offset);
        const auto ulength = static_cast<std::size_t>(length);
        if (uoffset > bytes.size() || ulength > (bytes.size() - uoffset)) {
            return Error{"BSP lump entry exceeds file bounds"};
        }

        header.lumps[i] = BspLumpDirEntry{offset, length};
    }

    return header;
}

Result<BspSummary> inspect_bsp30(std::span<const u8> bytes) {
    auto header_res = parse_bsp30_header(bytes);
    if (!header_res) {
        return header_res.error();
    }

    const BspHeader& h = header_res.value();
    const auto& verts = h.lumps[static_cast<std::size_t>(BspLumpType::Vertices)];
    const auto& faces = h.lumps[static_cast<std::size_t>(BspLumpType::Faces)];
    const auto& models = h.lumps[static_cast<std::size_t>(BspLumpType::Models)];
    const auto& ents = h.lumps[static_cast<std::size_t>(BspLumpType::Entities)];

    BspSummary summary{};
    summary.version = h.version;
    summary.vertex_count = static_cast<u32>(static_cast<std::size_t>(verts.length) / sizeof(BspVertex));
    summary.face_count = static_cast<u32>(static_cast<std::size_t>(faces.length) / kBspFaceDiskSize);
    summary.model_count = static_cast<u32>(static_cast<std::size_t>(models.length) / kBspModelDiskSize);

    if (ents.length > 0) {
        const std::size_t preview_len = std::min<std::size_t>(static_cast<std::size_t>(ents.length), 128);
        const char* start = reinterpret_cast<const char*>(bytes.data() + ents.offset);
        summary.entity_text_preview.assign(start, preview_len);
    }

    return summary;
}


} // namespace gsr::formats
