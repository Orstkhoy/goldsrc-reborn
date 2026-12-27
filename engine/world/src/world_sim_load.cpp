#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace gsr::world {

using namespace sim_detail;


void WorldSimulation::clear() {
    dismount_vehicle_and_turret();
    entities_.clear();
    initial_entities_.clear();
    initial_path_nodes_.clear();
    turret_fire_events_.clear();
    toggle_sprites_.clear();
    switchable_lights_.clear();
    env_sound_zones_.clear();
    active_room_type_ = 0u;
    has_active_room_type_ = false;
    map_fog_ = MapFogState{};
    initial_map_fog_ = MapFogState{};
    pickups_.clear();
    npcs_.clear();
    teleport_dests_.clear();
    trigger_relays_.clear();
    auto_triggers_.clear();
    multi_managers_.clear();
    pending_fires_.clear();
    env_renders_.clear();
    env_globals_.clear();
    trigger_counters_.clear();
    game_counter_sets_.clear();
    env_fx_.clear();
    weapon_strip_targets_.clear();
    player_equips_.clear();
    multisources_.clear();
    scripted_sentences_.clear();
    scripted_sequences_.clear();
    path_nodes_.clear();
    path_by_name_.clear();
    named_origins_.clear();
    water_volumes_.clear();
    ladder_volumes_.clear();
    ambients_.clear();
    dirty_slices_.clear();
    submodel_tex_frame_events_.clear();
    sprite_toggle_events_.clear();
    sound_events_.clear();
    sentence_events_.clear();
    teleport_events_.clear();
    story_entities_.clear();
    story_events_.clear();
    pickup_events_.clear();
    damage_events_.clear();
    push_events_.clear();
    fx_events_.clear();
    landmarks_.clear();
    global_states_.clear();
    pending_changelevel_ = ChangeLevelRequest{};
    last_player_origin_goldsrc_ = {};
    changelevel_cooldown_ = 0.0f;
    has_last_player_origin_ = false;
    player_gravity_scale_ = 1.0f;
    player_friction_scale_ = 1.0f;
    weapon_strip_pending_ = false;
    prev_use_pressed_ = false;
    has_nearby_usable_ = false;
    player_has_suit_ = false;
    is_deathmatch_ = false;
}

void WorldSimulation::load_from_world(
    const formats::BspWorldMesh& mesh,
    bool is_deathmatch,
    bool allow_monsters,
    bool defer_auto_triggers
) {
    clear();
    is_deathmatch_ = is_deathmatch;

    // Map model index -> submodel span for O(1) lookup
    std::unordered_map<u32, const formats::BspSubmodelSpan*> submodel_map;
    for (const auto& sm : mesh.submodels) {
        submodel_map[sm.model_index] = &sm;
    }

    // First pass: collect path_corner, path_track, landmarks & named origins before the brush pass
    for (const auto& ent : mesh.entities) {
        {
            const std::string tn = to_lower(get_kv_str(ent.kv, "targetname"));
            Vec3 org{};
            if (!tn.empty() && parse_vec3(get_kv_str(ent.kv, "origin"), org)) {
                named_origins_[tn] = org;
            }
        }
        if (ent.classname == "info_landmark") {
            const std::string lm_name = to_lower(get_kv_str(ent.kv, "targetname"));
            Vec3 lm_org{};
            if (!lm_name.empty() && parse_vec3(get_kv_str(ent.kv, "origin"), lm_org)) {
                landmarks_[lm_name] = lm_org;
            }
            continue;
        }
        if (ent.classname == "path_corner" || ent.classname == "path_track") {
            PathNode pn{};
            pn.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            if (pn.targetname.empty()) continue;
            if (!parse_vec3(get_kv_str(ent.kv, "origin"), pn.origin)) continue;
            pn.target = to_lower(get_kv_str(ent.kv, "target"));
            pn.altpath = to_lower(get_kv_str(ent.kv, "altpath"));
            pn.netname = to_lower(get_kv_str(ent.kv, "netname")); // HL1 path_track "Fire on Pass"
            pn.message = to_lower(get_kv_str(ent.kv, "message")); // HL1 path_track "Fire on Dead End"
            pn.speed = get_kv_float(ent.kv, "speed", 0.0f);
            pn.wait = get_kv_float(ent.kv, "wait", 0.0f);
            pn.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            pn.is_path_track = (ent.classname == "path_track");
            const i32 idx = static_cast<i32>(path_nodes_.size());
            path_by_name_[pn.targetname] = idx;
            path_nodes_.push_back(std::move(pn));
        }
    }

    i32 next_id = 1;
    std::vector<std::string> startup_sentence_targets;

    auto is_standard_mm_key = [](std::string_view k) -> bool {
        return k == "classname" || k == "targetname" || k == "origin" ||
               k == "angles" || k == "angle" || k == "spawnflags" ||
               k == "style" || k == "zhlt_lightflags" || k == "wait" ||
               k == "delay" || k == "killtarget" || k == "master";
    };

    std::unordered_set<std::string> teleport_targets;
    for (const auto& ent : mesh.entities) {
        if (ent.classname == "trigger_teleport") teleport_targets.insert(to_lower(get_kv_str(ent.kv, "target")));
    }
    teleport_targets.erase("");

    for (const auto& ent : mesh.entities) {
        const std::string& cls = ent.classname;
        // GoldSrc SF_NOTDEATHMATCH (2048): skip single-player-only entities in Deathmatch maps
        const int ent_spawnflags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
        if (is_deathmatch && (ent_spawnflags & 2048) != 0) {
            continue;
        }

        // 0. Logic / trigger point entities (trigger_auto, trigger_relay, multi_manager, env_global, counters)
        if (cls == "trigger_auto") {
            AutoTrigger at{};
            at.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            at.target = to_lower(get_kv_str(ent.kv, "target"));
            at.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
            at.globalstate = to_lower(get_kv_str(ent.kv, "globalstate"));
            at.delay = std::max(0.0f, get_kv_float(ent.kv, "delay", 0.0f));
            const int raw_ts = static_cast<int>(get_kv_float(ent.kv, "triggerstate", 1.0f));
            at.trigger_state = (raw_ts == 0) ? 0 : ((raw_ts == 2) ? 2 : 1);
            at.remove_on_fire = (ent_spawnflags & 1) != 0; // SF_AUTO_FIREONCE
            if (!at.target.empty() || !at.killtarget.empty()) {
                auto_triggers_.push_back(std::move(at));
            }
            continue;
        }
        if (cls == "env_global") {
            EnvGlobal eg{};
            eg.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            eg.globalstate = to_lower(get_kv_str(ent.kv, "globalstate"));
            eg.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
            eg.initialstate = static_cast<i32>(get_kv_float(ent.kv, "initialstate", 0.0f));
            eg.triggermode = static_cast<i32>(get_kv_float(ent.kv, "triggermode", 0.0f));
            eg.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            if ((eg.spawnflags & 1) != 0 && !eg.globalstate.empty()) {
                global_states_[eg.globalstate] = eg.initialstate;
            }
            if (!eg.globalstate.empty()) {
                env_globals_.push_back(std::move(eg));
            }
            continue;
        }
        if (cls == "trigger_counter" || cls == "game_counter") {
            TriggerCounter tc{};
            tc.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            tc.target = to_lower(get_kv_str(ent.kv, "target"));
            tc.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
            const f32 raw_count = (cls == "game_counter")
                ? get_kv_float(ent.kv, "frags", get_kv_float(ent.kv, "count", 2.0f))
                : get_kv_float(ent.kv, "count", 2.0f);
            tc.count = std::max(1, static_cast<i32>(raw_count));
            tc.delay = std::max(0.0f, get_kv_float(ent.kv, "delay", 0.0f));
            const int flags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            tc.repeatable = (cls == "game_counter") ? ((flags & 1) == 0) : false;
            if (!tc.targetname.empty()) {
                trigger_counters_.push_back(std::move(tc));
            }
            continue;
        }
        if (cls == "game_counter_set") {
            GameCounterSet gcs{};
            gcs.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            gcs.target = to_lower(get_kv_str(ent.kv, "target"));
            gcs.value = static_cast<i32>(get_kv_float(ent.kv, "frags", get_kv_float(ent.kv, "count", 0.0f)));
            const int flags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            gcs.remove_on_fire = (flags & 1) != 0;
            if (!gcs.targetname.empty() && !gcs.target.empty()) {
                game_counter_sets_.push_back(std::move(gcs));
            }
            continue;
        }
        if (cls == "env_sound") {
            EnvSoundZone es{};
            parse_vec3(get_kv_str(ent.kv, "origin"), es.origin_goldsrc);
            es.radius = std::clamp(get_kv_float(ent.kv, "radius", 128.0f), 16.0f, 8192.0f);
            const int rt = std::clamp(static_cast<int>(get_kv_float(ent.kv, "roomtype", 0.0f)), 0, 28);
            es.room_type = static_cast<u8>(rt);
            env_sound_zones_.push_back(es);
            continue;
        }
        if (cls == "player_weaponstrip") {
            const std::string tn = to_lower(get_kv_str(ent.kv, "targetname"));
            if (!tn.empty()) {
                weapon_strip_targets_.push_back(tn);
            }
            continue;
        }
        if (cls == "game_player_equip") {
            GamePlayerEquip gpe{};
            gpe.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            gpe.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            for (const auto& [k, v] : ent.kv) {
                const std::string kl = to_lower(k);
                PickupEvent pe{};
                if (try_map_pickup_classname(kl, pe)) {
                    int qty = 1;
                    try { qty = std::max(1, std::stoi(v)); } catch (...) { qty = 1; }
                    for (int q = 0; q < std::min(qty, 8); ++q) {
                        gpe.items.push_back(pe);
                    }
                }
            }
            if (!gpe.items.empty()) {
                if (gpe.targetname.empty() && (gpe.spawnflags & 1) == 0) {
                    for (const auto& pe : gpe.items) {
                        pickup_events_.push_back(pe);
                    }
                } else if (!gpe.targetname.empty()) {
                    player_equips_.push_back(std::move(gpe));
                }
            }
            continue;
        }
        if (!get_kv_str(ent.kv, "model").starts_with('*') && load_story_entity(ent)) continue;
        if (cls == "env_shooter" || cls == "gibshooter") {
            load_gib_shooter(ent);
            continue;
        }
        if (cls == "env_explosion" || cls == "env_shake" || cls == "env_fade" ||
            cls == "env_beam" || cls == "env_laser" || cls == "env_spark") {
            EnvFxEntity fx{};
            fx.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            parse_vec3(get_kv_str(ent.kv, "origin"), fx.origin_goldsrc);
            fx.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            parse_rendercolor(ent.kv, fx.color_r, fx.color_g, fx.color_b);
            fx.color_a = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "renderamt", 255.0f)), 0, 255));
            if (cls == "env_explosion") {
                fx.kind = WorldFxKind::Explosion;
                fx.magnitude = std::max(1.0f, get_kv_float(ent.kv, "iMagnitude", get_kv_float(ent.kv, "imagnitude", 100.0f)));
                fx.radius = fx.magnitude * 2.5f;
                fx.duration = 0.5f;
            } else if (cls == "env_shake") {
                fx.kind = WorldFxKind::Shake;
                fx.magnitude = std::max(0.5f, get_kv_float(ent.kv, "amplitude", 4.0f));
                fx.radius = std::max(1.0f, get_kv_float(ent.kv, "radius", 500.0f));
                fx.duration = std::max(0.1f, get_kv_float(ent.kv, "duration", 1.0f));
                fx.frequency = std::max(0.1f, get_kv_float(ent.kv, "frequency", 2.5f));
            } else if (cls == "env_fade") {
                fx.kind = WorldFxKind::Fade;
                fx.duration = std::max(0.1f, get_kv_float(ent.kv, "duration", 2.0f));
                fx.frequency = std::max(0.0f, get_kv_float(ent.kv, "holdtime", 0.0f));
            } else if (cls == "env_beam" || cls == "env_laser") {
                fx.kind = WorldFxKind::Beam;
                fx.target = to_lower(get_kv_str(ent.kv, "LaserTarget"));
                if (fx.target.empty()) fx.target = to_lower(get_kv_str(ent.kv, "lasertarget"));
                if (fx.target.empty()) fx.target = to_lower(get_kv_str(ent.kv, "LightningEnd"));
                if (fx.target.empty()) fx.target = to_lower(get_kv_str(ent.kv, "lightningend"));
                if (fx.target.empty()) fx.target = to_lower(get_kv_str(ent.kv, "target"));
                // HL1 effects.cpp: env_laser defaults to persistent (life=0); life=0 stays active until toggled off.
                fx.duration = std::max(0.0f, get_kv_float(ent.kv, "life", (cls == "env_laser") ? 0.0f : 1.0f));
                fx.magnitude = std::max(0.0f, get_kv_float(ent.kv, "damage", 0.0f));
                fx.active = (fx.spawnflags & 1) != 0;
                fx.active_timer = (fx.active && fx.duration > 0.0f) ? fx.duration : 0.0f;
            } else {
                fx.kind = WorldFxKind::Spark;
                fx.duration = get_kv_float(ent.kv, "MaxDelay", get_kv_float(ent.kv, "maxdelay", 0.5f));
                fx.magnitude = 1.0f;
            }
            env_fx_.push_back(std::move(fx));
            continue;
        }
        if (cls == "trigger_relay") {
            TriggerRelay tr{};
            tr.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            tr.target = to_lower(get_kv_str(ent.kv, "target"));
            tr.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
            tr.delay = std::max(0.0f, get_kv_float(ent.kv, "delay", 0.0f));
            tr.trigger_state = std::clamp(static_cast<int>(get_kv_float(ent.kv, "triggerstate", 2.0f)), 0, 2);
            const int flags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            tr.remove_on_fire = (flags & 1) != 0;
            if (!tr.targetname.empty() && (!tr.target.empty() || !tr.killtarget.empty())) {
                trigger_relays_.push_back(std::move(tr));
            }
            continue;
        }
        if (cls == "multi_manager") {
            MultiManager mm{};
            mm.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            mm.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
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

        if (cls == "light" || cls == "light_spot" || cls == "light_environment") {
            const int style_i = std::clamp(static_cast<int>(get_kv_float(ent.kv, "style", 0.0f)), 0, 63);
            const std::string l_tn = to_lower(get_kv_str(ent.kv, "targetname"));
            const std::string l_pat = to_lower(get_kv_str(ent.kv, "pattern"));
            const bool start_off = (ent_spawnflags & 1) != 0; // SF_LIGHT_START_OFF
            if (style_i >= 1 && style_i < 64 && (!l_tn.empty() || !l_pat.empty() || start_off || style_i >= 32)) {
                SwitchableLight sl{};
                sl.targetname = l_tn;
                sl.style = static_cast<u8>(style_i);
                sl.pattern = l_pat;
                sl.active = !start_off;
                sl.initial_active = sl.active;
                switchable_lights_.push_back(std::move(sl));
            }
            continue;
        }
        if (cls == "env_fog") {
            map_fog_.present = true;
            map_fog_.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            map_fog_.active = (ent_spawnflags & 1) == 0; // SF_FOG_NOT_ACTIVE = 1
            map_fog_.density = std::max(0.0f, get_kv_float(ent.kv, "density", 0.0f));
            map_fog_.start_dist = std::max(0.0f, get_kv_float(ent.kv, "startdist", 0.0f));
            map_fog_.end_dist = std::max(map_fog_.start_dist + 1.0f, get_kv_float(ent.kv, "enddist", 4096.0f));
            Vec3 fcol{};
            std::string col_str = get_kv_str(ent.kv, "rendercolor");
            if (col_str.empty()) col_str = get_kv_str(ent.kv, "fogcolor");
            if (!col_str.empty() && parse_vec3(col_str, fcol)) {
                map_fog_.color = {
                    std::clamp(fcol.x / 255.0f, 0.0f, 1.0f),
                    std::clamp(fcol.y / 255.0f, 0.0f, 1.0f),
                    std::clamp(fcol.z / 255.0f, 0.0f, 1.0f)
                };
            }
            continue;
        }
        if (cls == "env_render") {
            EnvRender er{};
            er.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            er.target = to_lower(get_kv_str(ent.kv, "target"));
            er.rendermode = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "rendermode", 0.0f)), 0, 255));
            er.renderamt = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "renderamt", 0.0f)), 0, 255));
            er.renderfx = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "renderfx", 0.0f)), 0, 255));
            Vec3 rcol{};
            const std::string rcol_str = get_kv_str(ent.kv, "rendercolor");
            if (!rcol_str.empty() && parse_vec3(rcol_str, rcol)) {
                er.render_color = {
                    std::clamp(rcol.x / 255.0f, 0.0f, 1.0f),
                    std::clamp(rcol.y / 255.0f, 0.0f, 1.0f),
                    std::clamp(rcol.z / 255.0f, 0.0f, 1.0f)
                };
                er.has_render_color = true;
            }
            er.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            if (!er.targetname.empty() && !er.target.empty()) {
                env_renders_.push_back(std::move(er));
            }
            continue;
        }
        if (cls == "multisource") {
            Multisource ms{};
            ms.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            ms.target = to_lower(get_kv_str(ent.kv, "target"));
            ms.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
            ms.globalstate = to_lower(get_kv_str(ent.kv, "globalstate"));
            if (!ms.targetname.empty()) {
                multisources_.push_back(std::move(ms));
            }
            continue;
        }
        if (cls == "scripted_sentence") {
            ScriptedSentence ss{};
            ss.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            ss.sentence = strip_leading_bang(get_kv_str(ent.kv, "sentence"));
            ss.entity_name = to_lower(get_kv_str(ent.kv, "entity"));
            ss.target = to_lower(get_kv_str(ent.kv, "target"));
            ss.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
            ss.has_origin = parse_vec3(get_kv_str(ent.kv, "origin"), ss.origin_goldsrc);
            const f32 vol = get_kv_float(ent.kv, "volume", 10.0f);
            ss.volume = std::clamp(vol / 10.0f, 0.1f, 1.0f);
            ss.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            ss.spatial = true;
            ss.is_speaker = false;
            if (!ss.sentence.empty()) {
                scripted_sentences_.push_back(std::move(ss));
            }
            continue;
        }
        if (cls == "speaker") {
            ScriptedSentence sp{};
            sp.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            sp.sentence = strip_leading_bang(get_kv_str(ent.kv, "message"));
            sp.target = to_lower(get_kv_str(ent.kv, "target"));
            sp.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
            sp.has_origin = parse_vec3(get_kv_str(ent.kv, "origin"), sp.origin_goldsrc);
            const f32 health = get_kv_float(ent.kv, "health", 5.0f);
            sp.volume = std::clamp(health / 10.0f, 0.1f, 1.0f);
            sp.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            sp.spatial = sp.has_origin;
            sp.is_speaker = true;
            if (!sp.sentence.empty()) {
                scripted_sentences_.push_back(std::move(sp));
            }
            continue;
        }
        if (cls == "scripted_sequence") {
            ScriptedSequence sq{};
            sq.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            sq.entity_name = to_lower(get_kv_str(ent.kv, "m_iszEntity"));
            if (sq.entity_name.empty()) {
                sq.entity_name = to_lower(get_kv_str(ent.kv, "m_iszentity"));
            }
            sq.idle_sequence = get_kv_str(ent.kv, "m_iszIdle");
            if (sq.idle_sequence.empty()) {
                sq.idle_sequence = get_kv_str(ent.kv, "m_iszidle");
            }
            sq.play_sequence = get_kv_str(ent.kv, "m_iszPlay");
            if (sq.play_sequence.empty()) {
                sq.play_sequence = get_kv_str(ent.kv, "m_iszplay");
            }
            sq.has_origin = parse_vec3(get_kv_str(ent.kv, "origin"), sq.origin_goldsrc);
            Vec3 ang_v{};
            if (parse_vec3(get_kv_str(ent.kv, "angles"), ang_v)) {
                sq.yaw_radians = ang_v.y * math::kPi / 180.0f;
                sq.has_angles = true;
            } else if (ent.kv.find("angle") != ent.kv.end()) {
                sq.yaw_radians = get_kv_float(ent.kv, "angle", 0.0f) * math::kPi / 180.0f;
                sq.has_angles = true;
            }
            sq.move_to = static_cast<i32>(get_kv_float(ent.kv, "m_fMoveTo",
                get_kv_float(ent.kv, "m_fmoveto", 0.0f)));
            sq.radius = std::max(0.0f, get_kv_float(ent.kv, "m_flRadius",
                get_kv_float(ent.kv, "m_flradius", 0.0f)));
            sq.target = to_lower(get_kv_str(ent.kv, "target"));
            sq.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
            sq.spawnflags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            if (!sq.entity_name.empty()) {
                scripted_sequences_.push_back(std::move(sq));
            }
            continue;
        }

        // 1. Teleport destinations: whatever a trigger_teleport names. `c4a1` sends the player to an info_landmark.
        if (const std::string name = to_lower(get_kv_str(ent.kv, "targetname")); teleport_targets.contains(name)) {
            TeleportDest td{name};
            if (parse_vec3(get_kv_str(ent.kv, "origin"), td.origin_goldsrc)) {
                Vec3 angles{0.0f, get_kv_float(ent.kv, "angle", 0.0f), 0.0f};
                (void)parse_vec3(get_kv_str(ent.kv, "angles"), angles);
                td.yaw_radians = (angles.y - 90.0f) * math::kPi / 180.0f;
                teleport_dests_.push_back(std::move(td));
            }
        }
        if (cls == "info_teleport_destination" || cls == "info_target" || cls == "misc_teleporter_dest") continue;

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
                amb.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
                const int flags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
                amb.play_everywhere = (flags & 1) != 0;
                amb.start_silent = (flags & 16) != 0;
                amb.is_one_shot = (flags & 32) != 0;
                amb.playing = (!amb.start_silent && !amb.is_one_shot);
                amb.id = static_cast<i32>(ambients_.size()) + 1;
                if ((flags & 2) != 0) amb.max_distance = 520.0f;       // Small radius
                else if ((flags & 4) != 0) amb.max_distance = 1100.0f; // Medium radius
                else if ((flags & 8) != 0) amb.max_distance = 2200.0f; // Large radius
                else amb.max_distance = 900.0f;
                ambients_.push_back(std::move(amb));
            }
            continue;
        }

        // 2.5. NPCs / Monsters (monster_*) — suppressed in Deathmatch unless mp_allowmonsters is enabled
        if (cls.rfind("monster_", 0) == 0) {
            if (is_deathmatch && !allow_monsters) {
                continue;
            }
            Vec3 org_g{};
            if (parse_vec3(get_kv_str(ent.kv, "origin"), org_g)) {
                NpcEntity npc{};
                npc.id = 10000 + static_cast<i32>(npcs_.size());
                npc.classname = cls;
                npc.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
                npc.target = to_lower(get_kv_str(ent.kv, "target"));
                npc.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
                npc.origin_goldsrc = org_g;
                npc.spawn_origin_goldsrc = org_g;

                f32 yaw_deg = get_kv_float(ent.kv, "angle", 0.0f);
                Vec3 angles_v{};
                if (parse_vec3(get_kv_str(ent.kv, "angles"), angles_v)) {
                    yaw_deg = angles_v.y;
                }
                npc.yaw_radians = yaw_deg * math::kPi / 180.0f;
                const i32 raw_body = static_cast<i32>(get_kv_float(ent.kv, "body", -1.0f));
                if (raw_body >= 0) {
                    npc.body = raw_body;
                } else if (cls == "monster_scientist" || cls == "monster_sitting_scientist" || cls == "monster_scientist_dead") {
                    npc.body = npc.id % 4; // Varied Einstein / Luther / Slick / Walter heads
                } else {
                    npc.body = 0;
                }

                bool recognized = true;
                if (cls == "monster_scientist" || cls == "monster_sitting_scientist") {
                    npc.model_path = "models/scientist.mdl";
                    npc.faction = NpcFaction::Friendly;
                    npc.max_health = 40.0f; npc.move_speed = 85.0f; npc.height = 72.0f;
                    npc.sound_use = "scientist/hello.wav";
                    npc.sound_follow = "scientist/letsgo.wav";
                    npc.sound_pain = "scientist/sci_pain1.wav";
                    npc.sound_die = "scientist/sci_die1.wav";
                } else if (cls == "monster_barney") {
                    npc.model_path = "models/barney.mdl";
                    npc.faction = NpcFaction::Friendly;
                    npc.max_health = 65.0f; npc.move_speed = 95.0f; npc.height = 72.0f;
                    npc.sound_use = "barney/ba_bring.wav";
                    npc.sound_follow = "barney/ba_followme.wav";
                    npc.sound_pain = "barney/ba_pain1.wav";
                    npc.sound_die = "barney/ba_die1.wav";
                } else if (cls == "monster_gman") {
                    npc.model_path = "models/gman.mdl";
                    npc.faction = NpcFaction::Friendly;
                    npc.max_health = 100.0f; npc.move_speed = 80.0f; npc.height = 72.0f;
                    npc.sound_use = "gman/gman_choose1.wav";
                    npc.sound_follow = "gman/gman_choose2.wav";
                    npc.sound_pain = "scientist/sci_pain1.wav";
                    npc.sound_die = "scientist/sci_die1.wav";
                } else if (cls == "monster_headcrab" || cls == "monster_babycrab") {
                    npc.model_path = "models/headcrab.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 20.0f; npc.move_speed = 120.0f;
                    npc.attack_range = 56.0f; npc.attack_damage = 10.0f;
                    npc.radius = 14.0f; npc.height = 24.0f;
                    npc.sound_attack = "headcrab/hc_attack1.wav";
                    npc.sound_pain = "headcrab/hc_pain1.wav";
                    npc.sound_die = "headcrab/hc_die1.wav";
                } else if (cls == "monster_zombie") {
                    npc.model_path = "models/zombie.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 50.0f; npc.move_speed = 82.0f;
                    npc.attack_range = 68.0f; npc.attack_damage = 18.0f;
                    npc.height = 72.0f;
                    npc.sound_attack = "zombie/zo_attack1.wav";
                    npc.sound_pain = "zombie/zo_pain1.wav";
                    npc.sound_die = "zombie/zo_pain2.wav";
                } else if (cls == "monster_human_grunt" || cls == "monster_grunt_repel") {
                    npc.model_path = "models/hgrunt.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 60.0f; npc.move_speed = 130.0f;
                    npc.attack_range = 480.0f; npc.attack_damage = 8.0f;
                    npc.height = 72.0f;
                    npc.sound_attack = "hgrunt/gr_mgun1.wav";
                    npc.sound_pain = "hgrunt/gr_pain1.wav";
                    npc.sound_die = "hgrunt/gr_die1.wav";
                } else if (cls == "monster_houndeye") {
                    npc.model_path = "models/houndeye.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 30.0f; npc.move_speed = 140.0f;
                    npc.attack_range = 128.0f; npc.attack_damage = 14.0f;
                    npc.height = 36.0f;
                    npc.sound_attack = "houndeye/he_blast1.wav";
                    npc.sound_pain = "houndeye/he_pain1.wav";
                    npc.sound_die = "houndeye/he_die1.wav";
                } else if (cls == "monster_bullchicken") {
                    npc.model_path = "models/bullsquid.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 65.0f; npc.move_speed = 125.0f;
                    npc.attack_range = 96.0f; npc.attack_damage = 16.0f;
                    npc.height = 44.0f;
                    npc.sound_attack = "bullchicken/bc_attack1.wav";
                    npc.sound_pain = "bullchicken/bc_pain1.wav";
                    npc.sound_die = "bullchicken/bc_die1.wav";
                } else if (cls == "monster_alien_slave") {
                    npc.model_path = "models/islave.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 45.0f; npc.move_speed = 115.0f;
                    npc.attack_range = 320.0f; npc.attack_damage = 12.0f;
                    npc.height = 68.0f;
                    npc.sound_attack = "aslave/slv_zap1.wav";
                    npc.sound_pain = "aslave/slv_pain1.wav";
                    npc.sound_die = "aslave/slv_die1.wav";
                } else if (cls == "monster_alien_grunt") {
                    npc.model_path = "models/agrunt.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 90.0f; npc.move_speed = 100.0f;
                    npc.attack_range = 360.0f; npc.attack_damage = 14.0f;
                    npc.height = 76.0f;
                    npc.sound_attack = "agrunt/ag_attack1.wav";
                    npc.sound_pain = "agrunt/ag_pain1.wav";
                    npc.sound_die = "agrunt/ag_die1.wav";
                } else if (cls == "monster_human_assassin") {
                    npc.model_path = "models/hassassin.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 50.0f; npc.move_speed = 175.0f;
                    npc.attack_range = 420.0f; npc.attack_damage = 10.0f;
                    npc.height = 68.0f;
                    npc.sound_attack = "weapons/pl_gun3.wav";
                    npc.sound_pain = "player/pl_pain2.wav";
                    npc.sound_die = "player/pl_pain2.wav";
                } else if (cls == "monster_turret" || cls == "monster_miniturret" || cls == "monster_sentry") {
                    npc.model_path = (cls == "monster_sentry") ? "models/sentry.mdl" : "models/turret.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 50.0f; npc.move_speed = 0.0f;
                    npc.attack_range = 512.0f; npc.attack_damage = 6.0f;
                    npc.height = 48.0f;
                    npc.sound_attack = "turret/tu_fire1.wav";
                    npc.sound_pain = "turret/tu_ping.wav";
                    npc.sound_die = "turret/tu_die.wav";
                } else if (cls == "monster_gargantua") {
                    npc.model_path = "models/garg.mdl";
                    npc.faction = NpcFaction::Hostile;
                    npc.max_health = 400.0f; npc.move_speed = 110.0f;
                    npc.attack_range = 120.0f; npc.attack_damage = 28.0f;
                    npc.radius = 32.0f; npc.height = 128.0f;
                    npc.sound_attack = "garg/gar_attack1.wav";
                    npc.sound_pain = "garg/gar_pain1.wav";
                    npc.sound_die = "garg/gar_die1.wav";
                } else if (cls == "monster_scientist_dead" || cls == "monster_barney_dead" ||
                           cls == "monster_hgrunt_dead" || cls == "monster_hevsuit_dead") {
                    if (cls == "monster_scientist_dead") npc.model_path = "models/scientist.mdl";
                    else if (cls == "monster_barney_dead") npc.model_path = "models/barney.mdl";
                    else if (cls == "monster_hgrunt_dead") npc.model_path = "models/hgrunt.mdl";
                    else npc.model_path = "models/player.mdl";
                    npc.faction = NpcFaction::Friendly;
                    npc.max_health = 40.0f; npc.health = 0.0f;
                    npc.alive = false; npc.state = NpcState::Dead;
                    npc.height = 20.0f;
                } else if (cls == "monster_generic") {
                    npc.model_path = get_kv_str(ent.kv, "model");
                    npc.faction = NpcFaction::Friendly;
                    const std::string mp_low = to_lower(npc.model_path);
                    if (mp_low.find("chick") != std::string::npos) {
                        npc.max_health = 15.0f; npc.height = 22.0f; npc.radius = 12.0f; npc.move_speed = 0.0f;
                    } else {
                        npc.max_health = 40.0f; npc.move_speed = 0.0f;
                    }
                    recognized = !npc.model_path.empty();
                } else {
                    recognized = false;
                }

                if (recognized) {
                    if (npc.alive) {
                        npc.health = npc.max_health;
                    }
                    const std::string custom_mdl = get_kv_str(ent.kv, "model");
                    if (!custom_mdl.empty() && custom_mdl[0] != '*') {
                        npc.model_path = custom_mdl;
                    }
                    npc.rendermode = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "rendermode", 0.0f)), 0, 255));
                    npc.renderamt = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "renderamt", 255.0f)), 0, 255));
                    npc.renderfx = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "renderfx", 0.0f)), 0, 255));
                    {
                        Vec3 ncol{};
                        const std::string ncol_str = get_kv_str(ent.kv, "rendercolor");
                        if (!ncol_str.empty() && parse_vec3(ncol_str, ncol) &&
                            (npc.rendermode == 1 || ncol.x > 0.0f || ncol.y > 0.0f || ncol.z > 0.0f)) {
                            npc.render_color = {
                                std::clamp(ncol.x / 255.0f, 0.0f, 1.0f),
                                std::clamp(ncol.y / 255.0f, 0.0f, 1.0f),
                                std::clamp(ncol.z / 255.0f, 0.0f, 1.0f)
                            };
                        }
                    }
                    if (npc.rendermode != 0 && npc.renderamt == 0) {
                        npc.visible = false;
                    }
                    const int npc_flags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
                    const std::string model_low = to_lower(npc.model_path);
                    const std::string td_str = get_kv_str(ent.kv, "takedamage");
                    if (cls == "monster_gman" ||
                        (cls == "monster_generic" &&
                         (model_low.find("holo") != std::string::npos || npc.rendermode != 0 || td_str == "0")) ||
                        (npc_flags & 16) != 0) {
                        npc.invulnerable = true;
                    }
                    npcs_.push_back(std::move(npc));
                }
            }
            continue;
        }

        // 2b. Point pickups (healthkits, HEV batteries, suit, longjump, weapons, ammo, weaponbox)
        if (cls == "weaponbox") {
            Vec3 org_g{};
            if (parse_vec3(get_kv_str(ent.kv, "origin"), org_g)) {
                const std::string pk_target = to_lower(get_kv_str(ent.kv, "target"));
                std::vector<PickupEvent> packed;
                for (const auto& [k, v] : ent.kv) {
                    const std::string kl = to_lower(k);
                    if (kl == "classname" || kl == "origin" || kl == "angle" || kl == "angles" ||
                        kl == "targetname" || kl == "target" || kl == "spawnflags") {
                        continue;
                    }
                    int qty = 0;
                    try { qty = std::stoi(v); } catch (...) { qty = 0; }
                    PickupEvent pe{};
                    if (try_map_weaponbox_kv(kl, qty, pe)) {
                        packed.push_back(pe);
                    }
                }
                PickupItem item{};
                item.origin_goldsrc = org_g;
                item.target = pk_target;
                if (!packed.empty()) {
                    item.kind = packed[0].kind;
                    item.weapon = packed[0].weapon;
                    item.amount = packed[0].amount;
                    for (std::size_t pi = 1; pi < packed.size(); ++pi) {
                        item.extra_items.push_back(packed[pi]);
                    }
                } else {
                    item.kind = PickupKind::Ammo;
                    item.weapon = WeaponId::Handgun9mm;
                    item.amount = 0;
                }
                pickups_.push_back(std::move(item));
            }
            continue;
        }
        {
            Vec3 org_g{};
            PickupEvent pe{};
            if (try_map_pickup_classname(cls, pe) && parse_vec3(get_kv_str(ent.kv, "origin"), org_g)) {
                const std::string pk_target = to_lower(get_kv_str(ent.kv, "target"));
                pickups_.push_back({pe.kind, pe.weapon, pe.amount, org_g, 0.0f, 0u, 0u, {}, pk_target});
                continue;
            }
        }

        // 3. Brush-based interactive entities & volumes (model = "*N")
        load_brush_entity_from_world(mesh, ent, submodel_map, next_id);
    }

    // Scenery and the items in crates come after all others, so that saved games of older versions still fit.
    for (const auto& ent : mesh.entities) load_scenery(ent, !is_deathmatch || allow_monsters);
    for (const auto& crate : entities_) {
        const char* const name = breakable_spawn_object_classname(crate.spawn_object);
        PickupEvent pe{};
        if (name == nullptr || !try_map_pickup_classname(name, pe)) continue;
        PickupItem item{};
        item.kind = pe.kind;
        item.weapon = pe.weapon;
        item.amount = pe.amount;
        item.origin_goldsrc = {
            (crate.base_mins_goldsrc.x + crate.base_maxs_goldsrc.x) * 0.5f,
            (crate.base_mins_goldsrc.y + crate.base_maxs_goldsrc.y) * 0.5f,
            crate.base_mins_goldsrc.z + 1.0f
        };
        item.respawn_timer = kPickupTaken;
        item.crate_id = crate.id;
        item.in_crate = true;
        pickups_.push_back(std::move(item));
    }

    // Link interior buttons AND cabin doors/wall_toggles (e.g. c0a0e tram door!)
    // to any enclosing func_plat / func_tracktrain / vertical func_door cabin so they travel & transition together (#64, #38).
    for (auto& child : entities_) {
        const bool is_button_child =
            child.kind == BrushEntityKind::Button ||
            child.kind == BrushEntityKind::RotButton ||
            child.kind == BrushEntityKind::ButtonTarget;
        const bool is_cabin_door_child =
            child.kind == BrushEntityKind::Door ||
            child.kind == BrushEntityKind::DoorRotating ||
            child.kind == BrushEntityKind::WallToggle;
        if (!is_button_child && !is_cabin_door_child) {
            continue;
        }
        const Vec3 bc{
            (child.base_mins_goldsrc.x + child.base_maxs_goldsrc.x) * 0.5f,
            (child.base_mins_goldsrc.y + child.base_maxs_goldsrc.y) * 0.5f,
            (child.base_mins_goldsrc.z + child.base_maxs_goldsrc.z) * 0.5f
        };
        const Vec3 cspan{
            child.base_maxs_goldsrc.x - child.base_mins_goldsrc.x,
            child.base_maxs_goldsrc.y - child.base_mins_goldsrc.y,
            child.base_maxs_goldsrc.z - child.base_mins_goldsrc.z
        };
        for (const auto& mover : entities_) {
            if (mover.id == child.id) continue;
            const bool is_elevator_mover =
                mover.kind == BrushEntityKind::Platform ||
                mover.kind == BrushEntityKind::TrackTrain ||
                (!is_cabin_door_child && mover.kind == BrushEntityKind::Door && std::abs(mover.move_dir_goldsrc.z) > 0.7f);
            if (!is_elevator_mover) continue;
            if (is_cabin_door_child && mover.kind != BrushEntityKind::TrackTrain) continue;
            const Vec3 mspan{
                mover.base_maxs_goldsrc.x - mover.base_mins_goldsrc.x,
                mover.base_maxs_goldsrc.y - mover.base_mins_goldsrc.y,
                mover.base_maxs_goldsrc.z - mover.base_mins_goldsrc.z
            };
            // Cabin doors are smaller than the enclosing tram hull (never parent outer station blast doors)
            if (is_cabin_door_child && (cspan.x > mspan.x * 0.95f || cspan.y > mspan.y * 0.95f)) continue;
            if (bc.x >= mover.base_mins_goldsrc.x - 24.0f && bc.x <= mover.base_maxs_goldsrc.x + 24.0f &&
                bc.y >= mover.base_mins_goldsrc.y - 24.0f && bc.y <= mover.base_maxs_goldsrc.y + 24.0f &&
                bc.z >= mover.base_mins_goldsrc.z - 24.0f && bc.z <= mover.base_maxs_goldsrc.z + 112.0f) {
                child.parent_mover_id = mover.id;
                if (mover.kind == BrushEntityKind::TrackTrain) {
                    child.parent_pivot_goldsrc = mover.ref_point;
                    child.parent_yaw_follow = mover.yaw_follow;
                    const bool has_ofs =
                        std::abs(mover.offset_g.x) > 1e-4f ||
                        std::abs(mover.offset_g.y) > 1e-4f ||
                        std::abs(mover.offset_g.z) > 1e-4f;
                    const bool has_yaw =
                        mover.yaw_follow &&
                        child.kind != BrushEntityKind::DoorRotating &&
                        std::abs(mover.cur_yaw_radians) > 1e-4f;
                    if (has_ofs) {
                        child.offset_g.x += mover.offset_g.x;
                        child.offset_g.y += mover.offset_g.y;
                        child.offset_g.z += mover.offset_g.z;
                    }
                    if (has_yaw) {
                        child.cur_yaw_radians = mover.cur_yaw_radians;
                    }
                    if (has_ofs || has_yaw) {
                        emit_dirty_slice(child);
                    }
                }
                break;
            }
        }
    }

    // Apply idle sequences from scripted_sequence to matching NPCs on spawn
    for (const auto& sq : scripted_sequences_) {
        if (sq.idle_sequence.empty()) continue;
        NpcEntity* match = nullptr;
        for (auto& npc : npcs_) {
            if (npc.targetname == sq.entity_name) {
                match = &npc;
                break;
            }
        }
        if (!match) {
            for (auto& npc : npcs_) {
                if (to_lower(npc.classname) == sq.entity_name) {
                    match = &npc;
                    break;
                }
            }
        }
        if (match && match->active_sequence_name.empty()) {
            match->active_sequence_name = sq.idle_sequence;
            if (sq.has_angles) {
                match->yaw_radians = sq.yaw_radians;
            }
            if (sq.has_origin && sq.move_to == 4) {
                match->origin_goldsrc = sq.origin_goldsrc;
                match->spawn_origin_goldsrc = sq.origin_goldsrc;
            }
        }
    }

    // Emit unnamed scripted_sentence / non-start-silent speaker at map start
    for (auto& ss : scripted_sentences_) {
        if (!ss.targetname.empty()) continue;
        if (ss.is_speaker && (ss.spawnflags & 1) != 0) continue; // SPEAKER_START_SILENT
        Vec3 pos_y = physics::BspCollisionWorld::goldsrc_to_yup(ss.origin_goldsrc);
        if (!ss.entity_name.empty()) {
            for (const auto& npc : npcs_) {
                if (npc.targetname == ss.entity_name || to_lower(npc.classname) == ss.entity_name) {
                    pos_y = physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc);
                    break;
                }
            }
        }
        sentence_events_.push_back({ss.sentence, pos_y, ss.volume, ss.spatial});
        ss.fired = true;
        if (!ss.target.empty()) {
            startup_sentence_targets.push_back(ss.target);
        }
    }

    // Track named toggleable sprites (env_sprite / env_glow) for indicator lights (#45, #48)
    for (u32 si = 0; si < static_cast<u32>(mesh.sprites.size()); ++si) {
        const auto& sp = mesh.sprites[si];
        if (!sp.targetname.empty()) {
            toggle_sprites_.push_back(ToggleSprite{sp.targetname, si, sp.start_on, sp.start_on, false});
        }
    }

    // Mark brush movers (including SF_MOMENTARY_DOOR Door-Hack momentary_rot_button bridges!)
    // targeted directly or via 1-hop relay/multi_manager by a usable momentary_rot_button as wheel-driven,
    // disabling direct player +use on the driven bridge so ONLY the crankwheel spins it (#46).
    auto mark_momentary_target = [&](std::string_view tgt_name, i32 crank_id) {
        if (tgt_name.empty()) return;
        for (auto& dst : entities_) {
            if (dst.id == crank_id || dst.targetname != tgt_name) continue;
            if (dst.kind == BrushEntityKind::MomentaryRotButton ||
                dst.kind == BrushEntityKind::Door ||
                dst.kind == BrushEntityKind::DoorRotating ||
                dst.kind == BrushEntityKind::MomentaryDoor ||
                dst.kind == BrushEntityKind::Platform ||
                dst.kind == BrushEntityKind::Rotating) {
                dst.momentary_driven = true;
                dst.use_activatable = false;
                dst.touch_activatable = false;
            }
        }
    };
    for (const auto& crank : entities_) {
        if (crank.kind != BrushEntityKind::MomentaryRotButton || !crank.use_activatable || crank.target.empty()) {
            continue;
        }
        mark_momentary_target(crank.target, crank.id);
        for (const auto& rl : trigger_relays_) {
            if (rl.targetname == crank.target && !rl.target.empty()) {
                mark_momentary_target(rl.target, crank.id);
            }
        }
        for (const auto& mm : multi_managers_) {
            if (mm.targetname == crank.target) {
                for (const auto& e : mm.entries) {
                    mark_momentary_target(e.target, crank.id);
                }
            }
        }
    }

    // Count expected inputs for each multisource from real triggerable inputs & unique multi_managers (#48)
    auto is_multisource_input_entity = [](const formats::BspEntityData& ent) -> bool {
        const std::string c = to_lower(ent.classname);
        if (c == "trigger_relay") {
            const int ts = static_cast<int>(get_kv_float(ent.kv, "triggerstate", 2.0f));
            return ts != 0; // OFF-only relays reset a multisource rather than contributing an ON input
        }
        if (c == "trigger_auto") {
            const int ts = static_cast<int>(get_kv_float(ent.kv, "triggerstate", 1.0f));
            return ts != 0;
        }
        if (c == "func_wall" || c == "func_illusionary" || c == "func_wall_toggle" ||
            c == "env_render" || c == "env_sprite" || c == "env_glow" || c == "env_fog" ||
            c == "ambient_generic" || c == "multisource" || c == "speaker" ||
            c == "scripted_sentence" || c.rfind("light", 0) == 0 ||
            c.rfind("info_", 0) == 0 || c == "multi_manager" || c == "func_traincontrols" ||
            c == "func_vehiclecontrols" || c == "func_tankcontrols" || c == "func_friction") {
            return false;
        }
        return true;
    };
    for (auto& ms : multisources_) {
        i32 count = 0;
        for (const auto& ent : mesh.entities) {
            if (is_multisource_input_entity(ent) &&
                to_lower(get_kv_str(ent.kv, "target")) == ms.targetname) {
                ++count;
            }
        }
        for (const auto& mm : multi_managers_) {
            // Each multi_manager fires under a single caller_key ("mm:<idx>"), so count at most once per mm
            bool mm_targets_ms = false;
            for (const auto& entry : mm.entries) {
                if (entry.target == ms.targetname) {
                    mm_targets_ms = true;
                    break;
                }
            }
            if (mm_targets_ms) {
                ++count;
            }
        }
        ms.expected_inputs = count;
    }

    // Emit initial env_beam / env_laser FX if StartOn (spawnflags & 1)
    for (const auto& fx : env_fx_) {
        if (fx.kind == WorldFxKind::Beam && fx.active) {
            emit_env_fx(fx);
        }
    }

    for (const auto& tgt : startup_sentence_targets) {
        fire_target(tgt);
    }

    // Fire trigger_auto entities after all map entities load, unless deferred until transition globals arrive.
    if (!defer_auto_triggers) {
        fire_auto_triggers(/*only_unfired=*/false);
    }

    initial_entities_ = entities_;
    initial_path_nodes_ = path_nodes_;
    for (auto& sl : switchable_lights_) {
        sl.initial_active = sl.active;
    }
    for (auto& ts : toggle_sprites_) {
        ts.initial_active = ts.active;
    }
    initial_map_fog_ = map_fog_;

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

void WorldSimulation::ground_entities(const physics::BspCollisionWorld& collision) {
    if (!collision.valid()) return;

    // 1. Drop floating point pickups downward to the BSP floor (GoldSrc DROP_TO_FLOOR)
    for (auto& pk : pickups_) {
        if (pk.in_crate) continue; // It falls when its crate breaks
        if (pk.kind == PickupKind::Suit) continue; // Keep HEV suit on its authored brush pedestal
        const Vec3 start{pk.origin_goldsrc.x, pk.origin_goldsrc.y, pk.origin_goldsrc.z + 4.0f};
        const Vec3 end{pk.origin_goldsrc.x, pk.origin_goldsrc.y, pk.origin_goldsrc.z - 256.0f};
        const auto tr = collision.trace_hull(start, end, 0u);
        if (!tr.start_solid && !tr.all_solid && tr.fraction < 1.0f) {
            pk.origin_goldsrc.z = tr.end_pos.z + 1.0f;
        }
    }

    // 2. Drop standing NPCs to floor (preserve sitting / scripted-idle NPCs at authored chair/desk heights)
    for (auto& npc : npcs_) {
        if (!npc.alive || npc.invulnerable) continue;
        if (npc.classname == "monster_sitting_scientist") continue;
        if (!npc.active_sequence_name.empty()) continue;
        const u32 hull = (npc.height <= 40.0f) ? 3u : 1u;
        const f32 half_h = (hull == 3u) ? 18.0f : 36.0f;
        const Vec3 start{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + half_h + 2.0f};
        const Vec3 end{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + half_h - 128.0f};
        const auto tr = collision.trace_hull(start, end, hull);
        if (!tr.start_solid && !tr.all_solid && tr.fraction < 1.0f) {
            npc.origin_goldsrc.z = tr.end_pos.z - half_h;
            npc.spawn_origin_goldsrc.z = npc.origin_goldsrc.z;
        }
    }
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
            if (pk.in_crate) emit_pickup_slice(pk, false);
            return;
        }
    }
}

void WorldSimulation::fire_auto_triggers(bool only_unfired) {
    for (std::size_t idx = 0; idx < auto_triggers_.size(); ++idx) {
        auto& at = auto_triggers_[idx];
        if (at.removed) continue;
        if (only_unfired && at.fired_this_load) continue;
        if (!at.globalstate.empty()) {
            const auto gs_it = global_states_.find(at.globalstate);
            if (gs_it == global_states_.end() || gs_it->second != 1) {
                continue;
            }
        }
        at.fired_this_load = true;
        if (at.remove_on_fire) {
            at.removed = true;
        }
        const std::string ckey = "auto:" + std::to_string(idx);
        if (at.delay <= 0.0f) {
            if (!at.target.empty()) {
                fire_target_impl(at.target, 0, at.trigger_state, ckey);
            }
            if (!at.killtarget.empty()) {
                kill_target(at.killtarget);
            }
        } else {
            pending_fires_.push_back({at.target, at.delay, at.trigger_state, ckey, at.killtarget});
        }
    }
}

// The airlocks of Blast Pit (c1a4b, c1a4i): a door shuts, changes the level, and `changetarget` opens it on the other side.
// Who comes back finds the door as they left it, so shut. We load every map anew, and there it stands open (START_OPEN).
// Without this, `changetarget` shuts it and the player is thrown out of the map at once.
void WorldSimulation::shut_door_behind_player(const ChangeLevelRequest& req) {
    const std::string name = to_lower(req.changetarget);
    const std::string landmark = to_lower(req.landmark_name);
    for (auto& door : entities_) {
        if ((door.kind != BrushEntityKind::Door && door.kind != BrushEntityKind::DoorRotating) || door.killed ||
            door.targetname != name || door.netname.empty() || door.state == MoverState::Closed) {
            continue;
        }
        const bool leads_back = std::any_of(entities_.begin(), entities_.end(), [&](const BrushEntity& way) {
            return way.kind == BrushEntityKind::TriggerChangeLevel && way.targetname == door.netname && way.landmark_name == landmark;
        });
        if (!leads_back) continue;
        door.state = MoverState::Closed;
        door.progress = 0.0f;
        door.prev_progress = 0.0f;
        door.start_open_waiting = false;
        emit_dirty_slice(door);
    }
}

bool WorldSimulation::apply_landmark_transition(const ChangeLevelRequest& req, Vec3& out_player_origin_goldsrc) {
    for (const auto& [k, v] : req.global_states) {
        if (!k.empty()) {
            global_states_[to_lower(k)] = v;
        }
    }
    changelevel_cooldown_ = 2.5f;
    auto finish_transition = [&]() {
        if (!req.changetarget.empty()) {
            shut_door_behind_player(req);
            fire_target(req.changetarget);
        }
        fire_auto_triggers(/*only_unfired=*/true);
    };
    if (!req.has_landmark || req.landmark_name.empty()) {
        finish_transition();
        return false;
    }
    const std::string lm_low = to_lower(req.landmark_name);
    auto lm_it = landmarks_.find(lm_low);
    if (lm_it == landmarks_.end()) {
        finish_transition();
        return false;
    }
    const Vec3 lm = lm_it->second;
    out_player_origin_goldsrc = {
        lm.x + req.player_offset_goldsrc.x,
        lm.y + req.player_offset_goldsrc.y,
        lm.z + req.player_offset_goldsrc.z
    };

    // Suppress any trigger_changelevel overlapping the spawned player (expanded by 96u) or sharing the landmark (#49)
    const Vec3 sp_min{
        out_player_origin_goldsrc.x - 18.0f - 96.0f,
        out_player_origin_goldsrc.y - 18.0f - 96.0f,
        out_player_origin_goldsrc.z - 36.0f - 96.0f
    };
    const Vec3 sp_max{
        out_player_origin_goldsrc.x + 18.0f + 96.0f,
        out_player_origin_goldsrc.y + 18.0f + 96.0f,
        out_player_origin_goldsrc.z + 36.0f + 96.0f
    };
    for (auto& ent : entities_) {
        if (ent.kind != BrushEntityKind::TriggerChangeLevel) continue;
        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);
        if (ent.landmark_name == lm_low || aabb_overlaps(sp_min, sp_max, emin, emax)) {
            ent.suppressed_until_exit = true;
        }
    }

    if (req.has_tram) {
        BrushEntity* tram = nullptr;
        for (auto& ent : entities_) {
            if (ent.kind != BrushEntityKind::TrackTrain) continue;
            if (!req.tram_targetname.empty() && ent.targetname == req.tram_targetname) {
                tram = &ent;
                break;
            }
            if (!tram) tram = &ent;
        }
        if (tram) {
            const Vec3 old_tram_offset = tram->offset_g;
            const Vec3 desired_pos{
                lm.x + req.tram_offset_goldsrc.x,
                lm.y + req.tram_offset_goldsrc.y,
                lm.z + req.tram_offset_goldsrc.z
            };
            tram->offset_g = {
                desired_pos.x - tram->ref_point.x,
                desired_pos.y - tram->ref_point.y,
                desired_pos.z - tram->ref_point.z
            };
            const Vec3 tram_delta = math::sub(tram->offset_g, old_tram_offset);
            tram->cur_yaw_radians = req.tram_yaw;
            tram->cur_speed = (std::isfinite(req.tram_speed) && req.tram_speed > 0.0f) ? req.tram_speed : 0.0f;
            tram->moving = (tram->cur_speed > 0.0f);
            tram->wait_timer = 0.0f;

            if (const i32 track = next_track_after_level_change(*tram); track >= 0) {
                tram->next_node = track;
            }
            emit_dirty_slice(*tram);
            // Carry all parented tram doors, buttons, and wall toggles across the landmark by the delta from
            // the tram's initial spawn offset (children already received initial offset_g during load_from_world).
            for (auto& child : entities_) {
                if (child.parent_mover_id == tram->id) {
                    child.offset_g.x += tram_delta.x;
                    child.offset_g.y += tram_delta.y;
                    child.offset_g.z += tram_delta.z;
                    child.parent_pivot_goldsrc = tram->ref_point;
                    child.parent_yaw_follow = tram->yaw_follow;
                    if (child.kind != BrushEntityKind::DoorRotating) {
                        child.cur_yaw_radians = tram->cur_yaw_radians;
                    }
                    emit_dirty_slice(child);
                }
            }
        }
    }
    finish_transition();
    return true;
}

} // namespace gsr::world
