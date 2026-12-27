/* Check of 3D's batch loop with the cut (source/platform/3ds/s3d_cutloop.h, the code pvr_c3d.c's render job
 * runs; host only, no game data). The renderer's types are modelled here with the fields the loop uses, poly_batch by
 * a model that starts a batch where the state words, the list or the class change (as the real one does when the
 * mipflat and tcut flags are off), window_move as pvr_c3d.c has it.
 *
 * On random frames (polygons of the three lists with depth modes that cut in place and after their batch, classes,
 * interleaved draw orders, HUD polygons skipped, frames past the 16-bit index window, strengths 3 to 24 px, pop-outs 0
 * to 0.5, thresholds 0.12 and 0, pictures 400 and 320 screen pixels wide) the batches the loop makes are compared with the loop without the cut (rj_build's own,
 * copied here):
 *   1. the one-eye view (every batch but the pieces') draws exactly the triangles of the loop without the cut, each
 *      once, from the TA's vertices; in the same order, but for cut triangles of batches that cut after their batch,
 *      which come right after that batch;
 *   2. the pair's view (every batch but the parents') draws every uncut triangle of the loop without the cut, in its
 *      order, and for each cut triangle its pieces: their corners are the parent's corners (bit for bit) and new points
 *      on its edges, their screen areas add up to the parent's, their batch has the parent's state; in place for an
 *      in-place batch (where the parent was), else after the parent's batch and before the next batch's triangles;
 *   3. the cutter's safety stop never fired (over 0), nothing was dropped, every index is inside its buffer, the
 *      pieces' batches read the split buffer (base 0) and the parents' the TA's, and the cutter's count of cut
 *      triangles equals the parents written;
 *   4. the loop cut for the picture's own shape: its parameters (the knee and the screen rectangle in frame pixels)
 *      equal those made here from the picture's width on the screen (640 / 400 or 640 / 320 frame pixels a pixel), so
 *      a loop that took a fixed 400 fails on the 4:3 frames.
 * Exit code: 1 if any check failed. */
#include "core/types.h"
#include "core/video/ta.h"
#include "core/video/pvr_s3d.h"
#include "core/video/pvr_s3d_cut.h"
#include "core/game/pvr_hud.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the models of pvr_c3d.c's types and helpers ---- */
#define MAX_BATCHES 8192
#define WIN_TRIS 21845u
#define RJ_MAX_POLYS (64u * 1024u)
#include "platform/3ds/s3d_cutwork.h"

typedef struct Batch {
    u32 first, count;
    u32 isp, tsp, tcw;
    u8 list, s3d, cut, s3dv;
    u32 base;
} Batch;
typedef struct GpuBufs { u16 *idx; } GpuBufs;
typedef struct RjTarget {
    Batch *batches;
    GpuBufs *gb;
    u8 *s3d_cls;
    S3dWork *s3d_work;
    PvrVert *s3d_splitv;
} RjTarget;
typedef struct RjResult {
    u32 nbatches;
    float s3d_zc;
    u32 s3d_nsplit, s3d_cut_drop, s3d_cut_want;
    s32 s3d_cut_level;
    float s3d_cut_eps_px;
} RjResult;
typedef struct RjJob {
    const PvrFrame *f;
    int s3d;
    float s3d_sfull, s3d_pop, s3d_eps, s3d_topw;
    u32 frame_w, frame_h;
    RjTarget tgt;
} RjJob;
typedef struct TexMemo { int unused; } TexMemo;

/* poly_batch (pvr_c3d.c) with the mipflat and tcut flags off: the batch b if the state is the same, else a new one at n
 * rounded up to 4 */
static Batch *poly_batch(const RjJob *j, RjResult *r, u32 pi, u32 tr, Batch *b, u32 n, u32 base, TexMemo *tm) {
    (void)tr, (void)tm;
    const PvrPoly *pp = &j->f->polys[pi];
    const u8 cls = !j->s3d ? (u8)PVR_S3D_SCREEN : pi < RJ_MAX_POLYS ? j->tgt.s3d_cls[pi] : (u8)PVR_S3D_WORLD;
    if (b && pp->isp == b->isp && pp->tsp == b->tsp && pp->tcw == b->tcw && pp->list == b->list && cls == b->s3d) return b;
    if (r->nbatches >= MAX_BATCHES) return NULL;
    if (b) b->count = n - b->first;
    b = &j->tgt.batches[r->nbatches++];
    b->first = (n + 3) & ~3u;
    b->count = 0;
    b->base = base;
    b->isp = pp->isp, b->tsp = pp->tsp, b->tcw = pp->tcw, b->list = pp->list;
    b->s3d = cls;
    b->s3dv = 0;
    b->cut = 0;
    return b;
}

/* window_move as pvr_c3d.c has it */
static Batch *window_move(const RjJob *j, RjResult *r, Batch *b, u32 t, u32 n, u32 *base) {
    *base = t > WIN_TRIS / 2 ? t - WIN_TRIS / 2 : 0;
    if (n != b->first) {
        if (r->nbatches >= MAX_BATCHES) return NULL;
        b->count = n - b->first;
        Batch *nb = &j->tgt.batches[r->nbatches++];
        *nb = *b;
        nb->first = (n + 3) & ~3u;
        nb->count = 0;
        b = nb;
    }
    b->base = *base;
    return b;
}

#include "platform/3ds/s3d_cutloop.h"

/* rj_build's loop without the cut (copied): the triangles it indexes, in order */
static u32 loop_plain(const RjJob *j, RjResult *r, u16 *ib, const u8 *hud_skip, u32 lim, u32 *seq, u32 *nseq) {
    const PvrFrame *f = j->f;
    const u32 *order = f->order, *tri_poly = f->tri_poly;
    u32 cur_poly = 0xFFFFFFFFu, base = 0, i;
    Batch *b = NULL;
    TexMemo tm = {0};
    u16 *p = ib;
    *nseq = 0;
    for (i = 0; i < lim; i++) {
        u32 tr = order[i];
        u32 pi = tri_poly[tr];
        if (pi != cur_poly) {
            if (UNLIKELY(hud_skip != NULL) && (hud_skip[pi] & PVR_HUD)) continue;
            cur_poly = pi;
            Batch *nb = poly_batch(j, r, pi, tr, b, (u32)(p - ib), base, &tm);
            if (!nb) break;
            if (nb != b) { b = nb; p = ib + b->first; }
        }
        u32 rel = tr - base;
        if (UNLIKELY(rel >= WIN_TRIS)) {
            Batch *nb = window_move(j, r, b, tr, (u32)(p - ib), &base);
            if (!nb) break;
            b = nb;
            p = ib + b->first + b->count;
            rel = tr - base;
        }
        u32 v = rel * 3;
        p[0] = (u16)v, p[1] = (u16)(v + 1), p[2] = (u16)(v + 2);
        p += 3;
        seq[(*nseq)++] = tr;
    }
    if (b) b->count = (u32)(p - ib) - b->first;
    return i;
}

static int g_fail, g_checks;
static u32 g_st_cut, g_st_frames_cut, g_st_inplace, g_st_after, g_st_win, g_st_raised;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            if (g_fail++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); }                                         \
        }                                                                                                              \
    } while (0)

static u32 g_rng = 20261203u;
static u32 rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}
static f32 frnd(void) { return (f32)(rnd() & 0xFFFFFF) / 16777216.0f; }

static int same_vert(const PvrVert *a, const PvrVert *b) { return !memcmp(a, b, sizeof *a); }
static double area2(const PvrVert *a, const PvrVert *b, const PvrVert *c) {
    return ((double)b->x - a->x) * ((double)c->y - a->y) - ((double)c->x - a->x) * ((double)b->y - a->y);
}
/* p lies on segment a-b (in x, y and 1/w within float rounding) */
static int on_edge(const PvrVert *p, const PvrVert *a, const PvrVert *b) {
    double dx = (double)b->x - a->x, dy = (double)b->y - a->y, dz = (double)b->z - a->z;
    double len = fabs(dx) + fabs(dy) + 1e-9;
    double s = fabs(dz) > 1e-12 ? ((double)p->z - a->z) / dz : 0.5;
    if (s < -1e-4 || s > 1.0001) return 0;
    double ex = a->x + s * dx - p->x, ey = a->y + s * dy - p->y;
    return fabs(ex) + fabs(ey) <= 1e-3 * len + 1e-3;
}

#define NTRI_MAX 70000u
static PvrPoly g_polys[4096];
static PvrVert g_verts[NTRI_MAX * 3];
static u32 g_tri_poly[NTRI_MAX], g_order[NTRI_MAX], g_seq[NTRI_MAX];
static u8 g_cls[RJ_MAX_POLYS], g_hud[RJ_MAX_POLYS];
static Batch g_b_plain[MAX_BATCHES], g_b_cut[MAX_BATCHES];
static u16 g_ib_plain[NTRI_MAX * 3 + 3 * MAX_BATCHES], g_ib_cut[NTRI_MAX * 3 + 3 * MAX_BATCHES + 8192];
static PvrVert g_splitv[PVR_S3D_CUT_VERTS];
static S3dWork g_work;
static PvrFrame g_f;

/* one random frame: np polygons, about ntris triangles */
static u32 g_tri_span = 100; /* percent of a spanning polygon's triangles that span the knee */
static void make_frame(u32 np, u32 ntris_want, f32 zl, u32 span_pct) {
    static const u32 isps[] = {(4u << 29), (6u << 29), (4u << 29) | (1u << 26), (7u << 29), (3u << 29), (6u << 29) | (1u << 25)};
    u32 nt = 0;
    for (u32 pi = 0; pi < np && nt < NTRI_MAX; pi++) {
        PvrPoly *pp = &g_polys[pi];
        memset(pp, 0, sizeof *pp);
        u32 l = rnd() % 10;
        pp->list = l < 5 ? PVR_LIST_OPAQUE : l < 7 ? PVR_LIST_PUNCH : PVR_LIST_TRANS;
        pp->isp = isps[rnd() % (sizeof isps / 4)];
        pp->tsp = 0x20800000u | (rnd() % 3u);
        pp->tcw = rnd() % 2u;
        u32 c = rnd() % 20;
        g_cls[pi] = c < 16 ? PVR_S3D_WORLD : c < 18 ? PVR_S3D_SCREEN : PVR_S3D_FRONT;
        g_hud[pi] = rnd() % 25 == 0 ? PVR_HUD : 0;
        u32 k = 1 + rnd() % (2 * (ntris_want / np) + 1);
        /* a polygon: a fan around a centre, spanning the knee often (1/w from zl / 4 to zl * 4) */
        f32 cx = -60.0f + 760.0f * frnd(), cy = -60.0f + 600.0f * frnd(), rad = 5.0f + 200.0f * frnd();
        /* span_pct of the polygons span the knee; the others lie wholly behind or in front of it */
        const int span = rnd() % 100 < span_pct, side = rnd() & 1;
        for (u32 q = 0; q < k && nt < NTRI_MAX; q++, nt++) {
            g_tri_poly[nt] = pi;
            for (int v = 0; v < 3; v++) {
                PvrVert *o = &g_verts[nt * 3 + v];
                o->x = cx + rad * (frnd() - 0.5f);
                o->y = cy + rad * (frnd() - 0.5f);
                o->z = span && rnd() % 100 < g_tri_span ? zl * (f32)pow(16.0, frnd() - 0.5) * (rnd() % 8 ? 1.0f : 0.01f)
                            : zl * (side ? 1.5f + 4.0f * frnd() : 0.05f + 0.5f * frnd());
                o->u = frnd(), o->v = frnd();
                o->col = rnd() | 0xFF000000u;
                o->ofs = rnd() & 0x00FFFFFFu;
            }
            if (rnd() % 400 == 0) g_verts[nt * 3].z = -1.0f; /* a vertex the cut cannot use */
        }
    }
    g_f.polys = g_polys;
    g_f.verts = g_verts;
    g_f.tri_poly = g_tri_poly;
    g_f.ntris = nt;
    /* the order: by list (opaque, punch, translucent), triangles shuffled within the translucent part (polygons
     * interleave as the sort leaves them), some left out */
    u32 n = 0, cnt[3] = {0, 0, 0};
    static const u8 lists[3] = {PVR_LIST_OPAQUE, PVR_LIST_PUNCH, PVR_LIST_TRANS};
    for (int L = 0; L < 3; L++) {
        u32 s0 = n;
        for (u32 t = 0; t < nt; t++)
            if (g_polys[g_tri_poly[t]].list == lists[L] && rnd() % 50) g_order[n++] = t;
        if (L == 2)
            for (u32 a = s0; a + 1 < n; a++)
                if (rnd() % 3 == 0) {
                    u32 bb = a + 1 + rnd() % (n - a - 1 < 8 ? n - a - 1 : 8);
                    u32 x = g_order[a];
                    g_order[a] = g_order[bb];
                    g_order[bb] = x;
                }
        cnt[L] = n - s0;
    }
    g_f.order = g_order;
    g_f.n_opaque = cnt[0], g_f.n_punch = cnt[1], g_f.n_trans = cnt[2];
}

/* the pair's or the one-eye view: triangles (TA index or -1 - piece number) in drawing order */
typedef struct Drawn { s32 tr; u32 batch; PvrVert v[3]; } Drawn;
static Drawn g_d[NTRI_MAX + 4 * PVR_S3D_CUT_PIECES];

static u32 view(const Batch *bs, u32 nb, const u16 *ib, int pair, const PvrVert *splitv, u32 nsplit, int *bad) {
    u32 n = 0;
    for (u32 k = 1; k < nb; k++) {
        const Batch *b = &bs[k];
        if (!b->count) continue;
        if (pair ? b->s3dv == S3DV_PARENTS : b->s3dv == S3DV_PIECES) continue;
        for (u32 q = 0; q < b->count; q += 3) {
            const u16 *x = &ib[b->first + q];
            Drawn *d = &g_d[n++];
            d->batch = k;
            if (b->s3dv == S3DV_PIECES) {
                if (b->base || x[0] >= nsplit || x[1] >= nsplit || x[2] >= nsplit) { (*bad)++; n--; continue; }
                d->tr = -1;
                d->v[0] = splitv[x[0]], d->v[1] = splitv[x[1]], d->v[2] = splitv[x[2]];
            } else {
                if (x[0] % 3 || x[1] != x[0] + 1 || x[2] != x[0] + 2) { (*bad)++; n--; continue; }
                u32 tr = b->base + x[0] / 3;
                if (tr >= g_f.ntris) { (*bad)++; n--; continue; }
                d->tr = (s32)tr;
                for (int v = 0; v < 3; v++) d->v[v] = g_verts[tr * 3 + v];
            }
        }
    }
    return n;
}

static f32 g_topw = 400.0f; /* the picture's width on the 400-pixel screen (s3d_topw: 320 with Shape = 4:3) */

static void one(u32 np, u32 ntris, f32 s, f32 pop, f32 eps, f32 zc, int hud, u32 span_pct) {
    f32 zl = (1.0f + pvr_s3d_pprime(pop, s)) / zc;
    make_frame(np, ntris, zl, span_pct);
    RjJob j;
    memset(&j, 0, sizeof j);
    j.f = &g_f;
    j.s3d = 1;
    j.s3d_sfull = s, j.s3d_pop = pop, j.s3d_eps = eps, j.s3d_topw = g_topw;
    j.frame_w = 640, j.frame_h = 480;
    const u8 *hud_skip = hud ? g_hud : NULL;
    const u32 total = g_f.n_opaque + g_f.n_punch + g_f.n_trans;
    /* without the cut */
    GpuBufs gbp = {g_ib_plain};
    j.tgt.batches = g_b_plain, j.tgt.gb = &gbp, j.tgt.s3d_cls = g_cls;
    RjResult rp;
    memset(&rp, 0, sizeof rp);
    rp.nbatches = 1;
    u32 nseq;
    loop_plain(&j, &rp, g_ib_plain, hud_skip, total, g_seq, &nseq);
    /* with the cut */
    GpuBufs gbc = {g_ib_cut};
    j.tgt.batches = g_b_cut, j.tgt.gb = &gbc, j.tgt.s3d_work = &g_work, j.tgt.s3d_splitv = g_splitv;
    RjResult r;
    memset(&r, 0, sizeof r);
    r.nbatches = 1;
    r.s3d_zc = zc;
    u32 npoly = np;
    int cutting = s3d_build_cut(&j, &j.tgt, &r, npoly, hud_skip, total);
    { /* the loop cut for the picture's own shape: its parameters are those of the picture's width on the screen (frame
       * pixels per screen pixel = 640 / g_topw, 1.6 stretched and 2.0 in 4:3), made here independently of the loop */
        PvrS3dCutParams want;
        pvr_s3d_cut_setup(&want, s, zc, pop, eps, 640.0f, 480.0f, 640.0f / g_topw);
        const PvrS3dCutParams *got = &g_work.cut.p;
        CHECK(got->zl == want.zl && got->x0 == want.x0 && got->x1 == want.x1 && got->y0 == want.y0 &&
                  got->y1 == want.y1,
              "the cut's parameters are not the picture's (width %g): x %g..%g against %g..%g", (double)g_topw,
              (double)got->x0, (double)got->x1, (double)want.x0, (double)want.x1);
    }
    Batch *b = NULL;
    u16 *p = g_ib_cut;
    TexMemo tm = {0};
    if (cutting) s3d_loop_cut(&j, &j.tgt, &r, hud_skip, total, &b, &p, &tm);
    else return; /* nothing to cut (no threshold fits, or no strength): the plain loop is what runs */
    if (b) b->count = (u32)(p - g_ib_cut) - b->first; /* rj_build's closing line */
    const PvrS3dCut *cx = &g_work.cut;
    memcpy(g_splitv, cx->v, cx->nv * sizeof(PvrVert));
    g_st_frames_cut += cx->ntri > 0;
    g_st_cut += cx->ntri;
    g_st_raised += cx->level > 0;
    for (u32 k = 1; k < r.nbatches; k++)
        if (g_b_cut[k].s3dv == S3DV_PARENTS) {
            if (pvr_s3d_cut_inplace(g_b_cut[k].list, g_b_cut[k].isp, 0)) g_st_inplace += g_b_cut[k].count / 3;
            else g_st_after += g_b_cut[k].count / 3;
            if (g_b_cut[k].base) g_st_win++;
        }
    CHECK(cx->over == 0 && r.s3d_cut_drop == 0, "safety stop %u, dropped %u", cx->over, r.s3d_cut_drop);
    /* 1. the one-eye view */
    int bad = 0;
    u32 nm = view(g_b_cut, r.nbatches, g_ib_cut, 0, g_splitv, cx->nv, &bad);
    CHECK(!bad, "one eye: %d bad index triples", bad);
    CHECK(nm == nseq, "one eye: %u triangles, the loop without the cut %u", nm, nseq);
    /* the same multiset, and the same order but for the parents of after-their-batch cuts */
    {
        static u32 c1[NTRI_MAX], c2[NTRI_MAX];
        u32 n1 = 0, n2 = 0, parents = 0;
        static u8 seen[NTRI_MAX];
        memset(seen, 0, g_f.ntris);
        int dup = 0;
        for (u32 q = 0; q < nm; q++) {
            const Batch *bb = &g_b_cut[g_d[q].batch];
            if (seen[g_d[q].tr]++) dup++;
            if (bb->s3dv == S3DV_PARENTS) {
                parents++;
                if (!pvr_s3d_cut_inplace(bb->list, bb->isp, 0)) continue;
            }
            c1[n1++] = (u32)g_d[q].tr;
        }
        CHECK(!dup, "one eye: %d triangles drawn twice", dup);
        CHECK(parents == cx->ntri, "parents %u, cut triangles %u", parents, cx->ntri);
        /* the reference without the after-cut parents */
        for (u32 q = 0; q < nseq; q++) {
            u32 tr = g_seq[q];
            int after_cut = 0;
            for (u32 z = 0; z < nm; z++)
                if (g_d[z].tr == (s32)tr) {
                    const Batch *bb = &g_b_cut[g_d[z].batch];
                    after_cut = bb->s3dv == S3DV_PARENTS && !pvr_s3d_cut_inplace(bb->list, bb->isp, 0);
                    break;
                }
            if (!after_cut) c2[n2++] = tr;
        }
        CHECK(n1 == n2 && !memcmp(c1, c2, n1 * 4), "one eye: the order differs from the loop without the cut");
        u32 present = 0;
        for (u32 q = 0; q < nseq; q++) present += seen[g_seq[q]] == 1;
        CHECK(present == nseq, "one eye: %u of %u of the plain loop's triangles drawn", present, nseq);
    }
    /* 2. the pair's view */
    u32 npair = view(g_b_cut, r.nbatches, g_ib_cut, 1, g_splitv, cx->nv, &bad);
    CHECK(!bad, "pair: %d bad index triples", bad);
    {
        /* every cut triangle (a parent) has pieces in the pair's view whose corners are its corners or points on its
         * edges and whose areas add up to its own; in place: right where it was; after: after its batch */
        u32 q = 0, ref = 0, cutn = 0;
        int order_bad = 0, piece_bad = 0, area_bad = 0, state_bad = 0;
        static u8 is_cut[NTRI_MAX];
        memset(is_cut, 0, g_f.ntris);
        for (u32 k = 1; k < r.nbatches; k++) {
            const Batch *bb = &g_b_cut[k];
            if (bb->s3dv != S3DV_PARENTS) continue;
            for (u32 z = 0; z < bb->count; z += 3) is_cut[bb->base + g_ib_cut[bb->first + z] / 3] = 1;
        }
        /* walk the plain sequence and the pair view together */
        u32 pending_after = 0;
        while (ref < nseq || q < npair) {
            /* cut triangles of batches that cut after the batch: their pieces come later (counted) */
            while (ref < nseq && is_cut[g_seq[ref]] &&
                   !pvr_s3d_cut_inplace(g_polys[g_tri_poly[g_seq[ref]]].list, g_polys[g_tri_poly[g_seq[ref]]].isp, 0)) {
                pending_after++;
                ref++;
            }
            if (q < npair && g_d[q].tr < 0) { /* pieces: those of the next parents in the parents' batch after them */
                const Batch *pb_ = &g_b_cut[g_d[q].batch];
                const Batch *par = NULL;
                for (u32 k = g_d[q].batch + 1; k < r.nbatches; k++)
                    if (g_b_cut[k].s3dv == S3DV_PARENTS) { par = &g_b_cut[k]; break; }
                if (!par) { piece_bad++; q++; continue; }
                /* group this batch's pieces by parent: each parent's pieces reference its own vertex block in cx->v */
                u32 pieces_end = q;
                while (pieces_end < npair && g_d[pieces_end].tr < 0 && g_d[pieces_end].batch == g_d[q].batch) pieces_end++;
                u32 z = q;
                for (u32 pidx = 0; pidx < par->count; pidx += 3) {
                    u32 tr = par->base + g_ib_cut[par->first + pidx] / 3;
                    const PvrVert *pv = &g_verts[tr * 3];
                    if (par->isp != g_polys[g_tri_poly[tr]].isp || par->tsp != g_polys[g_tri_poly[tr]].tsp ||
                        pb_->isp != par->isp || pb_->list != g_polys[g_tri_poly[tr]].list)
                        state_bad++;
                    double a0 = fabs(area2(&pv[0], &pv[1], &pv[2])), as = 0.0;
                    double lmax = 0.0; /* float rounding of the cut points: about 1e-6 of the longest edge, squared */
                    for (int e = 0; e < 3; e++) {
                        double ex = (double)pv[(e + 1) % 3].x - pv[e].x, ey = (double)pv[(e + 1) % 3].y - pv[e].y;
                        if (ex * ex + ey * ey > lmax) lmax = ex * ex + ey * ey;
                    }
                    const double tol = 1e-4 * a0 + 2e-6 * lmax + 1e-3;
                    int np_ = 0;
                    /* the cut's mask at the picture's threshold says how many pieces: one cut edge 2, two 3 */
                    const int want = pvr_s3d_cut_ncut(pvr_s3d_cut_mask(&cx->p, pv)) + 1;
                    while (z < pieces_end && np_ < want) {
                        const PvrVert *v = g_d[z].v;
                        int ok = 1;
                        for (int c = 0; c < 3 && ok; c++) {
                            int corner = same_vert(&v[c], &pv[0]) || same_vert(&v[c], &pv[1]) || same_vert(&v[c], &pv[2]);
                            int edge = on_edge(&v[c], &pv[0], &pv[1]) || on_edge(&v[c], &pv[1], &pv[2]) ||
                                       on_edge(&v[c], &pv[2], &pv[0]);
                            ok = corner || (edge && v[c].z == cx->p.zl);
                        }
                        if (!ok) break; /* the next parent's piece */
                        as += fabs(area2(&v[0], &v[1], &v[2]));
                        np_++;
                        z++;
                    }
                    if (np_ != want || want < 2) piece_bad++;
                    if (fabs(as - a0) > tol) { area_bad++; if (area_bad < 3) printf("  area: parent %.6g pieces %.6g (%d pieces) corners (%g,%g,%g) (%g,%g,%g) (%g,%g,%g)\n", a0, as, np_, pv[0].x, pv[0].y, pv[0].z, pv[1].x, pv[1].y, pv[1].z, pv[2].x, pv[2].y, pv[2].z); }
                    /* the parent's place: in place = the next plain triangle; after = an earlier one of this batch */
                    if (pvr_s3d_cut_inplace(par->list, par->isp, 0)) {
                        if (ref >= nseq || g_seq[ref] != tr) order_bad++;
                        else ref++;
                    } else {
                        if (!pending_after) order_bad++;
                        else pending_after--;
                    }
                    cutn++;
                }
                if (z != pieces_end) piece_bad++;
                q = pieces_end;
                continue;
            }
            /* a plain triangle of the pair view: the next plain triangle that is not cut */
            if (q >= npair || ref >= nseq) { if (q < npair || ref < nseq) order_bad++; break; }
            if (g_d[q].tr != (s32)g_seq[ref]) { order_bad++; break; }
            q++, ref++;
        }
        CHECK(!order_bad && !pending_after, "pair: the order: %d places differ, %u pieces missing", order_bad, pending_after);
        CHECK(!piece_bad && !area_bad && !state_bad, "pair: pieces %d bad, %d areas, %d states", piece_bad, area_bad, state_bad);
        CHECK(cutn == cx->ntri, "pair: %u cut triangles with pieces, the cutter cut %u", cutn, cx->ntri);
    }
    /* 3. the buffers */
    {
        int ib_bad = 0;
        u32 hi = 0;
        for (u32 k = 1; k < r.nbatches; k++) {
            const Batch *bb = &g_b_cut[k];
            if (bb->first & 3) ib_bad++;
            if (bb->first + bb->count > hi) hi = bb->first + bb->count;
            if (bb->s3dv == S3DV_PIECES && bb->base) ib_bad++;
        }
        CHECK(!ib_bad, "batches: %d not aligned or a pieces' batch with a base", ib_bad);
        CHECK(hi <= total * 3 + 3 * r.nbatches + PVR_S3D_CUT_PIECES * 3 + PVR_S3D_CUT_TRIS * 3,
              "the index buffer: %u used", hi);
    }
}

int main(void) {
    u32 frames = 0;
    for (int it = 0; it < 600; it++) {
        static const f32 ss[] = {6.0f, 12.0f, 3.0f, 18.0f, 24.0f, 15.0f, 21.0f}, pops[] = {0.0f, 0.25f, 0.5f},
                         zcs[] = {50.0f, 30.0f, 20.0f, 10.0f};
        f32 s = ss[it % 7], pop = pops[(it / 7) % 3], zc = zcs[(it / 21) % 4], eps = it % 11 == 10 ? 0.0f : 0.12f;
        u32 np = 20 + rnd() % 600, nt = 100 + rnd() % 6000;
        one(np, nt, s, pop, eps, zc, it % 2, it % 4 == 0 ? 100u : it % 4 == 1 ? 20u : it % 4 == 2 ? 5u : 1u);
        frames++;
    }
    for (int it = 0; it < 6; it++) { /* past the 16-bit index window */
        one(3000, 60000, 6.0f, it % 2 ? 0.25f : 0.0f, 0.12f, 30.0f, it % 2, 2u);
        frames++;
    }
    g_tri_span = 2; /* large polygons of which a few triangles span: cuts waiting when the index window moves */
    for (int it = 0; it < 24; it++) {
        one(100 + rnd() % 60, 60000, it % 3 ? (it % 4 == 1 ? 24.0f : 6.0f) : 12.0f, (f32)(it % 3) * 0.25f, 0.12f, 30.0f,
            it % 2, 40u);
        frames++;
    }
    g_tri_span = 100;
    g_topw = 320.0f; /* the 4:3 shape: the same strengths take 1.25 times the frame pixels */
    for (int it = 0; it < 150; it++) {
        static const f32 ss[] = {6.0f, 12.0f, 18.0f, 24.0f, 3.0f, 15.0f, 21.0f}, pops[] = {0.0f, 0.25f, 0.5f};
        u32 np = 20 + rnd() % 600, nt = 100 + rnd() % 6000;
        one(np, nt, ss[it % 7], pops[(it / 7) % 3], it % 11 == 10 ? 0.0f : 0.12f, it % 2 ? 50.0f : 20.0f, it % 2,
            it % 4 == 0 ? 100u : it % 4 == 1 ? 20u : it % 4 == 2 ? 5u : 1u);
        frames++;
    }
    printf("s3d_cutloop: %d checks over %u frames (%u with cuts, %u cut triangles: %u in place, %u after their batch; %u "
           "parents' batches past the first index window; %u pictures with a raised threshold), %d failed\n",
           g_checks, frames, g_st_frames_cut, g_st_cut, g_st_inplace, g_st_after, g_st_win, g_st_raised, g_fail);
    return g_fail ? 1 : 0;
}
