/* The sphere query's far triangles (source/core/natives/trifar.h; docs/design/natives.md): forged triangles, spheres
 * and lists from a fixed seed. Needs no game data (tests/run.sh trifar).
 *
 * - One triangle: trifar_far against a model of the game's test, in single precision, rounding toward zero as the game
 *   does: the unit normal, its arc cosine and arc tangent cut to 16-bit angles, the two rotations, the points of the
 *   motion half a radius apart and its end, the height against the radius, the three edge functions. One case in eight
 *   is a needle, whose cross product is only its products' rounding. A refused triangle is never hit, and no hit uses more
 *   than half of a margin. The same from the other end, whatever the sphere: the model's frame may tilt each triangle only
 *   so far that the header's bound for the points still fits beside it into half of a margin.
 * - Inputs it must not decide: a NaN or an infinity in any place, no area, no motion, no radius, sizes out of range, a
 *   wall that leans by next to nothing.
 * - Whole lists: trifar_ahead in the loop it stands in. Every candidate that runs leaves its number where the game's
 *   leaves words: what all of them write, the words of the arc functions' deeper calls, the error word, the register
 *   the next one saves; the 16th hit ends the loop. With and without the look-ahead: the same hits, the same marks. What
 *   it keeps from one push to the next changes no answer: at every push it is asked again with nothing kept. Some lists
 *   end unseen, and the next one is then like the rest of it: the same place, the same number left, the same sphere, but
 *   never all three. And no list is looked through more than twice.
 * - Planted faults (trifar.h TRIFAR_PLANT): no margins, one edge's sign, one end of the segment forgotten, no leftover
 *   rule, no rule for the 16th hit, the register as it was, no rule for a frame that is not turned over, an edge margin
 *   that is too small for a needle, answers kept for another list. Each must be found.
 *
 * The gate trifar (tools/gates.sh) sends the same kind of cases through the game's own code.
 * usage: trifar_check [triangles [seed]] */
#include <fenv.h>
#include <stdio.h>
#include <stdlib.h>

#include "core/types.h"

static int g_plant;
#define TRIFAR_PLANT(k) (g_plant == (k))
#define PLANTS 9
#define NREC 48
static f32 g_rec[NREC][16]; /* triangle records: the vertices from the seventh word on, the flags in the last */
#define TRIFAR_VERT(p) (&g_rec[p][6])
static long g_note[2];
#define TRIFAR_NOTE(k) (g_note[k]++)
#include "core/natives/trifar.h"
#include "platform/host/triforge.h"

/* ---- the model of the game's test ---------------------------------------------------------------------------------- */

#define PI_F 3.1415927410125732f
#define HALF_PI_F 1.5707963705062866f
#define TURN_F 10430.380859375f /* 65536 / 2 pi */
static f32 g_sin[0x10000];

/* acos: 1 its deeper calls, 2 half of them; up: the frame's */
typedef struct Model { int hit, acos, atan, err, minus, endless; f32 up[3]; } Model;

static f32 len3(const f32 *v) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static void normalize(f32 *v) { const f32 k = 1.0f / len3(v); for (int i = 0; i < 3; i++) v[i] *= k; }

static f32 m_asin(f32 x) { /* 0 < |x| < 1 */
    const f32 q = sqrtf(1.0f - x * x);
    return 2.0f * atanf(fabsf(x) < 0.5f ? x / (1.0f + q) : (1.0f - q) / x);
}
/* the angle, cut toward zero, negated; a NaN has no low bits */
static u32 cut(f32 a) { return a != a ? 0x80000000u : 0u - (u32)(s32)(TURN_F * a); }

static void turn(const f32 m[3][3], const f32 *p, f32 *o) { /* m's columns times p */
    f32 r[3];
    for (int i = 0; i < 3; i++) r[i] = m[0][i] * p[0] + m[1][i] * p[1] + m[2][i] * p[2];
    memcpy(o, r, sizeof r);
}

static Model model(const f32 *s, const f32 *t, int two_sided) {
    Model o = {0, 0, 0, 0, 0, 0, {0, 0, 0}};
    const f32 r = s[0];
    f32 a[3], b[3], w[3], v[3] = {s[4], s[5], s[6]};
    for (int i = 0; i < 3; i++) { a[i] = t[3 + i] - t[i]; b[i] = t[6 + i] - t[i]; w[i] = s[1 + i] - t[i]; }
    f32 n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    if (len3(n) == 0.0f) { n[0] = n[2] = 0.0f; n[1] = 1.0f; }
    else normalize(n);

    /* the two angles that turn the normal up, and what their functions leave */
    const f32 y = n[1], q = n[0] / n[2];
    f32 a1 = HALF_PI_F, a2 = atanf(q);
    if (!(fabsf(y) <= 1.0f)) { a1 = NAN; o.err = 1; }
    else if (fabsf(y) == 1.0f) a1 = y > 0 ? 0.0f : PI_F;
    else if (y != 0.0f) { a1 = HALF_PI_F - m_asin(y); o.acos = fabsf(y) * 0.5f >= 0x1p-126f ? 1 : 2; /* smaller: flushed to zero */ }
    if (q != q) o.err = 1;
    else if (q != 0.0f && fabsf(q) != 1.0f && fabsf(q) < 4294967296.0f) o.atan = 1;
    if (signbit(n[2])) a2 += signbit(n[0]) ? -PI_F : PI_F;
    const u32 ax = cut(a1), ay = cut(a2);
    f32 m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    if (ax) {
        const f32 sn = g_sin[ax & 0xFFFFu], cs = g_sin[(ax + 0x4000u) & 0xFFFFu];
        m[1][1] = cs; m[1][2] = sn;
        m[2][1] = -sn; m[2][2] = cs;
    }
    if (ay) {
        const f32 sn = g_sin[ay & 0xFFFFu], cs = g_sin[(ay + 0x4000u) & 0xFFFFu], c0[3] = {cs, 0, -sn}, c2[3] = {sn, 0, cs};
        f32 x[3], z[3];
        turn((const f32 (*)[3])m, c0, x);
        turn((const f32 (*)[3])m, c2, z);
        memcpy(m[0], x, sizeof x);
        memcpy(m[2], z, sizeof z);
    }
    for (int i = 0; i < 3; i++) o.up[i] = m[i][1];
    turn((const f32 (*)[3])m, a, a);
    turn((const f32 (*)[3])m, b, b);
    turn((const f32 (*)[3])m, w, w);
    const f32 far = len3(v), half = 0.5f * r;
    turn((const f32 (*)[3])m, v, v);
    o.minus = two_sided && 0.0f > w[1];

    f32 d[3] = {v[0], v[1], v[2]}, p[3] = {w[0], w[1], w[2]}, at = 0.0f;
    if (len3(d) == 0.0f) d[0] = d[1] = d[2] = 0.0f;
    else normalize(d);
    for (int i = 0; i < 3; i++) d[i] *= half;
    for (long k = 0;; k++) {
        if (k > 200000) { o.endless = 1; break; }
        const int more = far > at;
        if (!more) for (int i = 0; i < 3; i++) p[i] = w[i] + v[i];
        if (!(fabsf(p[1]) > r)) {
            const f32 f1 = (a[2] - 0.0f) * (p[0] - 0.0f) - (a[0] - 0.0f) * (p[2] - 0.0f);
            const f32 f2 = (b[2] - a[2]) * (p[0] - a[0]) - (b[0] - a[0]) * (p[2] - a[2]);
            const f32 f3 = (0.0f - b[2]) * (p[0] - b[0]) - (0.0f - b[0]) * (p[2] - b[2]);
            if (!(0.0f > f1 * f2) && !(0.0f > f2 * f3) && !(0.0f > f1 * f3)) { o.hit = 1; break; }
        }
        if (!more) break;
        for (int i = 0; i < 3; i++) p[i] = p[i] + d[i];
        at += half;
    }
    return o;
}

/* ---- the checks ---------------------------------------------------------------------------------------------------- */

static double g_most[2] = {-1e30, -1e30}, g_tilt[2];
static long g_n[3], g_hits;

/* The game's up against the unit normal, for any sphere: the largest tilt times distance that an edge can see, and the
 * tilt itself, each with the header's bound for the points: both within half of their margin? */
static int tilt_fits(const f32 *t, const Model *m) {
    V3 a, b, u = v3(m->up[0], m->up[1], m->up[2]);
    const V3 n = game_cross(t, &a, &b);
    if (!(dot(n, n) > (double)TRIFAR_AREA2 * 1.001) || TRIFAR_PLANT(1)) return 1; /* not for the filter; no margins at all */
    const V3 up = unit(n), e[3] = {a, b, sub(b, a)};
    if (dot(u, up) < 0) u = mul(u, -1.0);
    const V3 d = sub(u, up);
    const double points = 513.0 / 4194304.0;
    double most = 0;
    for (int i = 0; i < 3; i++) if (len(e[i]) > 0) most = fmax(most, len(cross(d, unit(e[i]))));
    if (!g_plant) { g_tilt[0] = fmax(g_tilt[0], len(d)); g_tilt[1] = fmax(g_tilt[1], most); }
    return len(d) + points <= TRIFAR_MR / 2.0f && most + points <= TRIFAR_MP / 2.0f;
}

static void show(const char *what, const f32 *s, const f32 *t) {
    printf("%s: sphere r %.9g at (%.9g %.9g %.9g) by (%.9g %.9g %.9g), triangle (%.9g %.9g %.9g) (%.9g %.9g %.9g) (%.9g %.9g %.9g)\n", what, s[0],
           s[1], s[2], s[3], s[4], s[5], s[6], t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8]);
}

static long triangles(long n, int needles) {
    long bad = 0;
    for (long i = 0; i < n; i++) {
        f32 t[9], s[7];
        const u32 z = rnd() % 16u;
        const double size = z == 0 ? ulog(1e-3, 0.5) : z == 1 ? ulog(1000, 20000) : ulog(0.5, 2000);
        fesetround(FE_TONEAREST);
        if (needles || rnd() % 8u == 0) forge_needle(s, t);
        else {
            forge_tri(t, size);
            forge_sphere(s, t, rnd() % 8u ? ulog(0.5, 40) : ulog(0.01, 2000));
        }
        fesetround(FE_TOWARDZERO);
        const int far = trifar_far(s, t);
        const Model m = model(s, t, 0);
        fesetround(FE_TONEAREST);
        g_n[far]++;
        g_hits += m.hit;
        if (!tilt_fits(t, &m) && !bad++ && !g_plant) show("the frame tilts too far", s, t);
        if (m.endless && !far) continue;
        if (far && (m.hit || m.endless)) {
            if (!bad++ && !g_plant) show(far == 1 ? "refused (plane) and hit" : "refused (edge) and hit", s, t);
        } else if (m.hit) {
            double used[2];
            margins_used(s, t, &used[0], &used[1]);
            if ((used[0] > 0.5 || used[1] > 0.5) && !bad++ && !g_plant) show("a hit uses more than half of a margin", s, t);
            for (int k = 0; k < 2; k++) if (used[k] > g_most[k] && !g_plant) g_most[k] = used[k];
        }
    }
    return bad;
}

/* inputs that trifar_far leaves to the original code */
static long undecided(void) {
    static const u32 k_odd[] = {0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0x7F800000u, 0xFF800000u};
    const f32 s0[7] = {2, 10, 300, 10, 1, -1, 1}, t0[9] = {0, 0, 0, 50, 0, 0, 0, 0, 50};
    f32 s[7], t[9];
    long bad = 0;
#define FRESH() (memcpy(s, s0, sizeof s), memcpy(t, t0, sizeof t))
#define EXPECT(want, what) do { if ((trifar_far(s, t) != 0) != (want)) { bad++; printf("undecided: %s\n", what); } } while (0)
    FRESH(); EXPECT(1, "a plain far triangle is not refused");
    for (int i = 0; i < 16; i++)
        for (unsigned k = 0; k < sizeof k_odd / sizeof k_odd[0]; k++) {
            FRESH();
            memcpy(i < 7 ? &s[i] : &t[i - 7], &k_odd[k], 4);
            EXPECT(0, "a NaN or an infinity is refused");
        }
    FRESH(); s[4] = s[5] = s[6] = 0; EXPECT(0, "no motion is refused");
    FRESH(); s[0] = 0; EXPECT(0, "no radius is refused");
    FRESH(); s[0] = -2; EXPECT(0, "a negative radius is refused");
    FRESH(); s[4] = 600; EXPECT(0, "a motion of 300 radii is refused");
    FRESH(); memcpy(t + 3, t, 12); EXPECT(0, "a triangle without area is refused");
    FRESH(); for (int i = 0; i < 3; i++) t[6 + i] = 3 * t[3 + i]; EXPECT(0, "three points in a line are refused");
    FRESH(); s[2] = 2e6f; EXPECT(0, "a size out of range is refused");
    FRESH(); t[4] = 50; t[5] = 0; t[3] = 0; s[1] = 300; EXPECT(1, "a plain wall is not refused");
    t[3] = 1e-36f; EXPECT(0, "a wall that leans by next to nothing is refused");
#undef EXPECT
#undef FRESH
    return bad;
}

typedef struct Marks { u32 hits, order, all, few, any, deep, err; f32 saved, reg; } Marks;
#define ERR_NAN 0x44Du
static long g_stepped, g_run, g_sixteen, g_alike[3];
static TrifarRun g_kept; /* as the native has it: one, from query to query */

/* the loop over a list; the last `unseen` candidates without the look-ahead. How often what is kept changed an answer, and
 * whether the list was looked through more than twice. */
static long loop(const f32 *s, const u32 *list, s32 left, int ahead, s32 unseen, u32 err, Marks *o) {
    const long most = 2L * left, note[2] = {g_note[0], g_note[1]};
    long other = 0;
    int again = 0;
    memset(o, 0, sizeof *o);
    o->err = err;
    o->reg = 77.0f;
    while (left > 0) {
        if (ahead && left > unseen) {
            f32 rs = 0.0f, rs1 = 0.0f;
            const s32 n = trifar_ahead(s, list, left, o->hits, o->err == ERR_NAN, &rs, &g_kept);
            const long now[2] = {g_note[0], g_note[1]};
            TrifarRun none = trifar_anew(left);
            other += trifar_ahead(s, list, left, o->hits, o->err == ERR_NAN, &rs1, &none) != n || (n && rs != rs1) || (again && n);
            memcpy(g_note, now, sizeof now);
            again = n != 0;
            if (n) { /* the loop's head, and the push again, at the candidate it stopped at */
                if (!TRIFAR_PLANT(6)) o->reg = rs;
                list += n;
                left -= n;
                g_stepped += n;
                continue;
            }
            g_run++;
        }
        const u32 id = list[0] + 1;
        const Model m = model(s, TRIFAR_VERT(list[0]), trifar_two_sided(TRIFAR_VERT(list[0])));
        o->saved = o->reg;
        o->reg = m.minus ? -s[0] : s[0];
        o->all = id;
        if (m.acos || m.atan) o->few = id;
        if (m.acos == 1 || m.atan) o->any = id;
        if (m.acos == 1) o->deep = id;
        if (m.err) o->err = ERR_NAN;
        if (m.hit) {
            o->order = o->order * 31u + id;
            if (++o->hits >= 16u) break;
        }
        list++;
        left--;
    }
    return other + (g_note[0] - note[0] > most || g_note[1] - note[1] > most);
}

static long lists(long n) {
    static u32 mem[3 * NREC];
    f32 s[7] = {1, 0, 0, 0, 0, 0, 0};
    long bad = 0;
    for (long i = 0; i < n; i++) {
        f32 t[9];
        const u32 lk = rnd() % 8u;
        const u32 same = g_kept.left > 1 && g_kept.left < NREC && g_kept.list && g_kept.list <= mem + 2 * NREC ? rnd() % 6u : 9u;
        u32 cnt = lk < 5 ? 1u + rnd() % 8u : lk < 7 ? 1u + rnd() % 20u : 14u + rnd() % (NREC - 14u);
        u32 *list = mem + rnd() % NREC;
        /* the last query ended unseen: this one is like the rest of it in two of the three things that tell them apart */
        if (same < 3) {
            if (same != 0) list = mem + (g_kept.list - mem);
            if (same != 1) cnt = (u32)g_kept.left;
            if (same == 0 && list == g_kept.list) list++;
            if (same == 1 && cnt == (u32)g_kept.left) cnt++;
            g_alike[same] += !g_plant;
        }
        const u32 hot = lk == 7 ? 5u + rnd() % 90u : rnd() % 6u == 0 ? 85u : rnd() % 30u; /* how many of a hundred are at the sphere */
        const int flat = rnd() % 3u == 0;                                                 /* floors: they leave no deep words */
        const int level = rnd() % 8u == 0;                                                /* walls in one plane with the centre */
        const double r = same < 2 ? s[0] : ulog(0.5, 40);
        fesetround(FE_TONEAREST);
        forge_tri(t, ulog(1, 500));
        if (same >= 2) forge_sphere(s, t, r);
        const V3 c0 = v3(s[1], s[2], s[3]);
        for (u32 k = 0; k < cnt; k++) {
            forge_near(t, c0, r, hot, flat);
            if (level && rnd() % 8u) for (int j = 0; j < 3; j++) t[3 * j] = s[1]; /* on which side it is, is not sure */
            memcpy(g_rec[k] + 6, t, sizeof t);
            const u32 fl = rnd() % 3u && !level ? 0u : 0x00800000u;
            memcpy(g_rec[k] + 15, &fl, 4);
            list[k] = k;
        }
        fesetround(FE_TOWARDZERO);
        const u32 err = rnd() % 8u < 6u ? ERR_NAN : 0u;
        const s32 unseen = rnd() % 4u ? 0 : 1 + (s32)(rnd() % cnt);
        Marks a, b;
        loop(s, list, (s32)cnt, 0, 0, err, &a);
        const long other = loop(s, list, (s32)cnt, 1, unseen, err, &b);
        g_sixteen += a.hits >= 16u;
        if (!memcmp(&a, &b, sizeof a) && !other) continue;
        if (!bad++ && !g_plant)
            printf("a list of %u differs: hits %u/%u, last %u/%u, deep %u/%u, %u/%u and %u/%u, error word %X/%X, saved %g/%g; %ld answers"
                   " changed by what was kept, or too much work\n", cnt, a.hits, b.hits, a.all, b.all, a.few, b.few, a.any, b.any, a.deep,
                   b.deep, a.err, b.err, a.saved, b.saved, other);
    }
    fesetround(FE_TONEAREST);
    return bad;
}

int main(int argc, char **argv) {
    const long n = argc > 1 ? atol(argv[1]) : 2000000;
    if (argc > 2) g_rng = strtoull(argv[2], NULL, 0) * 2654435769ull | 1u;
    for (u32 i = 0; i < 0x10000u; i++) g_sin[i] = (f32)sin(i * (3.14159265358979323846 / 32768.0));
    int wrong = 0, found = 0;
    char planted[160] = "";
    const long bad = triangles(n, 0) + undecided() + lists(n / 8);
    if (bad) wrong++;
    if (g_hits * 50 < n || g_n[1] * 20 < n || g_n[2] * 20 < n || !g_alike[0] || !g_alike[1] || !g_alike[2]) {
        wrong++;
        printf("the cases have too few hits, refusals or lists like the last one\n");
    }
    const long hits = g_hits, plane = g_n[1], edge = g_n[2], stepped = g_stepped, run = g_run, sixteen = g_sixteen;
    for (g_plant = 1; g_plant <= PLANTS; g_plant++) {
        const long f = g_plant <= 3 ? triangles(n / 10, 0) : g_plant == 8 ? triangles(n / 40, 1) : lists(n / 20);
        if (f) found++;
        else { wrong++; printf("the planted fault %d is not found\n", g_plant); }
        snprintf(planted + strlen(planted), sizeof planted - strlen(planted), "%s%ld", g_plant > 1 ? ", " : "", f);
    }
    printf("trifar_check: %ld triangles (%ld refused by the plane, %ld by an edge, %ld hit) and %ld lists (%ld candidates stepped over,"
           " %ld run, %ld lists with 16 hits, %ld like the one before): %ld wrong; hits use at most %.3f of the plane's margin, %.3f of an edge's; tilt at most"
           " %.3g rad, %.3g over an edge; %d of %d planted faults found (%s)\n", n, plane, edge, hits, n / 8, stepped, run, sixteen, g_alike[0] + g_alike[1] + g_alike[2], bad,
           g_most[0], g_most[1], g_tilt[0], g_tilt[1], found, PLANTS, planted);
    return wrong != 0;
}
