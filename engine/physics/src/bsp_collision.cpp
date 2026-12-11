#include "gsr/physics/bsp_collision.hpp"

#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"

#include <algorithm>
#include <cstring>

namespace gsr::physics {

namespace {

constexpr f32 kDistEpsilon = 0.03125f; // Classic Quake/GoldSrc 1/32 unit epsilon
constexpr std::size_t kPlaneSize    = 20;
constexpr std::size_t kClipNodeSize = 8;
constexpr std::size_t kModelSize    = 64;

template <typename T>
T read_le(const u8* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(T));
    return v;
}

f32 plane_distance(Vec3 normal, f32 dist, i32 type, Vec3 p) noexcept {
    if (type >= 0 && type < 3) {
        if (type == 0) return p.x - dist;
        if (type == 1) return p.y - dist;
        return p.z - dist;
    }
    return math::dot(normal, p) - dist;
}

} // namespace

void BspCollisionWorld::clear() noexcept {
    valid_ = false;
    planes_.clear();
    clipnodes_.clear();
    for (int i = 0; i < 4; ++i) head_nodes_[i] = 0;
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

    // Model 0 headnode[0..3] sit at offset 36 inside dmodel_t
    for (int i = 0; i < 4; ++i) {
        head_nodes_[i] = read_le<i32>(models_raw.data() + 36 + i * 4);
    }

    valid_ = !clipnodes_.empty() &&
             head_nodes_[1] >= 0 &&
             static_cast<std::size_t>(head_nodes_[1]) < clipnodes_.size();
    return valid_;
}

i32 BspCollisionWorld::hull_point_contents(i32 node_num, Vec3 p) const noexcept {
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
        node_num = (d < 0.0f) ? node.children[1] : node.children[0];
    }
    return node_num;
}

i32 BspCollisionWorld::resolve_head_node(u32 hull_index) const noexcept {
    // Only hulls 1..3 index LUMP_CLIPNODES (headnode[0] indexes LUMP_NODES, not LUMP_CLIPNODES).
    const u32 h = (hull_index >= 1u && hull_index < 4u) ? hull_index : 1u;
    const i32 candidate = head_nodes_[h];
    if (candidate >= 0 && static_cast<std::size_t>(candidate) < clipnodes_.size()) {
        return candidate;
    }
    return head_nodes_[1];
}

i32 BspCollisionWorld::point_contents(Vec3 point_goldsrc, u32 hull_index) const noexcept {
    if (!valid_) return kContentsEmpty;
    return hull_point_contents(resolve_head_node(hull_index), point_goldsrc);
}

bool BspCollisionWorld::recursive_hull_check(
    i32 head_node,
    i32 node_num,
    f32 p1f,
    f32 p2f,
    Vec3 p1,
    Vec3 p2,
    TraceResult& trace,
    u32 depth
) const noexcept {
    constexpr u32 kMaxHullDepth = 2048u;
    if (depth >= kMaxHullDepth) {
        trace.start_solid = true;
        return false;
    }
    if (node_num < 0) {
        if (node_num != kContentsSolid) {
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

    if (t1 >= 0.0f && t2 >= 0.0f) {
        return recursive_hull_check(head_node, node.children[0], p1f, p2f, p1, p2, trace, depth + 1u);
    }
    if (t1 < 0.0f && t2 < 0.0f) {
        return recursive_hull_check(head_node, node.children[1], p1f, p2f, p1, p2, trace, depth + 1u);
    }

    f32 frac = 0.0f;
    const f32 denom = t1 - t2;
    if (std::abs(denom) > 1e-7f) {
        frac = (t1 < 0.0f) ? ((t1 + kDistEpsilon) / denom) : ((t1 - kDistEpsilon) / denom);
    }
    frac = std::clamp(frac, 0.0f, 1.0f);

    const f32 midf = p1f + (p2f - p1f) * frac;
    const Vec3 mid{
        p1.x + frac * (p2.x - p1.x),
        p1.y + frac * (p2.y - p1.y),
        p1.z + frac * (p2.z - p1.z)
    };

    const int side = (t1 < 0.0f) ? 1 : 0;

    // Trace near side first
    if (!recursive_hull_check(head_node, node.children[side], p1f, midf, p1, mid, trace, depth + 1u)) {
        return false;
    }

    // If far side is not solid at the split point, continue tracing across
    if (hull_point_contents(node.children[side ^ 1], mid) != kContentsSolid) {
        return recursive_hull_check(head_node, node.children[side ^ 1], midf, p2f, mid, p2, trace, depth + 1u);
    }

    if (trace.all_solid) {
        return false;
    }

    // Hit solid on the far side!
    if (side == 0) {
        trace.plane_normal = plane.normal;
        trace.plane_dist = plane.dist;
    } else {
        trace.plane_normal = {-plane.normal.x, -plane.normal.y, -plane.normal.z};
        trace.plane_dist = -plane.dist;
    }

    // Back off slightly if mid is still numerically inside solid in the active hull
    f32 adjusted_frac = frac;
    Vec3 adjusted_mid = mid;
    f32 adjusted_midf = midf;
    while (hull_point_contents(head_node, adjusted_mid) == kContentsSolid) {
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

TraceResult BspCollisionWorld::trace_hull(Vec3 start_goldsrc, Vec3 end_goldsrc, u32 hull_index) const noexcept {
    TraceResult trace{};
    trace.fraction = 1.0f;
    trace.all_solid = true;
    trace.end_pos = end_goldsrc;

    if (!valid_) {
        trace.all_solid = false;
        trace.in_open = true;
        return trace;
    }

    const i32 head_node = resolve_head_node(hull_index);
    recursive_hull_check(head_node, head_node, 0.0f, 1.0f, start_goldsrc, end_goldsrc, trace, 0u);

    if (trace.fraction == 1.0f) {
        trace.end_pos = end_goldsrc;
    }
    return trace;
}

} // namespace gsr::physics
