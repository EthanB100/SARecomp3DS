#pragma once
/* Stereo 3D: cutting world triangles at the pop-out limit, so that the eyes' shift is exact at every pixel.
 *
 * The shader moves each vertex by S * t, t = max(1 - Zc z', -P') (pvr_s3d.h), and the GPU interpolates the moved
 * position in a straight line on the screen. Where a triangle has corners on both sides of the knee
 * zl = (1 + P') / Zc, the straight line misses the bend and the middle of the triangle floats. 1/w is linear on the
 * screen, so the line z = zl is straight across the triangle: cutting the triangle along it gives pieces that lie
 * wholly on one side, where t is linear in z and the GPU's interpolation is exact.
 *
 * Which triangles: a triangle is cut when its bounding box touches the screen widened by the largest shift and one
 * of its edges crosses the knee with an error above the picture's threshold (eps pixels per eye at the full strength
 * S; the error of an edge from za to zb is S Zc (zl - za)(zb - zl) / (zb - za) at the point where it meets the knee,
 * the largest on the edge). Only those edges are cut. The threshold is ONE value for the whole picture, chosen
 * before anything is cut by a counting pass over the picture's triangles (pvr_s3d_cut_plan): eps when the cuts it
 * asks for fit the budget, else the smallest of PVR_S3D_CUT_LEVELS_PX that fits; when none fits, nothing is cut in
 * that picture (the uncut float, which has no cracks either).
 *
 * No crack: with one threshold for the picture, an edge's decision and its cut point depend on its two vertices
 * only (taken from the far end to the near end), so two triangles that share an edge cut it at the same point, bit
 * for bit, whatever their vertex order, or both leave it whole. A triangle left whole beside a cut neighbour lies
 * wholly off the widened screen, so the shared edge and any T-junction on it are off the screen too. Inside a cut
 * triangle an uncut crossing edge has an error at or below the threshold, and the error is largest at the edges, so
 * nothing on screen is off by more than the picture's threshold (eps in nearly every picture: c->eps_px says which).
 * This holds when every triangle reaches the cut pass in the same order with the same PvrS3dCutWhere as in the
 * counting pass (then the safety stop of pvr_s3d_cut_tri cannot fire). It does not hold for a triangle with a
 * vertex the cut cannot use (a non-finite x or y, a negative, NaN or infinite 1/w, 1/w above 1e6): such a triangle
 * is drawn whole, and a neighbour that shares an edge with it may cut that edge (a crack of at most that edge's
 * error; the proof over recorded frames counts the seams, tools/research/s3d_cutproof.c).
 *
 * The pieces: one cut edge a-b with the new vertex P and the third vertex c: (a, P, c), (P, b, c); two cut edges
 * that meet in the lone vertex L of the triangle (L, M, N), P on L-M and Q on N-L: (L, P, Q), (P, M, N), (P, N, Q).
 * The winding of the parent is kept. A new vertex gets x, y at the cut and z = zl exactly; u, v and both colours
 * are the GPU's perspective-correct mix of the edge's ends (the weight of the near end is s zN / zl), colours
 * rounded to the nearest step and copied when both ends are equal. So with no shift the pieces draw the parent's
 * picture, but for colour rounding (half a step) and the 3DS's per-vertex fog, which is read at zl at a new vertex
 * instead of the mix of the ends (docs/design/stereo-3d.md: what that changes).
 *
 * Both eyes use the same cuts (the knee depends on Zc and P' only); the cut is made once per picture.
 *
 * Use (no allocation; the context holds fixed buffers, about 63 KB: it is static or owned by the render job, set up
 * once, NEVER a local on a stack; the 3DS render job's stack is 64 KB):
 *   static PvrS3dCut c;
 *   pvr_s3d_cut_begin(&c, &params);                          once per picture, params from pvr_s3d_cut_setup()
 *   for each WORLD triangle in draw order:  pvr_s3d_cut_plan(&c, v, &where);           the counting pass
 *   pvr_s3d_cut_plan_end(&c);                                 picks the picture's threshold
 *   for each WORLD triangle in draw order (the same triangles, the same where):
 *       int m = pvr_s3d_cut_mask(&c.p, v);                   0: draw it whole (most triangles); c.p, not params
 *       if (m) { PvrS3dCutOut o; if (pvr_s3d_cut_tri(&c, v, m, &where, &o)) draw o's pieces; else draw it whole; }
 * The pieces are c.v[o.vfirst .. o.vfirst + o.nv) with c.idx[o.ifirst .. o.ifirst + 3 * o.npieces) as indices
 * relative to o.vfirst. After plan_end: c.eps_px is the picture's threshold in px per eye (PVR_S3D_CUT_OFF_PX when
 * nothing is cut), c.late the triangles that eps would have cut and the raised threshold leaves whole, c.over_first
 * set when the picture's threshold was raised or the cut given up (a log line). pvr_s3d_cut_tri returns 0 past the
 * budget (the safety stop: never after a counting pass of the same triangles), counted in c.over.
 * Without the counting pass the cut runs at eps and stops at the budget: cracks are then possible past it.
 *
 * Pure C, no libm, no state outside the context; shared by the 3DS render job, the host reference
 * (source/platform/host/pvr_soft.c) and tests/s3d_cut_check.c. */
#include "core/types.h"
#include "core/video/ta.h"
#include "core/video/pvr_s3d.h"

#define PVR_S3D_CUT_EPS 0.12f      /* px per eye at the full strength: the largest error left on screen */
#define PVR_S3D_CUT_TRIS 384       /* budget per picture: cut triangles */
#define PVR_S3D_CUT_VERTS 2048     /* budget per picture: vertices in the split buffer (3 corners + 1 or 2 new) */
#define PVR_S3D_CUT_BATCHES 192    /* budget per picture: extra batches (as counted below) */
#define PVR_S3D_CUT_PIECES (PVR_S3D_CUT_TRIS * 3)
/* The thresholds tried, in px per eye at the full strength, when eps asks for more cuts than the budget holds (the
 * title's backdrop mesh at the stronger strengths, a few dense pictures): the picture takes the smallest that fits. */
#define PVR_S3D_CUT_NLEV 7         /* eps and the six below */
#define PVR_S3D_CUT_LEVELS_PX {0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f}
#define PVR_S3D_CUT_OFF_PX 1e30f   /* c->eps_px when no threshold fits: nothing is cut in the picture */

typedef struct PvrS3dCutParams {
    f32 zl;      /* the knee: (1 + P') / Zc */
    f32 zc;      /* Zc of the picture's WORLD polygons (pvr_s3d_zc_at) */
    f32 thr;     /* an edge is cut when Zc (zl - za)(zb - zl) > thr (zb - za); thr = eps / S (the picture's own after
                  * pvr_s3d_cut_plan_end) */
    f32 x0, y0, x1, y1; /* the screen in frame pixels, widened by the largest shift and one pixel */
    int on;      /* 0: nothing is cut (no strength, no Zc, the keys turned it off, or no threshold fits) */
    int nlev;    /* the thresholds the counting pass tries: lev_thr[0] = eps / S, then the levels above eps */
    f32 lev_thr[PVR_S3D_CUT_NLEV], lev_px[PVR_S3D_CUT_NLEV];
} PvrS3dCutParams;

/* The parameters of one picture: s = the full strength in px of the 400-pixel screen (the game's PVR_S3D_S_MAX,
 * the slider at the top: the cut does not change with the slider, so both eyes and every slider position share
 * it), zc = the
 * picture's Zc for WORLD polygons (after pvr_s3d_zc_at, or the look's), pop = the pop-out P (held by
 * pvr_s3d_pop_max), eps = the error allowed in px per eye (PVR_S3D_CUT_EPS; 0 cuts every crossing edge; negative:
 * no cut), frame_w / frame_h = the picture in frame pixels, px_scale = frame pixels per pixel of the 400-pixel
 * screen (frame_w / the picture's width there). */
static inline void pvr_s3d_cut_setup(PvrS3dCutParams *p, f32 s, f32 zc, f32 pop, f32 eps, f32 frame_w, f32 frame_h,
                                     f32 px_scale) {
    static const f32 lev[PVR_S3D_CUT_NLEV - 1] = PVR_S3D_CUT_LEVELS_PX;
    f32 pp = pvr_s3d_pprime(pvr_s3d_pop_max(pop), s);
    p->on = s > 0.0f && zc > 0.0f && zc < 1e30f && eps >= 0.0f;
    p->zc = zc;
    p->zl = p->on ? (1.0f + pp) / zc : 0.0f;
    p->thr = p->on ? eps / s : 0.0f;
    p->nlev = 1;
    p->lev_thr[0] = p->thr;
    p->lev_px[0] = eps;
    for (int k = 0; k < PVR_S3D_CUT_NLEV - 1; k++)
        if (lev[k] > eps) {
            p->lev_thr[p->nlev] = p->on ? lev[k] / s : 0.0f;
            p->lev_px[p->nlev] = lev[k];
            p->nlev++;
        }
    f32 m = s * px_scale * (pp > 1.0f ? pp : 1.0f) + 1.0f; /* the largest shift in frame px, one pixel more */
    p->x0 = -m;
    p->y0 = -m;
    p->x1 = frame_w + m;
    p->y1 = frame_h + m;
}

/* A vertex the cut can use: x, y finite and 1/w from 0 to the shader's upper clamp 1e6. Below 1e-6 the shader
 * takes 1e-6 (a point a million units away): the cut point is computed with the vertex's own 1/w, which moves its
 * attributes by about 1e-6 / zl of the edge's span, nothing visible. */
static inline int pvr_s3d_cut_vok(const PvrVert *v) {
    return v->z >= 0.0f && v->z <= 1e6f && v->x > -1e30f && v->x < 1e30f && v->y > -1e30f && v->y < 1e30f;
}

/* 1 when a polygon whose 1/w spans zmin..zmax may need a cut (it crosses the knee): for a sequential pre-pass that
 * has each polygon's depth range, so that the mask and the counting pass run only in polygons that pass it (NaN
 * gives 0). A triangle of a polygon that fails it never has a mask. */
static inline int pvr_s3d_cut_zcross(const PvrS3dCutParams *p, f32 zmin, f32 zmax) {
    return p->on && zmin < p->zl && p->zl < zmax;
}

/* One edge against threshold thr: 1 when it crosses the knee strictly and Zc (zl - za)(zb - zl) > thr (zb - za).
 * Symmetric in a and b. The one place this comparison is made, for the counting pass and the cut alike. */
static inline int pvr_s3d_cut_edge_thr(const PvrS3dCutParams *p, const PvrVert *a, const PvrVert *b, f32 thr) {
    f32 za = a->z, zb = b->z;
    if (za > zb) { f32 t = za; za = zb; zb = t; }
    if (!(za < p->zl && p->zl < zb)) return 0;
    return p->zc * (p->zl - za) * (zb - p->zl) > thr * (zb - za);
}
static inline int pvr_s3d_cut_edge(const PvrS3dCutParams *p, const PvrVert *a, const PvrVert *b) {
    return pvr_s3d_cut_edge_thr(p, a, b, p->thr);
}

/* 1 when triangle v[0..2] crosses the knee, its vertices can be used and its bounding box touches the widened
 * screen: the tests before the edges. */
static inline int pvr_s3d_cut_cand(const PvrS3dCutParams *p, const PvrVert *v) {
    if (!p->on) return 0;
    f32 z0 = v[0].z, z1 = v[1].z, z2 = v[2].z;
    f32 zmin = z0 < z1 ? z0 : z1, zmax = z0 < z1 ? z1 : z0;
    if (z2 < zmin) zmin = z2;
    if (z2 > zmax) zmax = z2;
    if (!(zmin < p->zl && p->zl < zmax)) return 0; /* the common case: wholly on one side (NaN lands here too) */
    if (!pvr_s3d_cut_vok(&v[0]) || !pvr_s3d_cut_vok(&v[1]) || !pvr_s3d_cut_vok(&v[2])) return 0;
    f32 x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
    for (int k = 1; k < 3; k++) {
        if (v[k].x < x0) x0 = v[k].x;
        if (v[k].x > x1) x1 = v[k].x;
        if (v[k].y < y0) y0 = v[k].y;
        if (v[k].y > y1) y1 = v[k].y;
    }
    return !(x1 < p->x0 || x0 > p->x1 || y1 < p->y0 || y0 > p->y1); /* 0: off the widened screen */
}

/* The edges of triangle v[0..2] at threshold thr: bit 0 the edge v0-v1, bit 1 v1-v2, bit 2 v2-v0. */
static inline int pvr_s3d_cut_mask_thr(const PvrS3dCutParams *p, const PvrVert *v, f32 thr) {
    return pvr_s3d_cut_edge_thr(p, &v[0], &v[1], thr) | pvr_s3d_cut_edge_thr(p, &v[1], &v[2], thr) << 1 |
           pvr_s3d_cut_edge_thr(p, &v[2], &v[0], thr) << 2;
}

/* The edges to cut in triangle v[0..2] at the picture's threshold (pass the context's c->p); 0 = draw it whole. */
static inline int pvr_s3d_cut_mask(const PvrS3dCutParams *p, const PvrVert *v) {
    if (!pvr_s3d_cut_cand(p, v)) return 0;
    return pvr_s3d_cut_mask_thr(p, v, p->thr);
}

/* A colour channel mix, rounded to the nearest step (the weights add up to 1, so the result stays in 0..255). */
static inline u32 pvr_s3d_cut_mixc(u32 cf, u32 cn, f32 lf, f32 ln) {
    if (cf == cn) return cf;
    u32 out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        f32 c = lf * (f32)((cf >> sh) & 0xFF) + ln * (f32)((cn >> sh) & 0xFF) + 0.5f;
        u32 ci = c <= 0.0f ? 0u : c >= 255.0f ? 255u : (u32)c;
        out |= ci << sh;
    }
    return out;
}

/* The point where the edge a-b meets the knee, always computed from the far end F (smaller 1/w) to the near end N:
 * the same bits for both triangles of a shared edge. */
static inline void pvr_s3d_cut_point(const PvrVert *a, const PvrVert *b, f32 zl, PvrVert *o) {
    const PvrVert *F = a, *N = b;
    if (b->z < a->z) { F = b; N = a; }
    f32 s = (zl - F->z) / (N->z - F->z);
    f32 ln = s * N->z / zl; /* the near end's weight for attributes the GPU interpolates with perspective */
    f32 lf = 1.0f - ln;
    o->x = F->x + s * (N->x - F->x);
    o->y = F->y + s * (N->y - F->y);
    o->z = zl;
    o->u = lf * F->u + ln * N->u;
    o->v = lf * F->v + ln * N->v;
    o->col = pvr_s3d_cut_mixc(F->col, N->col, lf, ln);
    o->ofs = pvr_s3d_cut_mixc(F->ofs, N->ofs, lf, ln);
}

/* Where a triangle sits in the picture's batches, for the budget of extra batches. batch: the index of its batch
 * in draw order; pos: its position in draw order; inplace: 1 when its pieces must be drawn in its place (the
 * translucent list, a cut-out batch, any batch that does not both test depth with greater or greater-equal and
 * write it: pvr_s3d_cut_inplace), 0 when they may go into one split batch right after their parent. */
typedef struct PvrS3dCutWhere {
    u32 batch, pos;
    int inplace;
} PvrS3dCutWhere;

/* The rule of PvrS3dCutWhere.inplace from the polygon's list and ISP word (depth mode bits 31-29: 4 greater, 6
 * greater-equal; bit 26 = no depth write) and whether its batch is a cut-out pass (the 3DS's tcut batches). */
static inline int pvr_s3d_cut_inplace(u32 list, u32 isp, int cutout) {
    if (list == PVR_LIST_TRANS || cutout) return 1;
    u32 zm = (isp >> 29) & 7;
    return !((zm == 4 || zm == 6) && !((isp >> 26) & 1));
}

typedef struct PvrS3dCutOut {
    u16 vfirst, nv;     /* the triangle's vertices in c->v: its 3 corners, then the 1 or 2 new ones */
    u16 ifirst, npieces;/* its pieces in c->idx: 3 indices each, relative to vfirst */
} PvrS3dCutOut;

/* What the budget counts, for the cut and for each threshold of the counting pass. */
typedef struct PvrS3dCutTally {
    u32 ntri, nv, nbatch;    /* cut triangles, vertices, extra batches */
    u32 last_batch, last_pos;/* the last cut triangle's place */
    int last_inplace, any;
    int fail;                /* the counting pass: this threshold passed a budget */
} PvrS3dCutTally;

/* The extra batches a cut triangle at w adds after the cuts counted in t: pieces after their parent cost one split
 * batch per parent batch; pieces in place cost two (the split batch and the parent's continuation) per run of
 * consecutive cut triangles of one batch. */
static inline u32 pvr_s3d_cut_nb(const PvrS3dCutTally *t, const PvrS3dCutWhere *w) {
    if (w->inplace) return t->any && t->last_inplace && w->batch == t->last_batch && w->pos == t->last_pos + 1 ? 0u : 2u;
    return t->any && !t->last_inplace && w->batch == t->last_batch ? 0u : 1u;
}
static inline int pvr_s3d_cut_fits(const PvrS3dCutTally *t, u32 nb, int ncut) {
    return t->ntri < PVR_S3D_CUT_TRIS && t->nv + 3u + (u32)ncut <= PVR_S3D_CUT_VERTS &&
           t->nbatch + nb <= PVR_S3D_CUT_BATCHES;
}
static inline void pvr_s3d_cut_count(PvrS3dCutTally *t, const PvrS3dCutWhere *w, u32 nb, int ncut) {
    t->ntri++;
    t->nv += 3u + (u32)ncut;
    t->nbatch += nb;
    t->last_batch = w->batch;
    t->last_pos = w->pos;
    t->last_inplace = w->inplace;
    t->any = 1;
}
static inline int pvr_s3d_cut_ncut(int mask) { return (mask & 1) + ((mask >> 1) & 1) + ((mask >> 2) & 1); }

typedef struct PvrS3dCut {
    PvrS3dCutParams p;       /* the picture's parameters; after pvr_s3d_cut_plan_end p.thr is the picture's own */
    PvrVert v[PVR_S3D_CUT_VERTS];
    u16 idx[PVR_S3D_CUT_PIECES * 3];
    u32 nv, ni;              /* used */
    u32 ntri, npieces;       /* cut triangles, pieces made */
    u32 nbatch;              /* extra batches counted */
    u32 over;                /* triangles that needed a cut and were drawn whole by the safety stop (0 after a plan) */
    u32 late;                /* triangles eps would have cut that the picture's raised threshold leaves whole */
    int over_first;          /* set when the threshold was raised, the cut given up, or the safety stop fired */
    int planned;             /* pvr_s3d_cut_plan_end ran for this picture */
    int level;               /* the threshold taken: an index into p.lev_px; -1 = nothing cut */
    f32 eps_px;              /* the picture's threshold in px per eye (PVR_S3D_CUT_OFF_PX: nothing cut) */
    u32 want;                /* the counting pass: triangles eps would cut */
    PvrS3dCutTally t;        /* the cut's own counts */
    PvrS3dCutTally lev[PVR_S3D_CUT_NLEV]; /* the counting pass, per threshold */
} PvrS3dCut;

/* The context is about 63 KB: never a stack local (the 3DS render job's stack is 64 KB, RJ_STACK). */
_Static_assert(sizeof(PvrS3dCut) < 65536, "PvrS3dCut must be static or owned by the render job, never on a stack");

static inline void pvr_s3d_cut_begin(PvrS3dCut *c, const PvrS3dCutParams *p) {
    static const PvrS3dCutTally zero = {0, 0, 0, 0, 0, 0, 0, 0};
    c->p = *p;
    c->nv = c->ni = c->ntri = c->npieces = c->nbatch = c->over = c->late = 0;
    c->over_first = 0;
    c->planned = 0;
    c->level = 0;
    c->eps_px = p->on ? p->lev_px[0] : PVR_S3D_CUT_OFF_PX;
    c->want = 0;
    c->t = zero;
    for (int k = 0; k < PVR_S3D_CUT_NLEV; k++) c->lev[k] = zero;
}

/* The counting pass, for one WORLD triangle in draw order (before any pvr_s3d_cut_tri of the picture): counts the
 * cuts each threshold would make, exactly as pvr_s3d_cut_tri will. */
static inline void pvr_s3d_cut_plan(PvrS3dCut *c, const PvrVert *v, const PvrS3dCutWhere *w) {
    if (c->planned || !pvr_s3d_cut_cand(&c->p, v)) return;
    for (int k = 0; k < c->p.nlev; k++) {
        int m = pvr_s3d_cut_mask_thr(&c->p, v, c->p.lev_thr[k]);
        if (!m) break; /* the thresholds rise: no higher one cuts it */
        if (k == 0) c->want++;
        PvrS3dCutTally *t = &c->lev[k];
        if (t->fail) continue;
        int ncut = pvr_s3d_cut_ncut(m);
        u32 nb = pvr_s3d_cut_nb(t, w);
        if (!pvr_s3d_cut_fits(t, nb, ncut)) t->fail = 1;
        else pvr_s3d_cut_count(t, w, nb, ncut);
    }
}

/* The end of the counting pass: the picture's threshold is the smallest that fits every budget; none: no cut. */
static inline void pvr_s3d_cut_plan_end(PvrS3dCut *c) {
    if (c->planned) return;
    c->planned = 1;
    if (!c->p.on) return;
    int k = 0;
    while (k < c->p.nlev && c->lev[k].fail) k++;
    if (k == c->p.nlev) {
        c->level = -1;
        c->eps_px = PVR_S3D_CUT_OFF_PX;
        c->late = c->want;
        c->over_first = 1;
        c->p.on = 0;
        return;
    }
    c->level = k;
    c->eps_px = c->p.lev_px[k];
    c->p.thr = c->p.lev_thr[k];
    c->late = c->want - c->lev[k].ntri;
    if (k) c->over_first = 1;
}

/* Cut triangle v (mask from pvr_s3d_cut_mask(&c->p, v), not 0). Returns the number of pieces (2 or 3) and fills o,
 * or 0 when the budget is spent (the safety stop: draw it whole; counted in c->over). */
static inline int pvr_s3d_cut_tri(PvrS3dCut *c, const PvrVert *v, int mask, const PvrS3dCutWhere *w, PvrS3dCutOut *o) {
    int ncut = pvr_s3d_cut_ncut(mask);
    u32 nb = pvr_s3d_cut_nb(&c->t, w);
    if (ncut < 1 || ncut > 2 || !pvr_s3d_cut_fits(&c->t, nb, ncut)) {
        if (!c->over) c->over_first = 1;
        c->over++;
        return 0;
    }
    PvrVert *d = &c->v[c->nv];
    u16 *ix = &c->idx[c->ni];
    d[0] = v[0];
    d[1] = v[1];
    d[2] = v[2];
    int np;
    if (ncut == 1) {
        int a = mask & 1 ? 0 : mask & 2 ? 1 : 2, b = a == 2 ? 0 : a + 1, cc = b == 2 ? 0 : b + 1;
        pvr_s3d_cut_point(&v[a], &v[b], c->p.zl, &d[3]);
        ix[0] = (u16)a, ix[1] = 3, ix[2] = (u16)cc;
        ix[3] = 3, ix[4] = (u16)b, ix[5] = (u16)cc;
        np = 2;
    } else {
        /* the lone vertex L: the one both cut edges touch; (L, M, N) in the parent's order */
        int L = mask == 5 ? 0 : mask == 3 ? 1 : 2; /* edges 0-1 & 2-0 -> 0; 0-1 & 1-2 -> 1; 1-2 & 2-0 -> 2 */
        int M = L == 2 ? 0 : L + 1, N = M == 2 ? 0 : M + 1;
        pvr_s3d_cut_point(&v[L], &v[M], c->p.zl, &d[3]); /* P on L-M */
        pvr_s3d_cut_point(&v[N], &v[L], c->p.zl, &d[4]); /* Q on N-L */
        ix[0] = (u16)L, ix[1] = 3, ix[2] = 4;
        ix[3] = 3, ix[4] = (u16)M, ix[5] = (u16)N;
        ix[6] = 3, ix[7] = (u16)N, ix[8] = 4;
        np = 3;
    }
    o->vfirst = (u16)c->nv;
    o->nv = (u16)(3 + ncut);
    o->ifirst = (u16)c->ni;
    o->npieces = (u16)np;
    pvr_s3d_cut_count(&c->t, w, nb, ncut);
    c->nv = c->t.nv;
    c->ni += 3u * (u32)np;
    c->ntri = c->t.ntri;
    c->npieces += (u32)np;
    c->nbatch = c->t.nbatch;
    return np;
}
