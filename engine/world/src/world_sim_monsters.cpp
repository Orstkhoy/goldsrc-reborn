// Monsters and NPCs: what each monster_* class is, how it sees, moves and fights.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <istream>
#include <optional>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace gsr::world::sim_detail {

namespace {

constexpr i32 kHitsMonsterClip = 4;
constexpr i32 kTurretAutoActivate = 32;
constexpr i32 kTurretStartInactive = 64;

void apply_npc_keys(NpcEntity& npc, const formats::BspEntityData& ent, i32 flags);

// The Ichthyosaur, the Apache and the Osprey. Returns false for everybody else.
bool set_up_flyer(NpcEntity& npc, const std::string& cls, i32 flags) {
    if (cls == "monster_ichthyosaur") {
        npc.model_path = "models/icky.mdl";
        npc.kind = NpcKind::Leech; // Moves like one, only larger
        npc.airborne = true;
        npc.max_health = 200.0f; npc.move_speed = 200.0f;
        npc.attack_range = 96.0f; npc.attack_damage = 35.0f; npc.aggro_range = 2048.0f;
        npc.radius = 32.0f; npc.height = 64.0f;
        npc.origin_goldsrc.z -= 32.0f; // Its origin is in its middle
        npc.model_offset_z = 32.0f;
        npc.sound_attack = "ichy/ichy_bite1.wav";
        npc.sound_pain = "ichy/ichy_pain2.wav";
        npc.sound_die = "ichy/ichy_die2.wav";
        return true;
    }
    if (cls != "monster_apache" && cls != "monster_osprey") return false;
    const bool apache = cls == "monster_apache";
    npc.model_path = apache ? "models/apache.mdl" : "models/osprey.mdl";
    npc.kind = apache ? NpcKind::Apache : NpcKind::Osprey;
    npc.airborne = true;
    npc.active = (flags & (apache ? 4 | 64 : 64)) == 0; // Otherwise it waits for its trigger
    npc.max_health = apache ? 250.0f : 400.0f; npc.move_speed = 400.0f;
    npc.attack_damage = 8.0f; npc.aggro_range = 4096.0f;
    npc.radius = apache ? 64.0f : 100.0f; npc.height = 100.0f;
    npc.origin_goldsrc.z -= npc.height; // Its origin is at its top
    npc.model_offset_z = npc.height;
    npc.sound_use = apache ? "apache/ap_rotor2.wav" : "apache/ap_rotor4.wav";
    npc.sound_attack = "turret/tu_fire1.wav";
    npc.sound_pain = "weapons/ric1.wav";
    npc.sound_die = "weapons/mortarhit.wav";
    return true;
}

} // namespace

// Of the hostile characters, these fight each other. Everybody else only minds the player and the player's friends.
enum class Side : u8 { None, Military, Alien };

static Side side_of(const NpcEntity& npc) noexcept {
    if (npc.faction != NpcFaction::Hostile) return Side::None;
    if (npc.is_soldier || npc.kind == NpcKind::Turret || npc.classname == "monster_human_assassin") return Side::Military;
    constexpr std::array kAliens{"monster_headcrab", "monster_babycrab", "monster_zombie", "monster_houndeye", "monster_bullchicken",
                                 "monster_alien_slave", "monster_vortigaunt", "monster_alien_grunt", "monster_alien_controller", "monster_gargantua"};
    return std::find(kAliens.begin(), kAliens.end(), npc.classname) != kAliens.end() ? Side::Alien : Side::None;
}

bool are_enemies(const NpcEntity& a, const NpcEntity& b) noexcept {
    if (a.faction != b.faction) return true;
    const Side side = side_of(a), other = side_of(b);
    return side != Side::None && other != Side::None && side != other;
}

std::optional<NpcEntity> make_npc(const formats::BspEntityData& ent, i32 id) {
    const std::string& cls = ent.classname;
    Vec3 org_g{};
    if (!parse_vec3(get_kv_str(ent.kv, "origin"), org_g)) return std::nullopt;

    NpcEntity npc{};
    npc.id = id;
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

    const i32 flags = static_cast<i32>(get_kv_float(ent.kv, "spawnflags", 0.0f));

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
        npc.attack_range = 768.0f; npc.attack_damage = 8.0f; npc.aggro_range = 768.0f;
        npc.sound_attack = "barney/ba_attack2.wav";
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
        npc.view_cone = 0.5f;
        npc.model_path = cls == "monster_babycrab" ? "models/baby_headcrab.mdl" : "models/headcrab.mdl";
        npc.faction = NpcFaction::Hostile;
        npc.max_health = 20.0f; npc.move_speed = 120.0f;
        npc.attack_range = 56.0f; npc.attack_damage = 10.0f;
        npc.radius = 14.0f; npc.height = 24.0f;
        npc.sound_attack = "headcrab/hc_attack1.wav";
        npc.sound_pain = "headcrab/hc_pain1.wav";
        npc.sound_die = "headcrab/hc_die1.wav";
    } else if (cls == "monster_zombie") {
        npc.view_cone = 0.5f;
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
        npc.view_cone = 0.5f;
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
    } else if (cls == "monster_alien_slave" || cls == "monster_vortigaunt") {
        npc.model_path = "models/islave.mdl";
        npc.faction = NpcFaction::Hostile;
        npc.max_health = 45.0f; npc.move_speed = 115.0f;
        npc.attack_range = 320.0f; npc.attack_damage = 12.0f;
        npc.height = 68.0f;
        npc.sound_attack = "aslave/slv_zap1.wav";
        npc.sound_pain = "aslave/slv_pain1.wav";
        npc.sound_die = "aslave/slv_die1.wav";
    } else if (cls == "monster_alien_grunt") {
        npc.view_cone = 0.2f;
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
        npc.model_path = cls == "monster_sentry" ? "models/sentry.mdl" : cls == "monster_miniturret" ? "models/miniturret.mdl" : "models/turret.mdl";
        npc.faction = NpcFaction::Hostile;
        npc.max_health = 50.0f; npc.move_speed = 0.0f;
        npc.attack_range = 512.0f; npc.attack_damage = 6.0f;
        npc.height = 48.0f;
        npc.sound_attack = "turret/tu_fire1.wav";
        npc.sound_pain = "turret/tu_ping.wav";
        npc.sound_die = "turret/tu_die.wav";
        npc.kind = NpcKind::Turret;
        // Waits for its trigger, unless the map says otherwise
        npc.active = (flags & kTurretAutoActivate) != 0 && (flags & kTurretStartInactive) == 0;
        if (get_kv_float(ent.kv, "orientation", 0.0f) == 1.0f) { // Hangs from the ceiling
            npc.airborne = true;
            npc.origin_goldsrc.z -= npc.height;
            npc.model_offset_z = npc.height;
        }
    } else if (cls == "monster_tripmine") {
        npc.model_path = "models/v_tripmine.mdl";
        npc.active_sequence_name = "world";
        npc.kind = NpcKind::Tripmine;
        npc.faction = NpcFaction::Hostile;
        npc.airborne = true;
        npc.active = false;
        npc.max_health = 1.0f; npc.move_speed = 0.0f;
        npc.radius = 8.0f; npc.height = 16.0f;
        npc.origin_goldsrc.z -= 8.0f;
        npc.model_offset_z = 8.0f;
        npc.ai_timer = (flags & 1) != 0 ? 1.0f : 2.5f; // Until the laser is on
        const f32 pitch = angles_v.x * math::kPi / 180.0f; // Up is positive here
        npc.aim_goldsrc = {std::cos(pitch) * std::cos(npc.yaw_radians), std::cos(pitch) * std::sin(npc.yaw_radians), std::sin(pitch)};
        npc.sound_use = "weapons/mine_activate.wav";
        npc.sound_die = "weapons/explode3.wav";
    } else if (cls == "monster_barnacle") {
        npc.model_path = "models/barnacle.mdl";
        npc.kind = NpcKind::Barnacle;
        npc.faction = NpcFaction::Hostile;
        npc.airborne = true;
        npc.max_health = 25.0f; npc.move_speed = 0.0f;
        npc.attack_damage = 1000.0f;
        npc.height = 32.0f;
        npc.origin_goldsrc.z -= npc.height; // Its origin is on the ceiling
        npc.model_offset_z = npc.height;
        npc.sound_use = "barnacle/bcl_alert2.wav";
        npc.sound_follow = "barnacle/bcl_chew1.wav";
        npc.sound_attack = "barnacle/bcl_bite3.wav";
        npc.sound_pain = "barnacle/bcl_chew2.wav";
        npc.sound_die = "barnacle/bcl_die1.wav";
    } else if (cls == "monster_tentacle") {
        npc.model_path = "models/tentacle2.mdl";
        npc.kind = NpcKind::Tentacle;
        npc.faction = NpcFaction::Hostile;
        npc.airborne = true;
        npc.max_health = 75.0f; npc.move_speed = 0.0f;
        npc.attack_damage = 200.0f;
        npc.radius = 32.0f; npc.height = kTentacleHeight;
        npc.enemy_last_seen = {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + kTentacleHeight}; // Stands upright at first
        npc.reach = 336.0f;
        npc.sound_use = "tentacle/te_alert1.wav";
        npc.sound_attack = "tentacle/te_strike1.wav";
        npc.sound_pain = "tentacle/te_roar1.wav";
        npc.sound_die = "tentacle/te_death2.wav";
    } else if (cls == "monster_bigmomma") {
        npc.model_path = "models/big_mom.mdl";
        npc.kind = NpcKind::BigMomma;
        npc.faction = NpcFaction::Hostile;
        npc.max_health = 150.0f; npc.move_speed = 130.0f;
        npc.attack_range = 140.0f; npc.attack_damage = 50.0f; npc.aggro_range = 2048.0f;
        npc.radius = 40.0f; npc.height = 160.0f;
        npc.sound_use = "gonarch/gon_sack1.wav";
        npc.sound_attack = "gonarch/gon_attack1.wav";
        npc.sound_pain = "gonarch/gon_pain2.wav";
        npc.sound_die = "gonarch/gon_die1.wav";
    } else if (cls == "monster_nihilanth") {
        npc.model_path = "models/nihilanth.mdl";
        npc.kind = NpcKind::Nihilanth;
        npc.faction = NpcFaction::Hostile;
        npc.airborne = true;
        npc.max_health = 800.0f; npc.move_speed = 160.0f;
        npc.attack_range = 4096.0f; npc.attack_damage = 30.0f; npc.aggro_range = 4096.0f;
        npc.radius = 64.0f; npc.height = 192.0f;
        npc.sound_attack = "x/x_attack1.wav";
        npc.sound_pain = "x/x_pain1.wav";
        npc.sound_die = "x/x_die1.wav";
    } else if (cls == "monster_leech") {
        npc.model_path = "models/leech.mdl";
        npc.kind = NpcKind::Leech;
        npc.faction = NpcFaction::Hostile;
        npc.airborne = true;
        npc.max_health = 2.0f; npc.move_speed = 130.0f;
        npc.attack_range = 40.0f; npc.attack_damage = 2.0f;
        npc.radius = 6.0f; npc.height = 6.0f;
        npc.sound_attack = "leech/leech_bite1.wav";
        npc.sound_pain = "leech/leech_bite2.wav";
        npc.sound_die = "leech/leech_bite3.wav";
    } else if (set_up_flyer(npc, cls, flags)) {
        npc.faction = NpcFaction::Hostile;
    } else if (cls == "monster_alien_controller") {
        npc.model_path = "models/controller.mdl";
        npc.kind = NpcKind::Controller;
        npc.faction = NpcFaction::Hostile;
        npc.airborne = true;
        npc.max_health = 60.0f; npc.move_speed = 180.0f;
        npc.attack_range = 1024.0f; npc.attack_damage = 4.0f; npc.aggro_range = 1280.0f;
        npc.height = 64.0f;
        npc.sound_attack = "controller/con_attack1.wav";
        npc.sound_pain = "controller/con_pain1.wav";
        npc.sound_die = "controller/con_die1.wav";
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

    if (!recognized) return std::nullopt;
    apply_npc_keys(npc, ent, flags);
    return npc;
}

namespace {

// The keys that every NPC can have, whatever its class is
void apply_npc_keys(NpcEntity& npc, const formats::BspEntityData& ent, i32 flags) {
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
    npc.spawn_keys = ent.kv;
    npc.trigger_target = to_lower(get_kv_str(ent.kv, "triggertarget"));
    if (npc.trigger_target.empty()) npc.trigger_target = to_lower(get_kv_str(ent.kv, "TriggerTarget"));
    npc.trigger_condition = static_cast<i32>(
        get_kv_float(ent.kv, "triggercondition", get_kv_float(ent.kv, "TriggerCondition", 0.0f)));
    npc.spawn_origin_goldsrc = npc.origin_goldsrc;
    npc.hits_monsterclip = (flags & kHitsMonsterClip) != 0;
    if (npc.classname == "monster_human_grunt" || npc.classname == "monster_grunt_repel") set_up_soldier(npc);
    if (npc.kind != NpcKind::Walker) npc.view_cone = -1.0f;
    if (npc.kind == NpcKind::Apache || npc.kind == NpcKind::Osprey) {
        npc.hits_monsterclip = false;           // The flag means something else for them,
        npc.path_start = std::exchange(npc.target, {}); // and so does `target`
    }
    static constexpr std::array kWithHands{"monster_scientist", "monster_barney", "monster_zombie", "monster_human_grunt", "monster_grunt_repel",
                                           "monster_human_assassin", "monster_alien_slave", "monster_vortigaunt"};
    npc.opens_doors = std::find(kWithHands.begin(), kWithHands.end(), npc.classname) != kWithHands.end();
    npc.ai_flags = flags & (kNpcPrisoner | kNpcWaitForScript);
    if (npc.kind == NpcKind::Walker || npc.kind == NpcKind::Leech || npc.kind == NpcKind::Controller) {
        npc.ai_flags |= flags & (kNpcWaitTillSeen | kNpcWaitUntilProvoked);
    }
    const std::string model_low = to_lower(npc.model_path);
    const std::string td_str = get_kv_str(ent.kv, "takedamage");
    if (npc.classname == "monster_gman" ||
        (npc.classname == "monster_generic" &&
         (model_low.find("holo") != std::string::npos || npc.rendermode != 0 || td_str == "0"))) {
        npc.invulnerable = true;
    }
}

} // namespace

} // namespace gsr::world::sim_detail

namespace gsr::world {

using namespace sim_detail;

namespace {

constexpr f32 kPlayerViewCone = 0.5f;       // Cosine of half the field of view
constexpr f32 kScientistHealth = 25.0f;     // What one injection gives
constexpr f32 kScientistHealSeconds = 60.0f;
constexpr i32 kPistolInHolster = 0;         // Parts of barney.mdl
constexpr i32 kPistolInHand = 1;
constexpr f32 kPistolOutSeconds = 3.0f;     // He keeps it in his hand after the last enemy
constexpr f32 kTripmineRange = 2048.0f;
constexpr f32 kTripmineDamage = 150.0f;
constexpr f32 kTripmineRadius = 375.0f;
constexpr f32 kTonguePullSpeed = 80.0f;     // Units per second, up and down
constexpr f32 kBarnacleMouth = 52.0f;       // The prey's neck is this close to the ceiling when its head is in the mouth
constexpr f32 kBarnacleChewSeconds = 10.0f; // Until a monster in its mouth is dead
constexpr f32 kEffectSeconds = 0.1f;        // Lasers and tongues are drawn again this often

// Does the line from `a` to `b` touch the box?
bool line_touches_box(Vec3 a, Vec3 b, Vec3 mins, Vec3 maxs) noexcept {
    f32 enter = 0.0f, leave = 1.0f;
    const auto clip = [&](f32 from, f32 to, f32 lo, f32 hi) {
        const f32 d = to - from;
        if (std::abs(d) < 1e-6f) return from >= lo && from <= hi;
        const f32 t0 = (lo - from) / d, t1 = (hi - from) / d;
        enter = std::max(enter, std::min(t0, t1));
        leave = std::min(leave, std::max(t0, t1));
        return enter <= leave;
    };
    return clip(a.x, b.x, mins.x, maxs.x) && clip(a.y, b.y, mins.y, maxs.y) && clip(a.z, b.z, mins.z, maxs.z);
}

void npc_box(const NpcEntity& npc, Vec3& mins, Vec3& maxs) noexcept {
    mins = {npc.origin_goldsrc.x - npc.radius, npc.origin_goldsrc.y - npc.radius, npc.origin_goldsrc.z};
    maxs = {npc.origin_goldsrc.x + npc.radius, npc.origin_goldsrc.y + npc.radius, npc.origin_goldsrc.z + npc.height};
}

WorldFxEvent beam(Vec3 from, Vec3 to, f32 seconds, u8 r, u8 g, u8 b) {
    WorldFxEvent fx{};
    fx.kind = WorldFxKind::Beam;
    fx.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(from);
    fx.end_position_yup = physics::BspCollisionWorld::goldsrc_to_yup(to);
    fx.duration = seconds;
    fx.color_r = r;
    fx.color_g = g;
    fx.color_b = b;
    return fx;
}

} // namespace

// ----------------------------------------------------------------------------------------------------------------
// Senses
// ----------------------------------------------------------------------------------------------------------------

bool WorldSimulation::find_npc_enemy(i32 id, const NpcFrame& f, NpcEnemy& out) const noexcept {
    if (id == kNpcEnemyPlayer) {
        if (player_health_ <= 0.0f) return false;
        out = {id, f.player, 16.0f};
        return true;
    }
    for (const auto& npc : npcs_) {
        if (npc.id != id) continue;
        if (!npc.alive || !npc.visible || npc.invulnerable) return false;
        if (npc.kind == NpcKind::Turret && !npc.active) return false; // Nobody minds a turret that is switched off
        out = {id, npc_middle(npc), npc.radius};
        return true;
    }
    return false;
}

// Walls block the view. Other NPCs do not.
bool WorldSimulation::npc_sees(const NpcEntity& npc, const NpcEnemy& enemy, const NpcFrame& f) const noexcept {
    const Vec3 eye{npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.75f};
    return is_free_view(eye, enemy.pos, npc_solid_id(npc), f, npc_solid_id(enemy.id)) ||
           (enemy.id == kNpcEnemyPlayer && is_free_view(eye, f.player_eye, npc_solid_id(npc), f));
}

bool WorldSimulation::is_free_view(Vec3 from, Vec3 to, i32 ignored, const NpcFrame& f, i32 target) const noexcept {
    if (f.collision == nullptr) return true;
    for (int i = 0; i < 4; ++i) {
        const auto tr = f.collision->trace_hull_ignoring(from, to, 0u, ignored);
        if (tr.start_solid || tr.all_solid) return false;
        if (tr.fraction >= 0.999f || (target != 0 && tr.hit_entity_id == target)) return true;
        if (tr.hit_entity_id > npc_solid_id(0)) return false;
        ignored = tr.hit_entity_id;
        from = tr.end_pos;
    }
    return false;
}

// Who hears something turns around and looks.
void WorldSimulation::listen(NpcEntity& npc) {
    if (npc.enemy_id >= 0 || npc.move_speed <= 0.0f || npc.airborne || !npc.active_sequence_name.empty() || npc.ai_flags != 0) return;
    for (const auto& noise : noises_) {
        const Vec3 d = math::sub(noise.pos, npc_middle(npc));
        const f32 distance = math::length(d);
        if (distance > noise.radius || distance < 48.0f) continue; // His own steps and shots
        npc.yaw_radians = std::atan2(d.y, d.x);
    }
}

bool WorldSimulation::is_near_player(const NpcEntity& npc, const NpcFrame& f) const noexcept {
    const f32 distance = math::length(math::sub(npc_middle(npc), f.player));
    return distance < 768.0f || (distance < 3000.0f && is_free_view(f.player_eye, npc_middle(npc), 0, f, npc_solid_id(npc)));
}

// Ten times a second: takes the closest enemy that the NPC sees.
void WorldSimulation::look_for_enemy(NpcEntity& npc, const NpcFrame& f) {
    npc.look_timer -= f.dt;
    if (npc.look_timer > 0.0f) return;
    npc.look_timer = 0.1f + 0.01f * static_cast<f32>(npc.id % 5); // Not all NPCs in the same frame
    npc.sees_enemy = false;
    if ((npc.ai_flags & (kNpcPrisoner | kNpcWaitForScript)) != 0) return;
    if (npc.faction == NpcFaction::Hostile) listen(npc);

    f32 best = npc.aggro_range;
    const auto consider = [&](i32 id) {
        NpcEnemy enemy{};
        if (!find_npc_enemy(id, f, enemy)) return false;
        const Vec3 d = math::sub(enemy.pos, npc_middle(npc));
        const f32 dist = math::length(d);
        const f32 ahead = std::cos(npc.yaw_radians) * d.x + std::sin(npc.yaw_radians) * d.y;
        const bool in_view = npc.enemy_id == id || npc.view_cone <= -1.0f || ahead >= npc.view_cone * std::hypot(d.x, d.y); // Nobody loses an enemy by turning
        if (dist > best || !in_view || !npc_sees(npc, enemy, f)) return false;
        best = dist;
        npc.enemy_id = id;
        npc.sees_enemy = true;
        return true;
    };
    if (npc.faction == NpcFaction::Hostile && (npc.ai_flags & kNpcWaitUntilProvoked) == 0) {
        const Vec3 to_npc = math::normalize(math::sub(npc_middle(npc), f.player_eye));
        const bool player_looks = math::dot(to_npc, f.player_look) >= kPlayerViewCone;
        if (((npc.ai_flags & kNpcWaitTillSeen) == 0 || player_looks) && consider(kNpcEnemyPlayer)) {
            npc.ai_flags &= ~kNpcWaitTillSeen;
            fire_npc_condition(npc, 1);
        }
    }
    if ((npc.ai_flags & kNpcWaitTillSeen) != 0) return;
    std::optional<bool> player_is_near; // Soldiers and aliens wait with their fight until the player can see it
    for (const auto& other : npcs_) {
        const bool fights = other.kind != NpcKind::Tripmine && other.classname != "monster_generic";
        if (!are_enemies(npc, other) || !fights || other.script_index >= 0 || (other.ai_flags & kNpcPrisoner) != 0) continue;
        if (other.faction == npc.faction && npc.enemy_id != other.id) {
            if (!player_is_near) player_is_near = is_near_player(npc, f);
            if (!*player_is_near) continue;
        }
        (void)consider(other.id);
    }
}

bool WorldSimulation::is_in_water(Vec3 p, const NpcFrame& f) const noexcept {
    for (const auto& w : water_volumes_) {
        if (aabb_overlaps(p, p, w.mins_goldsrc, w.maxs_goldsrc)) return true;
    }
    if (f.collision == nullptr) return false;
    const i32 contents = f.collision->point_contents(p, 0u);
    return contents == physics::kContentsWater || contents == physics::kContentsSlime || contents == physics::kContentsLava;
}

void WorldSimulation::hurt_npc_enemy(const NpcEntity& npc, f32 damage) {
    if (npc.enemy_id == kNpcEnemyPlayer) damage_events_.push_back({damage, false});
    else (void)damage_npc(npc.enemy_id, damage, npc.id);
}

void WorldSimulation::play_npc_sound(const NpcEntity& npc, const std::string& sound, f32 volume) {
    if (sound.empty()) return;
    sound_events_.push_back({sound, physics::BspCollisionWorld::goldsrc_to_yup(npc.origin_goldsrc), volume, 1.0f, true});
}

// ----------------------------------------------------------------------------------------------------------------
// NPCs on the ground
// ----------------------------------------------------------------------------------------------------------------

// Monsters that walk or stand, and turrets.
void WorldSimulation::step_npc_combat(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    if (!npc.active) return;
    look_for_enemy(npc, f);
    NpcEnemy enemy{};
    if (npc.enemy_id >= 0 && !find_npc_enemy(npc.enemy_id, f, enemy)) npc.enemy_id = -1;
    if (npc.enemy_id < 0) {
        npc.sees_enemy = false;
        return;
    }
    if (npc.sees_enemy) {
        npc.enemy_last_seen = enemy.pos;
        npc.enemy_memory = kEnemyMemorySeconds;
    } else {
        npc.enemy_memory -= f.dt;
        if (npc.enemy_memory <= 0.0f) {
            npc.enemy_id = -1;
            return;
        }
    }

    const Vec3 d = math::sub(npc.enemy_last_seen, npc_middle(npc));
    const f32 dist_xy = std::sqrt(d.x * d.x + d.y * d.y);
    if (dist_xy > 1.0f) npc.yaw_radians = std::atan2(d.y, d.x);
    if (npc.sees_enemy && math::length(d) <= npc.attack_range) {
        npc.state = NpcState::Attack;
        if (npc.attack_cooldown <= 0.0f && npc_sees(npc, enemy, f)) {
            npc.attack_cooldown = 1.15f;
            play_npc_sound(npc, npc.sound_attack.empty() ? "player/pl_pain2.wav" : npc.sound_attack, 0.85f);
            hurt_npc_enemy(npc, npc.attack_damage);
        }
        return;
    }
    const f32 stop = npc.sees_enemy ? npc.radius + enemy.radius + 4.0f : 8.0f;
    if (npc.move_speed > 0.0f && dist_xy > stop + 2.0f) {
        npc.state = NpcState::Chase;
        npc.moving = true;
        npc.running = true;
        walk_npc(npc, feet_below(npc.enemy_last_seen), std::min(npc_speed(npc, true) * f.dt, dist_xy - stop), f);
    } else if (!npc.sees_enemy) {
        npc.enemy_id = -1; // Nobody is where the enemy was
    }
}

void WorldSimulation::step_npc_friend(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    if (npc.classname == "monster_barney") {
        look_for_enemy(npc, f);
        npc.enemy_memory = std::max(0.0f, npc.enemy_memory - f.dt);
        if (npc.enemy_memory <= 0.0f) npc.body = kPistolInHolster;
        NpcEnemy enemy{};
        if (npc.sees_enemy && find_npc_enemy(npc.enemy_id, f, enemy)) {
            npc.state = NpcState::Attack;
            npc.body = kPistolInHand;
            npc.enemy_memory = kPistolOutSeconds;
            npc.yaw_radians = std::atan2(enemy.pos.y - npc.origin_goldsrc.y, enemy.pos.x - npc.origin_goldsrc.x);
            if (npc.attack_cooldown <= 0.0f && npc_sees(npc, enemy, f)) {
                npc.attack_cooldown = 0.6f;
                play_npc_sound(npc, npc.sound_attack, 0.85f);
                hurt_npc_enemy(npc, npc.attack_damage);
            }
            return;
        }
    }

    const f32 dx = f.player.x - npc.origin_goldsrc.x;
    const f32 dy = f.player.y - npc.origin_goldsrc.y;
    const f32 dist_xy = std::sqrt(dx * dx + dy * dy);
    const f32 dist = math::length(math::sub(f.player, npc_middle(npc)));
    if (npc.classname == "monster_scientist") {
        npc.ai_timer = std::max(0.0f, npc.ai_timer - f.dt);
        // Like in Half-Life, only a scientist who follows the player helps, and only when it is serious
        if (npc.following && npc.ai_timer <= 0.0f && player_health_ > 0.0f && player_health_ <= 50.0f && dist <= 100.0f) {
            npc.ai_timer = kScientistHealSeconds;
            npc.yaw_radians = std::atan2(dy, dx);
            pickup_events_.push_back({PickupKind::Health, WeaponId::Handgun9mm, static_cast<int>(kScientistHealth)});
            play_npc_sound(npc, "scientist/heal1.wav", 0.9f);
            play_npc_script(npc, "give_shot", 0);
            return;
        }
    }
    if (npc.following) {
        if (dist_xy <= 4.0f) return;
        npc.yaw_radians = std::atan2(dy, dx);
        if (npc.move_speed > 0.0f && dist_xy > 72.0f && dist_xy < 640.0f) {
            npc.state = NpcState::Chase;
            npc.moving = true;
            npc.running = dist_xy > (npc.running ? 190.0f : 270.0f); // Walks the last part, and does not fall behind
            walk_npc(npc, feet_below(f.player), std::min(npc_speed(npc, npc.running) * f.dt, dist_xy - 64.0f), f);
        }
    } else if (npc.active_sequence_name.empty() && npc.classname != "monster_sitting_scientist" && dist <= 256.0f && dist_xy > 4.0f) {
        npc.yaw_radians = std::atan2(dy, dx);
    }
}

// ----------------------------------------------------------------------------------------------------------------
// monster_tripmine
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::explode_tripmine(NpcEntity& npc) {
    npc.alive = false;
    npc.visible = false;
    npc.health = 0.0f;
    npc.state = NpcState::Dead;
    WorldFxEvent fx{};
    fx.kind = WorldFxKind::Explosion; // The runtime hurts everybody around it, and that sets off the next mine
    fx.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(npc_middle(npc));
    fx.magnitude = kTripmineDamage;
    fx.radius = kTripmineRadius;
    fx.duration = 0.5f;
    fx_events_.push_back(fx);
}

void WorldSimulation::step_tripmine(NpcEntity& npc, const NpcFrame& f) {
    const Vec3 start = math::add(npc_middle(npc), scaled(npc.aim_goldsrc, 3.0f));
    f32 length = kTripmineRange;
    if (f.collision != nullptr) {
        const Vec3 end = math::add(start, scaled(npc.aim_goldsrc, kTripmineRange));
        length *= f.collision->trace_hull_ignoring(start, end, 0u, npc_solid_id(npc.id)).fraction;
    }
    if (!npc.active) {
        npc.ai_timer -= f.dt;
        if (npc.ai_timer > 0.0f) return;
        npc.active = true;
        npc.reach = length;
        npc.ai_timer = 0.0f;
        play_npc_sound(npc, npc.sound_use, 0.78f);
    }
    const Vec3 end = math::add(start, scaled(npc.aim_goldsrc, npc.reach));
    bool crossed = std::abs(length - npc.reach) > 1.0f || // Something solid moved into the laser, or out of it
                   (player_health_ > 0.0f && line_touches_box(start, end, f.player_min, f.player_max));
    for (const auto& other : npcs_) {
        if (crossed) break;
        if (&other == &npc || !other.alive || !other.visible || other.kind == NpcKind::Tripmine) continue;
        Vec3 mins{}, maxs{};
        npc_box(other, mins, maxs);
        crossed = line_touches_box(start, end, mins, maxs);
    }
    if (crossed) {
        explode_tripmine(npc);
        return;
    }
    npc.ai_timer -= f.dt;
    if (npc.ai_timer <= 0.0f) {
        npc.ai_timer = kEffectSeconds;
        fx_events_.push_back(beam(start, end, kEffectSeconds * 1.5f, 20, 224, 245));
    }
}

// ----------------------------------------------------------------------------------------------------------------
// monster_barnacle
// ----------------------------------------------------------------------------------------------------------------

bool WorldSimulation::player_is_held() const noexcept {
    return std::any_of(npcs_.begin(), npcs_.end(), [](const NpcEntity& npc) {
        return npc.kind == NpcKind::Barnacle && npc.alive && npc.prey_id == kNpcEnemyPlayer;
    });
}

void WorldSimulation::step_barnacle(NpcEntity& npc, const NpcFrame& f) {
    const Vec3 mouth = npc.origin_goldsrc;
    const f32 ceiling = mouth.z + npc.height;
    const auto draw_tongue = [&](f32 end_z) {
        npc.look_timer -= f.dt;
        if (npc.look_timer > 0.0f) return;
        npc.look_timer = kEffectSeconds;
        fx_events_.push_back(beam(mouth, {mouth.x, mouth.y, end_z}, kEffectSeconds * 1.5f, 150, 60, 50));
    };
    npc.state = NpcState::Idle;

    if (npc.prey_id < 0) {
        f32 floor_dist = 512.0f;
        if (f.collision != nullptr) {
            const auto tr = f.collision->trace_hull_ignoring(mouth, {mouth.x, mouth.y, mouth.z - 2048.0f}, 0u, npc_solid_id(npc.id));
            floor_dist = mouth.z - tr.end_pos.z;
        }
        npc.reach = std::min(npc.reach + kTonguePullSpeed * f.dt, floor_dist);
        const Vec3 tongue_min{mouth.x - 8.0f, mouth.y - 8.0f, mouth.z - npc.reach};
        const Vec3 tongue_max{mouth.x + 8.0f, mouth.y + 8.0f, mouth.z};
        if (player_health_ > 0.0f && !player_is_held() && aabb_overlaps(f.player_min, f.player_max, tongue_min, tongue_max)) {
            npc.prey_id = kNpcEnemyPlayer;
        }
        for (const auto& other : npcs_) {
            if (npc.prey_id >= 0) break;
            const bool fits = other.kind == NpcKind::Walker && other.radius <= 18.0f && other.height <= 80.0f;
            if (!fits || !other.alive || !other.visible || other.invulnerable || other.held || other.script_index >= 0) continue;
            Vec3 mins{}, maxs{};
            npc_box(other, mins, maxs);
            if (aabb_overlaps(mins, maxs, tongue_min, tongue_max)) npc.prey_id = other.id;
        }
        if (npc.prey_id >= 0) {
            npc.ai_phase = 0;
            play_npc_sound(npc, npc.sound_use, 0.9f);
        }
        draw_tongue(mouth.z - npc.reach);
        return;
    }

    // It has somebody
    NpcEnemy prey{};
    if (!find_npc_enemy(npc.prey_id, f, prey) || std::hypot(prey.pos.x - mouth.x, prey.pos.y - mouth.y) > 128.0f) {
        npc.prey_id = -1; // Dead, or freed by something else
        npc.reach = 0.0f;
        return;
    }
    const bool is_player = (npc.prey_id == kNpcEnemyPlayer);
    const f32 neck = prey.pos.z + 20.0f;
    npc.reach = std::max(0.0f, mouth.z - neck);
    npc.state = NpcState::Attack;
    const bool in_mouth = ceiling - neck < kBarnacleMouth;
    const f32 pull = std::min(200.0f * f.dt, 1000.0f);
    const Vec3 delta{std::clamp(mouth.x - prey.pos.x, -pull, pull), std::clamp(mouth.y - prey.pos.y, -pull, pull),
                     in_mouth ? 0.0f : kTonguePullSpeed * f.dt};
    if (is_player) {
        if (f.dt > 0.0f) {
            PlayerPushEvent push{};
            push.velocity_goldsrc = scaled(delta, 1.0f / f.dt);
            push.additive = false;
            push.hold = true;
            push_events_.push_back(push);
        }
    } else {
        for (auto& other : npcs_) {
            if (other.id != npc.prey_id) continue;
            other.held = true;
            other.origin_goldsrc = math::add(other.origin_goldsrc, delta);
        }
    }
    draw_tongue(neck);
    if (!in_mouth) return;
    if (npc.ai_phase == 0) {
        npc.ai_phase = 1;
        npc.ai_timer = is_player ? 0.0f : kBarnacleChewSeconds;
        play_npc_sound(npc, npc.sound_attack, 1.0f);
    }
    npc.ai_timer -= f.dt;
    if (npc.attack_cooldown <= 0.0f) {
        npc.attack_cooldown = 1.5f;
        play_npc_sound(npc, npc.sound_follow, 0.8f);
    }
    if (npc.ai_timer > 0.0f) return;
    if (is_player) {
        npc.ai_timer = 1.0f;
        damage_events_.push_back({npc.attack_damage, true}); // Nobody survives the bite
    } else {
        (void)damage_npc(npc.prey_id, 100000.0f);
    }
}

// ----------------------------------------------------------------------------------------------------------------
// monster_leech
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::step_leech(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    if (!is_in_water(npc_middle(npc), f)) return; // It cannot do anything on land
    look_for_enemy(npc, f);
    NpcEnemy enemy{};
    const bool hunts = npc.sees_enemy && find_npc_enemy(npc.enemy_id, f, enemy) && is_in_water(enemy.pos, f);
    f32 speed = npc.move_speed * 0.4f;
    Vec3 dir{};
    if (hunts) {
        const Vec3 d = math::sub(enemy.pos, npc_middle(npc));
        const f32 dist = math::length(d);
        npc.yaw_radians = std::atan2(d.y, d.x);
        // It stops at the player's body, whose middle is too far away from below
        const Vec3 mid = npc_middle(npc);
        const Vec3 body{std::clamp(mid.x, f.player_min.x, f.player_max.x), std::clamp(mid.y, f.player_min.y, f.player_max.y),
                        std::clamp(mid.z, f.player_min.z, f.player_max.z)};
        const bool at_body = enemy.id == kNpcEnemyPlayer && math::length(math::sub(body, mid)) <= npc.attack_range - enemy.radius;
        if (dist <= npc.attack_range || at_body) {
            npc.state = NpcState::Attack;
            if (npc.attack_cooldown <= 0.0f) {
                npc.attack_cooldown = npc.classname == "monster_leech" ? 0.5f : 1.5f;
                play_npc_sound(npc, npc.sound_attack, 0.8f);
                hurt_npc_enemy(npc, npc.attack_damage);
            }
            return;
        }
        npc.state = NpcState::Chase;
        speed = npc.move_speed;
        dir = scaled(d, 1.0f / dist);
    } else {
        npc.yaw_radians += 0.6f * f.dt; // Swims in circles
        dir = {std::cos(npc.yaw_radians), std::sin(npc.yaw_radians), 0.0f};
    }
    npc.moving = true;
    const Vec3 before = npc.origin_goldsrc;
    fly_npc(npc, scaled(dir, speed * f.dt), f);
    const auto under_water = [&] {
        return is_in_water({npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height}, f);
    };
    if (!under_water()) npc.origin_goldsrc.z = before.z; // Goes on below the surface
    if (!under_water()) npc.origin_goldsrc = before;     // The water ends here
    if (!hunts && math::length(math::sub(npc.origin_goldsrc, before)) < speed * f.dt * 0.5f) npc.yaw_radians += 2.5f;
}

// ----------------------------------------------------------------------------------------------------------------
// monster_alien_controller
// ----------------------------------------------------------------------------------------------------------------

void WorldSimulation::step_controller(NpcEntity& npc, const NpcFrame& f) {
    npc.state = NpcState::Idle;
    look_for_enemy(npc, f);
    NpcEnemy enemy{};
    if (npc.enemy_id >= 0 && !find_npc_enemy(npc.enemy_id, f, enemy)) npc.enemy_id = -1;
    if (npc.enemy_id < 0) return;
    if (npc.sees_enemy) {
        npc.enemy_last_seen = enemy.pos;
        npc.enemy_memory = kEnemyMemorySeconds;
    } else if ((npc.enemy_memory -= f.dt) <= 0.0f) {
        npc.enemy_id = -1;
        return;
    }

    // Stays above the enemy and at a distance, and circles around it
    const Vec3 d = math::sub(npc.enemy_last_seen, npc_middle(npc));
    const f32 dist_xy = std::max(1.0f, std::sqrt(d.x * d.x + d.y * d.y));
    const Vec3 ahead{d.x / dist_xy, d.y / dist_xy, 0.0f};
    npc.yaw_radians = std::atan2(d.y, d.x);
    npc.ai_timer -= f.dt;
    if (npc.ai_timer <= 0.0f) {
        npc.ai_timer = 2.5f;
        npc.ai_phase ^= 1; // The other way round
    }
    const f32 side = (npc.ai_phase & 1) != 0 ? 0.6f : -0.6f;
    const f32 approach = !npc.sees_enemy || dist_xy > 420.0f ? 1.0f : (dist_xy < 220.0f ? -1.0f : 0.0f);
    const f32 climb = std::clamp((d.z + 112.0f) / 48.0f, -1.0f, 1.0f);
    const Vec3 wish{ahead.x * approach - ahead.y * side, ahead.y * approach + ahead.x * side, climb * 0.7f};
    npc.moving = true;
    npc.state = NpcState::Chase;
    fly_npc(npc, scaled(wish, npc.move_speed * f.dt), f);

    if (!npc.sees_enemy || math::length(d) > npc.attack_range) return;
    npc.state = NpcState::Attack;
    if (npc.attack_cooldown > 0.0f || npc_shots_.size() >= kMaxNpcShots || !npc_sees(npc, enemy, f)) return;
    // Three quick balls, then a slow one that follows its victim
    const i32 shot_index = (npc.ai_phase >> 1) & 3;
    npc.ai_phase = (npc.ai_phase & 1) | (((shot_index + 1) & 3) << 1);
    const bool homing = (shot_index == 3);
    npc.attack_cooldown = homing ? 2.0f : 0.4f;
    NpcShot shot{};
    shot.pos = {npc.origin_goldsrc.x, npc.origin_goldsrc.y, npc.origin_goldsrc.z + npc.height * 0.75f};
    shot.velocity = scaled(math::normalize(math::sub(enemy.pos, shot.pos)), homing ? 260.0f : 650.0f);
    shot.damage = homing ? npc.attack_damage * 4.0f : npc.attack_damage;
    shot.seconds_left = homing ? 6.0f : 3.0f;
    shot.owner_id = npc.id;
    shot.target_id = npc.enemy_id;
    shot.homing = homing;
    npc_shots_.push_back(shot);
    play_npc_sound(npc, npc.sound_attack, 0.85f);
}

void WorldSimulation::push_beam_fx(Vec3 from, Vec3 to, f32 seconds, u8 r, u8 g, u8 b) { fx_events_.push_back(beam(from, to, seconds, r, g, b)); }

void WorldSimulation::burst_npc_shot(const NpcShot& shot, const NpcFrame& f) {
    WorldFxEvent fx{};
    fx.kind = WorldFxKind::Debris;
    fx.position_yup = physics::BspCollisionWorld::goldsrc_to_yup(shot.pos);
    fx.magnitude = 20.0f;
    fx.radius = 40.0f;
    fx.color_r = 150;
    fx.color_g = 220;
    fx.color_b = 60;
    fx_events_.push_back(fx);
    sound_events_.push_back({"bullchicken/bc_spithit1.wav", fx.position_yup, 0.9f, 1.0f, true});
    const f32 falloff = 1.0f - math::length(math::sub(f.player, shot.pos)) / shot.splash_radius;
    if (player_health_ > 0.0f && falloff > 0.0f) damage_events_.push_back({shot.damage * falloff, false});
    for (auto& npc : npcs_) {
        if (!npc.alive || npc.id == shot.owner_id || npc.faction == NpcFaction::Hostile) continue;
        const f32 k = 1.0f - math::length(math::sub(npc_middle(npc), shot.pos)) / shot.splash_radius;
        if (k > 0.0f) (void)damage_npc(npc.id, shot.damage * k, shot.owner_id);
    }
}

void WorldSimulation::step_npc_shots(const NpcFrame& f) {
    std::erase_if(npc_shots_, [&](NpcShot& shot) {
        shot.seconds_left -= f.dt;
        if (shot.seconds_left <= 0.0f) return true;
        if (NpcEnemy victim{}; shot.homing && find_npc_enemy(shot.target_id, f, victim)) {
            const f32 speed = math::length(shot.velocity);
            const Vec3 wish = scaled(math::normalize(math::sub(victim.pos, shot.pos)), speed);
            const f32 turn = std::min(1.0f, 2.5f * f.dt);
            const Vec3 turned = math::add(shot.velocity, scaled(math::sub(wish, shot.velocity), turn));
            shot.velocity = scaled(math::normalize(turned), speed);
        }
        shot.velocity.z -= shot.gravity * f.dt;
        const Vec3 from = shot.pos;
        Vec3 to = math::add(from, scaled(shot.velocity, f.dt));
        i32 hit_npc = -1;
        bool stopped = false;
        if (f.collision != nullptr) {
            const auto tr = f.collision->trace_hull_ignoring(from, to, 0u, npc_solid_id(shot.owner_id));
            stopped = tr.fraction < 1.0f || tr.start_solid || tr.all_solid;
            if (stopped) to = tr.end_pos;
            if (stopped && tr.hit_entity_id <= npc_solid_id(10000)) hit_npc = npc_solid_id(tr.hit_entity_id);
        }
        const Vec3 mins{f.player_min.x - 4.0f, f.player_min.y - 4.0f, f.player_min.z - 4.0f};
        const Vec3 maxs{f.player_max.x + 4.0f, f.player_max.y + 4.0f, f.player_max.z + 4.0f};
        const bool acid = shot.splash_radius > 0.0f;
        fx_events_.push_back(shot.explodes ? beam(from, to, 0.4f, 220, 200, 180)
                             : acid ? beam(from, to, 0.2f, 140, 230, 40)
                             : (shot.homing ? beam(from, to, 0.12f, 255, 220, 120) : beam(from, to, 0.12f, 255, 140, 40)));
        shot.pos = to;
        if (acid && (stopped || (player_health_ > 0.0f && line_touches_box(from, to, mins, maxs)))) {
            if (!shot.explodes) burst_npc_shot(shot, f);
            else fx_events_.push_back({WorldFxKind::Explosion, physics::BspCollisionWorld::goldsrc_to_yup(to), {}, shot.damage, shot.splash_radius, 0.5f});
            return true;
        }
        if (player_health_ > 0.0f && line_touches_box(from, to, mins, maxs)) {
            damage_events_.push_back({shot.damage, false});
            return true;
        }
        if (hit_npc >= 0) (void)damage_npc(hit_npc, shot.damage, shot.owner_id);
        return stopped;
    });
}

// ----------------------------------------------------------------------------------------------------------------
// Triggers and saved games
// ----------------------------------------------------------------------------------------------------------------

// Turrets can be switched on and off. A trigger ends a tentacle, like the rocket engine above it does. But "on" is only
// a noise at the player's place, like at the ladder of c1a4i. The beaten Nihilanth sends the player to the end of the game.
void WorldSimulation::trigger_npcs(const std::string& name, int trigger_state) {
    for (auto& npc : npcs_) {
        if (npc.targetname != name || npc.dormant) continue;
        if (npc.kind == NpcKind::Nihilanth && !npc.alive && trigger_state != 1) {
            for (auto& ent : entities_) {
                if (ent.kind == BrushEntityKind::TriggerTeleport && ent.targetname == "n_ending" && !ent.killed) take_teleport(ent);
            }
        }
        if (!npc.alive) continue;
        if (is_aircraft(npc)) npc.active = true;
        if (npc.kind == NpcKind::Turret) npc.active = (trigger_state == 2) ? !npc.active : (trigger_state == 1);
        if (npc.kind == NpcKind::Tentacle && npc.active && trigger_state == 1) {
            if (has_last_player_origin_) report_noise(last_player_origin_goldsrc_, 1024.0f);
        } else if (npc.kind == NpcKind::Tentacle && npc.active) {
            npc.active = false;
            play_npc_sound(npc, npc.sound_die, 1.0f);
        }
    }
}

void WorldSimulation::fire_npc_condition(NpcEntity& npc, i32 condition) {
    if (npc.trigger_condition != condition || npc.trigger_target.empty()) return;
    npc.trigger_condition = 0;
    fire_target(npc.trigger_target);
}

void WorldSimulation::serialize_npc_ai(std::ostream& out) const {
    for (std::size_t i = 0; i < npcs_.size(); ++i) {
        const auto& n = npcs_[i];
        out << "npcai " << i << ' ' << n.ai_flags << ' ' << n.active << ' ' << n.enemy_id << ' ' << n.enemy_memory << ' '
            << n.enemy_last_seen.x << ' ' << n.enemy_last_seen.y << ' ' << n.enemy_last_seen.z << ' '
            << n.ai_timer << ' ' << n.ai_phase << ' ' << n.prey_id << ' ' << n.reach << ' ' << n.trigger_condition << '\n';
    }
    for (std::size_t i = 0; i < monster_clips_.size(); ++i) {
        if (monster_clips_[i].killed) out << "clipgone " << i << '\n';
    }
}

void WorldSimulation::deserialize_npc_ai_line(std::istream& in) {
    std::size_t idx = 0;
    NpcEntity n{};
    if (!(in >> idx >> n.ai_flags >> n.active >> n.enemy_id >> n.enemy_memory >> n.enemy_last_seen.x >> n.enemy_last_seen.y >>
          n.enemy_last_seen.z >> n.ai_timer >> n.ai_phase >> n.prey_id >> n.reach) || idx >= npcs_.size()) {
        return;
    }
    for (const f32 v : {n.enemy_memory, n.enemy_last_seen.x, n.enemy_last_seen.y, n.enemy_last_seen.z, n.ai_timer, n.reach}) {
        if (!std::isfinite(v)) return;
    }
    auto& npc = npcs_[idx];
    npc.ai_flags = n.ai_flags;
    npc.active = n.active;
    npc.enemy_id = n.enemy_id;
    npc.enemy_memory = n.enemy_memory;
    npc.enemy_last_seen = n.enemy_last_seen;
    npc.ai_timer = n.ai_timer;
    npc.ai_phase = n.ai_phase;
    npc.prey_id = n.prey_id;
    npc.reach = n.reach;
    npc.sees_enemy = false;
    npc.look_timer = 0.0f;
    if (in >> n.trigger_condition) npc.trigger_condition = n.trigger_condition;
}

} // namespace gsr::world
