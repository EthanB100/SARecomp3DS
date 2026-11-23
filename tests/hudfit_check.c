/* Check of the bottom screen's guard (source/core/game/pvr_hud.h: pvr_hud_fit_box, PvrHudFit, pvr_hud_place; host
 * only, no game data). Standalone:
 *   clang -O2 -std=c11 -Wall -ffp-contract=off -Isource tests/hudfit_check.c -o build/tests/hudfit.exe
 *   build/tests/hudfit.exe
 *
 * 1. Cases by hand: a box inside the screen (also touching every edge) is left alone; Sand Hill's counter (frame
 *    (560,32)-(624,64), top-right: (272,24)-(336,56) on the bottom screen) goes to (248,24)-(312,56); boxes past the
 *    left, top and bottom edges; a box past two edges; a box wider than the screen (scaled to the screen minus the
 *    margins, its height in proportion); a box taller than the screen; a box both.
 * 2. pvr_hud_place with the guard: a top-right element's vertices through the corner placement and the fit land on
 *    the moved box; another corner's kind and a kind without a fit are untouched; the race display and the gauge
 *    use their own kinds; a race head moved on its own (by polygon) and the other race polygons not.
 * 3. Random boxes (1,000,000, fixed seed; positions -400..720, sizes 1..900): the result lies inside the 320x240
 *    screen; a box inside is unchanged; the scale is 1 unless the box is wider or taller than the screen minus the
 *    margins, and never above 1; the shape keeps its aspect; an axis that did not leave the screen is not moved
 *    unless the box was scaled; a moved edge keeps the margin.
 * Exit code: 1 if any check failed. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/game/pvr_hud.h"

static int g_fail, g_checks;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        g_checks++;                                                                                                   \
        if (!(cond)) {                                                                                                \
            if (g_fail++ < 30) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); }          \
        }                                                                                                             \
    } while (0)

/* The box after the fit, bottom-screen pixels. */
static void apply(const PvrHudFit *t, const f32 b[4], f32 o[4]) {
    o[0] = 0.5f * (2.0f * b[0] * t->s + t->tx);
    o[1] = 0.5f * (2.0f * b[1] * t->s + t->ty);
    o[2] = 0.5f * (2.0f * b[2] * t->s + t->tx);
    o[3] = 0.5f * (2.0f * b[3] * t->s + t->ty);
}

static int near(f32 a, f32 b) { return fabsf(a - b) < 1e-3f; }

static void hand(const char *what, f32 x0, f32 y0, f32 x1, f32 y1, int moved, f32 ex0, f32 ey0, f32 ex1, f32 ey1) {
    const f32 b[4] = {x0, y0, x1, y1};
    PvrHudFit t;
    f32 o[4];
    int m = pvr_hud_fit_box(b, &t);
    apply(&t, b, o);
    CHECK(m == moved, "%s: moved %d, want %d", what, m, moved);
    CHECK(near(o[0], ex0) && near(o[1], ey0) && near(o[2], ex1) && near(o[3], ey1),
          "%s: (%g,%g)-(%g,%g), want (%g,%g)-(%g,%g)", what, o[0], o[1], o[2], o[3], ex0, ey0, ex1, ey1);
}

static u32 g_rng = 12345u;
static f32 rnd(f32 lo, f32 hi) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return lo + (hi - lo) * (f32)(g_rng >> 8) / (f32)(1u << 24);
}

int main(void) {
    /* 1 */
    hand("inside", 8, 24, 184, 88, 0, 8, 24, 184, 88);
    hand("edges", 0, 0, 320, 240, 0, 0, 0, 320, 240);
    hand("Sand Hill counter", 272, 24, 336, 56, 1, 248, 24, 312, 56);
    hand("left", -20, 100, 40, 120, 1, 8, 100, 68, 120);
    hand("top", 100, -5, 140, 20, 1, 100, 8, 140, 33);
    hand("bottom", 100, 220, 140, 250, 1, 100, 202, 140, 232);
    hand("two edges", 300, 230, 340, 260, 1, 272, 202, 312, 232);
    hand("wide", -10, 50, 340, 60, 1, 8, 50, 312, 50 + 10 * (304.0f / 350.0f));
    hand("tall", 100, -10, 110, 260, 1, 100, 8, 100 + 10 * (224.0f / 270.0f), 232);
    hand("wide and tall", -100, -100, 500, 400, 1, 8, 8, 8 + 600 * (224.0f / 500.0f), 232);

    /* 2: pvr_hud_place with a fit on the top-right corner (Sand Hill's counter, the digit (592,32)-(624,64)) */
    PvrHudInfo hi;
    memset(&hi, 0, sizeof hi);
    const f32 sh[4] = {272, 24, 336, 56};
    if (pvr_hud_fit_box(sh, &hi.fit[1])) hi.fit_mask |= 2u;
    f32 x = 624, y = 64;
    pvr_hud_place(&hi, ~0u, PVR_HUD | PVR_HUD_RIGHT, &x, &y);
    CHECK(near(x, 624) && near(y, 112), "top-right digit's corner: (%g,%g) in 2x units, want (624,112)", x, y);
    x = 560; y = 32;
    pvr_hud_place(&hi, ~0u, PVR_HUD | PVR_HUD_RIGHT, &x, &y);
    CHECK(near(x, 496) && near(y, 48), "top-right x's corner: (%g,%g), want (496,48)", x, y);
    x = 16; y = 32;
    pvr_hud_place(&hi, ~0u, PVR_HUD, &x, &y);
    CHECK(near(x, 16) && near(y, 48), "top-left untouched: (%g,%g), want (16,48)", x, y);
    x = 184; y = 424;
    pvr_hud_place(&hi, ~0u, PVR_HUD_RACE_BITS, &x, &y);
    CHECK(near(x, 64) && near(y, 256), "race untouched: (%g,%g), want (64,256)", x, y);
    hi.gauge_dx = -288; hi.gauge_dy = -8;
    x = 600; y = 80;
    pvr_hud_place(&hi, ~0u, PVR_HUD | PVR_HUD_RIGHT | PVR_HUD_GAUGE, &x, &y);
    CHECK(near(x, 624) && near(y, 144), "gauge without its fit: (%g,%g), want (624,144)", x, y);
    hi.fit[PVR_HUD_FIT_GAUGE] = hi.fit[1];
    hi.fit_mask |= 1u << PVR_HUD_FIT_GAUGE;
    x = 600; y = 80;
    pvr_hud_place(&hi, ~0u, PVR_HUD | PVR_HUD_RIGHT | PVR_HUD_GAUGE, &x, &y);
    CHECK(near(x, 576) && near(y, 144), "gauge with the corner's fit: (%g,%g), want (576,144)", x, y);
    hi.nfitp = 1; hi.fitp_poly[0] = 77; hi.fitp_dx[0] = 20; /* a race head 10 px past the left edge */
    x = 142; y = 384;
    pvr_hud_place(&hi, 77, PVR_HUD_RACE_BITS, &x, &y);
    CHECK(near(x, 0) && near(y, 176), "race head moved: (%g,%g), want (0,176)", x, y);
    x = 142; y = 384;
    pvr_hud_place(&hi, 78, PVR_HUD_RACE_BITS, &x, &y);
    CHECK(near(x, -20), "another race polygon not moved: %g, want -20", x);
    x = 5; y = 5;
    pvr_hud_place(&hi, ~0u, 0, &x, &y);
    CHECK(x == 5 && y == 5, "an untagged vertex is not placed");
    CHECK(pvr_hud_fit_kind_of(PVR_HUD) == 0 && pvr_hud_fit_kind_of(PVR_HUD | PVR_HUD_RIGHT) == 1 &&
              pvr_hud_fit_kind_of(PVR_HUD | PVR_HUD_LOW) == 2 &&
              pvr_hud_fit_kind_of(PVR_HUD | PVR_HUD_RIGHT | PVR_HUD_LOW) == 3,
          "corner kinds");

    /* 3 */
    const f32 M = PVR_HUD_FIT_MARGIN, E = 1e-3f;
    long moved = 0, scaled = 0;
    for (int i = 0; i < 1000000; i++) {
        f32 w = rnd(1, 900), h = rnd(1, 900);
        if (i & 1) { w = rnd(1, 330); h = rnd(1, 250); } /* half of them near the screen's own size */
        f32 b[4] = {rnd(-400, 720), rnd(-400, 720), 0, 0};
        if (i % 3 == 0) { b[0] = rnd(-50, 320); b[1] = rnd(-50, 240); }
        b[2] = b[0] + w; b[3] = b[1] + h;
        PvrHudFit t;
        f32 o[4];
        int m = pvr_hud_fit_box(b, &t);
        apply(&t, b, o);
        int inside = b[0] >= 0 && b[1] >= 0 && b[2] <= 320 && b[3] <= 240;
        CHECK(m == !inside, "box %d: moved %d, inside %d", i, m, inside);
        CHECK(o[0] >= -E && o[1] >= -E && o[2] <= 320 + E && o[3] <= 240 + E, "box %d (%g,%g)-(%g,%g) -> (%g,%g)-(%g,%g)",
              i, b[0], b[1], b[2], b[3], o[0], o[1], o[2], o[3]);
        CHECK(t.s <= 1.0f && t.s > 0.0f, "box %d: scale %g", i, t.s);
        int big = b[2] - b[0] > 320 - 2 * M || b[3] - b[1] > 240 - 2 * M; /* as the guard computes it */
        CHECK(!m || (t.s < 1.0f) == (m && big), "box %d: scale %g, big %d", i, t.s, big);
        f32 sx = (o[2] - o[0]) / (b[2] - b[0]), sy = (o[3] - o[1]) / (b[3] - b[1]);
        CHECK(fabsf(sx - sy) <= 1e-4f * sx + 1e-3f / (b[2] - b[0] < b[3] - b[1] ? b[2] - b[0] : b[3] - b[1]),
              "box %d: aspect %g %g", i, sx, sy);
        if (!m) CHECK(t.s == 1 && t.tx == 0 && t.ty == 0, "box %d: inside, not the identity", i);
        if (m && t.s == 1.0f) {
            if (b[0] >= 0 && b[2] <= 320) CHECK(near(o[0], b[0]), "box %d: x moved without need", i);
            if (b[1] >= 0 && b[3] <= 240) CHECK(near(o[1], b[1]), "box %d: y moved without need", i);
            if (b[0] < 0) CHECK(near(o[0], M), "box %d: left edge not at the margin", i);
            if (b[2] > 320) CHECK(near(o[2], 320 - M), "box %d: right edge not at the margin", i);
        }
        moved += m;
        scaled += t.s < 1.0f;
    }
    printf("hudfit_check: %d checks, %d failed (%ld random boxes moved, %ld scaled)\n", g_checks, g_fail, moved,
           scaled);
    return g_fail ? 1 : 0;
}
