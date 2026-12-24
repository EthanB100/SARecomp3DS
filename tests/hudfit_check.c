/* Check of the HUD's move to the bottom screen: what is moved (source/core/game/pvr_hud.c: pvr_hud_classify_snap) and
 * the bottom screen's guard (pvr_hud.h: pvr_hud_fit_box, PvrHudFit, pvr_hud_place). Host only, no game data. Standalone:
 *   clang -O2 -std=c11 -Wall -ffp-contract=off -Isource tests/hudfit_check.c source/core/game/pvr_hud.c \
 *       -o build/tests/hudfit.exe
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
 * 4. A display is moved whole or stays whole, whatever depths its pieces have. On pictures made here with the pieces at
 *    the places and depths the game gives them: the HUD of a level (moved); Big's fishing display, whose gauge reaches
 *    into the middle, with its number and its resting crank (stays, the HUD beside it moved); the boss gauge of three
 *    to seven units with every length of its fill, none too, and with its frame shrunk to every length at a fight's end
 *    (moved whole up to six units, Egg Viper's seven stay whole); the results screen's panels, which lie over the time,
 *    the rings and the lives (the panels stay, the HUD is moved). tests/run.sh also builds three copies of pvr_hud.c,
 *    each with a part of this rule taken out; each must fail.
 * 5. Where the pieces of those pictures come to lie on the bottom screen: each at its corner's place, the gauge's frame
 *    and fill too. The gauge's "Target:" label stands in its row above the gauge and inside the gauge's ends: at the
 *    left end, as the game draws it, for one to three units; at the right end for four to six, where the left end lies
 *    under the time. It touches no other piece, in every picture of a fight. A copy that leaves it at the left end must
 *    fail. Between the gauge (label, frame, fill) and the time, the rings and the lives lie 7 pixels or more, in every
 *    one of these pictures; a copy that hangs the gauge where the corner's rule puts it must fail.
 * 6. Sky Chase's own HUD: the score (its label at 1/w 0.01, twice, five digits at 1/1.1) and the Tornado's gauge at every
 *    length of its fill. In levels 36 and 37 the score is moved with the top-left corner, on the bottom screen to about
 *    the time's place, and the gauge with the lives' corner; no piece of one display lies on another's there, act 2's boss
 *    gauge of six units included, nor on the place's name (y 216 and below). On top at 140% the same holds, and
 *    everything keeps the margin. The panel in the middle at the end (the enemy score) stays on top. In every other
 *    level, and in the menus after Sky Chase, the same picture is treated as before: these pieces stay on top. A copy
 *    without the score's place on the bottom screen must fail.
 * Exit code: 1 if any check failed. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/game/pvr_hud_top.h"
#include "core/game/bottom_info.h"
#include "core/hw/mem.h"

/* what the rest of pvr_hud.c links to; the classifier uses none of it */
u8 *g_ram;
int bottom_bar_marker(const StageProgress *sp, u32 *texid, s32 *x, s32 *y) { (void)sp, (void)texid, (void)x, (void)y; return 0; }
const StageProgress *stage_progress(void) { return NULL; }
int bottom_scene(s32 *level, s32 *act) { *level = *act = 0; return 0; }
const char *scene_level_name(u32 lv) { (void)lv; return NULL; }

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

/* ---- 4: pictures of HUD pieces ---- */
enum { WHOLE, LABEL, FRAME, FILL };                 /* the piece's part of its texture; LABEL and FRAME share one */
enum { STAYS = -1, TL = 0, TR = 1, BL = 2, BR = 3 }; /* on top, or the corner it is moved with */
typedef struct { f32 x0, y0, x1, y1, z; int part, want; } Piece;
static Piece g_pc[128];
static int g_npc;
static int g_level, g_menus;                        /* the game's level number and whether it is in its menus */
static int g_part[128];                             /* 6: which display a piece belongs to */
static void piece(f32 x0, f32 y0, f32 x1, f32 y1, f32 z, int part, int want) {
    g_pc[g_npc++] = (Piece){x0, y0, x1, y1, z, part, want};
}

/* The picture through the classifier: every piece where it should be; a gauge that is moved is found as one. */
static void picture(const char *what, int arg, int gauge) {
    static PvrPoly polys[128];
    static PvrVert verts[128 * 6];
    static u32 tri[128 * 2];
    static PvrFrame f;
    static const f32 uv[4][4] = {{0, 0, 1, 1}, {0, 0, 255 / 256.0f, 127 / 256.0f}, {0, 0.5f, 44 / 256.0f, 252 / 256.0f},
                                 {0, 0, 255 / 256.0f, 255 / 256.0f}};
    for (int i = 0; i < g_npc; i++) {
        const Piece *p = &g_pc[i];
        const f32 *t = uv[p->part];
        memset(&polys[i], 0, sizeof polys[i]);
        polys[i].pcw = 0x828C0028u;                 /* the game's sprite routine: textured, flat, intensity */
        polys[i].tsp = p->part == FILL ? 0x24000000u : 0x94000000u; /* ONE, ONE; else the usual blend */
        polys[i].tcw = p->part == WHOLE ? 0x1000u + (u32)i : p->part == FILL ? 0x2000u : 0x3000u;
        polys[i].list = PVR_LIST_TRANS;
        for (int k = 0; k < 6; k++) {
            const int r = k == 1 || k == 3 || k == 5, b = k == 2 || k == 4 || k == 5; /* two triangles */
            verts[6 * i + k] = (PvrVert){.x = r ? p->x1 : p->x0, .y = b ? p->y1 : p->y0, .z = p->z,
                                         .u = r ? t[2] : t[0], .v = b ? t[3] : t[1], .col = ~0u};
        }
        tri[2 * i] = tri[2 * i + 1] = (u32)i;
    }
    memset(&f, 0, sizeof f);
    f.polys = polys; f.verts = verts; f.tri_poly = tri; f.ntris = 2u * (u32)g_npc;
    f.regs[(0x005F813Cu - 0x005F8000u) >> 2] = (640 / 32 - 1) | (480 / 32 - 1) << 16; /* the picture: 640x480 */
    PvrHudSnap snap;
    PvrHudInfo info;
    u8 flags[128];
    memset(&snap, 0, sizeof snap);
    snap.level = g_level;
    snap.in_level = !g_menus;
    const int sky = !g_menus && (g_level == 36 || g_level == 37);
    const u32 n = pvr_hud_classify_snap(&f, flags, 128, &info, &snap);
    u32 moved = 0;
    for (int i = 0; i < g_npc; i++) {
        const Piece *p = &g_pc[i];
        const int got = flags[i] & PVR_HUD ? (int)pvr_hud_fit_kind_of(flags[i]) : STAYS;
        moved += p->want != STAYS;
        CHECK(got == p->want, "%s %d: the piece (%g,%g)-(%g,%g) at 1/w %g: %d, want %d (-1 on top, else its corner)", what,
              arg, p->x0, p->y0, p->x1, p->y1, p->z, got, p->want);
        CHECK(!(flags[i] & PVR_HUD_GAUGE) == !(gauge && p->part != WHOLE), "%s %d: the piece (%g,%g)-(%g,%g): gauge bit %d",
              what, arg, p->x0, p->y0, p->x1, p->y1, !!(flags[i] & PVR_HUD_GAUGE));
    }
    CHECK(n == moved && info.gauge == gauge, "%s %d: %u pieces moved, want %u; gauge %d, want %d", what, arg, n, moved,
          info.gauge, gauge);
    /* 5: the pieces on the bottom screen */
    f32 at[128][4];
    int label = -1;
    for (int i = 0; i < g_npc; i++) {
        const Piece *p = &g_pc[i];
        if (p->want == STAYS) continue;
        f32 *b = at[i], x0 = p->x0, y0 = p->y0, x1 = p->x1, y1 = p->y1;
        pvr_hud_place(&info, (u32)i, flags[i], &x0, &y0);
        pvr_hud_place(&info, (u32)i, flags[i], &x1, &y1);
        b[0] = 0.5f * x0, b[1] = 0.5f * y0, b[2] = 0.5f * x1, b[3] = 0.5f * y1;
        f32 wx = p->x0 - (p->want & 1 ? 288.0f : 8.0f);
        f32 wy = p->y0 - (p->want & 2 ? 240.0f : p->part != WHOLE ? 0.0f : 8.0f); /* the gauge hangs lower */
        if (sky && p->want == TL) wx -= 16.0f, wy -= 20.0f; /* the score: about where the time is elsewhere */
        if (p->part == LABEL) {
            label = i;
            if (576.0f - p->x0 > 3 * 32.0f) wx = 312.0f - 64.0f; /* more than three units: the gauge's right end */
        }
        CHECK(near(b[0], wx) && near(b[1], wy) && near(b[2] - b[0], p->x1 - p->x0) && near(b[3] - b[1], p->y1 - p->y0),
              "%s %d: the piece (%g,%g)-(%g,%g) lies at (%g,%g)-(%g,%g) on the bottom screen, want it at (%g,%g)", what, arg,
              p->x0, p->y0, p->x1, p->y1, b[0], b[1], b[2], b[3], wx, wy);
    }
    for (int i = 0; label >= 0 && i < g_npc; i++) {
        const f32 *a = at[label], *b = at[i];
        if (i == label || g_pc[i].want == STAYS) continue;
        CHECK(a[2] <= b[0] || b[2] <= a[0] || a[3] <= b[1] || b[3] <= a[1],
              "%s %d: the label (%g,%g)-(%g,%g) lies on the piece (%g,%g)-(%g,%g)", what, arg, a[0], a[1], a[2], a[3], b[0],
              b[1], b[2], b[3]);
    }
    for (int i = 0; i < g_npc; i++)                 /* clear space round the gauge */
        for (int k = 0; k < g_npc; k++) {
            if (g_pc[i].want == STAYS || g_pc[i].part == WHOLE || g_pc[k].want == STAYS || g_pc[k].part != WHOLE) continue;
            const f32 *a = at[i], *b = at[k];
            const f32 dx = a[0] > b[0] ? a[0] - b[2] : b[0] - a[2], dy = a[1] > b[1] ? a[1] - b[3] : b[1] - a[3];
            CHECK(dx >= 7.0f || dy >= 7.0f, "%s %d: the gauge's piece (%g,%g)-(%g,%g) is %g and %g pixels from (%g,%g)-(%g,%g)",
                  what, arg, a[0], a[1], a[2], a[3], dx, dy, b[0], b[1], b[2], b[3]);
        }
    if (sky) { /* 6: the displays apart from each other, on the bottom screen and on top at 140% */
        PvrHudTop plan;
        pvr_hud_top_plan(verts, tri, f.ntris, flags, 128, 640.0f, 480.0f, 1.4f, &plan);
        for (int top = 0; top < 2; top++) {
            for (int i = 0; top && i < g_npc; i++) {
                f32 *b = at[i];
                b[0] = g_pc[i].x0, b[1] = g_pc[i].y0, b[2] = g_pc[i].x1, b[3] = g_pc[i].y1;
                pvr_hud_top_place(&plan, flags[i], &b[0], &b[1]);
                pvr_hud_top_place(&plan, flags[i], &b[2], &b[3]);
                CHECK(g_pc[i].want == STAYS || (b[0] >= 16 && b[1] >= 16 && b[2] <= 624 && b[3] <= 464 &&
                                                fabsf((b[2] - b[0]) - 1.4f * (g_pc[i].x1 - g_pc[i].x0)) <= 1.0f),
                      "%s %d: on top at 140%% the piece (%g,%g)-(%g,%g) lies at (%g,%g)-(%g,%g)", what, arg, g_pc[i].x0,
                      g_pc[i].y0, g_pc[i].x1, g_pc[i].y1, b[0], b[1], b[2], b[3]);
            }
            for (int i = 0; i < g_npc; i++) {
                const f32 *a = at[i];
                if (g_pc[i].want == STAYS) continue;
                CHECK(top || (a[0] >= 0 && a[1] >= 0 && a[2] <= 320 && a[3] <= 216),
                      "%s %d: a piece at (%g,%g)-(%g,%g) on the bottom screen", what, arg, a[0], a[1], a[2], a[3]);
                for (int k = i + 1; k < g_npc; k++) {
                    const f32 *b = at[k];
                    if (g_pc[k].want == STAYS || g_part[i] == g_part[k]) continue;
                    CHECK(a[2] <= b[0] || b[2] <= a[0] || a[3] <= b[1] || b[3] <= a[1],
                          "%s %d: %s: (%g,%g)-(%g,%g) lies on (%g,%g)-(%g,%g)", what, arg, top ? "on top" : "bottom screen",
                          a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
                }
            }
        }
    }
    g_npc = 0;
}

/* A level's HUD: the ring icon and count, the time, the lives. The digits' depths: pri -1.502 to -1.504, -2, -2.001. */
static void level_hud(void) {
    piece(16, 32, 80, 96, 0.5f, WHOLE, TL);
    for (int d = 0; d < 3; d++) piece(46 + 16.0f * d, 52, 62 + 16.0f * d, 68, 1 / (1.502f + 0.001f * d), WHOLE, TL);
    for (int d = 0; d < 8; d++) piece(64 + 16.0f * d, 33, 80 + 16.0f * d, 49, d & 1 ? 0.5f : 1 / 2.001f, WHOLE, TL);
    piece(16, 400, 48, 432, 0.5f, WHOLE, BL);
    for (int d = 0; d < 2; d++) piece(49 + 16.0f * d, 416, 65 + 16.0f * d, 432, 1 / (1.503f + 0.001f * d), WHOLE, BL);
}

/* The boss gauge of n units, its frame's and its fill's left ends at fx and hx (588 and more: none of it), with the
 * right cap; want: the corner, or STAYS. */
static void boss_gauge(int n, int fx, int hx, int want) {
    const f32 lx = 576 - 32.0f * n;
    piece(lx, 16, lx + 64, 48, 1 / 3.0f, LABEL, want);
    piece(588, 48, 600, 80, 0.5f, FRAME, want);
    for (int x = 588; x > fx; x -= 16) piece(x - 16 > fx ? x - 16.0f : fx, 48, (f32)x, 80, 1 / 3.0f, FRAME, want);
    for (int x = 588; x > hx; x -= 16) piece(x - 16 > hx ? x - 16.0f : hx, 55, (f32)x, 73, 0.5f, FILL, want);
}

/* A panel of the results screen: nine pieces, the nearest thing of the HUD's depths. */
static void panel(f32 x0, f32 y0, f32 x1, f32 y1) {
    const f32 x[4] = {x0, x0 + 32, x1 - 32, x1}, y[4] = {y0, y0 + 32, y1 - 32, y1};
    for (int i = 0; i < 9; i++) piece(x[i % 3], y[i / 3], x[i % 3 + 1], y[i / 3 + 1], 1 / 1.5f, WHOLE, STAYS);
}

/* Sky Chase's HUD as the game draws it: the score, the Tornado's gauge (label, frame, the fill from hx on) twice, the
 * lives. moved: the score and the gauge are HUD; parts 1 the score, 2 the gauge, 3 the lives, 4 the boss gauge. */
static void sky_hud(int hx, int moved) {
    const int s = moved ? TL : STAYS, t = moved ? BL : STAYS;
    piece(24, 36, 88, 68, 0.01f, WHOLE, s);
    for (int d = 4; d >= 0; d--) piece(104 + 16.0f * d, 48, 120 + 16.0f * d, 64, 0.909090936f, WHOLE, s);
    for (int twice = 0; twice < 2; twice++) {
        const int from = g_npc;
        piece(104, 388, 232, 420, 1 / 3.0f, WHOLE, t);
        piece(276, 420, 288, 452, 0.5f, WHOLE, t);
        for (int x = 276; x > 104; x -= 16) piece(x - 16 > 104 ? x - 16.0f : 104, 420, (f32)x, 452, 1 / 3.0f, WHOLE, t);
        for (int x = 276; x > hx; x -= 16) piece(x - 16 > hx ? x - 16.0f : hx, 427, (f32)x, 445, 0.5f, WHOLE, t);
        for (int i = from; i < g_npc; i++) g_part[i] = 2;
        if (!twice) piece(24, 36, 88, 68, 0.01f, WHOLE, s), g_part[g_npc - 1] = 1;
    }
    for (int i = 0; i < 6; i++) g_part[i] = 1;
    const int from = g_npc;
    piece(16, 400, 48, 432, 0.5f, WHOLE, BL);
    for (int d = 0; d < 2; d++) piece(49 + 16.0f * d, 416, 65 + 16.0f * d, 432, 1 / (1.503f + 0.001f * d), WHOLE, BL);
    for (int i = from; i < g_npc; i++) g_part[i] = 3;
}

static void sky_chase(void) {
    static const int levels[] = {36, 37, 0, 2, 25, 33, 35, 38, 70};
    for (int l = 0; l < 9; l++)
        for (int hx = 116; hx <= 276; hx++) {
            g_level = levels[l];
            sky_hud(hx, l < 2);
            picture("Sky Chase's HUD in level", g_level, 0);
        }
    for (int n = 3; n <= 6; n++) { /* with act 2's boss gauge */
        g_level = 37;
        sky_hud(140, 1);
        const int from = g_npc;
        boss_gauge(n, 576 - 32 * n, 520, TR);
        for (int i = from; i < g_npc; i++) g_part[i] = 4;
        picture("Sky Chase's HUD with a boss gauge of", n, 1);
    }
    g_level = 36;
    sky_hud(200, 1);
    panel(48, 128, 592, 320);
    picture("Sky Chase's end", 0, 0);
    g_menus = 1;
    for (int l = 0; l < 2; l++) { /* the number of the last level is still there */
        g_level = levels[l];
        sky_hud(200, 0);
        picture("the menus after level", g_level, 0);
    }
    g_menus = g_level = 0;
}

static void displays(void) {
    level_hud();
    picture("a level's HUD", 0, 0);

    for (int digits = 1; digits <= 3; digits++) {   /* the gauge with "LINE", its number, its crank at rest */
        level_hud();
        piece(512, 200, 640, 456, 1 / 1.819f, WHOLE, STAYS);
        piece(572, 378, 636, 410, 1 / 1.818f, WHOLE, STAYS);
        for (int d = 0; d < digits; d++) piece(571 - 16.0f * d, 418, 587 - 16.0f * d, 434, 1 / 1.8f, WHOLE, STAYS);
        picture("the fishing display, digits", digits, 0);
    }

    for (int n = 1; n <= 7; n++) {
        const int want = n == 7 ? STAYS : TR, left = 576 - 32 * n;
        for (int hx = left + 12; hx <= 588; hx++) { /* the fill, down to nothing (one and two units: no fight has them) */
            level_hud();
            boss_gauge(n, left, hx, want);
            picture(n == 7 ? "a gauge of 7 units, the fill from" : "a gauge in the corner, the fill from", hx, n != 7);
        }
        for (int fx = left; fx <= 588; fx++) {      /* the frame, at the end of a fight, with half as much fill */
            level_hud();
            boss_gauge(n, fx, 588 - (588 - fx) / 2, want);
            picture(n == 7 ? "a gauge of 7 units, the frame from" : "a gauge in the corner, the frame from", fx, n != 7);
        }
    }

    level_hud();
    panel(48, 72, 592, 184);
    panel(48, 192, 592, 352);
    panel(48, 352, 592, 416);
    picture("the results screen", 0, 0);

    sky_chase();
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
    /* 4 */
    displays();
    printf("hudfit_check: %d checks, %d failed (%ld random boxes moved, %ld scaled; the displays moved or left whole, "
           "the gauge and its label clear of the time)\n",
           g_checks, g_fail, moved, scaled);
    return g_fail ? 1 : 0;
}
