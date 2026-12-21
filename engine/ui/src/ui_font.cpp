#include "gsr/ui/ui_font.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

namespace gsr::ui {

namespace {

constexpr u32 kAtlasCols = 16u;
constexpr u32 kAtlasRows = 8u;
constexpr u32 kCellPx    = 64u;
constexpr f32 kEmSize    = 16.0f;
constexpr f32 kPxPerEm   = static_cast<f32>(kCellPx) / kEmSize; // 4.0x

struct StrokePrim {
    bool is_quad = false;
    f32 x0 = 0.0f, y0 = 0.0f;
    f32 cx = 0.0f, cy = 0.0f;
    f32 x1 = 0.0f, y1 = 0.0f;
    f32 radius_scale = 1.0f;
};

struct GlyphBuilder {
    f32 adv = 9.0f;
    std::vector<StrokePrim> prims;

    void line(f32 x0, f32 y0, f32 x1, f32 y1, f32 r_scale = 1.0f) {
        prims.push_back({false, x0, y0, 0.0f, 0.0f, x1, y1, r_scale});
    }

    void quad(f32 x0, f32 y0, f32 cx, f32 cy, f32 x1, f32 y1, f32 r_scale = 1.0f) {
        prims.push_back({true, x0, y0, cx, cy, x1, y1, r_scale});
    }

    void dot(f32 x, f32 y, f32 r_scale = 1.25f) {
        prims.push_back({false, x, y, 0.0f, 0.0f, x, y, r_scale});
    }

    // Smooth 4-quadrant oval from (cx - rx, cy - ry) to (cx + rx, cy + ry)
    void oval(f32 cx, f32 cy, f32 rx, f32 ry) {
        constexpr f32 k = 1.0f;
        quad(cx,      cy - ry, cx + rx * k, cy - ry,     cx + rx, cy     );
        quad(cx + rx, cy,      cx + rx,     cy + ry * k, cx,      cy + ry);
        quad(cx,      cy + ry, cx - rx * k, cy + ry,     cx - rx, cy     );
        quad(cx - rx, cy,      cx - rx,     cy - ry * k, cx,      cy - ry);
    }
};

[[nodiscard]] f32 dist_to_segment(f32 px, f32 py, f32 ax, f32 ay, f32 bx, f32 by) noexcept {
    const f32 dx = bx - ax;
    const f32 dy = by - ay;
    const f32 len2 = dx * dx + dy * dy;
    f32 t = 0.0f;
    if (len2 > 1e-6f) {
        t = std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0f, 1.0f);
    }
    const f32 qx = ax + t * dx - px;
    const f32 qy = ay + t * dy - py;
    return std::sqrt(qx * qx + qy * qy);
}

[[nodiscard]] f32 dist_to_prim(f32 px, f32 py, const StrokePrim& p) noexcept {
    if (!p.is_quad) {
        return dist_to_segment(px, py, p.x0, p.y0, p.x1, p.y1);
    }
    constexpr int kSteps = 10;
    f32 best = 1e9f;
    f32 prev_x = p.x0;
    f32 prev_y = p.y0;
    for (int i = 1; i <= kSteps; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(kSteps);
        const f32 omt = 1.0f - t;
        const f32 nx = omt * omt * p.x0 + 2.0f * omt * t * p.cx + t * t * p.x1;
        const f32 ny = omt * omt * p.y0 + 2.0f * omt * t * p.cy + t * t * p.y1;
        best = std::min(best, dist_to_segment(px, py, prev_x, prev_y, nx, ny));
        prev_x = nx;
        prev_y = ny;
    }
    return best;
}

GlyphBuilder define_glyph(char ch) {
    // Canonical vertical lines in 16-unit em space:
    constexpr f32 kCap  = 3.0f;   // Cap top
    constexpr f32 kMid  = 7.75f;  // Cap waist
    constexpr f32 kXh   = 5.8f;   // Lowercase x-height top
    constexpr f32 kXMid = 9.15f;  // Lowercase middle
    constexpr f32 kBase = 12.5f;  // Baseline
    constexpr f32 kDesc = 15.1f;  // Descender bottom

    GlyphBuilder g{};

    switch (ch) {
        case ' ': g.adv = 4.8f; break;

        // ---------------- Tabular Digits (9.2f advance) ----------------
        case '0':
            g.adv = 9.2f;
            g.oval(4.6f, 7.75f, 2.85f, 4.75f);
            g.line(2.7f, 10.6f, 6.5f, 4.9f, 0.78f);
            break;
        case '1':
            g.adv = 9.2f;
            g.line(3.1f, 4.6f, 4.9f, kCap);
            g.line(4.9f, kCap, 4.9f, kBase);
            g.line(2.8f, kBase, 7.0f, kBase);
            break;
        case '2':
            g.adv = 9.2f;
            g.quad(2.0f, 5.2f, 2.1f, kCap, 4.7f, kCap);
            g.quad(4.7f, kCap, 7.4f, kCap, 7.4f, 5.4f);
            g.quad(7.4f, 5.4f, 7.4f, 7.4f, 2.0f, kBase);
            g.line(2.0f, kBase, 7.5f, kBase);
            break;
        case '3':
            g.adv = 9.2f;
            g.quad(2.1f, 4.5f, 2.5f, kCap, 4.7f, kCap);
            g.quad(4.7f, kCap, 7.2f, kCap, 7.2f, 5.3f);
            g.quad(7.2f, 5.3f, 7.2f, 7.5f, 4.2f, 7.5f);
            g.quad(4.2f, 7.5f, 7.4f, 7.5f, 7.4f, 10.1f);
            g.quad(7.4f, 10.1f, 7.4f, kBase, 4.6f, kBase);
            g.quad(4.6f, kBase, 2.2f, kBase, 1.9f, 10.8f);
            break;
        case '4':
            g.adv = 9.2f;
            g.line(6.0f, kCap, 1.7f, 9.6f);
            g.line(1.7f, 9.6f, 7.7f, 9.6f);
            g.line(6.0f, kCap, 6.0f, kBase);
            break;
        case '5':
            g.adv = 9.2f;
            g.line(7.1f, kCap, 2.4f, kCap);
            g.line(2.4f, kCap, 2.1f, 7.4f);
            g.quad(2.1f, 7.4f, 3.2f, 6.6f, 4.8f, 6.6f);
            g.quad(4.8f, 6.6f, 7.4f, 6.6f, 7.4f, 9.6f);
            g.quad(7.4f, 9.6f, 7.4f, kBase, 4.5f, kBase);
            g.quad(4.5f, kBase, 2.2f, kBase, 1.9f, 10.8f);
            break;
        case '6':
            g.adv = 9.2f;
            g.quad(6.8f, 4.2f, 6.0f, kCap, 4.7f, kCap);
            g.quad(4.7f, kCap, 1.9f, kCap, 1.9f, 8.2f);
            g.oval(4.65f, 9.65f, 2.75f, 2.85f);
            break;
        case '7':
            g.adv = 9.2f;
            g.line(1.9f, kCap, 7.4f, kCap);
            g.line(7.4f, kCap, 3.6f, kBase);
            break;
        case '8':
            g.adv = 9.2f;
            g.oval(4.6f, 5.25f, 2.45f, 2.25f);
            g.oval(4.6f, 9.95f, 2.75f, 2.55f);
            break;
        case '9':
            g.adv = 9.2f;
            g.oval(4.55f, 5.85f, 2.75f, 2.85f);
            g.quad(7.3f, 5.85f, 7.3f, kBase, 4.4f, kBase);
            g.quad(4.4f, kBase, 2.7f, kBase, 2.2f, 11.2f);
            break;

        // ---------------- Uppercase Letters ----------------
        case 'A':
            g.adv = 10.6f;
            g.line(1.5f, kBase, 5.3f, kCap);
            g.line(5.3f, kCap, 9.1f, kBase);
            g.line(2.8f, 9.6f, 7.8f, 9.6f);
            break;
        case 'B':
            g.adv = 10.2f;
            g.line(2.0f, kCap, 2.0f, kBase);
            g.line(2.0f, kCap, 5.8f, kCap);
            g.quad(5.8f, kCap, 8.3f, kCap, 8.3f, 5.3f);
            g.quad(8.3f, 5.3f, 8.3f, 7.55f, 5.8f, 7.55f);
            g.line(2.0f, 7.55f, 6.0f, 7.55f);
            g.quad(6.0f, 7.55f, 8.6f, 7.55f, 8.6f, 10.0f);
            g.quad(8.6f, 10.0f, 8.6f, kBase, 5.8f, kBase);
            g.line(2.0f, kBase, 5.8f, kBase);
            break;
        case 'C':
            g.adv = 10.2f;
            g.quad(8.5f, 5.2f, 7.8f, kCap, 5.4f, kCap);
            g.quad(5.4f, kCap, 1.8f, kCap, 1.8f, kMid);
            g.quad(1.8f, kMid, 1.8f, kBase, 5.4f, kBase);
            g.quad(5.4f, kBase, 7.8f, kBase, 8.5f, 10.3f);
            break;
        case 'D':
            g.adv = 10.6f;
            g.line(2.0f, kCap, 2.0f, kBase);
            g.line(2.0f, kCap, 5.3f, kCap);
            g.quad(5.3f, kCap, 8.8f, kCap, 8.8f, kMid);
            g.quad(8.8f, kMid, 8.8f, kBase, 5.3f, kBase);
            g.line(2.0f, kBase, 5.3f, kBase);
            break;
        case 'E':
            g.adv = 9.4f;
            g.line(2.0f, kCap, 2.0f, kBase);
            g.line(2.0f, kCap, 7.8f, kCap);
            g.line(2.0f, kMid, 7.0f, kMid);
            g.line(2.0f, kBase, 7.9f, kBase);
            break;
        case 'F':
            g.adv = 9.0f;
            g.line(2.0f, kCap, 2.0f, kBase);
            g.line(2.0f, kCap, 7.7f, kCap);
            g.line(2.0f, kMid, 6.8f, kMid);
            break;
        case 'G':
            g.adv = 10.8f;
            g.quad(8.8f, 5.1f, 8.1f, kCap, 5.5f, kCap);
            g.quad(5.5f, kCap, 1.8f, kCap, 1.8f, kMid);
            g.quad(1.8f, kMid, 1.8f, kBase, 5.5f, kBase);
            g.quad(5.5f, kBase, 8.8f, kBase, 8.8f, 9.8f);
            g.line(8.8f, 9.8f, 8.8f, 8.0f);
            g.line(5.6f, 8.0f, 8.8f, 8.0f);
            break;
        case 'H':
            g.adv = 10.6f;
            g.line(2.0f, kCap, 2.0f, kBase);
            g.line(8.6f, kCap, 8.6f, kBase);
            g.line(2.0f, kMid, 8.6f, kMid);
            break;
        case 'I':
            g.adv = 5.2f;
            g.line(2.6f, kCap, 2.6f, kBase);
            break;
        case 'J':
            g.adv = 8.4f;
            g.line(6.4f, kCap, 6.4f, 9.8f);
            g.quad(6.4f, 9.8f, 6.4f, kBase, 3.9f, kBase);
            g.quad(3.9f, kBase, 1.7f, kBase, 1.7f, 10.3f);
            break;
        case 'K':
            g.adv = 10.2f;
            g.line(2.0f, kCap, 2.0f, kBase);
            g.line(8.4f, kCap, 2.2f, 8.4f);
            g.line(3.8f, 7.0f, 8.6f, kBase);
            break;
        case 'L':
            g.adv = 8.8f;
            g.line(2.0f, kCap, 2.0f, kBase);
            g.line(2.0f, kBase, 7.6f, kBase);
            break;
        case 'M':
            g.adv = 13.0f;
            g.line(1.9f, kBase, 1.9f, kCap);
            g.line(1.9f, kCap, 6.5f, 10.5f);
            g.line(6.5f, 10.5f, 11.1f, kCap);
            g.line(11.1f, kCap, 11.1f, kBase);
            break;
        case 'N':
            g.adv = 10.8f;
            g.line(2.0f, kBase, 2.0f, kCap);
            g.line(2.0f, kCap, 8.8f, kBase);
            g.line(8.8f, kBase, 8.8f, kCap);
            break;
        case 'O':
            g.adv = 11.0f;
            g.oval(5.5f, kMid, 3.7f, 4.75f);
            break;
        case 'P':
            g.adv = 9.8f;
            g.line(2.0f, kCap, 2.0f, kBase);
            g.line(2.0f, kCap, 5.6f, kCap);
            g.quad(5.6f, kCap, 8.3f, kCap, 8.3f, 5.6f);
            g.quad(8.3f, 5.6f, 8.3f, 8.2f, 5.6f, 8.2f);
            g.line(2.0f, 8.2f, 5.6f, 8.2f);
            break;
        case 'Q':
            g.adv = 11.2f;
            g.oval(5.5f, kMid, 3.7f, 4.75f);
            g.line(6.5f, 10.2f, 9.5f, 13.2f);
            break;
        case 'R':
            g.adv = 10.2f;
            g.line(2.0f, kCap, 2.0f, kBase);
            g.line(2.0f, kCap, 5.6f, kCap);
            g.quad(5.6f, kCap, 8.3f, kCap, 8.3f, 5.5f);
            g.quad(8.3f, 5.5f, 8.3f, 8.0f, 5.6f, 8.0f);
            g.line(2.0f, 8.0f, 5.6f, 8.0f);
            g.line(5.4f, 8.0f, 8.6f, kBase);
            break;
        case 'S':
            g.adv = 9.8f;
            g.quad(8.0f, 4.8f, 7.6f, kCap, 5.0f, kCap);
            g.quad(5.0f, kCap, 2.0f, kCap, 2.0f, 5.2f);
            g.quad(2.0f, 5.2f, 2.0f, 7.1f, 5.0f, 7.65f);
            g.quad(5.0f, 7.65f, 8.2f, 8.2f, 8.2f, 10.2f);
            g.quad(8.2f, 10.2f, 8.2f, kBase, 4.9f, kBase);
            g.quad(4.9f, kBase, 2.1f, kBase, 1.8f, 10.5f);
            break;
        case 'T':
            g.adv = 9.6f;
            g.line(1.3f, kCap, 8.3f, kCap);
            g.line(4.8f, kCap, 4.8f, kBase);
            break;
        case 'U':
            g.adv = 10.6f;
            g.line(2.0f, kCap, 2.0f, 9.2f);
            g.quad(2.0f, 9.2f, 2.0f, kBase, 5.3f, kBase);
            g.quad(5.3f, kBase, 8.6f, kBase, 8.6f, 9.2f);
            g.line(8.6f, 9.2f, 8.6f, kCap);
            break;
        case 'V':
            g.adv = 10.4f;
            g.line(1.5f, kCap, 5.2f, kBase);
            g.line(5.2f, kBase, 8.9f, kCap);
            break;
        case 'W':
            g.adv = 13.6f;
            g.line(1.5f, kCap, 3.9f, kBase);
            g.line(3.9f, kBase, 6.8f, 4.8f);
            g.line(6.8f, 4.8f, 9.7f, kBase);
            g.line(9.7f, kBase, 12.1f, kCap);
            break;
        case 'X':
            g.adv = 10.2f;
            g.line(1.7f, kCap, 8.5f, kBase);
            g.line(8.5f, kCap, 1.7f, kBase);
            break;
        case 'Y':
            g.adv = 10.0f;
            g.line(1.5f, kCap, 5.0f, 8.0f);
            g.line(8.5f, kCap, 5.0f, 8.0f);
            g.line(5.0f, 8.0f, 5.0f, kBase);
            break;
        case 'Z':
            g.adv = 9.8f;
            g.line(1.7f, kCap, 8.1f, kCap);
            g.line(8.1f, kCap, 1.7f, kBase);
            g.line(1.7f, kBase, 8.1f, kBase);
            break;

        // ---------------- True Proportional Lowercase Letters ----------------
        case 'a':
            g.adv = 9.0f;
            g.quad(2.2f, 6.8f, 2.8f, kXh, 4.7f, kXh);
            g.quad(4.7f, kXh, 6.9f, kXh, 6.9f, 7.9f);
            g.line(6.9f, 7.9f, 6.9f, kBase);
            g.quad(6.9f, 9.0f, 1.9f, 8.9f, 1.9f, 10.8f);
            g.quad(1.9f, 10.8f, 1.9f, kBase, 4.4f, kBase);
            g.quad(4.4f, kBase, 6.3f, kBase, 6.9f, 11.3f);
            break;
        case 'b':
            g.adv = 9.0f;
            g.line(1.9f, kCap, 1.9f, kBase);
            g.oval(4.65f, kXMid, 2.65f, 3.35f);
            break;
        case 'c':
            g.adv = 8.2f;
            g.quad(6.8f, 7.3f, 6.2f, kXh, 4.4f, kXh);
            g.quad(4.4f, kXh, 1.7f, kXh, 1.7f, kXMid);
            g.quad(1.7f, kXMid, 1.7f, kBase, 4.4f, kBase);
            g.quad(4.4f, kBase, 6.2f, kBase, 6.8f, 11.0f);
            break;
        case 'd':
            g.adv = 9.0f;
            g.oval(4.35f, kXMid, 2.65f, 3.35f);
            g.line(7.1f, kCap, 7.1f, kBase);
            break;
        case 'e':
            g.adv = 8.8f;
            g.line(1.8f, 9.0f, 7.1f, 9.0f);
            g.quad(7.1f, 9.0f, 7.1f, kXh, 4.45f, kXh);
            g.quad(4.45f, kXh, 1.75f, kXh, 1.75f, kXMid);
            g.quad(1.75f, kXMid, 1.75f, kBase, 4.55f, kBase);
            g.quad(4.55f, kBase, 6.4f, kBase, 6.95f, 11.2f);
            break;
        case 'f':
            g.adv = 6.2f;
            g.quad(5.4f, 3.2f, 3.1f, 2.7f, 3.1f, 5.2f);
            g.line(3.1f, 5.2f, 3.1f, kBase);
            g.line(1.4f, kXh, 5.1f, kXh);
            break;
        case 'g':
            g.adv = 9.0f;
            g.oval(4.35f, 9.0f, 2.55f, 3.2f);
            g.line(7.0f, kXh, 7.0f, 12.6f);
            g.quad(7.0f, 12.6f, 7.0f, kDesc, 4.3f, kDesc);
            g.quad(4.3f, kDesc, 2.3f, kDesc, 2.0f, 13.9f);
            break;
        case 'h':
            g.adv = 8.8f;
            g.line(1.9f, kCap, 1.9f, kBase);
            g.quad(1.9f, 7.6f, 2.7f, kXh, 4.7f, kXh);
            g.quad(4.7f, kXh, 6.9f, kXh, 6.9f, 8.2f);
            g.line(6.9f, 8.2f, 6.9f, kBase);
            break;
        case 'i':
            g.adv = 4.6f;
            g.dot(2.3f, 3.5f, 1.25f);
            g.line(2.3f, kXh, 2.3f, kBase);
            break;
        case 'j':
            g.adv = 5.0f;
            g.dot(3.1f, 3.5f, 1.25f);
            g.line(3.1f, kXh, 3.1f, 13.2f);
            g.quad(3.1f, 13.2f, 3.1f, kDesc, 1.2f, kDesc);
            break;
        case 'k':
            g.adv = 8.4f;
            g.line(1.9f, kCap, 1.9f, kBase);
            g.line(6.7f, kXh, 2.1f, 9.6f);
            g.line(3.4f, 8.6f, 7.0f, kBase);
            break;
        case 'l':
            g.adv = 4.6f;
            g.line(2.3f, kCap, 2.3f, kBase);
            break;
        case 'm':
            g.adv = 12.6f;
            g.line(1.8f, kXh, 1.8f, kBase);
            g.quad(1.8f, 7.5f, 2.4f, kXh, 4.1f, kXh);
            g.quad(4.1f, kXh, 6.3f, kXh, 6.3f, 8.1f);
            g.line(6.3f, 8.1f, 6.3f, kBase);
            g.quad(6.3f, 7.5f, 6.9f, kXh, 8.6f, kXh);
            g.quad(8.6f, kXh, 10.8f, kXh, 10.8f, 8.1f);
            g.line(10.8f, 8.1f, 10.8f, kBase);
            break;
        case 'n':
            g.adv = 8.8f;
            g.line(1.9f, kXh, 1.9f, kBase);
            g.quad(1.9f, 7.6f, 2.7f, kXh, 4.7f, kXh);
            g.quad(4.7f, kXh, 6.9f, kXh, 6.9f, 8.2f);
            g.line(6.9f, 8.2f, 6.9f, kBase);
            break;
        case 'o':
            g.adv = 9.0f;
            g.oval(4.5f, kXMid, 2.75f, 3.35f);
            break;
        case 'p':
            g.adv = 9.0f;
            g.line(1.9f, kXh, 1.9f, kDesc);
            g.oval(4.65f, kXMid, 2.65f, 3.35f);
            break;
        case 'q':
            g.adv = 9.0f;
            g.oval(4.35f, kXMid, 2.65f, 3.35f);
            g.line(7.1f, kXh, 7.1f, kDesc);
            break;
        case 'r':
            g.adv = 6.2f;
            g.line(1.9f, kXh, 1.9f, kBase);
            g.quad(1.9f, 7.8f, 2.7f, kXh, 5.1f, kXh);
            break;
        case 's':
            g.adv = 8.0f;
            g.quad(6.3f, 7.0f, 5.9f, kXh, 4.1f, kXh);
            g.quad(4.1f, kXh, 1.8f, kXh, 1.8f, 7.4f);
            g.quad(1.8f, 7.4f, 1.8f, 8.7f, 4.1f, 9.1f);
            g.quad(4.1f, 9.1f, 6.4f, 9.5f, 6.4f, 10.9f);
            g.quad(6.4f, 10.9f, 6.4f, kBase, 3.9f, kBase);
            g.quad(3.9f, kBase, 2.0f, kBase, 1.6f, 11.2f);
            break;
        case 't':
            g.adv = 6.2f;
            g.line(3.0f, 3.8f, 3.0f, 10.8f);
            g.quad(3.0f, 10.8f, 3.0f, kBase, 5.0f, kBase);
            g.line(1.3f, kXh, 4.9f, kXh);
            break;
        case 'u':
            g.adv = 8.8f;
            g.line(1.9f, kXh, 1.9f, 10.1f);
            g.quad(1.9f, 10.1f, 1.9f, kBase, 4.2f, kBase);
            g.quad(4.2f, kBase, 6.2f, kBase, 6.9f, 10.8f);
            g.line(6.9f, kXh, 6.9f, kBase);
            break;
        case 'v':
            g.adv = 8.4f;
            g.line(1.5f, kXh, 4.2f, kBase);
            g.line(4.2f, kBase, 6.9f, kXh);
            break;
        case 'w':
            g.adv = 11.8f;
            g.line(1.4f, kXh, 3.5f, kBase);
            g.line(3.5f, kBase, 5.9f, 7.2f);
            g.line(5.9f, 7.2f, 8.3f, kBase);
            g.line(8.3f, kBase, 10.4f, kXh);
            break;
        case 'x':
            g.adv = 8.4f;
            g.line(1.7f, kXh, 6.7f, kBase);
            g.line(6.7f, kXh, 1.7f, kBase);
            break;
        case 'y':
            g.adv = 8.6f;
            g.line(1.5f, kXh, 4.3f, kBase);
            g.line(7.1f, kXh, 3.2f, kDesc);
            g.quad(3.2f, kDesc, 2.5f, 15.3f, 1.7f, 15.2f);
            break;
        case 'z':
            g.adv = 8.0f;
            g.line(1.6f, kXh, 6.4f, kXh);
            g.line(6.4f, kXh, 1.6f, kBase);
            g.line(1.6f, kBase, 6.4f, kBase);
            break;

        // ---------------- Punctuation & Symbols ----------------
        case '.': g.adv = 4.6f; g.dot(2.3f, 12.1f, 1.30f); break;
        case ',': g.adv = 4.6f; g.line(2.5f, 11.7f, 1.8f, 14.0f, 1.05f); break;
        case ':': g.adv = 4.8f; g.dot(2.4f, 6.8f, 1.25f); g.dot(2.4f, 12.0f, 1.25f); break;
        case ';': g.adv = 4.8f; g.dot(2.4f, 6.8f, 1.25f); g.line(2.5f, 11.7f, 1.8f, 14.0f, 1.05f); break;
        case '!': g.adv = 5.0f; g.line(2.5f, kCap, 2.5f, 9.6f); g.dot(2.5f, 12.1f, 1.30f); break;
        case '?':
            g.adv = 8.6f;
            g.quad(2.0f, 5.0f, 2.2f, kCap, 4.5f, kCap);
            g.quad(4.5f, kCap, 6.9f, kCap, 6.9f, 5.2f);
            g.quad(6.9f, 5.2f, 6.9f, 7.2f, 4.3f, 8.2f);
            g.line(4.3f, 8.2f, 4.3f, 9.7f);
            g.dot(4.3f, 12.1f, 1.30f);
            break;
        case '-': g.adv = 6.6f; g.line(1.4f, 8.4f, 5.2f, 8.4f); break;
        case '_': g.adv = 8.4f; g.line(1.0f, 13.4f, 7.4f, 13.4f); break;
        case '+':
            g.adv = 8.8f;
            g.line(1.7f, 8.2f, 7.1f, 8.2f);
            g.line(4.4f, 5.5f, 4.4f, 10.9f);
            break;
        case '=':
            g.adv = 8.8f;
            g.line(1.7f, 6.6f, 7.1f, 6.6f);
            g.line(1.7f, 9.8f, 7.1f, 9.8f);
            break;
        case '/': g.adv = 6.8f; g.line(5.4f, 2.6f, 1.4f, 13.2f); break;
        case '\\': g.adv = 6.8f; g.line(1.4f, 2.6f, 5.4f, 13.2f); break;
        case '|': g.adv = 4.8f; g.line(2.4f, 2.4f, 2.4f, 13.6f); break;
        case '(':
            g.adv = 5.8f;
            g.quad(4.2f, 2.5f, 1.5f, 8.0f, 4.2f, 13.5f);
            break;
        case ')':
            g.adv = 5.8f;
            g.quad(1.6f, 2.5f, 4.3f, 8.0f, 1.6f, 13.5f);
            break;
        case '[':
            g.adv = 5.8f;
            g.line(4.3f, 2.6f, 2.0f, 2.6f);
            g.line(2.0f, 2.6f, 2.0f, 13.4f);
            g.line(2.0f, 13.4f, 4.3f, 13.4f);
            break;
        case ']':
            g.adv = 5.8f;
            g.line(1.5f, 2.6f, 3.8f, 2.6f);
            g.line(3.8f, 2.6f, 3.8f, 13.4f);
            g.line(3.8f, 13.4f, 1.5f, 13.4f);
            break;
        case '{':
            g.adv = 6.2f;
            g.quad(4.6f, 2.6f, 2.8f, 2.6f, 2.8f, 5.5f);
            g.quad(2.8f, 5.5f, 2.8f, 8.0f, 1.4f, 8.0f);
            g.quad(1.4f, 8.0f, 2.8f, 8.0f, 2.8f, 10.5f);
            g.quad(2.8f, 10.5f, 2.8f, 13.4f, 4.6f, 13.4f);
            break;
        case '}':
            g.adv = 6.2f;
            g.quad(1.6f, 2.6f, 3.4f, 2.6f, 3.4f, 5.5f);
            g.quad(3.4f, 5.5f, 3.4f, 8.0f, 4.8f, 8.0f);
            g.quad(4.8f, 8.0f, 3.4f, 8.0f, 3.4f, 10.5f);
            g.quad(3.4f, 10.5f, 3.4f, 13.4f, 1.6f, 13.4f);
            break;
        case '<':
            g.adv = 8.4f;
            g.line(6.4f, 5.0f, 2.0f, 8.0f);
            g.line(2.0f, 8.0f, 6.4f, 11.0f);
            break;
        case '>':
            g.adv = 8.4f;
            g.line(2.0f, 5.0f, 6.4f, 8.0f);
            g.line(6.4f, 8.0f, 2.0f, 11.0f);
            break;
        case '\'': g.adv = 4.4f; g.line(2.2f, 2.8f, 2.0f, 5.6f); break;
        case '"':
            g.adv = 6.6f;
            g.line(2.1f, 2.8f, 1.9f, 5.6f);
            g.line(4.5f, 2.8f, 4.3f, 5.6f);
            break;
        case '`': g.adv = 5.2f; g.line(1.9f, 2.8f, 3.3f, 4.9f); break;
        case '~':
            g.adv = 9.0f;
            g.quad(1.6f, 8.6f, 3.0f, 6.4f, 4.5f, 8.0f);
            g.quad(4.5f, 8.0f, 6.0f, 9.6f, 7.4f, 7.4f);
            break;
        case '@':
            g.adv = 12.2f;
            g.oval(6.1f, 8.2f, 1.9f, 2.1f);
            g.line(8.0f, 6.2f, 8.0f, 9.8f);
            g.quad(8.0f, 9.8f, 9.8f, 10.6f, 10.2f, 8.0f);
            g.quad(10.2f, 8.0f, 10.4f, 3.2f, 6.1f, 3.2f);
            g.quad(6.1f, 3.2f, 1.7f, 3.2f, 1.7f, 8.0f);
            g.quad(1.7f, 8.0f, 1.7f, 12.8f, 6.3f, 12.8f);
            g.line(6.3f, 12.8f, 8.7f, 12.3f);
            break;
        case '#':
            g.adv = 9.8f;
            g.line(3.8f, kCap, 2.8f, kBase);
            g.line(7.0f, kCap, 6.0f, kBase);
            g.line(1.5f, 6.2f, 8.4f, 6.2f);
            g.line(1.3f, 9.5f, 8.2f, 9.5f);
            break;
        case '$':
            g.adv = 9.2f;
            g.quad(7.2f, 4.8f, 6.8f, 3.3f, 4.6f, 3.3f);
            g.quad(4.6f, 3.3f, 2.0f, 3.3f, 2.0f, 5.4f);
            g.quad(2.0f, 5.4f, 2.0f, 7.1f, 4.6f, 7.65f);
            g.quad(4.6f, 7.65f, 7.4f, 8.2f, 7.4f, 10.1f);
            g.quad(7.4f, 10.1f, 7.4f, 12.2f, 4.6f, 12.2f);
            g.quad(4.6f, 12.2f, 2.1f, 12.2f, 1.8f, 10.6f);
            g.line(4.6f, 2.0f, 4.6f, 13.6f, 0.85f);
            break;
        case '%':
            g.adv = 11.4f;
            g.oval(3.2f, 5.0f, 1.55f, 1.8f);
            g.oval(8.2f, 10.5f, 1.55f, 1.8f);
            g.line(8.8f, kCap, 2.6f, kBase, 0.88f);
            break;
        case '^':
            g.adv = 8.4f;
            g.line(1.8f, 6.8f, 4.2f, 3.0f);
            g.line(4.2f, 3.0f, 6.6f, 6.8f);
            break;
        case '&':
            g.adv = 10.6f;
            g.oval(4.7f, 5.0f, 1.8f, 1.8f);
            g.quad(3.5f, 6.6f, 1.6f, 8.2f, 1.8f, 10.4f);
            g.quad(1.8f, 10.4f, 2.0f, kBase, 4.8f, kBase);
            g.quad(4.8f, kBase, 7.2f, kBase, 8.6f, 8.2f);
            g.line(3.5f, 6.6f, 8.9f, kBase);
            break;
        case '*':
            g.adv = 7.6f;
            g.line(3.8f, 3.2f, 3.8f, 8.4f, 0.90f);
            g.line(1.5f, 4.5f, 6.1f, 7.1f, 0.90f);
            g.line(6.1f, 4.5f, 1.5f, 7.1f, 0.90f);
            break;
        default:
            g.adv = 8.0f;
            g.line(1.8f, kCap, 6.2f, kCap);
            g.line(6.2f, kCap, 6.2f, kBase);
            g.line(6.2f, kBase, 1.8f, kBase);
            g.line(1.8f, kBase, 1.8f, kCap);
            break;
    }

    return g;
}

} // namespace

UiFontAtlasData build_proportional_ui_font_atlas() {
    UiFontAtlasData out{};
    out.width  = kAtlasCols * kCellPx; // 1024
    out.height = kAtlasRows * kCellPx; // 512
    out.rgba8.assign(static_cast<std::size_t>(out.width) * out.height * 4u, 0u);

    auto set_px = [&](u32 x, u32 y, u8 a) {
        if (x >= out.width || y >= out.height) return;
        const std::size_t idx = (static_cast<std::size_t>(y) * out.width + x) * 4u;
        out.rgba8[idx + 0u] = 255u;
        out.rgba8[idx + 1u] = 255u;
        out.rgba8[idx + 2u] = 255u;
        out.rgba8[idx + 3u] = std::max(out.rgba8[idx + 3u], a);
    };

    // Cell 0 = solid opaque white block for draw_rect()
    for (u32 y = 0u; y < kCellPx; ++y) {
        for (u32 x = 0u; x < kCellPx; ++x) {
            set_px(x, y, 255u);
        }
    }
    out.white_u = (static_cast<f32>(kCellPx) * 0.5f) / static_cast<f32>(out.width);
    out.white_v = (static_cast<f32>(kCellPx) * 0.5f) / static_cast<f32>(out.height);

    const f32 inv_w = 1.0f / static_cast<f32>(out.width);
    const f32 inv_h = 1.0f / static_cast<f32>(out.height);

    // Base stroke radius in 64x64 cell space (~2.85px full stroke width -> razor-sharp UI weight)
    constexpr f32 kBaseRadiusPx = 2.50f;
    constexpr f32 kAaWidthPx    = 1.15f;

    for (u32 code = 32u; code <= 126u; ++code) {
        const char ch = static_cast<char>(code);
        const u32 cell = code - 31u; // 1..95
        const u32 cx0 = (cell % kAtlasCols) * kCellPx;
        const u32 cy0 = (cell / kAtlasCols) * kCellPx;

        GlyphBuilder gb = define_glyph(ch);
        for (auto& pr : gb.prims) {
            pr.x0 *= kPxPerEm; pr.y0 *= kPxPerEm;
            pr.cx *= kPxPerEm; pr.cy *= kPxPerEm;
            pr.x1 *= kPxPerEm; pr.y1 *= kPxPerEm;
        }

        UiGlyphMetrics gm{};
        const bool is_letter = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
        gm.advance = gb.adv + (is_letter ? 0.35f : 0.15f);
        gm.u0 = (static_cast<f32>(cx0) + 0.5f) * inv_w;
        gm.v0 = (static_cast<f32>(cy0) + 0.5f) * inv_h;
        gm.u1 = (static_cast<f32>(cx0 + kCellPx) - 0.5f) * inv_w;
        gm.v1 = (static_cast<f32>(cy0 + kCellPx) - 0.5f) * inv_h;
        gm.drawable = !gb.prims.empty();
        out.glyphs[code] = gm;

        if (!gm.drawable) {
            continue;
        }

        for (u32 ly = 0u; ly < kCellPx; ++ly) {
            for (u32 lx = 0u; lx < kCellPx; ++lx) {
                const f32 px = static_cast<f32>(lx) + 0.5f;
                const f32 py = static_cast<f32>(ly) + 0.5f;
                f32 max_cov = 0.0f;
                for (const auto& pr : gb.prims) {
                    const f32 rad = kBaseRadiusPx * pr.radius_scale;
                    const f32 d = dist_to_prim(px, py, pr);
                    if (d < rad + kAaWidthPx) {
                        const f32 t = std::clamp((rad + kAaWidthPx - d) / (kAaWidthPx * 1.40f), 0.0f, 1.0f);
                        const f32 sm = t * t * (3.0f - 2.0f * t);
                        max_cov = std::max(max_cov, sm);
                    }
                }
                if (max_cov > 0.002f) {
                    set_px(cx0 + lx, cy0 + ly, static_cast<u8>(std::clamp(max_cov * 255.0f, 0.0f, 255.0f)));
                }
            }
        }
    }

    return out;
}

f32 measure_ui_text_width(
    const UiFontAtlasData& font,
    std::string_view text,
    f32 scale
) noexcept {
    if (text.empty() || scale <= 0.0f) {
        return 0.0f;
    }
    f32 cur_w = 0.0f;
    f32 max_w = 0.0f;
    const f32 space_adv = font.glyphs[static_cast<std::size_t>(' ')].advance * scale;
    for (char raw_c : text) {
        if (raw_c == '\r') continue;
        if (raw_c == '\n') {
            max_w = std::max(max_w, cur_w);
            cur_w = 0.0f;
            continue;
        }
        if (raw_c == '\t') {
            cur_w += space_adv * 4.0f;
            continue;
        }
        const unsigned char uc = static_cast<unsigned char>(raw_c);
        const u32 idx = (uc >= 32u && uc <= 126u) ? static_cast<u32>(uc) : static_cast<u32>('?');
        cur_w += font.glyphs[idx].advance * scale;
    }
    return std::max(max_w, cur_w);
}

std::string clip_ui_text_to_px(
    const UiFontAtlasData& font,
    std::string_view text,
    f32 max_width_px,
    f32 scale
) {
    if (text.empty() || max_width_px <= 0.0f || scale <= 0.0f) {
        return {};
    }
    if (measure_ui_text_width(font, text, scale) <= max_width_px) {
        return std::string(text);
    }
    const f32 dots_w = measure_ui_text_width(font, "...", scale);
    if (max_width_px <= dots_w + 2.0f) {
        std::string out;
        f32 acc = 0.0f;
        for (char c : text) {
            const unsigned char uc = static_cast<unsigned char>(c);
            const u32 idx = (uc >= 32u && uc <= 126u) ? static_cast<u32>(uc) : static_cast<u32>('?');
            const f32 gw = font.glyphs[idx].advance * scale;
            if (acc + gw > max_width_px) break;
            out.push_back(c);
            acc += gw;
        }
        return out;
    }
    const f32 budget = max_width_px - dots_w;
    std::string out;
    out.reserve(text.size());
    f32 acc = 0.0f;
    for (char c : text) {
        if (c == '\n' || c == '\r') break;
        const unsigned char uc = static_cast<unsigned char>(c);
        const u32 idx = (uc >= 32u && uc <= 126u) ? static_cast<u32>(uc) : static_cast<u32>('?');
        const f32 gw = font.glyphs[idx].advance * scale;
        if (acc + gw > budget) break;
        out.push_back(c);
        acc += gw;
    }
    out += "...";
    return out;
}

} // namespace gsr::ui
