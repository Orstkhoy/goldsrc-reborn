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
        true, true, 0, 0, 1, 25.0f, 0.36f, 0.0f, 0.0f, 72.0f, 0.045f, 1u, 0u
    },
    {
        WeaponId::Handgun9mm, "weapon_9mmhandgun", "9MM HANDGUN", "models/v_9mmhandgun.mdl",
        "weapons/pl_gun3.wav", "weapons/cbar_hit1.wav", "weapons/reload1.wav",
        false, false, 17, 150, 1, 14.0f, 0.24f, 1.35f, 0.01f, 4096.0f, 0.028f, 2u, 0u
    },
    {
        WeaponId::Magnum357, "weapon_357", ".357 MAGNUM", "models/v_357.mdl",
        "weapons/357_shot1.wav", "weapons/cbar_hit1.wav", "weapons/reload1.wav",
        false, false, 6, 36, 1, 50.0f, 0.68f, 1.85f, 0.00873f, 4096.0f, 0.068f, 2u, 1u
    },
    {
        WeaponId::Shotgun, "weapon_shotgun", "SPAS-12 SHOTGUN", "models/v_shotgun.mdl",
        "weapons/sbarrel1.wav", "weapons/cbar_hit1.wav", "weapons/reload1.wav",
        false, false, 8, 64, 6, 10.0f, 0.76f, 1.55f, 0.08716f, 2048.0f, 0.075f, 3u, 1u
    },
    {
        WeaponId::Mp5, "weapon_9mmar", "MP5 9MM AR", "models/v_9mmar.mdl",
        "weapons/hks1.wav", "weapons/cbar_hit1.wav", "weapons/reload1.wav",
        false, true, 50, 200, 1, 12.0f, 0.095f, 1.45f, 0.02618f, 4096.0f, 0.022f, 3u, 0u
    },
    {
        WeaponId::HandGrenade, "weapon_handgrenade", "HAND GRENADE", "models/v_grenade.mdl",
        "weapons/g_bounce1.wav", "weapons/explode3.wav", "weapons/reload1.wav",
        false, false, 0, 10, 1, 100.0f, 0.75f, 0.0f, 0.008f, 1024.0f, 0.045f, 5u, 0u
    },
    {
        WeaponId::Crossbow, "weapon_crossbow", "CROSSBOW", "models/v_crossbow.mdl",
        "weapons/xbow_fire1.wav", "weapons/xbow_hitbod1.wav", "weapons/xbow_reload1.wav",
        false, false, 5, 50, 1, 50.0f, 0.75f, 4.50f, 0.001f, 4096.0f, 0.055f, 3u, 2u
    },
    {
        WeaponId::Rpg, "weapon_rpg", "RPG LAUNCHER", "models/v_rpg.mdl",
        "weapons/rocketfire1.wav", "weapons/explode3.wav", "", // v_rpg reloads silently
        false, false, 1, 5, 1, 120.0f, 1.50f, 2.00f, 0.002f, 4096.0f, 0.110f, 4u, 0u
    },
    {
        WeaponId::Gauss, "weapon_gauss", "TAU CANNON", "models/v_gauss.mdl",
        "weapons/gauss2.wav", "weapons/electro4.wav", "weapons/reload1.wav",
        false, true, 0, 100, 1, 20.0f, 0.20f, 0.0f, 0.002f, 4096.0f, 0.040f, 4u, 1u
    },
    {
        WeaponId::Egon, "weapon_egon", "GLUON GUN", "models/v_egon.mdl",
        "weapons/egon_run3.wav", "weapons/electro4.wav", "weapons/reload1.wav",
        false, true, 0, 100, 1, 14.0f, 0.10f, 0.0f, 0.002f, 2048.0f, 0.012f, 4u, 2u
    },
    {
        WeaponId::Satchel, "weapon_satchel", "SATCHEL CHARGE", "models/v_satchel.mdl",
        "weapons/g_bounce1.wav", "weapons/explode3.wav", "weapons/reload1.wav",
        false, false, 0, 5, 1, 150.0f, 0.55f, 0.0f, 0.0f, 512.0f, 0.040f, 5u, 1u
    },
    {
        WeaponId::Hornetgun, "weapon_hornetgun", "HIVEHAND", "models/v_hgun.mdl",
        "agrunt/ag_fire1.wav", "hornet/ag_hornethit1.wav", "weapons/reload1.wav",
        false, true, 0, 8, 1, 10.0f, 0.25f, 0.0f, 0.015f, 2048.0f, 0.018f, 4u, 3u
    },
    {
        WeaponId::Tripmine, "weapon_tripmine", "TRIPMINE", "models/v_tripmine.mdl",
        "weapons/mine_deploy.wav", "weapons/explode3.wav", "weapons/reload1.wav",
        false, false, 0, 5, 1, 150.0f, 0.55f, 0.0f, 0.0f, 128.0f, 0.030f, 5u, 2u
    },
    {
        WeaponId::Snark, "weapon_snark", "SNARK", "models/v_squeak.mdl",
        "squeek/sqk_hunt2.wav", "squeek/sqk_blast1.wav", "weapons/reload1.wav",
        false, false, 0, 15, 1, 10.0f, 0.35f, 0.0f, 0.010f, 512.0f, 0.025f, 5u, 3u
    }
}};

constexpr f32 kShellStartS = 0.60f;
constexpr f32 kShellInsertS = 0.50f;
constexpr f32 kThrowableUseS = 0.60f;
constexpr f32 kSatchelRadioS = 0.50f;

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

Vec3 launch_velocity(ProjectileKind kind, Vec3 dir_goldsrc, f32 speed) noexcept {
    Vec3 out = math::scale(dir_goldsrc, speed);
    if (kind == ProjectileKind::HandGrenade || kind == ProjectileKind::Mp5Grenade) out.z += 110.0f;
    if (kind == ProjectileKind::Snark) out.z += 65.0f;
    return out;
}

f32 projectile_gravity(ProjectileKind kind) noexcept {
    switch (kind) {
        case ProjectileKind::Mp5Grenade:    return 800.0f;
        case ProjectileKind::HandGrenade:
        case ProjectileKind::SatchelCharge: return 600.0f;
        case ProjectileKind::CrossbowBolt:  return 120.0f;
        case ProjectileKind::Snark:         return 720.0f;
        default:                            return 0.0f;
    }
}

Vec3 steer_rocket(Vec3 velocity_goldsrc, Vec3 at_goldsrc, std::optional<Vec3> laser_dot_goldsrc, f32 dt) noexcept {
    const f32 speed = math::length(velocity_goldsrc);
    if (speed < 1e-3f) return velocity_goldsrc;
    Vec3 dir = math::scale(velocity_goldsrc, 1.0f / speed);
    const Vec3 to = laser_dot_goldsrc ? math::sub(*laser_dot_goldsrc, at_goldsrc) : Vec3{};
    if (const f32 distance = math::length(to); distance > 8.0f) {
        const f32 turn = std::min(1.0f, dt * 5.5f);
        dir = math::normalize(math::add(math::scale(dir, 1.0f - turn), math::scale(to, turn / distance)));
    }
    return math::scale(dir, std::min(1200.0f, speed + 1400.0f * dt));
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
        case WeaponId::Hornetgun:
            append_vm_box(mesh, {-0.07f, -0.10f, -0.58f}, {0.07f, 0.05f, -0.16f}, 0.50f, 0.75f);
            append_vm_box(mesh, {-0.03f, -0.05f, -0.72f}, {0.03f, 0.02f, -0.56f}, 0.75f, 1.00f);
            break;
        case WeaponId::Tripmine:
            append_vm_box(mesh, {-0.09f, -0.08f, -0.46f}, {0.09f, 0.04f, -0.34f}, 0.00f, 0.25f);
            append_vm_box(mesh, {-0.03f,  0.04f, -0.42f}, {0.03f, 0.07f, -0.38f}, 0.50f, 0.75f);
            break;
        case WeaponId::Snark:
            append_vm_box(mesh, {-0.05f, -0.08f, -0.48f}, {0.05f, 0.03f, -0.30f}, 0.50f, 0.75f);
            append_vm_box(mesh, {-0.02f,  0.02f, -0.52f}, {0.02f, 0.05f, -0.46f}, 0.75f, 1.00f);
            break;
        case WeaponId::Satchel:
            append_vm_box(mesh, {3.4f, -6.4f, -15.5f}, {6.8f, -2.8f, -9.5f}, 0.04f, 0.22f);
            append_vm_box(mesh, {4.6f, -2.8f, -13.4f}, {5.6f, -2.1f, -11.6f}, 0.54f, 0.72f);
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

void WeaponArsenal::set_anim(ModAnimState state) noexcept {
    anim_state_ = state;
    anim_time_ = 0.0f;
    ++anim_serial_;
    if (state == ModAnimState::Attack || state == ModAnimState::AttackAlt) {
        ++attack_serial_;
    }
}

void WeaponArsenal::reset_action_timers() noexcept {
    shell_phase_ = 0u;
    pump_timer_ = 0.0f;
    throwable_timer_ = 0.0f;
    satchel_radio_timer_ = 0.0f;
}

void WeaponArsenal::advance_shell_reload(WeaponSlotState& slot, std::string& out_aux_sound) {
    const auto& spec = weapon_spec(active_);
    if (shell_phase_ == 2u && slot.reserve > 0 && slot.clip < spec.clip_size) {
        ++slot.clip;
        --slot.reserve;
    }
    if (slot.clip >= spec.clip_size || slot.reserve <= 0) {
        reload_timer_ = 0.0f;
        shell_phase_ = 0u;
        set_anim(ModAnimState::ReloadFinish);
        out_aux_sound = "weapons/scock1.wav";
        return;
    }
    shell_phase_ = 2u;
    reload_timer_ = kShellInsertS;
    set_anim(ModAnimState::ReloadInsert);
    out_aux_sound = spec.reload_sound;
}

void WeaponArsenal::finish_throwable_use() {
    throwable_timer_ = 0.0f;
    WeaponSlotState& slot = slots_[static_cast<std::size_t>(active_)];
    if (slot.reserve > 0) {
        // Take out the next one (a tripmine already showed its draw while the mine was placed)
        if (active_ != WeaponId::Tripmine) set_anim(ModAnimState::Draw);
        return;
    }
    // Used the last one: switch to the best weapon that still has ammo
    static constexpr std::array<WeaponId, 10> kPreference = {
        WeaponId::Mp5, WeaponId::Shotgun, WeaponId::Magnum357, WeaponId::Crossbow, WeaponId::Gauss,
        WeaponId::Egon, WeaponId::Hornetgun, WeaponId::Handgun9mm, WeaponId::Rpg, WeaponId::Crowbar
    };
    for (const WeaponId id : kPreference) {
        const auto& cand = slots_[static_cast<std::size_t>(id)];
        if (cand.owned && (cand.clip > 0 || cand.reserve > 0 || id == WeaponId::Crowbar)) {
            slot.owned = false;
            select_weapon(id);
            return;
        }
    }
}

WeaponArsenal::WeaponArsenal() {
    reset_default_loadout();
}

void WeaponArsenal::reset_default_loadout() {
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const auto& sp = kWeaponSpecs[i];
        slots_[i].owned = true; // All 14 classic Half-Life 1 weapons ready to test immediately!
        slots_[i].clip = sp.clip_size;
        slots_[i].reserve = (sp.id == WeaponId::Hornetgun)
            ? sp.max_reserve
            : ((sp.max_reserve > 0) ? std::max(1, sp.max_reserve / 2) : 0);
    }
    active_ = WeaponId::Handgun9mm;
    fire_cooldown_ = 0.0f;
    reload_timer_ = 0.0f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    set_anim(ModAnimState::Draw);
    prev_fire_ = false;
    prev_alt_fire_ = false;
    mp5_grenades_ = 4;
    zoom_fov_ = 0.0f;
    rpg_laser_on_ = true;
    gauss_charging_ = false;
    gauss_charge_ = 0.0f;
    gauss_charge_time_ = 0.0f;
    gauss_cell_accum_ = 0.0f;
    gauss_cells_loaded_ = 0;
    grenade_primed_ = false;
    grenade_fuse_ = 3.0f;
    egon_firing_ = false;
    active_satchels_ = 0;
    hornet_regen_accum_ = 0.0f;
    reset_action_timers();
}

void WeaponArsenal::reset_empty_loadout() {
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        slots_[i].owned = false;
        slots_[i].clip = 0;
        slots_[i].reserve = 0;
    }
    active_ = WeaponId::Crowbar;
    fire_cooldown_ = 0.0f;
    reload_timer_ = 0.0f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    set_anim(ModAnimState::Idle);
    prev_fire_ = false;
    prev_alt_fire_ = false;
    mp5_grenades_ = 0;
    zoom_fov_ = 0.0f;
    rpg_laser_on_ = true;
    gauss_charging_ = false;
    gauss_charge_ = 0.0f;
    gauss_charge_time_ = 0.0f;
    gauss_cell_accum_ = 0.0f;
    gauss_cells_loaded_ = 0;
    grenade_primed_ = false;
    grenade_fuse_ = 3.0f;
    egon_firing_ = false;
    active_satchels_ = 0;
    hornet_regen_accum_ = 0.0f;
    reset_action_timers();
}

bool WeaponArsenal::has_any_weapon() const noexcept {
    for (const auto& sl : slots_) {
        if (sl.owned) return true;
    }
    return false;
}

void WeaponArsenal::reset_deathmatch_loadout() {
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        slots_[i].owned = false;
        slots_[i].clip = 0;
        slots_[i].reserve = 0;
    }
    // Authentic Half-Life 1 Deathmatch starting loadout: Crowbar + 9mm Handgun (17/68)
    slots_[static_cast<std::size_t>(WeaponId::Crowbar)].owned = true;
    auto& pistol = slots_[static_cast<std::size_t>(WeaponId::Handgun9mm)];
    pistol.owned = true;
    pistol.clip = kWeaponSpecs[static_cast<std::size_t>(WeaponId::Handgun9mm)].clip_size;
    pistol.reserve = 68;
    active_ = WeaponId::Handgun9mm;
    fire_cooldown_ = 0.0f;
    reload_timer_ = 0.0f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    bob_phase_ = 0.0f;
    bob_amp_ = 0.0f;
    set_anim(ModAnimState::Draw);
    prev_fire_ = false;
    prev_alt_fire_ = false;
    mp5_grenades_ = 0;
    zoom_fov_ = 0.0f;
    rpg_laser_on_ = true;
    gauss_charging_ = false;
    gauss_charge_ = 0.0f;
    gauss_charge_time_ = 0.0f;
    gauss_cell_accum_ = 0.0f;
    gauss_cells_loaded_ = 0;
    grenade_primed_ = false;
    grenade_fuse_ = 3.0f;
    egon_firing_ = false;
    active_satchels_ = 0;
    hornet_regen_accum_ = 0.0f;
    reset_action_timers();
}

void WeaponArsenal::select_weapon(WeaponId id) {
    const std::size_t idx = static_cast<std::size_t>(id);
    if (idx >= slots_.size() || !slots_[idx].owned || active_ == id) return;
    if (active_ == WeaponId::HandGrenade && grenade_primed_) {
        WeaponSlotState& hg = slots_[static_cast<std::size_t>(WeaponId::HandGrenade)];
        if (hg.reserve > 0) {
            --hg.reserve;
        }
        if (hg.reserve <= 0) {
            hg.owned = false;
        }
    }
    if (throwable_timer_ > 0.0f) {
        // Switched away before the last throw finished
        auto& used = slots_[static_cast<std::size_t>(active_)];
        used.owned = used.owned && used.reserve > 0;
    }
    reset_action_timers();
    active_ = id;
    reload_timer_ = 0.0f;
    fire_cooldown_ = 0.22f;
    muzzle_flash_timer_ = 0.0f;
    recoil_kick_ = 0.0f;
    set_anim(ModAnimState::Draw);
    zoom_fov_ = 0.0f;
    gauss_charging_ = false;
    gauss_charge_ = 0.0f;
    gauss_charge_time_ = 0.0f;
    gauss_cell_accum_ = 0.0f;
    gauss_cells_loaded_ = 0;
    grenade_primed_ = false;
    grenade_fuse_ = 3.0f;
    egon_firing_ = false;
}

void WeaponArsenal::cancel_active_actions() noexcept {
    gauss_charging_ = false;
    gauss_charge_ = 0.0f;
    gauss_charge_time_ = 0.0f;
    gauss_cell_accum_ = 0.0f;
    gauss_cells_loaded_ = 0;
    egon_firing_ = false;
    grenade_primed_ = false;
    grenade_fuse_ = 3.0f;
    zoom_fov_ = 0.0f;
    prev_fire_ = false;
    prev_alt_fire_ = false;
}

bool WeaponArsenal::select_slot(u8 slot_num) {
    if (slot_num < 1u || slot_num > 5u) return false;
    std::vector<WeaponId> bucket;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].owned && kWeaponSpecs[i].hud_slot == slot_num) {
            bucket.push_back(static_cast<WeaponId>(i));
        }
    }
    if (bucket.empty()) return false;
    std::sort(bucket.begin(), bucket.end(), [](WeaponId a, WeaponId b) {
        return kWeaponSpecs[static_cast<std::size_t>(a)].hud_slot_pos <
               kWeaponSpecs[static_cast<std::size_t>(b)].hud_slot_pos;
    });
    for (std::size_t i = 0; i < bucket.size(); ++i) {
        if (bucket[i] == active_) {
            const WeaponId next_id = bucket[(i + 1u) % bucket.size()];
            select_weapon(next_id);
            return true;
        }
    }
    select_weapon(bucket.front());
    return true;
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
    const bool had_active = has_active_weapon();
    bool gave = false;
    if (!slots_[idx].owned) {
        slots_[idx].owned = true;
        slots_[idx].clip = sp.clip_size;
        gave = true;
        if (!had_active) {
            active_ = id;
            set_anim(ModAnimState::Draw);
        }
    }
    int default_add = sp.clip_size;
    if (default_add == 0 && !sp.melee) {
        if (id == WeaponId::HandGrenade) {
            default_add = 5;
        } else if (id == WeaponId::Hornetgun) {
            default_add = 8;
        } else if (id == WeaponId::Tripmine) {
            default_add = 1;
        } else if (id == WeaponId::Snark) {
            default_add = 5;
        } else if (id == WeaponId::Satchel) {
            default_add = 2;
        } else if (id == WeaponId::Gauss || id == WeaponId::Egon) {
            default_add = 20;
        }
    }
    const int add = (bonus_ammo > 0) ? bonus_ammo : default_add;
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

bool WeaponArsenal::give_mp5_grenades(int amount) {
    if (amount <= 0 || mp5_grenades_ >= 10) return false;
    mp5_grenades_ = std::min(10, mp5_grenades_ + amount);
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
    if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
    dt = std::clamp(dt, 0.0f, 0.05f);
    if (!std::isfinite(move_speed_ups)) move_speed_ups = 0.0f;
    out_aux_sound.clear();
    out_fire = WeaponFireEvent{};
    anim_time_ += dt;

    fire_cooldown_ = std::max(0.0f, fire_cooldown_ - dt);
    muzzle_flash_timer_ = std::max(0.0f, muzzle_flash_timer_ - dt);
    recoil_kick_ = std::max(0.0f, recoil_kick_ - dt * 0.28f);

    // Classic GoldSrc walk bobbing
    const f32 target_amp = (on_ground && move_speed_ups > 20.0f)
                               ? std::clamp(move_speed_ups / 320.0f, 0.0f, 1.0f)
                               : 0.0f;
    bob_amp_ += (target_amp - bob_amp_) * (1.0f - std::exp(-10.0f * dt));
    if (bob_amp_ > 0.01f) {
        bob_phase_ += dt * (7.5f + bob_amp_ * 3.5f);
    }

    auto& slot = slots_[static_cast<std::size_t>(active_)];
    if (!slot.owned) {
        prev_fire_ = fire_pressed;
        prev_alt_fire_ = alt_fire_pressed;
        return false;
    }
    const auto& spec = weapon_spec(active_);
    const bool uses_clip = (!spec.melee && spec.clip_size > 0);

    if (pump_timer_ > 0.0f) {
        pump_timer_ -= dt;
        if (pump_timer_ <= 0.0f) out_aux_sound = "weapons/scock1.wav";
    }
    if (satchel_radio_timer_ > 0.0f) {
        satchel_radio_timer_ -= dt;
        if (satchel_radio_timer_ <= 0.0f) {
            satchel_radio_timer_ = 0.0f;
            if (active_ == WeaponId::Satchel) set_anim(ModAnimState::Draw);
        }
    }
    if (throwable_timer_ > 0.0f) {
        throwable_timer_ -= dt;
        prev_fire_ = fire_pressed;
        prev_alt_fire_ = alt_fire_pressed;
        if (throwable_timer_ <= 0.0f) finish_throwable_use();
        return false;
    }

    // Finish reload if timer elapsed (a loaded shotgun can fire in the middle of loading shells)
    if (reload_timer_ > 0.0f && shell_phase_ != 0u && slot.clip > 0 &&
        ((fire_pressed && !prev_fire_) || (alt_fire_pressed && !prev_alt_fire_))) {
        reload_timer_ = 0.0f;
        shell_phase_ = 0u;
    }
    if (reload_timer_ > 0.0f) {
        reload_timer_ -= dt;
        if (reload_timer_ <= 0.0f && shell_phase_ != 0u) {
            advance_shell_reload(slot, out_aux_sound);
        } else if (reload_timer_ <= 0.0f) {
            reload_timer_ = 0.0f;
            const int need = spec.clip_size - slot.clip;
            const int take = std::min(need, slot.reserve);
            slot.clip += take;
            slot.reserve -= take;
            set_anim(ModAnimState::Idle);
        }
        prev_fire_ = fire_pressed;
        prev_alt_fire_ = alt_fire_pressed;
        egon_firing_ = false;
        return false;
    }

    // Start manual reload (or auto-reload when firing empty clip) for clip-fed weapons
    const bool wants_reload = reload_pressed ||
                              (uses_clip && (fire_pressed || (alt_fire_pressed && (active_ == WeaponId::Handgun9mm || active_ == WeaponId::Shotgun))) &&
                               slot.clip == 0 && slot.reserve > 0 && fire_cooldown_ <= 0.0f);
    if (wants_reload && uses_clip && slot.clip < spec.clip_size && slot.reserve > 0) {
        zoom_fov_ = 0.0f;
        if (active_ == WeaponId::Shotgun) {
            shell_phase_ = 1u;
            reload_timer_ = kShellStartS;
            set_anim(ModAnimState::ReloadStart);
        } else {
            shell_phase_ = 0u;
            reload_timer_ = spec.reload_time;
            set_anim(ModAnimState::Reload);
            out_aux_sound = spec.reload_sound;
        }
        prev_fire_ = fire_pressed;
        prev_alt_fire_ = alt_fire_pressed;
        egon_firing_ = false;
        return false;
    }

    // Return attack/draw animation back to idle once cooldown settles
    const bool egon_held = active_ == WeaponId::Egon && fire_pressed && slot.reserve > 0;
    if ((anim_state_ == ModAnimState::Attack || anim_state_ == ModAnimState::AttackAlt ||
         anim_state_ == ModAnimState::ReloadFinish || anim_state_ == ModAnimState::Draw) &&
        fire_cooldown_ <= 0.0f && anim_time_ > 0.35f && !egon_held) {
        set_anim(ModAnimState::Idle);
    }

    const bool fire_just_pressed = fire_pressed && !prev_fire_;
    const bool fire_just_released = !fire_pressed && prev_fire_;
    const bool alt_just_pressed = alt_fire_pressed && !prev_alt_fire_;
    const bool alt_just_released = !alt_fire_pressed && prev_alt_fire_;
    prev_fire_ = fire_pressed;
    prev_alt_fire_ = alt_fire_pressed;
    egon_firing_ = false;

    // Regenerate Hivehand hornets automatically (+1 every 0.5s up to max_reserve = 8 whenever owned)
    {
        auto& hg_slot = slots_[static_cast<std::size_t>(WeaponId::Hornetgun)];
        const int hg_max = kWeaponSpecs[static_cast<std::size_t>(WeaponId::Hornetgun)].max_reserve;
        if (hg_slot.owned && hg_slot.reserve < hg_max && !(active_ == WeaponId::Hornetgun && (fire_pressed || alt_fire_pressed))) {
            hornet_regen_accum_ += dt;
            while (hornet_regen_accum_ >= 0.50f && hg_slot.reserve < hg_max) {
                hornet_regen_accum_ -= 0.50f;
                ++hg_slot.reserve;
            }
        } else {
            hornet_regen_accum_ = 0.0f;
        }
    }

    // 0a. HIVEHAND / HORNETGUN (LMB = homing hornet 0.25s; RMB = rapid unguided hornet stream 0.10s)
    if (active_ == WeaponId::Hornetgun) {
        const bool want_alt = alt_fire_pressed && !fire_pressed;
        if ((fire_pressed || alt_fire_pressed) && fire_cooldown_ <= 0.0f && slot.reserve > 0) {
            --slot.reserve;
            hornet_regen_accum_ = 0.0f;
            muzzle_flash_timer_ = 0.045f;
            fire_cooldown_ = want_alt ? 0.10f : spec.fire_interval;
            recoil_kick_ = std::min(0.08f, recoil_kick_ + (want_alt ? 0.014f : spec.recoil_kick));
            set_anim(ModAnimState::Attack);

            out_fire.weapon = WeaponId::Hornetgun;
            out_fire.projectile = ProjectileKind::Hornet;
            out_fire.is_alt_fire = want_alt;
            out_fire.projectile_speed = want_alt ? 920.0f : 640.0f;
            out_fire.fuse_seconds = 4.5f;
            out_fire.pellets = 1;
            out_fire.damage_per_pellet = want_alt ? 12.0f : 10.0f;
            out_fire.spread = want_alt ? 0.035f : 0.012f;
            out_fire.range = spec.range;
            out_fire.recoil_kick = spec.recoil_kick;
            out_fire.fire_sound = spec.fire_sound;
            out_fire.hit_sound = spec.hit_sound;
            return true;
        }
        return false;
    }

    // 0b. LASER TRIPMINE (LMB places wall-mounted mine within 128u; Engine refunds ammo if no wall within reach)
    if (active_ == WeaponId::Tripmine) {
        if (fire_just_pressed && fire_cooldown_ <= 0.0f && slot.reserve > 0) {
            --slot.reserve;
            fire_cooldown_ = spec.fire_interval;
            recoil_kick_ = 0.025f;
            set_anim(ModAnimState::Draw);
            throwable_timer_ = kThrowableUseS;

            out_fire.weapon = WeaponId::Tripmine;
            out_fire.projectile = ProjectileKind::Tripmine;
            out_fire.explosive = true;
            out_fire.splash_radius = 260.0f;
            out_fire.projectile_speed = 0.0f;
            out_fire.fuse_seconds = 99999.0f;
            out_fire.pellets = 1;
            out_fire.damage_per_pellet = 150.0f;
            out_fire.range = 128.0f;
            out_fire.fire_sound = spec.fire_sound;
            out_fire.hit_sound = spec.hit_sound;
            return true;
        }
        return false;
    }

    // 0c. SNARK (LMB deploys live hopping/chasing monster_snark critter with 15s acid-pop fuse)
    if (active_ == WeaponId::Snark) {
        if (fire_just_pressed && fire_cooldown_ <= 0.0f && slot.reserve > 0) {
            --slot.reserve;
            fire_cooldown_ = spec.fire_interval;
            recoil_kick_ = 0.025f;
            set_anim(ModAnimState::Throw);
            throwable_timer_ = kThrowableUseS;

            out_fire.weapon = WeaponId::Snark;
            out_fire.projectile = ProjectileKind::Snark;
            out_fire.explosive = true;
            out_fire.splash_radius = 110.0f;
            out_fire.projectile_speed = 280.0f;
            out_fire.fuse_seconds = 15.0f;
            out_fire.pellets = 1;
            out_fire.damage_per_pellet = 10.0f;
            out_fire.range = 512.0f;
            out_fire.fire_sound = spec.fire_sound;
            out_fire.hit_sound = spec.hit_sound;
            return true;
        }
        return false;
    }

    // 0. SATCHEL CHARGE (HL1 exact: LMB places charge or detonates placed charges; RMB places additional charges)
    if (active_ == WeaponId::Satchel) {
        if (fire_cooldown_ > 0.0f) {
            return false;
        }
        if (fire_just_pressed && active_satchels_ > 0) {
            active_satchels_ = 0;
            fire_cooldown_ = 0.45f;
            recoil_kick_ = 0.03f;
            set_anim(ModAnimState::Attack);
            satchel_radio_timer_ = kSatchelRadioS;

            out_fire.weapon = WeaponId::Satchel;
            out_fire.projectile = ProjectileKind::Hitscan;
            out_fire.detonate_satchels = true;
            out_fire.explosive = true;
            out_fire.splash_radius = 260.0f;
            out_fire.damage_per_pellet = 150.0f;
            out_fire.pellets = 1;
            out_fire.hit_sound = "weapons/explode3.wav";
            return true;
        }
        const bool wants_place = (fire_just_pressed && active_satchels_ == 0) || alt_just_pressed;
        if (wants_place && slot.reserve > 0) {
            --slot.reserve;
            ++active_satchels_;
            fire_cooldown_ = spec.fire_interval;
            recoil_kick_ = 0.04f;
            set_anim(ModAnimState::Draw); // The detonator comes up

            out_fire.weapon = WeaponId::Satchel;
            out_fire.projectile = ProjectileKind::SatchelCharge;
            out_fire.is_alt_fire = alt_just_pressed;
            out_fire.explosive = true;
            out_fire.splash_radius = 260.0f;
            out_fire.projectile_speed = 320.0f;
            out_fire.fuse_seconds = 9999.0f;
            out_fire.damage_per_pellet = 150.0f;
            out_fire.pellets = 1;
            out_fire.spread = 0.0f;
            out_fire.range = 512.0f;
            out_fire.hit_sound = "weapons/explode3.wav";
            return true;
        }
        return false;
    }

    // 1. HAND GRENADE (HL1 exact: Hold LMB to cook 3.0s fuse, Release LMB to throw bouncing grenade)
    if (active_ == WeaponId::HandGrenade) {
        if (!grenade_primed_) {
            if (fire_just_pressed && fire_cooldown_ <= 0.0f && slot.reserve > 0) {
                grenade_primed_ = true;
                grenade_fuse_ = 3.0f;
                set_anim(ModAnimState::PinPull);
            }
            return false;
        }
        grenade_fuse_ -= dt;
        if (grenade_fuse_ <= 0.0f || fire_just_released || !fire_pressed) {
            grenade_primed_ = false;
            if (slot.reserve > 0) --slot.reserve;
            fire_cooldown_ = spec.fire_interval;
            recoil_kick_ = 0.05f;
            set_anim(ModAnimState::Throw);
            throwable_timer_ = kThrowableUseS;

            out_fire.weapon = WeaponId::HandGrenade;
            out_fire.projectile = ProjectileKind::HandGrenade;
            out_fire.explosive = true;
            out_fire.splash_radius = 220.0f;
            out_fire.projectile_speed = (grenade_fuse_ <= 0.0f) ? 10.0f : 560.0f;
            out_fire.fuse_seconds = std::max(0.01f, grenade_fuse_);
            out_fire.damage_per_pellet = 100.0f;
            out_fire.pellets = 1;
            out_fire.spread = 0.0f;
            out_fire.range = 1024.0f;
            out_fire.hit_sound = "weapons/explode3.wav";
            return true;
        }
        return false;
    }

    // 2. TAU CANNON / GAUSS (HL1 exact: LMB = 2-cell beam; Hold RMB = charge up to 10 cells, Release RMB = charged blast + Gauss-jump pushback!)
    if (active_ == WeaponId::Gauss) {
        if (gauss_charging_) {
            gauss_charge_time_ += dt;
            gauss_cell_accum_ += dt;
            while (gauss_cell_accum_ >= 0.25f && gauss_cells_loaded_ < 10 && slot.reserve > 0) {
                gauss_cell_accum_ -= 0.25f;
                --slot.reserve;
                ++gauss_cells_loaded_;
            }
            gauss_charge_ = std::clamp(static_cast<f32>(gauss_cells_loaded_) / 10.0f, 0.1f, 1.0f);

            const bool overcharged = (gauss_charge_time_ >= 4.5f);
            if (overcharged || alt_just_released || !alt_fire_pressed) {
                const int cells = std::max(1, gauss_cells_loaded_);
                gauss_charging_ = false;
                gauss_charge_ = 0.0f;
                gauss_charge_time_ = 0.0f;
                gauss_cell_accum_ = 0.0f;
                gauss_cells_loaded_ = 0;

                muzzle_flash_timer_ = 0.095f;
                fire_cooldown_ = 0.65f;
                recoil_kick_ = std::min(0.18f, 0.05f + 0.013f * static_cast<f32>(cells));
                set_anim(ModAnimState::Attack);

                out_fire.weapon = WeaponId::Gauss;
                out_fire.projectile = ProjectileKind::Hitscan;
                out_fire.is_alt_fire = true;
                out_fire.self_zap = overcharged;
                if (overcharged) {
                    out_fire.is_beam = false;
                    out_fire.explosive = false;
                    out_fire.splash_radius = 0.0f;
                    out_fire.pellets = 0;
                    out_fire.damage_per_pellet = 0.0f;
                    out_fire.pushback_speed = 0.0f;
                    out_fire.spread = 0.0f;
                    out_fire.range = 0.0f;
                    out_fire.recoil_kick = recoil_kick_;
                    out_fire.fire_sound = "weapons/electro4.wav";
                    out_fire.hit_sound = "weapons/electro4.wav";
                } else {
                    out_fire.is_beam = true;
                    out_fire.explosive = true;
                    out_fire.splash_radius = 64.0f + 10.0f * static_cast<f32>(cells);
                    out_fire.pellets = 1;
                    out_fire.damage_per_pellet = 20.0f * static_cast<f32>(cells);
                    out_fire.pushback_speed = 65.0f * static_cast<f32>(cells);
                    out_fire.spread = 0.0f;
                    out_fire.range = spec.range;
                    out_fire.recoil_kick = recoil_kick_;
                    out_fire.fire_sound = "weapons/gauss2.wav";
                    out_fire.hit_sound = "weapons/electro4.wav";
                }
                return true;
            }
            return false;
        }

        if (alt_just_pressed && fire_cooldown_ <= 0.0f && slot.reserve > 0) {
            gauss_charging_ = true;
            gauss_charge_time_ = 0.0f;
            gauss_cell_accum_ = 0.0f;
            --slot.reserve;
            gauss_cells_loaded_ = 1;
            gauss_charge_ = 0.1f;
            set_anim(ModAnimState::Charge);
            // Charge hum is managed as a tracked looping voice in Engine::update_weapon_loop_sounds().
            return false;
        }

        if (fire_pressed && fire_cooldown_ <= 0.0f && slot.reserve >= 2) {
            slot.reserve -= 2;
            muzzle_flash_timer_ = 0.06f;
            fire_cooldown_ = spec.fire_interval;
            recoil_kick_ = std::min(0.14f, recoil_kick_ + spec.recoil_kick);
            set_anim(ModAnimState::Attack);

            out_fire.weapon = WeaponId::Gauss;
            out_fire.projectile = ProjectileKind::Hitscan;
            out_fire.is_alt_fire = false;
            out_fire.is_beam = true;
            out_fire.pellets = 1;
            out_fire.damage_per_pellet = 20.0f;
            out_fire.pushback_speed = 45.0f;
            out_fire.spread = spec.spread;
            out_fire.range = spec.range;
            out_fire.recoil_kick = spec.recoil_kick;
            out_fire.fire_sound = spec.fire_sound;
            out_fire.hit_sound = spec.hit_sound;
            return true;
        }
        return false;
    }

    // 3. GLUON GUN / EGON (HL1 exact: Continuous beam while holding LMB, direct reserve ammo)
    if (active_ == WeaponId::Egon) {
        if (fire_pressed && slot.reserve > 0) {
            egon_firing_ = true;
            if (fire_cooldown_ <= 0.0f) {
                --slot.reserve;
                muzzle_flash_timer_ = 0.11f;
                fire_cooldown_ = spec.fire_interval;
                recoil_kick_ = 0.015f;
                if (anim_state_ != ModAnimState::Attack) set_anim(ModAnimState::Attack);

                out_fire.weapon = WeaponId::Egon;
                out_fire.projectile = ProjectileKind::Hitscan;
                out_fire.is_beam = true;
                out_fire.explosive = true;
                out_fire.splash_radius = 64.0f;
                out_fire.pellets = 1;
                out_fire.damage_per_pellet = spec.damage;
                out_fire.spread = spec.spread;
                out_fire.range = spec.range;
                out_fire.recoil_kick = spec.recoil_kick;
                out_fire.fire_sound = spec.fire_sound;
                out_fire.hit_sound = spec.hit_sound;
                return true;
            }
        }
        return false;
    }

    // 4. NON-FIRING ALT-FIRE TOGGLES (Crossbow 20deg zoom, .357 40deg zoom, RPG laser toggle)
    if (alt_just_pressed) {
        if (active_ == WeaponId::Crossbow) {
            zoom_fov_ = (zoom_fov_ > 1.0f) ? 0.0f : 20.0f;
            return false;
        }
        if (active_ == WeaponId::Magnum357) {
            zoom_fov_ = (zoom_fov_ > 1.0f) ? 0.0f : 40.0f;
            return false;
        }
        if (active_ == WeaponId::Rpg) {
            rpg_laser_on_ = !rpg_laser_on_;
            return false;
        }
    }

    if (fire_cooldown_ > 0.0f) {
        return false;
    }

    // 5. ALT-FIRE ATTACKS (Glock rapid burst, SPAS-12 double-barrel, MP5 physical M203 grenade)
    if (alt_fire_pressed && active_ == WeaponId::Handgun9mm && slot.clip > 0) {
        --slot.clip;
        muzzle_flash_timer_ = 0.055f;
        fire_cooldown_ = 0.20f;
        recoil_kick_ = std::min(0.14f, recoil_kick_ + 0.032f);
        set_anim(ModAnimState::Attack);

        out_fire.weapon = WeaponId::Handgun9mm;
        out_fire.projectile = ProjectileKind::Hitscan;
        out_fire.is_alt_fire = true;
        out_fire.pellets = 1;
        out_fire.damage_per_pellet = spec.damage;
        out_fire.spread = 0.1f;
        out_fire.range = spec.range;
        out_fire.recoil_kick = 0.032f;
        out_fire.fire_sound = spec.fire_sound;
        out_fire.hit_sound = spec.hit_sound;
        return true;
    }

    if (alt_just_pressed) {
        if (active_ == WeaponId::Shotgun && slot.clip > 0) {
            const int shells = std::min(2, slot.clip);
            slot.clip -= shells;
            muzzle_flash_timer_ = 0.085f;
            fire_cooldown_ = (shells == 2) ? 1.50f : 0.76f;
            recoil_kick_ = std::min(0.18f, recoil_kick_ + 0.12f);
            set_anim(shells == 2 ? ModAnimState::AttackAlt : ModAnimState::Attack);
            pump_timer_ = (slot.clip > 0) ? (shells == 2 ? 0.95f : 0.50f) : 0.0f;

            out_fire.weapon = WeaponId::Shotgun;
            out_fire.projectile = ProjectileKind::Hitscan;
            out_fire.is_alt_fire = true;
            out_fire.pellets = shells * 6;
            out_fire.damage_per_pellet = spec.damage;
            out_fire.spread = 0.08716f;
            out_fire.range = spec.range;
            out_fire.recoil_kick = 0.12f;
            out_fire.fire_sound = (shells == 2) ? "weapons/dbarrel1.wav" : spec.fire_sound;
            out_fire.hit_sound = spec.hit_sound;
            return true;
        }
        if (active_ == WeaponId::Mp5 && mp5_grenades_ > 0) {
            --mp5_grenades_;
            muzzle_flash_timer_ = 0.075f;
            fire_cooldown_ = 1.00f;
            recoil_kick_ = std::min(0.18f, recoil_kick_ + 0.09f);
            set_anim(ModAnimState::AttackAlt);

            out_fire.weapon = WeaponId::Mp5;
            out_fire.projectile = ProjectileKind::Mp5Grenade;
            out_fire.is_alt_fire = true;
            out_fire.explosive = true;
            out_fire.splash_radius = 200.0f;
            out_fire.projectile_speed = 800.0f;
            out_fire.fuse_seconds = 5.0f;
            out_fire.pellets = 1;
            out_fire.damage_per_pellet = 100.0f;
            out_fire.spread = 0.0f;
            out_fire.range = 2048.0f;
            out_fire.recoil_kick = 0.09f;
            out_fire.fire_sound = "weapons/glauncher.wav";
            out_fire.hit_sound = "weapons/explode3.wav";
            return true;
        }
    }

    // 6. PRIMARY FIRE (Crowbar, Glock, .357, SPAS-12, MP5, Crossbow, RPG)
    const bool trigger = spec.automatic ? fire_pressed : fire_just_pressed;
    if (!trigger) {
        return false;
    }
    if (uses_clip && slot.clip <= 0) {
        if (fire_just_pressed) out_aux_sound = "weapons/357_cock1.wav"; // Empty click, shared by all guns
        return false;
    }

    if (uses_clip) {
        --slot.clip;
        muzzle_flash_timer_ = 0.055f;
    }
    fire_cooldown_ = spec.fire_interval;
    recoil_kick_ = std::min(0.14f, recoil_kick_ + spec.recoil_kick);
    set_anim(ModAnimState::Attack);
    if (active_ == WeaponId::Shotgun && slot.clip > 0) pump_timer_ = 0.50f;

    out_fire.weapon = active_;
    out_fire.melee = spec.melee;
    out_fire.is_alt_fire = false;
    out_fire.pellets = spec.pellets;
    out_fire.damage_per_pellet = spec.damage;
    out_fire.spread = spec.spread;
    out_fire.range = spec.range;
    out_fire.recoil_kick = spec.recoil_kick;
    out_fire.fire_sound = spec.fire_sound;
    out_fire.hit_sound = spec.hit_sound;

    if (active_ == WeaponId::Crossbow) {
        if (is_zoomed()) {
            out_fire.projectile = ProjectileKind::Hitscan;
            out_fire.damage_per_pellet = 120.0f;
            out_fire.spread = 0.0f;
        } else {
            out_fire.projectile = ProjectileKind::CrossbowBolt;
            out_fire.projectile_speed = 2000.0f;
            out_fire.fuse_seconds = 6.0f;
            out_fire.damage_per_pellet = 50.0f;
        }
    } else if (active_ == WeaponId::Rpg) {
        out_fire.projectile = ProjectileKind::RpgRocket;
        out_fire.explosive = true;
        out_fire.splash_radius = 250.0f;
        out_fire.projectile_speed = 320.0f;
        out_fire.fuse_seconds = 8.0f;
        out_fire.damage_per_pellet = 120.0f;
    } else {
        out_fire.projectile = ProjectileKind::Hitscan;
    }
    return true;
}

} // namespace gsr::world
