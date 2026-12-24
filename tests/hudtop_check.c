/* Check of the larger HUD on the top screen (source/core/game/pvr_hud_top.h; host only, no game data). Standalone:
 *   clang -O2 -std=c11 -Wall -ffp-contract=off -Isource tests/hudtop_check.c -o build/tests/hudtop.exe
 *   build/tests/hudtop.exe
 *
 * 1. Cases by hand: a top-left TIME block and a bottom-left lives block scale about their frame corners; a top-right
 *    gauge about the top-right corner; a centred race bar about its own centre (x) and the bottom edge; scale 1 (and
 *    below) is today's picture; a block already at the edge keeps its size; polygons that are not HUD (and fades) are
 *    never moved.
 * 2. Two kinds that would meet (a wide top-left and a wide top-right block) are both made smaller until they do not.
 * 3. Random frames (200,000, fixed seed; one to six kinds, boxes anywhere in their corner's quadrant or centred, scales
 *    1.0 to 2.5): every scale is between 1 and the wanted one; a scaled kind keeps the margin from the frame's edges;
 *    two kinds that did not meet before do not meet after unless both are at today's size; each kind keeps its shape
 *    (one factor for both axes, about its anchor, each moved vertex on a whole pixel); the same frame gives the
 *    same plan.
 * Exit code: 1 if any check failed. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/game/pvr_hud_top.h"

static int g_fail, g_checks;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        g_checks++;                                                                                                   \
        if (!(cond)) {                                                                                                \
            if (g_fail++ < 30) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); }          \
        }                                                                                                             \
    } while (0)

#define MAXT 64
static PvrVert g_v[MAXT * 3];
static u32 g_tp[MAXT];
static u8 g_fl[MAXT];
static u32 g_nt;

static void clear(void) { g_nt = 0; memset(g_fl, 0, sizeof g_fl); }
/* a rectangle (two triangles) as polygon g_nt/2 with flags fl */
static void rect(f32 x0, f32 y0, f32 x1, f32 y1, u8 fl) {
    const u32 p = g_nt / 2;
    const f32 xs[6] = {x0, x1, x0, x1, x1, x0}, ys[6] = {y0, y0, y1, y0, y1, y1};
    for (int t = 0; t < 2; t++) {
        g_tp[g_nt] = p;
        for (int c = 0; c < 3; c++) {
            PvrVert *q = &g_v[g_nt * 3 + c];
            memset(q, 0, sizeof *q);
            q->x = xs[t * 3 + c], q->y = ys[t * 3 + c], q->z = 0.5f;
        }
        g_nt++;
    }
    g_fl[p] = fl;
}
static int near(f32 a, f32 b) { return fabsf(a - b) < 1e-3f; }
static f32 frnd(f32 lo, f32 hi) { return lo + (hi - lo) * (f32)rand() / (f32)RAND_MAX; }

int main(void) {
    PvrHudTop p;
    const f32 W = 640.0f, H = 480.0f, M = PVR_HUD_TOP_MARGIN;

    /* 1. by hand */
    clear();
    rect(32, 32, 200, 96, PVR_HUD);                                 /* TIME and rings, top-left */
    rect(32, 400, 150, 448, PVR_HUD | PVR_HUD_LOW);                 /* lives, bottom-left */
    rect(480, 40, 600, 80, PVR_HUD | PVR_HUD_GAUGE | PVR_HUD_RIGHT); /* a gauge, top-right */
    rect(260, 440, 380, 456, PVR_HUD_RACE_BITS | PVR_HUD_LOW);      /* a race bar, centred, low */
    rect(0, 0, 640, 480, PVR_HUD_MIRROR);                           /* a fade */
    rect(250, 200, 300, 260, 0);                                    /* the world */
    pvr_hud_top_plan(g_v, g_tp, g_nt, g_fl, MAXT, W, H, 1.5f, &p);
    CHECK(p.mask == ((1u << 0) | (1u << 2) | (1u << PVR_HUD_FIT_GAUGE) | (1u << PVR_HUD_FIT_RACE)), "mask %X", p.mask);
    CHECK(near(p.ax[0], 0) && near(p.ay[0], 0) && near(p.s[0], 1.5f), "top-left: anchor %g %g s %g", p.ax[0], p.ay[0],
          p.s[0]);
    CHECK(near(p.ax[2], 0) && near(p.ay[2], H) && near(p.s[2], 1.5f), "bottom-left: anchor %g %g s %g", p.ax[2], p.ay[2],
          p.s[2]);
    CHECK(near(p.ax[PVR_HUD_FIT_GAUGE], W) && near(p.ay[PVR_HUD_FIT_GAUGE], 0), "gauge: anchor %g %g",
          p.ax[PVR_HUD_FIT_GAUGE], p.ay[PVR_HUD_FIT_GAUGE]);
    CHECK(near(p.ax[PVR_HUD_FIT_RACE], 320) && near(p.ay[PVR_HUD_FIT_RACE], H), "race: anchor %g %g",
          p.ax[PVR_HUD_FIT_RACE], p.ay[PVR_HUD_FIT_RACE]);
    {
        f32 x = 32, y = 32;
        pvr_hud_top_place(&p, PVR_HUD, &x, &y);
        CHECK(x == 48 && y == 48, "TIME's corner to %g %g", x, y);
        x = 150, y = 448;
        pvr_hud_top_place(&p, PVR_HUD | PVR_HUD_LOW, &x, &y);
        CHECK(x == 225 && y == 432, "lives' corner to %g %g", x, y);
        x = 33, y = 33; /* 49.5: halves go up */
        pvr_hud_top_place(&p, PVR_HUD, &x, &y);
        CHECK(x == 50 && y == 50, "a half to %g %g", x, y);
        x = 100, y = 100;
        pvr_hud_top_place(&p, PVR_HUD_MIRROR, &x, &y);
        CHECK(x == 100 && y == 100, "a fade moved");
        pvr_hud_top_place(&p, 0, &x, &y);
        CHECK(x == 100 && y == 100, "the world moved");
    }
    for (int k = 0; k < 2; k++) {
        const f32 sc = k ? 0.5f : 1.0f;
        pvr_hud_top_plan(g_v, g_tp, g_nt, g_fl, MAXT, W, H, sc, &p);
        f32 x = 32, y = 400;
        pvr_hud_top_place(&p, PVR_HUD | PVR_HUD_LOW, &x, &y);
        CHECK(x == 32 && y == 400, "scale %g moved a vertex", sc);
    }
    clear();
    rect(32, 32, 630, 60, PVR_HUD); /* already past the margin away from its corner: today's size */
    pvr_hud_top_plan(g_v, g_tp, g_nt, g_fl, MAXT, W, H, 1.6f, &p);
    CHECK(near(p.s[0], 1.0f), "a block past the margin scaled %g", p.s[0]);
    clear();
    rect(32, 32, 280, 120, PVR_HUD); /* large: only as far as the margin allows (280 -> 624 at most: 2.23; y 120 */
    pvr_hud_top_plan(g_v, g_tp, g_nt, g_fl, MAXT, W, H, 3.0f, &p);
    CHECK(near(p.s[0], (W - M) / 280.0f), "large block: s %g", p.s[0]);

    /* 2. two kinds that would meet */
    clear();
    rect(32, 32, 280, 80, PVR_HUD);
    rect(360, 32, 608, 80, PVR_HUD | PVR_HUD_RIGHT);
    pvr_hud_top_plan(g_v, g_tp, g_nt, g_fl, MAXT, W, H, 1.5f, &p);
    {
        f32 a[4], b[4];
        pvr_hud_top_scaled_box(&p, 0, p.s[0], a);
        pvr_hud_top_scaled_box(&p, 1, p.s[1], b);
        CHECK(!pvr_hud_top_meet(a, b) && p.s[0] > 1.0f && p.s[0] < 1.5f && near(p.s[0], p.s[1]),
              "meeting kinds: s %g %g, %g..%g against %g..%g", p.s[0], p.s[1], a[0], a[2], b[0], b[2]);
    }

    /* 3. random frames */
    srand(20261210);
    for (int it = 0; it < 200000; it++) {
        clear();
        const int nk = 1 + rand() % 6;
        for (int i = 0; i < nk; i++) {
            const int k = rand() % PVR_HUD_FIT_KINDS;
            u8 fl;
            f32 x0, y0, w, h;
            if (k < 4) {
                fl = (u8)(PVR_HUD | (k & 1 ? PVR_HUD_RIGHT : 0) | (k & 2 ? PVR_HUD_LOW : 0));
                w = frnd(4, 300), h = frnd(4, 200);
                x0 = k & 1 ? frnd(320, W - w) : frnd(0, 320 - w);
                y0 = k & 2 ? frnd(240, H - h) : frnd(0, 240 - h);
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
            } else if (k == PVR_HUD_FIT_RACE) {
                fl = PVR_HUD_RACE_BITS;
                w = frnd(50, 400), h = frnd(8, 64), x0 = 320 - w / 2 + frnd(-20, 20), y0 = frnd(300, H - h);
            } else {
                fl = PVR_HUD | PVR_HUD_GAUGE;
                w = frnd(100, 400), h = frnd(16, 64), x0 = rand() % 2 ? W - w - frnd(0, 40) : 320 - w / 2, y0 = frnd(0, 80);
            }
            rect(x0, y0, x0 + w, y0 + h, fl);
        }
        const f32 sc = frnd(1.0f, 2.5f);
        pvr_hud_top_plan(g_v, g_tp, g_nt, g_fl, MAXT, W, H, sc, &p);
        PvrHudTop q;
        pvr_hud_top_plan(g_v, g_tp, g_nt, g_fl, MAXT, W, H, sc, &q);
        CHECK(!memcmp(&p, &q, sizeof p), "it %d: the same frame, another plan", it);
        for (u32 k = 0; k < PVR_HUD_FIT_KINDS; k++) {
            if (!((p.mask >> k) & 1u)) continue;
            CHECK(p.s[k] >= 1.0f && p.s[k] <= sc + 1e-6f, "it %d kind %u: s %g of %g", it, k, p.s[k], sc);
            if (p.s[k] > 1.0f) {
                f32 b[4];
                pvr_hud_top_scaled_box(&p, k, p.s[k], b);
                const f32 *o = p.box[k]; /* inside the margin, or (an edge already past it) no further out than before */
                CHECK(b[0] >= fminf(M, o[0]) - 1e-2f && b[1] >= fminf(M, o[1]) - 1e-2f &&
                          b[2] <= fmaxf(W - M, o[2]) + 1e-2f && b[3] <= fmaxf(H - M, o[3]) + 1e-2f,
                      "it %d kind %u: %g %g %g %g leaves the margin (s %g)", it, k, b[0], b[1], b[2], b[3], p.s[k]);
            }
            for (u32 l = k + 1; l < PVR_HUD_FIT_KINDS; l++) {
                if (!((p.mask >> l) & 1u) || pvr_hud_top_meet(p.box[k], p.box[l])) continue;
                if (p.s[k] == 1.0f && p.s[l] == 1.0f) continue;
                f32 a[4], b[4];
                pvr_hud_top_scaled_box(&p, k, p.s[k], a);
                pvr_hud_top_scaled_box(&p, l, p.s[l], b);
                CHECK(!pvr_hud_top_meet(a, b), "it %d: kinds %u and %u meet after (s %g %g)", it, k, l, p.s[k], p.s[l]);
            }
        }
        /* each vertex goes where its kind's box says (one factor, about the anchor) */
        for (u32 t = 0; t < g_nt; t++) {
            const u8 fl = g_fl[g_tp[t]];
            const u32 k = pvr_hud_top_kind(fl);
            f32 x = g_v[t * 3].x, y = g_v[t * 3].y;
            pvr_hud_top_place(&p, fl, &x, &y);
            const f32 ex = p.ax[k] + (g_v[t * 3].x - p.ax[k]) * p.s[k], ey = p.ay[k] + (g_v[t * 3].y - p.ay[k]) * p.s[k];
            CHECK(p.s[k] == 1.0f ? x == g_v[t * 3].x && y == g_v[t * 3].y
                                 : fabsf(x - ex) <= 0.5f && fabsf(y - ey) <= 0.5f && x == floorf(x) && y == floorf(y),
                  "it %d: a vertex off its kind's scale, or not on a whole pixel", it);
        }
    }
    printf("hudtop_check: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
