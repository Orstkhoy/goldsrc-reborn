#include "gsr/world/world_simulation.hpp"

#include "world_sim_internal.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace gsr::world {

using namespace sim_detail;

i32 WorldSimulation::lookup_path_node(std::string_view name) const noexcept {
    if (name.empty()) return -1;
    const auto it = path_by_name_.find(to_lower(name));
    return (it != path_by_name_.end()) ? it->second : -1;
}

bool WorldSimulation::is_multisource_ready(const Multisource& ms) const noexcept {
    if (ms.killed) return false;
    if (ms.active_count < ms.expected_inputs) return false;
    if (!ms.globalstate.empty()) {
        const auto it = global_states_.find(ms.globalstate);
        if (it == global_states_.end() || it->second != 1) {
            return false;
        }
    }
    return true;
}

bool WorldSimulation::is_master_triggered(std::string_view master) const noexcept {
    if (master.empty()) return true;
    const std::string m_low = to_lower(master);
    for (const auto& ms : multisources_) {
        if (ms.killed || ms.targetname != m_low) continue;
        return is_multisource_ready(ms);
    }
    // Matches HL1 UTIL_IsMasterTriggered (dlls/util.cpp): missing or removed master returns true.
    return true;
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
    kill_story_entities(t_low);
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
    for (auto& at : auto_triggers_) {
        if (!at.targetname.empty() && at.targetname == t_low) {
            at.removed = true;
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
    for (auto& ts : toggle_sprites_) {
        if (!ts.killed && ts.targetname == t_low) {
            ts.killed = true;
            if (ts.active) {
                ts.active = false;
                sprite_toggle_events_.push_back({ts.sprite_index, false});
            }
        }
    }
    for (auto& sl : switchable_lights_) {
        if (!sl.killed && !sl.targetname.empty() && sl.targetname == t_low) {
            sl.killed = true;
            sl.active = false;
        }
    }
    if (map_fog_.present && !map_fog_.killed && !map_fog_.targetname.empty() && map_fog_.targetname == t_low) {
        map_fog_.killed = true;
        map_fog_.active = false;
    }
}

void WorldSimulation::break_entity(BrushEntity& ent) {
    if (ent.broken || ent.killed) return;
    ent.broken = true;
    ent.solid = false;
    emit_collapsed_slice(ent);
    const Vec3 center_y = entity_center_yup(ent);
    const char* break_sfx = "debris/bustcrate1.wav";
    u8 deb_r = 176u, deb_g = 118u, deb_b = 58u;
    if (ent.is_glass) {
        break_sfx = "debris/bustglass1.wav";
        deb_r = 198u; deb_g = 236u; deb_b = 255u;
    } else if (ent.break_material == 2u || ent.break_material == 6u) {
        break_sfx = "debris/bustmetal1.wav";
        deb_r = 152u; deb_g = 158u; deb_b = 168u;
    } else if (ent.break_material == 4u || ent.break_material == 8u) {
        break_sfx = "debris/bustconcrete1.wav";
        deb_r = 148u; deb_g = 144u; deb_b = 136u;
    }
    sound_events_.push_back({break_sfx, center_y, 0.95f, 1.0f, true});
    // Issue #47: Emit material-colored floor-bouncing debris chunks on breakable & pushable shatter
    {
        const f32 bx = ent.base_maxs_goldsrc.x - ent.base_mins_goldsrc.x;
        const f32 by = ent.base_maxs_goldsrc.y - ent.base_mins_goldsrc.y;
        const f32 bz = ent.base_maxs_goldsrc.z - ent.base_mins_goldsrc.z;
        const f32 rad = std::clamp(std::max({bx, by, bz}) * 0.5f, 12.0f, 64.0f);
        fx_events_.push_back({
            WorldFxKind::Debris,
            center_y,
            {},
            ent.is_glass ? 16.0f : 22.0f,
            rad,
            0.95f,
            0.0f,
            deb_r,
            deb_g,
            deb_b,
            255
        });
    }
    const f32 mag = ent.explode_magnitude;
    const Vec3 ofs = current_offset_goldsrc(ent);
    const Vec3 center_g{
        (ent.base_mins_goldsrc.x + ent.base_maxs_goldsrc.x) * 0.5f + ofs.x,
        (ent.base_mins_goldsrc.y + ent.base_maxs_goldsrc.y) * 0.5f + ofs.y,
        (ent.base_mins_goldsrc.z + ent.base_maxs_goldsrc.z) * 0.5f + ofs.z
    };
    if (ent.spawn_object > 0) {
        drop_crate_item(ent);
    }
    const std::string tgt = ent.target;
    const std::string ktgt = ent.killtarget;
    const f32 ent_delay = ent.delay;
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
    if (!tgt.empty() || !ktgt.empty()) {
        const std::string ckey = "ent:" + std::to_string(self_id);
        if (ent_delay <= 0.0f) {
            if (!tgt.empty()) {
                fire_target_impl(tgt, 0, 1, ckey);
            }
            if (!ktgt.empty()) {
                kill_target(ktgt);
            }
        } else {
            pending_fires_.push_back({tgt, ent_delay, 1, ckey, ktgt});
        }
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

void WorldSimulation::fire_entity_targets(const BrushEntity& ent, int trigger_state) {
    if (ent.target.empty() && ent.killtarget.empty()) return;
    const std::string ckey = "ent:" + std::to_string(ent.id);
    if (ent.delay <= 0.0f) {
        const std::string tgt = ent.target;
        const std::string ktgt = ent.killtarget;
        if (!tgt.empty()) {
            fire_target_impl(tgt, 0, trigger_state, ckey);
        }
        if (!ktgt.empty()) {
            kill_target(ktgt);
        }
    } else {
        pending_fires_.push_back({ent.target, ent.delay, trigger_state, ckey, ent.killtarget});
    }
}

void WorldSimulation::emit_env_fx(const EnvFxEntity& fx) {
    const Vec3 pos_y = physics::BspCollisionWorld::goldsrc_to_yup(fx.origin_goldsrc);
    Vec3 end_y = pos_y;
    if (fx.kind == WorldFxKind::Beam && !fx.target.empty()) {
        const auto it = named_origins_.find(fx.target);
        if (it != named_origins_.end()) {
            end_y = physics::BspCollisionWorld::goldsrc_to_yup(it->second);
        } else {
            for (const auto& e : entities_) {
                if (!e.killed && e.targetname == fx.target) {
                    end_y = entity_center_yup(e);
                    break;
                }
            }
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
        fx.color_a,
        fx.spawnflags
    });
    // HL1 explode.h:19-24: bit 16 is SF_ENVEXPLOSION_NODECAL (never suppresses sound).
    if (fx.kind == WorldFxKind::Explosion) {
        sound_events_.push_back({"weapons/explode3.wav", pos_y, 1.0f, 1.0f, true});
    } else if (fx.kind == WorldFxKind::Spark) {
        sound_events_.push_back({"buttons/spark1.wav", pos_y, 0.85f, 1.0f, true});
    }
}

void WorldSimulation::step_env_beams(
    Vec3 p_min,
    Vec3 p_max,
    f32 dt,
    const physics::BspCollisionWorld* collision
) {
    if (dt <= 0.0f) return;
    for (auto& fx : env_fx_) {
        if (fx.killed || fx.kind != WorldFxKind::Beam || !fx.active) continue;
        if (fx.duration > 0.0f) {
            fx.active_timer -= dt;
            if (fx.active_timer <= 0.0f) {
                fx.active = false;
                fx.active_timer = 0.0f;
                continue;
            }
        }
        Vec3 end_g = fx.origin_goldsrc;
        bool has_end = false;
        if (!fx.target.empty()) {
            const auto it = named_origins_.find(fx.target);
            if (it != named_origins_.end()) {
                end_g = it->second;
                has_end = true;
            } else {
                for (const auto& e : entities_) {
                    if (!e.killed && e.targetname == fx.target) {
                        Vec3 mn{}, mx{};
                        entity_world_aabb(e, mn, mx);
                        end_g = {(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
                        has_end = true;
                        break;
                    }
                }
            }
        }
        if (!has_end) continue;

        i32 hit_ent_id = -1;
        if (collision != nullptr && collision->valid()) {
            const auto tr = collision->trace_hull(fx.origin_goldsrc, end_g, 0u);
            if (tr.fraction < 1.0f) {
                end_g = tr.end_pos;
                hit_ent_id = tr.hit_entity_id;
            }
        }

        // Persistent (life == 0) env_laser / env_beam refreshes its beam visual continuously while active.
        if (fx.duration <= 0.0f) {
            fx_events_.push_back({
                WorldFxKind::Beam,
                physics::BspCollisionWorld::goldsrc_to_yup(fx.origin_goldsrc),
                physics::BspCollisionWorld::goldsrc_to_yup(end_g),
                fx.magnitude,
                fx.radius,
                std::max(dt * 2.0f, 0.08f),
                fx.frequency,
                fx.color_r,
                fx.color_g,
                fx.color_b,
                fx.color_a,
                fx.spawnflags
            });
        }

        if (fx.magnitude <= 0.0f) continue;
        if (fx.beam_damage_cooldown > 0.0f) {
            fx.beam_damage_cooldown = std::max(0.0f, fx.beam_damage_cooldown - dt);
        }
        if (fx.beam_damage_cooldown > 0.0f) continue;

        const f32 tick_dmg = fx.magnitude * 0.10f;
        bool hit_any = false;
        f32 hit_t = 1.0f;
        if (segment_intersects_aabb(fx.origin_goldsrc, end_g, p_min, p_max, hit_t)) {
            damage_events_.push_back({tick_dmg, false});
            hit_any = true;
        }
        for (auto& npc : npcs_) {
            if (!npc.alive || !npc.visible || npc.invulnerable) continue;
            const Vec3 nmin{npc.origin_goldsrc.x - npc.radius, npc.origin_goldsrc.y - npc.radius, npc.origin_goldsrc.z};
            const Vec3 nmax{npc.origin_goldsrc.x + npc.radius, npc.origin_goldsrc.y + npc.radius, npc.origin_goldsrc.z + npc.height};
            if (segment_intersects_aabb(fx.origin_goldsrc, end_g, nmin, nmax, hit_t)) {
                (void)damage_npc(npc.id, tick_dmg);
                hit_any = true;
            }
        }
        if (hit_ent_id > 0) {
            if (damage_entity(hit_ent_id, tick_dmg)) {
                hit_any = true;
            }
        } else {
            for (const auto& e : entities_) {
                if (e.killed || e.broken || !e.solid) continue;
                if (e.kind != BrushEntityKind::Breakable &&
                    !(e.kind == BrushEntityKind::Pushable && (e.spawnflags & 128) != 0)) {
                    continue;
                }
                Vec3 mn{}, mx{};
                entity_world_aabb(e, mn, mx);
                if (segment_intersects_aabb(fx.origin_goldsrc, end_g, mn, mx, hit_t)) {
                    (void)damage_entity(e.id, tick_dmg);
                    hit_any = true;
                }
            }
        }
        if (hit_any) {
            fx.beam_damage_cooldown = 0.10f;
        }
    }
}

u32 WorldSimulation::damage_breakables_in_radius(
    Vec3 origin_goldsrc,
    f32 radius,
    f32 max_damage,
    const physics::BspCollisionWorld* collision
) {
    if (radius <= 1.0f || max_damage <= 0.0f) return 0u;
    std::vector<std::pair<i32, f32>> hits;
    for (const auto& other : entities_) {
        if (other.broken || other.killed) continue;
        if (other.kind != BrushEntityKind::Breakable &&
            !(other.kind == BrushEntityKind::Pushable && (other.spawnflags & 128) != 0)) {
            continue;
        }
        Vec3 mn{}, mx{};
        entity_world_aabb(other, mn, mx);
        const Vec3 oc{(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
        const f32 dx = oc.x - origin_goldsrc.x;
        const f32 dy = oc.y - origin_goldsrc.y;
        const f32 dz = oc.z - origin_goldsrc.z;
        const f32 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist >= radius) continue;
        if (collision != nullptr && collision->valid()) {
            const auto los = collision->trace_hull(origin_goldsrc, oc, 0u);
            if (los.fraction < 0.96f && los.hit_entity_id != other.id) {
                continue;
            }
        }
        hits.emplace_back(other.id, max_damage * (1.0f - dist / radius));
    }
    u32 damaged = 0u;
    for (const auto& [eid, dmg] : hits) {
        if (dmg > 0.0f && damage_entity(eid, dmg)) {
            ++damaged;
        }
    }
    return damaged;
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

    if (ent.kind == BrushEntityKind::StaticSolid) {
        // GoldSrc CFuncWall::Use toggles pev->frame (0 <-> 1) to swap +0 <-> +a textures (#45, #48)
        const u8 next_frame = (trigger_state == 0) ? 0u
                            : (trigger_state == 1) ? 1u
                            : static_cast<u8>(ent.tex_frame ^ 1u);
        if (next_frame != ent.tex_frame) {
            ent.tex_frame = next_frame;
            submodel_tex_frame_events_.push_back({ent.submodel_index, ent.tex_frame});
        }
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
        if (trigger_state == 0) {
            ent.state = MoverState::Closed;
        } else if (trigger_state == 1) {
            ent.state = MoverState::Open;
        } else {
            ent.state = ((ent.spawnflags & 32) != 0 && ent.state == MoverState::Open)
                ? MoverState::Closed
                : MoverState::Open;
        }
        ent.cooldown = 0.30f;
        const u8 next_frame = (ent.state == MoverState::Open) ? 1u : 0u;
        if (next_frame != ent.tex_frame) {
            ent.tex_frame = next_frame;
            submodel_tex_frame_events_.push_back({ent.submodel_index, ent.tex_frame});
        }
        sound_events_.push_back({"buttons/blip1.wav", entity_center_yup(ent), 0.9f, 1.0f, true});
        fire_entity_targets(ent, (ent.state == MoverState::Open) ? 1 : 0);
        return;
    }

    if (ent.kind == BrushEntityKind::Tank) {
        ent.cooldown = 0.25f;
        if (ent.tank_kind != TankWeaponKind::MortarField) {
            if (trigger_state == 0) ent.active = false;
            else if (trigger_state == 1) ent.active = true;
            else ent.active = !ent.active;
        }
        const Vec3 center_y = entity_center_yup(ent);
        if (ent.tank_is_laser) {
            fx_events_.push_back({WorldFxKind::Beam, center_y, center_y, 25.0f, 512.0f, 0.35f, 0.0f, 255, 80, 60, 255});
            sound_events_.push_back({"weapons/gauss2.wav", center_y, 0.9f, 1.0f, true});
        } else if (ent.tank_kind == TankWeaponKind::MortarField || !ent.tank_controllable) {
            fx_events_.push_back({WorldFxKind::Explosion, center_y, {}, 100.0f, 250.0f, 0.5f, 0.0f, 255, 200, 100, 255});
            sound_events_.push_back({"weapons/explode3.wav", center_y, 0.95f, 1.0f, true});
        }
        fire_entity_targets(ent, 2);
        return;
    }

    if (ent.kind == BrushEntityKind::Button || ent.kind == BrushEntityKind::RotButton) {
        // HL1 buttons.cpp:593: wait == -1 sets m_fStayPushed = TRUE even if SF_BUTTON_TOGGLE (32) is set.
        if (ent.toggle_door && !ent.stay_pushed) {
            if (ent.state == MoverState::Closed || ent.state == MoverState::Closing) {
                ent.state = MoverState::Opening;
                ent.cooldown = 0.35f;
                if (ent.tex_frame != 1u) {
                    ent.tex_frame = 1u;
                    submodel_tex_frame_events_.push_back({ent.submodel_index, 1u});
                }
                if (!ent.sound_open.empty()) {
                    sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.9f, 1.0f, true});
                }
                fire_entity_targets(ent, 1);
            } else if (ent.state == MoverState::Open) {
                ent.state = MoverState::Closing;
                ent.cooldown = 0.35f;
                if (ent.tex_frame != 0u) {
                    ent.tex_frame = 0u;
                    submodel_tex_frame_events_.push_back({ent.submodel_index, 0u});
                }
                if (!ent.sound_close.empty()) {
                    sound_events_.push_back({ent.sound_close, entity_center_yup(ent), 0.85f, 0.95f, true});
                }
                fire_entity_targets(ent, 0);
            }
        } else {
            if (ent.state != MoverState::Closed) return;
            ent.state = MoverState::Opening;
            ent.cooldown = 0.35f;
            if (ent.tex_frame != 1u) {
                ent.tex_frame = 1u;
                submodel_tex_frame_events_.push_back({ent.submodel_index, 1u});
            }
            if (!ent.sound_open.empty()) {
                sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.9f, 1.0f, true});
            }
            const int ts = ((ent.kind == BrushEntityKind::Button && ent.health > 0.0f) || ent.wait_seconds < 0.0f) ? 1 : 2;
            fire_entity_targets(ent, ts);
        }
        if (ent.kind == BrushEntityKind::Button) {
            const std::string t_lo = to_lower(ent.target);
            const std::string n_lo = to_lower(ent.targetname);
            if (t_lo.find("airstrike") != std::string::npos ||
                t_lo.find("nuke") != std::string::npos ||
                t_lo.find("bunker_siren") != std::string::npos ||
                n_lo.find("airstrike") != std::string::npos ||
                n_lo.find("nuke") != std::string::npos) {
                pending_crossfire_siren_.triggered = true;
                pending_crossfire_siren_.button_pos_g = physics::BspCollisionWorld::yup_to_goldsrc(entity_center_yup(ent));
            }
        }
        return;
    }

    if (ent.kind == BrushEntityKind::TrackChange) {
        activate_trackchange(ent);
        return;
    }

    if (ent.kind == BrushEntityKind::Door ||
        ent.kind == BrushEntityKind::DoorRotating ||
        ent.kind == BrushEntityKind::Platform) {
        // `CFuncPlat::PlatUse`: a lift on its way does not listen. The lifts of `c4a1e` are called again before they arrive.
        if (ent.kind == BrushEntityKind::Platform && (ent.state == MoverState::Opening || ent.state == MoverState::Closing)) {
            return;
        }
        if (ent.state == MoverState::Closed || ent.state == MoverState::Closing) {
            if (ent.start_open && !ent.toggle_door && ent.wait_seconds < 0.0f && ent.state == MoverState::Closed) {
                return; // wait=-1 START_OPEN door stays closed once shut
            }
            ent.state = MoverState::Opening;
            if (!ent.sound_open.empty()) {
                sound_events_.push_back({ent.sound_open, entity_center_yup(ent), 0.85f, 1.0f, true});
            }
            fire_entity_targets(ent, 2);
        } else if (ent.state == MoverState::Open) {
            if (ent.toggle_door || ent.start_open_waiting ||
                (ent.kind == BrushEntityKind::Platform && ent.plat_waiting_at_top)) {
                ent.start_open_waiting = false;
                if (ent.kind == BrushEntityKind::Platform && ent.plat_waiting_at_top) {
                    ent.plat_waiting_at_top = false;
                    ent.touch_activatable = true;
                }
                ent.state = MoverState::Closing;
                if (!ent.sound_close.empty()) {
                    sound_events_.push_back({ent.sound_close, entity_center_yup(ent), 0.8f, 0.92f, true});
                }
                if (ent.start_open) {
                    fire_entity_targets(ent, 2);
                }
            } else {
                ent.wait_timer = ent.wait_seconds;
            }
        }
        return;
    }

    if (ent.kind == BrushEntityKind::Train || ent.kind == BrushEntityKind::TrackTrain) {
        activate_train(ent, trigger_state);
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
    fire_story_entities(t_low);
    for (auto& fx : env_fx_) {
        if (fx.killed || fx.targetname != t_low) continue;
        if (fx.kind == WorldFxKind::Beam) {
            const bool next_active = (trigger_state == 0) ? false
                                   : (trigger_state == 1) ? true
                                   : !fx.active;
            fx.active = next_active;
            if (fx.active) {
                fx.active_timer = (fx.duration > 0.0f) ? fx.duration : 0.0f;
                fx.beam_damage_cooldown = 0.0f;
                emit_env_fx(fx);
            }
        } else {
            emit_env_fx(fx);
            // HL1 explode.cpp: non-repeatable env_explosion (bit 2 unset) removes itself after firing.
            if (fx.fires_once || (fx.kind == WorldFxKind::Explosion && (fx.spawnflags & 2) == 0)) {
                fx.killed = true;
            }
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
    for (auto& ts : toggle_sprites_) {
        if (!ts.killed && ts.targetname == t_low) {
            const bool next_active = (trigger_state == 0) ? false
                                   : (trigger_state == 1) ? true
                                   : !ts.active;
            if (next_active != ts.active) {
                ts.active = next_active;
                sprite_toggle_events_.push_back({ts.sprite_index, ts.active});
            }
        }
    }
    for (auto& sl : switchable_lights_) {
        if (!sl.killed && !sl.targetname.empty() && sl.targetname == t_low) {
            sl.active = (trigger_state == 0) ? false
                      : (trigger_state == 1) ? true
                      : !sl.active;
        }
    }
    if (map_fog_.present && !map_fog_.killed && !map_fog_.targetname.empty() && map_fog_.targetname == t_low) {
        map_fog_.active = (trigger_state == 0) ? false
                        : (trigger_state == 1) ? true
                        : !map_fog_.active;
    }
    for (const auto& er : env_renders_) {
        if (!er.killed && er.targetname == t_low) {
            for (auto& npc : npcs_) {
                if (npc.targetname == er.target) {
                    if ((er.spawnflags & 1) == 0) npc.renderfx = er.renderfx;
                    if ((er.spawnflags & 2) == 0) npc.renderamt = er.renderamt;
                    if ((er.spawnflags & 4) == 0) npc.rendermode = er.rendermode;
                    if ((er.spawnflags & 8) == 0 && er.has_render_color) npc.render_color = er.render_color;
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
            for (auto& ts : toggle_sprites_) {
                if (!ts.killed && ts.targetname == er.target) {
                    const bool vis = !(er.rendermode != 0 && er.renderamt == 0);
                    if (vis != ts.active) {
                        ts.active = vis;
                        sprite_toggle_events_.push_back({ts.sprite_index, ts.active});
                    }
                }
            }
        }
    }
    for (std::size_t ms_idx = 0; ms_idx < multisources_.size(); ++ms_idx) {
        auto& ms = multisources_[ms_idx];
        if (!ms.killed && ms.targetname == t_low) {
            const bool was_ready = is_multisource_ready(ms);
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
                    if (ms.active_count >= ms.expected_inputs && ms.expected_inputs > 0) {
                        ms.active_count = std::max(0, ms.active_count - 1);
                    } else if (ms.active_count < ms.expected_inputs) {
                        ++ms.active_count;
                    }
                }
            }
            ms.active = (ms.active_count >= ms.expected_inputs);
            if (is_multisource_ready(ms) && !was_ready) {
                const std::string ms_ckey = "ms:" + std::to_string(ms_idx);
                const int ms_ts = ms.globalstate.empty() ? 2 : 1;
                if (!ms.target.empty()) {
                    fire_target_impl(ms.target, depth + 1, ms_ts, ms_ckey);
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
            const int mm_ts = (trigger_state == 1) ? 1 : 2;
            for (const auto& entry : mm.entries) {
                if (entry.delay <= 0.0f) {
                    fire_target_impl(entry.target, depth + 1, mm_ts, mm_ckey);
                } else {
                    max_delay = std::max(max_delay, entry.delay);
                    pending_fires_.push_back({entry.target, entry.delay, mm_ts, mm_ckey});
                }
            }
            if (!is_clone && max_delay > 0.0f) {
                mm.running_timer = max_delay;
            }
        }
    }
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
        if (ent.gun_target) {
            if (!ent.moving) return true; // only a target that is up can be hit
            ent.health -= damage;
            if (ent.health <= 0.0f) {
                ent.moving = false;
                if (!ent.shot_target.empty()) fire_target_impl(ent.shot_target, 0, 2, "ent:" + std::to_string(ent.id));
            }
            return true;
        }
        if (ent.kind == BrushEntityKind::ButtonTarget) {
            // Latch ON unless SF_BUTTON_TOGGLE (32) is set so repeated shots never toggle Firing Range targets OFF (#48),
            // while still emitting ts=1 fire events so trigger_counter targets increment on every hit!
            const bool can_toggle_off = (ent.spawnflags & 32) != 0;
            ent.state = (can_toggle_off && ent.state == MoverState::Open) ? MoverState::Closed : MoverState::Open;
            const u8 next_frame = (ent.state == MoverState::Open) ? 1u : 0u;
            if (next_frame != ent.tex_frame) {
                ent.tex_frame = next_frame;
                submodel_tex_frame_events_.push_back({ent.submodel_index, ent.tex_frame});
            }
            sound_events_.push_back({"buttons/blip1.wav", entity_center_yup(ent), 0.9f, 1.0f, true});
            const std::string tgt = ent.target;
            const std::string ktgt = ent.killtarget;
            const std::string ckey = "ent:" + std::to_string(ent.id);
            const int ts = (ent.state == MoverState::Open) ? 1 : 0;
            if (!tgt.empty()) {
                fire_target_impl(tgt, 0, ts, ckey);
            }
            if (!ktgt.empty()) {
                kill_target(ktgt);
            }
            return true;
        }
        if (ent.kind == BrushEntityKind::Button || ent.kind == BrushEntityKind::RotButton) {
            // HL1 buttons.cpp:473-476: only buttons with health > 0 (DAMAGE_YES) react to gunfire.
            if (ent.health > 0.0f && ent.cooldown <= 0.0f) {
                activate_entity(ent);
            }
            return true;
        }
    }
    return false;
}

bool WorldSimulation::trigger_nearby_use(Vec3 actor_origin_goldsrc, f32 max_dist) {
    const f32 max_d2 = std::max(16.0f, max_dist) * std::max(16.0f, max_dist);
    BrushEntity* best = nullptr;
    f32 best_d2 = max_d2;
    for (auto& ent : entities_) {
        if (ent.killed || ent.cooldown > 0.0f) continue;
        if (ent.kind != BrushEntityKind::Door &&
            ent.kind != BrushEntityKind::DoorRotating &&
            ent.kind != BrushEntityKind::Platform &&
            ent.kind != BrushEntityKind::Button &&
            ent.kind != BrushEntityKind::RotButton) {
            continue;
        }
        if (ent.state != MoverState::Closed) continue;
        if (!is_master_triggered(ent.master)) continue;
        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);
        const f32 cx = std::clamp(actor_origin_goldsrc.x, emin.x, emax.x);
        const f32 cy = std::clamp(actor_origin_goldsrc.y, emin.y, emax.y);
        const f32 cz = std::clamp(actor_origin_goldsrc.z, emin.z, emax.z);
        const f32 dx = actor_origin_goldsrc.x - cx;
        const f32 dy = actor_origin_goldsrc.y - cy;
        const f32 dz = actor_origin_goldsrc.z - cz;
        const f32 d2 = dx * dx + dy * dy + dz * dz;
        if (d2 <= best_d2) {
            best_d2 = d2;
            best = &ent;
        }
    }
    if (best != nullptr) {
        activate_entity(*best);
        return true;
    }
    return false;
}

std::vector<WorldSimulation::ChargerStationInfo> WorldSimulation::export_charger_stations() const {
    std::vector<ChargerStationInfo> out;
    for (const auto& ent : entities_) {
        if (ent.kind != BrushEntityKind::HealthCharger && ent.kind != BrushEntityKind::SuitCharger) {
            continue;
        }
        if (ent.charger_pool <= 0.5f) {
            continue;
        }
        Vec3 emin{}, emax{};
        entity_world_aabb(ent, emin, emax);
        const Vec3 center{(emin.x + emax.x) * 0.5f, (emin.y + emax.y) * 0.5f, (emin.z + emax.z) * 0.5f};
        // Stand slightly in front of the thinner horizontal axis of the wall-mounted brush
        const f32 sx = emax.x - emin.x;
        const f32 sy = emax.y - emin.y;
        Vec3 use_pos = center;
        if (sx < sy) {
            use_pos.x += (sx * 0.5f + 28.0f);
        } else {
            use_pos.y += (sy * 0.5f + 28.0f);
        }
        out.push_back({ent.id, ent.kind == BrushEntityKind::HealthCharger, use_pos, center, ent.charger_pool});
    }
    return out;
}

f32 WorldSimulation::drain_charger(i32 entity_id, f32 requested_units) {
    if (requested_units <= 0.0f) return 0.0f;
    for (auto& ent : entities_) {
        if (ent.id != entity_id) continue;
        if (ent.kind != BrushEntityKind::HealthCharger && ent.kind != BrushEntityKind::SuitCharger) {
            return 0.0f;
        }
        const f32 drained = std::min(ent.charger_pool, requested_units);
        ent.charger_pool = std::max(0.0f, ent.charger_pool - drained);
        return drained;
    }
    return 0.0f;
}

WorldSimulation::CrossfireSirenEvent WorldSimulation::take_crossfire_siren_event() noexcept {
    CrossfireSirenEvent ev = pending_crossfire_siren_;
    pending_crossfire_siren_ = {};
    return ev;
}

} // namespace gsr::world
