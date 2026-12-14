#include "gsr/ai/nav_graph.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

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

} // namespace

void NavGraph::clear() noexcept {
    nodes_.clear();
    staging_edges_.clear();
    csr_offsets_.clear();
    csr_edges_.clear();
    spatial_hash_.clear();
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
    const i32 max_nodes = std::clamp(cfg.max_nodes, 64, 4096);

    auto ground_probe = [&](Vec3 p, bool& out_crouch_only) -> std::pair<bool, Vec3> {
        out_crouch_only = false;
        // Try standing Hull 1 first, then crouch Hull 3 (vents/ducts).
        const Vec3 start{p.x, p.y, p.z + 24.0f};
        const Vec3 end{p.x, p.y, p.z - 160.0f};
        const auto tr1 = world.trace_hull(start, end, 1u);
        if (!tr1.start_solid && !tr1.all_solid && tr1.fraction < 1.0f && tr1.plane_normal.z >= 0.7f) {
            return {true, tr1.end_pos};
        }
        const auto tr3 = world.trace_hull(start, end, 3u);
        if (!tr3.start_solid && !tr3.all_solid && tr3.fraction < 1.0f && tr3.plane_normal.z >= 0.7f) {
            out_crouch_only = true;
            return {true, tr3.end_pos};
        }
        return {false, p};
    };

    std::queue<i32> frontier;
    for (const Vec3& seed : seed_origins_g) {
        if (static_cast<i32>(nodes_.size()) >= max_nodes) break;
        bool crouch_only = false;
        const auto [ok, grounded] = ground_probe(seed, crouch_only);
        if (!ok) continue;
        if (nearest_node(grounded, nullptr, step * 0.65f) >= 0) continue;

        NavNode n{};
        n.origin_g = grounded;
        if (crouch_only) n.flags |= NavNodeFlags::kCrouchOnly;
        const i32 id = add_node(n);
        frontier.push(id);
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

        for (const auto& d : kDirs) {
            if (static_cast<i32>(nodes_.size()) >= max_nodes) break;
            const Vec3 cand{cur_pos.x + d[0] * step, cur_pos.y + d[1] * step, cur_pos.z + 18.0f};
            bool crouch_only = false;
            const auto [ok, grounded] = ground_probe(cand, crouch_only);
            if (!ok) continue;

            const f32 dz = grounded.z - cur_pos.z;
            if (dz > 54.0f || dz < -192.0f) continue; // Too high to crouch-jump or lethal drop

            const i32 existing = nearest_node(grounded, nullptr, step * 0.65f);
            if (existing >= 0) continue;

            // Verify hull sweep from cur_pos -> grounded (Standing or Ducked) with strict wall clearance.
            const u32 hull = crouch_only ? 3u : 1u;
            const Vec3 lift_a{cur_pos.x, cur_pos.y, cur_pos.z + std::max(18.0f, dz + 8.0f)};
            const Vec3 lift_b{grounded.x, grounded.y, grounded.z + 18.0f};
            const auto sweep = world.trace_hull(lift_a, lift_b, hull);
            if (sweep.start_solid || sweep.all_solid || sweep.fraction < 0.98f) continue;
            if (dz <= 18.0f && dz >= -18.0f) {
                const auto low_sweep = world.trace_hull(
                    {cur_pos.x, cur_pos.y, cur_pos.z + 4.0f},
                    {grounded.x, grounded.y, grounded.z + 4.0f},
                    hull
                );
                if (low_sweep.start_solid || low_sweep.all_solid || low_sweep.fraction < 0.96f) continue;
            }

            NavNode n{};
            n.origin_g = grounded;
            if (crouch_only) n.flags |= NavNodeFlags::kCrouchOnly;
            const i32 contents = world.point_contents(grounded, 1u);
            if (contents == physics::kContentsLava || contents == physics::kContentsSlime) {
                n.flags |= NavNodeFlags::kHazard;
            }
            const i32 new_id = add_node(n);
            frontier.push(new_id);
        }

        // Ladder climb probe above current node.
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

    // Spatial-hashed local edge linking (replaces O(N^2) all-pairs linking!).
    const f32 max_link = std::max(cfg.max_link_dist, step * 1.6f);
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const Vec3 a = nodes_[i].origin_g;
        const CellKey ck = to_cell(a);

        for (i32 dx = -1; dx <= 1; ++dx) {
            for (i32 dy = -1; dy <= 1; ++dy) {
                for (i32 dz = -2; dz <= 1; ++dz) {
                    const auto it = spatial_hash_.find({ck.x + dx, ck.y + dy, ck.z + dz});
                    if (it == spatial_hash_.end()) continue;
                    for (i32 j : it->second) {
                        if (j == static_cast<i32>(i)) continue;
                        const Vec3 b = nodes_[static_cast<std::size_t>(j)].origin_g;
                        const f32 d2 = dist2d(a, b);
                        const f32 dz_ab = b.z - a.z;
                        if (d2 > max_link || dz_ab > 54.0f || dz_ab < -192.0f) continue;

                        const bool need_crouch =
                            ((nodes_[i].flags | nodes_[static_cast<std::size_t>(j)].flags) & NavNodeFlags::kCrouchOnly) != 0u;
                        const u32 hull = need_crouch ? 3u : 1u;
                        const Vec3 p_a{a.x, a.y, a.z + std::max(18.0f, dz_ab + 6.0f)};
                        const Vec3 p_b{b.x, b.y, b.z + 18.0f};
                        const auto tr = world.trace_hull(p_a, p_b, hull);
                        if (tr.start_solid || tr.all_solid || tr.fraction < 0.98f) continue;
                        if (dz_ab <= 18.0f && dz_ab >= -18.0f) {
                            const auto low_tr = world.trace_hull(
                                {a.x, a.y, a.z + 4.0f},
                                {b.x, b.y, b.z + 4.0f},
                                hull
                            );
                            if (low_tr.start_solid || low_tr.all_solid || low_tr.fraction < 0.96f) continue;
                        }

                        NavEdge e{};
                        e.to_node = j;
                        e.cost = dist3d(a, b);
                        e.flags = need_crouch ? (NavEdgeFlags::kCrouch | NavEdgeFlags::kNarrow) : NavEdgeFlags::kWalk;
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
    const f32 danger_weight = std::max(0.05f, 1.2f - std::clamp(query.aggression, 0.0f, 1.0f));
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
            // Danger heatmap + teammate path reservation + hazard penalty
            step_cost += nxt_node.danger[team] * danger_weight * 180.0f;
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
    return !out_nodes.empty() && out_nodes.front() == query.start_node;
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
    if (!world.valid() || nodes_.empty()) return;

    // 8-ray horizontal occlusion & sightline analysis (< 100 ms at map load).
    static constexpr f32 kCos8[8] = {1.0f, 0.7071f, 0.0f, -0.7071f, -1.0f, -0.7071f, 0.0f, 0.7071f};
    static constexpr f32 kSin8[8] = {0.0f, 0.7071f, 1.0f,  0.7071f,  0.0f, -0.7071f, -1.0f, -0.7071f};

    for (auto& n : nodes_) {
        const Vec3 eye{n.origin_g.x, n.origin_g.y, n.origin_g.z + 52.0f};
        int short_walls = 0;
        int long_lines = 0;
        f32 best_sniper_yaw = 0.0f;
        f32 best_sniper_dist = 0.0f;

        for (int r = 0; r < 8; ++r) {
            const Vec3 end{eye.x + kCos8[r] * 1200.0f, eye.y + kSin8[r] * 1200.0f, eye.z};
            const auto tr = world.trace_hull(eye, end, 0u);
            const f32 hit_dist = tr.fraction * 1200.0f;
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

        if (short_walls >= 4) {
            n.flags |= NavNodeFlags::kCoverSpot;
        }
        if (short_walls >= 2 && long_lines >= 1) {
            n.flags |= NavNodeFlags::kSniperSpot;
            n.yaw_min_deg = best_sniper_yaw - 35.0f;
            n.yaw_max_deg = best_sniper_yaw + 35.0f;
        }
    }
}

void NavGraph::collect_debug_edges(Vec3 center_g, f32 radius, std::vector<NavDebugEdge>& out_edges) const {
    out_edges.clear();
    if (nodes_.empty()) return;
    const f32 r2 = radius * radius;
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const Vec3 a = nodes_[i].origin_g;
        const f32 dx = a.x - center_g.x;
        const f32 dy = a.y - center_g.y;
        const f32 dz = a.z - center_g.z;
        if (dx * dx + dy * dy + dz * dz > r2) continue;

        for (const NavEdge& e : edges_from(static_cast<i32>(i))) {
            if (e.to_node <= static_cast<i32>(i)) continue; // Avoid drawing bidirectional duplicates twice
            const auto& nb = nodes_[static_cast<std::size_t>(e.to_node)];
            NavDebugEdge de{};
            de.a_g = a;
            de.b_g = nb.origin_g;
            de.flags = e.flags;
            de.max_danger = std::max(
                std::max(nodes_[i].danger[0], nodes_[i].danger[1]),
                std::max(nb.danger[0], nb.danger[1])
            );
            out_edges.push_back(de);
        }
    }
}

} // namespace gsr::ai
