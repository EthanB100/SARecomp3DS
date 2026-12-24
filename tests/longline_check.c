/* The forged test of the very long line (host only; source/core/natives/longline.c, included here): lines of 16 points and more past,
 * towards and through a box, at any place, angle and size, with odd numbers in every part. The function goes on along the line; then
 *  - as tests/run.sh builds it (no game data): a model of the search's pass goes the same way point by point. None of the points
 *    passed over may lie in the box, the place it came to must be the same bits, it may only have stopped where a point is
 *    within the bounds or the line ends, and a call that it declines must have changed nothing;
 *  - with -DLONGLINE_REAL the interpreter also runs the game's own search from a forged frame to its end, once as it is and once with
 *    the function called at every matrix push as the app calls it: the whole CPU but for the counts of instructions and stores, and
 *    every byte of main RAM, must be the same at the end. Out of a main-RAM dump (your own; never part of this repository).
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource tests/longline_check.c -o build/tests/longline.exe
 *   build/tests/longline.exe CASES [SEED] [PLANT]
 *
 *   H=source/platform/host; S="$(find source/core -name '[a-z]*.c' ! -name longline.c) $H/dnstats.c $H/njcheck.c $H/walkcheck.c"
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DRECOMP_EMPTY -DLONGLINE_REAL \
 *         tests/longline_check.c $S -o build/longline_real.exe
 *   build/longline_real.exe CASES SEED PLANT <main-RAM dump, 16 MB>
 *
 * PLANT k builds in a planted fault (longline.c LONGLINE_PLANT), and the run must find mismatches: that is its OK. 1 no bound for the
 * depth, 2 the place in one product, 3 the speed without the sums' rounding, 4 the middle ignored, 5 the last passes not left to the game.
 * Without a plant every kind of case must have been met (the cells). Last line: "longline: OK ..." (exit 0) or "longline: FAIL ..."
 * (exit 1). */
#include <math.h>
static double sine(double a) { return sin(a); } /* (sh4_ops.h forbids the name) */
static int g_plant;
#define RT_TEST
#define LONGLINE_PLANT(k) (g_plant == (k))
#define LONGLINE_MIN 16
#include "core/natives/longline.c"
#include <fenv.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef LONGLINE_REAL
_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[RAM_SIZE >> 5];
int g_routines;
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) { (void)lo; (void)bytes; (void)hash; (void)epoch; (void)ok; return 1; }
void dc_log(const char *fmt, ...) { (void)fmt; }
#else
void dc_log(const char *fmt, ...) { (void)fmt; } /* main.c's */
volatile int g_render_job_step;     /* render_job_host.c's */
#endif

static u64 g_x;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 7; g_x ^= g_x << 17; return (u32)(g_x >> 16); }
static u32 below(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return below(n) == 0; }
static f32 rand_m(f32 to) { return (f32)((double)to * ((double)rnd() / 2147483648.0 - 1.0)); }
static f32 rand_odd(void) {     /* a zero, a denormal, an infinity, not a number, a huge one */
    const u32 s = rnd() & 0x80000000u, k = below(5);
    return u2f(s | (k == 0 ? 0u : k == 1 ? 1u + below(0x7FFFFFu) : k == 2 ? 0x7F800000u : k == 3 ? 0x7F800001u + below(0x7FFFFEu) : 0x70000000u + below(0x0F000000u)));
}

enum { C_RZ, C_MISS, C_HIT, C_INSIDE, C_FAR, C_BIG, C_STUCK, C_SLOW, C_NONUM, C_STILL, C_DECLINED, C_SHORT, C_WHOLE, C_STOPPED, NCELL };
static const char *const k_cell[NCELL] = {"rounding toward zero", "lines past the box", "into the box", "from inside it", "100,000 and more away",
    "places near 1,000,000", "a sum that stays the same", "steps near the rounding", "something is no number", "a step of nothing", "calls declined",
    "too short", "to the end", "stopped at the bounds"};
static unsigned long long g_cell[NCELL], g_points, g_over;
static u32 g_bad, g_told, g_case;
static void bad(const char *fmt, ...) {
    if (g_told++ < (g_plant ? 0u : 6u)) {
        va_list ap;
        va_start(ap, fmt);
        printf("  case %u: ", (unsigned)g_case); vprintf(fmt, ap); printf("\n");
        va_end(ap);
    }
    g_bad++;
}

/* a line: the box (half its width and height, the middle, the angle), the player (radius, half the height), the first point, the
 * step, the passes left when the search asks for the first point */
typedef struct Line { f32 size[2], mid[3], r, h, p[3], step[3]; s32 angle; u32 n; int odd; } Line;

static f32 last(f32 v) { return fabsf(v) * 0x1p-23f; }
static void forge(Line *l, u32 most) {
    static const f32 k_speed[] = {2.5f, 2.5f, 2.5f, 40.0f, 0.3f, 0.01f};
    memset(l, 0, sizeof *l);
    const int big = one_in(4), kind = (int)below(6);
    const f32 v = k_speed[below(6)];
    f32 dir[3], to[3], len = 0;
    l->size[0] = fabsf(rand_m(one_in(3) ? 200.0f : 30.0f)); l->size[1] = fabsf(rand_m(60.0f));
    l->r = fabsf(rand_m(12.0f)); l->h = fabsf(rand_m(20.0f));
    if (one_in(12)) { l->size[0] = 0; l->size[1] = 0; }
    if (one_in(12)) l->r = l->h = 0;
    l->angle = one_in(4) ? (s32)(0x4000u * below(4)) : one_in(4) ? (s32)(0x2000u + 0x4000u * below(4)) : (s32)(rnd() - 0x80000000u);
    for (int i = 0; i < 3; i++) l->mid[i] = rand_m(big ? 1.1e6f : 3000.0f);
    do { for (int i = 0; i < 3; i++) dir[i] = one_in(4) ? 0 : rand_m(1); len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]); } while (!(len > 0.01f));
    l->n = 16 + below(one_in(3) ? most : most / 8 + 1);
    for (int i = 0; i < 3; i++) l->step[i] = dir[i] / len * v;
    /* a place at the box or beside it, and back from there along the line */
    const f32 reach = l->size[0] + 2 * l->r + 50.0f;
    for (int i = 0; i < 3; i++) to[i] = l->mid[i] + (kind == 0 ? rand_m(4 * reach) : kind < 4 ? rand_m(i == 1 ? l->size[1] + l->h : reach) : rand_m(1));
    f32 back = (f32)below(l->n + l->n / 4) * (one_in(30) ? 0.0f : 1.0f);
    if (big && one_in(2)) {                                 /* so slow that the sums' rounding counts */
        for (int i = 0; i < 3; i++) if (one_in(2)) l->step[i] = last(to[i]) * (0.3f + 0.1f * (f32)below(20)) * (dir[i] < 0 ? -1.0f : 1.0f);
        back *= 1.0f + 0.1f * (f32)below(11);
    }
    for (int i = 0; i < 3; i++) l->p[i] = to[i] - l->step[i] * back;
    if (kind == 5) for (int i = 0; i < 3; i++) l->p[i] = rand_m(one_in(2) ? 1.0e6f : 5000.0f);      /* from anywhere */
    if (big && one_in(8)) {                                 /* straight at it, a step rounded up to a whole last place */
        const int a = (int)below(3);
        const f32 u = u2f(f2u(l->mid[a]) + 1) - l->mid[a], way = u * (dir[a] < 0 ? -1.0f : 1.0f);
        l->n = most / 2 + below(most / 2);
        for (int i = 0; i < 3; i++) l->p[i] = l->mid[i], l->step[i] = 0;
        l->step[a] = way * (0.52f + 0.05f * (f32)below(9)); l->p[a] = l->mid[a] - way * (f32)l->n * (0.3f + 0.05f * (f32)below(14));
    }
    if (one_in(20)) { l->step[0] = l->step[1] = l->step[2] = 0; if (one_in(2)) l->step[below(3)] = one_in(2) ? 0.001f : last(l->p[0]) * 0.2f; }
    if (one_in(12)) {
        const f32 o = rand_odd();
        l->odd = 1;
        switch (below(6)) {
        case 0: l->size[below(2)] = o; break;
        case 1: l->mid[below(3)] = o; break;
        case 2: l->r = o; break;
        case 3: l->h = o; break;
        case 4: l->p[below(3)] = o; break;
        default: l->step[below(3)] = o; break;
        }
    }
}

/* what the pass of the point p does: in the box, or not */
static int hit(const Line *l, const f32 *p) {
    const double a = (double)(-l->angle & 0xFFFF) * (3.14159265358979323846 / 32768.0);
    const f32 s = (f32)sine(a), c = (f32)sine(a + 3.14159265358979323846 / 2), dx = p[0] - l->mid[0], dy = p[1] - l->mid[1], dz = p[2] - l->mid[2];
    const f32 x = (f32)((double)c * dx + (double)s * dz), y = dy, z = (f32)((double)c * dz - (double)s * dx);
    return y + l->h > -l->size[1] && l->size[1] > y - l->h && x + l->r > -l->size[0] && l->size[0] > x - l->r &&
           ((50.0f > z - l->r && !(0.0f > z - l->r)) || (0.0f > z - l->r && z > -50.0f));
}

#define SP (0x8C000000u + 0x00F000u) /* the stack: the frames below it */
#define UNIT 0x8C67C580u
static u8 *ram(u32 a) { return g_ram_arr + (a & (RAM_SIZE - 1u)); }
static void w32(u32 a, u32 v) { memcpy(ram(a), &v, 4); }
static u32 r32(u32 a) { u32 v; memcpy(&v, ram(a), 4); return v; }

/* the frame F of the search as at 0x8C032F68, and what its registers hold there */
static void frame(Sh4 *c, const Line *l, u32 f) {
    for (u32 o = 0; o < 100; o += 4) w32(f + o, rnd());
    memcpy(ram(f), l->size, 8);
    w32(f + 12, f2u(-l->size[1])); w32(f + 16, f2u(-l->size[0])); w32(f + 8, f2u(l->r + 0.1f));
    memcpy(ram(f + 40), l->step, 12);
    w32(f + 68, (u32)l->angle);
    memcpy(ram(f + 76), l->mid, 12);
    memcpy(ram(f + 88), l->p, 12);
    c->r[15] = f; c->r[12] = f + 64; c->r[14] = f + 40;
    c->fr[14] = f2u(l->r); c->fr[15] = f2u(l->h); c->fr[12] = f2u(50.0f);
}

static void one_model(const Line *l) {
    f32 far[3], p[3], q[3];
    if (!longline_far(l->size, l->r, l->h, far)) { g_cell[C_DECLINED]++; }
    else {
        memcpy(p, l->p, 12); memcpy(q, l->p, 12);
        const u32 n = longline_ahead(p, l->step, l->mid, far, l->n - 2);
        for (u32 i = 0; i < n; i++) {
            if (hit(l, q)) { bad("point %u of %u is in the box", (unsigned)i, (unsigned)n); return; }
            for (int a = 0; a < 3; a++) q[a] = FCANON(q[a] + l->step[a]);
        }
        if (memcmp(p, q, 12)) { bad("after %u points at (%g, %g, %g), not (%g, %g, %g)", (unsigned)n, p[0], p[1], p[2], q[0], q[1], q[2]); return; }
        int near = n < l->n - 2;
        for (int a = 0; a < 3 && near; a++) near = fabsf(p[a] - l->mid[a]) < far[a];
        if (n < l->n - 2 && !near) bad("it stopped after %u of %u for no reason", (unsigned)n, (unsigned)l->n);
        g_cell[near ? C_STOPPED : C_WHOLE]++;
        g_points += l->n; g_over += n;
    }
    /* the call: at the push for the first point */
    static u8 was[512];
    static const u8 k_back[2][4] = {{0xC6, 0x2F, 0x03, 0x8C}, {0xC8, 0x2F, 0x03, 0x8C}};
    const u32 f = SP - 4 * below(64), s = f - LL_FRAME, odd = one_in(4) ? 1 + below(9) : 0, lo = s - 64;
    Sh4 c, c0;
    memset(&c, 0, sizeof c);
    for (u32 i = 0; i < 16; i++) { c.r[i] = rnd(); c.fr[i] = rnd(); }
    frame(&c, l, f);
    for (u32 o = 0; o < LL_FRAME; o += 4) w32(s + o, rnd());
    memcpy(ram(s + 28), k_back[odd == 1], 4); w32(s + 32, odd == 2 ? f + 44 : f + 40);
    c.r[15] = odd == 3 ? s + 1 + below(3) : odd == 4 ? 0x0C000000u | (s & 0xFFFFFFu) : s; c.r[14] = odd == 5 ? f + 24 : f + 28; c.r[4] = odd == 6 ? 0 : UNIT;
    c.r[10] = l->n;
    c.fpscr = odd == 7 ? one_in(2) ? FPSCR_PR : FPSCR_SZ : 0;
    w32(MX_NORMED, odd == 8); w32(MX_DEPTH, below(31)); w32(MX_MAX, odd == 9 ? 0 : 31);
    const int watched = !odd && one_in(12);
    if (watched) g_code_line[((s + below(LL_BYTES)) & (RAM_SIZE - 1)) >> 5] = 1;
    c0 = c;
    memcpy(was, ram(lo), sizeof was);
    longline(&c);
    if (watched) memset(g_code_line + ((lo & (RAM_SIZE - 1)) >> 5), 0, 32);
    const int moved = memcmp(&c, &c0, sizeof c) || memcmp(was, ram(lo), sizeof was);
    if (odd || watched || !longline_far(l->size, l->r, l->h, far)) { if (moved) bad("an odd call is not left alone"); g_cell[C_DECLINED]++; return; }
    memcpy(q, l->p, 12);
    const u32 n = longline_ahead(q, l->step, l->mid, far, l->n - 2);
    if (!n) { if (moved) bad("nothing passed over, but something changed"); return; }
    Sh4 e = c0;
    f32 d[3];
    for (int i = 0; i < 3; i++) d[i] = FCANON(q[i] - l->mid[i]);
    e.r[10] -= n; e.fr[2] = f2u(d[2]);
    memcpy(was + 64 + 16, d, 12); memcpy(was + 64 + LL_FRAME + 88, q, 12);
    if (memcmp(&c, &e, sizeof c)) bad("the registers");
    if (memcmp(was, ram(lo), sizeof was)) bad("the frames");
}

#ifdef LONGLINE_REAL
static u8 *g_dump, *g_end;
/* the search from its loop on, in the interpreter, to its end; AHEAD: with the function at every push */
static u64 search(Sh4 *c, const Line *l, int ahead) {
    static const u32 A = 0x8C00A000u;       /* the player's record, task and position block */
    const u32 f = SP;
    const u64 keep = g_x;
    u64 count = 0;
    memcpy(g_ram_arr, g_dump, RAM_SIZE);
    memset(c, 0, sizeof *c);
    c->sr = 0x40000000u; c->fpscr = 0x00040001u; c->vbr = 0x8C000000u; c->gbr = 0x8C000000u;
    for (u32 i = 0; i < 16; i++) { c->r[i] = rnd(); c->fr[i] = rnd(); c->xf[i] = rnd() & 0x3FFFFFFFu; }
    frame(c, l, f);
    for (u32 o = 100; o < 160; o += 4) w32(f + o, rnd());   /* what the search saved */
    w32(f + 100, 0x8C00B000u);                              /* its return address */
    for (u32 o = 0; o < 0x100; o += 4) w32(A + o, 0);
    w32(A + 16, A + 0x40); w32(A + 0x60, A + 0x80); ram(A + 0x88)[0] = (u8)(l->n & 1);     /* the player's number */
    for (int i = 0; i < 3; i++) w32(A + 0xA0 + 4 * (u32)i, f2u(l->p[i] + l->step[i] * (f32)l->n));      /* where he is now */
    c->r[9] = A; c->r[13] = A + 0x80; c->r[8] = A + 0x80; c->r[11] = 0x8C07CE32u; c->r[10] = l->n + 1;
    c->pc = 0x8C032F68u;
    /* the loop adds the step before its first point */
    f32 p[3];
    for (int i = 0; i < 3; i++) p[i] = l->p[i];
    memcpy(ram(f + 88), p, 12);
    while (c->pc != 0x8C00B000u && !c->stop && count < 400000000u) {
        if (ahead && c->pc == 0x8C639BB0u && c->pr == LONGLINE_PUSH_RET) {
            const u32 was = c->r[10];
            longline(c);
            g_over += was - c->r[10];
        }
        c->slice_left = 100;
        sh4_step1_body(c);
        count++;
    }
    g_x = keep;
    if (c->pc != 0x8C00B000u) bad("the search does not end (pc %08X)", (unsigned)c->pc);
    return count;
}
static void one_real(const Line *l) {
    static Sh4 a, b;
    memcpy(g_end, g_dump, 0);
    const u64 na = search(&a, l, 0);
    memcpy(g_end, g_ram_arr, RAM_SIZE);
    const u64 nb = search(&b, l, 1);
    const int in = memcmp(ram(0x8C00A000u + 0xA0), g_dump, 0) || a.r[0] != 0xFFFFFFFFu;
    (void)in; (void)nb;
    g_points += l->n;
    if (memcmp(g_end, g_ram_arr, RAM_SIZE)) {
        u32 o = 0;
        while (g_end[o] == g_ram_arr[o]) o++;
        bad("RAM differs at %08X", (unsigned)(0x8C000000u + o));
        return;
    }
    if (memcmp(a.r, b.r, sizeof a.r) || memcmp(a.fr, b.fr, sizeof a.fr) || memcmp(a.xf, b.xf, sizeof a.xf) || a.pc != b.pc || a.pr != b.pr ||
        a.sr != b.sr || a.fpscr != b.fpscr || a.fpul != b.fpul || a.mach != b.mach || a.macl != b.macl || a.gbr != b.gbr) {
        u32 r = 0, fr = 0;
        for (int i = 0; i < 16; i++) r |= (u32)(a.r[i] != b.r[i]) << i, fr |= (u32)(a.fr[i] != b.fr[i]) << i;
        bad("the registers at the end differ (r %04X, fr %04X, xf %d, sr %d)", (unsigned)r, (unsigned)fr, memcmp(a.xf, b.xf, sizeof a.xf) != 0, a.sr != b.sr);
        return;
    }
    /* the last pass is due at his own place: a hit before it ends the search earlier */
    if (na < 199u * l->n) g_cell[C_HIT]++; else g_cell[C_MISS]++;
}
#endif

int main(int argc, char **argv) {
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 2000, seed = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) : 20261223u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_x = 0x9E3779B97F4A7C15ull ^ ((u64)seed << 20 | seed);
#ifdef LONGLINE_REAL
    if (!mem_init()) { printf("longline: FAIL (mem_init)\n"); return 1; }
    sh4_init_tables();
    g_dump = (u8 *)malloc(RAM_SIZE); g_end = (u8 *)malloc(RAM_SIZE);
    FILE *file = argc > 4 ? fopen(argv[4], "rb") : NULL;
    if (!g_dump || !g_end || !file || fread(g_dump, 1, RAM_SIZE, file) != RAM_SIZE) { printf("longline: FAIL (no 16 MB main-RAM dump)\n"); return 1; }
    fclose(file);
    memcpy(g_ram_arr, g_dump, RAM_SIZE);
#endif
    static const f32 k_unit[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    memcpy(ram(UNIT), k_unit, 64);
    g_routines = RTN_LINE;
    for (g_case = 0; g_case < cases; g_case++) {
        Line l;
        const int rz = one_in(3);
        forge(&l, 3000);
        if (rz) { fesetround(FE_TOWARDZERO); g_cell[C_RZ]++; }
        /* what it is */
        f32 p[3];
        int in = 0, still = l.step[0] == 0 && l.step[1] == 0 && l.step[2] == 0, stuck = 0;
        const int inside = hit(&l, l.p);
        memcpy(p, l.p, 12);
        for (u32 i = 0; i < l.n && !in; i++) {
            in = hit(&l, p);
            f32 q[3];
            for (int a = 0; a < 3; a++) q[a] = FCANON(p[a] + l.step[a]);
            stuck |= !memcmp(p, q, 12) && !still;
            memcpy(p, q, 12);
        }
        g_cell[C_INSIDE] += inside; g_cell[C_NONUM] += l.odd; g_cell[C_STILL] += still; g_cell[C_STUCK] += stuck && !l.odd;
        g_cell[C_BIG] += fabsf(l.mid[0]) > 5.0e5f && !l.odd;
        g_cell[C_FAR] += fabsf(l.p[0] - l.mid[0]) > 1.0e5f && !l.odd;
        g_cell[C_SLOW] += !still && !l.odd && fabsf(l.step[0]) > 0 && fabsf(l.step[0]) < 4.0f * last(l.p[0]);
#ifndef LONGLINE_REAL
        g_cell[in ? C_HIT : C_MISS]++;
        one_model(&l);
        if (one_in(50)) {                       /* a line too short to be ours */
            Line t = l;
            Sh4 c;
            memset(&c, 0, sizeof c);
            frame(&c, &t, SP);
            c.r[15] = SP - LL_FRAME; c.r[14] = SP + 28; c.r[4] = UNIT; c.r[10] = one_in(3) ? 0u - 1u - below(9) : below(16);
            w32(SP - 8, LL_BACK); w32(SP - 4, SP + 40); w32(MX_NORMED, 0); w32(MX_DEPTH, 1); w32(MX_MAX, 31);
            const Sh4 c0 = c;
            longline(&c);
            if (memcmp(&c, &c0, sizeof c)) bad("a short line is not left alone");
            g_cell[C_SHORT]++;
        }
#else
        one_real(&l);
#endif
        if (rz) fesetround(FE_TONEAREST);
    }
#ifdef LONGLINE_REAL
    if (!g_plant) {                             /* the line of Red Mountain 1 with Tails, whole */
        const Line l = {{10.0f, 10.0f}, {0, 0, 0}, 3.5f, 5.0f, {18.0f, 1000036.0f, 636.0f}, {-0.000045f, -2.4999995f, -0.00159f}, 0, 400015, 0};
        const u64 was = g_over;
        one_real(&l);
        printf("a line of %u points: %llu passed over\n", (unsigned)l.n, (unsigned long long)(g_over - was));
    }
    for (u32 i = 0; i < NCELL; i++) if (i >= C_DECLINED) g_cell[i]++;       /* (the model's cells) */
#endif
    if (g_plant) {
        printf("longline: %s planted fault %d: %u mismatches in %u lines\n", g_bad ? "OK" : "FAIL", g_plant, (unsigned)g_bad, (unsigned)cases);
        return !g_bad;
    }
    int empty = 0;
    printf("cells:");
    for (u32 i = 0; i < NCELL; i++) { printf(" %s %llu;", k_cell[i], g_cell[i]); empty += !g_cell[i]; }
    printf(" points %llu, passed over %llu\n", g_points, g_over);
    if (empty) printf("%d kinds of case never met\n", empty);
    printf("longline: %s %u forged lines (seed %u), %u mismatches%s\n", g_bad || empty ? "FAIL" : "OK", (unsigned)cases, (unsigned)seed, (unsigned)g_bad,
#ifdef LONGLINE_REAL
           ", the game's own search to its end with and without it"
#else
           ""
#endif
           );
    return g_bad || empty ? 1 : 0;
}
