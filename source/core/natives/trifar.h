#pragma once
/* The far triangles of the sphere query (0x8C029B00; docs/design/natives.md, "The sphere query's far triangles").
 *
 * The game tests a moving sphere against a list of candidate triangles. For every candidate it builds the triangle's
 * own frame (cross product, unit normal, two arc cosines, two arc tangents, two rotations, four transforms) and only
 * then looks at distances. trifar_far tells in the world's own coordinates which candidates that work cannot call hit;
 * trifar_ahead how many candidates the loop can step over from one on. Pure functions of the sphere, the triangles and
 * two words: the native (trifar.c), the host's shadow check and forged test (platform/host/tricheck.c) and
 * tests/trifar_check.c compile the same text.
 *
 * The game's test, for a sphere of radius r whose centre moves from w to w + v (relative to vertex 0): the points on
 * that segment r / 2 apart, and its end; a point hits when its height over the triangle's plane is at most r and the
 * three edge functions of its foot do not differ in sign. trifar_far says "cannot hit" only when all points of the
 * segment are on one side of the plane and farther from it than r, or all outside one same edge, by the margins below.
 *
 * The margins. The cross product here is the game's, operation for operation and in the same rounding mode, so what
 * is left are the errors of the game's frame: it turns the unit normal into two 16-bit angles and rotates by them.
 *   - The game's "up" is the computed normal tilted by an angle t. Each angle is cut to 1/65536 turn: 9.6e-5 rad. The
 *     unit normal's height is cut at every step on its way, which counts next to a flat triangle, where the arc cosine
 *     turns the last bits into up to 6e-4 rad. Over every mantissa and every slope: t < 7.0e-4.
 *   - The points are sums of up to 2 |v| / r + 1 truncated steps, each off by up to one ulp (2^-23) of its size, and as
 *     many ulp past the end: with |v| <= TRIFAR_STEPS * r at most 1.3e-4 of |w| + |v|.
 *   - A height is off by t times the distance: 8.3e-4 (|w| + |v|) in all. The plane test's margin is
 *     TRIFAR_M0 + TRIFAR_MR (|w| + |v|), at least 4.7 times that.
 *   - An edge function is off by at most t times the edge's length times the point's distance from the edge's line. Next
 *     to a triangle whose edges are perpendicular to its computed normal the tilt acts on the point's height alone, but
 *     three points close to one line have a cross product that is only the rounding of its products, and that can lie
 *     along the line. So TRIFAR_MP (|w| + |v|) takes the tilt over the whole distance, and the points: at least 2.3
 *     times both, for any triangle. (A point outside the edge that vertex 0 is not on is no farther from its line than
 *     from vertex 0, but for the cross product's rounding.) TRIFAR_M0 + TRIFAR_MR R (R: the plane test's distance, which
 *     no height of a hit passes) comes on top, and TRIFAR_MX (edges)(all lengths) is for the products' rounding.
 * Sizes are sums of absolute components, never less than the length.
 *
 * Not decided here (0: the original code runs): a NaN or an infinity anywhere (every compare fails on it), a triangle
 * without area, a sphere without motion, sizes from TRIFAR_BIG on, a motion of more than TRIFAR_STEPS radii, a wall that
 * leans by less than anything a stage holds (trifar_class). */
#include <math.h>
#include <string.h>

#include "core/types.h"

#ifndef TRIFAR_PLANT
#define TRIFAR_PLANT(k) 0 /* planted faults, to prove the tests: 1 no margins, 2 one edge's sign, 3 one end of the
                           * segment forgotten, 4 no leftover rule, 5 no rule for the 16th hit, 6 fr12 as it was,
                           * 7 no rule for a frame that is not turned over, 8 an edge margin that covers the tilt over
                           * the height only, 9 the last push's answers taken for any other one */
#endif

#define TRIFAR_M0 (TRIFAR_PLANT(1) ? 0.0f : 0.02f)
#define TRIFAR_MR (TRIFAR_PLANT(1) ? 0.0f : 1.0f / 256.0f)
#define TRIFAR_MP (TRIFAR_PLANT(1) ? 0.0f : TRIFAR_PLANT(8) ? 1.0f / 2048.0f : 1.0f / 512.0f)
#define TRIFAR_MX (TRIFAR_PLANT(1) ? 0.0f : 1.0f / 65536.0f)
#define TRIFAR_BIG 1.0e6f
#define TRIFAR_STEPS 256.0f
#define TRIFAR_AREA2 1.0e-12f /* the cross product's squared length: above this a triangle with an area */
#define TRIFAR_LEAN 0x1p-80f  /* a cross product's height below this but not 0: such a wall */

/* |x| + |y| + |z| */
static inline f32 trifar_l1(f32 x, f32 y, f32 z) { return fabsf(x) + fabsf(y) + fabsf(z); }

/* s: the sphere's record (radius; centre x y z; motion x y z). t: the triangle's vertices (x y z of each).
 * 0: may hit. 1: all points too far from the plane. 2: all points outside one same edge. */
static inline int trifar_far(const f32 *restrict s, const f32 *restrict t) {
    const f32 r = s[0], vx = s[4], vy = s[5], vz = s[6];
    const f32 wx = s[1] - t[0], wy = s[2] - t[1], wz = s[3] - t[2];
    const f32 ax = t[3] - t[0], ay = t[4] - t[1], az = t[5] - t[2];
    const f32 bx = t[6] - t[0], by = t[7] - t[1], bz = t[8] - t[2];
    /* the game's cross product (0x8C027360: the same products and differences; truncation is symmetric) */
    const f32 nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
    const f32 nn = nx * nx + ny * ny + nz * nz;
    const f32 lv = trifar_l1(vx, vy, vz), q = trifar_l1(wx, wy, wz) + lv;
    const f32 la = trifar_l1(ax, ay, az), lb = trifar_l1(bx, by, bz), all = q + (la + lb);
    /* a sphere that moves, not too far for its size; a triangle; sizes in range; no such wall */
    if (!(lv > 0.0f && lv <= TRIFAR_STEPS * r && nn > TRIFAR_AREA2 && all + r < TRIFAR_BIG)) return 0;
    if (fabsf(ny) < TRIFAR_LEAN && ny != 0.0f) return 0;
    /* the heights of the segment's ends, times the cross product's length */
    const f32 d0 = nx * wx + ny * wy + nz * wz;
    const f32 d1 = TRIFAR_PLANT(3) ? d0 : d0 + (nx * vx + ny * vy + nz * vz);
    const f32 far = r + (TRIFAR_M0 + TRIFAR_MR * q), lim = far * far * nn;
    if (d0 * d0 > lim && d1 * d1 > lim && (d0 > 0.0f) == (d1 > 0.0f)) return 1;
    /* the edge functions of the ends, positive inside, times the cross product's length: edge 0-1 (a), edge 2-0 (c),
     * and edge 1-2 (b) from the sum of the three, the squared length */
    const f32 ex = ny * az - nz * ay, ey = nz * ax - nx * az, ez = nx * ay - ny * ax; /* cross product x edge 0-1 */
    f32 gx = by * nz - bz * ny, gy = bz * nx - bx * nz, gz = bx * ny - by * nx;       /* edge 0-2 x cross product */
    if (TRIFAR_PLANT(2)) { gx = -gx; gy = -gy; gz = -gz; }
    const f32 a0 = ex * wx + ey * wy + ez * wz, a1 = a0 + (ex * vx + ey * vy + ez * vz);
    const f32 c0 = gx * wx + gy * wy + gz * wz, c1 = c0 + (gx * vx + gy * vy + gz * vz);
    const f32 b0 = nn - a0 - c0, b1 = nn - a1 - c1;
    const f32 lc = trifar_l1(bx - ax, by - ay, bz - az);
    const f32 m = TRIFAR_M0 + TRIFAR_MR * far + TRIFAR_MP * q, x = TRIFAR_MX * (la + lb) * all;
    const f32 ln = -trifar_l1(nx, ny, nz), ma = ln * (la * m + x), mb = ln * (lc * m + x), mc = ln * (lb * m + x);
    if ((a0 < ma && a1 < ma) || (b0 < mb && b1 < mb) || (c0 < mc && c1 < mc)) return 2;
    return 0;
}

/* What a candidate's run leaves in memory that not every candidate's run does: the arc cosine and the arc tangent call
 * deeper functions for an argument that is not special, whose words stay below the routine's frame, and a NaN they
 * return sets the C library's error word. The argument is computed as the game computes it, bit for bit. (The arc cosine
 * halves a small one. Below 2^-125 that gives zero, and it stops half way: it leaves some of these words. No sizes in
 * range get there but with a cross product below TRIFAR_LEAN, and such a candidate is not stepped over.) */
#define TRIFAR_ACOS 1  /* the arc cosine's deeper calls: every such word */
#define TRIFAR_ATAN 2  /* the arc tangent's: all of them but the arc cosine's two deepest words */
#define TRIFAR_ERRNO 4 /* the error word */
static inline int trifar_class(const f32 *restrict t) {
    const f32 ax = t[3] - t[0], ay = t[4] - t[1], az = t[5] - t[2];
    const f32 bx = t[6] - t[0], by = t[7] - t[1], bz = t[8] - t[2];
    f32 nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
    const f32 len = sqrtf(nx * nx + ny * ny + nz * nz);
    if (len == 0.0f) return TRIFAR_ERRNO; /* the game's normal is then (0, 1, 0) */
    const f32 k = 1.0f / len, y = fabsf(ny * k);
    int c = y >= 0x1p-125f && y < 1.0f ? TRIFAR_ACOS : y <= 1.0f ? 0 : TRIFAR_ERRNO;
    nx *= k;
    nz *= k;
    if (nx == 0.0f && nz == 0.0f) return c | TRIFAR_ERRNO;
    if (nx == 0.0f || nz == 0.0f) return c;
    const f32 z = fabsf(nx / nz);
    return z > 0.0f && z < 4294967296.0f && z != 1.0f ? c | TRIFAR_ATAN : c;
}

/* On which side of the triangle's plane the game's frame has the centre: 1 above, -1 below, 0 not sure. Not sure is
 * also a unit normal whose height came out past 1: its arc cosine is a NaN, so the frame of a triangle that faces down
 * is not turned over (its heights and its edge functions all change sign, which decides no hit). */
static inline int trifar_side(const f32 *restrict s, const f32 *restrict t) {
    const f32 wx = s[1] - t[0], wy = s[2] - t[1], wz = s[3] - t[2];
    const f32 ax = t[3] - t[0], ay = t[4] - t[1], az = t[5] - t[2];
    const f32 bx = t[6] - t[0], by = t[7] - t[1], bz = t[8] - t[2];
    const f32 nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
    const f32 nn = nx * nx + ny * ny + nz * nz, up = ny * (1.0f / sqrtf(nn));
    if (!(fabsf(up) <= 1.0f) && !TRIFAR_PLANT(7)) return 0;
    const f32 d = nx * wx + ny * wy + nz * wz, m = TRIFAR_M0 + TRIFAR_MR * trifar_l1(wx, wy, wz);
    return d * d > m * m * nn ? (d > 0.0f ? 1 : -1) : 0;
}

#ifdef TRIFAR_VERT /* TRIFAR_VERT(p): the vertices of the triangle record at guest address p, or NULL */
/* the record's flags, which follow the vertices: a two-sided triangle? */
static inline int trifar_two_sided(const f32 *restrict t) { u32 v; memcpy(&v, t + 9, 4); return (v & 0x00800000u) != 0; }
#ifndef TRIFAR_NOTE
#define TRIFAR_NOTE(k) ((void)0) /* the host's counters: 0 a distance test, 1 a class */
#endif
static inline int trifar_far_at(const f32 *restrict s, u32 p) {
    const f32 *t = TRIFAR_VERT(p);
    TRIFAR_NOTE(0);
    return t && trifar_far(s, t);
}
static inline int trifar_class_at(u32 p) {
    const f32 *t = TRIFAR_VERT(p);
    TRIFAR_NOTE(1);
    return t ? trifar_class(t) : 0;
}

/* What the look-ahead keeps from one push of the loop to the next, so that a long list is not looked through again for
 * every candidate. The loop runs every candidate that is not stepped over, so the next push is known; at any other one
 * (a new query) all of it starts anew. What is kept never lets a candidate be stepped over: that is asked in the same
 * call. A place is a candidate's number from the list's end: the last one has 1. */
typedef struct TrifarRun {
    const u32 *list; /* the next push: its entry of the list, */
    s32 left;        /* the candidates left there, */
    f32 s[7];        /* the sphere */
    s32 till;        /* every candidate down to this place runs: those before it cannot be hit, */
    int may;         /* that one may be (0: a rule holds it back) */
    s32 low, could;  /* the places from low on have been asked whether they may be hit; how many of those to come may */
    s32 any, deep;   /* the last candidate with TRIFAR_ACOS or TRIFAR_ATAN, the last with TRIFAR_ACOS: their places,
                      * 0: none, -1: not looked for yet */
} TrifarRun;
static inline TrifarRun trifar_anew(s32 left) { /* nothing known, that many left */
    return (TrifarRun){.till = left + 1, .low = left + 1, .any = -1, .deep = -1};
}

/* How many of the candidates list[0 .. left - 1] the loop can step over from list[0] on. hits: the query's hits so far.
 * errno_set: the C library's error word holds what a candidate would write. The last candidate always runs, so that
 * the loop leaves its registers, its frame and the stack below it as before; so does the last one of each class of
 * trifar_class, whose words a later one would not write again. *rs: the radius with the sign that the last of them
 * leaves in a register which the next candidate's calls save on the stack: minus for a two-sided triangle seen from
 * below (one whose side is not sure runs). */
static inline s32 trifar_ahead(const f32 *restrict s, const u32 *restrict list, s32 left, u32 hits, int errno_set,
                               f32 *restrict rs, TrifarRun *restrict run) {
    if ((run->list != list || run->left != left || memcmp(run->s, s, sizeof run->s)) && !TRIFAR_PLANT(9)) {
        *run = trifar_anew(left);
        memcpy(run->s, s, sizeof run->s);
    }
    run->list = list + 1; /* the next push, should this candidate run */
    run->left = left - 1;
    if (left < 2) return 0;
    const int known = left >= run->till, may = known ? left == run->till && run->may : !trifar_far_at(s, list[0]);
    if (run->low > left) run->low = left; /* it was not asked yet, so none after it was */
    else run->could -= may;
    if (known || may) return 0;
    if (hits + (u32)left > 16u && !TRIFAR_PLANT(5)) {
        /* the 16th hit leaves the loop at once: while it can still come, which candidate is the last is not known */
        while (run->low > 2 && hits + (u32)run->could < 15u) {
            run->low--;
            run->could += !trifar_far_at(s, list[left - run->low]);
        }
        if (hits + (u32)run->could >= 15u) return 0; /* and the last one, which always runs */
    }
    if (run->deep < 0) {
        run->any = run->deep = 0;
        for (s32 at = 1; at <= left && !run->deep && !TRIFAR_PLANT(4); at++) {
            const int k = trifar_class_at(list[left - at]);
            if (!run->any && (k & (TRIFAR_ACOS | TRIFAR_ATAN))) run->any = at;
            if (k & TRIFAR_ACOS) run->deep = at;
        }
    }
    const s32 any = left - run->any, deep = left - run->deep; /* counted from list[0]; none, or gone by: never reached */
    s32 n = 0;
    run->may = 0;
    for (;;) {
        if (n == any || n == deep) break;
        if (!errno_set && (trifar_class_at(list[n]) & TRIFAR_ERRNO)) break;
        if (++n == left - 1) break;
        if (!trifar_far_at(s, list[n])) { run->may = 1; break; }
    }
    run->till = left - n;
    for (; n; n--) { /* one whose side is not sure runs, and so do all from it on: none of them can be the last */
        const f32 *t = TRIFAR_VERT(list[n - 1]);
        const int side = trifar_two_sided(t) ? trifar_side(s, t) : 1;
        *rs = side < 0 ? -s[0] : s[0];
        if (side) break;
    }
    if (n) {
        run->list = list + n;
        run->left = left - n;
    }
    return n;
}
#endif
