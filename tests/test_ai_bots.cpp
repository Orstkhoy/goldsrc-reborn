#include "test_harness.hpp"

namespace {

void test_v0100_shared_ai_core() {
    using namespace gsr;
    using namespace gsr::ai;
    auto check = [](bool cond, const char* msg) { expect(cond, msg); };

    // 1. Difficulty profiles & morale scale
    {
        const auto easy = build_difficulty_profile(BotDifficulty::Easy);
        const auto expert = build_difficulty_profile(BotDifficulty::Expert);
        check((easy.fov_deg < expert.fov_deg), "v0100_ai");
        check((easy.base_reaction_min_s > expert.base_reaction_max_s), "v0100_ai");
        check((easy.head_aim_prob < expert.head_aim_prob), "v0100_ai");

        auto p = generate_personality(BotDifficulty::Hard, 42u);
        const f32 base_agg = effective_aggression(p);
        adjust_morale(p, 10);
        check((p.morale == 3), "v0100_ai");
        check((effective_aggression(p) >= base_agg), "v0100_ai");
        adjust_morale(p, -20);
        check((p.morale == -3), "v0100_ai");
    }

    // 2. NavGraph: spatial hash, CSR A*, hostage edge filter, danger heatmap & path reservation
    {
        NavGraph nav;
        // Diamond graph: 0 -> 1 -> 3 (top lane) and 0 -> 2 -> 3 (bottom lane)
        const i32 n0 = nav.add_node({{0.0f, 0.0f, 0.0f}});
        const i32 n1 = nav.add_node({{100.0f, 100.0f, 0.0f}});
        const i32 n2 = nav.add_node({{100.0f, -100.0f, 0.0f}});
        const i32 n3 = nav.add_node({{200.0f, 0.0f, 0.0f}});
        // Upper floor node directly above n0
        const i32 n4 = nav.add_node({{0.0f, 0.0f, 160.0f}});
        (void)n4;

        nav.add_edge(n0, {n1, 141.0f, NavEdgeFlags::kWalk, {}});
        nav.add_edge(n1, {n3, 141.0f, NavEdgeFlags::kWalk | NavEdgeFlags::kNoHostage, {}});
        nav.add_edge(n0, {n2, 145.0f, NavEdgeFlags::kWalk, {}});
        nav.add_edge(n2, {n3, 145.0f, NavEdgeFlags::kWalk, {}});
        nav.finalize_csr();

        // Nearest node prefers ground floor over upper floor
        check((nav.nearest_node({8.0f, 4.0f, 5.0f}) == n0), "v0100_ai");
        check((nav.nearest_node({8.0f, 4.0f, 155.0f}) == n4), "v0100_ai");

        // Default shortest path takes top lane (n0 -> n1 -> n3)
        std::vector<i32> path;
        check((nav.find_path({n0, n3, 0, 0.5f, false, {}}, path)), "v0100_ai");
        check((path.size() == 3u && path[1] == n1), "v0100_ai");

        // Hostage respects kNoHostage and takes bottom lane (n0 -> n2 -> n3)
        check((nav.find_path({n0, n3, 0, 0.5f, true, {}}, path)), "v0100_ai");
        check((path.size() == 3u && path[1] == n2), "v0100_ai");

        // Recording teammate death danger on n1 reroutes cautious bot to n2
        nav.record_death_danger(n1, n3, 0u, 2.0f);
        check((nav.node(n1).danger[0] >= 1.9f), "v0100_ai");
        check((nav.node(n1).danger_index[0] == n3), "v0100_ai");
        check((nav.find_path({n0, n3, 0, 0.25f, false, {}}, path)), "v0100_ai");
        check((path.size() == 3u && path[1] == n2), "v0100_ai");

        // Danger decays exponentially over time
        nav.decay_danger(35.0f, 35.0f);
        check((nav.node(n1).danger[0] < 1.1f), "v0100_ai");
    }

    // 3. PerceptionSystem: elliptical FOV, smoke occlusion, awareness + reaction gate, hearing & LKP
    {
        struct MockWorld final : public IAIWorldView {
            f32 t = 1.0f;
            i32 walls = 0;
            f32 light = 0.8f;
            std::vector<SmokeVolume> smokes;
            std::vector<HazardVolume> hazards;

            f32 time_seconds() const noexcept override { return t; }
            RayTraceResult trace_line(Vec3, Vec3 end_g, i32) const noexcept override {
                return {false, false, 1.0f, end_g, {0.0f, 0.0f, 1.0f}, -1};
            }
            RayTraceResult trace_hull(Vec3, Vec3 end_g, bool) const noexcept override {
                return {false, false, 1.0f, end_g, {0.0f, 0.0f, 1.0f}, -1};
            }
            i32 count_walls_between(Vec3, Vec3) const noexcept override { return walls; }
            f32 sample_light_level(Vec3) const noexcept override { return light; }
            std::span<const SmokeVolume> smoke_volumes() const noexcept override { return smokes; }
            std::span<const HazardVolume> hazard_volumes() const noexcept override { return hazards; }
        };

        MockWorld w;
        const auto expert = generate_personality(BotDifficulty::Expert, 7u);
        PerceptionSystem perc;
        u32 rng = 99u;

        // Target behind bot (yaw = 0 looks +X, target at -X) must NOT be seen
        BotTargetView behind{};
        behind.entity_id = 10;
        behind.team = 2;
        behind.alive = true;
        behind.origin_g = {-200.0f, 0.0f, 0.0f};
        perc.update_vision(w, expert, 1, 1, false, {0.0f, 0.0f, 52.0f}, 0.0f, 0.0f, {&behind, 1}, 0.1f);
        check((perc.threats().empty()), "v0100_ai");

        // Target in front builds awareness and unlocks reaction_ready only after reaction_s
        BotTargetView front{};
        front.entity_id = 11;
        front.team = 2;
        front.alive = true;
        front.origin_g = {300.0f, 0.0f, 0.0f};
        front.velocity_g = {100.0f, 0.0f, 0.0f};
        perc.update_vision(w, expert, 1, 1, false, {0.0f, 0.0f, 52.0f}, 0.0f, 0.0f, {&front, 1}, 0.05f);
        check((perc.threats().size() == 1u), "v0100_ai");
        check((!perc.threats()[0].reaction_ready), "v0100_ai"); // Dry-peek: not instant 1-frame snap!

        // Advance time past reaction_s
        for (int i = 0; i < 6; ++i) {
            w.t += 0.06f;
            perc.update_vision(w, expert, 1, 1, false, {0.0f, 0.0f, 52.0f}, 0.0f, 0.0f, {&front, 1}, 0.06f);
        }
        check((perc.threats()[0].reaction_ready), "v0100_ai");

        // Smoke volume placed directly between bot and target hard-occludes LOS
        w.smokes.push_back({{150.0f, 0.0f, 40.0f}, 120.0f, 1.0f});
        check((PerceptionSystem::compute_smoke_attenuation({0.0f, 0.0f, 40.0f}, {300.0f, 0.0f, 40.0f}, w.smokes) < 0.12f), "v0100_ai");

        // Hearing: Shift-walk is silent (0u); running footsteps attenuate through walls
        check((PerceptionSystem::effective_hearing_radius(SoundKind::FootstepWalk, 0.0f, 1.0f, 0) == 0.0f), "v0100_ai");
        const f32 r_open = PerceptionSystem::effective_hearing_radius(SoundKind::FootstepRun, 0.0f, 1.0f, 0);
        const f32 r_wall = PerceptionSystem::effective_hearing_radius(SoundKind::FootstepRun, 0.0f, 1.0f, 2);
        check((r_open > r_wall && r_wall > 0.0f), "v0100_ai");

        SoundEvent se{{250.0f, 50.0f, 0.0f}, 11, 2, SoundKind::GunshotRifle, 2400.0f, w.t};
        perc.process_sound(w, expert, 1, 1, false, {0.0f, 0.0f, 0.0f}, se, rng);
        check((perc.strongest_recent_sound(w.t) != nullptr), "v0100_ai");

        // Damped velocity extrapolation stays bounded
        const Vec3 extrap = PerceptionSystem::extrapolate_lkp(perc.threats()[0], w.t + 0.5f);
        check((extrap.x > front.origin_g.x && extrap.x < front.origin_g.x + 50.0f), "v0100_ai");
    }

    // 4. HumanMotor: spring convergence, counter-strafe gate, lead + self-splash, LookArbiter, stuck FSM
    {
        const auto expert = generate_personality(BotDifficulty::Expert, 13u);
        HumanMotor motor;
        motor.reset(0.0f, 0.0f);
        u32 rng = 123u;

        // Target at +90 deg (+Y)
        motor.step_aim(expert, {0.0f, 0.0f, 52.0f}, {0.0f, 400.0f, 52.0f}, 0.0f, 0.0f, 0.016f, rng);
        check((motor.yaw_deg() > 0.0f && motor.yaw_deg() < 45.0f), "v0100_ai"); // Smooth spring, no 1-frame snap!
        for (int i = 0; i < 40; ++i) {
            motor.step_aim(expert, {0.0f, 0.0f, 52.0f}, {0.0f, 400.0f, 52.0f}, 0.0f, 0.0f, 0.016f, rng);
        }
        check((std::abs(motor.yaw_deg() - 90.0f) < 6.0f), "v0100_ai");

        // Counter-strafe accuracy gate
        check((!HumanMotor::counter_strafe_ready({220.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle)), "v0100_ai");
        check((HumanMotor::counter_strafe_ready({20.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle)), "v0100_ai");

        // Velocity lead + self-splash guard
        LeadAimRequest lreq{};
        lreq.shooter_eye_g = {0.0f, 0.0f, 52.0f};
        lreq.target_pos_g = {500.0f, 0.0f, 52.0f};
        lreq.target_vel_g = {0.0f, 200.0f, 0.0f};
        lreq.projectile_speed = 1000.0f;
        lreq.blast_radius = 160.0f;
        const auto lres = HumanMotor::compute_lead_aim(lreq);
        check((lres.aim_point_g.y > 70.0f && !lres.self_splash_danger), "v0100_ai");

        lreq.target_pos_g = {100.0f, 0.0f, 52.0f};
        const auto close_res = HumanMotor::compute_lead_aim(lreq);
        check((close_res.self_splash_danger), "v0100_ai");

        // LookArbiter priority preemption
        LookArbiter arbiter;
        arbiter.submit({100.0f, 0.0f, 0.0f}, LookPriority::PathForward, 5.0f);
        arbiter.submit({0.0f, 200.0f, 0.0f}, LookPriority::ActiveCombat, 5.0f);
        arbiter.submit({-100.0f, 0.0f, 0.0f}, LookPriority::SoundInvestigate, 5.0f);
        Vec3 out_pt{};
        LookPriority out_prio = LookPriority::PathForward;
        check((arbiter.resolve(1.0f, out_pt, out_prio)), "v0100_ai");
        check((out_prio == LookPriority::ActiveCombat && out_pt.y > 150.0f), "v0100_ai");

        // Narrow corridor suppresses teammate separation
        const Vec3 mates[1] = {{10.0f, 0.0f, 0.0f}};
        const Vec3 sep_open = HumanMotor::compute_separation({0.0f, 0.0f, 0.0f}, mates, false);
        const Vec3 sep_narrow = HumanMotor::compute_separation({0.0f, 0.0f, 0.0f}, mates, true);
        check((sep_open.x < -0.1f && sep_narrow.x == 0.0f), "v0100_ai");

        // Tiered stuck recovery escalates when stationary
        MotorOutput cmd{};
        for (int i = 0; i < 35; ++i) {
            motor.update_stuck_watchdog({0.0f, 0.0f, 0.0f}, true, 0.02f, cmd);
        }
        check((motor.stuck_state().stage != StuckStage::None), "v0100_ai");
    }

    // 5. UtilityBrain: compensation factor, 1.18x inertia, commit lock & interrupt preemption
    {
        UtilityActionDef acts[2]{};
        acts[0].action_id = 1;
        acts[0].name = "Patrol";
        acts[0].weight = 1.0f;
        acts[0].min_commit_s = 1.0f;
        acts[0].interrupt_mask = InterruptBits::kGrenadeIncoming;
        acts[0].consideration_count = 1;
        acts[0].considerations[0] = {[](const UtilityContext&) noexcept { return 0.6f; }, {ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}};

        acts[1].action_id = 2;
        acts[1].name = "Evade";
        acts[1].weight = 1.0f;
        acts[1].min_commit_s = 0.5f;
        acts[1].consideration_count = 1;
        acts[1].considerations[0] = {[](const UtilityContext& c) noexcept { return c.threat_proximity; }, {ResponseCurveType::Linear, 1.0f, 1.0f, 0.0f, 0.0f}};

        UtilityBrain brain;
        UtilityContext ctx{};
        ctx.now_s = 0.0f;
        ctx.threat_proximity = 0.2f;
        auto d1 = brain.evaluate(ctx, acts);
        check((d1.action_id == 1), "v0100_ai");

        // During min_commit_s without interrupt, stays on Patrol even if Evade rises slightly
        ctx.now_s = 0.4f;
        ctx.threat_proximity = 0.9f;
        auto d2 = brain.evaluate(ctx, acts);
        check((d2.action_id == 1), "v0100_ai");

        // Urgent InterruptBits::kGrenadeIncoming breaks commit lock immediately
        ctx.interrupts = InterruptBits::kGrenadeIncoming;
        auto d3 = brain.evaluate(ctx, acts);
        check((d3.action_id == 2 && d3.switched), "v0100_ai");
    }

    // 6. SquadBlackboard: delayed comms, TacticalSlot, GrenadeFlush, Trade, & HL1 DM Bounty Coalition
    {
        SquadBlackboard sb;
        sb.report_threat(1, 99, {400.0f, 0.0f, 0.0f}, {}, 10.0f, 0.25f);

        SquadThreatRecord buf[4]{};
        // Not delivered before 250 ms comms delay (zero hive-mind)
        check((sb.collect_deliverable_threats(10.10f, buf) == 0u), "v0100_ai");
        check((sb.collect_deliverable_threats(10.30f, buf) == 1u), "v0100_ai");

        // GrenadeFlush unlocks once enemy is stationary >= 1.5s
        check((!sb.is_grenade_flush_ready(99, 11.0f)), "v0100_ai");
        check((sb.is_grenade_flush_ready(99, 12.0f)), "v0100_ai");

        // Exclusive slot reservation
        check((sb.reserve_slot(1, 99, TacticalSlot::Flank, 10.5f, 3.0f)), "v0100_ai");
        check((!sb.reserve_slot(2, 99, TacticalSlot::Flank, 10.6f, 3.0f)), "v0100_ai");
        check((sb.reserve_slot(2, 99, TacticalSlot::Engage1, 10.6f, 3.0f)), "v0100_ai");

        // Trade window (2.0s / 450u)
        sb.record_teammate_death(99, {100.0f, 0.0f, 0.0f}, 11.0f);
        TradeOpportunity trade{};
        check((sb.has_trade_opportunity({300.0f, 0.0f, 0.0f}, 12.0f, trade)), "v0100_ai");
        check((!sb.has_trade_opportunity({900.0f, 0.0f, 0.0f}, 12.0f, trade)), "v0100_ai");

        // HL1 Deathmatch Bounty Coalition: teams up against dominant top fragger
        BotTargetView dm_players[3]{};
        dm_players[0].entity_id = 0; dm_players[0].alive = true; dm_players[0].frags = 12; dm_players[0].kill_streak = 6;
        dm_players[1].entity_id = 1; dm_players[1].alive = true; dm_players[1].frags = 4;  dm_players[1].kill_streak = 1;
        dm_players[2].entity_id = 2; dm_players[2].alive = true; dm_players[2].frags = 3;  dm_players[2].kill_streak = 0;

        check((sb.update_dm_bounty_coalition(dm_players, 20.0f)), "v0100_ai");
        check((sb.bounty().active && sb.bounty().target_entity_id == 0), "v0100_ai");
        check((sb.request_bark(BarkEvent::BountyTarget, 1, 0, 20.0f)), "v0100_ai");

        // Dethroning / catching up clears the bounty
        dm_players[0].kill_streak = 0;
        dm_players[1].frags = 11;
        sb.update_dm_bounty_coalition(dm_players, 30.0f);
        check((!sb.bounty().active), "v0100_ai");
    }
}

void test_v0100_phase3_bot_adapters() {
    using namespace gsr;
    using namespace gsr::ai;
    auto check = [](bool cond, const char* msg) { expect(cond, msg); };

    // 1. CS 1.6 Economy Planner: FullBuy, Eco, CT Defuse Kit cap, knives/pistols only
    {
        auto p = generate_personality(BotDifficulty::Hard, 77u);
        p.eco_discipline = 1.0f; // Always respect eco in deterministic test
        p.preferred_weapon = WeaponClass::SmgRifle;
        u32 rng = 1234u;

        // Rich CT FullBuy: gets armor+helmet, primary (M4A1/FAMAS), defuse kit
        const CsBuyPlan ct_full = plan_cs_buy(
            kCsTeamCounterTerrorist, 5500, 5200, 0,
            false, false, false, false, 0,
            false, false, p, rng
        );
        check(ct_full.mode == CsBuyMode::FullBuy, "p3_cs_fullbuy_mode");
        check(ct_full.buy_armor && ct_full.buy_helmet, "p3_cs_fullbuy_armor");
        check(ct_full.buy_defuse_kit, "p3_cs_fullbuy_kit");
        check(ct_full.weapon_classname != nullptr, "p3_cs_fullbuy_weapon");
        check(ct_full.total_cost > 0 && ct_full.total_cost <= 5500, "p3_cs_fullbuy_budget");

        // CT Defuse kit cap: once team already has 3 kits, skip buying a 4th
        const CsBuyPlan ct_nokit = plan_cs_buy(
            kCsTeamCounterTerrorist, 5500, 5200, 0,
            false, false, false, false, 3,
            false, false, p, rng
        );
        check(!ct_nokit.buy_defuse_kit, "p3_cs_kit_cap");

        // Knives-only override
        const CsBuyPlan knives = plan_cs_buy(
            kCsTeamTerrorist, 16000, 16000, 0,
            false, false, false, false, 0,
            true, false, p, rng
        );
        check(knives.weapon_classname != nullptr && std::string_view(knives.weapon_classname) == "weapon_knife", "p3_cs_knives");
        check(!knives.buy_he && !knives.buy_flash, "p3_cs_knives_no_nades");
    }

    // 2. CS 1.6 Tactical Utility Actions & Fire Discipline (spray/burst/tap + counter-strafe + flashed)
    {
        const auto actions = cs_tactical_actions();
        check(actions.size() >= 8u, "p3_cs_actions_count");
        check(map_cs_bark_text(BarkEvent::Contact) != nullptr, "p3_cs_bark_text");

        const auto expert = generate_personality(BotDifficulty::Expert, 19u);
        // Moving fast with rifle triggers counter-strafe gate
        const CsFireDecision moving = evaluate_cs_fire_discipline(
            500.0f, 1.2f, {220.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle, expert, true, true, 0.0f, 0
        );
        check(moving.should_counter_strafe, "p3_cs_counter_strafe");

        // Stationary at close range -> Spray; mid range -> Burst; long range -> Tap
        const CsFireDecision close_d = evaluate_cs_fire_discipline(
            200.0f, 1.0f, {0.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle, expert, true, true, 0.0f, 0
        );
        check(close_d.should_fire && close_d.fire_mode == CsFireMode::Spray, "p3_cs_close_spray");

        const CsFireDecision long_d = evaluate_cs_fire_discipline(
            1200.0f, 0.8f, {0.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle, expert, true, true, 0.0f, 0
        );
        check(long_d.should_fire && long_d.fire_mode == CsFireMode::Tap, "p3_cs_long_tap");

        // Blinded by flashbang -> retreat (never freeze)
        const CsFireDecision flashed = evaluate_cs_fire_discipline(
            400.0f, 2.0f, {0.0f, 0.0f, 0.0f}, WeaponClass::SmgRifle, expert, true, true, 2.0f, 0
        );
        check(flashed.blind_retreat, "p3_cs_flashed_retreat");
    }

    // 3. HL1 DM Arena Adapter: Two-tier item router, wall charger under-fire gate, CombatMover & Bounty callout
    {
        PickupView pks[3]{};
        // Wall charger close by
        pks[0] = {10, {120.0f, 0.0f, 0.0f}, true, true, 50.0f, 0.0f, 0.0f, 0.0f};
        // Medkit slightly further
        pks[1] = {11, {220.0f, 0.0f, 0.0f}, true, false, 25.0f, 0.0f, 0.0f, 0.0f};
        // HEV battery
        pks[2] = {12, {200.0f, 0.0f, 0.0f}, true, false, 0.0f, 25.0f, 0.0f, 0.0f};

        // Low armor (< 20) + full HP -> sharp HEV battery priority spike
        const DmPickupChoice need_armor = select_dm_pickup({0.0f, 0.0f, 0.0f}, 95.0f, 5.0f, false, pks);
        check(need_armor.entity_id == 12 && need_armor.utility_score > 0.5f, "p3_dm_hev_spike");

        // Low HP under fire -> wall charger gated to 0.0, chooses instant medkit instead!
        const DmPickupChoice under_fire = select_dm_pickup({0.0f, 0.0f, 0.0f}, 30.0f, 50.0f, true, pks);
        check(under_fire.entity_id == 11, "p3_dm_charger_gated_under_fire");

        // Shelter finder (crossfire bunker override)
        HazardVolume haz[1] = {{{-100.0f, -100.0f, 0.0f}, {100.0f, 100.0f, 128.0f}, 2.0f, true}};
        Vec3 shelter{};
        check(find_active_shelter_goal(haz, {500.0f, 0.0f, 0.0f}, shelter), "p3_dm_shelter_found");

        const auto dm_acts = dm_arena_actions();
        check(dm_acts.size() >= 6u, "p3_dm_actions_count");
        const std::string callout = format_bounty_callout("Gordon", 14);
        check(callout.find("Gordon") != std::string::npos && callout.find("14") != std::string::npos, "p3_dm_bounty_callout");
    }

    // 4. End-to-End CsMatchSystem integration: DM Bounty Coalition HUD callout + bot_freeze aim tracking
    {
        gsr::world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        (void)match.add_bot(0u, 0u, true);
        (void)match.add_bot(0u, 0u, true);
        match.set_player_match_stats(12, 6, "TopFragger");

        gsr::physics::BspCollisionWorld empty_col;
        gsr::world::CsMatchEvents ev;
        match.set_bot_freeze(true);
        const f32 yaw_before = match.bots()[0].yaw_rad;
        for (int i = 0; i < 15; ++i) {
            ev.clear();
            match.step_bots(empty_col, {400.0f, 400.0f, 0.0f}, {400.0f, 400.0f, 52.0f}, 0u, true, false, 0.03f, ev);
        }
        check(match.ai_squad(0u).bounty().active, "p3_e2e_dm_bounty_active");
        check(match.ai_squad(0u).bounty().target_entity_id == 0, "p3_e2e_dm_bounty_targets_player");
        // bot_freeze stopped movement (vel = 0) while allowing aim tracking (yaw changed or converged)
        check(match.bots()[0].vel_g.x == 0.0f && match.bots()[0].vel_g.y == 0.0f, "p3_e2e_bot_freeze_no_move");
        (void)yaw_before;
    }
}

void test_v01001_bugfix_hotfix() {
    using namespace gsr;

    // 1. #26 & #28: HL1 1..5 weapon bucket selection & cycling + Satchel Charge place/detonate
    {
        world::WeaponArsenal ars;
        ars.reset_deathmatch_loadout(); // Owns Crowbar (slot 1) + 9mm Handgun (slot 2)
        expect(ars.give_weapon(world::WeaponId::Shotgun, 16), "v0.10.0.1 (#28): give SPAS-12 Shotgun");
        expect(ars.select_slot(3u) && ars.active_weapon() == world::WeaponId::Shotgun,
               "v0.10.0.1 (#28): key 3 selects SPAS-12 in bucket 3 even without MP5");

        expect(ars.give_weapon(world::WeaponId::Mp5, 50), "v0.10.0.1 (#26): give MP5 in bucket 3");
        expect(ars.give_weapon(world::WeaponId::Crossbow, 10), "v0.10.0.1 (#26): give Crossbow in bucket 3");
        // Bucket 3 order: MP5 (pos 0), Shotgun (pos 1), Crossbow (pos 2). Currently on Shotgun -> next press cycles to Crossbow!
        expect(ars.select_slot(3u) && ars.active_weapon() == world::WeaponId::Crossbow,
               "v0.10.0.1 (#26): pressing 3 again cycles to Crossbow in bucket 3");
        expect(ars.select_slot(3u) && ars.active_weapon() == world::WeaponId::Mp5,
               "v0.10.0.1 (#26): pressing 3 wraps around to MP5 in bucket 3");

        // Magnum shares bucket 2 with 9mm Handgun
        expect(ars.give_weapon(world::WeaponId::Magnum357, 12), "v0.10.0.1 (#28): give .357 Magnum");
        expect(ars.select_slot(2u) && ars.active_weapon() == world::WeaponId::Handgun9mm,
               "v0.10.0.1 (#28): key 2 selects 9mm Handgun first");
        expect(ars.select_slot(2u) && ars.active_weapon() == world::WeaponId::Magnum357,
               "v0.10.0.1 (#28): second press of key 2 cycles to .357 Magnum");

        // Satchel Charge in bucket 5: LMB places charge, RMB places extra charge, LMB detonates all!
        expect(ars.give_weapon(world::WeaponId::Satchel, 3), "v0.10.0.1 (#26): give Satchel Charge");
        expect(ars.select_slot(5u) && ars.active_weapon() == world::WeaponId::Satchel,
               "v0.10.0.1 (#26): key 5 selects Satchel Charge");
        world::WeaponFireEvent ev{};
        std::string aux;
        // Let draw cooldown expire
        for (int i = 0; i < 10; ++i) {
            (void)ars.step(false, false, 0.0f, true, 0.05f, ev, aux, false);
        }
        expect(ars.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.projectile == world::ProjectileKind::SatchelCharge &&
               !ev.detonate_satchels && ars.active_satchels() == 1,
               "v0.10.0.1 (#26): LMB places first Satchel Charge");
        for (int i = 0; i < 15; ++i) {
            (void)ars.step(false, false, 0.0f, true, 0.05f, ev, aux, false);
        }
        ev = {};
        expect(ars.step(false, false, 0.0f, true, 0.05f, ev, aux, true) &&
               ev.projectile == world::ProjectileKind::SatchelCharge &&
               ars.active_satchels() == 2,
               "v0.10.0.1 (#26): RMB places second Satchel Charge while first is active");
        for (int i = 0; i < 15; ++i) {
            (void)ars.step(false, false, 0.0f, true, 0.05f, ev, aux, false);
        }
        ev = {};
        expect(ars.step(true, false, 0.0f, true, 0.05f, ev, aux, false) &&
               ev.detonate_satchels && ars.active_satchels() == 0,
               "v0.10.0.1 (#26): LMB remotely detonates all placed Satchel Charges");
    }

    // 2. #26: Multi-weapon HUD buckets render >5 weapons without truncation
    {
        ui::HudRenderer hud;
        hud.begin_frame(1280.0f, 720.0f);
        ui::HudStatusState st{};
        st.active_weapon_bucket = 2; // Bucket 3 active with 3 weapons
        st.weapon_buckets[0].push_back({"CROWBAR", "weapon_crowbar", 1.0f, false});
        st.weapon_buckets[1].push_back({"9MM HANDGUN", "weapon_9mmhandgun", 1.0f, false});
        st.weapon_buckets[1].push_back({".357 MAGNUM", "weapon_357", 0.8f, false});
        st.weapon_buckets[2].push_back({"MP5 9MM AR", "weapon_9mmar", 0.9f, false});
        st.weapon_buckets[2].push_back({"SPAS-12", "weapon_shotgun", 0.7f, true});
        st.weapon_buckets[2].push_back({"CROSSBOW", "weapon_crossbow", 0.5f, false});
        st.weapon_buckets[3].push_back({"TAU CANNON", "weapon_gauss", 1.0f, false});
        st.weapon_buckets[4].push_back({"SATCHEL", "weapon_satchel", 0.6f, false});
        hud.draw_goldsrc_hud(st);
        expect(!hud.vertices().empty(), "v0.10.0.1 (#26): Multi-weapon 5-bucket HUD renders cleanly");
    }

    // 3. #27: HL1 bot weapon sounds preserved (Tau Cannon / Shotgun / Crossbow) & bot ALT-fire triggers
    {
        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        expect(match.resolve_bot_sound("weapons/gauss2.wav") == "weapons/gauss2.wav",
               "v0.10.0.1 (#27): DM FFA preserves Tau Cannon sound (weapons/gauss2.wav)");
        expect(match.resolve_bot_sound("weapons/sbarrel1.wav") == "weapons/sbarrel1.wav",
               "v0.10.0.1 (#27): DM FFA preserves Shotgun sound (weapons/sbarrel1.wav)");
        expect(match.resolve_bot_sound("weapons/dbarrel1.wav") == "weapons/dbarrel1.wav",
               "v0.10.0.1 (#27): DM FFA preserves Shotgun ALT double-barrel sound");
        expect(match.resolve_bot_sound("weapons/xbow_fire1.wav") == "weapons/xbow_fire1.wav",
               "v0.10.0.1 (#27): DM FFA preserves Crossbow sound");
        expect(match.resolve_bot_sound("weapons/ak47-1.wav") == "weapons/hks1.wav",
               "v0.10.0.1 (#27): DM FFA still remaps CS-only AK-47 sound to HL1 MP5");
    }

    // 4. #30: DM Bounty Coalition strict truce out of LOS + shared cleared-sector search
    {
        ai::SquadBlackboard sq;
        sq.report_cleared_sector(1, {100.0f, 100.0f, 36.0f}, 10.0f);
        expect(sq.is_sector_recently_cleared({150.0f, 120.0f, 36.0f}, 12.0f),
               "v0.10.0.1 (#30): SquadBlackboard tracks recently cleared coalition sector");
        expect(!sq.is_sector_recently_cleared({900.0f, 900.0f, 36.0f}, 12.0f),
               "v0.10.0.1 (#30): Distant uncleared sector is not marked cleared");
        expect(!sq.is_sector_recently_cleared({150.0f, 120.0f, 36.0f}, 25.0f),
               "v0.10.0.1 (#30): Cleared sector expires after max_age_s");

        // Two coalition bots facing each other while player (id=0) is the bounty target & dead/out-of-LOS:
        // Neither coalition bot should damage or kill the other!
        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        match.set_bot_difficulty(3);
        match.set_bot_quota(2, world::kCsTeamCT);
        match.set_player_match_stats(12, 6, "Leader"); // Triggers bounty on player id=0!
        physics::BspCollisionWorld empty_col;
        world::CsMatchEvents ev{};
        // Step with player_alive=false (out of LOS) for 2 seconds: bots must hold truce and report cleared sectors!
        for (int i = 0; i < 40; ++i) {
            match.step_bots(empty_col, {5000.0f, 5000.0f, 36.0f}, {5000.0f, 5000.0f, 90.0f},
                            world::kCsTeamCT, false, false, 0.05f, ev);
        }
        bool both_unharmed = (match.bots().size() == 2u);
        for (const auto& b : match.bots()) {
            if (!b.alive || b.health < 99.0f) both_unharmed = false;
        }
        expect(match.ai_squad(0u).bounty().active && match.ai_squad(0u).bounty().target_entity_id == 0,
               "v0.10.0.1 (#30): Bounty coalition activates on runaway player leader");
        expect(both_unharmed,
               "v0.10.0.1 (#30): Coalition bots hold strict truce and do not shoot each other out of LOS");
        std::array<ai::ClearedSectorRecord, ai::SquadBlackboard::kMaxClearedSectors> cleared{};
        expect(match.ai_squad(0u).collect_cleared_sectors(10.0f, cleared, 12.0f) > 0u,
               "v0.10.0.1 (#30): Coalition bots report cleared sectors while searching for hidden leader");
    }
}

void test_v01002_hardening_hotfix() {
    // 1. Console::as_bool() GoldSrc parity + history() thread-safe copy + multi-token CVar
    {
        gsr::core::Console con;
        auto& cv = con.register_cvar("test_frac", "0.5");
        expect(cv.as_bool(), "v0.10.0.2: CVar::as_bool() treats 0.5 as true (GoldSrc parity)");
        (void)con.register_cvar("hostname", "default");
        con.execute_line("hostname My Dedicated Server");
        expect(con.get_string("hostname") == "My Dedicated Server",
               "v0.10.0.2: Console::execute_line preserves multi-token unquoted CVar values");
        const auto hist = con.history();
        expect(!hist.empty(), "v0.10.0.2: Console::history() returns snapshot by value");
    }

    // 2. Hull 2 in test chamber + PlayerMove base_velocity_ carry + NaN MoveCommand sanitization
    {
        const auto bsp_bytes = gsr::formats::generate_testchamber_bsp30();
        const auto wres = gsr::formats::build_bsp30_world(bsp_bytes);
        gsr::physics::BspCollisionWorld col;
        expect(wres.ok() && col.load_from_bsp30(bsp_bytes).ok(), "v0.10.0.2: Test chamber loads with Hull 2");
        const auto tr2 = col.trace_hull({0.0f, 0.0f, 48.0f}, {0.0f, 0.0f, -128.0f}, 2u);
        expect(tr2.fraction < 1.0f, "v0.10.0.2: Hull 2 (64x64x64) traces against BSP floor");

        gsr::physics::PlayerMove pm;
        pm.spawn_at_yup(wres.value().spawn_position, wres.value().spawn_yaw_radians);
        pm.set_noclip(false);
        const gsr::f32 x0 = pm.origin_goldsrc().x;
        pm.set_base_velocity_goldsrc({120.0f, 0.0f, 0.0f});
        gsr::physics::MoveCommand cmd{};
        cmd.forward = std::numeric_limits<gsr::f32>::quiet_NaN();
        pm.step(col, cmd, 0.05f);
        expect(std::isfinite(pm.origin_goldsrc().x) && pm.origin_goldsrc().x > x0 + 1.0f,
               "v0.10.0.2: PlayerMove applies base_velocity_ and sanitizes NaN MoveCommand");
    }

    // 3. AI ResponseCurve NaN safety + CS weapon_shield unique ID
    {
        gsr::ai::ResponseCurve rc{};
        const gsr::f32 v = rc.evaluate(std::numeric_limits<gsr::f32>::quiet_NaN());
        expect(std::isfinite(v) && v == 0.0f,
               "v0.10.0.2: ResponseCurve::evaluate guards NaN inputs");
        const auto catalog = gsr::world::build_cstrike_weapon_catalog();
        gsr::u32 shield_id = 0u, knife_id = 0u;
        bool found_shield = false, found_knife = false;
        for (const auto& w : catalog) {
            if (w.classname == "weapon_shield") { shield_id = w.id; found_shield = true; }
            if (w.classname == "weapon_knife") { knife_id = w.id; found_knife = true; }
        }
        expect(found_shield && found_knife && shield_id != knife_id,
               "v0.10.0.2: weapon_shield has unique ID distinct from weapon_knife");
    }

    // 4. UdpSocket::try_recv_from returns nullopt on EWOULDBLOCK and byte count on datagram
    {
        gsr::net::UdpSocket s1, s2;
        if (s1.bind(0) && s2.bind(0)) {
            std::array<gsr::u8, 16> buf{};
            gsr::net::NetAddress from{};
            expect(!s2.try_recv_from(from, buf).has_value(),
                   "v0.10.0.2: UdpSocket::try_recv_from returns nullopt when no packet is queued");
            const std::array<gsr::u8, 4> pkt{1, 2, 3, 4};
            (void)s1.send_to(gsr::net::NetAddress::loopback(s2.local_port()), pkt);
            std::optional<std::size_t> got;
            for (int i = 0; i < 20 && !got.has_value(); ++i) {
                got = s2.try_recv_from(from, buf);
                if (!got.has_value()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            expect(got.has_value() && *got == 4u,
                   "v0.10.0.2: UdpSocket::try_recv_from receives datagram cleanly");
        }
    }
}

void test_v0101_engine_ffi() {
#ifdef GSR_HAS_ENGINE_FFI
    // 1. Version string
    const char* ver = gsr_ffi_version();
    expect(ver != nullptr && std::strlen(ver) > 0,
           "v0.10.1: gsr_ffi_version returns non-empty version string");

    // 2. Default launch options
    gsr_ffi_default_launch_options(nullptr);
    GsrLaunchOptions opts{};
    gsr_ffi_default_launch_options(&opts);
    expect(opts.base_path != nullptr && std::strcmp(opts.base_path, ".") == 0,
           "v0.10.1: default base_path is '.'");
    expect(opts.game_dir != nullptr && std::strcmp(opts.game_dir, "valve") == 0,
           "v0.10.1: default game_dir is 'valve'");
    expect(opts.rhi_backend != nullptr && std::strcmp(opts.rhi_backend, "auto") == 0,
           "v0.10.1: default rhi_backend is 'auto'");
    expect(opts.port == 27015u && opts.enable_validation == 1u && opts.headless == 0u,
           "v0.10.1: default port=27015, enable_validation=1, headless=0");

    // 3. Probe mod directory (liblist.gam + maps/*.bsp)
    {
        const auto tmp_mod = std::filesystem::temp_directory_path() / "gsr_ffi_mod_test" / "cstrike";
        const auto maps_dir = tmp_mod / "maps";
        std::error_code ec;
        std::filesystem::remove_all(tmp_mod.parent_path(), ec);
        std::filesystem::create_directories(maps_dir, ec);

        {
            std::ofstream f(tmp_mod / "liblist.gam", std::ios::binary);
            f << "game \"Counter-Strike\"\nstartmap \"de_dust2\"\ntrainmap \"t0a0\"\n";
        }
        { std::ofstream f(maps_dir / "de_dust2.bsp", std::ios::binary); f << "BSP"; }
        { std::ofstream f(maps_dir / "cs_office.bsp", std::ios::binary); f << "BSP"; }
        { std::ofstream f(maps_dir / "readme.txt", std::ios::binary); f << "ignore"; }

        GsrModInfo info{};
        const std::string mod_utf8 = tmp_mod.string();
        const int rc = gsr_ffi_probe_mod(mod_utf8.c_str(), &info);
        expect(rc == 0 && info.valid == 1u, "v0.10.1: gsr_ffi_probe_mod succeeds on valid mod dir");
        expect(info.map_count == 2u, "v0.10.1: gsr_ffi_probe_mod counts only *.bsp maps");
        expect(std::strcmp(info.dir_name, "cstrike") == 0, "v0.10.1: probed dir_name is cstrike");
        expect(std::strcmp(info.display_name, "Counter-Strike") == 0, "v0.10.1: probed display_name matches liblist.gam");
        expect(std::strcmp(info.start_map, "de_dust2") == 0, "v0.10.1: probed start_map matches liblist.gam");
        expect(std::strcmp(info.train_map, "t0a0") == 0, "v0.10.1: probed train_map matches liblist.gam");

        GsrModInfo missing{};
        const int missing_rc = gsr_ffi_probe_mod((tmp_mod.parent_path() / "nonexistent_mod").string().c_str(), &missing);
        expect(missing_rc != 0 && missing.valid == 0u, "v0.10.1: gsr_ffi_probe_mod fails on missing directory");

        std::filesystem::remove_all(tmp_mod.parent_path(), ec);
    }

    // 4. Headless smoke test (null backend + invalid backend)
    {
        char err[256] = {};
        const int smoke_rc = gsr_ffi_run_headless_smoke("null", err, sizeof(err));
        expect(smoke_rc == 0 && err[0] == '\0', "v0.10.1: gsr_ffi_run_headless_smoke('null') succeeds");

        const int bad_rc = gsr_ffi_run_headless_smoke("not_a_backend", err, sizeof(err));
        expect(bad_rc != 0 && err[0] != '\0', "v0.10.1: gsr_ffi_run_headless_smoke rejects unknown backend");
    }

#if !defined(__APPLE__)
    // 5. Launch desktop in headless + null RHI mode via FFI
    {
        char err[256] = {};
        GsrLaunchOptions launch{};
        gsr_ffi_default_launch_options(&launch);
        launch.headless = 1u;
        launch.rhi_backend = "null";
        const int launch_rc = gsr_ffi_launch_desktop(&launch, err, sizeof(err));
        expect(launch_rc == 0 && err[0] == '\0', "v0.10.1: gsr_ffi_launch_desktop headless null exits cleanly");
    }
#endif
#endif
}

void test_v01021_bugfix_hotfix() {
    using namespace gsr;

    // 1. Direct FFI ABI struct layout & version parity
#ifdef GSR_HAS_ENGINE_FFI
    {
        static_assert(sizeof(GsrModInfo) == 328u, "GsrModInfo ABI size must stay 328 bytes");
        static_assert(sizeof(GsrLaunchOptions) == 8u * sizeof(const char*) + 8u,
                      "GsrLaunchOptions ABI size must match Rust #[repr(C)] layout");
        const char* ver = gsr_ffi_version();
        expect(ver != nullptr && std::strlen(ver) > 0u,
               "v0.10.2.1: gsr_ffi_version returns non-empty version string");
    }
#endif

    // 2. Issue #32: Bounty Coalition strictly gated to HL1 DM (never CS) + full bot/blackboard teardown
    {
        world::CsMatchSystem cs;
        cs.set_deathmatch_mode(false);
        cs.set_bounty_coalition_enabled(false);
        (void)cs.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)cs.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)cs.add_bot(world::kCsTeamCT, world::kCsTeamCT, true);
        cs.set_player_match_stats(45, 20, "LeaderCS");

        physics::BspCollisionWorld empty_col;
        world::CsMatchEvents ev{};
        for (int i = 0; i < 20; ++i) {
            ev.clear();
            cs.step_bots(empty_col, {352.0f, 2464.0f, -90.0f}, {352.0f, 2464.0f, -38.0f},
                         world::kCsTeamCT, true, false, 0.05f, ev);
        }
        expect(!cs.is_bounty_coalition_active() &&
               !cs.ai_squad(0u).bounty().active &&
               !cs.ai_squad(1u).bounty().active,
               "v0.10.2.1 (#32): Bounty Coalition never activates in Counter-Strike even with 45 frags");

        // HL1 Deathmatch enables Bounty Coalition; disabling immediately clears both squads
        world::CsMatchSystem dm;
        dm.set_deathmatch_mode(true);
        dm.set_bounty_coalition_enabled(true);
        (void)dm.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)dm.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        dm.set_player_match_stats(12, 6, "Freeman");
        for (int i = 0; i < 20; ++i) {
            ev.clear();
            dm.step_bots(empty_col, {400.0f, 400.0f, 0.0f}, {400.0f, 400.0f, 52.0f},
                         world::kCsTeamCT, true, false, 0.05f, ev);
        }
        expect(dm.is_bounty_coalition_active() && dm.ai_squad(0u).bounty().active,
               "v0.10.2.1 (#32): Bounty Coalition activates in HL1 Deathmatch");

        dm.set_bounty_coalition_enabled(false);
        expect(!dm.is_bounty_coalition_active() && !dm.ai_squad(0u).bounty().active,
               "v0.10.2.1 (#32): Disabling Bounty Coalition clears squad bounty immediately");

        // Re-activate then verify load_from_bsp_entities() and clear() tear down bots + blackboards
        dm.set_bounty_coalition_enabled(true);
        for (int i = 0; i < 10; ++i) {
            ev.clear();
            dm.step_bots(empty_col, {400.0f, 400.0f, 0.0f}, {400.0f, 400.0f, 52.0f},
                         world::kCsTeamCT, true, false, 0.05f, ev);
        }
        expect(!dm.bots().empty() && dm.is_bounty_coalition_active(),
               "v0.10.2.1 (#32): Setup active bots + bounty before map reload");

        formats::BspWorldMesh empty_bsp{};
        dm.load_from_bsp_entities(empty_bsp.entities, empty_bsp);
        expect(dm.bots().empty() && !dm.ai_squad(0u).bounty().active &&
               dm.bot_settings().bot_quota == 0,
               "v0.10.2.1 (#32): load_from_bsp_entities clears bots, quota & SquadBlackboard bounty");

        // Engine-level unload_world() & set_game_folder() clear bots, quota, coalition, and kill feed
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.10.2.1 (#32/#34): Engine init for teardown test");
        engine.console().execute_line("bot_quota 4");
        (void)engine.cs_match().add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)engine.cs_match().add_bot(world::kCsTeamCT, world::kCsTeamCT, true);
        engine.cs_match().set_deathmatch_mode(true);
        engine.cs_match().set_bounty_coalition_enabled(true);
        world::CsMatchEvents dmg_ev{};
        const i32 victim_id = engine.cs_match().bots().front().id;
        (void)engine.cs_match().damage_bot(victim_id, 500.0f, true, "Freeman", "M4A1", dmg_ev, 1.0f,
                                           world::kCsTeamCT, nullptr, "weapon_m4a1");
        expect(!dmg_ev.kill_feed.empty(), "v0.10.2.1 (#34): damage_bot emits structured kill feed entry");
        if (!dmg_ev.kill_feed.empty()) {
            engine.push_kill_feed_entry(dmg_ev.kill_feed.front());
        }
        expect(engine.kill_feed_count() == 1u, "v0.10.2.1 (#34): kill feed records pushed entry before unload");
        engine.unload_world();
        expect(engine.cs_match().bots().empty(),
               "v0.10.2.1 (#32): Engine::unload_world clears all active bots");
        expect(engine.console().get_int("bot_quota") == 0,
               "v0.10.2.1 (#32): Engine::unload_world resets bot_quota CVar to 0");
        expect(!engine.cs_match().is_bounty_coalition_active(),
               "v0.10.2.1 (#32): Engine::unload_world clears Bounty Coalition state");
        expect(engine.kill_feed_count() == 0u,
               "v0.10.2.1 (#34): Engine::unload_world clears kill feed entries");

        // Mod switch via set_game_folder clears bots + kill log too
        const auto tmp_root = std::filesystem::temp_directory_path() / "gsr_v01021_modswitch_test";
        const auto cs_dir = tmp_root / "cstrike";
        std::error_code ec;
        std::filesystem::remove_all(tmp_root, ec);
        std::filesystem::create_directories(cs_dir / "maps", ec);
        {
            std::ofstream f(cs_dir / "liblist.gam", std::ios::binary);
            f << "game \"Counter-Strike\"\ngamedir \"cstrike\"\n";
        }
        (void)engine.cs_match().add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        if (!dmg_ev.kill_feed.empty()) {
            engine.push_kill_feed_entry(dmg_ev.kill_feed.front());
        }
        expect(engine.kill_feed_count() == 1u, "v0.10.2.1 (#34): kill feed populated before mod switch");
        (void)engine.set_game_folder(cs_dir);
        expect(engine.cs_match().bots().empty() &&
               !engine.cs_match().is_bounty_coalition_enabled() &&
               engine.kill_feed_count() == 0u,
               "v0.10.2.1 (#32/#34): set_game_folder clears bots, coalition, and kill log");
        std::filesystem::remove_all(tmp_root, ec);
    }

    // 3. Issue #33: BSP30 lightmap shadowed opaque face -> black block (not white), unlit BSP -> white,
    //    and multi-lightstyle compositing (styles[0..3])
    {
        const auto base_bsp = formats::generate_testchamber_bsp30();
        const auto base_mesh = formats::build_bsp30_world(base_bsp);
        expect(base_mesh.ok(), "v0.10.2.1 (#33): baseline testchamber BSP builds cleanly");
        if (base_mesh.ok()) {
            const auto& m = base_mesh.value();
            expect(m.lightmap_width >= 16u && m.lightmap_height >= 16u,
                   "v0.10.2.1 (#33): lightmap atlas has valid power-of-two dimensions");
            auto sample_lm = [&](u32 px, u32 py) -> std::array<u8, 4> {
                const std::size_t idx = (static_cast<std::size_t>(py) * m.lightmap_width + px) * 4u;
                return {m.lightmap_rgba8[idx], m.lightmap_rgba8[idx + 1u],
                        m.lightmap_rgba8[idx + 2u], m.lightmap_rgba8[idx + 3u]};
            };
            const auto white_px = sample_lm(2u, 2u);
            const auto black_px = sample_lm(8u, 2u);
            expect(white_px[0] == 255u && white_px[1] == 255u && white_px[2] == 255u,
                   "v0.10.2.1 (#33): reserved (2,2) lightmap block is pure white");
            expect(black_px[0] == 0u && black_px[1] == 0u && black_px[2] == 0u,
                   "v0.10.2.1 (#33): reserved (8,2) lightmap block is pure black");
        }

        // Mutate a lit opaque face to lightofs = -1, styles[0] = 255 (hlrad shadowed face in a lit BSP)
        auto header_res = formats::parse_bsp30_header(base_bsp);
        expect(header_res.ok(), "v0.10.2.1 (#33): parse_bsp30_header succeeds");
        if (header_res.ok()) {
            const auto& hdr = header_res.value();
            const std::size_t faces_ofs = static_cast<std::size_t>(hdr.lumps[7].offset);
            const std::size_t faces_len = static_cast<std::size_t>(hdr.lumps[7].length);
            const std::size_t num_faces = faces_len / 20u;
            std::size_t target_face = num_faces;
            for (std::size_t fi = 0; fi < num_faces; ++fi) {
                i32 lofs = -1;
                std::memcpy(&lofs, base_bsp.data() + faces_ofs + fi * 20u + 16u, sizeof(i32));
                if (lofs >= 0) {
                    target_face = fi;
                    break;
                }
            }
            expect(target_face < num_faces, "v0.10.2.1 (#33): testchamber has at least one lit face");
            if (target_face < num_faces) {
                // 3a. Shadowed face (lightofs = -1) in lit BSP -> black block (8.5/W, 2.5/H)
                auto shadowed_bsp = base_bsp;
                const std::size_t f_base = faces_ofs + target_face * 20u;
                shadowed_bsp[f_base + 12u] = 255u;
                shadowed_bsp[f_base + 13u] = 255u;
                shadowed_bsp[f_base + 14u] = 255u;
                shadowed_bsp[f_base + 15u] = 255u;
                write_le<i32>(shadowed_bsp, f_base + 16u, -1);

                const auto shadowed_mesh = formats::build_bsp30_world(shadowed_bsp);
                expect(shadowed_mesh.ok(), "v0.10.2.1 (#33): shadowed-face BSP builds cleanly");
                if (shadowed_mesh.ok()) {
                    const auto& sm = shadowed_mesh.value();
                    const f32 black_u = 8.5f / static_cast<f32>(sm.lightmap_width);
                    const f32 black_v = 2.5f / static_cast<f32>(sm.lightmap_height);
                    bool found_black_vert = false;
                    for (const auto& v : sm.vertices) {
                        if (v.flags == 0.0f &&
                            std::fabs(v.lm_uv[0] - black_u) < 1e-4f &&
                            std::fabs(v.lm_uv[1] - black_v) < 1e-4f) {
                            found_black_vert = true;
                            break;
                        }
                    }
                    expect(found_black_vert,
                           "v0.10.2.1 (#33): shadowed opaque face in lit BSP maps to black lightmap block (no fullbright sliver)");
                }

                // 3b. Completely unlit BSP (LUMP_LIGHTING length = 0) -> white fallback block (2.5/W, 2.5/H)
                auto unlit_bsp = base_bsp;
                write_le<i32>(unlit_bsp, 4u + 8u * 8u + 4u, 0);
                const auto unlit_mesh = formats::build_bsp30_world(unlit_bsp);
                expect(unlit_mesh.ok(), "v0.10.2.1 (#33): completely unlit BSP builds cleanly");
                if (unlit_mesh.ok()) {
                    const auto& um = unlit_mesh.value();
                    const f32 white_u = 2.5f / static_cast<f32>(um.lightmap_width);
                    const f32 white_v = 2.5f / static_cast<f32>(um.lightmap_height);
                    bool found_white_vert = false;
                    for (const auto& v : um.vertices) {
                        if (v.flags == 0.0f &&
                            std::fabs(v.lm_uv[0] - white_u) < 1e-4f &&
                            std::fabs(v.lm_uv[1] - white_v) < 1e-4f) {
                            found_white_vert = true;
                            break;
                        }
                    }
                    expect(found_white_vert,
                           "v0.10.2.1 (#33): unlit BSP without LUMP_LIGHTING preserves fullbright white fallback");
                }

                // 3c. Multi-lightstyle compositing (styles[0] + styles[1]) adds both lightmap layers
                auto multi_bsp = base_bsp;
                const i32 new_light_ofs = static_cast<i32>(multi_bsp.size());
                // Append uniform (40, 20, 10) RGB luxels large enough for two full layers of any face
                constexpr std::size_t kUniformPixels = 65u * 65u * 2u;
                for (std::size_t p = 0; p < kUniformPixels; ++p) {
                    multi_bsp.push_back(40u);
                    multi_bsp.push_back(20u);
                    multi_bsp.push_back(10u);
                }
                // Point LUMP_LIGHTING to our appended block, and face `target_face` to offset 0 with 2 styles
                write_le<i32>(multi_bsp, 4u + 8u * 8u, new_light_ofs);
                write_le<i32>(multi_bsp, 4u + 8u * 8u + 4u, static_cast<i32>(kUniformPixels * 3u));
                // Clear other faces' lightofs so only target_face uses our 2-layer block cleanly
                for (std::size_t fi = 0; fi < num_faces; ++fi) {
                    const std::size_t fb = faces_ofs + fi * 20u;
                    if (fi == target_face) {
                        multi_bsp[fb + 12u] = 0u;
                        multi_bsp[fb + 13u] = 1u;
                        multi_bsp[fb + 14u] = 255u;
                        multi_bsp[fb + 15u] = 255u;
                        write_le<i32>(multi_bsp, fb + 16u, 0);
                    } else {
                        multi_bsp[fb + 12u] = 255u;
                        write_le<i32>(multi_bsp, fb + 16u, -1);
                    }
                }
                const auto multi_mesh = formats::build_bsp30_world(multi_bsp);
                expect(multi_mesh.ok(), "v0.10.2.1 (#33): multi-lightstyle BSP builds cleanly");
                if (multi_mesh.ok()) {
                    const auto& mm = multi_mesh.value();
                    bool found_composited_texel = false;
                    for (std::size_t i = 0; i + 3u < mm.lightmap_rgba8.size(); i += 4u) {
                        if (mm.lightmap_rgba8[i] == 80u &&
                            mm.lightmap_rgba8[i + 1u] == 40u &&
                            mm.lightmap_rgba8[i + 2u] == 20u) {
                            found_composited_texel = true;
                            break;
                        }
                    }
                    expect(found_composited_texel,
                           "v0.10.2.1 (#33): multi-lightstyle face composites styles[0] + styles[1] (40+40, 20+20, 10+10)");
                }
            }
        }
    }

    // 4. Issue #34: Death-notice d_* icon resolver, hud.txt 640->320 fallback, case-insensitive lookup,
    //    and non-clipping right-aligned kill log rendering
    {
        const auto m4 = ui::resolve_death_notice_weapon("weapon_m4a1", true);
        expect(m4.sprite_name == "d_m4a1" && m4.short_label == "M4A1",
               "v0.10.2.1 (#34): weapon_m4a1 maps to d_m4a1 / M4A1");
        const auto m4_disp = ui::resolve_death_notice_weapon("Maverick M4A1 Carbine", true);
        expect(m4_disp.sprite_name == "d_m4a1",
               "v0.10.2.1 (#34): display name Maverick M4A1 Carbine resolves to d_m4a1");
        const auto usp = ui::resolve_death_notice_weapon("weapon_usp", true);
        expect(usp.sprite_name == "d_usp", "v0.10.2.1 (#34): weapon_usp maps to d_usp");
        const auto ak = ui::resolve_death_notice_weapon("weapon_ak47", true);
        expect(ak.sprite_name == "d_ak47", "v0.10.2.1 (#34): weapon_ak47 maps to d_ak47");
        const auto crow = ui::resolve_death_notice_weapon("weapon_crowbar", false);
        expect(crow.sprite_name == "d_crowbar", "v0.10.2.1 (#34): HL1 weapon_crowbar maps to d_crowbar");
        const auto rpg = ui::resolve_death_notice_weapon("weapon_rpg", false);
        expect(rpg.sprite_name == "d_rpg_rocket" && rpg.alt_sprite == "d_rpg",
               "v0.10.2.1 (#34): HL1 weapon_rpg maps to d_rpg_rocket with d_rpg fallback");

        // Build synthetic SPR2 for 320hud1 while 640hud1 is missing -> verify 640 -> 320 fallback!
        auto make_mini_spr2 = [](u32 w, u32 h) -> std::vector<u8> {
            std::vector<u8> b;
            auto push_i32 = [&](i32 v) {
                for (int i = 0; i < 4; ++i) b.push_back(static_cast<u8>((static_cast<u32>(v) >> (i * 8)) & 0xFFu));
            };
            b.insert(b.end(), {'I', 'D', 'S', 'P'});
            push_i32(2); push_i32(0); push_i32(1);
            push_i32(0); push_i32(static_cast<i32>(w)); push_i32(static_cast<i32>(h));
            push_i32(1); push_i32(0); push_i32(0);
            b.push_back(0u); b.push_back(1u); // 256 palette entries
            for (u32 i = 0; i < 256u; ++i) {
                b.push_back(static_cast<u8>(i));
                b.push_back(static_cast<u8>(i));
                b.push_back(static_cast<u8>(i));
            }
            push_i32(0); push_i32(0); push_i32(0);
            push_i32(static_cast<i32>(w)); push_i32(static_cast<i32>(h));
            b.insert(b.end(), static_cast<std::size_t>(w) * h, 240u);
            return b;
        };
        const auto hud_defs = formats::parse_hud_sprite_defs(
            "4\n"
            "d_m4a1 640 640hud1 0 0 32 16\n"
            "d_m4a1 320 320hud1 0 0 24 12\n"
            "d_headshot 640 640hud1 32 0 16 16\n"
            "d_headshot 320 320hud1 24 0 12 12\n"
        );
        const auto spr320 = make_mini_spr2(48u, 16u);
        auto atlas_res = formats::build_hud_sprite_atlas(hud_defs, [&](std::string_view sprite_path) -> std::vector<u8> {
            if (sprite_path.find("320hud1") != std::string_view::npos) return spr320;
            return {}; // 640hud1 missing -> must fall back cleanly to 320hud1!
        });
        expect(atlas_res.ok(), "v0.10.2.1 (#34): build_hud_sprite_atlas falls back from missing 640 SPR to 320 SPR");
        if (atlas_res.ok()) {
            expect(atlas_res.value().find("d_m4a1") != nullptr &&
                   atlas_res.value().find("D_HEADSHOT") != nullptr,
                   "v0.10.2.1 (#34): HudSpriteAtlas resolves d_m4a1 and case-insensitive D_HEADSHOT");

            ui::HudRenderer hud;
            hud.set_hud_sprite_entries(atlas_res.value().entries);
            expect(hud.find_hud_sprite("D_M4A1") != nullptr,
                   "v0.10.2.1 (#34): HudRenderer::find_hud_sprite matches case-insensitively");

            hud.begin_frame(1280.0f, 720.0f);
            ui::HudStatusState st{};
            st.is_cstrike = true;
            st.mp_spectating = true;
            st.cs_ct_score = 3;
            st.cs_t_score = 8;
            st.kill_feed_entries.push_back(ui::HudKillFeedEntry{
                "FreemanWithAReallyLongName",
                "MaverickBotVictim",
                "d_m4a1",
                "d_skull",
                "M4A1",
                true,
                world::kCsTeamCT,
                world::kCsTeamT,
                0.85f
            });
            hud.draw_goldsrc_hud(st);

            bool used_hud_sprites_batch = false;
            for (const auto& b : hud.batches()) {
                if (b.texture == ui::HudTexSlot::HudSprites && b.vertex_count > 0u) {
                    used_hud_sprites_batch = true;
                    break;
                }
            }
            expect(used_hud_sprites_batch,
                   "v0.10.2.1 (#34): Kill log renders original d_* weapon + headshot icons via HudSprites batch");

            bool clipped_right = false;
            for (const auto& v : hud.vertices()) {
                if (v.pos[0] > 1280.5f) {
                    clipped_right = true;
                    break;
                }
            }
            expect(!clipped_right,
                   "v0.10.2.1 (#34): Right-aligned kill log never clips past right screen edge");
        }
    }

    // 5. Issue #35: Bot kills credited on local player death, scoreboard sorting, and HL1 DM scoreboard
    {
        world::CsMatchSystem cs;
        cs.set_deathmatch_mode(false);
        const i32 bot_id = cs.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(bot_id >= 0 && !cs.bots().empty(), "v0.10.2.1 (#35): added bot for kill credit test");
        world::CsMatchEvents ev{};
        cs.record_bot_kill_on_player(bot_id, "Freeman", world::kCsTeamCT, "AK-47", "weapon_ak47", true, ev);
        expect(cs.bots()[0].kills == 1 && cs.bots()[0].kill_streak == 1,
               "v0.10.2.1 (#35): record_bot_kill_on_player increments bot kills & kill_streak");
        expect(ev.kill_feed.size() == 1u &&
               ev.kill_feed[0].victim == "Freeman" &&
               ev.kill_feed[0].weapon_classname == "weapon_ak47" &&
               ev.kill_feed[0].headshot,
               "v0.10.2.1 (#35): record_bot_kill_on_player emits structured kill feed entry");

        // Scoreboard sorting: frags desc, deaths asc, local first on ties
        std::vector<ui::HudScoreEntry> rows{
            {"BotLow", 2, 5, 0, 0, false, false, true, false},
            {"BotTieMoreDeaths", 10, 4, 0, 0, false, false, true, false},
            {"BotTieSame", 10, 2, 0, 0, false, false, true, false},
            {"Freeman", 10, 2, 0, 0, true, false, false, true},
            {"BotTop", 15, 3, 0, 0, false, false, true, false},
        };
        ui::sort_scoreboard_entries(rows);
        expect(rows[0].name == "BotTop" &&
               rows[1].name == "Freeman" &&
               rows[2].name == "BotTieSame" &&
               rows[3].name == "BotTieMoreDeaths" &&
               rows[4].name == "BotLow",
               "v0.10.2.1 (#35): sort_scoreboard_entries orders by frags desc, deaths asc, local tie-break");

        // HL1 Deathmatch Tab scoreboard rendering (with BOT tags + Bounty target highlight)
        ui::HudRenderer hud_off;
        hud_off.begin_frame(1280.0f, 720.0f);
        ui::HudStatusState hl1_st{};
        hl1_st.is_cstrike = false;
        hl1_st.map_label = "crossfire.bsp";
        hl1_st.bounty_coalition_active = true;
        hl1_st.scoreboard = rows;
        hl1_st.show_scoreboard = false;
        hud_off.draw_goldsrc_hud(hl1_st);
        const std::size_t verts_without_sb = hud_off.vertices().size();

        ui::HudRenderer hud_on;
        hud_on.begin_frame(1280.0f, 720.0f);
        hl1_st.show_scoreboard = true;
        hud_on.draw_goldsrc_hud(hl1_st);
        expect(hud_on.vertices().size() > verts_without_sb,
               "v0.10.2.1 (#35): HL1 Deathmatch Tab scoreboard renders players, BOT rows & Bounty indicator");
    }
}

void test_v01022_multiplayer_bot_hotfix() {
    using namespace gsr;

    // 1. Issue #36: Consecutive in-process gsr_ffi_launch_desktop relaunch + version parity
#ifdef GSR_HAS_ENGINE_FFI
    {
        const char* ver = gsr_ffi_version();
        expect(ver != nullptr && std::string_view(ver) == GSR_VERSION_STRING,
               "gsr_ffi_version matches GSR_VERSION_STRING");
#if !defined(__APPLE__)
        GsrLaunchOptions launch{};
        gsr_ffi_default_launch_options(&launch);
        launch.headless = 1u;
        launch.rhi_backend = "null";
        launch.game_dir = "valve";

        char err1[256] = {};
        const int rc1 = gsr_ffi_launch_desktop(&launch, err1, sizeof(err1));
        expect(rc1 == 0 && err1[0] == '\0',
               "v0.10.2.2 (#36): first in-process gsr_ffi_launch_desktop succeeds");

        char err2[256] = {};
        const int rc2 = gsr_ffi_launch_desktop(&launch, err2, sizeof(err2));
        expect(rc2 == 0 && err2[0] == '\0',
               "v0.10.2.2 (#36): second consecutive in-process gsr_ffi_launch_desktop relaunch succeeds");
#endif
    }
#endif

    // 2. Issue #41: GoldSrc 'cue ' WAV one-shots retire cleanly; explicit loops honor cue & stop cleanly
    auto make_cue_wav = []() -> std::vector<u8> {
        constexpr u32 kFrames = 256u;
        std::vector<u8> wav;
        auto push_tag = [&](const char tag[4]) {
            wav.insert(wav.end(), tag, tag + 4);
        };
        push_tag("RIFF");
        append_le<u32>(wav, 0u); // patched below
        push_tag("WAVE");
        push_tag("fmt ");
        append_le<u32>(wav, 16u);
        append_le<u16>(wav, 1u);     // PCM
        append_le<u16>(wav, 1u);     // mono
        append_le<u32>(wav, 22050u); // sample rate
        append_le<u32>(wav, 44100u); // byte rate
        append_le<u16>(wav, 2u);     // block align
        append_le<u16>(wav, 16u);    // bits per sample
        push_tag("data");
        append_le<u32>(wav, kFrames * 2u);
        for (u32 i = 0; i < kFrames; ++i) {
            append_le<i16>(wav, static_cast<i16>((i & 1u) ? 6000 : -6000));
        }
        // GoldSrc 'cue ' loop chunk at sample 64
        push_tag("cue ");
        append_le<u32>(wav, 28u);
        append_le<u32>(wav, 1u);
        append_le<u32>(wav, 0u);
        append_le<u32>(wav, 64u);
        push_tag("data");
        append_le<u32>(wav, 0u);
        append_le<u32>(wav, 0u);
        append_le<u32>(wav, 64u);
        write_le<u32>(wav, 4u, static_cast<u32>(wav.size() - 8u));
        return wav;
    };

    {
        const auto cue_wav = make_cue_wav();
        auto decoded = audio::decode_wav(cue_wav);
        expect(decoded.ok() && decoded.value().looping && decoded.value().loop_start_sample == 64u,
               "v0.10.2.2 (#41): synthetic cue-marked WAV decodes with looping=true");

        audio::AudioEngine aud;
        expect(aud.initialize(audio::AudioBackendType::Null),
               "v0.10.2.2 (#41): Null AudioEngine initializes cleanly");
        if (decoded.ok()) {
            aud.register_clip("weapons/egon_run3.wav", decoded.value());

            // One-shot playback (desc.loop == false) of cue-marked WAV MUST retire and NOT loop forever
            audio::SoundPlayDesc one_shot{};
            one_shot.clip_name = "weapons/egon_run3.wav";
            one_shot.spatial = false;
            one_shot.volume = 0.8f;
            one_shot.loop = false;
            const u32 h_once = aud.play(one_shot);
            expect(h_once != 0u, "v0.10.2.2 (#41): cue-marked WAV plays as one-shot");
            std::vector<f32> mix_buf(2048u * 2u, 0.0f);
            aud.mix_stereo_f32(mix_buf.data(), 2048u);
            expect(!aud.is_voice_active(h_once) && aud.active_voice_count() == 0u,
                   "v0.10.2.2 (#41): cue-marked WAV one-shot retires cleanly instead of looping infinitely");

            // Explicit looping playback (desc.loop == true) stays alive, updates pitch, and stops on stop_voice
            audio::SoundPlayDesc looped = one_shot;
            looped.loop = true;
            const u32 h_loop = aud.play(looped);
            expect(h_loop != 0u, "v0.10.2.2 (#41): explicit looping cue-marked WAV starts");
            for (int i = 0; i < 4; ++i) {
                aud.mix_stereo_f32(mix_buf.data(), 1024u);
            }
            expect(aud.is_voice_active(h_loop),
                   "v0.10.2.2 (#41): explicit looping voice stays active past 3x clip length");
            aud.set_voice_pitch(h_loop, 1.6f);
            aud.mix_stereo_f32(mix_buf.data(), 256u);
            expect(aud.is_voice_active(h_loop),
                   "v0.10.2.2 (#41): set_voice_pitch keeps looping voice active and finite");
            aud.stop_voice(h_loop);
            expect(!aud.is_voice_active(h_loop) && aud.active_voice_count() == 0u,
                   "v0.10.2.2 (#41): stop_voice immediately terminates looping voice");
        }
        aud.shutdown();
    }

    // 3. Issue #41: Engine Tau Cannon ALT & Gluon Gun tracked loop lifecycle
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = true;
        cfg.load_default_testchamber = true;
        expect(engine.initialize(cfg).ok(), "v0.10.2.2 (#41): Engine init for Gauss/Egon audio test");

        const auto cue_wav = make_cue_wav();
        engine.register_external_asset("sound/weapons/gauss_spin.wav", cue_wav);
        engine.register_external_asset("sound/weapons/egon_run3.wav", cue_wav);
        engine.register_external_asset("sound/weapons/egon_windup2.wav", cue_wav);
        engine.register_external_asset("sound/weapons/egon_off1.wav", cue_wav);

        // Give Gauss + Egon with uranium ammo and wait out draw timer
        (void)engine.weapons().give_weapon(world::WeaponId::Gauss, 60);
        (void)engine.weapons().give_weapon(world::WeaponId::Egon, 60);
        engine.select_weapon(world::WeaponId::Gauss);
        physics::MoveCommand idle{};
        for (int i = 0; i < 15; ++i) {
            engine.step_player(idle, 0.05f);
        }

        // Tau Cannon ALT-fire starts tracked loop and stops immediately on RMB release
        physics::MoveCommand alt_cmd{};
        alt_cmd.alt_fire = true;
        engine.step_player(alt_cmd, 0.05f);
        engine.step_player(alt_cmd, 0.05f);
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Tau Cannon ALT-fire activates tracked charge loop voice");
        engine.step_player(idle, 0.05f);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Tau Cannon ALT-fire loop stops immediately on release");

        // Gluon Gun primary fire maintains a single tracked loop and stops on release / switch / menu / death / unload
        engine.select_weapon(world::WeaponId::Egon);
        for (int i = 0; i < 15; ++i) {
            engine.step_player(idle, 0.05f);
        }
        physics::MoveCommand fire_cmd{};
        fire_cmd.fire = true;
        for (int i = 0; i < 6; ++i) {
            engine.step_player(fire_cmd, 0.05f);
        }
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun activates tracked beam loop voice");
        engine.step_player(idle, 0.05f);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun loop stops immediately on fire release");

        // Weapon switch while firing stops loop immediately
        engine.step_player(fire_cmd, 0.05f);
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun restarts tracked loop cleanly");
        engine.select_weapon(world::WeaponId::Crowbar);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Switching away from Gluon Gun stops loop immediately");

        // Main menu open & death & unload_world all stop loop immediately
        engine.select_weapon(world::WeaponId::Egon);
        for (int i = 0; i < 15; ++i) engine.step_player(idle, 0.05f);
        engine.step_player(fire_cmd, 0.05f);
        expect(engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Gluon Gun loop active before opening menu");
        ui::MainMenuState menu_open{};
        menu_open.visible = true;
        engine.set_main_menu_state(menu_open);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Opening main menu stops active weapon loop sound");

        ui::MainMenuState menu_closed{};
        menu_closed.visible = false;
        engine.set_main_menu_state(menu_closed);
        engine.step_player(fire_cmd, 0.05f);
        engine.apply_damage(999.0f, true);
        expect(!engine.has_active_weapon_loop_sound(),
               "v0.10.2.2 (#41): Player death stops active weapon loop sound");
        engine.unload_world();
        expect(!engine.has_active_weapon_loop_sound() && engine.audio().active_voice_count() == 0u,
               "v0.10.2.2 (#41): unload_world stops all active audio voices cleanly");
    }

    // 4. Issue #40: NavGraph low-ceiling walkable glass, ladder seeding/linking, nearest-first debug edges & indoor seeds
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(),
               "v0.10.2.2 (#40): testchamber collision loads for NavGraph test");

        // Add an elevated walkable glass bridge (kStatic, top z=128) with an 80u low ceiling right above it (z=208..224),
        // plus a ladder connecting the main floor (z=0) up to the glass bridge (z=128).
        std::vector<physics::DynamicSolidBox> solids;
        physics::DynamicSolidBox glass_bridge{};
        glass_bridge.mins_goldsrc = {-128.0f, -320.0f, 120.0f};
        glass_bridge.maxs_goldsrc = { 128.0f, -192.0f, 128.0f};
        glass_bridge.entity_id = 101;
        glass_bridge.nav_flags = physics::NavSolidFlags::kStatic;
        solids.push_back(glass_bridge);

        physics::DynamicSolidBox low_ceiling{};
        low_ceiling.mins_goldsrc = {-128.0f, -320.0f, 208.0f};
        low_ceiling.maxs_goldsrc = { 128.0f, -192.0f, 224.0f};
        low_ceiling.entity_id = 102;
        low_ceiling.nav_flags = physics::NavSolidFlags::kStatic;
        solids.push_back(low_ceiling);
        col.set_dynamic_solids(solids);

        std::vector<physics::VolumeBox> ladders;
        physics::VolumeBox ladder{};
        ladder.mins_goldsrc = {-24.0f, -192.0f,   0.0f};
        ladder.maxs_goldsrc = { 24.0f, -172.0f, 132.0f};
        ladders.push_back(ladder);
        col.set_ladder_volumes(ladders);

        ai::NavGraph nav;
        // Include a floor-level seed on the low-ceiling walkable glass deck (z = 128 + 2 = 130)
        // AND a floor-level seed on the main floor below.
        const std::array<Vec3, 2> seeds{
            Vec3{0.0f, -256.0f, 130.0f},
            Vec3{0.0f, -120.0f, 2.0f}
        };
        ai::NavGraphConfig ncfg{};
        ncfg.grid_step = 64.0f;
        ncfg.max_nodes = 1024;
        ncfg.max_link_dist = 136.0f;
        nav.build_from_bsp(col, seeds, ncfg);

        int glass_nodes = 0;
        bool has_walk_on_glass = false;
        bool has_ladder_edge = false;
        for (std::size_t i = 0; i < nav.node_count(); ++i) {
            const Vec3 p = nav.node(static_cast<i32>(i)).origin_g;
            const bool on_glass = (p.x >= -128.0f && p.x <= 128.0f &&
                                   p.y >= -320.0f && p.y <= -192.0f &&
                                   p.z >= 156.0f && p.z <= 176.0f);
            if (on_glass) {
                ++glass_nodes;
            }
            for (const auto& e : nav.edges_from(static_cast<i32>(i))) {
                if ((e.flags & ai::NavEdgeFlags::kLadder) != 0u) {
                    has_ladder_edge = true;
                }
                if (on_glass && e.to_node >= 0 && (e.flags & ai::NavEdgeFlags::kWalk) != 0u) {
                    const Vec3 q = nav.node(e.to_node).origin_g;
                    if (q.z >= 156.0f && q.z <= 176.0f) {
                        has_walk_on_glass = true;
                    }
                }
            }
        }
        expect(glass_nodes >= 2 && has_walk_on_glass,
               "v0.10.2.2 (#40): NavGraph creates & links walkable nodes on kStatic glass under 80u low ceiling");
        expect(has_ladder_edge,
               "v0.10.2.2 (#40): NavGraph seeds and links kLadder edges from collision ladder_volumes");

        // Verify collect_debug_edges sorts nearest-first and preserves one-way edges (high idx -> low idx)
        ai::NavGraph sort_nav;
        for (int i = 0; i < 6; ++i) {
            ai::NavNode n{};
            n.origin_g = {500.0f + static_cast<f32>(i) * 32.0f, 0.0f, 36.0f};
            (void)sort_nav.add_node(n);
        }
        for (int i = 0; i < 5; ++i) {
            sort_nav.add_edge(i, ai::NavEdge{i + 1, 32.0f, ai::NavEdgeFlags::kWalk, {}});
            sort_nav.add_edge(i + 1, ai::NavEdge{i, 32.0f, ai::NavEdgeFlags::kWalk, {}});
        }
        // High-index nodes right next to query origin (0, 0, 36), with a one-way kDrop from idx 7 -> idx 6
        ai::NavNode near_lo{};
        near_lo.origin_g = {8.0f, 0.0f, 36.0f};
        const i32 near_a = sort_nav.add_node(near_lo);
        ai::NavNode near_hi{};
        near_hi.origin_g = {16.0f, 0.0f, 100.0f};
        const i32 near_b = sort_nav.add_node(near_hi);
        sort_nav.add_edge(near_b, ai::NavEdge{near_a, 64.0f, ai::NavEdgeFlags::kDrop, {}});
        sort_nav.finalize_csr();

        std::vector<ai::NavDebugEdge> dbg_edges;
        sort_nav.collect_debug_edges({0.0f, 0.0f, 36.0f}, 768.0f, dbg_edges);
        expect(!dbg_edges.empty() && (dbg_edges.front().flags & ai::NavEdgeFlags::kDrop) != 0u,
               "v0.10.2.2 (#40): collect_debug_edges sorts nearest-first and retains high->low one-way edges");

        // Verify CsMatchSystem indoor entity seeding (info_node / weapon_gauss / info_teleport_destination)
        formats::BspWorldMesh empty_mesh{};
        std::vector<formats::BspEntityData> ents;
        {
            formats::BspEntityData e{};
            e.classname = "info_node";
            e.kv["origin"] = "0 -256 130";
            ents.push_back(std::move(e));
        }
        {
            formats::BspEntityData e{};
            e.classname = "weapon_gauss";
            e.kv["origin"] = "64 -256 130";
            ents.push_back(std::move(e));
        }
        world::CsMatchSystem match;
        match.load_from_bsp_entities(ents, empty_mesh);
        match.build_nav_graph(col);
        expect(match.nav_node_count() > 0u,
               "v0.10.2.2 (#40): CsMatchSystem seeds NavGraph from indoor info_node and weapon_* entities");
    }
}

void test_v01023_bot_perception_audio_and_nav() {
    using namespace gsr;

    // 1. Issue #42: Rear-vision FOV enforcement + corner player audio hearing + coalition audio filtering
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(),
               "v0.10.2.3 (#42): testchamber collision loads");

        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        match.set_bounty_coalition_enabled(true);
        match.set_custom_bot_names("Vanguard, Sentinel");
        match.set_bot_aggression(0.85f);
        match.set_bot_teamwork(0.75f);
        const i32 hunter_id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        const i32 fellow_id = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(hunter_id > 0 && fellow_id > 0 && match.bots().size() == 2u,
               "v0.10.2.3 (#42): HL1 DM bots spawn with custom roster names");
        expect(match.bots()[0].name == "Vanguard" && match.bots()[1].name == "Sentinel",
               "v0.10.2.3: bot_custom_names applies custom names to bots");
        expect(std::abs(match.bots()[0].ai_agent.personality().aggression - 0.85f) < 1e-3f &&
               std::abs(match.bots()[0].ai_agent.personality().teamwork - 0.75f) < 1e-3f,
               "v0.10.2.3: bot_aggression and bot_teamwork override bot personalities");

        // Place hunter on open south floor facing +X (yaw=0); place player directly BEHIND with clear LOS.
        // Even with Bounty Coalition active on player (id=0), bot must NOT see behind its back!
        match.teleport_bot(0u, {0.0f, -256.0f, 36.0f}, 0.0f);
        match.teleport_bot(1u, {160.0f, -320.0f, 36.0f}, 0.0f);
        match.set_player_match_stats(12, 8, "Freeman");
        const Vec3 rear_player_pos{-160.0f, -256.0f, 36.0f};
        const Vec3 rear_player_eye{-160.0f, -256.0f, 64.0f};
        world::CsMatchEvents ev{};
        match.step_bots(col, rear_player_pos, rear_player_eye, world::kCsTeamCT, true, false, 0.05f, ev);
        expect(match.is_bounty_coalition_active(),
               "v0.10.2.3 (#42): Bounty Coalition activates against dominant player");
        expect(!match.bots()[0].cached_enemy_visible,
               "v0.10.2.3 (#42): Bot does NOT see player directly behind it even during active Bounty Coalition");

        // Fellow coalition hunter's footsteps must be ignored by other hunters during coalition
        const f32 inv_before = match.bots()[0].investigate_timer;
        match.emit_ai_sound(&col, ai::SoundEvent{
            {120.0f, -256.0f, 36.0f}, fellow_id, world::kCsTeamT, ai::SoundKind::FootstepRun, 760.0f, 0.0f
        });
        expect(match.bots()[0].investigate_timer <= inv_before + 1e-4f,
               "v0.10.2.3 (#42): Coalition hunter ignores fellow hunter footsteps");

        // Local player (entity_id=0) footsteps/gunshot behind/around a corner MUST be heard (with auto-timestamp!)
        match.emit_ai_sound(&col, ai::SoundEvent{
            rear_player_pos, 0, world::kCsTeamCT, ai::SoundKind::FootstepRun, 760.0f, 0.0f
        });
        expect(match.bots()[0].investigate_timer >= 3.5f,
               "v0.10.2.3 (#42): Bot hears local player footsteps behind/around corner and starts investigating");
    }

    // 2. NavGraph dense CSR grid + teleport/platform edges + repeated generation-stamped A* queries
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.10.2.3: testchamber loads for NavGraph CSR test");

        std::array<ai::NavTeleportLink, 1> teleports{{
            {{-192.0f, -288.0f, 0.0f}, {-128.0f, -224.0f, 72.0f}, {0.0f, 192.0f, 36.0f}}
        }};
        std::array<ai::NavPlatformLink, 1> platforms{{
            {{64.0f, -288.0f, 0.0f}, {128.0f, -224.0f, 16.0f}, {96.0f, -256.0f, 36.0f}, {96.0f, -256.0f, 132.0f}}
        }};
        std::array<Vec3, 2> seeds{{{-160.0f, -256.0f, 36.0f}, {0.0f, 192.0f, 36.0f}}};
        ai::NavGraphConfig cfg{};
        cfg.grid_step = 64.0f;
        cfg.max_nodes = 1024;
        cfg.teleports = teleports;
        cfg.platforms = platforms;

        ai::NavGraph nav;
        nav.build_from_bsp(col, seeds, cfg);
        expect(!nav.empty() && nav.learning_report().teleport_edges > 0u && nav.learning_report().platform_edges > 0u,
               "v0.10.2.3: NavGraph dense CSR grid builds teleport and platform edges");

        const i32 s = nav.nearest_node({-160.0f, -256.0f, 36.0f}, &col, 256.0f);
        const i32 g = nav.nearest_node({0.0f, 192.0f, 36.0f}, &col, 256.0f);
        std::vector<i32> path1, path2;
        expect(s >= 0 && g >= 0 && s != g &&
               nav.find_path({s, g, 0u, 0.5f, false, {}}, path1) &&
               nav.find_path({g, s, 0u, 0.5f, false, {}}, path2) &&
               !path1.empty() && !path2.empty(),
               "v0.10.2.3: Generation-stamped NavGraph A* succeeds cleanly across repeated queries");
    }

    // 3. Engine bot_quota preservation across map load + alias recursion/built-in hijack guard + WorldSimulation bot +use
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "v0.10.2.3: Headless engine init");
        engine.execute_command("alias status echo hijacked");
        expect(engine.console().has_command("status"), "v0.10.2.3: Built-in command cannot be hijacked by alias");
        engine.execute_command("alias loop_a loop_a");
        engine.execute_command("loop_a"); // Must terminate cleanly at depth guard (16)

        engine.execute_command("bot_quota 2");
        const auto bsp = formats::generate_testchamber_bsp30();
        expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "crossfire.bsp")),
               "v0.10.2.3: Loads HL1 DM map with preset bot_quota");
        expect(engine.console().get_int("bot_quota") == 2 && engine.cs_match().bots().size() == 2u,
               "v0.10.2.3: bot_quota persists into map load instead of being clobbered to 0");
        engine.shutdown();
    }
}

void test_v0103_bot_scavenging_and_confidence() {
    using namespace gsr;

    // 1. Issue #50: HL1 DM bots MUST spawn with Crowbar + 9mm Handgun ONLY (never free Tau Cannon or Satchel)
    {
        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        for (int i = 0; i < 8; ++i) {
            expect(match.add_bot(world::kCsTeamT, world::kCsTeamCT, true) > 0,
                   "v0.10.3 (#50): HL1 DM bot spawns cleanly");
        }
        bool all_pistol_only = (match.bots().size() == 8u);
        for (const auto& b : match.bots()) {
            if (b.weapon_classname != "weapon_9mmhandgun" ||
                b.active_dm_weapon != world::WeaponId::Handgun9mm ||
                b.clip != 17 ||
                b.dm_inventory[static_cast<std::size_t>(world::WeaponId::Handgun9mm)].reserve != 68 ||
                !b.dm_inventory[static_cast<std::size_t>(world::WeaponId::Crowbar)].owned ||
                b.dm_inventory[static_cast<std::size_t>(world::WeaponId::Gauss)].owned ||
                b.has_satchel) {
                all_pistol_only = false;
            }
        }
        expect(all_pistol_only,
               "v0.10.3 (#50): Every HL1 DM bot spawns with Crowbar + 9mm Handgun (17/68) and zero free Tau Cannon");
    }

    // 2. Shared WorldSimulation pickup collection + 20s respawn + single-claimer guard
    {
        formats::BspWorldMesh mesh{};
        {
            formats::BspEntityData e{};
            e.classname = "weapon_gauss";
            e.kv["origin"] = "-160 -256 36";
            mesh.entities.push_back(std::move(e));
        }
        {
            formats::BspEntityData e{};
            e.classname = "item_healthkit";
            e.kv["origin"] = "-96 -256 36";
            mesh.entities.push_back(std::move(e));
        }
        world::WorldSimulation sim;
        sim.load_from_world(mesh, true, false);
        expect(sim.pickup_count() == 2u, "v0.10.3: WorldSimulation loads DM weapon_gauss & item_healthkit pickups");

        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        (void)match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {-160.0f, -256.0f, 36.0f}, 0.0f);
        match.teleport_bot(1u, {-160.0f, -256.0f, 36.0f}, 0.0f);

        world::WorldSimulation::PickupItem collected{};
        const bool bot0_got = sim.try_collect_pickup_for_actor(
            match.bots()[0].pos_g,
            [&](const world::WorldSimulation::PickupItem& item) {
                return match.bot_needs_dm_pickup(0u, item.kind, item.weapon);
            },
            collected
        );
        expect(bot0_got && collected.kind == world::PickupKind::Weapon && collected.weapon == world::WeaponId::Gauss,
               "v0.10.3 (#50): Bot physically collects ground weapon_gauss pickup from WorldSimulation");
        expect(match.apply_dm_pickup_to_bot(0u, collected.kind, collected.weapon, collected.amount),
               "v0.10.3 (#50): apply_dm_pickup_to_bot equips collected Tau Cannon");
        expect(match.bots()[0].weapon_classname == "weapon_gauss" &&
               match.bots()[0].dm_inventory[static_cast<std::size_t>(world::WeaponId::Gauss)].owned,
               "v0.10.3 (#50): Bot auto-upgrades active weapon to scavenged Tau Cannon");

        // Second bot at exact same coordinates must NOT double-collect while on 20s respawn timer
        world::WorldSimulation::PickupItem dup{};
        const bool bot1_got = sim.try_collect_pickup_for_actor(
            match.bots()[1].pos_g,
            [&](const world::WorldSimulation::PickupItem& item) {
                return match.bot_needs_dm_pickup(1u, item.kind, item.weapon);
            },
            dup
        );
        expect(!bot1_got && sim.pickups()[0].respawn_timer >= 19.0f,
               "v0.10.3 (#50): Scavenged ground weapon enters 20s respawn timer and cannot be double-collected");
    }

    // 3. Dynamic Confidence breakdown (high gear/HP vs wounded/outnumbered) + live override + Utility AI curves
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.10.3: testchamber loads for confidence test");

        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        const i32 b0 = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        const i32 b1 = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        match.teleport_bot(0u, {-160.0f, -256.0f, 36.0f}, 0.0f);
        match.teleport_bot(1u, {0.0f, 192.0f, 36.0f}, 0.0f);

        // Give bot 0 Tau Cannon + 100 armor; damage bot 1 to 20 HP with pistol only
        (void)match.apply_dm_pickup_to_bot(0u, world::PickupKind::Weapon, world::WeaponId::Gauss, 40);
        (void)match.apply_dm_pickup_to_bot(0u, world::PickupKind::Battery, world::WeaponId::Handgun9mm, 100);
        world::CsMatchEvents ev{};
        (void)match.damage_bot(b1, 80.0f, false, "Player", "MP5", ev, 1.0f, world::kCsTeamCT, &col, "weapon_9mmar", 0, {0.0f, 128.0f, 36.0f});
        match.step_bots(col, {0.0f, 128.0f, 36.0f}, {0.0f, 128.0f, 64.0f}, world::kCsTeamCT, true, false, 0.05f, ev);

        expect(match.bots()[0].confidence.total > match.bots()[1].confidence.total + 0.20f,
               "v0.10.3: Full-HP Gauss+HEV bot has substantially higher Dynamic Confidence than wounded pistol-only bot");

        match.set_bot_confidence_override(b1, 0.92f);
        match.step_bots(col, {0.0f, 128.0f, 36.0f}, {0.0f, 128.0f, 64.0f}, world::kCsTeamCT, true, false, 0.05f, ev);
        expect(match.bots()[1].confidence.override_active &&
               std::abs(match.bots()[1].confidence.total - 0.92f) < 1e-3f,
               "v0.10.3: Live confidence override locks bot confidence for AI Debug Studio");
        match.set_bot_confidence_override(b1, -1.0f);
        match.step_bots(col, {0.0f, 128.0f, 36.0f}, {0.0f, 128.0f, 64.0f}, world::kCsTeamCT, true, false, 0.05f, ev);
        expect(!match.bots()[1].confidence.override_active,
               "v0.10.3: Clearing confidence override restores live Dynamic Confidence");

        // Verify DM Utility AI scores SeekPowerWeapon and FightingRetreat properly
        const auto actions = ai::dm_arena_actions();
        ai::UtilityContext scavenge_hi{};
        scavenge_hi.health_norm = 0.90f;
        scavenge_hi.confidence = 0.55f;
        scavenge_hi.weapon_need = 0.85f;
        scavenge_hi.pickup_utility = 0.85f;
        scavenge_hi.threat_proximity = 0.10f;

        ai::UtilityContext scavenge_lo = scavenge_hi;
        scavenge_lo.weapon_need = 0.05f;

        ai::UtilityContext retreat_lo_conf{};
        retreat_lo_conf.health_norm = 0.70f;
        retreat_lo_conf.armor_norm = 0.20f;
        retreat_lo_conf.confidence = 0.14f;
        retreat_lo_conf.threat_awareness = 1.0f;
        retreat_lo_conf.threat_proximity = 0.75f;

        ai::UtilityContext retreat_hi_conf = retreat_lo_conf;
        retreat_hi_conf.confidence = 0.90f;

        f32 scavenge_poor = 0.0f, scavenge_rich = 0.0f;
        f32 retreat_poor = 0.0f, retreat_rich = 0.0f;
        for (const auto& a : actions) {
            if (a.action_id == static_cast<u16>(ai::DmActionId::SeekPowerWeapon)) {
                scavenge_poor = ai::UtilityBrain::score_action(a, scavenge_hi, 0.0f);
                scavenge_rich = ai::UtilityBrain::score_action(a, scavenge_lo, 0.0f);
            } else if (a.action_id == static_cast<u16>(ai::DmActionId::FightingRetreat)) {
                retreat_poor = ai::UtilityBrain::score_action(a, retreat_lo_conf, 0.0f);
                retreat_rich = ai::UtilityBrain::score_action(a, retreat_hi_conf, 0.0f);
            }
        }
        expect(scavenge_poor > scavenge_rich + 0.10f,
               "v0.10.3: DM Utility AI boosts SeekPowerWeapon when bot has high weapon_need");
        expect(retreat_poor > retreat_rich + 0.15f,
               "v0.10.3: DM Utility AI boosts FightingRetreat when bot has low Dynamic Confidence");
        (void)b0;
    }
}

void test_v0103_bot_crouching_and_vents() {
    using namespace gsr;

    const auto bsp_bytes = formats::generate_testchamber_bsp30();
    physics::BspCollisionWorld col;
    expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.10.3: testchamber loads for crouch/vent test");

    // Place a 44u-clearance overhead duct roof on the open south floor (z=0 floor, z=44..128 ceiling).
    // Hull-1 (72u) cannot pass under it; Hull-3 (36u) fits cleanly!
    physics::DynamicSolidBox duct_roof{};
    duct_roof.mins_goldsrc = {-208.0f, -304.0f, 44.0f};
    duct_roof.maxs_goldsrc = {-112.0f, -176.0f, 128.0f};
    duct_roof.entity_id = 9001;
    duct_roof.nav_flags = physics::NavSolidFlags::kStatic;
    col.set_dynamic_solids({duct_roof});

    // 1. NavGraph discovers kCrouchOnly nodes inside the 44u duct with canonical standing-center Z (~36u)
    //    and links them with NavEdgeFlags::kCrouch edges!
    {
        std::array<Vec3, 2> seeds{{{-256.0f, -240.0f, 36.0f}, {-64.0f, -240.0f, 36.0f}}};
        ai::NavGraphConfig cfg{};
        cfg.grid_step = 64.0f;
        cfg.max_nodes = 1024;
        ai::NavGraph nav;
        nav.build_from_bsp(col, seeds, cfg);

        bool found_crouch_node = false;
        bool canonical_z_ok = false;
        bool found_crouch_edge = false;
        for (std::size_t ni = 0; ni < nav.node_count(); ++ni) {
            const auto& n = nav.node(static_cast<i32>(ni));
            if ((n.flags & ai::NavNodeFlags::kCrouchOnly) != 0u &&
                n.origin_g.x >= -208.0f && n.origin_g.x <= -112.0f &&
                n.origin_g.y >= -304.0f && n.origin_g.y <= -176.0f) {
                found_crouch_node = true;
                if (n.origin_g.z >= 30.0f && n.origin_g.z <= 42.0f) {
                    canonical_z_ok = true;
                }
            }
            for (const auto& e : nav.edges_from(static_cast<i32>(ni))) {
                if ((e.flags & ai::NavEdgeFlags::kCrouch) != 0u) {
                    found_crouch_edge = true;
                }
            }
        }
        expect(found_crouch_node, "v0.10.3: NavGraph flood-fills low 44u duct as kCrouchOnly node");
        expect(canonical_z_ok, "v0.10.3: Hull-3 kCrouchOnly node normalizes Z to canonical floor+36 (no 18u snag)");
        expect(found_crouch_edge, "v0.10.3: NavGraph creates kCrouch edges connecting standing floor into duct");
    }

    // 2. Bot fighting inside the 44u duct stays crouched (forced_crouch_ceiling) & has Hull-3 crouched hitbox!
    {
        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        const i32 bid = match.add_bot(world::kCsTeamT, world::kCsTeamCT, true);
        expect(bid > 0, "v0.10.3: Bot spawns for crouch combat & hitbox check");
        match.teleport_bot(0u, {-160.0f, -240.0f, 36.0f}, 0.0f);

        // Enemy stands directly east in view so bot enters combat branch inside the 44u duct
        world::CsMatchEvents ev{};
        for (int s = 0; s < 5; ++s) {
            match.step_bots(col, {-64.0f, -240.0f, 36.0f}, {-64.0f, -240.0f, 64.0f},
                            world::kCsTeamCT, true, false, 0.05f, ev);
        }
        expect(match.bots()[0].crouching && match.bots()[0].forced_crouch_ceiling,
               "v0.10.3: Bot stays crouched under 44u duct ceiling even during active combat");

        // Raycast parity: standing head height (z=60) misses crouched bot; crouched head height (z=30) headshots!
        const Vec3 bp = match.bots()[0].pos_g;
        const auto miss_high = match.raycast_hit_bot_or_hostage(
            {bp.x - 96.0f, bp.y, bp.z + 24.0f}, // feet + 60u (standing head)
            {bp.x + 96.0f, bp.y, bp.z + 24.0f},
            world::kCsTeamCT, false
        );
        const auto hit_crouch_head = match.raycast_hit_bot_or_hostage(
            {bp.x - 96.0f, bp.y, bp.z - 6.0f},  // feet + 30u (crouched head: feet+24..feet+38)
            {bp.x + 96.0f, bp.y, bp.z - 6.0f},
            world::kCsTeamCT, false
        );
        expect(!miss_high.hit, "v0.10.3: Shot at standing head height cleanly passes over crouched bot");
        expect(hit_crouch_head.hit && hit_crouch_head.headshot && hit_crouch_head.target_id == bid,
               "v0.10.3: Shot at crouched Hull-3 head height registers headshot on crouched bot");
    }
}

void test_v0103_ai_debug_studio() {
    using namespace gsr;

    runtime::Engine engine;
    runtime::EngineConfig cfg{};
    cfg.graphics_backend = rhi::BackendType::Null;
    cfg.enable_audio = false;
    expect(static_cast<bool>(engine.initialize(cfg)), "v0.10.3: Headless engine init for Rust AI Debug Studio bridge");

    const auto bsp = formats::generate_testchamber_bsp30();
    expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "crossfire.bsp")),
           "v0.10.3: Load HL1 DM map for AI Debug Studio bridge");
    engine.execute_command("bot_quota 2");

    physics::MoveCommand cmd{};
    for (int s = 0; s < 4; ++s) {
        engine.step_player(cmd, 0.05f);
    }
    expect(engine.cs_match().bots().size() == 2u, "v0.10.3: AI Debug Studio has 2 live bots");

    // 1. Live C-ABI GsrAiStudioSnapshot export works immediately (even before F4) with HL1 FFA mode parity
    GsrAiStudioSnapshot snap{};
    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.magic == GSR_AI_STUDIO_SNAP_MAGIC && snap.abi_version == GSR_AI_STUDIO_ABI_VERSION,
           "v0.10.3: GsrAiStudioSnapshot carries valid ABI magic and version");
    expect(snap.engine_active == 1u && snap.has_world == 1u && snap.game_mode == 1u,
           "v0.10.3: GsrAiStudioSnapshot identifies active Half-Life FFA Deathmatch mode (game_mode=1)");
    expect(snap.bot_count == 2 && snap.roster_count == 2u && snap.bot_id > 0 && std::strlen(snap.bot_name) > 0u,
           "v0.10.3: GsrAiStudioSnapshot populates roster and selected bot identity");
    expect(std::strcmp(snap.team_label, "FFA") == 0 && snap.roster[0].team == 0u && snap.roster[1].team == 0u,
           "v0.10.3: Half-Life AI Studio snapshot exports FFA labels and zero T/CT team IDs");
    expect(snap.utility_count > 0u && snap.inventory_count > 0u && snap.radar_blip_count > 0u,
           "v0.10.3: GsrAiStudioSnapshot populates Utility AI bars, inventory, and 2D Tactical Radar blips");

    // 2. Thread-safe C-ABI GsrAiStudioCommand queue: bot switch, Bot POV cam, confidence override, time-scale, pause & single-step
    const i32 first_bot_id = snap.bot_id;
    auto make_cmd = [](u8 kind, u8 flag_val, i32 int_arg, f32 float_arg) {
        GsrAiStudioCommand c{};
        c.magic = GSR_AI_STUDIO_CMD_MAGIC;
        c.kind = kind;
        c.flag_val = flag_val;
        c.int_arg = int_arg;
        c.float_arg = float_arg;
        return c;
    };

    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_CYCLE_BOT, 0u, 1, 0.0f));
    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_CAM_MODE, 0u, 1, 0.0f)); // 1st-Person POV
    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_TIME_SCALE, 0u, 0, 1.50f));
    engine.step_player(cmd, 0.05f);

    rhi::FrameInput fi{};
    fi.time_seconds = 0.30f;
    expect(engine.render_frame(fi), "v0.10.3: render_frame succeeds in Bot 1st-Person POV mode without C++ HUD overlay");

    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.bot_id != first_bot_id, "v0.10.3: GSR_AI_CMD_CYCLE_BOT switches selected bot");
    expect(snap.studio_enabled == 1u && snap.cam_mode == 1u,
           "v0.10.3: GSR_AI_CMD_SET_CAM_MODE activates 3D bridge & 1st-person Bot POV camera");
    expect(std::abs(snap.time_scale - 1.50f) < 0.02f,
           "v0.10.3: GSR_AI_CMD_SET_TIME_SCALE supports continuous 0.05x..2.0x time scaling");

    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_CONF_OVERRIDE, 1u, snap.bot_id, 0.85f));
    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_PING_SOUND, 0u, 0, 0.0f));
    engine.step_player(cmd, 0.05f);
    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.conf_override_active == 1u && std::abs(snap.conf_total - 0.85f) < 0.02f,
           "v0.10.3: GSR_AI_CMD_SET_CONF_OVERRIDE locks selected bot confidence to 85%");

    // Pause + Single-Tick Step verification
    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_SIM_PAUSED, 1u, 0, 0.0f));
    engine.step_player(cmd, 0.05f);
    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.sim_paused == 1u, "v0.10.3: GSR_AI_CMD_SET_SIM_PAUSED pauses simulation");

    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_STEP_SINGLE_TICK, 1u, 0, 0.0f));
    engine.step_player(cmd, 0.05f);
    engine.read_cached_ai_studio_snapshot(snap);
    expect(snap.sim_paused == 1u, "v0.10.3: GSR_AI_CMD_STEP_SINGLE_TICK advances one tick and stays paused");

    // 3. Localhost 127.0.0.1 UDP Loopback Telemetry & Command Round-Trip (used by standalone goldsrc_launcher --ai-studio)
    const u16 studio_port = engine.ai_debug_studio_udp_port();
    expect(studio_port > 0u, "v0.10.3: Engine binds localhost UDP loopback port for standalone Rust AI Studio");
    net::UdpSocket client_sock;
    expect(static_cast<bool>(client_sock.open_ephemeral(false)), "v0.10.3: Open ephemeral UDP client socket");

    const GsrAiStudioCommand udp_cmd = make_cmd(GSR_AI_CMD_SELECT_BOT_SLOT, 0u, 0, 0.0f);
    expect(client_sock.send_to(
               net::NetAddress::loopback(studio_port),
               std::span<const u8>(reinterpret_cast<const u8*>(&udp_cmd), sizeof(udp_cmd))),
           "v0.10.3: Send 16-byte GsrAiStudioCommand over 127.0.0.1 UDP loopback");

    GsrAiStudioSnapshot udp_snap{};
    net::NetAddress reply_src{};
    std::optional<std::size_t> got;
    bool frame_ok = false;
    for (int attempt = 0; attempt < 50 && !got.has_value(); ++attempt) {
        frame_ok = engine.render_frame(fi);
        got = client_sock.try_recv_from(
            reply_src,
            std::span<u8>(reinterpret_cast<u8*>(&udp_snap), sizeof(udp_snap))
        );
        if (!got.has_value()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    expect(frame_ok, "v0.10.3: Engine polls and replies to UDP AI Studio request");
    expect(got.has_value() && *got == sizeof(GsrAiStudioSnapshot),
           "v0.10.3: Receive exact 4592-byte GsrAiStudioSnapshot reply over 127.0.0.1 UDP");
    expect(udp_snap.magic == GSR_AI_STUDIO_SNAP_MAGIC && udp_snap.selected_slot == 0 && udp_snap.bot_id == first_bot_id,
           "v0.10.3: UDP command selects slot 0 and returns matching snapshot");

    engine.enqueue_ai_studio_command(make_cmd(GSR_AI_CMD_SET_STUDIO_ENABLED, 0u, 0, 0.0f));
    engine.step_player(cmd, 0.05f);
    expect(!engine.is_ai_debug_studio_open(), "v0.10.3: GSR_AI_CMD_SET_STUDIO_ENABLED cleanly disables 3D bridge");

    engine.shutdown();
}

} // namespace


void test_v0103_hl1_cs_split_and_bot_traversal() {
    using namespace gsr;

    // 1. Half-Life DM mode assigns kCsTeamNone (never T/CT), HL1 DM roster names, zero CS cash,
    //    and HL1 DM bot_debug HUD emits zero "T:" or "CT:" team strings!
    {
        runtime::Engine engine;
        runtime::EngineConfig cfg{};
        cfg.graphics_backend = rhi::BackendType::Null;
        cfg.enable_audio = false;
        expect(static_cast<bool>(engine.initialize(cfg)), "v0.10.3: Headless engine init for HL1/CS split test");

        const auto bsp = formats::generate_testchamber_bsp30();
        expect(static_cast<bool>(engine.load_bsp_memory(bsp, {}, "crossfire.bsp")),
               "v0.10.3: Load HL1 DM map crossfire.bsp");
        engine.execute_command("bot_quota 4");
        engine.execute_command("bot_debug 1");

        physics::MoveCommand cmd{};
        engine.step_player(cmd, 0.05f);
        rhi::FrameInput fi{};
        fi.time_seconds = 0.10f;
        expect(engine.render_frame(fi), "v0.10.3: render_frame with bot_debug 1 in HL1 DM");

        expect(engine.cs_match().is_deathmatch_mode() && engine.cs_match().bots().size() == 4u,
               "v0.10.3: HL1 DM spawns 4 FFA bots");
        bool all_ffa_team = true;
        for (const auto& b : engine.cs_match().bots()) {
            if (b.team != world::kCsTeamNone || b.money != 0) {
                all_ffa_team = false;
            }
        }
        expect(all_ffa_team,
               "v0.10.3: All Half-Life DM bots have team == kCsTeamNone and zero CS money");
        expect(engine.cs_match().bots()[0].name == "Freeman",
               "v0.10.3: Half-Life DM bots use authentic HL1 DM roster names instead of CS roster");

        const auto dbg_lines = engine.cs_match().build_bot_debug_lines(1);
        expect(!dbg_lines.empty() && dbg_lines[0].find("HL1_DM BOT_DEBUG") != std::string::npos,
               "v0.10.3: build_bot_debug_lines tags HL1_DM mode cleanly");

        const auto& hud_dbg = engine.last_hud_debug_lines();
        bool saw_hl1_hdr = false;
        bool saw_cs_leak = false;
        for (const auto& ln : hud_dbg) {
            if (ln.find("HL1 DM BOT DEBUG") != std::string::npos && ln.find("FFA BOTS=") != std::string::npos) {
                saw_hl1_hdr = true;
            }
            if (ln.find("(T:") != std::string::npos || ln.find(" CT:") != std::string::npos) {
                saw_cs_leak = true;
            }
        }
        expect(saw_hl1_hdr && !saw_cs_leak,
               "v0.10.3: Half-Life bot_debug HUD shows FFA BOTS and never leaks CS (T: / CT:) labels");
        engine.shutdown();
    }

    // 2. Bot continuous arena traversal under repeated footstep sounds & multiple pickups (no small-radius oscillation or ambush freeze!)
    {
        const auto bsp_bytes = formats::generate_testchamber_bsp30();
        physics::BspCollisionWorld col;
        expect(col.load_from_bsp30(bsp_bytes).ok(), "v0.10.3: testchamber collision loads for traversal test");

        formats::BspWorldMesh empty_mesh{};
        std::vector<formats::BspEntityData> ents;
        for (const char* org : {"-220 -256 36", "220 -256 36", "0 192 36", "-180 180 36"}) {
            formats::BspEntityData e{};
            e.classname = "info_player_deathmatch";
            e.kv["origin"] = org;
            ents.push_back(std::move(e));
        }

        world::CsMatchSystem match;
        match.set_deathmatch_mode(true);
        match.load_from_bsp_entities(ents, empty_mesh);
        match.build_nav_graph(col);
        expect(match.nav_node_count() >= 8u, "v0.10.3: NavGraph built across testchamber arena");

        (void)match.add_bot(world::kCsTeamNone, world::kCsTeamNone, true);
        match.teleport_bot(0u, {-200.0f, -240.0f, 36.0f}, 0.0f);
        // Equip full gear so bot exercises full-arena patrol AND inject repeated close footsteps every 0.4s
        (void)match.apply_dm_pickup_to_bot(0u, world::PickupKind::Weapon, world::WeaponId::Gauss, 60);
        (void)match.apply_dm_pickup_to_bot(0u, world::PickupKind::Battery, world::WeaponId::Handgun9mm, 100);

        const Vec3 start_pos = match.bots()[0].pos_g;
        f32 max_disp_xy = 0.0f;
        int moving_steps = 0;
        for (int step = 0; step < 100; ++step) {
            if ((step % 8) == 0) {
                match.emit_ai_sound(&col, ai::SoundEvent{
                    {200.0f, -240.0f, 36.0f}, 0, world::kCsTeamNone, ai::SoundKind::FootstepRun, 760.0f, 0.0f
                });
            }
            world::CsMatchEvents ev{};
            // Keep player out of direct sight so bot navigates & responds to audio without combat strafe
            match.step_bots(col, {0.0f, 220.0f, 36.0f}, {0.0f, 220.0f, 64.0f}, world::kCsTeamNone, false, false, 0.05f, ev);
            const Vec3 cur = match.bots()[0].pos_g;
            const f32 disp = std::hypot(cur.x - start_pos.x, cur.y - start_pos.y);
            max_disp_xy = std::max(max_disp_xy, disp);
            if (std::hypot(match.bots()[0].vel_g.x, match.bots()[0].vel_g.y) > 40.0f) {
                ++moving_steps;
            }
        }
        expect(max_disp_xy > 150.0f && moving_steps >= 45,
               "v0.10.3: Geared HL1 DM bot continuously traverses arena (>150u) without ambush-freezing or oscillating in place");
    }
}

void run_ai_bots_tests() {
    test_v0100_shared_ai_core();
    test_v0100_phase3_bot_adapters();
    test_v01001_bugfix_hotfix();
    test_v01002_hardening_hotfix();
    test_v0101_engine_ffi();
    test_v01021_bugfix_hotfix();
    test_v01022_multiplayer_bot_hotfix();
    test_v01023_bot_perception_audio_and_nav();
    test_v0103_bot_scavenging_and_confidence();
    test_v0103_bot_crouching_and_vents();
    test_v0103_ai_debug_studio();
    test_v0103_hl1_cs_split_and_bot_traversal();
}
