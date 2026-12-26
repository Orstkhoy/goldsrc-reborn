#include "gsr/world/cs_spread.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace gsr::world {

namespace {

constexpr int kMaxSprayShots = 15;       // Counted after the trigger is released
constexpr f32 kSprayMemoryS = 0.4f;      // The gun stays inaccurate this long after a spray...
constexpr f32 kSprayRecoverS = 0.0225f;  // ...and then forgets one shot in this time
constexpr f32 kStillSpeed = 1.0f;

constexpr StanceSpread fixed(f32 v) { return {v, 0.0f}; }
constexpr StanceSpread scaled(f32 v) { return {0.0f, v}; }

// Rifles and submachine guns shoot the same standing and ducked.
constexpr CsSpreadRule automatic(std::string_view name, f32 still, StanceSpread move, StanceSpread air, f32 move_speed,
                                 f32 first, f32 power, f32 divisor, f32 offset, f32 worst) {
    CsSpreadRule r{};
    r.classname = name;
    r.normal = {scaled(still), scaled(still), move, air};
    r.move_speed = move_speed;
    r.first_shot = first;
    r.power = power;
    r.divisor = divisor;
    r.offset = offset;
    r.worst = worst;
    return r;
}

constexpr CsSpreadRule pistol(std::string_view name, CsSpreadStances normal, f32 pause, f32 per_second, f32 best, f32 worst) {
    CsSpreadRule r{};
    r.classname = name;
    r.normal = normal;
    r.pause = pause;
    r.per_second = per_second;
    r.best = best;
    r.worst = worst;
    return r;
}

constexpr CsSpreadRule with_special(CsSpreadRule r, CsSpreadStances special) {
    r.special = special;
    r.has_special = true;
    return r;
}

constexpr CsSpreadRule sniper(std::string_view name, CsSpreadStances normal, f32 move_speed, StanceSpread unscoped) {
    CsSpreadRule r{};
    r.classname = name;
    r.normal = normal;
    r.move_speed = move_speed;
    r.unscoped = unscoped;
    return r;
}

constexpr CsSpreadRule auto_sniper(CsSpreadRule r, f32 base, f32 per_second) {
    r.per_second = per_second;
    r.best = 0.02f;
    r.worst = 1.0f - base;
    r.after_shot = 1.0f - base;
    return r;
}

constexpr CsSpreadRule awp() {
    CsSpreadRule r = sniper("weapon_awp", {fixed(0.001f), fixed(0.0f), fixed(0.25f), fixed(0.85f)}, 140.0f, fixed(0.08f));
    r.creep_speed = 10.0f;
    r.creep_spread = 0.1f;
    return r;
}

constexpr CsSpreadRule shotgun(std::string_view name, f32 v) {
    return sniper(name, {fixed(v), fixed(v), fixed(v), fixed(v)}, 0.0f, {});
}

constexpr CsSpreadStances kM4Silenced{scaled(0.025f), scaled(0.025f), {0.035f, 0.07f}, {0.035f, 0.4f}};
constexpr CsSpreadStances kFamasBurst{scaled(0.02f), scaled(0.02f), {0.03f, 0.07f}, {0.03f, 0.3f}};

constexpr CsSpreadRule famas() {
    CsSpreadRule r = automatic("weapon_famas", 0.02f, {0.04f, 0.07f}, {0.04f, 0.3f}, 140.0f, 0.2f, 3.0f, 215.0f, 0.3f, 1.0f);
    r.normal.stand.fixed = r.normal.duck.fixed = 0.01f; // Single shots are less accurate than a burst
    return with_special(r, kFamasBurst);
}

constexpr std::array kRules{
    automatic("weapon_ak47", 0.0275f, {0.04f, 0.07f}, {0.04f, 0.4f}, 140.0f, 0.2f, 3.0f, 200.0f, 0.35f, 1.25f),
    with_special(automatic("weapon_m4a1", 0.02f, {0.035f, 0.07f}, {0.035f, 0.4f}, 140.0f, 0.2f, 3.0f, 220.0f, 0.3f, 1.0f), kM4Silenced),
    automatic("weapon_aug", 0.02f, {0.035f, 0.07f}, {0.035f, 0.4f}, 140.0f, 0.2f, 3.0f, 215.0f, 0.3f, 1.0f),
    automatic("weapon_sg552", 0.02f, {0.035f, 0.075f}, {0.035f, 0.45f}, 140.0f, 0.2f, 3.0f, 220.0f, 0.3f, 1.0f),
    famas(),
    automatic("weapon_galil", 0.0375f, {0.04f, 0.07f}, {0.04f, 0.3f}, 140.0f, 0.2f, 3.0f, 200.0f, 0.35f, 1.25f),
    automatic("weapon_m249", 0.03f, {0.045f, 0.095f}, {0.045f, 0.5f}, 140.0f, 0.2f, 3.0f, 175.0f, 0.4f, 0.9f),
    automatic("weapon_mp5navy", 0.04f, scaled(0.04f), scaled(0.2f), 0.0f, 0.0f, 2.0f, 220.1f, 0.45f, 0.75f),
    automatic("weapon_tmp", 0.03f, scaled(0.03f), scaled(0.25f), 0.0f, 0.2f, 3.0f, 200.0f, 0.55f, 1.4f),
    automatic("weapon_p90", 0.045f, scaled(0.115f), scaled(0.3f), 170.0f, 0.2f, 2.0f, 175.0f, 0.45f, 1.0f),
    automatic("weapon_mac10", 0.03f, scaled(0.03f), scaled(0.375f), 0.0f, 0.15f, 3.0f, 200.0f, 0.6f, 1.65f),
    automatic("weapon_ump45", 0.04f, scaled(0.04f), scaled(0.24f), 0.0f, 0.0f, 2.0f, 210.0f, 0.5f, 1.0f),
    sniper("weapon_scout", {fixed(0.007f), fixed(0.0f), fixed(0.075f), fixed(0.2f)}, 170.0f, fixed(0.025f)),
    awp(),
    auto_sniper(sniper("weapon_g3sg1", {scaled(0.055f), scaled(0.035f), scaled(0.15f), scaled(0.45f)}, 0.0f, scaled(0.025f)), 0.55f, 0.3f),
    auto_sniper(sniper("weapon_sg550", {scaled(0.05f), scaled(0.04f), fixed(0.15f), scaled(0.45f)}, 0.0f, fixed(0.025f)), 0.65f, 0.35f),
    pistol("weapon_deagle", {scaled(0.13f), scaled(0.115f), scaled(0.25f), scaled(1.5f)}, 0.4f, 0.35f, 0.1f, 0.45f),
    with_special(pistol("weapon_usp", {scaled(0.1f), scaled(0.08f), scaled(0.225f), scaled(1.2f)}, 0.3f, 0.275f, 0.08f, 0.4f),
                 {scaled(0.15f), scaled(0.125f), scaled(0.25f), scaled(1.3f)}),
    with_special(pistol("weapon_glock18", {scaled(0.1f), scaled(0.075f), scaled(0.165f), scaled(1.0f)}, 0.325f, 0.275f, 0.1f, 0.4f),
                 {scaled(0.3f), scaled(0.095f), scaled(0.185f), scaled(1.2f)}),
    pistol("weapon_p228", {scaled(0.15f), scaled(0.075f), scaled(0.255f), scaled(1.5f)}, 0.325f, 0.3f, 0.1f, 0.4f),
    pistol("weapon_fiveseven", {scaled(0.15f), scaled(0.075f), scaled(0.255f), scaled(1.5f)}, 0.275f, 0.25f, 0.08f, 0.275f),
    pistol("weapon_elite", {scaled(0.1f), scaled(0.08f), scaled(0.175f), scaled(1.3f)}, 0.325f, 0.275f, 0.12f, 0.45f),
    shotgun("weapon_m3", 0.0675f),
    shotgun("weapon_xm1014", 0.0725f),
};

} // namespace

const CsSpreadRule* find_cs_spread_rule(std::string_view classname) noexcept {
    const auto it = std::find_if(kRules.begin(), kRules.end(), [&](const CsSpreadRule& r) { return r.classname == classname; });
    return it != kRules.end() ? &*it : nullptr;
}

void CsAccuracy::reset(const CsSpreadRule* rule) noexcept {
    spray_shots_ = 0;
    released_s_ = 0.0f;
    since_shot_s_ = 1000.0f;
    pistol_inaccuracy_ = rule != nullptr ? rule->best : 0.0f;
}

void CsAccuracy::step(bool trigger_held, f32 dt) noexcept {
    since_shot_s_ = std::min(since_shot_s_ + dt, 1000.0f);
    if (trigger_held || spray_shots_ == 0) {
        released_s_ = 0.0f;
        return;
    }
    spray_shots_ = std::min(spray_shots_, kMaxSprayShots);
    released_s_ += dt;
    while (spray_shots_ > 0 && released_s_ >= kSprayMemoryS + kSprayRecoverS) {
        released_s_ -= kSprayRecoverS;
        --spray_shots_;
    }
}

void CsAccuracy::shot(const CsSpreadRule& rule) noexcept {
    pistol_inaccuracy_ = after_pause(rule);
    ++spray_shots_;
    since_shot_s_ = 0.0f;
}

f32 CsAccuracy::after_pause(const CsSpreadRule& rule) const noexcept {
    const f32 from = rule.after_shot >= 0.0f ? rule.after_shot : pistol_inaccuracy_;
    return std::clamp(from - rule.per_second * (since_shot_s_ - rule.pause), rule.best, rule.worst);
}

f32 CsAccuracy::inaccuracy(const CsSpreadRule& rule) const noexcept {
    if (rule.per_second > 0.0f) return after_pause(rule);
    if (rule.power <= 0.0f || spray_shots_ == 0) return rule.first_shot;
    return std::min(rule.worst, std::pow(static_cast<f32>(spray_shots_), rule.power) / rule.divisor + rule.offset);
}

f32 cs_spread(const CsSpreadRule& rule, const CsStance& stance, f32 inaccuracy) noexcept {
    const CsSpreadStances& s = (stance.special && rule.has_special) ? rule.special : rule.normal;
    const bool moving = stance.speed_ups > std::max(rule.move_speed, kStillSpeed);
    const bool creeping = !moving && rule.creep_speed > 0.0f && stance.speed_ups > rule.creep_speed;
    const StanceSpread now = !stance.on_ground ? s.air
                           : moving            ? s.move
                           : creeping          ? fixed(rule.creep_spread)
                           : stance.crouching  ? s.duck
                                               : s.stand;
    const StanceSpread extra = stance.scoped ? StanceSpread{} : rule.unscoped;
    return now.fixed + extra.fixed + (now.scaled + extra.scaled) * inaccuracy;
}

Vec2 next_bullet_offset(u32& rng) noexcept {
    const auto half = [&rng]() {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<f32>((rng >> 8) & 0xFFFFu) / 65535.0f - 0.5f;
    };
    const f32 x = half() + half();
    const f32 y = half() + half();
    return {x, y};
}

} // namespace gsr::world
