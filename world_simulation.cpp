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
    path_nodes_.clear();
    auto_targets_.clear();
    auto_targets_fired_ = false;
    pending_carry_ = {};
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

    // Pre-pass: collect path_track / path_corner nodes and trigger_auto targets
    // before resolving func_tracktrain / func_train references.
    for (const auto& ent : mesh.entities) {
        const std::string& cls = ent.classname;
        if (cls == "path_track" || cls == "path_corner") {
            PathNode pn{};
            pn.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            pn.target = to_lower(get_kv_str(ent.kv, "target"));
            pn.altpath = to_lower(get_kv_str(ent.kv, "altpath"));
            pn.message = to_lower(get_kv_str(ent.kv, "message"));
            pn.speed = get_kv_float(ent.kv, "speed", 0.0f);
            pn.wait = get_kv_float(ent.kv, "wait", 0.0f);
            pn.spawnflags = static_cast<u32>(std::max(0.0f, get_kv_float(ent.kv, "spawnflags", 0.0f)));
            pn.is_track = (cls == "path_track");
            if (!pn.targetname.empty() && parse_vec3(get_kv_str(ent.kv, "origin"), pn.origin_goldsrc)) {
                path_nodes_.push_back(std::move(pn));
            }
        } else if (cls == "trigger_auto") {
            const std::string t = to_lower(get_kv_str(ent.kv, "target"));
            if (!t.empty()) {
                auto_targets_.push_back(t);
            }
        }
    }

    i32 next_id = 1;

    for (const auto& ent : mesh.entities) {
        const std::string& cls = ent.classname;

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
                const f32 yaw_rad = get_kv_float(ent.kv, "angle", 0.0f) * math::kPi / 180.0f;
                if (cls == "item_healthkit") {
                    pickups_.push_back({PickupKind::Health, WeaponId::Handgun9mm, 25, org_g, 0.0f, "models/w_medkit.mdl", yaw_rad});
                    continue;
                } else if (cls == "item_battery") {
                    pickups_.push_back({PickupKind::Battery, WeaponId::Handgun9mm, 15, org_g, 0.0f, "models/w_battery.mdl", yaw_rad});
                    continue;
                } else if (cls == "weapon_crowbar") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Crowbar, 0, org_g, 0.0f, "models/w_crowbar.mdl", yaw_rad});
                    continue;
                } else if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Handgun9mm, 17, org_g, 0.0f, "models/w_9mmhandgun.mdl", yaw_rad});
                    continue;
                } else if (cls == "weapon_357" || cls == "weapon_python") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Magnum357, 6, org_g, 0.0f, "models/w_357.mdl", yaw_rad});
                    continue;
                } else if (cls == "weapon_shotgun") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Shotgun, 8, org_g, 0.0f, "models/w_shotgun.mdl", yaw_rad});
                    continue;
                } else if (cls == "weapon_9mmar" || cls == "weapon_mp5") {
                    pickups_.push_back({PickupKind::Weapon, WeaponId::Mp5, 25, org_g, 0.0f, "models/w_9mmar.mdl", yaw_rad});
                    continue;
                } else if (cls == "ammo_9mmclip" || cls == "ammo_glockclip") {
                    pickups_.push_back({PickupKind::Ammo, WeaponId::Handgun9mm, 17, org_g, 0.0f, "models/w_9mmclip.mdl", yaw_rad});
                    continue;
                } else if (cls == "ammo_9mmbox" || cls == "ammo_9mmar" || cls == "ammo_mp5clip") {
                    pickups_.push_back({PickupKind::Ammo, WeaponId::Mp5, 50, org_g, 0.0f, "models/w_9mmarclip.mdl", yaw_rad});
                    continue;
                } else if (cls == "ammo_357") {
                    pickups_.push_back({PickupKind::Ammo, WeaponId::Magnum357, 6, org_g, 0.0f, "models/w_357ammobox.mdl", yaw_rad});
                    continue;
                } else if (cls == "ammo_buckshot") {
                    pickups_.push_back({PickupKind::Ammo, WeaponId::Shotgun, 12, org_g, 0.0f, "models/w_shotbox.mdl", yaw_rad});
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
        } else if (cls == "func_tracktrain") {
            be.kind = BrushEntityKind::TrackTrain;
            const u32 sflags = static_cast<u32>(std::max(0.0f, get_kv_float(ent.kv, "spawnflags", 0.0f)));
            be.solid = (sflags & 8u) == 0u; // SF_TRACKTRAIN_PASSABLE
            be.no_user_control = (sflags & 2u) != 0u; // SF_TRACKTRAIN_NOUSERCONTROL
            be.touch_activatable = false;
            be.speed = std::max(1.0f, get_kv_float(ent.kv, "speed", 64.0f));
            const f32 start_speed = get_kv_float(ent.kv, "startspeed", 0.0f);
            be.wheels = std::max(1.0f, get_kv_float(ent.kv, "wheels", 50.0f));
            be.track_height = get_kv_float(ent.kv, "height", 4.0f);
            be.train_pos_goldsrc = be.pivot_goldsrc;

            const i32 first_node = find_path_node(be.target);
            if (first_node >= 0) {
                be.current_node_idx = first_node;
                be.next_node_idx = resolve_next_path_node(first_node);
                const Vec3 npos = path_nodes_[static_cast<std::size_t>(first_node)].origin_goldsrc;
                be.train_pos_goldsrc = {npos.x, npos.y, npos.z + be.track_height};
                if (be.next_node_idx >= 0) {
                    const Vec3 nextp = path_nodes_[static_cast<std::size_t>(be.next_node_idx)].origin_goldsrc;
                    const f32 dx = nextp.x - npos.x;
                    const f32 dy = nextp.y - npos.y;
                    if (dx * dx + dy * dy > 1e-4f) {
                        be.base_yaw_deg = std::atan2(dy, dx) * 180.0f / math::kPi;
                        be.current_yaw_deg = be.base_yaw_deg;
                    }
                }
            }
            if (start_speed > 0.0f) {
                be.current_speed = start_speed;
                be.train_active = true;
                be.state = MoverState::Opening;
            } else if (be.targetname.empty() && be.next_node_idx >= 0) {
                be.current_speed = be.speed;
                be.train_active = true;
                be.state = MoverState::Opening;
            }
            // If initial track position differs from authored BSP origin, emit initial slice
            const Vec3 init_ofs = current_offset_goldsrc(be);
            if (std::abs(init_ofs.x) > 0.1f || std::abs(init_ofs.y) > 0.1f || std::abs(init_ofs.z) > 0.1f) {
                emit_dirty_slice(be);
            }
            entities_.push_back(std::move(be));
        } else if (cls == "func_train") {
            be.kind = BrushEntityKind::Train;
            be.solid = true;
            be.touch_activatable = false;
            be.speed = std::max(1.0f, get_kv_float(ent.kv, "speed", 100.0f));
            be.train_pos_goldsrc = be.pivot_goldsrc;

            const i32 first_node = find_path_node(be.target);
            if (first_node >= 0) {
                be.current_node_idx = first_node;
                be.next_node_idx = resolve_next_path_node(first_node);
                be.train_pos_goldsrc = path_nodes_[static_cast<std::size_t>(first_node)].origin_goldsrc;
            }
            if (be.targetname.empty() && be.next_node_idx >= 0) {
                be.current_speed = be.speed;
                be.train_active = true;
                be.state = MoverState::Opening;
            }
            const Vec3 init_ofs = current_offset_goldsrc(be);
            if (std::abs(init_ofs.x) > 0.1f || std::abs(init_ofs.y) > 0.1f || std::abs(init_ofs.z) > 0.1f) {
                emit_dirty_slice(be);
            }
            entities_.push_back(std::move(be));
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

i32 WorldSimulation::find_path_node(std::string_view name) const noexcept {
    if (name.empty()) return -1;
    const std::string low = to_lower(name);
    for (std::size_t i = 0; i < path_nodes_.size(); ++i) {
        if (path_nodes_[i].targetname == low) {
            return static_cast<i32>(i);
        }
    }
    return -1;
}

i32 WorldSimulation::resolve_next_path_node(i32 node_idx) const noexcept {
    if (node_idx < 0 || static_cast<std::size_t>(node_idx) >= path_nodes_.size()) {
        return -1;
    }
    const auto& n = path_nodes_[static_cast<std::size_t>(node_idx)];
    if (n.is_track && (n.spawnflags & 4u) != 0u && !n.altpath.empty()) {
        const i32 alt = find_path_node(n.altpath);
        if (alt >= 0) return alt;
    }
    return find_path_node(n.target);
}

Vec3 WorldSimulation::sample_track_point(i32 prev_idx, i32 curr_idx, i32 next_idx, f32 dist_along) const noexcept {
    if (curr_idx < 0 || static_cast<std::size_t>(curr_idx) >= path_nodes_.size()) {
        return {};
    }
    const Vec3 a = path_nodes_[static_cast<std::size_t>(curr_idx)].origin_goldsrc;
    if (next_idx < 0 || static_cast<std::size_t>(next_idx) >= path_nodes_.size()) {
        return a;
    }
    const Vec3 b = path_nodes_[static_cast<std::size_t>(next_idx)].origin_goldsrc;
    const Vec3 ab{b.x - a.x, b.y - a.y, b.z - a.z};
    const f32 ab_len = std::sqrt(ab.x * ab.x + ab.y * ab.y + ab.z * ab.z);

    if (dist_along < 0.0f && prev_idx >= 0 && static_cast<std::size_t>(prev_idx) < path_nodes_.size()) {
        const Vec3 p = path_nodes_[static_cast<std::size_t>(prev_idx)].origin_goldsrc;
        const Vec3 ap{p.x - a.x, p.y - a.y, p.z - a.z};
        const f32 ap_len = std::sqrt(ap.x * ap.x + ap.y * ap.y + ap.z * ap.z);
        if (ap_len > 1e-4f) {
            const f32 t = std::clamp(-dist_along / ap_len, 0.0f, 1.0f);
            return {a.x + ap.x * t, a.y + ap.y * t, a.z + ap.z * t};
        }
        return a;
    }

    if (dist_along > ab_len) {
        const i32 next2 = resolve_next_path_node(next_idx);
        if (next2 >= 0 && static_cast<std::size_t>(next2) < path_nodes_.size()) {
            const Vec3 c = path_nodes_[static_cast<std::size_t>(next2)].origin_goldsrc;
            const Vec3 bc{c.x - b.x, c.y - b.y, c.z - b.z};
            const f32 bc_len = std::sqrt(bc.x * bc.x + bc.y * bc.y + bc.z * bc.z);
            if (bc_len > 1e-4f) {
                const f32 t = std::clamp((dist_along - ab_len) / bc_len, 0.0f, 1.0f);
                return {b.x + bc.x * t, b.y + bc.y * t, b.z + bc.z * t};
            }
        }
        return b;
    }

    if (ab_len <= 1e-4f) return a;
    const f32 t = std::clamp(dist_along / ab_len, 0.0f, 1.0f);
    return {a.x + ab.x * t, a.y + ab.y * t, a.z + ab.z * t};
}

void WorldSimulation::compute_entity_world_aabb(
    const BrushEntity& ent,
    Vec3& out_min_g,
    Vec3& out_max_g,
    f32& out_floor_top_z
) const noexcept {
    const Vec3 ofs = current_offset_goldsrc(ent);
    if (ent.kind == BrushEntityKind::TrackTrain) {
        const f32 dyaw = (ent.current_yaw_deg - ent.base_yaw_deg) * math::kPi / 180.0f;
        const f32 c = std::cos(dyaw);
        const f32 s = std::sin(dyaw);
        const Vec3 center_now{ent.pivot_goldsrc.x + ofs.x, ent.pivot_goldsrc.y + ofs.y, ent.pivot_goldsrc.z + ofs.z};
        const f32 lx[2] = {ent.base_mins_goldsrc.x - ent.pivot_goldsrc.x, ent.base_maxs_goldsrc.x - ent.pivot_goldsrc.x};
        const f32 ly[2] = {ent.base_mins_goldsrc.y - ent.pivot_goldsrc.y, ent.base_maxs_goldsrc.y - ent.pivot_goldsrc.y};
        f32 min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
        for (int ix = 0; ix < 2; ++ix) {
            for (int iy = 0; iy < 2; ++iy) {
                const f32 wx = center_now.x + lx[ix] * c - ly[iy] * s;
                const f32 wy = center_now.y + lx[ix] * s + ly[iy] * c;
                min_x = std::min(min_x, wx);
                max_x = std::max(max_x, wx);
                min_y = std::min(min_y, wy);
                max_y = std::max(max_y, wy);
            }
        }
        const f32 wz_min = ent.base_mins_goldsrc.z + ofs.z;
        const f32 wz_max = ent.base_maxs_goldsrc.z + ofs.z;
        // Tall func_tracktrain (e.g. c0a0.bsp Black Mesa tram cabin) is hollow:
        // emit a solid floor slab so the player stands inside without trapping hull in all_solid!
        const bool is_hollow_cab = (wz_max - wz_min) > 72.0f;
        out_min_g = {min_x, min_y, wz_min};
        out_max_g = {max_x, max_y, is_hollow_cab ? (wz_min + 16.0f) : wz_max};
        out_floor_top_z = out_max_g.z;
        return;
    }

    out_min_g = {ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z};
    out_max_g = {ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z};
    out_floor_top_z = out_max_g.z;
}

Vec3 WorldSimulation::current_offset_goldsrc(const BrushEntity& ent) const noexcept {
    if (ent.kind == BrushEntityKind::DoorRotating) {
        return {0.0f, 0.0f, 0.0f};
    }
    if (ent.kind == BrushEntityKind::TrackTrain || ent.kind == BrushEntityKind::Train) {
        return {
            ent.train_pos_goldsrc.x - ent.pivot_goldsrc.x,
            ent.train_pos_goldsrc.y - ent.pivot_goldsrc.y,
            ent.train_pos_goldsrc.z - ent.pivot_goldsrc.z
        };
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

    if (ent.kind == BrushEntityKind::TrackTrain || ent.kind == BrushEntityKind::Train) {
        if (!ent.train_active) {
            if (ent.next_node_idx < 0 && ent.current_node_idx >= 0) {
                ent.next_node_idx = resolve_next_path_node(ent.current_node_idx);
            }
            if (ent.next_node_idx >= 0) {
                ent.train_active = true;
                ent.current_speed = ent.speed;
                ent.wait_timer = 0.0f;
                ent.state = MoverState::Opening;
            }
        } else {
            ent.train_active = false;
            ent.current_speed = 0.0f;
            ent.state = MoverState::Closed;
        }
    }
}

void WorldSimulation::fire_target(std::string_view target) {
    if (target.empty()) return;
    const std::string t_low = to_lower(target);
    for (auto& ent : entities_) {
        if (ent.targetname == t_low) {
            activate_entity(ent);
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
    } else if (ent.kind == BrushEntityKind::TrackTrain) {
        const f32 rad = (ent.current_yaw_deg - ent.base_yaw_deg) * math::kPi / 180.0f;
        const f32 c = std::cos(rad);
        const f32 s = std::sin(rad);
        const Vec3 pivot_y = physics::BspCollisionWorld::goldsrc_to_yup(ent.pivot_goldsrc);
        const Vec3 ofs_y = physics::BspCollisionWorld::goldsrc_to_yup(current_offset_goldsrc(ent));
        for (auto& v : slice.vertices) {
            const f32 rx = v.pos[0] - pivot_y.x;
            const f32 rz = v.pos[2] - pivot_y.z;
            v.pos[0] = pivot_y.x + rx * c + rz * s + ofs_y.x;
            v.pos[1] = v.pos[1] + ofs_y.y;
            v.pos[2] = pivot_y.z - rx * s + rz * c + ofs_y.z;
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
    f32 dt,
    i32 player_ground_entity_id
) {
    dt = std::clamp(dt, 0.0f, 0.05f);
    const bool use_just_pressed = use_pressed && !prev_use_pressed_;
    prev_use_pressed_ = use_pressed;
    has_nearby_usable_ = false;
    pending_carry_ = {};

    if (!auto_targets_fired_ && !auto_targets_.empty()) {
        auto_targets_fired_ = true;
        for (const auto& t : auto_targets_) {
            fire_target(t);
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
            continue;
        }
        const f32 dx = player_origin_goldsrc.x - pk.origin_goldsrc.x;
        const f32 dy = player_origin_goldsrc.y - pk.origin_goldsrc.y;
        const f32 dz = player_origin_goldsrc.z - pk.origin_goldsrc.z;
        if (dx * dx + dy * dy + dz * dz <= 48.0f * 48.0f) {
            pk.respawn_timer = 20.0f;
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

    // 2. Advance mover state machines (doors, buttons, plats, func_tracktrain, func_train) & player carry
    auto check_player_riding = [&](const BrushEntity& ent, Vec3 prev_min, Vec3 prev_max, f32 prev_floor_z) -> bool {
        if (player_ground_entity_id == ent.id) {
            return true;
        }
        const f32 feet_z = player_origin_goldsrc.z - 36.0f;
        return player_origin_goldsrc.x >= prev_min.x - 16.0f &&
               player_origin_goldsrc.x <= prev_max.x + 16.0f &&
               player_origin_goldsrc.y >= prev_min.y - 16.0f &&
               player_origin_goldsrc.y <= prev_max.y + 16.0f &&
               feet_z >= prev_floor_z - 14.0f &&
               feet_z <= prev_floor_z + 24.0f;
    };

    for (auto& ent : entities_) {
        if (ent.kind == BrushEntityKind::TrackTrain || ent.kind == BrushEntityKind::Train) {
            if (!ent.train_active || ent.current_node_idx < 0) continue;

            if (ent.wait_timer > 0.0f) {
                ent.wait_timer = std::max(0.0f, ent.wait_timer - dt);
                if (ent.wait_timer > 0.0f) continue;
            }

            if (ent.next_node_idx < 0 || static_cast<std::size_t>(ent.next_node_idx) >= path_nodes_.size()) {
                ent.train_active = false;
                ent.current_speed = 0.0f;
                ent.state = MoverState::Closed;
                continue;
            }

            Vec3 prev_min{}, prev_max{};
            f32 prev_floor_z = 0.0f;
            compute_entity_world_aabb(ent, prev_min, prev_max, prev_floor_z);
            const Vec3 prev_pos = ent.train_pos_goldsrc;
            const f32 prev_yaw_deg = ent.current_yaw_deg;

            f32 step_dist = ent.current_speed * dt;
            int guard = 0;
            while (step_dist > 0.0f && ent.next_node_idx >= 0 && ++guard < 32) {
                const Vec3 a = path_nodes_[static_cast<std::size_t>(ent.current_node_idx)].origin_goldsrc;
                const Vec3 b = path_nodes_[static_cast<std::size_t>(ent.next_node_idx)].origin_goldsrc;
                const f32 seg_len = std::sqrt(
                    (b.x - a.x) * (b.x - a.x) +
                    (b.y - a.y) * (b.y - a.y) +
                    (b.z - a.z) * (b.z - a.z)
                );
                const f32 remain = std::max(0.0f, seg_len - ent.segment_dist);
                if (step_dist < remain && seg_len > 1e-4f) {
                    ent.segment_dist += step_dist;
                    step_dist = 0.0f;
                    break;
                }

                // Arrived at next_node_idx
                step_dist -= remain;
                ent.prev_node_idx = ent.current_node_idx;
                ent.current_node_idx = ent.next_node_idx;
                ent.segment_dist = 0.0f;

                auto& arrived = path_nodes_[static_cast<std::size_t>(ent.current_node_idx)];
                if (!arrived.message.empty()) {
                    const bool fire_once = (arrived.spawnflags & 2u) != 0u;
                    if (!fire_once || !arrived.fired_message) {
                        arrived.fired_message = true;
                        fire_target(arrived.message);
                    }
                }
                if (arrived.speed > 0.0f) {
                    ent.current_speed = arrived.speed;
                }

                ent.next_node_idx = resolve_next_path_node(ent.current_node_idx);

                if (ent.kind == BrushEntityKind::Train) {
                    if (arrived.wait < 0.0f) {
                        ent.train_active = false;
                        ent.current_speed = 0.0f;
                        ent.state = MoverState::Closed;
                        step_dist = 0.0f;
                        break;
                    } else if (arrived.wait > 0.0f) {
                        ent.wait_timer = arrived.wait;
                        step_dist = 0.0f;
                        break;
                    }
                }
                if (ent.next_node_idx < 0) {
                    ent.train_active = false;
                    ent.current_speed = 0.0f;
                    ent.state = MoverState::Closed;
                    step_dist = 0.0f;
                    break;
                }
            }

            if (ent.kind == BrushEntityKind::TrackTrain) {
                const Vec3 front = sample_track_point(
                    ent.prev_node_idx, ent.current_node_idx, ent.next_node_idx,
                    ent.segment_dist + ent.wheels * 0.5f
                );
                const Vec3 back = sample_track_point(
                    ent.prev_node_idx, ent.current_node_idx, ent.next_node_idx,
                    ent.segment_dist - ent.wheels * 0.5f
                );
                ent.train_pos_goldsrc = {
                    (front.x + back.x) * 0.5f,
                    (front.y + back.y) * 0.5f,
                    (front.z + back.z) * 0.5f + ent.track_height
                };
                const f32 dx = front.x - back.x;
                const f32 dy = front.y - back.y;
                if (dx * dx + dy * dy > 1e-4f) {
                    ent.current_yaw_deg = std::atan2(dy, dx) * 180.0f / math::kPi;
                }
            } else {
                ent.train_pos_goldsrc = sample_track_point(
                    ent.prev_node_idx, ent.current_node_idx, ent.next_node_idx, ent.segment_dist
                );
            }

            const Vec3 delta{
                ent.train_pos_goldsrc.x - prev_pos.x,
                ent.train_pos_goldsrc.y - prev_pos.y,
                ent.train_pos_goldsrc.z - prev_pos.z
            };
            f32 dyaw_deg = ent.current_yaw_deg - prev_yaw_deg;
            while (dyaw_deg > 180.0f) dyaw_deg -= 360.0f;
            while (dyaw_deg < -180.0f) dyaw_deg += 360.0f;
            const f32 dyaw_rad = dyaw_deg * math::kPi / 180.0f;

            if (std::abs(delta.x) > 1e-5f || std::abs(delta.y) > 1e-5f ||
                std::abs(delta.z) > 1e-5f || std::abs(dyaw_deg) > 1e-4f) {
                emit_dirty_slice(ent);
                if (ent.solid && check_player_riding(ent, prev_min, prev_max, prev_floor_z)) {
                    pending_carry_ = PlatformCarry{true, ent.id, delta, prev_pos, dyaw_rad};
                }
            }
            continue;
        }

        if (!ent.solid || ent.kind == BrushEntityKind::Breakable ||
            ent.kind == BrushEntityKind::HealthCharger || ent.kind == BrushEntityKind::SuitCharger) {
            continue;
        }

        Vec3 prev_min{}, prev_max{};
        f32 prev_floor_z = 0.0f;
        const Vec3 prev_ofs = current_offset_goldsrc(ent);
        if (ent.kind == BrushEntityKind::Platform) {
            compute_entity_world_aabb(ent, prev_min, prev_max, prev_floor_z);
        }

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
            emit_dirty_slice(ent);
            if (ent.kind == BrushEntityKind::Platform && check_player_riding(ent, prev_min, prev_max, prev_floor_z)) {
                const Vec3 cur_ofs = current_offset_goldsrc(ent);
                const Vec3 delta{cur_ofs.x - prev_ofs.x, cur_ofs.y - prev_ofs.y, cur_ofs.z - prev_ofs.z};
                pending_carry_ = PlatformCarry{true, ent.id, delta, ent.pivot_goldsrc, 0.0f};
            }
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
        Vec3 wmin{}, wmax{};
        f32 floor_z = 0.0f;
        compute_entity_world_aabb(ent, wmin, wmax, floor_z);
        out.push_back(physics::DynamicSolidBox{wmin, wmax, ent.id});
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

PlatformCarry WorldSimulation::take_platform_carry() noexcept {
    const PlatformCarry out = pending_carry_;
    pending_carry_ = {};
    return out;
}

std::vector<WorldPickupVisual> WorldSimulation::active_pickup_visuals() const {
    std::vector<WorldPickupVisual> out;
    out.reserve(pickups_.size());
    for (const auto& pk : pickups_) {
        if (pk.respawn_timer > 0.0f) continue;
        out.push_back(WorldPickupVisual{
            pk.kind,
            pk.weapon,
            pk.model_path,
            physics::BspCollisionWorld::goldsrc_to_yup(pk.origin_goldsrc),
            pk.yaw_radians,
            true
        });
    }
    return out;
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

bool WorldSimulation::entity_origin_by_targetname(std::string_view targetname, Vec3& out_origin_goldsrc) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (ent.targetname == t) {
            if (ent.kind == BrushEntityKind::TrackTrain || ent.kind == BrushEntityKind::Train) {
                out_origin_goldsrc = ent.train_pos_goldsrc;
            } else {
                const Vec3 ofs = current_offset_goldsrc(ent);
                out_origin_goldsrc = {
                    ent.pivot_goldsrc.x + ofs.x,
                    ent.pivot_goldsrc.y + ofs.y,
                    ent.pivot_goldsrc.z + ofs.z
                };
            }
            return true;
        }
    }
    return false;
}

f32 WorldSimulation::entity_yaw_deg_by_targetname(std::string_view targetname) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (ent.targetname == t) {
            return ent.current_yaw_deg;
        }
    }
    return 0.0f;
}

} // namespace gsr::world
