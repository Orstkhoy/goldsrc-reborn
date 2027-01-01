#include "gsr/world/world_simulation.hpp"
#include "world_sim_internal.hpp"
#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <unordered_map>

namespace gsr::world {

using namespace sim_detail;

std::optional<CrateItem> crate_item_of(const formats::BspEntityData& ent, const formats::BspWorldMesh& mesh) {
    if (ent.classname != "func_breakable" && ent.classname != "func_pushable") return std::nullopt;
    CrateItem item{};
    item.classname = breakable_spawn_object_classname(static_cast<int>(get_kv_float(ent.kv, "spawnobject", 0.0f)));
    if (item.classname == nullptr) return std::nullopt;
    const std::string model = get_kv_str(ent.kv, "model");
    for (const auto& sm : mesh.submodels) {
        if (model != "*" + std::to_string(sm.model_index)) continue;
        item.origin_goldsrc = {
            (sm.mins_goldsrc.x + sm.maxs_goldsrc.x) * 0.5f + sm.base_origin_goldsrc.x,
            (sm.mins_goldsrc.y + sm.maxs_goldsrc.y) * 0.5f + sm.base_origin_goldsrc.y,
            sm.mins_goldsrc.z + sm.base_origin_goldsrc.z + 1.0f
        };
        return item;
    }
    return std::nullopt;
}

void WorldSimulation::load_brush_entity_from_world(
    const formats::BspWorldMesh& mesh,
    const formats::BspEntityData& ent,
    const std::unordered_map<u32, const formats::BspSubmodelSpan*>& submodel_map,
    i32& next_id
) {
    const std::string& cls = ent.classname;
    // 3. Brush-based interactive entities & volumes (model = "*N")
    const std::string model_str = get_kv_str(ent.kv, "model");
    if (model_str.size() < 2 || model_str[0] != '*') {
        return;
    }
    u32 model_idx = 0;
    try {
        model_idx = static_cast<u32>(std::stoul(model_str.substr(1)));
    } catch (...) {
        return;
    }
    const auto sm_it = submodel_map.find(model_idx);
    if (sm_it == submodel_map.end()) return;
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
        return;
    }
    if (cls == "func_water") {
        const int skin = static_cast<int>(get_kv_float(ent.kv, "skin", -3.0f));
        i32 contents = physics::kContentsWater;
        if (skin == physics::kContentsSlime) contents = physics::kContentsSlime;
        else if (skin == physics::kContentsLava) contents = physics::kContentsLava;
        water_volumes_.push_back({world_mins, world_maxs, contents});
        if (get_kv_str(ent.kv, "targetname").empty()) return; // Nothing can move it
    }

    BrushEntity be{};
    // Water has its own numbers, so that saved games of older versions still fit
    be.id = (cls == "func_water") ? kFirstWaterId + static_cast<i32>(water_volumes_.size()) : next_id++;
    be.submodel_index = model_idx;
    be.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
    be.target = to_lower(get_kv_str(ent.kv, "target"));
    be.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
    be.netname = to_lower(get_kv_str(ent.kv, "netname"));
    be.master = to_lower(get_kv_str(ent.kv, "master"));
    be.delay = std::max(0.0f, get_kv_float(ent.kv, "delay", 0.0f));
    be.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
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

    if (cls == "func_water") {
        load_moving_water(std::move(be), ent);
    } else if (cls == "func_door") {
        be.kind = BrushEntityKind::Door;
        Vec3 ang_vec{};
        const std::string angles_str = get_kv_str(ent.kv, "angles");
        const bool has_angles = !angles_str.empty() && parse_vec3(angles_str, ang_vec);
        const bool angles_is_zero = has_angles &&
            std::abs(ang_vec.x) < 1e-4f &&
            std::abs(ang_vec.y) < 1e-4f &&
            std::abs(ang_vec.z) < 1e-4f;
        const bool has_angle_kv = (ent.kv.find("angle") != ent.kv.end());
        if (has_angles && !(angles_is_zero && has_angle_kv)) {
            const f32 pr = ang_vec.x * math::kPi / 180.0f;
            const f32 yr = ang_vec.y * math::kPi / 180.0f;
            const f32 cp = std::cos(pr);
            be.move_dir_goldsrc = {cp * std::cos(yr), cp * std::sin(yr), -std::sin(pr)};
        } else {
            const f32 ang = get_kv_float(ent.kv, "angle", 0.0f);
            be.move_dir_goldsrc = movedir_from_angle(ang);
        }
        const f32 lip = get_kv_float(ent.kv, "lip", 8.0f);
        const f32 axis_extent =
            std::abs(be.move_dir_goldsrc.x) * size.x +
            std::abs(be.move_dir_goldsrc.y) * size.y +
            std::abs(be.move_dir_goldsrc.z) * size.z;
        be.travel_distance = std::max(8.0f, axis_extent - lip);
        be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 100.0f));
        be.wait_seconds = get_kv_float(ent.kv, "wait", 4.0f);
        be.reverses_when_blocked = be.wait_seconds >= 0.0f;
        be.hurt_damage = get_kv_float(ent.kv, "dmg", 0.0f);
        const int dflags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
        be.toggle_door = (dflags & 32) != 0;
        if (be.toggle_door) {
            be.wait_seconds = -1.0f;
        }
        be.solid = (dflags & 8) == 0; // SF_DOOR_PASSABLE
        be.touch_activatable = be.targetname.empty() && ((dflags & 256) == 0);
        be.use_activatable = ((dflags & 256) != 0) || be.touch_activatable;
        be.sound_open = "doors/doormove1.wav";
        be.sound_close = "doors/doormove1.wav";
        if ((dflags & 1) != 0) { // SF_DOOR_START_OPEN: rests at Open until triggered
            be.start_open = true;
            be.start_open_waiting = true;
            be.state = MoverState::Open;
            be.progress = 1.0f;
            emit_dirty_slice(be);
        }
        entities_.push_back(std::move(be));
    } else if (cls == "func_door_rotating") {
        be.kind = BrushEntityKind::DoorRotating;
        be.travel_distance = get_kv_float(ent.kv, "distance", 90.0f);
        const int rflags = be.spawnflags;
        if ((rflags & 2) != 0) { // SF_DOOR_ROTATE_BACKWARDS
            be.travel_distance = -be.travel_distance;
        }
        be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 100.0f));
        be.wait_seconds = get_kv_float(ent.kv, "wait", 4.0f);
        be.reverses_when_blocked = be.wait_seconds >= 0.0f;
        be.hurt_damage = get_kv_float(ent.kv, "dmg", 0.0f);
        be.rot_axis = rot_axis_from_spawnflags(rflags);
        be.toggle_door = (rflags & 32) != 0;
        if (be.toggle_door) {
            be.wait_seconds = -1.0f;
        }
        be.solid = (rflags & 8) == 0; // SF_DOOR_PASSABLE
        be.touch_activatable = be.targetname.empty() && ((rflags & 256) == 0);
        be.use_activatable = ((rflags & 256) != 0) || be.touch_activatable;
        be.sound_open = "doors/doormove1.wav";
        be.sound_close = "doors/doormove1.wav";
        if ((rflags & 1) != 0) { // SF_DOOR_START_OPEN: rests at Open until triggered
            be.start_open = true;
            be.start_open_waiting = true;
            be.state = MoverState::Open;
            be.progress = 1.0f;
            emit_dirty_slice(be);
        }
        entities_.push_back(std::move(be));
    } else if (cls == "momentary_rot_button") {
        be.kind = BrushEntityKind::MomentaryRotButton;
        be.travel_distance = get_kv_float(ent.kv, "distance", 90.0f);
        be.speed = std::max(1.0f, get_kv_float(ent.kv, "speed", 50.0f));
        be.return_speed = std::max(0.0f, get_kv_float(ent.kv, "returnspeed", 0.0f));
        const int mflags = be.spawnflags;
        be.auto_return = (mflags & 16) != 0;
        // GoldSrc halflife.fgd / buttons.cpp: bit 1 = SF_MOMENTARY_DOOR ("Door Hack": acts as a wheel-driven
        // rotating door/bridge, NOT directly +use-able by player!), bit 2 = "Not useable".
        be.use_activatable = ((mflags & 1) == 0) && ((mflags & 2) == 0);
        be.toggle_door = false;
        be.rot_axis = rot_axis_from_spawnflags(mflags);
        be.solid = true;
        be.touch_activatable = false;
        be.sound_open = "buttons/lever1.wav";
        entities_.push_back(std::move(be));
    } else if (cls == "momentary_door") {
        be.kind = BrushEntityKind::MomentaryDoor;
        be.move_dir_goldsrc = parse_movedir_from_kv(ent.kv);
        const f32 lip = get_kv_float(ent.kv, "lip", 8.0f);
        const f32 axis_extent =
            std::abs(be.move_dir_goldsrc.x) * size.x +
            std::abs(be.move_dir_goldsrc.y) * size.y +
            std::abs(be.move_dir_goldsrc.z) * size.z;
        be.travel_distance = std::max(8.0f, axis_extent - lip);
        be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 100.0f));
        const int mflags = be.spawnflags;
        be.solid = (mflags & 8) == 0; // SF_DOOR_PASSABLE
        be.touch_activatable = false;
        be.sound_open = "doors/doormove1.wav";
        be.sound_close = "doors/doormove1.wav";
        if ((mflags & 1) != 0) { // START_OPEN
            be.state = MoverState::Open;
            be.progress = 1.0f;
            emit_dirty_slice(be);
        }
        entities_.push_back(std::move(be));
    } else if (cls == "func_rot_button") {
        be.kind = BrushEntityKind::RotButton;
        be.travel_distance = get_kv_float(ent.kv, "distance", 90.0f);
        if ((be.spawnflags & 2) != 0) {
            be.travel_distance = -be.travel_distance;
        }
        be.speed = std::max(1.0f, get_kv_float(ent.kv, "speed", 50.0f));
        const f32 raw_wait = get_kv_float(ent.kv, "wait", 1.0f);
        be.stay_pushed = (raw_wait < 0.0f);
        be.wait_seconds = (raw_wait < 0.0f) ? -1.0f : std::max(0.1f, raw_wait);
        const int rflags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
        be.toggle_door = (rflags & 32) != 0;
        if (be.toggle_door) {
            be.wait_seconds = -1.0f;
        }
        be.health = get_kv_float(ent.kv, "health", 0.0f);
        be.rot_axis = rot_axis_from_spawnflags(rflags);
        be.solid = true;
        be.touch_activatable = false;
        be.sound_open = "buttons/blip1.wav";
        be.sound_close = "buttons/blip1.wav";
        entities_.push_back(std::move(be));
    } else if (cls == "func_button") {
        be.kind = BrushEntityKind::Button;
        be.move_dir_goldsrc = parse_movedir_from_kv(ent.kv);
        const int bflags = be.spawnflags;
        const f32 lip = get_kv_float(ent.kv, "lip", 4.0f);
        const f32 axis_extent =
            std::abs(be.move_dir_goldsrc.x) * size.x +
            std::abs(be.move_dir_goldsrc.y) * size.y +
            std::abs(be.move_dir_goldsrc.z) * size.z;
        be.travel_distance = ((bflags & 1) != 0) ? 0.0f : std::max(1.0f, axis_extent - lip); // DONTMOVE
        be.speed = std::max(10.0f, get_kv_float(ent.kv, "speed", 40.0f));
        const f32 raw_wait = get_kv_float(ent.kv, "wait", 2.0f);
        be.stay_pushed = (raw_wait < 0.0f);
        be.wait_seconds = (raw_wait < 0.0f) ? -1.0f : std::max(0.1f, raw_wait);
        be.toggle_door = (bflags & 32) != 0; // TOGGLE
        if (be.toggle_door) {
            be.wait_seconds = -1.0f;
        }
        be.health = get_kv_float(ent.kv, "health", 0.0f);
        be.solid = true;
        be.touch_activatable = (bflags & 256) != 0; // TOUCH_ONLY
        const int snd_idx = static_cast<int>(get_kv_float(ent.kv, "sounds", 0.0f));
        switch (snd_idx) {
            case 1:  be.sound_open = "buttons/button1.wav"; break;
            case 2:  be.sound_open = "buttons/button2.wav"; break;
            case 3:  be.sound_open = "buttons/button3.wav"; break;
            case 4:  be.sound_open = "buttons/button4.wav"; break;
            case 5:  be.sound_open = "buttons/button5.wav"; break;
            case 6:  be.sound_open = "buttons/button6.wav"; break;
            case 7:  be.sound_open = "buttons/button7.wav"; break;
            case 8:  be.sound_open = "buttons/button8.wav"; break;
            case 9:  be.sound_open = "buttons/button9.wav"; break;
            case 10: be.sound_open = "buttons/button10.wav"; break;
            case 11: be.sound_open = "buttons/button11.wav"; break;
            default: be.sound_open = "buttons/blip1.wav"; break;
        }
        be.sound_close = be.sound_open;
        const int locked_snd = static_cast<int>(get_kv_float(ent.kv, "locked_sound", 0.0f));
        if (locked_snd == 2) be.sound_locked = "buttons/button2.wav";
        else if (locked_snd == 8) be.sound_locked = "buttons/button8.wav";
        else if (locked_snd == 10) be.sound_locked = "buttons/button10.wav";
        else if (locked_snd == 11) be.sound_locked = "buttons/button11.wav";
        else if (locked_snd == 12) be.sound_locked = "buttons/latchlocked1.wav";
        else if (!be.master.empty()) be.sound_locked = "buttons/button2.wav"; // Retinal eye scanner deny buzz
        entities_.push_back(std::move(be));
    } else if (cls == "button_target") {
        be.kind = BrushEntityKind::ButtonTarget;
        be.solid = true;
        be.touch_activatable = false;
        be.use_activatable = (be.spawnflags & 1) != 0; // SF_BTARGET_USE
        const bool start_on = (be.spawnflags & 2) != 0; // SF_BTARGET_ON
        be.state = start_on ? MoverState::Open : MoverState::Closed;
        be.tex_frame = start_on ? 1u : 0u;
        if (start_on) {
            submodel_tex_frame_events_.push_back({be.submodel_index, 1u});
        }
        be.sound_open = "buttons/blip1.wav";
        entities_.push_back(std::move(be));
    } else if (cls == "func_plat" || cls == "func_platrot") {
        be.kind = BrushEntityKind::Platform;
        // `CFuncPlat::Setup` (plats.cpp): the second stop lies `height` below the first one. A negative height puts it above.
        const f32 height = get_kv_float(ent.kv, "height", 0.0f);
        be.move_dir_goldsrc = {0.0f, 0.0f, height < 0.0f ? -1.0f : 1.0f};
        be.travel_distance = (std::abs(height) > 1.0f) ? std::abs(height) : std::max(16.0f, size.z - 8.0f);
        be.reverses_when_blocked = true; // `CFuncPlat::Blocked`: a scratch, and back where it came from
        be.hurt_damage = 1.0f;
        be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 150.0f));
        be.wait_seconds = get_kv_float(ent.kv, "wait", 3.0f);
        const int pflags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
        if ((pflags & 1) != 0) {
            be.toggle_door = true;
            be.wait_seconds = -1.0f;
        }
        if (cls == "func_platrot") {
            be.plat_rotation_deg = get_kv_float(ent.kv, "rotation", 0.0f);
            be.rot_axis = rot_axis_from_spawnflags(pflags);
        }
        be.solid = true;
        be.plat_starts_bottom = true;
        // HL1 CFuncPlat::Spawn (plats.cpp): named platforms start at TOP waiting to be called down;
        // unnamed platforms start at BOTTOM (-travel_distance) with an automatic touch trigger.
        if (!be.targetname.empty()) {
            be.state = MoverState::Open;
            be.progress = 1.0f;
            be.plat_waiting_at_top = !be.toggle_door;
            be.touch_activatable = false;
        } else {
            be.touch_activatable = true;
        }
        emit_dirty_slice(be);
        be.sound_open = "plats/platmove1.wav";
        be.sound_close = "plats/platmove1.wav";
        entities_.push_back(std::move(be));
    } else if (cls == "func_pushable") {
        be.kind = BrushEntityKind::Pushable;
        be.solid = true;
        be.touch_activatable = false;
        be.health = std::max(1.0f, get_kv_float(ent.kv, "health", 25.0f));
        be.speed = 400.0f - std::clamp(get_kv_float(ent.kv, "friction", 0.0f), 0.0f, 399.0f); // The heavier, the slower it can be pushed
        be.spawn_object = static_cast<i32>(get_kv_float(ent.kv, "spawnobject", 0.0f));
        const int pmat = std::clamp(static_cast<int>(get_kv_float(ent.kv, "material", 1.0f)), 0, 8);
        be.break_material = static_cast<u8>(pmat);
        be.is_glass = (pmat == 0 || pmat == 7);
        // In Half-Life, every unit of a crate that is under water lifts it by `buoyancy` * area * 0.0005.
        // It floats where that carries the normal gravity of 800. The original counts a crate one unit wider on each
        // side, and two units deeper. That decides whether small barrels float (c1a4g).
        const f32 lift = get_kv_float(ent.kv, "buoyancy", 0.0f) * 0.0005f *
                         (be.base_maxs_goldsrc.x - be.base_mins_goldsrc.x + 2.0f) *
                         (be.base_maxs_goldsrc.y - be.base_mins_goldsrc.y + 2.0f);
        if (lift > 0.0f) be.float_depth = 800.0f / lift - 2.0f;
        entities_.push_back(std::move(be));
    } else if (cls == "func_wall" || (cls == "func_illusionary" && !be.targetname.empty())) {
        be.kind = BrushEntityKind::StaticSolid;
        be.solid = (cls == "func_wall");
        be.touch_activatable = false;
        be.start_invisible = sm.start_invisible;
        if (be.start_invisible) {
            emit_collapsed_slice(be);
        }
        entities_.push_back(std::move(be));
    } else if (cls == "func_wall_toggle") {
        be.kind = BrushEntityKind::WallToggle;
        be.solid = (be.spawnflags & 1) == 0; // SF_WALL_START_OFF
        be.touch_activatable = false;
        if (!be.solid) {
            emit_collapsed_slice(be);
        }
        entities_.push_back(std::move(be));
    } else if (cls == "func_conveyor") {
        be.kind = BrushEntityKind::Conveyor;
        be.move_dir_goldsrc = parse_movedir_from_kv(ent.kv);
        be.speed = get_kv_float(ent.kv, "speed", 100.0f);
        be.solid = (be.spawnflags & 2) == 0; // SF_CONVEYOR_NOTSOLID
        be.touch_activatable = false;
        entities_.push_back(std::move(be));
    } else if (cls == "func_trackchange" || cls == "func_trackautochange") {
        be.kind = BrushEntityKind::TrackChange;
        be.is_track_autochange = (cls == "func_trackautochange");
        const f32 raw_h = get_kv_float(ent.kv, "height", size.z);
        be.move_dir_goldsrc = {0.0f, 0.0f, (raw_h < 0.0f) ? -1.0f : 1.0f};
        be.travel_distance = ((be.spawnflags & 16) != 0) ? 0.0f : std::max(1.0f, std::abs(raw_h)); // SF_TRACK_DONT_MOVE
        be.plat_rotation_deg = ((be.spawnflags & 16) != 0) ? 0.0f : get_kv_float(ent.kv, "rotation", 0.0f);
        be.rot_axis = rot_axis_from_spawnflags(be.spawnflags);
        be.speed = std::max(1.0f, get_kv_float(ent.kv, "speed", 64.0f));
        be.track_train_name = to_lower(get_kv_str(ent.kv, "train"));
        be.top_track = to_lower(get_kv_str(ent.kv, "toptrack"));
        be.bottom_track = to_lower(get_kv_str(ent.kv, "bottomtrack"));
        be.solid = true;
        be.toggle_door = true;
        be.wait_seconds = -1.0f;
        be.plat_starts_bottom = true;
        be.touch_activatable = false;
        be.sound_open = "plats/platmove1.wav";
        be.sound_close = "plats/platmove1.wav";
        if ((be.spawnflags & 8) != 0) { // START_BOTTOM
            be.progress = 0.0f;
            be.state = MoverState::Closed;
        } else {
            be.progress = 1.0f;
            be.state = MoverState::Open;
        }
        emit_dirty_slice(be);
        entities_.push_back(std::move(be));
    } else if (cls == "trigger_push") {
        be.kind = BrushEntityKind::TriggerPush;
        be.solid = false;
        be.move_dir_goldsrc = parse_movedir_from_kv(ent.kv);
        be.speed = get_kv_float(ent.kv, "speed", 100.0f);
        be.active = (be.spawnflags & 2) == 0; // START_OFF
        entities_.push_back(std::move(be));
    } else if (cls == "trigger_gravity") {
        be.kind = BrushEntityKind::TriggerGravity;
        be.solid = false;
        be.gravity_scale = get_kv_float(ent.kv, "gravity", 1.0f);
        entities_.push_back(std::move(be));
    } else if (cls == "func_friction") {
        be.kind = BrushEntityKind::TriggerFriction;
        be.solid = false;
        be.touch_activatable = false;
        // HL1 CFrictionModifier::KeyValue (triggers.cpp:43-95): modifier percentage scales friction to modifier/100.
        be.friction_scale = std::clamp(get_kv_float(ent.kv, "modifier", 100.0f) / 100.0f, 0.0f, 4.0f);
        entities_.push_back(std::move(be));
    } else if (cls == "func_rotating") {
        be.kind = BrushEntityKind::Rotating;
        be.speed = get_kv_float(ent.kv, "speed", 40.0f);
        be.hurt_damage = get_kv_float(ent.kv, "dmg", 0.0f);
        be.travel_distance = 360.0f;
        be.active = (be.spawnflags & 1) != 0;
        be.solid = (be.spawnflags & 64) == 0;
        if ((be.spawnflags & 4) != 0) be.rot_axis = {1.0f, 0.0f, 0.0f};
        else if ((be.spawnflags & 8) != 0) be.rot_axis = {0.0f, 1.0f, 0.0f};
        else be.rot_axis = {0.0f, 0.0f, 1.0f};
        be.touch_activatable = false;
        entities_.push_back(std::move(be));
    } else if (cls == "func_pendulum") {
        be.kind = BrushEntityKind::Pendulum;
        be.speed = get_kv_float(ent.kv, "speed", 50.0f);
        be.travel_distance = get_kv_float(ent.kv, "distance", 45.0f);
        be.active = (be.spawnflags & 1) != 0;
        be.solid = (be.spawnflags & 8) == 0;
        be.rot_axis = rot_axis_from_spawnflags(be.spawnflags);
        be.touch_activatable = false;
        entities_.push_back(std::move(be));
    } else if (cls == "func_traincontrols" || cls == "func_vehiclecontrols" || cls == "func_tankcontrols") {
        be.kind = (cls == "func_traincontrols")
            ? BrushEntityKind::TrainControls
            : (cls == "func_vehiclecontrols" ? BrushEntityKind::VehicleControls : BrushEntityKind::TankControls);
        be.solid = false;
        be.touch_activatable = false;
        entities_.push_back(std::move(be));
    } else if (cls == "func_vehicle") {
        be.kind = BrushEntityKind::Vehicle;
        be.solid = (be.spawnflags & 8) == 0;
        be.touch_activatable = false;
        be.yaw_follow = true;
        be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 260.0f));
        be.height_offset = get_kv_float(ent.kv, "height", 0.0f);
        be.vehicle_length = std::max(32.0f, get_kv_float(ent.kv, "length", std::max(size.x, size.y)));
        be.vehicle_width  = std::max(24.0f, get_kv_float(ent.kv, "width", std::min(size.x, size.y)));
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
        Vec3 ang_vec{};
        if (parse_vec3(get_kv_str(ent.kv, "angles"), ang_vec)) {
            be.base_yaw_radians = ang_vec.y * (math::kPi / 180.0f);
            be.cur_yaw_radians = be.base_yaw_radians;
        } else if (ent.kv.find("angle") != ent.kv.end()) {
            be.base_yaw_radians = get_kv_float(ent.kv, "angle", 0.0f) * (math::kPi / 180.0f);
            be.cur_yaw_radians = be.base_yaw_radians;
        }
        const i32 first_idx = lookup_path_node(be.target);
        if (first_idx >= 0) {
            const PathNode& first_node = path_nodes_[static_cast<std::size_t>(first_idx)];
            be.cur_node = first_idx;
            be.offset_g = {
                first_node.origin.x - be.ref_point.x,
                first_node.origin.y - be.ref_point.y,
                (first_node.origin.z + be.height_offset) - be.ref_point.z
            };
            const i32 second_idx = lookup_path_node(first_node.target);
            be.next_node = second_idx;
            if (second_idx >= 0) {
                const PathNode& second = path_nodes_[static_cast<std::size_t>(second_idx)];
                const f32 dx = second.origin.x - first_node.origin.x;
                const f32 dy = second.origin.y - first_node.origin.y;
                if (dx * dx + dy * dy > 1e-3f) {
                    be.cur_yaw_radians = std::atan2(dy, dx) + math::kPi;
                    if (be.cur_yaw_radians > math::kPi) be.cur_yaw_radians -= 2.0f * math::kPi;
                }
            }
            emit_dirty_slice(be);
        }
        entities_.push_back(std::move(be));
    } else if (cls == "func_tank" || cls == "func_tankmortar" || cls == "func_tanklaser" ||
               cls == "func_tankrocket" || cls == "func_mortar_field") {
        be.kind = BrushEntityKind::Tank;
        be.solid = (cls != "func_mortar_field");
        be.tank_is_laser = (cls == "func_tanklaser");
        be.touch_activatable = false;
        if (cls == "func_tankmortar") be.tank_kind = TankWeaponKind::Mortar;
        else if (cls == "func_tanklaser") be.tank_kind = TankWeaponKind::Laser;
        else if (cls == "func_tankrocket") be.tank_kind = TankWeaponKind::Rocket;
        else if (cls == "func_mortar_field") be.tank_kind = TankWeaponKind::MortarField;
        else be.tank_kind = TankWeaponKind::Bullet;

        const bool has_origin_brush =
            (std::abs(sm.base_origin_goldsrc.x) > 1e-4f ||
             std::abs(sm.base_origin_goldsrc.y) > 1e-4f ||
             std::abs(sm.base_origin_goldsrc.z) > 1e-4f);
        if (!has_origin_brush) {
            be.pivot_goldsrc = {
                (world_mins.x + world_maxs.x) * 0.5f,
                (world_mins.y + world_maxs.y) * 0.5f,
                (world_mins.z + world_maxs.z) * 0.5f
            };
        }
        Vec3 ang_vec{};
        if (parse_vec3(get_kv_str(ent.kv, "angles"), ang_vec)) {
            be.base_yaw_radians = ang_vec.y * (math::kPi / 180.0f);
        } else {
            be.base_yaw_radians = get_kv_float(ent.kv, "angle", 0.0f) * (math::kPi / 180.0f);
        }
        // HL1 func_tank.cpp:25-32: bit 16 = SF_TANK_LINEOFSIGHT (AI LOS check), bit 32 = SF_TANK_CANCONTROL,
        // bit 0x8000 = SF_TANK_SOUNDON (internal sound state). Only CANCONTROL marks direct player controllability.
        be.tank_controllable = (cls != "func_mortar_field") &&
            ((be.spawnflags & 32) != 0 || get_kv_float(ent.kv, "controllable", 0.0f) > 0.5f);
        be.active = (cls == "func_mortar_field") || ((be.spawnflags & 1) != 0); // SF_TANK_ACTIVE
        be.tank_yaw_rate_deg = std::max(10.0f, get_kv_float(ent.kv, "yawrate", 150.0f));
        be.tank_yaw_range_deg = std::clamp(get_kv_float(ent.kv, "yawrange", 180.0f), 0.0f, 360.0f);
        be.tank_pitch_rate_deg = std::max(10.0f, get_kv_float(ent.kv, "pitchrate", 120.0f));
        be.tank_pitch_range_deg = std::clamp(get_kv_float(ent.kv, "pitchrange", 45.0f), 0.0f, 89.0f);
        be.tank_barrel_local_g = {
            get_kv_float(ent.kv, "barrel", std::max(16.0f, size.x * 0.5f + 6.0f)),
            get_kv_float(ent.kv, "barrely", 0.0f),
            get_kv_float(ent.kv, "barrelz", 0.0f)
        };
        const bool is_heavy = (be.tank_kind == TankWeaponKind::Mortar || be.tank_kind == TankWeaponKind::Rocket);
        be.tank_fire_rate = std::max(0.25f, get_kv_float(ent.kv, "firerate", is_heavy ? 1.0f : 7.0f));
        be.tank_damage = std::max(1.0f, get_kv_float(
            ent.kv, "bullet_damage",
            get_kv_float(ent.kv, "imagnitude", get_kv_float(ent.kv, "iMagnitude", is_heavy ? 85.0f : 14.0f))
        ));
        const int spread_mode = static_cast<int>(get_kv_float(ent.kv, "firespread", 1.0f));
        static constexpr f32 kTankSpreads[5] = {0.0f, 0.015f, 0.030f, 0.055f, 0.085f};
        be.tank_spread = kTankSpreads[std::clamp(spread_mode, 0, 4)];
        be.tank_min_range = std::max(0.0f, get_kv_float(ent.kv, "minrange", get_kv_float(ent.kv, "minRange", 0.0f)));
        be.tank_max_range = std::max(128.0f, get_kv_float(ent.kv, "maxrange", get_kv_float(ent.kv, "maxRange", 2048.0f)));
        entities_.push_back(std::move(be));
    } else if (cls == "func_train" || cls == "func_tracktrain" || cls == "func_guntarget") {
        const bool is_track = (cls == "func_tracktrain");
        be.kind = is_track ? BrushEntityKind::TrackTrain : BrushEntityKind::Train;
        const f32 raw_spd = get_kv_float(ent.kv, "speed", is_track ? 64.0f : 100.0f);
        const f32 max_spd = get_kv_float(ent.kv, "maxspeed", 0.0f);
        if (is_track && raw_spd <= 0.0f) {
            be.speed = (max_spd > 0.0f) ? max_spd : 100.0f;
            be.start_speed = std::max(0.0f, get_kv_float(ent.kv, "startspeed", 0.0f));
        } else {
            be.speed = std::max(1.0f, std::max(raw_spd, max_spd));
            be.start_speed = std::max(0.0f, get_kv_float(ent.kv, "startspeed", 0.0f));
        }
        be.train_damage = std::max(0.0f, get_kv_float(ent.kv, "dmg", 0.0f));
        be.height_offset = is_track ? get_kv_float(ent.kv, "height", 0.0f) : 0.0f;
        be.wheels = is_track ? std::max(8.0f, get_kv_float(ent.kv, "wheels", 50.0f)) : 50.0f;
        const int flags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
        be.solid = !(is_track && (flags & 8) != 0); // SF_TRACKTRAIN_PASSABLE
        be.touch_activatable = false;
        const int orient_type = static_cast<int>(get_kv_float(
            ent.kv, "orientationtype",
            get_kv_float(ent.kv, "orientation_type", 1.0f)
        ));
        be.yaw_follow = is_track && (orient_type != 0);
        if (cls == "func_train") { // It keeps the direction that the map gives it, like the door of the tram on c0a0e
            Vec3 angles{0.0f, get_kv_float(ent.kv, "angle", 0.0f), 0.0f};
            (void)parse_vec3(get_kv_str(ent.kv, "angles"), angles);
            be.cur_yaw_radians = angles.y * math::kPi / 180.0f;
        }
        const bool has_origin_brush =
            (std::abs(sm.base_origin_goldsrc.x) > 1e-4f ||
             std::abs(sm.base_origin_goldsrc.y) > 1e-4f ||
             std::abs(sm.base_origin_goldsrc.z) > 1e-4f);
        // Without an origin brush, a func_train is held at its middle, but a func_tracktrain at the origin of the map
        be.ref_point = (has_origin_brush || is_track)
            ? sm.base_origin_goldsrc
            : Vec3{
                  (world_mins.x + world_maxs.x) * 0.5f,
                  (world_mins.y + world_maxs.y) * 0.5f,
                  (world_mins.z + world_maxs.z) * 0.5f
              };
        const i32 first_idx = lookup_path_node(be.target);
        if (first_idx >= 0) {
            const PathNode& first_node = path_nodes_[static_cast<std::size_t>(first_idx)];
            be.cur_node = first_idx;
            be.offset_g = {
                first_node.origin.x - be.ref_point.x,
                first_node.origin.y - be.ref_point.y,
                (first_node.origin.z + be.height_offset) - be.ref_point.z
            };
            be.next_node = lookup_path_node(first_node.target);
            if (be.yaw_follow) be.cur_yaw_radians = yaw_on_track(first_idx, be.next_node, be.cur_yaw_radians);
            if (std::abs(be.offset_g.x) > 1e-4f ||
                std::abs(be.offset_g.y) > 1e-4f ||
                std::abs(be.offset_g.z) > 1e-4f ||
                std::abs(be.cur_yaw_radians) > 1e-4f) {
                emit_dirty_slice(be);
            }
        }
        if (is_track) {
            if (be.start_speed > 0.0f) {
                be.cur_speed = be.start_speed;
                be.moving = true;
            }
        } else {
            if (cls == "func_guntarget") {
                be.gun_target = true;
                be.gun_target_health = std::max(1.0f, get_kv_float(ent.kv, "health", 1.0f));
                be.health = be.gun_target_health;
                be.shot_target = to_lower(get_kv_str(ent.kv, "message"));
            }
            // func_train starts automatically when unnamed, a gun target when its flag says so
            if (be.gun_target ? (flags & 1) != 0 : be.targetname.empty()) {
                be.cur_speed = be.speed;
                be.moving = true;
            }
        }
        entities_.push_back(std::move(be));
    } else if (cls == "trigger_once" || cls == "trigger_multiple") {
        be.kind = (cls == "trigger_once") ? BrushEntityKind::TriggerOnce : BrushEntityKind::TriggerMultiple;
        be.solid = false;
        // HL1 CTriggerMultiple::Spawn (triggers.cpp:1135): default wait = 0.2s; wait <= 0 disables repeat firing.
        be.wait_seconds = get_kv_float(ent.kv, "wait", 0.2f);
        entities_.push_back(std::move(be));
    } else if (cls == "trigger_autosave" || cls == "trigger_cdaudio" || cls == "trigger_endsection") {
        const bool use_only = cls == "trigger_endsection" && (be.spawnflags & 1) != 0;
        be.kind = BrushEntityKind::TriggerOnce;
        be.solid = false;
        be.wait_seconds = -1.0f;
        be.active = !use_only;
        be.spawnflags = use_only ? 2 : 0; // 2 = the player's touch does nothing
        (void)load_story_entity(ent);
        be.story_index = static_cast<i32>(story_entities_.size()) - 1;
        entities_.push_back(std::move(be));
    } else if (cls == "trigger_teleport") {
        be.kind = BrushEntityKind::TriggerTeleport;
        be.solid = false;
        be.wait_seconds = 0.15f;
        entities_.push_back(std::move(be));
    } else if (cls == "func_breakable") {
        be.kind = BrushEntityKind::Breakable;
        be.solid = true;
        be.touch_activatable = false;
        be.health = std::max(1.0f, get_kv_float(ent.kv, "health", 25.0f));
        be.explode_magnitude = std::max(0.0f, get_kv_float(ent.kv, "explodemagnitude", 0.0f));
        be.spawn_object = static_cast<i32>(get_kv_float(ent.kv, "spawnobject", 0.0f));
        const int mat = std::clamp(static_cast<int>(get_kv_float(ent.kv, "material", 1.0f)), 0, 8);
        be.break_material = static_cast<u8>(mat);
        be.is_glass = (mat == 0 || mat == 7);
        be.unbreakable = (mat == 7); // GoldSrc matUnbreakableGlass (DAMAGE_NO)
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
        be.hurt_damage = get_kv_float(ent.kv, "dmg", 15.0f);
        be.active = (be.spawnflags & 2) == 0; // SF_TRIGGER_HURT_START_OFF
        entities_.push_back(std::move(be));
    } else if (cls == "trigger_changelevel") {
        be.kind = BrushEntityKind::TriggerChangeLevel;
        be.solid = false;
        be.target = get_kv_str(ent.kv, "map");
        be.landmark_name = to_lower(get_kv_str(ent.kv, "landmark"));
        be.changetarget = to_lower(get_kv_str(ent.kv, "changetarget"));
        be.changelevel_use_only = (be.spawnflags & 2) != 0;
        entities_.push_back(std::move(be));
    }
}

} // namespace gsr::world
