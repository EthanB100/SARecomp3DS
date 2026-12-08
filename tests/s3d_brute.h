#pragma once
/* The brute check of the stereo cut (tests/s3d_cut_check.c, tools/research/s3d_cutproof.c): the largest error of
 * the eye's shift over the part of a triangle inside a rectangle, written apart from the cutter
 * (source/core/video/pvr_s3d_cut.h) and sharing no code with it: double precision, its own clipping.
 *
 * The GPU draws a triangle whose vertices moved by S t_k (t_k = max(1 - Zc z_k', -P), z' the shader's clamp of 1/w),
 * so the point of the flat picture with screen weights (l0, l1, l2) moves by S (l0 t0 + l1 t1 + l2 t2). It should
 * move by S max(1 - Zc z, -P) with z = l0 z0 + l1 z1 + l2 z2 (1/w is linear on the screen). The difference is a
 * piecewise linear function of the weights with one bend (z = (1 + P) / Zc), so its largest absolute value over a
 * convex region lies at a corner of the region or where the bend crosses the region's edge: the triangle is
 * clipped to the rectangle and the difference evaluated at every corner of the clipped polygon and at every
 * crossing of the bend with its edges. */
#include <math.h>

static double s3db_zclamp(double z) {
    if (!(z >= 1e-6)) return 1e-6;
    return z < 1e6 ? z : 1e6;
}

static double s3db_t(double z, double zc, double p) {
    double t = 1.0 - zc * s3db_zclamp(z);
    return t > -p ? t : -p;
}

typedef struct S3dbPt { double x, y, l[3]; } S3dbPt;

/* clip the polygon in[0..n) against a*x + b*y <= c; returns the new count */
static int s3db_clip(const S3dbPt *in, int n, S3dbPt *out, double a, double b, double c) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        const S3dbPt *p = &in[i], *q = &in[(i + 1) % n];
        double dp = a * p->x + b * p->y - c, dq = a * q->x + b * q->y - c;
        if (dp <= 0) out[m++] = *p;
        if ((dp < 0 && dq > 0) || (dp > 0 && dq < 0)) {
            double s = dp / (dp - dq);
            S3dbPt r;
            r.x = p->x + s * (q->x - p->x);
            r.y = p->y + s * (q->y - p->y);
            for (int k = 0; k < 3; k++) r.l[k] = p->l[k] + s * (q->l[k] - p->l[k]);
            out[m++] = r;
        }
    }
    return m;
}

/* The largest |error| in px per eye at strength S over the part of triangle (x, y, z)[3] inside the rectangle
 * [rx0, rx1] x [ry0, ry1]; 0 when the triangle misses it or has a non-finite coordinate (never drawn as such). */
static double s3db_tri_err(const float *x, const float *y, const float *z, double zc, double p, double S, double rx0,
                           double ry0, double rx1, double ry1) {
    for (int k = 0; k < 3; k++)
        if (!isfinite(x[k]) || !isfinite(y[k]) || !isfinite(z[k])) return 0.0;
    S3dbPt a[16], b[16];
    int n = 3;
    for (int k = 0; k < 3; k++) {
        a[k].x = x[k], a[k].y = y[k];
        a[k].l[0] = a[k].l[1] = a[k].l[2] = 0.0;
        a[k].l[k] = 1.0;
    }
    n = s3db_clip(a, n, b, -1, 0, -rx0);
    n = s3db_clip(b, n, a, 1, 0, rx1);
    n = s3db_clip(a, n, b, 0, -1, -ry0);
    n = s3db_clip(b, n, a, 0, 1, ry1);
    if (n < 3) return 0.0;
    double t[3], zz[3];
    for (int k = 0; k < 3; k++) zz[k] = s3db_zclamp(z[k]), t[k] = s3db_t(z[k], zc, p);
    double zl = (1.0 + p) / zc, worst = 0.0;
    for (int i = 0; i < n; i++) {
        const S3dbPt *u = &a[i], *v = &a[(i + 1) % n];
        double zu = u->l[0] * zz[0] + u->l[1] * zz[1] + u->l[2] * zz[2];
        double zv = v->l[0] * zz[0] + v->l[1] * zz[1] + v->l[2] * zz[2];
        double e = S * (u->l[0] * t[0] + u->l[1] * t[1] + u->l[2] * t[2] - s3db_t(zu, zc, p));
        if (fabs(e) > worst) worst = fabs(e);
        if ((zu - zl) * (zv - zl) < 0) {
            double s = (zl - zu) / (zv - zu), l[3];
            for (int k = 0; k < 3; k++) l[k] = u->l[k] + s * (v->l[k] - u->l[k]);
            double e2 = S * (l[0] * t[0] + l[1] * t[1] + l[2] * t[2] - (1.0 - zc * zl));
            if (fabs(e2) > worst) worst = fabs(e2);
        }
    }
    return worst;
}
