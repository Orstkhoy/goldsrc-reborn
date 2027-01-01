#include "server_internal.hpp"

namespace gsr::net {

using namespace server_detail;

void NetServer::set_map_binary(std::span<const u8> bsp_bytes) {
    if (bsp_bytes.empty() || bsp_bytes.size() > kMaxMapDownloadBytes) {
        map_bsp_bytes_.clear();
        map_crc32_ = bsp_bytes.empty() ? 0u : crc32_ieee(bsp_bytes);
        return;
    }
    map_bsp_bytes_.assign(bsp_bytes.begin(), bsp_bytes.end());
    map_crc32_ = crc32_ieee(map_bsp_bytes_);
}

void NetServer::set_map_pickups(std::vector<ServerPickupDef> pickups) {
    server_pickups_.clear();
    server_pickups_.reserve(pickups.size());
    for (auto& p : pickups) {
        ServerPickupRuntime rt{};
        rt.def = std::move(p);
        rt.available = true;
        rt.respawn_timer_s = 0.0f;
        server_pickups_.push_back(std::move(rt));
    }
}

void NetServer::set_bombsite_centers(std::vector<Vec3> sites_goldsrc) {
    bombsite_centers_g_ = std::move(sites_goldsrc);
}

void NetServer::handle_map_chunk_request(ClientSlot& cl, u32 chunk_index) {
    if (!config_.allow_download || map_bsp_bytes_.empty()) {
        BitWriter rep(20);
        rep.write_u8(static_cast<u8>(MsgType::MapChunkData));
        rep.write_u32(chunk_index);
        rep.write_u32(0u);
        rep.write_u32(map_crc32_);
        rep.write_u16(0u);
        cl.channel.queue_reliable(rep.span());
        return;
    }

    const std::size_t total = map_bsp_bytes_.size();
    const std::size_t offset = static_cast<std::size_t>(chunk_index) * kMapDownloadChunkBytes;
    const std::size_t len = (offset < total) ? std::min(kMapDownloadChunkBytes, total - offset) : 0u;

    BitWriter rep(20u + len);
    rep.write_u8(static_cast<u8>(MsgType::MapChunkData));
    rep.write_u32(chunk_index);
    rep.write_u32(static_cast<u32>(total));
    rep.write_u32(map_crc32_);
    rep.write_u16(static_cast<u16>(len));
    if (len > 0u) {
        rep.write_bytes(std::span<const u8>(map_bsp_bytes_.data() + offset, len));
    }
    cl.channel.queue_reliable(rep.span());
}

void NetServer::spawn_server_projectile(
    ClientSlot& shooter,
    u8 net_weapon_id,
    world::ProjectileKind kind,
    Vec3 eye_g,
    Vec3 dir_g,
    f32 speed,
    f32 damage,
    f32 splash_r,
    f32 fuse_s
) {
    if (active_projectiles_.size() >= 128u) {
        active_projectiles_.erase(active_projectiles_.begin());
    }

    ServerProjectile sp{};
    sp.owner_slot = shooter.slot_index;
    sp.weapon_net_id = net_weapon_id;
    sp.kind = kind;
    sp.pos_g = {eye_g.x + dir_g.x * 16.0f, eye_g.y + dir_g.y * 16.0f, eye_g.z + dir_g.z * 16.0f};
    sp.vel_g = world::launch_velocity(kind, dir_g, speed);
    sp.damage = (damage > 0.0f) ? damage : 90.0f;
    sp.splash_radius = (splash_r > 0.0f) ? splash_r : 180.0f;
    sp.fuse_s = (fuse_s > 0.0f) ? fuse_s : 2.5f;

    switch (kind) {
        case world::ProjectileKind::RpgRocket:
            sp.bounce = false;
            sp.detonate_on_touch = true;
            sp.fuse_s = 6.0f;
            break;
        case world::ProjectileKind::Mp5Grenade:
            sp.bounce = false;
            sp.detonate_on_touch = true;
            sp.fuse_s = 4.0f;
            break;
        case world::ProjectileKind::CrossbowBolt:
            sp.bounce = false;
            sp.detonate_on_touch = true;
            sp.fuse_s = 3.5f;
            break;
        case world::ProjectileKind::Hornet:
            sp.bounce = false;
            sp.detonate_on_touch = true;
            sp.fuse_s = 3.5f;
            break;
        case world::ProjectileKind::SatchelCharge:
            sp.bounce = true;
            sp.detonate_on_touch = false;
            sp.fuse_s = 120.0f;
            break;
        case world::ProjectileKind::Tripmine:
            sp.bounce = false;
            sp.detonate_on_touch = false;
            sp.vel_g = {};
            sp.wall_normal_g = {-dir_g.x, -dir_g.y, -dir_g.z};
            sp.arm_timer_s = 2.5f;
            sp.fuse_s = 300.0f;
            break;
        case world::ProjectileKind::Snark:
            sp.bounce = true;
            sp.detonate_on_touch = false;
            sp.fuse_s = 15.0f;
            break;
        case world::ProjectileKind::HandGrenade:
        default:
            sp.bounce = true;
            sp.detonate_on_touch = false;
            break;
    }

    send_projectile(sp, sp.pos_g, false);
    active_projectiles_.push_back(sp);
}

// Tells everybody that something flies from here, or that it ended here. A tripmine does not fly: it says which way its wall looks.
void NetServer::send_projectile(const ServerProjectile& sp, Vec3 at_g, bool is_gone) {
    BitWriter pe(48);
    pe.write_u8(static_cast<u8>(MsgType::ProjectileEvent));
    pe.write_u8(sp.owner_slot);
    pe.write_u8(static_cast<u8>(static_cast<u8>(sp.kind) | (is_gone ? kProjectileIsGone : 0u)));
    pe.write_vec3_coord(at_g);
    pe.write_vec3_coord(sp.kind == world::ProjectileKind::Tripmine ? sp.wall_normal_g : sp.vel_g);
    pe.write_f32(sp.damage);
    pe.write_f32(sp.splash_radius);
    for (auto& cl : clients_) {
        if (cl.active) {
            cl.channel.queue_unreliable(pe.span());
        }
    }
}

std::optional<Vec3> NetServer::laser_dot_of(const ClientSlot& shooter, const physics::BspCollisionWorld& collision) const {
    if (!shooter.active || shooter.dead || shooter.weapons.active_weapon() != world::WeaponId::Rpg || !shooter.weapons.rpg_laser_on()) {
        return std::nullopt;
    }
    const Vec3 eye = physics::BspCollisionWorld::yup_to_goldsrc(shooter.move.eye_position_yup());
    const f32 cp = std::cos(shooter.pitch);
    const Vec3 look = physics::BspCollisionWorld::yup_to_goldsrc(
        {cp * std::sin(shooter.yaw), std::sin(shooter.pitch), -cp * std::cos(shooter.yaw)});
    return collision.trace_hull(eye, math::add(eye, math::scale(look, 4096.0f)), 0u).end_pos;
}

void NetServer::detonate_client_satchels(ClientSlot& shooter) {
    for (auto& sp : active_projectiles_) {
        if (sp.owner_slot == shooter.slot_index && sp.kind == world::ProjectileKind::SatchelCharge) {
            sp.fuse_s = 0.0f;
        }
    }
}

void NetServer::step_server_projectiles(const physics::BspCollisionWorld& collision, f32 dt) {
    if (active_projectiles_.empty() || !(dt > 0.0f)) return;

    auto detonate_splash = [&](const ServerProjectile& sp, Vec3 center_g, int direct_slot) {
        send_projectile(sp, center_g, true);
        if (sp.owner_slot >= clients_.size()) return;
        auto& shooter = clients_[sp.owner_slot];

        if (sp.splash_radius <= 1.0f) {
            if (direct_slot >= 0 && static_cast<std::size_t>(direct_slot) < config_.max_players) {
                auto& vic = clients_[static_cast<std::size_t>(direct_slot)];
                u32 dealt = 0;
                bool killed = false;
                apply_damage(shooter, vic, sp.damage, sp.weapon_net_id, false, kNetHitGroupChest, 0.85f, dealt, killed);
                if (dealt > 0u && shooter.active && vic.slot_index != shooter.slot_index) {
                    send_hit_confirm(shooter, vic.slot_index, static_cast<u8>(std::min<u32>(dealt, 255u)), killed, false);
                }
            }
            return;
        }

        for (u32 i = 0; i < config_.max_players; ++i) {
            auto& cand = clients_[i];
            if (!cand.active || cand.dead || cand.spectating) continue;
            const Vec3 pg = cand.move.origin_goldsrc();
            const f32 dx = pg.x - center_g.x;
            const f32 dy = pg.y - center_g.y;
            const f32 dz = pg.z - center_g.z;
            const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist >= sp.splash_radius) continue;
            const f32 falloff = 1.0f - (dist / sp.splash_radius);
            u32 dealt = 0;
            bool killed = false;
            apply_damage(shooter, cand, sp.damage * falloff, sp.weapon_net_id, false, kNetHitGroupChest, 0.75f, dealt, killed);
            if (dealt > 0u && shooter.active && cand.slot_index != shooter.slot_index) {
                send_hit_confirm(shooter, cand.slot_index, static_cast<u8>(std::min<u32>(dealt, 255u)), killed, false);
            }
        }

        for (const auto& bs : bot_states_) {
            if (!bs.active || (bs.flags & kStateAlive) == 0u) continue;
            const f32 dx = bs.origin_goldsrc.x - center_g.x;
            const f32 dy = bs.origin_goldsrc.y - center_g.y;
            const f32 dz = bs.origin_goldsrc.z - center_g.z;
            const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist >= sp.splash_radius) continue;
            const f32 hit_dmg = sp.damage * (1.0f - dist / sp.splash_radius);
            const i32 bot_id = (bs.slot >= kBotSlotBase)
                ? static_cast<i32>(bs.slot - kBotSlotBase)
                : static_cast<i32>(bs.slot);
            bot_hit_events_.push_back({bot_id, sp.owner_slot, hit_dmg, false, sp.weapon_net_id, bs.origin_goldsrc, kNetHitGroupChest});
        }
    };

    for (std::size_t idx = 0; idx < active_projectiles_.size();) {
        auto& sp = active_projectiles_[idx];
        sp.fuse_s -= dt;

        if (sp.kind == world::ProjectileKind::Tripmine) {
            if (!sp.armed) {
                sp.arm_timer_s -= dt;
                if (sp.arm_timer_s <= 0.0f) sp.armed = true;
            } else {
                const Vec3 beam_end{
                    sp.pos_g.x + sp.wall_normal_g.x * 2048.0f,
                    sp.pos_g.y + sp.wall_normal_g.y * 2048.0f,
                    sp.pos_g.z + sp.wall_normal_g.z * 2048.0f
                };
                const auto wtr = collision.trace_hull(sp.pos_g, beam_end, 0u);
                const f32 max_t = wtr.fraction;
                for (u32 i = 0; i < config_.max_players; ++i) {
                    const auto& cand = clients_[i];
                    if (!cand.active || cand.dead || cand.spectating) continue;
                    const Vec3 pg = cand.move.origin_goldsrc();
                    const f32 hz = cand.move.is_crouching() ? 18.0f : 36.0f;
                    f32 ht = 1.0f;
                    if (ray_intersects_aabb(sp.pos_g, beam_end,
                                            {pg.x - 16.0f, pg.y - 16.0f, pg.z - hz},
                                            {pg.x + 16.0f, pg.y + 16.0f, pg.z + hz}, ht) && ht < max_t) {
                        sp.fuse_s = 0.0f;
                        break;
                    }
                }
            }
            if (sp.fuse_s <= 0.0f) {
                detonate_splash(sp, sp.pos_g, -1);
                active_projectiles_.erase(active_projectiles_.begin() + static_cast<std::ptrdiff_t>(idx));
                continue;
            }
            ++idx;
            continue;
        }

        sp.vel_g.z -= world::projectile_gravity(sp.kind) * dt;
        if (sp.kind == world::ProjectileKind::RpgRocket && sp.owner_slot < clients_.size()) {
            sp.vel_g = world::steer_rocket(sp.vel_g, sp.pos_g, laser_dot_of(clients_[sp.owner_slot], collision), dt);
        }

        const Vec3 next_g{
            sp.pos_g.x + sp.vel_g.x * dt,
            sp.pos_g.y + sp.vel_g.y * dt,
            sp.pos_g.z + sp.vel_g.z * dt
        };

        const auto wtr = collision.trace_hull(sp.pos_g, next_g, 0u);
        f32 best_t = wtr.fraction;
        int hit_slot = -1;

        for (u32 i = 0; i < config_.max_players; ++i) {
            const auto& cand = clients_[i];
            if (!cand.active || cand.dead || cand.spectating || cand.slot_index == sp.owner_slot) continue;
            const Vec3 pg = cand.move.origin_goldsrc();
            const f32 hz = cand.move.is_crouching() ? 18.0f : 36.0f;
            f32 ht = 1.0f;
            if (ray_intersects_aabb(sp.pos_g, next_g,
                                    {pg.x - 18.0f, pg.y - 18.0f, pg.z - hz},
                                    {pg.x + 18.0f, pg.y + 18.0f, pg.z + hz}, ht) && ht < best_t) {
                best_t = ht;
                hit_slot = static_cast<int>(i);
            }
        }

        if (hit_slot >= 0 && sp.detonate_on_touch) {
            const Vec3 imp{
                sp.pos_g.x + (next_g.x - sp.pos_g.x) * best_t,
                sp.pos_g.y + (next_g.y - sp.pos_g.y) * best_t,
                sp.pos_g.z + (next_g.z - sp.pos_g.z) * best_t
            };
            detonate_splash(sp, imp, hit_slot);
            active_projectiles_.erase(active_projectiles_.begin() + static_cast<std::ptrdiff_t>(idx));
            continue;
        }

        if (wtr.fraction < 1.0f) {
            sp.pos_g = wtr.end_pos;
            if (sp.detonate_on_touch) {
                detonate_splash(sp, sp.pos_g, -1);
                active_projectiles_.erase(active_projectiles_.begin() + static_cast<std::ptrdiff_t>(idx));
                continue;
            }
            if (sp.bounce) {
                const Vec3 n = wtr.plane_normal;
                const f32 vn = sp.vel_g.x * n.x + sp.vel_g.y * n.y + sp.vel_g.z * n.z;
                if (vn < 0.0f) {
                    sp.vel_g.x = (sp.vel_g.x - 1.55f * vn * n.x) * 0.62f;
                    sp.vel_g.y = (sp.vel_g.y - 1.55f * vn * n.y) * 0.62f;
                    sp.vel_g.z = (sp.vel_g.z - 1.55f * vn * n.z) * 0.62f;
                }
            }
        } else {
            sp.pos_g = next_g;
        }

        if (sp.fuse_s <= 0.0f) {
            detonate_splash(sp, sp.pos_g, -1);
            active_projectiles_.erase(active_projectiles_.begin() + static_cast<std::ptrdiff_t>(idx));
            continue;
        }
        ++idx;
    }
}

void NetServer::send_all_pickup_states_to(ClientSlot& cl) {
    if (!cl.active || server_pickups_.empty()) return;
    const u16 cnt = static_cast<u16>(std::min<std::size_t>(server_pickups_.size(), 256u));
    BitWriter w(8u + cnt * 3u);
    w.write_u8(static_cast<u8>(MsgType::PickupState));
    w.write_u16(cnt);
    for (u16 i = 0; i < cnt; ++i) {
        w.write_u16(i);
        w.write_u8(server_pickups_[i].available ? 1u : 0u);
    }
    cl.channel.queue_reliable(w.span());
}

void NetServer::step_server_pickups(f32 dt) {
    if (server_pickups_.empty() || cs_mode_active_ || !(dt > 0.0f)) return;

    std::vector<ServerPickupNetEvent> changes;
    const std::size_t limit = std::min<std::size_t>(server_pickups_.size(), 256u);

    for (std::size_t idx = 0; idx < limit; ++idx) {
        auto& pk = server_pickups_[idx];
        if (!pk.available) {
            pk.respawn_timer_s -= dt;
            if (pk.respawn_timer_s <= 0.0f) {
                pk.available = true;
                pk.respawn_timer_s = 0.0f;
                changes.push_back({static_cast<u16>(idx), true});
            }
            continue;
        }

        for (u32 c = 0; c < config_.max_players; ++c) {
            auto& cl = clients_[c];
            if (!cl.active || cl.dead || cl.spectating) continue;
            const Vec3 pg = cl.move.origin_goldsrc();
            const f32 dx = pg.x - pk.def.origin_goldsrc.x;
            const f32 dy = pg.y - pk.def.origin_goldsrc.y;
            const f32 dz = pg.z - pk.def.origin_goldsrc.z;
            if ((dx * dx + dy * dy + dz * dz) > (48.0f * 48.0f)) continue;

            bool consumed = false;
            const std::string& cls = pk.def.classname;
            if (iequals(cls, "item_healthkit")) {
                if (cl.health < 100.0f) {
                    cl.health = std::min(100.0f, cl.health + 25.0f);
                    consumed = true;
                }
            } else if (iequals(cls, "item_battery")) {
                if (cl.armor < 100.0f) {
                    cl.armor = std::min(100.0f, cl.armor + 15.0f);
                    consumed = true;
                }
            } else if (iequals(cls, "item_longjump")) {
                consumed = !cl.move.has_longjump();
                cl.move.set_has_longjump(true);
            } else if (cls.starts_with("weapon_")) {
                const u8 nwid = net_weapon_id_from_classname(cls, false);
                if (nwid < static_cast<u8>(world::WeaponId::Count)) {
                    consumed = cl.weapons.give_weapon(static_cast<world::WeaponId>(nwid), 15);
                    if (consumed) {
                        send_loadout_sync(cl);
                    }
                }
            } else if (cls.starts_with("ammo_")) {
                for (u8 w = 1; w < static_cast<u8>(world::WeaponId::Count); ++w) {
                    if (cl.weapons.give_ammo(static_cast<world::WeaponId>(w), 12)) {
                        consumed = true;
                    }
                }
                if (consumed) {
                    send_loadout_sync(cl);
                }
            }

            if (consumed) {
                pk.available = false;
                pk.respawn_timer_s = (pk.def.respawn_seconds > 0.5f)
                    ? pk.def.respawn_seconds
                    : (cls.starts_with("weapon_") ? 20.0f : 30.0f);
                changes.push_back({static_cast<u16>(idx), false});
                break;
            }
        }
    }

    if (!changes.empty()) {
        BitWriter w(8u + changes.size() * 3u);
        w.write_u8(static_cast<u8>(MsgType::PickupState));
        w.write_u16(static_cast<u16>(changes.size()));
        for (const auto& ch : changes) {
            w.write_u16(ch.pickup_index);
            w.write_u8(ch.available ? 1u : 0u);
        }
        send_reliable_to_all(w.span());
    }
}

} // namespace gsr::net
