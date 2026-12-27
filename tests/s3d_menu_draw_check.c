/* Stereo 3D in the game's menus, the words for the chip: the renderer's own loop for an eye of a pair (pvr_c3d.c
 * draw_batches_raw_s3d and what it calls, cut out by tests/cut_functions.py into s3d_menu_draw.inc) on made up batch
 * lists, its words read back by a model of the chip.
 *  - every draw of a menu picture has its class's vector and the placement widened by its class (pvr_s3d_wide), to the
 *    bit, and after the last word the chip holds citro3d's own values again (no shift, the plain placement), also when
 *    the loop stopped for lack of room;
 *  - a picture that is not of the menus never gets a word for the placement, and stops for lack of room at the same
 *    batch as ever (104 words a batch, 34 more for the soft pass, 8 for the end, 8 more with colofs);
 *  - no list, at no room, writes past its limit; the right eye's words are the left eye's.
 * tests/run.sh also runs copies of the loop with one fault each: every copy must fail. */
#include "core/video/pvr_s3d.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long g_n, g_bad;
#define CHECK(c, ...) do { g_n++; if (!(c)) { if (g_bad++ < 12) { printf("  "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* ---- what the loop reads (pvr_c3d.c, citro3d), as far as it reads it ---- */
#ifndef UNLIKELY
#define UNLIKELY(x) (x)
#endif
#define GPUCMD_HEADER(inc, mask, reg) (((u32)(inc) << 31) | (((u32)(mask) & 0xF) << 16) | ((u32)(reg) & 0x3FF))
enum { /* the registers' numbers do not matter here, only that they differ (five in a row for the texenv and the texture) */
    GPUREG_TEXUNIT_CONFIG = 0x80, GPUREG_TEXUNIT0_BORDER_COLOR = 0x81, GPUREG_TEXUNIT0_TYPE = 0x8E, GPUREG_TEXENV0_SOURCE = 0xC0,
    GPUREG_TEXENV1_SOURCE = 0xC8, GPUREG_TEXENV2_SOURCE = 0xD0, GPUREG_TEXENV3_SOURCE = 0xD8, GPUREG_TEXUNIT2_BORDER_COLOR = 0x99,
    GPUREG_TEXUNIT2_TYPE = 0x9E, GPUREG_BLEND_FUNC = 0x101, GPUREG_FRAGOP_ALPHA_TEST = 0x104,
    GPUREG_DEPTH_COLOR_MASK = 0x107, GPUREG_DEPTHMAP_SCALE = 0x4D, GPUREG_ATTRIBBUFFER0_OFFSET = 0x203, GPUREG_INDEXBUFFER_CONFIG = 0x227,
    GPUREG_NUMVERTICES = 0x228, GPUREG_GEOSTAGE_CONFIG = 0x229, GPUREG_VERTEX_OFFSET = 0x22A, GPUREG_DRAWELEMENTS = 0x22F,
    GPUREG_VTX_FUNC = 0x231, GPUREG_START_DRAW_FUNC0 = 0x245, GPUREG_GEOSTAGE_CONFIG2 = 0x253, GPUREG_PRIMITIVE_CONFIG = 0x25E,
    GPUREG_RESTART_PRIMITIVE = 0x25F, GPUREG_VSH_FLOATUNIFORM_CONFIG = 0x2C0, GPUREG_VSH_FLOATUNIFORM_DATA = 0x2C1
};
typedef struct { float w, z, y, x; } C3D_FVec;
static C3D_FVec FVec4_New(float x, float y, float z, float w) { C3D_FVec v = {w, z, y, x}; return v; }
typedef struct { u32 a, b, c, color, d; } C3D_TexEnv;
typedef struct { C3D_TexEnv e[3]; } TexEnvSet;
typedef struct Tex { u32 id, pa3; struct { u32 border, dim, param, fmt, maxLevel; } tex; } Tex;
typedef struct Batch {
    u32 first, count, tsp;
    u8 list, s3d, cut, s3dv, mk;
    s16 flat_lod;
    Tex *tex;
    u32 base, depth, alpha, blend, texenv;
} Batch;
enum { S3DV_PIECES = 1, S3DV_PARENTS = 2 };
#define CUT_SOFT_ALPHA 0x8041u
static struct { int tnear, tcut; } g_cfg = {1, 1};
static struct { u32 dropped; } g_st;
static struct { u32 *s0, *s1; int list; u32 cmp_pairs, cmp_bad; } g_s3e;
static Batch g_batches[600];
static u32 g_nbatches, g_fog_color = 0x112233, g_s3d_stop, g_hw_frame, *g_s3d_left_lim;
static int g_s3d_eye, g_s3d_menus_job, g_top_x0, g_top_w = 400;
static int g_unif_xform = 3, g_unif_kpos = 4, g_unif_stereo = 9;
static float g_xform[4], g_s3d_vec[PVR_S3D_NCLASS][4];
static u32 g_tnear_scale = 0x7E0001, g_tnear_offset = 0x7E0002;
static u32 g_buf[70000], *gpuCmdBuf = g_buf, gpuCmdBufSize = 65000, gpuCmdBufOffset;
static TexEnvSet g_te[128];
static const TexEnvSet *texenv_get(u32 key) { return &g_te[key & 127]; }
static u32 tex_param(const Tex *t, u32 tsp) { return t->tex.param ^ tsp; }
static u32 tex_lod(const Tex *t, u32 tsp, s32 lod, int mk) { return t->tex.maxLevel + (tsp & 1) + (u32)lod + ((u32)mk << 8); }
static u32 cut_soft_depth(u32 d) { return d ^ 0x1F00u; }
static int cut_soft(const Batch *b) { return b->cut && g_cfg.tcut == 1; }
static void hwlog_printf(const char *f, ...) { (void)f; }
/* the offset colour's state (config colofs): its words belong to tests/ofs_rgb_check.c, here they take their room */
static struct { u32 border, dim, param, lodParam, fmt; void *data; } g_ramp_rg;
static C3D_TexEnv g_env_rg[2];
static int g_ofs_rgb;
#define UNITS_RGB(on) ((on) ? 7u : 3u)
static u32 osConvertVirtToPhys(const void *p) { return (u32)(uintptr_t)p; }
#include "s3d_menu_draw.inc"

/* ---- the chip: the words read back ---- */
typedef struct { float stereo[4], xform[4], kpos[4]; u32 count, first; } Draw;
static Draw g_d[2000];
static int g_nd, g_place;    /* draws, words' writes of the placement */
static float g_u[16][4];     /* the float uniforms */
static void chip(const u32 *p, const u32 *end) {
    u32 ureg = 0, uf32 = 0, first = 0, count = 0;
    g_nd = g_place = 0;
    while (p < end) {
        const u32 h = p[1], n = (h >> 20) & 0xFF, reg = h & 0x3FF;
        if (reg == GPUREG_VSH_FLOATUNIFORM_CONFIG) ureg = p[0] & 0xFF, uf32 = p[0] >> 31;
        else if (reg == GPUREG_VSH_FLOATUNIFORM_DATA) {
            CHECK(n == 3 && uf32 && ureg < 16, "a uniform's words");
            if (n == 3 && ureg < 16) {
                const u32 w[4] = {p[4], p[3], p[2], p[0]}; /* the chip takes w first */
                memcpy(g_u[ureg], w, sizeof w);
                g_place += (int)ureg == g_unif_xform || (int)ureg == g_unif_kpos;
            }
        } else if (reg == GPUREG_INDEXBUFFER_CONFIG) first = p[0];
        else if (reg == GPUREG_NUMVERTICES) count = p[0];
        else if (reg == GPUREG_DRAWELEMENTS && g_nd < 2000) {
            Draw *d = &g_d[g_nd++];
            memcpy(d->stereo, g_u[g_unif_stereo], 16);
            memcpy(d->xform, g_u[g_unif_xform], 16);
            memcpy(d->kpos, g_u[g_unif_kpos], 16);
            d->count = count;
            d->first = first;
        }
        p += 2 + ((n + 1) & ~1u);
    }
    CHECK(p == end, "the words end inside a command");
}

static u32 g_seed = 1;
static u32 rnd(u32 n) { g_seed = g_seed * 1664525u + 1013904223u; return (g_seed >> 8) % n; }
static Tex g_tex[4];
static void batches(int menus) { /* a list; every batch may change everything */
    const int still = rnd(3) == 0;
    g_nbatches = 1 + rnd(rnd(2) ? 24 : 400);
    memset(g_batches, 0, sizeof g_batches);
    for (u32 i = 1; i < g_nbatches; i++) {
        Batch *b = &g_batches[i];
        if (still && i > 1 && rnd(4)) *b = b[-1];
        else {
            b->tsp = rnd(8);
            b->s3d = (u8)(menus ? rnd(PVR_S3D_NCLASS) : rnd(4));
            b->cut = rnd(5) == 0;
            b->s3dv = (u8)(menus ? 0 : rnd(12) < 2 ? 1 + rnd(2) : 0);
            b->flat_lod = (s16)rnd(3);
            b->mk = (u8)rnd(2);
            b->tex = rnd(4) ? &g_tex[rnd(4)] : NULL;
            b->base = rnd(3) * 100;
            b->depth = rnd(4), b->alpha = rnd(4), b->blend = rnd(4), b->texenv = rnd(128);
        }
        b->first = i * 1000;
        b->count = rnd(20) ? 3 * (1 + rnd(50)) : 0;
        b->list = i * 2 > g_nbatches ? PVR_LIST_TRANS : 0;
    }
}

/* one picture, both eyes, with room words for each */
static void picture(int menus, u32 room) {
    float cit[3][4] = {{0, 0, 0, 0}};
    pvr_s3d_vectors((f32)rnd(49) * 0.5f, +1, 20.0f, 0.0f, 1.0f, 0, g_s3d_vec);
    g_top_w = rnd(2) ? 400 : 320;
    g_top_x0 = (400 - g_top_w) / 2;
    g_xform[0] = -((float)g_top_w / 200.0f) / 640.0f, g_xform[1] = -2.0f / 480.0f, g_xform[2] = 0.7f, g_xform[3] = -0.01f;
    memcpy(cit[1], g_xform, 16);
    cit[2][0] = 1.0f, cit[2][1] = 1.0f - (float)g_top_x0 / 200.0f, cit[2][2] = 1e-6f, cit[2][3] = 1.0f / 765.0f;
    g_s3d_menus_job = menus;
    g_s3e.list = 2;
    g_s3e.cmp_bad = 0;
    g_s3d_stop = g_nbatches;
    gpuCmdBufOffset = 0;
    g_s3d_left_lim = g_buf + room;
    for (int eye = -1; eye <= 1; eye += 2) {
        const u32 at = gpuCmdBufOffset;
        memset(g_buf + at, 0xEE, (size_t)(room + 300) * 4);
        memcpy(g_u[g_unif_stereo], cit[0], 16), memcpy(g_u[g_unif_xform], cit[1], 16), memcpy(g_u[g_unif_kpos], cit[2], 16);
        g_s3d_eye = eye;
        draw_batches_raw_s3d(0x1000, 0x2000, 0x3000);
        const u32 n = gpuCmdBufOffset - at;
        CHECK(n <= room, "%u words in a room of %u (menus %d, eye %d)", n, room, menus, eye);
        chip(g_buf + at, g_buf + gpuCmdBufOffset);
        CHECK(!memcmp(g_u[g_unif_stereo], cit[0], 16), "the shift is not taken back (menus %d)", menus);
        CHECK(!memcmp(g_u[g_unif_xform], cit[1], 16) && !memcmp(g_u[g_unif_kpos], cit[2], 16), "the placement is not taken back");
        CHECK(menus || !g_place, "a picture that is not of the menus writes the placement %d times", g_place);
        int k = 0;
        for (u32 i = 1; i < g_s3d_stop; i++) {
            const Batch *b = &g_batches[i];
            if (!b->count || b->s3dv == S3DV_PARENTS) continue;
            for (int pass = 0; pass < (cut_soft(b) ? 2 : 1); pass++, k++) {
                if (k >= g_nd) break;
                const Draw *d = &g_d[k];
                const float *v = g_s3d_vec[b->s3d], w = pvr_s3d_wide(v, (f32)g_top_w);
                const float x = g_xform[0] * w, y = cit[2][1] * w;
                CHECK(d->count == b->count && d->first == ((0x2000 + b->first * 2) | 0x80000000u), "batch %u: another one is drawn", i);
                CHECK(!memcmp(d->stereo, v, 16), "batch %u: not its class's vector", i);
                CHECK(d->xform[0] == x && d->kpos[1] == y, "batch %u, class %u: placed by %g, %g, should be %g, %g", i, b->s3d,
                      (double)d->xform[0], (double)d->kpos[1], (double)x, (double)y);
                CHECK(!memcmp(d->xform + 1, cit[1] + 1, 12) && d->kpos[0] == 1.0f && !memcmp(d->kpos + 2, cit[2] + 2, 8),
                      "batch %u: the rest of the placement changed", i);
            }
        }
        CHECK(k == g_nd, "%d draws, should be %d", g_nd, k);
    }
    CHECK(!g_s3e.cmp_bad, "the right eye's words are not the left eye's");
}

/* A picture that is not of the menus stops where it did before the menus had layers: the rule of then on the words the
 * loop writes with room for all of them. */
static void same_stop(u32 room) {
    static u32 at[600];
    u32 want = g_nbatches;
    picture(0, 30000);
    /* where each batch's words begin: the loop alone up to it */
    for (u32 i = 1; i <= g_nbatches; i++) {
        const u32 keep = g_nbatches;
        g_nbatches = i;
        g_s3d_eye = -1, g_s3d_stop = i, gpuCmdBufOffset = 0, g_s3d_left_lim = g_buf + 30000;
        draw_batches_raw_s3d(0x1000, 0x2000, 0x3000);
        at[i] = gpuCmdBufOffset - (g_ofs_rgb ? 16 : 8);
        g_nbatches = keep;
    }
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (!b->count || b->s3dv == S3DV_PARENTS) continue;
        if (at[i] + (cut_soft(b) ? 138 : 104) + (g_ofs_rgb ? 16 : 8) > room) { want = i; break; }
    }
    g_s3d_eye = -1, g_s3d_stop = g_nbatches, gpuCmdBufOffset = 0, g_s3d_left_lim = g_buf + room;
    draw_batches_raw_s3d(0x1000, 0x2000, 0x3000);
    CHECK(g_s3d_stop == want, "with %u words of room a stage's picture stops at batch %u, should be %u", room, g_s3d_stop, want);
}

int main(void) {
    for (u32 i = 0; i < sizeof g_te / 4; i++) ((u32 *)g_te)[i] = i;
    for (u32 i = 0; i < sizeof g_tex / 4; i++) ((u32 *)g_tex)[i] = i * 77;
    for (int n = 0; n < 12000; n++) {
        const int menus = n & 1;
        batches(menus);
        g_ofs_rgb = (int)rnd(2);
        picture(menus, rnd(3) ? 30000 : 120 + rnd(3000));
    }
    /* the tightest case: every batch changes everything, at every room */
    for (int n = 0; n < 800; n++) {
        batches(1);
        for (u32 i = 1; i < g_nbatches; i++) {
            Batch *b = &g_batches[i];
            const u32 k = i & 1;
            b->count = 3, b->tex = &g_tex[k], b->depth = 5 + k, b->alpha = 5 + k, b->blend = 5 + k, b->base = k, b->texenv = k ? 0x3F : 0x40;
            b->s3d = (u8)(k ? PVR_S3D_M_BACK : PVR_S3D_M_PAGE);
            b->list = i > 1 ? PVR_LIST_TRANS : 0;
        }
        g_ofs_rgb = n & 1;
        picture(1, 100 + (u32)n / 2);
    }
    for (int n = 0; n < 1500; n++) {
        batches(0);
        if (g_nbatches > 60) g_nbatches = 60;
        g_ofs_rgb = n & 1;
        same_stop(120 + rnd(2000));
    }
    printf("s3d_menu_draw: %ld checks, %ld failed\n", g_n, g_bad);
    return g_bad != 0;
}
