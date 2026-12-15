#include "gsr/ai/nav_graph.hpp"
#include "gsr/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <queue>
#include <tuple>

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
    spatial_hash_.clear();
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

void NavGraph::rebuild_spatial_hash() {
    spatial_hash_.clear();
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        spatial_hash_[to_cell(nodes_[i].origin_g)].push_back(static_cast<i32>(i));
    }
}

i32 NavGraph::add_node(const NavNode& node) {
    const i32 idx = static_cast<i32>(nodes_.size());
    nodes_.push_back(node);
    staging_edges_.emplace_back();
    spatial_hash_[to_cell(node.origin_g)].push_back(idx);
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
    search_scratch_.g_score.reserve(nodes_.size());
    search_scratch_.parent.reserve(nodes_.size());
    search_scratch_.closed.assign(nodes_.size(), 0u);
    search_scratch_.open_heap.reserve(nodes_.size());
    rebuild_spatial_hash();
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
    if (!world.valid() || seed_origins_g.empty()) {
        return;
    }

    const f32 step = std::clamp(cfg.grid_step, 48.0f, 128.0f);
    const i32 max_nodes = std::clamp(cfg.max_nodes, 64, 6144);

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
        return false; // kStatic / kPlatform: walkable on top, solid horizontally
    };

    // Adaptive ceiling-aware and seed-aware floor grounding (handles low indoor ceilings,
    // floor-origin entity seeds, walkable glass/grate brushes, and crouch vents).
    auto ground_probe = [&](Vec3 p, bool& out_crouch_only, bool is_seed) -> std::pair<bool, Vec3> {
        out_crouch_only = false;
        static constexpr f32 kSeedH1Offsets[4] = {24.0f, 44.0f, 12.0f, 2.0f};
        static constexpr f32 kStepH1Offsets[4] = {20.0f, 40.0f, 8.0f, 2.0f};
        static constexpr f32 kSeedH3Offsets[3] = {24.0f, 12.0f, 2.0f};
        static constexpr f32 kStepH3Offsets[4] = {16.0f, 32.0f, 6.0f, 1.0f};

        const f32* h1_offs = is_seed ? kSeedH1Offsets : kStepH1Offsets;
        for (int i = 0; i < 4; ++i) {
            const Vec3 start{p.x, p.y, p.z + h1_offs[i]};
            const Vec3 end{p.x, p.y, p.z - 160.0f};
            const auto tr1 = world.trace_hull(start, end, 1u);
            if (!tr1.start_solid && !tr1.all_solid && tr1.fraction < 1.0f && tr1.plane_normal.z >= 0.7f) {
                if (is_seed || (tr1.end_pos.z - p.z) <= 54.0f) {
                    return {true, tr1.end_pos};
                }
            }
        }

        const f32* h3_offs = is_seed ? kSeedH3Offsets : kStepH3Offsets;
        const int h3_cnt = is_seed ? 3 : 4;
        for (int i = 0; i < h3_cnt; ++i) {
            const Vec3 start{p.x, p.y, p.z + h3_offs[i]};
            const Vec3 end{p.x, p.y, p.z - 160.0f};
            const auto tr3 = world.trace_hull(start, end, 3u);
            if (!tr3.start_solid && !tr3.all_solid && tr3.fraction < 1.0f && tr3.plane_normal.z >= 0.7f) {
                if (is_seed || (tr3.end_pos.z - p.z) <= 54.0f) {
                    out_crouch_only = true;
                    return {true, tr3.end_pos};
                }
            }
        }
        return {false, p};
    };

    // Ceiling-aware GoldSrc step/walk/jump/drop hull sweep used by both BFS expansion and edge linking.
    auto can_sweep_between = [&](Vec3 a, Vec3 b, u32 hull, u16& out_dyn_flags) -> bool {
        out_dyn_flags = NavEdgeFlags::kNone;
        const f32 dz = b.z - a.z;

        if (dz <= 18.0f && dz >= -18.0f) {
            // 1. Direct low sweep (+2u) clears all 74u+ indoor doorways, flat floors, ramps, and walkable glass.
            u16 dflags = NavEdgeFlags::kNone;
            const auto tr = world.trace_hull({a.x, a.y, a.z + 2.0f}, {b.x, b.y, b.z + 2.0f}, hull);
            const bool dyn_ok = (tr.fraction < 0.96f) && classify_dynamic_hit(tr.hit_entity_id, dflags);
            if (!tr.start_solid && !tr.all_solid && (tr.fraction >= 0.96f || dyn_ok)) {
                out_dyn_flags = dflags;
                return true;
            }

            // 2. Step-up sweep (up to +18u) clears stairs, curbs, and raised walkable glass/grate lips.
            const auto up_a = world.trace_hull({a.x, a.y, a.z + 1.0f}, {a.x, a.y, a.z + 18.0f}, hull);
            if (!up_a.start_solid && !up_a.all_solid && up_a.fraction >= 0.75f) {
                const f32 lift_a_z = up_a.end_pos.z;
                const f32 lift_b_z = std::max(b.z + 2.0f, std::min(b.z + 18.0f, lift_a_z + std::max(0.0f, dz)));
                u16 dflags2 = NavEdgeFlags::kNone;
                const auto tr2 = world.trace_hull({a.x, a.y, lift_a_z}, {b.x, b.y, lift_b_z}, hull);
                const bool dyn_ok2 = (tr2.fraction < 0.96f) && classify_dynamic_hit(tr2.hit_entity_id, dflags2);
                if (!tr2.start_solid && !tr2.all_solid && (tr2.fraction >= 0.96f || dyn_ok2)) {
                    out_dyn_flags = dflags2;
                    return true;
                }
            }
            return false;
        }

        if (dz > 18.0f) {
            // Jump / crouch-jump up: check headroom first, then sweep horizontally onto destination ledge.
            const f32 need_lift = dz + 4.0f;
            const auto up_a = world.trace_hull({a.x, a.y, a.z + 1.0f}, {a.x, a.y, a.z + need_lift}, hull);
            if (up_a.start_solid || up_a.all_solid || up_a.fraction < 0.85f) {
                return false;
            }
            u16 dflags = NavEdgeFlags::kNone;
            const auto tr = world.trace_hull({a.x, a.y, up_a.end_pos.z}, {b.x, b.y, b.z + 4.0f}, hull);
            const bool dyn_ok = (tr.fraction < 0.96f) && classify_dynamic_hit(tr.hit_entity_id, dflags);
            if (!tr.start_solid && !tr.all_solid && (tr.fraction >= 0.96f || dyn_ok)) {
                out_dyn_flags = dflags;
                return true;
            }
            return false;
        }

        // Safe drop (dz < -18u): check horizontal clearance out from ledge, then vertical drop.
        u16 dflags_h = NavEdgeFlags::kNone;
        const auto tr_h = world.trace_hull({a.x, a.y, a.z + 4.0f}, {b.x, b.y, a.z + 4.0f}, hull);
        const bool dyn_h = (tr_h.fraction < 0.96f) && classify_dynamic_hit(tr_h.hit_entity_id, dflags_h);
        if (!tr_h.start_solid && !tr_h.all_solid && (tr_h.fraction >= 0.96f || dyn_h)) {
            u16 dflags_v = NavEdgeFlags::kNone;
            const auto tr_v = world.trace_hull({b.x, b.y, a.z + 4.0f}, {b.x, b.y, b.z + 4.0f}, hull);
            const bool dyn_v = (tr_v.fraction < 0.96f) && classify_dynamic_hit(tr_v.hit_entity_id, dflags_v);
            if (!tr_v.start_solid && !tr_v.all_solid && (tr_v.fraction >= 0.96f || dyn_v)) {
                out_dyn_flags = static_cast<u16>(dflags_h | dflags_v);
                return true;
            }
        }

        // Fallback for steep downward stairs/ramps under low ceilings.
        u16 dflags_d = NavEdgeFlags::kNone;
        const auto tr_d = world.trace_hull({a.x, a.y, a.z + 4.0f}, {b.x, b.y, b.z + 4.0f}, hull);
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
        // Preserve ladder proximity so nodes beside func_ladder stay within the ladder touch envelope.
        if (world.is_touching_ladder(grounded, hull)) {
            return grounded;
        }
        f32 lift_z = grounded.z + 18.0f;
        const auto head_tr = world.trace_hull(
            {grounded.x, grounded.y, grounded.z + 1.0f},
            {grounded.x, grounded.y, grounded.z + 18.0f},
            hull
        );
        if (head_tr.start_solid || head_tr.all_solid || head_tr.fraction < 0.5f) {
            lift_z = grounded.z + 2.0f;
        }
        const Vec3 lift{grounded.x, grounded.y, lift_z};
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
        const i32 contents = world.point_contents(grounded, 1u);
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

            // Top dismount landing(s): probe at ladder face and stepping onto the upper ledge.
            static constexpr f32 kTopStepOffsets[4] = {0.0f, -28.0f, -48.0f, 24.0f};
            i32 top_anchor = -1;
            for (f32 step_in : kTopStepOffsets) {
                const Vec3 probe_top{
                    cx + off_x + dir[0] * step_in,
                    cy + off_y + dir[1] * step_in,
                    lv.maxs_goldsrc.z + 38.0f
                };
                bool top_crouch = false;
                const auto [ok_t, top_g] = ground_probe(probe_top, top_crouch, true);
                if (ok_t && std::abs(top_g.z - (lv.maxs_goldsrc.z + 36.0f)) <= 48.0f) {
                    const i32 tid = get_or_add_node(top_g, top_crouch, step * 0.5f);
                    if (tid >= 0 && top_anchor < 0) {
                        top_anchor = tid;
                    }
                }
            }
            if (top_anchor >= 0 && (chain.empty() || chain.back() != top_anchor)) {
                chain.push_back(top_anchor);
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
                // If cand landed inside a closed func_door or breakable window/vent, step past its thickness.
                u16 door_chk_flags = NavEdgeFlags::kNone;
                const auto tr_chk = world.trace_hull(
                    {cur_pos.x, cur_pos.y, cur_pos.z + 4.0f},
                    {cand.x, cand.y, cand.z + 4.0f},
                    cur_crouch ? 3u : 1u
                );
                if (tr_chk.fraction < 0.96f && classify_dynamic_hit(tr_chk.hit_entity_id, door_chk_flags)) {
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

    // Spatial-hashed local edge linking + long-jump gap detection (140-280u).
    const f32 max_link = std::max(cfg.max_link_dist, step * 1.65f);
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const Vec3 a = nodes_[i].origin_g;
        const CellKey ck = to_cell(a);

        for (i32 dx = -2; dx <= 2; ++dx) {
            for (i32 dy = -2; dy <= 2; ++dy) {
                for (i32 dz = -2; dz <= 1; ++dz) {
                    const auto it = spatial_hash_.find({ck.x + dx, ck.y + dy, ck.z + dz});
                    if (it == spatial_hash_.end()) continue;
                    for (i32 j : it->second) {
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

    finalize_csr();
    analyze_tactical_heuristics(world);
}

i32 NavGraph::nearest_node(
    Vec3 pos_g,
    const physics::BspCollisionWorld* world_for_los,
    f32 max_search_radius
) const noexcept {
    if (nodes_.empty()) return -1;

    const CellKey center = to_cell(pos_g);
    const i32 cell_rad = std::clamp(
        static_cast<i32>(std::ceil(max_search_radius / std::max(16.0f, hash_cell_size_))),
        1,
        4
    );

    i32 best_los = -1;
    f32 best_los_d2 = max_search_radius * max_search_radius;
    i32 best_any = -1;
    f32 best_any_d2 = max_search_radius * max_search_radius;

    for (i32 dx = -cell_rad; dx <= cell_rad; ++dx) {
        for (i32 dy = -cell_rad; dy <= cell_rad; ++dy) {
            for (i32 dz = -cell_rad; dz <= cell_rad; ++dz) {
                const auto it = spatial_hash_.find({center.x + dx, center.y + dy, center.z + dz});
                if (it == spatial_hash_.end()) continue;
                for (i32 idx : it->second) {
                    const Vec3 npos = nodes_[static_cast<std::size_t>(idx)].origin_g;
                    const f32 rx = npos.x - pos_g.x;
                    const f32 ry = npos.y - pos_g.y;
                    // Penalize vertical separation on multi-floor maps (de_nuke, crossfire).
                    const f32 rz = (npos.z - pos_g.z) * 1.75f;
                    const f32 d2 = rx * rx + ry * ry + rz * rz;
                    const bool check_los = (world_for_los != nullptr && world_for_los->valid());
                    if (check_los) {
                        if (d2 >= best_los_d2 && d2 >= best_any_d2) continue;
                    } else {
                        if (d2 >= best_any_d2) continue;
                    }

                    if (d2 < best_any_d2) {
                        best_any_d2 = d2;
                        best_any = idx;
                    }

                    if (check_los && d2 < best_los_d2) {
                        const Vec3 eye_a{pos_g.x, pos_g.y, pos_g.z + 24.0f};
                        const Vec3 eye_b{npos.x, npos.y, npos.z + 24.0f};
                        const auto tr = world_for_los->trace_hull(eye_a, eye_b, 0u);
                        if (!tr.start_solid && tr.fraction >= 0.98f) {
                            best_los_d2 = d2;
                            best_los = idx;
                        }
                    }
                }
            }
        }
    }

    return (best_los >= 0) ? best_los : best_any;
}

void NavGraph::smooth_path(
    const physics::BspCollisionWorld* world,
    std::vector<i32>& in_out_nodes
) const {
    if (in_out_nodes.size() <= 2u) return;

    constexpr u16 kSpecialEdgeMask =
        NavEdgeFlags::kCrouch | NavEdgeFlags::kJump | NavEdgeFlags::kCrouchJump |
        NavEdgeFlags::kDrop | NavEdgeFlags::kLadder | NavEdgeFlags::kDoor |
        NavEdgeFlags::kBreakable | NavEdgeFlags::kLongJump;
    constexpr u16 kSpecialNodeMask = NavNodeFlags::kCrouchOnly | NavNodeFlags::kHazard;

    std::vector<i32> smoothed;
    smoothed.reserve(in_out_nodes.size());
    std::size_t anchor = 0;
    smoothed.push_back(in_out_nodes[0]);

    const bool has_world = (world != nullptr && world->valid());

    while (anchor + 1u < in_out_nodes.size()) {
        std::size_t best_next = anchor + 1u;

        // Only string-pull across plain walkable segments.
        u16 first_flags = 0;
        if (has_walkable_edge_flags(in_out_nodes[anchor], in_out_nodes[anchor + 1u], first_flags) &&
            (first_flags & kSpecialEdgeMask) == 0u) {
            const Vec3 p_a = nodes_[static_cast<std::size_t>(in_out_nodes[anchor])].origin_g;

            for (std::size_t cand = anchor + 2u; cand < in_out_nodes.size(); ++cand) {
                const i32 prev_id = in_out_nodes[cand - 1u];
                const i32 cand_id = in_out_nodes[cand];
                u16 seg_flags = 0;
                if (!has_walkable_edge_flags(prev_id, cand_id, seg_flags) ||
                    (seg_flags & kSpecialEdgeMask) != 0u) {
                    break;
                }
                if ((nodes_[static_cast<std::size_t>(prev_id)].flags & kSpecialNodeMask) != 0u) {
                    break;
                }

                const Vec3 p_c = nodes_[static_cast<std::size_t>(cand_id)].origin_g;
                const f32 dz_ac = std::abs(p_c.z - p_a.z);
                if (dz_ac > 36.0f) break;

                if (has_world) {
                    if (dist2d(p_a, p_c) > 512.0f) break;
                    const auto lo = world->trace_hull(
                        {p_a.x, p_a.y, p_a.z + 2.0f},
                        {p_c.x, p_c.y, p_c.z + 2.0f},
                        1u
                    );
                    if (lo.start_solid || lo.all_solid || lo.fraction < 0.98f) break;
                    if (dz_ac > 6.0f) {
                        const auto hi = world->trace_hull(
                            {p_a.x, p_a.y, p_a.z + 18.0f},
                            {p_c.x, p_c.y, p_c.z + 18.0f},
                            1u
                        );
                        if (hi.start_solid || hi.all_solid || hi.fraction < 0.98f) break;
                    }
                    // Verify floor continuity at midpoint so we don't shortcut across a gap.
                    const Vec3 mid{(p_a.x + p_c.x) * 0.5f, (p_a.y + p_c.y) * 0.5f, std::min(p_a.z, p_c.z) + 12.0f};
                    const auto fl = world->trace_hull(mid, {mid.x, mid.y, mid.z - 42.0f}, 1u);
                    if (fl.start_solid || fl.fraction >= 0.95f) break;
                    best_next = cand;
                } else {
                    // Without BSP world: prune strictly collinear grid waypoints (~3 deg tolerance).
                    const Vec3 p_b = nodes_[static_cast<std::size_t>(prev_id)].origin_g;
                    const f32 dx1 = p_b.x - p_a.x;
                    const f32 dy1 = p_b.y - p_a.y;
                    const f32 dx2 = p_c.x - p_a.x;
                    const f32 dy2 = p_c.y - p_a.y;
                    const f32 l1 = std::sqrt(dx1 * dx1 + dy1 * dy1);
                    const f32 l2 = std::sqrt(dx2 * dx2 + dy2 * dy2);
                    if (l1 < 1e-3f || l2 < 1e-3f || dz_ac > 12.0f) break;
                    const f32 cos_ang = (dx1 * dx2 + dy1 * dy2) / (l1 * l2);
                    if (cos_ang >= 0.9985f) {
                        best_next = cand;
                    } else {
                        break;
                    }
                }
            }
        }

        smoothed.push_back(in_out_nodes[best_next]);
        anchor = best_next;
    }

    in_out_nodes.swap(smoothed);
}

bool NavGraph::find_path(const NavPathQuery& query, std::vector<i32>& out_nodes) const {
    out_nodes.clear();
    const std::size_t n = nodes_.size();
    if (n == 0 || query.start_node < 0 || query.goal_node < 0 ||
        static_cast<std::size_t>(query.start_node) >= n ||
        static_cast<std::size_t>(query.goal_node) >= n) {
        return false;
    }
    if (query.start_node == query.goal_node) {
        out_nodes.push_back(query.start_node);
        return true;
    }

    const u8 team = (query.team_slot < 2u) ? query.team_slot : 0u;
    const f32 clamped_aggr = std::clamp(query.aggression, 0.0f, 1.0f);
    const f32 danger_weight = std::max(0.05f, 1.2f - clamped_aggr);
    const f32 exposure_weight = (query.exposure_weight > 0.0f)
        ? query.exposure_weight
        : (std::max(0.0f, 0.7f - clamped_aggr) * 110.0f);
    const Vec3 goal_pos = nodes_[static_cast<std::size_t>(query.goal_node)].origin_g;

    auto is_blacklisted = [&](i32 idx) noexcept {
        for (i32 b : query.blacklisted_nodes) {
            if (b == idx) return true;
        }
        return false;
    };

    auto& g_score = search_scratch_.g_score;
    auto& parent = search_scratch_.parent;
    auto& closed = search_scratch_.closed;
    auto& open = search_scratch_.open_heap;
    g_score.assign(n, std::numeric_limits<f32>::infinity());
    parent.assign(n, -1);
    closed.assign(n, 0u);
    open.clear();

    using OpenItem = NavSearchScratch::OpenItem;
    constexpr auto cmp = std::greater<OpenItem>{};

    g_score[static_cast<std::size_t>(query.start_node)] = 0.0f;
    open.push_back({dist3d(nodes_[static_cast<std::size_t>(query.start_node)].origin_g, goal_pos), query.start_node});
    std::push_heap(open.begin(), open.end(), cmp);

    bool found = false;
    while (!open.empty()) {
        std::pop_heap(open.begin(), open.end(), cmp);
        const OpenItem cur = open.back();
        open.pop_back();
        if (closed[static_cast<std::size_t>(cur.node)]) continue;
        closed[static_cast<std::size_t>(cur.node)] = 1u;

        if (cur.node == query.goal_node) {
            found = true;
            break;
        }

        const f32 cur_g = g_score[static_cast<std::size_t>(cur.node)];
        for (const NavEdge& e : edges_from(cur.node)) {
            const i32 nxt = e.to_node;
            if (nxt < 0 || static_cast<std::size_t>(nxt) >= n) continue;
            if (closed[static_cast<std::size_t>(nxt)]) continue;
            if (query.is_hostage && (e.flags & NavEdgeFlags::kNoHostage) != 0u) continue;
            if (nxt != query.goal_node && is_blacklisted(nxt)) continue;

            const NavNode& nxt_node = nodes_[static_cast<std::size_t>(nxt)];
            f32 step_cost = std::max(1.0f, e.cost);
            // Danger heatmap + exposure score + teammate path reservation + hazard penalty
            step_cost += nxt_node.danger[team] * danger_weight * 180.0f;
            step_cost += nxt_node.exposure_score * exposure_weight;
            step_cost += nxt_node.reservation[team] * 95.0f;
            if ((nxt_node.flags & NavNodeFlags::kHazard) != 0u) {
                step_cost += 2500.0f;
            }

            const f32 tentative_g = cur_g + step_cost;
            if (tentative_g < g_score[static_cast<std::size_t>(nxt)]) {
                g_score[static_cast<std::size_t>(nxt)] = tentative_g;
                parent[static_cast<std::size_t>(nxt)] = cur.node;
                const f32 h = dist3d(nxt_node.origin_g, goal_pos);
                open.push_back({tentative_g + h, nxt});
                std::push_heap(open.begin(), open.end(), cmp);
            }
        }
    }

    if (!found) return false;

    for (i32 cur = query.goal_node; cur != -1; cur = parent[static_cast<std::size_t>(cur)]) {
        out_nodes.push_back(cur);
        if (out_nodes.size() > n) break; // Safety guard
    }
    std::reverse(out_nodes.begin(), out_nodes.end());
    if (out_nodes.empty() || out_nodes.front() != query.start_node) {
        return false;
    }

    if (query.smooth_path && out_nodes.size() > 2u) {
        smooth_path(query.world_for_smoothing, out_nodes);
    }
    return true;
}

void NavGraph::record_death_danger(i32 victim_node, i32 killer_node, u8 team_slot, f32 amount) noexcept {
    if (victim_node < 0 || static_cast<std::size_t>(victim_node) >= nodes_.size()) return;
    const u8 team = (team_slot < 2u) ? team_slot : 0u;

    // 2-hop BFS spread (ZBot/YAPB decaying danger heatmap + killer's node index).
    auto apply = [&](i32 idx, f32 val) noexcept {
        auto& n = nodes_[static_cast<std::size_t>(idx)];
        n.danger[team] = std::min(5.0f, n.danger[team] + val);
        if (killer_node >= 0) {
            n.danger_index[team] = killer_node;
        }
    };

    if (search_scratch_.closed.size() < nodes_.size()) {
        search_scratch_.closed.assign(nodes_.size(), 0u);
    }
    auto& visited = search_scratch_.closed;
    auto& hop1 = search_scratch_.hop1;
    auto& visited_list = search_scratch_.visited_list;
    hop1.clear();
    visited_list.clear();

    visited[static_cast<std::size_t>(victim_node)] = 1u;
    visited_list.push_back(victim_node);
    apply(victim_node, amount);

    for (const NavEdge& e1 : edges_from(victim_node)) {
        const i32 n1 = e1.to_node;
        if (n1 < 0 || static_cast<std::size_t>(n1) >= nodes_.size() || visited[static_cast<std::size_t>(n1)]) continue;
        visited[static_cast<std::size_t>(n1)] = 1u;
        visited_list.push_back(n1);
        hop1.push_back(n1);
        apply(n1, amount * 0.55f);
    }
    for (i32 n1 : hop1) {
        for (const NavEdge& e2 : edges_from(n1)) {
            const i32 n2 = e2.to_node;
            if (n2 < 0 || static_cast<std::size_t>(n2) >= nodes_.size() || visited[static_cast<std::size_t>(n2)]) continue;
            visited[static_cast<std::size_t>(n2)] = 1u;
            visited_list.push_back(n2);
            apply(n2, amount * 0.25f);
        }
    }
    for (i32 idx : visited_list) {
        visited[static_cast<std::size_t>(idx)] = 0u;
    }
}

void NavGraph::decay_danger(f32 dt_s, f32 half_life_s) noexcept {
    if (dt_s <= 0.0f || half_life_s <= 0.0f) return;
    const f32 factor = std::pow(0.5f, dt_s / half_life_s);
    for (auto& n : nodes_) {
        n.danger[0] *= factor;
        n.danger[1] *= factor;
        if (n.danger[0] < 0.01f) { n.danger[0] = 0.0f; n.danger_index[0] = -1; }
        if (n.danger[1] < 0.01f) { n.danger[1] = 0.0f; n.danger_index[1] = -1; }
    }
}

void NavGraph::reserve_path(std::span<const i32> path_nodes, u8 team_slot, f32 penalty) noexcept {
    const u8 team = (team_slot < 2u) ? team_slot : 0u;
    for (i32 idx : path_nodes) {
        if (idx >= 0 && static_cast<std::size_t>(idx) < nodes_.size()) {
            nodes_[static_cast<std::size_t>(idx)].reservation[team] =
                std::min(3.0f, nodes_[static_cast<std::size_t>(idx)].reservation[team] + penalty);
        }
    }
}

void NavGraph::decay_reservations(f32 dt_s) noexcept {
    if (dt_s <= 0.0f) return;
    const f32 factor = std::exp(-dt_s * 0.65f);
    for (auto& n : nodes_) {
        n.reservation[0] *= factor;
        n.reservation[1] *= factor;
        if (n.reservation[0] < 0.01f) n.reservation[0] = 0.0f;
        if (n.reservation[1] < 0.01f) n.reservation[1] = 0.0f;
    }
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
        const Vec3 eye{n.origin_g.x, n.origin_g.y, n.origin_g.z + 52.0f};
        const Vec3 crouch_eye{n.origin_g.x, n.origin_g.y, n.origin_g.z + 20.0f};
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

    // Local HighGround detection via spatial hash.
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const Vec3 p = nodes_[i].origin_g;
        const CellKey ck = to_cell(p);
        f32 z_sum = 0.0f;
        u32 z_cnt = 0;
        for (i32 dx = -2; dx <= 2; ++dx) {
            for (i32 dy = -2; dy <= 2; ++dy) {
                for (i32 dz = -2; dz <= 1; ++dz) {
                    const auto it = spatial_hash_.find({ck.x + dx, ck.y + dy, ck.z + dz});
                    if (it == spatial_hash_.end()) continue;
                    for (i32 j : it->second) {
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

void NavGraph::collect_debug_edges(Vec3 center_g, f32 radius, std::vector<NavDebugEdge>& out_edges) const {
    out_edges.clear();
    if (nodes_.empty()) return;
    const f32 r2 = radius * radius;
    struct RankedEdge {
        f32 dist2 = 0.0f;
        NavDebugEdge edge{};
    };
    std::vector<RankedEdge> ranked;
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const i32 ii = static_cast<i32>(i);
        const Vec3 a = nodes_[i].origin_g;
        const f32 dax = a.x - center_g.x;
        const f32 day = a.y - center_g.y;
        const f32 daz = a.z - center_g.z;
        const f32 da2 = dax * dax + day * day + daz * daz;

        for (const NavEdge& e : edges_from(ii)) {
            if (e.to_node < 0 || static_cast<std::size_t>(e.to_node) >= nodes_.size()) continue;
            // Avoid drawing bidirectional pairs twice while still preserving one-way edges (e.g., drops).
            if (e.to_node < ii) {
                u16 rev_flags = 0u;
                if (has_walkable_edge_flags(e.to_node, ii, rev_flags)) {
                    continue;
                }
            }
            const auto& nb = nodes_[static_cast<std::size_t>(e.to_node)];
            const Vec3 b = nb.origin_g;
            const f32 mx = 0.5f * (a.x + b.x) - center_g.x;
            const f32 my = 0.5f * (a.y + b.y) - center_g.y;
            const f32 mz = 0.5f * (a.z + b.z) - center_g.z;
            const f32 mid_d2 = mx * mx + my * my + mz * mz;
            if (da2 > r2 && mid_d2 > r2) continue;

            NavDebugEdge de{};
            de.a_g = a;
            de.b_g = b;
            de.flags = e.flags;
            de.max_danger = std::max(
                std::max(nodes_[i].danger[0], nodes_[i].danger[1]),
                std::max(nb.danger[0], nb.danger[1])
            );
            ranked.push_back({mid_d2, de});
        }
    }
    // Sort nearest-first so fixed-budget debug overlays (e.g., bot_debug 2 cap) always show the
    // player's current indoor room and nearby walkable glass surfaces instead of distant lower-index nodes.
    std::sort(ranked.begin(), ranked.end(), [](const RankedEdge& lhs, const RankedEdge& rhs) noexcept {
        return lhs.dist2 < rhs.dist2;
    });
    out_edges.reserve(ranked.size());
    for (const auto& r : ranked) {
        out_edges.push_back(r.edge);
    }
}

} // namespace gsr::ai
