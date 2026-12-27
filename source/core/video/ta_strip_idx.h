/* stripidx (ta.h): how a picture is drawn by index, shared by the 3DS renderer's job (platform/3ds/pvr_c3d.c) and the PC's
 * checks (platform/host/rjcheck.c, tests/ta_strips_check.c). ta_strip_idx: the index numbers of one strip. ta_idx_loop, for an
 * includer that has named its batch functions (IDX_BATCH and the names below it): a picture's batches and index list.
 *
 * Triangle t of a strip whose first vertex is v has the corners the capture would have stored for it (ta.c emit_tri: the
 * ring's two vertices and the new one): v + t, v + t + 1, v + t + 2, the first two the other way round when t is odd. */
#ifndef TA_STRIP_IDX_H
#define TA_STRIP_IDX_H
#include <string.h>
#include "core/video/pvr_picflat.h"
#include "core/video/ta.h"

typedef u32 __attribute__((may_alias)) TaIdxPair; /* two index numbers written at once */

/* The 3 * nt index numbers at p (any even address); returns the place after them. v + nt + 1 < 65536. */
static inline __attribute__((always_inline)) u16 *ta_strip_idx(u16 *restrict p, u32 v, u32 nt) {
    u32 a, b, c; /* the next two triangles, as three pairs */
    if ((uintptr_t)p & 2u) {
        if (!nt) return p;
        p[0] = (u16)v;
        p[1] = (u16)(v + 1);
        p[2] = (u16)(v + 2);
        p += 3;
        nt--;
        a = (v + 2) | (v + 1) << 16;
        b = (v + 3) | (v + 2) << 16;
        c = (v + 3) | (v + 4) << 16;
    } else {
        a = v | (v + 1) << 16;
        b = (v + 2) * 0x00010001u;
        c = (v + 1) | (v + 3) << 16;
    }
    for (; nt >= 2; nt -= 2) {
        TaIdxPair *const w = (TaIdxPair *)p;
        w[0] = a;
        w[1] = b;
        w[2] = c;
        p += 6;
        a += 0x00020002u;
        b += 0x00020002u;
        c += 0x00020002u;
    }
    if (nt) {
        p[0] = (u16)a;
        p[1] = (u16)(a >> 16);
        p[2] = (u16)b;
        p += 3;
    }
    return p;
}

/* Where ta_idx_loop is: the strip at l of record rec, whose first vertex is v and first triangle's slot t (none left: t past
 * every slot). The slots before t are triangles of the vertex array. */
typedef struct TaIdxAt {
    const TaFrameStrips *s;
    const TaStripRec *rec;
    const u32 *l;
    u32 v, t;
} TaIdxAt;

/* 1 when every corner of polygon pi from slot tr on, its first, lies at one depth: the verdict a look at PvrFrame.verts gives
 * (pvr_c3d.c poly_vtx) once the triangles are made, with the corners read where they are. As a rule the first triangle of a
 * 3D polygon ends it. */
static __attribute__((noinline, unused)) int ta_idx_flat(const PvrFrame *f, const TaIdxAt *from, u32 pi, u32 tr) {
    TaIdxAt a = *from;
    const TaStripRec *const recs = a.s->r + a.s->nr;
    f32 z = 0, c;
    for (int any = 0; tr < f->ntris && f->tri_poly[tr] == pi;) {
        if (tr < a.t) {
            const PvrVert *const q = &f->verts[tr++ * 3];
            if (!any++) z = q->z;
            for (int k = 0; k < 3; k++)
                if (!pvr_pic_one_depth(q[k].z, z)) return 0;
            continue;
        }
        const u32 n = *a.l;
        for (u32 k = 0; n > 2 && k < n; k++) { /* (two make no triangle) */
            memcpy(&c, a.s->v + (size_t)(a.v + k) * 8 + 3, sizeof c);
            if (!any++) z = c;
            if (!pvr_pic_one_depth(c, z)) return 0;
        }
        tr += n - 2;
        a.v += n;
        a.t += n - 2;
        if (++a.l == (a.rec + 1 < recs ? a.rec[1].l : a.s->lend)) { /* the next record */
            a.t = 0xFFFFFFFFu;
            if (++a.rec < recs) {
                a.l = a.rec->l;
                a.v = (u32)(a.rec->w - a.s->v) >> 3;
                a.t = a.rec->tri0;
            }
        }
    }
    return 1;
}
#endif

/* The batch loop of a picture drawn by index: rj_build's own loop for the triangles in the TA's vertex array; those of a
 * record get the index numbers of their vertices in the arena, strip by strip. A batch has one source (its src: 1 the
 * arena, 0 the vertex array), so one ends where the source changes: as a rule once a picture, where the opaque list ends and
 * the state changes anyway. The records are in slot order and all of the opaque list, which is drawn in slot order. Nothing
 * here reads a vertex, and the includer's functions may not read those of an opaque polygon in verts: it has none for a
 * record's slots. ta_idx_flat looks at them where they are.
 * The includer names, before it includes this:
 *   IDX_BATCH                      its batch: first, count, src
 *   IDX_PARAMS                     what its functions need, as the first parameters here
 *   IDX_POLY(pi, tr, b, n, base, at)  the batch for polygon pi, reached at triangle tr with n index numbers written: b, or a
 *                                  new one, b ended (NULL: the table is full); at: a TaIdxAt, for ta_idx_flat
 *   IDX_WINDOW(b, tr, n, base)     the batch from triangle tr on with another base (NULL: the table is full)
 *   IDX_WIN_TRIS                   how many triangles from the base on the index numbers reach
 * f->order in slot order, lim of them at most: there is room for that many triangles at ib, and for the gaps the batches
 * begin after. *bp: the last batch, open (NULL: none); *pp: the end of the list. Returns the triangles gone through. */
#if defined(IDX_BATCH) && !defined(TA_IDX_LOOP)
#define TA_IDX_LOOP
static __attribute__((noinline)) u32 ta_idx_loop(IDX_PARAMS, const PvrFrame *const f, const TaFrameStrips *const s,
                                                 const u8 *const hud_skip, const u32 lim, u16 *const ib, IDX_BATCH **const bp,
                                                 u16 **const pp) {
    const u32 *const order = f->order, *const tri_poly = f->tri_poly;
    const TaStripRec *rec = s->r;
    const TaStripRec *const recs = rec + s->nr;
    const u32 nop = f->n_opaque < lim ? f->n_opaque : lim;
    u16 *p = *pp;
    IDX_BATCH *b = NULL;
    u32 i = 0, base = 0, cur_poly = 0xFFFFFFFFu;
    u8 src = 0;
    for (;;) {
        /* the next record with triangles: its strips [l, le), its first vertex v and slot t */
        const u32 *l = NULL, *le = NULL;
        u32 v = 0, t = 0xFFFFFFFFu;
        for (; rec < recs; rec++) {
            const int last = rec + 1 == recs;
            l = rec->l;
            le = last ? s->lend : rec[1].l;
            v = (u32)(rec->w - s->v) >> 3;
            if ((last ? s->nv : (u32)(rec[1].w - s->v) >> 3) - v == 2u * (u32)(le - l)) continue; /* strips of two only */
            t = rec->tri0;
            break;
        }
        const u32 end = rec < recs ? nop : lim;
        if (i < end && order[i] < t) { /* before it, or after the last one: triangles of the vertex array */
            if (src) {
                if (b) b->count = (u32)(p - ib) - b->first; /* (NULL: every strip so far is on the bottom screen only) */
                b = NULL;
                src = 0;
                cur_poly = 0xFFFFFFFFu;
            }
            do {
                const u32 tr = order[i], pi = tri_poly[tr];
                if (pi != cur_poly) {
                    if (UNLIKELY(hud_skip != NULL) && (hud_skip[pi] & PVR_HUD)) continue; /* on the bottom screen only */
                    cur_poly = pi;
                    IDX_BATCH *const nb = IDX_POLY(pi, tr, b, (u32)(p - ib), base, ((TaIdxAt){s, rec, l, v, t}));
                    if (!nb) goto out;
                    if (nb != b) { nb->src = 0; b = nb; p = ib + b->first; }
                }
                u32 rel = tr - base;
                if (UNLIKELY(rel >= IDX_WIN_TRIS)) {
                    IDX_BATCH *const nb = IDX_WINDOW(b, tr, (u32)(p - ib), &base);
                    if (!nb) goto out;
                    b = nb;
                    p = ib + b->first + b->count;
                    rel = tr - base;
                }
                const u32 q = rel * 3;
                p[0] = (u16)q;
                p[1] = (u16)(q + 1);
                p[2] = (u16)(q + 2);
                p += 3;
            } while (++i < end && order[i] < t);
        }
        if (i >= lim || rec == recs) break;
        if (UNLIKELY(i >= nop)) { rec = recs; continue; } /* (never: a record's triangles are in the opaque list) */
        if (!src) {
            if (b) b->count = (u32)(p - ib) - b->first;
            b = NULL;
            src = 1;
            cur_poly = 0xFFFFFFFFu;
        }
        for (; l < le; l++) {
            const u32 n = *l, at = v, pi = tri_poly[t];
            u32 nt = n - 2;
            v += n;
            if (UNLIKELY(!nt)) continue;
            if (UNLIKELY(nt > lim - i)) nt = lim - i; /* the end of the index buffer */
            if (pi != cur_poly) {
                if (UNLIKELY(hud_skip != NULL) && (hud_skip[pi] & PVR_HUD)) goto next;
                cur_poly = pi;
                IDX_BATCH *const nb = IDX_POLY(pi, t, b, (u32)(p - ib), 0, ((TaIdxAt){s, rec, l, at, t}));
                if (!nb) goto out;
                if (nb != b) { nb->src = 1; b = nb; p = ib + b->first; }
            }
            p = ta_strip_idx(p, at, nt);
        next:
            t += nt;
            i += nt;
            if (UNLIKELY(i >= lim)) goto out;
        }
        rec++;
    }
out:
    *bp = b;
    *pp = p;
    return i;
}
#endif
