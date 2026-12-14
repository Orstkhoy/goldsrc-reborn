#include "gsr/ai/utility_ai.hpp"

#include <algorithm>
#include <cmath>

namespace gsr::ai {

f32 ResponseCurve::evaluate(f32 x) const noexcept {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    const f32 xc = std::clamp(x, 0.0f, 1.0f);
    f32 y = 0.0f;
    switch (type) {
        case ResponseCurveType::Linear:
            y = m * (xc - c) + b;
            break;
        case ResponseCurveType::Polynomial: {
            const f32 base = std::max(0.0f, xc - c);
            y = (base <= 0.0f && k <= 0.0f) ? b : (m * std::pow(base, k) + b);
            break;
        }
        case ResponseCurveType::Logistic: {
            const f32 expo = -m * (xc - c);
            y = (k / (1.0f + std::exp(expo))) + b;
            break;
        }
        case ResponseCurveType::Step:
            y = (xc >= c) ? (m + b) : b;
            break;
    }
    if (!std::isfinite(y)) {
        return 0.0f;
    }
    return std::clamp(y, 0.0f, 1.0f);
}

void UtilityBrain::reset() noexcept {
    active_action_id_ = 0;
    active_action_name_ = "Idle";
    active_score_ = 0.0f;
    commit_until_s_ = -100.0f;
    has_active_ = false;
}

f32 UtilityBrain::score_action(
    const UtilityActionDef& action,
    const UtilityContext& ctx,
    f32 prune_floor
) noexcept {
    if (action.consideration_count == 0 || action.weight <= 0.0f) {
        return 0.0f;
    }

    const std::size_t n = std::min(action.consideration_count, UtilityActionDef::kMaxConsiderations);
    const f32 mod_factor = 1.0f - (1.0f / static_cast<f32>(n));

    f32 combined = action.weight;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& cons = action.considerations[i];
        const f32 raw_in = cons.input_fn ? cons.input_fn(ctx) : 0.0f;
        const f32 score = cons.curve.evaluate(raw_in);
        if (score <= 1e-5f) {
            return 0.0f;
        }
        // Dave Mark's IAUS compensation factor prevents multi-consideration score collapse.
        const f32 make_up = (1.0f - score) * mod_factor;
        const f32 comp = score + (make_up * score);
        combined *= comp;
        if (combined < prune_floor) {
            return 0.0f; // Early-out pruning
        }
    }
    return combined;
}

UtilityDecision UtilityBrain::evaluate(
    const UtilityContext& ctx,
    std::span<const UtilityActionDef> actions
) noexcept {
    if (actions.empty()) {
        return {active_action_id_, active_action_name_, active_score_, false};
    }

    // Check if the currently active action is still within its commit window without urgent interrupts.
    const UtilityActionDef* active_def = nullptr;
    if (has_active_) {
        for (const auto& a : actions) {
            if (a.action_id == active_action_id_) {
                active_def = &a;
                break;
            }
        }
    }

    const bool interrupted = (active_def != nullptr) && ((ctx.interrupts & active_def->interrupt_mask) != 0u);
    if (active_def != nullptr && !interrupted && ctx.now_s < commit_until_s_) {
        active_score_ = score_action(*active_def, ctx, 0.0f);
        return {active_action_id_, active_action_name_, active_score_, false};
    }

    const UtilityActionDef* best = nullptr;
    f32 best_score = -1.0f;

    // Score active action first with 1.18x inertia so pruning floor is tight from the start.
    if (active_def != nullptr && !interrupted) {
        const f32 base = score_action(*active_def, ctx, 0.0f);
        best = active_def;
        best_score = base * kActiveInertia;
    }

    for (const auto& a : actions) {
        if (&a == active_def && !interrupted) {
            continue;
        }
        const f32 floor = std::max(0.0f, best_score);
        const f32 s = score_action(a, ctx, floor);
        if (s > best_score) {
            best = &a;
            best_score = s;
        }
    }

    if (best == nullptr) {
        return {active_action_id_, active_action_name_, active_score_, false};
    }

    const bool switched = (!has_active_) || (best->action_id != active_action_id_);
    active_action_id_ = best->action_id;
    active_action_name_ = best->name ? best->name : "Action";
    active_score_ = best_score;
    has_active_ = true;
    if (switched) {
        commit_until_s_ = ctx.now_s + best->min_commit_s;
    }
    return {active_action_id_, active_action_name_, active_score_, switched};
}

} // namespace gsr::ai
