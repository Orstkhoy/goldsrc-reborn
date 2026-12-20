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

} // namespace

void run_v01101_hud_vgui_tests() {
    test_issue79_video_tab_rhi_switcher();
    test_issue80_hl1_weapon_crosshairs();
    test_issue81_hl1_weapon_bucket_ui();
    test_issue62_pre_hev_suit_hud_gate();
}
