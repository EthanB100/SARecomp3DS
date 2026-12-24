#pragma once
/* Host only: forged triangles and moving spheres for the proofs of the sphere query's far triangles (core
 * natives/trifar.h): platform/host/tricheck.c sends them through the game's own code, tests/trifar_check.c through a
 * model of it. Most cases lie where a margin ends. Include trifar.h first: the margins are its own. */
#include <math.h>
#include <string.h>

static u64 g_rng = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (u32)(g_rng >> 32); }
static double ud(void) { return (double)rnd() / 4294967296.0; }                     /* 0 .. 1 */
static double us(void) { return 2.0 * ud() - 1.0; }                                 /* -1 .. 1 */
static double ulog(double a, double b) { return a * pow(b / a, ud()); }             /* evenly over the orders of size */

typedef struct V3 { double v[3]; } V3;
static V3 v3(double x, double y, double z) { V3 o = {{x, y, z}}; return o; }
static V3 add(V3 a, V3 b, double k) { for (int i = 0; i < 3; i++) a.v[i] += k * b.v[i]; return a; }
static V3 sub(V3 a, V3 b) { return add(a, b, -1.0); }
static V3 mul(V3 a, double k) { for (int i = 0; i < 3; i++) a.v[i] *= k; return a; }
static double dot(V3 a, V3 b) { return a.v[0] * b.v[0] + a.v[1] * b.v[1] + a.v[2] * b.v[2]; }
static V3 cross(V3 a, V3 b) {
    return v3(a.v[1] * b.v[2] - a.v[2] * b.v[1], a.v[2] * b.v[0] - a.v[0] * b.v[2], a.v[0] * b.v[1] - a.v[1] * b.v[0]);
}
static double len(V3 a) { return sqrt(dot(a, a)); }
static V3 unit(V3 a) { const double l = len(a); return l > 0 ? mul(a, 1.0 / l) : v3(0, 1, 0); }
static V3 rdir(void) { V3 o; do o = v3(us(), us(), us()); while (len(o) > 1.0 || len(o) < 0.05); return unit(o); }
static V3 vert(const f32 *t, int k) { return v3(t[3 * k], t[3 * k + 1], t[3 * k + 2]); }

/* a triangle of about that size at a place like a stage's */
static void forge_tri(f32 *t, double size) {
    V3 p[3];
    const u32 shape = rnd() % 12u;
    const V3 o = rnd() % 5u == 0 ? v3(0, 0, 0) : v3(us() * ulog(10, 20000), us() * ulog(10, 8000), us() * ulog(10, 20000));
    if (shape < 4) { /* any three points */
        for (int i = 0; i < 3; i++) p[i] = add(o, v3(us(), us(), us()), size);
    } else if (shape < 6) { /* a sliver: the third point next to the line of the other two */
        const V3 d = rdir();
        p[0] = o;
        p[1] = add(o, d, size);
        p[2] = add(add(o, d, size * (ud() * 1.4 - 0.2)), unit(cross(d, rdir())), size * ulog(1e-5, 0.1));
    } else if (shape < 10) { /* a floor, a ceiling or a wall on a grid, exactly flat or nearly */
        const int k = (int)(rnd() % 3u);
        static const double k_grid[5] = {0.5, 1.0, 2.0, 5.0, 10.0};
        const double g = k_grid[rnd() % 5u], off = shape == 9 ? size * ulog(1e-6, 2e-2) : 0.0;
        for (int i = 0; i < 3; i++) {
            p[i] = add(o, v3(us(), us(), us()), size);
            for (int j = 0; j < 3; j++) p[i].v[j] = floor(p[i].v[j] / g) * g;
            p[i].v[k] = floor(o.v[k] / g) * g + us() * off;
        }
    } else { /* a wall at any heading */
        V3 h = rdir();
        h.v[1] = 0;
        h = unit(h);
        p[0] = o;
        p[1] = add(o, v3(0, 1, 0), size * us());
        p[2] = add(add(o, h, size * ud()), v3(0, 1, 0), size * us());
    }
    if (rnd() & 1u) { const V3 x = p[1]; p[1] = p[2]; p[2] = x; }
    for (int i = 0; i < 9; i++) t[i] = (f32)p[i / 3].v[i % 3];
}

/* what single precision keeps of x, cut toward zero as the game rounds; and a * b - c * d in it */
static f32 cut0(double x) { const f32 f = (f32)x; return fabs((double)f) > fabs(x) ? nextafterf(f, 0.0f) : f; }
static double diff2(double a, double b, double c, double d) { return cut0((double)cut0(a * b) - cut0(c * d)); }
/* the edges 0-1 and 0-2 and their cross product as the game and trifar_far have it, which for a needle is far from the
 * exact one */
static V3 game_cross(const f32 *t, V3 *a, V3 *b) {
    *a = sub(vert(t, 1), vert(t, 0));
    *b = sub(vert(t, 2), vert(t, 0));
    for (int i = 0; i < 3; i++) { a->v[i] = cut0(a->v[i]); b->v[i] = cut0(b->v[i]); }
    return v3(diff2(a->v[1], b->v[2], a->v[2], b->v[1]), diff2(a->v[2], b->v[0], a->v[0], b->v[2]), diff2(a->v[0], b->v[1], a->v[1], b->v[0]));
}

/* The parts of its margins a (hit) case uses: how far the segment is outside the plane's and the farthest edge's
 * bound, over the margin of trifar_far; 0 and below: inside. */
static void margins_used(const f32 *s, const f32 *t, double *plane, double *edge) {
    V3 a, b, w = sub(v3(s[1], s[2], s[3]), vert(t, 0));
    const V3 n = game_cross(t, &a, &b);
    for (int i = 0; i < 3; i++) w.v[i] = cut0(w.v[i]);
    const V3 m = v3(s[4], s[5], s[6]), e = add(w, m, 1.0);
    const double nl = len(n), r = s[0];
    *plane = *edge = -1e30;
    if (!(nl > 0 && TRIFAR_M0 > 0)) return;
    const V3 u = mul(n, 1.0 / nl), c = sub(b, a);
#define L1(x) (fabs((x).v[0]) + fabs((x).v[1]) + fabs((x).v[2]))
    const double d0 = dot(u, w), d1 = dot(u, e), q = L1(w) + L1(m), far = TRIFAR_M0 + TRIFAR_MR * q;
    if ((d0 > 0) == (d1 > 0)) *plane = (fmin(fabs(d0), fabs(d1)) - r) / far;
    const double all = q + L1(a) + L1(b), mm = TRIFAR_M0 + TRIFAR_MR * (r + far) + TRIFAR_MP * q, x = TRIFAR_MX * (L1(a) + L1(b)) * all;
    const V3 dir[3] = {a, c, b}, out[3] = {cross(a, u), cross(c, u), cross(u, b)}; /* outward, as long as the edge */
    const V3 org[3] = {v3(0, 0, 0), a, v3(0, 0, 0)};
    for (int k = 0; k < 3; k++) {
        const double l = L1(dir[k]);
        if (!(l > 0)) continue;
        const double o = fmin(dot(out[k], sub(w, org[k])), dot(out[k], sub(e, org[k]))) / (l * mm + x);
        if (o > *edge) *edge = o;
    }
#undef L1
}

/* The game's frame for the unit normal of n: the normal's height as the game computes it, and the two angles that turn
 * it up, each cut to 1/65536 turn. o: their sines and cosines. */
typedef struct Turn { double sa, ca, sb, cb; } Turn;
static double game_height(V3 n) {
    const double nn = cut0((double)cut0((double)cut0(n.v[0] * n.v[0]) + cut0(n.v[1] * n.v[1])) + cut0(n.v[2] * n.v[2]));
    return nn > 0 ? cut0(n.v[1] * cut0(1.0 / cut0(sqrt(nn)))) : 1.0;
}
static Turn game_turn(V3 n) {
    const double unit_ = 3.14159265358979323846 / 32768.0, y = game_height(n);
    const double a = fabs(y) <= 1.0 ? floor(acos(y) / unit_) * unit_ : 0.0, b = trunc(atan2(n.v[0], n.v[2]) / unit_) * unit_;
    Turn o = {sin(a), cos(a), sin(b), cos(b)};
    return o;
}

/* A needle: three points next to one line, whose cross product is only the rounding of its products and can lie along
 * the line. The sphere's centre is where the game's own frame has that line, however far along it: there the game can
 * call it hit, and the frame's tilt acts on the whole distance.
 *
 * Half of them are any needles, the others the worst: a steep line whose cross product is exactly vertical and three
 * roundings long, so that the unit normal's height is cut to less than 1. Two products cancel and the third does not:
 * likely with the first two just above a power of two and the third just below one, and even then one pair of edges in
 * 500 or so. Their digits do the same at any other power of two, so a pair that is found serves for 32 needles. */
static const V3 *needle_digits(void) {
    static V3 e[2];
    static u32 used;
    if (used++ % 32u) return e;
    for (;;) {
        const double x = 1.0 + ud(), p = 1.0 - 0.02 * ud(), q = 1.0 - 0.02 * ud();
        const f32 v[3] = {(f32)x, (f32)(x * (1.0 + 0.02 * ud()) / (p * q)), (f32)(x * q)};
        f32 t[9] = {0};
        for (int i = 0; i < 3; i++) {
            const u32 off = rnd() % 3u;
            t[3 + i] = v[i];
            t[6 + i] = (f32)(2.0 / (x * x) * p * v[i]);
            if (off) t[6 + i] = nextafterf(t[6 + i], off == 1 ? HUGE_VALF : 0.0f);
        }
        const V3 n = game_cross(t, &e[0], &e[1]);
        if (n.v[0] == 0 && n.v[2] == 0 && n.v[1] != 0 && fabs(game_height(n)) < 1.0) return e;
    }
}
static void forge_needle(f32 *s, f32 *t) {
    if (rnd() & 1u) {
        const double size = ulog(10, 2e5), steep = ulog(0.3, 300), c = 1.0 / sqrt(1.0 + steep * steep);
        const double head = (rnd() % 4u ? us() * ulog(1e-5, 1) : 3.2 * us()) + (rnd() & 1u ? 1.5707963267948966 : 0.0);
        const double off = rnd() & 1u ? 0.0 : ulog(1, 20000), at = (rnd() % 4u ? size : -size) * ulog(1e-3, 2);
        const V3 o = v3(us() * off, us() * off, us() * off), d = v3(c * cos(head), rnd() & 1u ? c * steep : -c * steep, c * sin(head));
        const u32 k = rnd() % 3u, k1 = (k + 1u + (rnd() & 1u)) % 3u;
        for (u32 i = 0; i < 3; i++) {
            const f32 x = (f32)(o.v[i] + at * d.v[i]);
            t[3 * k + i] = (f32)o.v[i];
            t[3 * k1 + i] = (f32)(o.v[i] + size * d.v[i]);
            t[3 * (3u - k - k1) + i] = rnd() % 4u ? x : nextafterf(x, rnd() & 1u ? HUGE_VALF : -HUGE_VALF);
        }
    } else {
        const V3 *e = needle_digits();
        const int top = 4 + (int)(rnd() % 13u), level = top - (int)(rnd() % 7u), low = level - (int)(rnd() % 13u), third = (int)(rnd() % 8u);
        const int size[3] = {level, top, low};
        const u32 sign = rnd(), axis = sign & 16u ? 2u : 0u, first = sign & 32u ? 1u : 2u; /* which axis is which, and which point */
        for (u32 i = 0; i < 3; i++) {
            const u32 j = i == 1 ? 1u : i ^ axis;
            const double k = (sign >> i & 1u ? -1.0 : 1.0) * ldexp(1.0, size[j]);
            t[i] = 0.0f;
            t[3 * first + i] = (f32)(k * e[0].v[j]);
            t[3 * (3u - first) + i] = (f32)((sign & 8u ? -k : k) * ldexp(e[1].v[j], -third));
        }
    }
    V3 a, b;
    const V3 n = game_cross(t, &a, &b);
    /* the longer edge in the game's frame, a place on its line at a height; and back */
    const Turn f = game_turn(n);
    const V3 e = len(a) > len(b) ? a : b;
    const double r = ulog(1e-3, 30), z0 = f.sb * e.v[0] + f.cb * e.v[2];
    const double k = (rnd() & 1u ? 1.0 : -1.0) * (rnd() % 4u ? ulog(300, 4e5) / fmax(len(e), 1e-3) : ulog(0.3, 3));
    const double px = k * (f.cb * e.v[0] - f.sb * e.v[2]), py = us() * r, pz = k * (f.ca * z0 - f.sa * e.v[1]), z1 = f.sa * py + f.ca * pz;
    const V3 w = v3(f.cb * px + f.sb * z1, f.ca * py - f.sa * pz, f.cb * z1 - f.sb * px);
    const double move = r * ulog(1e-6, 0.5);
    s[0] = (f32)r;
    for (int i = 0; i < 3; i++) {
        s[1 + i] = (f32)(t[i] + w.v[i]);
        for (u32 j = rnd() % 3u; j; j--) s[1 + i] = nextafterf(s[1 + i], rnd() & 1u ? HUGE_VALF : -HUGE_VALF);
        s[4 + i] = (f32)(move * us());
    }
}

/* a moving sphere at triangle t, most often where a verdict changes */
static void forge_sphere(f32 *s, const f32 *t, double r) {
    const V3 p[3] = {vert(t, 0), vert(t, 1), vert(t, 2)}, a = sub(p[1], p[0]), b = sub(p[2], p[0]);
    const V3 u = unit(cross(a, b));
    const u32 kind = rnd() % 16u;
    const double side = rnd() & 1u ? 1.0 : -1.0, vl = rnd() % 4u ? r * ulog(1e-3, 8) : r * ulog(1e-4, 250);
    V3 foot, out = v3(0, 0, 0), along = unit(a);
    double h;
    if (kind < 6) { /* over the face, one radius from the plane */
        double x = ud(), y = ud();
        if (x + y > 1) { x = 1 - x; y = 1 - y; }
        foot = add(add(p[0], a, x), b, y);
        h = r + (TRIFAR_M0 + TRIFAR_MR * (len(sub(foot, p[0])) + vl)) * (ud() * 1.6 - 0.1);
    } else if (kind < 13) { /* over an edge or a corner */
        const int k = (int)(rnd() % 3u);
        const V3 g = p[k], e = sub(p[(k + 1) % 3], g);
        along = unit(e);
        out = cross(along, u);
        foot = add(g, e, kind == 12 ? (double)(rnd() & 1u) : ud() * 1.1 - 0.05);
        const double m = TRIFAR_M0 + TRIFAR_MR * r + TRIFAR_MP * (len(sub(foot, p[0])) + vl);
        foot = add(foot, out, m * (ud() * 2.2 - 0.2));
        if (kind == 12) foot = add(foot, along, m * us());
        const u32 hk = rnd() % 4u;
        h = r * (hk == 0 ? ud() : hk == 1 ? 1.0 - ulog(1e-6, 1e-2) : hk == 2 ? 1.0 + 0.01 * us() : ulog(1e-4, 1));
    } else { /* anywhere near */
        foot = add(add(add(p[0], a, us() * 1.5), b, us() * 1.5), u, 0);
        h = r * us() * 3.0;
    }
    /* the motion: along the plane, the edge, away from it, or anywhere */
    const u32 mk = rnd() % 8u;
    V3 v = mk < 2 ? along : mk < 4 ? unit(add(mul(along, us()), out, ud() + 1e-3)) : mk < 6 ? unit(add(cross(u, rdir()), u, side * ulog(1e-6, 1))) : rdir();
    if (mk == 5) v = mul(u, side);
    v = mul(v, vl);
    V3 c = add(foot, u, side * h);
    if (rnd() & 1u) c = sub(c, v); /* the motion's end is the near one */
    s[0] = (f32)r;
    for (int i = 0; i < 3; i++) { s[1 + i] = (f32)c.v[i]; s[4 + i] = (f32)v.v[i]; }
}

/* a triangle of a list: at the sphere (hot of a hundred) or beside it; flat: most are floors and ceilings */
static void forge_near(f32 *t, V3 c, double r, u32 hot, int flat) {
    forge_tri(t, ulog(2, 600));
    if (flat && rnd() % 8u) for (int j = 1; j < 3; j++) t[3 * j + 1] = t[1];
    const int at = rnd() % 100u < hot;
    const V3 m = mul(add(add(vert(t, 0), vert(t, 1), 1), vert(t, 2), 1), 1.0 / 3.0);
    const V3 d = add(sub(c, m), at ? v3(us(), us(), us()) : rdir(), at ? r * 0.6 : r * ulog(0.5, 40));
    for (int j = 0; j < 9; j++) t[j] = (f32)(t[j] + d.v[j % 3]);
    if (rnd() % 40u == 0) memcpy(t + 3, t, 12); /* no area */
    if (rnd() % 30u == 0) { /* a floor or a ceiling whose cross product is one bit past a power of two: the unit normal's
                             * height comes out past 1, and its arc cosine is a NaN */
        const f32 h = (f32)(c.v[1] + 2000.0 * us()), x = (f32)ldexp(1.0, (int)(rnd() % 8u));
        const f32 z = (f32)ldexp(1.0 + 1.0 / 8388608.0, (int)(rnd() % 8u));
        const f32 floor_[9] = {0, h, 0, 0, h, z, x, h, 0}, ceiling[9] = {0, h, 0, x, h, 0, 0, h, z};
        memcpy(t, rnd() & 1u ? floor_ : ceiling, sizeof floor_);
    }
    if (rnd() % 60u == 0) { /* a wall that leans by less than 2^-125: its arc cosine halves that to nothing */
        const double h = ldexp(1.0, (int)(rnd() % 8u)), y = floor(c.v[1] + 300.0 * us()), z = floor(c.v[2] + 300.0 * us());
        const f32 wall[9] = {0, (f32)y, (f32)z, (f32)(h * ldexp(1.0 + ud(), -126)), (f32)(y + h), (f32)z, 0, (f32)y, (f32)(z + 8)};
        memcpy(t, wall, sizeof wall);
    }
}

static const u32 k_special[] = {0x7FC00000u, 0x7F800001u, 0xFFC00000u, 0x7F800000u, 0xFF800000u, 0x80000000u, 0x00000001u, 0x7F7FFFFFu};
#define SPECIAL(f) do { const u32 x = k_special[rnd() % (sizeof k_special / 4)]; memcpy(&(f), &x, 4); } while (0)
