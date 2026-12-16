#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <unordered_map>

namespace gsr::world {

using namespace sim_detail;

namespace {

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

std::string strip_leading_bang(std::string s) {
    if (!s.empty() && s[0] == '!') {
        s.erase(0, 1);
    }
    return s;
}

Vec3 rot_axis_from_spawnflags(int flags) noexcept {
    if ((flags & 64) != 0) return {1.0f, 0.0f, 0.0f};
    if ((flags & 128) != 0) return {0.0f, 1.0f, 0.0f};
    return {0.0f, 0.0f, 1.0f};
}

Vec3 parse_movedir_from_kv(const std::unordered_map<std::string, std::string>& kv) {
    Vec3 ang_vec{};
    const std::string angles_str = get_kv_str(kv, "angles");
    const bool has_angles = !angles_str.empty() && parse_vec3(angles_str, ang_vec);
    const bool angles_is_zero = has_angles &&
        std::abs(ang_vec.x) < 1e-4f &&
        std::abs(ang_vec.y) < 1e-4f &&
        std::abs(ang_vec.z) < 1e-4f;
    const bool has_angle_kv = (kv.find("angle") != kv.end());
    if (has_angles && !(angles_is_zero && has_angle_kv)) {
        const f32 pr = ang_vec.x * math::kPi / 180.0f;
        const f32 yr = ang_vec.y * math::kPi / 180.0f;
        const f32 cp = std::cos(pr);
        return {cp * std::cos(yr), cp * std::sin(yr), -std::sin(pr)};
    }
    const f32 ang = get_kv_float(kv, "angle", 0.0f);
    return movedir_from_angle(ang);
}

void parse_rendercolor(const std::unordered_map<std::string, std::string>& kv, u8& r, u8& g, u8& b) {
    Vec3 col{};
    if (parse_vec3(get_kv_str(kv, "rendercolor"), col)) {
        r = static_cast<u8>(std::clamp(static_cast<int>(col.x), 0, 255));
        g = static_cast<u8>(std::clamp(static_cast<int>(col.y), 0, 255));
        b = static_cast<u8>(std::clamp(static_cast<int>(col.z), 0, 255));
    }
}

bool try_map_pickup_classname(std::string_view cls, PickupEvent& out) {
    if (cls == "item_healthkit") { out = {PickupKind::Health, WeaponId::Handgun9mm, 25}; return true; }
    if (cls == "item_battery") { out = {PickupKind::Battery, WeaponId::Handgun9mm, 15}; return true; }
    if (cls == "item_longjump") { out = {PickupKind::LongJump, WeaponId::Handgun9mm, 1}; return true; }
    if (cls == "item_suit") { out = {PickupKind::Suit, WeaponId::Handgun9mm, 1}; return true; }
    if (cls == "weapon_crowbar") { out = {PickupKind::Weapon, WeaponId::Crowbar, 0}; return true; }
    if (cls == "weapon_9mmhandgun" || cls == "weapon_glock") { out = {PickupKind::Weapon, WeaponId::Handgun9mm, 17}; return true; }
    if (cls == "weapon_357" || cls == "weapon_python") { out = {PickupKind::Weapon, WeaponId::Magnum357, 6}; return true; }
    if (cls == "weapon_shotgun") { out = {PickupKind::Weapon, WeaponId::Shotgun, 8}; return true; }
    if (cls == "weapon_9mmar" || cls == "weapon_mp5") { out = {PickupKind::Weapon, WeaponId::Mp5, 25}; return true; }
    if (cls == "weapon_handgrenade") { out = {PickupKind::Weapon, WeaponId::HandGrenade, 5}; return true; }
    if (cls == "weapon_satchel") { out = {PickupKind::Weapon, WeaponId::Satchel, 2}; return true; }
    if (cls == "weapon_tripmine") { out = {PickupKind::Weapon, WeaponId::HandGrenade, 2}; return true; }
    if (cls == "weapon_snark") { out = {PickupKind::Weapon, WeaponId::HandGrenade, 5}; return true; }
    if (cls == "weapon_crossbow") { out = {PickupKind::Weapon, WeaponId::Crossbow, 5}; return true; }
    if (cls == "weapon_rpg") { out = {PickupKind::Weapon, WeaponId::Rpg, 2}; return true; }
    if (cls == "weapon_gauss") { out = {PickupKind::Weapon, WeaponId::Gauss, 20}; return true; }
    if (cls == "weapon_egon") { out = {PickupKind::Weapon, WeaponId::Egon, 20}; return true; }
    if (cls == "weapon_hornetgun") { out = {PickupKind::Weapon, WeaponId::Egon, 8}; return true; }
    if (cls == "ammo_9mmclip" || cls == "ammo_glockclip") { out = {PickupKind::Ammo, WeaponId::Handgun9mm, 17}; return true; }
    if (cls == "ammo_9mmbox" || cls == "ammo_9mmar" || cls == "ammo_mp5clip") { out = {PickupKind::Ammo, WeaponId::Mp5, 50}; return true; }
    if (cls == "ammo_357") { out = {PickupKind::Ammo, WeaponId::Magnum357, 6}; return true; }
    if (cls == "ammo_buckshot") { out = {PickupKind::Ammo, WeaponId::Shotgun, 12}; return true; }
    if (cls == "ammo_argrenades" || cls == "ammo_mp5grenades") { out = {PickupKind::Mp5GrenadeAmmo, WeaponId::Mp5, 2}; return true; }
    if (cls == "ammo_crossbow") { out = {PickupKind::Ammo, WeaponId::Crossbow, 5}; return true; }
    if (cls == "ammo_rpgclip") { out = {PickupKind::Ammo, WeaponId::Rpg, 1}; return true; }
    if (cls == "ammo_gaussclip") { out = {PickupKind::Ammo, WeaponId::Gauss, 20}; return true; }
    if (cls == "ammo_egonclip") { out = {PickupKind::Ammo, WeaponId::Egon, 20}; return true; }
    return false;
}

} // namespace

void WorldSimulation::clear() {
    entities_.clear();
    toggle_sprites_.clear();
    pickups_.clear();
    npcs_.clear();
    teleport_dests_.clear();
    trigger_relays_.clear();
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
    weapon_strip_pending_ = false;
    prev_use_pressed_ = false;
    has_nearby_usable_ = false;
    player_has_suit_ = false;
    is_deathmatch_ = false;
}

void WorldSimulation::load_from_world(const formats::BspWorldMesh& mesh, bool is_deathmatch, bool allow_monsters) {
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

    struct AutoTriggerEntry {
        std::string target;
        std::string globalstate;
        f32 delay = 0.0f;
    };
    i32 next_id = 1;
    std::vector<AutoTriggerEntry> auto_triggers;

    auto is_standard_mm_key = [](std::string_view k) -> bool {
        return k == "classname" || k == "targetname" || k == "origin" ||
               k == "angles" || k == "angle" || k == "spawnflags" ||
               k == "style" || k == "zhlt_lightflags" || k == "wait" ||
               k == "delay" || k == "killtarget" || k == "master";
    };

    for (const auto& ent : mesh.entities) {
        const std::string& cls = ent.classname;
        // GoldSrc SF_NOTDEATHMATCH (2048): skip single-player-only entities in Deathmatch maps
        const int ent_spawnflags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
        if (is_deathmatch && (ent_spawnflags & 2048) != 0) {
            continue;
        }

        // 0. Logic / trigger point entities (trigger_auto, trigger_relay, multi_manager, env_global, counters)
        if (cls == "trigger_auto") {
            const std::string tgt = to_lower(get_kv_str(ent.kv, "target"));
            const std::string gs = to_lower(get_kv_str(ent.kv, "globalstate"));
            if (!tgt.empty()) {
                const f32 delay = std::max(0.0f, get_kv_float(ent.kv, "delay", 0.0f));
                auto_triggers.push_back({tgt, gs, delay});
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
                fx.duration = get_kv_float(ent.kv, "life", 1.0f);
                fx.magnitude = get_kv_float(ent.kv, "damage", 10.0f);
                fx.active = (fx.spawnflags & 1) != 0;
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

        if (cls == "env_render") {
            EnvRender er{};
            er.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            er.target = to_lower(get_kv_str(ent.kv, "target"));
            er.rendermode = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "rendermode", 0.0f)), 0, 255));
            er.renderamt = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "renderamt", 0.0f)), 0, 255));
            er.renderfx = static_cast<u8>(std::clamp(static_cast<int>(get_kv_float(ent.kv, "renderfx", 0.0f)), 0, 255));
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

        // 1. Teleport destinations (GoldSrc maps use info_teleport_destination, info_target, or misc_teleporter_dest)
        if (cls == "info_teleport_destination" || cls == "info_target" || cls == "misc_teleporter_dest") {
            TeleportDest td{};
            td.targetname = to_lower(get_kv_str(ent.kv, "targetname"));
            if (!td.targetname.empty() && parse_vec3(get_kv_str(ent.kv, "origin"), td.origin_goldsrc)) {
                Vec3 ang_v{};
                if (parse_vec3(get_kv_str(ent.kv, "angles"), ang_v)) {
                    td.yaw_radians = (ang_v.y - 90.0f) * math::kPi / 180.0f;
                    td.has_angle = true;
                } else if (ent.kv.find("angle") != ent.kv.end()) {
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

        // 2b. Point pickups (healthkits, HEV batteries, suit, longjump, weapons, ammo)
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
        be.killtarget = to_lower(get_kv_str(ent.kv, "killtarget"));
        be.netname = to_lower(get_kv_str(ent.kv, "netname"));
        be.master = to_lower(get_kv_str(ent.kv, "master"));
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

        if (cls == "func_door") {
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
            if ((dflags & 1) != 0) {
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
            if ((rflags & 1) != 0) { // SF_DOOR_START_OPEN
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
            be.wait_seconds = get_kv_float(ent.kv, "wait", 1.0f);
            const int rflags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            be.toggle_door = (rflags & 32) != 0;
            if (be.toggle_door) {
                be.wait_seconds = -1.0f;
            }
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
            be.move_dir_goldsrc = {0.0f, 0.0f, 1.0f};
            const f32 height = get_kv_float(ent.kv, "height", 0.0f);
            be.travel_distance = (height > 1.0f) ? height : std::max(16.0f, size.z - 8.0f);
            be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 150.0f));
            be.wait_seconds = get_kv_float(ent.kv, "wait", 3.0f);
            const int pflags = static_cast<int>(get_kv_float(ent.kv, "spawnflags", 0.0f));
            if ((pflags & 1) != 0) {
                be.toggle_door = true;
                be.wait_seconds = -1.0f;
            }
            be.solid = true;
            be.plat_starts_bottom = true;
            be.touch_activatable = be.targetname.empty();
            be.sound_open = "plats/platmove1.wav";
            be.sound_close = "plats/platmove1.wav";
            emit_dirty_slice(be);
            entities_.push_back(std::move(be));
        } else if (cls == "func_pushable") {
            be.kind = BrushEntityKind::Pushable;
            be.solid = true;
            be.touch_activatable = false;
            be.health = std::max(1.0f, get_kv_float(ent.kv, "health", 25.0f));
            const int pmat = std::clamp(static_cast<int>(get_kv_float(ent.kv, "material", 1.0f)), 0, 8);
            be.break_material = static_cast<u8>(pmat);
            be.is_glass = (pmat == 0 || pmat == 7);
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
            const f32 raw_h = get_kv_float(ent.kv, "height", size.z);
            be.move_dir_goldsrc = {0.0f, 0.0f, (raw_h < 0.0f) ? -1.0f : 1.0f};
            be.travel_distance = std::max(1.0f, std::abs(raw_h));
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
                emit_dirty_slice(be);
            } else {
                be.progress = 1.0f;
                be.state = MoverState::Open;
            }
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
        } else if (cls == "func_rotating") {
            be.kind = BrushEntityKind::Rotating;
            be.speed = get_kv_float(ent.kv, "speed", 40.0f);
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
        } else if (cls == "func_tank" || cls == "func_tankmortar" || cls == "func_tanklaser" || cls == "func_mortar_field") {
            be.kind = BrushEntityKind::Tank;
            be.solid = (cls != "func_mortar_field");
            be.tank_is_laser = (cls == "func_tanklaser");
            be.touch_activatable = false;
            entities_.push_back(std::move(be));
        } else if (cls == "func_train" || cls == "func_tracktrain") {
            const bool is_track = (cls == "func_tracktrain");
            be.kind = is_track ? BrushEntityKind::TrackTrain : BrushEntityKind::Train;
            be.speed = std::max(1.0f, get_kv_float(ent.kv, "speed", is_track ? 64.0f : 100.0f));
            be.start_speed = std::max(0.0f, get_kv_float(ent.kv, "startspeed", 0.0f));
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
                if (be.yaw_follow && be.next_node >= 0) {
                    const PathNode& second = path_nodes_[static_cast<std::size_t>(be.next_node)];
                    const f32 dx = second.origin.x - first_node.origin.x;
                    const f32 dy = second.origin.y - first_node.origin.y;
                    if (dx * dx + dy * dy > 1e-3f) {
                        // GoldSrc CFuncTrackTrain faces -X in Hammer; add pi so door faces platform side
                        be.cur_yaw_radians = std::atan2(dy, dx) + math::kPi;
                        if (be.cur_yaw_radians > math::kPi) be.cur_yaw_radians -= 2.0f * math::kPi;
                    }
                }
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
            be.wait_seconds = 0.15f;
            entities_.push_back(std::move(be));
        } else if (cls == "func_breakable") {
            be.kind = BrushEntityKind::Breakable;
            be.solid = true;
            be.touch_activatable = false;
            be.health = std::max(1.0f, get_kv_float(ent.kv, "health", 25.0f));
            be.explode_magnitude = std::max(0.0f, get_kv_float(ent.kv, "explodemagnitude", 0.0f));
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
            be.hurt_damage = std::max(1.0f, get_kv_float(ent.kv, "dmg", 15.0f));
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
            auto_triggers.push_back({ss.target, {}, 0.0f});
        }
    }

    // Track named toggleable sprites (env_sprite / env_glow) for indicator lights (#45, #48)
    for (u32 si = 0; si < static_cast<u32>(mesh.sprites.size()); ++si) {
        const auto& sp = mesh.sprites[si];
        if (!sp.targetname.empty()) {
            toggle_sprites_.push_back(ToggleSprite{sp.targetname, si, sp.start_on, false});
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
        if (c == "func_wall" || c == "func_illusionary" || c == "func_wall_toggle" ||
            c == "env_render" || c == "env_sprite" || c == "env_glow" ||
            c == "ambient_generic" || c == "multisource" || c == "speaker" ||
            c == "scripted_sentence" || c.rfind("light", 0) == 0 ||
            c.rfind("info_", 0) == 0 || c == "multi_manager") {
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
        ms.expected_inputs = std::max(1, count);
    }

    // Emit initial env_beam / env_laser FX if StartOn (spawnflags & 1)
    for (const auto& fx : env_fx_) {
        if (fx.kind == WorldFxKind::Beam && fx.active) {
            emit_env_fx(fx);
        }
    }

    // Fire trigger_auto entities after all map entities have been loaded (honoring globalstate)
    for (const auto& at : auto_triggers) {
        if (!at.globalstate.empty()) {
            const auto gs_it = global_states_.find(at.globalstate);
            if (gs_it == global_states_.end() || gs_it->second != 1) {
                continue;
            }
        }
        if (at.delay <= 0.0f) {
            fire_target(at.target);
        } else {
            pending_fires_.push_back({at.target, at.delay, 2, {}});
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

void WorldSimulation::ground_entities(const physics::BspCollisionWorld& collision) {
    if (!collision.valid()) return;

    // 1. Drop floating point pickups downward to the BSP floor (GoldSrc DROP_TO_FLOOR)
    for (auto& pk : pickups_) {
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
            return;
        }
    }
}

bool WorldSimulation::apply_landmark_transition(const ChangeLevelRequest& req, Vec3& out_player_origin_goldsrc) {
    for (const auto& [k, v] : req.global_states) {
        if (!k.empty()) {
            global_states_[to_lower(k)] = v;
        }
    }
    changelevel_cooldown_ = 2.5f;
    if (!req.has_landmark || req.landmark_name.empty()) {
        if (!req.changetarget.empty()) {
            fire_target(req.changetarget);
        }
        return false;
    }
    const std::string lm_low = to_lower(req.landmark_name);
    auto lm_it = landmarks_.find(lm_low);
    if (lm_it == landmarks_.end()) {
        if (!req.changetarget.empty()) {
            fire_target(req.changetarget);
        }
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
            tram->cur_yaw_radians = req.tram_yaw;
            tram->cur_speed = (std::isfinite(req.tram_speed) && req.tram_speed > 0.0f) ? req.tram_speed : 0.0f;
            tram->moving = (tram->cur_speed > 0.0f);
            tram->wait_timer = 0.0f;

            const f32 travel_yaw = req.tram_yaw - math::kPi;
            const f32 fx = std::cos(travel_yaw);
            const f32 fy = std::sin(travel_yaw);
            i32 best_idx = -1;
            f32 best_score = 1e18f;
            for (i32 i = 0; i < static_cast<i32>(path_nodes_.size()); ++i) {
                const auto& pn = path_nodes_[static_cast<std::size_t>(i)];
                if (!pn.is_path_track) continue;
                const f32 dx = pn.origin.x - desired_pos.x;
                const f32 dy = pn.origin.y - desired_pos.y;
                const f32 dz = (pn.origin.z + tram->height_offset) - desired_pos.z;
                const f32 dist2 = dx * dx + dy * dy + dz * dz;
                const f32 fwd = dx * fx + dy * fy;
                const f32 score = (fwd > 8.0f) ? dist2 : (dist2 + 1e9f);
                if (score < best_score) {
                    best_score = score;
                    best_idx = i;
                }
            }
            if (best_idx >= 0) {
                tram->next_node = best_idx;
            }
            emit_dirty_slice(*tram);
        }
    }
    if (!req.changetarget.empty()) {
        fire_target(req.changetarget);
    }
    return true;
}

} // namespace gsr::world
