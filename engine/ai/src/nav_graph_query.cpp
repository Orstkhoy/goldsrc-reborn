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

    std::vector<i32> cell_fallback;
    for (i32 dx = -cell_rad; dx <= cell_rad; ++dx) {
        for (i32 dy = -cell_rad; dy <= cell_rad; ++dy) {
            for (i32 dz = -cell_rad; dz <= cell_rad; ++dz) {
                const auto cnodes = cell_nodes(center.x + dx, center.y + dy, center.z + dz, cell_fallback);
                if (cnodes.empty()) continue;
                for (i32 idx : cnodes) {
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
        NavEdgeFlags::kBreakable | NavEdgeFlags::kLongJump |
        NavEdgeFlags::kTeleport | NavEdgeFlags::kPlatform;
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
    auto& node_gen = search_scratch_.node_gen;
    auto& open = search_scratch_.open_heap;
    if (g_score.size() < n) {
        g_score.resize(n, std::numeric_limits<f32>::infinity());
        parent.resize(n, -1);
        closed.resize(n, 0u);
        node_gen.assign(n, 0u);
        search_scratch_.generation = 0u;
    }
    ++search_scratch_.generation;
    if (search_scratch_.generation == 0u) {
        std::fill(node_gen.begin(), node_gen.end(), 0u);
        search_scratch_.generation = 1u;
    }
    const u32 gen = search_scratch_.generation;
    auto touch_node = [&](std::size_t idx) noexcept {
        if (node_gen[idx] != gen) {
            node_gen[idx] = gen;
            g_score[idx] = std::numeric_limits<f32>::infinity();
            parent[idx] = -1;
            closed[idx] = 0u;
        }
    };
    open.clear();

    using OpenItem = NavSearchScratch::OpenItem;
    constexpr auto cmp = std::greater<OpenItem>{};

    const std::size_t start_u = static_cast<std::size_t>(query.start_node);
    touch_node(start_u);
    g_score[start_u] = 0.0f;
    open.push_back({dist3d(nodes_[start_u].origin_g, goal_pos), query.start_node});
    std::push_heap(open.begin(), open.end(), cmp);

    bool found = false;
    while (!open.empty()) {
        std::pop_heap(open.begin(), open.end(), cmp);
        const OpenItem cur = open.back();
        open.pop_back();
        const std::size_t cur_u = static_cast<std::size_t>(cur.node);
        touch_node(cur_u);
        if (closed[cur_u]) continue;
        closed[cur_u] = 1u;

        if (cur.node == query.goal_node) {
            found = true;
            break;
        }

        const f32 cur_g = g_score[cur_u];
        for (const NavEdge& e : edges_from(cur.node)) {
            const i32 nxt = e.to_node;
            if (nxt < 0 || static_cast<std::size_t>(nxt) >= n) continue;
            const std::size_t nxt_u = static_cast<std::size_t>(nxt);
            touch_node(nxt_u);
            if (closed[nxt_u]) continue;
            if (query.is_hostage && (e.flags & (NavEdgeFlags::kNoHostage | NavEdgeFlags::kLadder)) != 0u) continue;
            if (nxt != query.goal_node && is_blacklisted(nxt)) continue;

            const NavNode& nxt_node = nodes_[nxt_u];
            f32 step_cost = std::max(1.0f, e.cost);
            step_cost += nxt_node.danger[team] * danger_weight * 180.0f;
            step_cost += nxt_node.exposure_score * exposure_weight;
            step_cost += nxt_node.reservation[team] * 95.0f;
            if ((nxt_node.flags & NavNodeFlags::kHazard) != 0u) {
                step_cost += 2500.0f;
            }

            const f32 tentative_g = cur_g + step_cost;
            if (tentative_g < g_score[nxt_u]) {
                g_score[nxt_u] = tentative_g;
                parent[nxt_u] = cur.node;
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

    if (search_scratch_.danger_visited.size() < nodes_.size()) {
        search_scratch_.danger_visited.assign(nodes_.size(), 0u);
    }
    auto& visited = search_scratch_.danger_visited;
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
