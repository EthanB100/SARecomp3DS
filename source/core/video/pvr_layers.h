#pragma once
/* Flat layers of one page that lie closer to one another than the 3DS's depth buffer can tell (config layers;
 * docs/design/rendering.md "Layers of a page").
 *
 * The game builds its menu pages from flat pieces, each at one depth, some 55,000 units away and a few tenths of a unit
 * apart. The Dreamcast compares 32-bit floats, so an opaque bar .3 units in front of its translucent shadow hides the
 * shadow's middle. The 3DS's depth numbers put both at one depth, and what is drawn last is seen: the shadow, black, over
 * the bar.
 *
 * Between flat pieces no depth buffer is needed: the order alone says it all. pvr_layers_order moves an opaque piece that
 * has such a neighbour behind it into the translucent part of the draw order, behind everything that lies farther away
 * under it and before everything nearer. There it is drawn as the translucent polygon it could as well be (its blending is
 * ONE, ZERO), as the game itself does with a selected bar. It names no page: any flat, textured opaque polygon without fog
 * and offset colour counts. If no place in the order is right for all of a picture's pieces, the picture stays as it was.
 *
 * A picture without such polygons (every stage) costs a look at the polygons' words. A pure function of the frame, for the
 * 3DS renderer's job and the tests. */
#include "core/video/ta.h"

#define PVR_LAYERS_MAX 64 /* the most opaque pieces of a picture (the game's pages have up to 23) */
#define PVR_LAYERS_HAIR (1.0f / 8192.0f) /* twice what the translucent list is lifted by (pvr_c3d.c TNEAR_SCALE), of the
                                          * depth range and of the depth itself: the chip's numbers have 17 bits */

typedef struct PvrLayer {
    u32 poly, tri, n;     /* the polygon, its first triangle, how many */
    f32 z, x0, y0, x1, y1;
    u32 after, before;    /* its place in the order lies between the two (a place k: just before order[k]) */
    int move;
} PvrLayer;

/* The box of n vertices, and the least and the greatest z. */
static inline void pvr_layers_box(const PvrVert *v, u32 n, PvrLayer *b, f32 *zhi) {
    b->x0 = b->x1 = v[0].x;
    b->y0 = b->y1 = v[0].y;
    b->z = *zhi = v[0].z;
    for (u32 k = 1; k < n; k++) {
        if (v[k].x < b->x0) b->x0 = v[k].x;
        if (v[k].x > b->x1) b->x1 = v[k].x;
        if (v[k].y < b->y0) b->y0 = v[k].y;
        if (v[k].y > b->y1) b->y1 = v[k].y;
        if (v[k].z < b->z) b->z = v[k].z;
        if (v[k].z > *zhi) *zhi = v[k].z;
    }
}

static inline int pvr_layers_over(const PvrLayer *a, const PvrLayer *b) {
    return a->x0 < b->x1 && b->x0 < a->x1 && a->y0 < b->y1 && b->y0 < a->y1;
}

/* 1 when the chip may take 1/w z (the nearer one) and zfar for one depth. */
static inline int pvr_layers_close(f32 z, f32 zfar, f32 zscale) {
    const f32 d = z - zfar;
    return d * zscale <= PVR_LAYERS_HAIR || d <= z * PVR_LAYERS_HAIR;
}

/* The opaque flat pieces of the frame, the farthest first (of one depth: in the game's order). */
static inline u32 pvr_layers_find(const PvrFrame *f, PvrLayer *l) {
    const u32 np = f->ntris ? f->tri_poly[f->ntris - 1] + 1 : 0; /* tri_poly never decreases */
    u32 nl = 0;
    for (u32 pi = 0; pi < np && nl < PVR_LAYERS_MAX; pi++) {
        const PvrPoly *const p = &f->polys[pi];
        /* depth test "nearer or equal", depth written, a texture, no offset colour; ONE, ZERO, no fog */
        if (p->list != PVR_LIST_OPAQUE || (p->isp & 0xE7000000u) != 0xC2000000u || (p->tsp & 0xFFC00000u) != 0x20800000u) continue;
        u32 lo = 0, hi = f->ntris;
        while (lo < hi) {
            const u32 m = (lo + hi) / 2;
            if (f->tri_poly[m] < pi) lo = m + 1;
            else hi = m;
        }
        PvrLayer q = {.poly = pi, .tri = lo};
        const PvrVert *const v = &f->verts[lo * 3];
        while (lo < f->ntris && f->tri_poly[lo] == pi) { /* a model's polygon ends at its first triangle */
            const PvrVert *const t = &f->verts[lo * 3];
            if (!(t[0].z == v->z && t[1].z == v->z && t[2].z == v->z)) break;
            lo++;
        }
        q.n = lo - q.tri;
        if (!q.n || (lo < f->ntris && f->tri_poly[lo] == pi)) continue;
        f32 zhi;
        pvr_layers_box(v, q.n * 3, &q, &zhi);
        u32 k = nl++;
        for (; k && l[k - 1].z > q.z; k--) l[k] = l[k - 1];
        l[k] = q;
    }
    return nl;
}

/* Moves the pieces in order[0..cnt[0]+cnt[1]+cnt[2]) (the frame's draw order: opaque, punch-through, translucent), changes
 * cnt with them, and writes the moved polygons to moved[PVR_LAYERS_MAX]. zscale: the renderer's depth is (1/w - least) *
 * zscale. Returns how many were moved. */
static inline u32 pvr_layers_order(const PvrFrame *f, f32 zscale, u32 *order, u32 cnt[3], u32 *moved) {
    PvrLayer l[PVR_LAYERS_MAX];
    const u32 nl = pvr_layers_find(f, l), t0 = cnt[0] + cnt[1], t1 = t0 + cnt[2];
    if (!nl) return 0;
    for (u32 i = 0; i < nl; i++) {
        l[i].after = t0;
        l[i].before = t1;
        l[i].move = 0;
    }
    /* what is translucent: farther away, it comes first; nearer or as far, it comes later; both: there is no place */
    for (u32 k = t0; k < t1; k++) {
        PvrLayer t;
        f32 zhi;
        pvr_layers_box(&f->verts[order[k] * 3], 3, &t, &zhi);
        for (u32 i = 0; i < nl; i++) {
            if (!pvr_layers_over(&t, &l[i])) continue;
            if (!(t.z >= l[i].z)) {
                l[i].after = k + 1;
                l[i].move |= pvr_layers_close(l[i].z, zhi, zscale);
            }
            if (!(zhi < l[i].z) && l[i].before > k) l[i].before = k;
        }
    }
    /* the opaque pieces among themselves: one in front of a moved one, too close to tell, is moved as well, and so is one
     * that a farther one is drawn over */
    u32 nm = 0, last = t0;
    for (u32 i = 0; i < nl; i++) {
        for (u32 j = 0; j < i; j++)
            if (pvr_layers_over(&l[i], &l[j]) && (l[j].move || l[j].tri > l[i].tri) && pvr_layers_close(l[i].z, l[j].z, zscale))
                l[i].move = 1;
        nm += (u32)l[i].move;
        if (l[i].move && l[i].after > last) last = l[i].after;
    }
    if (!nm) return 0;
    /* all in one place where that is right (one batch, not one each): the last one's, or before what lies nearer, and none
     * behind one in front of it */
    for (u32 i = nl; i-- > 0;) {
        if (!l[i].move) continue;
        if (l[i].after > l[i].before) return 0;
        if (l[i].before > last) l[i].before = last;
        for (u32 j = 0; j < i; j++)
            if (l[j].move && l[j].before > l[i].before && pvr_layers_over(&l[i], &l[j])) l[j].before = l[i].before;
    }
    /* any other opaque or punch-through triangle just in front of a moved piece would be drawn over by it */
    for (u32 k = 0; k < t0; k++) {
        PvrLayer t;
        f32 zhi;
        pvr_layers_box(&f->verts[order[k] * 3], 3, &t, &zhi);
        for (u32 i = 0; i < nl; i++) {
            if (!l[i].move || !(zhi > l[i].z || (zhi == l[i].z && order[k] > l[i].tri)) || !pvr_layers_over(&t, &l[i]) ||
                !pvr_layers_close(t.z, l[i].z, zscale))
                continue;
            u32 j = 0;
            while (j < nl && l[j].poly != f->tri_poly[order[k]]) j++;
            if (j == nl) return 0;
        }
    }
    /* the moved ones by their places, then the order again: what is taken out comes before every place, so it is written over
     * what was read */
    u32 m = 0;
    for (u32 i = 0; i < nl; i++) {
        if (!l[i].move) continue;
        const PvrLayer q = l[i];
        u32 k = m++;
        for (; k && l[k - 1].before > q.before; k--) l[k] = l[k - 1];
        l[k] = q;
    }
    u32 w = 0, nt = 0;
    m = 0;
    for (u32 k = 0; k <= t1; k++) {
        for (; m < nm && l[m].before == k; m++)
            for (u32 t = 0; t < l[m].n; t++) order[w++] = l[m].tri + t;
        if (k == t1) break;
        const u32 tr = order[k];
        u32 i = nm;
        if (k < cnt[0])
            for (i = 0; i < nm && !(tr >= l[i].tri && tr < l[i].tri + l[i].n);) i++;
        if (i < nm) nt++;
        else order[w++] = tr;
    }
    cnt[0] -= nt;
    cnt[2] += nt;
    for (u32 i = 0; i < nm; i++) moved[i] = l[i].poly;
    return nm;
}

/* 1 when polygon pi is among the n moved ones. */
static inline int pvr_layers_moved(const u32 *moved, u32 n, u32 pi) {
    for (u32 i = 0; i < n; i++)
        if (moved[i] == pi) return 1;
    return 0;
}
