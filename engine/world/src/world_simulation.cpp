#include "gsr/world/world_simulation.hpp"

#include "gsr/core/log.hpp"
#include "gsr/core/math.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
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

std::array<f32, 12> evaluate_goldsrc_lightstyles(f32 time_seconds) noexcept {
    std::array<f32, 12> out{};
    const f32 safe_time = std::isfinite(time_seconds) ? std::clamp(time_seconds, 0.0f, 1e9f) : 0.0f;
    const u64 frame = static_cast<u64>(safe_time * 10.0f);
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
}

void WorldSimulation::load_from_world(const formats::BspWorldMesh& mesh, bool is_deathmatch, bool allow_monsters) {
    clear();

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
            be.speed = std::max(20.0f, get_kv_float(ent.kv, "speed", 100.0f));
            be.wait_seconds = get_kv_float(ent.kv, "wait", 4.0f);
            const int rflags = be.spawnflags;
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
            be.toggle_door = (mflags & 1) != 0;
            be.rot_axis = rot_axis_from_spawnflags(mflags);
            be.solid = true;
            be.touch_activatable = false;
            be.sound_open = "buttons/blip1.wav";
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
            be.state = ((be.spawnflags & 2) != 0) ? MoverState::Open : MoverState::Closed;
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
            entities_.push_back(std::move(be));
        } else if (cls == "func_wall") {
            be.kind = BrushEntityKind::StaticSolid;
            be.solid = true;
            be.touch_activatable = false;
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
            const int mat = static_cast<int>(get_kv_float(ent.kv, "material", 1.0f));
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

    // Count expected inputs for each multisource from BSP entity targets & multi_managers
    for (auto& ms : multisources_) {
        i32 count = 0;
        for (const auto& ent : mesh.entities) {
            if (to_lower(get_kv_str(ent.kv, "target")) == ms.targetname) {
                ++count;
            }
        }
        for (const auto& mm : multi_managers_) {
            for (const auto& entry : mm.entries) {
                if (entry.target == ms.targetname) {
                    ++count;
                }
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

i32 WorldSimulation::lookup_path_node(std::string_view name) const noexcept {
    if (name.empty()) return -1;
    const auto it = path_by_name_.find(to_lower(name));
    return (it != path_by_name_.end()) ? it->second : -1;
}

bool WorldSimulation::is_master_triggered(std::string_view master) const noexcept {
    if (master.empty()) return true;
    const std::string m_low = to_lower(master);
    for (const auto& ms : multisources_) {
        if (ms.killed) continue;
        if (ms.targetname == m_low) {
            if (player_has_suit_ &&
                (ms.targetname.find("suit") != std::string::npos ||
                 ms.globalstate.find("suit") != std::string::npos)) {
                return true;
            }
            bool gs_on = false;
            if (!ms.globalstate.empty()) {
                const auto it = global_states_.find(ms.globalstate);
                gs_on = (it != global_states_.end() && it->second == 1);
            }
            return ms.active || ms.active_count >= ms.expected_inputs || gs_on;
        }
    }
    return true;
}

Vec3 WorldSimulation::current_offset_goldsrc(const BrushEntity& ent) const noexcept {
    if (ent.kind == BrushEntityKind::DoorRotating ||
        ent.kind == BrushEntityKind::MomentaryRotButton ||
        ent.kind == BrushEntityKind::RotButton ||
        ent.kind == BrushEntityKind::StaticSolid ||
        ent.kind == BrushEntityKind::WallToggle ||
        ent.kind == BrushEntityKind::ButtonTarget ||
        ent.kind == BrushEntityKind::Conveyor ||
        ent.kind == BrushEntityKind::TriggerPush ||
        ent.kind == BrushEntityKind::TriggerGravity ||
        ent.kind == BrushEntityKind::Rotating ||
        ent.kind == BrushEntityKind::Pendulum ||
        ent.kind == BrushEntityKind::Tank) {
        return {0.0f, 0.0f, 0.0f};
    }
    if (ent.kind == BrushEntityKind::Train ||
        ent.kind == BrushEntityKind::TrackTrain ||
        ent.kind == BrushEntityKind::Pushable) {
        return ent.offset_g;
    }
    const f32 factor = ((ent.kind == BrushEntityKind::Platform || ent.kind == BrushEntityKind::TrackChange) && ent.plat_starts_bottom)
        ? (ent.progress - 1.0f)
        : ent.progress;
    const f32 d = ent.travel_distance * factor;
    return {
        ent.move_dir_goldsrc.x * d,
        ent.move_dir_goldsrc.y * d,
        ent.move_dir_goldsrc.z * d
    };
}

void WorldSimulation::entity_world_aabb(const BrushEntity& ent, Vec3& out_mins, Vec3& out_maxs) const noexcept {
    const Vec3 ofs = current_offset_goldsrc(ent);
    out_mins = {ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z};
    out_maxs = {ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z};
    if (ent.kind == BrushEntityKind::TrackTrain && ent.yaw_follow && std::abs(ent.cur_yaw_radians) > 1e-4f) {
        const f32 c = std::cos(ent.cur_yaw_radians);
        const f32 s = std::sin(ent.cur_yaw_radians);
        const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.ref_point.x, ent.base_maxs_goldsrc.x - ent.ref_point.x};
        const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.ref_point.y, ent.base_maxs_goldsrc.y - ent.ref_point.y};
        f32 mn_x = 1e9f, mn_y = 1e9f, mx_x = -1e9f, mx_y = -1e9f;
        for (f32 rx : xs) {
            for (f32 ry : ys) {
                const f32 wx = ent.ref_point.x + rx * c - ry * s + ofs.x;
                const f32 wy = ent.ref_point.y + rx * s + ry * c + ofs.y;
                mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
            }
        }
        out_mins.x = mn_x; out_maxs.x = mx_x;
        out_mins.y = mn_y; out_maxs.y = mx_y;
    } else if (ent.kind == BrushEntityKind::DoorRotating ||
               ent.kind == BrushEntityKind::MomentaryRotButton ||
               ent.kind == BrushEntityKind::RotButton ||
               ent.kind == BrushEntityKind::Rotating ||
               ent.kind == BrushEntityKind::Pendulum) {
        const f32 rad = (ent.travel_distance * ent.progress) * math::kPi / 180.0f;
        if (std::abs(rad) > 1e-4f) {
            const f32 c = std::cos(rad);
            const f32 s = std::sin(rad);
            const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.pivot_goldsrc.x, ent.base_maxs_goldsrc.x - ent.pivot_goldsrc.x};
            const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.pivot_goldsrc.y, ent.base_maxs_goldsrc.y - ent.pivot_goldsrc.y};
            const f32 zs[2] = {ent.base_mins_goldsrc.z - ent.pivot_goldsrc.z, ent.base_maxs_goldsrc.z - ent.pivot_goldsrc.z};
            const bool rot_x = std::abs(ent.rot_axis.x) > 0.5f;
            const bool rot_y = std::abs(ent.rot_axis.y) > 0.5f;
            f32 mn_x = 1e9f, mn_y = 1e9f, mn_z = 1e9f;
            f32 mx_x = -1e9f, mx_y = -1e9f, mx_z = -1e9f;
            for (f32 rx : xs) {
                for (f32 ry : ys) {
                    for (f32 rz : zs) {
                        f32 wx = ent.pivot_goldsrc.x + rx + ofs.x;
                        f32 wy = ent.pivot_goldsrc.y + ry + ofs.y;
                        f32 wz = ent.pivot_goldsrc.z + rz + ofs.z;
                        if (rot_x) {
                            wy = ent.pivot_goldsrc.y + ry * c - rz * s + ofs.y;
                            wz = ent.pivot_goldsrc.z + ry * s + rz * c + ofs.z;
                        } else if (rot_y) {
                            wx = ent.pivot_goldsrc.x + rx * c + rz * s + ofs.x;
                            wz = ent.pivot_goldsrc.z - rx * s + rz * c + ofs.z;
                        } else {
                            wx = ent.pivot_goldsrc.x + rx * c - ry * s + ofs.x;
                            wy = ent.pivot_goldsrc.y + rx * s + ry * c + ofs.y;
                        }
                        mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                        mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
                        mn_z = std::min(mn_z, wz); mx_z = std::max(mx_z, wz);
                    }
                }
            }
            out_mins = {mn_x, mn_y, mn_z};
            out_maxs = {mx_x, mx_y, mx_z};
        }
    }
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

void WorldSimulation::queue_changelevel(BrushEntity& ent) {
    if (ent.fired_once || ent.target.empty()) return;
    ent.fired_once = true;
    ChangeLevelRequest req{};
    req.map_name = ent.target;
    req.landmark_name = ent.landmark_name;
    req.changetarget = ent.changetarget;
    req.global_states = global_states_;
    auto lm_it = landmarks_.find(ent.landmark_name);
    if (lm_it != landmarks_.end()) {
        req.has_landmark = true;
        const Vec3 lm = lm_it->second;
        req.player_offset_goldsrc = {
            last_player_origin_goldsrc_.x - lm.x,
            last_player_origin_goldsrc_.y - lm.y,
            last_player_origin_goldsrc_.z - lm.z
        };
        const Vec3 p_min{
            last_player_origin_goldsrc_.x - 18.0f,
            last_player_origin_goldsrc_.y - 18.0f,
            last_player_origin_goldsrc_.z - 36.0f
        };
        const Vec3 p_max{
            last_player_origin_goldsrc_.x + 18.0f,
            last_player_origin_goldsrc_.y + 18.0f,
            last_player_origin_goldsrc_.z + 36.0f
        };
        for (const auto& other : entities_) {
            if (other.kind == BrushEntityKind::TrackTrain) {
                Vec3 tmin{}, tmax{};
                entity_world_aabb(other, tmin, tmax);
                const Vec3 pad_min{tmin.x - 48.0f, tmin.y - 48.0f, tmin.z - 48.0f};
                const Vec3 pad_max{tmax.x + 48.0f, tmax.y + 48.0f, tmax.z + 64.0f};
                if (!aabb_overlaps(p_min, p_max, pad_min, pad_max)) {
                    continue;
                }
                const Vec3 tpos{
                    other.ref_point.x + other.offset_g.x,
                    other.ref_point.y + other.offset_g.y,
                    other.ref_point.z + other.offset_g.z
                };
                req.has_tram = true;
                req.tram_targetname = other.targetname;
                req.tram_offset_goldsrc = {tpos.x - lm.x, tpos.y - lm.y, tpos.z - lm.z};
                req.tram_speed = other.moving ? other.cur_speed : 0.0f;
                req.tram_yaw = other.cur_yaw_radians;
                break;
            }
        }
    }
    pending_changelevel_ = std::move(req);
}

void WorldSimulation::kill_target(std::string_view name) {
    if (name.empty()) return;
    const std::string t_low = to_lower(name);
    for (auto& ent : entities_) {
        if (ent.targetname == t_low && !ent.killed) {
            ent.killed = true;
            ent.solid = false;
            ent.moving = false;
            ent.active = false;
            emit_collapsed_slice(ent);
        }
    }
    for (auto& relay : trigger_relays_) {
        if (relay.targetname == t_low) {
            relay.fired = true;
            relay.remove_on_fire = true;
        }
    }
    for (auto& tc : trigger_counters_) {
        if (tc.targetname == t_low) {
            tc.killed = true;
        }
    }
    for (auto& gcs : game_counter_sets_) {
        if (gcs.targetname == t_low) {
            gcs.killed = true;
        }
    }
    for (auto& ms : multisources_) {
        if (ms.targetname == t_low) {
            ms.killed = true;
        }
    }
    for (auto& eg : env_globals_) {
        if (eg.targetname == t_low) {
            eg.killed = true;
        }
    }
    for (auto& fx : env_fx_) {
        if (fx.targetname == t_low) {
            fx.killed = true;
            fx.active = false;
        }
    }
    for (auto& ss : scripted_sentences_) {
        if (ss.targetname == t_low) {
            ss.killed = true;
            ss.fired = true;
        }
    }
    for (auto& sq : scripted_sequences_) {
        if (sq.targetname == t_low) {
            sq.killed = true;
            sq.fired = true;
        }
    }
    for (auto& mm : multi_managers_) {
        if (mm.targetname == t_low) {
            mm.killed = true;
        }
    }
    for (auto& er : env_renders_) {
        if (er.targetname == t_low) {
            er.killed = true;
        }
    }
    for (auto& eq : player_equips_) {
        if (eq.targetname == t_low) {
            eq.killed = true;
        }
    }
    std::erase(weapon_strip_targets_, t_low);
    for (auto& amb : ambients_) {
        if (!amb.targetname.empty() && amb.targetname == t_low && !amb.killed) {
            if (amb.playing) {
                sound_events_.push_back({
                    amb.sound_path,
                    amb.position_yup,
                    0.0f,
                    1.0f,
                    !amb.play_everywhere,
                    amb.id,
                    true,
                    false
                });
            }
            amb.playing = false;
            amb.killed = true;
        }
    }
    for (auto& npc : npcs_) {
        if (npc.targetname == t_low && (npc.alive || npc.visible)) {
            npc.alive = false;
            npc.visible = false;
            npc.state = NpcState::Dead;
            npc.has_script_move_target = false;
        }
    }
}

void WorldSimulation::break_entity(BrushEntity& ent) {
    if (ent.broken || ent.killed) return;
    ent.broken = true;
    ent.solid = false;
    emit_collapsed_slice(ent);
    const Vec3 center_y = entity_center_yup(ent);
    sound_events_.push_back({
        ent.is_glass ? "debris/bustglass1.wav" : "debris/bustcrate1.wav",
        center_y,
        0.95f,
        1.0f,
        true
    });
    const f32 mag = ent.explode_magnitude;
    const Vec3 ofs = current_offset_goldsrc(ent);
    const Vec3 center_g{
        (ent.base_mins_goldsrc.x + ent.base_maxs_goldsrc.x) * 0.5f + ofs.x,
        (ent.base_mins_goldsrc.y + ent.base_maxs_goldsrc.y) * 0.5f + ofs.y,
        (ent.base_mins_goldsrc.z + ent.base_maxs_goldsrc.z) * 0.5f + ofs.z
    };
    const std::string tgt = ent.target;
    const std::string ktgt = ent.killtarget;
    const i32 self_id = ent.id;
    if (mag > 0.0f) {
        const f32 radius = mag * 2.5f;
        fx_events_.push_back({
            WorldFxKind::Explosion,
            center_y,
            {},
            mag,
            radius,
            0.5f,
            0.0f,
            255, 200, 100, 255
        });
        sound_events_.push_back({"weapons/explode3.wav", center_y, 1.0f, 1.0f, true});
        std::vector<i32> nearby_ids;
        for (const auto& other : entities_) {
            if (other.id == self_id || other.broken || other.killed) continue;
            if (other.kind != BrushEntityKind::Breakable &&
                !(other.kind == BrushEntityKind::Pushable && (other.spawnflags & 128) != 0)) {
                continue;
            }
            const Vec3 oofs = current_offset_goldsrc(other);
            const Vec3 oc{
                (other.base_mins_goldsrc.x + other.base_maxs_goldsrc.x) * 0.5f + oofs.x,
                (other.base_mins_goldsrc.y + other.base_maxs_goldsrc.y) * 0.5f + oofs.y,
                (other.base_mins_goldsrc.z + other.base_maxs_goldsrc.z) * 0.5f + oofs.z
            };
            const f32 dx = oc.x - center_g.x;
            const f32 dy = oc.y - center_g.y;
            const f32 dz = oc.z - center_g.z;
            if (dx * dx + dy * dy + dz * dz <= radius * radius) {
                nearby_ids.push_back(other.id);
            }
        }
        for (const i32 nid : nearby_ids) {
            damage_entity(nid, mag);
        }
    }
    if (!tgt.empty()) {
        fire_target(tgt);
    }
    if (!ktgt.empty()) {
        kill_target(ktgt);
    }
}

void WorldSimulation::trigger_scripted_sequence(ScriptedSequence& sq) {
    if (sq.killed) return;
    sq.fired = true;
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
    if (match) {
        if ((sq.move_to == 1 || sq.move_to == 2) && sq.has_origin) {
            match->has_script_move_target = true;
            match->script_move_target = sq.origin_goldsrc;
            match->script_move_speed = (sq.move_to == 2)
                ? std::max(match->move_speed * 1.6f, 150.0f)
                : std::max(match->move_speed, 80.0f);
            match->pending_play_sequence = !sq.play_sequence.empty() ? sq.play_sequence : sq.idle_sequence;
            match->has_script_target_yaw = sq.has_angles;
            match->script_target_yaw = sq.yaw_radians;
            match->script_finish_target = sq.target;
            match->visible = true;
        } else {
            if (sq.move_to == 4 || sq.move_to != 0) {
                if (sq.has_origin) {
                    match->origin_goldsrc = sq.origin_goldsrc;
                }
                if (sq.has_angles) {
                    match->yaw_radians = sq.yaw_radians;
                }
            }
            match->has_script_move_target = false;
            match->active_sequence_name = !sq.play_sequence.empty() ? sq.play_sequence : sq.idle_sequence;
            match->playing_script = !sq.play_sequence.empty();
            match->sequence_time = 0.0f;
            match->script_finish_target = sq.target;
            match->visible = true;
        }
    }
    if (!sq.killtarget.empty()) {
        kill_target(sq.killtarget);
    }
}

void WorldSimulation::emit_env_fx(const EnvFxEntity& fx) {
    const Vec3 pos_y = physics::BspCollisionWorld::goldsrc_to_yup(fx.origin_goldsrc);
    Vec3 end_y = pos_y;
    if (fx.kind == WorldFxKind::Beam && !fx.target.empty()) {
        const auto it = named_origins_.find(fx.target);
        if (it != named_origins_.end()) {
            end_y = physics::BspCollisionWorld::goldsrc_to_yup(it->second);
        }
    }
    fx_events_.push_back({
        fx.kind,
        pos_y,
        end_y,
        fx.magnitude,
        fx.radius,
        fx.duration,
        fx.frequency,
        fx.color_r,
        fx.color_g,
        fx.color_b,
        fx.color_a
    });
    if (fx.kind == WorldFxKind::Explosion && (fx.spawnflags & 16) == 0) {
        sound_events_.push_back({"weapons/explode3.wav", pos_y, 1.0f, 1.0f, true});
    } else if (fx.kind == WorldFxKind::Spark) {
        sound_events_.push_back({"buttons/spark1.wav", pos_y, 0.85f, 1.0f, true});
    }
}

void WorldSimulation::activate_entity(BrushEntity& ent, int trigger_state) {
    if (ent.killed) return;
    if (ent.cooldown > 0.0f) return;
    if (!ent.master.empty() && !is_master_triggered(ent.master)) {
        if (ent.kind == BrushEntityKind::Button || ent.kind == BrushEntityKind::RotButton) {
            ent.cooldown = 0.65f;
            const std::string& lsnd = ent.sound_locked.empty() ? std::string("buttons/button2.wav") : ent.sound_locked;
            sound_events_.push_back({lsnd, entity_center_yup(ent), 0.90f, 1.0f, true});
        }
        return;
    }

    if (ent.kind == BrushEntityKind::TriggerChangeLevel) {
        queue_changelevel(ent);
        return;
    }

    if (ent.kind == BrushEntityKind::WallToggle) {
        ent.solid = !ent.solid;
        if (ent.solid) {
            emit_dirty_slice(ent);
        } else {
            emit_collapsed_slice(ent);
        }
        return;
    }

    if (ent.kind == BrushEntityKind::TriggerPush ||
        ent.kind == BrushEntityKind::TriggerHurt ||
        ent.kind == BrushEntityKind::Rotating ||
        ent.kind == BrushEntityKind::Pendulum) {
        if (trigger_state == 0) {
            ent.active = false;
        } else if (trigger_state == 1) {
            ent.active = true;
        } else {
            ent.active = !ent.active;
        }
        return;
    }

    if (ent.kind == BrushEntityKind::Breakable) {
        if (!ent.broken) {
            break_entity(ent);
        }
        return;
    }

    if (ent.kind == BrushEntityKind::ButtonTarget) {
        ent.state = (ent.state == MoverState::Open) ? MoverState::Closed : MoverState::Open;
        sound_events_.push_back({"buttons/blip1.wav", entity_center_yup(ent), 0.9f, 1.0f, true});
        if (!ent.target.empty()) {
            fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
        }
        if (!ent.killtarget.empty()) {
            kill_target(ent.killtarget);
        }
        return;
    }

    if (ent.kind == BrushEntityKind::Tank) {
        ent.cooldown = 0.25f;
        const Vec3 center_y = entity_center_yup(ent);
        if (ent.tank_is_laser) {
            fx_events_.push_back({WorldFxKind::Beam, center_y, center_y, 25.0f, 512.0f, 0.35f, 0.0f, 255, 80, 60, 255});
            sound_events_.push_back({"weapons/gauss2.wav", center_y, 0.9f, 1.0f, true});
        } else {
            fx_events_.push_back({WorldFxKind::Explosion, center_y, {}, 100.0f, 250.0f, 0.5f, 0.0f, 255, 200, 100, 255});
            sound_events_.push_back({"weapons/explode3.wav", center_y, 0.95f, 1.0f, true});
        }
        if (!ent.target.empty()) {
            fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
        }
        if (!ent.killtarget.empty()) {
            kill_target(ent.killtarget);
        }
        return;
    }

    if (ent.kind == BrushEntityKind::Button) {
        if (ent.toggle_door) {
            if (ent.state == MoverState::Closed || ent.state == MoverState::Closing) {
                ent.state = MoverState::Opening;
                ent.cooldown = 0.35f;
                if (!ent.sound_open.empty()) {
                    sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.9f, 1.0f, true});
                }
                if (!ent.target.empty()) {
                    fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                }
                if (!ent.killtarget.empty()) {
                    kill_target(ent.killtarget);
                }
            } else if (ent.state == MoverState::Open) {
                ent.state = MoverState::Closing;
                ent.cooldown = 0.35f;
                if (!ent.sound_close.empty()) {
                    sound_events_.push_back({ent.sound_close, entity_center_yup(ent), 0.85f, 0.95f, true});
                }
                if (!ent.target.empty()) {
                    fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                }
                if (!ent.killtarget.empty()) {
                    kill_target(ent.killtarget);
                }
            }
        } else {
            if (ent.state != MoverState::Closed) return;
            ent.state = MoverState::Opening;
            ent.cooldown = 0.35f;
            if (!ent.sound_open.empty()) {
                sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.9f, 1.0f, true});
            }
            if (!ent.target.empty()) {
                fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
            }
            if (!ent.killtarget.empty()) {
                kill_target(ent.killtarget);
            }
        }
        return;
    }

    if (ent.kind == BrushEntityKind::RotButton) {
        if (ent.toggle_door) {
            if (ent.state == MoverState::Closed || ent.state == MoverState::Closing) {
                ent.state = MoverState::Opening;
                ent.cooldown = 0.35f;
                if (!ent.sound_open.empty()) {
                    sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.9f, 1.0f, true});
                }
                if (!ent.target.empty()) {
                    fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                }
                if (!ent.killtarget.empty()) {
                    kill_target(ent.killtarget);
                }
            } else if (ent.state == MoverState::Open) {
                ent.state = MoverState::Closing;
                ent.cooldown = 0.35f;
                if (!ent.sound_close.empty()) {
                    sound_events_.push_back({ent.sound_close, entity_center_yup(ent), 0.85f, 0.95f, true});
                }
                if (!ent.target.empty()) {
                    fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                }
                if (!ent.killtarget.empty()) {
                    kill_target(ent.killtarget);
                }
            }
        } else {
            if (ent.state != MoverState::Closed) return;
            ent.state = MoverState::Opening;
            ent.cooldown = 0.35f;
            if (!ent.sound_open.empty()) {
                sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.9f, 1.0f, true});
            }
            if (!ent.target.empty()) {
                fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
            }
            if (!ent.killtarget.empty()) {
                kill_target(ent.killtarget);
            }
        }
        return;
    }

    if (ent.kind == BrushEntityKind::Door ||
        ent.kind == BrushEntityKind::DoorRotating ||
        ent.kind == BrushEntityKind::Platform ||
        ent.kind == BrushEntityKind::TrackChange) {
        if (ent.state == MoverState::Closed || ent.state == MoverState::Closing) {
            ent.state = MoverState::Opening;
            if (!ent.sound_open.empty()) {
                sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.85f, 1.0f, true});
            }
            if (ent.kind != BrushEntityKind::TrackChange) {
                if (!ent.target.empty()) {
                    fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                }
                if (!ent.killtarget.empty()) {
                    kill_target(ent.killtarget);
                }
            }
        } else if (ent.state == MoverState::Open) {
            if (ent.toggle_door) {
                ent.state = MoverState::Closing;
                if (!ent.sound_close.empty()) {
                    sound_events_.push_back({ent.sound_close, entity_center_yup(ent), 0.8f, 0.92f, true});
                }
            } else {
                ent.wait_timer = ent.wait_seconds;
            }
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

void WorldSimulation::fire_target_impl(std::string_view target, int depth, int trigger_state, std::string_view caller_key) {
    if (target.empty() || depth > 16) return;
    const std::string t_low = to_lower(target);
    for (auto& ent : entities_) {
        if (ent.targetname == t_low) {
            activate_entity(ent, trigger_state);
        }
    }
    for (std::size_t r_idx = 0; r_idx < trigger_relays_.size(); ++r_idx) {
        auto& relay = trigger_relays_[r_idx];
        if (relay.targetname == t_low) {
            if (relay.remove_on_fire && relay.fired) continue;
            relay.fired = true;
            if (!relay.target.empty()) {
                const std::string ckey = "relay:" + std::to_string(r_idx);
                if (relay.delay <= 0.0f) {
                    fire_target_impl(relay.target, depth + 1, relay.trigger_state, ckey);
                } else {
                    pending_fires_.push_back({relay.target, relay.delay, relay.trigger_state, ckey});
                }
            }
            if (!relay.killtarget.empty()) {
                kill_target(relay.killtarget);
            }
        }
    }
    for (auto& eg : env_globals_) {
        if (!eg.killed && eg.targetname == t_low && !eg.globalstate.empty()) {
            if (eg.triggermode == 0) global_states_[eg.globalstate] = 0;
            else if (eg.triggermode == 1) global_states_[eg.globalstate] = 1;
            else if (eg.triggermode == 2) global_states_[eg.globalstate] = 2;
            else if (eg.triggermode == 3) {
                global_states_[eg.globalstate] = (global_states_[eg.globalstate] == 1) ? 0 : 1;
            }
            if (!eg.killtarget.empty()) {
                kill_target(eg.killtarget);
            }
        }
    }
    for (auto& tc : trigger_counters_) {
        if (tc.killed || tc.targetname != t_low) continue;
        if (tc.fired && !tc.repeatable) continue;
        ++tc.current_count;
        if (tc.current_count >= tc.count) {
            tc.fired = true;
            if (tc.repeatable) {
                tc.current_count = 0;
            }
            if (!tc.target.empty()) {
                if (tc.delay <= 0.0f) {
                    fire_target_impl(tc.target, depth + 1);
                } else {
                    pending_fires_.push_back({tc.target, tc.delay, 2, {}});
                }
            }
            if (!tc.killtarget.empty()) {
                kill_target(tc.killtarget);
            }
        }
    }
    for (auto& gcs : game_counter_sets_) {
        if (gcs.killed || gcs.targetname != t_low) continue;
        if (gcs.remove_on_fire && gcs.fired) continue;
        gcs.fired = true;
        for (auto& tc : trigger_counters_) {
            if (!tc.killed && tc.targetname == gcs.target) {
                tc.current_count = gcs.value;
            }
        }
    }
    for (const auto& wst : weapon_strip_targets_) {
        if (wst == t_low) {
            weapon_strip_pending_ = true;
        }
    }
    for (const auto& gpe : player_equips_) {
        if (!gpe.killed && gpe.targetname == t_low) {
            for (const auto& pe : gpe.items) {
                pickup_events_.push_back(pe);
            }
        }
    }
    for (auto& fx : env_fx_) {
        if (fx.killed || fx.targetname != t_low) continue;
        if (fx.kind == WorldFxKind::Beam) {
            fx.active = !fx.active;
            if (fx.active) {
                emit_env_fx(fx);
            }
        } else {
            emit_env_fx(fx);
        }
    }
    for (auto& pn : path_nodes_) {
        if (pn.targetname == t_low) {
            if (pn.is_path_track && (pn.spawnflags & 1) != 0) {
                pn.spawnflags &= ~1;
            } else if (!pn.altpath.empty()) {
                pn.use_altpath = !pn.use_altpath;
            }
        }
    }
    for (const auto& er : env_renders_) {
        if (!er.killed && er.targetname == t_low) {
            for (auto& npc : npcs_) {
                if (npc.targetname == er.target) {
                    if ((er.spawnflags & 1) == 0) npc.renderfx = er.renderfx;
                    if ((er.spawnflags & 2) == 0) npc.renderamt = er.renderamt;
                    if ((er.spawnflags & 4) == 0) npc.rendermode = er.rendermode;
                    npc.visible = (npc.rendermode == 0 || npc.renderamt > 0);
                }
            }
            for (auto& ent : entities_) {
                if (!ent.killed && ent.targetname == er.target) {
                    if (er.rendermode != 0 && er.renderamt == 0) {
                        emit_collapsed_slice(ent);
                    } else {
                        emit_dirty_slice(ent);
                    }
                }
            }
        }
    }
    for (std::size_t ms_idx = 0; ms_idx < multisources_.size(); ++ms_idx) {
        auto& ms = multisources_[ms_idx];
        if (!ms.killed && ms.targetname == t_low) {
            const bool was_active = ms.active || (ms.active_count >= ms.expected_inputs);
            if (!caller_key.empty()) {
                auto it = std::find(ms.active_callers.begin(), ms.active_callers.end(), caller_key);
                if (trigger_state == 0) {
                    if (it != ms.active_callers.end()) {
                        ms.active_callers.erase(it);
                        ms.active_count = std::max(0, ms.active_count - 1);
                    }
                } else if (trigger_state == 1) {
                    if (it == ms.active_callers.end()) {
                        ms.active_callers.emplace_back(caller_key);
                        ++ms.active_count;
                    }
                } else {
                    if (it != ms.active_callers.end()) {
                        ms.active_callers.erase(it);
                        ms.active_count = std::max(0, ms.active_count - 1);
                    } else {
                        ms.active_callers.emplace_back(caller_key);
                        ++ms.active_count;
                    }
                }
            } else {
                if (trigger_state == 0) {
                    ms.active_count = std::max(0, ms.active_count - 1);
                } else if (trigger_state == 1) {
                    if (ms.active_count < ms.expected_inputs) {
                        ++ms.active_count;
                    }
                } else {
                    if (was_active) {
                        ms.active_count = std::max(0, ms.active_count - 1);
                    } else if (ms.active_count < ms.expected_inputs) {
                        ++ms.active_count;
                    }
                }
            }
            ms.active = (ms.active_count >= ms.expected_inputs);
            if (ms.active && !was_active) {
                const std::string ms_ckey = "ms:" + std::to_string(ms_idx);
                if (!ms.target.empty()) {
                    fire_target_impl(ms.target, depth + 1, 2, ms_ckey);
                }
                if (!ms.killtarget.empty()) {
                    kill_target(ms.killtarget);
                }
            }
        }
    }
    for (auto& amb : ambients_) {
        if (!amb.killed && !amb.targetname.empty() && amb.targetname == t_low) {
            if (amb.is_one_shot) {
                sound_events_.push_back({
                    amb.sound_path,
                    amb.position_yup,
                    amb.volume,
                    1.0f,
                    !amb.play_everywhere,
                    amb.id,
                    false,
                    false
                });
            } else {
                amb.playing = !amb.playing;
                if (amb.playing) {
                    sound_events_.push_back({
                        amb.sound_path,
                        amb.position_yup,
                        amb.volume,
                        1.0f,
                        !amb.play_everywhere,
                        amb.id,
                        false,
                        true
                    });
                } else {
                    sound_events_.push_back({
                        amb.sound_path,
                        amb.position_yup,
                        0.0f,
                        1.0f,
                        !amb.play_everywhere,
                        amb.id,
                        true,
                        false
                    });
                }
            }
        }
    }
    for (auto& ss : scripted_sentences_) {
        if (!ss.killed && ss.targetname == t_low) {
            if (!ss.is_speaker && (ss.spawnflags & 1) != 0 && ss.fired) continue;
            ss.fired = true;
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
            if (!ss.target.empty()) {
                fire_target_impl(ss.target, depth + 1);
            }
            if (!ss.killtarget.empty()) {
                kill_target(ss.killtarget);
            }
        }
    }
    for (auto& sq : scripted_sequences_) {
        if (!sq.killed && sq.targetname == t_low) {
            trigger_scripted_sequence(sq);
        }
    }
    for (std::size_t mm_idx = 0; mm_idx < multi_managers_.size(); ++mm_idx) {
        auto& mm = multi_managers_[mm_idx];
        if (!mm.killed && mm.targetname == t_low) {
            const bool is_clone = (mm.spawnflags & 1) != 0;
            if (!is_clone && mm.running_timer > 0.0f) {
                continue;
            }
            const std::string mm_ckey = "mm:" + std::to_string(mm_idx);
            f32 max_delay = 0.0f;
            for (const auto& entry : mm.entries) {
                if (entry.delay <= 0.0f) {
                    fire_target_impl(entry.target, depth + 1, 2, mm_ckey);
                } else {
                    max_delay = std::max(max_delay, entry.delay);
                    pending_fires_.push_back({entry.target, entry.delay, 2, mm_ckey});
                }
            }
            if (!is_clone && max_delay > 0.0f) {
                mm.running_timer = max_delay;
            }
        }
    }
}

void WorldSimulation::emit_dirty_slice(const BrushEntity& ent) {
    if (ent.base_vertices.empty()) return;

    DirtyVertexSlice slice{};
    slice.first_vertex = ent.first_vertex;
    slice.vertices = ent.base_vertices;

    if (ent.kind == BrushEntityKind::DoorRotating ||
        ent.kind == BrushEntityKind::MomentaryRotButton ||
        ent.kind == BrushEntityKind::RotButton ||
        ent.kind == BrushEntityKind::Rotating ||
        ent.kind == BrushEntityKind::Pendulum) {
        const f32 rad = (ent.travel_distance * ent.progress) * math::kPi / 180.0f;
        const f32 c = std::cos(rad);
        const f32 s = std::sin(rad);
        const Vec3 pivot_y = physics::BspCollisionWorld::goldsrc_to_yup(ent.pivot_goldsrc);
        const bool rot_x = std::abs(ent.rot_axis.x) > 0.5f;
        const bool rot_y = std::abs(ent.rot_axis.y) > 0.5f;
        for (auto& v : slice.vertices) {
            const f32 rx = v.pos[0] - pivot_y.x;
            const f32 ry = v.pos[1] - pivot_y.y;
            const f32 rz = v.pos[2] - pivot_y.z;
            const f32 nx = v.normal[0];
            const f32 ny = v.normal[1];
            const f32 nz = v.normal[2];
            if (rot_x) {
                v.pos[1] = pivot_y.y + ry * c - rz * s;
                v.pos[2] = pivot_y.z + ry * s + rz * c;
                v.normal[1] = ny * c - nz * s;
                v.normal[2] = ny * s + nz * c;
            } else if (rot_y) {
                v.pos[0] = pivot_y.x + rx * c + ry * s;
                v.pos[1] = pivot_y.y - rx * s + ry * c;
                v.normal[0] = nx * c + ny * s;
                v.normal[1] = -nx * s + ny * c;
            } else {
                // GoldSrc Z-axis yaw rotation corresponds to Y-axis rotation in Vulkan Y-up
                v.pos[0] = pivot_y.x + rx * c + rz * s;
                v.pos[2] = pivot_y.z - rx * s + rz * c;
                v.normal[0] = nx * c + nz * s;
                v.normal[2] = -nx * s + nz * c;
            }
        }
    } else if (ent.kind == BrushEntityKind::TrackTrain && ent.yaw_follow && std::abs(ent.cur_yaw_radians) > 1e-4f) {
        const f32 c = std::cos(ent.cur_yaw_radians);
        const f32 s = std::sin(ent.cur_yaw_radians);
        const Vec3 pivot_y = physics::BspCollisionWorld::goldsrc_to_yup(ent.ref_point);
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
        if (ent.id != entity_id || ent.killed) continue;
        if (ent.kind == BrushEntityKind::Breakable && !ent.broken) {
            if (ent.unbreakable || (ent.spawnflags & 1) != 0) { // matUnbreakableGlass or SF_BREAK_TRIGGER_ONLY
                return true;
            }
            ent.health -= damage;
            if (ent.health <= 0.0f) {
                break_entity(ent);
            }
            return true;
        }
        if (ent.kind == BrushEntityKind::Pushable && !ent.broken && (ent.spawnflags & 128) != 0) {
            ent.health -= damage;
            if (ent.health <= 0.0f) {
                break_entity(ent);
            }
            return true;
        }
        if (ent.kind == BrushEntityKind::ButtonTarget) {
            ent.state = (ent.state == MoverState::Open) ? MoverState::Closed : MoverState::Open;
            sound_events_.push_back({"buttons/blip1.wav", entity_center_yup(ent), 0.9f, 1.0f, true});
            const std::string tgt = ent.target;
            const std::string ktgt = ent.killtarget;
            if (!tgt.empty()) {
                fire_target(tgt);
            }
            if (!ktgt.empty()) {
                kill_target(ktgt);
            }
            return true;
        }
        if (ent.kind == BrushEntityKind::Button || ent.kind == BrushEntityKind::RotButton) {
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
    const physics::BspCollisionWorld* collision,
    bool player_crouching
) {
    if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
    dt = std::clamp(dt, 0.0f, 0.05f);
    const bool use_just_pressed = use_pressed && !prev_use_pressed_;
    prev_use_pressed_ = use_pressed;
    has_nearby_usable_ = false;
    player_gravity_scale_ = 1.0f;
    if (changelevel_cooldown_ > 0.0f) {
        changelevel_cooldown_ = std::max(0.0f, changelevel_cooldown_ - dt);
    }
    for (auto& ent : entities_) {
        ent.frame_delta = {0.0f, 0.0f, 0.0f};
        ent.frame_yaw_delta = 0.0f;
    }

    // 0. Advance delayed target fires (multi_manager, trigger_relay, delayed trigger_auto)
    for (auto& mm : multi_managers_) {
        if (mm.running_timer > 0.0f) {
            mm.running_timer = std::max(0.0f, mm.running_timer - dt);
        }
    }
    if (!pending_fires_.empty()) {
        std::vector<PendingTargetFire> due;
        std::vector<PendingTargetFire> remaining;
        remaining.reserve(pending_fires_.size());
        for (auto& pf : pending_fires_) {
            pf.timer -= dt;
            if (pf.timer <= 0.0f) {
                due.push_back(std::move(pf));
            } else {
                remaining.push_back(std::move(pf));
            }
        }
        pending_fires_ = std::move(remaining);
        for (const auto& pf : due) {
            fire_target_impl(pf.target, 0, pf.trigger_state, pf.caller_key);
        }
    }

    const Vec3 prev_p_origin = has_last_player_origin_ ? last_player_origin_goldsrc_ : player_origin_goldsrc;
    last_player_origin_goldsrc_ = player_origin_goldsrc;
    has_last_player_origin_ = true;
    const f32 player_half_h = player_crouching ? 18.0f : 36.0f;
    const Vec3 p_min{player_origin_goldsrc.x - 18.0f, player_origin_goldsrc.y - 18.0f, player_origin_goldsrc.z - player_half_h};
    const Vec3 p_max{player_origin_goldsrc.x + 18.0f, player_origin_goldsrc.y + 18.0f, player_origin_goldsrc.z + player_half_h};
    const Vec3 swept_p_min{
        std::min(prev_p_origin.x, player_origin_goldsrc.x) - 18.0f,
        std::min(prev_p_origin.y, player_origin_goldsrc.y) - 18.0f,
        std::min(prev_p_origin.z, player_origin_goldsrc.z) - player_half_h
    };
    const Vec3 swept_p_max{
        std::max(prev_p_origin.x, player_origin_goldsrc.x) + 18.0f,
        std::max(prev_p_origin.y, player_origin_goldsrc.y) + 18.0f,
        std::max(prev_p_origin.z, player_origin_goldsrc.z) + player_half_h
    };

    std::vector<std::pair<Vec3, Vec3>> train_boxes;
    std::vector<std::pair<Vec3, Vec3>> pushable_boxes;
    for (const auto& tr : entities_) {
        if (tr.killed || tr.broken) continue;
        if ((tr.kind == BrushEntityKind::TrackTrain || tr.kind == BrushEntityKind::Train) && tr.moving) {
            Vec3 tmin{}, tmax{};
            entity_world_aabb(tr, tmin, tmax);
            train_boxes.push_back({tmin, tmax});
        } else if (tr.kind == BrushEntityKind::Pushable) {
            Vec3 pmin_b{}, pmax_b{};
            entity_world_aabb(tr, pmin_b, pmax_b);
            pushable_boxes.push_back({pmin_b, pmax_b});
        }
    }

    auto drive_momentary_targets = [&](BrushEntity& crank, f32 prev_prog) {
        if (crank.target.empty()) return;
        bool drove_brush = false;
        for (auto& dst : entities_) {
            if (dst.killed || dst.targetname != crank.target) continue;
            if (dst.kind == BrushEntityKind::MomentaryDoor ||
                dst.kind == BrushEntityKind::Door ||
                dst.kind == BrushEntityKind::DoorRotating ||
                dst.kind == BrushEntityKind::Platform) {
                drove_brush = true;
                if (std::abs(dst.progress - crank.progress) > 1e-5f) {
                    const Vec3 old_ofs = current_offset_goldsrc(dst);
                    const f32 old_yaw = (dst.kind == BrushEntityKind::DoorRotating && std::abs(dst.rot_axis.z) > 0.5f)
                        ? (dst.travel_distance * dst.progress * math::kPi / 180.0f)
                        : 0.0f;
                    dst.progress = crank.progress;
                    dst.state = (dst.progress >= 0.99f) ? MoverState::Open
                              : (dst.progress <= 0.01f) ? MoverState::Closed
                              : (crank.progress >= prev_prog ? MoverState::Opening : MoverState::Closing);
                    const Vec3 new_ofs = current_offset_goldsrc(dst);
                    dst.frame_delta = {
                        new_ofs.x - old_ofs.x,
                        new_ofs.y - old_ofs.y,
                        new_ofs.z - old_ofs.z
                    };
                    if (dst.kind == BrushEntityKind::DoorRotating && std::abs(dst.rot_axis.z) > 0.5f) {
                        const f32 new_yaw = (dst.travel_distance * dst.progress * math::kPi / 180.0f);
                        dst.frame_yaw_delta = new_yaw - old_yaw;
                    }
                    emit_dirty_slice(dst);
                }
            } else if (dst.kind == BrushEntityKind::Train || dst.kind == BrushEntityKind::TrackTrain) {
                drove_brush = true;
                if (prev_prog < 0.95f && crank.progress >= 0.95f) {
                    activate_entity(dst);
                }
            }
        }
        if (prev_prog < 0.99f && crank.progress >= 0.99f) {
            if (!drove_brush) {
                fire_target(crank.target);
            } else {
                for (std::size_t mm_idx = 0; mm_idx < multi_managers_.size(); ++mm_idx) {
                    auto& mm = multi_managers_[mm_idx];
                    if (!mm.killed && mm.targetname == crank.target) {
                        const bool is_clone = (mm.spawnflags & 1) != 0;
                        if (!is_clone && mm.running_timer > 0.0f) continue;
                        const std::string mm_ckey = "mm:" + std::to_string(mm_idx);
                        f32 max_delay = 0.0f;
                        for (const auto& entry : mm.entries) {
                            if (entry.delay <= 0.0f) fire_target_impl(entry.target, 0, 2, mm_ckey);
                            else {
                                max_delay = std::max(max_delay, entry.delay);
                                pending_fires_.push_back({entry.target, entry.delay, 2, mm_ckey});
                            }
                        }
                        if (!is_clone && max_delay > 0.0f) mm.running_timer = max_delay;
                    }
                }
                for (auto& relay : trigger_relays_) {
                    if (relay.targetname == crank.target) {
                        if (relay.remove_on_fire && relay.fired) continue;
                        relay.fired = true;
                        if (!relay.target.empty()) {
                            if (relay.delay <= 0.0f) fire_target(relay.target);
                            else pending_fires_.push_back({relay.target, relay.delay, 2, {}});
                        }
                        if (!relay.killtarget.empty()) kill_target(relay.killtarget);
                    }
                }
            }
        }
    };

    // 1. Check Use / Touch interaction
    BrushEntity* best_usable = nullptr;
    f32 best_use_score = 1e9f;

    for (auto& ent : entities_) {
        if (ent.killed) continue;
        if (ent.cooldown > 0.0f) {
            ent.cooldown = std::max(0.0f, ent.cooldown - dt);
        }

        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);

        // Momentary rotary wheel (hold [E] within 96 units)
        if (ent.kind == BrushEntityKind::MomentaryRotButton) {
            const Vec3 center_y = entity_center_yup(ent);
            const Vec3 to_ent{
                center_y.x - player_eye_yup.x,
                center_y.y - player_eye_yup.y,
                center_y.z - player_eye_yup.z
            };
            const f32 dist = std::sqrt(to_ent.x * to_ent.x + to_ent.y * to_ent.y + to_ent.z * to_ent.z);
            bool actively_turned = false;
            if (dist <= 96.0f) {
                const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
                const f32 facing = math::dot({to_ent.x * inv, to_ent.y * inv, to_ent.z * inv}, look_dir_yup);
                if (facing > 0.25f || dist < 56.0f) {
                    has_nearby_usable_ = true;
                    if (use_pressed && is_master_triggered(ent.master)) {
                        actively_turned = true;
                        if (!ent.auto_return && use_just_pressed) {
                            if (ent.progress >= 0.99f) {
                                if ((ent.spawnflags & 1) != 0 || ent.toggle_door) {
                                    ent.momentary_reversing = true;
                                } else if (!ent.target.empty()) {
                                    fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                                }
                            } else if (ent.progress <= 0.01f) {
                                ent.momentary_reversing = false;
                            }
                        }
                        const f32 prev_prog = ent.progress;
                        const f32 rate = ent.speed / std::max(1.0f, std::abs(ent.travel_distance));
                        if (ent.momentary_reversing) {
                            ent.progress = std::max(0.0f, ent.progress - rate * dt);
                        } else {
                            ent.progress = std::min(1.0f, ent.progress + rate * dt);
                        }
                        if (std::abs(ent.progress - prev_prog) > 1e-5f) {
                            emit_dirty_slice(ent);
                            drive_momentary_targets(ent, prev_prog);
                        }
                    }
                }
            }
            if (!actively_turned && ent.auto_return && ent.progress > 0.0f && ent.progress < 0.99f) {
                const f32 prev_prog = ent.progress;
                const f32 ret_spd = (ent.return_speed > 0.0f) ? ent.return_speed : ent.speed;
                const f32 rate = ret_spd / std::max(1.0f, std::abs(ent.travel_distance));
                ent.progress = std::max(0.0f, ent.progress - rate * dt);
                if (std::abs(ent.progress - prev_prog) > 1e-5f) {
                    emit_dirty_slice(ent);
                    drive_momentary_targets(ent, prev_prog);
                }
            }
            continue;
        }

        // Check if within Use reach (<= 118 units and loosely in front of player)
        if (ent.kind == BrushEntityKind::Button ||
            ent.kind == BrushEntityKind::RotButton ||
            (ent.kind == BrushEntityKind::ButtonTarget && (ent.spawnflags & 1) != 0) ||
            ent.kind == BrushEntityKind::Tank ||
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
                    } else if (ent.kind == BrushEntityKind::Button ||
                               ent.kind == BrushEntityKind::RotButton ||
                               ent.kind == BrushEntityKind::ButtonTarget ||
                               ent.kind == BrushEntityKind::Tank ||
                               ent.use_activatable ||
                               ent.touch_activatable) {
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

        // Check touch / volume overlap (use swept player hull for non-solid triggers to prevent high-speed tunneling)
        const f32 plat_top_pad = (ent.kind == BrushEntityKind::Platform) ? 24.0f : 6.0f;
        const Vec3 pad_min{emin.x - 6.0f, emin.y - 6.0f, emin.z - 6.0f};
        const Vec3 pad_max{emax.x + 6.0f, emax.y + 6.0f, emax.z + plat_top_pad};
        const bool use_swept = (ent.kind == BrushEntityKind::TriggerTeleport ||
                                ent.kind == BrushEntityKind::TriggerOnce ||
                                ent.kind == BrushEntityKind::TriggerMultiple);
        const bool noclient_trig = ((ent.kind == BrushEntityKind::TriggerOnce ||
                                     ent.kind == BrushEntityKind::TriggerMultiple) &&
                                    (ent.spawnflags & 2) != 0);
        bool overlapping = !noclient_trig &&
            aabb_overlaps(use_swept ? swept_p_min : p_min, use_swept ? swept_p_max : p_max, pad_min, pad_max);
        if (!overlapping &&
            (ent.kind == BrushEntityKind::TriggerOnce ||
             ent.kind == BrushEntityKind::TriggerMultiple ||
             ent.kind == BrushEntityKind::TriggerChangeLevel)) {
            for (const auto& [tmin, tmax] : train_boxes) {
                if (aabb_overlaps(tmin, tmax, pad_min, pad_max)) {
                    overlapping = true;
                    break;
                }
            }
        }
        if (!overlapping &&
            (ent.kind == BrushEntityKind::TriggerOnce ||
             ent.kind == BrushEntityKind::TriggerMultiple) &&
            ((ent.spawnflags & 4) != 0 || (ent.spawnflags & 2) != 0)) { // SF_TRIGGER_PUSHABLES / NOCLIENTS (c1a0c crystal cart)
            for (const auto& [pbmin, pbmax] : pushable_boxes) {
                if (aabb_overlaps(pbmin, pbmax, pad_min, pad_max)) {
                    overlapping = true;
                    break;
                }
            }
        }
        if (ent.kind == BrushEntityKind::TriggerChangeLevel && !overlapping) {
            ent.suppressed_until_exit = false;
        }
        if ((ent.kind == BrushEntityKind::Door || ent.kind == BrushEntityKind::DoorRotating) &&
            ent.state == MoverState::Closed && !train_boxes.empty()) {
            const Vec3 tr_pad_min{emin.x - 160.0f, emin.y - 160.0f, emin.z - 32.0f};
            const Vec3 tr_pad_max{emax.x + 160.0f, emax.y + 160.0f, emax.z + 32.0f};
            for (const auto& [tmin, tmax] : train_boxes) {
                if (aabb_overlaps(tmin, tmax, tr_pad_min, tr_pad_max)) {
                    activate_entity(ent);
                    break;
                }
            }
        }

        if (ent.kind == BrushEntityKind::Pushable) {
            const Vec3 old_ofs = ent.offset_g;
            const bool horiz_near = (p_min.x <= emax.x + 6.0f && p_max.x >= emin.x - 6.0f &&
                                     p_min.y <= emax.y + 6.0f && p_max.y >= emin.y - 6.0f);
            const bool vert_overlap = (p_min.z < emax.z - 4.0f && p_max.z > emin.z + 4.0f);
            const f32 cx = (emin.x + emax.x) * 0.5f;
            const f32 cy = (emin.y + emax.y) * 0.5f;
            const f32 cz = (emin.z + emax.z) * 0.5f;
            f32 move_x = 0.0f;
            f32 move_y = 0.0f;
            if (horiz_near && vert_overlap && dt > 0.0f) {
                f32 dx = cx - player_origin_goldsrc.x;
                f32 dy = cy - player_origin_goldsrc.y;
                const f32 len = std::sqrt(dx * dx + dy * dy);
                if (len > 1e-4f) {
                    dx /= len;
                    dy /= len;
                    const f32 push_dist = 120.0f * dt;
                    move_x = dx * push_dist;
                    move_y = dy * push_dist;
                    if (collision != nullptr && collision->valid()) {
                        const f32 hx = (emax.x - emin.x) * 0.5f;
                        const f32 hy = (emax.y - emin.y) * 0.5f;
                        const f32 edge_ofs = std::abs(dx) * hx + std::abs(dy) * hy + 1.0f;
                        const Vec3 lead_start{cx + dx * edge_ofs, cy + dy * edge_ofs, cz};
                        const Vec3 lead_end{lead_start.x + move_x, lead_start.y + move_y, cz};
                        const auto tr = collision->trace_hull(lead_start, lead_end, 0u);
                        if (tr.all_solid || tr.start_solid) {
                            move_x = 0.0f;
                            move_y = 0.0f;
                        } else {
                            move_x *= tr.fraction;
                            move_y *= tr.fraction;
                        }
                    }
                    ent.offset_g.x += move_x;
                    ent.offset_g.y += move_y;
                }
            }
            if (collision != nullptr && collision->valid() && dt > 0.0f) {
                const f32 drop = 320.0f * dt;
                const Vec3 foot_start{cx + move_x, cy + move_y, emin.z - 0.5f};
                const Vec3 foot_end{cx + move_x, cy + move_y, emin.z - 0.5f - drop};
                const auto ftr = collision->trace_hull(foot_start, foot_end, 0u);
                if (!ftr.all_solid && !ftr.start_solid && ftr.fraction > 1e-4f) {
                    ent.offset_g.z -= drop * ftr.fraction;
                }
            }
            ent.frame_delta = {
                ent.offset_g.x - old_ofs.x,
                ent.offset_g.y - old_ofs.y,
                ent.offset_g.z - old_ofs.z
            };
            if (std::abs(ent.frame_delta.x) > 1e-5f ||
                std::abs(ent.frame_delta.y) > 1e-5f ||
                std::abs(ent.frame_delta.z) > 1e-5f) {
                emit_dirty_slice(ent);
            }
            continue;
        }

        if (overlapping) {
            if (ent.kind == BrushEntityKind::TriggerOnce || ent.kind == BrushEntityKind::TriggerMultiple) {
                if (!ent.fired_once && ent.cooldown <= 0.0f && is_master_triggered(ent.master)) {
                    if (ent.kind == BrushEntityKind::TriggerOnce) {
                        ent.fired_once = true;
                    } else {
                        ent.cooldown = ent.wait_seconds;
                    }
                    if (!ent.target.empty()) {
                        fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                    }
                    if (!ent.killtarget.empty()) {
                        kill_target(ent.killtarget);
                    }
                }
            } else if (ent.kind == BrushEntityKind::TriggerTeleport) {
                if (ent.cooldown <= 0.0f && !ent.target.empty() && is_master_triggered(ent.master)) {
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
                if (ent.active && ent.cooldown <= 0.0f) {
                    ent.cooldown = 0.50f;
                    damage_events_.push_back({ent.hurt_damage, false});
                    if ((ent.spawnflags & 1) != 0 && !ent.fired_once) { // TARGETONCE
                        ent.fired_once = true;
                        if (!ent.target.empty()) fire_target(ent.target);
                        if (!ent.killtarget.empty()) kill_target(ent.killtarget);
                    }
                }
            } else if (ent.kind == BrushEntityKind::TriggerChangeLevel) {
                if (!ent.changelevel_use_only && !ent.suppressed_until_exit && changelevel_cooldown_ <= 0.0f) {
                    queue_changelevel(ent);
                }
            } else if (ent.kind == BrushEntityKind::Conveyor) {
                if (p_min.z <= emax.z + 8.0f && p_max.z >= emin.z) {
                    push_events_.push_back({
                        {ent.move_dir_goldsrc.x * ent.speed, ent.move_dir_goldsrc.y * ent.speed, ent.move_dir_goldsrc.z * ent.speed},
                        true
                    });
                }
            } else if (ent.kind == BrushEntityKind::TriggerPush) {
                if (ent.active && !ent.fired_once) {
                    const bool is_once = (ent.spawnflags & 1) != 0;
                    push_events_.push_back({
                        {ent.move_dir_goldsrc.x * ent.speed, ent.move_dir_goldsrc.y * ent.speed, ent.move_dir_goldsrc.z * ent.speed},
                        true,
                        is_once
                    });
                    if (is_once) {
                        ent.fired_once = true;
                        ent.active = false;
                    }
                }
            } else if (ent.kind == BrushEntityKind::TriggerGravity) {
                player_gravity_scale_ = ent.gravity_scale;
            } else if (ent.kind == BrushEntityKind::Breakable) {
                if (!ent.broken && !ent.unbreakable && ((ent.spawnflags & 2) != 0 || (ent.spawnflags & 4) != 0)) {
                    break_entity(ent);
                }
            } else if (ent.kind == BrushEntityKind::Platform && ent.state == MoverState::Open) {
                ent.wait_timer = ent.wait_seconds;
            } else if (ent.touch_activatable &&
                       (ent.kind == BrushEntityKind::Door ||
                        ent.kind == BrushEntityKind::DoorRotating ||
                        ent.kind == BrushEntityKind::Platform ||
                        ent.kind == BrushEntityKind::Button)) {
                if (ent.kind != BrushEntityKind::Platform || ent.state == MoverState::Closed) {
                    activate_entity(ent);
                }
            }
        }
    }

    // 1a. Check Friendly NPCs within [E] USE reach (<= 118 units)
    NpcEntity* best_usable_npc = nullptr;
    f32 best_npc_score = 1e9f;
    for (auto& npc : npcs_) {
        if (!npc.alive || !npc.visible || npc.faction != NpcFaction::Friendly) continue;
        const Vec3 npc_center_y = physics::BspCollisionWorld::goldsrc_to_yup(
            {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.6f}
        );
        const Vec3 to_npc{
            npc_center_y.x - player_eye_yup.x,
            npc_center_y.y - player_eye_yup.y,
            npc_center_y.z - player_eye_yup.z
        };
        const f32 dist = std::sqrt(to_npc.x * to_npc.x + to_npc.y * to_npc.y + to_npc.z * to_npc.z);
        if (dist <= 118.0f) {
            const f32 inv = (dist > 1e-4f) ? (1.0f / dist) : 1.0f;
            const f32 facing = math::dot({to_npc.x * inv, to_npc.y * inv, to_npc.z * inv}, look_dir_yup);
            if (facing > 0.25f || dist < 56.0f) {
                has_nearby_usable_ = true;
                const f32 score = dist - facing * 40.0f;
                if (score < best_npc_score) {
                    best_npc_score = score;
                    best_usable_npc = &npc;
                }
            }
        }
    }

    if (use_just_pressed) {
        if (best_usable_npc != nullptr && (best_usable == nullptr || best_npc_score < best_use_score)) {
            best_usable_npc->following = !best_usable_npc->following;
            const std::string& snd = best_usable_npc->following
                ? (!best_usable_npc->sound_follow.empty() ? best_usable_npc->sound_follow : best_usable_npc->sound_use)
                : (!best_usable_npc->sound_use.empty() ? best_usable_npc->sound_use : best_usable_npc->sound_follow);
            if (!snd.empty()) {
                sound_events_.push_back({
                    snd,
                    physics::BspCollisionWorld::goldsrc_to_yup(best_usable_npc->origin_goldsrc),
                    0.9f, 1.0f, true
                });
            }
        } else if (best_usable != nullptr) {
            activate_entity(*best_usable);
        }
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
            pk.respawn_timer = (pk.kind == PickupKind::LongJump || pk.kind == PickupKind::Suit) ? 1e9f : 20.0f;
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
            if (pk.kind == PickupKind::Suit) {
                player_has_suit_ = true;
                global_states_["suit_equipped"] = 1;
            }
            if (!pk.target.empty()) {
                fire_target(pk.target);
            }
        }
    }

    // 2. Advance mover state machines & emit updated vertex slices
    for (auto& ent : entities_) {
        if (ent.killed || ent.kind == BrushEntityKind::Pushable) {
            continue;
        }
        if (ent.kind == BrushEntityKind::Rotating) {
            if (ent.active && std::abs(ent.speed) > 1e-4f && dt > 0.0f) {
                const f32 dir = ((ent.spawnflags & 2) != 0) ? -1.0f : 1.0f;
                const f32 prev_deg = ent.cur_angle_deg;
                ent.cur_angle_deg = std::fmod(ent.cur_angle_deg + dir * ent.speed * dt, 360.0f);
                if (ent.cur_angle_deg < 0.0f) {
                    ent.cur_angle_deg += 360.0f;
                }
                ent.progress = ent.cur_angle_deg / 360.0f;
                if (std::abs(ent.rot_axis.z) > 0.5f) {
                    f32 delta_deg = ent.cur_angle_deg - prev_deg;
                    if (delta_deg > 180.0f) {
                        delta_deg -= 360.0f;
                    } else if (delta_deg < -180.0f) {
                        delta_deg += 360.0f;
                    }
                    ent.frame_yaw_delta = delta_deg * math::kPi / 180.0f;
                }
                emit_dirty_slice(ent);
            }
            continue;
        }
        if (ent.kind == BrushEntityKind::Pendulum) {
            if (ent.active && std::abs(ent.speed) > 1e-4f && dt > 0.0f) {
                const f32 prev_prog = ent.progress;
                ent.wait_timer += dt;
                ent.progress = std::sin(ent.wait_timer * (ent.speed * math::kPi / 180.0f));
                if (std::abs(ent.progress - prev_prog) > 1e-5f) {
                    if (std::abs(ent.rot_axis.z) > 0.5f) {
                        ent.frame_yaw_delta = (ent.travel_distance * (ent.progress - prev_prog)) * math::kPi / 180.0f;
                    }
                    emit_dirty_slice(ent);
                }
            }
            continue;
        }
        const bool is_train = (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain);
        const bool is_door = (ent.kind == BrushEntityKind::Door || ent.kind == BrushEntityKind::DoorRotating);
        if ((!ent.solid && !is_train && !is_door) || ent.kind == BrushEntityKind::StaticSolid ||
            ent.kind == BrushEntityKind::WallToggle ||
            ent.kind == BrushEntityKind::ButtonTarget ||
            ent.kind == BrushEntityKind::Conveyor ||
            ent.kind == BrushEntityKind::TriggerPush ||
            ent.kind == BrushEntityKind::TriggerGravity ||
            ent.kind == BrushEntityKind::Tank ||
            ent.kind == BrushEntityKind::Breakable ||
            ent.kind == BrushEntityKind::MomentaryRotButton ||
            ent.kind == BrushEntityKind::MomentaryDoor ||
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
            const f32 old_yaw = ent.cur_yaw_radians;
            f32 budget = ent.cur_speed * dt;
            int guard = 0;
            while (budget > 1e-5f && ent.next_node >= 0 && ++guard <= 64) {
                PathNode& n = path_nodes_[static_cast<std::size_t>(ent.next_node)];
                if (n.is_path_track && (n.spawnflags & 1) != 0) {
                    break;
                }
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
                const std::string& next_name = (n.use_altpath && !n.altpath.empty()) ? n.altpath : n.target;
                const i32 resolved_next = lookup_path_node(next_name);

                const bool fire_once = n.is_path_track ? ((n.spawnflags & 2) != 0) : ((n.spawnflags & 4) != 0);
                if (!fire_once || !n.fired_once) {
                    bool fired_any = false;
                    if (n.is_path_track) {
                        // HLSDK CPathTrack: `message` = Fire on Pass (always fires); `netname` = Fire on Dead End
                        if (!n.message.empty()) {
                            fire_target(n.message);
                            fired_any = true;
                        }
                        if (!n.netname.empty() && (resolved_next < 0 || n.netname != n.message)) {
                            fire_target(n.netname);
                            fired_any = true;
                        }
                    } else {
                        if (!n.netname.empty()) {
                            fire_target(n.netname);
                            fired_any = true;
                        }
                        if (!n.message.empty()) {
                            fire_target(n.message);
                            fired_any = true;
                        }
                    }
                    if (fired_any) {
                        n.fired_once = true;
                    }
                }
                if (n.is_path_track) {
                    if ((n.spawnflags & 8) != 0) {
                        ent.moving = false;
                    }
                } else {
                    if ((n.spawnflags & 1) != 0) {
                        ent.moving = false;
                    }
                    if ((n.spawnflags & 2) != 0 && resolved_next >= 0) {
                        const PathNode& tele = path_nodes_[static_cast<std::size_t>(resolved_next)];
                        ent.offset_g = {
                            tele.origin.x - ent.ref_point.x,
                            tele.origin.y - ent.ref_point.y,
                            (tele.origin.z + ent.height_offset) - ent.ref_point.z
                        };
                    }
                }
                ent.wait_timer = std::max(0.0f, n.wait);
                ent.next_node = resolved_next;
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
            if (ent.yaw_follow) {
                // HLSDK two-wheel lookahead along path_track chain for smooth corner anticipation
                const Vec3 cur_pos{
                    ent.ref_point.x + ent.offset_g.x,
                    ent.ref_point.y + ent.offset_g.y,
                    ent.ref_point.z + ent.offset_g.z
                };
                Vec3 probe = cur_pos;
                f32 rem = std::max(8.0f, ent.wheels);
                i32 node_i = ent.next_node;
                int steps = 0;
                while (rem > 1e-3f && node_i >= 0 && ++steps <= 16) {
                    const PathNode& n = path_nodes_[static_cast<std::size_t>(node_i)];
                    if ((n.spawnflags & 1) != 0) {
                        break;
                    }
                    const Vec3 np{n.origin.x, n.origin.y, n.origin.z + ent.height_offset};
                    const Vec3 seg{np.x - probe.x, np.y - probe.y, np.z - probe.z};
                    const f32 sd = std::sqrt(seg.x * seg.x + seg.y * seg.y + seg.z * seg.z);
                    if (sd > 1e-4f && rem < sd) {
                        const f32 s = rem / sd;
                        probe = {probe.x + seg.x * s, probe.y + seg.y * s, probe.z + seg.z * s};
                        rem = 0.0f;
                        break;
                    }
                    probe = np;
                    rem -= sd;
                    const std::string& next_name = (n.use_altpath && !n.altpath.empty()) ? n.altpath : n.target;
                    node_i = lookup_path_node(next_name);
                }
                f32 dir_x = probe.x - cur_pos.x;
                f32 dir_y = probe.y - cur_pos.y;
                if (dir_x * dir_x + dir_y * dir_y < 1e-4f) {
                    dir_x = ent.frame_delta.x;
                    dir_y = ent.frame_delta.y;
                }
                if (dir_x * dir_x + dir_y * dir_y > 1e-4f) {
                    f32 target_yaw = std::atan2(dir_y, dir_x) + math::kPi;
                    if (target_yaw > math::kPi) target_yaw -= 2.0f * math::kPi;
                    f32 diff = target_yaw - ent.cur_yaw_radians;
                    while (diff > math::kPi) diff -= 2.0f * math::kPi;
                    while (diff < -math::kPi) diff += 2.0f * math::kPi;
                    const f32 alpha = 1.0f - std::exp(-6.0f * dt);
                    ent.cur_yaw_radians += diff * alpha;
                }
            }
            {
                f32 dyaw = ent.cur_yaw_radians - old_yaw;
                while (dyaw > math::kPi) dyaw -= 2.0f * math::kPi;
                while (dyaw < -math::kPi) dyaw += 2.0f * math::kPi;
                ent.frame_yaw_delta = dyaw;
            }
            if (std::abs(ent.frame_delta.x) > 1e-5f ||
                std::abs(ent.frame_delta.y) > 1e-5f ||
                std::abs(ent.frame_delta.z) > 1e-5f ||
                std::abs(ent.cur_yaw_radians - old_yaw) > 1e-5f) {
                emit_dirty_slice(ent);
            }
            continue;
        }

        const Vec3 old_offset = current_offset_goldsrc(ent);
        const f32 prev_progress = ent.progress;
        const f32 rate = ent.speed / std::max(1.0f, std::abs(ent.travel_distance));

        bool finished_open = false;
        bool finished_close = false;
        switch (ent.state) {
            case MoverState::Closed:
                break;
            case MoverState::Opening:
                ent.progress = std::min(1.0f, ent.progress + rate * dt);
                if (ent.progress >= 1.0f) {
                    ent.state = MoverState::Open;
                    ent.wait_timer = ent.wait_seconds;
                    finished_open = true;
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
                    finished_close = true;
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
            if (ent.kind == BrushEntityKind::DoorRotating && std::abs(ent.rot_axis.z) > 0.5f) {
                ent.frame_yaw_delta = (ent.travel_distance * (ent.progress - prev_progress)) * math::kPi / 180.0f;
            }
            emit_dirty_slice(ent);
            if (ent.kind == BrushEntityKind::TrackChange && !ent.track_train_name.empty()) {
                for (auto& dst : entities_) {
                    if (!dst.killed && dst.kind == BrushEntityKind::TrackTrain && dst.targetname == ent.track_train_name) {
                        dst.offset_g.x += ent.frame_delta.x;
                        dst.offset_g.y += ent.frame_delta.y;
                        dst.offset_g.z += ent.frame_delta.z;
                        dst.frame_delta.x += ent.frame_delta.x;
                        dst.frame_delta.y += ent.frame_delta.y;
                        dst.frame_delta.z += ent.frame_delta.z;
                        emit_dirty_slice(dst);
                    }
                }
            }
        }

        if (finished_open || finished_close) {
            if ((ent.kind == BrushEntityKind::Door || ent.kind == BrushEntityKind::DoorRotating) && !ent.netname.empty()) {
                fire_target(ent.netname);
            }
            if (ent.kind == BrushEntityKind::TrackChange) {
                const std::string& dest_track = finished_open ? ent.top_track : ent.bottom_track;
                const i32 dest_node = lookup_path_node(dest_track);
                if (!ent.track_train_name.empty() && dest_node >= 0) {
                    for (auto& dst : entities_) {
                        if (!dst.killed && dst.kind == BrushEntityKind::TrackTrain && dst.targetname == ent.track_train_name) {
                            dst.next_node = dest_node;
                            dst.moving = true;
                            dst.wait_timer = 0.0f;
                            if (dst.cur_speed <= 0.0f) {
                                dst.cur_speed = (dst.start_speed > 0.0f) ? dst.start_speed : dst.speed;
                            }
                        }
                    }
                }
                if (!ent.target.empty()) {
                    fire_target_impl(ent.target, 0, 2, "ent:" + std::to_string(ent.id));
                }
                if (!ent.killtarget.empty()) {
                    kill_target(ent.killtarget);
                }
            }
        }
    }

    // Auto-trigger unnamed scripted_sequence when player enters m_flRadius
    for (auto& sq : scripted_sequences_) {
        if (sq.killed || sq.fired || !sq.targetname.empty() || !sq.has_origin || sq.radius <= 0.0f) continue;
        const f32 dx = player_origin_goldsrc.x - sq.origin_goldsrc.x;
        const f32 dy = player_origin_goldsrc.y - sq.origin_goldsrc.y;
        const f32 dz = player_origin_goldsrc.z - sq.origin_goldsrc.z;
        if (dx * dx + dy * dy + dz * dz <= sq.radius * sq.radius) {
            trigger_scripted_sequence(sq);
        }
    }

    // Step NPCs / Monsters (AI aggro, chase, melee/ranged attack)
    const bool has_col = (collision != nullptr && collision->valid());
    auto move_npc_clamped = [&](NpcEntity& npc, f32 step_x, f32 step_y) {
        if (!has_col) {
            npc.origin_goldsrc.x += step_x;
            npc.origin_goldsrc.y += step_y;
            return;
        }
        const u32 hull = (npc.height <= 40.0f) ? 3u : 1u;
        const f32 half_h = (hull == 3u) ? 18.0f : 36.0f;
        Vec3 pos_c{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + half_h};
        if (step_x * step_x + step_y * step_y > 1e-6f) {
            const Vec3 target_c{pos_c.x + step_x, pos_c.y + step_y, pos_c.z};
            const auto wall_tr = collision->trace_hull(pos_c, target_c, hull);
            if (!wall_tr.all_solid && !wall_tr.start_solid) {
                bool stepped_up = false;
                if (wall_tr.fraction < 0.99f) {
                    // Attempt 18u stair step-up before falling back to wall slide
                    const Vec3 up_dest{pos_c.x, pos_c.y, pos_c.z + 18.0f};
                    const auto up_tr = collision->trace_hull(pos_c, up_dest, hull);
                    if (!up_tr.all_solid && !up_tr.start_solid && up_tr.end_pos.z > pos_c.z + 0.5f) {
                        const Vec3 step_dest{up_tr.end_pos.x + step_x, up_tr.end_pos.y + step_y, up_tr.end_pos.z};
                        const auto step_tr = collision->trace_hull(up_tr.end_pos, step_dest, hull);
                        if (!step_tr.all_solid && !step_tr.start_solid && step_tr.fraction > wall_tr.fraction + 0.05f) {
                            const Vec3 down_dest{step_tr.end_pos.x, step_tr.end_pos.y, step_tr.end_pos.z - 20.0f};
                            const auto down_tr = collision->trace_hull(step_tr.end_pos, down_dest, hull);
                            if (!down_tr.all_solid && !down_tr.start_solid && down_tr.fraction < 1.0f && down_tr.plane_normal.z >= 0.7f) {
                                pos_c = down_tr.end_pos;
                                stepped_up = true;
                            }
                        }
                    }
                }
                if (!stepped_up) {
                    pos_c = wall_tr.end_pos;
                    if (wall_tr.fraction < 0.99f) {
                        const f32 rem = 1.0f - wall_tr.fraction;
                        f32 rx = step_x * rem;
                        f32 ry = step_y * rem;
                        const f32 dn = rx * wall_tr.plane_normal.x + ry * wall_tr.plane_normal.y;
                        if (dn < 0.0f) {
                            rx -= wall_tr.plane_normal.x * dn;
                            ry -= wall_tr.plane_normal.y * dn;
                        }
                        if (rx * rx + ry * ry > 1e-4f) {
                            const auto slide_tr = collision->trace_hull(pos_c, {pos_c.x + rx, pos_c.y + ry, pos_c.z}, hull);
                            if (!slide_tr.all_solid && !slide_tr.start_solid) {
                                pos_c = slide_tr.end_pos;
                            }
                        }
                    }
                }
            }
        }
        // Floor gravity clamp so ground NPCs do not float off ledges
        const f32 drop = std::max(18.0f, 320.0f * dt);
        const auto floor_tr = collision->trace_hull(pos_c, {pos_c.x, pos_c.y, pos_c.z - drop}, hull);
        if (!floor_tr.all_solid && !floor_tr.start_solid) {
            pos_c = floor_tr.end_pos;
        }
        npc.origin_goldsrc = {pos_c.x, pos_c.y, pos_c.z - half_h};
    };

    for (auto& npc : npcs_) {
        npc.anim_time += dt;
        if (npc.playing_script) {
            npc.sequence_time += dt;
        }
        if (!npc.alive) {
            npc.state = NpcState::Dead;
            continue;
        }
        if (!npc.visible) {
            continue;
        }
        if (npc.attack_cooldown > 0.0f) {
            npc.attack_cooldown = std::max(0.0f, npc.attack_cooldown - dt);
        }
        const f32 dx = player_origin_goldsrc.x - npc.origin_goldsrc.x;
        const f32 dy = player_origin_goldsrc.y - npc.origin_goldsrc.y;
        const f32 dz = player_origin_goldsrc.z - (npc.origin_goldsrc.z + npc.height * 0.5f);
        const f32 dist_xy = std::sqrt(dx * dx + dy * dy);
        const f32 dist3d = std::sqrt(dx * dx + dy * dy + dz * dz);
        bool moved_this_frame = false;
        npc.moving = false;

        if (npc.playing_script && npc.sequence_time >= 15.0f) {
            notify_npc_script_finished(npc.id);
        }
        if (npc.has_script_move_target) {
            const f32 sdx = npc.script_move_target.x - npc.origin_goldsrc.x;
            const f32 sdy = npc.script_move_target.y - npc.origin_goldsrc.y;
            const f32 sdist = std::sqrt(sdx * sdx + sdy * sdy);
            if (sdist <= 20.0f) {
                npc.has_script_move_target = false;
                npc.script_stuck_timer = 0.0f;
                if (npc.has_script_target_yaw) {
                    npc.yaw_radians = npc.script_target_yaw;
                }
                npc.active_sequence_name = npc.pending_play_sequence;
                npc.playing_script = !npc.pending_play_sequence.empty();
                npc.sequence_time = 0.0f;
                npc.pending_play_sequence.clear();
                npc.state = NpcState::Idle;
                if (!npc.playing_script && !npc.script_finish_target.empty()) {
                    std::string finish_t = std::move(npc.script_finish_target);
                    npc.script_finish_target.clear();
                    fire_target(finish_t);
                }
            } else {
                const Vec3 before_pos = npc.origin_goldsrc;
                npc.yaw_radians = std::atan2(sdy, sdx);
                npc.state = NpcState::Chase;
                npc.active_sequence_name.clear();
                const f32 step_dist = std::min(npc.script_move_speed * dt, sdist);
                if (step_dist > 0.0f) {
                    move_npc_clamped(npc, (sdx / sdist) * step_dist, (sdy / sdist) * step_dist);
                    moved_this_frame = true;
                    npc.moving = true;
                }
                const f32 moved_sq = (npc.origin_goldsrc.x - before_pos.x) * (npc.origin_goldsrc.x - before_pos.x) +
                                     (npc.origin_goldsrc.y - before_pos.y) * (npc.origin_goldsrc.y - before_pos.y);
                if (moved_sq < 0.25f * dt * dt * 60.0f) {
                    npc.script_stuck_timer += dt;
                    if (npc.script_stuck_timer >= 1.5f) {
                        npc.origin_goldsrc.x = npc.script_move_target.x;
                        npc.origin_goldsrc.y = npc.script_move_target.y;
                        npc.script_stuck_timer = 0.0f;
                    }
                } else {
                    npc.script_stuck_timer = 0.0f;
                }
            }
            continue;
        }

        if (npc.faction == NpcFaction::Hostile && dist3d <= npc.aggro_range) {
            if (dist_xy > 1.0f) {
                npc.yaw_radians = std::atan2(dy, dx);
            }
            bool has_los = true;
            if (dist3d <= npc.attack_range && has_col) {
                const Vec3 npc_eye{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.75f};
                const auto los_tr = collision->trace_hull(npc_eye, player_origin_goldsrc, 0u);
                has_los = (!los_tr.all_solid && !los_tr.start_solid && los_tr.fraction >= 0.999f);
            }
            if (dist3d <= npc.attack_range && has_los) {
                npc.state = NpcState::Attack;
                if (npc.attack_cooldown <= 0.0f) {
                    npc.attack_cooldown = 1.15f;
                    damage_events_.push_back({npc.attack_damage, false});
                    sound_events_.push_back({
                        npc.sound_attack.empty() ? "player/pl_pain2.wav" : npc.sound_attack,
                        physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc),
                        0.85f, 1.0f, true
                    });
                }
            } else if (npc.move_speed > 0.0f && dist_xy > npc.radius + 22.0f) {
                npc.state = NpcState::Chase;
                const f32 step_dist = std::min(npc.move_speed * dt, dist_xy - (npc.radius + 20.0f));
                if (step_dist > 0.0f) {
                    move_npc_clamped(npc, (dx / dist_xy) * step_dist, (dy / dist_xy) * step_dist);
                    moved_this_frame = true;
                    npc.moving = true;
                }
            } else {
                npc.state = NpcState::Idle;
            }
        } else if (npc.faction == NpcFaction::Friendly) {
            if (npc.following && dist_xy > 4.0f) {
                npc.yaw_radians = std::atan2(dy, dx);
                if (npc.move_speed > 0.0f && dist_xy > 72.0f && dist_xy < 640.0f) {
                    npc.state = NpcState::Chase;
                    const f32 step_dist = std::min(npc.move_speed * dt, dist_xy - 64.0f);
                    if (step_dist > 0.0f) {
                        move_npc_clamped(npc, (dx / dist_xy) * step_dist, (dy / dist_xy) * step_dist);
                        moved_this_frame = true;
                    }
                } else {
                    npc.state = NpcState::Idle;
                }
            } else {
                npc.state = NpcState::Idle;
                if (!npc.playing_script && npc.active_sequence_name.empty() &&
                    npc.classname != "monster_sitting_scientist" &&
                    dist3d <= 256.0f && dist_xy > 4.0f) {
                    npc.yaw_radians = std::atan2(dy, dx);
                }
            }
        } else {
            npc.state = NpcState::Idle;
        }
        if (has_col && !moved_this_frame && npc.move_speed > 0.0f) {
            move_npc_clamped(npc, 0.0f, 0.0f);
        }
    }
}

std::vector<physics::DynamicSolidBox> WorldSimulation::collect_solid_boxes() const {
    std::vector<physics::DynamicSolidBox> out;
    out.reserve(entities_.size());
    for (const auto& ent : entities_) {
        if (!ent.solid || ent.killed) continue;
        const Vec3 ofs = current_offset_goldsrc(ent);
        const Vec3 hull_ofs{
            ent.pivot_goldsrc.x + ofs.x,
            ent.pivot_goldsrc.y + ofs.y,
            ent.pivot_goldsrc.z + ofs.z
        };
        const Vec3 hull_pivot = (ent.kind == BrushEntityKind::TrackTrain)
            ? Vec3{
                  ent.ref_point.x - ent.pivot_goldsrc.x,
                  ent.ref_point.y - ent.pivot_goldsrc.y,
                  ent.ref_point.z - ent.pivot_goldsrc.z
              }
            : Vec3{0.0f, 0.0f, 0.0f};
        Vec3 box_mins{ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z};
        Vec3 box_maxs{ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z};
        f32 box_yaw = 0.0f;
        if (ent.kind == BrushEntityKind::TrackTrain && ent.yaw_follow && std::abs(ent.cur_yaw_radians) > 1e-4f) {
            box_yaw = ent.cur_yaw_radians;
            const f32 c = std::cos(box_yaw);
            const f32 s = std::sin(box_yaw);
            const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.ref_point.x, ent.base_maxs_goldsrc.x - ent.ref_point.x};
            const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.ref_point.y, ent.base_maxs_goldsrc.y - ent.ref_point.y};
            f32 mn_x = 1e9f, mn_y = 1e9f, mx_x = -1e9f, mx_y = -1e9f;
            for (f32 rx : xs) {
                for (f32 ry : ys) {
                    const f32 wx = ent.ref_point.x + rx * c - ry * s + ofs.x;
                    const f32 wy = ent.ref_point.y + rx * s + ry * c + ofs.y;
                    mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                    mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
                }
            }
            box_mins.x = mn_x; box_maxs.x = mx_x;
            box_mins.y = mn_y; box_maxs.y = mx_y;
        } else if ((ent.kind == BrushEntityKind::DoorRotating ||
                    ent.kind == BrushEntityKind::Rotating ||
                    ent.kind == BrushEntityKind::Pendulum) &&
                   std::abs(ent.rot_axis.z) > 0.5f) {
            const f32 rot_yaw = (ent.travel_distance * ent.progress) * math::kPi / 180.0f;
            if (std::abs(rot_yaw) > 1e-4f) {
                box_yaw = rot_yaw;
                const f32 c = std::cos(box_yaw);
                const f32 s = std::sin(box_yaw);
                const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.pivot_goldsrc.x, ent.base_maxs_goldsrc.x - ent.pivot_goldsrc.x};
                const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.pivot_goldsrc.y, ent.base_maxs_goldsrc.y - ent.pivot_goldsrc.y};
                f32 mn_x = 1e9f, mn_y = 1e9f, mx_x = -1e9f, mx_y = -1e9f;
                for (f32 rx : xs) {
                    for (f32 ry : ys) {
                        const f32 wx = ent.pivot_goldsrc.x + rx * c - ry * s;
                        const f32 wy = ent.pivot_goldsrc.y + rx * s + ry * c;
                        mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                        mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
                    }
                }
                box_mins.x = mn_x; box_maxs.x = mx_x;
                box_mins.y = mn_y; box_maxs.y = mx_y;
            }
        } else if ((ent.kind == BrushEntityKind::DoorRotating ||
                    ent.kind == BrushEntityKind::Rotating ||
                    ent.kind == BrushEntityKind::Pendulum) &&
                   (std::abs(ent.rot_axis.x) > 0.5f || std::abs(ent.rot_axis.y) > 0.5f)) {
            const f32 ang = (ent.travel_distance * ent.progress) * math::kPi / 180.0f;
            if (std::abs(ang) > 1e-4f) {
                const f32 c = std::cos(ang);
                const f32 s = std::sin(ang);
                const f32 xs[2] = {ent.base_mins_goldsrc.x - ent.pivot_goldsrc.x, ent.base_maxs_goldsrc.x - ent.pivot_goldsrc.x};
                const f32 ys[2] = {ent.base_mins_goldsrc.y - ent.pivot_goldsrc.y, ent.base_maxs_goldsrc.y - ent.pivot_goldsrc.y};
                const f32 zs[2] = {ent.base_mins_goldsrc.z - ent.pivot_goldsrc.z, ent.base_maxs_goldsrc.z - ent.pivot_goldsrc.z};
                f32 mn_x = 1e9f, mn_y = 1e9f, mn_z = 1e9f;
                f32 mx_x = -1e9f, mx_y = -1e9f, mx_z = -1e9f;
                const bool rot_x = std::abs(ent.rot_axis.x) > 0.5f;
                for (f32 rx : xs) {
                    for (f32 ry : ys) {
                        for (f32 rz : zs) {
                            f32 nx = rx, ny = ry, nz = rz;
                            if (rot_x) {
                                ny = ry * c - rz * s;
                                nz = ry * s + rz * c;
                            } else {
                                nx = rx * c + rz * s;
                                nz = -rx * s + rz * c;
                            }
                            const f32 wx = ent.pivot_goldsrc.x + nx;
                            const f32 wy = ent.pivot_goldsrc.y + ny;
                            const f32 wz = ent.pivot_goldsrc.z + nz;
                            mn_x = std::min(mn_x, wx); mx_x = std::max(mx_x, wx);
                            mn_y = std::min(mn_y, wy); mx_y = std::max(mx_y, wy);
                            mn_z = std::min(mn_z, wz); mx_z = std::max(mx_z, wz);
                        }
                    }
                }
                box_mins = {mn_x, mn_y, mn_z};
                box_maxs = {mx_x, mx_y, mx_z};
            }
        }
        const bool non_z_rotated =
            (ent.kind == BrushEntityKind::DoorRotating ||
             ent.kind == BrushEntityKind::Rotating ||
             ent.kind == BrushEntityKind::Pendulum) &&
            (std::abs(ent.rot_axis.x) > 0.5f || std::abs(ent.rot_axis.y) > 0.5f) &&
            std::abs(ent.travel_distance * ent.progress) > 0.5f;
        u8 nav_flags = physics::NavSolidFlags::kStatic;
        if (ent.kind == BrushEntityKind::Door ||
            ent.kind == BrushEntityKind::DoorRotating ||
            ent.kind == BrushEntityKind::MomentaryDoor) {
            nav_flags = physics::NavSolidFlags::kDoor;
        } else if (ent.kind == BrushEntityKind::Breakable) {
            const bool trigger_only = (ent.spawnflags & 1) != 0;
            nav_flags = (ent.unbreakable || trigger_only)
                ? physics::NavSolidFlags::kStatic
                : physics::NavSolidFlags::kBreakable;
        } else if (ent.kind == BrushEntityKind::Platform ||
                   ent.kind == BrushEntityKind::Train ||
                   ent.kind == BrushEntityKind::TrackTrain ||
                   ent.kind == BrushEntityKind::TrackChange) {
            nav_flags = physics::NavSolidFlags::kPlatform;
        }
        out.push_back(physics::DynamicSolidBox{
            box_mins,
            box_maxs,
            ent.id,
            non_z_rotated ? 0u : ent.submodel_index,
            hull_ofs,
            hull_pivot,
            box_yaw,
            nav_flags
        });
    }
    // Solid GoldSrc hulls for alive/visible NPCs so players cannot walk through scientists/Barney
    for (const auto& npc : npcs_) {
        if (!npc.alive || !npc.visible) continue;
        const f32 r = std::max(12.0f, npc.radius);
        const f32 h = std::max(24.0f, npc.height);
        out.push_back(physics::DynamicSolidBox{
            {npc.origin_goldsrc.x - r, npc.origin_goldsrc.y - r, npc.origin_goldsrc.z},
            {npc.origin_goldsrc.x + r, npc.origin_goldsrc.y + r, npc.origin_goldsrc.z + h},
            -10000 - npc.id,
            0u,
            {0.0f, 0.0f, 0.0f},
            {0.0f, 0.0f, 0.0f},
            0.0f,
            physics::NavSolidFlags::kDefault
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

std::vector<SentenceEvent> WorldSimulation::take_sentence_events() {
    std::vector<SentenceEvent> out;
    out.swap(sentence_events_);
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

std::optional<std::pair<Vec3, f32>> WorldSimulation::check_teleport_overlap(
    Vec3 pos_g, f32 half_xy, f32 half_z
) const {
    const Vec3 p_min{pos_g.x - half_xy, pos_g.y - half_xy, pos_g.z - half_z};
    const Vec3 p_max{pos_g.x + half_xy, pos_g.y + half_xy, pos_g.z + half_z};
    for (const auto& ent : entities_) {
        if (ent.killed || ent.kind != BrushEntityKind::TriggerTeleport || ent.target.empty()) continue;
        if (!is_master_triggered(ent.master)) continue;
        const Vec3 ofs = current_offset_goldsrc(ent);
        const Vec3 emin{ent.base_mins_goldsrc.x + ofs.x, ent.base_mins_goldsrc.y + ofs.y, ent.base_mins_goldsrc.z + ofs.z};
        const Vec3 emax{ent.base_maxs_goldsrc.x + ofs.x, ent.base_maxs_goldsrc.y + ofs.y, ent.base_maxs_goldsrc.z + ofs.z};
        if (p_max.x >= emin.x && p_min.x <= emax.x &&
            p_max.y >= emin.y && p_min.y <= emax.y &&
            p_max.z >= emin.z && p_min.z <= emax.z) {
            for (const auto& dest : teleport_dests_) {
                if (dest.targetname == ent.target) {
                    return std::make_pair(
                        Vec3{dest.origin_goldsrc.x, dest.origin_goldsrc.y, dest.origin_goldsrc.z + 36.0f},
                        dest.yaw_radians
                    );
                }
            }
        }
    }
    return std::nullopt;
}

std::vector<PlayerPushEvent> WorldSimulation::take_push_events() {
    std::vector<PlayerPushEvent> out;
    out.swap(push_events_);
    return out;
}

std::vector<WorldFxEvent> WorldSimulation::take_fx_events() {
    std::vector<WorldFxEvent> out;
    out.swap(fx_events_);
    return out;
}

bool WorldSimulation::take_weapon_strip_event() {
    const bool was = weapon_strip_pending_;
    weapon_strip_pending_ = false;
    return was;
}

void WorldSimulation::set_global_state(std::string_view name, int state) {
    if (name.empty()) return;
    global_states_[to_lower(name)] = state;
}

ChangeLevelRequest WorldSimulation::take_changelevel_request() {
    ChangeLevelRequest out = std::move(pending_changelevel_);
    pending_changelevel_ = ChangeLevelRequest{};
    return out;
}

bool WorldSimulation::apply_landmark_transition(const ChangeLevelRequest& req, Vec3& out_player_origin_goldsrc) {
    for (const auto& [k, v] : req.global_states) {
        if (!k.empty()) {
            global_states_[to_lower(k)] = v;
        }
    }
    changelevel_cooldown_ = 1.5f;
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

    // Suppress any trigger_changelevel overlapping the spawned player (expanded by 64u) or sharing the landmark
    const Vec3 sp_min{
        out_player_origin_goldsrc.x - 18.0f - 64.0f,
        out_player_origin_goldsrc.y - 18.0f - 64.0f,
        out_player_origin_goldsrc.z - 36.0f - 64.0f
    };
    const Vec3 sp_max{
        out_player_origin_goldsrc.x + 18.0f + 64.0f,
        out_player_origin_goldsrc.y + 18.0f + 64.0f,
        out_player_origin_goldsrc.z + 36.0f + 64.0f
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
            const f32 d2 = ent.frame_delta.x * ent.frame_delta.x +
                           ent.frame_delta.y * ent.frame_delta.y +
                           ent.frame_delta.z * ent.frame_delta.z;
            return ent.moving ||
                   ent.state == MoverState::Opening ||
                   ent.state == MoverState::Closing ||
                   d2 > 1e-6f;
        }
    }
    return false;
}


f32 WorldSimulation::entity_yaw_by_targetname(std::string_view targetname) const noexcept {
    const std::string t = to_lower(targetname);
    for (const auto& ent : entities_) {
        if (ent.targetname == t) {
            return ent.cur_yaw_radians;
        }
    }
    return 0.0f;
}

f32 WorldSimulation::entity_yaw_delta(i32 entity_id) const noexcept {
    if (entity_id <= 0) return 0.0f;
    for (const auto& ent : entities_) {
        if (ent.id == entity_id) {
            return ent.frame_yaw_delta;
        }
    }
    return 0.0f;
}

Vec3 WorldSimulation::entity_world_pivot(i32 entity_id) const noexcept {
    if (entity_id <= 0) return {0.0f, 0.0f, 0.0f};
    for (const auto& ent : entities_) {
        if (ent.id == entity_id) {
            const Vec3 ofs = current_offset_goldsrc(ent);
            if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain) {
                return {ent.ref_point.x + ofs.x, ent.ref_point.y + ofs.y, ent.ref_point.z + ofs.z};
            }
            return {ent.pivot_goldsrc.x + ofs.x, ent.pivot_goldsrc.y + ofs.y, ent.pivot_goldsrc.z + ofs.z};
        }
    }
    return {0.0f, 0.0f, 0.0f};
}

u32 WorldSimulation::alive_npc_count() const noexcept {
    u32 count = 0;
    for (const auto& npc : npcs_) {
        if (npc.alive) ++count;
    }
    return count;
}

i32 WorldSimulation::raycast_npc(
    Vec3 start_goldsrc,
    Vec3 end_goldsrc,
    f32& out_fraction,
    Vec3& out_hit_pos
) const noexcept {
    if (!std::isfinite(start_goldsrc.x) || !std::isfinite(start_goldsrc.y) || !std::isfinite(start_goldsrc.z) ||
        !std::isfinite(end_goldsrc.x) || !std::isfinite(end_goldsrc.y) || !std::isfinite(end_goldsrc.z)) {
        return -1;
    }
    const Vec3 d{
        end_goldsrc.x - start_goldsrc.x,
        end_goldsrc.y - start_goldsrc.y,
        end_goldsrc.z - start_goldsrc.z
    };
    f32 best_t = 1.0f;
    i32 best_id = -1;

    for (const auto& npc : npcs_) {
        if (!npc.alive || !npc.visible || npc.invulnerable) continue;
        const Vec3 mn{
            npc.origin_goldsrc.x - npc.radius,
            npc.origin_goldsrc.y - npc.radius,
            npc.origin_goldsrc.z
        };
        const Vec3 mx{
            npc.origin_goldsrc.x + npc.radius,
            npc.origin_goldsrc.y + npc.radius,
            npc.origin_goldsrc.z + npc.height
        };
        f32 tmin = 0.0f;
        f32 tmax = best_t;
        const f32 s_arr[3] = {start_goldsrc.x, start_goldsrc.y, start_goldsrc.z};
        const f32 d_arr[3] = {d.x, d.y, d.z};
        const f32 mn_arr[3] = {mn.x, mn.y, mn.z};
        const f32 mx_arr[3] = {mx.x, mx.y, mx.z};
        bool hit = true;
        for (int a = 0; a < 3; ++a) {
            if (std::abs(d_arr[a]) < 1e-6f) {
                if (s_arr[a] < mn_arr[a] || s_arr[a] > mx_arr[a]) {
                    hit = false;
                    break;
                }
            } else {
                f32 t1 = (mn_arr[a] - s_arr[a]) / d_arr[a];
                f32 t2 = (mx_arr[a] - s_arr[a]) / d_arr[a];
                if (t1 > t2) std::swap(t1, t2);
                tmin = std::max(tmin, t1);
                tmax = std::min(tmax, t2);
                if (tmin > tmax) {
                    hit = false;
                    break;
                }
            }
        }
        if (hit && tmin >= 0.0f && tmin < best_t) {
            best_t = tmin;
            best_id = npc.id;
        }
    }

    if (best_id >= 0) {
        out_fraction = best_t;
        out_hit_pos = {
            start_goldsrc.x + d.x * best_t,
            start_goldsrc.y + d.y * best_t,
            start_goldsrc.z + d.z * best_t
        };
    }
    return best_id;
}

bool WorldSimulation::damage_npc(i32 npc_id, f32 damage) {
    if (damage <= 0.0f) return false;
    for (auto& npc : npcs_) {
        if (npc.id != npc_id || !npc.alive || !npc.visible || npc.invulnerable) continue;
        npc.health -= damage;
        if (npc.health <= 0.0f) {
            npc.health = 0.0f;
            npc.alive = false;
            npc.state = NpcState::Dead;
            npc.anim_time = 0.0f;
            sound_events_.push_back({
                npc.sound_die.empty() ? "player/pl_pain2.wav" : npc.sound_die,
                physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc),
                0.9f, 1.0f, true
            });
            const std::string death_tgt = npc.target;
            const std::string death_ktgt = npc.killtarget;
            if (!death_tgt.empty()) {
                fire_target(death_tgt);
            }
            if (!death_ktgt.empty()) {
                kill_target(death_ktgt);
            }
        } else {
            sound_events_.push_back({
                npc.sound_pain.empty() ? "player/pl_pain2.wav" : npc.sound_pain,
                physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc),
                0.8f, 1.0f, true
            });
        }
        return true;
    }
    return false;
}

void WorldSimulation::notify_npc_script_finished(i32 npc_id) {
    for (auto& npc : npcs_) {
        if (npc.id != npc_id) continue;
        if (!npc.playing_script) return;
        npc.playing_script = false;
        std::string finish_target = std::move(npc.script_finish_target);
        npc.script_finish_target.clear();
        if (!finish_target.empty()) {
            fire_target(finish_target);
        }
        return;
    }
}

void WorldSimulation::serialize_state(std::string& out) const {
    std::ostringstream oss;
    for (const auto& ent : entities_) {
        oss << "ent " << ent.id << ' '
            << static_cast<int>(ent.state) << ' '
            << ent.progress << ' '
            << (ent.broken ? 1 : 0) << ' '
            << (ent.solid ? 1 : 0) << ' '
            << (ent.moving ? 1 : 0) << ' '
            << ent.offset_g.x << ' ' << ent.offset_g.y << ' ' << ent.offset_g.z << ' '
            << ent.cur_yaw_radians << ' '
            << ent.next_node << ' '
            << ent.cur_speed << ' '
            << ent.wait_timer << ' '
            << ent.health << ' '
            << (ent.fired_once ? 1 : 0) << ' '
            << ent.charger_pool << ' '
            << (ent.killed ? 1 : 0) << ' '
            << (ent.active ? 1 : 0) << ' '
            << ent.cur_angle_deg << '\n';
    }
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        const auto& pk = pickups_[i];
        oss << "pickup " << i << ' ' << pk.respawn_timer << '\n';
    }
    for (std::size_t i = 0; i < npcs_.size(); ++i) {
        const auto& npc = npcs_[i];
        oss << "npc " << i << ' '
            << (npc.alive ? 1 : 0) << ' '
            << static_cast<int>(npc.state) << ' '
            << npc.health << ' '
            << npc.origin_goldsrc.x << ' ' << npc.origin_goldsrc.y << ' ' << npc.origin_goldsrc.z << ' '
            << npc.yaw_radians << ' '
            << (npc.following ? 1 : 0) << '\n';
        oss << "npcscript " << i << ' '
            << (npc.visible ? 1 : 0) << ' '
            << (npc.playing_script ? 1 : 0) << ' '
            << npc.sequence_time << ' '
            << (npc.has_script_move_target ? 1 : 0) << ' '
            << npc.script_move_target.x << ' ' << npc.script_move_target.y << ' ' << npc.script_move_target.z << ' '
            << npc.script_move_speed << ' '
            << (npc.has_script_target_yaw ? 1 : 0) << ' '
            << npc.script_target_yaw << ' '
            << npc.script_stuck_timer << ' '
            << std::quoted(npc.active_sequence_name) << ' '
            << std::quoted(npc.script_finish_target) << ' '
            << std::quoted(npc.pending_play_sequence) << '\n';
    }
    for (std::size_t i = 0; i < trigger_relays_.size(); ++i) {
        oss << "relay " << i << ' ' << (trigger_relays_[i].fired ? 1 : 0) << '\n';
    }
    for (std::size_t i = 0; i < path_nodes_.size(); ++i) {
        const auto& pn = path_nodes_[i];
        oss << "pathnode " << i << ' '
            << (pn.use_altpath ? 1 : 0) << ' '
            << (pn.fired_once ? 1 : 0) << ' '
            << pn.spawnflags << '\n';
    }
    for (const auto& [gname, gval] : global_states_) {
        if (!gname.empty()) {
            oss << "global " << gname << ' ' << gval << '\n';
        }
    }
    for (std::size_t i = 0; i < trigger_counters_.size(); ++i) {
        const auto& tc = trigger_counters_[i];
        oss << "counter " << i << ' ' << tc.current_count << ' ' << (tc.fired ? 1 : 0) << '\n';
    }
    for (std::size_t i = 0; i < multisources_.size(); ++i) {
        const auto& ms = multisources_[i];
        oss << "ms " << i << ' ' << ms.active_count << ' ' << (ms.active ? 1 : 0) << '\n';
    }
    for (std::size_t i = 0; i < scripted_sequences_.size(); ++i) {
        const auto& sq = scripted_sequences_[i];
        oss << "seq " << i << ' ' << (sq.fired ? 1 : 0) << ' ' << (sq.killed ? 1 : 0) << '\n';
    }
    for (const auto& pf : pending_fires_) {
        if (!pf.target.empty()) {
            oss << "pfire " << std::quoted(pf.target) << ' ' << pf.timer << ' ' << pf.trigger_state
                << ' ' << std::quoted(pf.caller_key) << '\n';
        }
    }
    oss << "suit " << (player_has_suit_ ? 1 : 0) << '\n';
    out += oss.str();
}

void WorldSimulation::deserialize_state(std::string_view data) {
    pending_fires_.clear();
    std::istringstream iss{std::string(data)};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        std::string tag;
        ls >> tag;
        if (tag == "ent") {
            i32 id = 0, st = 0, broken = 0, solid = 1, moving = 0, next_node = -1;
            f32 prog = 0.0f, ox = 0.0f, oy = 0.0f, oz = 0.0f, yaw = 0.0f, spd = 0.0f, wt = 0.0f, hp = 25.0f;
            if (ls >> id >> st >> prog >> broken >> solid >> moving >> ox >> oy >> oz >> yaw >> next_node >> spd >> wt >> hp) {
                if (st < 0 || st > 3 ||
                    !std::isfinite(prog) || !std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz) ||
                    !std::isfinite(yaw) || !std::isfinite(spd) || !std::isfinite(wt) || !std::isfinite(hp)) {
                    continue;
                }
                if (next_node < -1 || next_node >= static_cast<i32>(path_nodes_.size())) {
                    next_node = -1;
                    moving = 0;
                }
                int fired_once_v = 0;
                f32 charger_pool_v = 0.0f;
                int killed_v = 0;
                int active_v = 0;
                f32 cur_angle_v = 0.0f;
                const bool has_fired_once = static_cast<bool>(ls >> fired_once_v);
                const bool has_charger_pool = has_fired_once && static_cast<bool>(ls >> charger_pool_v);
                const bool has_killed = has_charger_pool && static_cast<bool>(ls >> killed_v);
                const bool has_active = has_killed && static_cast<bool>(ls >> active_v);
                const bool has_cur_angle = has_active && static_cast<bool>(ls >> cur_angle_v);
                for (auto& ent : entities_) {
                    if (ent.id != id) continue;
                    ent.state = static_cast<MoverState>(st);
                    ent.progress = (ent.kind == BrushEntityKind::Pendulum)
                                       ? std::clamp(prog, -1.0f, 1.0f)
                                       : std::clamp(prog, 0.0f, 1.0f);
                    ent.broken = (broken != 0);
                    ent.solid = (solid != 0);
                    ent.moving = (moving != 0);
                    ent.offset_g = {ox, oy, oz};
                    ent.cur_yaw_radians = yaw;
                    ent.next_node = next_node;
                    ent.cur_speed = std::max(0.0f, spd);
                    ent.wait_timer = std::max(0.0f, wt);
                    ent.health = hp;
                    if (has_fired_once) {
                        ent.fired_once = (fired_once_v != 0);
                    }
                    if (has_charger_pool && std::isfinite(charger_pool_v)) {
                        ent.charger_pool = std::max(0.0f, charger_pool_v);
                    }
                    if (has_killed) {
                        ent.killed = (killed_v != 0);
                    }
                    if (has_active) {
                        ent.active = (active_v != 0);
                    }
                    if (has_cur_angle && std::isfinite(cur_angle_v)) {
                        ent.cur_angle_deg = cur_angle_v;
                    }
                    ent.frame_delta = {};
                    ent.frame_yaw_delta = 0.0f;
                    ent.cooldown = 0.0f;
                    ent.charger_accum = 0.0f;
                    if (ent.broken || ent.killed || (ent.kind == BrushEntityKind::WallToggle && !ent.solid)) {
                        emit_collapsed_slice(ent);
                    } else {
                        emit_dirty_slice(ent);
                    }
                    break;
                }
            }
        } else if (tag == "pickup") {
            std::size_t idx = 0;
            f32 rt = 0.0f;
            if (ls >> idx >> rt && idx < pickups_.size() && std::isfinite(rt)) {
                auto& pk = pickups_[idx];
                pk.respawn_timer = std::max(0.0f, rt);
                if (!pk.base_vertices.empty()) {
                    DirtyVertexSlice slice{};
                    slice.first_vertex = pk.first_vertex;
                    slice.vertices = pk.base_vertices;
                    if (pk.respawn_timer > 0.0f) {
                        for (auto& v : slice.vertices) {
                            v.pos[0] = 0.0f; v.pos[1] = -99999.0f; v.pos[2] = 0.0f;
                        }
                    }
                    dirty_slices_.push_back(std::move(slice));
                }
            }
        } else if (tag == "npc") {
            std::size_t idx = 0;
            int alive = 1, st = 0;
            f32 hp = 40.0f, ox = 0.0f, oy = 0.0f, oz = 0.0f, yaw = 0.0f;
            if (ls >> idx >> alive >> st >> hp >> ox >> oy >> oz >> yaw && idx < npcs_.size()) {
                if (st < 0 || st > 3 ||
                    !std::isfinite(hp) || !std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz) || !std::isfinite(yaw)) {
                    continue;
                }
                int following_v = 0;
                const bool has_following = static_cast<bool>(ls >> following_v);
                auto& npc = npcs_[idx];
                npc.alive = (alive != 0);
                npc.state = static_cast<NpcState>(st);
                npc.health = hp;
                npc.origin_goldsrc = {ox, oy, oz};
                npc.yaw_radians = yaw;
                npc.attack_cooldown = 0.0f;
                if (has_following) {
                    npc.following = (following_v != 0);
                }
            }
        } else if (tag == "relay") {
            std::size_t idx = 0;
            int fired = 0;
            if (ls >> idx >> fired && idx < trigger_relays_.size()) {
                trigger_relays_[idx].fired = (fired != 0);
            }
        } else if (tag == "pathnode") {
            std::size_t idx = 0;
            int use_alt = 0, fired_once_v = 0;
            i32 sflags = 0;
            if (ls >> idx >> use_alt >> fired_once_v >> sflags && idx < path_nodes_.size()) {
                path_nodes_[idx].use_altpath = (use_alt != 0);
                path_nodes_[idx].fired_once = (fired_once_v != 0);
                path_nodes_[idx].spawnflags = sflags;
            }
        } else if (tag == "global") {
            std::string gname;
            int gval = 0;
            if (ls >> gname >> gval && !gname.empty()) {
                global_states_[to_lower(gname)] = gval;
            }
        } else if (tag == "counter") {
            std::size_t idx = 0;
            i32 cur = 0;
            int fired_v = 0;
            if (ls >> idx >> cur >> fired_v && idx < trigger_counters_.size()) {
                trigger_counters_[idx].current_count = std::max(0, cur);
                trigger_counters_[idx].fired = (fired_v != 0);
            }
        } else if (tag == "ms") {
            std::size_t idx = 0;
            i32 ac = 0;
            int act_v = 0;
            if (ls >> idx >> ac >> act_v && idx < multisources_.size()) {
                multisources_[idx].active_count = std::max(0, ac);
                multisources_[idx].active = (act_v != 0);
            }
        } else if (tag == "npcscript") {
            std::size_t idx = 0;
            int vis_v = 1, playing_v = 0, has_mt_v = 0, has_yaw_v = 0;
            f32 seq_t = 0.0f, mtx = 0.0f, mty = 0.0f, mtz = 0.0f, mspd = 85.0f, syaw = 0.0f, stuck_t = 0.0f;
            std::string active_seq, finish_tgt, pending_seq;
            if (ls >> idx >> vis_v >> playing_v >> seq_t >> has_mt_v >> mtx >> mty >> mtz >> mspd >> has_yaw_v >> syaw >> stuck_t
                   >> std::quoted(active_seq) >> std::quoted(finish_tgt) >> std::quoted(pending_seq) &&
                idx < npcs_.size()) {
                if (std::isfinite(seq_t) && std::isfinite(mtx) && std::isfinite(mty) && std::isfinite(mtz) &&
                    std::isfinite(mspd) && std::isfinite(syaw) && std::isfinite(stuck_t)) {
                    auto& npc = npcs_[idx];
                    npc.visible = (vis_v != 0);
                    npc.playing_script = (playing_v != 0);
                    npc.sequence_time = std::max(0.0f, seq_t);
                    npc.has_script_move_target = (has_mt_v != 0);
                    npc.script_move_target = {mtx, mty, mtz};
                    npc.script_move_speed = std::max(0.0f, mspd);
                    npc.has_script_target_yaw = (has_yaw_v != 0);
                    npc.script_target_yaw = syaw;
                    npc.script_stuck_timer = std::max(0.0f, stuck_t);
                    npc.active_sequence_name = std::move(active_seq);
                    npc.script_finish_target = std::move(finish_tgt);
                    npc.pending_play_sequence = std::move(pending_seq);
                }
            }
        } else if (tag == "seq") {
            std::size_t idx = 0;
            int fired_v = 0, killed_v = 0;
            if (ls >> idx >> fired_v >> killed_v && idx < scripted_sequences_.size()) {
                scripted_sequences_[idx].fired = (fired_v != 0);
                scripted_sequences_[idx].killed = (killed_v != 0);
            }
        } else if (tag == "pfire") {
            std::string tgt;
            f32 tmr = 0.0f;
            int tstate = 2;
            std::string ckey;
            if (ls >> std::quoted(tgt) >> tmr >> tstate && std::isfinite(tmr) && !tgt.empty()) {
                ls >> std::quoted(ckey);
                pending_fires_.push_back({std::move(tgt), std::max(0.0f, tmr), std::clamp(tstate, 0, 2), std::move(ckey)});
            }
        } else if (tag == "suit") {
            int has_suit_v = 0;
            if (ls >> has_suit_v) {
                player_has_suit_ = (has_suit_v != 0);
            }
        }
    }
}

std::vector<ReplicatedBrushState> WorldSimulation::export_replicated_states() const {
    std::vector<ReplicatedBrushState> out;
    out.reserve(entities_.size());
    for (std::size_t i = 0; i < entities_.size(); ++i) {
        const auto& b = entities_[i];
        if (b.kind == BrushEntityKind::Door ||
            b.kind == BrushEntityKind::DoorRotating ||
            b.kind == BrushEntityKind::Button ||
            b.kind == BrushEntityKind::MomentaryRotButton ||
            b.kind == BrushEntityKind::MomentaryDoor ||
            b.kind == BrushEntityKind::RotButton ||
            b.kind == BrushEntityKind::Breakable ||
            b.kind == BrushEntityKind::Platform) {
            ReplicatedBrushState st{};
            st.entity_index = static_cast<u16>(i);
            st.state = static_cast<u8>(b.state);
            st.broken = b.broken;
            st.progress = std::clamp(b.progress, 0.0f, 1.0f);
            out.push_back(st);
        }
    }
    return out;
}

void WorldSimulation::apply_replicated_states(std::span<const ReplicatedBrushState> states) {
    for (const auto& st : states) {
        if (st.entity_index >= entities_.size()) continue;
        if (st.state > 3u) continue;
        const f32 prog = std::isfinite(st.progress) ? std::clamp(st.progress, 0.0f, 1.0f) : 0.0f;
        auto& b = entities_[st.entity_index];
        const bool broken_changed = (b.broken != st.broken);
        const bool prog_changed = std::abs(b.progress - prog) > 0.005f;
        const bool state_changed = (static_cast<u8>(b.state) != st.state);
        if (!broken_changed && !prog_changed && !state_changed) continue;
        b.state = static_cast<MoverState>(st.state);
        b.broken = st.broken;
        b.progress = prog;
        if (b.broken) {
            b.solid = false;
            emit_collapsed_slice(b);
        } else {
            if (b.kind == BrushEntityKind::Breakable) {
                b.solid = true;
            }
            emit_dirty_slice(b);
        }
    }
}

} // namespace gsr::world
