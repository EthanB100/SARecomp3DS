/* Flat layers of one page (config layers, core/video/pvr_layers.h; docs/design/rendering.md "Layers of a page").
 * usage: layers ROOT [PICTURES]
 * Pictures of flat pieces on a coarse grid are drawn twice: by the Dreamcast's rule (the opaque list with a depth buffer of
 * 32-bit floats, then the translucent one, "nearer or equal" passes) and by a model of the 3DS's chip and the renderer (the
 * depth in the vertex program's 17-bit numbers, rounded or cut, or in 32 bits as an emulator has it, a 24-bit buffer,
 * the translucent list a hair nearer: config tnear), in the order pvr_layers_order makes. What lies on what must be equal
 * in every cell.
 * 1. A page like the game's: bars 55,000 units away, each .3 in front of its shadow, alone and with a piece at 1/w 2.
 *    Without the rule the model must show the shadows on the bars.
 * 2. Random pages of 3 to 24 pieces, a few steps of a float apart or equal. Without the rule many must be wrong.
 * 3. Random pages with pieces the rule does not know (no texture), models and more pieces than it holds: no cell that was
 *    right becomes wrong, and where nothing moved the order is untouched.
 * 4. A picture of models alone: nothing is moved. The order always holds the same triangles.
 * 5. The renderer, which does not build on the PC: its source calls the rule and draws the moved polygons as translucent. */
#include "core/video/pvr_layers.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_n, g_bad;
#define CHECK(c, ...) do { g_n++; if (!(c)) { if (g_bad++ < 12) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)

static u32 g_rnd = 1;
static u32 rnd(u32 n) { g_rnd = g_rnd * 1664525u + 1013904223u; return (u32)(((u64)(g_rnd >> 4) * n) >> 28); }

/* ---- a picture ---- */
enum { GW = 40, GH = 30, MAXP = 100, MAXT = 400, ISP = 0xCA800000, TSP = 0x2089A4EB, ISP_BARE = 0xC8800000 };
static PvrPoly g_p[MAXP];
static PvrVert g_v[MAXT * 3];
static u32 g_tp[MAXT], g_o[MAXT];
static PvrFrame g_f = {.polys = g_p, .verts = g_v, .tri_poly = g_tp};
static u32 g_np;

static void clear(void) { g_np = 0; g_f.ntris = 0; }
static void tri(u32 k, f32 x0, f32 y0, f32 z0, f32 x1, f32 y1, f32 z1, f32 x2, f32 y2, f32 z2) {
    PvrVert *v = &g_v[k * 3];
    v[0].x = x0, v[0].y = y0, v[0].z = z0;
    v[1].x = x1, v[1].y = y1, v[1].z = z1;
    v[2].x = x2, v[2].y = y2, v[2].z = z2;
}
static void poly(u8 list, u32 isp, u32 nt) {
    PvrPoly *p = &g_p[g_np];
    memset(p, 0, sizeof *p);
    p->list = list;
    p->isp = isp;
    p->tsp = list == PVR_LIST_OPAQUE ? TSP : 0x9489A4EBu;
    for (u32 i = 0; i < nt; i++) g_tp[g_f.ntris++] = g_np;
    g_np++;
}
/* a flat piece from cell (x0, y0) to (x1, y1) */
static void piece(u8 list, u32 isp, int x0, int y0, int x1, int y1, f32 z) {
    const u32 t = g_f.ntris;
    poly(list, isp, 2);
    tri(t, (f32)x0, (f32)y0, z, (f32)x1, (f32)y0, z, (f32)x0, (f32)y1, z);
    tri(t + 1, (f32)x1, (f32)y0, z, (f32)x0, (f32)y1, z, (f32)x1, (f32)y1, z);
}
/* the draw order as the TA makes it: opaque as it came, translucent from the farthest */
static void order(u32 cnt[3]) {
    u32 n = 0;
    cnt[1] = 0;
    for (u32 t = 0; t < g_f.ntris; t++)
        if (g_p[g_tp[t]].list == PVR_LIST_OPAQUE) g_o[n++] = t;
    cnt[0] = n;
    for (u32 t = 0; t < g_f.ntris; t++) {
        if (g_p[g_tp[t]].list != PVR_LIST_TRANS) continue;
        const PvrVert *v = &g_v[t * 3];
        const double key = (double)v[0].z + v[1].z + v[2].z;
        u32 k = n++;
        for (; k > cnt[0]; k--) {
            const PvrVert *w = &g_v[g_o[k - 1] * 3];
            if ((double)w[0].z + w[1].z + w[2].z <= key) break;
            g_o[k] = g_o[k - 1];
        }
        g_o[k] = t;
    }
    cnt[2] = n - cnt[0];
}

/* ---- the two chips ---- */
enum { DC, ROUND, CUT, EMU, NCHIP };
static const char *const k_chip[NCHIP] = {"the Dreamcast", "the chip, rounding", "the chip, cutting", "an emulator"};
static double num(int chip, double v) {
    if (chip == EMU) return (float)v;
    if (v == 0) return 0;
    int e;
    const double s = frexp(v, &e) * 131072.0;
    return ldexp((chip == CUT ? trunc(s) : nearbyint(s)) / 131072.0, e);
}
static f32 g_zmin, g_zscale;
static void range(void) { /* pvr_c3d.c rj_uniforms; the background lies farther than all */
    f32 lo = 1e-6f, hi = 1e-6f;
    for (u32 i = 0; i < g_f.ntris * 3; i++) {
        if (g_v[i].z < lo) lo = g_v[i].z;
        if (g_v[i].z > hi) hi = g_v[i].z;
    }
    g_zmin = lo;
    g_zscale = 0.98f / (hi - lo);
}
static double depth(int chip, double z) {
    if (chip == DC) return z;
    const double d = num(chip, num(chip, g_zscale) * num(chip, num(chip, -g_zmin) + num(chip, z)));
    return d < 0 ? 0 : d > 1 ? 1 : d;
}

/* the picture: per cell a number that tells what is drawn there and in which order */
static void draw(int chip, const u32 *od, u32 n, const u32 *moved, u32 nm, u32 *out) {
    static double zb[GW * GH];
    for (int i = 0; i < GW * GH; i++) zb[i] = 0, out[i] = 0;
    for (u32 k = 0; k < n; k++) {
        const u32 t = od[k], pi = g_tp[t];
        const int trans = g_p[pi].list == PVR_LIST_TRANS, late = trans || pvr_layers_moved(moved, nm, pi);
        const PvrVert *v = &g_v[t * 3];
        const double ar = ((double)v[1].x - v[0].x) * ((double)v[2].y - v[0].y) - ((double)v[2].x - v[0].x) * ((double)v[1].y - v[0].y);
        if (ar == 0) continue;
        const double d0 = depth(chip, v[0].z), d1 = depth(chip, v[1].z), d2 = depth(chip, v[2].z);
        for (int i = 0; i < GW * GH; i++) {
            const double x = i % GW + .5, y = i / GW + .47;
            const double a = ((v[1].x - x) * (v[2].y - y) - (v[2].x - x) * (v[1].y - y)) / ar;
            const double b = ((v[2].x - x) * (v[0].y - y) - (v[0].x - x) * (v[2].y - y)) / ar, c = 1 - a - b;
            if (a < 0 || b < 0 || c < 0) continue;
            double d = d0 == d1 && d1 == d2 ? d0 : a * d0 + b * d1 + c * d2;
            if (chip != DC) {
                if (late) d = d * (1.0 + 1.0 / 16384) + 4.0 / 16777216; /* config tnear */
                d = floor((d > 1 ? 1 : d) * 16777215.0);
            }
            if (!(d >= zb[i])) continue;
            /* translucent: over what is there; opaque: instead of it */
            out[i] = (trans ? out[i] * 1000003u : 0) + pi + 1;
            if (!late) zb[i] = d;
        }
    }
}

static u32 g_od[MAXT]; /* the last picture's order with the rule */

/* One picture with and without the rule. strict: every cell must be the Dreamcast's; else none may get worse. Adds the
 * number of cells that were wrong without it to *before (the rounding chip). Returns the pieces moved. */
static u32 picture(const char *what, u32 no, int strict, u32 *before) {
    static u32 want[GW * GH], old[GW * GH], got[GW * GH];
    u32 cnt[3], c2[3], *const od = g_od, moved[PVR_LAYERS_MAX], seen[MAXT] = {0};
    order(cnt);
    range();
    const u32 n = cnt[0] + cnt[1] + cnt[2];
    memcpy(od, g_o, sizeof g_od);
    memcpy(c2, cnt, sizeof c2);
    const u32 nm = pvr_layers_order(&g_f, g_zscale, od, c2, moved);
    int same = c2[0] + c2[1] + c2[2] == n && c2[1] == cnt[1];
    for (u32 i = 0; i < n; i++) seen[g_o[i]]++, seen[od[i] % MAXT]--;
    for (u32 i = 0; i < MAXT; i++) same &= seen[i] == 0;
    for (u32 i = 0; i < c2[0]; i++) same &= !pvr_layers_moved(moved, nm, g_tp[od[i]]);
    CHECK(same, "%s %u: the order lost a triangle, or its counts are wrong", what, no);
    if (!nm) CHECK(!memcmp(od, g_o, n * 4) && c2[0] == cnt[0], "%s %u: nothing moved, but another order", what, no);
    draw(DC, g_o, n, NULL, 0, want);
    for (int chip = ROUND; chip < NCHIP; chip++) {
        u32 bad = 0, worse = 0;
        draw(chip, g_o, n, NULL, 0, old);
        draw(chip, od, n, moved, nm, got);
        for (int i = 0; i < GW * GH; i++) {
            bad += got[i] != want[i];
            worse += got[i] != want[i] && old[i] == want[i];
            if (chip == ROUND) *before += old[i] != want[i];
        }
        CHECK(!(strict ? bad : worse), "%s %u (%s): %u cells are not the Dreamcast's, %u of them were before", what, no, k_chip[chip],
              bad, worse);
    }
    return nm;
}

/* ---- the pictures ---- */
static f32 up(f32 z, int steps) { /* that many steps of a float nearer */
    union { f32 f; u32 u; } x = {.f = z};
    x.u += (u32)steps;
    return x.f;
}

static void page(int near) {
    const f32 back = 1.0f / 56000.0f, shadow = 1.0f / 54992.0f, bar = 1.0f / 54991.7f, text = 1.0f / 54990.0f;
    clear();
    piece(PVR_LIST_OPAQUE, ISP, 0, 0, GW, GH, 1.0f / 60000.0f);
    for (int k = 0; k < 5; k++) piece(PVR_LIST_OPAQUE, ISP, 6, 3 + 5 * k, 30, 6 + 5 * k, bar);
    piece(PVR_LIST_TRANS, ISP, 3, 1, 36, 29, back);
    for (int k = 0; k < 5; k++) {
        piece(PVR_LIST_TRANS, ISP, 8, 4 + 5 * k, 20, 5 + 5 * k, text);
        piece(PVR_LIST_TRANS, ISP, 5, 2 + 5 * k, 31, 7 + 5 * k, shadow);
    }
    if (near) piece(PVR_LIST_TRANS, ISP, 30, 0, 39, 2, 2.0f);
}

/* kinds: 0 flat textured pieces only; 1 also bare ones and models */
static void random_page(int kinds, u32 most) {
    const u32 n = 3 + rnd(most - 2);
    const f32 z0 = 1.0f / (f32)(50 + rnd(60000));
    const int wide = (int)rnd(3); /* how far apart: a few steps, some hundred, some 10,000 */
    static const u32 k_step[3] = {1, 40, 3000};
    clear();
    for (u32 i = 0; i < n; i++) {
        const int x0 = (int)rnd(GW - 6), y0 = (int)rnd(GH - 5), x1 = x0 + 4 + (int)rnd((u32)(GW - x0 - 4) + 1), y1 = y0 + 3 + (int)rnd((u32)(GH - y0 - 3) + 1);
        const f32 z = up(z0, (int)(rnd(12) * k_step[wide]));
        const u8 list = rnd(2) ? PVR_LIST_TRANS : PVR_LIST_OPAQUE;
        const u32 k = kinds ? rnd(8) : 7;
        if (k == 0) {
            const u32 t = g_f.ntris;
            poly(list, ISP, 1);
            tri(t, (f32)x0, (f32)y0, up(z0, (int)rnd(20000)), (f32)x1, (f32)y0, up(z0, (int)rnd(20000)), (f32)x0, (f32)y1, up(z0, (int)rnd(20000)));
        } else {
            piece(list, k == 1 ? ISP_BARE : ISP, x0, y0, x1, y1, z);
        }
    }
    if (!rnd(4)) piece(PVR_LIST_TRANS, ISP, 0, 0, 5, 4, rnd(2) ? 2.0f : 0.0625f);
}

/* ---- the renderer's source, without blanks ---- */
static void check_source(const char *root) {
    char path[1024];
    snprintf(path, sizeof path, "%s/source/platform/3ds/pvr_c3d.c", root);
    FILE *f = fopen(path, "rb");
    CHECK(f, "cannot read %s", path);
    if (!f) return;
    char *s = calloc(1, 4u << 20), *o = s;
    for (int ch; (ch = fgetc(f)) != EOF && o < s + (4u << 20) - 1;)
        if (ch != ' ' && ch != '\n' && ch != '\r' && ch != '\t') *o++ = (char)ch;
    fclose(f);
    const char *const made = strstr(s, "if(j->order_here&&!ta_frame_order(f))"),
               *const call = strstr(s, "r->nlayers=pvr_layers_order(f,r->zscale,(u32*)f->order,cnt,r->layers);fo->n_opaque=cnt[0];fo->n_trans=cnt[2];"),
               *const range_ = strstr(s, "rj_uniforms(j,r);if(j->layers){"), *const loop = strstr(s, "if(UNLIKELY(cutting)){/*apairbuildwithcuts:");
    CHECK(made && range_ && call && loop && made < range_ && range_ < call && call < loop,
          "rj_build does not put the layers in order between the draw order and the batches");
    CHECK(strstr(s, "pvr_layers_moved(r->layers,r->nlayers,pi)){/*configlayers:asatranslucentone*/lp=*pp;lp.list=PVR_LIST_TRANS;pp=&lp;}"),
          "poly_batch does not draw a moved polygon as a translucent one");
    CHECK(strstr(s, "j->layers=g_cfg.layers&&!j->by_index;"), "a frame drawn by index has no vertices to look at");
    free(s);
}

int main(int argc, char **argv) {
    const u32 pics = argc > 2 ? (u32)atoi(argv[2]) : 40000;
    check_source(argc > 1 ? argv[1] : ".");
    u32 wrong[3] = {0}, moved = 0, held = 0;
    for (int near = 0; near < 2; near++) {
        u32 was = 0;
        page(near);
        const u32 nm = picture("the page", (u32)near, 1, &was);
        CHECK(nm == 5, "the page %d: %u of its 5 bars are moved", near, nm);
        u32 k = 0; /* triangles 2 to 11: as one batch */
        while (k < g_f.ntris - 10 && g_od[k] != 2) k++;
        for (u32 i = 0; i < 10; i++) CHECK(g_od[k + i] == 2 + i, "the page %d: the bars do not lie in one place in the order", near);
        CHECK(was == 5 * 24 * 3, "the page %d: without the rule the model shows a shadow on %u cells of the bars, not on all 360", near, was);
    }
    for (u32 i = 0; i < pics; i++) {
        const u32 w = wrong[1];
        random_page(0, 24);
        moved += picture("page", i, 1, &wrong[1]) != 0;
        wrong[0] += wrong[1] != w;
    }
    CHECK(wrong[0] > pics / 4, "without the rule only %u of %u random pages are wrong: the model does not see the fault", wrong[0], pics);
    for (u32 i = 0; i < pics; i++) {
        random_page(1, i % 8 ? 24 : 90);
        held += picture("mixed page", i, 0, &wrong[2]) == 0;
    }
    for (u32 i = 0; i < 200; i++) { /* models alone */
        u32 cnt[3], c2[3], od[MAXT], mv[PVR_LAYERS_MAX];
        clear();
        for (u32 k = 0; k < 60; k++) {
            const u32 t = g_f.ntris;
            poly(k % 5 ? PVR_LIST_OPAQUE : PVR_LIST_TRANS, ISP, 2);
            for (u32 q = 0; q < 2; q++)
                tri(t + q, (f32)rnd(GW), (f32)rnd(GH), 1.0f / (f32)(5 + rnd(900)), (f32)rnd(GW), (f32)rnd(GH), 1.0f / (f32)(1000 + rnd(900)), (f32)rnd(GW),
                    (f32)rnd(GH), 1.0f / (f32)(5 + rnd(900)));
        }
        order(cnt);
        range();
        memcpy(od, g_o, sizeof od);
        memcpy(c2, cnt, sizeof c2);
        CHECK(!pvr_layers_order(&g_f, g_zscale, od, c2, mv) && !memcmp(od, g_o, sizeof od) && !memcmp(c2, cnt, sizeof c2), "models %u: something moved", i);
    }
    printf("layers_check: %u pages of flat pieces, %u wrong without the rule, %u with pieces moved, none wrong; %u mixed ones, %u left alone, "
           "none worse; %d checks, %d failed\n", pics, wrong[0], moved, pics, held, g_n, g_bad);
    return g_bad != 0;
}
