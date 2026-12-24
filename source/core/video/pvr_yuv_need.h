#pragma once
/* The part of a movie picture that a frame can sample: the 3DS renderer decodes no more than that (pvr_c3d.c). Pure, so
 * that tests/ta_strips_check.c runs it too.
 *
 * Movie pictures (scan-order YUV) are 512x512 textures of which the movies show 320x448: u to 319.5/512,
 * v to 448/512, clamped (TSP 2091A476). The texels the frame's triangles with this texture can sample:
 * columns [0, *cols) and image rows [0, *rows) of the w x h texture. Bilinear filtering at texel coordinate
 * s = u * w reads texels floor(s - 0.5) and the next one, so s <= umax reaches floor(umax * w) + 1 at most;
 * the region adds one texel to that and is rounded up to whole tiles by the decode (the movies: 328 x 456).
 * A coordinate below 0 reads texel 0 when it is clamped; a triangle without the clamp in U (V) can reach any
 * column (row): then all of them. A frame without such a triangle (scan 0) also gets all.
 *
 * It runs on the emulation thread at the post, before the job completes the frame: a triangle whose vertices are not
 * there yet (it came in a display list the job decodes, ta_defer) can reach anything, so it gets all too. The game's
 * movies send their picture ahead of those lists. */
#include "core/video/ta.h"

static inline void pvr_yuv_need(const PvrFrame *f, u32 tcw, u32 sz, u32 w, u32 h, int scan, u32 *cols, u32 *rows) {
    float umax = 0.0f, vmax = 0.0f;
    int allu = !scan, allv = !scan, any = 0;
    for (u32 t = 0; scan && t < f->ntris; t++) {
        const PvrPoly *p = &f->polys[f->tri_poly[t]];
        if (p->tcw != tcw || (p->tsp & 0x3F) != sz || !((p->isp >> 25) & 1)) continue;
        any = 1;
        if (ta_tri_waits(f, t)) { allu = allv = 1; continue; }
        allu |= !((p->tsp >> 16) & 1);
        allv |= !((p->tsp >> 15) & 1);
        const PvrVert *v = &f->verts[t * 3];
        for (int k = 0; k < 3; k++) {
            if (!(v[k].u <= umax)) umax = v[k].u;   /* a NaN is not <= either: then it is not below 4096 below */
            if (!(v[k].v <= vmax)) vmax = v[k].v;
        }
    }
    if (!any || !(umax < 4096.0f) || !(vmax < 4096.0f)) allu = allv = 1;
    *cols = allu ? w : (u32)(umax * (float)w) + 2;
    *rows = allv ? h : (u32)(vmax * (float)h) + 2;
    if (*cols > w) *cols = w;
    if (*rows > h) *rows = h;
}
