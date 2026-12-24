/* The proof of the stereo cut on census frames (research; never part of an app or of the runner).
 *
 * Reads kept census frames (.s3f, uncompressed, one after another, each preceded by its length as a u32; made by
 * tools/research/s3d_cutproof.py) and, for every frame and every look of a fixed list, runs the cutter
 * (source/core/video/pvr_s3d_cut.h) over the frame's WORLD triangles in draw order exactly as the 3DS job will,
 * then measures every triangle that is drawn (the pieces of a cut triangle, or the triangle whole) with the brute
 * check (tests/s3d_brute.h, written apart from the cutter: double precision, its own clipping) over the screen
 * widened by the largest shift. One line per frame and look:
 *   run field cat look S P Zc crossing selected cut pieces verts batches over err_before err_after fog_max fog_gt4
 *     cut_us ntris kind late seams seam_max eps_px
 * err_before: the largest error of the frame's triangles drawn whole (today's picture); err_after: with the cut;
 * both in px per eye at the full strength S, in screen pixels (the picture is WIDTH of them wide). fog_max: the largest change, in 1/255, of the
 * 3DS's per-vertex fog at a new vertex of a table-fogged polygon (the table at zl against the perspective mix of
 * the edge's ends, what the parent drew there); fog_gt4: new vertices where it is above 4/255. cut_us: the
 * cutter's own time on this PC (the counting pass, the mask and the cut, not the brute check), microseconds.
 * late: triangles eps would cut that the picture's raised threshold left whole; eps_px: the picture's threshold
 * (pvr_s3d_cut_plan_end; -1: nothing cut). seams: edges on the frame that one drawn WORLD triangle cut and another
 * drew whole (a T-junction crack; the per-triangle error cannot see it), seam_max: the widest, px per eye.
 *
 * usage: s3d_cutproof FRAMES.bin OUT.tsv RUN [STRENGTHS [WIDTH]]
 * STRENGTHS: the full strengths in px per eye, comma-separated (default 6,12, the stored proof's; the game's 3D cuts
 * every picture at 15, the slider's top: core/video/pvr_s3d.h PVR_S3D_S_MAX).
 * WIDTH: the picture's width on the 400-pixel screen, the 3DS job's s3d_topw (g_top_w): 400 stretched (the default),
 * 320 with Shape = 4:3. A strength is in pixels of the screen, so a 320-wide picture takes 1.25 times as many frame
 * pixels for it: the cut's rectangle and the errors grow by that much in frame pixels.
 * The classes are the 3DS's extended rule (pvr_s3d_class_ex: one class per tri_poly run from its first triangle,
 * the cursor change, the Game Instruction pages as menus, glow 0, FRONT as SCREEN without pop-out). */
#include "core/video/ta.h"
#include "core/video/pvr_s3d.h"
#include "core/video/pvr_s3d_cut.h"
#include "core/video/pvr_s3d_look.h"
#include "../../tests/s3d_brute.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void die(const char *m) { fprintf(stderr, "s3d_cutproof: %s\n", m); exit(2); }

/* a copy of core/video/ta.c's pvr_fog_table (the census tools' copy, tools/research/s3d_render.c) */
static f32 fog_table(const u32 *regs, f32 invw) {
#define REG(a) regs[((a) - 0x005F8000u) >> 2]
    u32 d = REG(0x005F80B8u);
    s32 e = (s8)(d & 0xFF);
    f32 dens = (f32)((d >> 8) & 0xFF) / 128.0f;
    while (e > 0) { dens *= 2.0f; e--; }
    while (e < 0) { dens *= 0.5f; e++; }
    f32 z = invw * dens;
    if (!(z >= 1.0f)) z = 1.0f;
    if (z > 255.9999f) z = 255.9999f;
    int ex = 0;
    f32 p = 1.0f;
    while (ex < 7 && z >= p * 2.0f) { p *= 2.0f; ex++; }
    f32 m = z * 16.0f / p - 16.0f;
    int mi = (int)m;
    if (mi > 15) mi = 15;
    f32 fr = m - (f32)mi;
    u32 entry = REG(0x005F8200u + (u32)(ex * 16 + mi) * 4);
    f32 hi = (f32)((entry >> 8) & 0xFF), lo = (f32)(entry & 0xFF);
    return (hi + (lo - hi) * fr) / 255.0f;
#undef REG
}

typedef struct Look { const char *name; int look; f32 pop, zc; } Look;
static const Look LOOKS[] = {
    {"A0", PVR_S3D_LOOK_A, 0.0f, 0}, {"A25", PVR_S3D_LOOK_A, 0.25f, 0}, {"A50", PVR_S3D_LOOK_A, 0.5f, 0},
    {"K0", PVR_S3D_LOOK_K, 0.0f, 0}, {"K25", PVR_S3D_LOOK_K, 0.25f, 0}, {"K50", PVR_S3D_LOOK_K, 0.5f, 0},
    {"E10", PVR_S3D_LOOK_E, 0.25f, 10}, {"E14", PVR_S3D_LOOK_E, 0.25f, 14}, {"E20", PVR_S3D_LOOK_E, 0.25f, 20},
    {"E28", PVR_S3D_LOOK_E, 0.25f, 28}, {"E40", PVR_S3D_LOOK_E, 0.25f, 40}, {"E56", PVR_S3D_LOOK_E, 0.25f, 56},
    {"E70", PVR_S3D_LOOK_E, 0.25f, 70}, {"E100", PVR_S3D_LOOK_E, 0.25f, 100}};
#define NLOOKS (int)(sizeof LOOKS / sizeof LOOKS[0])

static u8 *g_buf;
static size_t g_cap;

#define NS_MAX 16
static f32 g_s[NS_MAX] = {6.0f, 12.0f}; /* the strengths measured (argv[4]) */
static int g_ns = 2;
static f32 g_topw = 400.0f; /* the picture's width in screen pixels (argv[5]) */

/* The seam check: every edge of a drawn WORLD triangle that crosses the knee, keyed by the bits of its two ends
 * (either order). An edge that one drawn triangle cut and another drew whole is a T-junction: the cut side bends at
 * the knee, the whole side does not, and the sliver between them is as wide as the edge's error. It counts when the
 * crossing point is on the frame. */
typedef struct SeamSlot { u32 gen, key[6]; u8 state; double err, cx, cy; } SeamSlot;
static SeamSlot *g_seam;
static u32 g_seam_cap, g_seam_gen;
static void seam_reset(u32 ntri) {
    u32 want = 1024;
    while (want < ntri * 6u && want < (1u << 26)) want <<= 1;
    if (want > g_seam_cap) {
        free(g_seam);
        g_seam = (SeamSlot *)calloc(want, sizeof *g_seam);
        if (!g_seam) die("out of memory");
        g_seam_cap = want;
        g_seam_gen = 0;
    }
    g_seam_gen++;
}
static void seam_edge(const PvrVert *a, const PvrVert *b, f32 zl, int cut, f32 zc, f32 S) {
    if (!((a->z < zl && zl < b->z) || (b->z < zl && zl < a->z))) return;
    u32 ka[3] = {pvr_s3d_fbits(a->x), pvr_s3d_fbits(a->y), pvr_s3d_fbits(a->z)};
    u32 kb[3] = {pvr_s3d_fbits(b->x), pvr_s3d_fbits(b->y), pvr_s3d_fbits(b->z)};
    if (memcmp(ka, kb, sizeof ka) > 0) { u32 t[3]; memcpy(t, ka, sizeof t); memcpy(ka, kb, sizeof t); memcpy(kb, t, sizeof t); }
    u32 key[6] = {ka[0], ka[1], ka[2], kb[0], kb[1], kb[2]};
    u32 h = 2166136261u;
    for (int k = 0; k < 6; k++) h = (h ^ key[k]) * 16777619u;
    for (u32 i = h & (g_seam_cap - 1);; i = (i + 1) & (g_seam_cap - 1)) {
        SeamSlot *s = &g_seam[i];
        if (s->gen != g_seam_gen) {
            s->gen = g_seam_gen;
            memcpy(s->key, key, sizeof key);
            s->state = (u8)(cut ? 1 : 2);
            const PvrVert *F = a->z < b->z ? a : b, *N = a->z < b->z ? b : a;
            double za = F->z, zb = N->z, t = ((double)zl - za) / (zb - za);
            s->err = (double)S * zc * ((double)zl - za) * (zb - zl) / (zb - za);
            s->cx = F->x + t * ((double)N->x - F->x);
            s->cy = F->y + t * ((double)N->y - F->y);
            return;
        }
        if (!memcmp(s->key, key, sizeof key)) {
            s->state |= (u8)(cut ? 1 : 2);
            return;
        }
    }
}
static void seam_count(f32 fw, f32 fh, u32 *n, double *emax) {
    for (u32 i = 0; i < g_seam_cap; i++) {
        const SeamSlot *s = &g_seam[i];
        if (s->gen != g_seam_gen || s->state != 3) continue;
        if (!(s->cx >= 0 && s->cx <= fw && s->cy >= 0 && s->cy <= fh)) continue;
        (*n)++;
        if (s->err > *emax) *emax = s->err;
    }
}

int main(int argc, char **argv) {
    if (argc < 4) die("usage: s3d_cutproof FRAMES.bin OUT.tsv RUN [STRENGTHS [WIDTH]]");
    if (argc > 4) { /* "6,12,18,24" */
        g_ns = 0;
        for (const char *p = argv[4]; *p;) {
            char *e;
            double v = strtod(p, &e);
            if (e == p || !(v > 0.0 && v <= 64.0) || g_ns == NS_MAX) die("STRENGTHS: up to 16 numbers above 0, at most 64");
            g_s[g_ns++] = (f32)v;
            p = *e == ',' ? e + 1 : e;
            if (*e && *e != ',') die("STRENGTHS: numbers separated by commas");
        }
        if (!g_ns) die("STRENGTHS: none given");
    }
    if (argc > 5) {
        g_topw = (f32)atof(argv[5]);
        if (g_topw != 400.0f && g_topw != 320.0f) die("WIDTH: 400 (stretched) or 320 (4:3)");
    }
    FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "a");
    if (!in || !out) die("cannot open the files");
    const char *run = argv[3];
    static PvrS3dCut cut;
    u32 len;
    u8 *cls = NULL;
    size_t clscap = 0;
    u32 *bid = NULL;
    size_t bidcap = 0;
    while (fread(&len, 4, 1, in) == 1) {
        if (len > g_cap) { g_cap = len; g_buf = (u8 *)realloc(g_buf, g_cap); if (!g_buf) die("out of memory"); }
        if (fread(g_buf, 1, len, in) != len) die("short file");
        const u32 *h = (const u32 *)g_buf;
        if (h[0] != 0x46443353u || h[1] != 1u) die("not a census frame");
        u32 field = h[3], np = h[5], nt = h[6], nord = h[7], nop = h[8], npt = h[9];
        const u8 *pic = g_buf + 64;
        u32 pflags, mode;
        u16 tile_h, frame_w, ls, lv, act;
        s32 ev;
        u8 cat = pic[18];
        memcpy(&pflags, pic + 8, 4);
        memcpy(&tile_h, pic + 14, 2);
        memcpy(&frame_w, pic + 16, 2);
        memcpy(&mode, pic + 20, 4);
        memcpy(&ls, pic + 24, 2);
        memcpy(&lv, pic + 26, 2);
        memcpy(&act, pic + 28, 2);
        memcpy(&ev, pic + 32, 4);
        const u32 *regs = (const u32 *)(g_buf + 64 + 128);
        size_t o = 64 + 128 + 8192 + 28 + 84;
        const u32 *pw = (const u32 *)(g_buf + o); /* polygons: pcw, isp, tsp, tcw, list|clip<<8, clip, clip */
        o += 28 * (size_t)np;
        const u8 *px = g_buf + o; /* polyx: texkey u64, first u32, hud, cls0, cls5, cflags */
        o += 16 * (size_t)np;
        const PvrVert *v = (const PvrVert *)(g_buf + o);
        o += 84 * (size_t)nt;
        const u32 *tri_poly = (const u32 *)(g_buf + o);
        o += 4 * (size_t)nt;
        const u32 *order = (const u32 *)(g_buf + o);
        (void)px;
        if (np > clscap) { clscap = np + 1024; cls = (u8 *)realloc(cls, clscap); if (!cls) die("out of memory"); }
        if (nord > bidcap) { bidcap = nord + 4096; bid = (u32 *)realloc(bid, bidcap * 4); if (!bid) die("out of memory"); }
        int hud_menus = (int)(pflags & 1u);
        int menus = pvr_s3d_menus(hud_menus, mode);
        f32 fw = (f32)frame_w, fh = (f32)(tile_h < 480 ? tile_h : 480);
        f32 px_scale = fw / g_topw; /* as the 3DS job: fw / s3d_topw */
        PvrS3dPost post;
        memset(&post, 0, sizeof post);
        post.mode = mode, post.ls = ls, post.lv = lv, post.act = act, post.ev = ev;
        post.ctrl = (pflags >> 7) & 1, post.p1 = (pflags >> 8) & 1, post.results = (pflags >> 4) & 1;
        post.menus = menus, post.movie = (pflags >> 5) & 1;
        int kind = pvr_s3d_kind(&post);
        PvrS3dLookCfg lc;
        pvr_s3d_look_defaults(&lc);
        for (int li = 0; li < NLOOKS; li++)
            for (int si = 0; si < g_ns; si++) {
                const Look *L = &LOOKS[li];
                f32 S = g_s[si];
                /* the classes at this look's configured P (the zn of the rule follows the configured P, the full
                 * strength and Zc 50, as the 3DS post: pvr_s3d_zn_eff) */
                f32 pcfg = L->look == PVR_S3D_LOOK_E ? 0.0f : L->pop; /* E's P is the look's; its classes as Off */
                PvrS3dClassIn ci = {menus, pvr_s3d_zn_eff(pcfg, S, 50.0f), fw, 0, 0, 1};
                int front = (L->look == PVR_S3D_LOOK_E ? L->pop : pcfg) > 0.0f;
                memset(cls, PVR_S3D_WORLD, np);
                u32 prev = 0xFFFFFFFFu;
                for (u32 t = 0; t < nt; t++) {
                    u32 pi = tri_poly[t];
                    if (pi == prev) continue;
                    prev = pi;
                    if (pi < np) {
                        int c = pvr_s3d_class_ex(&v[t * 3], pw[pi * 7 + 1], pw[pi * 7 + 2], &ci);
                        cls[pi] = (u8)(c == PVR_S3D_FRONT && !front ? PVR_S3D_SCREEN : c);
                    }
                }
                f32 zc, pop;
                if (L->look == PVR_S3D_LOOK_E) {
                    zc = menus ? 40.0f : L->zc;
                    pop = L->pop;
                } else {
                    lc.look = L->look;
                    lc.pop = L->pop;
                    zc = L->look == PVR_S3D_LOOK_K ? pvr_s3d_look_kzc(&lc, kind) : pvr_s3d_look_fixed(&lc, kind);
                    pop = L->pop;
                }
                PvrS3dCutParams cp;
                pvr_s3d_cut_setup(&cp, S, zc, pop, PVR_S3D_CUT_EPS, fw, fh, px_scale);
                double pp = pvr_s3d_pprime(pop, S);
                /* the batches of the frame's triangles in draw order (as the 3DS job forms them) */
                u32 batch = 0, lastw[5] = {0, 0, 0, 0, 0xFFFFFFFFu};
                u8 lastc = 0xFF;
                for (u32 i = 0; i < nord; i++) {
                    u32 t = order[i], pi = tri_poly[t];
                    bid[i] = 0;
                    if (pi >= np) continue;
                    const u32 *w = &pw[pi * 7];
                    if (w[1] != lastw[0] || w[2] != lastw[1] || w[3] != lastw[2] || (w[4] & 0xFF) != lastw[3] ||
                        cls[pi] != lastc || lastw[4] == 0xFFFFFFFFu)
                        batch++, lastw[0] = w[1], lastw[1] = w[2], lastw[2] = w[3], lastw[3] = w[4] & 0xFF, lastw[4] = 0,
                        lastc = cls[pi];
                    bid[i] = batch;
                }
                /* the cutter, timed alone: the counting pass, then the mask and the cut over the frame */
                struct timespec c0, c1;
                timespec_get(&c0, TIME_UTC);
                for (int pass = 0; pass < 2; pass++) {
                    if (pass == 0) pvr_s3d_cut_begin(&cut, &cp);
                    else pvr_s3d_cut_plan_end(&cut);
                    for (u32 i = 0; i < nord; i++) {
                        u32 t = order[i], pi = tri_poly[t];
                        if (pi >= np || cls[pi] != PVR_S3D_WORLD) continue;
                        const u32 *w = &pw[pi * 7];
                        PvrS3dCutWhere wh = {bid[i], i, pvr_s3d_cut_inplace(w[4] & 0xFF, w[1], 0)};
                        if (pass == 0) {
                            pvr_s3d_cut_plan(&cut, &v[t * 3], &wh);
                            continue;
                        }
                        int m = pvr_s3d_cut_mask(&cut.p, &v[t * 3]);
                        if (!m) continue;
                        PvrS3dCutOut co;
                        pvr_s3d_cut_tri(&cut, &v[t * 3], m, &wh, &co);
                    }
                }
                timespec_get(&c1, TIME_UTC);
                double cut_us = (double)(c1.tv_sec - c0.tv_sec) * 1e6 + (double)(c1.tv_nsec - c0.tv_nsec) / 1e3;
                /* the check: run the cutter again (it is deterministic) and measure what is drawn */
                pvr_s3d_cut_begin(&cut, &cp);
                for (u32 i = 0; i < nord; i++) {
                    u32 t = order[i], pi = tri_poly[t];
                    if (pi >= np || cls[pi] != PVR_S3D_WORLD) continue;
                    const u32 *w = &pw[pi * 7];
                    PvrS3dCutWhere wh = {bid[i], i, pvr_s3d_cut_inplace(w[4] & 0xFF, w[1], 0)};
                    pvr_s3d_cut_plan(&cut, &v[t * 3], &wh);
                }
                pvr_s3d_cut_plan_end(&cut);
                seam_reset(nord);
                u32 ncross = 0, nsel = 0, nfog4 = 0;
                double eb = 0, ea = 0, fogmax = 0;
                f32 zl = cp.zl;
                for (u32 i = 0; i < nord; i++) {
                    u32 t = order[i], pi = tri_poly[t];
                    if (pi >= np) continue;
                    const u32 *w = &pw[pi * 7];
                    if (cls[pi] != PVR_S3D_WORLD) continue;
                    const PvrVert *tv = &v[t * 3];
                    double z0 = s3db_zclamp(tv[0].z), z1 = s3db_zclamp(tv[1].z), z2 = s3db_zclamp(tv[2].z);
                    double zmn = fmin(z0, fmin(z1, z2)), zmx = fmax(z0, fmax(z1, z2));
                    if (!(zmn < zl && zl < zmx)) continue; /* wholly on one side: the drawn shift is exact */
                    ncross++;
                    float x[3] = {tv[0].x, tv[1].x, tv[2].x}, y[3] = {tv[0].y, tv[1].y, tv[2].y}, z[3] = {tv[0].z, tv[1].z, tv[2].z};
                    double e0 = s3db_tri_err(x, y, z, zc, pp, S, cp.x0, cp.y0, cp.x1, cp.y1);
                    if (e0 > eb) eb = e0;
                    int m = pvr_s3d_cut_mask(&cut.p, tv);
                    PvrS3dCutOut co;
                    int npieces = 0;
                    if (m) {
                        nsel++;
                        PvrS3dCutWhere wh = {bid[i], i, pvr_s3d_cut_inplace(w[4] & 0xFF, w[1], 0)};
                        npieces = pvr_s3d_cut_tri(&cut, tv, m, &wh, &co);
                    }
                    /* the seam check: every edge of this drawn triangle that crosses the knee, cut or left whole */
                    for (int a = 0; a < 3; a++)
                        seam_edge(&tv[a], &tv[(a + 1) % 3], zl, npieces && ((m >> a) & 1), zc, S);
                    if (!npieces) {
                        if (e0 > ea) ea = e0;
                        continue;
                    }
                    for (int k = 0; k < npieces; k++) {
                        float qx[3], qy[3], qz[3];
                        for (int j = 0; j < 3; j++) {
                            const PvrVert *q = &cut.v[co.vfirst + cut.idx[co.ifirst + k * 3 + j]];
                            qx[j] = q->x, qy[j] = q->y, qz[j] = q->z;
                        }
                        double e = s3db_tri_err(qx, qy, qz, zc, pp, S, cp.x0, cp.y0, cp.x1, cp.y1);
                        if (e > ea) ea = e;
                    }
                    /* fog at the new vertices of a table-fogged polygon (TSP fog bits 23-22 = 0) */
                    if (((w[2] >> 22) & 3) == 0)
                        for (int j = 3; j < co.nv; j++) {
                            /* which edge: recompute from the parent (the new vertex lies on a crossing edge) */
                            const PvrVert *q = &cut.v[co.vfirst + j];
                            double best = 1e30, mix = 0;
                            for (int a = 0; a < 3; a++) {
                                const PvrVert *A = &tv[a], *B = &tv[(a + 1) % 3];
                                if (!((A->z < zl && zl < B->z) || (B->z < zl && zl < A->z))) continue;
                                double cr = fabs(((double)B->x - A->x) * ((double)q->y - A->y) - ((double)B->y - A->y) * ((double)q->x - A->x));
                                if (cr < best) {
                                    best = cr;
                                    const PvrVert *F = A->z < B->z ? A : B, *N = A->z < B->z ? B : A;
                                    double s = ((double)zl - F->z) / ((double)N->z - F->z), ln = s * N->z / zl;
                                    mix = (1 - ln) * fog_table(regs, F->z) + ln * fog_table(regs, N->z);
                                }
                            }
                            double d = fabs(fog_table(regs, zl) - mix) * 255.0;
                            if (d > fogmax) fogmax = d;
                            if (d > 4.0) nfog4++;
                        }
                }
                u32 nseam = 0;
                double seam_max = 0;
                seam_count(fw, fh, &nseam, &seam_max);
                fprintf(out, "%s\t%u\t%u\t%s\t%g\t%g\t%g\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%.5f\t%.5f\t%.2f\t%u\t%.1f\t%u\t%u\t%u\t%u\t%.5f\t%g\n",
                        run, field, cat, L->name, S, pop, zc, ncross, nsel, cut.ntri, cut.npieces, cut.nv, cut.nbatch, cut.over,
                        eb, ea, fogmax, nfog4, cut_us, nt, kind, cut.late, nseam, seam_max,
                        cut.level < 0 ? -1.0 : (double)cut.eps_px);
                (void)nop, (void)npt, (void)lv;
            }
    }
    fclose(in);
    fclose(out);
    return 0;
}
