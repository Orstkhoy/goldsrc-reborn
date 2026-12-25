#include "gsr/physics/bsp_collision.hpp"

#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace gsr::physics {

namespace {

constexpr f32 kDistEpsilon = 0.03125f; // Classic Quake/GoldSrc 1/32 unit epsilon
constexpr int kMaxHullTraceDepth = 512;
constexpr std::size_t kPlaneSize    = 20;
constexpr std::size_t kNodeSize     = 24;
constexpr std::size_t kLeafSize     = 28;
constexpr std::size_t kClipNodeSize = 8;
constexpr std::size_t kModelSize    = 64;
constexpr std::size_t kVertexSize   = 12;
constexpr std::size_t kEdgeSize     = 4;
constexpr std::size_t kTexInfoSize  = 40;
constexpr std::size_t kFaceSize     = 20;

template <typename T>
T read_le(const u8* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(T));
    return v;
}

bool is_finite_vec3(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

f32 plane_distance(Vec3 normal, f32 dist, i32 type, Vec3 p) noexcept {
    if (type >= 0 && type < 3) {
        if (type == 0) return p.x - dist;
        if (type == 1) return p.y - dist;
        return p.z - dist;
    }
    return math::dot(normal, p) - dist;
}

Vec3 hull_half_extents(u32 hull_index) noexcept {
    if (hull_index == 0u) {
        return {0.0f, 0.0f, 0.0f};    // Hull 0: point trace
    }
    if (hull_index == 2u) {
        return {32.0f, 32.0f, 32.0f}; // Hull 2: large monster / big hull (64x64x64)
    }
    if (hull_index == 3u) {
        return {16.0f, 16.0f, 18.0f}; // Hull 3: crouching player (32x32x36)
    }
    return {16.0f, 16.0f, 36.0f};     // Hull 1: standing player (32x32x72)
}

Vec3 world_to_local_solid(const DynamicSolidBox& box, Vec3 w) noexcept {
    const bool has_yaw = std::abs(box.hull_yaw_radians) > 1e-4f;
    const f32 dx = w.x - box.hull_offset_goldsrc.x - box.hull_pivot_goldsrc.x;
    const f32 dy = w.y - box.hull_offset_goldsrc.y - box.hull_pivot_goldsrc.y;
    const f32 dz = w.z - box.hull_offset_goldsrc.z;
    if (!has_yaw) {
        return {dx + box.hull_pivot_goldsrc.x, dy + box.hull_pivot_goldsrc.y, dz};
    }
    const f32 cy = std::cos(box.hull_yaw_radians);
    const f32 sy = std::sin(box.hull_yaw_radians);
    return {
        box.hull_pivot_goldsrc.x + dx * cy + dy * sy,
        box.hull_pivot_goldsrc.y - dx * sy + dy * cy,
        dz
    };
}

bool point_in_aabb(Vec3 p, Vec3 mn, Vec3 mx) noexcept {
    return p.x >= mn.x && p.x <= mx.x &&
           p.y >= mn.y && p.y <= mx.y &&
           p.z >= mn.z && p.z <= mx.z;
}

bool aabb_overlaps(Vec3 a_min, Vec3 a_max, Vec3 b_min, Vec3 b_max) noexcept {
    return a_min.x <= b_max.x && a_max.x >= b_min.x &&
           a_min.y <= b_max.y && a_max.y >= b_min.y &&
           a_min.z <= b_max.z && a_max.z >= b_min.z;
}

bool point_in_convex_polygon_3d(Vec3 p, Vec3 normal, const Vec3* verts, u16 count) noexcept {
    if (count < 3u) return false;
    const f32 ax = std::abs(normal.x);
    const f32 ay = std::abs(normal.y);
    const f32 az = std::abs(normal.z);
    int u_axis = 0;
    int v_axis = 1;
    if (ax >= ay && ax >= az) {
        u_axis = 1;
        v_axis = 2;
    } else if (ay >= ax && ay >= az) {
        u_axis = 0;
        v_axis = 2;
    } else {
        u_axis = 0;
        v_axis = 1;
    }
    auto get_comp = [](Vec3 v, int axis) noexcept -> f32 {
        return (axis == 0) ? v.x : ((axis == 1) ? v.y : v.z);
    };
    const f32 pu = get_comp(p, u_axis);
    const f32 pv = get_comp(p, v_axis);
    bool has_pos = false;
    bool has_neg = false;
    for (u16 i = 0; i < count; ++i) {
        const Vec3 a = verts[i];
        const Vec3 b = verts[(i + 1u) % count];
        const f32 au = get_comp(a, u_axis);
        const f32 av = get_comp(a, v_axis);
        const f32 bu = get_comp(b, u_axis);
        const f32 bv = get_comp(b, v_axis);
        const f32 cross_2d = (bu - au) * (pv - av) - (bv - av) * (pu - au);
        if (cross_2d > 0.25f) has_pos = true;
        else if (cross_2d < -0.25f) has_neg = true;
        if (has_pos && has_neg) return false;
    }
    return true;
}

} // namespace

void BspCollisionWorld::clear() noexcept {
    valid_ = false;
    planes_.clear();
    clipnodes_.clear();
    miptex_names_.clear();
    face_poly_verts_.clear();
    surface_faces_.clear();
    model_face_spans_.clear();
    dynamic_solids_.clear();
    water_volumes_.clear();
    ladder_volumes_.clear();
    for (int i = 0; i < 4; ++i) head_nodes_[i] = 0;
    model_head_nodes_.clear();
}

void BspCollisionWorld::set_dynamic_solids(std::vector<DynamicSolidBox> solids) {
    dynamic_solids_ = std::move(solids);
}

void BspCollisionWorld::set_water_volumes(std::vector<VolumeBox> volumes) {
    water_volumes_ = std::move(volumes);
}

void BspCollisionWorld::set_ladder_volumes(std::vector<VolumeBox> volumes) {
    ladder_volumes_ = std::move(volumes);
}

Result<bool> BspCollisionWorld::load_from_bsp30(std::span<const u8> bsp_bytes) {
    clear();

    auto hdr_res = formats::parse_bsp30_header(bsp_bytes);
    if (!hdr_res) {
        return hdr_res.error();
    }
    const auto& hdr = hdr_res.value();

    auto lump = [&](formats::BspLumpType t) -> std::span<const u8> {
        const auto& l = hdr.lumps[static_cast<std::size_t>(t)];
        return bsp_bytes.subspan(static_cast<std::size_t>(l.offset), static_cast<std::size_t>(l.length));
    };

    const auto planes_raw = lump(formats::BspLumpType::Planes);
    const auto clips_raw  = lump(formats::BspLumpType::ClipNodes);
    const auto models_raw = lump(formats::BspLumpType::Models);

    if (planes_raw.size() < kPlaneSize || clips_raw.size() < kClipNodeSize || models_raw.size() < kModelSize) {
        return false; // Map has no clipnodes; caller will gracefully fall back to noclip
    }

    const std::size_t plane_count = planes_raw.size() / kPlaneSize;
    planes_.resize(plane_count);
    for (std::size_t i = 0; i < plane_count; ++i) {
        const u8* p = planes_raw.data() + i * kPlaneSize;
        planes_[i].normal = {read_le<f32>(p + 0), read_le<f32>(p + 4), read_le<f32>(p + 8)};
        planes_[i].dist   = read_le<f32>(p + 12);
        planes_[i].type   = read_le<i32>(p + 16);
    }

    const std::size_t clip_count = clips_raw.size() / kClipNodeSize;
    clipnodes_.resize(clip_count);
    for (std::size_t i = 0; i < clip_count; ++i) {
        const u8* c = clips_raw.data() + i * kClipNodeSize;
        clipnodes_[i].plane_num   = read_le<i32>(c + 0);
        clipnodes_[i].children[0] = read_le<i16>(c + 4);
        clipnodes_[i].children[1] = read_le<i16>(c + 6);
    }

    // Read headnode[0..3] (offset 36) and firstface/numfaces (offset 56/60) for all BSP models
    const std::size_t model_count = models_raw.size() / kModelSize;
    model_head_nodes_.resize(model_count);
    model_face_spans_.resize(model_count);
    for (std::size_t m = 0; m < model_count; ++m) {
        const u8* mp = models_raw.data() + m * kModelSize;
        for (int i = 0; i < 4; ++i) {
            model_head_nodes_[m][static_cast<std::size_t>(i)] = read_le<i32>(mp + 36 + i * 4);
        }
        const i32 ff = read_le<i32>(mp + 56);
        const i32 nf = read_le<i32>(mp + 60);
        if (ff >= 0 && nf > 0) {
            model_face_spans_[m] = {static_cast<u32>(ff), static_cast<u32>(nf)};
        }
    }
    for (int i = 0; i < 4; ++i) {
        head_nodes_[i] = model_head_nodes_[0][static_cast<std::size_t>(i)];
    }

    // Parse BSP Miptex names, TexInfo, Faces, SurfEdges, Edges, and Vertices for PM_TraceTexture
    const auto tex_raw       = lump(formats::BspLumpType::Textures);
    const auto verts_raw     = lump(formats::BspLumpType::Vertices);
    const auto texinfo_raw   = lump(formats::BspLumpType::TexInfo);
    const auto faces_raw     = lump(formats::BspLumpType::Faces);
    const auto edges_raw     = lump(formats::BspLumpType::Edges);
    const auto surfedges_raw = lump(formats::BspLumpType::SurfEdges);

    if (tex_raw.size() >= 4u) {
        const u32 num_miptex = read_le<u32>(tex_raw.data());
        if (num_miptex <= 16384u && tex_raw.size() >= 4u + static_cast<std::size_t>(num_miptex) * 4u) {
            miptex_names_.resize(num_miptex);
            for (u32 ti = 0; ti < num_miptex; ++ti) {
                const i32 ofs = read_le<i32>(tex_raw.data() + 4u + static_cast<std::size_t>(ti) * 4u);
                if (ofs >= 0 && static_cast<std::size_t>(ofs) + 16u <= tex_raw.size()) {
                    const char* nm = reinterpret_cast<const char*>(tex_raw.data() + static_cast<std::size_t>(ofs));
                    std::size_t len = 0;
                    while (len < 16u && nm[len] != '\0') ++len;
                    miptex_names_[ti].assign(nm, len);
                }
            }
        }
    }

    if (verts_raw.size() >= kVertexSize &&
        edges_raw.size() >= kEdgeSize &&
        surfedges_raw.size() >= 4u &&
        texinfo_raw.size() >= kTexInfoSize &&
        faces_raw.size() >= kFaceSize) {
        const std::size_t vert_count     = verts_raw.size() / kVertexSize;
        const std::size_t edge_count     = edges_raw.size() / kEdgeSize;
        const std::size_t surfedge_count = surfedges_raw.size() / 4u;
        const std::size_t texinfo_count  = texinfo_raw.size() / kTexInfoSize;
        const std::size_t face_count     = faces_raw.size() / kFaceSize;

        auto read_vert = [&](u32 vi) noexcept -> Vec3 {
            if (vi >= vert_count) return {};
            const u8* vp = verts_raw.data() + static_cast<std::size_t>(vi) * kVertexSize;
            return {read_le<f32>(vp + 0), read_le<f32>(vp + 4), read_le<f32>(vp + 8)};
        };

        surface_faces_.resize(face_count);
        face_poly_verts_.reserve(face_count * 4u);
        for (std::size_t fi = 0; fi < face_count; ++fi) {
            const u8* fp = faces_raw.data() + fi * kFaceSize;
            const i16 plane_id    = read_le<i16>(fp + 0);
            const i16 side        = read_le<i16>(fp + 2);
            const i32 first_sedge = read_le<i32>(fp + 4);
            const i16 num_sedges  = read_le<i16>(fp + 8);
            const i16 texinfo_id  = read_le<i16>(fp + 10);

            SurfaceFace sf{};
            sf.plane_num  = plane_id;
            sf.plane_back = (side != 0);
            if (texinfo_id >= 0 && static_cast<std::size_t>(texinfo_id) < texinfo_count) {
                const u8* tp = texinfo_raw.data() + static_cast<std::size_t>(texinfo_id) * kTexInfoSize;
                sf.miptex_index = read_le<i32>(tp + 32);
            }
            if (first_sedge >= 0 && num_sedges >= 3 &&
                static_cast<std::size_t>(first_sedge) + static_cast<std::size_t>(num_sedges) <= surfedge_count) {
                sf.first_vert = static_cast<u32>(face_poly_verts_.size());
                Vec3 fmin{1e9f, 1e9f, 1e9f};
                Vec3 fmax{-1e9f, -1e9f, -1e9f};
                u16 added = 0;
                for (i16 ei = 0; ei < num_sedges; ++ei) {
                    const i32 se = read_le<i32>(surfedges_raw.data() + static_cast<std::size_t>(first_sedge + ei) * 4u);
                    const std::size_t eidx = static_cast<std::size_t>(std::abs(se));
                    if (eidx >= edge_count) continue;
                    const u8* ep = edges_raw.data() + eidx * kEdgeSize;
                    const u16 v0 = read_le<u16>(ep + 0);
                    const u16 v1 = read_le<u16>(ep + 2);
                    const Vec3 v = read_vert((se >= 0) ? v0 : v1);
                    face_poly_verts_.push_back(v);
                    fmin.x = std::min(fmin.x, v.x - 0.5f);
                    fmin.y = std::min(fmin.y, v.y - 0.5f);
                    fmin.z = std::min(fmin.z, v.z - 0.5f);
                    fmax.x = std::max(fmax.x, v.x + 0.5f);
                    fmax.y = std::max(fmax.y, v.y + 0.5f);
                    fmax.z = std::max(fmax.z, v.z + 0.5f);
                    ++added;
                }
                sf.num_verts = added;
                sf.mins_g = fmin;
                sf.maxs_g = fmax;
            }
            surface_faces_[fi] = sf;
        }
    }

    // Build exact Hull 0 (point-ray) tree from BSP Lump 5 (Nodes) + Lump 10 (Leafs) when present,
    // so hitscan bullets and melee traces use exact zero-padding world geometry!
    bool hull0_built = false;
    const auto nodes_raw = lump(formats::BspLumpType::Nodes);
    const auto leafs_raw = lump(formats::BspLumpType::Leaves);
    if (nodes_raw.size() >= kNodeSize && leafs_raw.size() >= kLeafSize) {
        const std::size_t node_count = nodes_raw.size() / kNodeSize;
        const std::size_t leaf_count = leafs_raw.size() / kLeafSize;
        const std::size_t base_sz = clipnodes_.size();
        const i32 orig_h0 = head_nodes_[0];
        const std::size_t max_i32 = static_cast<std::size_t>(std::numeric_limits<i32>::max());
        if (orig_h0 >= 0 &&
            static_cast<std::size_t>(orig_h0) < node_count &&
            base_sz <= max_i32 &&
            node_count <= (max_i32 - base_sz)) {
            const i32 base = static_cast<i32>(base_sz);
            clipnodes_.resize(base_sz + node_count);
            for (std::size_t i = 0; i < node_count; ++i) {
                const u8* n = nodes_raw.data() + i * kNodeSize;
                ClipNode& cn = clipnodes_[base_sz + i];
                const u32 raw_plane = read_le<u32>(n + 0);
                cn.plane_num = (static_cast<std::size_t>(raw_plane) < planes_.size())
                                   ? static_cast<i32>(raw_plane)
                                   : -1;
                for (int k = 0; k < 2; ++k) {
                    const i16 ch = read_le<i16>(n + 4 + k * 2);
                    if (ch >= 0 && static_cast<std::size_t>(ch) < node_count) {
                        cn.children[k] = base + static_cast<i32>(ch);
                    } else if (ch < 0) {
                        const std::size_t leaf_idx = static_cast<std::size_t>(~ch);
                        if (leaf_idx < leaf_count) {
                            const i32 leaf_contents = read_le<i32>(leafs_raw.data() + leaf_idx * kLeafSize);
                            cn.children[k] = (leaf_contents < 0) ? leaf_contents : kContentsSolid;
                        } else {
                            cn.children[k] = kContentsSolid;
                        }
                    } else {
                        cn.children[k] = kContentsSolid;
                    }
                }
            }
            head_nodes_[0] = base + orig_h0;
            for (std::size_t m = 0; m < model_head_nodes_.size(); ++m) {
                const i32 mh0 = model_head_nodes_[m][0];
                if (mh0 >= 0 && static_cast<std::size_t>(mh0) < node_count) {
                    model_head_nodes_[m][0] = base + mh0;
                } else {
                    model_head_nodes_[m][0] = -1;
                }
            }
            hull0_built = true;
        }
    }
    if (!hull0_built) {
        const bool synthetic_clip_hull0 =
            nodes_raw.empty() && leafs_raw.empty() &&
            head_nodes_[0] >= 0 &&
            static_cast<std::size_t>(head_nodes_[0]) < clipnodes_.size() &&
            head_nodes_[0] != head_nodes_[1];
        if (!synthetic_clip_hull0) {
            head_nodes_[0] = -1;
        }
        for (std::size_t m = 0; m < model_head_nodes_.size(); ++m) {
            if (m == 0 && synthetic_clip_hull0) continue;
            model_head_nodes_[m][0] = -1;
        }
    }

    valid_ = !clipnodes_.empty() &&
             head_nodes_[1] >= 0 &&
             static_cast<std::size_t>(head_nodes_[1]) < clipnodes_.size();
    return valid_;
}

i32 BspCollisionWorld::hull_point_contents(i32 node_num, Vec3 p) const noexcept {
    if (!is_finite_vec3(p)) {
        return kContentsSolid;
    }
    int guard = 0;
    while (node_num >= 0) {
        if (++guard > 2048 || static_cast<std::size_t>(node_num) >= clipnodes_.size()) {
            return kContentsSolid;
        }
        const ClipNode& node = clipnodes_[static_cast<std::size_t>(node_num)];
        if (node.plane_num < 0 || static_cast<std::size_t>(node.plane_num) >= planes_.size()) {
            return kContentsSolid;
        }
        const Plane& plane = planes_[static_cast<std::size_t>(node.plane_num)];
        const f32 d = plane_distance(plane.normal, plane.dist, plane.type, p);
        if (!std::isfinite(d)) {
            return kContentsSolid;
        }
        node_num = (d < 0.0f) ? node.children[1] : node.children[0];
    }
    return node_num;
}

i32 BspCollisionWorld::point_contents(Vec3 point_goldsrc, u32 hull_index) const noexcept {
    if (!is_finite_vec3(point_goldsrc)) {
        return kContentsSolid;
    }
    if (valid_) {
        u32 h = 1u;
        if (hull_index == 0u && head_nodes_[0] >= 0 &&
            static_cast<std::size_t>(head_nodes_[0]) < clipnodes_.size()) {
            h = 0u;
        } else if (hull_index == 2u && head_nodes_[2] >= 0 &&
                   static_cast<std::size_t>(head_nodes_[2]) < clipnodes_.size()) {
            h = 2u;
        } else if (hull_index == 3u && head_nodes_[3] >= 0 &&
                   static_cast<std::size_t>(head_nodes_[3]) < clipnodes_.size()) {
            h = 3u;
        }
        const i32 c = hull_point_contents(head_nodes_[h], point_goldsrc);
        if (c != kContentsEmpty) {
            return c;
        }
    }
    if (!dynamic_solids_.empty()) {
        const Vec3 ext = hull_half_extents(hull_index);
        for (const auto& box : dynamic_solids_) {
            if (valid_ && box.model_index > 0u && box.model_index < model_head_nodes_.size()) {
                const auto& mh = model_head_nodes_[box.model_index];
                u32 h = 1u;
                if (hull_index == 0u && mh[0] >= 0 && static_cast<std::size_t>(mh[0]) < clipnodes_.size()) {
                    h = 0u;
                } else if (hull_index == 2u && mh[2] >= 0 && static_cast<std::size_t>(mh[2]) < clipnodes_.size()) {
                    h = 2u;
                } else if (hull_index == 3u && mh[3] >= 0 && static_cast<std::size_t>(mh[3]) < clipnodes_.size()) {
                    h = 3u;
                }
                const i32 head = mh[h];
                if (head >= 0 && head != head_nodes_[h] && static_cast<std::size_t>(head) < clipnodes_.size()) {
                    const Vec3 local_p = world_to_local_solid(box, point_goldsrc);
                    const i32 c = hull_point_contents(head, local_p);
                    if (c != kContentsEmpty) {
                        return c;
                    }
                    continue;
                }
            }

            const Vec3 mn{box.mins_goldsrc.x - ext.x, box.mins_goldsrc.y - ext.y, box.mins_goldsrc.z - ext.z};
            const Vec3 mx{box.maxs_goldsrc.x + ext.x, box.maxs_goldsrc.y + ext.y, box.maxs_goldsrc.z + ext.z};
            if (point_in_aabb(point_goldsrc, mn, mx)) {
                return kContentsSolid;
            }
        }
    }
    for (const auto& wv : water_volumes_) {
        if (point_in_aabb(point_goldsrc, wv.mins_goldsrc, wv.maxs_goldsrc)) {
            return wv.contents;
        }
    }
    return kContentsEmpty;
}

i32 BspCollisionWorld::water_contents_at(Vec3 point_goldsrc) const noexcept {
    if (!is_finite_vec3(point_goldsrc)) {
        return kContentsEmpty;
    }
    for (const auto& wv : water_volumes_) {
        if (point_in_aabb(point_goldsrc, wv.mins_goldsrc, wv.maxs_goldsrc)) {
            if (wv.contents == kContentsWater ||
                wv.contents == kContentsSlime ||
                wv.contents == kContentsLava) {
                return wv.contents;
            }
        }
    }
    if (valid_) {
        const i32 water_head = (head_nodes_[0] >= 0 &&
                                static_cast<std::size_t>(head_nodes_[0]) < clipnodes_.size())
                                   ? head_nodes_[0]
                                   : head_nodes_[1];
        const i32 c = hull_point_contents(water_head, point_goldsrc);
        if (c == kContentsWater || c == kContentsSlime || c == kContentsLava) {
            return c;
        }
    }
    return kContentsEmpty;
}

bool BspCollisionWorld::is_in_water(Vec3 point_goldsrc) const noexcept {
    return water_contents_at(point_goldsrc) != kContentsEmpty;
}

bool BspCollisionWorld::is_touching_ladder(Vec3 origin_goldsrc, u32 hull_index) const noexcept {
    Vec3 unused{};
    return find_ladder_normal(origin_goldsrc, hull_index, unused);
}

bool BspCollisionWorld::find_ladder_normal(Vec3 origin_goldsrc, u32 hull_index, Vec3& out_normal) const noexcept {
    if (ladder_volumes_.empty() || !is_finite_vec3(origin_goldsrc)) return false;
    const Vec3 ext = hull_half_extents(hull_index);
    // Slightly pad horizontally by 3 units so walking against a ladder face catches smoothly
    const Vec3 pmin{origin_goldsrc.x - ext.x - 3.0f, origin_goldsrc.y - ext.y - 3.0f, origin_goldsrc.z - ext.z};
    const Vec3 pmax{origin_goldsrc.x + ext.x + 3.0f, origin_goldsrc.y + ext.y + 3.0f, origin_goldsrc.z + ext.z};
    for (const auto& lv : ladder_volumes_) {
        if (!aabb_overlaps(pmin, pmax, lv.mins_goldsrc, lv.maxs_goldsrc)) {
            continue;
        }
        const f32 cx = std::clamp(origin_goldsrc.x, lv.mins_goldsrc.x, lv.maxs_goldsrc.x);
        const f32 cy = std::clamp(origin_goldsrc.y, lv.mins_goldsrc.y, lv.maxs_goldsrc.y);
        f32 dx = origin_goldsrc.x - cx;
        f32 dy = origin_goldsrc.y - cy;
        f32 len2 = dx * dx + dy * dy;
        if (len2 < 1e-6f) {
            const f32 mid_x = 0.5f * (lv.mins_goldsrc.x + lv.maxs_goldsrc.x);
            const f32 mid_y = 0.5f * (lv.mins_goldsrc.y + lv.maxs_goldsrc.y);
            dx = origin_goldsrc.x - mid_x;
            dy = origin_goldsrc.y - mid_y;
            len2 = dx * dx + dy * dy;
        }
        if (len2 >= 1e-6f) {
            const f32 inv = 1.0f / std::sqrt(len2);
            out_normal = {dx * inv, dy * inv, 0.0f};
        } else {
            out_normal = {0.0f, 0.0f, 0.0f};
        }
        return true;
    }
    return false;
}

bool BspCollisionWorld::recursive_hull_check(
    i32 hull_head,
    i32 node_num,
    f32 p1f,
    f32 p2f,
    Vec3 p1,
    Vec3 p2,
    TraceResult& trace,
    int depth,
    bool sky_is_solid
) const noexcept {
    const auto is_solid_contents = [sky_is_solid](i32 c) noexcept {
        return c == kContentsSolid || (sky_is_solid && c == kContentsSky);
    };
    if (!std::isfinite(p1f) || !std::isfinite(p2f) ||
        !is_finite_vec3(p1) || !is_finite_vec3(p2)) {
        return false;
    }

    if (depth >= kMaxHullTraceDepth) {
        if (!trace.all_solid && p1f < trace.fraction) {
            trace.fraction = p1f;
            trace.end_pos = p1;
        }
        return false;
    }

    if (node_num < 0) {
        if (!is_solid_contents(node_num)) {
            trace.all_solid = false;
            if (node_num == kContentsEmpty) {
                trace.in_open = true;
            } else {
                trace.in_water = true;
            }
        } else {
            trace.start_solid = true;
        }
        return true;
    }

    if (static_cast<std::size_t>(node_num) >= clipnodes_.size()) {
        return true;
    }

    const ClipNode& node = clipnodes_[static_cast<std::size_t>(node_num)];
    if (node.plane_num < 0 || static_cast<std::size_t>(node.plane_num) >= planes_.size()) {
        return true;
    }
    const Plane& plane = planes_[static_cast<std::size_t>(node.plane_num)];

    const f32 t1 = plane_distance(plane.normal, plane.dist, plane.type, p1);
    const f32 t2 = plane_distance(plane.normal, plane.dist, plane.type, p2);
    if (!std::isfinite(t1) || !std::isfinite(t2)) {
        return false;
    }

    if (t1 >= 0.0f && t2 >= 0.0f) {
        return recursive_hull_check(hull_head, node.children[0], p1f, p2f, p1, p2, trace, depth + 1, sky_is_solid);
    }
    if (t1 < 0.0f && t2 < 0.0f) {
        return recursive_hull_check(hull_head, node.children[1], p1f, p2f, p1, p2, trace, depth + 1, sky_is_solid);
    }

    f32 frac = 0.0f;
    const f32 denom = t1 - t2;
    if (std::abs(denom) > 1e-7f) {
        frac = (t1 < 0.0f) ? ((t1 + kDistEpsilon) / denom) : ((t1 - kDistEpsilon) / denom);
    }
    if (!std::isfinite(frac)) {
        return false;
    }
    frac = std::clamp(frac, 0.0f, 1.0f);

    const f32 midf = p1f + (p2f - p1f) * frac;
    const Vec3 mid{
        p1.x + frac * (p2.x - p1.x),
        p1.y + frac * (p2.y - p1.y),
        p1.z + frac * (p2.z - p1.z)
    };
    if (!std::isfinite(midf) || !is_finite_vec3(mid)) {
        return false;
    }

    const int side = (t1 < 0.0f) ? 1 : 0;

    if (!recursive_hull_check(hull_head, node.children[side], p1f, midf, p1, mid, trace, depth + 1, sky_is_solid)) {
        return false;
    }

    if (!is_solid_contents(hull_point_contents(node.children[side ^ 1], mid))) {
        return recursive_hull_check(hull_head, node.children[side ^ 1], midf, p2f, mid, p2, trace, depth + 1, sky_is_solid);
    }

    if (trace.all_solid) {
        return false;
    }

    if (side == 0) {
        trace.plane_normal = plane.normal;
        trace.plane_dist = plane.dist;
    } else {
        trace.plane_normal = {-plane.normal.x, -plane.normal.y, -plane.normal.z};
        trace.plane_dist = -plane.dist;
    }

    f32 adjusted_frac = frac;
    Vec3 adjusted_mid = mid;
    f32 adjusted_midf = midf;
    while (is_solid_contents(hull_point_contents(hull_head, adjusted_mid))) {
        adjusted_frac -= 0.05f;
        if (adjusted_frac < 0.0f) {
            trace.fraction = midf;
            trace.end_pos = mid;
            return false;
        }
        adjusted_midf = p1f + (p2f - p1f) * adjusted_frac;
        adjusted_mid = {
            p1.x + adjusted_frac * (p2.x - p1.x),
            p1.y + adjusted_frac * (p2.y - p1.y),
            p1.z + adjusted_frac * (p2.z - p1.z)
        };
    }

    trace.fraction = adjusted_midf;
    trace.end_pos = adjusted_mid;
    return false;
}

bool BspCollisionWorld::hull_inside_solid(
    Vec3 origin_goldsrc,
    u32 hull_index,
    const DynamicSolidBox& solid
) const noexcept {
    TraceResult trace{};
    trace_dynamic_solids({&solid, 1u}, origin_goldsrc, origin_goldsrc, hull_index, trace);
    return trace.start_solid || trace.all_solid;
}

void BspCollisionWorld::trace_dynamic_solids(
    std::span<const DynamicSolidBox> solids,
    Vec3 start_g,
    Vec3 end_g,
    u32 hull_index,
    TraceResult& trace,
    i32 ignored_entity_id
) const noexcept {
    if (trace.all_solid || solids.empty()) return;

    const Vec3 ext = hull_half_extents(hull_index);
    const Vec3 delta{end_g.x - start_g.x, end_g.y - start_g.y, end_g.z - start_g.z};
    const f32 seg_len = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);

    const Vec3 cur_end{
        start_g.x + delta.x * trace.fraction,
        start_g.y + delta.y * trace.fraction,
        start_g.z + delta.z * trace.fraction
    };
    const Vec3 sweep_min{
        std::min(start_g.x, cur_end.x) - ext.x - 2.0f,
        std::min(start_g.y, cur_end.y) - ext.y - 2.0f,
        std::min(start_g.z, cur_end.z) - ext.z - 2.0f
    };
    const Vec3 sweep_max{
        std::max(start_g.x, cur_end.x) + ext.x + 2.0f,
        std::max(start_g.y, cur_end.y) + ext.y + 2.0f,
        std::max(start_g.z, cur_end.z) + ext.z + 2.0f
    };

    for (const auto& box : solids) {
        if (box.entity_id == ignored_entity_id) continue;
        if (sweep_max.x < box.mins_goldsrc.x || sweep_min.x > box.maxs_goldsrc.x ||
            sweep_max.y < box.mins_goldsrc.y || sweep_min.y > box.maxs_goldsrc.y ||
            sweep_max.z < box.mins_goldsrc.z || sweep_min.z > box.maxs_goldsrc.z) {
            continue;
        }
        // Prefer exact BSP submodel clip hulls (handles hollow entities like func_tracktrain)
        if (valid_ && box.model_index > 0u && box.model_index < model_head_nodes_.size()) {
            const auto& mh = model_head_nodes_[box.model_index];
            u32 h = 1u;
            if (hull_index == 0u && mh[0] >= 0 && static_cast<std::size_t>(mh[0]) < clipnodes_.size()) {
                h = 0u;
            } else if (hull_index == 2u && mh[2] >= 0 && static_cast<std::size_t>(mh[2]) < clipnodes_.size()) {
                h = 2u;
            } else if (hull_index == 3u && mh[3] >= 0 && static_cast<std::size_t>(mh[3]) < clipnodes_.size()) {
                h = 3u;
            }
            const i32 head = mh[h];
            if (head >= 0 && head != head_nodes_[h] && static_cast<std::size_t>(head) < clipnodes_.size()) {
                const bool has_yaw = std::abs(box.hull_yaw_radians) > 1e-4f;
                const f32 cy = has_yaw ? std::cos(box.hull_yaw_radians) : 1.0f;
                const f32 sy = has_yaw ? std::sin(box.hull_yaw_radians) : 0.0f;
                auto world_to_local = [&](Vec3 w) -> Vec3 {
                    const f32 dx = w.x - box.hull_offset_goldsrc.x - box.hull_pivot_goldsrc.x;
                    const f32 dy = w.y - box.hull_offset_goldsrc.y - box.hull_pivot_goldsrc.y;
                    const f32 dz = w.z - box.hull_offset_goldsrc.z;
                    if (!has_yaw) {
                        return {dx + box.hull_pivot_goldsrc.x, dy + box.hull_pivot_goldsrc.y, dz};
                    }
                    return {
                        box.hull_pivot_goldsrc.x + dx * cy + dy * sy,
                        box.hull_pivot_goldsrc.y - dx * sy + dy * cy,
                        dz
                    };
                };
                auto local_to_world = [&](Vec3 l) -> Vec3 {
                    if (!has_yaw) {
                        return {
                            l.x + box.hull_offset_goldsrc.x,
                            l.y + box.hull_offset_goldsrc.y,
                            l.z + box.hull_offset_goldsrc.z
                        };
                    }
                    const f32 rx = l.x - box.hull_pivot_goldsrc.x;
                    const f32 ry = l.y - box.hull_pivot_goldsrc.y;
                    return {
                        box.hull_pivot_goldsrc.x + rx * cy - ry * sy + box.hull_offset_goldsrc.x,
                        box.hull_pivot_goldsrc.y + rx * sy + ry * cy + box.hull_offset_goldsrc.y,
                        l.z + box.hull_offset_goldsrc.z
                    };
                };
                const Vec3 start_local = world_to_local(start_g);
                const Vec3 end_local = world_to_local(end_g);
                TraceResult sub{};
                sub.fraction = 1.0f;
                sub.all_solid = true;
                sub.end_pos = end_local;
                recursive_hull_check(head, head, 0.0f, 1.0f, start_local, end_local, sub, 0, hull_index == 0u);
                if (sub.all_solid) {
                    trace.all_solid = true;
                    trace.start_solid = true;
                    trace.fraction = 0.0f;
                    trace.end_pos = start_g;
                    trace.hit_entity_id = box.entity_id;
                    return;
                }
                trace.start_solid = trace.start_solid || sub.start_solid;
                if (sub.fraction < trace.fraction) {
                    trace.fraction = sub.fraction;
                    trace.end_pos = local_to_world(sub.end_pos);
                    trace.plane_normal = has_yaw
                        ? Vec3{
                              sub.plane_normal.x * cy - sub.plane_normal.y * sy,
                              sub.plane_normal.x * sy + sub.plane_normal.y * cy,
                              sub.plane_normal.z
                          }
                        : sub.plane_normal;
                    trace.plane_dist = math::dot(trace.plane_normal, trace.end_pos);
                    trace.all_solid = false;
                    trace.hit_entity_id = box.entity_id;
                }
                continue;
            }
        }

        const Vec3 mn{box.mins_goldsrc.x - ext.x, box.mins_goldsrc.y - ext.y, box.mins_goldsrc.z - ext.z};
        const Vec3 mx{box.maxs_goldsrc.x + ext.x, box.maxs_goldsrc.y + ext.y, box.maxs_goldsrc.z + ext.z};

        // Check start inside box
        if (start_g.x > mn.x && start_g.x < mx.x &&
            start_g.y > mn.y && start_g.y < mx.y &&
            start_g.z > mn.z && start_g.z < mx.z) {
            trace.start_solid = true;
            if (end_g.x > mn.x && end_g.x < mx.x &&
                end_g.y > mn.y && end_g.y < mx.y &&
                end_g.z > mn.z && end_g.z < mx.z) {
                trace.all_solid = true;
                const f32 dists[6] = {
                    start_g.x - mn.x, mx.x - start_g.x,
                    start_g.y - mn.y, mx.y - start_g.y,
                    start_g.z - mn.z, mx.z - start_g.z
                };
                const Vec3 normals[6] = {
                    {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                    {0.0f, -1.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                    {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 1.0f}
                };
                int best = 0;
                for (int k = 1; k < 6; ++k) {
                    if (dists[k] < dists[best]) best = k;
                }
                trace.plane_normal = normals[best];
                trace.plane_dist = math::dot(trace.plane_normal, start_g);
                trace.fraction = 0.0f;
                trace.end_pos = start_g;
                trace.hit_entity_id = box.entity_id;
                return;
            }
            continue;
        }

        if (seg_len < 1e-6f) continue;

        f32 t_enter = -1.0f;
        f32 t_exit = 1.0f;
        Vec3 hit_normal{0.0f, 0.0f, 0.0f};
        int hit_axis = -1;
        bool miss = false;

        const f32 s_arr[3] = {start_g.x, start_g.y, start_g.z};
        const f32 d_arr[3] = {delta.x, delta.y, delta.z};
        const f32 mn_arr[3] = {mn.x, mn.y, mn.z};
        const f32 mx_arr[3] = {mx.x, mx.y, mx.z};

        for (int axis = 0; axis < 3; ++axis) {
            if (std::abs(d_arr[axis]) < 1e-7f) {
                if (s_arr[axis] <= mn_arr[axis] || s_arr[axis] >= mx_arr[axis]) {
                    miss = true;
                    break;
                }
            } else {
                const f32 inv_d = 1.0f / d_arr[axis];
                f32 t0 = (mn_arr[axis] - s_arr[axis]) * inv_d;
                f32 t1 = (mx_arr[axis] - s_arr[axis]) * inv_d;
                f32 n_sign = -1.0f;
                if (t0 > t1) {
                    std::swap(t0, t1);
                    n_sign = 1.0f;
                }
                if (t0 > t_enter) {
                    t_enter = t0;
                    hit_axis = axis;
                    hit_normal = {0.0f, 0.0f, 0.0f};
                    if (axis == 0) hit_normal.x = n_sign;
                    else if (axis == 1) hit_normal.y = n_sign;
                    else hit_normal.z = n_sign;
                }
                t_exit = std::min(t_exit, t1);
                if (t_enter > t_exit) {
                    miss = true;
                    break;
                }
            }
        }

        if (!miss && t_enter >= 0.0f && t_enter <= t_exit && t_enter < trace.fraction) {
            const f32 backoff = (hit_axis >= 0 && std::abs(d_arr[hit_axis]) > 1e-7f)
                                    ? (kDistEpsilon / std::abs(d_arr[hit_axis]))
                                    : (kDistEpsilon / seg_len);
            const f32 hit_frac = std::clamp(t_enter - backoff, 0.0f, 1.0f);
            trace.fraction = hit_frac;
            trace.end_pos = {
                start_g.x + delta.x * hit_frac,
                start_g.y + delta.y * hit_frac,
                start_g.z + delta.z * hit_frac
            };
            trace.plane_normal = hit_normal;
            trace.plane_dist = math::dot(trace.plane_normal, trace.end_pos);
            trace.all_solid = false;
            trace.hit_entity_id = box.entity_id;
        }
    }
}

TraceResult BspCollisionWorld::trace_hull(Vec3 start_goldsrc, Vec3 end_goldsrc, u32 hull_index) const noexcept {
    return trace_hull_ignoring(start_goldsrc, end_goldsrc, hull_index, kIgnoreNothing);
}

TraceResult BspCollisionWorld::trace_hull_ignoring(
    Vec3 start_goldsrc, Vec3 end_goldsrc, u32 hull_index, i32 ignored_entity_id
) const noexcept {
    TraceResult trace{};
    if (!is_finite_vec3(start_goldsrc) || !is_finite_vec3(end_goldsrc)) {
        trace.all_solid = true;
        trace.start_solid = true;
        trace.fraction = 0.0f;
        trace.end_pos = is_finite_vec3(start_goldsrc) ? start_goldsrc : Vec3{0.0f, 0.0f, 0.0f};
        return trace;
    }

    trace.fraction = 1.0f;
    trace.all_solid = true;
    trace.end_pos = end_goldsrc;

    if (!valid_) {
        trace.all_solid = false;
        trace.in_open = true;
        trace_dynamic_solids(dynamic_solids_, start_goldsrc, end_goldsrc, hull_index, trace, ignored_entity_id);
        return trace;
    }

    u32 h = 1u;
    if (hull_index == 0u && head_nodes_[0] >= 0 &&
        static_cast<std::size_t>(head_nodes_[0]) < clipnodes_.size()) {
        h = 0u;
    } else if (hull_index == 2u && head_nodes_[2] >= 0 &&
               static_cast<std::size_t>(head_nodes_[2]) < clipnodes_.size()) {
        h = 2u;
    } else if (hull_index == 3u && head_nodes_[3] >= 0 &&
               static_cast<std::size_t>(head_nodes_[3]) < clipnodes_.size()) {
        h = 3u;
    }

    recursive_hull_check(head_nodes_[h], head_nodes_[h], 0.0f, 1.0f, start_goldsrc, end_goldsrc, trace, 0, hull_index == 0u);

    if (trace.all_solid) {
        trace.start_solid = true;
        trace.fraction = 0.0f;
        trace.end_pos = start_goldsrc;
    } else if (trace.fraction == 1.0f) {
        trace.end_pos = end_goldsrc;
    }

    trace_dynamic_solids(dynamic_solids_, start_goldsrc, end_goldsrc, hull_index, trace, ignored_entity_id);
    return trace;
}

i32 BspCollisionWorld::raycast_model_faces(
    u32 model_index,
    Vec3 local_start_g,
    Vec3 local_end_g,
    f32& io_best_t
) const noexcept {
    if (model_index >= model_face_spans_.size() || surface_faces_.empty()) {
        return -1;
    }
    const ModelFaceSpan span = model_face_spans_[model_index];
    if (span.num_faces == 0u || span.first_face >= surface_faces_.size()) {
        return -1;
    }
    const u32 end_face = std::min<u32>(
        static_cast<u32>(surface_faces_.size()),
        span.first_face + span.num_faces
    );

    const Vec3 seg_end{
        local_start_g.x + (local_end_g.x - local_start_g.x) * io_best_t,
        local_start_g.y + (local_end_g.y - local_start_g.y) * io_best_t,
        local_start_g.z + (local_end_g.z - local_start_g.z) * io_best_t
    };
    const Vec3 rmin{
        std::min(local_start_g.x, seg_end.x) - 1.0f,
        std::min(local_start_g.y, seg_end.y) - 1.0f,
        std::min(local_start_g.z, seg_end.z) - 1.0f
    };
    const Vec3 rmax{
        std::max(local_start_g.x, seg_end.x) + 1.0f,
        std::max(local_start_g.y, seg_end.y) + 1.0f,
        std::max(local_start_g.z, seg_end.z) + 1.0f
    };

    i32 best_miptex = -1;
    for (u32 fi = span.first_face; fi < end_face; ++fi) {
        const SurfaceFace& sf = surface_faces_[fi];
        if (sf.num_verts < 3u || sf.plane_num < 0 ||
            static_cast<std::size_t>(sf.plane_num) >= planes_.size() ||
            static_cast<std::size_t>(sf.first_vert) + sf.num_verts > face_poly_verts_.size()) {
            continue;
        }
        if (!aabb_overlaps(rmin, rmax, sf.mins_g, sf.maxs_g)) {
            continue;
        }
        const Plane& pl = planes_[static_cast<std::size_t>(sf.plane_num)];
        const Vec3 normal = sf.plane_back
            ? Vec3{-pl.normal.x, -pl.normal.y, -pl.normal.z}
            : pl.normal;
        const f32 dist = sf.plane_back ? -pl.dist : pl.dist;

        const f32 d0 = math::dot(normal, local_start_g) - dist;
        const f32 d1 = math::dot(normal, local_end_g) - dist;
        // Front-facing ray crossing from front (>= -0.1) to behind (<= 0.1)
        if (d0 < -0.1f || d1 > 0.1f || (d0 - d1) <= 1e-5f) {
            continue;
        }
        const f32 t = std::clamp(d0 / (d0 - d1), 0.0f, 1.0f);
        if (t >= io_best_t) {
            continue;
        }
        const Vec3 hit_p{
            local_start_g.x + (local_end_g.x - local_start_g.x) * t,
            local_start_g.y + (local_end_g.y - local_start_g.y) * t,
            local_start_g.z + (local_end_g.z - local_start_g.z) * t
        };
        if (!point_in_convex_polygon_3d(hit_p, normal, &face_poly_verts_[sf.first_vert], sf.num_verts)) {
            continue;
        }
        io_best_t = t;
        best_miptex = sf.miptex_index;
    }
    return best_miptex;
}

std::string BspCollisionWorld::trace_texture(Vec3 start_goldsrc, Vec3 end_goldsrc) const noexcept {
    if (!is_finite_vec3(start_goldsrc) || !is_finite_vec3(end_goldsrc) ||
        surface_faces_.empty() || miptex_names_.empty()) {
        return {};
    }

    f32 best_t = 1.0001f;
    i32 best_miptex = raycast_model_faces(0u, start_goldsrc, end_goldsrc, best_t);

    const Vec3 rmin{
        std::min(start_goldsrc.x, end_goldsrc.x) - 2.0f,
        std::min(start_goldsrc.y, end_goldsrc.y) - 2.0f,
        std::min(start_goldsrc.z, end_goldsrc.z) - 2.0f
    };
    const Vec3 rmax{
        std::max(start_goldsrc.x, end_goldsrc.x) + 2.0f,
        std::max(start_goldsrc.y, end_goldsrc.y) + 2.0f,
        std::max(start_goldsrc.z, end_goldsrc.z) + 2.0f
    };

    for (const auto& box : dynamic_solids_) {
        if (box.model_index == 0u || box.model_index >= model_face_spans_.size()) {
            continue;
        }
        if (!aabb_overlaps(rmin, rmax, box.mins_goldsrc, box.maxs_goldsrc)) {
            continue;
        }
        const Vec3 ls = world_to_local_solid(box, start_goldsrc);
        const Vec3 le = world_to_local_solid(box, end_goldsrc);
        f32 sub_t = best_t;
        const i32 sub_mip = raycast_model_faces(box.model_index, ls, le, sub_t);
        if (sub_mip >= 0 && sub_t < best_t) {
            best_t = sub_t;
            best_miptex = sub_mip;
        }
    }

    if (best_miptex < 0 || static_cast<std::size_t>(best_miptex) >= miptex_names_.size()) {
        return {};
    }
    const std::string& name = miptex_names_[static_cast<std::size_t>(best_miptex)];
    if (name.size() >= 3u &&
        (name[0] == 's' || name[0] == 'S') &&
        (name[1] == 'k' || name[1] == 'K') &&
        (name[2] == 'y' || name[2] == 'Y')) {
        return {};
    }
    return name;
}

bool BspCollisionWorld::trace_wall_exit_goldsrc(
    Vec3 entry_pos_goldsrc,
    Vec3 dir_goldsrc,
    f32 max_thickness,
    Vec3& out_exit_pos_goldsrc,
    Vec3& out_exit_normal_goldsrc,
    f32& out_thickness
) const noexcept {
    if (!is_finite_vec3(entry_pos_goldsrc) || !is_finite_vec3(dir_goldsrc) || max_thickness <= 1.0f) {
        return false;
    }
    const f32 dlen = std::sqrt(dir_goldsrc.x * dir_goldsrc.x + dir_goldsrc.y * dir_goldsrc.y + dir_goldsrc.z * dir_goldsrc.z);
    if (dlen < 1e-5f) {
        return false;
    }
    const Vec3 dir{dir_goldsrc.x / dlen, dir_goldsrc.y / dlen, dir_goldsrc.z / dlen};
    constexpr f32 kStep = 4.0f;
    const f32 limit = std::clamp(max_thickness, 4.0f, 192.0f);

    bool entered_solid = false;
    for (f32 dist = kStep; dist <= limit + 0.01f; dist += kStep) {
        const Vec3 probe{
            entry_pos_goldsrc.x + dir.x * dist,
            entry_pos_goldsrc.y + dir.y * dist,
            entry_pos_goldsrc.z + dir.z * dist
        };
        const i32 c = point_contents(probe, 0u);
        if (c == kContentsSky) {
            return false;
        }
        if (c == kContentsSolid) {
            entered_solid = true;
            continue;
        }
        // Emerged into open air or water! Trace backward from `probe` to `entry_pos_goldsrc` to find exact exit plane.
        const TraceResult back_tr = trace_hull(probe, entry_pos_goldsrc, 0u);
        if (!entered_solid && back_tr.fraction >= 1.0f) {
            // Very thin (< 4u) sheet/pane (e.g. glass or vent grate)
            out_exit_pos_goldsrc = probe;
            out_exit_normal_goldsrc = dir;
            out_thickness = dist;
            return true;
        }
        if (!back_tr.all_solid && back_tr.fraction < 1.0f) {
            out_exit_pos_goldsrc = {
                back_tr.end_pos.x + dir.x * 0.5f,
                back_tr.end_pos.y + dir.y * 0.5f,
                back_tr.end_pos.z + dir.z * 0.5f
            };
            out_exit_normal_goldsrc = (math::dot(back_tr.plane_normal, back_tr.plane_normal) > 1e-4f)
                ? back_tr.plane_normal
                : dir;
            const Vec3 diff{
                out_exit_pos_goldsrc.x - entry_pos_goldsrc.x,
                out_exit_pos_goldsrc.y - entry_pos_goldsrc.y,
                out_exit_pos_goldsrc.z - entry_pos_goldsrc.z
            };
            out_thickness = std::max(1.0f, std::sqrt(diff.x * diff.x + diff.y * diff.y + diff.z * diff.z));
            return out_thickness <= limit + kStep;
        }
        out_exit_pos_goldsrc = probe;
        out_exit_normal_goldsrc = dir;
        out_thickness = dist;
        return true;
    }
    return false;
}

} // namespace gsr::physics
