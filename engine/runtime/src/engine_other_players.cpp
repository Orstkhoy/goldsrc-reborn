// What the other players on a server do with their weapons: their rockets, beams and bullets, and the blood of those who are hit.
// All of this is only for the eye. The server alone decides about damage.

#include "gsr/runtime/engine.hpp"

#include "gsr/core/math.hpp"
#include "gsr/formats/bsp30.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::runtime {

namespace {

using world::ProjectileKind;

// Where a line enters an upright box around `center`, as a part of the line. 1 when it misses.
f32 enters_body(Vec3 from, Vec3 to, Vec3 center, f32 half_height) noexcept {
    const std::array<f32, 3> start{from.x - center.x, from.y - center.y, from.z - center.z};
    const std::array<f32, 3> way{to.x - from.x, to.y - from.y, to.z - from.z};
    const std::array<f32, 3> half{15.0f, 15.0f, half_height};
    f32 enter = 0.0f, leave = 1.0f;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (std::abs(way[axis]) < 1e-5f) {
            if (std::abs(start[axis]) > half[axis]) return 1.0f;
            continue;
        }
        const f32 a = (-half[axis] - start[axis]) / way[axis];
        const f32 b = (half[axis] - start[axis]) / way[axis];
        enter = std::max(enter, std::min(a, b));
        leave = std::min(leave, std::max(a, b));
    }
    return enter < leave ? enter : 1.0f;
}

struct GunLook {
    int pellets = 1;
    f32 spread = 0.02f;
    f32 range = 8192.0f;
    bool is_melee = false;
};

} // namespace

// Everybody but this player. Our own server also sends our bots back to us, and those are drawn from `cs_match_` already.
std::vector<net::RemotePlayerRenderState> Engine::other_players() const {
    if (!net_client_.is_connected()) return {};
    auto players = net_client_.sample_remote_players(net_clock_s_);
    if (net_server_.is_running()) std::erase_if(players, [](const auto& p) { return p.slot >= net::kBotSlotBase; });
    return players;
}

Engine::EffectsView Engine::effects() const {
    EffectsView view{};
    view.beams = beam_trails_.size();
    view.blood_drops = static_cast<std::size_t>(std::count_if(sparks_.begin(), sparks_.end(), [](const SparkParticle& p) {
        return p.custom_color && p.r > 0.3f && p.g < 0.1f && p.b < 0.1f;
    }));
    for (const auto& pr : projectiles_) view.flying_goldsrc.push_back(pr.pos_g);
    return view;
}

// The first living player on a line. For a shot of this player, the bots of our own game have a better test of their own.
std::optional<Engine::BodyOnLine> Engine::body_on_line(Vec3 from_g, Vec3 to_g, int shooter_slot) const {
    if (!net_client_.is_connected()) return std::nullopt;
    BodyOnLine best{};
    const auto test = [&](Vec3 origin_g, bool crouching, bool is_me) {
        const f32 half_height = crouching ? 18.0f : 36.0f;
        const f32 at = enters_body(from_g, to_g, origin_g, half_height);
        if (at >= best.fraction) return;
        const Vec3 hit = math::add(from_g, math::scale(math::sub(to_g, from_g), at));
        best = {at, hit, hit.z > origin_g.z + half_height - 14.0f, is_me};
    };
    for (const auto& p : other_players()) {
        if (p.alive && !p.spectating && p.slot != shooter_slot) test(p.origin_goldsrc, p.crouching, false);
    }
    if (shooter_slot != net_client_.local_slot()) {
        if (!player_dead_) test(player_.origin_goldsrc(), player_.is_crouching(), true);
        for (const auto& bot : cs_match_.bots()) {
            if (bot.alive) test(bot.pos_g, bot.crouching, false);
        }
    }
    return best.fraction < 1.0f ? std::optional(best) : std::nullopt;
}

std::optional<Vec3> Engine::laser_dot_of_other(int slot) const {
    for (const auto& p : other_players()) {
        if (p.slot != slot || !p.alive || p.weapon_id != static_cast<u8>(world::WeaponId::Rpg)) continue;
        const Vec3 eye{p.origin_goldsrc.x, p.origin_goldsrc.y, p.origin_goldsrc.z + (p.crouching ? 12.0f : 28.0f)};
        const f32 cp = std::cos(p.pitch), yaw = p.model_yaw();
        const Vec3 look{cp * std::cos(yaw), cp * std::sin(yaw), std::sin(p.pitch)};
        return collision_.trace_hull(eye, math::add(eye, math::scale(look, 4096.0f)), 0u).end_pos;
    }
    return std::nullopt;
}

// A shot that is there at once: the beam of a Tau or Gluon gun, bullets, or the swing of a crowbar.
void Engine::show_shot_of_other(const net::RemoteWeaponFireEvent& shot) {
    if (static_cast<ProjectileKind>(shot.projectile_kind) != ProjectileKind::Hitscan) return; // It flies
    const Vec3 eye = physics::BspCollisionWorld::yup_to_goldsrc(shot.origin_yup);
    const Vec3 look = math::normalize(shot.dir_goldsrc);
    if (!collision_.valid() || math::length_sq(shot.dir_goldsrc) < 0.25f) return;

    GunLook gun{};
    const bool is_hl_weapon = shot.weapon_id < static_cast<u8>(world::WeaponId::Count);
    const auto weapon = static_cast<world::WeaponId>(shot.weapon_id);
    if (is_hl_weapon) {
        const auto& spec = world::weapon_spec(weapon);
        gun = {weapon == world::WeaponId::Shotgun && shot.alt_fire ? spec.pellets * 2 : spec.pellets, spec.spread, spec.range, spec.melee};
    } else {
        for (const auto& def : mod_arsenal_.catalog()) {
            if (def.classname == net::net_weapon_classname(shot.weapon_id)) gun = {def.pellets, def.base_spread, def.range, def.melee};
        }
    }
    const bool is_egon = is_hl_weapon && weapon == world::WeaponId::Egon;
    const bool is_beam = is_egon || (is_hl_weapon && weapon == world::WeaponId::Gauss);

    const Vec3 right = math::normalize({look.y, -look.x, 0.0f});
    const Vec3 up = math::cross(right, look);
    const Vec3 muzzle = math::add(math::add(eye, math::scale(look, 24.0f)), {right.x * 7.0f, right.y * 7.0f, -9.0f});
    for (int i = 0; i < std::clamp(gun.pellets, 1, 16); ++i) {
        const Vec2 offset = world::next_bullet_offset(spread_rng_);
        const Vec3 dir = math::normalize(math::add(look, math::add(math::scale(right, offset.x * gun.spread), math::scale(up, offset.y * gun.spread))));
        const Vec3 far_end = math::add(eye, math::scale(dir, gun.range));
        const auto wall = collision_.trace_hull(eye, far_end, 0u);
        Vec3 end = wall.end_pos;
        if (const auto body = body_on_line(eye, far_end, shot.shooter_slot); body && body->fraction <= wall.fraction) {
            end = body->at_g;
            if (!body->is_me) spawn_blood_fx(end, dir, body->is_head, false); // Our own blood would only cover the screen
        } else if (wall.fraction < 1.0f && !wall.start_solid) {
            spawn_impact_sparks(end, wall.plane_normal, gun.pellets > 1 ? 4 : 6);
            if (!gun.is_melee && !is_egon && !world_sim_.is_entity_moving(wall.hit_entity_id)) spawn_bullet_decal(end, wall.plane_normal);
        }
        if (gun.is_melee) continue;
        BeamTrail beam{};
        beam.start_yup = physics::BspCollisionWorld::goldsrc_to_yup(muzzle);
        beam.end_yup = physics::BspCollisionWorld::goldsrc_to_yup(end);
        beam.life = is_beam ? (is_egon ? 0.11f : 0.16f) : 0.06f; // As for our own, and a short streak for a bullet
        if (is_egon) {
            beam.r = 0.30f, beam.g = 0.80f, beam.b = 1.00f;
        } else {
            beam.r = 1.00f, beam.g = 0.85f, beam.b = is_beam ? 0.22f : 0.50f;
        }
        beam.width = is_beam ? 1.0f : 0.3f;
        beam.max_life = beam.life;
        beam_trails_.push_back(beam);
    }
}

// Rockets, grenades and all else that flies or lies around. The server says when one starts, and when and where it ends.
void Engine::show_projectile_of_other(const net::NetProjectileEvent& event) {
    const auto kind = static_cast<ProjectileKind>(event.projectile_kind & ~net::kProjectileIsGone);
    if (kind == ProjectileKind::Hitscan || kind > ProjectileKind::Snark) return;
    if ((event.projectile_kind & net::kProjectileIsGone) != 0u) {
        auto nearest = projectiles_.end();
        f32 distance = 320.0f; // It may be a little ahead or behind here
        for (auto it = projectiles_.begin(); it != projectiles_.end(); ++it) {
            const f32 d = math::length(math::sub(it->pos_g, event.origin_goldsrc));
            if (it->owner_slot == event.shooter_slot && it->kind == kind && d < distance) {
                distance = d;
                nearest = it;
            }
        }
        if (nearest == projectiles_.end()) return; // It hit the same wall here already
        const Vec3 way = nearest->vel_g;
        projectiles_.erase(nearest);
        if (kind != ProjectileKind::CrossbowBolt && kind != ProjectileKind::Hornet) {
            detonate_explosion(event.origin_goldsrc, {}, 0.0f, event.splash_radius);
        } else {
            spawn_blood_fx(event.origin_goldsrc, way, false, false);
        }
        return;
    }

    ActiveProjectile pr{};
    pr.kind = kind;
    pr.owner_slot = event.shooter_slot;
    pr.pos_g = event.origin_goldsrc;
    pr.vel_g = event.velocity_goldsrc;
    pr.damage = 0.0f;
    pr.splash_radius = event.splash_radius;
    pr.fuse = 8.0f; // Only when the news of its end gets lost
    if (kind == ProjectileKind::SatchelCharge) pr.fuse = 125.0f;
    if (kind == ProjectileKind::Snark) pr.fuse = 16.0f;
    if (kind == ProjectileKind::Tripmine) {
        if (math::length_sq(event.velocity_goldsrc) < 0.25f) return; // A server from before v0.11.6 does not say where it sticks
        pr.fuse = 305.0f;
        pr.wall_normal_g = math::normalize(event.velocity_goldsrc);
        pr.vel_g = {};
    }
    projectiles_.push_back(pr);
}

// Something of this player touches another one. The server knows that as well, and counts the damage.
bool Engine::hits_other_player(const ActiveProjectile& pr, Vec3 next_g, f32 nearest) {
    const bool is_dart = pr.kind == ProjectileKind::CrossbowBolt || pr.kind == ProjectileKind::Hornet;
    if (pr.owner_slot >= 0 || !(is_dart || pr.kind == ProjectileKind::RpgRocket || pr.kind == ProjectileKind::Mp5Grenade)) return false;
    const auto body = body_on_line(pr.pos_g, next_g, net_client_.local_slot());
    if (!body || body->fraction > nearest) return false;
    if (is_dart) {
        spawn_blood_fx(body->at_g, pr.vel_g, body->is_head, false);
        play_sound_auto({"weapons/xbow_hitbod1.wav", physics::BspCollisionWorld::goldsrc_to_yup(body->at_g), true, 0.82f, 1.0f});
    } else {
        detonate_explosion(body->at_g, {}, pr.damage, pr.splash_radius);
    }
    return true;
}

} // namespace gsr::runtime
