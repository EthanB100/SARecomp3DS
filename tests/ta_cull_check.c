/* The draw order's off-screen cull (core/video/ta_cull.h), with and without 3D's side margin.
 *
 * 1. Margin 0 is bit for bit the cull before the margin existed: the old test (below0_bits, above_bits, copied here
 *    as ta.c had them) against ta_cull_offscreen with ta_cull_make(w, h, 0), over special corner values (+-0, the
 *    edges, +-inf, NaNs of both signs, denormals, the largest floats) in every combination of a few, and over random
 *    float bits.
 * 2. A margin m of 5, 10, 15, 20 (and fractions) against a plain float reference: culled exactly when all corners have
 *    x < -m, or all x > max(W, 640) + m, or all y < 0, or all y > max(H, 480) (a NaN compares false, so it never
 *    counts as beyond; -0 is not below -m), with corners exactly at -m, W + m and one float step either side.
 * 3. ta_cull_make: a margin that is not a finite positive number is 0.
 * Prints one OK or FAIL line. */
#include "core/video/ta_cull.h"

#include <stdio.h>
#include <string.h>

static int g_fail;
static unsigned long g_checks;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(c)) {                                                                                                    \
            if (g_fail++ < 12) { printf("  fail: "); printf(__VA_ARGS__); printf("\n"); }                              \
        }                                                                                                              \
    } while (0)

static f32 u2f_(u32 u) { f32 f; memcpy(&f, &u, 4); return f; }

/* ta.c before the margin (copied) */
static int old_below0(u32 b) { return b - 0x80000001u <= 0x7F7FFFFFu; }
static int old_above(u32 b, u32 lim) { return b - (lim + 1u) <= 0x7F800000u - (lim + 1u); }
static int old_offscreen(const PvrVert *v, u32 wb, u32 hb) {
    const u32 x0 = f2u(v[0].x), x1 = f2u(v[1].x), x2 = f2u(v[2].x);
    const u32 y0 = f2u(v[0].y), y1 = f2u(v[1].y), y2 = f2u(v[2].y);
    return (old_below0(x0) && old_below0(x1) && old_below0(x2)) || (old_above(x0, wb) && old_above(x1, wb) && old_above(x2, wb)) ||
           (old_below0(y0) && old_below0(y1) && old_below0(y2)) || (old_above(y0, hb) && old_above(y1, hb) && old_above(y2, hb));
}

/* the plain float reference with margin m */
static int ref_offscreen(const PvrVert *v, f32 w, f32 h, f32 m) {
    f32 wc = (w > 640.0f ? w : 640.0f) + m, hc = h > 480.0f ? h : 480.0f;
    int l = 1, r = 1, t = 1, b = 1;
    for (int k = 0; k < 3; k++) {
        l &= v[k].x < -m;
        r &= v[k].x > wc;
        t &= v[k].y < 0.0f;
        b &= v[k].y > hc;
    }
    return l || r || t || b;
}

static u32 g_rng = 0x12345678u;
static u32 rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

int main(void) {
    static const f32 areas[][2] = {{640, 480}, {320, 240}, {704, 480}, {640, 512}, {32, 32}, {1024, 512}};
    const int na = (int)(sizeof areas / sizeof areas[0]);
    /* special values for x and y: the edges of every area, a step either side, and the awkward floats */
    const u32 fixed[] = {0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u,
                         0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0xFF800001u, 0x3F800000u, 0xBF800000u};
    const f32 edges[] = {640.0f, 480.0f, 704.0f, 512.0f, 1024.0f, 645.0f, 650.0f, 655.0f, 660.0f, 5.0f, 10.0f, 20.0f, 0.5f};
    u32 sp[sizeof fixed / 4 + 4 * (sizeof edges / 4)]; /* one for each of the first, four for each edge */
    int ns = 0;
    for (unsigned k = 0; k < sizeof fixed / 4; k++) sp[ns++] = fixed[k];
    for (unsigned k = 0; k < sizeof edges / 4; k++) {
        u32 b = f2u(edges[k]);
        sp[ns++] = b, sp[ns++] = b + 1, sp[ns++] = b - 1, sp[ns++] = b | 0x80000000u;
    }

    /* 1. margin 0 equals the old test */
    for (int a = 0; a < na; a++) {
        f32 w = areas[a][0], h = areas[a][1];
        TaCull c = ta_cull_make(w, h, 0.0f);
        u32 owb = f2u(w > 640.0f ? w : 640.0f), ohb = f2u(h > 480.0f ? h : 480.0f);
        CHECK(c.x0b == 0x80000000u && c.wb == owb && c.hb == ohb, "make(%g, %g, 0): %08X %08X %08X", w, h, c.x0b, c.wb, c.hb);
        /* x corners from the special set (all triples), y fixed inside, then the same for y */
        for (int i = 0; i < ns; i++)
            for (int j = 0; j < ns; j++)
                for (int k = 0; k < ns; k++)
                    for (int axis = 0; axis < 2; axis++) {
                        PvrVert v[3];
                        memset(v, 0, sizeof v);
                        u32 q[3] = {sp[i], sp[j], sp[k]};
                        for (int n = 0; n < 3; n++) {
                            if (axis == 0) v[n].x = u2f_(q[n]), v[n].y = 100.0f;
                            else v[n].y = u2f_(q[n]), v[n].x = 100.0f;
                        }
                        int o = old_offscreen(v, owb, ohb), nw = ta_cull_offscreen(v, &c);
                        CHECK(o == nw, "m 0 area %gx%g axis %d corners %08X %08X %08X: old %d new %d", w, h, axis, q[0], q[1], q[2], o, nw);
                    }
        for (int r = 0; r < 300000; r++) {
            PvrVert v[3];
            for (int n = 0; n < 3; n++) {
                u32 bx = rnd(), by = rnd();
                if (r & 1) bx = (bx & 0x807FFFFFu) | ((0x80u + (rnd() % 16u)) << 23) ; /* magnitudes 1 .. 65536 */
                if (r & 2) by = (by & 0x807FFFFFu) | ((0x80u + (rnd() % 16u)) << 23);
                v[n].x = u2f_(bx);
                v[n].y = u2f_(by);
            }
            int o = old_offscreen(v, owb, ohb), nw = ta_cull_offscreen(v, &c);
            CHECK(o == nw, "m 0 random %d: old %d new %d", r, o, nw);
        }
    }

    /* 2. a margin against the float reference */
    static const f32 margins[] = {5.0f, 10.0f, 15.0f, 20.0f, 0.25f, 19.2f, 25.0f, 1e-30f};
    for (unsigned mi = 0; mi < sizeof margins / 4; mi++)
        for (int a = 0; a < na; a++) {
            f32 m = margins[mi], w = areas[a][0], h = areas[a][1];
            TaCull c = ta_cull_make(w, h, m);
            f32 wc = (w > 640.0f ? w : 640.0f) + m;
            u32 xs[48];
            int nx = 0;
            for (unsigned k = 0; k < sizeof fixed / 4; k++) xs[nx++] = fixed[k];
            u32 bm = f2u(-m), bw = f2u(wc);
            xs[nx++] = bm, xs[nx++] = bm + 1, xs[nx++] = bm - 1, xs[nx++] = bw, xs[nx++] = bw + 1, xs[nx++] = bw - 1;
            xs[nx++] = f2u(-m * 0.5f), xs[nx++] = f2u(wc - m * 0.5f), xs[nx++] = f2u(w), xs[nx++] = f2u(-1e9f);
            for (int i = 0; i < nx; i++)
                for (int j = 0; j < nx; j++)
                    for (int k = 0; k < nx; k++) {
                        PvrVert v[3];
                        memset(v, 0, sizeof v);
                        v[0].x = u2f_(xs[i]), v[1].x = u2f_(xs[j]), v[2].x = u2f_(xs[k]);
                        v[0].y = v[1].y = v[2].y = 10.0f;
                        int e = ref_offscreen(v, w, h, m), g = ta_cull_offscreen(v, &c);
                        CHECK(e == g, "m %g area %gx%g x %08X %08X %08X: want %d got %d", m, w, h, xs[i], xs[j], xs[k], e, g);
                    }
            for (int r = 0; r < 200000; r++) {
                PvrVert v[3];
                for (int n = 0; n < 3; n++) {
                    v[n].x = (f32)((int)(rnd() % 2000u) - 600) + (f32)(rnd() % 4u) * 0.25f;
                    v[n].y = (f32)((int)(rnd() % 1200u) - 300);
                    if (!(rnd() % 50u)) v[n].x = u2f_(rnd());
                    if (!(rnd() % 50u)) v[n].y = u2f_(rnd());
                }
                int e = ref_offscreen(v, w, h, m), g = ta_cull_offscreen(v, &c);
                CHECK(e == g, "m %g random %d: want %d got %d", m, r, e, g);
            }
        }

    /* 3. what make takes as no margin */
    static const f32 nomargin[] = {0.0f, -0.0f, -5.0f};
    for (unsigned k = 0; k < sizeof nomargin / 4; k++) {
        TaCull c = ta_cull_make(640.0f, 480.0f, nomargin[k]);
        CHECK(c.x0b == 0x80000000u && c.wb == f2u(640.0f), "make(m %g)", nomargin[k]);
    }
    {
        TaCull c = ta_cull_make(640.0f, 480.0f, u2f_(0x7FC00000u));
        CHECK(c.x0b == 0x80000000u && c.wb == f2u(640.0f), "make(NaN)");
        c = ta_cull_make(640.0f, 480.0f, u2f_(0x7F800000u));
        CHECK(c.x0b == 0x80000000u && c.wb == f2u(640.0f), "make(inf)");
    }

    if (g_fail) printf("ta_cull: FAIL: %d of %lu checks failed\n", g_fail, g_checks);
    else printf("ta_cull: %lu checks (margin 0 = the cull before the margin; margins 5 to 20 = the float reference)\n", g_checks);
    return g_fail != 0;
}
