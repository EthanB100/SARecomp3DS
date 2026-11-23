/* The walk over a DMA chunk's 32-byte units: ta_param / param_size / ta_fifo_write's control logic on a TaParse (ta.c,
 * "Deferred DMA chunks"). Included twice by ta.c, once for each half of the split parse:
 *
 *   TA_WALK_DECODE 0  the emulation thread's SCAN, at the DMA: copies each unit to the context's buffer, keeps the
 *                     parser state, records the polygons (poly_record) and the triangle -> polygon index (tri_poly),
 *                     collects the list-end interrupts. Decodes no vertex.
 *   TA_WALK_DECODE 1  the DECODE, later, on whichever thread completes the frame: the same walk from the state the
 *                     SCAN started with, the polygon verdicts the SCAN recorded (TaRun.hv), decodes the vertices of
 *                     the strips and stores the triangles in the slots the SCAN reserved. Reads nothing but the chunk,
 *                     the verdicts and the state; writes only the vertex slots (and TaRun's own fields).
 *
 * One source for both, so that the two halves cannot disagree about where parameters and strips begin and end. The
 * old parse (ta_fifo_write, ta_param) stays as it is: the reference, and the path for everything that is not deferred.
 * Returns 1 when the chunk was walked to its end with no strip open; 0 when the chunk is not one this walk takes (the
 * caller then rolls back and parses the old way): a 64-byte parameter whose second half is not in the chunk, a
 * sprite, a strip left open at the end, or (SCAN) more list ends than the table holds. */
#if TA_WALK_DECODE
#define TA_WALK_FN ta_walk_decode
#else
#define TA_WALK_FN ta_walk_scan
#endif

static int TA_WALK_FN(TaRun *R, const u32 *src, u32 n) {
    TaParse *const s = &R->s;
    u32 i = 0;
#if !TA_WALK_DECODE
    const u32 pfd = g_ta_pld ? 32u : 0u; /* ta.h ta_pld: the prefetch distance in words (0: the line being read) */
#endif
    while (i < n) {
        const u32 *p = src + 8 * i;
        const u32 w0 = p[0];
        const u32 type = w0 >> 29;
#if !TA_WALK_DECODE
        __builtin_prefetch(p + pfd);
        if (type == 7 && s->vertex_size == 32 && s->poly_idx >= 0 && !s->is_modvol && !s->is_sprite) {
            /* the common case, a run of 32-byte vertices of the current polygon: copy them and count the strip's
             * triangles (what the switch below does for one vertex, with the state in locals) */
            TaCtx *const c = R->c;
            const u32 pidx = (u32)s->poly_idx;
            u32 sn = (u32)s->strip_n, nt = c->ntris, st = R->stored, cap = R->full ? 0 : c->cap_tris;
            u32 *tp = c->tri_poly;
            do {
                const u32 *q = src + 8 * i;
                __builtin_prefetch(q + pfd);
                const u32 qw = q[0];
                if ((qw >> 29) != 7) break;
                *(TaParam32 *)(R->dst + 8 * i) = *(const TaParam32 *)q;
                i++;
                if (sn >= 2) {
                    if (LIKELY(nt < cap)) {
                        tp[nt++] = pidx;
                        st++;
                    } else { /* the arrays must grow, or are full: scan_tri's rules */
                        c->ntris = nt;
                        R->stored = st;
                        scan_tri(R);
                        nt = c->ntris;
                        st = R->stored;
                        cap = R->full ? 0 : c->cap_tris;
                        tp = c->tri_poly;
                    }
                }
                sn = (qw >> 28) & 1 ? 0 : sn + 1;
            } while (i < n);
            c->ntris = nt;
            R->stored = st;
            s->strip_n = (int)sn;
            continue;
        }
#else
        if (type == 7 && s->vertex_size == 32 && s->poly_idx >= 0 && !s->is_modvol && !s->is_sprite && (s->pcw & 0x7Bu) == 0x0Au) {
            /* the common case again, DECODE's side: a run of 32-byte vertices of a Gouraud, packed-colour, 32-bit-UV,
             * textured polygon (vfast_vertex's format): a vertex is the parameter's words 1-7 unchanged, a triangle
             * (ring[0], ring[1], v) is stored if the SCAN stored it, and counts the z of the new vertex (and of the two
             * ring vertices with the strip's first triangle: the old inline path's rule, the same range as all three). */
            const int zl = s->list_type == PVR_LIST_OPAQUE || s->list_type == PVR_LIST_TRANS || s->list_type == PVR_LIST_PUNCH;
            u32 sn = (u32)s->strip_n, k = R->k;
            do {
                const u32 *q = src + 8 * i;
                const u32 qw = q[0];
                if ((qw >> 29) != 7) break;
                i++;
                const TaVertWords *const v = (const TaVertWords *)(q + 1);
                if (sn >= 2) {
                    if (LIKELY(k < R->nstore)) {
                        PvrVert *const o = &R->verts[(size_t)(R->tri0 + k) * 3];
                        *(TaVertPair *)o = *(const TaVertPair *)R->ring; /* (ring[0], ring[1], v) */
                        *(TaVertWords *)&o[2] = *v;
                        if (zl) {
                            if (sn == 2) { dec_z(R, f2u(R->ring[0].z)); dec_z(R, f2u(R->ring[1].z)); }
                            dec_z(R, v->w[2]);
                        }
                    }
                    k++;
                }
                *(TaVertWords *)&R->ring[sn & 1] = *v;
                sn = (qw >> 28) & 1 ? 0 : sn + 1;
            } while (i < n);
            R->k = k;
            s->strip_n = (int)sn;
            continue;
        }
#endif
        u32 units = 1;
        if (!(type == 7 && s->vertex_size == 32) && ta_size64(s, w0)) {
            if (i + 1 >= n) return 0; /* the second half is not in this chunk */
            units = 2;
        }
#if !TA_WALK_DECODE
        *(TaParam32 *)(R->dst + 8 * i) = *(const TaParam32 *)p;
        if (units == 2) *(TaParam32 *)(R->dst + 8 * (i + 1)) = *(const TaParam32 *)(p + 8);
#endif
        i += units;
        switch (type) {
        case 0: /* end of list */
#if !TA_WALK_DECODE
            if (s->list_type < 5) {
                if (R->nirq >= sizeof R->irq) return 0;
                R->irq[R->nirq++] = (u8)s->list_type;
                R->lists++;
            }
#endif
            s->list_type = LIST_NONE;
            s->poly_idx = -1;
            s->strip_n = 0;
            break;
        case 1: /* user tile clip */
#if !TA_WALK_DECODE
            s->uclip[0] = (u16)((p[4] & 0x3F) * 32);
            s->uclip[1] = (u16)((p[5] & 0xF) * 32);
            s->uclip[2] = (u16)(((p[6] & 0x3F) + 1) * 32);
            s->uclip[3] = (u16)(((p[7] & 0xF) + 1) * 32);
#endif
            break;
        case 4: /* polygon or modifier volume */
            if (s->list_type == LIST_NONE) s->list_type = (int)((w0 >> 24) & 7);
            s->pcw = w0;
            s->is_sprite = 0;
            if (s->list_type == PVR_LIST_OPAQUE_MOD || s->list_type == PVR_LIST_TRANS_MOD) {
                s->is_modvol = 1;
                s->vertex_size = 64;
                s->poly_idx = -1;
            } else {
                s->is_modvol = 0;
                s->vertex_size = poly_vertex_size(w0);
                const int col = (w0 >> 4) & 3, volume = (w0 >> 6) & 1;
                if (col == 2) {
                    const int ofs64 = poly_global_size(w0) == 64;
                    const u32 *fc = (ofs64 || volume) ? p + 8 : p + 4;
                    for (int k = 0; k < 4; k++) s->face[k] = fc[k];
                    if (ofs64 && !volume) for (int k = 0; k < 4; k++) s->face_ofs[k] = p[12 + k];
                }
                s->strip_n = 0;
#if !TA_WALK_DECODE
                s->poly_idx = poly_record(R->c, s->list_type, p, 0, s->uclip);
                R->hv[R->hvn++] = s->poly_idx >= 0;
#else
                s->poly_idx = R->hv[R->hvn++] ? 0 : -1;
#endif
            }
            break;
        case 5: /* sprite: the old path (its corner maths runs under the guest's rounding mode switch) */
            return 0;
        case 7: /* vertex */
            if (s->poly_idx < 0) break;
            if (s->is_sprite) return 0;
            if (s->is_modvol) break;
#if !TA_WALK_DECODE
            if (s->strip_n >= 2) scan_tri(R);
#else
            {
                PvrVert v;
                ta_dec_vertex(s, p, &v);
                if (s->strip_n >= 2) dec_emit(R, &R->ring[0], &R->ring[1], &v);
                R->ring[s->strip_n & 1] = v;
            }
#endif
            s->strip_n++;
            if ((w0 >> 28) & 1) s->strip_n = 0;
            break;
        default: /* 2 (object list set), 3, 6 */
            break;
        }
    }
    return s->strip_n == 0;
}
#undef TA_WALK_FN
