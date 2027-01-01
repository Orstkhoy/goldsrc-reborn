// What one sees and hears of fights with soldiers: their bullets, their grenades in flight, and their voices.

#include "gsr/runtime/engine.hpp"

#include "gsr/core/math.hpp"
#include "gsr/formats/wad3.hpp" // to_lower_ascii

#include <string>
#include <string_view>

namespace gsr::runtime {

void Engine::show_fights_of_soldiers() {
    for (const auto& bullet : world_sim_.take_npc_bullets()) {
        using Hit = world::NpcBulletEvent::Hit;
        const Vec3 way = math::normalize(math::sub(bullet.to_goldsrc, bullet.from_goldsrc));
        if (bullet.hit == Hit::Body) spawn_blood_fx(bullet.to_goldsrc, way, false, false); // Our own blood would only cover the screen
        if (bullet.hit == Hit::Wall || bullet.hit == Hit::Mover) spawn_impact_sparks(bullet.to_goldsrc, bullet.normal_goldsrc, 4);
        if (bullet.hit == Hit::Wall) spawn_bullet_decal(bullet.to_goldsrc, bullet.normal_goldsrc);
        if (!bullet.first) continue; // One streak for all pellets of a shotgun
        BeamTrail streak{};
        streak.start_yup = physics::BspCollisionWorld::goldsrc_to_yup(bullet.from_goldsrc);
        streak.end_yup = physics::BspCollisionWorld::goldsrc_to_yup(bullet.to_goldsrc);
        streak.r = 1.00f, streak.g = 0.85f, streak.b = 0.50f;
        streak.life = streak.max_life = 0.06f;
        streak.width = 0.3f;
        beam_trails_.push_back(streak);
    }
    for (const auto& grenade : world_sim_.take_npc_grenades()) {
        ActiveProjectile pr{};
        pr.kind = grenade.launched ? world::ProjectileKind::Mp5Grenade : world::ProjectileKind::HandGrenade;
        pr.pos_g = grenade.pos_goldsrc;
        pr.vel_g = grenade.velocity_goldsrc;
        pr.fuse = grenade.fuse;
        projectiles_.push_back(pr);
    }
}

// Soldiers run from a grenade when it is about to explode. Call before the world moves on.
void Engine::warn_of_grenades() {
    constexpr f32 kNoticedBefore = 1.5f;
    for (const auto& pr : projectiles_) {
        if (pr.kind == world::ProjectileKind::HandGrenade && pr.fuse < kNoticedBefore) world_sim_.report_danger(pr.pos_g, pr.splash_radius * 1.5f);
    }
}

// One of NAME0, NAME1 and so on. Empty when there is none, or when somebody else speaks.
std::string Engine::pick_sentence(std::string_view group) {
    if (sentence_wait_timer_ > 0.0f || !sentence_queue_.empty()) return {};
    const std::string name = formats::to_lower_ascii(group);
    u32 count = 0;
    while (sentences_map_.contains(name + std::to_string(count))) ++count;
    if (count == 0) return {};
    sentence_pick_ = sentence_pick_ * 1664525u + 1013904223u;
    return name + std::to_string((sentence_pick_ >> 8) % count);
}

} // namespace gsr::runtime
