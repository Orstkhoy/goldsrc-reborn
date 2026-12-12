#include "gsr/world/weapons.hpp"

#include "gsr/core/math.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::world {

namespace {

constexpr std::array<WeaponSpec, static_cast<std::size_t>(WeaponId::Count)> kWeaponSpecs = {{
    {
        WeaponId::Crowbar, "weapon_crowbar", "CROWBAR", "models/v_crowbar.mdl",
        "weapons/cbar_miss1.wav", "weapons/cbar_hit1.wav", "weapons/reload1.wav",
        true, true, 0, 0, 1, 25.0f, 0.36f, 0.0f, 0.0f, 72.0f, 0.045f
    },
    {
        WeaponId::Handgun9mm, "weapon_9mmhandgun", "9MM HANDGUN", "models/v_9mmhandgun.mdl",
        "weapons/pl_gun3.wav", "weapons/cbar_hit1.wav", "weapons/reload1.wav",
        false, false, 17, 150, 1, 14.0f, 0.24f, 1.35f, 0.012f, 4096.0f, 0.028f
    },
    {
        WeaponId::Magnum357, "weapon_357", ".357 MAGNUM", "models/v_357.mdl",
        "weapons/357_shot1.wav", "weapons/cbar_hit1.wav", "weapons/reload1.wav",
        false, false, 6, 36, 1, 50.0f, 0.68f, 1.85f, 0.005f, 4096.0f, 0.068f
    },
    {
        WeaponId::Shotgun, "weapon_shotgun", "SPAS-12 SHOTGUN", "models/v_shotgun.mdl",
        "weapons/sbarrel1.wav", "weapons/cbar_hit1.wav", "weapons/reload1.wav",
        false, false, 8, 64, 6, 10.0f, 0.76f, 1.55f, 0.065f, 2048.0f, 0.075f
    },
    {
        WeaponId::Mp5, "weapon_9mmar", "MP5 9MM AR", "models/v_9mmar.mdl",
        "weapons/hks1.wav", "weapons/cbar_hit1.wav", "weapons/reload1.wav",
        false, true, 50, 200, 1, 12.0f, 0.095f, 1.45f, 0.032f, 4096.0f, 0.022f
    },
    {
        WeaponId::HandGrenade, "weapon_handgrenade", "HAND GRENADE", "models/v_grenade.mdl",
        "weapons/g_bounce1.wav", "weapons/explode3.wav", "weapons/reload1.wav",
        false, false, 1, 10, 1, 95.0f, 0.90f, 0.45f, 0.010f, 1024.0f, 0.045f
    },
    {
        WeaponId::Crossbow, "weapon_crossbow", "CROSSBOW", "models/v_crossbow.mdl",
        "weapons/xbow_fire1.wav", "weapons/xbow_hitbod1.wav", "weapons/xbow_reload1.wav",
        false, false, 5, 50, 1, 65.0f, 0.85f, 2.20f, 0.002f, 4096.0f, 0.055f
    },
    {
        WeaponId::Rpg, "weapon_rpg", "RPG LAUNCHER", "models/v_rpg.mdl",
        "weapons/rocketfire1.wav", "weapons/explode3.wav", "weapons/reload1.wav",
        false, false, 1, 5, 1, 120.0f, 1.25f, 1.80f, 0.004f, 4096.0f, 0.110f
    },
    {
        WeaponId::Gauss, "weapon_gauss", "TAU CANNON", "models/v_gauss.mdl",
        "weapons/gauss2.wav", "weapons/electro4.wav", "weapons/reload1.wav",
        false, true, 20, 100, 1, 28.0f, 0.20f, 1.20f, 0.006f, 4096.0f, 0.040f
    },
    {
        WeaponId::Egon, "weapon_egon", "GLUON GUN", "models/v_egon.mdl",
        "weapons/egon_run3.wav", "weapons/electro4.wav", "weapons/reload1.wav",
        false, true, 20, 100, 1, 18.0f, 0.085f, 1.20f, 0.008f, 3072.0f, 0.014f
    }
}};

void append_vm_box(
    ProceduralViewmodelMesh& mesh,
    Vec3 mn,
    Vec3 mx,
    f32 u0,
    f32 u1
) {
    auto add_face = [&](Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, Vec3 n) {
        const u32 base = static_cast<u32>(mesh.vertices.size());
        mesh.vertices.push_back({{p0.x, p0.y, p0.z}, {n.x, n.y, n.z}, {u0, 0.0f}, {0.0f, 0.0f}, 5.0f});
        mesh.vertices.push_back({{p1.x, p1.y, p1.z}, {n.x, n.y, n.z}, {u1, 0.0f}, {0.0f, 0.0f}, 5.0f});
        mesh.vertices.push_back({{p2.x, p2.y, p2.z}, {n.x, n.y, n.z}, {u1, 1.0f}, {0.0f, 0.0f}, 5.0f});
        mesh.vertices.push_back({{p3.x, p3.y, p3.z}, {n.x, n.y, n.z}, {u0, 1.0f}, {0.0f, 0.0f}, 5.0f});
        mesh.indices.push_back(base + 0); mesh.indices.push_back(base + 1); mesh.indices.push_back(base + 2);
        mesh.indices.push_back(base + 0); mesh.indices.push_back(base + 2); mesh.indices.push_back(base + 3);
    };
    // +Y top
    add_face({mn.x, mx.y, mx.z}, {mx.x, mx.y, mx.z}, {mx.x, mx.y, mn.z}, {mn.x, mx.y, mn.z}, {0, 1, 0});
    // -Y bottom
    add_face({mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mn.y, mx.z}, {mn.x, mn.y, mx.z}, {0, -1, 0});
    // +X right
    add_face({mx.x, mn.y, mx.z}, {mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z}, {mx.x, mx.y, mx.z}, {1, 0, 0});
    // -X left
    add_face({mn.x, mn.y, mn.z}, {mn.x, mn.y, mx.z}, {mn.x, mx.y, mx.z}, {mn.x, mx.y, mn.z}, {-1, 0, 0});
    // +Z back (toward player)
    add_face({mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}, {0, 0, 1});
    // -Z front (barrel tip)
    add_face({mx.x, mn.y, mn.z}, {mn.x, mn.y, mn.z}, {mn.x, mx.y, mn.z}, {mx.x, mx.y, mn.z}, {0, 0, -1});
}

} // namespace

const WeaponSpec& weapon_spec(WeaponId id) noexcept {
    const std::size_t idx = static_cast<std::size_t>(id);
    return kWeaponSpecs[idx < kWeaponSpecs.size() ? idx : 0u];
}

ProceduralViewmodelMesh build_procedural_viewmodel(WeaponId id) {
    ProceduralViewmodelMesh mesh{};
    // 64x16 4-band procedural weapon skin texture:
    // u in [0.00..0.25]: dark gunmetal, [0.25..0.50]: brushed steel,
    // [0.50..0.75]: iconic red/amber accent, [0.75..1.00]: HEV orange glove!
    mesh.texture.name = "gsr_proc_vm";
    mesh.texture.width = 64;
    mesh.texture.height = 16;
    mesh.texture.rgba8.resize(64u * 16u * 4u, 255u);
    for (u32 y = 0; y < 16; ++y) {
        for (u32 x = 0; x < 64; ++x) {
            u8 r = 46, g = 50, b = 56;
            if (x >= 16 && x < 32) { r = 148; g = 156; b = 168; }      // steel
            else if (x >= 32 && x < 48) { r = 196; g = 42; b = 32; }   // red crowbar / sight
            else if (x >= 48) { r = 212; g = 118; b = 22; }            // HEV orange sleeve
            const std::size_t idx = (static_cast<std::size_t>(y) * 64u + x) * 4u;
            mesh.texture.rgba8[idx + 0] = r;
            mesh.texture.rgba8[idx + 1] = g;
            mesh.texture.rgba8[idx + 2] = b;
            mesh.texture.rgba8[idx + 3] = 255u;
        }
    }

    // HEV right hand gripping weapon (camera-space Y-up, -Z forward)
    append_vm_box(mesh, {3.8f, -7.8f, -10.5f}, {6.4f, -4.6f, -5.0f}, 0.78f, 0.96f);

    switch (id) {
        case WeaponId::Crowbar:
            // Classic red shaft + steel forked tip
            append_vm_box(mesh, {4.4f, -6.5f, -18.0f}, {5.4f, -1.5f, -7.0f}, 0.54f, 0.72f);
            append_vm_box(mesh, {4.3f, -1.5f, -21.5f}, {5.5f,  0.4f, -16.8f}, 0.28f, 0.46f);
            break;
        case WeaponId::Handgun9mm:
            // Matte black Glock slide + grip + bright front sight
            append_vm_box(mesh, {4.1f, -5.2f, -17.5f}, {5.9f, -3.4f, -7.5f}, 0.04f, 0.22f);
            append_vm_box(mesh, {4.3f, -7.5f, -10.2f}, {5.7f, -4.8f, -7.8f}, 0.04f, 0.22f);
            append_vm_box(mesh, {4.8f, -3.4f, -17.2f}, {5.2f, -3.0f, -16.2f}, 0.54f, 0.72f);
            break;
        case WeaponId::Magnum357:
            // Brushed stainless long barrel + cylinder + dark grip
            append_vm_box(mesh, {4.2f, -4.9f, -22.0f}, {5.8f, -3.3f, -8.5f}, 0.28f, 0.46f);
            append_vm_box(mesh, {3.8f, -5.4f, -13.5f}, {6.2f, -3.2f, -10.2f}, 0.28f, 0.46f);
            append_vm_box(mesh, {4.3f, -7.6f, -10.0f}, {5.7f, -4.8f, -7.8f}, 0.04f, 0.22f);
            break;
        case WeaponId::Shotgun:
            // SPAS-12 twin barrel + vented heatshield + pump
            append_vm_box(mesh, {3.8f, -5.6f, -25.5f}, {6.2f, -3.3f, -6.0f}, 0.04f, 0.22f);
            append_vm_box(mesh, {4.2f, -6.2f, -23.0f}, {5.8f, -5.0f, -12.0f}, 0.28f, 0.46f);
            break;
        case WeaponId::HandGrenade:
            append_vm_box(mesh, {4.1f, -5.8f, -13.5f}, {6.1f, -3.2f, -10.5f}, 0.04f, 0.22f);
            append_vm_box(mesh, {4.6f, -3.2f, -12.6f}, {5.6f, -2.4f, -11.4f}, 0.54f, 0.72f);
            break;
        case WeaponId::Crossbow:
            append_vm_box(mesh, {4.1f, -5.4f, -23.0f}, {5.9f, -3.5f, -6.5f}, 0.04f, 0.22f);
            append_vm_box(mesh, {0.5f, -4.7f, -22.0f}, {9.5f, -4.0f, -20.5f}, 0.28f, 0.46f);
            break;
        case WeaponId::Rpg:
            append_vm_box(mesh, {3.4f, -6.0f, -28.0f}, {6.8f, -2.6f, -4.0f}, 0.04f, 0.22f);
            append_vm_box(mesh, {4.2f, -2.6f, -25.0f}, {6.0f, -1.7f, -22.5f}, 0.54f, 0.72f);
            break;
        case WeaponId::Gauss:
            append_vm_box(mesh, {3.6f, -5.8f, -24.5f}, {6.6f, -2.8f, -6.0f}, 0.28f, 0.46f);
            append_vm_box(mesh, {4.2f, -4.8f, -26.5f}, {6.0f, -3.4f, -22.0f}, 0.78f, 0.96f);
            break;
        case WeaponId::Egon:
            append_vm_box(mesh, {3.6f, -5.6f, -25.0f}, {6.6f, -2.9f, -6.0f}, 0.28f, 0.46f);
            append_vm_box(mesh, {4.4f, -4.8f, -27.5f}, {5.8f, -3.6f, -24.0f}, 0.54f, 0.72f);
            break;
        case WeaponId::Mp5:
        default:
            // MP5 receiver + barrel + curved magazine + foregrip
            append_vm_box(mesh, {3.8f, -5.5f, -22.5f}, {6.2f, -3.0f, -6.5f}, 0.04f, 0.22f);
            append_vm_box(mesh, {4.5f, -9.2f, -15.5f}, {5.5f, -5.4f, -13.2f}, 0.04f, 0.22f);
            append_vm_box(mesh, {4.6f, -3.0f, -21.8f}, {5.4f, -2.3f, -20.5f}, 0.28f, 0.46f);
            break;
    }

    return mesh;
}

WeaponArsenal::WeaponArsenal() {
    reset_default_loadout();
}

void WeaponArsenal::reset_default_loadout() {
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const auto& sp = kWeaponSpecs[i];
        slots_[i].owned = true; // All 5 classic Half-Life weapons ready to test immediately!
        slots_[i].clip = sp.clip_size;
        slots_[i].reserve = sp.max_reserve / 2;
    }
    active_ = WeaponId::Handgun9mm;
    fire_cooldown_ = 0.0f;
    reload_timer_ = 0.0f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    anim_time_ = 0.0f;
    anim_state_ = 3; // Draw
    prev_fire_ = false;
    prev_alt_fire_ = false;
    mp5_grenades_ = 4;
}

void WeaponArsenal::select_weapon(WeaponId id) {
    const std::size_t idx = static_cast<std::size_t>(id);
    if (idx >= slots_.size() || !slots_[idx].owned || active_ == id) return;
    active_ = id;
    reload_timer_ = 0.0f;
    fire_cooldown_ = 0.22f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    anim_time_ = 0.0f;
    anim_state_ = 3; // Draw
}

void WeaponArsenal::cycle_weapon(int direction) {
    const int n = static_cast<int>(WeaponId::Count);
    int cur = static_cast<int>(active_);
    for (int step = 0; step < n; ++step) {
        cur = (cur + (direction >= 0 ? 1 : -1) + n) % n;
        if (slots_[static_cast<std::size_t>(cur)].owned) {
            select_weapon(static_cast<WeaponId>(cur));
            return;
        }
    }
}

bool WeaponArsenal::give_weapon(WeaponId id, int bonus_ammo) {
    const std::size_t idx = static_cast<std::size_t>(id);
    if (idx >= slots_.size()) return false;
    const auto& sp = kWeaponSpecs[idx];
    bool gave = false;
    if (!slots_[idx].owned) {
        slots_[idx].owned = true;
        slots_[idx].clip = sp.clip_size;
        gave = true;
    }
    const int add = (bonus_ammo > 0) ? bonus_ammo : sp.clip_size;
    if (add > 0 && slots_[idx].reserve < sp.max_reserve) {
        slots_[idx].reserve = std::min(sp.max_reserve, slots_[idx].reserve + add);
        gave = true;
    }
    return gave;
}

bool WeaponArsenal::give_ammo(WeaponId id, int amount) {
    const std::size_t idx = static_cast<std::size_t>(id);
    if (idx >= slots_.size() || amount <= 0) return false;
    const auto& sp = kWeaponSpecs[idx];
    if (slots_[idx].reserve >= sp.max_reserve) return false;
    slots_[idx].reserve = std::min(sp.max_reserve, slots_[idx].reserve + amount);
    return true;
}

bool WeaponArsenal::step(
    bool fire_pressed,
    bool reload_pressed,
    f32 move_speed_ups,
    bool on_ground,
    f32 dt,
    WeaponFireEvent& out_fire,
    std::string& out_aux_sound,
    bool alt_fire_pressed
) {
    dt = std::clamp(dt, 0.0f, 0.05f);
    out_aux_sound.clear();
    anim_time_ += dt;

    fire_cooldown_ = std::max(0.0f, fire_cooldown_ - dt);
    muzzle_flash_timer_ = std::max(0.0f, muzzle_flash_timer_ - dt);
    recoil_kick_ = std::max(0.0f, recoil_kick_ - dt * 0.28f);

    // Classic GoldSrc walk bobbing
    const f32 target_amp = (on_ground && move_speed_ups > 20.0f)
                               ? std::clamp(move_speed_ups / 320.0f, 0.0f, 1.0f)
                               : 0.0f;
    bob_amp_ += (target_amp - bob_amp_) * std::min(1.0f, dt * 10.0f);
    if (bob_amp_ > 0.01f) {
        bob_phase_ += dt * (7.5f + bob_amp_ * 3.5f);
    }

    auto& slot = slots_[static_cast<std::size_t>(active_)];
    const auto& spec = weapon_spec(active_);

    // Finish reload if timer elapsed
    if (reload_timer_ > 0.0f) {
        reload_timer_ -= dt;
        if (reload_timer_ <= 0.0f) {
            reload_timer_ = 0.0f;
            const int need = spec.clip_size - slot.clip;
            const int take = std::min(need, slot.reserve);
            slot.clip += take;
            slot.reserve -= take;
            anim_state_ = 0;
            anim_time_ = 0.0f;
        }
        prev_fire_ = fire_pressed;
        return false;
    }

    // Start manual reload (or auto-reload when firing empty clip)
    const bool wants_reload = reload_pressed ||
                              (!spec.melee && fire_pressed && slot.clip == 0 && slot.reserve > 0 && fire_cooldown_ <= 0.0f);
    if (wants_reload && !spec.melee && slot.clip < spec.clip_size && slot.reserve > 0) {
        reload_timer_ = spec.reload_time;
        anim_state_ = 2; // Reload
        anim_time_ = 0.0f;
        out_aux_sound = spec.reload_sound;
        prev_fire_ = fire_pressed;
        return false;
    }

    // Return attack/draw animation back to idle once cooldown settles
    if ((anim_state_ == 1 || anim_state_ == 3) && fire_cooldown_ <= 0.0f && anim_time_ > 0.35f) {
        anim_state_ = 0;
        anim_time_ = 0.0f;
    }

    const bool trigger = spec.automatic ? fire_pressed : (fire_pressed && !prev_fire_);
    const bool alt_trigger = alt_fire_pressed && !prev_alt_fire_;
    prev_fire_ = fire_pressed;
    prev_alt_fire_ = alt_fire_pressed;

    if (fire_cooldown_ > 0.0f) {
        return false;
    }

    // Secondary fire (SPAS-12 double-barrel, MP5 M203 grenade, Gauss charged blast)
    if (alt_trigger) {
        if (active_ == WeaponId::Shotgun && slot.clip > 0) {
            const int shells = std::min(2, slot.clip);
            slot.clip -= shells;
            muzzle_flash_timer_ = 0.075f;
            fire_cooldown_ = 1.15f;
            recoil_kick_ = std::min(0.18f, recoil_kick_ + 0.11f);
            anim_state_ = 1;
            anim_time_ = 0.0f;
            out_fire.weapon = active_;
            out_fire.melee = false;
            out_fire.is_alt_fire = true;
            out_fire.explosive = false;
            out_fire.splash_radius = 0.0f;
            out_fire.pellets = shells * 6;
            out_fire.damage_per_pellet = spec.damage;
            out_fire.spread = 0.095f;
            out_fire.range = spec.range;
            out_fire.recoil_kick = 0.11f;
            out_fire.fire_sound = "weapons/dbarrel1.wav";
            out_fire.hit_sound = spec.hit_sound;
            return true;
        }
        if (active_ == WeaponId::Mp5 && mp5_grenades_ > 0) {
            --mp5_grenades_;
            muzzle_flash_timer_ = 0.075f;
            fire_cooldown_ = 1.00f;
            recoil_kick_ = std::min(0.18f, recoil_kick_ + 0.09f);
            anim_state_ = 1;
            anim_time_ = 0.0f;
            out_fire.weapon = active_;
            out_fire.melee = false;
            out_fire.is_alt_fire = true;
            out_fire.explosive = true;
            out_fire.splash_radius = 180.0f;
            out_fire.pellets = 1;
            out_fire.damage_per_pellet = 100.0f;
            out_fire.spread = 0.008f;
            out_fire.range = 2048.0f;
            out_fire.recoil_kick = 0.09f;
            out_fire.fire_sound = "weapons/glauncher.wav";
            out_fire.hit_sound = "weapons/explode3.wav";
            return true;
        }
        if (active_ == WeaponId::Gauss && slot.clip > 0) {
            const int cells = std::min(4, slot.clip);
            slot.clip -= cells;
            muzzle_flash_timer_ = 0.085f;
            fire_cooldown_ = 0.85f;
            recoil_kick_ = std::min(0.18f, recoil_kick_ + 0.10f);
            anim_state_ = 1;
            anim_time_ = 0.0f;
            out_fire.weapon = active_;
            out_fire.melee = false;
            out_fire.is_alt_fire = true;
            out_fire.explosive = true;
            out_fire.splash_radius = 96.0f;
            out_fire.pellets = 1;
            out_fire.damage_per_pellet = 25.0f * static_cast<f32>(cells);
            out_fire.spread = 0.002f;
            out_fire.range = spec.range;
            out_fire.recoil_kick = 0.10f;
            out_fire.fire_sound = "weapons/gauss2.wav";
            out_fire.hit_sound = "weapons/electro4.wav";
            return true;
        }
    }

    if (!trigger) {
        return false;
    }
    if (!spec.melee && slot.clip <= 0) {
        return false;
    }

    if (!spec.melee) {
        --slot.clip;
        muzzle_flash_timer_ = 0.055f;
    }
    fire_cooldown_ = spec.fire_interval;
    recoil_kick_ = std::min(0.14f, recoil_kick_ + spec.recoil_kick);
    anim_state_ = 1; // Attack / fire
    anim_time_ = 0.0f;

    out_fire.weapon = active_;
    out_fire.melee = spec.melee;
    out_fire.is_alt_fire = false;
    out_fire.explosive = (active_ == WeaponId::HandGrenade || active_ == WeaponId::Rpg);
    out_fire.splash_radius = out_fire.explosive ? 190.0f : 0.0f;
    out_fire.pellets = spec.pellets;
    out_fire.damage_per_pellet = spec.damage;
    out_fire.spread = spec.spread;
    out_fire.range = spec.range;
    out_fire.recoil_kick = spec.recoil_kick;
    out_fire.fire_sound = spec.fire_sound;
    out_fire.hit_sound = spec.hit_sound;
    return true;
}

} // namespace gsr::world
