/* The forged test of the arcs in one pass (host only; source/core/natives/onepass_arc.h): asin 0x8C10E4EC and atan2 0x8C10E5E0
 * and 0x8C10D038 (its errno wrapper). Each case is a constructed state, run twice through the natives of game_native2.c, which
 * this file includes whole: with ONEPASS_ARCS off in g_onepass (the forms that work in copies, checked against the interpreter
 * on the game's own code by the native self-test and by tools/research/libm_check.c) and with it on. Compared: the whole CPU
 * struct (registers, T, fpul, the instruction and store counts, the idle detector) and RAM (the stack and errno, all 16 MB in
 * every 256th case). A call the one-pass form has no reason to leave to the other must be answered by it.
 *
 * The cases: every pair of the edge numbers (zeros, denormal numbers, 1 and its neighbours, 2^32, infinities, no numbers),
 * quotients around every step of the split (k / 8), ordinary and extreme sizes, both signs; the stack in its place, at the edge
 * of the megabyte the test allows, in other mirrors, misaligned; watched lines under every part of the frame and under errno;
 * slices from too short to just enough; the detector in the state the loop does not reset; single constants that are not the
 * library's; PR and SZ set; both rounding modes, with and without flush to zero. The constants here are the test's own (the
 * series of the arctangent), as both forms read them from RAM.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/onepass_arc_check.c
 *       -o build/tests/onepass_arc.exe
 *   build/tests/onepass_arc.exe CASES [SEED] [PLANT]
 *
 * PLANT k builds in a planted fault (AR_PLANT): 1 the slice not looked at, 2 watched lines under the frame not looked at, 3 the
 * constant 1/8 not looked at, 4 a quotient that rounds to 1 taken for less, 5 a wrong r7 after scalbn, 6 a wrong fr2 for
 * n = 5, 6, 7 one instruction too many there, 8 the detector's store count one off, 9 the detector's odd state not looked at,
 * 10 r2 left as it was in the lower left quadrant, 11 a watched line under errno not looked at, 12 errno not written, 13 r13
 * missing among the registers saved (the ways round the core's main one), 14 the same on the main one, 15 fr7 left as it was
 * after scalbn, 16 one store too few in asin's short ways, 17 the word asin's scalbn writes over r13's place missing, 18 fpul
 * left as it was in asin. The run must then find mismatches: that is its OK. Last line: "onepass_arc: OK ..." (exit 0) or
 * "onepass_arc: FAIL ..." (exit 1). With no plant every way named in onepass_arc.h (AR_SEEN) must have been taken. */
static int g_plant;
#define AR_PLANT(k) (g_plant == (k))
static void way_taken(const char *name);
#define AR_SEEN(name) way_taken(name)
#include "core/natives/game_native2.c"
#include "core/video/drawglue.c"
#include "game_native2_alone.h"
#include <fenv.h>
#include <math.h>
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#include <xmmintrin.h>
#define FLUSH_ZERO(on) _mm_setcsr((_mm_getcsr() & ~0x8040u) | ((on) ? 0x8040u : 0))
#else
#define FLUSH_ZERO(on) ((void)(on))
#endif

/* ---- never reached by these natives ---- */
u8 mem_read8_slow(u32 a) { return (u8)a; }
u16 mem_read16_slow(u32 a) { return (u16)a; }
u32 mem_read32_slow(u32 a) { return a; }
u32 mem_w8_other(u32 a, u8 v) { return 1; }
u32 mem_w16_other(u32 a, u16 v) { return 1; }
u32 mem_w32_other(u32 a, u32 v) { return 1; }
void mem_sq_flush(u32 a) {}
void nj_transform(Sh4 *c) {}
void nj_light(Sh4 *c) {}
void nj_tex_strips(Sh4 *c) {}
void nj_clip_walk(Sh4 *c) {}
void nj_clipper(Sh4 *c) {}
/* an instruction for the interpreter: the call was declined by both forms */
static void t_op(Sh4 *c, u16 op) {}

/* ---- random ---- */
static u64 g_x;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 7; g_x ^= g_x << 17; return (u32)(g_x >> 16); }
static u32 below(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return below(n) == 0; }
static double unit(void) { return (rnd() >> 8) / 16777216.0; }
static double sgn(double v) { return one_in(2) ? -v : v; }

/* ---- the ways taken ---- */
static struct { const char *name; unsigned n; } g_seen[32];
static int g_count_ways;
static void way_taken(const char *name) {
    int i = 0;
    if (!g_count_ways) return;
    while (g_seen[i].name && strcmp(g_seen[i].name, name)) i++;
    g_seen[i].name = name;
    g_seen[i].n++;
}
static const char *const k_ways[] = {
    "atan2: zero", "atan2: one", "atan2: 2^32", "atan2: infinite", "atan2: no number", "errno: infinite", "errno: no number",
    "atan2: right of zero", "atan2: left of zero, above", "atan2: left of zero, below", "core: above 1", "core: n = 0",
    "core: n = 1, 2", "core: n = 3, 4", "core: n = 5, 6", "core: n = 7", "asin: zero", "asin: one", "asin: below 1/2",
    "asin: from 1/2 on",
};

/* ---- the constants ---- */
static const struct { u32 at; float v; } k_const[] = {
    {LM_ZERO, 0.0f}, {LM_ONE, 1.0f}, {LM_HALF, 0.5f}, {AR_PI, 3.14159265f}, {AR_MPI, -3.14159265f}, {LM_PI2, 1.57079633f},
    {LM_PI4, 0.785398163f}, {LM_NEG0, -0.0f}, {LM_M1, -1.0f}, {LM_M05, -0.5f}, {LM_M025, -0.25f}, {LM_T25, 0.244978663f},
    {LM_T5, 0.463647609f}, {LM_T75, 0.643501109f}, {LM_P75, 0.75f}, {LM_M75, -0.75f}, {LM_EIGHTH, 0.125f},
    {LM_COEF, -1.0f / 11}, {LM_COEF + 4, 1.0f / 9}, {LM_COEF + 8, -1.0f / 7}, {LM_COEF + 12, 0.2f}, {LM_COEF + 16, -1.0f / 3},
    {LM_COEF + 20, 1.0f},
};
#define NCONST (sizeof k_const / sizeof k_const[0])
static void w32(u32 a, u32 v) { memcpy(g_ram_arr + (a & (RAM_SIZE - 1u)), &v, 4); }
static void constants(void) {
    for (u32 i = 0; i < NCONST; i++) w32(k_const[i].at, f2u(k_const[i].v));
    w32(LM_NAN, 0x7FFFFFFFu); w32(LM_PINF, 0x7F800000u); w32(LM_NINF, 0xFF800000u);
    /* the routines' own literals */
    w32(LM_A2_K80, 0x80000000u); w32(LM_A2_MPI, AR_MPI); w32(LM_A2_PPI, AR_PI);
    w32(LM_WR_ENAN, 0x044C044Du); w32(LM_WR_EXP, 0x7F800000u); w32(LM_WR_MAN, 0x007FFFFFu); w32(LM_WR_ERR, 0x8C000000u + AR_ERR);
}

/* ---- the numbers ---- */
/* the edge numbers: the least normal one, 1/2, 1, 2^32 and infinity, each with its two neighbours; then others by themselves */
static const u32 k_step[] = {0x00800000u, 0x3F000000u, 0x3F800000u, 0x4F800000u, 0x7F800000u};
static const u32 k_alone[] = {0, 1, 0x01000000u, 0x33800000u, 0x3E000000u, 0x3E800000u, 0x40000000u, 0x4B800000u, 0x4C000000u,
                              0x7FC00000u, 0x7FFFFFFFu};
#define NEDGE 26u
static u32 edge_k(u32 i) { return i < 15 ? k_step[i / 3] + i % 3 - 1u : k_alone[i - 15]; }
static u32 edge(void) { return edge_k(below(NEDGE)) | (rnd() & 0x80000000u); }
static u32 number(void) {
    switch (below(8)) {
    case 0: return rnd();
    case 1: return edge();
    case 2: return f2u((f32)sgn(pow(10.0, unit() * 76.0 - 38.0)));
    case 3: return f2u((f32)(s32)(below(41) - 20u));
    default: return f2u((f32)sgn(unit() * 4.0));
    }
}
static u32 near_step(void) { return f2u((f32)sgn(below(9) / 8.0)) + below(7) - 3u; }       /* k / 8, up to 3 steps off */

static u32 r32(u32 o) { u32 v; memcpy(&v, g_ram_arr + o, 4); return v; }
static const char *const k_name[3] = {"asin", "atan2", "atan2w"};
static const u32 k_at[3] = {0x8C10E4ECu, 0x8C10E5E0u, 0x8C10D038u};

int main(int argc, char **argv) {
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 20000u;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) : 1u;
    const int plant = argc > 3 ? atoi(argv[3]) : 0;
    u8 *const full0 = malloc(RAM_SIZE), *const full1 = malloc(RAM_SIZE);
    unsigned bad = 0, answered = 0, needless = 0, wanted = 0, n_by[3] = {0}, a_by[3] = {0};
    if (!full0 || !full1) return 1;
    for (u32 i = 0; i < 65536; i++) g_ops[i] = t_op;
    g_x = 0x9E3779B97F4A7C15ull ^ (u64)seed * 0x2545F4914F6CDD1Dull;
    for (int i = 0; i < 16; i++) rnd();
    for (u32 i = 0; i < RAM_SIZE; i += 4) { const u32 v = rnd(); memcpy(g_ram_arr + i, &v, 4); }
    for (u32 k = 0; k < cases; k++) {
        const int pairs = k < 8 * NEDGE * NEDGE && !(cases < 40 * NEDGE * NEDGE && k % 3 == 0);     /* every pair of edges */
        const u32 f = pairs ? 1 + (k & 1) : below(3);
        const int full = (k & 255) == 0;
        int plain = 1;
        Sh4 in, a;
        memset(&in, 0, sizeof in);
        constants();
        if (one_in(8)) {        /* a constant of another value: read from RAM by both forms */
            const u32 i = one_in(3) ? 3 + below(4) : below(NCONST + 2);
            w32(i < NCONST ? k_const[i].at : i == NCONST ? LM_NAN : LM_PINF,
                one_in(3) ? number() : one_in(2) ? 0x7F800000u | rnd() << 31 : i < NCONST ? f2u(k_const[i].v * (f32)(0.9 + 0.2 * unit())) : rnd());
            plain = 0;
        }
        for (int i = 0; i < 16; i++) { in.r[i] = rnd(); in.fr[i] = rnd(); in.xf[i] = rnd(); }
        for (int i = 0; i < 8; i++) in.r_bank[i] = rnd();
        in.sr = 0x40000000u | (rnd() & 0x3F3u); in.gbr = rnd(); in.vbr = rnd(); in.mach = rnd(); in.macl = rnd();
        in.fpul = rnd();
        in.pr = 0x8C000000u | (rnd() & 0x00FFFFFEu);
        in.pc = k_at[f];
        in.fpscr = 0x00040001u;
        if (one_in(24)) { in.fpscr |= one_in(2) ? FPSCR_PR : FPSCR_SZ; plain = 0; }
        /* the stack */
        in.r[15] = 0x8C00F200u + 4 * below(0x300);
        if (one_in(6)) {
            const u32 at = 4 * below(64);
            switch (below(6)) {
            case 0: in.r[15] = 0x8C000000u + at; break;                                 /* at RAM's start */
            case 1: in.r[15] = 0x8C100000u + at - 128u; break;                          /* where the megabyte ends */
            case 2: in.r[15] += 1 + below(3); break;
            case 3: in.r[15] = (one_in(2) ? 0x0C00F000u : 0xAC00F000u) + at; break;
            case 4: in.r[15] = 0x8C000000u + (one_in(2) ? 0x10D000u : one_in(2) ? AR_ERR : 0x160280u) + at; break;
            default: in.r[15] = rnd(); break;
            }
            plain = 0;
        }
        const u32 fsz = f == 0 ? 88u : f == 1 ? 84u : 92u, so = in.r[15] & (RAM_SIZE - 1u);
        /* the numbers */
        if (pairs) {
            const u32 e = k >> 1, s = e / (NEDGE * NEDGE);
            in.fr[4] = edge_k(e % NEDGE) | (s & 1u) << 31;
            in.fr[5] = edge_k(e / NEDGE % NEDGE) | (s >> 1) << 31;
        } else if (f) {
            in.fr[5] = number();
            in.fr[4] = one_in(4) ? number() : f2u(u2f(in.fr[5]) * u2f(one_in(8) ? number() : near_step()));
            if (one_in(6)) in.fr[4] = f2u(u2f(in.fr[5]) / u2f(near_step()));
            if (one_in(12)) in.fr[one_in(2) ? 4 : 5] = edge();
        } else in.fr[4] = one_in(8) ? edge() : one_in(16) ? rnd() << 31 : one_in(16) ? 0x3F800000u | rnd() << 31 : one_in(3) ? near_step() :
                          one_in(12) ? number() : f2u((f32)sgn(one_in(6) ? pow(10.0, -unit() * 38.0) : unit()));
        if (f == 2 && one_in(24)) {     /* a result that is infinite (only a constant of another value gives one) */
            w32(LM_PI2, 0x7F800000u | rnd() << 31);
            in.fr[5] = rnd() << 31;
            in.fr[4] = number();
            plain = 0;
        }
        /* what is left of the slice */
        in.slice_left = 40000;
        if (one_in(8)) { in.slice_left = one_in(3) ? 340 + (s32)below(80) : (s32)below(420); if (in.slice_left < AR_MOST) plain = 0; }
        /* the idle detector */
        in.mem_stores = rnd();
        in.idle_target = one_in(2) ? LM_PLOOP : rnd();
        in.idle_stores = one_in(6) ? in.mem_stores + 24u + below(12) : in.mem_stores - below(5000);
        if (in.idle_stores - in.mem_stores - 1u < 48u) plain = 0;
        in.idle_passes = rnd() & 7;
        in.idle_valid = (int)(rnd() & 1);
        for (int i = 0; i < IDLE_WORDS; i++) in.idle_snap[i] = rnd();
        in.code_gen = rnd();
        /* watched code lines */
        u32 line[2] = {~0u, ~0u};
        if (one_in(10)) { line[0] = ((so - fsz + below(fsz)) & (RAM_SIZE - 1u)) >> 5; plain = 0; }
        else if (one_in(10)) line[0] = ((so - 92u - 32u) & (RAM_SIZE - 1u)) >> 5;       /* beside the frame: no reason to stop */
        if (one_in(12)) { line[1] = AR_ERR >> 5; plain = 0; }
        if (line[0] != ~0u) g_code_line[line[0]] = 1;

        const int rm = (int)(rnd() & 1), fz = (int)(rnd() & 1);
        const u32 win = (so - 160u) & (RAM_SIZE - 1u) & ~3u, wn = win + 256u <= RAM_SIZE ? 256u : RAM_SIZE - win;
        const u32 low = so < 160u ? 256u : 0;       /* a frame that goes round RAM's start */
        u8 s0[256], s1[256], l0[256], l1[256];
        u32 e0, e1;
#define TAKE(s, l, e) do { memcpy(s, g_ram_arr + win, wn); memcpy(l, g_ram_arr, low); memcpy(&(e), g_ram_arr + AR_ERR, 4); } while (0)
#define GIVE(s, l, e) do { memcpy(g_ram_arr + win, s, wn); memcpy(g_ram_arr, l, low); memcpy(g_ram_arr + AR_ERR, &(e), 4); } while (0)
        TAKE(s0, l0, e0);
        if (full) memcpy(full0, g_ram_arr, RAM_SIZE);
        fesetround(rm ? FE_TOWARDZERO : FE_TONEAREST);
        FLUSH_ZERO(fz);
        void (*const fn)(Sh4 *) = f == 0 ? g2_asin : f == 1 ? g2_atan2 : g2_atan2w;
        /* does the one-pass form answer it? */
        if (line[1] != ~0u) g_code_line[line[1]] = 1;
        g_plant = plant; g_onepass = ONEPASS_ARCS; g_cpu = in;
        const s32 n = ar_ready(&g_cpu) ? f == 0 ? ar_asin(&g_cpu) : f == 1 ? ar_atan2(&g_cpu, 0) : ar_atan2(&g_cpu, 1) : 0;
        if (full) memcpy(g_ram_arr, full0, RAM_SIZE);
        GIVE(s0, l0, e0);
        /* the form that works in copies. (It leaves every call of the wrapper to the interpreter while errno lies on a watched
         * line, the one-pass form only those that write errno: what that answers is compared with a run without the line.) */
        if (line[1] != ~0u && n) g_code_line[line[1]] = 0;
        g_plant = 0; g_onepass = 0; g_cpu = in;
        fn(&g_cpu);
        a = g_cpu;
        TAKE(s1, l1, e1);
        if (full) { memcpy(full1, g_ram_arr, RAM_SIZE); memcpy(g_ram_arr, full0, RAM_SIZE); }
        GIVE(s0, l0, e0);
        const int errno_watched = line[1] != ~0u && n && f == 2 && (~a.fr[0] & 0x7F800000u) == 0;
        if (line[1] != ~0u) g_code_line[line[1]] = 1;
        /* the native with it */
        g_plant = plant; g_onepass = ONEPASS_ARCS; g_cpu = in; g_count_ways = 1;
        fn(&g_cpu);
        g_count_ways = 0; g_plant = 0;
        FLUSH_ZERO(0);
        fesetround(FE_TONEAREST);
        for (int i = 0; i < 2; i++) if (line[i] != ~0u) g_code_line[line[i]] = 0;

        int d = memcmp(&a, &g_cpu, sizeof a) != 0 || errno_watched;
        d |= memcmp(s1, g_ram_arr + win, wn) || memcmp(l1, g_ram_arr, low) || r32(AR_ERR) != e1;
        if (full) { d |= memcmp(full1, g_ram_arr, RAM_SIZE) != 0; memcpy(g_ram_arr, full0, RAM_SIZE); }
        GIVE(s0, l0, e0);
        n_by[f]++;
        answered += n != 0; a_by[f] += n != 0;
        if (d && bad++ < 8 && !plant) {
            printf("case %u %s: fr4 %08X fr5 %08X r15 %08X slice %d, answered %d\n", k, k_name[f], in.fr[4], in.fr[5], in.r[15], in.slice_left, n);
            const u32 *p = (const u32 *)&a, *q = (const u32 *)&g_cpu;
            for (u32 i = 0; i < sizeof a / 4; i++) if (p[i] != q[i]) printf("  CPU word +%X: %08X, in one pass %08X\n", i * 4, p[i], q[i]);
        }
        /* a call with nothing odd about it that the other form answers: this one must too. Left to the other form: a result
         * or a quotient that is a denormal number, and n = 8 (which that one declines). */
        if (plain && a.slice_left != in.slice_left - 1) {
            const u32 res = a.fr[0] & 0x7FFFFFFFu, x = in.fr[4] & 0x7FFFFFFFu;
            f32 z = f ? u2f(in.fr[4]) / u2f(in.fr[5]) : 0.0f;
            const u32 zb = f2u(z) & 0x7FFFFFFFu;
            const int small = f ? zb - 1u < 0x00FFFFFFu : x - 1u < 0x017FFFFFu;
            if (!small && !(f == 0 && x > 0x3F800000u)) { wanted++; if (!n) { needless++; if (needless < 4 && !plant) printf("case %u %s: left to the other form: fr4 %08X fr5 %08X res %08X\n", k, k_name[f], in.fr[4], in.fr[5], res); } }
        }
    }
    int miss = 0;
    if (!plant) {
        for (u32 i = 0; i < sizeof k_ways / sizeof k_ways[0]; i++) {
            int j = 0;
            while (g_seen[j].name && strcmp(g_seen[j].name, k_ways[i])) j++;
            if (g_seen[j].n < cases / 1000u) { printf("way taken %u times only: %s\n", g_seen[j].n, k_ways[i]); miss = 1; }
        }
        for (int j = 0; g_seen[j].name; j++) printf("  %-28s %u\n", g_seen[j].name, g_seen[j].n);
    }
    const int ok = plant ? bad > 0 : !bad && !miss && !needless;
    printf("onepass_arc: %s (%u cases, %u answered in one pass: asin %u of %u, atan2 %u of %u, its wrapper %u of %u; %u mismatches, "
           "%u of %u plain ones left to the other form%s)\n", ok ? "OK" : "FAIL", cases, answered, a_by[0], n_by[0], a_by[1], n_by[1],
           a_by[2], n_by[2], bad, needless, wanted, plant ? "; planted fault" : "");
    return !ok;
}
