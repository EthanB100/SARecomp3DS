/* Check of the stereo cut at the pop-out limit (source/core/video/pvr_s3d_cut.h; host only, no game data).
 * Standalone:
 *   clang -O2 -std=c11 -Wall -ffp-contract=off -Isource tests/s3d_cut_check.c -o build/tests/s3d_cut.exe
 *   build/tests/s3d_cut.exe
 *
 * 1. The brute check (tests/s3d_brute.h, apart from the cutter) against a dense grid on random triangles: the grid
 *    never finds more, and finds nearly as much.
 * 2. Made triangles: a floor running from far to the near plane (cut, two pieces from one crossing edge or three
 *    from two), a vertex exactly on the knee, both ends equal, a zero-area triangle, NaN and infinite 1/w and x,
 *    a negative 1/w (not cut), 1/w 0 and under the shader's clamp (cut), a triangle off the widened screen, a short edge under the threshold.
 * 3. The new vertex: z is the knee's bits, x and y on the edge, u, v and both colours the perspective-correct mix of
 *    the ends computed in double (colours within half a step, equal ends copied).
 * 4. A shared edge given in both orders and from both triangles: the same bytes; no crack.
 * 5. Random triangles (a million): the pieces cover the parent (areas add up), keep its winding, lie on one side of
 *    the knee each, and with no shift draw the parent's picture (attributes at random points of each piece equal
 *    the parent's, within float precision); with the cut the brute error over the widened screen is at most eps for every piece and for
 *    every triangle left whole, at eps 0.12 and 0 and at S 6, 12, 18 and 24, Pop-out 0, 0.25, 0.5. Long slivers
 *    (a parent whose float coordinates alone move its weights by over 0.1 %) are counted, not judged, for the
 *    winding and the parent's picture: without that, 3 samples of the second million (S 18 and 24) are off by up
 *    to 0.8 % of a texture coordinate on slivers far under a pixel.
 * 6. The budget: triangles, vertices and extra batches (in place: two per run, after the parent: one per batch);
 *    past it (without the counting pass) the triangle is left whole and counted.
 * 7. The widened screen for random strengths, scales and pop-outs against a rectangle computed here.
 * 8. The seams of a mesh (shared vertices, bit for bit) that fits the budget, that does not fit it at eps, that no
 *    threshold fits, and that passes the batch budget alone: with the counting pass no edge is cut by one triangle
 *    and drawn whole by another; without it (the old way) the check finds such seams.
 * 9. The same bend: for every full strength (the game's 15 and 21 and the PC tools'), pop-out and screen distance, the
 *    shader's P' (pvr_s3d_vectors at 2,001 slider positions) is bit for bit pvr_s3d_pop_eff(P, S_full), and the
 *    cut's knee (pvr_s3d_cut_setup at S_full) is (1 + that) / Zc.
 * Exit code: 1 if any check failed. */
#include "core/video/pvr_s3d_cut.h"
#include "s3d_brute.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail, g_checks;
#define CHECK(cond, ...) \
    do { \
        g_checks++; \
        if (!(cond)) { \
            g_fail++; \
            if (g_fail < 40) { printf("FAIL: " __VA_ARGS__); printf("\n"); } \
        } \
    } while (0)

static u32 g_rng = 12345u;
static u32 rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}
static double frand(void) { return (rnd() & 0xFFFFFF) / 16777216.0; }

static PvrVert vx(f32 x, f32 y, f32 z) {
    PvrVert v;
    memset(&v, 0, sizeof v);
    v.x = x, v.y = y, v.z = z;
    v.u = x / 64.0f, v.v = y / 64.0f;
    v.col = 0xFF808080u;
    v.ofs = 0;
    return v;
}

static double sarea(const PvrVert *a, const PvrVert *b, const PvrVert *c) {
    return 0.5 * (((double)b->x - a->x) * ((double)c->y - a->y) - ((double)c->x - a->x) * ((double)b->y - a->y));
}

/* a perspective-correct attribute of triangle t at screen weights l: (sum l_k z_k a_k) / (sum l_k z_k) */
static double pc_attr(const PvrVert *t, const double *l, int which) {
    double num = 0, den = 0;
    for (int k = 0; k < 3; k++) {
        double a = which == 0 ? t[k].u : which == 1 ? t[k].v : (double)((t[k].col >> ((which - 2) * 8)) & 0xFF);
        num += l[k] * t[k].z * a;
        den += l[k] * t[k].z;
    }
    return num / den;
}

/* screen weights of point (px, py) in triangle t */
static void weights(const PvrVert *t, double px, double py, double *l) {
    double A = sarea(&t[0], &t[1], &t[2]);
    PvrVert p = t[0];
    p.x = (f32)px, p.y = (f32)py;
    double x0 = t[0].x, y0 = t[0].y, x1 = t[1].x, y1 = t[1].y, x2 = t[2].x, y2 = t[2].y;
    l[0] = 0.5 * ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) / A;
    l[1] = 0.5 * ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) / A;
    l[2] = 1.0 - l[0] - l[1];
    (void)p;
}

static void check_brute(void) {
    double worst_gap = 0;
    int over = 0;
    for (int it = 0; it < 3000; it++) {
        float x[3], y[3], z[3];
        for (int k = 0; k < 3; k++) {
            x[k] = (float)(frand() * 800 - 80), y[k] = (float)(frand() * 600 - 60);
            z[k] = (float)pow(10.0, -3.0 + 3.0 * frand());
        }
        double zc = 50, p = 0.25, S = 6;
        double b = s3db_tri_err(x, y, z, zc, p, S, 0, 0, 640, 480);
        double A = ((double)x[1] - x[0]) * ((double)y[2] - y[0]) - ((double)x[2] - x[0]) * ((double)y[1] - y[0]);
        if (fabs(A) < 1.0) continue;
        double g = 0;
        for (int i = 0; i <= 120; i++)
            for (int j = 0; j <= 120 - i; j++) {
                double l0 = i / 120.0, l1 = j / 120.0, l2 = 1 - l0 - l1;
                double px = l0 * x[0] + l1 * x[1] + l2 * x[2], py = l0 * y[0] + l1 * y[1] + l2 * y[2];
                if (px < 0 || px > 640 || py < 0 || py > 480) continue;
                double zz = l0 * s3db_zclamp(z[0]) + l1 * s3db_zclamp(z[1]) + l2 * s3db_zclamp(z[2]);
                double e = S * (l0 * s3db_t(z[0], zc, p) + l1 * s3db_t(z[1], zc, p) + l2 * s3db_t(z[2], zc, p) - s3db_t(zz, zc, p));
                if (fabs(e) > g) g = fabs(e);
            }
        if (g > b + 1e-9) over++;
        if (b - g > worst_gap && b < 1e3) worst_gap = b - g;
    }
    CHECK(over == 0, "brute: the grid found more than the brute check in %d triangles", over);
    CHECK(worst_gap < 0.2, "brute: the grid's largest shortfall %.4f px (expected small: the grid's step)", worst_gap);
    printf("brute check against a 120-step grid on 3000 random triangles: grid above it 0 times, largest shortfall %.4f px\n",
           worst_gap);
}

/* The screen widened by the largest shift, computed here apart from the cutter: the frame (fw x fh) plus the
 * largest shift in frame px, S px_scale max(1, P'), and one pixel. */
typedef struct Rect { double x0, y0, x1, y1; } Rect;
static Rect rect_of(double S, double px_scale, double pp, double fw, double fh) {
    double m = S * px_scale * (pp > 1 ? pp : 1) + 1;
    Rect r = {-m, -m, fw + m, fh + m};
    return r;
}

/* the brute error of one triangle of PvrVert over the widened screen of a 640x480 frame at px_scale 1.6 */
static double berr(const PvrVert *v, const PvrS3dCutParams *p, double S, double pp) {
    float x[3] = {v[0].x, v[1].x, v[2].x}, y[3] = {v[0].y, v[1].y, v[2].y}, z[3] = {v[0].z, v[1].z, v[2].z};
    Rect r = rect_of(S, 1.6, pp, 640, 480);
    return s3db_tri_err(x, y, z, p->zc, pp, S, r.x0, r.y0, r.x1, r.y1);
}

/* The widening for random strengths, scales and pop-outs: the cutter's rectangle must hold the independent one. */
static void check_rect(void) {
    int bad = 0;
    for (int it = 0; it < 20000; it++) {
        double S = 0.5 + frand() * 11.5, sc = 0.5 + frand() * 2.0, P = frand() * 0.5, fw = 320 + frand() * 320;
        double fh = 240 + frand() * 240;
        PvrS3dCutParams p;
        pvr_s3d_cut_setup(&p, (f32)S, 50.0f, (f32)P, PVR_S3D_CUT_EPS, (f32)fw, (f32)fh, (f32)sc);
        Rect r = rect_of((f32)S, (f32)sc, pvr_s3d_pprime((f32)P, (f32)S), (f32)fw, (f32)fh);
        if (!(p.x0 <= r.x0 + 1e-3 && p.y0 <= r.y0 + 1e-3 && p.x1 >= r.x1 - 1e-3 && p.y1 >= r.y1 - 1e-3 &&
              p.x0 > r.x0 - 1e-2 && p.x1 < r.x1 + 1e-2)) {
            if (bad < 3) printf("rect: S %g scale %g P %g: cutter %g..%g x %g..%g, want %g..%g x %g..%g\n", S, sc, P, p.x0, p.x1,
                                p.y0, p.y1, r.x0, r.x1, r.y0, r.y1);
            bad++;
        }
    }
    CHECK(bad == 0, "the widened screen differs from the independent one in %d of 20000 cases", bad);
    printf("widened screen: 20000 random strengths, scales and pop-outs, %d differ from the independent rectangle\n", bad);
}

static void check_made(void) {
    PvrS3dCutParams p;
    pvr_s3d_cut_setup(&p, 6.0f, 50.0f, 0.0f, PVR_S3D_CUT_EPS, 640.0f, 480.0f, 1.6f);
    CHECK(fabsf(p.zl - 0.02f) < 1e-9f, "zl %g, want 0.02", p.zl);
    CHECK(fabsf(p.thr - 0.02f) < 1e-7f, "thr %g, want 0.12 / 6", p.thr);
    CHECK(p.x0 < -10.5f && p.x0 > -10.7f && p.x1 > 650.5f, "widened rect %g..%g", p.x0, p.x1);
    /* a floor: far edge at the horizon (z 0.002), near corner at the near plane (z 1.0) below the screen */
    PvrVert t[3] = {vx(100, 200, 0.002f), vx(540, 200, 0.002f), vx(320, 900, 1.0f)};
    int m = pvr_s3d_cut_mask(&p, t);
    CHECK(m == 6, "floor: mask %d, want edges 1-2 and 2-0 (6)", m);
    double before = berr(t, &p, 6, 0);
    CHECK(before > 1.0, "floor: error before the cut %.3f px (want a visible one)", before);
    static PvrS3dCut c;
    pvr_s3d_cut_begin(&c, &p);
    PvrS3dCutWhere w = {0, 0, 1};
    PvrS3dCutOut o;
    int np = pvr_s3d_cut_tri(&c, t, m, &w, &o);
    CHECK(np == 3 && o.nv == 5 && o.npieces == 3, "floor: %d pieces, %u vertices", np, o.nv);
    double asum = 0, emax = 0;
    for (int k = 0; k < np; k++) {
        PvrVert q[3];
        for (int j = 0; j < 3; j++) q[j] = c.v[o.vfirst + c.idx[o.ifirst + k * 3 + j]];
        double a = sarea(&q[0], &q[1], &q[2]);
        CHECK(a * sarea(&t[0], &t[1], &t[2]) >= 0, "floor: piece %d flipped", k);
        asum += a;
        double e = berr(q, &p, 6, 0);
        if (e > emax) emax = e;
    }
    CHECK(fabs(asum - sarea(&t[0], &t[1], &t[2])) < 1e-3 * fabs(asum), "floor: areas %.4f against %.4f", asum,
          sarea(&t[0], &t[1], &t[2]));
    CHECK(emax < 1e-4, "floor: error after the cut %.6f px", emax);
    printf("made floor: error %.3f px per eye before the cut, %.6f after (3 pieces)\n", before, emax);
    CHECK(pvr_s3d_fbits(c.v[o.vfirst + 3].z) == pvr_s3d_fbits(p.zl), "floor: the new vertex's 1/w is not the knee's bits");

    /* one crossing edge: the third vertex exactly on the knee */
    PvrVert t2[3] = {vx(100, 200, 0.002f), vx(320, 900, 1.0f), vx(540, 300, 0.02f)};
    m = pvr_s3d_cut_mask(&p, t2);
    CHECK(m == 1, "a vertex on the knee: mask %d, want edge 0-1 only (1)", m);
    np = pvr_s3d_cut_tri(&c, t2, m, &w, &o);
    CHECK(np == 2 && o.nv == 4, "a vertex on the knee: %d pieces, %u vertices", np, o.nv);
    for (int k = 0; k < np; k++) {
        PvrVert q[3];
        for (int j = 0; j < 3; j++) q[j] = c.v[o.vfirst + c.idx[o.ifirst + k * 3 + j]];
        CHECK(berr(q, &p, 6, 0) < 1e-4, "a vertex on the knee: piece %d error %.6f", k, berr(q, &p, 6, 0));
    }
    /* not cut */
    PvrVert t3[3] = {vx(100, 200, 0.05f), vx(540, 200, 0.05f), vx(320, 900, 1.0f)};
    CHECK(pvr_s3d_cut_mask(&p, t3) == 0, "wholly near: cut");
    PvrVert t4[3] = {vx(100, 200, 0.001f), vx(540, 200, 0.001f), vx(320, 300, 0.01f)};
    CHECK(pvr_s3d_cut_mask(&p, t4) == 0, "wholly far: cut");
    PvrVert t5[3] = {vx(100, 200, 0.002f), vx(300, 200, 0.002f), vx(500, 200, 1.0f)}; /* zero area */
    m = pvr_s3d_cut_mask(&p, t5);
    if (m) {
        np = pvr_s3d_cut_tri(&c, t5, m, &w, &o);
        CHECK(np >= 2, "zero area: no pieces");
    }
    PvrVert t6[3] = {vx(100, 200, NAN), vx(540, 200, 0.002f), vx(320, 900, 1.0f)};
    CHECK(pvr_s3d_cut_mask(&p, t6) == 0, "a NaN 1/w: cut");
    PvrVert t7[3] = {vx(100, 200, 0.002f), vx(540, 200, 0.002f), vx(320, 900, INFINITY)};
    CHECK(pvr_s3d_cut_mask(&p, t7) == 0, "an infinite 1/w: cut");
    PvrVert t8[3] = {vx(NAN, 200, 0.002f), vx(540, 200, 0.002f), vx(320, 900, 1.0f)};
    CHECK(pvr_s3d_cut_mask(&p, t8) == 0, "a NaN x: cut");
    PvrVert t9[3] = {vx(100, 200, -1e-3f), vx(540, 200, -1e-3f), vx(320, 900, 1.0f)};
    CHECK(pvr_s3d_cut_mask(&p, t9) == 0, "a negative 1/w: cut");
    PvrVert t9b[3] = {vx(100, 200, 0.0f), vx(540, 200, 1e-7f), vx(320, 900, 1.0f)};
    CHECK(pvr_s3d_cut_mask(&p, t9b) != 0, "1/w 0 and under the shader's clamp: not cut");
    PvrVert t10[3] = {vx(100, 2000, 0.002f), vx(540, 2000, 0.002f), vx(320, 2900, 1.0f)};
    CHECK(pvr_s3d_cut_mask(&p, t10) == 0, "off the widened screen: cut");
    PvrVert t11[3] = {vx(100, 200, 0.0199f), vx(110, 200, 0.0199f), vx(105, 210, 0.0201f)};
    CHECK(pvr_s3d_cut_mask(&p, t11) == 0 && berr(t11, &p, 6, 0) <= PVR_S3D_CUT_EPS, "a short edge: cut (error %.4f)",
          berr(t11, &p, 6, 0));
    PvrS3dCutParams off;
    pvr_s3d_cut_setup(&off, 0.0f, 50.0f, 0.0f, PVR_S3D_CUT_EPS, 640, 480, 1.6f);
    CHECK(pvr_s3d_cut_mask(&off, t) == 0, "strength 0: cut");
}

static void check_point(void) {
    int bad_bits = 0, bad_attr = 0, bad_col = 0, n = 0;
    double worst_uv = 0, worst_c = 0;
    for (int it = 0; it < 200000; it++) {
        PvrVert a = vx((f32)(frand() * 1000 - 200), (f32)(frand() * 800 - 200), (f32)pow(10.0, -3.5 + 3.5 * frand()));
        PvrVert b = vx((f32)(frand() * 1000 - 200), (f32)(frand() * 800 - 200), (f32)pow(10.0, -3.5 + 3.5 * frand()));
        a.u = (f32)(frand() * 4 - 2), a.v = (f32)frand(), b.u = (f32)(frand() * 4 - 2), b.v = (f32)frand();
        a.col = rnd(), b.col = it & 1 ? a.col : rnd(), a.ofs = rnd(), b.ofs = rnd();
        f32 zl = (f32)(1.0 / (5 + frand() * 95));
        f32 za = a.z < b.z ? a.z : b.z, zb = a.z < b.z ? b.z : a.z;
        if (!(za < zl && zl < zb)) continue;
        n++;
        PvrVert o1, o2;
        pvr_s3d_cut_point(&a, &b, zl, &o1);
        pvr_s3d_cut_point(&b, &a, zl, &o2);
        bad_bits += memcmp(&o1, &o2, sizeof o1) != 0;
        if (pvr_s3d_fbits(o1.z) != pvr_s3d_fbits(zl)) bad_attr++;
        const PvrVert *F = a.z < b.z ? &a : &b, *N = a.z < b.z ? &b : &a;
        double s = ((double)zl - F->z) / ((double)N->z - F->z);
        double ex = F->x + s * ((double)N->x - F->x), ey = F->y + s * ((double)N->y - F->y);
        if (fabs(ex - o1.x) > 1e-3 * (1 + fabs(ex)) || fabs(ey - o1.y) > 1e-3 * (1 + fabs(ey))) bad_attr++;
        /* the GPU's value at that point: perspective-correct, weights in 1/w along the edge */
        double ln = s * N->z / ((1 - s) * F->z + s * N->z), lf = 1 - ln;
        double eu = lf * F->u + ln * N->u, ev = lf * F->v + ln * N->v;
        double du = fabs(eu - o1.u), dv = fabs(ev - o1.v);
        if (du > worst_uv) worst_uv = du;
        if (dv > worst_uv) worst_uv = dv;
        for (int sh = 0; sh < 32; sh += 8) {
            double ec = lf * ((F->col >> sh) & 0xFF) + ln * ((N->col >> sh) & 0xFF);
            double d = fabs(ec - ((o1.col >> sh) & 0xFF));
            if (d > worst_c) worst_c = d;
            if (d > 0.5 + 1e-3) bad_col++;
        }
        if (a.col == b.col && o1.col != a.col) bad_col++;
    }
    CHECK(bad_bits == 0, "the cut point differs with the edge's order in %d of %d edges", bad_bits, n);
    CHECK(bad_attr == 0, "the cut point is off the edge or its 1/w is not the knee's in %d of %d", bad_attr, n);
    CHECK(worst_uv < 2e-5, "u, v off the perspective-correct value by %.3g", worst_uv);
    CHECK(bad_col == 0, "a colour off by more than half a step (or equal ends not copied) in %d", bad_col);
    printf("cut points: %d random edges, order-independent bits in all, u/v within %.2g, colours within %.3f of a step\n",
           n, worst_uv, worst_c);
}

/* Two triangles that share an edge (given in opposite orders, as a mesh does): cut, the shared cut vertex has the
 * same bytes in both. */
static void check_shared(void) {
    PvrS3dCutParams p;
    pvr_s3d_cut_setup(&p, 6.0f, 50.0f, 0.25f, 0.0f, 640, 480, 1.6f);
    int bad = 0, n = 0;
    static PvrS3dCut c;
    for (int it = 0; it < 50000; it++) {
        PvrVert A = vx((f32)(frand() * 640), (f32)(frand() * 300), (f32)pow(10.0, -3.0 + 1.5 * frand()));
        PvrVert B = vx((f32)(frand() * 640), (f32)(300 + frand() * 400), (f32)pow(10.0, -1.0 + 1.0 * frand()));
        PvrVert C = vx((f32)(frand() * 640 - 300), (f32)(frand() * 480), (f32)pow(10.0, -3.0 + 3.0 * frand()));
        PvrVert D = vx((f32)(frand() * 640 + 300), (f32)(frand() * 480), (f32)pow(10.0, -3.0 + 3.0 * frand()));
        PvrVert t1[3] = {A, B, C}, t2[3] = {B, A, D};
        int m1 = pvr_s3d_cut_mask(&p, t1), m2 = pvr_s3d_cut_mask(&p, t2);
        if (!(m1 & 1) || !(m2 & 1)) continue; /* the shared edge A-B is edge 0 of both */
        n++;
        PvrS3dCutWhere w = {0, 0, 1};
        PvrS3dCutOut o1, o2;
        pvr_s3d_cut_begin(&c, &p);
        int a1 = pvr_s3d_cut_tri(&c, t1, m1, &w, &o1);
        w.pos = 5;
        int a2 = pvr_s3d_cut_tri(&c, t2, m2, &w, &o2);
        if (!a1 || !a2) { bad++; continue; }
        /* the new vertex on A-B (edge 0 of both): index 3 when edge 0 is the only cut or P of L = 0 (mask 5), index 4
         * (Q on N-L) when L = 1 (mask 3) */
        const PvrVert *p1 = &c.v[o1.vfirst + (m1 == 3 ? 4 : 3)], *p2 = &c.v[o2.vfirst + (m2 == 3 ? 4 : 3)];
        if (!p1 || !p2 || memcmp(p1, p2, sizeof *p1)) bad++;
    }
    CHECK(bad == 0 && n > 1000, "shared edges: %d of %d cut vertices differ between the two triangles", bad, n);
    printf("shared edges: %d edges cut from both triangles in opposite orders, %d differ in any bit\n", n, bad);
}

static void check_random(float s0, float s1) {
    const float Ss[2] = {s0, s1};
    static const float Ps[3] = {0.0f, 0.25f, 0.5f}, Es[2] = {0.12f, 0.0f};
    long ntri = 0, ncut = 0, nwhole_err = 0, npiece_err = 0, nflip = 0, nside = 0, narea = 0, nattr = 0, nsliver = 0, nflip_sliver = 0;
    double worst_piece = 0, worst_whole = 0, worst_before = 0, worst_attr = 0;
    static PvrS3dCut c;
    for (int it = 0; it < 1000000; it++) {
        float S = Ss[it & 1], P = Ps[(it >> 1) % 3], eps = Es[(it >> 3) & 1];
        float zc = (float)(8 + frand() * 92);
        PvrS3dCutParams p;
        pvr_s3d_cut_setup(&p, S, zc, P, eps, 640, 480, 1.6f);
        PvrVert t[3];
        for (int k = 0; k < 3; k++) {
            t[k] = vx((f32)(frand() * 1200 - 280), (f32)(frand() * 1000 - 260), (f32)pow(10.0, -4.0 + 4.0 * frand()));
            t[k].col = rnd();
            t[k].u = (f32)(frand() * 8 - 4);
            t[k].v = (f32)(frand() * 8 - 4);
        }
        ntri++;
        double pp = pvr_s3d_pprime(P, S);
        int m = pvr_s3d_cut_mask(&p, t);
        double eb = berr(t, &p, S, pp);
        if (eb > worst_before) worst_before = eb;
        if (!m) {
            if (eb > eps + 1e-4) nwhole_err++;
            if (eb > worst_whole) worst_whole = eb;
            continue;
        }
        ncut++;
        pvr_s3d_cut_begin(&c, &p);
        PvrS3dCutWhere w = {0, 0, 0};
        PvrS3dCutOut o;
        int np = pvr_s3d_cut_tri(&c, t, m, &w, &o);
        double A0 = sarea(&t[0], &t[1], &t[2]), asum = 0;
        /* float coordinates: a sliver's area moves by up to about the float step times its perimeter */
        double per = 0, mc = 1;
        for (int j = 0; j < 3; j++) {
            per += hypot((double)t[(j + 1) % 3].x - t[j].x, (double)t[(j + 1) % 3].y - t[j].y);
            if (fabs(t[j].x) > mc) mc = fabs(t[j].x);
            if (fabs(t[j].y) > mc) mc = fabs(t[j].y);
        }
        /* a parent whose float coordinates alone move its weights by more than 0.1 % (a long sliver): its float error,
         * not the cut, decides a piece's winding and its flat picture there, so those two are only counted */
        const int sliver = 1e-7 * per * mc > 1e-3 * fabs(A0);
        for (int k = 0; k < np; k++) {
            PvrVert q[3];
            for (int j = 0; j < 3; j++) q[j] = c.v[o.vfirst + c.idx[o.ifirst + k * 3 + j]];
            double a = sarea(&q[0], &q[1], &q[2]);
            asum += a;
            if (a * A0 < 0 && fabs(a) > 1e-6 * fabs(A0)) *(sliver ? &nflip_sliver : &nflip) += 1;
            /* on one side of the knee (the knee's own vertices excepted) when every crossing edge was cut */
            int far = 0, nearv = 0;
            for (int j = 0; j < 3; j++) far += q[j].z < p.zl, nearv += q[j].z > p.zl;
            int allcut = 1;
            for (int j = 0; j < 3; j++) {
                f32 za = t[j].z, zb = t[(j + 1) % 3].z;
                if (((za < p.zl && p.zl < zb) || (zb < p.zl && p.zl < za)) && !(m >> j & 1)) allcut = 0;
            }
            if (far && nearv && allcut) nside++;
            double e = berr(q, &p, S, pp);
            if (e > eps + 1e-4) npiece_err++;
            if (e > worst_piece) worst_piece = e;
            /* the flat picture: an attribute at a random point of the piece, through the piece and through the parent */
            if ((it & 15) == 0 && fabs(a) > 1.0) {
                double r1 = frand(), r2 = frand();
                if (sliver) { nsliver++; continue; } /* the last test of the piece */
                if (r1 + r2 > 1) r1 = 1 - r1, r2 = 1 - r2;
                double lq[3] = {1 - r1 - r2, r1, r2};
                double px = lq[0] * q[0].x + lq[1] * q[1].x + lq[2] * q[2].x, py = lq[0] * q[0].y + lq[1] * q[1].y + lq[2] * q[2].y;
                double lt[3];
                weights(t, px, py, lt);
                for (int which = 0; which < 2; which++) {
                    double d = fabs(pc_attr(q, lq, which) - pc_attr(t, lt, which)) / (1 + fabs(pc_attr(t, lt, which)));
                    if (d > worst_attr) worst_attr = d;
                    if (d > 5e-3) nattr++;
                }
                for (int ch = 2; ch < 6; ch++) {
                    double d = fabs(pc_attr(q, lq, ch) - pc_attr(t, lt, ch));
                    if (d > 0.5 + 1e-2) nattr++;
                }
            }
        }
        if (fabs(asum - A0) > 1e-3 * (1 + fabs(A0)) + 1e-7 * per * mc) {
            if (narea < 5) printf("area: %.6f against %.6f, mask %d: (%.9g %.9g %.9g) (%.9g %.9g %.9g) (%.9g %.9g %.9g) zl %.9g\n", asum, A0, m,
                                  t[0].x, t[0].y, t[0].z, t[1].x, t[1].y, t[1].z, t[2].x, t[2].y, t[2].z, p.zl);
            narea++;
        }
    }
    CHECK(npiece_err == 0, "random: %ld pieces with an error above eps (worst %.5f px)", npiece_err, worst_piece);
    CHECK(nwhole_err == 0, "random: %ld triangles left whole with an error above eps (worst %.5f px)", nwhole_err, worst_whole);
    CHECK(nflip == 0, "random: %ld pieces flipped", nflip);
    CHECK(nside == 0, "random: %ld pieces on both sides of the knee", nside);
    CHECK(narea == 0, "random: %ld cut triangles whose pieces do not add up to them", narea);
    CHECK(nattr == 0, "random: %ld flat-picture samples differ (worst relative u/v %.3g)", nattr, worst_attr);
    printf("random at S %g and %g: %ld triangles, %ld cut; worst error before %.2f px, after: pieces %.5f, whole %.5f (eps 0.12 or 0); "
           "flat picture within %.2g (%ld samples on slivers left out; %ld sliver pieces flipped)\n", s0, s1, ntri, ncut, worst_before, worst_piece,
           worst_whole, worst_attr, nsliver, nflip_sliver);
}

static void check_budget(void) {
    PvrS3dCutParams p;
    pvr_s3d_cut_setup(&p, 6.0f, 50.0f, 0.0f, PVR_S3D_CUT_EPS, 640, 480, 1.6f);
    static PvrS3dCut c;
    PvrVert t[3] = {vx(100, 200, 0.002f), vx(540, 200, 0.002f), vx(320, 900, 1.0f)}; /* 2 cut edges: 5 vertices */
    int m = pvr_s3d_cut_mask(&p, t);
    PvrS3dCutOut o;
    /* after the parent, one batch: the triangle budget ends it */
    pvr_s3d_cut_begin(&c, &p);
    int made = 0;
    for (int i = 0; i < 500; i++) {
        PvrS3dCutWhere w = {7, (u32)i, 0};
        made += pvr_s3d_cut_tri(&c, t, m, &w, &o) != 0;
    }
    CHECK(made == PVR_S3D_CUT_TRIS && c.over == 500 - PVR_S3D_CUT_TRIS && c.nbatch == 1 && c.over_first,
          "budget, triangles: made %d over %u batches %u", made, c.over, c.nbatch);
    CHECK(c.nv == PVR_S3D_CUT_TRIS * 5u && c.nv <= PVR_S3D_CUT_VERTS, "budget: %u vertices", c.nv);
    /* in place, every other triangle: two batches per run, the batch budget ends it */
    pvr_s3d_cut_begin(&c, &p);
    made = 0;
    for (int i = 0; i < 500; i++) {
        PvrS3dCutWhere w = {3, (u32)(i * 2), 1};
        made += pvr_s3d_cut_tri(&c, t, m, &w, &o) != 0;
    }
    CHECK(made == PVR_S3D_CUT_BATCHES / 2 && c.nbatch == PVR_S3D_CUT_BATCHES, "budget, batches in place: made %d batches %u",
          made, c.nbatch);
    /* in place, a run of consecutive triangles of one batch: two batches for the run */
    pvr_s3d_cut_begin(&c, &p);
    for (int i = 0; i < 10; i++) {
        PvrS3dCutWhere w = {3, (u32)(100 + i), 1};
        pvr_s3d_cut_tri(&c, t, m, &w, &o);
    }
    CHECK(c.nbatch == 2 && c.ntri == 10, "a run in place: %u batches for %u triangles", c.nbatch, c.ntri);
    /* after the parent: one per batch */
    pvr_s3d_cut_begin(&c, &p);
    for (int i = 0; i < 10; i++) {
        PvrS3dCutWhere w = {(u32)(i / 4), (u32)(i * 3), 0};
        pvr_s3d_cut_tri(&c, t, m, &w, &o);
    }
    CHECK(c.nbatch == 3, "after the parent: %u batches for three parent batches", c.nbatch);
    /* the place of the pieces (each message says what went wrong) */
    CHECK(pvr_s3d_cut_inplace(PVR_LIST_TRANS, 0xC0000000u, 0) == 1, "translucent: pieces not in place");
    CHECK(pvr_s3d_cut_inplace(PVR_LIST_OPAQUE, 0xC0000000u, 0) == 0, "opaque greater-equal with write: pieces not after the parent");
    CHECK(pvr_s3d_cut_inplace(PVR_LIST_OPAQUE, 0x80000000u, 0) == 0, "opaque greater with write: pieces not after the parent");
    CHECK(pvr_s3d_cut_inplace(PVR_LIST_OPAQUE, 0xC4000000u, 0) == 1, "opaque without depth write: pieces not in place");
    CHECK(pvr_s3d_cut_inplace(PVR_LIST_OPAQUE, 0xE0000000u, 0) == 1, "opaque always: pieces not in place");
    CHECK(pvr_s3d_cut_inplace(PVR_LIST_PUNCH, 0xC0000000u, 1) == 1, "a cut-out batch: pieces not in place");
}

/* ---- the seams of a mesh near and past the budget ----
 * A strip of quads (two triangles each, every vertex shared bit for bit) across the knee, columns of small and of
 * large errors, drawn in draw order through the counting pass and the cut as the renderer does it. The seam check
 * hashes nothing: it sorts every crossing edge of every drawn triangle by the bits of its two ends (either order)
 * and flags an edge that one triangle cut and another drew whole, with its crossing point on the frame. */
#define MESH_MAXC 400
typedef struct SeamRec { u32 key[6]; int cut; double cx, cy, err; } SeamRec;
static SeamRec g_sr[MESH_MAXC * 2 * 3];
static int g_nsr;
static int sr_cmp(const void *a, const void *b) { return memcmp(((const SeamRec *)a)->key, ((const SeamRec *)b)->key, 24); }
static void sr_add(const PvrVert *a, const PvrVert *b, f32 zl, int cut, double S, double zc) {
    if (!((a->z < zl && zl < b->z) || (b->z < zl && zl < a->z))) return;
    u32 ka[3] = {pvr_s3d_fbits(a->x), pvr_s3d_fbits(a->y), pvr_s3d_fbits(a->z)};
    u32 kb[3] = {pvr_s3d_fbits(b->x), pvr_s3d_fbits(b->y), pvr_s3d_fbits(b->z)};
    SeamRec *r = &g_sr[g_nsr++];
    int sw = memcmp(ka, kb, sizeof ka) > 0;
    memcpy(r->key, sw ? kb : ka, 12);
    memcpy(r->key + 3, sw ? ka : kb, 12);
    r->cut = cut;
    const PvrVert *F = a->z < b->z ? a : b, *N = a->z < b->z ? b : a;
    double t = ((double)zl - F->z) / ((double)N->z - F->z);
    r->cx = F->x + t * ((double)N->x - F->x);
    r->cy = F->y + t * ((double)N->y - F->y);
    r->err = S * zc * ((double)zl - F->z) * ((double)N->z - zl) / ((double)N->z - F->z);
}
/* the seams on the 640x480 frame; *wmax the widest */
static int sr_seams(double *wmax) {
    qsort(g_sr, (size_t)g_nsr, sizeof g_sr[0], sr_cmp);
    int n = 0;
    *wmax = 0;
    for (int i = 0; i < g_nsr;) {
        int j = i, any_cut = 0, any_whole = 0;
        while (j < g_nsr && !memcmp(g_sr[j].key, g_sr[i].key, 24)) any_cut |= g_sr[j].cut, any_whole |= !g_sr[j].cut, j++;
        if (any_cut && any_whole && g_sr[i].cx >= 0 && g_sr[i].cx <= 640 && g_sr[i].cy >= 0 && g_sr[i].cy <= 480) {
            n++;
            if (g_sr[i].err > *wmax) *wmax = g_sr[i].err;
        }
        i = j;
    }
    return n;
}

/* The mesh: ncol columns of quads over the frame's width, one row of quads across the knee between y 200 and 220.
 * Vertex column i has the depths zl -+ d_i (above and below the knee), d_i = dbig every tenth column, else dsmall.
 * Out: the triangles, 3 vertices each, in draw order (2 per quad), all in one opaque batch. */
static int mesh(PvrVert *tri, int ncol, f32 zl, f32 dsmall, f32 dbig, f32 zfar, f32 znear) {
    int n = 0;
    for (int i = 0; i < ncol; i++) {
        f32 xa = 640.0f * (f32)i / (f32)ncol, xb = 640.0f * (f32)(i + 1) / (f32)ncol;
        f32 da = i % 10 == 0 ? dbig : dsmall, db = (i + 1) % 10 == 0 ? dbig : dsmall;
        f32 za0 = zfar > 0 ? zfar : zl - da, za1 = znear > 0 ? znear : zl + da;
        f32 zb0 = zfar > 0 ? zfar : zl - db, zb1 = znear > 0 ? znear : zl + db;
        PvrVert a0 = vx(xa, 200, za0), a1 = vx(xa, 220, za1), b0 = vx(xb, 200, zb0), b1 = vx(xb, 220, zb1);
        tri[n * 3 + 0] = a0, tri[n * 3 + 1] = b0, tri[n * 3 + 2] = a1, n++;
        tri[n * 3 + 0] = b0, tri[n * 3 + 1] = b1, tri[n * 3 + 2] = a1, n++;
    }
    return n;
}

/* Draw a mesh as the renderer does (plan = 0: without the counting pass, the old way); returns the seams and the
 * largest brute error of a drawn triangle or piece. */
static int mesh_draw(const PvrVert *tri, int n, const PvrS3dCutParams *p, double S, int plan, PvrS3dCut *c, double *wmax,
                     double *emax) {
    double pp = pvr_s3d_pprime(0.0f, (f32)S);
    pvr_s3d_cut_begin(c, p);
    if (plan) {
        for (int k = 0; k < n; k++) {
            PvrS3dCutWhere w = {1, (u32)k, 0};
            pvr_s3d_cut_plan(c, &tri[k * 3], &w);
        }
        pvr_s3d_cut_plan_end(c);
    }
    g_nsr = 0;
    *emax = 0;
    for (int k = 0; k < n; k++) {
        const PvrVert *t = &tri[k * 3];
        PvrS3dCutWhere w = {1, (u32)k, 0};
        int m = pvr_s3d_cut_mask(&c->p, t);
        PvrS3dCutOut o;
        int np = m ? pvr_s3d_cut_tri(c, t, m, &w, &o) : 0;
        for (int a = 0; a < 3; a++) sr_add(&t[a], &t[(a + 1) % 3], p->zl, np && ((m >> a) & 1), S, p->zc);
        if (!np) {
            double e = berr(t, p, S, pp);
            if (e > *emax) *emax = e;
            continue;
        }
        for (int q = 0; q < np; q++) {
            PvrVert pc[3];
            for (int j = 0; j < 3; j++) pc[j] = c->v[o.vfirst + c->idx[o.ifirst + q * 3 + j]];
            double e = berr(pc, p, S, pp);
            if (e > *emax) *emax = e;
        }
    }
    return sr_seams(wmax);
}

static void check_mesh(void) {
    static PvrVert tri[MESH_MAXC * 2 * 3];
    static PvrS3dCut c;
    PvrS3dCutParams p;
    double w, e;
    pvr_s3d_cut_setup(&p, 6.0f, 50.0f, 0.0f, PVR_S3D_CUT_EPS, 640, 480, 1.6f);
    /* edge errors S Zc d / 2 per eye: 0.3 px (d 0.002), 3 px next to every tenth column (d 0.02), 0.55 px between */
    /* 1. a mesh that fits: cut at eps, no seam */
    int n = mesh(tri, 100, p.zl, 0.002f, 0.02f, 0, 0);
    int s = mesh_draw(tri, n, &p, 6, 1, &c, &w, &e);
    CHECK(s == 0 && c.eps_px == PVR_S3D_CUT_EPS && c.ntri == (u32)n && c.over == 0 && e <= PVR_S3D_CUT_EPS + 1e-4,
          "a mesh that fits: %d seams, threshold %g, %u of %d cut, %u over, error %.4f", s, c.eps_px, c.ntri, n, c.over, e);
    /* 2. 800 triangles: past the budget at eps. Without the counting pass the old way leaves seams ... */
    n = mesh(tri, 400, p.zl, 0.002f, 0.02f, 0, 0);
    int s_old = mesh_draw(tri, n, &p, 6, 0, &c, &w, &e);
    CHECK(s_old > 0 && c.over > 0, "past the budget without the counting pass: %d seams, %u over (the check must see them)",
          s_old, c.over);
    printf("mesh past the budget without the counting pass: %d seams, widest %.3f px, largest error %.3f px\n", s_old, w, e);
    /* ... with it the picture's threshold rises to 0.5 px: the 0.3 px triangles are left whole, those beside the large
     * columns cut; no seam, every drawn error within 0.5 px */
    s = mesh_draw(tri, n, &p, 6, 1, &c, &w, &e);
    CHECK(s == 0 && c.over == 0 && c.eps_px == 0.5f && c.ntri > 0 && c.late == (u32)n - c.ntri && e <= 0.5 + 1e-4 && c.over_first,
          "past the budget with the counting pass: %d seams, %u over, threshold %g, %u cut, %u late, error %.4f", s, c.over,
          c.eps_px, c.ntri, c.late, e);
    printf("mesh past the budget with the counting pass: %d seams, threshold %g px, %u cut, %u left whole, largest error %.3f px\n",
           s, c.eps_px, c.ntri, c.late, e);
    /* 3. a mesh no threshold fits (800 triangles of about 12 px, S 12, Zc 10): nothing cut, no seam */
    pvr_s3d_cut_setup(&p, 12.0f, 10.0f, 0.0f, PVR_S3D_CUT_EPS, 640, 480, 1.6f);
    n = mesh(tri, 400, p.zl, 0, 0, 0.001f, 10.0f);
    s = mesh_draw(tri, n, &p, 12, 1, &c, &w, &e);
    CHECK(s == 0 && c.ntri == 0 && c.level == -1 && c.eps_px == PVR_S3D_CUT_OFF_PX && c.late == (u32)n && !c.p.on,
          "no threshold fits: %d seams, %u cut, level %d, %u late", s, c.ntri, c.level, c.late);
    printf("mesh no threshold fits: %d seams, nothing cut, the whole picture as without the cut (error %.2f px)\n", s, e);
    /* 4. the batch budget alone: the same mesh in place, one batch per triangle (two extra batches each) */
    pvr_s3d_cut_setup(&p, 6.0f, 50.0f, 0.0f, PVR_S3D_CUT_EPS, 640, 480, 1.6f);
    n = mesh(tri, 100, p.zl, 0.002f, 0.02f, 0, 0);
    pvr_s3d_cut_begin(&c, &p);
    for (int k = 0; k < n; k++) {
        PvrS3dCutWhere wh = {(u32)k, (u32)(2 * k), 1};
        pvr_s3d_cut_plan(&c, &tri[k * 3], &wh);
    }
    pvr_s3d_cut_plan_end(&c);
    CHECK(c.eps_px == 0.5f && c.lev[0].fail && c.lev[1].fail && !c.lev[2].fail,
          "the batch budget: threshold %g (eps and 0.25 should not fit 400 extra batches)", c.eps_px);
}

/* 9. the shader and the cut bend on the same line at every slider position (pvr_s3d.h pvr_s3d_pop_eff) */
static void check_same_bend(void) {
    static const f32 pops[] = {0.0f, 0.1f, 0.25f, 0.33f, 0.5f, 0.75f, 0.9f};
    static const f32 zcs[] = {10.0f, 14.0f, 20.0f, 28.0f, 30.0f, 40.0f, 45.0f, 50.0f, 56.0f, 70.0f, 100.0f};
    long n = 0, bad = 0, knee = 0;
    static const f32 fulls[] = {3.0f, 4.5f, 6.0f, 9.0f, 12.0f, 15.0f, 18.0f, 21.0f, 24.0f}; /* the game's 15 and 21,
                                                                                  * and the PC tools' strengths */
    for (unsigned d = 0; d < sizeof fulls / sizeof *fulls; d++) {
        const f32 sf = fulls[d];
        for (unsigned ip = 0; ip < sizeof pops / sizeof *pops; ip++) {
            const f32 pe = pvr_s3d_pop_eff(pops[ip], sf);
            for (unsigned iz = 0; iz < sizeof zcs / sizeof *zcs; iz++) {
                PvrS3dCutParams cp;
                pvr_s3d_cut_setup(&cp, sf, zcs[iz], pe, PVR_S3D_CUT_EPS, 640.0f, 480.0f, 1.6f);
                const f32 zl = (1.0f + pe) / zcs[iz];
                if (memcmp(&cp.zl, &zl, sizeof zl)) knee++;
                for (int k = 0; k <= 2000; k++) {
                    const f32 px = sf * (f32)k / 2000.0f;
                    f32 vec[PVR_S3D_NCLASS][4];
                    pvr_s3d_vectors(px, +1, zcs[iz], pe, 1.0f, 0, vec);
                    const f32 pps = -vec[PVR_S3D_WORLD][2];
                    n++;
                    if (memcmp(&pps, &pe, sizeof pe) && !(pps == 0.0f && pe == 0.0f)) bad++;
                }
            }
        }
    }
    CHECK(!bad && !knee, "same bend: %ld of %ld slider positions with another P', %ld knees off", bad, n, knee);
    printf("same bend: %ld slider positions over nine full strengths, the shader's P' the cut's at every one\n", n);
}

int main(void) {
    check_same_bend();
    check_brute();
    check_made();
    check_point();
    check_shared();
    check_random(6.0f, 12.0f);
    check_random(18.0f, 24.0f); /* a second million, as before */
    check_random(PVR_S3D_S_MAX, (f32)PVR_S3D_STRONG_PX); /* a third at the game's two: 15, and 21 with Stronger 3D */
    check_budget();
    check_rect();
    check_mesh();
    printf("s3d_cut: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
