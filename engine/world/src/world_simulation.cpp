#include "gsr/world/world_simulation.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>
#include <unordered_map>

namespace gsr::world {

namespace {

// Authentic Quake / Half-Life 1 built-in lightstyle animation strings (0..11), evaluated at 10 Hz.
constexpr std::array<std::string_view, 12> kGoldSrcLightstyles = {{
    "m",                                                     // 0: normal
    "mmnmmommommnonmmonqnmmo",                               // 1: FLICKER (first variety)
    "abcdefghijklmnopqrstuvwxyzyxwvutsrqponmlkjihgfedcba",   // 2: SLOW STRONG PULSE
    "mmmmmaaaaammmmmaaaaaabcdefgabcdefg",                    // 3: CANDLE (first variety)
    "mamamamamama",                                          // 4: FAST STROBE
    "jklmnopqrstuvwxyzyxwvutsrqponmlkj",                     // 5: GENTLE PULSE 1
    "nmonqnmomnmomomno",                                     // 6: FLICKER (second variety)
    "mmmaaaabcdefgmmmmaaaammmaamm",                          // 7: CANDLE (second variety)
    "mmmaaammmaaammmabcdefaaaammmmabcdefmmmaaaa",            // 8: CANDLE (third variety)
    "aaaaaaaazzzzzzzz",                                      // 9: SLOW STROBE (4 fps)
    "mmamammmmammamamaaamammma",                             // 10: FLUORESCENT FLICKER
    "abcdefghijklmnopqrrqponmlkjihgfedcba"                   // 11: SLOW PULSE NOT FADE TO BLACK
}};

std::string to_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

f32 get_kv_float(const std::unordered_map<std::string, std::string>& kv, const char* key, f32 fallback) {
    const auto it = kv.find(key);
    if (it == kv.end()) return fallback;
    try {
        return std::stof(it->second);
    } catch (...) {
        return fallback;
    }
}

std::string get_kv_str(const std::unordered_map<std::string, std::string>& kv, const char* key) {
    const auto it = kv.find(key);
    return (it != kv.end()) ? it->second : std::string{};
}

bool parse_vec3(std::string_view s, Vec3& out) {
    std::istringstream iss{std::string(s)};
    return static_cast<bool>(iss >> out.x >> out.y >> out.z);
}

Vec3 movedir_from_angle(f32 angle_deg) noexcept {
    if (std::abs(angle_deg - (-1.0f)) < 0.5f) return {0.0f, 0.0f, 1.0f};   // UP
    if (std::abs(angle_deg - (-2.0f)) < 0.5f) return {0.0f, 0.0f, -1.0f};  // DOWN
    const f32 rad = angle_deg * math::kPi / 180.0f;
    return {std::cos(rad), std::sin(rad), 0.0f};
}

bool aabb_overlaps(Vec3 a_min, Vec3 a_max, Vec3 b_min, Vec3 b_max) noexcept {
    return a_min.x <= b_max.x && a_max.x >= b_min.x &&
           a_min.y <= b_max.y && a_max.y >= b_min.y &&
           a_min.z <= b_max.z && a_max.z >= b_min.z;
}

} // namespace

std::array<f32, 12> evaluate_goldsrc_lightstyles(f32 time_seconds) noexcept {
    std::array<f32, 12> out{};
    const u64 frame = static_cast<u64>(std::max(0.0f, time_seconds) * 10.0f);
    for (std::size_t i = 0; i < kGoldSrcLightstyles.size(); ++i) {
        const std::string_view pat = kGoldSrcLightstyles[i];
        if (pat.empty()) {
            out[i] = 1.0f;
            continue;
        }
        const char ch = pat[frame % pat.size()];
        const int idx = std::clamp(static_cast<int>(ch) - static_cast<int>('a'), 0, 25);
        // 'm' (12) == 1.0f normal brightness
        out[i] = static_cast<f32>(idx) / 12.0f;
    }
    return out;
}

void WorldSimulation::clear() {
    entities_.clear();
    pickups_.clear();
    teleport_dests_.clear();
    trigger_relays_.clear();
    multi_managers_.clear();
    pending_fires_.clear();
    path_nodes_.clear();
    path_by_name_.clear();
    water_volumes_.clear();
    ladder_volumes_.clear();
    ambients_.clear();
    dirty_slices_.clear();
    sound_events_.clear();
    teleport_events_.clear();
    pickup_events_.clear();
    damage_events_.clear();
    pending_changelevel_.clear();
    prev_use_pressed_ = false;
    has_nearby_usable_ = false;
}

void WorldSimulation::load_from_world(const formats::BspWorldMesh& mesh) {
    clear();

    // Map model index -> submodel span for O(1) lookup
    std::unordered_map<u32, const formats::BspSubmodelSpan*> submodel_map;
    for (const auto& sm : mesh.submodels) {
        submodel_map[sm.model_index] = &sm;
    }

    // First pass: collect path_corner & path_track point nodes before the brush pass (entity order is arbitrary)
    for (const auto& ent : mesh.entities) {
        if (ent.classname == "path_corner" || ent.classname == "path_track") {
            PathNode pn{};
            pn.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            if (pn.targetname.empty()) continue;
            if (!parse_vec3(get_kv_str(ent.kv, "origin"), pn.origin)) continue;
            pn.target = to_lower(get_kv_str(ent.kv, "target"));
            pn.altpath = to_lower(get_kv_str(ent.kv, "altpath"));
            pn.message = to_lower(get_kv_str(ent.kv, "message"));
            pn.speed = get_kv_float(ent.kv, "speed", 0.0f);
            pn.wait = get_kv_float(ent.kv, "wait", 0.0f);
            pn.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            const i32 idx = static_cast<i32>(path_nodes_.size());
            path_by_name_[pn.targetname] = idx;
            path_nodes_.push_back(std::move(pn));
        }
    }

    i32 next_id = 1;
    std::vector<PendingTargetFire> auto_triggers;

    auto is_standard_mm_key = [](std::string_view k) -> bool {
        return k == "classname" || k == "targetname" || k == "origin" ||
               k == "angles" || k == "angle" || k == "spawnflags" ||
               k == "style" || k == "zhlt_lightflags" || k == "wait" ||
               k == "delay" || k == "killtarget" || k == "master";
    };

    for (const auto& ent : mesh.entities) {
        const std::string& cls = ent.classname;

        // 0. Logic / trigger point entities (trigger_auto, trigger_relay, multi_manager)
        if (cls == "trigger_auto") {
            const std::string tgt = to_lower(get_kv_str(ent.kv, "target"));
            if (!tgt.empty()) {
                const f32 delay = std::max(0.0f, get_kv_float(ent.kv, "delay", 0.0f));
                auto_triggers.push_back({tgt, delay});
            }
            continue;
        }
        if (cls == "trigger_relay") {
            TriggerRelay tr{};
            tr.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            tr.target = to_lower(get_kv_str(ent.kv, "target"));
            tr.delay = std::max(0.0f, get_kv_float(ent.kv, "delay", 0.0f));
            const int flags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            tr.remove_on_fire = (flags & 1) != 0;
            if (!tr.targetname.empty() && !tr.target.empty()) {
                trigger_relays_.push_back(std::move(tr));
            }
            continue;
        }
        if (cls == "multi_manager") {
            MultiManager mm{};
            mm.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            if (!mm.targetname.empty()) {
                for (const auto& [k, v] : ent.kv) {
                    const std::string kl = to_lower(k);
                    if (is_standard_mm_key(kl)) continue;
                    std::string tgt = kl;
                    const std::size_t hash_pos = tgt.find('#');
                    if (hash_pos != std::string::npos) {
                        tgt.resize(hash_pos);
                    }
                    if (tgt.empty()) continue;
                    f32 delay = 0.0f;
                    try {
                        delay = std::max(0.0f, std::stof(v));
                    } catch (...) {
                        delay = 0.0f;
                    }
                    mm.entries.push_back({std::move(tgt), delay});
                }
                if (!mm.entries.empty()) {
                    multi_managers_.push_back(std::move(mm));
                }
            }
            continue;
        }

        // 1. Teleport destinations
        if (cls == "info_teleport_destination") {
            TeleportDest td{};
            td.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            if (!td.targetname.empty() && parse_vec3(get_kv_str(ent.kv, "origin"), td.origin_goldsrc)) {
                if (ent.kv.find("angle") != ent.kv.end()) {
                    const f32 deg = get_kv_float(ent.kv, "angle", 0.0f);
                    td.yaw_radians = (deg - 90.0f) * math::kPi / 180.0f;
                    td.has_angle = true;
                }
                teleport_dests_.push_back(std::move(td));
            }
            continue;
        }

        // 2. Ambient 3D positional sound emitters
        if (cls == "ambient_generic") {
            Vec3 org_g{};
            if (parse_vec3(get_kv_str(ent.kv, "origin"), org_g)) {
                AmbientEmitter amb{};
                amb.sound_path = get_kv_str(ent.kv, "message");
                if (amb.sound_path.empty()) {
                    amb.sound_path = "ambience/labdrone1.wav";
                }
                amb.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(org_g);
                const f32 health = get_kv_float(ent.kv, "health", 7.0f);
                amb.volume = std::clamp(health / 10.0f, 0.1f, 1.0f);
                const int flags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
                if ((flags & 2) != 0) amb.max_distance = 520.0f;       // Small radius
                else if ((flags & 4) != 0) amb.max_distance = 1100.0f; // Medium radius
                else if ((flags & 8) != 0) amb.max_distance = 2200.0f; // Large radius
                else amb.max_distance = 900.0f;
                ambients_.push_back(std::move(amb));
            }
            continue;
        }

        // 2b. Point pickups (healthkits, HEV batteries, weapons, ammo)
        {
            Vec3 org_g{};
            if (parse_vec3(get_kv_str(ent.kv, "origin"), org_g)) {
                if (cls == "item_healthkit") {
                    pickups_.push_back({PickupKind::Health, WeaponId::Handgun9mm, 25, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "item_battery") {
                    pickups_.push_back({PickupKind::Battery, WeaponId::Handgun9mm, 15, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "weapon_crowbar") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Crowbar, 0, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Handgun9mm, 17, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "weapon_357" || cls == "weapon_python") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Magnum357, 6, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "weapon_shotgun") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Shotgun, 8, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "weapon_9mmar" || cls == "weapon_mp5") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Mp5, 25, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "ammo_9mmclip" || cls == "ammo_glockclip") {
                    pickups_.push_back({PickupKind::Ammo, WeaponId::Handgun9mm, 17, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "ammo_9mmbox" || cls == "ammo_9mmar" || cls == "ammo_mp5clip") {
                    pickups_.push_back({PickupKind::Ammo, WeaponId::Mp5, 50, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "ammo_357") {
                    pickups_.push_back({PickupKind::Ammo, WeaponId::Magnum357, 6, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                } else if (cls == "ammo_buckshot") {
                    pickups_.push_back({PickupKind::Ammo, WeaponId::Shotgun, 12, org_g, 0.0f, 0u, 0u, {}});
                    continue;
                }
            }
        }

        // 3. Brush-based interactive entities & volumes (model = "*N")
        const std::string model_str = get_kv_str(ent.kv, "model");
        if (model_str.size() < 2 || model_str[0] != '*') {
            continue;
        }
        u32 model_idx = 0;
        try {
            model_idx = static_cast<u32>(std::stoul(model_str.substr(1)));
        } catch (...) {
            continue;
        }
        const auto sm_it = submodel_map.find(model_idx);
        if (sm_it == submodel_map.end()) continue;
        const formats::BspSubmodelSpan& sm = *sm_it->second;

        const Vec3 world_mins{
            sm.mins_goldsrc.x + sm.base_origin_goldsrc.x,
            sm.mins_goldsrc.y + sm.base_origin_goldsrc.y,
            sm.mins_goldsrc.z + sm.base_origin_goldsrc.z
        };
        const Vec3 world_maxs{
            sm.maxs_goldsrc.x + sm.base_origin_goldsrc.x,
            sm.maxs_goldsrc.y + sm.base_origin_goldsrc.y,
            sm.maxs_goldsrc.z + sm.base_origin_goldsrc.z
        };

        if (cls == "func_ladder") {
            ladder_volumes_.push_back({world_mins, world_maxs, physics::kContentsLadder});
            continue;
        }
        if (cls == "func_water") {
            water_volumes_.push_back({world_mins, world_maxs, physics::kContentsWater});
            continue;
        }

        BrushEntity be{};
        be.id = next_id++;
        be.submodel_index = model_idx;
        be.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
        be.target = to_lower(get_kv_str(ent.kv, "target"));
        be.base_mins_goldsrc = world_mins;
        be.base_maxs_goldsrc = world_maxs;
        be.pivot_goldsrc = sm.base_origin_goldsrc;
        be.first_vertex = sm.first_vertex;
        if (sm.vertex_count > 0 &&
            static_cast<std::size_t>(sm.first_vertex) + sm.vertex_count <= mesh.vertices.size()) {
            be.base_vertices.assign(
                mesh.vertices.begin() + sm.first_vertex,
                mesh.vertices.begin() + sm.first_vertex + sm.vertex_count
            );
        }

        const Vec3 size{
            std::max(1.0f, world_maxs.x - world_mins.x),
            std::max(1.0f, world_maxs.y - world_mins.y),
            std::max(1.0f, world_maxs.z - world_mins.z)
        };

        if (cls == "func_door") {
            be.kind = BrushEntityKind::Door;
            const f32 ang = get_kv_float(ent.kv, "angle", 0.0f);
            be.move_dir_goldsrc = movedir_from_angle(ang);
            const f32 lip = get_kv_float(ent.kv, "lip", 8.0f);
            const f32 axis_extent =
                std::abs(be.move_dir_goldsrc.x) * size.x +
                std::abs(be.move_dir_goldsrc.y) * size.y +
                std::abs(be.move_dir_goldsrc.z) * size.z;
            be.travel_distance = std::max(8.0f, axis_extent - lip);
            be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 100.0f));
            be.wait_seconds = get_kv_float(ent.kv, "wait", 4.0f);
            be.solid = true;
            be.touch_activatable = be.targetname.empty();
            be.sound_open = "doors/doormove1.wav";
            be.sound_close = "doors/doormove1.wav";
            entities_.push_back(std::move(be));
        } else if (cls == "func_door_rotating") {
            be.kind = BrushEntityKind::DoorRotating;
            be.travel_distance = get_kv_float(ent.kv, "distance", 90.0f);
            be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 100.0f));
            be.wait_seconds = get_kv_float(ent.kv, "wait", 4.0f);
            be.solid = true;
            be.touch_activatable = be.targetname.empty();
            be.sound_open = "doors/doormove1.wav";
            be.sound_close = "doors/doormove1.wav";
            entities_.push_back(std::move(be));
        } else if (cls == "func_button") {
            be.kind = BrushEntityKind::Button;
            const f32 ang = get_kv_float(ent.kv, "angle", 0.0f);
            be.move_dir_goldsrc = movedir_from_angle(ang);
            be.travel_distance = 5.0f;
            be.speed = std::max(10.0f, get_kv_float(ent.kv, "speed", 40.0f));
            be.wait_seconds = std::max(0.5f, get_kv_float(ent.kv, "wait", 2.0f));
            be.solid = true;
            be.touch_activatable = true;
            be.sound_open = "buttons/blip1.wav";
            entities_.push_back(std::move(be));
        } else if (cls == "func_plat") {
            be.kind = BrushEntityKind::Platform;
            be.move_dir_goldsrc = {0.0f, 0.0f, 1.0f};
            const f32 height = get_kv_float(ent.kv, "height", 0.0f);
            be.travel_distance = (height > 1.0f) ? height : std::max(16.0f, size.z - 8.0f);
            be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 120.0f));
            be.wait_seconds = get_kv_float(ent.kv, "wait", 3.0f);
            be.solid = true;
            be.touch_activatable = true;
            be.sound_open = "doors/doormove1.wav";
            be.sound_close = "doors/doormove1.wav";
            entities_.push_back(std::move(be));
        } else if (cls == "func_train" || cls == "func_tracktrain") {
            const bool is_track = (cls == "func_tracktrain");
            be.kind = is_track ? BrushEntityKind::TrackTrain : BrushEntityKind::Train;
            be.speed = std::max(1.0f, get_kv_float(ent.kv, "speed", is_track ? 64.0f : 100.0f));
            be.start_speed = std::max(0.0f, get_kv_float(ent.kv, "startspeed", 0.0f));
            be.height_offset = is_track ? get_kv_float(ent.kv, "height", 0.0f) : 0.0f;
            be.solid = true;
            be.touch_activatable = false;
            const bool has_origin_brush =
                (std::abs(sm.base_origin_goldsrc.x) > 1e-4f ||
                 std::abs(sm.base_origin_goldsrc.y) > 1e-4f ||
                 std::abs(sm.base_origin_goldsrc.z) > 1e-4f);
            be.ref_point = has_origin_brush
                ? sm.base_origin_goldsrc
                : Vec3{
                      (world_mins.x + world_maxs.x) * 0.5f,
                      (world_mins.y + world_maxs.y) * 0.5f,
                      (world_mins.z + world_maxs.z) * 0.5f
                  };
            const i32 first_idx = lookup_path_node(be.target);
            if (first_idx >= 0) {
                const PathNode& first_node = path_nodes_[static_cast<std::size_t>(first_idx)];
                be.offset_g = {
                    first_node.origin.x - be.ref_point.x,
                    first_node.origin.y - be.ref_point.y,
                    (first_node.origin.z + be.height_offset) - be.ref_point.z
                };
                be.next_node = lookup_path_node(first_node.target);
                if (std::abs(be.offset_g.x) > 1e-4f ||
                    std::abs(be.offset_g.y) > 1e-4f ||
                    std::abs(be.offset_g.z) > 1e-4f) {
                    emit_dirty_slice(be);
                }
            }
            if (is_track) {
                if (be.start_speed > 0.0f) {
                    be.cur_speed = be.start_speed;
                    be.moving = true;
                }
            } else {
                // func_train starts automatically when unnamed
                if (be.targetname.empty()) {
                    be.cur_speed = be.speed;
                    be.moving = true;
                }
            }
            entities_.push_back(std::move(be));
        } else if (cls == "trigger_once" || cls == "trigger_multiple") {
            be.kind = (cls == "trigger_once") ? BrushEntityKind::TriggerOnce : BrushEntityKind::TriggerMultiple;
            be.solid = false;
            be.wait_seconds = std::max(0.5f, get_kv_float(ent.kv, "wait", 1.5f));
            entities_.push_back(std::move(be));
        } else if (cls == "trigger_teleport") {
            be.kind = BrushEntityKind::TriggerTeleport;
            be.solid = false;
            be.wait_seconds = 0.6f;
            entities_.push_back(std::move(be));
        } else if (cls == "func_breakable") {
            be.kind = BrushEntityKind::Breakable;
            be.solid = true;
            be.touch_activatable = false;
            be.health = std::max(1.0f, get_kv_float(ent.kv, "health", 25.0f));
            const int mat = static_cast<int>(get_kv_float(ent.kv, "material", 1.0f));
            be.is_glass = (mat == 0 || mat == 7);
            entities_.push_back(std::move(be));
        } else if (cls == "func_healthcharger") {
            be.kind = BrushEntityKind::HealthCharger;
            be.solid = true;
            be.touch_activatable = false;
            be.charger_pool = 50.0f;
            entities_.push_back(std::move(be));
        } else if (cls == "func_recharge") {
            be.kind = BrushEntityKind::SuitCharger;
            be.solid = true;
            be.touch_activatable = false;
            be.charger_pool = 50.0f;
            entities_.push_back(std::move(be));
        } else if (cls == "trigger_hurt") {
            be.kind = BrushEntityKind::TriggerHurt;
            be.solid = false;
            be.hurt_damage = std::max(1.0f, get_kv_float(ent.kv, "dmg", 15.0f));
            entities_.push_back(std::move(be));
        } else if (cls == "trigger_changelevel") {
            be.kind = BrushEntityKind::TriggerChangeLevel;
            be.solid = false;
            be.target = get_kv_str(ent.kv, "map");
            entities_.push_back(std::move(be));
        }
    }

    // Fire trigger_auto entities after all map entities have been loaded
    for (const auto& at : auto_triggers) {
        if (at.timer <= 0.0f) {
            fire_target(at.target);
        } else {
            pending_fires_.push_back(at);
        }
    }

    if (!entities_.empty() || !water_volumes_.empty() || !ladder_volumes_.empty() || !ambients_.empty()) {
        core::log_info(
            "World",
            "Loaded interactive world: " + std::to_string(entities_.size()) + " brush entities, " +
                std::to_string(water_volumes_.size()) + " water volumes, " +
                std::to_string(ladder_volumes_.size()) + " ladders, " +
                std::to_string(ambients_.size()) + " ambient emitters"
        );
    }
}

i32 WorldSimulation::lookup_path_node(std::string_view name) const noexcept {
    if (name.empty()) return -1;
    const auto it = path_by_name_.find(to_lower(name));
    return (it != path_by_name_.end()) ? it->second : -1;
}

Vec3 WorldSimulation::current_offset_goldsrc(const BrushEntity& ent) const noexcept {
    if (ent.kind == BrushEntityKind::DoorRotating) {
        return {0.0f, 0.0f, 0.0f};
    }
    if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain) {
        return ent.offset_g;
    }
    const f32 d = ent.travel_distance * ent.progress;
    return {
        ent.move_dir_goldsrc.x * d,
        ent.move_dir_goldsrc.y * d,
        ent.move_dir_goldsrc.z * d
    };
}

Vec3 WorldSimulation::entity_center_yup(const BrushEntity& ent) const noexcept {
    const Vec3 ofs = current_offset_goldsrc(ent);
    const Vec3 center_g{
        (ent.base_mins_goldsrc.x + ent.base_maxs_goldsrc.x) * 0.5f + ofs.x,
        (ent.base_mins_goldsrc.y + ent.base_maxs_goldsrc.y) * 0.5f + ofs.y,
        (ent.base_mins_goldsrc.z + ent.base_maxs_goldsrc.z) * 0.5f + ofs.z
    };
    return physics::BspCollisionWorld::goldsrc_to_yup(center_g);
}

void WorldSimulation::activate_entity(BrushEntity& ent) {
    if (ent.cooldown > 0.0f) return;

    if (ent.kind == BrushEntityKind::Button) {
        if (ent.state != MoverState::Closed) return;
        ent.state = MoverState::Opening;
        ent.cooldown = 0.35f;
        if (!ent.sound_open.empty()) {
            sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.9f, 1.0f, true});
        }
        if (!ent.target.empty()) {
            fire_target(ent.target);
        }
        return;
    }

    if (ent.kind == BrushEntityKind::Door ||
        ent.kind == BrushEntityKind::DoorRotating ||
        ent.kind == BrushEntityKind::Platform) {
        if (ent.state == MoverState::Closed || ent.state == MoverState::Closing) {
            ent.state = MoverState::Opening;
            if (!ent.sound_open.empty()) {
                sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.85f, 1.0f, true});
            }
            if (!ent.target.empty()) {
                fire_target(ent.target);
            }
        } else if (ent.state == MoverState::Open) {
            ent.wait_timer = ent.wait_seconds;
        }
        return;
    }

    if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain) {
        if (ent.next_node >= 0) {
            ent.moving = true;
            ent.wait_timer = 0.0f;
            if (ent.cur_speed <= 0.0f) {
                ent.cur_speed = (ent.start_speed > 0.0f) ? ent.start_speed : ent.speed;
            }
        }
    }
}

void WorldSimulation::fire_target(std::string_view target) {
    fire_target_impl(target, 0);
}

void WorldSimulation::fire_target_impl(std::string_view target, int depth) {
    if (target.empty() || depth > 16) return;
    const std::string t_low = to_lower(target);
    for (auto& ent : entities_) {
        if (ent.targetname == t_low) {
            activate_entity(ent);
        }
    }
    for (auto& relay : trigger_relays_) {
        if (relay.targetname == t_low) {
            if (relay.remove_on_fire && relay.fired) continue;
            relay.fired = true;
            if (relay.delay <= 0.0f) {
                fire_target_impl(relay.target, depth + 1);
            } else {
                pending_fires_.push_back({relay.target, relay.delay});
            }
        }
    }
    for (const auto& mm : multi_managers_) {
        if (mm.targetname == t_low) {
            for (const auto& entry : mm.entries) {
                if (entry.delay <= 0.0f) {
                    fire_target_impl(entry.target, depth + 1);
                } else {
                    pending_fires_.push_back({entry.target, entry.delay});
                }
            }
        }
    }
}

void WorldSimulation::emit_dirty_slice(const BrushEntity& ent) {
    if (ent.base_vertices.empty()) return;

    DirtyVertexSlice slice{};
    slice.first_vertex = ent.first_vertex;
    slice.vertices = ent.base_vertices;

    if (ent.kind == BrushEntityKind::DoorRotating) {
        const f32 rad = (ent.travel_distance * ent.progress) * math::kPi / 180.0f;
        const f32 c = std::cos(rad);
        const f32 s = std::sin(rad);
        const Vec3 pivot_y = physics::BspCollisionWorld::goldsrc_to_yup(ent.pivot_goldsrc);
        for (auto& v : slice.vertices) {
            // GoldSrc Z-axis yaw rotation corresponds to Y-axis rotation in Vulkan Y-up
            const f32 rx = v.pos[0] - pivot_y.x;
            const f32 rz = v.pos[2] - pivot_y.z;
            v.pos[0] = pivot_y.x + rx * c + rz * s;
            v.pos[2] = pivot_y.z - rx * s + rz * c;
            const f32 nx = v.normal[0];
            const f32 nz = v.normal[2];
            v.normal[0] = nx * c + nz * s;
            v.normal[2] = -nx * s + nz * c;
        }
    } else {
        const Vec3 ofs_y = physics::BspCollisionWorld::goldsrc_to_yup(current_offset_goldsrc(ent));
        for (auto& v : slice.vertices) {
            v.pos[0] += ofs_y.x;
            v.pos[1] += ofs_y.y;
            v.pos[2] += ofs_y.z;
        }
    }

    dirty_slices_.push_back(std::move(slice));
}

void WorldSimulation::bind_pickup_mesh(
    Vec3 origin_goldsrc,
    u32 first_vertex,
    std::vector<formats::BspRenderVertex> base_vertices
) {
    if (base_vertices.empty()) return;
    for (auto& pk : pickups_) {
        if (!pk.base_vertices.empty()) continue;
        const f32 dx = pk.origin_goldsrc.x - origin_goldsrc.x;
        const f32 dy = pk.origin_goldsrc.y - origin_goldsrc.y;
        const f32 dz = pk.origin_goldsrc.z - origin_goldsrc.z;
        if (dx * dx + dy * dy + dz * dz < 1.0f) {
            pk.first_vertex = first_vertex;
            pk.vertex_count = static_cast<u32>(base_vertices.size());
            pk.base_vertices = std::move(base_vertices);
            return;
        }
    }
}

void WorldSimulation::emit_collapsed_slice(const BrushEntity& ent) {
    if (ent.base_vertices.empty()) return;
    DirtyVertexSlice slice{};
    slice.first_vertex = ent.first_vertex;
    slice.vertices = ent.base_vertices;
    for (auto& v : slice.vertices) {
        v.pos[0] = 0.0f;
        v.pos[1] = -99999.0f;
        v.pos[2] = 0.0f;
    }
    dirty_slices_.push_back(std::move(slice));
}

bool WorldSimulation::damage_entity(i32 entity_id, f32 damage) {
    if (entity_id <= 0 || damage <= 0.0f) return false;
    for (auto& ent : entities_) {
        if (ent.id != entity_id) continue;
        if (ent.kind == BrushEntityKind::Breakable && !ent.broken) {
            ent.health -= damage;
            if (ent.health <= 0.0f) {
                ent.broken = true;
                ent.solid = false;
                emit_collapsed_slice(ent);
                sound_events_.push_back({
                    ent.is_glass ? "debris/bustglass1.wav" : "debris/bustcrate1.wav",
                    entity_center_yup(ent),
                    0.95f,
                    1.0f,
                    true
                });
                if (!ent.target.empty()) {
                    fire_target(ent.target);
                }
            }
            return true;
        }
        if (ent.kind == BrushEntityKind::Button) {
            activate_entity(ent);
            return true;
        }
    }
    return false;
}

void WorldSimulation::step(
    Vec3 player_origin_goldsrc,
    Vec3 player_eye_yup,
    Vec3 look_dir_yup,
    bool use_pressed,
    f32 dt
) {
    dt = std::clamp(dt, 0.0f, 0.05f);
    const bool use_just_pressed = use_pressed && !prev_use_pressed_;
    prev_use_pressed_ = use_pressed;
    has_nearby_usable_ = false;

    // 0. Advance delayed target fires (multi_manager, trigger_relay, delayed trigger_auto)
    if (!pending_fires_.empty()) {
        std::vector<std::string> due;
        std::vector<PendingTargetFire> remaining;
        remaining.reserve(pending_fires_.size());
        for (auto& pf : pending_fires_) {
            pf.timer -= dt;
            if (pf.timer <= 0.0f) {
                due.push_back(std::move(pf.target));
            } else {
                remaining.push_back(std::move(pf));
            }
        }
        pending_fires_ = std::move(remaining);
        for (const auto& tgt : due) {
            fire_target(tgt);
        }
    }

    const Vec3 p_min{player_origin_goldsrc.x - 18.0f, player_origin_goldsrc.y - 18.0f, player_origin_goldsrc.z - 36.0f};
    const Vec3 p_max{player_origin_goldsrc.x + 18.0f, player_origin_goldsrc.y + 18.0f, player_origin_goldsrc.z + 36.0f};

    // 1. Check Use / Touch interaction
    BrushEntity* best_usable = nullptr;
    f32 best_use_score = 1e9f;

    for (auto& ent : entities_) {
        if (ent.cooldown > 0.0f) {
            ent.cooldown = std::max(0.0f, ent.cooldown - dt);
        }

        const Vec3 ofs = current_offset_goldsrc(ent);
        const Vec3 emin{ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z};
        const Vec3 emax{ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z};

        // Check if within Use reach (<= 118 units and loosely in front of player)
        if (ent.kind == BrushEntityKind::Button ||
            ent.kind == BrushEntityKind::Door ||
            ent.kind == BrushEntityKind::DoorRotating ||
            ent.kind == BrushEntityKind::HealthCharger ||
            ent.kind == BrushEntityKind::SuitCharger) {
            const Vec3 center_y = entity_center_yup(ent);
            const Vec3 to_ent{
                center_y.x - player_eye_yup.x,
                center_y.y - player_eye_yup.y,
                center_y.z - player_eye_yup.z
            };
            const f32 dist = std::sqrt(to_ent.x * to_ent.x + to_ent.y * to_ent.y + to_ent.z * to_ent.z);
            if (dist <= 118.0f) {
                const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
                const f32 facing = math::dot({to_ent.x * inv, to_ent.y * inv, to_ent.z * inv}, look_dir_yup);
                if (facing > 0.25f || dist < 56.0f) {
                    if (ent.kind == BrushEntityKind::HealthCharger || ent.kind == BrushEntityKind::SuitCharger) {
                        if (ent.charger_pool > 0.5f) {
                            has_nearby_usable_ = true;
                            if (use_pressed) {
                                const f32 rate = 22.0f * dt;
                                ent.charger_accum += rate;
                                if (ent.charger_accum >= 1.0f) {
                                    const int units = std::min(static_cast<int>(ent.charger_accum), static_cast<int>(ent.charger_pool));
                                    if (units > 0) {
                                        ent.charger_accum -= static_cast<f32>(units);
                                        ent.charger_pool -= static_cast<f32>(units);
                                        pickup_events_.push_back({
                                            ent.kind == BrushEntityKind::HealthCharger ? PickupKind::Health : PickupKind::Battery,
                                            WeaponId::Handgun9mm,
                                            units
                                        });
                                        if (ent.cooldown <= 0.0f) {
                                            ent.cooldown = 0.45f;
                                            sound_events_.push_back({"items/suitchargeok1.wav", center_y, 0.7f, 1.0f, true});
                                        }
                                    }
                                }
                            }
                        }
                    } else if (ent.kind == BrushEntityKind::Button || ent.touch_activatable) {
                        has_nearby_usable_ = true;
                        const f32 score = dist - facing * 40.0f;
                        if (score < best_use_score) {
                            best_use_score = score;
                            best_usable = &ent;
                        }
                    }
                }
            }
        }

        // Check touch / volume overlap
        const Vec3 pad_min{emin.x - 6.0f, emin.y - 6.0f, emin.z - 6.0f};
        const Vec3 pad_max{emax.x + 6.0f, emax.y + 6.0f, emax.z + 6.0f};
        const bool overlapping = aabb_overlaps(p_min, p_max, pad_min, pad_max);

        if (overlapping) {
            if (ent.kind == BrushEntityKind::TriggerOnce || ent.kind == BrushEntityKind::TriggerMultiple) {
                if (!ent.fired_once && ent.cooldown <= 0.0f) {
                    if (ent.kind == BrushEntityKind::TriggerOnce) {
                        ent.fired_once = true;
                    } else {
                        ent.cooldown = ent.wait_seconds;
                    }
                    fire_target(ent.target);
                }
            } else if (ent.kind == BrushEntityKind::TriggerTeleport) {
                if (ent.cooldown <= 0.0f && !ent.target.empty()) {
                    for (const auto& dest : teleport_dests_) {
                        if (dest.targetname == ent.target) {
                            ent.cooldown = ent.wait_seconds;
                            const Vec3 dest_eye_y = physics::BspCollisionWorld::goldsrc_to_yup(
                                {dest.origin_goldsrc.x, dest.origin_goldsrc.y, dest.origin_goldsrc.z + 32.0f}
                            );
                            teleport_events_.push_back({dest_eye_y, dest.yaw_radians, dest.has_angle});
                            sound_events_.push_back({"debris/beamstart7.wav", dest_eye_y, 0.9f, 1.0f, false});
                            break;
                        }
                    }
                }
            } else if (ent.kind == BrushEntityKind::TriggerHurt) {
                if (ent.cooldown <= 0.0f) {
                    ent.cooldown = 0.50f;
                    damage_events_.push_back({ent.hurt_damage, false});
                }
            } else if (ent.kind == BrushEntityKind::TriggerChangeLevel) {
                if (!ent.fired_once && !ent.target.empty()) {
                    ent.fired_once = true;
                    pending_changelevel_ = ent.target;
                }
            } else if (ent.touch_activatable &&
                       (ent.kind == BrushEntityKind::Door ||
                        ent.kind == BrushEntityKind::DoorRotating ||
                        ent.kind == BrushEntityKind::Platform ||
                        ent.kind == BrushEntityKind::Button)) {
                activate_entity(ent);
            }
        }
    }

    if (use_just_pressed && best_usable != nullptr) {
        activate_entity(*best_usable);
    }

    // 1b. Point Pickups (healthkits, HEV batteries, weapons, ammo)
    for (auto& pk : pickups_) {
        if (pk.respawn_timer > 0.0f) {
            pk.respawn_timer = std::max(0.0f, pk.respawn_timer - dt);
            if (pk.respawn_timer <= 0.0f && !pk.base_vertices.empty()) {
                dirty_slices_.push_back(DirtyVertexSlice{pk.first_vertex, pk.base_vertices});
            }
            continue;
        }
        const f32 dx = player_origin_goldsrc.x - pk.origin_goldsrc.x;
        const f32 dy = player_origin_goldsrc.y - pk.origin_goldsrc.y;
        const f32 dz = player_origin_goldsrc.z - pk.origin_goldsrc.z;
        if (dx * dx + dy * dy + dz * dz <= 48.0f * 48.0f) {
            pk.respawn_timer = 20.0f;
            if (!pk.base_vertices.empty()) {
                DirtyVertexSlice collapsed{};
                collapsed.first_vertex = pk.first_vertex;
                collapsed.vertices = pk.base_vertices;
                for (auto& v : collapsed.vertices) {
                    v.pos[0] = 0.0f;
                    v.pos[1] = -99999.0f;
                    v.pos[2] = 0.0f;
                }
                dirty_slices_.push_back(std::move(collapsed));
            }
            pickup_events_.push_back({pk.kind, pk.weapon, pk.amount});
            sound_events_.push_back({
                (pk.kind == PickupKind::Health || pk.kind == PickupKind::Battery)
                    ? "items/smallmedkit1.wav"
                    : "items/gunpickup2.wav",
                physics::BspCollisionWorld::goldsrc_to_yup(pk.origin_goldsrc),
                0.85f,
                1.0f,
                false
            });
        }
    }

    // 2. Advance mover state machines & emit updated vertex slices
    for (auto& ent : entities_) {
        ent.frame_delta = {0.0f, 0.0f, 0.0f};
        if (!ent.solid || ent.kind == BrushEntityKind::Breakable ||
            ent.kind == BrushEntityKind::HealthCharger || ent.kind == BrushEntityKind::SuitCharger) {
            continue;
        }

        if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain) {
            if (!ent.moving || ent.next_node < 0 || ent.cur_speed <= 0.0f) {
                continue;
            }
            if (ent.wait_timer > 0.0f) {
                ent.wait_timer = std::max(0.0f, ent.wait_timer - dt);
                continue;
            }
            const Vec3 old_offset = ent.offset_g;
            f32 budget = ent.cur_speed * dt;
            int guard = 0;
            while (budget > 1e-5f && ent.next_node >= 0 && ++guard <= 64) {
                PathNode& n = path_nodes_[static_cast<std::size_t>(ent.next_node)];
                const Vec3 target_pos{n.origin.x, n.origin.y, n.origin.z + ent.height_offset};
                const Vec3 cur_pos{
                    ent.ref_point.x + ent.offset_g.x,
                    ent.ref_point.y + ent.offset_g.y,
                    ent.ref_point.z + ent.offset_g.z
                };
                const Vec3 to{target_pos.x - cur_pos.x, target_pos.y - cur_pos.y, target_pos.z - cur_pos.z};
                const f32 d = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
                if (d > 1e-5f && budget < d) {
                    const f32 scale = budget / d;
                    ent.offset_g.x += to.x * scale;
                    ent.offset_g.y += to.y * scale;
                    ent.offset_g.z += to.z * scale;
                    break;
                }
                ent.offset_g.x += to.x;
                ent.offset_g.y += to.y;
                ent.offset_g.z += to.z;
                budget -= d;
                if (n.speed != 0.0f) {
                    ent.cur_speed = std::abs(n.speed);
                }
                if (!n.message.empty()) {
                    const bool fire_once = (n.spawnflags & 2) != 0;
                    if (!fire_once || !n.fired_once) {
                        n.fired_once = true;
                        fire_target(n.message);
                    }
                }
                if ((n.spawnflags & 8) != 0) {
                    ent.moving = false;
                }
                ent.wait_timer = std::max(0.0f, n.wait);
                ent.next_node = lookup_path_node(n.target);
                if (ent.next_node < 0) {
                    ent.moving = false;
                    break;
                }
                if (ent.wait_timer > 0.0f || !ent.moving) {
                    break;
                }
            }
            ent.frame_delta = {
                ent.offset_g.x - old_offset.x,
                ent.offset_g.y - old_offset.y,
                ent.offset_g.z - old_offset.z
            };
            if (std::abs(ent.frame_delta.x) > 1e-5f ||
                std::abs(ent.frame_delta.y) > 1e-5f ||
                std::abs(ent.frame_delta.z) > 1e-5f) {
                emit_dirty_slice(ent);
            }
            continue;
        }

        const Vec3 old_offset = current_offset_goldsrc(ent);
        const f32 prev_progress = ent.progress;
        const f32 rate = ent.speed / std::max(1.0f, std::abs(ent.travel_distance));

        switch (ent.state) {
            case MoverState::Closed:
                break;
            case MoverState::Opening:
                ent.progress = std::min(1.0f, ent.progress + rate * dt);
                if (ent.progress >= 1.0f) {
                    ent.state = MoverState::Open;
                    ent.wait_timer = ent.wait_seconds;
                }
                break;
            case MoverState::Open:
                if (ent.wait_seconds >= 0.0f) {
                    ent.wait_timer -= dt;
                    if (ent.wait_timer <= 0.0f) {
                        ent.state = MoverState::Closing;
                        if (!ent.sound_close.empty()) {
                            sound_events_.push_back({ent.sound_close, entity_center_yup(ent), 0.8f, 0.92f, true});
                        }
                    }
                }
                break;
            case MoverState::Closing:
                ent.progress = std::max(0.0f, ent.progress - rate * dt);
                if (ent.progress <= 0.0f) {
                    ent.state = MoverState::Closed;
                }
                break;
        }

        if (std::abs(ent.progress - prev_progress) > 1e-5f) {
            const Vec3 new_offset = current_offset_goldsrc(ent);
            ent.frame_delta = {
                new_offset.x - old_offset.x,
                new_offset.y - old_offset.y,
                new_offset.z - old_offset.z
            };
            emit_dirty_slice(ent);
        }
    }
}

std::vector<physics::DynamicSolidBox> WorldSimulation::collect_solid_boxes() const {
    std::vector<physics::DynamicSolidBox> out;
    out.reserve(entities_.size());
    for (const auto& ent : entities_) {
        if (!ent.solid) continue;
        // When a rotating door is > 35% open, allow player to walk cleanly through its doorway
        if (ent.kind == BrushEntityKind::DoorRotating && ent.progress > 0.35f) {
            continue;
        }
        const Vec3 ofs = current_offset_goldsrc(ent);
        const Vec3 hull_ofs{
            ent.pivot_goldsrc.x + ofs.x,
            ent.pivot_goldsrc.y + ofs.y,
            ent.pivot_goldsrc.z + ofs.z
        };
        out.push_back(physics::DynamicSolidBox{
            {ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z},
            {ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z},
            ent.id,
            ent.submodel_index,
            hull_ofs
        });
    }
    return out;
}

std::vector<DirtyVertexSlice> WorldSimulation::take_dirty_vertex_slices() {
    std::vector<DirtyVertexSlice> out;
    out.swap(dirty_slices_);
    return out;
}

std::vector<WorldSoundEvent> WorldSimulation::take_sound_events() {
    std::vector<WorldSoundEvent> out;
    out.swap(sound_events_);
    return out;
}

std::vector<TeleportEvent> WorldSimulation::take_teleport_events() {
    std::vector<TeleportEvent> out;
    out.swap(teleport_events_);
    return out;
}

std::vector<PickupEvent> WorldSimulation::take_pickup_events() {
    std::vector<PickupEvent> out;
    out.swap(pickup_events_);
    return out;
}

std::vector<DamageEvent> WorldSimulation::take_damage_events() {
    std::vector<DamageEvent> out;
    out.swap(damage_events_);
    return out;
}

std::string WorldSimulation::take_changelevel_request() {
    std::string out;
    out.swap(pending_changelevel_);
    return out;
}

u32 WorldSimulation::intact_breakable_count() const noexcept {
    u32 count = 0;
    for (const auto& e : entities_) {
        if (e.kind == BrushEntityKind::Breakable && !e.broken) ++count;
    }
    return count;
}

MoverState WorldSimulation::entity_state_by_targetname(std::string_view targetname) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (ent.targetname == t) {
            return ent.state;
        }
    }
    return MoverState::Closed;
}

Vec3 WorldSimulation::entity_offset_by_targetname(std::string_view targetname) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (ent.targetname == t) {
            return current_offset_goldsrc(ent);
        }
    }
    return {0.0f, 0.0f, 0.0f};
}

Vec3 WorldSimulation::entity_frame_delta(i32 entity_id) const noexcept {
    if (entity_id <= 0) return {0.0f, 0.0f, 0.0f};
    for (const auto& ent : entities_) {
        if (ent.id == entity_id) {
            return ent.frame_delta;
        }
    }
    return {0.0f, 0.0f, 0.0f};
}

bool WorldSimulation::is_entity_moving(i32 entity_id) const noexcept {
    if (entity_id <= 0) return false;
    for (const auto& ent : entities_) {
        if (ent.id == entity_id) {
            if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain) {
                return true;
            }
            return ent.kind == BrushEntityKind::Door ||
                   ent.kind == BrushEntityKind::DoorRotating ||
                   ent.kind == BrushEntityKind::Platform ||
                   ent.kind == BrushEntityKind::Button;
        }
    }
    return false;
}

} // namespace gsr::world
