#include "test_harness.hpp"

#include "gsr/formats/vgui_resources.hpp"
#include "gsr/runtime/engine.hpp"
#include "gsr/ui/hud_hl1_weapons.hpp"
#include "gsr/ui/hud_renderer.hpp"
#include "gsr/ui/vgui_options_menus.hpp"

#include <cstring>
#include <string>
#include <vector>

namespace {

#define CHECK(expr) expect((expr), #expr)

// Clean-room synthetic SPR v2 builder (additive / indexalpha / alphatest) for unit tests.
std::vector<gsr::u8> make_synthetic_spr2(gsr::u32 w, gsr::u32 h, gsr::u32 tex_format) {
    std::vector<gsr::u8> out;
    auto push_u8  = [&](gsr::u8 v) { out.push_back(v); };
    auto push_u16 = [&](gsr::u16 v) { out.push_back(static_cast<gsr::u8>(v & 0xFFu)); out.push_back(static_cast<gsr::u8>((v >> 8) & 0xFFu)); };
    auto push_u32 = [&](gsr::u32 v) {
        out.push_back(static_cast<gsr::u8>(v & 0xFFu));
        out.push_back(static_cast<gsr::u8>((v >> 8) & 0xFFu));
        out.push_back(static_cast<gsr::u8>((v >> 16) & 0xFFu));
        out.push_back(static_cast<gsr::u8>((v >> 24) & 0xFFu));
    };

    // Magic "IDSP", version 2
    push_u8('I'); push_u8('D'); push_u8('S'); push_u8('P');
    push_u32(2u);
    push_u32(2u); // type: VP_PARALLEL
    push_u32(tex_format); // 0=normal, 1=additive, 2=indexalpha, 3=alphatest
    push_u32(0u); // bounding radius (float bits)
    push_u32(w);  // maxwidth
    push_u32(h);  // maxheight
    push_u32(1u); // numframes
    push_u32(0u); // beamlength
    push_u32(0u); // synctype

    // 256-entry RGB palette (entry 0 = black/transparent, entry 200 = bright white/amber)
    push_u16(256u);
    for (gsr::u32 i = 0; i < 256u; ++i) {
        const gsr::u8 v = (i == 0u) ? 0u : static_cast<gsr::u8>(i);
        push_u8(v);
        push_u8(v);
        push_u8(v);
    }

    // Frame header: group=0, originX=0, originY=0, width=w, height=h
    push_u32(0u);
    push_u32(0u);
    push_u32(0u);
    push_u32(w);
    push_u32(h);

    // Pixel indices: bright border + center cross, 0 background
    for (gsr::u32 y = 0; y < h; ++y) {
        for (gsr::u32 x = 0; x < w; ++x) {
            const bool mark = (x == w / 2u || y == h / 2u);
            push_u8(mark ? 220u : 0u);
        }
    }
    return out;
}

std::size_t count_hud_sprite_verts(const gsr::ui::HudRenderer& hud) {
    std::size_t total = 0;
    for (const auto& b : hud.batches()) {
        if (b.texture == gsr::ui::HudTexSlot::HudSprites) {
            total += b.vertex_count;
        }
    }
    return total;
}

void test_issue79_video_tab_rhi_switcher() {
    gsr::runtime::Engine engine;
    engine.console().register_cvar(
        "r_backend", "auto", "Preferred graphics API on next launch (auto|dx12|vulkan|metal)", gsr::core::FCVAR_ARCHIVE);
    engine.open_options_dialog(1); // Tab 1: Video

    const auto& od = engine.options_dialog();
    CHECK(od.visible);
    CHECK(od.active_tab == 1);
    CHECK(!od.available_rhi_backends.empty());

    // Render dialog and verify Graphics API (RHI) row 0 renders cleanly at 1280x720.
    gsr::ui::HudRenderer hud;
    hud.begin_frame(1280.0f, 720.0f);
    gsr::ui::draw_options_dialog(hud, od);
    CHECK(!hud.vertices().empty());

    // Verify 8 rows fit cleanly without overlapping OK/APPLY/CANCEL footer at 1280x720.
    const auto hit_row0 = gsr::ui::hit_test_options_dialog(1280.0f, 720.0f, od, 640.0f, 196.0f);
    CHECK(hit_row0.kind == gsr::ui::OptionsHitKind::RowSelect && hit_row0.row_index == 0);

    // Cycle Graphics API row 0 and apply to r_backend CVar.
    const std::string initial_backend = engine.options_dialog().rhi_backend;
    engine.adjust_options_dialog_row(0, 1);
    if (engine.options_dialog().available_rhi_backends.size() > 1u) {
        CHECK(engine.options_dialog().rhi_backend != initial_backend);
    }
    const std::string chosen = engine.options_dialog().rhi_backend;
    engine.apply_options_dialog_to_cvars();
    CHECK(engine.console().get_string("r_backend", "") == chosen);

    // Also verify row 3 (FOV) shifted properly from old row 2 to new row 3.
    const int old_fov = engine.options_dialog().fov_deg;
    engine.adjust_options_dialog_row(3, 1);
    CHECK(engine.options_dialog().fov_deg == old_fov + 5);
}

void test_issue80_hl1_weapon_crosshairs() {
    // Authentic HL1 weapon_crowbar.txt has NO crosshair entry.
    constexpr std::string_view kCrowbarTxt =
        "4\n"
        "weapon   640 640hud1 0 0 170 45\n"
        "weapon_s 640 640hud1 0 45 170 45\n";
    // Authentic HL1 weapon_9mmar.txt defines crosshair in crosshairs.spr at {24, 0, 24, 24}.
    constexpr std::string_view kMp5Txt =
        "7\n"
        "weapon    640 640hud1 0 90 170 45\n"
        "weapon_s  640 640hud1 0 135 170 45\n"
        "ammo      640 640hud7 0 72 24 24\n"
        "ammo2     640 640hud7 48 72 24 24\n"
        "crosshair 640 crosshairs 24 0 24 24\n";

    auto crowbar_defs = gsr::ui::parse_weapon_hud_sprite_defs("weapon_crowbar", kCrowbarTxt);
    auto mp5_defs = gsr::ui::parse_weapon_hud_sprite_defs("weapon_9mmar", kMp5Txt);

    bool crowbar_has_xhair = false;
    for (const auto& d : crowbar_defs) {
        if (d.name == "weapon_crowbar_crosshair") crowbar_has_xhair = true;
    }
    CHECK(!crowbar_has_xhair);

    bool mp5_has_xhair = false;
    for (const auto& d : mp5_defs) {
        if (d.name == "weapon_9mmar_crosshair") {
            mp5_has_xhair = true;
            CHECK(d.sprite_file == "crosshairs");
            CHECK(d.x == 24);
            CHECK(d.y == 0);
            CHECK(d.width == 24);
            CHECK(d.height == 24);
        }
    }
    CHECK(mp5_has_xhair);

    // Check melee/throwable suppression helper.
    CHECK(gsr::ui::hl1_weapon_intentionally_no_crosshair("weapon_crowbar"));
    CHECK(gsr::ui::hl1_weapon_intentionally_no_crosshair("weapon_handgrenade"));
    CHECK(gsr::ui::hl1_weapon_intentionally_no_crosshair("weapon_satchel"));
    CHECK(gsr::ui::hl1_weapon_intentionally_no_crosshair("weapon_tripmine"));
    CHECK(gsr::ui::hl1_weapon_intentionally_no_crosshair("weapon_snark"));
    CHECK(gsr::ui::hl1_weapon_intentionally_no_crosshair(""));
    CHECK(!gsr::ui::hl1_weapon_intentionally_no_crosshair("weapon_9mmar"));
    CHECK(!gsr::ui::hl1_weapon_intentionally_no_crosshair("weapon_9mmhandgun"));

    // Build synthetic atlas containing crosshairs.spr & 640hud1.spr & 640hud7.spr.
    std::vector<gsr::formats::HudSpriteRect> all_defs;
    all_defs.insert(all_defs.end(), crowbar_defs.begin(), crowbar_defs.end());
    all_defs.insert(all_defs.end(), mp5_defs.begin(), mp5_defs.end());
    const auto hud_defs = gsr::formats::parse_hud_sprite_defs(
        "bucket1 640 640hud7 168 72 20 20\n"
        "bucket2 640 640hud7 188 72 20 20\n"
        "bucket3 640 640hud7 208 72 20 20\n"
        "bucket0 640 640hud7 228 72 20 20\n"
        "selection 640 640hud7 0 180 170 45\n"
    );
    all_defs.insert(all_defs.end(), hud_defs.begin(), hud_defs.end());

    const auto spr_crosshairs = make_synthetic_spr2(256u, 64u, 1u); // SPR_ADDITIVE
    const auto spr_hud1       = make_synthetic_spr2(256u, 256u, 1u);
    const auto spr_hud7       = make_synthetic_spr2(256u, 256u, 1u);

    auto atlas_res = gsr::formats::build_hud_sprite_atlas(all_defs, [&](std::string_view p) -> std::vector<gsr::u8> {
        if (p == "sprites/crosshairs.spr") return spr_crosshairs;
        if (p == "sprites/640hud1.spr")    return spr_hud1;
        if (p == "sprites/640hud7.spr")    return spr_hud7;
        return {};
    });
    CHECK(atlas_res.ok());

    gsr::ui::HudRenderer hud;
    hud.set_hud_sprite_entries(atlas_res.value().entries);

    // Crowbar draws ZERO crosshair vertices in HL1.
    gsr::ui::HudStatusState st_cb{};
    st_cb.is_cstrike = false;
    st_cb.has_suit = false;
    st_cb.show_crosshair = true;
    st_cb.weapon_name = "CROWBAR";
    st_cb.weapon_sprite_name = "weapon_crowbar";
    hud.begin_frame(1280.0f, 720.0f);
    hud.draw_goldsrc_hud(st_cb);
    CHECK(hud.vertices().empty());

    // MP5 draws textured HudSprites crosshair quad from crosshairs.spr.
    gsr::ui::HudStatusState st_mp5{};
    st_mp5.is_cstrike = false;
    st_mp5.has_suit = false;
    st_mp5.show_crosshair = true;
    st_mp5.weapon_name = "MP5 9MM AR";
    st_mp5.weapon_sprite_name = "weapon_9mmar";
    hud.begin_frame(1280.0f, 720.0f);
    hud.draw_goldsrc_hud(st_mp5);
    CHECK(count_hud_sprite_verts(hud) == 6u); // 1 textured quad = 6 verts
}

void test_issue81_hl1_weapon_bucket_ui() {
    const auto hud_defs = gsr::formats::parse_hud_sprite_defs(
        "bucket1 640 640hud7 168 72 20 20\n"
        "bucket2 640 640hud7 188 72 20 20\n"
        "bucket3 640 640hud7 208 72 20 20\n"
        "bucket4 640 640hud7 168 92 20 20\n"
        "bucket5 640 640hud7 188 92 20 20\n"
        "bucket0 640 640hud7 228 72 20 20\n"
        "selection 640 640hud7 0 180 170 45\n"
    );
    const auto mp5_defs = gsr::ui::parse_weapon_hud_sprite_defs(
        "weapon_9mmar",
        "weapon 640 640hud1 0 90 170 45\n"
        "weapon_s 640 640hud1 0 135 170 45\n"
    );
    std::vector<gsr::formats::HudSpriteRect> all_defs = hud_defs;
    all_defs.insert(all_defs.end(), mp5_defs.begin(), mp5_defs.end());

    const auto spr_hud1 = make_synthetic_spr2(256u, 256u, 1u);
    const auto spr_hud7 = make_synthetic_spr2(256u, 256u, 1u);
    auto atlas_res = gsr::formats::build_hud_sprite_atlas(all_defs, [&](std::string_view p) -> std::vector<gsr::u8> {
        if (p == "sprites/640hud1.spr") return spr_hud1;
        if (p == "sprites/640hud7.spr") return spr_hud7;
        return {};
    });
    CHECK(atlas_res.ok());

    gsr::ui::HudRenderer hud;
    hud.set_hud_sprite_entries(atlas_res.value().entries);

    gsr::ui::HudStatusState st{};
    st.is_cstrike = false;
    st.has_suit = true;
    st.show_crosshair = false;
    st.active_weapon_bucket = 2; // bucket 3 expanded
    st.weapon_buckets[0].push_back({"CROWBAR", "weapon_crowbar", 1.0f, false, -1.0f, false});
    st.weapon_buckets[2].push_back({"MP5 9MM AR", "weapon_9mmar", 0.75f, true, 0.50f, false});
    st.weapon_buckets[2].push_back({"SPAS-12", "weapon_shotgun", 0.0f, false, -1.0f, true});

    hud.begin_frame(1280.0f, 720.0f);
    hud.draw_goldsrc_hud(st);
    // Must emit HudSprites quads for bucket1..5 headers, bucket0 pip, selection frame, and weapon_s sprite.
    CHECK(count_hud_sprite_verts(hud) >= 8u * 6u);
}

void test_issue62_pre_hev_suit_hud_gate() {
    gsr::ui::HudRenderer hud;

    // Pre-HEV suit in HL1: Health, Suit, and empty-handed ammo readout must be completely suppressed.
    gsr::ui::HudStatusState st_no_suit{};
    st_no_suit.is_cstrike = false;
    st_no_suit.has_suit = false;
    st_no_suit.show_crosshair = false;
    st_no_suit.weapon_name.clear();
    hud.begin_frame(1280.0f, 720.0f);
    hud.draw_goldsrc_hud(st_no_suit);
    CHECK(hud.vertices().empty());

    // Once HEV suit is equipped, Health & Suit HUD render.
    gsr::ui::HudStatusState st_suit = st_no_suit;
    st_suit.has_suit = true;
    hud.begin_frame(1280.0f, 720.0f);
    hud.draw_goldsrc_hud(st_suit);
    CHECK(!hud.vertices().empty());
}


void test_v0111_authentic_hud_and_modern_settings() {
    // 1. Canonical 640x480 clean quantized HUD scale (avoids fractional scanline moire)
    CHECK(std::abs(gsr::ui::compute_goldsrc_hud_scale(640.0f, 480.0f) - 1.0f) < 1e-4f);
    CHECK(std::abs(gsr::ui::compute_goldsrc_hud_scale(1280.0f, 720.0f) - 1.5f) < 1e-4f);
    CHECK(std::abs(gsr::ui::compute_goldsrc_hud_scale(1920.0f, 1080.0f) - 2.0f) < 1e-4f);
    CHECK(std::abs(gsr::ui::compute_goldsrc_hud_scale(2560.0f, 1440.0f) - 3.0f) < 1e-4f);
    CHECK(std::abs(gsr::ui::compute_goldsrc_hud_scale(3840.0f, 2160.0f) - 4.0f) < 1e-4f);
    CHECK(std::abs(gsr::ui::compute_goldsrc_hud_scale(1280.0f, 720.0f, 2.25f) - 2.25f) < 1e-4f);

    // 2. Hardware 2D scissor clip stack propagates to HudBatch
    {
        gsr::ui::HudRenderer hud;
        hud.begin_frame(1280.0f, 720.0f);
        hud.draw_rect(10.0f, 10.0f, 50.0f, 50.0f, 1.0f, 1.0f, 1.0f, 1.0f);
        hud.push_clip_rect(100.0f, 120.0f, 400.0f, 250.0f);
        hud.draw_rect(110.0f, 130.0f, 80.0f, 30.0f, 1.0f, 0.5f, 0.1f, 1.0f);
        hud.push_clip_rect(200.0f, 200.0f, 500.0f, 300.0f);
        hud.draw_rect(210.0f, 210.0f, 40.0f, 20.0f, 0.2f, 1.0f, 0.3f, 1.0f);
        hud.pop_clip_rect();
        hud.pop_clip_rect();

        const auto& batches = hud.batches();
        CHECK(batches.size() == 3u);
        CHECK(!batches[0].has_clip);
        CHECK(batches[1].has_clip && batches[1].clip_x == 100u && batches[1].clip_y == 120u &&
              batches[1].clip_w == 400u && batches[1].clip_h == 250u);
        CHECK(batches[2].has_clip && batches[2].clip_x == 200u && batches[2].clip_y == 200u &&
              batches[2].clip_w == 300u && batches[2].clip_h == 170u);
    }

    // 3. Exact 1:1 HL1/CS top-left (10*hs, 10*hs) weapon bucket anchor, two-part green/amber ammo bar,
    //    transient show_weapon_buckets gate, flashlight HUD, and right-edge pickup history
    {
        const auto hud_defs = gsr::formats::parse_hud_sprite_defs(
            "bucket1 640 640hud7 0 0 20 20\n"
            "bucket2 640 640hud7 20 0 20 20\n"
            "bucket3 640 640hud7 40 0 20 20\n"
            "bucket4 640 640hud7 60 0 20 20\n"
            "bucket5 640 640hud7 80 0 20 20\n"
            "bucket0 640 640hud7 100 0 20 20\n"
            "selection 640 640hud7 0 30 170 45\n"
            "flash_empty 640 640hud7 0 80 32 16\n"
            "flash_full 640 640hud7 32 80 32 16\n"
            "flash_beam 640 640hud7 64 80 16 16\n"
            "suit_empty 640 640hud7 90 80 24 24\n"
            "suit_full 640 640hud7 114 80 24 24\n"
            "cross 640 640hud7 138 80 24 24\n"
        );
        const auto ak_defs = gsr::ui::parse_weapon_hud_sprite_defs(
            "weapon_ak47",
            "weapon 640 640hud1 0 0 170 45\n"
            "weapon_s 640 640hud1 0 45 170 45\n"
            "ammo 640 640hud7 164 80 24 24\n"
        );
        std::vector<gsr::formats::HudSpriteRect> all_defs = hud_defs;
        all_defs.insert(all_defs.end(), ak_defs.begin(), ak_defs.end());

        const auto spr1 = make_synthetic_spr2(256u, 256u, 1u);
        const auto spr7 = make_synthetic_spr2(256u, 256u, 1u);
        auto atlas_res = gsr::formats::build_hud_sprite_atlas(all_defs, [&](std::string_view p) -> std::vector<gsr::u8> {
            if (p == "sprites/640hud1.spr") return spr1;
            if (p == "sprites/640hud7.spr") return spr7;
            return {};
        });
        CHECK(atlas_res.ok());

        gsr::ui::HudRenderer hud;
        hud.set_hud_sprite_entries(atlas_res.value().entries);

        gsr::ui::HudStatusState st{};
        st.is_cstrike = true;
        st.has_suit = true;
        st.suit = 50;
        st.show_crosshair = false;
        st.show_flashlight = true;
        st.flashlight_on = true;
        st.flashlight_battery = 75;
        st.active_weapon_bucket = 0;
        st.weapon_sprite_name = "weapon_ak47";
        st.weapon_buckets[0].push_back({"AK-47", "weapon_ak47", 0.50f, true, -1.0f, false});
        st.pickup_history.push_back({"weapon_ak47_ammo", 30, 1.0f});

        hud.begin_frame(640.0f, 480.0f);
        hud.draw_goldsrc_hud(st);
        bool found_top_left_bucket1 = false;
        bool found_green_ammo_bar = false;
        for (const auto& v : hud.vertices()) {
            if (std::abs(v.pos[0] - 10.0f) < 0.01f && std::abs(v.pos[1] - 10.0f) < 0.01f) {
                found_top_left_bucket1 = true;
            }
            if (v.color[1] > 0.95f && v.color[0] < 0.15f && v.pos[1] >= 30.0f && v.pos[1] <= 45.0f) {
                found_green_ammo_bar = true;
            }
        }
        CHECK(found_top_left_bucket1);
        CHECK(found_green_ammo_bar);

        const std::size_t verts_with_buckets = hud.vertices().size();
        st.show_weapon_buckets = false;
        hud.begin_frame(640.0f, 480.0f);
        hud.draw_goldsrc_hud(st);
        CHECK(hud.vertices().size() < verts_with_buckets);
    }

    // 4. Fixed Settings UI: Tab 2 (Mouse) 7th row (HL1 Shift Key Mode) hit-tests, dropdowns open,
    //    sliders drag smoothly, and Tab 5 (Controls) captures custom keybinds + resets defaults!
    {
        gsr::runtime::Engine engine;
        gsr::runtime::EngineConfig cfg{};
        cfg.graphics_backend = gsr::rhi::BackendType::Null;
        cfg.enable_gpu_validation = false;
        cfg.enable_audio = false;
        CHECK(engine.initialize(cfg).ok());
        engine.hud().begin_frame(1280.0f, 720.0f);
        engine.open_options_dialog(2); // Tab 2: Mouse & Crosshair
        CHECK(gsr::ui::options_tab_row_count(engine.options_dialog(), 2) == 7);

        bool hit_row6_dd = false;
        gsr::f32 dd_x = 880.0f, dd_y = 0.0f;
        for (gsr::f32 my = 360.0f; my <= 490.0f; my += 4.0f) {
            const auto h = gsr::ui::hit_test_options_dialog(1280.0f, 720.0f, engine.options_dialog(), dd_x, my);
            if (h.kind == gsr::ui::OptionsHitKind::RowDropdown && h.row_index == 6) {
                hit_row6_dd = true;
                dd_y = my;
                break;
            }
        }
        CHECK(hit_row6_dd);

        bool started = false;
        std::string clip;
        CHECK(engine.handle_vgui_dialog_click(dd_x, dd_y, started, clip));
        CHECK(engine.options_dialog().open_dropdown_row == 6);

        engine.select_options_dialog_dropdown_item(6, 2);
        engine.apply_options_dialog_to_cvars();
        CHECK(engine.console().get_int("cl_hl1_shift_mode", 0) == 2);

        engine.set_options_dialog_slider(0, 0.50f);
        CHECK(engine.options_dialog().sensitivity > 9.5f && engine.options_dialog().sensitivity < 10.6f);

        engine.open_options_dialog(5);
        CHECK(engine.options_dialog().keybinds.size() >= 15u);
        CHECK(engine.handle_vgui_dialog_wheel(-1));
        CHECK(engine.options_dialog().scroll_offset > 0);

        engine.options_dialog().capturing_bind_row = 0;
        CHECK(engine.handle_vgui_dialog_bind_capture("i"));
        CHECK(engine.get_key_binding("i") == "+forward");
        CHECK(engine.options_dialog().keybinds[0].bound_key == "I");

        engine.reset_default_key_binds();
        engine.sync_options_keybinds();
        CHECK(engine.options_dialog().keybinds[0].bound_key == "W");
    }
}

} // namespace

void run_v01101_hud_vgui_tests() {
    test_issue79_video_tab_rhi_switcher();
    test_issue80_hl1_weapon_crosshairs();
    test_issue81_hl1_weapon_bucket_ui();
    test_issue62_pre_hev_suit_hud_gate();
    test_v0111_authentic_hud_and_modern_settings();
}
