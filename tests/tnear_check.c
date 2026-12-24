/* The translucent list a hair nearer (config tnear, pvr_c3d.c cmd_tnear; docs/design/rendering.md "Pictures on a
 * surface"). usage: tnear ROOT
 * 1. The renderer does not build on the PC, so its source is read: the two numbers this check works with are the
 *    renderer's, and every loop that sets a batch's depth state writes them before its first translucent batch.
 * 2. The numbers against a model of the 3DS's chip: the vertex program's steps to the depth in its 17-bit numbers
 *    (rounded or cut: nobody has measured which), the sums over a triangle exact or in the same numbers (the bad guess),
 *    and the 24-bit buffer. Two triangles through one point, the second in the plane of the first or a hair nearer:
 *    whatever the Dreamcast draws is drawn. A surface behind by more than the numbers reach stays hidden. Without the
 *    two numbers the model has to lose pixels: else it could not see the fault. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TNEAR_SCALE (-1.0f - 1.0f / 16384.0f)
#define TNEAR_OFFSET (4.0f / 16777216.0f)

static int g_n, g_bad;
#define CHECK(c, ...) do { g_n++; if (!(c)) { g_bad++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* ---- the source, without blanks ---- */
static char *g_src;
static int count(const char *line) {
    char sq[256], *o = sq;
    for (const char *p = line; *p; p++)
        if (*p != ' ') *o++ = *p;
    *o = 0;
    int c = 0;
    for (const char *p = g_src; (p = strstr(p, sq)) != NULL; p += o - sq) c++;
    return c;
}
static void check_source(const char *root) {
    char path[1024];
    snprintf(path, sizeof path, "%s/source/platform/3ds/pvr_c3d.c", root);
    FILE *f = fopen(path, "rb");
    CHECK(f, "cannot read %s", path);
    if (!f) return;
    g_src = calloc(1, 4u << 20);
    char *o = g_src;
    for (int ch; (ch = fgetc(f)) != EOF && o < g_src + (4u << 20) - 1;)
        if (ch != ' ' && ch != '\n' && ch != '\r' && ch != '\t') *o++ = (char)ch;
    fclose(f);
    CHECK(count("#define TNEAR_SCALE (-1.0f - 1.0f / 16384.0f)") == 1 && count("#define TNEAR_OFFSET (4.0f / 16777216.0f)") == 1,
          "the renderer's two numbers are not the ones of this check");
    const int raw = count("if (b->list == PVR_LIST_TRANS && !near) { cmd_tnear(); near = 1; }"
                          "if (b->depth != s.depth) { cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, b->depth); s.depth = b->depth; }");
    const int c3d = count("if (b->list == PVR_LIST_TRANS && !near) { C3D_DepthMap(true, TNEAR_SCALE, TNEAR_OFFSET); near = 1; }"
                          "if (b->depth != s.depth) {C3D_DepthTest(");
    CHECK(raw == 5 && c3d == 1 && count("if (b->depth != s.depth)") == 6,
          "%d loops with command words and %d through citro3d write the numbers before a batch's depth state, of %d loops", raw,
          c3d, count("if (b->depth != s.depth)"));
    CHECK(count("int near = !g_cfg.tnear;") == 6, "a loop does not start with the numbers unwritten");
    CHECK(count("C3D_DepthMap(true, -1.0f, 0.0f);") == 2, "citro3d's own depth map: once at the start, once after its own loop");
}

/* ---- the chip ---- */
static int g_cut, g_rast;
static double f24(double v) { /* 1.7.16 */
    if (v == 0) return 0;
    int e;
    const double s = frexp(v, &e) * 131072.0;
    return ldexp((g_cut ? trunc(s) : nearbyint(s)) / 131072.0, e);
}
/* pvr_gpu.v.pica to the depth, then the chip's division by w */
static double vsh(float z, double zmin, double zscale) {
    const double r0 = f24(z);
    double r1 = f24(1.0 / r0);
    r1 = f24(r1 * f24(2.0 - f24(r0 * r1)));
    double d = f24(f24(zscale) * f24(f24(-zmin) + r0));
    d = d < 0 ? 0 : d > 1 ? 1 : d;
    return f24(f24(r1 * d) * f24(1.0 / r1));
}
static double sum3(const double *b, const double *d) {
    if (!g_rast) return b[0] * d[0] + b[1] * d[1] + b[2] * d[2];
    return f24(f24(f24(b[0] * d[0]) + f24(b[1] * d[1])) + f24(b[2] * d[2]));
}
static uint32_t buf(double d, int near) {
    if (near) d = g_rast ? f24(f24(d * -(double)TNEAR_SCALE) + TNEAR_OFFSET) : d * -(double)TNEAR_SCALE + TNEAR_OFFSET;
    return (uint32_t)(d * 16777215.0);
}

static uint64_t g_rng = 88172645463325252ull;
static double rnd(void) { /* 0 to 1 */
    g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
    return (double)(g_rng >> 11) / 9007199254740992.0;
}
/* a triangle whose plane has the depth z at a point: that point's place in it (b) and its corners' depths (v) */
static void triangle(double z, double lo, double hi, double *b, float *v) {
    for (;;) {
        b[0] = rnd(), b[1] = rnd();
        if (b[0] + b[1] > 1) b[0] = 1 - b[0], b[1] = 1 - b[1];
        b[2] = 1 - b[0] - b[1];
        const double k = pow(10.0, 3 * rnd() * rnd()); /* from a wall that faces the eye to a floor under the feet */
        const double a0 = z * pow(k, 2 * rnd() - 1), a1 = z * pow(k, 2 * rnd() - 1);
        const double a2 = b[2] > 1e-6 ? (z - b[0] * a0 - b[1] * a1) / b[2] : -1;
        if (a0 < lo || a0 > hi || a1 < lo || a1 > hi || a2 < lo || a2 > hi) continue;
        v[0] = (float)a0, v[1] = (float)a1, v[2] = (float)a2;
        return;
    }
}
typedef struct { int n, lost, lost0, shown; } Res;
static Res pairs(int n) {
    Res r = {0, 0, 0, 0};
    for (int i = 0; i < n; i++) {
        const double zmax = i % 4 ? 1.0 : pow(10.0, 2 * rnd() - 1), zmin = zmax * pow(10.0, -5 + 2 * rnd()), scale = 0.98 / (zmax - zmin);
        const double z = exp(log(zmin * 1.5) + rnd() * (log(zmax * 0.9) - log(zmin * 1.5)));
        const int behind = i % 3 == 2;
        const double gap = behind ? -(1.0 / 4096 + 1.0 / 1024 * rnd()) - 24.0 / 16777216 / 0.98 * (zmax - zmin) / z : i % 3 ? 1e-5 * rnd() * rnd() : 0.0;
        double bo[3], bt[3], dq[3], dt[3];
        float vo[3], vt[3];
        if (z * (1 + gap) < zmin * 1.1) continue;
        triangle(z, zmin, zmax, bo, vo);
        triangle(z * (1 + gap), zmin, zmax, bt, vt);
        double zo = 0, zt = 0;
        for (int k = 0; k < 3; k++) {
            zo += bo[k] * vo[k], zt += bt[k] * vt[k];
            dq[k] = vsh(vo[k], zmin, scale), dt[k] = vsh(vt[k], zmin, scale);
        }
        const uint32_t q = buf(sum3(bo, dq), 0), t0 = buf(sum3(bt, dt), 0), t1 = buf(sum3(bt, dt), 1);
        r.n++;
        if (behind) r.shown += t1 >= q;
        else if ((float)zt >= (float)zo) r.lost0 += t0 < q, r.lost += t1 < q;
    }
    return r;
}

int main(int argc, char **argv) {
    check_source(argc > 1 ? argv[1] : ".");
    CHECK(f24(TNEAR_SCALE) == TNEAR_SCALE && f24(TNEAR_OFFSET) == TNEAR_OFFSET, "the chip's numbers do not hold the two values");
    CHECK(0.98 * -(double)TNEAR_SCALE + TNEAR_OFFSET < 1.0, "the nearest picture would leave the depth range");
    int lost0 = 0, n = 0;
    for (g_cut = 0; g_cut < 2; g_cut++)
        for (g_rast = 0; g_rast < 2; g_rast++) {
            const Res r = pairs(1500000);
            printf("%s, sums %s: %d pairs, lost without the numbers %d, with them %d, wrongly shown %d\n", g_cut ? "cut" : "rounded",
                   g_rast ? "in 17 bits" : "exact", r.n, r.lost0, r.lost, r.shown);
            CHECK(r.lost0 > 1000, "the model does not show the fault");
            CHECK(r.lost == 0, "%d pictures on a surface are lost", r.lost);
            CHECK(r.shown == 0, "%d surfaces that lie behind are shown", r.shown);
            lost0 += r.lost0, n += r.n;
        }
    printf("tnear: %d checks, %d failed: %d pairs of triangles in one plane or a hair apart (%d lost without it), 6 draw loops\n", g_n,
           g_bad, n, lost0);
    return g_bad != 0;
}
