/* The offset colour in its own red, green and blue (config colofs; docs/design/rendering.md, "The offset colour"): the
 * renderer's own code (pvr_c3d.c, which does not build on the PC: the ramps' making, the combiner's states and the five
 * loops that write a picture's batches, cut out by tests/ofs_rgb_check.py) on made up batch lists, the words read back by
 * a model of the chip: its registers, its three texture units and its combiner, dot by dot.
 *  - every draw adds the offset colour's own three parts, each to the step, though a ramp has a texel for five; nothing where a
 *    polygon has none; fog and shading are what they were;
 *  - a grey offset colour gives the very colour that colofs=0 gives;
 *  - with colofs=0 the words are those of the loops before this change, one by one;
 *  - after the last word the chip has what citro3d thinks it has (unit 2 off, stage 3 handing on), also when a loop
 *    stopped for lack of room, and no loop writes past its limit;
 *  - the chip reads a texture as it was at its last flush out of the processor's cache, and each of the two programs is
 *    made from its own file.
 * ofs_rgb_check.py also runs copies with one fault each: every copy must fail. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int16_t s16;
typedef int32_t s32;

static long g_n, g_bad;
#define CHECK(c, ...) do { g_n++; if (!(c)) { if (g_bad++ < 12) { printf("  "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* ---- the libraries, as far as the cut pieces use them (libctru's gpu/registers.h, gpu/enums.h; citro3d's texenv.h) ---- */
#define GPUCMD_HEADER(inc, mask, reg) (((u32)(inc) << 31) | (((u32)(mask) & 0xF) << 16) | ((u32)(reg) & 0x3FF))
enum {
    GPUREG_DEPTHMAP_SCALE = 0x4D, GPUREG_TEXUNIT_CONFIG = 0x80, GPUREG_TEXUNIT0_BORDER_COLOR = 0x81, GPUREG_TEXUNIT0_TYPE = 0x8E,
    GPUREG_TEXUNIT2_BORDER_COLOR = 0x99, GPUREG_TEXUNIT2_TYPE = 0x9E, GPUREG_TEXENV0_SOURCE = 0xC0, GPUREG_TEXENV1_SOURCE = 0xC8,
    GPUREG_TEXENV2_SOURCE = 0xD0, GPUREG_TEXENV3_SOURCE = 0xD8, GPUREG_BLEND_FUNC = 0x101, GPUREG_FRAGOP_ALPHA_TEST = 0x104,
    GPUREG_DEPTH_COLOR_MASK = 0x107, GPUREG_ATTRIBBUFFER0_OFFSET = 0x203, GPUREG_INDEXBUFFER_CONFIG = 0x227,
    GPUREG_NUMVERTICES = 0x228, GPUREG_GEOSTAGE_CONFIG = 0x229, GPUREG_VERTEX_OFFSET = 0x22A, GPUREG_DRAWELEMENTS = 0x22F,
    GPUREG_VTX_FUNC = 0x231, GPUREG_START_DRAW_FUNC0 = 0x245, GPUREG_GEOSTAGE_CONFIG2 = 0x253, GPUREG_PRIMITIVE_CONFIG = 0x25E,
    GPUREG_RESTART_PRIMITIVE = 0x25F, GPUREG_VSH_FLOATUNIFORM_CONFIG = 0x2C0, GPUREG_VSH_FLOATUNIFORM_DATA = 0x2C1
};
typedef enum { GPU_PRIMARY_COLOR = 0, GPU_TEXTURE0 = 3, GPU_TEXTURE1 = 4, GPU_TEXTURE2 = 5, GPU_CONSTANT = 14, GPU_PREVIOUS = 15 } GPU_TEVSRC;
enum { GPU_TEVOP_RGB_SRC_COLOR = 0, GPU_TEVOP_RGB_SRC_ALPHA = 2 };
enum { GPU_REPLACE = 0, GPU_MODULATE = 1, GPU_ADD = 2, GPU_INTERPOLATE = 4 };
enum { C3D_RGB = 1, C3D_Alpha = 2, C3D_Both = 3 };
enum { GPU_RGBA8 = 0, GPU_LINEAR = 1, GPU_CLAMP_TO_EDGE = 0, GPU_VERTEX_SHADER = 0 };
typedef struct {
    u16 srcRgb, srcAlpha;
    union { u32 opAll; struct { u32 opRgb : 12, opAlpha : 12; }; };
    u16 funcRgb, funcAlpha;
    u32 color;
    u16 scaleRgb, scaleAlpha;
} C3D_TexEnv;
_Static_assert(sizeof(C3D_TexEnv) == 20, "five registers");
static void C3D_TexEnvInit(C3D_TexEnv *e) {
    memset(e, 0, sizeof *e);
    e->srcRgb = e->srcAlpha = GPU_PREVIOUS;
    e->color = 0xFFFFFFFFu;
}
static void C3D_TexEnvSrc(C3D_TexEnv *e, int m, int a, int b, int c) {
    if (m & 1) e->srcRgb = (u16)(a | b << 4 | c << 8);
    if (m & 2) e->srcAlpha = (u16)(a | b << 4 | c << 8);
}
static void C3D_TexEnvOpRgb(C3D_TexEnv *e, int a, int b, int c) { e->opRgb = (u32)(a | b << 4 | c << 8); }
static void C3D_TexEnvFunc(C3D_TexEnv *e, int m, int f) {
    if (m & 1) e->funcRgb = (u16)f;
    if (m & 2) e->funcAlpha = (u16)f;
}
static void C3D_TexEnvColor(C3D_TexEnv *e, u32 c) { e->color = c; }
typedef struct { void *data; u32 fmt, dim, param, border, lodParam; u32 *seen; } C3D_Tex; /* seen: what the chip reads */
static int g_tex_made, g_tex_left = 99; /* how many more there is memory for */
static int C3D_TexInit(C3D_Tex *t, u16 w, u16 h, int fmt) {
    if (!g_tex_left) return 0;
    g_tex_left--;
    t->data = malloc((size_t)w * h * 4), t->seen = (u32 *)malloc((size_t)w * h * 4);
    memset(t->seen, 0x5A, (size_t)w * h * 4);
    t->fmt = (u32)fmt, t->dim = h | (u32)w << 16, t->param = 0x100u * (u32)++g_tex_made, t->border = 0, t->lodParam = 0;
    return 1;
}
static void C3D_TexDelete(C3D_Tex *t) { free(t->data), free(t->seen), g_tex_left++; }
static void C3D_TexSetFilter(C3D_Tex *t, int a, int b) { t->param |= (u32)(a | b << 1); }
static void C3D_TexSetWrap(C3D_Tex *t, int a, int b) { t->param |= (u32)(a | b << 1) << 4; }
static void c3d_flush_tex(C3D_Tex *t) { memcpy(t->seen, t->data, (size_t)(t->dim >> 16) * (t->dim & 0xFFFF) * 4); }
static u32 osConvertVirtToPhys(const void *p) { return (u32)(uintptr_t)p; }
typedef struct { int numDVLE; int *DVLE; } DVLB_s;
typedef struct { void *vertexShader; int k; } shaderProgram_s;
static int g_dvle[2]; /* the program for one eye, the one for a pair */
static DVLB_s g_dvlb1[2] = {{1, &g_dvle[0]}, {1, &g_dvle[1]}};
static u32 pvr_gpu_rgb_shbin[1], pvr_gpu3d_rgb_shbin[1];
enum { pvr_gpu_rgb_shbin_size = 4, pvr_gpu3d_rgb_shbin_size = 4 };
static int g_move_uniform; /* a program whose uniforms are elsewhere */
static DVLB_s *DVLB_ParseFile(u32 *p, u32 n) { (void)n; return &g_dvlb1[p == pvr_gpu3d_rgb_shbin]; }
static void DVLB_Free(DVLB_s *d) { (void)d; }
static void shaderProgramInit(shaderProgram_s *p) { memset(p, 0, sizeof *p); }
static void shaderProgramSetVsh(shaderProgram_s *p, void *d) { p->vertexShader = d; }
static void shaderProgramFree(shaderProgram_s *p) { (void)p; }
static int shaderInstanceGetUniformLocation(void *v, const char *name) {
    static const char *const k[7] = {"xform", "kpos", "fogp", "octv", "fogt", "stereo", "eye"};
    static const int at[7] = {3, 4, 5, 6, 14, 9, 10};
    for (int i = 0; i < (v == &g_dvle[1] ? 7 : 5); i++) if (!strcmp(name, k[i])) return at[i] + (g_move_uniform == i + 1);
    return -1;
}

/* ---- the renderer, as far as the cut pieces read it ---- */
#define PVR_RAW_CMDS 1
#define PVR_LIST_OPAQUE 0
#define PVR_LIST_TRANS 2
#define UNLIKELY(x) (x)
#define TA_ARENA_STRIDE 32
enum { PVR_S3D_SCREEN = 0, PVR_S3D_NCLASS = 24, S3DV_PIECES = 1, S3DV_PARENTS = 2 };
enum { AB_BASE, AB_NOMIP, AB_FOG_OFF, AB_OFS_OFF, AB_RAMP_OFF, AB_OPAQUE_ONLY, AB_TRANS_ONLY, AB_TEX8, AB_NEAREST, AB_NTH2, AB_RESTATE,
       AB_RETEX, AB_NOCACHECLR, AB_N };
#define CUT_SOFT_ALPHA 0x8041u
typedef struct { float x, y, z, u, v; u32 col, ofs; } PvrVert;
typedef struct { float w, z, y, x; } C3D_FVec;
static C3D_FVec FVec4_New(float x, float y, float z, float w) { C3D_FVec v = {w, z, y, x}; return v; }
typedef struct Tex { u32 id, pa3; struct { u32 border, dim, param, fmt, maxLevel; } tex; } Tex;
typedef struct Batch {
    u32 first, count, tsp;
    u8 list, s3d, cut, s3dv, mk, src;
    s16 flat_lod;
    Tex *tex;
    u32 base, depth, alpha, blend, texenv;
} Batch;
static struct { int tnear, tcut, colofs; } g_cfg = {1, 1, 1};
static struct { u32 dropped; } g_st;
static struct { u32 *s0, *s1; int list; u32 cmp_pairs, cmp_bad; } g_s3e;
static struct { int knob; } g_ab;
static Batch g_batches[400];
static u32 g_nbatches, g_fog_color, g_s3d_stop, g_hw_frame, *g_s3d_left_lim;
static int g_s3d_eye, g_s3d_menus_job, g_arena_word0, g_s3d_armed = 1;
static int g_unif_xform = 3, g_unif_kpos = 4, g_unif_fogp = 5, g_unif_octv = 6, g_unif_fogt = 14, g_unif_stereo = 9, g_unif_eye = 10;
static float g_xform[4], g_s3d_vec[PVR_S3D_NCLASS][4];
static float pvr_s3d_wide(const float *v, float w) { return 1.0f + v[3] / w; }
static int g_top_x0, g_top_w = 400;
static u32 g_tnear_scale = 0x7E0001, g_tnear_offset = 0x7E0002;
static u32 g_buf[70000], *gpuCmdBuf = g_buf, gpuCmdBufSize, gpuCmdBufOffset;
static Tex g_ab_t8;
static u32 tex_param(const Tex *t, u32 tsp) { return t->tex.param ^ tsp; }
static u32 tex_lod(const Tex *t, u32 tsp, s32 lod, int mk) { return t->tex.maxLevel + (tsp & 1) + (u32)lod + ((u32)mk << 8); }
static u32 cut_soft_depth(u32 d) { return d ^ 0x1F00u; }
static int cut_soft(const Batch *b) { return b->cut && g_cfg.tcut == 1; }
static void hwlog_printf(const char *f, ...) { (void)f; }
typedef struct TexEnvSet { C3D_TexEnv e[3]; u8 valid; } TexEnvSet;
static TexEnvSet g_texenv[128];
static C3D_Tex g_ramp, g_ramp_b, g_ramp_rg;
static int g_ramp_ok, g_rgb_ok, g_ofs_rgb;
static C3D_TexEnv g_env_rg[2];
static DVLB_s *g_dvlb_rgb[2];
static shaderProgram_s g_prog_rgb[2];
#define dc_log(...) ((void)0)
#include "ofs_rgb_new.inc"
static void ramp_of_before(void) {
#include "ofs_rgb_ramp.inc"
}
/* the loops of before: the four places with the words that stood there */
#define cmd_ofs_open() ((void)0)
#define cmd_ofs_close() ((void)0)
#define cmd_ofs(te, on) cmd_w5(GPUREG_TEXENV1_SOURCE, &(te)->e[1])
#define cmd_fog(te, on, fogc) do { C3D_TexEnv e2_ = (te)->e[2]; if (on) e2_.color = (fogc); cmd_w5(GPUREG_TEXENV2_SOURCE, &e2_); } while (0)
#define draw_batches_raw before_raw
#define draw_batches_raw_idx before_raw_idx
#define draw_batches_raw_parents before_raw_parents
#define draw_batches_raw_s3d before_raw_s3d
#define draw_batches_raw_ab before_raw_ab
#include "ofs_rgb_loops.inc"
#undef cmd_ofs_open
#undef cmd_ofs_close
#undef cmd_ofs
#undef cmd_fog
#undef draw_batches_raw
#undef draw_batches_raw_idx
#undef draw_batches_raw_parents
#undef draw_batches_raw_s3d
#undef draw_batches_raw_ab
enum { LOOPS = 5 };
static const char *const k_loop[LOOPS] = {"plain", "by index", "whole parents", "3D", "measuring"};
static void loop(int which, int before) {
    switch (which) {
    case 0: before ? before_raw(0x1000, 0x2000) : draw_batches_raw(0x1000, 0x2000); break;
    case 1: before ? before_raw_idx(0x1000, 0x9000, 0x2000) : draw_batches_raw_idx(0x1000, 0x9000, 0x2000); break;
    case 2: before ? before_raw_parents(0x1000, 0x2000) : draw_batches_raw_parents(0x1000, 0x2000); break;
    case 3: before ? before_raw_s3d(0x1000, 0x2000, 0x3000) : draw_batches_raw_s3d(0x1000, 0x2000, 0x3000); break;
    default: before ? before_raw_ab(0x1000, 0x2000) : draw_batches_raw_ab(0x1000, 0x2000); break;
    }
}

/* ---- the chip: its registers and its combiner ---- */
static u32 g_reg[0x400];
typedef struct { int c[4]; } Col; /* r g b a, 0 to 255 */
/* a dot: what the vertex program and the other units give it */
typedef struct { Col prim, tex0; int ofs[3]; float fog; } Dot;
static float at(int part) { return (float)part / 320.0f + 1.0f / 128.0f; } /* the *_rgb.v.pica's place of a part on its ramp */
static int texel(const C3D_Tex *t, int x, int y, int ch) { /* row y from the texture's v = 0; channel r g b a */
    const int w = (int)(t->dim >> 16), h = (int)(t->dim & 0xFFFF);
    x = x < 0 ? 0 : x >= w ? w - 1 : x, y = y < 0 ? 0 : y >= h ? h - 1 : y;
    return (int)(t->seen[tile_offset((u32)x, (u32)y, (u32)w, (u32)h)] >> (24 - 8 * ch) & 0xFF);
}
static Col sample(const C3D_Tex *t, float u, float v) { /* linear, clamped: the row y of tile_offset is at v = (y + .5) / h */
    const float x = u * (float)(t->dim >> 16) - 0.5f, y = v * (float)(t->dim & 0xFFFF) - 0.5f;
    const int xi = (int)(x + 1.0f) - 1, yi = (int)(y + 1.0f) - 1;
    const float fx = x - (float)xi, fy = y - (float)yi;
    Col o;
    for (int c = 0; c < 4; c++) {
        const float a = (float)texel(t, xi, yi, c) * (1 - fx) + (float)texel(t, xi + 1, yi, c) * fx;
        const float b = (float)texel(t, xi, yi + 1, c) * (1 - fx) + (float)texel(t, xi + 1, yi + 1, c) * fx;
        o.c[c] = (int)(a * (1 - fy) + b * fy + 0.5f);
    }
    return o;
}
static int mix(int a, int b, int c) { return (a * c + b * (255 - c) + 127) / 255; }
static int part(int func, int a, int b, int c) {
    switch (func) {
    case GPU_REPLACE: return a;
    case GPU_MODULATE: return (a * b + 127) / 255;
    case GPU_ADD: return a + b > 255 ? 255 : a + b;
    case GPU_INTERPOLATE: return mix(a, b, c);
    }
    CHECK(0, "the combiner's function %d", func);
    return 0;
}
/* the colour of a dot by the registers as they are; rgb: the picture's program and unit 1's ramp are colofs's */
static Col combine(const Dot *d, int rgb) {
    const u32 units = g_reg[GPUREG_TEXUNIT_CONFIG] & 7;
    const float grey = (float)(d->ofs[0] + d->ofs[1] + d->ofs[2]) / 765.0f;
    Col prev = {{0, 0, 0, 0}}, unit[3] = {d->tex0, {{0, 0, 0, 0}}, {{0, 0, 0, 0}}};
    if (units & 2) unit[1] = rgb ? sample(&g_ramp_b, at(d->ofs[2]), d->fog) : sample(&g_ramp, grey, d->fog);
    if (units & 4) {
        const u32 *u2 = &g_reg[GPUREG_TEXUNIT2_BORDER_COLOR];
        CHECK(rgb && u2[0] == g_ramp_rg.border && u2[1] == g_ramp_rg.dim && u2[2] == g_ramp_rg.param && u2[3] == g_ramp_rg.lodParam &&
              u2[4] == osConvertVirtToPhys(g_ramp_rg.data) >> 3 && u2[5] == g_ramp_rg.fmt, "unit 2 is on without its ramp");
        CHECK(!(g_reg[GPUREG_TEXUNIT_CONFIG] >> 13 & 1), "unit 2 takes unit 1's coordinates");
        unit[2] = sample(&g_ramp_rg, at(d->ofs[0]), at(d->ofs[1]));
    }
    for (int s = 0; s < 4; s++) {
        C3D_TexEnv e;
        Col in[3], out;
        memcpy(&e, &g_reg[GPUREG_TEXENV0_SOURCE + 8 * s], sizeof e);
        for (int k = 0; k < 3; k++) {
            const int src[2] = {e.srcRgb >> (4 * k) & 15, e.srcAlpha >> (4 * k) & 15}, op = e.opRgb >> (4 * k) & 15;
            Col v[2];
            for (int a = 0; a < 2; a++) {
                switch (src[a]) {
                case GPU_PRIMARY_COLOR: v[a] = d->prim; break;
                case GPU_TEXTURE0: case GPU_TEXTURE1: case GPU_TEXTURE2:
                    v[a] = unit[src[a] - GPU_TEXTURE0];
                    CHECK(units >> (src[a] - GPU_TEXTURE0) & 1, "stage %d reads the texture unit %d, which is off", s, src[a] - GPU_TEXTURE0);
                    break;
                case GPU_CONSTANT: for (int c = 0; c < 4; c++) v[a].c[c] = (int)(e.color >> (8 * c) & 0xFF); break;
                case GPU_PREVIOUS: v[a] = prev; break;
                default: CHECK(0, "stage %d reads the source %d", s, src[a]); v[a] = prev;
                }
            }
            for (int c = 0; c < 3; c++) in[k].c[c] = v[0].c[op == GPU_TEVOP_RGB_SRC_ALPHA ? 3 : c];
            in[k].c[3] = v[1].c[3];
        }
        for (int c = 0; c < 4; c++) out.c[c] = part(c < 3 ? e.funcRgb : e.funcAlpha, in[0].c[c], in[1].c[c], in[2].c[c]);
        prev = out;
    }
    return prev;
}
/* what it should be: the four ways of shading, each part of the offset colour (rgb) or the ramp of before, the fog */
static Col want(const Dot *d, u32 key, u32 fogc, int rgb) {
    const int tex = key & 1, shade = key >> 1 & 3, fog = key >> 5 & 1;
    const int ta = key & 8 ? 255 : d->tex0.c[3], va = key & 64 ? d->prim.c[3] : 255;
    const float grey = (float)(d->ofs[0] + d->ofs[1] + d->ofs[2]) / 765.0f;
    Col o;
    for (int c = 0; c < 3; c++) {
        const int t = d->tex0.c[c], p = d->prim.c[c];
        int v = !tex ? p : shade == 0 ? t : shade == 2 ? (key & 8 ? t : mix(t, p, ta)) : (t * p + 127) / 255;
        if (tex && (key & 16)) {
            v += rgb ? d->ofs[c] : sample(&g_ramp, grey, 0.0f).c[0];
            if (v > 255) v = 255;
        }
        o.c[c] = fog ? mix(v, (int)(fogc >> (8 * c) & 0xFF), sample(&g_ramp, 0.0f, d->fog).c[3]) : v;
    }
    o.c[3] = !tex ? va : shade < 2 ? ta : shade == 2 || (key & 8) ? va : (ta * va + 127) / 255;
    return o;
}

static u32 g_seed = 1;
static u32 rnd(u32 n) { g_seed = g_seed * 1664525u + 1013904223u; return (g_seed >> 8) % n; }
static Dot dot(int kind) { /* 0 any offset colour, 1 grey, 2 none */
    Dot d;
    for (int c = 0; c < 4; c++) d.prim.c[c] = (int)rnd(256), d.tex0.c[c] = (int)rnd(256);
    for (int c = 0; c < 3; c++) d.ofs[c] = kind == 2 ? 0 : kind == 1 && c ? d.ofs[0] : (int)(rnd(3) ? rnd(256) : 255 * rnd(2));
    d.fog = (float)rnd(1025) / 1024.0f;
    return d;
}

/* The words of a loop on the chip. The draws are the batches in their order (check: their colours); 0 = all is well. */
static void chip(const u32 *p, const u32 *end, int which, int rgb, u32 first_draw_of[], u32 nwant, const char *what) {
    u32 k = 0;
    while (p < end) {
        const u32 h = p[1], n = h >> 20 & 0xFF, reg = h & 0x3FF, mask = h >> 16 & 15, inc = h >> 31;
        for (u32 i = 0; i <= n; i++) {
            const u32 v = i ? p[1 + i] : p[0], r = inc ? reg + i : reg;
            for (int b = 0; b < 4; b++)
                if (mask >> b & 1) g_reg[r] = (g_reg[r] & ~(0xFFu << (8 * b))) | (v & 0xFFu << (8 * b));
            if (!rgb) CHECK(!(r >= 0x99 && r <= 0x9E) && !(r >= 0xD8 && r <= 0xDC) && (r != GPUREG_TEXUNIT_CONFIG || !(mask & 1) || which == 4),
                            "%s: with colofs=0 the register %X is written", what, r);
        }
        if (reg == GPUREG_DRAWELEMENTS) {
            CHECK(k < nwant, "%s: more draws than batches", what);
            if (k >= nwant) return;
            const Batch *b = &g_batches[first_draw_of[k++]];
            u32 key = b->texenv;
            if (which == 4) key &= g_ab.knob == AB_FOG_OFF ? ~32u : g_ab.knob == AB_OFS_OFF ? ~16u : g_ab.knob == AB_RAMP_OFF ? ~48u : ~0u;
            const u32 units = g_reg[GPUREG_TEXUNIT_CONFIG] & 7, on = which == 4 && g_ab.knob == AB_RAMP_OFF ? 1u : rgb && (key & 0x11) == 0x11 ? 7u : 3u;
            CHECK(units == on, "%s: batch key %02X: texture units %u, should be %u", what, key, units, on);
            for (int i = 0; i < 3; i++) {
                const Dot d = dot(i);
                const Col got = combine(&d, rgb), w = want(&d, key, 0xFF000000u | g_fog_color, rgb);
                CHECK(!memcmp(&got, &w, sizeof w), "%s: batch key %02X, offset %d %d %d: %d %d %d %d, should be %d %d %d %d", what, key, d.ofs[0],
                      d.ofs[1], d.ofs[2], got.c[0], got.c[1], got.c[2], got.c[3], w.c[0], w.c[1], w.c[2], w.c[3]);
                if (i && rgb) { /* a grey one, or none: colofs=0's very colour */
                    const Col old = want(&d, key, 0xFF000000u | g_fog_color, 0);
                    CHECK(!memcmp(&got, &old, sizeof old), "%s: batch key %02X: a grey offset colour is not what it was", what, key);
                }
            }
        }
        p += 2 + ((n + 1) & ~1u);
    }
    CHECK(p == end, "%s: the words end inside a command", what);
    CHECK(k == nwant, "%s: %u draws, should be %u", what, k, nwant);
}

static Tex g_tex[4];
static void batches(int all) { /* a list; all: every batch changes everything */
    const int still = rnd(3) == 0;
    g_nbatches = 1 + rnd(rnd(3) ? 20 : 200);
    memset(g_batches, 0, sizeof g_batches);
    for (u32 i = 1; i < g_nbatches; i++) {
        Batch *b = &g_batches[i];
        if (still && i > 1 && rnd(4)) *b = b[-1];
        else {
            b->tsp = rnd(8), b->s3d = (u8)rnd(PVR_S3D_NCLASS), b->cut = rnd(5) == 0;
            b->s3dv = (u8)(rnd(12) < 2 ? 1 + rnd(2) : 0), b->src = (u8)rnd(2);
            b->texenv = rnd(128);
            if (!(b->texenv & 1)) b->texenv &= 0x60; /* as texenv_key makes them */
            b->tex = b->texenv & 1 ? &g_tex[rnd(4)] : NULL;
            b->base = b->src ? 0 : rnd(3) * 100;
            b->depth = rnd(4), b->alpha = rnd(4), b->blend = rnd(4);
        }
        if (all) {
            const u32 k = i & 1;
            b->tex = &g_tex[k], b->depth = 5 + k, b->alpha = 5 + k, b->blend = 5 + k, b->base = k, b->texenv = k ? 0x3F : 0x41;
            b->s3d = (u8)k, b->s3dv = 0;
        }
        b->first = i * 1000;
        b->count = all || rnd(20) ? 3 * (1 + rnd(50)) : 0;
        b->list = (all ? i > 1 : i * 2 > g_nbatches) ? PVR_LIST_TRANS : PVR_LIST_OPAQUE;
    }
}

/* one list by one loop in a room of words: with colofs, without, and the loop of before */
static void picture(int which, u32 room, int all) {
    static u32 a[70000], draws[800];
    char what[80];
    g_fog_color = rnd(1 << 24);
    g_ab.knob = AB_NOMIP + (int)rnd(AB_N - 1);
    g_s3d_menus_job = all || rnd(2), g_s3d_eye = -1;
    for (int c = 0; c < PVR_S3D_NCLASS; c++)
        for (int k = 0; k < 4; k++) g_s3d_vec[c][k] = k < 3 || g_s3d_menus_job ? (float)rnd(100) : 0.0f;
    for (int mode = 0; mode < 3; mode++) { /* 1 with colofs, 0 without, 2 the loop of before */
        const int rgb = mode == 1;
        g_ofs_rgb = rgb;
        g_st.dropped = 0;
        gpuCmdBufOffset = 0;
        gpuCmdBufSize = which == 3 ? 65000 : room + 256; /* the loops with one eye keep 256 words for the frame's end */
        g_s3d_left_lim = g_buf + room;
        g_s3d_stop = g_nbatches;
        loop(which, mode == 2);
        const u32 n = gpuCmdBufOffset;
        snprintf(what, sizeof what, "%s loop, colofs=%d, room %u%s%d", k_loop[which], rgb, room, which == 4 ? ", knob " : ", menus ",
                 which == 4 ? g_ab.knob : g_s3d_menus_job);
        /* the end's 8 words come after the last batch: the loops with one eye have them in what they keep */
        CHECK(n <= room + (which != 3 && rgb ? 8u : 0u), "%s: %u words", what, n);
        if (mode == 2) {
            CHECK(n * 4 <= sizeof a && !memcmp(a, g_buf, n * 4) && a[n] == 0xEEEEEEEEu, "%s: the words are not those of before", what);
            break;
        }
        if (!rgb) {
            memcpy(a, g_buf, n * 4);
            a[n] = 0xEEEEEEEEu;
        }
        /* the batches that are drawn: up to the room's end, which the words themselves tell (the check of the count) */
        u32 nd = 0, seen = 0, nth = 0;
        for (const u32 *p = g_buf; p < g_buf + n; p += 2 + (((p[1] >> 20 & 0xFF) + 1) & ~1u)) seen += (p[1] & 0x3FF) == GPUREG_DRAWELEMENTS;
        for (u32 i = 1; i < g_nbatches && nd < seen; i++) {
            const Batch *b = &g_batches[i];
            if (!b->count || (which == 2 && b->s3dv == S3DV_PIECES) || (which == 3 && b->s3dv == S3DV_PARENTS)) continue;
            if (which == 4 && ((g_ab.knob == AB_OPAQUE_ONLY && b->list == PVR_LIST_TRANS) || (g_ab.knob == AB_TRANS_ONLY && b->list != PVR_LIST_TRANS) ||
                               (g_ab.knob == AB_NTH2 && (++nth & 1)))) continue;
            for (int s = 0; s < 1 + cut_soft(b); s++) draws[nd++] = i;
        }
        if (room > 60000) CHECK(!g_st.dropped, "%s: a triangle is left out", what);
        /* what citro3d has sent before the loop */
        memset(g_reg, 0xA5, sizeof g_reg);
        g_reg[GPUREG_TEXUNIT_CONFIG] = 0x1003;
        memcpy(&g_reg[GPUREG_TEXENV3_SOURCE], &g_env_rg[0], 20);
        chip(g_buf, g_buf + n, which, rgb, draws, nd, what);
        CHECK((g_reg[GPUREG_TEXUNIT_CONFIG] & 7) == (which == 4 && g_ab.knob == AB_RAMP_OFF && !rgb ? 1u : 3u), "%s: the units after it", what);
        CHECK(!memcmp(&g_reg[GPUREG_TEXENV3_SOURCE], &g_env_rg[0], 20), "%s: stage 3 after it does not hand on", what);
    }
}

int main(void) {
    for (u32 i = 0; i < sizeof g_tex / 4; i++) ((u32 *)g_tex)[i] = i * 77;
    ramp_of_before();
    CHECK(g_ramp_ok, "no ramp");
    for (int i = 1; i <= 7; i++) { /* a program with a uniform elsewhere is refused, and nothing of it stays */
        g_move_uniform = i;
        CHECK(ofs_rgb_make() != NULL, "a program whose uniform %d is elsewhere is taken", i);
        ofs_rgb_free();
        CHECK(!g_ramp_b.data && !g_ramp_rg.data && !g_dvlb_rgb[0] && !g_dvlb_rgb[1], "something stays after a refusal");
    }
    g_move_uniform = 0;
    for (int i = 0; i < 3; i++) { /* memory for none of the two ramps, for one, for both: what was made is given back */
        const int had = g_tex_left;
        const char *no;
        g_tex_left = i;
        no = ofs_rgb_make();
        CHECK((no == NULL) == (i == 2), "with memory for %d ramps: %s", i, no ? no : "made");
        ofs_rgb_free();
        CHECK(g_tex_left == i && !g_ramp_b.data && !g_ramp_rg.data, "with memory for %d ramps, %d afterwards", i, g_tex_left);
        g_tex_left = had;
    }
    const char *const why = ofs_rgb_make();
    CHECK(!why, "colofs refused: %s", why ? why : "");
    if (why) {
        printf("ofs_rgb: %ld checks, %ld failed\n", g_n, g_bad);
        return 1;
    }
    CHECK(g_prog_rgb[0].vertexShader == &g_dvle[0] && g_prog_rgb[1].vertexShader == &g_dvle[1], "a program from the other one's file");
    for (int x = 51; x < 64; x++) /* the filter may look a little past the place of 255 */
        CHECK(texel(&g_ramp_b, x, 9, 2) == 255 && texel(&g_ramp_rg, x, 9, 0) == 255 && texel(&g_ramp_rg, 9, x, 1) == 255, "texel %d is under 255", x);
    for (int n = 0; n < 6000; n++) {
        batches(0);
        picture(n % LOOPS, rnd(3) ? 65000 : 200 + rnd(3000), 0);
    }
    for (int n = 0; n < 1500; n++) { /* the tightest case: every batch changes everything, at every room */
        batches(1);
        picture(n % LOOPS, 150 + (u32)n / LOOPS, 1);
    }
    printf("ofs_rgb: %ld checks, %ld failed\n", g_n, g_bad);
    return g_bad != 0;
}
