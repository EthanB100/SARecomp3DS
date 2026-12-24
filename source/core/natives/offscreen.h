#pragma once
/* What lies outside the picture (docs/design/natives.md, "What lies outside the picture"): the switch, and the question.
 *
 * The game leaves a model out when the sphere around it is out of view. That test is coarse, and its last comparison, the
 * one for the lower edge, takes the numbers of the sides (the game's own slip, onepass_draw.h). So about one drawn model in
 * six has every point outside the picture, and nearly every triangle that the near plane cuts lies there too. Their
 * vertices were made, sent, turned into triangles and thrown away by the chip.
 *
 * Here is the question alone, on the points as the transform leaves them: x and y in dots of the picture, 1/z. If all
 * corners of a triangle lie beyond one same edge, nothing of it can be seen. off_code tells beyond which edges a point
 * lies, one bit an edge; the AND over the points tells whether there is one for all of them.
 *
 * A point behind the eye (1/z below 0) has been turned round the picture's middle by the division, so there the
 * comparisons turn round as well. In the game's view coordinates "beyond the left edge" is then X < -(cx + 32) z on both
 * sides of the eye: a half space. A triangle with its corners in a half space lies in it whole, and so does what the near
 * plane leaves of it. A point on the eye's plane, an infinity and no number at all lie nowhere: 0.
 *
 * The edges are 32 dots out, for the rounding of the transform and of the clipper and for 3D, where each eye sees up to 25
 * dots past the sides (core/video/pvr_s3d.h pvr_s3d_cull_pad). The compares are on the floats' bits: no waiting for the
 * FPU's flags, and nothing depends on a rounding mode.
 *
 * OFF_PLANT(61..64): the planted faults of tests/offscreen_check.c; 0 elsewhere. */
#include "core/types.h"

/* What lies outside the picture is not sent to the chip (docs/design/natives.md, "What lies outside the picture"),
 * a bit per part, read at every model, by the fused draw only (drawglue.h):
 *   NJO_CLEAR   1  the strips of a model with every point in front of the near plane and beyond one same edge
 *   NJO_NEAR    2  the clip walk of a model with points on both sides of the near plane, all beyond one same edge
 *   NJO_CUT     4  in every other model, a triangle that the near plane cuts and whose corners lie beyond one same edge
 * The game's state is the same either way, every word and register of it: only the TA gets fewer vertices, and the depth
 * range of the picture has the missing ones all the same (ta.h ta_z_has). Only for a picture of 640 x 480 (ta.h g_ta_640).
 * NJO_BUILT: the bits that exist in this tree. 3DS config offscreen, host SA_OFFSCREEN=mask (0 unless named: the gates'
 * reference lines have the TA's bytes in them). Defined in njdraw.c. */
#define NJO_CLEAR   1
#define NJO_NEAR    2
#define NJO_CUT     4
#define NJO_BUILT   (NJO_CLEAR | NJO_NEAR | NJO_CUT)
extern int g_offscreen;
/* The model being drawn (onepass_draw.h md_draw sets it after the transform and clears it at the end). */
typedef struct NjOut {
    u32 on;         /* 1: it lies outside the picture, and its part is on */
    u32 zlo, zhi;   /* the least and the greatest 1/z of its points in front of the near plane, as bits (its cut triangles: 1.0) */
    u32 models, tris, cuts; /* since the start: models left out, their triangles, and cut triangles of other models */
} NjOut;
extern NjOut g_nj_out;

#ifndef OFF_PLANT
#define OFF_PLANT(k) 0
#endif

typedef u32 __attribute__((may_alias)) OffU32;

/* the floats beyond an edge, by their bits: the first one, and how many more follow it to the last finite one */
#define OFF_LO 0xC2000001u                              /* below -32 */
#define OFF_LO_N (0xFF7FFFFFu - OFF_LO)
#define OFF_X1 0x44280001u                              /* above 640 + 32 */
#define OFF_X1_N (0x7F7FFFFFu - OFF_X1)
#define OFF_Y1 0x44000001u                              /* above 480 + 32 */
#define OFF_Y1_N (0x7F7FFFFFu - OFF_Y1)

/* a finite float above -32 (v: its bits); a finite one below the positive one whose bits are b */
static inline u32 off_above_lo(u32 v) { return v < 0x7F800000u || v - 0x80000000u < 0x42000000u; }
static inline u32 off_below(u32 v, u32 b) { return v < b || v - 0x80000000u < 0x7F800000u; }

/* The edges that the point p (x, y, 1/z) lies beyond: 1 left, 2 right, 4 above, 8 below. */
static inline u32 off_code(const OffU32 *p) {
    const u32 x = p[0], y = p[1], w = p[2];
    if (LIKELY(w - 1u < 0x7F7FFFFFu) || OFF_PLANT(61))
        return (u32)(x - OFF_LO <= OFF_LO_N) | (u32)(x - OFF_X1 <= OFF_X1_N) << 1 | (u32)(y - OFF_LO <= OFF_LO_N) << 2 |
               (u32)(y - OFF_Y1 <= OFF_Y1_N) << 3;
    if (w - 0x80000001u < 0x7F7FFFFFu)
        return off_above_lo(x) | off_below(x, 0x44280000u) << 1 | off_above_lo(y) << 2 | off_below(y, 0x44000000u) << 3;
    return 0;
}

/* The n points at p (16 bytes each), all of them in front of the near plane; m: the edges that the first one lies beyond.
 * 1: all lie beyond one same edge. *lo, *hi: the least and the greatest of their 1/z, as bits; 0 as well when one of them
 * is not a normal float in the range that the picture's depths count (ta.c z_range). */
static inline int off_clear(const OffU32 *restrict p, u32 n, u32 m, u32 *restrict lo, u32 *restrict hi) {
    static const struct { u32 at, base, span; } k_edge[4] = { /* at: 0 x, 1 y */
        {0, OFF_LO, OFF_LO_N}, {0, OFF_X1, OFF_X1_N}, {1, OFF_LO, OFF_LO_N}, {1, OFF_Y1, OFF_Y1_N}};
    const OffU32 *const end = p + 4 * n;
    for (; m; m &= m - 1u) {
        const u32 k = (u32)__builtin_ctz(m), base = k_edge[k].base, span = k_edge[k].span;
        const OffU32 *q = p + k_edge[k].at, *const e = end + k_edge[k].at;
        const s32 dz = 2 - (s32)k_edge[k].at;
        u32 a = 0xFFFFFFFFu, b = 0;
        do {
            if (q[0] - base > span) break;
            const u32 w = q[dz];
            if (w < a) a = w;
            if (w > b) b = w;
            q += 4;
        } while (q != e);
        if (q != e && !(OFF_PLANT(62) && q + 4 == e)) continue;
        *lo = a;
        *hi = b;
        return (a >= 0x00800000u && b <= 0x7149F2CAu) || OFF_PLANT(64);
    }
    return 0;
}

/* The same for points on both sides of the near plane, or behind the eye. *lo, *hi: of those in front of the near plane
 * alone (0x00800000 to below 1.0, as the clip walk has them); none: *lo > *hi. */
static inline int off_near(const OffU32 *restrict p, u32 n, u32 *restrict lo, u32 *restrict hi) {
    u32 m = 15, a = 0xFFFFFFFFu, b = 0;
    for (const OffU32 *const e = p + 4 * (OFF_PLANT(63) && n > 1 ? n - 1 : n); p != e; p += 4) {
        m &= off_code(p);
        if (!m) return 0;
        const u32 w = p[2];
        if (w - 0x00800000u < 0x3EFFFFFFu) {
            if (w < a) a = w;
            if (w > b) b = w;
        }
    }
    *lo = a;
    *hi = b;
    return 1;
}
