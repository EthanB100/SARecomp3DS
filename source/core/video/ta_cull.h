#pragma once
/* The draw order's off-screen cull of translucent triangles (ta.c, "The cull"), as pure functions of the corners'
 * float bits, so that tests/ta_cull_check.c can test them apart from ta.c.
 *
 * A triangle is culled when all its corners lie beyond one edge of [-m, Wc + m] x [0, Hc]: Wc = max(W, 640),
 * Hc = max(H, 480), m the extra margin on the left and right (0 in every frame but one the 3D build draws as a
 * pair: there an eye shifts a vertex by up to m frame pixels sideways, so a triangle just beyond a side edge can come
 * into view; ta.h g_ta_cull_xpad). The tests are integer compares of the float bits (from +0 up, floats order like
 * their bits; a negative float's bits grow with its size): no VFP compare, as the test runs for every translucent
 * triangle. A NaN or -0 corner never counts as beyond.
 *
 * With m = 0 the three values are exactly the ones ta.c used before the margin existed (x0b 0x80000000, the left test
 * then is the old below0_bits), so the order is bit for bit the same; tests/ta_cull_check.c compares both forms. */
#include "core/types.h"
#include "core/video/ta.h"

typedef struct TaCull {
    u32 x0b; /* 0x80000000 | the bits of m: x is beyond the left edge when x < -m */
    u32 wb;  /* the bits of Wc + m (positive) */
    u32 hb;  /* the bits of Hc */
} TaCull;

/* The bounds of a render area w x h with the extra side margin m (frame pixels; anything but a finite m > 0 is 0). */
static inline TaCull ta_cull_make(f32 w, f32 h, f32 m) {
    TaCull c;
    if (!(m > 0.0f && m < 1e6f)) m = 0.0f;
    c.x0b = 0x80000000u | f2u(m);
    c.wb = f2u((w > 640.0f ? w : 640.0f) + m);
    c.hb = f2u(h > 480.0f ? h : 480.0f);
    return c;
}

/* Float bits b below the negative bound whose bits are nb (nb = 0x80000000 | bits of m, m >= 0 finite): b < -m,
 * -inf included, NaN and -0 not. For nb = 0x80000000 this is "b < 0". */
static inline int ta_cull_below(u32 b, u32 nb) { return b - (nb + 1u) <= 0xFF800000u - (nb + 1u); }
/* lim < b <= +inf for lim the bits of a positive float (not NaN). */
static inline int ta_cull_above(u32 b, u32 lim) { return b - (lim + 1u) <= 0x7F800000u - (lim + 1u); }

/* All corners of v beyond one edge. */
static inline int ta_cull_offscreen(const PvrVert *v, const TaCull *c) {
    const u32 x0 = f2u(v[0].x), x1 = f2u(v[1].x), x2 = f2u(v[2].x);
    const u32 y0 = f2u(v[0].y), y1 = f2u(v[1].y), y2 = f2u(v[2].y);
    const u32 xb = c->x0b, wb = c->wb, hb = c->hb;
    return (ta_cull_below(x0, xb) && ta_cull_below(x1, xb) && ta_cull_below(x2, xb)) ||
           (ta_cull_above(x0, wb) && ta_cull_above(x1, wb) && ta_cull_above(x2, wb)) ||
           (ta_cull_below(y0, 0x80000000u) && ta_cull_below(y1, 0x80000000u) && ta_cull_below(y2, 0x80000000u)) ||
           (ta_cull_above(y0, hb) && ta_cull_above(y1, hb) && ta_cull_above(y2, hb));
}
