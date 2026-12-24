/* tools/research/libm_check.c: the libm natives of game_native2.c (atanf 0x8C10EEC4 with split, poly and
 * scalbn inline; scalbn 0x8C10E6F8 on its own; asinf 0x8C10E4EC with the atan core and scalbn
 * inline; atan2 0x8C10E5E0 and its errno wrapper 0x8C10D038 with the atan core inline) against the
 * interpreter running the real code bytes
 * of a main-RAM dump (any dump of the game: the libm code is the same in all of them).
 *
 * Each call starts from a random state (every register, fr/xf, fpul, T, random idle detector,
 * the stack where the game has it or at the end of one of the RAM mirrors, now and then misaligned), runs the
 * native's core, three times in four with the arcs in one pass (onepass_arc.h) allowed, then the
 * interpreter from the same state for as many instructions, and compares the whole CPU, the RAM
 * around the stack (all 16 MB every 512th call), the store counter's advance and the idle
 * detector. A declined call must have run exactly one interpreted instruction. Inputs: a
 * mix (random bit patterns, k/8 +-3 ulp, uniform in +-1.5, 10^(-9..11)) plus fixed edge cases (+-0,
 * denormals, +-1 +-ulp, 2^32, n = 8, FLT_MAX, Inf, NaNs); then, for one input per path, slices of
 * N-1, N and N+1 and the idle-detector guard state. asinf: the same mix biased to |x| < 1 (uniform in
 * +-1, k/8 and 0.5 +-3 ulp, near +-1, tiny and denormal) plus the edge cases. atan2 and the wrapper:
 * (y, x) pairs (independent mixes, y = x * a ratio near k/8 and 1, uniform, log-uniform, every pair of
 * the edge cases, +-0/NaN/Inf/denormal against everything), the errno word compared too (set to a
 * random value before each call), frames that touch errno, the wrapper's code or the libm code and
 * constants (must decline), slices N-1/N/N+1 and the idle guard per path, and the pi / pi/2 / pi/4
 * constants replaced by Inf, NaN and random words (the natives read them live; this also reaches the
 * wrapper's Inf branch, which the real constants never do).
 *
 * Build (host clang, from the repository root; no generated code needed):
 *   S="$(find source/core -name '[a-z]*.c' | grep -v game_native2.c) $(ls source/platform/host/[a-z]*.c | grep -v /main.c)"
 *   clang -O2 -std=c11 -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DRECOMP_EMPTY -DGAME2_SELFTEST \
 *       tools/research/libm_check.c $S -o build/libm/libm_check.exe
 * Run: libm_check <main-ram dump (16 MB)> [calls, default 40000] [seed]
 * Exit code: the number of mismatches (capped at 255). */
/* the calls answered in one pass, counted at a mark of onepass_arc.h: asin's, and atan2's with or without its wrapper */
static unsigned g_arc[2];
static void arc_seen(const char *way) { if (way[0] == 'a') g_arc[way[1] == 't']++; }
#define AR_PLANT(k) 0
#define AR_SEEN(way) arc_seen(way)
#include "../../source/core/natives/game_native2.c"
#include <stdio.h>
#include <math.h>

#include <stdarg.h>

#define SENT 0x8C000002u

void dc_log(const char *fmt, ...) { /* main.c's, which this harness replaces */
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}
void host_wav_put(const s16 *buf, u32 n) { (void)buf; (void)n; } /* the same */

static u64 g_rng = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return (u32)(g_rng >> 16);
}
static double rnd01(void) { return (rnd() >> 8) / 16777216.0; }

/* the idle detector of a CPU (Sh4.idle_*, sh4.h) */
typedef struct { u32 target, stores, passes; int valid; u32 snap[IDLE_WORDS]; u64 exits; } Idle;
static void idle_get(const Sh4 *c, Idle *s) {
    s->target = c->idle_target; s->stores = c->idle_stores; s->passes = c->idle_passes; s->valid = c->idle_valid;
    memcpy(s->snap, c->idle_snap, sizeof s->snap); s->exits = c->idle_exits;
}
static void idle_set(Sh4 *c, const Idle *s) {
    c->idle_target = s->target; c->idle_stores = s->stores; c->idle_passes = s->passes; c->idle_valid = s->valid;
    memcpy(c->idle_snap, s->snap, sizeof s->snap); c->idle_exits = s->exits;
}

static u8 *g_ram0, *g_ramn;
static unsigned g_bad, g_shown;
static u32 g_xoff = ~0u;  /* a RAM word compared besides the stack window (atan2: errno) */
static u32 g_xlast;       /* ... and its value after the native's run */
#define WIN_LO 512u   /* RAM compared below the stack pointer ... */
#define WIN_HI 64u    /* ... and above it */

static int cmp_cpu(const Sh4 *a, const Sh4 *b, const char *tag) {
    int bad = 0;
#define C1(f) do { if (a->f != b->f) { if (g_shown < 30) printf("  %s %s: native %08X interp %08X\n", tag, #f, (unsigned)a->f, (unsigned)b->f); bad = 1; } } while (0)
    for (int i = 0; i < 16; i++) C1(r[i]);
    for (int i = 0; i < 8; i++) C1(r_bank[i]);
    C1(sr); C1(gbr); C1(vbr); C1(ssr); C1(spc); C1(sgr); C1(dbr); C1(mach); C1(macl); C1(pr); C1(pc);
    C1(fpscr); C1(fpul); C1(slice_left); C1(stop); C1(sleeping);
    for (int i = 0; i < 16; i++) C1(fr[i]);
    for (int i = 0; i < 16; i++) C1(xf[i]);
#undef C1
    return bad;
}

/* One call of the core `core` at `entry` from state *c0 (RAM already set up); returns the native's
 * instruction count (1 = declined) or -1 on a mismatch. */
typedef void (*Core)(Sh4 *c);
static int check_one(Core core, u32 entry, const Sh4 *c0, const Idle *id0, int full_ram, const char *what, u32 xin) {
    const u32 S = c0->r[15], lo = (S - WIN_LO) & (RAM_SIZE - 1u);
    const u32 n = WIN_LO + WIN_HI;
    Sh4 c = *c0, cn;
    idle_set(&c, id0);
    const u32 ms0 = c.mem_stores;
    if (full_ram) memcpy(g_ram0, g_ram_arr, RAM_SIZE);
    else memcpy(g_ram0, g_ram_arr + lo, n);
    u32 xw0 = 0, xwn = 0, xwi = 0;
    if (g_xoff != ~0u) memcpy(&xw0, g_ram_arr + g_xoff, 4);
    g_onepass = rnd() & 3 ? ONEPASS_BUILT : 0;
    core(&c);
    cn = c;
    if (g_xoff != ~0u) memcpy(&xwn, g_ram_arr + g_xoff, 4);
    const s32 ran = c0->slice_left - c.slice_left;
    const u32 msn = cn.mem_stores - ms0;
    Idle idn;
    idle_get(&cn, &idn);
    if (full_ram) memcpy(g_ramn, g_ram_arr, RAM_SIZE), memcpy(g_ram_arr, g_ram0, RAM_SIZE);
    else memcpy(g_ramn, g_ram_arr + lo, n), memcpy(g_ram_arr + lo, g_ram0, n);
    if (g_xoff != ~0u) memcpy(g_ram_arr + g_xoff, &xw0, 4);
    /* the reference */
    c = *c0;
    idle_set(&c, id0);
    c.mem_stores = ms0;
    while (c0->slice_left - c.slice_left < ran && !c.stop) sh4_step1_body(&c);
    int bad = cmp_cpu(&cn, &c, what);
    if (g_xoff != ~0u) {
        memcpy(&xwi, g_ram_arr + g_xoff, 4);
        g_xlast = xwn;
        if (xwn != xwi) { bad = 1; if (g_shown < 30) printf("  %s errno word: native %08X interp %08X\n", what, (unsigned)xwn, (unsigned)xwi); }
    }
    const u32 msi = c.mem_stores - ms0;
    if (msn != msi) { bad = 1; if (g_shown < 30) printf("  %s stores: native %u interp %u\n", what, msn, msi); }
    Idle idi;
    idle_get(&c, &idi);
    if (idn.target != idi.target || idn.stores != idi.stores || idn.passes != idi.passes || idn.valid != idi.valid ||
        idn.exits != idi.exits || (idn.valid && memcmp(idn.snap, idi.snap, sizeof idn.snap))) {
        bad = 1;
        if (g_shown < 30)
            printf("  %s idle: native %08X %08X %u %d, interp %08X %08X %u %d\n", what, idn.target, idn.stores, idn.passes,
                   idn.valid, idi.target, idi.stores, idi.passes, idi.valid);
    }
    const u8 *ri = full_ram ? g_ram_arr : g_ram_arr + lo;
    if (memcmp(g_ramn, ri, full_ram ? RAM_SIZE : n)) {
        bad = 1;
        for (u32 i = 0, k = 0; i < (full_ram ? RAM_SIZE : n) && k < 4 && g_shown < 30; i++)
            if (g_ramn[i] != ri[i]) {
                printf("  %s RAM %06X: native %02X interp %02X\n", what, (unsigned)((full_ram ? 0 : lo) + i), g_ramn[i], ri[i]);
                k++;
            }
    }
    /* a run that was not declined must be the whole call */
    if (ran != 1 && c.pc != c0->pr) { bad = 1; if (g_shown < 30) printf("  %s: ran %d, pc %08X\n", what, (int)ran, c.pc); }
    /* undo the reference's RAM writes for the next call */
    if (full_ram) memcpy(g_ram_arr, g_ram0, RAM_SIZE);
    else memcpy(g_ram_arr + lo, g_ram0, n);
    if (g_xoff != ~0u) memcpy(g_ram_arr + g_xoff, &xw0, 4);
    if (bad) {
        g_bad++;
        if (g_shown++ < 30) printf("MISMATCH %s at %08X x %08X r4 %08X sp %08X slice %d ran %d\n", what, entry, xin, c0->r[4], S,
                                   (int)c0->slice_left, (int)ran);
        return -1;
    }
    return ran;
}

static u32 f2b(float f) { u32 u; memcpy(&u, &f, 4); return u; }

/* the input mix (the header's "Inputs") */
static u32 rand_x(void) {
    const double k = rnd01();
    if (k < 0.3) return rnd();
    if (k < 0.5) {
        static const float base[] = {0, .125f, .25f, .375f, .5f, .625f, .75f, .875f, 1, 1, .5f, .25f};
        return f2b(base[rnd() % 12]) + (u32)((int)(rnd() % 7) - 3);
    }
    if (k < 0.8) return f2b((float)(rnd01() * 3.0 - 1.5));
    return f2b((float)(pow(10.0, rnd01() * 20.0 - 9.0) * ((rnd() & 1) ? 1 : -1)));
}

static const u32 edge[] = {
    0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu, 0x00800000u, 0x80800000u,
    0x3F800000u, 0xBF800000u, 0x3F7FFFFFu, 0xBF7FFFFFu, 0x3F800001u, 0xBF800001u, 0x3E000000u, 0x3F000000u,
    0x3E800000u, 0x3F400000u, 0x3F600000u, 0x3F5FFFFFu, 0x3F600001u, 0x4F800000u, 0xCF800000u, 0x4F7FFFFFu,
    0xCF7FFFFFu, 0x4E6E6B28u /* 1e9 */, 0x4CBEBC20u /* 1e8: t0 rounds to 1, n = 8 */, 0x4F6E6B28u /* 4e9 */,
    0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0xFF800001u,
    0x7FFFFFFFu, 0xFFFFFFFFu, 0x40000000u, 0xC0000000u, 0x3FFFFFFFu, 0x2F800000u, 0x1F800000u, 0x0F800000u};

/* atan2's (y, x) pairs */
static void rand_pair(u32 *y, u32 *x) {
    const double k = rnd01();
    const unsigned ne = sizeof edge / sizeof edge[0];
    if (k < 0.12) { *y = rand_x(); *x = rand_x(); return; }
    if (k < 0.45) { /* y = x * a ratio near the split boundaries (k/8, 1), +-3 ulp, either sign */
        static const float base[] = {0, .125f, .25f, .375f, .5f, .625f, .75f, .875f, 1, 1, .5f, .25f, 2, 8, 1e-3f, 4294967296.f, 3e9f};
        const u32 xx = (rnd() & 3) ? f2b((float)((rnd01() * 2.0 - 1.0) * pow(10.0, rnd01() * 6.0 - 3.0))) : rand_x();
        float xf;
        memcpy(&xf, &xx, 4);
        u32 yy = f2b(xf * base[rnd() % 17]) + (u32)((int)(rnd() % 7) - 3);
        if (rnd() & 1) yy ^= 0x80000000u;
        *y = yy; *x = xx;
        return;
    }
    if (k < 0.60) { *y = f2b((float)(rnd01() * 3.0 - 1.5)); *x = f2b((float)(rnd01() * 3.0 - 1.5)); return; }
    if (k < 0.75) {
        *y = f2b((float)(pow(10.0, rnd01() * 20.0 - 9.0) * ((rnd() & 1) ? 1 : -1)));
        *x = f2b((float)(pow(10.0, rnd01() * 20.0 - 9.0) * ((rnd() & 1) ? 1 : -1)));
        return;
    }
    if (k < 0.88) { /* an edge case against a random operand */
        if (rnd() & 1) { *y = edge[rnd() % ne]; *x = rand_x(); } else { *y = rand_x(); *x = edge[rnd() % ne]; }
        return;
    }
    /* tiny and denormal operands */
    *y = f2b((float)(pow(10.0, -rnd01() * 45.0) * ((rnd() & 1) ? 1 : -1)));
    *x = (rnd() & 1) ? f2b((float)(pow(10.0, -rnd01() * 45.0) * ((rnd() & 1) ? 1 : -1))) : rand_x();
}

static void rand_state(Sh4 *c, u32 entry) {
    memset(c, 0, sizeof *c);
    for (int i = 0; i < 16; i++) c->r[i] = rnd();
    for (int i = 0; i < 8; i++) c->r_bank[i] = rnd();
    for (int i = 0; i < 16; i++) c->fr[i] = rnd(), c->xf[i] = rnd();
    static const u32 mirror[3] = {0x8C000000u, 0x0C000000u, 0xAC000000u};
    c->r[15] = rnd() & 1 ? 0x8C00FE00u - (rnd() % 512) * 4u : mirror[rnd() % 3] | (0x00FFF000u - (rnd() % 1024) * 4u);
    if ((rnd() & 63) == 0) c->r[15] += 1 + rnd() % 3;    /* misaligned: declined */
    c->sr = 0x40000000u | (rnd() & 1);
    c->fpscr = 0x00040001u;
    c->fpul = rnd();
    c->mach = rnd(); c->macl = rnd(); c->gbr = rnd();
    c->pr = SENT;
    c->pc = entry;
    c->slice_left = 100000;
}

static void rand_idle(Idle *id, u32 stores) { /* stores: the CPU's store counter */
    memset(id, 0, sizeof *id);
    id->target = (rnd() & 1) ? LM_PLOOP : rnd();
    id->stores = (rnd() & 1) ? stores + (rnd() % 64) : rnd();
    id->passes = rnd() & 7;
    id->valid = (int)(rnd() & 1);
    for (int i = 0; i < IDLE_WORDS; i++) id->snap[i] = rnd();
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: libm_check <main-ram dump> [calls] [seed]\n"); return 255; }
    FILE *f = fopen(argv[1], "rb");
    if (!f || fread(g_ram_arr, 1, RAM_SIZE, f) != RAM_SIZE) { printf("cannot read %s\n", argv[1]); return 255; }
    fclose(f);
    const unsigned calls = argc > 2 ? (unsigned)atoi(argv[2]) : 40000u;
    if (argc > 3) g_rng ^= (u64)strtoull(argv[3], NULL, 0) * 0x2545F4914F6CDD1Dull;
    sh4_init_tables();
    g_ram0 = malloc(RAM_SIZE); g_ramn = malloc(RAM_SIZE);
    if (!g_ram0 || !g_ramn) return 255;
    for (unsigned k = R_ATAN; k <= R_WRAP; k++) { /* the native's code ranges (FNV-1a, as recomp.c) */
        u32 h = 2166136261u;
        for (u32 i = 0; i < k_g2_ranges[k].bytes; i++) h = (h ^ g_ram_arr[(k_g2_ranges[k].lo & (RAM_SIZE - 1u)) + i]) * 16777619u;
        if (h != k_g2_ranges[k].hash) { printf("the dump's libm code does not match range %u\n", k); return 255; }
    }
    const unsigned ne = sizeof edge / sizeof edge[0];
    unsigned ok = 0, declined = 0, nmin = 1000, nmax = 0, hist[6] = {0};
    /* 1: atanf, random and edge inputs */
    for (unsigned it = 0; it < calls + ne; it++) {
        Sh4 c0;
        Idle id0;
        rand_state(&c0, 0x8C10EEC4u);
        rand_idle(&id0, c0.mem_stores);
        const u32 x = it < ne ? edge[it] : rand_x();
        c0.fr[4] = x;
        const int ran = check_one(g2_atan_core, 0x8C10EEC4u, &c0, &id0, (it & 511) == 0, "atanf", x);
        if (ran == 1) declined++;
        else if (ran > 1) {
            ok++;
            if ((unsigned)ran < nmin) nmin = (unsigned)ran;
            if ((unsigned)ran > nmax) nmax = (unsigned)ran;
            const u32 e = (x >> 23) & 0xFF;
            hist[e == 0xFF ? ((x & 0x7FFFFF) ? 0 : 1) : (x & 0x7FFFFFFFu) == 0 ? 2 : (x & 0x7FFFFFFFu) == 0x3F800000u ? 3 : ran < 100 ? 4 : 5]++;
        }
    }
    printf("atanf: %u calls, %u native (min %u max %u insns; NaN %u, Inf %u, zero %u, one %u, large %u, main %u), %u declined, bad %u\n",
           calls + ne, ok, nmin, nmax, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], declined, g_bad);
    /* 2: slice boundaries and the idle guard, one input per path */
    static const u32 path[] = {0x7FC00000u, 0xFFC00001u, 0x7F800000u, 0xCF800000u, 0x00000000u, 0x80000000u, 0x3F800000u,
                               0xBF800000u, 0x3D000000u, 0x3E800000u, 0xBEF00000u, 0x3F300000u, 0x3F600000u, 0x40A00000u,
                               0xC1200000u, 0x3F000000u, 0x3EB00000u, 0x3E19999Au, 0x3F4CCCCDu, 0xBE19999Au};
    unsigned sb = 0;
    for (unsigned i = 0; i < sizeof path / sizeof path[0]; i++) {
        Sh4 c0;
        Idle id0;
        rand_state(&c0, 0x8C10EEC4u);
        c0.r[15] = 0x8CFFE000u;
        c0.fr[4] = path[i];
        memset(&id0, 0, sizeof id0);
        const int N = check_one(g2_atan_core, 0x8C10EEC4u, &c0, &id0, 0, "atanf-path", path[i]);
        if (N <= 1) { printf("  path input %08X not native (%d)\n", path[i], N); g_bad++; continue; }
        for (int d = -1; d <= 1; d++) {
            c0.slice_left = N + d;
            const int r = check_one(g2_atan_core, 0x8C10EEC4u, &c0, &id0, 0, "atanf-slice", path[i]);
            if ((d < 0) != (r == 1)) { printf("  slice %d for %08X (N %d): ran %d\n", N + d, path[i], N, r); g_bad++; }
            sb++;
        }
        c0.slice_left = 100000;
        if (N > 100) { /* main paths: the idle state the first back edge would not reset must decline */
            const Sh4 t = c0;
            Sh4 tc = t;
            Idle z;
            memset(&z, 0, sizeof z);
            idle_set(&tc, &z);
            const u32 ms0 = tc.mem_stores;
            g2_atan_core(&tc);  /* to learn the store count */
            const u32 nst = tc.mem_stores - ms0;
            Idle g = z;
            g.target = LM_PLOOP;
            g.stores = ms0 + nst;
            const int r = check_one(g2_atan_core, 0x8C10EEC4u, &t, &g, 0, "atanf-idle", path[i]);
            if (r != 1) { printf("  idle guard for %08X: ran %d\n", path[i], r); g_bad++; }
            sb++;
        }
    }
    printf("atanf: %u slice-boundary and idle-guard checks, bad %u\n", sb, g_bad);
    /* 3: scalbn on its own: callers' k (-2, -1, 1) and random k */
    unsigned sok = 0, sdec = 0;
    const unsigned bad0 = g_bad;
    for (unsigned it = 0; it < calls; it++) {
        Sh4 c0;
        Idle id0;
        rand_state(&c0, 0x8C10E6F8u);
        rand_idle(&id0, c0.mem_stores);
        const u32 x = it < ne ? edge[it] : rand_x();
        c0.fr[4] = x;
        const u32 m = rnd() % 8;
        c0.r[4] = m < 2 ? 0xFFFFFFFEu : m < 4 ? 0xFFFFFFFFu : m < 6 ? 1u : m < 7 ? (u32)((int)(rnd() % 601) - 300) : rnd();
        if ((it & 255) == 0) c0.slice_left = 40 + (s32)(rnd() % 3);
        const int ran = check_one(g2_scalbn_core, 0x8C10E6F8u, &c0, &id0, (it & 511) == 0, "scalbn", x);
        if (ran == 1) sdec++;
        else if (ran > 1) sok++;
    }
    printf("scalbn: %u calls, %u native, %u declined, bad %u\n", calls, sok, sdec, g_bad - bad0);
    /* 4: asinf, random and edge inputs, then slice boundaries and the idle guard per path */
    {
        unsigned aok = 0, adec = 0, amin = 1000, amax = 0, ah[6] = {0};
        const unsigned abad0 = g_bad;
        for (unsigned it = 0; it < calls + ne + 16; it++) {
            Sh4 c0;
            Idle id0;
            rand_state(&c0, 0x8C10E4ECu);
            rand_idle(&id0, c0.mem_stores);
            u32 x;
            if (it < ne) x = edge[it];
            else if (it < ne + 16) { /* 0.5, 1, 0.25 and 0.75 +-1 ulp, either sign */
                static const u32 nb[4] = {0x3F000000u, 0x3F800000u, 0x3E800000u, 0x3F400000u};
                x = (nb[(it - ne) & 3] + (u32)((int)((it - ne) >> 2) - 1)) | (((it - ne) & 1) ? 0x80000000u : 0);
            } else {
                const double k = rnd01();
                if (k < 0.3) x = rand_x();
                else if (k < 0.6) x = f2b((float)(rnd01() * 2.0 - 1.0));
                else if (k < 0.7) x = (((rnd() & 1) ? 0x3F000000u : 0x3F800000u) + (u32)((int)(rnd() % 7) - 3)) | ((rnd() & 1) << 31);
                else if (k < 0.85) x = f2b((float)(pow(10.0, -rnd01() * 45.0) * ((rnd() & 1) ? 1 : -1))); /* tiny, denormal */
                else x = f2b((float)(rnd01() * 1.2 - 0.6));
            }
            c0.fr[4] = x;
            const int ran = check_one(g2_asin_core, 0x8C10E4ECu, &c0, &id0, (it & 511) == 0, "asinf", x);
            if (ran == 1) adec++;
            else if (ran > 1) {
                aok++;
                if ((unsigned)ran < amin) amin = (unsigned)ran;
                if ((unsigned)ran > amax) amax = (unsigned)ran;
                const u32 ax = x & 0x7FFFFFFFu;
                ah[ax > 0x7F800000u ? 0 : ax == 0 ? 1 : ax == 0x3F800000u ? 2 : ax > 0x3F800000u ? 3 : ran < 100 ? 4 : 5]++;
            }
        }
        printf("asinf: %u calls, %u native (min %u max %u insns; NaN %u, zero %u, one %u, >1 %u, other short %u, main %u), %u declined, bad %u\n",
               calls + ne + 16, aok, amin, amax, ah[0], ah[1], ah[2], ah[3], ah[4], ah[5], adec, g_bad - abad0);
        static const u32 apath[] = {0x7FC00000u, 0xFFC00001u, 0x00000000u, 0x80000000u, 0x7F800000u, 0xFF800000u, 0x40000000u,
                                    0xC0A00000u, 0x3F800000u, 0xBF800000u, 0x3C000000u, 0xBD4CCCCDu, 0x3E19999Au, 0x3EFFFFFFu,
                                    0x3F000000u, 0xBF000001u, 0x3F100000u, 0x3F333333u, 0xBF4CCCCDu, 0x3F700000u, 0x3F7FFFFFu,
                                    0xBF7FFFFFu, 0x3A800000u, 0xBE800000u};
        unsigned asb = 0;
        const unsigned abad1 = g_bad;
        for (unsigned i = 0; i < sizeof apath / sizeof apath[0]; i++) {
            Sh4 c0;
            Idle id0;
            rand_state(&c0, 0x8C10E4ECu);
            c0.r[15] = 0x8C00F800u;
            c0.fr[4] = apath[i];
            memset(&id0, 0, sizeof id0);
            const int N = check_one(g2_asin_core, 0x8C10E4ECu, &c0, &id0, 0, "asinf-path", apath[i]);
            if (N <= 1) { printf("  asinf path input %08X not native (%d)\n", apath[i], N); g_bad++; continue; }
            for (int d = -1; d <= 1; d++) {
                c0.slice_left = N + d;
                const int r = check_one(g2_asin_core, 0x8C10E4ECu, &c0, &id0, 0, "asinf-slice", apath[i]);
                if ((d < 0) != (r == 1)) { printf("  slice %d for %08X (N %d): ran %d\n", N + d, apath[i], N, r); g_bad++; }
                asb++;
            }
            c0.slice_left = 100000;
            if (N > 200) { /* main paths: the idle state the first back edge would not reset must decline */
                const Sh4 t = c0;
                Sh4 tc = t;
                Idle z;
                memset(&z, 0, sizeof z);
                idle_set(&tc, &z);
                const u32 ms0 = tc.mem_stores;
                g2_asin_core(&tc);  /* to learn the store count (the last 3 are scalbn's, after the loop) */
                const u32 nst = tc.mem_stores - ms0;
                Idle g = z;
                g.target = LM_PLOOP;
                g.stores = ms0 + nst - 3;
                const int r = check_one(g2_asin_core, 0x8C10E4ECu, &t, &g, 0, "asinf-idle", apath[i]);
                if (r != 1) { printf("  asinf idle guard for %08X: ran %d\n", apath[i], r); g_bad++; }
                asb++;
            }
        }
        printf("asinf: %u slice-boundary and idle-guard checks, bad %u\n", asb, g_bad - abad1);
    }
    /* 5: atan2 (0x8C10E5E0) and its wrapper (0x8C10D038): (y, x) pairs, the errno word compared too */
    {
        const u32 errw = lm_k(LM_WR_ERR) & (RAM_SIZE - 1u);
        static const struct { u32 entry; Core core; const char *name; } fn[2] = {
            {0x8C10E5E0u, g2_atan2_core, "atan2"}, {0x8C10D038u, g2_atan2w_core, "atan2w"}};
        for (int f = 0; f < 2; f++) {
            g_xoff = errw;
            unsigned nok = 0, ndec = 0, nmin = 100000, nmax = 0, nq[4] = {0}, nnan = 0, ninf = 0;
            const unsigned bad0 = g_bad;
            const unsigned total = calls + ne * ne;
            for (unsigned it = 0; it < total; it++) {
                Sh4 c0;
                Idle id0;
                rand_state(&c0, fn[f].entry);
                rand_idle(&id0, c0.mem_stores);
                u32 y, x;
                if (it < ne * ne) { y = edge[it / ne]; x = edge[it % ne]; } /* every pair of the edge cases */
                else rand_pair(&y, &x);
                c0.fr[4] = y;
                c0.fr[5] = x;
                if ((it & 255) == 7) c0.slice_left = 12 + (s32)(rnd() % 300);
                const u32 ew = rnd() | 0x10000000u;
                memcpy(g_ram_arr + errw, &ew, 4);
                const int ran = check_one(fn[f].core, fn[f].entry, &c0, &id0, (it & 511) == 0, fn[f].name, x ^ (y * 31u));
                if (ran == 1) ndec++;
                else if (ran > 1) {
                    nok++;
                    if ((unsigned)ran < nmin) nmin = (unsigned)ran;
                    if ((unsigned)ran > nmax) nmax = (unsigned)ran;
                    nq[(x >> 31) * 2 + (y >> 31)]++;
                    nnan += g_xlast == 0x44Du;
                    ninf += g_xlast == 0x44Cu;
                }
            }
            printf("%s: %u calls, %u native (min %u max %u insns; x>=0: y>=0 %u y<0 %u, x<0: y>=0 %u y<0 %u; errno 0x44D %u, 0x44C %u), %u declined, bad %u\n",
                   fn[f].name, total, nok, nmin, nmax, nq[0], nq[1], nq[2], nq[3], nnan, ninf, ndec, g_bad - bad0);
        }
        /* NaN, Inf and zero operands against each other and a random operand (the errno branch) */
        {
            unsigned nnat = 0, nnan = 0;
            const unsigned bad0 = g_bad;
            for (unsigned it = 0; it < 4000; it++) {
                Sh4 c0;
                Idle id0;
                rand_state(&c0, 0x8C10D038u);
                rand_idle(&id0, c0.mem_stores);
                static const u32 nn[] = {0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0xFF800001u, 0x7FFFFFFFu, 0x7F800000u,
                                         0xFF800000u, 0x00000000u, 0x80000000u};
                const u32 a = nn[rnd() % 9], b = (rnd() & 1) ? nn[rnd() % 9] : rand_x();
                const u32 y = (rnd() & 1) ? a : b, x = y == a ? b : a;
                c0.fr[4] = y;
                c0.fr[5] = x;
                const u32 ew = rnd() | 0x10000000u;
                memcpy(g_ram_arr + errw, &ew, 4);
                const int ran = check_one(g2_atan2w_core, 0x8C10D038u, &c0, &id0, 0, "atan2w-nan", y ^ x);
                if (ran > 1) { nnat++; nnan += g_xlast == 0x44Du; }
            }
            printf("atan2w: 4000 NaN/Inf/zero pairs, %u native (%u set errno), bad %u\n", nnat, nnan, g_bad - bad0);
        }
        /* frames that touch errno, the wrapper's code and pool, or the libm code and constants must decline */
        {
            unsigned nd = 0, nchk = 0;
            const unsigned bad0 = g_bad;
            const struct { u32 lo, hi; int wrap_only; } zone[3] = {{errw, errw + 4, 1}, {LM_WR_LO, LM_WR_HI, 1}, {LM_LO, LM_HI, 0}};
            for (int f = 0; f < 2; f++)
                for (int zi = 0; zi < 3; zi++)
                    for (int d = -100; d <= 100; d += 4)
                        for (int side = 0; side < 2; side++) {
                            const u32 fsz = f ? 92u : 84u;
                            const u32 fl = (side ? zone[zi].hi + (u32)d : zone[zi].lo - fsz + (u32)d) & ~3u; /* the frame's start */
                            Sh4 c0;
                            Idle id0;
                            rand_state(&c0, fn[f].entry);
                            memset(&id0, 0, sizeof id0);
                            c0.r[15] = 0x8C000000u | (fl + fsz);
                            c0.fr[4] = 0x40400000u;  /* y = 3, x = 4: the main path */
                            c0.fr[5] = 0x40800000u;
                            const u32 ew = rnd() | 0x10000000u;
                            memcpy(g_ram_arr + errw, &ew, 4);
                            g_xoff = errw;
                            const int ran = check_one(fn[f].core, fn[f].entry, &c0, &id0, 0, "atan2-overlap", fl);
                            nchk++;
                            const int hit = !(fl + fsz <= zone[zi].lo || fl >= zone[zi].hi) && (!zone[zi].wrap_only || f);
                            if (hit && ran != 1) {
                                printf("  %s: frame at %06X overlaps zone %d but ran %d\n", fn[f].name, (unsigned)fl, zi, ran);
                                g_bad++;
                            }
                            if (ran == 1) nd++;
                        }
            printf("atan2: %u overlap checks (%u declined), bad %u\n", nchk, nd, g_bad - bad0);
        }
        /* slice boundaries and the idle guard, one pair per path */
        {
            static const u32 pp[][2] = {
                {0x3F800000u, 0x3F800000u}, {0xBF800000u, 0x3F800000u}, {0x3F800000u, 0xBF800000u}, {0xBF800000u, 0xBF800000u},
                {0x3F000000u, 0x40000000u}, {0x40400000u, 0x40800000u}, {0xC0400000u, 0x40800000u}, {0x40400000u, 0xC0800000u},
                {0xC0400000u, 0xC0800000u}, {0x3A83126Fu, 0x3F800000u}, {0x4F800000u, 0x3F800000u}, {0x3F800000u, 0x4F800000u},
                {0x00000000u, 0x3F800000u}, {0x80000000u, 0xBF800000u}, {0x00000000u, 0xBF800000u}, {0x80000000u, 0x3F800000u},
                {0x3F800000u, 0x00000000u}, {0xBF800000u, 0x80000000u}, {0x00000000u, 0x00000000u}, {0x80000000u, 0x80000000u},
                {0x7FC00000u, 0x3F800000u}, {0x3F800000u, 0x7FC00000u}, {0x3F800000u, 0xFFC00001u}, {0x7F800000u, 0x7F800000u},
                {0x7F800000u, 0x3F800000u}, {0x3F800000u, 0xFF800000u}, {0x3E19999Au, 0x3F800000u}, {0x3F4CCCCDu, 0x3F800000u},
                {0x3EB00000u, 0xBF800000u}, {0x3F300000u, 0x3F800000u}, {0xC1200000u, 0x3F800000u}, {0x3F800000u, 0x3F000000u}};
            unsigned sb = 0;
            const unsigned bad0 = g_bad;
            for (int f = 0; f < 2; f++)
                for (unsigned i = 0; i < sizeof pp / sizeof pp[0]; i++) {
                    Sh4 c0;
                    Idle id0;
                    rand_state(&c0, fn[f].entry);
                    c0.r[15] = 0x8C00F800u;
                    c0.fr[4] = pp[i][0];
                    c0.fr[5] = pp[i][1];
                    memset(&id0, 0, sizeof id0);
                    g_xoff = errw;
                    const u32 key = pp[i][0] ^ (pp[i][1] * 31u);
                    const int N = check_one(fn[f].core, fn[f].entry, &c0, &id0, 0, "atan2-path", key);
                    if (N <= 1) {
                        printf("  %s path input %08X %08X not native (%d)\n", fn[f].name, (unsigned)pp[i][0], (unsigned)pp[i][1], N);
                        g_bad++;
                        continue;
                    }
                    for (int d = -1; d <= 1; d++) {
                        c0.slice_left = N + d;
                        const int r = check_one(fn[f].core, fn[f].entry, &c0, &id0, 0, "atan2-slice", key);
                        if ((d < 0) != (r == 1)) {
                            printf("  %s slice %d for %08X %08X (N %d): ran %d\n", fn[f].name, N + d, (unsigned)pp[i][0], (unsigned)pp[i][1], N, r);
                            g_bad++;
                        }
                        sb++;
                    }
                    c0.slice_left = 100000;
                    if (N > 150) { /* main paths: the idle state the first back edge would not reset must decline */
                        const Sh4 t = c0;
                        Sh4 tc = t;
                        Idle z;
                        memset(&z, 0, sizeof z);
                        idle_set(&tc, &z);
                        const u32 ms0 = tc.mem_stores;
                        u32 ew0;
                        memcpy(&ew0, g_ram_arr + errw, 4);
                        fn[f].core(&tc);  /* to learn the store count (the wrapper's result and errno come after the loop) */
                        memcpy(g_ram_arr + errw, &ew0, 4);
                        const u32 nst = tc.mem_stores - ms0;
                        const u32 post = f ? (((tc.fr[0] & 0x7F800000u) == 0x7F800000u) ? 2u : 1u) : 0u;
                        Idle g = z;
                        g.target = LM_PLOOP;
                        g.stores = ms0 + nst - post;
                        const int r = check_one(fn[f].core, fn[f].entry, &t, &g, 0, "atan2-idle", key);
                        if (r != 1) {
                            printf("  %s idle guard for %08X %08X: ran %d\n", fn[f].name, (unsigned)pp[i][0], (unsigned)pp[i][1], r);
                            g_bad++;
                        }
                        sb++;
                    }
                }
            printf("atan2: %u slice-boundary and idle-guard checks, bad %u\n", sb, g_bad - bad0);
        }
        /* the constants pi, -pi, pi/2, pi/4, NaN, 1 replaced (read live): Inf, NaN, zero, random words; this also
         * reaches the wrapper's Inf branch (errno 0x44C), which the real constants never do */
        {
            const u32 slots[6] = {0x8C16014Cu, 0x8C16017Cu, LM_PI2, LM_PI4, LM_NAN, LM_ONE};
            unsigned nchk = 0, nnat = 0, ninf = 0, nnan = 0;
            const unsigned bad0 = g_bad;
            u32 save[6];
            for (unsigned i = 0; i < 6; i++) save[i] = lm_k(slots[i]);
            g_xoff = errw;
            for (unsigned it = 0; it < calls / 2; it++) {
                static const u32 poison[] = {0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00001u, 0x7F800001u, 0x00000000u,
                                             0x80000000u, 0x00000001u, 0x7F7FFFFFu};
                for (unsigned i = 0; i < 5; i++) { /* (the constant 1 is only replaced rarely: it is every path's compare) */
                    u32 v = save[i];
                    const unsigned m = rnd() % 8;
                    if (m < 3) v = poison[rnd() % 9]; else if (m < 4) v = rnd();
                    memcpy(g_ram_arr + (slots[i] & (RAM_SIZE - 1u)), &v, 4);
                }
                for (int f = 0; f < 2; f++) {
                    Sh4 c0;
                    Idle id0;
                    rand_state(&c0, fn[f].entry);
                    rand_idle(&id0, c0.mem_stores);
                    u32 y, x;
                    rand_pair(&y, &x);
                    if (rnd() & 1) { /* the paths that read the replaced constants */
                        static const u32 sp[] = {0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u};
                        if (rnd() & 1) x = sp[rnd() % 7]; else y = sp[rnd() % 7];
                    }
                    c0.fr[4] = y;
                    c0.fr[5] = x;
                    const u32 ew = rnd() | 0x10000000u;
                    memcpy(g_ram_arr + errw, &ew, 4);
                    const int ran = check_one(fn[f].core, fn[f].entry, &c0, &id0, 0, "atan2-const", y ^ (x * 31u));
                    nchk++;
                    if (ran > 1) { nnat++; nnan += g_xlast == 0x44Du; ninf += g_xlast == 0x44Cu; }
                }
                for (unsigned i = 0; i < 6; i++) memcpy(g_ram_arr + (slots[i] & (RAM_SIZE - 1u)), &save[i], 4);
            }
            printf("atan2: %u calls with replaced constants, %u native (errno 0x44D %u, 0x44C %u), bad %u\n", nchk, nnat, nnan, ninf,
                   g_bad - bad0);
        }
        g_xoff = ~0u;
    }
    printf("libm_check: %s (%u mismatches; answered in one pass: asin %u, atan2 %u)\n", g_bad ? "FAIL" : "OK", g_bad, g_arc[0],
           g_arc[1]);
    return g_bad > 255 ? 255 : (int)g_bad;
}
