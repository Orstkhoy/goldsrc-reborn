#include "gsr/ai/nav_graph.hpp"
#include "gsr/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <queue>
#include <tuple>
#include <unordered_map>

namespace gsr::ai {

namespace {

inline f32 dist3d(Vec3 a, Vec3 b) noexcept {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    const f32 dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline f32 dist2d(Vec3 a, Vec3 b) noexcept {
    const f32 dx = a.x - b.x;
    const f32 dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

inline const char* sector_kind_name(u8 kind) noexcept {
    switch (static_cast<NavSectorKind>(kind)) {
        case NavSectorKind::Chokepoint:   return "Chokepoint";
        case NavSectorKind::SniperNest:   return "SniperNest";
        case NavSectorKind::CoverCluster: return "CoverCluster";
        case NavSectorKind::HighGround:   return "HighGround";
        case NavSectorKind::ItemStation:  return "ItemStation";
        case NavSectorKind::Bunker:       return "Bunker";
    }
    return "Sector";
}

} // namespace

void NavGraph::clear() noexcept {
    nodes_.clear();
    staging_edges_.clear();
    csr_offsets_.clear();
    csr_edges_.clear();
    staging_bucket_heads_.clear();
    staging_node_next_.clear();
    staging_node_cells_.clear();
    dense_grid_valid_ = false;
    grid_min_x_ = grid_min_y_ = grid_min_z_ = 0;
    grid_dim_x_ = grid_dim_y_ = grid_dim_z_ = 0;
    grid_cell_offsets_.clear();
    grid_cell_nodes_.clear();
    sector_callouts_.clear();
    learning_report_ = {};
}

NavGraph::CellKey NavGraph::to_cell(Vec3 p) const noexcept {
    const f32 inv = 1.0f / std::max(16.0f, hash_cell_size_);
    return {
        static_cast<i32>(std::floor(p.x * inv)),
        static_cast<i32>(std::floor(p.y * inv)),
        static_cast<i32>(std::floor(p.z * inv))
    };
}

void NavGraph::insert_staging_cell(i32 node_idx, CellKey ck) {
    if (staging_bucket_heads_.size() != kStagingBucketCount) {
        staging_bucket_heads_.assign(kStagingBucketCount, -1);
    }
    const std::size_t bucket = hash_cell_key(ck);
    if (static_cast<std::size_t>(node_idx) >= staging_node_next_.size()) {
        staging_node_next_.resize(static_cast<std::size_t>(node_idx) + 1u, -1);
        staging_node_cells_.resize(static_cast<std::size_t>(node_idx) + 1u);
    }
    staging_node_cells_[static_cast<std::size_t>(node_idx)] = ck;
    staging_node_next_[static_cast<std::size_t>(node_idx)] = staging_bucket_heads_[bucket];
    staging_bucket_heads_[bucket] = node_idx;
}

void NavGraph::rebuild_spatial_grid() {
    dense_grid_valid_ = false;
    grid_cell_offsets_.clear();
    grid_cell_nodes_.clear();
    if (nodes_.empty()) return;

    CellKey mn = to_cell(nodes_[0].origin_g);
    CellKey mx = mn;
    for (std::size_t i = 1; i < nodes_.size(); ++i) {
        const CellKey ck = to_cell(nodes_[i].origin_g);
        mn.x = std::min(mn.x, ck.x); mx.x = std::max(mx.x, ck.x);
        mn.y = std::min(mn.y, ck.y); mx.y = std::max(mx.y, ck.y);
        mn.z = std::min(mn.z, ck.z); mx.z = std::max(mx.z, ck.z);
    }

    const i64 dx = static_cast<i64>(mx.x) - static_cast<i64>(mn.x) + 1;
    const i64 dy = static_cast<i64>(mx.y) - static_cast<i64>(mn.y) + 1;
    const i64 dz = static_cast<i64>(mx.z) - static_cast<i64>(mn.z) + 1;
    const i64 total_cells_i64 = (dx > 0 && dy > 0 && dz > 0 && dx <= 4096 && dy <= 4096 && dz <= 2048)
        ? (dx * dy * dz)
        : -1;
    if (total_cells_i64 <= 0 || static_cast<std::size_t>(total_cells_i64) > kMaxDenseGridCells) {
        if (staging_bucket_heads_.size() != kStagingBucketCount) {
            staging_bucket_heads_.assign(kStagingBucketCount, -1);
            staging_node_next_.assign(nodes_.size(), -1);
            staging_node_cells_.resize(nodes_.size());
            for (std::size_t i = 0; i < nodes_.size(); ++i) {
                insert_staging_cell(static_cast<i32>(i), to_cell(nodes_[i].origin_g));
            }
        }
        return;
    }

    grid_min_x_ = mn.x; grid_min_y_ = mn.y; grid_min_z_ = mn.z;
    grid_dim_x_ = static_cast<i32>(dx);
    grid_dim_y_ = static_cast<i32>(dy);
    grid_dim_z_ = static_cast<i32>(dz);

    const std::size_t total_cells = static_cast<std::size_t>(total_cells_i64);
    grid_cell_offsets_.assign(total_cells + 1u, 0u);
    auto flat_index = [&](CellKey ck) noexcept -> std::size_t {
        return (static_cast<std::size_t>(ck.z - grid_min_z_) * static_cast<std::size_t>(grid_dim_y_) +
                static_cast<std::size_t>(ck.y - grid_min_y_)) * static_cast<std::size_t>(grid_dim_x_) +
               static_cast<std::size_t>(ck.x - grid_min_x_);
    };

    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        ++grid_cell_offsets_[flat_index(to_cell(nodes_[i].origin_g)) + 1u];
    }
    for (std::size_t c = 1; c <= total_cells; ++c) {
        grid_cell_offsets_[c] += grid_cell_offsets_[c - 1u];
    }

    grid_cell_nodes_.assign(nodes_.size(), -1);
    std::vector<u32> write_cursor(grid_cell_offsets_.begin(), grid_cell_offsets_.begin() + static_cast<std::ptrdiff_t>(total_cells));
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const std::size_t fi = flat_index(to_cell(nodes_[i].origin_g));
        grid_cell_nodes_[write_cursor[fi]++] = static_cast<i32>(i);
    }
    dense_grid_valid_ = true;
}

std::span<const i32> NavGraph::dense_cell_nodes(i32 cx, i32 cy, i32 cz) const noexcept {
    if (!dense_grid_valid_) return {};
    const i32 ix = cx - grid_min_x_;
    const i32 iy = cy - grid_min_y_;
    const i32 iz = cz - grid_min_z_;
    if (static_cast<u32>(ix) >= static_cast<u32>(grid_dim_x_) ||
        static_cast<u32>(iy) >= static_cast<u32>(grid_dim_y_) ||
        static_cast<u32>(iz) >= static_cast<u32>(grid_dim_z_)) {
        return {};
    }
    const std::size_t flat =
        (static_cast<std::size_t>(iz) * static_cast<std::size_t>(grid_dim_y_) +
         static_cast<std::size_t>(iy)) * static_cast<std::size_t>(grid_dim_x_) +
        static_cast<std::size_t>(ix);
    const u32 beg = grid_cell_offsets_[flat];
    const u32 end = grid_cell_offsets_[flat + 1u];
    return std::span<const i32>(grid_cell_nodes_.data() + beg, end - beg);
}

std::span<const i32> NavGraph::cell_nodes(i32 cx, i32 cy, i32 cz, std::vector<i32>& fallback) const {
    if (dense_grid_valid_) {
        return dense_cell_nodes(cx, cy, cz);
    }
    fallback.clear();
    if (staging_bucket_heads_.size() == kStagingBucketCount) {
        const CellKey target{cx, cy, cz};
        const std::size_t bucket = hash_cell_key(target);
        for (i32 cur = staging_bucket_heads_[bucket]; cur >= 0; cur = staging_node_next_[static_cast<std::size_t>(cur)]) {
            if (staging_node_cells_[static_cast<std::size_t>(cur)] == target) {
                fallback.push_back(cur);
            }
        }
    }
    return fallback;
}

i32 NavGraph::add_node(const NavNode& node) {
    const i32 idx = static_cast<i32>(nodes_.size());
    nodes_.push_back(node);
    staging_edges_.emplace_back();
    dense_grid_valid_ = false;
    insert_staging_cell(idx, to_cell(node.origin_g));
    return idx;
}

void NavGraph::add_edge(i32 from_node, const NavEdge& edge) {
    if (from_node < 0 || static_cast<std::size_t>(from_node) >= staging_edges_.size()) {
        return;
    }
    if (edge.to_node < 0 || static_cast<std::size_t>(edge.to_node) >= nodes_.size() || edge.to_node == from_node) {
        return;
    }
    auto& list = staging_edges_[static_cast<std::size_t>(from_node)];
    for (auto& existing : list) {
        if (existing.to_node == edge.to_node) {
            existing.flags |= edge.flags;
            existing.cost = std::min(existing.cost, edge.cost);
            return;
        }
    }
    list.push_back(edge);
}

void NavGraph::finalize_csr() {
    csr_offsets_.assign(nodes_.size() + 1u, 0u);
    std::size_t total_edges = 0;
    for (std::size_t i = 0; i < staging_edges_.size(); ++i) {
        csr_offsets_[i] = static_cast<u32>(total_edges);
        total_edges += staging_edges_[i].size();
    }
    csr_offsets_[nodes_.size()] = static_cast<u32>(total_edges);

    csr_edges_.clear();
    csr_edges_.reserve(total_edges);
    for (const auto& list : staging_edges_) {
        for (const auto& e : list) {
            csr_edges_.push_back(e);
        }
    }
    std::vector<std::vector<NavEdge>>().swap(staging_edges_);
    search_scratch_.g_score.resize(nodes_.size(), std::numeric_limits<f32>::infinity());
    search_scratch_.parent.resize(nodes_.size(), -1);
    search_scratch_.closed.resize(nodes_.size(), 0u);
    search_scratch_.node_gen.assign(nodes_.size(), 0u);
    search_scratch_.generation = 0u;
    search_scratch_.danger_visited.assign(nodes_.size(), 0u);
    search_scratch_.open_heap.reserve(nodes_.size());
    rebuild_spatial_grid();
    if (dense_grid_valid_) {
        std::vector<i32>().swap(staging_bucket_heads_);
        std::vector<i32>().swap(staging_node_next_);
        std::vector<CellKey>().swap(staging_node_cells_);
    }
}

std::span<const NavEdge> NavGraph::edges_from(i32 idx) const noexcept {
    if (idx < 0 || static_cast<std::size_t>(idx) + 1u >= csr_offsets_.size()) {
        return {};
    }
    const u32 begin = csr_offsets_[static_cast<std::size_t>(idx)];
    const u32 end = csr_offsets_[static_cast<std::size_t>(idx) + 1u];
    return std::span<const NavEdge>(csr_edges_.data() + begin, end - begin);
}

bool NavGraph::has_walkable_edge_flags(i32 from_node, i32 to_node, u16& out_flags) const noexcept {
    for (const NavEdge& e : edges_from(from_node)) {
        if (e.to_node == to_node) {
            out_flags = e.flags;
            return true;
        }
    }
    return false;
}

void NavGraph::build_from_bsp(
    const physics::BspCollisionWorld& world,
    std::span<const Vec3> seed_origins_g,
    const NavGraphConfig& cfg
) {
    clear();
    hash_cell_size_ = std::max(64.0f, cfg.hash_cell_size);
    if (!world.valid() || (seed_origins_g.empty() && cfg.teleports.empty() && cfg.platforms.empty())) {
        return;
    }

    const f32 step = std::clamp(cfg.grid_step, 48.0f, 128.0f);
    const i32 max_nodes = std::clamp(cfg.max_nodes, 64, 16384);

    // Map dynamic solid entity_id -> NavSolidFlags so horizontal sweeps distinguish
    // passable doors/breakables from solid walkable glass/func_wall barriers.
    std::unordered_map<i32, u8> dynamic_solid_flags;
    const auto& dyn_solids = world.dynamic_solids();
    dynamic_solid_flags.reserve(dyn_solids.size());
    for (const auto& box : dyn_solids) {
        if (box.entity_id >= 0) {
            dynamic_solid_flags[box.entity_id] = box.nav_flags;
        }
    }

    auto classify_dynamic_hit = [&](i32 entity_id, u16& out_flags) -> bool {
        if (entity_id < 0) return false;
        const auto it = dynamic_solid_flags.find(entity_id);
        const u8 nf = (it != dynamic_solid_flags.end()) ? it->second : physics::NavSolidFlags::kDefault;
        if (nf == physics::NavSolidFlags::kDefault || (nf & physics::NavSolidFlags::kDoor) != 0u) {
            out_flags |= NavEdgeFlags::kDoor | NavEdgeFlags::kNarrow;
            return true;
        }
        if ((nf & physics::NavSolidFlags::kBreakable) != 0u) {
            out_flags |= NavEdgeFlags::kBreakable | NavEdgeFlags::kNarrow;
            return true;
        }
        if ((nf & physics::NavSolidFlags::kPlatform) != 0u) {
            out_flags |= NavEdgeFlags::kPlatform;
            return true;
        }
        return false; // kStatic: walkable on top, solid horizontally
    };

    // Adaptive ceiling-aware and seed-aware floor grounding (handles low indoor ceilings,
    // floor-origin entity seeds, walkable glass/grate brushes, and crouch vents).
    auto ground_probe = [&](Vec3 p, bool& out_crouch_only, bool is_seed) -> std::pair<bool, Vec3> {
        out_crouch_only = false;
        static constexpr f32 kSeedH1Offsets[4] = {24.0f, 44.0f, 12.0f, 2.0f};
        static constexpr f32 kStepH1Offsets[4] = {20.0f, 40.0f, 8.0f, 2.0f};
        // Hull-3 (-18..+18) probes relative to canonical standing center p.z (floor + 36):
        // -18u aligns directly with same-floor ducts, +18/+34u discovers raised wall vents,
        // and -32u discovers slightly recessed crawlspaces.
        static constexpr f32 kSeedH3Offsets[5] = {6.0f, -18.0f, -6.0f, 18.0f, -32.0f};
        static constexpr f32 kStepH3Offsets[5] = {-18.0f, -6.0f, 18.0f, 34.0f, -32.0f};

        bool floor_ok = false;
        Vec3 floor_pos = p;
        bool floor_crouch = false;

        const f32* h1_offs = is_seed ? kSeedH1Offsets : kStepH1Offsets;
        for (int i = 0; i < 4; ++i) {
            const Vec3 start{p.x, p.y, p.z + h1_offs[i]};
            const Vec3 end{p.x, p.y, p.z - 160.0f};
            const auto tr1 = world.trace_hull(start, end, 1u);
            if (!tr1.start_solid && !tr1.all_solid && tr1.fraction < 1.0f && tr1.plane_normal.z >= 0.7f) {
                if (is_seed || (tr1.end_pos.z - p.z) <= 54.0f) {
                    floor_ok = true;
                    floor_pos = tr1.end_pos;
                    floor_crouch = false;
                    break;
                }
            }
        }

        if (!floor_ok) {
            const f32* h3_offs = is_seed ? kSeedH3Offsets : kStepH3Offsets;
            constexpr int h3_cnt = 5;
            for (int i = 0; i < h3_cnt; ++i) {
                const Vec3 start{p.x, p.y, p.z + h3_offs[i]};
                const Vec3 end{p.x, p.y, p.z - 160.0f};
                const auto tr3 = world.trace_hull(start, end, 3u);
                if (!tr3.start_solid && !tr3.all_solid && tr3.fraction < 1.0f && tr3.plane_normal.z >= 0.7f) {
                    // Normalize Hull-3 floor (floor_z + 18) into canonical standing center (floor_z + 36)
                    // so standing-to-crouch transitions on a flat floor have dz == 0 with zero 18u snag!
                    const Vec3 canonical{tr3.end_pos.x, tr3.end_pos.y, tr3.end_pos.z + 18.0f};
                    if (is_seed || (canonical.z - p.z) <= 54.0f) {
                        floor_ok = true;
                        floor_pos = canonical;
                        floor_crouch = true;
                        break;
                    }
                }
            }
        }

        const bool water_near = world.is_in_water(p) ||
                                world.is_in_water({p.x, p.y, p.z - 20.0f}) ||
                                world.is_in_water({p.x, p.y, p.z - 44.0f});
        if (water_near && (!floor_ok || (p.z - floor_pos.z) > 48.0f)) {
            f32 best_water_z = std::numeric_limits<f32>::lowest();
            bool found_water = false;
            for (f32 sz = p.z - 64.0f; sz <= p.z + 64.0f; sz += 8.0f) {
                if (world.is_in_water({p.x, p.y, sz})) {
                    best_water_z = sz;
                    found_water = true;
                }
            }
            if (found_water) {
                const Vec3 swim_h1{p.x, p.y, best_water_z + 12.0f};
                const auto sw_tr1 = world.trace_hull(swim_h1, swim_h1, 1u);
                if (!sw_tr1.start_solid && !sw_tr1.all_solid) {
                    out_crouch_only = false;
                    return {true, swim_h1};
                }
            }
        }

        if (floor_ok) {
            out_crouch_only = floor_crouch;
            return {true, floor_pos};
        }
        return {false, p};
    };

    // Ceiling-aware GoldSrc step/walk/jump/drop hull sweep used by both BFS expansion and edge linking.
    // Both a and b are canonical standing centers (floor_z + 36); Hull-3 shifts down -18u into crouch space.
    auto can_sweep_between = [&](Vec3 a, Vec3 b, u32 hull, u16& out_dyn_flags) -> bool {
        out_dyn_flags = NavEdgeFlags::kNone;
        const f32 z_shift = (hull == 3u) ? -18.0f : 0.0f;
        const Vec3 sa{a.x, a.y, a.z + z_shift};
        const Vec3 sb{b.x, b.y, b.z + z_shift};
        const f32 dz = sb.z - sa.z;

        if (dz <= 18.0f && dz >= -18.0f) {
            // 1. Direct low sweep (+2u) clears all 74u+ doorways (Hull-1) and 38u+ vents/ducts (Hull-3).
            u16 dflags = NavEdgeFlags::kNone;
            const auto tr = world.trace_hull({sa.x, sa.y, sa.z + 2.0f}, {sb.x, sb.y, sb.z + 2.0f}, hull);
            const bool dyn_ok = (tr.fraction < 0.96f) && classify_dynamic_hit(tr.hit_entity_id, dflags);
            if (!tr.start_solid && !tr.all_solid && (tr.fraction >= 0.96f || dyn_ok)) {
                out_dyn_flags = dflags;
                return true;
            }

            // 2. Step-up sweep (up to +18u) clears stairs, curbs, and raised walkable glass/grate lips.
            const auto up_a = world.trace_hull({sa.x, sa.y, sa.z + 1.0f}, {sa.x, sa.y, sa.z + 18.0f}, hull);
            if (!up_a.start_solid && !up_a.all_solid && up_a.fraction >= 0.75f) {
                const f32 lift_a_z = up_a.end_pos.z;
                const f32 lift_b_z = std::max(sb.z + 2.0f, std::min(sb.z + 18.0f, lift_a_z + std::max(0.0f, dz)));
                u16 dflags2 = NavEdgeFlags::kNone;
                const auto tr2 = world.trace_hull({sa.x, sa.y, lift_a_z}, {sb.x, sb.y, lift_b_z}, hull);
                const bool dyn_ok2 = (tr2.fraction < 0.96f) && classify_dynamic_hit(tr2.hit_entity_id, dflags2);
                if (!tr2.start_solid && !tr2.all_solid && (tr2.fraction >= 0.96f || dyn_ok2)) {
                    out_dyn_flags = dflags2;
                    return true;
                }
            }
            return false;
        }

        if (dz > 18.0f) {
            // Jump / crouch-jump up: check headroom first, then sweep horizontally onto destination ledge or raised vent.
            const f32 need_lift = dz + 4.0f;
            const auto up_a = world.trace_hull({sa.x, sa.y, sa.z + 1.0f}, {sa.x, sa.y, sa.z + need_lift}, hull);
            if (up_a.start_solid || up_a.all_solid || up_a.fraction < 0.85f) {
                return false;
            }
            u16 dflags = NavEdgeFlags::kNone;
            const auto tr = world.trace_hull({sa.x, sa.y, up_a.end_pos.z}, {sb.x, sb.y, sb.z + 4.0f}, hull);
            const bool dyn_ok = (tr.fraction < 0.96f) && classify_dynamic_hit(tr.hit_entity_id, dflags);
            if (!tr.start_solid && !tr.all_solid && (tr.fraction >= 0.96f || dyn_ok)) {
                out_dyn_flags = dflags;
                return true;
            }
            return false;
        }

        // Safe drop (dz < -18u): check horizontal clearance out from ledge, then vertical drop.
        u16 dflags_h = NavEdgeFlags::kNone;
        const auto tr_h = world.trace_hull({sa.x, sa.y, sa.z + 4.0f}, {sb.x, sb.y, sa.z + 4.0f}, hull);
        const bool dyn_h = (tr_h.fraction < 0.96f) && classify_dynamic_hit(tr_h.hit_entity_id, dflags_h);
        if (!tr_h.start_solid && !tr_h.all_solid && (tr_h.fraction >= 0.96f || dyn_h)) {
            u16 dflags_v = NavEdgeFlags::kNone;
            const auto tr_v = world.trace_hull({sb.x, sb.y, sa.z + 4.0f}, {sb.x, sb.y, sb.z + 4.0f}, hull);
            const bool dyn_v = (tr_v.fraction < 0.96f) && classify_dynamic_hit(tr_v.hit_entity_id, dflags_v);
            if (!tr_v.start_solid && !tr_v.all_solid && (tr_v.fraction >= 0.96f || dyn_v)) {
                out_dyn_flags = static_cast<u16>(dflags_h | dflags_v);
                return true;
            }
        }

        // Fallback for steep downward stairs/ramps under low ceilings.
        u16 dflags_d = NavEdgeFlags::kNone;
        const auto tr_d = world.trace_hull({sa.x, sa.y, sa.z + 4.0f}, {sb.x, sb.y, sb.z + 4.0f}, hull);
        const bool dyn_d = (tr_d.fraction < 0.96f) && classify_dynamic_hit(tr_d.hit_entity_id, dflags_d);
        if (!tr_d.start_solid && !tr_d.all_solid && (tr_d.fraction >= 0.96f || dyn_d)) {
            out_dyn_flags = dflags_d;
            return true;
        }
        return false;
    };

    // Nudge floor-grounded nodes away from tight walls/corners so bots don't scrape geometry.
    auto nudge_corner_clearance = [&](Vec3 grounded, bool crouch_only) -> Vec3 {
        const u32 hull = crouch_only ? 3u : 1u;
        const f32 z_shift = crouch_only ? -18.0f : 0.0f;
        const Vec3 phys{grounded.x, grounded.y, grounded.z + z_shift};
        // Preserve ladder proximity so nodes beside func_ladder stay within the ladder touch envelope.
        if (world.is_touching_ladder(phys, hull)) {
            return grounded;
        }
        f32 lift_z = phys.z + (crouch_only ? 2.0f : 18.0f);
        if (!crouch_only) {
            const auto head_tr = world.trace_hull(
                {phys.x, phys.y, phys.z + 1.0f},
                {phys.x, phys.y, phys.z + 18.0f},
                hull
            );
            if (head_tr.start_solid || head_tr.all_solid || head_tr.fraction < 0.5f) {
                lift_z = phys.z + 2.0f;
            }
        }
        const Vec3 lift{phys.x, phys.y, lift_z};
        static constexpr f32 kAxes[2][2] = {{1.0f, 0.0f}, {0.0f, 1.0f}};
        Vec3 nudged = grounded;

        for (const auto& ax : kAxes) {
            const Vec3 pos_end{lift.x + ax[0] * 16.0f, lift.y + ax[1] * 16.0f, lift.z};
            const Vec3 neg_end{lift.x - ax[0] * 16.0f, lift.y - ax[1] * 16.0f, lift.z};
            const auto tr_pos = world.trace_hull(lift, pos_end, hull);
            const auto tr_neg = world.trace_hull(lift, neg_end, hull);
            const bool pos_blocked = tr_pos.start_solid || tr_pos.fraction < 0.85f;
            const bool neg_blocked = tr_neg.start_solid || tr_neg.fraction < 0.85f;
            if (pos_blocked && !neg_blocked) {
                nudged.x -= ax[0] * 10.0f;
                nudged.y -= ax[1] * 10.0f;
            } else if (neg_blocked && !pos_blocked) {
                nudged.x += ax[0] * 10.0f;
                nudged.y += ax[1] * 10.0f;
            }
        }

        if (nudged.x != grounded.x || nudged.y != grounded.y) {
            bool dummy_crouch = false;
            const auto [ok, regrounded] = ground_probe(nudged, dummy_crouch, false);
            if (ok && std::abs(regrounded.z - grounded.z) <= 12.0f && (!crouch_only || dummy_crouch)) {
                return regrounded;
            }
        }
        return grounded;
    };

    std::queue<i32> frontier;
    auto get_or_add_node = [&](Vec3 grounded, bool crouch_only, f32 merge_radius) -> i32 {
        const i32 existing = nearest_node(grounded, nullptr, merge_radius);
        if (existing >= 0) return existing;
        if (static_cast<i32>(nodes_.size()) >= max_nodes) return -1;
        NavNode n{};
        n.origin_g = grounded;
        if (crouch_only) n.flags |= NavNodeFlags::kCrouchOnly;
        const i32 contents = world.point_contents(
            {grounded.x, grounded.y, grounded.z + (crouch_only ? -18.0f : 0.0f)},
            crouch_only ? 3u : 1u
        );
        if (contents == physics::kContentsLava || contents == physics::kContentsSlime) {
            n.flags |= NavNodeFlags::kHazard;
        }
        const i32 id = add_node(n);
        frontier.push(id);
        return id;
    };

    for (const Vec3& seed : seed_origins_g) {
        if (static_cast<i32>(nodes_.size()) >= max_nodes) break;
        bool crouch_only = false;
        const auto [ok, raw_grounded] = ground_probe(seed, crouch_only, true);
        if (!ok) continue;
        const Vec3 grounded = nudge_corner_clearance(raw_grounded, crouch_only);
        (void)get_or_add_node(grounded, crouch_only, step * 0.65f);
    }

    // Explicit ladder seeding & vertical chain linking from BSP func_ladder volumes
    // so multi-floor walkways and elevated grate/glass platforms are always connected.
    static constexpr f32 kCardDirs[4][2] = {{1.0f, 0.0f}, {-1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, -1.0f}};
    for (const auto& lv : world.ladder_volumes()) {
        if (static_cast<i32>(nodes_.size()) >= max_nodes) break;
        const f32 cx = 0.5f * (lv.mins_goldsrc.x + lv.maxs_goldsrc.x);
        const f32 cy = 0.5f * (lv.mins_goldsrc.y + lv.maxs_goldsrc.y);
        const f32 hx = 0.5f * (lv.maxs_goldsrc.x - lv.mins_goldsrc.x);
        const f32 hy = 0.5f * (lv.maxs_goldsrc.y - lv.mins_goldsrc.y);
        const f32 mid_z = 0.5f * (lv.mins_goldsrc.z + lv.maxs_goldsrc.z);

        for (const auto& dir : kCardDirs) {
            const f32 off_x = dir[0] * (hx + 18.0f);
            const f32 off_y = dir[1] * (hy + 18.0f);
            const Vec3 mid_pos{cx + off_x, cy + off_y, mid_z};
            const auto mid_chk = world.trace_hull(mid_pos, mid_pos, 1u);
            if (mid_chk.start_solid || mid_chk.all_solid) continue;

            const Vec3 ladder_norm{dir[0], dir[1], 0.0f};
            std::vector<i32> chain;

            // Bottom landing
            bool bot_crouch = false;
            const auto [ok_b, bot_g] = ground_probe({cx + off_x, cy + off_y, lv.mins_goldsrc.z + 36.0f}, bot_crouch, true);
            if (ok_b && std::abs(bot_g.z - (lv.mins_goldsrc.z + 36.0f)) <= 72.0f) {
                const i32 bid = get_or_add_node(bot_g, bot_crouch, step * 0.5f);
                if (bid >= 0) chain.push_back(bid);
            }

            // Intermediate vertical climb rungs along the ladder face
            const f32 z_start = lv.mins_goldsrc.z + 36.0f + step;
            const f32 z_end = lv.maxs_goldsrc.z + 24.0f;
            for (f32 rz = z_start; rz <= z_end && static_cast<i32>(nodes_.size()) < max_nodes; rz += step) {
                const Vec3 rung_pos{cx + off_x, cy + off_y, rz};
                const auto rchk = world.trace_hull(rung_pos, rung_pos, 1u);
                if (rchk.start_solid || rchk.all_solid) continue;
                const i32 rid = get_or_add_node(rung_pos, false, step * 0.5f);
                if (rid >= 0 && (chain.empty() || chain.back() != rid)) {
                    chain.push_back(rid);
                }
            }

            static constexpr f32 kTopLongOffsets[4] = {0.0f, -28.0f, -52.0f, 28.0f};
            static constexpr f32 kTopLatOffsets[3]  = {0.0f, 36.0f, -36.0f};
            const f32 lat_x = -dir[1];
            const f32 lat_y = dir[0];
            std::vector<i32> top_landings;
            for (f32 step_in : kTopLongOffsets) {
                for (f32 lat_off : kTopLatOffsets) {
                    const Vec3 probe_top{
                        cx + off_x + dir[0] * step_in + lat_x * lat_off,
                        cy + off_y + dir[1] * step_in + lat_y * lat_off,
                        lv.maxs_goldsrc.z + 40.0f
                    };
                    bool top_crouch = false;
                    const auto [ok_t, top_g] = ground_probe(probe_top, top_crouch, true);
                    if (ok_t && std::abs(top_g.z - (lv.maxs_goldsrc.z + 36.0f)) <= 56.0f) {
                        const i32 tid = get_or_add_node(nudge_corner_clearance(top_g, top_crouch), top_crouch, step * 0.45f);
                        if (tid >= 0 && std::find(top_landings.begin(), top_landings.end(), tid) == top_landings.end()) {
                            top_landings.push_back(tid);
                        }
                    }
                }
            }
            if (!top_landings.empty()) {
                const i32 top_anchor = top_landings.front();
                if (chain.empty() || chain.back() != top_anchor) {
                    chain.push_back(top_anchor);
                }
                for (std::size_t ti = 1; ti < top_landings.size(); ++ti) {
                    const i32 lid = top_landings[ti];
                    const f32 c_lat = std::max(step, dist3d(
                        nodes_[static_cast<std::size_t>(top_anchor)].origin_g,
                        nodes_[static_cast<std::size_t>(lid)].origin_g
                    ));
                    NavEdge el{};
                    el.to_node = lid;
                    el.cost = c_lat * 1.15f;
                    el.flags = NavEdgeFlags::kLadder | NavEdgeFlags::kNoHostage;
                    el.ladder_normal_g = ladder_norm;
                    add_edge(top_anchor, el);
                    NavEdge el_back = el;
                    el_back.to_node = top_anchor;
                    add_edge(lid, el_back);
                }
            }

            for (std::size_t ci = 0; ci + 1u < chain.size(); ++ci) {
                const i32 a_id = chain[ci];
                const i32 b_id = chain[ci + 1u];
                if (a_id == b_id) continue;
                const f32 edge_cost = std::max(step, dist3d(
                    nodes_[static_cast<std::size_t>(a_id)].origin_g,
                    nodes_[static_cast<std::size_t>(b_id)].origin_g
                )) * 1.35f;
                NavEdge e_up{};
                e_up.to_node = b_id;
                e_up.cost = edge_cost;
                e_up.flags = NavEdgeFlags::kLadder | NavEdgeFlags::kNoHostage | NavEdgeFlags::kNarrow;
                e_up.ladder_normal_g = ladder_norm;
                add_edge(a_id, e_up);
                NavEdge e_dn = e_up;
                e_dn.to_node = a_id;
                add_edge(b_id, e_dn);
            }
        }
    }

    // Seed & connect vertical func_plat / func_platrot elevator landings before BFS flood-fill
    for (const auto& plat : cfg.platforms) {
        if (static_cast<i32>(nodes_.size()) >= max_nodes) break;
        i32 b_node = -1;
        i32 t_node = -1;
        {
            bool bc = false;
            const auto [ok_b, bg] = ground_probe({plat.bottom_pos_g.x, plat.bottom_pos_g.y, plat.bottom_pos_g.z + 12.0f}, bc, true);
            b_node = get_or_add_node(ok_b ? bg : plat.bottom_pos_g, bc, step * 0.45f);
        }
        {
            bool tc = false;
            const auto [ok_t, tg] = ground_probe({plat.top_pos_g.x, plat.top_pos_g.y, plat.top_pos_g.z + 12.0f}, tc, true);
            const Vec3 use_top = (ok_t && std::abs(tg.z - plat.top_pos_g.z) <= 48.0f) ? tg : plat.top_pos_g;
            t_node = get_or_add_node(use_top, tc, step * 0.45f);
        }
        if (b_node >= 0 && t_node >= 0 && b_node != t_node) {
            const f32 pcost = std::max(step, dist3d(
                nodes_[static_cast<std::size_t>(b_node)].origin_g,
                nodes_[static_cast<std::size_t>(t_node)].origin_g
            )) * 1.3f;
            NavEdge ep{};
            ep.to_node = t_node;
            ep.cost = pcost;
            ep.flags = NavEdgeFlags::kPlatform | NavEdgeFlags::kNoHostage;
            add_edge(b_node, ep);
            NavEdge ep_dn = ep;
            ep_dn.to_node = b_node;
            add_edge(t_node, ep_dn);

            const f32 pcx = 0.5f * (plat.mins_g.x + plat.maxs_g.x);
            const f32 pcy = 0.5f * (plat.mins_g.y + plat.maxs_g.y);
            const f32 phx = std::max(16.0f, 0.5f * (plat.maxs_g.x - plat.mins_g.x));
            const f32 phy = std::max(16.0f, 0.5f * (plat.maxs_g.y - plat.mins_g.y));
            for (const auto& dir : kCardDirs) {
                for (f32 margin : {28.0f, 54.0f}) {
                    const f32 rx = pcx + dir[0] * (phx + margin);
                    const f32 ry = pcy + dir[1] * (phy + margin);
                    bool trc = false;
                    const auto [ok_tr, trg] = ground_probe({rx, ry, plat.top_pos_g.z + 16.0f}, trc, true);
                    if (ok_tr && std::abs(trg.z - plat.top_pos_g.z) <= 56.0f) {
                        const i32 trid = get_or_add_node(nudge_corner_clearance(trg, trc), trc, step * 0.45f);
                        if (trid >= 0 && trid != t_node) {
                            NavEdge er{trid, dist3d(nodes_[static_cast<std::size_t>(t_node)].origin_g, trg) * 1.15f, NavEdgeFlags::kPlatform, {}};
                            add_edge(t_node, er);
                            NavEdge er_b = er; er_b.to_node = t_node;
                            add_edge(trid, er_b);
                        }
                    }
                }
            }
        }
    }

    std::vector<std::pair<NavTeleportLink, i32>> resolved_teleports;
    for (const auto& tp : cfg.teleports) {
        if (static_cast<i32>(nodes_.size()) >= max_nodes) break;
        bool dc = false;
        const auto [ok_d, dg] = ground_probe({tp.dest_origin_g.x, tp.dest_origin_g.y, tp.dest_origin_g.z + 16.0f}, dc, true);
        const i32 did = get_or_add_node(ok_d ? nudge_corner_clearance(dg, dc) : tp.dest_origin_g, dc, step * 0.5f);
        if (did >= 0) {
            resolved_teleports.push_back({tp, did});
        }
    }

    // 8-way BFS flood-fill (cardinals + diagonals) + vertical ladder probes.
    static constexpr f32 kDirs[8][2] = {
        { 1.0f,  0.0f}, {-1.0f,  0.0f}, { 0.0f,  1.0f}, { 0.0f, -1.0f},
        { 1.0f,  1.0f}, { 1.0f, -1.0f}, {-1.0f,  1.0f}, {-1.0f, -1.0f}
    };

    while (!frontier.empty() && static_cast<i32>(nodes_.size()) < max_nodes) {
        const i32 cur_idx = frontier.front();
        frontier.pop();
        const Vec3 cur_pos = nodes_[static_cast<std::size_t>(cur_idx)].origin_g;
        const bool cur_crouch = (nodes_[static_cast<std::size_t>(cur_idx)].flags & NavNodeFlags::kCrouchOnly) != 0u;

        for (const auto& d : kDirs) {
            if (static_cast<i32>(nodes_.size()) >= max_nodes) break;
            const Vec3 cand{cur_pos.x + d[0] * step, cur_pos.y + d[1] * step, cur_pos.z};
            bool crouch_only = false;
            auto [ok, raw_grounded] = ground_probe(cand, crouch_only, false);
            if (!ok) {
                // If cand landed inside a closed func_door or breakable window/vent grate, step past its thickness.
                u16 door_chk_flags = NavEdgeFlags::kNone;
                const f32 chk_z_shift = cur_crouch ? -18.0f : 0.0f;
                auto tr_chk = world.trace_hull(
                    {cur_pos.x, cur_pos.y, cur_pos.z + chk_z_shift + 4.0f},
                    {cand.x, cand.y, cand.z + chk_z_shift + 4.0f},
                    cur_crouch ? 3u : 1u
                );
                bool hit_dyn = (tr_chk.fraction < 0.96f && classify_dynamic_hit(tr_chk.hit_entity_id, door_chk_flags));
                if (!hit_dyn && !cur_crouch) {
                    // Retry with Hull-3 at crouch height so breakable grates inside low 40u vents are discovered!
                    const auto tr_chk3 = world.trace_hull(
                        {cur_pos.x, cur_pos.y, cur_pos.z - 16.0f},
                        {cand.x, cand.y, cand.z - 16.0f},
                        3u
                    );
                    hit_dyn = (tr_chk3.fraction < 0.96f && classify_dynamic_hit(tr_chk3.hit_entity_id, door_chk_flags));
                }
                if (hit_dyn) {
                    const Vec3 cand_past{
                        cur_pos.x + d[0] * (step + 32.0f),
                        cur_pos.y + d[1] * (step + 32.0f),
                        cur_pos.z
                    };
                    std::tie(ok, raw_grounded) = ground_probe(cand_past, crouch_only, false);
                }
                if (!ok) continue;
            }

            const Vec3 grounded = nudge_corner_clearance(raw_grounded, crouch_only);
            const f32 dz = grounded.z - cur_pos.z;
            if (dz > 54.0f || dz < -192.0f) continue; // Too high to crouch-jump or lethal drop

            const i32 existing = nearest_node(grounded, nullptr, step * 0.65f);
            if (existing >= 0) continue;

            // Verify ceiling-aware hull sweep from cur_pos -> grounded (Standing, or Crouch fallback for low ducts).
            const u32 hull = (crouch_only || cur_crouch) ? 3u : 1u;
            u16 dyn_flags = NavEdgeFlags::kNone;
            bool sweep_ok = can_sweep_between(cur_pos, grounded, hull, dyn_flags);
            if (!sweep_ok && hull == 1u) {
                sweep_ok = can_sweep_between(cur_pos, grounded, 3u, dyn_flags);
            }
            if (!sweep_ok) continue;

            (void)get_or_add_node(grounded, crouch_only, step * 0.65f);
        }

        // Passive ladder climb probe above current node (backup for custom/thin ladders).
        if (world.is_touching_ladder(cur_pos, 1u)) {
            Vec3 ladder_norm{};
            if (!world.find_ladder_normal(cur_pos, 1u, ladder_norm)) { ladder_norm = {1.0f, 0.0f, 0.0f}; }
            const Vec3 up_cand{cur_pos.x, cur_pos.y, cur_pos.z + step};
            if (world.is_touching_ladder(up_cand, 1u) &&
                nearest_node(up_cand, nullptr, step * 0.65f) < 0 &&
                static_cast<i32>(nodes_.size()) < max_nodes) {
                NavNode ln{};
                ln.origin_g = up_cand;
                const i32 up_id = add_node(ln);
                NavEdge e_up{};
                e_up.to_node = up_id;
                e_up.cost = step * 1.35f;
                e_up.flags = NavEdgeFlags::kLadder | NavEdgeFlags::kNoHostage | NavEdgeFlags::kNarrow;
                e_up.ladder_normal_g = ladder_norm;
                add_edge(cur_idx, e_up);
                NavEdge e_dn = e_up;
                e_dn.to_node = cur_idx;
                add_edge(up_id, e_dn);
                frontier.push(up_id);
            }
        }
    }

    // Flat CSR spatial-grid local edge linking + long-jump gap detection (140-280u).
    rebuild_spatial_grid();
    std::vector<i32> cell_fallback;
    const f32 max_link = std::max(cfg.max_link_dist, step * 1.65f);
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const Vec3 a = nodes_[i].origin_g;
        const CellKey ck = to_cell(a);

        for (i32 dx = -2; dx <= 2; ++dx) {
            for (i32 dy = -2; dy <= 2; ++dy) {
                for (i32 dz = -2; dz <= 1; ++dz) {
                    const auto cnodes = cell_nodes(ck.x + dx, ck.y + dy, ck.z + dz, cell_fallback);
                    if (cnodes.empty()) continue;
                    for (i32 j : cnodes) {
                        if (j == static_cast<i32>(i)) continue;
                        const Vec3 b = nodes_[static_cast<std::size_t>(j)].origin_g;
                        const f32 d2 = dist2d(a, b);
                        const f32 dz_ab = b.z - a.z;

                        // Long-jump gap candidate (140-280u)
                        if (d2 >= 140.0f && d2 <= 280.0f && dz_ab >= -64.0f && dz_ab <= 36.0f && d2 > max_link) {
                            const Vec3 mid{
                                (a.x + b.x) * 0.5f,
                                (a.y + b.y) * 0.5f,
                                std::min(a.z, b.z) + 12.0f
                            };
                            const auto mid_floor = world.trace_hull(mid, {mid.x, mid.y, mid.z - 64.0f}, 1u);
                            const bool has_gap = (!mid_floor.start_solid && mid_floor.fraction >= 0.85f);
                            if (has_gap) {
                                const auto arc_tr = world.trace_hull(
                                    {a.x, a.y, a.z + 40.0f},
                                    {b.x, b.y, b.z + 40.0f},
                                    1u
                                );
                                if (!arc_tr.start_solid && !arc_tr.all_solid && arc_tr.fraction >= 0.98f) {
                                    NavEdge lj{};
                                    lj.to_node = j;
                                    lj.cost = dist3d(a, b) * 1.65f;
                                    lj.flags = NavEdgeFlags::kLongJump | NavEdgeFlags::kJump | NavEdgeFlags::kNoHostage;
                                    add_edge(static_cast<i32>(i), lj);
                                }
                            }
                            continue;
                        }

                        if (d2 > max_link || dz_ab > 54.0f || dz_ab < -192.0f) continue;

                        bool need_crouch =
                            ((nodes_[i].flags | nodes_[static_cast<std::size_t>(j)].flags) & NavNodeFlags::kCrouchOnly) != 0u;
                        u16 dyn_flags = NavEdgeFlags::kNone;
                        bool link_ok = can_sweep_between(a, b, need_crouch ? 3u : 1u, dyn_flags);
                        if (!link_ok && !need_crouch) {
                            // Low crouch doorway/vent connecting two standing rooms.
                            if (can_sweep_between(a, b, 3u, dyn_flags)) {
                                need_crouch = true;
                                link_ok = true;
                            }
                        }
                        if (!link_ok) continue;

                        NavEdge e{};
                        e.to_node = j;
                        e.cost = dist3d(a, b);
                        e.flags = need_crouch ? (NavEdgeFlags::kCrouch | NavEdgeFlags::kNarrow) : NavEdgeFlags::kWalk;
                        if (dyn_flags != NavEdgeFlags::kNone) {
                            e.flags |= dyn_flags;
                            if ((dyn_flags & NavEdgeFlags::kBreakable) != 0u) {
                                e.cost *= 1.25f;
                            } else {
                                e.cost *= 1.15f;
                            }
                        }
                        if (dz_ab > 38.0f) {
                            e.flags |= NavEdgeFlags::kCrouchJump | NavEdgeFlags::kNoHostage;
                            e.cost *= 1.4f;
                        } else if (dz_ab > 18.0f) {
                            e.flags |= NavEdgeFlags::kJump;
                            e.cost *= 1.2f;
                        } else if (dz_ab < -42.0f) {
                            e.flags |= NavEdgeFlags::kDrop | NavEdgeFlags::kNoHostage;
                            e.cost *= 1.15f;
                        }
                        if (need_crouch) {
                            e.cost *= 1.35f;
                        }
                        add_edge(static_cast<i32>(i), e);
                    }
                }
            }
        }
    }

    for (const auto& [tp, dest_id] : resolved_teleports) {
        const Vec3 tcenter{
            0.5f * (tp.trigger_mins_g.x + tp.trigger_maxs_g.x),
            0.5f * (tp.trigger_mins_g.y + tp.trigger_maxs_g.y),
            0.5f * (tp.trigger_mins_g.z + tp.trigger_maxs_g.z)
        };
        i32 enter_id = nearest_node(tcenter, nullptr, 160.0f);
        if (enter_id < 0 && static_cast<i32>(nodes_.size()) < max_nodes) {
            bool ec = false;
            const auto [ok_e, eg] = ground_probe(tcenter, ec, true);
            if (ok_e) enter_id = get_or_add_node(eg, ec, step * 0.45f);
        }
        for (std::size_t ni = 0; ni < nodes_.size(); ++ni) {
            const Vec3 np = nodes_[ni].origin_g;
            const bool inside =
                np.x >= tp.trigger_mins_g.x - 40.0f && np.x <= tp.trigger_maxs_g.x + 40.0f &&
                np.y >= tp.trigger_mins_g.y - 40.0f && np.y <= tp.trigger_maxs_g.y + 40.0f &&
                np.z >= tp.trigger_mins_g.z - 48.0f && np.z <= tp.trigger_maxs_g.z + 56.0f;
            if (inside && static_cast<i32>(ni) != dest_id) {
                NavEdge et{};
                et.to_node = dest_id;
                et.cost = step * 0.75f;
                et.flags = NavEdgeFlags::kTeleport | NavEdgeFlags::kNoHostage;
                add_edge(static_cast<i32>(ni), et);
            }
        }
        if (enter_id >= 0 && enter_id != dest_id) {
            NavEdge et{};
            et.to_node = dest_id;
            et.cost = step * 0.75f;
            et.flags = NavEdgeFlags::kTeleport | NavEdgeFlags::kNoHostage;
            add_edge(enter_id, et);
        }
    }

    finalize_csr();
    analyze_tactical_heuristics(world);
}

void NavGraph::analyze_tactical_heuristics(const physics::BspCollisionWorld& world) {
    sector_callouts_.clear();
    learning_report_ = {};
    if (!world.valid() || nodes_.empty()) return;

    // 8-ray horizontal occlusion, sightline exposure, and waist-high half-cover analysis (< 100 ms).
    static constexpr f32 kCos8[8] = {1.0f, 0.7071f, 0.0f, -0.7071f, -1.0f, -0.7071f, 0.0f, 0.7071f};
    static constexpr f32 kSin8[8] = {0.0f, 0.7071f, 1.0f,  0.7071f,  0.0f, -0.7071f, -1.0f, -0.7071f};

    std::vector<u8> short_wall_counts(nodes_.size(), 0u);
    const std::size_t half_cover_stride = std::max<std::size_t>(1u, nodes_.size() / 256u);

    f64 exposure_sum = 0.0;
    f32 max_exp = 0.0f;

    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        auto& n = nodes_[i];
        const Vec3 eye{n.origin_g.x, n.origin_g.y, n.origin_g.z + 24.0f};
        const Vec3 crouch_eye{n.origin_g.x, n.origin_g.y, n.origin_g.z + 10.0f};
        int short_walls = 0;
        int long_lines = 0;
        f32 best_sniper_yaw = 0.0f;
        f32 best_sniper_dist = 0.0f;
        f32 dist_norm_sum = 0.0f;
        f32 standing_dists[8]{};

        for (int r = 0; r < 8; ++r) {
            const Vec3 end{eye.x + kCos8[r] * 1200.0f, eye.y + kSin8[r] * 1200.0f, eye.z};
            const auto tr = world.trace_hull(eye, end, 0u);
            const f32 hit_dist = tr.fraction * 1200.0f;
            standing_dists[r] = hit_dist;
            dist_norm_sum += std::clamp(hit_dist / 1200.0f, 0.0f, 1.0f);
            if (hit_dist < 140.0f) {
                ++short_walls;
            } else if (hit_dist > 780.0f) {
                ++long_lines;
                if (hit_dist > best_sniper_dist) {
                    best_sniper_dist = hit_dist;
                    best_sniper_yaw = static_cast<f32>(r) * 45.0f;
                }
            }
        }

        n.exposure_score = std::clamp(dist_norm_sum / 8.0f, 0.0f, 1.0f);
        exposure_sum += static_cast<f64>(n.exposure_score);
        max_exp = std::max(max_exp, n.exposure_score);
        short_wall_counts[i] = static_cast<u8>(short_walls);

        // Sample waist-high crouch cover (blocked at z+20u, open at z+52u).
        if ((i % half_cover_stride) == 0u && short_walls < 5) {
            for (int r = 0; r < 8; ++r) {
                if (standing_dists[r] > 160.0f) {
                    const Vec3 c_end{crouch_eye.x + kCos8[r] * 96.0f, crouch_eye.y + kSin8[r] * 96.0f, crouch_eye.z};
                    const auto c_tr = world.trace_hull(crouch_eye, c_end, 0u);
                    if (c_tr.hit_entity_id >= -1 && c_tr.fraction < 0.95f) {
                        n.half_cover = true;
                        break;
                    }
                }
            }
        }

        if (short_walls >= 4 || n.half_cover) {
            n.flags |= NavNodeFlags::kCoverSpot;
        }
        if (short_walls >= 2 && long_lines >= 1 && n.exposure_score <= 0.75f) {
            n.flags |= NavNodeFlags::kSniperSpot;
            n.yaw_min_deg = best_sniper_yaw - 35.0f;
            n.yaw_max_deg = best_sniper_yaw + 35.0f;
        }
        if (short_walls >= 6 && n.exposure_score <= 0.25f) {
            n.flags |= NavNodeFlags::kShelter;
        }
    }

    // Local HighGround detection via flat CSR spatial grid.
    std::vector<i32> hg_fallback;
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const Vec3 p = nodes_[i].origin_g;
        const CellKey ck = to_cell(p);
        f32 z_sum = 0.0f;
        u32 z_cnt = 0;
        for (i32 dx = -2; dx <= 2; ++dx) {
            for (i32 dy = -2; dy <= 2; ++dy) {
                for (i32 dz = -2; dz <= 1; ++dz) {
                    const auto cnodes = cell_nodes(ck.x + dx, ck.y + dy, ck.z + dz, hg_fallback);
                    if (cnodes.empty()) continue;
                    for (i32 j : cnodes) {
                        if (dist2d(p, nodes_[static_cast<std::size_t>(j)].origin_g) <= 384.0f) {
                            z_sum += nodes_[static_cast<std::size_t>(j)].origin_g.z;
                            ++z_cnt;
                        }
                    }
                }
            }
        }
        if (z_cnt >= 4u) {
            const f32 avg_z = z_sum / static_cast<f32>(z_cnt);
            if (p.z >= avg_z + 64.0f) {
                nodes_[i].flags |= NavNodeFlags::kHighGround;
            }
        }
    }

    // Chokepoint traffic scoring via sampled representative paths.
    if (nodes_.size() >= 6u) {
        const std::size_t sample_count = std::min<std::size_t>(16u, nodes_.size());
        const std::size_t stride = std::max<std::size_t>(1u, nodes_.size() / sample_count);
        std::vector<i32> tmp_path;
        for (std::size_t s = 0; s < sample_count; ++s) {
            const i32 a = static_cast<i32>(s * stride);
            const i32 b = static_cast<i32>(((s + sample_count / 2u) % sample_count) * stride);
            if (a == b) continue;
            NavPathQuery q{};
            q.start_node = a;
            q.goal_node = b;
            q.smooth_path = false;
            if (find_path(q, tmp_path)) {
                for (i32 nid : tmp_path) {
                    if (nid >= 0 && static_cast<std::size_t>(nid) < nodes_.size()) {
                        auto& tc = nodes_[static_cast<std::size_t>(nid)].traffic_count;
                        if (tc < 65000u) ++tc;
                    }
                }
            }
        }
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            if (nodes_[i].traffic_count >= 3u && short_wall_counts[i] >= 2u) {
                nodes_[i].flags |= NavNodeFlags::kChokepoint;
            }
        }
    }

    // Cluster tactical nodes into NavSectorCallouts.
    auto add_sector_clusters = [&](NavSectorKind kind, u16 required_flag, f32 cluster_radius, const char* prefix) {
        std::vector<u8> assigned(nodes_.size(), 0u);
        u32 local_idx = 0;
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            if (assigned[i] || (nodes_[i].flags & required_flag) == 0u) continue;
            Vec3 sum_pos = nodes_[i].origin_g;
            f32 sum_exp = nodes_[i].exposure_score;
            u32 count = 1u;
            assigned[i] = 1u;

            for (std::size_t j = i + 1u; j < nodes_.size(); ++j) {
                if (assigned[j] || (nodes_[j].flags & required_flag) == 0u) continue;
                if (dist3d(nodes_[i].origin_g, nodes_[j].origin_g) <= cluster_radius) {
                    assigned[j] = 1u;
                    sum_pos.x += nodes_[j].origin_g.x;
                    sum_pos.y += nodes_[j].origin_g.y;
                    sum_pos.z += nodes_[j].origin_g.z;
                    sum_exp += nodes_[j].exposure_score;
                    ++count;
                }
            }

            // Require >= 2 nodes for CoverCluster to avoid noisy singletons, allow 1 for key landmarks.
            if (kind == NavSectorKind::CoverCluster && count < 2u) continue;

            NavSectorCallout sc{};
            sc.id = static_cast<u32>(sector_callouts_.size()) + 1u;
            sc.position = {
                sum_pos.x / static_cast<f32>(count),
                sum_pos.y / static_cast<f32>(count),
                sum_pos.z / static_cast<f32>(count)
            };
            sc.radius = std::clamp(64.0f + static_cast<f32>(count) * 18.0f, 80.0f, cluster_radius);
            sc.kind = static_cast<u8>(kind);
            sc.exposure = sum_exp / static_cast<f32>(count);
            ++local_idx;
            std::snprintf(sc.label, sizeof(sc.label), "%s #%u", prefix, local_idx);
            sector_callouts_.push_back(sc);
        }
    };

    add_sector_clusters(NavSectorKind::Chokepoint,   NavNodeFlags::kChokepoint, 220.0f, "Chokepoint");
    add_sector_clusters(NavSectorKind::SniperNest,   NavNodeFlags::kSniperSpot, 240.0f, "Sniper Nest");
    add_sector_clusters(NavSectorKind::CoverCluster, NavNodeFlags::kCoverSpot,  200.0f, "Cover Cluster");
    add_sector_clusters(NavSectorKind::HighGround,   NavNodeFlags::kHighGround, 240.0f, "High Ground");
    add_sector_clusters(NavSectorKind::Bunker,       NavNodeFlags::kShelter,    200.0f, "Bunker");
    add_sector_clusters(
        NavSectorKind::ItemStation,
        NavNodeFlags::kBombsiteA | NavNodeFlags::kBombsiteB | NavNodeFlags::kHostageZone | NavNodeFlags::kRescueZone,
        240.0f,
        "Item Station"
    );

    // Populate MapLearningReport
    MapLearningReport rep{};
    rep.total_nodes = static_cast<u32>(nodes_.size());
    rep.total_edges = static_cast<u32>(csr_edges_.size());
    rep.avg_exposure = nodes_.empty() ? 0.0f : static_cast<f32>(exposure_sum / static_cast<f64>(nodes_.size()));
    rep.max_exposure = max_exp;
    rep.sector_callout_count = static_cast<u32>(sector_callouts_.size());

    for (const NavEdge& e : csr_edges_) {
        if ((e.flags & NavEdgeFlags::kWalk) != 0u)      ++rep.walk_edges;
        if ((e.flags & NavEdgeFlags::kCrouch) != 0u)    ++rep.crouch_edges;
        if ((e.flags & NavEdgeFlags::kJump) != 0u)      ++rep.jump_edges;
        if ((e.flags & NavEdgeFlags::kLongJump) != 0u)  ++rep.longjump_edges;
        if ((e.flags & NavEdgeFlags::kDrop) != 0u)      ++rep.drop_edges;
        if ((e.flags & NavEdgeFlags::kLadder) != 0u)    ++rep.ladder_edges;
        if ((e.flags & NavEdgeFlags::kDoor) != 0u)      ++rep.door_edges;
        if ((e.flags & NavEdgeFlags::kBreakable) != 0u) ++rep.breakable_edges;
        if ((e.flags & NavEdgeFlags::kTeleport) != 0u)  ++rep.teleport_edges;
        if ((e.flags & NavEdgeFlags::kPlatform) != 0u)  ++rep.platform_edges;
    }

    for (const NavNode& n : nodes_) {
        if ((n.flags & NavNodeFlags::kChokepoint) != 0u) ++rep.chokepoint_count;
        if ((n.flags & NavNodeFlags::kSniperSpot) != 0u) ++rep.sniper_nest_count;
        if ((n.flags & NavNodeFlags::kCoverSpot) != 0u)  ++rep.cover_spot_count;
        if (n.half_cover)                                ++rep.half_cover_count;
        if ((n.flags & NavNodeFlags::kHighGround) != 0u) ++rep.high_ground_count;
        if ((n.flags & NavNodeFlags::kShelter) != 0u)    ++rep.bunker_count;
    }

    char buf[256]{};
    std::snprintf(
        buf, sizeof(buf),
        "[NavGraph] Map Learning Report: %u nodes, %u edges (walk=%u, crouch=%u, jump=%u, longjump=%u, drop=%u, ladder=%u, door=%u, breakable=%u)",
        rep.total_nodes, rep.total_edges, rep.walk_edges, rep.crouch_edges, rep.jump_edges,
        rep.longjump_edges, rep.drop_edges, rep.ladder_edges, rep.door_edges, rep.breakable_edges
    );
    rep.summary_lines.emplace_back(buf);

    std::snprintf(
        buf, sizeof(buf),
        "[NavGraph] Exposure & Cover: avg=%.2f max=%.2f | chokepoints=%u sniper_nests=%u cover=%u (half_cover=%u) high_ground=%u bunkers=%u sectors=%u",
        rep.avg_exposure, rep.max_exposure, rep.chokepoint_count, rep.sniper_nest_count,
        rep.cover_spot_count, rep.half_cover_count, rep.high_ground_count, rep.bunker_count,
        rep.sector_callout_count
    );
    rep.summary_lines.emplace_back(buf);

    for (const NavSectorCallout& sc : sector_callouts_) {
        std::snprintf(
            buf, sizeof(buf),
            "[NavGraph] Sector #%u [%s] '%s' at (%.0f, %.0f, %.0f) r=%.0f exposure=%.2f",
            sc.id, sector_kind_name(sc.kind), sc.label,
            sc.position.x, sc.position.y, sc.position.z, sc.radius, sc.exposure
        );
        rep.summary_lines.emplace_back(buf);
    }

    learning_report_ = std::move(rep);
    for (const auto& line : learning_report_.summary_lines) {
        core::log_info("NavGraph", line);
    }
}

} // namespace gsr::ai
