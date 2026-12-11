#include "gsr/formats/bsp30.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>
#include <unordered_map>

namespace gsr::formats {

namespace {

constexpr std::size_t kBspPlaneDiskSize   = 20;
constexpr std::size_t kBspNodeDiskSize    = 24;
constexpr std::size_t kBspLeafDiskSize    = 28;
constexpr std::size_t kBspTexInfoDiskSize = 40;
constexpr std::size_t kBspFaceDiskSize    = 20;
constexpr std::size_t kBspEdgeDiskSize    = 4;
constexpr std::size_t kBspModelDiskSize   = 64;

template <typename T>
T read_le(const u8* ptr) noexcept {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

// Convert GoldSrc Z-up (x=east, y=north, z=up) to right-handed Vulkan Y-up (x, z, -y).
// Determinant is +1, preserving triangle handedness.
Vec3 goldsrc_to_yup(Vec3 g) noexcept {
    return {g.x, g.z, -g.y};
}

// Inverse conversion from right-handed Vulkan Y-up back to GoldSrc Z-up (x, -z, y).
Vec3 yup_to_goldsrc(Vec3 v) noexcept {
    return {v.x, -v.z, v.y};
}

struct BspPlane {
    Vec3 normal{};
    f32 dist = 0.0f;
    i32 type = 0;
};

struct BspTexInfo {
    f32 s_vec[4]{};
    f32 t_vec[4]{};
    i32 miptex = 0;
    i32 flags = 0;
};

struct BspFace {
    u16 planenum = 0;
    i16 side = 0;
    i32 firstedge = 0;
    i16 numedges = 0;
    i16 texinfo = 0;
    u8 styles[4]{};
    i32 lightofs = -1;
};

struct BspEdge {
    u16 v0 = 0;
    u16 v1 = 0;
};

struct BspModel {
    Vec3 mins{};
    Vec3 maxs{};
    Vec3 origin{};
    i32 headnode0 = 0;
    i32 visleafs = 0;
    i32 firstface = 0;
    i32 numfaces = 0;
};

struct PendingFaceRange {
    u32 bsp_face_index = 0;
    u32 local_first_index = 0;
    u32 index_count = 0;
    bool is_submodel = false;
};

struct ParsedEntity {
    std::unordered_map<std::string, std::string> kv;
};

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
            entities.push_back(std::move(ent));
        }
    }
    return entities;
}

bool parse_vec3_string(const std::string& s, Vec3& out) {
    std::istringstream iss(s);
    return static_cast<bool>(iss >> out.x >> out.y >> out.z);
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
    return lower_name == "sky" || lower_name.rfind("sky", 0) == 0;
}

bool is_liquid_texture(const std::string& lower_name) {
    return !lower_name.empty() && (lower_name[0] == '!' || lower_name[0] == '*');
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

class LightmapAtlasPacker {
public:
    LightmapAtlasPacker(u32 width, u32 height)
        : width_(width), height_(height), rgba_(static_cast<std::size_t>(width) * height * 4u, 255u) {
        // Reserve top-left 4x4 pure white block for unlit / TEX_SPECIAL faces.
        cursor_x_ = 6;
        cursor_y_ = 0;
        shelf_h_ = 6;
    }

    bool allocate_and_write(u32 block_w, u32 block_h, const u8* rgb_src, u32& out_x, u32& out_y) {
        // Add 1px border around each lightmap block to prevent bilinear atlas bleeding.
        const u32 padded_w = block_w + 2;
        const u32 padded_h = block_h + 2;

        if (cursor_x_ + padded_w > width_) {
            cursor_x_ = 0;
            cursor_y_ += shelf_h_;
            shelf_h_ = 0;
        }
        if (cursor_y_ + padded_h > height_) {
            return false;
        }

        const u32 px = cursor_x_;
        const u32 py = cursor_y_;
        cursor_x_ += padded_w;
        shelf_h_ = std::max(shelf_h_, padded_h);

        auto write_pixel = [&](u32 ax, u32 ay, u32 sx, u32 sy) {
            const std::size_t s_idx = (static_cast<std::size_t>(sy) * block_w + sx) * 3u;
            const std::size_t d_idx = (static_cast<std::size_t>(ay) * width_ + ax) * 4u;
            rgba_[d_idx + 0] = rgb_src[s_idx + 0];
            rgba_[d_idx + 1] = rgb_src[s_idx + 1];
            rgba_[d_idx + 2] = rgb_src[s_idx + 2];
            rgba_[d_idx + 3] = 255u;
        };

        for (u32 y = 0; y < padded_h; ++y) {
            const u32 sy = std::clamp<u32>(y > 0 ? y - 1 : 0, 0, block_h - 1);
            for (u32 x = 0; x < padded_w; ++x) {
                const u32 sx = std::clamp<u32>(x > 0 ? x - 1 : 0, 0, block_w - 1);
                write_pixel(px + x, py + y, sx, sy);
            }
        }

        out_x = px + 1;
        out_y = py + 1;
        return true;
    }

    [[nodiscard]] u32 width() const noexcept { return width_; }
    [[nodiscard]] u32 height() const noexcept { return height_; }
    [[nodiscard]] std::vector<u8> take_rgba8() noexcept { return std::move(rgba_); }

private:
    u32 width_ = 0;
    u32 height_ = 0;
    u32 cursor_x_ = 0;
    u32 cursor_y_ = 0;
    u32 shelf_h_ = 0;
    std::vector<u8> rgba_;
};

} // namespace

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

bool has_valid_pvs(const BspPvsData& pvs) noexcept {
    return !pvs.planes.empty() &&
           !pvs.nodes.empty() &&
           pvs.leaves.size() > 1u &&
           !pvs.visibility.empty() &&
           pvs.vis_leafs > 0 &&
           pvs.head_node >= 0 &&
           static_cast<std::size_t>(pvs.head_node) < pvs.nodes.size();
}

i32 find_bsp_leaf(const BspPvsData& pvs, Vec3 pos_yup) noexcept {
    if (pvs.leaves.empty() ||
        !std::isfinite(pos_yup.x) || !std::isfinite(pos_yup.y) || !std::isfinite(pos_yup.z)) {
        return 0;
    }
    if (pvs.head_node < 0) {
        const i32 leaf_idx = -(pvs.head_node + 1);
        return (leaf_idx >= 0 && static_cast<std::size_t>(leaf_idx) < pvs.leaves.size()) ? leaf_idx : 0;
    }
    if (pvs.nodes.empty() || pvs.planes.empty()) {
        return 0;
    }

    const Vec3 p = yup_to_goldsrc(pos_yup);
    i32 node_idx = pvs.head_node;
    int guard = 0;

    while (node_idx >= 0) {
        if (++guard > 4096 || static_cast<std::size_t>(node_idx) >= pvs.nodes.size()) {
            return 0;
        }
        const BspNode& node = pvs.nodes[static_cast<std::size_t>(node_idx)];
        if (node.plane_num >= pvs.planes.size()) {
            return 0;
        }
        const BspVisPlane& pl = pvs.planes[node.plane_num];
        f32 d = 0.0f;
        if (pl.type == 0) {
            d = p.x - pl.dist;
        } else if (pl.type == 1) {
            d = p.y - pl.dist;
        } else if (pl.type == 2) {
            d = p.z - pl.dist;
        } else {
            d = pl.normal.x * p.x + pl.normal.y * p.y + pl.normal.z * p.z - pl.dist;
        }
        if (!std::isfinite(d)) {
            return 0;
        }
        node_idx = (d >= 0.0f) ? static_cast<i32>(node.children[0]) : static_cast<i32>(node.children[1]);
    }

    const i32 leaf_idx = -(node_idx + 1);
    if (leaf_idx < 0 || static_cast<std::size_t>(leaf_idx) >= pvs.leaves.size()) {
        return 0;
    }
    return leaf_idx;
}

void decompress_pvs_row(const BspPvsData& pvs, i32 leaf_index, std::vector<u8>& out_bitset) {
    const std::size_t max_leaves = (pvs.leaves.size() > 1u) ? (pvs.leaves.size() - 1u) : 0u;
    std::size_t vis_leaf_count = max_leaves;
    if (pvs.vis_leafs > 0) {
        vis_leaf_count = std::min<std::size_t>(static_cast<std::size_t>(pvs.vis_leafs), max_leaves);
    }
    vis_leaf_count = std::min<std::size_t>(vis_leaf_count, 65536u);

    const std::size_t row_bytes = (vis_leaf_count + 7u) / 8u;
    if (row_bytes == 0u) {
        out_bitset.clear();
        return;
    }

    if (leaf_index <= 0 ||
        static_cast<std::size_t>(leaf_index) >= pvs.leaves.size() ||
        pvs.visibility.empty()) {
        out_bitset.assign(row_bytes, 0xFFu);
        return;
    }

    const i32 vis_ofs = pvs.leaves[static_cast<std::size_t>(leaf_index)].vis_offset;
    if (vis_ofs < 0 || static_cast<std::size_t>(vis_ofs) >= pvs.visibility.size()) {
        out_bitset.assign(row_bytes, 0xFFu);
        return;
    }

    out_bitset.assign(row_bytes, 0u);
    std::size_t in_pos = static_cast<std::size_t>(vis_ofs);
    std::size_t out_pos = 0;

    while (out_pos < row_bytes && in_pos < pvs.visibility.size()) {
        const u8 c = pvs.visibility[in_pos++];
        if (c != 0u) {
            out_bitset[out_pos++] = c;
        } else {
            if (in_pos >= pvs.visibility.size()) {
                break;
            }
            const u8 zero_run = pvs.visibility[in_pos++];
            if (zero_run == 0u) {
                break;
            }
            out_pos += std::min<std::size_t>(static_cast<std::size_t>(zero_run), row_bytes - out_pos);
        }
    }
}

bool is_leaf_visible(std::span<const u8> pvs_bitset, i32 leaf_index) noexcept {
    if (leaf_index <= 0) {
        return false;
    }
    const std::size_t bit_idx = static_cast<std::size_t>(leaf_index - 1);
    const std::size_t byte_idx = bit_idx >> 3u;
    if (byte_idx >= pvs_bitset.size()) {
        return false;
    }
    return (pvs_bitset[byte_idx] & static_cast<u8>(1u << (bit_idx & 7u))) != 0u;
}

Result<BspWorldMesh> build_bsp30_world(
    std::span<const u8> bsp_bytes,
    const std::unordered_map<std::string, DecodedTexture>& external_textures
) {
    auto header_res = parse_bsp30_header(bsp_bytes);
    if (!header_res) {
        return header_res.error();
    }
    const BspHeader& header = header_res.value();

    auto lump_span = [&](BspLumpType type) -> std::span<const u8> {
        const auto& l = header.lumps[static_cast<std::size_t>(type)];
        return bsp_bytes.subspan(static_cast<std::size_t>(l.offset), static_cast<std::size_t>(l.length));
    };

    // 1. Parse Entities (spawn point, WAD hints, submodel origins)
    const auto ent_bytes = lump_span(BspLumpType::Entities);
    const std::string_view ent_text(reinterpret_cast<const char*>(ent_bytes.data()), ent_bytes.size());
    const auto entities = parse_entity_lump(ent_text);

    BspWorldMesh world{};
    bool found_spawn = false;
    std::unordered_map<u32, Vec3> submodel_origins;
    std::unordered_map<u32, bool> submodel_hidden;

    for (const auto& ent : entities) {
        const auto cls_it = ent.kv.find("classname");
        if (cls_it == ent.kv.end()) continue;
        const std::string cls = to_lower_ascii(cls_it->second);

        if (cls == "worldspawn") {
            if (const auto sky_it = ent.kv.find("skyname"); sky_it != ent.kv.end()) {
                world.skyname = sky_it->second;
            }
            if (const auto wad_it = ent.kv.find("wad"); wad_it != ent.kv.end()) {
                std::string cur;
                for (char c : wad_it->second) {
                    if (c == ';') {
                        if (!cur.empty()) {
                            world.referenced_wads.push_back(cur);
                            cur.clear();
                        }
                    } else {
                        cur.push_back(c);
                    }
                }
                if (!cur.empty()) {
                    world.referenced_wads.push_back(cur);
                }
            }
        }

        if (!found_spawn && (cls == "info_player_start" ||
                             cls == "info_player_deathmatch" ||
                             cls == "info_player_counterterrorist" ||
                             cls == "info_player_terrorist")) {
            if (const auto org_it = ent.kv.find("origin"); org_it != ent.kv.end()) {
                Vec3 g_org{};
                if (parse_vec3_string(org_it->second, g_org)) {
                    world.spawn_position = goldsrc_to_yup({g_org.x, g_org.y, g_org.z + 36.0f});
                    found_spawn = true;
                    if (const auto ang_it = ent.kv.find("angle"); ang_it != ent.kv.end()) {
                        try {
                            const f32 deg = std::stof(ang_it->second);
                            world.spawn_yaw_radians = (deg - 90.0f) * math::kPi / 180.0f;
                        } catch (...) {
                        }
                    }
                }
            }
        }

        if (const auto mod_it = ent.kv.find("model"); mod_it != ent.kv.end() && !mod_it->second.empty()) {
            if (mod_it->second[0] == '*') {
                try {
                    const u32 mod_idx = static_cast<u32>(std::stoul(mod_it->second.substr(1)));
                    if (cls.rfind("trigger_", 0) == 0 || cls == "func_clip" || cls == "func_monsterclip") {
                        submodel_hidden[mod_idx] = true;
                    }
                    if (const auto org_it = ent.kv.find("origin"); org_it != ent.kv.end()) {
                        Vec3 g_org{};
                        if (parse_vec3_string(org_it->second, g_org)) {
                            submodel_origins[mod_idx] = g_org;
                        }
                    }
                } catch (...) {
                }
            } else {
                const std::string lower_mod = to_lower_ascii(mod_it->second);
                const bool is_mdl = lower_mod.size() > 4 && lower_mod.substr(lower_mod.size() - 4) == ".mdl";
                const bool is_spr_ext = lower_mod.size() > 4 && lower_mod.substr(lower_mod.size() - 4) == ".spr";
                const bool is_spr_cls = (cls == "env_glow" || cls == "env_sprite" || cls == "cycler_sprite");

                if (is_mdl) {
                    if (const auto org_it = ent.kv.find("origin"); org_it != ent.kv.end()) {
                        Vec3 g_org{};
                        if (parse_vec3_string(org_it->second, g_org)) {
                            BspStudioProp prop{};
                            prop.model_path = mod_it->second;
                            prop.origin_yup = goldsrc_to_yup(g_org);

                            if (const auto ang_it = ent.kv.find("angle"); ang_it != ent.kv.end()) {
                                try {
                                    const f32 yaw_deg = std::stof(ang_it->second);
                                    if (std::isfinite(yaw_deg)) {
                                        prop.yaw_radians = yaw_deg * math::kPi / 180.0f;
                                        prop.angles.y = yaw_deg;
                                    }
                                } catch (...) {
                                }
                            }
                            if (const auto angs_it = ent.kv.find("angles"); angs_it != ent.kv.end()) {
                                Vec3 ang{};
                                if (parse_vec3_string(angs_it->second, ang)) {
                                    prop.angles = ang;
                                    prop.yaw_radians = ang.y * math::kPi / 180.0f;
                                }
                            }
                            if (const auto seq_it = ent.kv.find("sequence"); seq_it != ent.kv.end()) {
                                try {
                                    prop.sequence = std::max<i32>(0, std::stoi(seq_it->second));
                                } catch (...) {
                                }
                            }
                            if (const auto fr_it = ent.kv.find("framerate"); fr_it != ent.kv.end()) {
                                try {
                                    const f32 fr = std::stof(fr_it->second);
                                    if (std::isfinite(fr) && fr >= 0.0f) {
                                        prop.framerate = fr;
                                    }
                                } catch (...) {
                                }
                            }

                            world.studio_props.push_back(std::move(prop));
                        }
                    }
                } else if (is_spr_cls || is_spr_ext) {
                    if (const auto org_it = ent.kv.find("origin"); org_it != ent.kv.end()) {
                        Vec3 g_org{};
                        if (parse_vec3_string(org_it->second, g_org)) {
                            BspSpriteEntity spr{};
                            spr.model_path = mod_it->second;
                            spr.origin_yup = goldsrc_to_yup(g_org);
                            spr.is_glow = (cls == "env_glow");
                            spr.rendermode = spr.is_glow ? 3 : 0;
                            spr.renderamt = 1.0f;
                            spr.rendercolor = {1.0f, 1.0f, 1.0f};

                            if (const auto sc_it = ent.kv.find("scale"); sc_it != ent.kv.end()) {
                                try {
                                    const f32 s = std::stof(sc_it->second);
                                    if (std::isfinite(s) && s > 0.0f) {
                                        spr.scale = s;
                                    }
                                } catch (...) {
                                }
                            }
                            if (const auto fr_it = ent.kv.find("framerate"); fr_it != ent.kv.end()) {
                                try {
                                    const f32 fr = std::stof(fr_it->second);
                                    if (std::isfinite(fr) && fr >= 0.0f) {
                                        spr.framerate = fr;
                                    }
                                } catch (...) {
                                }
                            }
                            if (const auto rm_it = ent.kv.find("rendermode"); rm_it != ent.kv.end()) {
                                try {
                                    spr.rendermode = std::stoi(rm_it->second);
                                } catch (...) {
                                }
                            }
                            if (const auto ra_it = ent.kv.find("renderamt"); ra_it != ent.kv.end()) {
                                try {
                                    const f32 amt = std::stof(ra_it->second);
                                    if (std::isfinite(amt) && spr.rendermode != 0) {
                                        spr.renderamt = std::clamp(amt / 255.0f, 0.0f, 1.0f);
                                    }
                                } catch (...) {
                                }
                            }
                            if (spr.rendermode == 0) {
                                // GoldSrc kRenderNormal always renders opaque regardless of Hammer's default renderamt=0.
                                spr.renderamt = 1.0f;
                            }
                            if (const auto rc_it = ent.kv.find("rendercolor"); rc_it != ent.kv.end()) {
                                Vec3 rc{};
                                if (parse_vec3_string(rc_it->second, rc)) {
                                    if (rc.x > 0.0f || rc.y > 0.0f || rc.z > 0.0f) {
                                        spr.rendercolor = {
                                            std::clamp(rc.x / 255.0f, 0.0f, 1.0f),
                                            std::clamp(rc.y / 255.0f, 0.0f, 1.0f),
                                            std::clamp(rc.z / 255.0f, 0.0f, 1.0f)
                                        };
                                    }
                                }
                            }
                            if (const auto ang_it = ent.kv.find("angle"); ang_it != ent.kv.end()) {
                                try {
                                    const f32 yaw_deg = std::stof(ang_it->second);
                                    if (std::isfinite(yaw_deg)) {
                                        spr.angles.y = yaw_deg;
                                    }
                                } catch (...) {
                                }
                            }
                            if (const auto angs_it = ent.kv.find("angles"); angs_it != ent.kv.end()) {
                                Vec3 ang{};
                                if (parse_vec3_string(angs_it->second, ang)) {
                                    spr.angles = ang;
                                }
                            }

                            world.sprite_entities.push_back(std::move(spr));
                        }
                    }
                }
            }
        }
    }

    // 2. Parse Planes, Vertices, Edges, SurfEdges, TexInfos, Faces, Models
    const auto planes_raw = lump_span(BspLumpType::Planes);
    const std::size_t plane_count = planes_raw.size() / kBspPlaneDiskSize;
    std::vector<BspPlane> planes(plane_count);
    for (std::size_t i = 0; i < plane_count; ++i) {
        const u8* p = planes_raw.data() + i * kBspPlaneDiskSize;
        planes[i].normal = {read_le<f32>(p + 0), read_le<f32>(p + 4), read_le<f32>(p + 8)};
        planes[i].dist = read_le<f32>(p + 12);
        planes[i].type = read_le<i32>(p + 16);
    }

    const auto verts_raw = lump_span(BspLumpType::Vertices);
    const std::size_t vert_count = verts_raw.size() / sizeof(BspVertex);
    std::vector<Vec3> bsp_verts(vert_count);
    for (std::size_t i = 0; i < vert_count; ++i) {
        const u8* p = verts_raw.data() + i * sizeof(BspVertex);
        bsp_verts[i] = {read_le<f32>(p + 0), read_le<f32>(p + 4), read_le<f32>(p + 8)};
    }

    const auto edges_raw = lump_span(BspLumpType::Edges);
    const std::size_t edge_count = edges_raw.size() / kBspEdgeDiskSize;
    std::vector<BspEdge> edges(edge_count);
    for (std::size_t i = 0; i < edge_count; ++i) {
        const u8* p = edges_raw.data() + i * kBspEdgeDiskSize;
        edges[i] = {read_le<u16>(p + 0), read_le<u16>(p + 2)};
    }

    const auto surfedges_raw = lump_span(BspLumpType::SurfEdges);
    const std::size_t surfedge_count = surfedges_raw.size() / sizeof(i32);
    std::vector<i32> surfedges(surfedge_count);
    for (std::size_t i = 0; i < surfedge_count; ++i) {
        surfedges[i] = read_le<i32>(surfedges_raw.data() + i * sizeof(i32));
    }

    const auto texinfo_raw = lump_span(BspLumpType::TexInfo);
    const std::size_t texinfo_count = texinfo_raw.size() / kBspTexInfoDiskSize;
    std::vector<BspTexInfo> texinfos(texinfo_count);
    for (std::size_t i = 0; i < texinfo_count; ++i) {
        const u8* p = texinfo_raw.data() + i * kBspTexInfoDiskSize;
        for (int k = 0; k < 4; ++k) {
            texinfos[i].s_vec[k] = read_le<f32>(p + k * 4);
            texinfos[i].t_vec[k] = read_le<f32>(p + 16 + k * 4);
        }
        texinfos[i].miptex = read_le<i32>(p + 32);
        texinfos[i].flags = read_le<i32>(p + 36);
    }

    const auto faces_raw = lump_span(BspLumpType::Faces);
    const std::size_t face_count = faces_raw.size() / kBspFaceDiskSize;
    std::vector<BspFace> faces(face_count);
    for (std::size_t i = 0; i < face_count; ++i) {
        const u8* p = faces_raw.data() + i * kBspFaceDiskSize;
        faces[i].planenum = read_le<u16>(p + 0);
        faces[i].side = read_le<i16>(p + 2);
        faces[i].firstedge = read_le<i32>(p + 4);
        faces[i].numedges = read_le<i16>(p + 8);
        faces[i].texinfo = read_le<i16>(p + 10);
        std::memcpy(faces[i].styles, p + 12, 4);
        faces[i].lightofs = read_le<i32>(p + 16);
    }

    const auto models_raw = lump_span(BspLumpType::Models);
    const std::size_t model_count = models_raw.size() / kBspModelDiskSize;
    std::vector<BspModel> models(model_count);
    for (std::size_t i = 0; i < model_count; ++i) {
        const u8* p = models_raw.data() + i * kBspModelDiskSize;
        models[i].mins = {read_le<f32>(p + 0), read_le<f32>(p + 4), read_le<f32>(p + 8)};
        models[i].maxs = {read_le<f32>(p + 12), read_le<f32>(p + 16), read_le<f32>(p + 20)};
        models[i].origin = {read_le<f32>(p + 24), read_le<f32>(p + 28), read_le<f32>(p + 32)};
        models[i].headnode0 = read_le<i32>(p + 36);
        models[i].visleafs = read_le<i32>(p + 52);
        models[i].firstface = read_le<i32>(p + 56);
        models[i].numfaces = read_le<i32>(p + 60);
    }

    // 2b. Parse PVS Lumps (Planes, Lump 4 Visibility, Lump 5 Nodes, Lump 10 Leaves, Lump 11 MarkSurfaces)
    world.pvs.planes.resize(planes.size());
    for (std::size_t i = 0; i < planes.size(); ++i) {
        world.pvs.planes[i] = BspVisPlane{planes[i].normal, planes[i].dist, planes[i].type};
    }

    const auto vis_raw = lump_span(BspLumpType::Visibility);
    world.pvs.visibility.assign(vis_raw.begin(), vis_raw.end());

    const auto nodes_raw = lump_span(BspLumpType::Nodes);
    const std::size_t node_count = nodes_raw.size() / kBspNodeDiskSize;
    world.pvs.nodes.resize(node_count);
    for (std::size_t i = 0; i < node_count; ++i) {
        const u8* p = nodes_raw.data() + i * kBspNodeDiskSize;
        BspNode& n = world.pvs.nodes[i];
        n.plane_num = read_le<u32>(p + 0);
        n.children[0] = read_le<i16>(p + 4);
        n.children[1] = read_le<i16>(p + 6);
        n.mins[0] = read_le<i16>(p + 8);
        n.mins[1] = read_le<i16>(p + 10);
        n.mins[2] = read_le<i16>(p + 12);
        n.maxs[0] = read_le<i16>(p + 14);
        n.maxs[1] = read_le<i16>(p + 16);
        n.maxs[2] = read_le<i16>(p + 18);
        n.first_face = read_le<u16>(p + 20);
        n.num_faces = read_le<u16>(p + 22);
    }

    const auto leaves_raw = lump_span(BspLumpType::Leaves);
    const std::size_t leaf_count = leaves_raw.size() / kBspLeafDiskSize;
    world.pvs.leaves.resize(leaf_count);
    for (std::size_t i = 0; i < leaf_count; ++i) {
        const u8* p = leaves_raw.data() + i * kBspLeafDiskSize;
        BspLeaf& lf = world.pvs.leaves[i];
        lf.contents = read_le<i32>(p + 0);
        lf.vis_offset = read_le<i32>(p + 4);
        lf.mins[0] = read_le<i16>(p + 8);
        lf.mins[1] = read_le<i16>(p + 10);
        lf.mins[2] = read_le<i16>(p + 12);
        lf.maxs[0] = read_le<i16>(p + 14);
        lf.maxs[1] = read_le<i16>(p + 16);
        lf.maxs[2] = read_le<i16>(p + 18);
        lf.first_marksurface = read_le<u16>(p + 20);
        lf.num_marksurfaces = read_le<u16>(p + 22);
    }

    const auto ms_raw = lump_span(BspLumpType::MarkSurfaces);
    const std::size_t ms_count = ms_raw.size() / sizeof(u16);
    world.pvs.marksurfaces.resize(ms_count);
    for (std::size_t i = 0; i < ms_count; ++i) {
        world.pvs.marksurfaces[i] = read_le<u16>(ms_raw.data() + i * sizeof(u16));
    }

    const i32 max_leaf_count = (world.pvs.leaves.size() > 1u)
                                   ? static_cast<i32>(std::min<std::size_t>(world.pvs.leaves.size() - 1u, 65536u))
                                   : 0;
    if (!models.empty()) {
        world.pvs.head_node = models[0].headnode0;
        world.pvs.vis_leafs = std::clamp(models[0].visleafs, 0, max_leaf_count);
        world.pvs.world_face_count = static_cast<u32>(std::max<i32>(0, models[0].numfaces));
    } else {
        world.pvs.head_node = 0;
        world.pvs.vis_leafs = max_leaf_count;
        world.pvs.world_face_count = static_cast<u32>(faces.size());
    }

    // 3. Parse Textures Lump (embedded miptex -> external WAD -> procedural fallback)
    const auto tex_lump = lump_span(BspLumpType::Textures);
    std::vector<bool> texture_skip;
    std::vector<bool> texture_sky;
    std::vector<bool> texture_liquid;

    if (tex_lump.size() >= sizeof(i32)) {
        const i32 num_miptex = read_le<i32>(tex_lump.data());
        if (num_miptex > 0 && static_cast<std::size_t>(num_miptex) <= (tex_lump.size() - 4) / 4) {
            const auto count = static_cast<std::size_t>(num_miptex);
            world.textures.reserve(count);
            texture_skip.assign(count, false);
            texture_sky.assign(count, false);
            texture_liquid.assign(count, false);

            for (std::size_t i = 0; i < count; ++i) {
                const i32 ofs = read_le<i32>(tex_lump.data() + 4 + i * 4);
                if (ofs < 0 || static_cast<std::size_t>(ofs) + 40 > tex_lump.size()) {
                    world.textures.push_back(make_fallback_texture("tex_" + std::to_string(i), 64, 64));
                    continue;
                }

                const auto sub = tex_lump.subspan(static_cast<std::size_t>(ofs));
                const char* raw_name = reinterpret_cast<const char*>(sub.data());
                std::size_t nlen = 0;
                while (nlen < 16 && raw_name[nlen] != '\0') ++nlen;
                const std::string name(raw_name, nlen);
                const std::string lower = to_lower_ascii(name);
                const u32 tw = read_le<u32>(sub.data() + 16);
                const u32 th = read_le<u32>(sub.data() + 20);

                texture_skip[i] = is_invisible_tool_texture(lower);
                texture_sky[i] = is_sky_texture(lower);
                texture_liquid[i] = is_liquid_texture(lower);

                auto embedded = decode_goldsrc_miptex(sub);
                if (embedded) {
                    world.textures.push_back(std::move(embedded).value());
                } else if (const auto ext_it = external_textures.find(lower); ext_it != external_textures.end()) {
                    world.textures.push_back(ext_it->second);
                } else {
                    world.textures.push_back(make_fallback_texture(name, tw, th));
                }
            }
        }
    }

    if (world.textures.empty()) {
        world.textures.push_back(make_fallback_texture("default", 64, 64));
        texture_skip.push_back(false);
        texture_sky.push_back(false);
        texture_liquid.push_back(false);
    }

    // 4. Pack Lightmaps & Triangulate Visible Surfaces Grouped by Texture
    const auto light_lump = lump_span(BspLumpType::Lighting);
    LightmapAtlasPacker lm_packer(2048, 2048);

    std::vector<std::vector<u32>> indices_by_texture(world.textures.size());
    std::vector<std::vector<PendingFaceRange>> face_ranges_by_texture(world.textures.size());

    auto process_face_range = [&](i32 first_face, i32 num_faces, Vec3 offset_goldsrc, bool is_submodel) {
        if (first_face < 0 || num_faces <= 0) return;
        const std::size_t end_face = std::min<std::size_t>(
            faces.size(),
            static_cast<std::size_t>(first_face) + static_cast<std::size_t>(num_faces)
        );

        for (std::size_t fi = static_cast<std::size_t>(first_face); fi < end_face; ++fi) {
            const BspFace& face = faces[fi];
            if (face.numedges < 3 || face.firstedge < 0) continue;
            if (face.texinfo < 0 || static_cast<std::size_t>(face.texinfo) >= texinfos.size()) continue;
            if (face.planenum >= planes.size()) continue;

            const BspTexInfo& ti = texinfos[static_cast<std::size_t>(face.texinfo)];
            const u32 tex_idx = (ti.miptex >= 0 && static_cast<std::size_t>(ti.miptex) < world.textures.size())
                                    ? static_cast<u32>(ti.miptex)
                                    : 0u;
            if (texture_skip[tex_idx]) continue;

            // Gather polygon vertices in GoldSrc coordinates
            std::vector<Vec3> poly;
            poly.reserve(static_cast<std::size_t>(face.numedges));
            for (i32 ei = 0; ei < face.numedges; ++ei) {
                const std::size_t se_idx =
                    static_cast<std::size_t>(face.firstedge) + static_cast<std::size_t>(ei);
                if (se_idx >= surfedges.size()) break;
                const i64 se = static_cast<i64>(surfedges[se_idx]);
                const std::size_t edge_idx = static_cast<std::size_t>(se >= 0 ? se : -se);
                if (edge_idx >= edges.size()) break;
                const u16 v_idx = (se >= 0) ? edges[edge_idx].v0 : edges[edge_idx].v1;
                if (v_idx >= bsp_verts.size()) break;
                const Vec3& v = bsp_verts[v_idx];
                poly.push_back({v.x + offset_goldsrc.x, v.y + offset_goldsrc.y, v.z + offset_goldsrc.z});
            }
            if (poly.size() < 3) continue;

            const DecodedTexture& tex = world.textures[tex_idx];
            const f32 inv_tw = 1.0f / static_cast<f32>(std::max<u32>(tex.width, 1u));
            const f32 inv_th = 1.0f / static_cast<f32>(std::max<u32>(tex.height, 1u));

            // Compute raw s,t texture coords and face extents for lightmap sizing
            std::vector<f32> raw_s(poly.size());
            std::vector<f32> raw_t(poly.size());
            f32 min_s = std::numeric_limits<f32>::max();
            f32 max_s = std::numeric_limits<f32>::lowest();
            f32 min_t = std::numeric_limits<f32>::max();
            f32 max_t = std::numeric_limits<f32>::lowest();

            for (std::size_t k = 0; k < poly.size(); ++k) {
                // Note: texinfo vecs are evaluated in local BSP vertex coordinates (before submodel origin)
                const Vec3 lv{
                    poly[k].x - offset_goldsrc.x,
                    poly[k].y - offset_goldsrc.y,
                    poly[k].z - offset_goldsrc.z
                };
                const f32 s = lv.x * ti.s_vec[0] + lv.y * ti.s_vec[1] + lv.z * ti.s_vec[2] + ti.s_vec[3];
                const f32 t = lv.x * ti.t_vec[0] + lv.y * ti.t_vec[1] + lv.z * ti.t_vec[2] + ti.t_vec[3];
                raw_s[k] = s;
                raw_t[k] = t;
                min_s = std::min(min_s, s);
                max_s = std::max(max_s, s);
                min_t = std::min(min_t, t);
                max_t = std::max(max_t, t);
            }

            // Pack lightmap if present and not TEX_SPECIAL
            const bool is_special = (ti.flags & 1) != 0 || texture_sky[tex_idx];
            const i32 bmin_s = static_cast<i32>(std::floor(min_s / 16.0f));
            const i32 bmax_s = static_cast<i32>(std::ceil(max_s / 16.0f));
            const i32 bmin_t = static_cast<i32>(std::floor(min_t / 16.0f));
            const i32 bmax_t = static_cast<i32>(std::ceil(max_t / 16.0f));
            const i32 lm_w = std::max<i32>(1, (bmax_s - bmin_s) + 1);
            const i32 lm_h = std::max<i32>(1, (bmax_t - bmin_t) + 1);

            bool has_lightmap = false;
            u32 atlas_x = 1;
            u32 atlas_y = 1;
            if (!is_special && face.lightofs >= 0 && face.styles[0] != 255 && lm_w <= 256 && lm_h <= 256) {
                const std::size_t lm_bytes = static_cast<std::size_t>(lm_w) * static_cast<std::size_t>(lm_h) * 3u;
                const std::size_t lofs = static_cast<std::size_t>(face.lightofs);
                if (lofs <= light_lump.size() && lm_bytes <= (light_lump.size() - lofs)) {
                    has_lightmap = lm_packer.allocate_and_write(
                        static_cast<u32>(lm_w),
                        static_cast<u32>(lm_h),
                        light_lump.data() + lofs,
                        atlas_x,
                        atlas_y
                    );
                }
            }

            // Face plane normal converted to Y-up
            Vec3 gn = planes[face.planenum].normal;
            if (face.side != 0) {
                gn = {-gn.x, -gn.y, -gn.z};
            }
            const Vec3 yn = math::normalize(goldsrc_to_yup(gn));

            const f32 inv_atlas_w = 1.0f / static_cast<f32>(lm_packer.width());
            const f32 inv_atlas_h = 1.0f / static_cast<f32>(lm_packer.height());
            const f32 surface_flag = texture_sky[tex_idx] ? 3.0f
                                   : (texture_liquid[tex_idx] ? 4.0f
                                   : (tex.alpha_masked ? 2.0f : (is_special ? 1.0f : 0.0f)));

            const u32 base_vert = static_cast<u32>(world.vertices.size());
            for (std::size_t k = 0; k < poly.size(); ++k) {
                const Vec3 yp = goldsrc_to_yup(poly[k]);
                f32 lm_u = 2.0f * inv_atlas_w; // Center of white fallback block
                f32 lm_v = 2.0f * inv_atlas_h;
                if (has_lightmap) {
                    const f32 ls = (raw_s[k] - static_cast<f32>(bmin_s) * 16.0f) / 16.0f + 0.5f;
                    const f32 lt = (raw_t[k] - static_cast<f32>(bmin_t) * 16.0f) / 16.0f + 0.5f;
                    lm_u = (static_cast<f32>(atlas_x) + ls) * inv_atlas_w;
                    lm_v = (static_cast<f32>(atlas_y) + lt) * inv_atlas_h;
                }

                world.vertices.push_back(BspRenderVertex{
                    {yp.x, yp.y, yp.z},
                    {yn.x, yn.y, yn.z},
                    {raw_s[k] * inv_tw, raw_t[k] * inv_th},
                    {lm_u, lm_v},
                    surface_flag
                });
            }

            // Determine triangle fan winding against outward face normal so every wall faces outward CCW
            const Vec3 p0 = goldsrc_to_yup(poly[0]);
            const Vec3 p1 = goldsrc_to_yup(poly[1]);
            const Vec3 p2 = goldsrc_to_yup(poly[2]);
            const Vec3 tri_n = math::cross(math::sub(p1, p0), math::sub(p2, p0));
            const bool flip_winding = math::dot(tri_n, yn) < 0.0f;

            auto& bucket = indices_by_texture[tex_idx];
            const u32 local_first = static_cast<u32>(bucket.size());
            for (std::size_t k = 1; k + 1 < poly.size(); ++k) {
                const u32 i0 = base_vert;
                const u32 i1 = base_vert + static_cast<u32>(k);
                const u32 i2 = base_vert + static_cast<u32>(k + 1);
                if (flip_winding) {
                    bucket.push_back(i0);
                    bucket.push_back(i2);
                    bucket.push_back(i1);
                } else {
                    bucket.push_back(i0);
                    bucket.push_back(i1);
                    bucket.push_back(i2);
                }
            }
            const u32 local_count = static_cast<u32>(bucket.size()) - local_first;
            if (local_count > 0u) {
                face_ranges_by_texture[tex_idx].push_back(PendingFaceRange{
                    static_cast<u32>(fi),
                    local_first,
                    local_count,
                    is_submodel
                });
            }
        }
    };

    if (!models.empty()) {
        // Model 0 is the main static worldspawn geometry
        process_face_range(models[0].firstface, models[0].numfaces, {0.0f, 0.0f, 0.0f}, false);

        // Visible brush submodels (doors, crates, bridges, func_wall)
        for (std::size_t m = 1; m < models.size(); ++m) {
            const u32 mid = static_cast<u32>(m);
            if (submodel_hidden[mid]) continue;
            Vec3 org = models[m].origin;
            if (const auto it = submodel_origins.find(mid); it != submodel_origins.end()) {
                org.x += it->second.x;
                org.y += it->second.y;
                org.z += it->second.z;
            }
            process_face_range(models[m].firstface, models[m].numfaces, org, true);
        }

        if (!found_spawn) {
            const Vec3 center_g{
                (models[0].mins.x + models[0].maxs.x) * 0.5f,
                (models[0].mins.y + models[0].maxs.y) * 0.5f,
                (models[0].mins.z + models[0].maxs.z) * 0.5f
            };
            world.spawn_position = goldsrc_to_yup(center_g);
        }
    } else {
        // Fallback for synthetic/minimal BSPs with no models lump
        process_face_range(0, static_cast<i32>(faces.size()), {0.0f, 0.0f, 0.0f}, false);
    }

    // 5. Flatten per-texture index buckets into contiguous draw batches & aligned per-face ranges
    for (u32 ti = 0; ti < static_cast<u32>(indices_by_texture.size()); ++ti) {
        const auto& bucket = indices_by_texture[ti];
        if (bucket.empty()) continue;

        const u32 batch_first = static_cast<u32>(world.indices.size());
        BspDrawBatch batch{};
        batch.texture_index = ti;
        batch.first_index = batch_first;
        batch.index_count = static_cast<u32>(bucket.size());
        batch.alpha_masked = world.textures[ti].alpha_masked;
        batch.is_sky = texture_sky[ti];
        batch.is_liquid = texture_liquid[ti];
        world.indices.insert(world.indices.end(), bucket.begin(), bucket.end());
        world.batches.push_back(batch);

        for (const auto& pr : face_ranges_by_texture[ti]) {
            world.face_draw_ranges.push_back(BspFaceDrawRange{
                pr.bsp_face_index,
                ti,
                batch_first + pr.local_first_index,
                pr.index_count,
                batch.alpha_masked,
                batch.is_sky,
                batch.is_liquid,
                pr.is_submodel
            });
        }
    }

    world.lightmap_width = lm_packer.width();
    world.lightmap_height = lm_packer.height();
    world.lightmap_rgba8 = lm_packer.take_rgba8();

    return world;
}

} // namespace gsr::formats
