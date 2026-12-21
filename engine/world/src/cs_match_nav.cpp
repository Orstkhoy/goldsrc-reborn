#include "gsr/world/cs_match.hpp"

#include "cs_match_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace gsr::world {

using namespace cs_detail;

// ============================================================================
// 5. Offline CS Bots & Automatic BSP NavGraph
// ============================================================================

void CsMatchSystem::build_nav_graph(const physics::BspCollisionWorld& col) {
    nav_nodes_.clear();
    ai_nav_graph_.clear();
    last_nav_col_ = col.valid() ? &col : nullptr;
    {
        std::vector<Vec3> seeds;
        seeds.reserve(
            t_spawns_.size() + ct_spawns_.size() + bomb_sites_.size() +
            rescue_zones_.size() + buy_zones_.size() + hostages_.size() +
            extra_nav_seeds_.size() + dm_pickups_.size()
        );
        for (const auto& sp : t_spawns_) seeds.push_back(sp.origin_g);
        for (const auto& sp : ct_spawns_) seeds.push_back(sp.origin_g);
        for (const auto& bs : bomb_sites_) seeds.push_back(bs.center_g);
        for (const auto& hz : rescue_zones_) seeds.push_back(hz.center_g);
        for (const auto& bz : buy_zones_) seeds.push_back(bz.center_g);
        for (const auto& h : hostages_) seeds.push_back(h.origin_g);
        for (const auto& es : extra_nav_seeds_) seeds.push_back(es);
        for (const auto& pk : dm_pickups_) seeds.push_back(pk.origin_g);
        if ((!seeds.empty() || !nav_teleports_.empty() || !nav_platforms_.empty()) && col.valid()) {
            ai::NavGraphConfig cfg{};
            cfg.grid_step = 64.0f;
            const bool large_multi_floor =
                (seeds.size() > 24u) || !nav_teleports_.empty() || !nav_platforms_.empty() || !col.ladder_volumes().empty();
            cfg.max_nodes = large_multi_floor ? 12288 : 8192;
            cfg.max_link_dist = 140.0f;
            cfg.teleports = nav_teleports_;
            cfg.platforms = nav_platforms_;
            ai_nav_graph_.build_from_bsp(col, seeds, cfg);
        }
    }
    nav_build_attempted_ = true;

    if (!col.valid()) {
        return;
    }

    const auto try_settle_node = [&](Vec3 probe, Vec3& out_settled) -> bool {
        physics::TraceResult floor_tr = col.trace_hull(
            {probe.x, probe.y, probe.z + 16.0f},
            {probe.x, probe.y, probe.z - 96.0f},
            1u
        );
        if (floor_tr.all_solid || floor_tr.start_solid) {
            floor_tr = col.trace_hull(
                probe,
                {probe.x, probe.y, probe.z - 96.0f},
                1u
            );
        }
        if (floor_tr.all_solid || floor_tr.start_solid || floor_tr.fraction >= 1.0f) {
            return false;
        }
        if (floor_tr.plane_normal.z < 0.65f) {
            return false;
        }
        const Vec3 settled{floor_tr.end_pos.x, floor_tr.end_pos.y, floor_tr.end_pos.z + 1.0f};
        const physics::TraceResult clear_tr = col.trace_hull(settled, settled, 1u);
        if (clear_tr.all_solid || clear_tr.start_solid) {
            return false;
        }
        out_settled = settled;
        return true;
    };

    const auto can_traverse_edge = [&](Vec3 a, Vec3 b) -> bool {
        if (std::abs(a.z - b.z) > kNavMaxZDiff) {
            return false;
        }
        const Vec3 lo = (a.z <= b.z) ? a : b;
        const Vec3 hi = (a.z <= b.z) ? b : a;

        const physics::TraceResult direct = col.trace_hull(lo, hi, 1u);
        if (!direct.all_solid && !direct.start_solid && direct.fraction >= 0.98f) {
            return true;
        }

        const Vec3 lo_up{lo.x, lo.y, lo.z + kStepHeight};
        const Vec3 hi_up{hi.x, hi.y, hi.z + kStepHeight};
        const physics::TraceResult up_tr = col.trace_hull(lo, lo_up, 1u);
        if (up_tr.all_solid || up_tr.start_solid || up_tr.fraction < 0.85f) {
            return false;
        }
        const physics::TraceResult step_tr = col.trace_hull(up_tr.end_pos, hi_up, 1u);
        return !step_tr.all_solid && !step_tr.start_solid && step_tr.fraction >= 0.98f;
    };

    std::unordered_set<u64> visited;
    visited.reserve(kNavMaxNodes * 2u);
    std::queue<std::size_t> bfs_queue;

    const auto add_seed = [&](Vec3 p) -> bool {
        if (nav_nodes_.size() >= kNavMaxNodes) {
            return false;
        }
        Vec3 settled{};
        if (!try_settle_node(p, settled)) {
            return false;
        }
        const i32 gx = static_cast<i32>(std::lround(settled.x / kNavGridStep));
        const i32 gy = static_cast<i32>(std::lround(settled.y / kNavGridStep));
        const i32 gz = static_cast<i32>(std::lround(settled.z / 72.0f));
        const u64 key = pack_nav_grid_key(gx, gy, gz);
        if (!visited.insert(key).second) {
            return false;
        }
        NavNode node{};
        node.pos_g = settled;
        const std::size_t idx = nav_nodes_.size();
        nav_nodes_.push_back(std::move(node));
        bfs_queue.push(idx);
        return true;
    };

    for (const auto& sp : ct_spawns_) {
        (void)add_seed(sp.origin_g);
    }
    for (const auto& sp : t_spawns_) {
        (void)add_seed(sp.origin_g);
    }
    for (const auto& vol : bomb_sites_) {
        if (!add_seed(vol.center_g)) {
            (void)add_seed({vol.center_g.x, vol.center_g.y, vol.mins_g.z + 40.0f});
        }
    }
    for (const auto& h : hostages_) {
        (void)add_seed(h.origin_g);
    }
    for (const auto& vol : rescue_zones_) {
        if (!add_seed(vol.center_g)) {
            (void)add_seed({vol.center_g.x, vol.center_g.y, vol.mins_g.z + 40.0f});
        }
    }
    for (const auto& vol : buy_zones_) {
        if (!add_seed(vol.center_g)) {
            (void)add_seed({vol.center_g.x, vol.center_g.y, vol.mins_g.z + 40.0f});
        }
    }
    for (const auto& es : extra_nav_seeds_) {
        if (!add_seed(es)) {
            (void)add_seed({es.x, es.y, es.z + 36.0f});
        }
    }
    if (nav_nodes_.empty()) {
        (void)add_seed({0.0f, 0.0f, 40.0f});
    }

    constexpr std::array<std::array<i32, 2>, 4> kDirs = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};

    while (!bfs_queue.empty() && nav_nodes_.size() < kNavMaxNodes) {
        const std::size_t cur_idx = bfs_queue.front();
        bfs_queue.pop();
        const Vec3 cur = nav_nodes_[cur_idx].pos_g;
        const i32 cur_gx = static_cast<i32>(std::lround(cur.x / kNavGridStep));
        const i32 cur_gy = static_cast<i32>(std::lround(cur.y / kNavGridStep));
        const i32 cur_gz = static_cast<i32>(std::lround(cur.z / 72.0f));

        for (const auto& d : kDirs) {
            if (nav_nodes_.size() >= kNavMaxNodes) {
                break;
            }
            const i32 ngx = cur_gx + d[0];
            const i32 ngy = cur_gy + d[1];
            const u64 pre_key = pack_nav_grid_key(ngx, ngy, cur_gz);
            if (visited.find(pre_key) != visited.end()) {
                continue;
            }

            const Vec3 cand{
                static_cast<f32>(ngx) * kNavGridStep,
                static_cast<f32>(ngy) * kNavGridStep,
                cur.z
            };
            Vec3 settled{};
            if (!try_settle_node(cand, settled)) {
                visited.insert(pre_key);
                continue;
            }
            if (!can_traverse_edge(cur, settled)) {
                continue;
            }

            const i32 settled_gz = static_cast<i32>(std::lround(settled.z / 72.0f));
            const u64 settled_key = pack_nav_grid_key(ngx, ngy, settled_gz);
            if (!visited.insert(settled_key).second) {
                continue;
            }
            visited.insert(pre_key);

            NavNode node{};
            node.pos_g = settled;
            const std::size_t new_idx = nav_nodes_.size();
            nav_nodes_.push_back(std::move(node));
            bfs_queue.push(new_idx);
        }
    }

    // Connect nearby walkable nodes with clear horizontal + 18u-step traces
    const std::size_t count = nav_nodes_.size();
    const f32 connect_dist_sq = kNavConnectDist * kNavConnectDist;
    for (std::size_t i = 0; i < count; ++i) {
        const Vec3 pi = nav_nodes_[i].pos_g;
        for (std::size_t j = i + 1u; j < count; ++j) {
            const Vec3 pj = nav_nodes_[j].pos_g;
            if (std::abs(pi.z - pj.z) > kNavMaxZDiff) {
                continue;
            }
            const f32 d2 = vec_len_sq(math::sub(pi, pj));
            if (d2 > connect_dist_sq || d2 < 1.0f) {
                continue;
            }
            if (can_traverse_edge(pi, pj)) {
                nav_nodes_[i].neighbors.push_back(static_cast<u16>(j));
                nav_nodes_[j].neighbors.push_back(static_cast<u16>(i));
            }
        }
    }

    // Pre-reserve A* scratch buffers so subsequent find_nav_path() calls perform zero heap allocations
    nav_g_score_.reserve(count);
    nav_came_from_.reserve(count);
    nav_closed_.reserve(count);
    nav_open_.reserve(count * 2u);
    nav_chain_.reserve(count);
}

bool CsMatchSystem::find_nav_path_waypoints(
    Vec3 from_g,
    Vec3 to_g,
    u8 team_slot,
    f32 aggression,
    std::vector<CsNavWaypoint>& out_waypoints,
    bool avoid_no_hostage
) const {
    out_waypoints.clear();
    const physics::BspCollisionWorld* smooth_world =
        (last_nav_col_ != nullptr && last_nav_col_->valid()) ? last_nav_col_ : nullptr;
    if (!ai_nav_graph_.empty()) {
        const i32 start_n = ai_nav_graph_.nearest_node(from_g, smooth_world, 420.0f);
        const i32 goal_n = ai_nav_graph_.nearest_node(to_g, smooth_world, 420.0f);
        if (start_n >= 0 && goal_n >= 0) {
            std::vector<i32> node_ids;
            ai::NavPathQuery q{};
            q.start_node = start_n;
            q.goal_node = goal_n;
            q.team_slot = (team_slot < 2u) ? team_slot : 0u;
            q.aggression = aggression;
            q.is_hostage = avoid_no_hostage;
            q.smooth_path = true;
            q.world_for_smoothing = smooth_world;
            if (ai_nav_graph_.find_path(q, node_ids)) {
                out_waypoints.reserve(node_ids.size() + 1u);
                for (std::size_t k = 0; k < node_ids.size(); ++k) {
                    const i32 nid = node_ids[k];
                    const auto& nd = ai_nav_graph_.node(nid);
                    CsNavWaypoint wp{};
                    wp.pos_g = nd.origin_g;
                    if ((nd.flags & ai::NavNodeFlags::kCrouchOnly) != 0u) {
                        wp.edge_flags |= ai::NavEdgeFlags::kCrouch;
                    }
                    if (k > 0u) {
                        for (const auto& ed : ai_nav_graph_.edges_from(node_ids[k - 1u])) {
                            if (ed.to_node == nid) {
                                wp.edge_flags |= ed.flags;
                                wp.ladder_normal_g = ed.ladder_normal_g;
                                break;
                            }
                        }
                    }
                    out_waypoints.push_back(wp);
                }
                if (out_waypoints.empty() || vec_dist_xy(out_waypoints.back().pos_g, to_g) > 20.0f) {
                    out_waypoints.push_back(CsNavWaypoint{to_g, 0u, {}});
                }
                return true;
            }
        }
    }
    if (!ai_nav_graph_.empty()) {
        // Already checked ai_nav_graph_ above; if unreachable, fall back to legacy nav_nodes_ A*
    }
    if (nav_nodes_.empty()) {
        return false;
    }
    const auto nearest_node = [&](Vec3 p) -> std::size_t {
        std::size_t best_idx = 0u;
        f32 best_score = std::numeric_limits<f32>::max();
        for (std::size_t i = 0; i < nav_nodes_.size(); ++i) {
            const Vec3 d = math::sub(nav_nodes_[i].pos_g, p);
            const f32 score = d.x * d.x + d.y * d.y + 4.0f * d.z * d.z;
            if (score < best_score) {
                best_score = score;
                best_idx = i;
            }
        }
        return best_idx;
    };
    const std::size_t start_idx = nearest_node(from_g);
    const std::size_t goal_idx = nearest_node(to_g);
    if (start_idx == goal_idx) {
        out_waypoints.push_back(CsNavWaypoint{to_g, 0u, {}});
        return true;
    }
    const std::size_t n = nav_nodes_.size();
    constexpr u16 kInvalidParent = 0xFFFFu;
    nav_g_score_.assign(n, std::numeric_limits<f32>::max());
    nav_came_from_.assign(n, kInvalidParent);
    nav_closed_.assign(n, 0u);
    nav_open_.clear();

    const auto open_cmp = [](const NavOpenEntry& a, const NavOpenEntry& b) noexcept {
        return a.f > b.f;
    };
    const Vec3 goal_pos = nav_nodes_[goal_idx].pos_g;
    nav_g_score_[start_idx] = 0.0f;
    nav_open_.push_back(NavOpenEntry{vec_dist(nav_nodes_[start_idx].pos_g, goal_pos), static_cast<u16>(start_idx)});
    std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);

    bool reached = false;
    while (!nav_open_.empty()) {
        std::pop_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
        const NavOpenEntry cur = nav_open_.back();
        nav_open_.pop_back();
        const std::size_t u = static_cast<std::size_t>(cur.idx);
        if (nav_closed_[u] != 0u) continue;
        if (u == goal_idx) {
            reached = true;
            break;
        }
        nav_closed_[u] = 1u;
        const Vec3 pu = nav_nodes_[u].pos_g;
        for (const u16 nb_u16 : nav_nodes_[u].neighbors) {
            const std::size_t v = static_cast<std::size_t>(nb_u16);
            if (v >= n || nav_closed_[v] != 0u) continue;
            const f32 tentative_g = nav_g_score_[u] + vec_dist(pu, nav_nodes_[v].pos_g);
            if (tentative_g < nav_g_score_[v]) {
                nav_came_from_[v] = static_cast<u16>(u);
                nav_g_score_[v] = tentative_g;
                nav_open_.push_back(NavOpenEntry{tentative_g + vec_dist(nav_nodes_[v].pos_g, goal_pos), nb_u16});
                std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
            }
        }
    }
    if (!reached) {
        return false;
    }
    nav_chain_.clear();
    std::size_t cur = goal_idx;
    while (cur != start_idx && nav_chain_.size() <= n) {
        nav_chain_.push_back(static_cast<u16>(cur));
        cur = nav_came_from_[cur];
        if (cur == kInvalidParent) return false;
    }
    out_waypoints.reserve(nav_chain_.size() + 1u);
    for (auto it = nav_chain_.rbegin(); it != nav_chain_.rend(); ++it) {
        out_waypoints.push_back(CsNavWaypoint{nav_nodes_[*it].pos_g, 0u, {}});
    }
    out_waypoints.push_back(CsNavWaypoint{to_g, 0u, {}});
    return true;
}

bool CsMatchSystem::find_nav_path(Vec3 from_g, Vec3 to_g, std::vector<Vec3>& out_path) const {
    out_path.clear();
    if (!ai_nav_graph_.empty()) {
        std::vector<CsNavWaypoint> wps;
        if (find_nav_path_waypoints(from_g, to_g, 0u, 0.5f, wps)) {
            out_path.reserve(wps.size());
            for (const auto& wp : wps) {
                out_path.push_back(wp.pos_g);
            }
            return true;
        }
    }
    if (nav_nodes_.empty()) {
        return false;
    }

    const auto nearest_node = [&](Vec3 p) -> std::size_t {
        std::size_t best_idx = 0u;
        f32 best_score = std::numeric_limits<f32>::max();
        for (std::size_t i = 0; i < nav_nodes_.size(); ++i) {
            const Vec3 d = math::sub(nav_nodes_[i].pos_g, p);
            const f32 score = d.x * d.x + d.y * d.y + 4.0f * d.z * d.z;
            if (score < best_score) {
                best_score = score;
                best_idx = i;
            }
        }
        return best_idx;
    };

    const std::size_t start_idx = nearest_node(from_g);
    const std::size_t goal_idx = nearest_node(to_g);
    if (start_idx == goal_idx) {
        out_path.push_back(to_g);
        return true;
    }

    const std::size_t n = nav_nodes_.size();
    constexpr u16 kInvalidParent = 0xFFFFu;
    nav_g_score_.assign(n, std::numeric_limits<f32>::max());
    nav_came_from_.assign(n, kInvalidParent);
    nav_closed_.assign(n, 0u);
    nav_open_.clear();

    const auto open_cmp = [](const NavOpenEntry& a, const NavOpenEntry& b) noexcept {
        return a.f > b.f;
    };

    const Vec3 goal_pos = nav_nodes_[goal_idx].pos_g;
    nav_g_score_[start_idx] = 0.0f;
    nav_open_.push_back(NavOpenEntry{vec_dist(nav_nodes_[start_idx].pos_g, goal_pos), static_cast<u16>(start_idx)});
    std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);

    bool reached = false;
    while (!nav_open_.empty()) {
        std::pop_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
        const NavOpenEntry cur = nav_open_.back();
        nav_open_.pop_back();
        const std::size_t u = static_cast<std::size_t>(cur.idx);
        if (nav_closed_[u] != 0u) {
            continue;
        }
        if (u == goal_idx) {
            reached = true;
            break;
        }
        nav_closed_[u] = 1u;

        const Vec3 pu = nav_nodes_[u].pos_g;
        for (const u16 nb_u16 : nav_nodes_[u].neighbors) {
            const std::size_t v = static_cast<std::size_t>(nb_u16);
            if (v >= n || nav_closed_[v] != 0u) {
                continue;
            }
            const f32 tentative_g = nav_g_score_[u] + vec_dist(pu, nav_nodes_[v].pos_g);
            if (tentative_g < nav_g_score_[v]) {
                nav_came_from_[v] = static_cast<u16>(u);
                nav_g_score_[v] = tentative_g;
                const f32 f = tentative_g + vec_dist(nav_nodes_[v].pos_g, goal_pos);
                nav_open_.push_back(NavOpenEntry{f, nb_u16});
                std::push_heap(nav_open_.begin(), nav_open_.end(), open_cmp);
            }
        }
    }

    if (!reached) {
        return false;
    }

    nav_chain_.clear();
    std::size_t cur = goal_idx;
    while (cur != start_idx && nav_chain_.size() <= n) {
        nav_chain_.push_back(static_cast<u16>(cur));
        const u16 p = nav_came_from_[cur];
        if (p == kInvalidParent) {
            return false;
        }
        cur = static_cast<std::size_t>(p);
    }
    nav_chain_.push_back(static_cast<u16>(start_idx));
    std::reverse(nav_chain_.begin(), nav_chain_.end());

    std::size_t first_idx = 0u;
    if (nav_chain_.size() > 1u && vec_dist_xy(from_g, nav_nodes_[nav_chain_[0]].pos_g) <= kNavWaypointReach) {
        first_idx = 1u;
    }
    out_path.reserve(nav_chain_.size() - first_idx + 1u);
    for (std::size_t i = first_idx; i < nav_chain_.size(); ++i) {
        out_path.push_back(nav_nodes_[nav_chain_[i]].pos_g);
    }
    if (out_path.empty() || vec_dist_xy(out_path.back(), to_g) > 24.0f) {
        out_path.push_back(to_g);
    }
    return true;
}

void CsMatchSystem::execute_bot_repath(CsBot& bot) {
    bot.repath_pending = false;
    bot.force_repath_pending = false;
    bot.nav_path.clear();
    bot.nav_waypoints.clear();
    bot.nav_path_idx = 0u;
    const u8 t_slot = (bot.team == kCsTeamCT && !deathmatch_ffa_) ? 1u : 0u;
    if (!ai_nav_graph_.empty()) {
        const bool escorting = (bot.team == kCsTeamCT) && is_bot_escorting_hostage(bot.id);
        if (find_nav_path_waypoints(bot.pos_g, bot.goal_g, t_slot, bot.ai_agent.personality().aggression, bot.nav_waypoints, escorting)) {
            bot.nav_path.reserve(bot.nav_waypoints.size());
            for (const auto& wp : bot.nav_waypoints) {
                bot.nav_path.push_back(wp.pos_g);
            }
        }
    } else if (find_nav_path(bot.pos_g, bot.goal_g, bot.nav_path)) {
        bot.nav_waypoints.reserve(bot.nav_path.size());
        for (const Vec3& p : bot.nav_path) {
            bot.nav_waypoints.push_back(CsNavWaypoint{p, 0u, {}});
        }
    }
    bot.path_recalc_timer = kBotPathRecalcIntervalS;
}

void CsMatchSystem::assign_bot_goal(CsBot& bot, Vec3 goal_g, bool force_repath) {
    const bool goal_shifted = vec_dist_xy(bot.goal_g, goal_g) > 44.0f;
    bot.goal_g = goal_g;
    if (goal_shifted) {
        bot.stuck_skipped_wp = false;
    }
    if ((!ai_nav_graph_.empty() || !nav_nodes_.empty()) && vec_dist_xy(bot.pos_g, goal_g) > kNavGoalThreshold) {
        if (force_repath || goal_shifted || bot.nav_waypoints.empty() || bot.path_recalc_timer <= 0.0f) {
            if (goal_shifted && !bot.nav_waypoints.empty()) {
                // Never leave stale waypoints pointing toward an abandoned goal!
                bot.nav_path.clear();
                bot.nav_waypoints.clear();
                bot.nav_path_idx = 0u;
            }
            static constexpr u32 kMaxPathSolvesPerTick = 10u;
            if (in_step_bots_ && path_solves_this_tick_ >= kMaxPathSolvesPerTick) {
                bot.repath_pending = true;
                bot.force_repath_pending = bot.force_repath_pending || force_repath || goal_shifted;
            } else {
                if (in_step_bots_) ++path_solves_this_tick_;
                execute_bot_repath(bot);
            }
        }
    } else {
        bot.nav_path.clear();
        bot.nav_waypoints.clear();
        bot.nav_path_idx = 0u;
        bot.repath_pending = false;
        bot.force_repath_pending = false;
    }
}

void CsMatchSystem::emit_ai_sound(const physics::BspCollisionWorld* col, const ai::SoundEvent& evt) {
    if (evt.base_radius > 0.0f && !deathmatch_ffa_ && !hostages_.empty() &&
        (evt.kind == ai::SoundKind::GunshotRifle || evt.kind == ai::SoundKind::GunshotSniper ||
         evt.kind == ai::SoundKind::Explosion)) {
        const f32 f_delta = (evt.kind == ai::SoundKind::Explosion) ? 0.78f : 0.24f;
        notify_hostages_threat(evt.origin_g, 380.0f, f_delta, col);
    }
    if (evt.base_radius <= 0.0f || bots_.empty()) {
        return;
    }
    ai::SoundEvent stamped = evt;
    if (stamped.timestamp_s <= 0.0f) {
        stamped.timestamp_s = ai_sim_time_s_;
    }
    static constexpr std::span<const ai::SmokeVolume> kNoSmokes{};
    const physics::BspCollisionWorld empty_col;
    const physics::BspCollisionWorld& use_col =
        (col != nullptr) ? *col : ((last_nav_col_ != nullptr) ? *last_nav_col_ : empty_col);
    BspAiWorldView wv(use_col, ai_sim_time_s_, kNoSmokes);
    const i32 active_bounty_id = is_bounty_coalition_active() ? ai_squads_[0].bounty().target_entity_id : -1;

    for (auto& bot : bots_) {
        if (!bot.alive || bot.blind_timer > 0.0f || bot.id == stamped.source_entity_id) {
            continue;
        }
        if (!deathmatch_ffa_ && stamped.source_team != kCsTeamNone && bot.team == stamped.source_team) {
            continue;
        }
        // Coalition hunters ignore fellow hunters' footsteps/gunfire so they stay focused on the bounty target (#42)
        if (deathmatch_ffa_ && active_bounty_id >= 0 && bot.id != active_bounty_id &&
            stamped.source_entity_id >= 0 && stamped.source_entity_id != active_bounty_id) {
            continue;
        }
        const auto* prev_snd = bot.ai_agent.perception().strongest_recent_sound(ai_sim_time_s_, 3.0f);
        const f32 prev_ts = prev_snd ? prev_snd->timestamp_s : -999.0f;
        bot.ai_agent.perception().process_sound(
            wv, bot.ai_agent.personality(), bot.id, bot.team, deathmatch_ffa_,
            bot.pos_g, stamped, bot.ai_agent.rng_state()
        );
        const auto* new_snd = bot.ai_agent.perception().strongest_recent_sound(ai_sim_time_s_, 3.0f);
        if (new_snd != nullptr && new_snd->timestamp_s >= stamped.timestamp_s - 0.001f && new_snd->timestamp_s >= prev_ts) {
            bot.los_check_timer = 0.0f;
            if (!bot.has_active_target) {
                bot.investigate_pos_g = new_snd->estimated_pos_g;
                bot.investigate_timer = 4.0f;
                const bool urgent_sound =
                    (stamped.source_entity_id == active_bounty_id && active_bounty_id >= 0) ||
                    (stamped.kind != ai::SoundKind::FootstepRun && vec_dist(bot.pos_g, new_snd->estimated_pos_g) <= 520.0f);
                if ((bot.coalition_goal_lock_timer <= 0.0f && bot.goal_commit_timer <= 0.0f) || urgent_sound) {
                    assign_bot_goal(bot, new_snd->estimated_pos_g);
                    bot.goal_commit_timer = 1.6f;
                }
            }
        }
    }
}

void CsMatchSystem::alert_sound(Vec3 pos_g, u8 source_team, f32 hear_radius) {
    if (hear_radius <= 0.0f) {
        return;
    }
    emit_ai_sound(last_nav_col_, ai::SoundEvent{
        pos_g, -1, source_team, ai::SoundKind::GunshotRifle, hear_radius, ai_sim_time_s_
    });
    for (auto& bot : bots_) {
        if (!bot.alive || bot.blind_timer > 0.0f || bot.has_active_target) {
            continue;
        }
        if (!deathmatch_ffa_ && source_team != kCsTeamNone && bot.team == source_team) {
            continue;
        }
        const bool wall_ok = (last_nav_col_ == nullptr || !last_nav_col_->valid());
        if (wall_ok && vec_dist(bot.pos_g, pos_g) <= hear_radius) {
            bot.investigate_pos_g = pos_g;
            bot.investigate_timer = 4.5f;
            bot.los_check_timer = 0.0f;
            assign_bot_goal(bot, pos_g);
        }
    }
}

void CsMatchSystem::try_play_radio(u8 team, std::string_view wav, Vec3 pos_g, CsMatchEvents& out_events) {
    if (deathmatch_ffa_) {
        return;
    }
    const std::size_t idx = (team < radio_cooldown_s_.size()) ? static_cast<std::size_t>(team) : 0u;
    if (radio_cooldown_s_[idx] > 0.0f) {
        return;
    }
    radio_cooldown_s_[idx] = kRadioCooldownS;
    push_sound(out_events, wav, pos_g, 0.85f, true);
}

} // namespace gsr::world
