#include "gsr/formats/test_map_gen.hpp"

#include "gsr/formats/bsp30.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace gsr::formats {

namespace {

constexpr i16 kBspContentsEmpty = -1;
constexpr i16 kBspContentsSolid = -2;

template <typename T>
void append_le(std::vector<u8>& buf, T value) {
    const std::size_t ofs = buf.size();
    buf.resize(ofs + sizeof(T));
    std::memcpy(buf.data() + ofs, &value, sizeof(T));
}

template <typename T>
void write_le(std::vector<u8>& buf, std::size_t ofs, T value) {
    std::memcpy(buf.data() + ofs, &value, sizeof(T));
}

struct Aabb {
    f32 min_x, min_y, min_z;
    f32 max_x, max_y, max_z;
};

// Encodes an RGBA8 image into a genuine 256-color paletted GoldSrc miptex_t block.
std::vector<u8> encode_miptex(
    const char* name,
    u32 w,
    u32 h,
    const std::vector<u8>& indices,
    const std::vector<u8>& palette_rgb
) {
    std::vector<u8> data(40, 0);
    const std::size_t nlen = std::min<std::size_t>(std::strlen(name), 15);
    std::memcpy(data.data(), name, nlen);
    write_le<u32>(data, 16, w);
    write_le<u32>(data, 20, h);

    const u32 mip0_ofs = 40;
    const u32 mip0_sz = w * h;
    const u32 mip1_w = std::max(1u, w / 2), mip1_h = std::max(1u, h / 2);
    const u32 mip2_w = std::max(1u, w / 4), mip2_h = std::max(1u, h / 4);
    const u32 mip3_w = std::max(1u, w / 8), mip3_h = std::max(1u, h / 8);

    const u32 mip1_ofs = mip0_ofs + mip0_sz;
    const u32 mip2_ofs = mip1_ofs + mip1_w * mip1_h;
    const u32 mip3_ofs = mip2_ofs + mip2_w * mip2_h;

    write_le<u32>(data, 24, mip0_ofs);
    write_le<u32>(data, 28, mip1_ofs);
    write_le<u32>(data, 32, mip2_ofs);
    write_le<u32>(data, 36, mip3_ofs);

    data.insert(data.end(), indices.begin(), indices.end());

    auto append_downsampled = [&](u32 dw, u32 dh, u32 scale) {
        for (u32 y = 0; y < dh; ++y) {
            for (u32 x = 0; x < dw; ++x) {
                data.push_back(indices[(y * scale) * w + (x * scale)]);
            }
        }
    };
    append_downsampled(mip1_w, mip1_h, 2);
    append_downsampled(mip2_w, mip2_h, 4);
    append_downsampled(mip3_w, mip3_h, 8);

    append_le<u16>(data, 256u);
    data.insert(data.end(), palette_rgb.begin(), palette_rgb.end());
    return data;
}

std::vector<u8> make_concrete_miptex() {
    constexpr u32 kS = 64;
    std::vector<u8> pal(256 * 3, 0);
    for (int i = 0; i < 256; ++i) {
        pal[i * 3 + 0] = static_cast<u8>(std::min(255, 68 + i / 2));
        pal[i * 3 + 1] = static_cast<u8>(std::min(255, 72 + i / 2));
        pal[i * 3 + 2] = static_cast<u8>(std::min(255, 78 + i / 2));
    }
    std::vector<u8> idx(kS * kS, 120);
    for (u32 y = 0; y < kS; ++y) {
        for (u32 x = 0; x < kS; ++x) {
            const bool seam = (x == 0 || y == 0 || y == 32);
            const u32 grain = ((x * 37u ^ y * 91u) & 31u);
            idx[y * kS + x] = static_cast<u8>(seam ? 45 : (105 + grain));
        }
    }
    return encode_miptex("BM_WALL01", kS, kS, idx, pal);
}

std::vector<u8> make_floor_miptex() {
    constexpr u32 kS = 64;
    std::vector<u8> pal(256 * 3, 0);
    for (int i = 0; i < 256; ++i) {
        pal[i * 3 + 0] = static_cast<u8>(std::min(255, 48 + i / 2));
        pal[i * 3 + 1] = static_cast<u8>(std::min(255, 52 + i / 2));
        pal[i * 3 + 2] = static_cast<u8>(std::min(255, 58 + i / 2));
    }
    // Warm amber accent at index 250
    pal[250 * 3 + 0] = 225;
    pal[250 * 3 + 1] = 135;
    pal[250 * 3 + 2] = 24;

    std::vector<u8> idx(kS * kS, 90);
    for (u32 y = 0; y < kS; ++y) {
        for (u32 x = 0; x < kS; ++x) {
            const bool border = (x < 2 || y < 2);
            const bool tile = (((x / 32u) + (y / 32u)) & 1u) != 0;
            const bool rivet = ((x == 5 || x == 58) && (y == 5 || y == 58));
            idx[y * kS + x] = rivet ? 250u : static_cast<u8>(border ? 35 : (tile ? 102 : 84));
        }
    }
    return encode_miptex("BM_FLOOR01", kS, kS, idx, pal);
}

std::vector<u8> make_hazard_miptex() {
    constexpr u32 kS = 64;
    std::vector<u8> pal(256 * 3, 0);
    // Index 10: charcoal black, Index 20: Black Mesa amber, Index 30: steel trim
    pal[10 * 3 + 0] = 28;  pal[10 * 3 + 1] = 28;  pal[10 * 3 + 2] = 32;
    pal[20 * 3 + 0] = 238; pal[20 * 3 + 1] = 148; pal[20 * 3 + 2] = 18;
    pal[30 * 3 + 0] = 96;  pal[30 * 3 + 1] = 102; pal[30 * 3 + 2] = 112;

    std::vector<u8> idx(kS * kS, 30);
    for (u32 y = 0; y < kS; ++y) {
        for (u32 x = 0; x < kS; ++x) {
            if (y < 14 || y >= kS - 14) {
                const bool stripe = (((x + y) / 10u) & 1u) != 0;
                idx[y * kS + x] = stripe ? 20u : 10u;
            } else {
                idx[y * kS + x] = (x < 3 || x >= kS - 3) ? 10u : 30u;
            }
        }
    }
    return encode_miptex("BM_HAZARD", kS, kS, idx, pal);
}

std::vector<u8> make_water_miptex() {
    constexpr u32 kS = 64;
    std::vector<u8> pal(256 * 3, 0);
    for (int i = 0; i < 256; ++i) {
        pal[i * 3 + 0] = static_cast<u8>(18 + i / 5);
        pal[i * 3 + 1] = static_cast<u8>(72 + i / 2);
        pal[i * 3 + 2] = static_cast<u8>(118 + i / 2);
    }
    std::vector<u8> idx(kS * kS, 128);
    for (u32 y = 0; y < kS; ++y) {
        for (u32 x = 0; x < kS; ++x) {
            const f32 v = std::sin(static_cast<f32>(x) * 0.25f) * std::cos(static_cast<f32>(y) * 0.25f);
            idx[y * kS + x] = static_cast<u8>(std::clamp<int>(static_cast<int>(128.0f + v * 70.0f), 10, 245));
        }
    }
    return encode_miptex("!WATER_POOL", kS, kS, idx, pal);
}

std::vector<u8> make_grate_miptex() {
    constexpr u32 kS = 64;
    std::vector<u8> pal(256 * 3, 0);
    pal[10 * 3 + 0] = 88;  pal[10 * 3 + 1] = 94;  pal[10 * 3 + 2] = 104;
    pal[20 * 3 + 0] = 140; pal[20 * 3 + 1] = 146; pal[20 * 3 + 2] = 156;
    // Index 255: transparent blue marker in GoldSrc '{' textures
    pal[255 * 3 + 0] = 0;  pal[255 * 3 + 1] = 0;  pal[255 * 3 + 2] = 255;

    std::vector<u8> idx(kS * kS, 255u);
    for (u32 y = 0; y < kS; ++y) {
        for (u32 x = 0; x < kS; ++x) {
            const bool frame = (x < 4 || x >= kS - 4 || y < 4 || y >= kS - 4);
            const bool bar = ((x % 16u) < 3u || (y % 16u) < 3u);
            if (frame) {
                idx[y * kS + x] = 20u;
            } else if (bar) {
                idx[y * kS + x] = 10u;
            }
        }
    }
    return encode_miptex("{BM_GRATE", kS, kS, idx, pal);
}

std::vector<u8> make_sky_miptex() {
    constexpr u32 kS = 16;
    std::vector<u8> pal(256 * 3, 128);
    std::vector<u8> idx(kS * kS, 0);
    return encode_miptex("SKY", kS, kS, idx, pal);
}

class BspBuilder {
public:
    struct PlaneRec {
        Vec3 normal;
        f32 dist;
        i32 type;
    };

    struct TexInfoRec {
        f32 s[4];
        f32 t[4];
        i32 miptex;
        i32 flags;
    };

    struct FaceRec {
        u16 planenum;
        i16 side;
        i32 firstedge;
        i16 numedges;
        i16 texinfo;
        u8 styles[4];
        i32 lightofs;
    };

    struct ClipNodeRec {
        i32 planenum;
        i16 children[2];
    };

    struct NodeRec {
        u32 planenum;
        i16 children[2];
        i16 mins[3];
        i16 maxs[3];
        u16 first_face;
        u16 num_faces;
    };

    struct LeafRec {
        i32 contents;
        i32 vis_offset;
        i16 mins[3];
        i16 maxs[3];
        u16 first_marksurface;
        u16 num_marksurfaces;
        u8 ambient[4];
    };

    BspBuilder() {
        // Edge 0 is reserved dummy edge in Quake/GoldSrc BSP
        edges_.push_back({u16{0}, u16{0}});
    }

    u16 add_plane(Vec3 normal, f32 dist) {
        i32 type = 3;
        if (normal.x == 1.0f && normal.y == 0.0f && normal.z == 0.0f) type = 0;
        else if (normal.x == 0.0f && normal.y == 1.0f && normal.z == 0.0f) type = 1;
        else if (normal.x == 0.0f && normal.y == 0.0f && normal.z == 1.0f) type = 2;

        for (std::size_t i = 0; i < planes_.size(); ++i) {
            if (std::abs(planes_[i].normal.x - normal.x) < 1e-5f &&
                std::abs(planes_[i].normal.y - normal.y) < 1e-5f &&
                std::abs(planes_[i].normal.z - normal.z) < 1e-5f &&
                std::abs(planes_[i].dist - dist) < 1e-4f) {
                return static_cast<u16>(i);
            }
        }
        const u16 idx = static_cast<u16>(planes_.size());
        planes_.push_back({normal, dist, type});
        return idx;
    }

    u16 add_vertex(Vec3 v) {
        const u16 idx = static_cast<u16>(verts_.size());
        verts_.push_back(v);
        return idx;
    }

    i16 add_texinfo(Vec3 sv, f32 so, Vec3 tv, f32 to, i32 miptex, i32 flags = 0) {
        const i16 idx = static_cast<i16>(texinfos_.size());
        texinfos_.push_back({{sv.x, sv.y, sv.z, so}, {tv.x, tv.y, tv.z, to}, miptex, flags});
        return idx;
    }

    // Adds a convex quad face with baked smooth point-light RGB lightmap!
    void add_quad(
        Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3,
        Vec3 normal,
        i16 texinfo_idx,
        bool unlit = false
    ) {
        // Canonical plane (positive leading axis when axis-aligned)
        i16 side = 0;
        Vec3 pn = normal;
        f32 pdist = pn.x * p0.x + pn.y * p0.y + pn.z * p0.z;
        if (pn.x < 0.0f || pn.y < 0.0f || pn.z < 0.0f) {
            pn = {-pn.x, -pn.y, -pn.z};
            pdist = -pdist;
            side = 1;
        }
        const u16 planenum = add_plane(pn, pdist);

        const u16 v0 = add_vertex(p0);
        const u16 v1 = add_vertex(p1);
        const u16 v2 = add_vertex(p2);
        const u16 v3 = add_vertex(p3);

        const i32 first_se = static_cast<i32>(surfedges_.size());
        auto push_edge = [&](u16 a, u16 b) {
            const i32 eidx = static_cast<i32>(edges_.size());
            edges_.push_back({a, b});
            surfedges_.push_back(eidx);
        };
        push_edge(v0, v1);
        push_edge(v1, v2);
        push_edge(v2, v3);
        push_edge(v3, v0);

        i32 light_ofs = -1;
        u8 styles[4] = {255, 255, 255, 255};

        if (!unlit) {
            const auto& ti = texinfos_[static_cast<std::size_t>(texinfo_idx)];
            const Vec3 pts[4] = {p0, p1, p2, p3};
            f32 min_s = 1e9f, max_s = -1e9f, min_t = 1e9f, max_t = -1e9f;
            for (const auto& pt : pts) {
                const f32 s = pt.x * ti.s[0] + pt.y * ti.s[1] + pt.z * ti.s[2] + ti.s[3];
                const f32 t = pt.x * ti.t[0] + pt.y * ti.t[1] + pt.z * ti.t[2] + ti.t[3];
                min_s = std::min(min_s, s); max_s = std::max(max_s, s);
                min_t = std::min(min_t, t); max_t = std::max(max_t, t);
            }
            const i32 bmin_s = static_cast<i32>(std::floor(min_s / 16.0f));
            const i32 bmax_s = static_cast<i32>(std::ceil(max_s / 16.0f));
            const i32 bmin_t = static_cast<i32>(std::floor(min_t / 16.0f));
            const i32 bmax_t = static_cast<i32>(std::ceil(max_t / 16.0f));
            const i32 lm_w = std::max<i32>(1, (bmax_s - bmin_s) + 1);
            const i32 lm_h = std::max<i32>(1, (bmax_t - bmin_t) + 1);

            light_ofs = static_cast<i32>(lighting_.size());
            styles[0] = 0;

            // Bake warm overhead Black Mesa lamp + cool corner falloff into luxels
            for (i32 ty = 0; ty < lm_h; ++ty) {
                for (i32 tx = 0; tx < lm_w; ++tx) {
                    const f32 u = (lm_w > 1) ? (static_cast<f32>(tx) / static_cast<f32>(lm_w - 1)) : 0.5f;
                    const f32 v = (lm_h > 1) ? (static_cast<f32>(ty) / static_cast<f32>(lm_h - 1)) : 0.5f;
                    const f32 cx = (u - 0.5f) * 2.0f;
                    const f32 cy = (v - 0.5f) * 2.0f;
                    const f32 radial = std::max(0.0f, 1.0f - (cx * cx + cy * cy) * 0.42f);
                    const f32 up_bias = (normal.z > 0.5f) ? 1.15f : (normal.z < -0.5f ? 0.65f : 0.90f);
                    const f32 intensity = (0.34f + 0.58f * radial) * up_bias;

                    lighting_.push_back(static_cast<u8>(std::clamp(intensity * 150.0f, 20.0f, 220.0f)));
                    lighting_.push_back(static_cast<u8>(std::clamp(intensity * 138.0f, 20.0f, 210.0f)));
                    lighting_.push_back(static_cast<u8>(std::clamp(intensity * 124.0f, 24.0f, 200.0f)));
                }
            }
        }

        faces_.push_back(FaceRec{
            planenum,
            side,
            first_se,
            4,
            texinfo_idx,
            {styles[0], styles[1], styles[2], styles[3]},
            light_ofs
        });
    }

    // Adds a textured solid 3D box (6 outward-facing quads).
    void add_box(const Aabb& b, i16 ti_xy, i16 ti_xz, i16 ti_yz, bool unlit = false) {
        // +Z top
        add_quad({b.min_x, b.min_y, b.max_z}, {b.max_x, b.min_y, b.max_z},
                 {b.max_x, b.max_y, b.max_z}, {b.min_x, b.max_y, b.max_z}, {0, 0, 1}, ti_xy, unlit);
        // -Z bottom
        add_quad({b.min_x, b.max_y, b.min_z}, {b.max_x, b.max_y, b.min_z},
                 {b.max_x, b.min_y, b.min_z}, {b.min_x, b.min_y, b.min_z}, {0, 0, -1}, ti_xy, unlit);
        // +Y north
        add_quad({b.max_x, b.max_y, b.min_z}, {b.min_x, b.max_y, b.min_z},
                 {b.min_x, b.max_y, b.max_z}, {b.max_x, b.max_y, b.max_z}, {0, 1, 0}, ti_xz, unlit);
        // -Y south
        add_quad({b.min_x, b.min_y, b.min_z}, {b.max_x, b.min_y, b.min_z},
                 {b.max_x, b.min_y, b.max_z}, {b.min_x, b.min_y, b.max_z}, {0, -1, 0}, ti_xz, unlit);
        // +X east
        add_quad({b.max_x, b.min_y, b.min_z}, {b.max_x, b.max_y, b.min_z},
                 {b.max_x, b.max_y, b.max_z}, {b.max_x, b.min_y, b.max_z}, {1, 0, 0}, ti_yz, unlit);
        // -X west
        add_quad({b.min_x, b.max_y, b.min_z}, {b.min_x, b.min_y, b.min_z},
                 {b.min_x, b.min_y, b.max_z}, {b.min_x, b.max_y, b.max_z}, {-1, 0, 0}, ti_yz, unlit);
    }

    i16 add_clipnode(Vec3 normal, f32 dist, i16 front_child, i16 back_child) {
        const u16 p = add_plane(normal, dist);
        const i16 idx = static_cast<i16>(clipnodes_.size());
        clipnodes_.push_back({static_cast<i32>(p), {front_child, back_child}});
        return idx;
    }

    // Builds an exact 6-plane BSP subtree returning CONTENTS_SOLID inside expanded AABB and empty_child outside.
    i16 build_solid_box_subtree(const Aabb& b, f32 hx, f32 hy, f32 hz, i16 outside_child) {
        const i16 s = kBspContentsSolid;
        // Inside iff x >= min_x-hx && x <= max_x+hx && y >= min_y-hy && y <= max_y+hy && z >= min_z-hz && z <= max_z+hz
        const i16 n5 = add_clipnode({0, 0, 1}, b.max_z + hz, outside_child, s);
        const i16 n4 = add_clipnode({0, 0, 1}, b.min_z - hz, n5, outside_child);
        const i16 n3 = add_clipnode({0, 1, 0}, b.max_y + hy, outside_child, n4);
        const i16 n2 = add_clipnode({0, 1, 0}, b.min_y - hy, n3, outside_child);
        const i16 n1 = add_clipnode({1, 0, 0}, b.max_x + hx, outside_child, n2);
        return         add_clipnode({1, 0, 0}, b.min_x - hx, n1, outside_child);
    }

    // Wraps an interior subtree inside a hollow room (solid outside the room bounds shrunk by hull extents).
    i16 wrap_room_bounds(const Aabb& room, f32 hx, f32 hy, f32 hz, i16 interior_node) {
        const i16 s = kBspContentsSolid;
        const i16 n5 = add_clipnode({0, 0, 1}, room.max_z - hz, s, interior_node);
        const i16 n4 = add_clipnode({0, 0, 1}, room.min_z + hz, n5, s);
        const i16 n3 = add_clipnode({0, 1, 0}, room.max_y - hy, s, n4);
        const i16 n2 = add_clipnode({0, 1, 0}, room.min_y + hy, n3, s);
        const i16 n1 = add_clipnode({1, 0, 0}, room.max_x - hx, s, n2);
        return         add_clipnode({1, 0, 0}, room.min_x + hx, n1, s);
    }

    // Builds a valid BSP rendering tree + PVS separating solid outside (leaf 0) from room interior (leaf 1).
    void build_room_pvs(const Aabb& room) {
        const i16 mn[3] = {
            static_cast<i16>(room.min_x),
            static_cast<i16>(room.min_y),
            static_cast<i16>(room.min_z)
        };
        const i16 mx[3] = {
            static_cast<i16>(room.max_x),
            static_cast<i16>(room.max_y),
            static_cast<i16>(room.max_z)
        };

        // 6 boundary planes (all deduplicated with the room wall planes already emitted)
        const u32 p_min_x = add_plane({1, 0, 0}, room.min_x);
        const u32 p_max_x = add_plane({1, 0, 0}, room.max_x);
        const u32 p_min_y = add_plane({0, 1, 0}, room.min_y);
        const u32 p_max_y = add_plane({0, 1, 0}, room.max_y);
        const u32 p_min_z = add_plane({0, 0, 1}, room.min_z);
        const u32 p_max_z = add_plane({0, 0, 1}, room.max_z);

        // Child indices: >=0 -> node index; -1 -> leaf 0 (solid outside); -2 -> leaf 1 (empty room)
        nodes_.clear();
        nodes_.push_back(NodeRec{p_min_x, {1, -1}, {mn[0], mn[1], mn[2]}, {mx[0], mx[1], mx[2]}, 0, 0});
        nodes_.push_back(NodeRec{p_max_x, {-1, 2}, {mn[0], mn[1], mn[2]}, {mx[0], mx[1], mx[2]}, 0, 0});
        nodes_.push_back(NodeRec{p_min_y, {3, -1}, {mn[0], mn[1], mn[2]}, {mx[0], mx[1], mx[2]}, 0, 0});
        nodes_.push_back(NodeRec{p_max_y, {-1, 4}, {mn[0], mn[1], mn[2]}, {mx[0], mx[1], mx[2]}, 0, 0});
        nodes_.push_back(NodeRec{p_min_z, {5, -1}, {mn[0], mn[1], mn[2]}, {mx[0], mx[1], mx[2]}, 0, 0});
        nodes_.push_back(NodeRec{p_max_z, {-1, -2}, {mn[0], mn[1], mn[2]}, {mx[0], mx[1], mx[2]}, 0, 0});

        marksurfaces_.clear();
        marksurfaces_.reserve(faces_.size());
        for (std::size_t i = 0; i < faces_.size(); ++i) {
            marksurfaces_.push_back(static_cast<u16>(i));
        }

        leaves_.clear();
        // Leaf 0: shared solid outside leaf
        leaves_.push_back(LeafRec{
            static_cast<i32>(kBspContentsSolid),
            -1,
            {0, 0, 0},
            {0, 0, 0},
            0,
            0,
            {0, 0, 0, 0}
        });
        // Leaf 1: open chamber interior referencing all world faces
        leaves_.push_back(LeafRec{
            static_cast<i32>(kBspContentsEmpty),
            0,
            {mn[0], mn[1], mn[2]},
            {mx[0], mx[1], mx[2]},
            0,
            static_cast<u16>(marksurfaces_.size()),
            {0, 0, 0, 0}
        });

        // 1-byte PVS row for leaf 1: bit 0 set -> leaf 1 sees leaf 1
        visibility_ = {0x01u};
    }

    std::vector<u8> serialize(
        const std::string& entities_text,
        const std::vector<std::vector<u8>>& miptex_blocks,
        i32 head_hull1,
        i32 head_hull3
    ) const {
        constexpr std::size_t kHeaderSize = 4 + kBspLumpCount * 8;
        std::vector<u8> bsp(kHeaderSize, 0);
        write_le<i32>(bsp, 0, kBspVersionGoldSrc);

        auto write_lump = [&](BspLumpType type, const std::vector<u8>& data) {
            // 4-byte align each lump
            while ((bsp.size() & 3u) != 0) bsp.push_back(0);
            const i32 ofs = static_cast<i32>(bsp.size());
            const i32 len = static_cast<i32>(data.size());
            const std::size_t idx = static_cast<std::size_t>(type);
            write_le<i32>(bsp, 4 + idx * 8, ofs);
            write_le<i32>(bsp, 4 + idx * 8 + 4, len);
            bsp.insert(bsp.end(), data.begin(), data.end());
        };

        // 0: Entities
        std::vector<u8> ents(entities_text.begin(), entities_text.end());
        ents.push_back('\0');
        write_lump(BspLumpType::Entities, ents);

        // 1: Planes
        std::vector<u8> planes_buf;
        for (const auto& p : planes_) {
            append_le<f32>(planes_buf, p.normal.x);
            append_le<f32>(planes_buf, p.normal.y);
            append_le<f32>(planes_buf, p.normal.z);
            append_le<f32>(planes_buf, p.dist);
            append_le<i32>(planes_buf, p.type);
        }
        write_lump(BspLumpType::Planes, planes_buf);

        // 2: Textures
        std::vector<u8> tex_buf;
        const i32 ntex = static_cast<i32>(miptex_blocks.size());
        append_le<i32>(tex_buf, ntex);
        const std::size_t ofs_table = tex_buf.size();
        tex_buf.resize(ofs_table + static_cast<std::size_t>(ntex) * 4u, 0);
        for (std::size_t i = 0; i < miptex_blocks.size(); ++i) {
            while ((tex_buf.size() & 3u) != 0) tex_buf.push_back(0);
            write_le<i32>(tex_buf, ofs_table + i * 4u, static_cast<i32>(tex_buf.size()));
            tex_buf.insert(tex_buf.end(), miptex_blocks[i].begin(), miptex_blocks[i].end());
        }
        write_lump(BspLumpType::Textures, tex_buf);

        // 3: Vertices
        std::vector<u8> verts_buf;
        for (const auto& v : verts_) {
            append_le<f32>(verts_buf, v.x);
            append_le<f32>(verts_buf, v.y);
            append_le<f32>(verts_buf, v.z);
        }
        write_lump(BspLumpType::Vertices, verts_buf);

        // 4: Visibility
        write_lump(BspLumpType::Visibility, visibility_);

        // 5: Nodes (24B dnode_t)
        std::vector<u8> nodes_buf;
        for (const auto& n : nodes_) {
            append_le<u32>(nodes_buf, n.planenum);
            append_le<i16>(nodes_buf, n.children[0]);
            append_le<i16>(nodes_buf, n.children[1]);
            for (int k = 0; k < 3; ++k) append_le<i16>(nodes_buf, n.mins[k]);
            for (int k = 0; k < 3; ++k) append_le<i16>(nodes_buf, n.maxs[k]);
            append_le<u16>(nodes_buf, n.first_face);
            append_le<u16>(nodes_buf, n.num_faces);
        }
        write_lump(BspLumpType::Nodes, nodes_buf);

        // 6: TexInfo
        std::vector<u8> ti_buf;
        for (const auto& ti : texinfos_) {
            for (int k = 0; k < 4; ++k) append_le<f32>(ti_buf, ti.s[k]);
            for (int k = 0; k < 4; ++k) append_le<f32>(ti_buf, ti.t[k]);
            append_le<i32>(ti_buf, ti.miptex);
            append_le<i32>(ti_buf, ti.flags);
        }
        write_lump(BspLumpType::TexInfo, ti_buf);

        // 7: Faces
        std::vector<u8> face_buf;
        for (const auto& f : faces_) {
            append_le<u16>(face_buf, f.planenum);
            append_le<i16>(face_buf, f.side);
            append_le<i32>(face_buf, f.firstedge);
            append_le<i16>(face_buf, f.numedges);
            append_le<i16>(face_buf, f.texinfo);
            for (int k = 0; k < 4; ++k) face_buf.push_back(f.styles[k]);
            append_le<i32>(face_buf, f.lightofs);
        }
        write_lump(BspLumpType::Faces, face_buf);

        // 8: Lighting
        write_lump(BspLumpType::Lighting, lighting_);

        // 9: ClipNodes
        std::vector<u8> clip_buf;
        for (const auto& cn : clipnodes_) {
            append_le<i32>(clip_buf, cn.planenum);
            append_le<i16>(clip_buf, cn.children[0]);
            append_le<i16>(clip_buf, cn.children[1]);
        }
        write_lump(BspLumpType::ClipNodes, clip_buf);

        // 10: Leaves (28B dleaf_t)
        std::vector<u8> leaves_buf;
        for (const auto& lf : leaves_) {
            append_le<i32>(leaves_buf, lf.contents);
            append_le<i32>(leaves_buf, lf.vis_offset);
            for (int k = 0; k < 3; ++k) append_le<i16>(leaves_buf, lf.mins[k]);
            for (int k = 0; k < 3; ++k) append_le<i16>(leaves_buf, lf.maxs[k]);
            append_le<u16>(leaves_buf, lf.first_marksurface);
            append_le<u16>(leaves_buf, lf.num_marksurfaces);
            for (int k = 0; k < 4; ++k) leaves_buf.push_back(lf.ambient[k]);
        }
        write_lump(BspLumpType::Leaves, leaves_buf);

        // 11: MarkSurfaces (2B u16)
        std::vector<u8> ms_buf;
        for (u16 ms : marksurfaces_) append_le<u16>(ms_buf, ms);
        write_lump(BspLumpType::MarkSurfaces, ms_buf);

        // 12: Edges
        std::vector<u8> edge_buf;
        for (const auto& e : edges_) {
            append_le<u16>(edge_buf, e.first);
            append_le<u16>(edge_buf, e.second);
        }
        write_lump(BspLumpType::Edges, edge_buf);

        // 13: SurfEdges
        std::vector<u8> se_buf;
        for (i32 se : surfedges_) append_le<i32>(se_buf, se);
        write_lump(BspLumpType::SurfEdges, se_buf);

        // 14: Models (Model 0 = worldspawn)
        std::vector<u8> mod_buf;
        append_le<f32>(mod_buf, -512.0f); append_le<f32>(mod_buf, -512.0f); append_le<f32>(mod_buf, 0.0f);
        append_le<f32>(mod_buf,  512.0f); append_le<f32>(mod_buf,  512.0f); append_le<f32>(mod_buf, 320.0f);
        append_le<f32>(mod_buf, 0.0f);    append_le<f32>(mod_buf, 0.0f);    append_le<f32>(mod_buf, 0.0f);
        append_le<i32>(mod_buf, 0);          // headnode[0]
        append_le<i32>(mod_buf, head_hull1); // headnode[1] (standing 32x32x72)
        append_le<i32>(mod_buf, head_hull1); // headnode[2]
        append_le<i32>(mod_buf, head_hull3); // headnode[3] (crouching 32x32x36)
        append_le<i32>(mod_buf, 1);          // visleafs
        append_le<i32>(mod_buf, 0);          // firstface
        append_le<i32>(mod_buf, static_cast<i32>(faces_.size()));
        write_lump(BspLumpType::Models, mod_buf);

        return bsp;
    }

private:
    std::vector<PlaneRec> planes_;
    std::vector<Vec3> verts_;
    std::vector<std::pair<u16, u16>> edges_;
    std::vector<i32> surfedges_;
    std::vector<TexInfoRec> texinfos_;
    std::vector<FaceRec> faces_;
    std::vector<u8> lighting_;
    std::vector<ClipNodeRec> clipnodes_;
    std::vector<NodeRec> nodes_;
    std::vector<LeafRec> leaves_;
    std::vector<u16> marksurfaces_;
    std::vector<u8> visibility_;
};

} // namespace

std::vector<u8> generate_testchamber_bsp30() {
    BspBuilder b;

    // Embedded textures (indices 0..5)
    std::vector<std::vector<u8>> textures = {
        make_concrete_miptex(), // 0: BM_WALL01
        make_floor_miptex(),    // 1: BM_FLOOR01
        make_hazard_miptex(),   // 2: BM_HAZARD
        make_water_miptex(),    // 3: !WATER_POOL
        make_grate_miptex(),    // 4: {BM_GRATE
        make_sky_miptex()       // 5: SKY
    };

    // TexInfos for planar projections
    const i16 ti_wall_xz   = b.add_texinfo({1, 0, 0}, 0, {0, 0, -1}, 0, 0, 0);
    const i16 ti_wall_yz   = b.add_texinfo({0, 1, 0}, 0, {0, 0, -1}, 0, 0, 0);
    const i16 ti_floor_xy  = b.add_texinfo({1, 0, 0}, 0, {0, 1, 0},  0, 1, 0);
    const i16 ti_haz_xy    = b.add_texinfo({1, 0, 0}, 0, {0, 1, 0},  0, 2, 0);
    const i16 ti_haz_xz    = b.add_texinfo({1, 0, 0}, 0, {0, 0, -1}, 0, 2, 0);
    const i16 ti_haz_yz    = b.add_texinfo({0, 1, 0}, 0, {0, 0, -1}, 0, 2, 0);
    const i16 ti_water_xy  = b.add_texinfo({0.5f, 0, 0}, 0, {0, 0.5f, 0}, 0, 3, 1);
    const i16 ti_grate_yz  = b.add_texinfo({0, 1, 0}, 0, {0, 0, -1}, 0, 4, 0);
    const i16 ti_sky_xy    = b.add_texinfo({1, 0, 0}, 0, {0, 1, 0},  0, 5, 1);

    // Outer room interior: X in [-512, 512], Y in [-512, 512], Z in [0, 320]
    const Aabb room{-512.0f, -512.0f, 0.0f, 512.0f, 512.0f, 320.0f};

    // Floor (+Z facing inward)
    b.add_quad({-512, -512, 0}, {512, -512, 0}, {512, 512, 0}, {-512, 512, 0}, {0, 0, 1}, ti_floor_xy);
    // Sky ceiling (-Z facing inward)
    b.add_quad({-512, 512, 320}, {512, 512, 320}, {512, -512, 320}, {-512, -512, 320}, {0, 0, -1}, ti_sky_xy, true);
    // North wall (+Y = 512, normal -Y)
    b.add_quad({-512, 512, 0}, {512, 512, 0}, {512, 512, 320}, {-512, 512, 320}, {0, -1, 0}, ti_wall_xz);
    // South wall (-Y = -512, normal +Y)
    b.add_quad({512, -512, 0}, {-512, -512, 0}, {-512, -512, 320}, {512, -512, 320}, {0, 1, 0}, ti_wall_xz);
    // East wall (+X = 512, normal -X)
    b.add_quad({512, 512, 0}, {512, -512, 0}, {512, -512, 320}, {512, 512, 320}, {-1, 0, 0}, ti_wall_yz);
    // West wall (-X = -512, normal +X)
    b.add_quad({-512, -512, 0}, {-512, 512, 0}, {-512, 512, 320}, {-512, -512, 320}, {1, 0, 0}, ti_wall_yz);

    // 1. Central Jumpable Hazard Pedestal (X: [-72, 72], Y: [-72, 72], Z: [0, 36])
    const Aabb pedestal{-72.0f, -72.0f, 0.0f, 72.0f, 72.0f, 36.0f};
    b.add_box(pedestal, ti_haz_xy, ti_haz_xz, ti_haz_yz);

    // 2. Walkable 4-Step Staircase (16 units per step -> climbs smoothly with 18u STEPSIZE!)
    //    Located at X in [220, 480], ascending along +Y toward the raised balcony
    const Aabb step1{220.0f, -240.0f, 0.0f, 480.0f, -180.0f, 16.0f};
    const Aabb step2{220.0f, -180.0f, 0.0f, 480.0f, -120.0f, 32.0f};
    const Aabb step3{220.0f, -120.0f, 0.0f, 480.0f,  -60.0f, 48.0f};
    const Aabb balcony{220.0f, -60.0f, 0.0f, 480.0f,  360.0f, 64.0f};

    b.add_box(step1,   ti_floor_xy, ti_haz_xz,  ti_haz_yz);
    b.add_box(step2,   ti_floor_xy, ti_haz_xz,  ti_haz_yz);
    b.add_box(step3,   ti_floor_xy, ti_haz_xz,  ti_haz_yz);
    b.add_box(balcony, ti_floor_xy, ti_wall_xz, ti_wall_yz);

    // 3. Alpha-Cutout {BM_GRATE Railing along the balcony edge (both sides visible)
    b.add_quad({222, -40, 64}, {222, 340, 64}, {222, 340, 112}, {222, -40, 112}, {-1, 0, 0}, ti_grate_yz);
    b.add_quad({222, 340, 64}, {222, -40, 64}, {222, -40, 112}, {222, 340, 112}, {1, 0, 0}, ti_grate_yz);

    // 4. Animated !WATER_POOL cooling basin on the west side (X: [-460, -220], Y: [-180, 180], Z: 6)
    b.add_quad({-460, -180, 6}, {-220, -180, 6}, {-220, 180, 6}, {-460, 180, 6}, {0, 0, 1}, ti_water_xy, true);
    // Low hazard curb around water basin (visual accent)
    b.add_box({-472, -192, 0, -208, -180, 12}, ti_haz_xy, ti_haz_xz, ti_haz_yz);
    b.add_box({-472,  180, 0, -208,  192, 12}, ti_haz_xy, ti_haz_xz, ti_haz_yz);

    // Build exact ClipNode trees for Hull 1 (standing: ±16, ±16, ±36) and Hull 3 (crouching: ±16, ±16, ±18)
    auto build_hull_tree = [&](f32 hx, f32 hy, f32 hz) -> i32 {
        const i16 empty = kBspContentsEmpty;

        // East zone (X >= 220 - hx): staircase + balcony split cleanly along Y
        // Notice: stairs & balcony are contiguous along Y, so splitting at their step boundaries
        // gives exact stair step-up collision!
        const i16 balc_node = b.build_solid_box_subtree(balcony, hx, hy, hz, empty);
        const i16 st3_node  = b.build_solid_box_subtree(step3,   hx, hy, hz, empty);
        const i16 st2_node  = b.build_solid_box_subtree(step2,   hx, hy, hz, empty);
        const i16 st1_node  = b.build_solid_box_subtree(step1,   hx, hy, hz, empty);

        const i16 y_split_3 = b.add_clipnode({0, 1, 0}, -60.0f - hy,  balc_node, st3_node);
        const i16 y_split_2 = b.add_clipnode({0, 1, 0}, -120.0f - hy, y_split_3, st2_node);
        const i16 east_zone = b.add_clipnode({0, 1, 0}, -180.0f - hy, y_split_2, st1_node);

        // West/Center zone (X < 220 - hx): central jumpable pedestal
        const i16 ped_zone  = b.build_solid_box_subtree(pedestal, hx, hy, hz, empty);

        // Combine East vs Center zones at X = 180 (strictly between pedestal max_x+16=88 and stairs min_x-16=204)
        const i16 interior = b.add_clipnode({1, 0, 0}, 180.0f, east_zone, ped_zone);
        return b.wrap_room_bounds(room, hx, hy, hz, interior);
    };

    const i32 head_hull1 = build_hull_tree(16.0f, 16.0f, 36.0f);
    const i32 head_hull3 = build_hull_tree(16.0f, 16.0f, 18.0f);
    b.build_room_pvs(room);

    const std::string entities =
        "{\n"
        "\"classname\" \"worldspawn\"\n"
        "\"message\" \"GoldSrc Reborn Test Chamber\"\n"
        "\"skyname\" \"desert\"\n"
        "}\n"
        "{\n"
        "\"classname\" \"info_player_start\"\n"
        "\"origin\" \"0 -280 40\"\n"
        "\"angle\" \"90\"\n"
        "}\n";

    return b.serialize(entities, textures, head_hull1, head_hull3);
}

} // namespace gsr::formats
