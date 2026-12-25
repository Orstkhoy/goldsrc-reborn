// Monsters and NPCs: what each monster_* class is.

#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace gsr::world::sim_detail {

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

    if (!recognized) return std::nullopt;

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
    npc.hits_monsterclip = (npc_flags & 4) != 0;
    const std::string model_low = to_lower(npc.model_path);
    const std::string td_str = get_kv_str(ent.kv, "takedamage");
    if (cls == "monster_gman" ||
        (cls == "monster_generic" &&
         (model_low.find("holo") != std::string::npos || npc.rendermode != 0 || td_str == "0")) ||
        (npc_flags & 16) != 0) {
        npc.invulnerable = true;
    }
    return npc;
}

} // namespace gsr::world::sim_detail

namespace gsr::world {

using namespace sim_detail;

bool WorldSimulation::in_monster_clip(const NpcEntity& npc, Vec3 feet) const noexcept {
    const Vec3 mins{feet.x - npc.radius, feet.y - npc.radius, feet.z};
    const Vec3 maxs{feet.x + npc.radius, feet.y + npc.radius, feet.z + npc.height};
    return std::any_of(monster_clip_volumes_.begin(), monster_clip_volumes_.end(), [&](const physics::VolumeBox& clip) {
        return aabb_overlaps(mins, maxs, clip.mins_goldsrc, clip.maxs_goldsrc);
    });
}

} // namespace gsr::world
