// What crosses a level change with the player: trigger_transition, companions, the Gonarch and crates.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace gsr::world {

using namespace sim_detail;

namespace {

constexpr f32 kCompanionRange = 512.0f; // How far a companion may be behind when the map has no volume
constexpr f32 kSameCrate = 16.0f;       // The same crate stands at the same place of both maps
constexpr std::size_t kMaxTravellers = 16;
constexpr std::size_t kMaxVisitors = 64;

std::string text(f32 v) {
    std::ostringstream out;
    out << std::setprecision(9) << v;
    return out.str();
}

std::string text(Vec3 v) { return text(v.x) + ' ' + text(v.y) + ' ' + text(v.z); }

} // namespace

// ----------------------------------------------------------------------------------------------------------------
// Leaving
// ----------------------------------------------------------------------------------------------------------------

// Volumes with the name of the landmark say who goes along. Without one, everybody may.
bool WorldSimulation::in_transition_volume(const std::string& landmark, Vec3 mins, Vec3 maxs) const noexcept {
    bool any = false;
    for (const auto& volume : transition_volumes_) {
        if (volume.name != landmark) continue;
        any = true;
        if (aabb_overlaps(mins, maxs, volume.box.mins_goldsrc, volume.box.maxs_goldsrc)) return true;
    }
    return !any;
}

void WorldSimulation::collect_travellers(ChangeLevelRequest& req, Vec3 landmark) const {
    const bool has_volume = std::any_of(transition_volumes_.begin(), transition_volumes_.end(), [&](const TransitionVolume& v) {
        return v.name == req.landmark_name;
    });
    for (const auto& npc : npcs_) {
        // Its path goes on in the next map, however far ahead it is
        if (npc.kind == NpcKind::BigMomma && npc.alive && npc.visible && !npc.dormant && req.companions.size() < kMaxTravellers) {
            req.companions.push_back({npc.classname, boss_travel_keys(npc), math::sub(npc.origin_goldsrc, landmark), npc.yaw_radians, npc.health});
            continue;
        }
        const bool can = npc.alive && npc.visible && !npc.dormant && !npc.held && npc.script_index < 0 && npc.following;
        if (!can || npc.faction != NpcFaction::Friendly || req.companions.size() >= kMaxTravellers) continue;
        const Vec3 at = npc.origin_goldsrc;
        const Vec3 mins{at.x - npc.radius, at.y - npc.radius, at.z};
        const Vec3 maxs{at.x + npc.radius, at.y + npc.radius, at.z + npc.height};
        if (!in_transition_volume(req.landmark_name, mins, maxs)) continue;
        if (!has_volume && math::length(math::sub(at, last_player_origin_goldsrc_)) > kCompanionRange) continue;
        req.companions.push_back({npc.classname, npc.spawn_keys, math::sub(at, landmark), npc.yaw_radians, npc.health});
    }
    // The next map may have a scene for somebody who stands here, like the guard who opens the tram on c0a0e
    for (const auto& npc : npcs_) {
        if (npc.targetname.empty() || !npc.alive || !npc.visible || npc.dormant || npc.held || npc.script_index >= 0) continue;
        if (npc.following || npc.kind == NpcKind::BigMomma || req.visitors.size() >= kMaxVisitors) continue;
        const Vec3 at = npc.origin_goldsrc;
        if (!in_transition_volume(req.landmark_name, {at.x - npc.radius, at.y - npc.radius, at.z},
                                  {at.x + npc.radius, at.y + npc.radius, at.z + npc.height})) continue;
        req.visitors.push_back({npc.classname, npc.spawn_keys, math::sub(at, landmark), npc.yaw_radians, npc.health});
    }
    if (!has_volume) return;
    for (const auto& ent : entities_) {
        if (ent.kind != BrushEntityKind::Pushable || ent.killed || ent.broken || req.crates.size() >= kMaxTravellers) continue;
        Vec3 mins{}, maxs{};
        entity_world_aabb(ent, mins, maxs);
        if (!in_transition_volume(req.landmark_name, mins, maxs)) continue;
        const Vec3 offset = math::sub(mins, landmark);
        req.crates.push_back({ent.targetname, math::sub(maxs, mins), math::sub(offset, ent.offset_g), offset, ent.health});
    }
}

// ----------------------------------------------------------------------------------------------------------------
// Arriving
// ----------------------------------------------------------------------------------------------------------------

// Companions become entities of the new map, so that they get a model and a place in saved games like all others.
std::vector<formats::BspEntityData> arriving_companions(const ChangeLevelRequest& req, const formats::BspWorldMesh& mesh) {
    std::vector<formats::BspEntityData> out;
    if (!req.has_landmark) return out;
    std::optional<Vec3> landmark;
    for (const auto& ent : mesh.entities) {
        Vec3 at{};
        if (ent.classname == "info_landmark" && to_lower(get_kv_str(ent.kv, "targetname")) == to_lower(req.landmark_name) &&
            parse_vec3(get_kv_str(ent.kv, "origin"), at)) {
            landmark = at;
        }
    }
    if (!landmark) return out;
    const auto has = [&](const char* classname) {
        return std::any_of(mesh.entities.begin(), mesh.entities.end(), [&](const auto& ent) { return ent.classname == classname; });
    };
    // Only into a map with a path for it. Where one stands already, the fight starts anew, like everything in that map.
    const bool boss_may_come = has("info_bigmomma") && !has("monster_bigmomma");
    const auto name_of = [](const auto& keys, const char* key) { return to_lower(get_kv_str(keys, key)); };
    const auto is_expected = [&](const std::string& name) { // A scene waits for him, and nobody here can play it
        bool waits = false;
        for (const auto& ent : mesh.entities) {
            if (ent.classname.starts_with("monster") && (name_of(ent.kv, "targetname") == name || name_of(ent.kv, "netname") == name)) return false;
            if (ent.classname != "scripted_sequence" && ent.classname != "aiscripted_sequence") continue;
            waits = waits || name_of(ent.kv, "m_iszEntity") == name || name_of(ent.kv, "m_iszentity") == name;
        }
        return waits && std::none_of(out.begin(), out.end(), [&](const auto& ent) { return name_of(ent.kv, "targetname") == name; });
    };
    const auto arrive = [&](const ChangeLevelRequest::Companion& who, bool follows) {
        formats::BspEntityData ent{};
        ent.classname = who.classname;
        ent.kv = who.spawn_keys;
        ent.kv["classname"] = who.classname;
        ent.kv.emplace(kKeyHome, get_kv_str(who.spawn_keys, "origin")); // Stays when it travels on
        ent.kv["origin"] = text(math::add(*landmark, who.offset_goldsrc));
        ent.kv.erase("angle");
        ent.kv["angles"] = "0 " + text(who.yaw_radians * 180.0f / math::kPi) + " 0";
        ent.kv[kKeyHealth] = text(who.health);
        if (follows) ent.kv[kKeyFollows] = "1";
        out.push_back(std::move(ent));
    };
    for (const auto& who : req.companions) {
        const bool is_boss = who.classname == "monster_bigmomma";
        if (!is_boss || boss_may_come) arrive(who, !is_boss);
    }
    for (const auto& who : req.visitors) {
        if (is_expected(name_of(who.spawn_keys, "targetname"))) arrive(who, false);
    }
    return out;
}

void add_companions(formats::BspWorldMesh& mesh, const std::vector<formats::BspEntityData>& companions) {
    const std::size_t from_map = mesh.entities.size();
    for (const auto& who : companions) {
        // Somebody who comes home must not meet himself there
        const auto end = mesh.entities.begin() + static_cast<std::ptrdiff_t>(from_map);
        const auto self = std::find_if(mesh.entities.begin(), end, [&](const formats::BspEntityData& ent) {
            return ent.classname == who.classname && get_kv_str(ent.kv, "origin") == get_kv_str(who.kv, kKeyHome) &&
                   get_kv_str(ent.kv, "targetname") == get_kv_str(who.kv, "targetname");
        });
        if (self != end) self->kv = who.kv;
        else mesh.entities.push_back(who);
    }
}

void write_companions(std::ostream& out, const std::vector<formats::BspEntityData>& companions) {
    for (const auto& who : companions) {
        std::vector<std::pair<std::string, std::string>> keys(who.kv.begin(), who.kv.end());
        std::sort(keys.begin(), keys.end()); // The same companions always give the same text
        out << "companion";
        for (const auto& [key, value] : keys) {
            if ((key + value).find('\n') == std::string::npos) out << ' ' << std::quoted(key) << ' ' << std::quoted(value);
        }
        out << '\n';
    }
}

std::vector<formats::BspEntityData> read_companions(std::string_view saved) {
    std::vector<formats::BspEntityData> out;
    std::istringstream in{std::string(saved)};
    std::string line, key, value;
    while (std::getline(in, line)) {
        if (!line.starts_with("companion ") || out.size() >= kMaxTravellers) continue;
        std::istringstream ls(line.substr(10));
        formats::BspEntityData ent{};
        while (ls >> std::quoted(key) >> std::quoted(value)) ent.kv[key] = value;
        ent.classname = get_kv_str(ent.kv, "classname");
        if (ent.classname.starts_with("monster_")) out.push_back(std::move(ent));
    }
    return out;
}

// A crate is part of its map. It crosses when the next map has the same one: with the same name, or, without a
// name, with the same size at the same place.
void WorldSimulation::place_arriving_crates(const ChangeLevelRequest& req, Vec3 landmark) {
    const auto near = [](Vec3 a, Vec3 b, f32 by) {
        return std::abs(a.x - b.x) <= by && std::abs(a.y - b.y) <= by && std::abs(a.z - b.z) <= by;
    };
    const auto home = [&](const BrushEntity& ent) {
        Vec3 mins{}, maxs{};
        entity_world_aabb(ent, mins, maxs);
        return math::sub(math::sub(mins, landmark), ent.offset_g);
    };
    std::vector<const BrushEntity*> taken; // Two crates with one name must not both become the first one
    for (const auto& crate : req.crates) {
        const auto same_place = [&](const BrushEntity& ent) { return near(home(ent), crate.home_offset_goldsrc, kSameCrate); };
        const auto fits = [&](const BrushEntity& ent) {
            if (ent.kind != BrushEntityKind::Pushable || ent.killed || ent.broken || ent.targetname != crate.targetname) return false;
            if (std::find(taken.begin(), taken.end(), &ent) != taken.end()) return false;
            Vec3 mins{}, maxs{};
            entity_world_aabb(ent, mins, maxs);
            return near(math::sub(maxs, mins), crate.size, 1.0f);
        };
        auto found = std::find_if(entities_.begin(), entities_.end(), [&](const BrushEntity& ent) { return fits(ent) && same_place(ent); });
        if (found == entities_.end() && !crate.targetname.empty()) found = std::find_if(entities_.begin(), entities_.end(), fits);
        if (found == entities_.end()) continue;
        Vec3 mins{}, maxs{};
        entity_world_aabb(*found, mins, maxs);
        found->offset_g = math::add(found->offset_g, math::sub(crate.offset_goldsrc, math::sub(mins, landmark)));
        found->health = crate.health;
        taken.push_back(&*found);
        emit_dirty_slice(*found);
    }
}

} // namespace gsr::world
