/* Froggy turning on the bottom screen (Sand Hill, Big's stages): the loader, the decoder and the turn (froggy.h). */
#include "core/game/froggy.h"
#include "core/hw/hle.h" /* gd_read_file, gd_read_file_part, gd_quiet */
#include "core/hw/prs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FROG_PI 3.14159265358979f

u32 frog_fnv(const u8 *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

static u32 rd32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u16 rd16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static f32 rdf(const u8 *p) { return u2f(rd32(p)); }

/* ---- the model block: every read checked against it ---- */

typedef struct Blk { const u8 *d; u32 n; } Blk;

/* The bytes at guest address a, n of them, or NULL when any lies outside the block. */
static const u8 *at(const Blk *b, u32 a, u32 n) {
    if (a < FROG_BLOCK_ADDR) return NULL;
    u32 o = a - FROG_BLOCK_ADDR;
    if (o > b->n || n > b->n - o) return NULL;
    return b->d + o;
}

/* Ninja material flags (NJD_FLAG_*) */
#define NJ_CLAMP_V   0x00008000u
#define NJ_CLAMP_U   0x00010000u
#define NJ_FLIP_V    0x00020000u
#define NJ_FLIP_U    0x00040000u
#define NJ_ALPHA     0x00100000u
#define NJ_TEXTURE   0x00200000u
#define NJ_NOLIGHT   0x02000000u
/* object flags (NJD_EVAL_*) */
#define NJ_UNIT_POS  0x01u
#define NJ_UNIT_ANG  0x02u
#define NJ_UNIT_SCL  0x04u
#define NJ_HIDE      0x08u
#define NJ_BREAK     0x10u
#define NJ_ZXY       0x20u

#define MAX_NODES 64
#define MAX_DEPTH 24

typedef struct Tri { u16 v[3]; f32 uv[3][2]; u8 key; } Tri;
typedef struct Build {
    Froggy *f;
    Blk b;
    Tri *tris;
    u32 ntri, nodes;
    FrogGroup keys[FROG_MAX_GROUPS];
    u32 nkeys;
    char *why;
    u32 nwhy;
} Build;

static int fail(Build *B, const char *s, u32 a) {
    if (B->why && B->nwhy) snprintf(B->why, B->nwhy, "%s (at %08X)", s, (unsigned)a);
    return 0;
}

/* m = a * b, 3x4 affine (row-major 3x3, then the translation column) */
static void mul34(f32 *m, const f32 *a, const f32 *b) {
    f32 r[12];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j];
        r[i * 4 + 3] = a[i * 4] * b[3] + a[i * 4 + 1] * b[7] + a[i * 4 + 2] * b[11] + a[i * 4 + 3];
    }
    memcpy(m, r, sizeof r);
}

static void rot34(f32 *m, int axis, s32 bams) {
    f32 a = (f32)bams * (2.0f * FROG_PI / 65536.0f), c = cosf(a), s = sinf(a);
    memset(m, 0, 12 * sizeof(f32));
    m[0] = m[5] = m[10] = 1.0f;
    if (axis == 0) { m[5] = c; m[6] = -s; m[9] = s; m[10] = c; }
    else if (axis == 1) { m[0] = c; m[2] = s; m[8] = -s; m[10] = c; }
    else { m[0] = c; m[1] = -s; m[4] = s; m[5] = c; }
}

/* Two materials draw alike (field by field: the struct has padding). */
static int same_group(const FrogGroup *a, const FrogGroup *b) {
    return a->tex == b->tex && a->alpha == b->alpha && a->clamp_u == b->clamp_u && a->clamp_v == b->clamp_v &&
           a->flip_u == b->flip_u && a->flip_v == b->flip_v && a->lit == b->lit && a->col[0] == b->col[0] &&
           a->col[1] == b->col[1] && a->col[2] == b->col[2];
}

/* The group of a material (same texture, blending, wrap, light and colour share one). */
static int group_key(Build *B, u32 diff, u32 attr, u32 texid, u8 *key) {
    FrogGroup k;
    memset(&k, 0, sizeof k);
    k.tex = (attr & NJ_TEXTURE) ? (s8)texid : -1;
    k.alpha = (attr & NJ_ALPHA) != 0;
    k.clamp_u = (attr & NJ_CLAMP_U) != 0;
    k.clamp_v = (attr & NJ_CLAMP_V) != 0;
    k.flip_u = (attr & NJ_FLIP_U) != 0;
    k.flip_v = (attr & NJ_FLIP_V) != 0;
    k.lit = !(attr & NJ_NOLIGHT);
    k.col[0] = (f32)((diff >> 16) & 255) / 255.0f / FROG_NEUTRAL;
    k.col[1] = (f32)((diff >> 8) & 255) / 255.0f / FROG_NEUTRAL;
    k.col[2] = (f32)(diff & 255) / 255.0f / FROG_NEUTRAL;
    for (u32 i = 0; i < B->nkeys; i++)
        if (same_group(&B->keys[i], &k)) { *key = (u8)i; return 1; }
    if (B->nkeys >= FROG_MAX_GROUPS) return 0;
    B->keys[B->nkeys] = k;
    *key = (u8)B->nkeys++;
    return 1;
}

static int add_tri(Build *B, u32 vbase, const u16 *idx, const u8 *uvp, u32 np, u8 key) {
    if (idx[0] == idx[1] || idx[0] == idx[2] || idx[1] == idx[2]) return 1; /* degenerate: dropped */
    if (B->ntri * 3 + 3 > FROG_MAX_CORNERS) return fail(B, "too many triangles", 0);
    Tri *t = &B->tris[B->ntri++];
    for (int j = 0; j < 3; j++) {
        if (idx[j] >= np) return fail(B, "a corner names no point", 0);
        t->v[j] = (u16)(vbase + idx[j]);
        t->uv[j][0] = uvp ? (f32)(s16)rd16(uvp + 4 * j) / 256.0f : 0.0f;
        t->uv[j][1] = uvp ? (f32)(s16)rd16(uvp + 4 * j + 2) / 256.0f : 0.0f;
    }
    t->key = key;
    return 1;
}

static int model(Build *B, u32 a, const f32 *L) {
    const u8 *m = at(&B->b, a, 0x28);
    if (!m) return fail(B, "a model outside the block", a);
    u32 pts = rd32(m), nrm = rd32(m + 4), msh = rd32(m + 12), mat = rd32(m + 16);
    s32 np = (s32)rd32(m + 8);
    u32 nmsh = rd16(m + 20), nmat = rd16(m + 22);
    Froggy *f = B->f;
    if (np <= 0 || (u32)np > FROG_MAX_VERTS - f->nverts) return fail(B, "a point count out of range", a);
    const u8 *P = at(&B->b, pts, (u32)np * 12u), *N = nrm ? at(&B->b, nrm, (u32)np * 12u) : NULL;
    const u8 *M = at(&B->b, mat, nmat * 20u), *S = at(&B->b, msh, nmsh * 24u);
    if (!P || (nrm && !N) || (nmat && !M) || (nmsh && !S)) return fail(B, "a model's arrays outside the block", a);
    u32 vbase = f->nverts;
    for (s32 i = 0; i < np; i++) {
        f32 p[3] = {rdf(P + 12 * i), rdf(P + 12 * i + 4), rdf(P + 12 * i + 8)};
        f32 n[3] = {0.0f, 1.0f, 0.0f};
        if (N) { n[0] = rdf(N + 12 * i); n[1] = rdf(N + 12 * i + 4); n[2] = rdf(N + 12 * i + 8); }
        f32 *o = f->vpos[vbase + i], *on = f->vnrm[vbase + i];
        for (int r = 0; r < 3; r++) {
            o[r] = L[r * 4] * p[0] + L[r * 4 + 1] * p[1] + L[r * 4 + 2] * p[2] + L[r * 4 + 3];
            on[r] = L[r * 4] * n[0] + L[r * 4 + 1] * n[1] + L[r * 4 + 2] * n[2];
        }
        f32 l = sqrtf(on[0] * on[0] + on[1] * on[1] + on[2] * on[2]);
        if (!(l > 1e-6f) || !(l < 1e6f)) return fail(B, "a point or normal out of range", a);
        for (int r = 0; r < 3; r++) on[r] /= l;
        if (!(fabsf(o[0]) < 1e4f && fabsf(o[1]) < 1e4f && fabsf(o[2]) < 1e4f)) return fail(B, "a point out of range", a);
    }
    f->nverts += (u32)np;
    for (u32 s = 0; s < nmsh; s++) {
        const u8 *e = S + 24 * s;
        u32 tm = rd16(e), nm = rd16(e + 2), meshes = rd32(e + 4), vuv = rd32(e + 20);
        u32 typ = tm >> 14, mid = tm & 0x3FFFu;
        if (mid >= nmat) return fail(B, "a mesh names no material", a);
        const u8 *mt = M + 20 * mid;
        u32 diff = rd32(mt), attr = rd32(mt + 16), texid = rd32(mt + 12) & 0x1FFFu;
        if ((attr & NJ_TEXTURE) && (texid >= FROG_NTEX || !vuv)) return fail(B, "a texture out of range", a);
        u8 key;
        if (!group_key(B, diff, attr, texid, &key)) return fail(B, "too many materials", a);
        if (typ == 2) return fail(B, "an n-gon mesh (not used by this model)", a);
        u32 q = meshes, uvi = 0;
        for (u32 k = 0; k < nm; k++) {
            u16 idx[3];
            if (typ == 3) {
                const u8 *c = at(&B->b, q, 2);
                if (!c) return fail(B, "a strip outside the block", q);
                s16 cnt = (s16)rd16(c);
                u32 n = (u32)cnt & 0x7FFFu;
                int flip = cnt < 0;
                const u8 *ix = at(&B->b, q + 2, n * 2u);
                const u8 *uv = (attr & NJ_TEXTURE) ? at(&B->b, vuv + 4u * uvi, n * 4u) : NULL;
                if (!ix || ((attr & NJ_TEXTURE) && !uv)) return fail(B, "a strip outside the block", q);
                for (u32 j = 0; j + 2 < n; j++) {
                    int even = (j & 1) == 0;
                    static const u8 o0[3] = {0, 1, 2}, o1[3] = {1, 0, 2};
                    const u8 *o = even != flip ? o0 : o1;
                    u8 tuv[12];
                    for (int r = 0; r < 3; r++) {
                        idx[r] = rd16(ix + 2 * (j + o[r]));
                        if (uv) memcpy(tuv + 4 * r, uv + 4 * (j + o[r]), 4);
                    }
                    if (!add_tri(B, vbase, idx, uv ? tuv : NULL, (u32)np, key)) return 0;
                }
                q += 2 + n * 2u;
                uvi += n;
            } else { /* 0: triangles, 1: quads */
                u32 n = typ == 0 ? 3 : 4;
                const u8 *ix = at(&B->b, q, n * 2u);
                const u8 *uv = (attr & NJ_TEXTURE) ? at(&B->b, vuv + 4u * uvi, n * 4u) : NULL;
                if (!ix || ((attr & NJ_TEXTURE) && !uv)) return fail(B, "a polygon outside the block", q);
                static const u8 ord[2][3] = {{0, 1, 2}, {2, 1, 3}};
                for (u32 h = 0; h < (n == 3 ? 1u : 2u); h++) {
                    u8 tuv[12];
                    for (int r = 0; r < 3; r++) {
                        idx[r] = rd16(ix + 2 * ord[h][r]);
                        if (uv) memcpy(tuv + 4 * r, uv + 4 * ord[h][r], 4);
                    }
                    if (!add_tri(B, vbase, idx, uv ? tuv : NULL, (u32)np, key)) return 0;
                }
                q += n * 2u;
                uvi += n;
            }
        }
    }
    return 1;
}

static int walk(Build *B, u32 a, const f32 *M, int depth) {
    while (a) {
        if (depth > MAX_DEPTH || ++B->nodes > MAX_NODES) return fail(B, "too many nodes", a);
        const u8 *o = at(&B->b, a, 0x34);
        if (!o) return fail(B, "an object outside the block", a);
        u32 fl = rd32(o), mdl = rd32(o + 4), child = rd32(o + 44), sib = rd32(o + 48);
        f32 R[12], T[12];
        rot34(R, 0, 0); /* identity */
        if (!(fl & NJ_UNIT_ANG)) {
            s32 ax = (s32)rd32(o + 20), ay = (s32)rd32(o + 24), az = (s32)rd32(o + 28);
            f32 X[12], Y[12], Z[12];
            rot34(X, 0, ax);
            rot34(Y, 1, ay);
            rot34(Z, 2, az);
            if (fl & NJ_ZXY) { mul34(R, Z, X); mul34(R, R, Y); }
            else { mul34(R, X, Y); mul34(R, R, Z); }
        }
        if (!(fl & NJ_UNIT_SCL))
            for (int c = 0; c < 3; c++) {
                f32 s = rdf(o + 32 + 4 * c);
                if (!(fabsf(s) < 1e4f)) return fail(B, "a scale out of range", a);
                for (int r = 0; r < 3; r++) R[r * 4 + c] *= s;
            }
        if (!(fl & NJ_UNIT_POS))
            for (int r = 0; r < 3; r++) {
                R[r * 4 + 3] = rdf(o + 8 + 4 * r);
                if (!(fabsf(R[r * 4 + 3]) < 1e4f)) return fail(B, "a position out of range", a);
            }
        mul34(T, M, R);
        if (mdl && !(fl & NJ_HIDE) && !model(B, mdl, T)) return 0;
        if (child && !(fl & NJ_BREAK) && !walk(B, child, T, depth + 1)) return 0;
        a = sib;
    }
    return 1;
}

/* Texel (x, y) of a square twiddled texture: y's bits in the even, x's in the odd positions. */
static u32 twiddle(u32 x, u32 y) {
    u32 t = 0;
    for (u32 i = 0; i < 10; i++) t |= ((y >> i) & 1u) << (2 * i) | ((x >> i) & 1u) << (2 * i + 1);
    return t;
}

static int pvm(Build *B, const u8 *d, u32 n) {
    Froggy *f = B->f;
    if (n < 16 || memcmp(d, "PVMH", 4)) return fail(B, "the texture archive has no PVM header", 0);
    u32 q = 8 + rd32(d + 4), idx = 0;
    if (q > n) return fail(B, "the texture archive's header is too long", 0);
    while (idx < FROG_NTEX) {
        while (q + 16 <= n && memcmp(d + q, "PVRT", 4)) q++; /* GBIX entries and alignment */
        if (q + 16 > n) return fail(B, "the texture archive has fewer textures", idx);
        u32 size = rd32(d + q + 4), pf = d[q + 8], df = d[q + 9], w = rd16(d + q + 12), h = rd16(d + q + 14);
        if (size > n - q - 8 || size < 8) return fail(B, "a texture runs past the archive", idx);
        if (pf > 2 || (df != 1 && df != 2) || w != h || w < 8 || w > 256 || (w & (w - 1)) || 8 + w * h * 2 > size)
            return fail(B, "a texture of an unexpected kind", idx);
        const u8 *top = d + q + 8 + size - w * h * 2; /* the largest level is the last */
        FrogTex *t = &f->tex[idx];
        t->px = (u16 *)malloc((size_t)w * h * 2);
        if (!t->px) return fail(B, "out of memory", idx);
        t->w = (u16)w;
        t->h = (u16)h;
        t->fmt = (u8)pf;
        for (u32 y = 0; y < h; y++)
            for (u32 x = 0; x < w; x++) t->px[y * w + x] = rd16(top + 2 * twiddle(x, y));
        q += 8 + size;
        idx++;
    }
    return 1;
}

void froggy_free(Froggy *f) {
    if (!f) return;
    for (int i = 0; i < FROG_NTEX; i++) {
        free(f->tex[i].px);
        f->tex[i].px = NULL;
    }
}

int froggy_decode(const u8 *block, u32 nblock, const u8 *pvmd, u32 npvm, Froggy *f, char *why, u32 nwhy) {
    Build B;
    memset(&B, 0, sizeof B);
    memset(f, 0, sizeof *f);
    B.f = f;
    B.b.d = block;
    B.b.n = nblock;
    B.why = why;
    B.nwhy = nwhy;
    if (why && nwhy) why[0] = 0;
    B.tris = (Tri *)malloc(sizeof(Tri) * (FROG_MAX_CORNERS / 3));
    if (!B.tris) return fail(&B, "out of memory", 0);
    f32 I[12];
    rot34(I, 0, 0);
    int ok = walk(&B, FROG_ROOT, I, 0) && pvm(&B, pvmd, npvm);
    if (ok && !B.ntri) ok = fail(&B, "no triangles", 0);
    if (ok) {
        /* groups: the opaque ones first, each group's triangles in the order they came */
        u32 order[FROG_MAX_GROUPS], no = 0;
        for (int pass = 0; pass < 2; pass++)
            for (u32 k = 0; k < B.nkeys; k++)
                if (B.keys[k].alpha == pass) order[no++] = k;
        u32 c = 0;
        for (u32 gi = 0; gi < no; gi++) {
            FrogGroup g = B.keys[order[gi]];
            g.first = (u16)c;
            for (u32 t = 0; t < B.ntri; t++) {
                if (B.tris[t].key != order[gi]) continue;
                for (int j = 0; j < 3; j++) {
                    f->cvert[c] = B.tris[t].v[j];
                    f->cuv[c][0] = B.tris[t].uv[j][0];
                    f->cuv[c][1] = B.tris[t].uv[j][1];
                    c++;
                }
            }
            g.count = (u16)(c - g.first);
            if (g.count) f->g[f->ngroups++] = g;
        }
        f->ncorners = c;
        f->ntris = c / 3;
        /* the pivot: the middle of the corners' box along the body (x), across it (z) and in height (y), so that his
         * whole outline, tail to nose, is centred on the axis seen from the side and from the front (the model's own
         * origin lies in his chest, 29% of the way from the nose: turning about it, the long legs swung far out on
         * one side); the size */
        f32 lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (u32 i = 0; i < c; i++) {
            const f32 *p = f->vpos[f->cvert[i]];
            for (int r = 0; r < 3; r++) {
                if (p[r] < lo[r]) lo[r] = p[r];
                if (p[r] > hi[r]) hi[r] = p[r];
            }
        }
        for (int r = 0; r < 3; r++) f->pivot[r] = (lo[r] + hi[r]) * 0.5f;
        f->size = hi[0] - lo[0];
        if (hi[1] - lo[1] > f->size) f->size = hi[1] - lo[1];
        if (hi[2] - lo[2] > f->size) f->size = hi[2] - lo[2];
        for (u32 i = 0; i < c; i++) {
            const f32 *p = f->vpos[f->cvert[i]];
            f32 dx = p[0] - f->pivot[0], dy = p[1] - f->pivot[1], dz = p[2] - f->pivot[2];
            f32 r = sqrtf(dx * dx + dy * dy + dz * dz);
            if (r > f->radius) f->radius = r;
        }
        if (!(f->size > 1e-3f)) ok = fail(&B, "a model of no size", 0);
    }
    free(B.tris);
    if (!ok) froggy_free(f);
    return ok;
}

Froggy *froggy_load(char *why, u32 nwhy) {
    u8 *blk = NULL, *prs = NULL, *dec = NULL;
    u32 nprs = 0, m = 0;
    Froggy *f = NULL;
    char none[8];
    if (!why || !nwhy) {
        why = none;
        nwhy = sizeof none;
    }
    why[0] = 0;
    gd_quiet(1); /* not the game's reads: the disc counters stay as they were */
    int ok_blk = gd_read_file_part("/1ST_READ.BIN", FROG_BLOCK_ADDR - FROG_FILE_BASE, FROG_BLOCK_SIZE, &blk);
    int ok_prs = ok_blk && gd_read_file(FROG_PVM_PATH, &prs, &nprs);
    gd_quiet(0);
    u32 h = 0;
    if (!ok_blk) snprintf(why, nwhy, "the main program (1ST_READ.BIN) could not be read");
    else if ((h = frog_fnv(blk, FROG_BLOCK_SIZE)) != FROG_BLOCK_FNV)
        snprintf(why, nwhy, "the model's bytes differ from PAL v1.003's (hash %08X, expected %08X)", (unsigned)h,
                 (unsigned)FROG_BLOCK_FNV);
    else if (!ok_prs) snprintf(why, nwhy, "the texture file %s could not be read", FROG_PVM_PATH);
    else if (nprs > (1u << 20) || !(dec = (u8 *)malloc(FROG_PVM_SIZE + 64)))
        snprintf(why, nwhy, nprs > (1u << 20) ? "the texture file is too large" : "out of memory");
    else if ((m = prs_decompress(prs, nprs, dec, FROG_PVM_SIZE + 64)) != FROG_PVM_SIZE ||
             (h = frog_fnv(dec, m)) != FROG_PVM_FNV)
        snprintf(why, nwhy, "the textures differ from PAL v1.003's (%u bytes, hash %08X)", (unsigned)m,
                 (unsigned)frog_fnv(dec, m));
    else if (!(f = (Froggy *)malloc(sizeof *f))) snprintf(why, nwhy, "out of memory");
    else if (!froggy_decode(blk, FROG_BLOCK_SIZE, dec, m, f, why, nwhy)) {
        free(f);
        f = NULL;
    }
    free(blk);
    free(prs);
    free(dec);
    return f;
}

f32 froggy_angle(u64 ms) { return (f32)(ms % FROG_TURN_MS) * (2.0f * FROG_PI / (f32)FROG_TURN_MS); }

u32 froggy_step(u64 ms, u32 steps) { return steps ? (u32)((ms % FROG_TURN_MS) * steps / FROG_TURN_MS) : 0u; }

f32 froggy_step_angle(u64 ms, u32 steps) {
    return steps ? (f32)froggy_step(ms, steps) * (2.0f * FROG_PI / (f32)steps) : froggy_angle(ms);
}

int froggy_scene(s32 level, s32 act, s32 character) {
    if (level == FROG_LEVEL) return FROG_SAND_HILL;
    if (character != 7) return FROG_NONE;
    /* Big's action stages (warp_targets.c's rows with Big in the story) */
    if ((level == 1 && act == 2) || (level == 3 && act == 1) || (level == 8 && act == 3) || (level == 12 && act == 0))
        return FROG_BIG_STAGE;
    return FROG_NONE;
}

void froggy_place(int scene, f32 *cx, f32 *cy, f32 *size_px) {
    int big = scene == FROG_BIG_STAGE;
    *cx = big ? FROG_BIG_CX : FROG_CX;
    *cy = big ? FROG_BIG_CY : FROG_CY;
    *size_px = big ? FROG_BIG_SIZE_PX : FROG_SIZE_PX;
}

u32 froggy_transform(const Froggy *f, f32 angle, FrogVert *out) {
    return froggy_transform_at(f, angle, FROG_CX, FROG_CY, FROG_SIZE_PX, out);
}

u32 froggy_transform_at(const Froggy *f, f32 angle, f32 cx, f32 cy, f32 size_px, FrogVert *out) {
    /* view = tilt (about x) after the turn (about y) */
    const f32 t = FROG_TILT_DEG * (FROG_PI / 180.0f), ct = cosf(t), st = sinf(t), ca = cosf(angle), sa = sinf(angle);
    const f32 V[9] = {ca, 0.0f, sa, st * sa, ct, -st * ca, -ct * sa, st, ct * ca};
    f32 lx = FROG_LIGHT_X, ly = FROG_LIGHT_Y, lz = FROG_LIGHT_Z, ll = sqrtf(lx * lx + ly * ly + lz * lz);
    lx /= ll;
    ly /= ll;
    lz /= ll;
    const f32 s = size_px / f->size, D = FROG_CAM_DIST * f->size, rD = 1.0f / D;
    const f32 dz = 0.45f / (f->radius > 1e-6f ? f->radius : 1.0f);
    /* per point: clip position, screen position (for the facing), the light on both sides */
    static f32 cp[FROG_MAX_VERTS][4], sp[FROG_MAX_VERTS][2], sh[FROG_MAX_VERTS][2];
    for (u32 i = 0; i < f->nverts; i++) {
        f32 x = f->vpos[i][0] - f->pivot[0], y = f->vpos[i][1] - f->pivot[1], z = f->vpos[i][2] - f->pivot[2];
        f32 px = V[0] * x + V[1] * y + V[2] * z, py = V[3] * x + V[4] * y + V[5] * z, pz = V[6] * x + V[7] * y + V[8] * z;
        f32 w = (D - pz) * rD; /* the camera on +z, at D from the axis; w = 1 there */
        cp[i][0] = w * (1.0f - cy / 120.0f) + py * (s / 120.0f);
        cp[i][1] = w * (1.0f - cx / 160.0f) - px * (s / 160.0f);
        cp[i][2] = -(0.5f + pz * dz) * w;
        cp[i][3] = w;
        f32 rw = 1.0f / w;
        sp[i][0] = cx + px * s * rw;
        sp[i][1] = cy - py * s * rw;
        const f32 *n = f->vnrm[i];
        f32 nl = (V[0] * n[0] + V[1] * n[1] + V[2] * n[2]) * lx + (V[3] * n[0] + V[4] * n[1] + V[5] * n[2]) * ly +
                 (V[6] * n[0] + V[7] * n[1] + V[8] * n[2]) * lz;
        sh[i][0] = FROG_AMBIENT + FROG_DIFFUSE * (nl > 0.0f ? nl : 0.0f);
        sh[i][1] = FROG_AMBIENT + FROG_DIFFUSE * (nl < 0.0f ? -nl : 0.0f);
    }
    u32 o = 0;
    for (u32 gi = 0; gi < f->ngroups; gi++) {
        const FrogGroup *g = &f->g[gi];
        for (u32 c = g->first; c + 3 <= (u32)g->first + g->count; c += 3) {
            u32 a = f->cvert[c], b = f->cvert[c + 1], d = f->cvert[c + 2];
            /* seen from behind (the screen's winding): the other side is lit, as the mockup's double-sided look */
            f32 area = (sp[b][0] - sp[a][0]) * (sp[d][1] - sp[a][1]) - (sp[d][0] - sp[a][0]) * (sp[b][1] - sp[a][1]);
            int back = area > 0.0f;
            for (int j = 0; j < 3; j++) {
                u32 v = f->cvert[c + j];
                FrogVert *q = &out[o++];
                memcpy(q->pos, cp[v], sizeof q->pos);
                q->uv[0] = f->cuv[c + j][0];
                q->uv[1] = f->cuv[c + j][1];
                f32 k = (g->lit ? sh[v][back] : 1.0f) * 0.5f;
                for (int r = 0; r < 3; r++) {
                    f32 x = g->col[r] * k;
                    q->col[r] = x < 1.0f ? x : 1.0f;
                }
                q->col[3] = 1.0f;
            }
        }
    }
    return o;
}
