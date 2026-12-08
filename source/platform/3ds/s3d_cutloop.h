#pragma once
/* Stereo 3D, the cut at the pop-out limit in the 3DS render job's batch build (docs/design/stereo-3d.md "In the
 * 3DS app"): the set-up and counting pass (s3d_build_cut), the writer of a batch's cut triangles (s3d_emit) and the batch
 * loop with the cut (s3d_loop_cut). Part of pvr_c3d.c's job part (included there after poly_batch and window_move), and
 * compiled on the PC by tests/s3d_cutloop_check.c with models of the renderer's types and of poly_batch, which checks
 * the batches it makes against the loop without the cut. Needs: Batch (first, count, base, s3dv, the state words),
 * RjJob (f, s3d_*, frame_w, frame_h, tgt), RjTarget (batches, gb->idx, s3d_cls, s3d_work, s3d_splitv), RjResult
 * (nbatches, s3d_*), TexMemo, poly_batch, window_move, WIN_TRIS, MAX_BATCHES, RJ_MAX_POLYS, UNLIKELY, PVR_HUD
 * (core/game/pvr_hud.h), S3dWork (s3d_cutwork.h). */

/* The batch a triangle's cut counts against (PvrS3dCutWhere.batch): a new one wherever the polygon's ISP, TSP or TCW
 * word, its list or its class differs from the last drawn polygon's, as the proof (tools/research/s3d_cutproof.c) and
 * the PC model count batches. The same function for the counting pass and the cut, so both see the same places. */
typedef struct S3dRun { u32 bid, isp, tsp, tcw, list, cls; int inplace; } S3dRun;
static inline void s3d_run_poly(S3dRun *k, const PvrPoly *pp, u32 cls) {
    if (pp->isp != k->isp || pp->tsp != k->tsp || pp->tcw != k->tcw || pp->list != k->list || cls != k->cls)
        k->bid++, k->isp = pp->isp, k->tsp = pp->tsp, k->tcw = pp->tcw, k->list = pp->list, k->cls = cls;
    /* in place unless an opaque or punch-through polygon tests depth greater or greater-equal and writes it: the
     * batch's own rule (the cut-out flag of the tcut batches is set only in the translucent list, which is in place) */
    k->inplace = pvr_s3d_cut_inplace(pp->list, pp->isp, 0);
}

/* The cut's set-up and counting pass (pvr_s3d_cut.h), before the batch loop: the parameters (the Depth step's full
 * strength, the picture's Zc and P: the same the present's vectors get), each WORLD polygon's 1/w range in one
 * sequential pass (S3dWork.cross: only flagged polygons' triangles are tested in the two draw-order passes), then the
 * counting pass over the same triangles, in the same order, with the same places as the cut in s3d_loop_cut (the
 * HUD polygons skipped, the first lim). Returns 1 when the picture is cut: a threshold fits and the counting pass found
 * a triangle to cut (with none, rj_build runs its own loop and the s3d2: line does not count the picture as cut). */
static int s3d_build_cut(const RjJob *j, const RjTarget *t, RjResult *r, u32 np, const u8 *hud_skip, u32 lim) {
    const PvrFrame *f = j->f;
    S3dWork *sw = t->s3d_work;
    const float fw = (float)j->frame_w, fh = (float)j->frame_h;
    PvrS3dCutParams cp;
    pvr_s3d_cut_setup(&cp, j->s3d_sfull, r->s3d_zc, j->s3d_pop, j->s3d_eps, fw, fh, fw / j->s3d_topw);
    pvr_s3d_cut_begin(&sw->cut, &cp);
    r->s3d_cut_level = -1;
    r->s3d_cut_eps_px = PVR_S3D_CUT_OFF_PX;
    if (!cp.on) return 0;
    memset(sw->cross, 0, np);
    u32 cur = 0xFFFFFFFFu;
    int on = 0;
    f32 zlo = 1e30f, zhi = -1e30f;
    for (u32 tr = 0; tr < f->ntris; tr++) {
        u32 pi = f->tri_poly[tr];
        if (pi != cur) {
            if (on) sw->cross[cur] = (u8)pvr_s3d_cut_zcross(&cp, zlo, zhi);
            cur = pi;
            on = pi < np && t->s3d_cls[pi] == PVR_S3D_WORLD;
            zlo = 1e30f, zhi = -1e30f;
        }
        if (!on) continue;
        const PvrVert *v = &f->verts[tr * 3];
        for (int q = 0; q < 3; q++) { /* a NaN compares false: never part of the range */
            if (v[q].z < zlo) zlo = v[q].z;
            if (v[q].z > zhi) zhi = v[q].z;
        }
    }
    if (on) sw->cross[cur] = (u8)pvr_s3d_cut_zcross(&cp, zlo, zhi);
    S3dRun k = {0, 0, 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0};
    u32 lpi = 0xFFFFFFFFu;
    for (u32 i = 0; i < lim; i++) {
        u32 tr = f->order[i], pi = f->tri_poly[tr];
        if (pi != lpi) {
            if (UNLIKELY(hud_skip != NULL) && (hud_skip[pi] & PVR_HUD)) continue;
            lpi = pi;
            s3d_run_poly(&k, &f->polys[pi], pi < np ? t->s3d_cls[pi] : (u32)PVR_S3D_WORLD);
        }
        if (pi >= np || !sw->cross[pi]) continue;
        PvrS3dCutWhere w = {k.bid, i, k.inplace};
        pvr_s3d_cut_plan(&sw->cut, &f->verts[tr * 3], &w);
    }
    pvr_s3d_cut_plan_end(&sw->cut);
    r->s3d_cut_level = sw->cut.level;
    r->s3d_cut_eps_px = sw->cut.eps_px;
    r->s3d_cut_want = sw->cut.want;
    return sw->cut.p.on && sw->cut.want;
}

/* Batch b ends at *pp; the cut triangles kept for it are written after it: one batch of their pieces (drawn in a pair
 * only, S3DV_PIECES: indices into the split buffer, base 0) and one of the triangles whole (drawn with one eye only,
 * S3DV_PARENTS: indices from base pbase, b's), both with b's state; then with reopen a continuation of b (count 0) for
 * what follows. Returns the batch to go on with: the continuation; without reopen the last batch written (the
 * parents'), whose end is *pp, so that the caller's closing count of it changes nothing. With no room left in the batch table the
 * triangles go back whole into b in their place (a pair then draws them with the bend), counted in s3d_cut_drop. */
static Batch *s3d_emit(const RjJob *j, RjResult *r, S3dWork *sw, Batch *b, u16 *ib, u16 **pp, u32 *npc, u32 *npa,
                       u32 pbase, int reopen) {
    u32 n = (u32)(*pp - ib);
    b->count = n - b->first;
    if (r->nbatches + 4u > MAX_BATCHES || pbase != b->base) { /* +4: two here, a continuation, a batch poly_batch made */
        memcpy(*pp, sw->pend_parent, *npa * sizeof(u16));
        *pp += *npa;
        b->count += *npa;
        r->s3d_cut_drop += *npa / 3u;
    } else {
        Batch *sb = &j->tgt.batches[r->nbatches++];
        *sb = *b;
        sb->first = (n + 3) & ~3u;
        sb->count = *npc;
        sb->base = 0;
        sb->s3dv = S3DV_PIECES;
        memcpy(ib + sb->first, sw->pend_piece, *npc * sizeof(u16));
        n = sb->first + sb->count;
        Batch *pb = &j->tgt.batches[r->nbatches++];
        *pb = *b;
        pb->first = (n + 3) & ~3u;
        pb->count = *npa;
        pb->base = pbase;
        pb->s3dv = S3DV_PARENTS;
        memcpy(ib + pb->first, sw->pend_parent, *npa * sizeof(u16));
        n = pb->first + pb->count;
        r->s3d_nsplit += 2;
        *pp = ib + n;
        b = pb;
        if (reopen) {
            Batch *cb = &j->tgt.batches[r->nbatches++];
            *cb = *sb;           /* b's state (the pieces' batch is b's copy) */
            cb->base = pbase;
            cb->s3dv = 0;
            cb->first = (n + 3) & ~3u;
            cb->count = 0;
            *pp = ib + cb->first;
            b = cb;
        }
    }
    *npc = *npa = 0;
    return b;
}

/* The batch loop of a pair build with cuts: rj_build's loop (the HUD skip, poly_batch, window_move, the indices) plus
 * the cut, for the triangles of flagged polygons in the order and places of s3d_build_cut's counting pass. A cut
 * triangle's pieces and the triangle itself wait (pend_*) and are written by s3d_emit: in place (the translucent list
 * and every batch that does not both test and write depth with greater or greater-equal) before the next uncut
 * triangle of their batch, else after their batch. Both eyes draw the same batches (the right eye's words are the left
 * eye's). Returns the triangles indexed; *pb, *pp as rj_build's b and p. */
static u32 s3d_loop_cut(const RjJob *j, const RjTarget *t, RjResult *r, const u8 *hud_skip, u32 lim, Batch **pb,
                        u16 **pp, TexMemo *tm) {
    const PvrFrame *f = j->f;
    const u32 *order = f->order, *tri_poly = f->tri_poly;
    S3dWork *sw = t->s3d_work;
    PvrS3dCut *cx = &sw->cut;
    u32 np = pvr_frame_npolys(f);
    if (np > RJ_MAX_POLYS) np = RJ_MAX_POLYS;
    u16 *ib = t->gb->idx;
    u16 *p = *pp;
    Batch *b = *pb;
    u32 cur_poly = 0xFFFFFFFFu, base = 0, i;
    u32 npc = 0, npa = 0, pbase = 0;
    S3dRun k = {0, 0, 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0};
    for (i = 0; i < lim; i++) {
        u32 tr = order[i];
        u32 pi = tri_poly[tr];
        if (pi != cur_poly) {
            if (UNLIKELY(hud_skip != NULL) && (hud_skip[pi] & PVR_HUD)) continue;
            cur_poly = pi;
            s3d_run_poly(&k, &f->polys[pi], pi < np ? t->s3d_cls[pi] : (u32)PVR_S3D_WORLD);
            Batch *nb = poly_batch(j, r, pi, tr, b, (u32)(p - ib), base, tm);
            if (!nb) break;
            if (nb != b) {
                if (npc) { /* b is closed: its waiting triangles go after it, before nb (made again after them) */
                    Batch keep = *nb;
                    r->nbatches--;
                    u16 *e = ib + b->first + b->count;
                    s3d_emit(j, r, sw, b, ib, &e, &npc, &npa, pbase, 0);
                    nb = &j->tgt.batches[r->nbatches++];
                    *nb = keep;
                    nb->first = ((u32)(e - ib) + 3) & ~3u;
                }
                b = nb;
                p = ib + b->first;
            }
        }
        u32 rel = tr - base;
        if (UNLIKELY(rel >= WIN_TRIS)) { /* outside the 16-bit window: the waiting triangles first (their base) */
            if (npc) b = s3d_emit(j, r, sw, b, ib, &p, &npc, &npa, pbase, 1);
            Batch *nb = window_move(j, r, b, tr, (u32)(p - ib), &base);
            if (!nb) break;
            b = nb;
            p = ib + b->first + b->count;
            rel = tr - base;
        }
        u32 v = rel * 3;
        if (pi < np && sw->cross[pi]) {
            const PvrVert *tv = &f->verts[tr * 3];
            int m = pvr_s3d_cut_mask(&cx->p, tv);
            if (m) {
                PvrS3dCutWhere w = {k.bid, i, k.inplace};
                PvrS3dCutOut o;
                if (pvr_s3d_cut_tri(cx, tv, m, &w, &o)) {
                    if (!npc) pbase = base;
                    for (u32 q = 0; q < 3u * o.npieces; q++) sw->pend_piece[npc++] = (u16)(o.vfirst + cx->idx[o.ifirst + q]);
                    sw->pend_parent[npa++] = (u16)v;
                    sw->pend_parent[npa++] = (u16)(v + 1);
                    sw->pend_parent[npa++] = (u16)(v + 2);
                    continue;
                }
            }
        }
        if (npc && k.inplace) b = s3d_emit(j, r, sw, b, ib, &p, &npc, &npa, pbase, 1); /* an uncut one after pieces */
        p[0] = (u16)v;
        p[1] = (u16)(v + 1);
        p[2] = (u16)(v + 2);
        p += 3;
    }
    if (npc && b) b = s3d_emit(j, r, sw, b, ib, &p, &npc, &npa, pbase, 0);
    *pb = b;
    *pp = p;
    return i;
}

