/* The forged test of the routines answered in one go (host only; source/core/natives/onepass.h, included here): each case
 * is a constructed state; the one-go function runs on it, then the reference runs on the same state, and everything is
 * compared: r0-r15, fr0-fr15, SR, the instruction and store counts, every byte of the test's RAM regions (all 16 MB in
 * every 256th case), and that a declined call changed nothing at all. Whether a case must be taken or declined is
 * worked out by the test itself from what it built, and compared too.
 *
 * The reference:
 *  - as tests/run.sh builds it (no game data): models written from the description in onepass.h, going vertex by vertex
 *    and word by word through RAM as the game's code does, counting instructions and stores on the way;
 *  - with -DONEPASS_REAL: the interpreter on the game's own code, out of a main-RAM dump (your own; never part of this
 *    repository); the models are then checked against the interpreter in the same run.
 *
 * vn_call, 0x8C0563AC (the vertex normals of a morphed mesh). The cases: 1 to 1024 vertices, 1 to 6 sets of 1 to 9
 * strips of 3 to 40 vertices with the header's top two bits set or not; vertex numbers in range, at V and above, repeated
 * within a face in every pair; vertices no face has (0 / 0); face normals of mixed size (so that another order of
 * additions gives other bits), +-0, denormals, infinities, NaNs, and sets whose normals are all near the smallest float (sums and
 * quotients of -0); both rounding modes, with and without flush to zero (as both engines run); the RAM mirrors 0x0C, 0x8C, 0x8E,
 * 0xAC; the blocks in random order, touching or apart, up to the last byte of RAM; the slice one short, exact and long.
 * Built to be declined: other set types, no set, a set without strips, strips of 0 to 2, 0 and too many vertices, a
 * misaligned or outside pointer or stack, a list past the end of RAM, a watched line under the normals or the stack,
 * normals or stack over something that is read (by one word up to all of it).
 *
 * kx_copy, 0x8C605CEC and 0x8C605D4A (Kamui's context loaded and stored back). The cases: bit 14 of the flags set and clear;
 * the pair of pointers of the case before or a new one, in any mirror, with the context's words anywhere, touching the
 * fixed words and each other, up to the last byte of RAM; a watched line under words that are only read; any FPSCR and
 * SR; the slice one short, exact and long. Built to be declined: a misaligned pointer, one outside main RAM or whose words
 * run past its end, words over the working copy, over a pointer or the flags, over each other, a watched line under a word
 * to write. The very first two calls of the program come before any pair was tried: pointers that name nothing, then the pair
 * the code starts with.
 *
 * Then fixed sweeps, for the edges random cases rarely meet: the normals and the stack frame of four small meshes at every
 * word position over every block the routine reads and over each other, from just before to just behind it (index lists that begin
 * and end in the middle of a word among them), and at every place in a line beside every watched line near them; both pieces of
 * the context at every word position over the fixed words and each other, and the same with the watched lines.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource tests/onepass_check.c -o build/tests/onepass.exe
 *   build/tests/onepass.exe CASES [SEED] [PLANT]
 *
 *   H=source/platform/host; S="$(find source/core -name '[a-z]*.c') $H/dnstats.c $H/njcheck.c $H/walkcheck.c"
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DRECOMP_EMPTY -DONEPASS_REAL \
 *         tests/onepass_check.c $S -o build/onepass_real.exe
 *   build/onepass_real.exe CASES SEED PLANT <main-RAM dump, 16 MB>
 *
 * PLANT k builds in a planted fault (onepass.h OP_PLANT). In vn_call: 1 a strip's faces from the last one back (the same
 * additions in another order), 2 a face counted twice for a vertex it has twice, 3 the second strip's face normals after
 * the first's instead of from the set's first, 4 no division for a vertex without a face. In kx_copy: 5 one word of the
 * context left out, 6 bit 14 taken as clear. In both: 7 the test for shared bytes left out, 8 the fit test left out, 9
 * one instruction too few charged. 10: the kept pair of pointers starts as one that names nothing (1, 1). The run must then
 * find mismatches (for 7 to 9 in both routines): that is its OK. Last line: "onepass: OK ..." (exit 0) or "onepass: FAIL ..."
 * (exit 1). With no plant every kind of case must have been met (the cells). */
static int g_plant;
#define OP_PLANT(k) (g_plant == (k))
#include "core/natives/onepass.h"
#include <fenv.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#include <xmmintrin.h>
#define FLUSH_ZERO(on) _mm_setcsr((_mm_getcsr() & ~0x8040u) | ((on) ? 0x8040u : 0))
#else
#define FLUSH_ZERO(on) ((void)(on))     /* not x86: every case runs without it (its cell is only named) */
#endif

#ifndef ONEPASS_REAL
_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[RAM_SIZE >> 5];
#else
void dc_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); } /* main.c's */
volatile int g_render_job_step;     /* render_job_host.c's */
#endif

/* ---- random ---- */
static u64 g_x;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 7; g_x ^= g_x << 17; return (u32)(g_x >> 16); }
static u32 below(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return below(n) == 0; }

/* ---- the RAM the cases use: a working area, the last bytes of RAM and the surroundings of Kamui's fixed words ---- */
#define A0 0x00A00000u
#define A1 0x00A30000u
#define T0 0x00FF8000u
#define T1 RAM_SIZE
#define K0 0x0088F000u
#define K1 0x00892000u
#define A2 (A0 + 0x1000u)       /* the sweeps of the normals keep to the working area's first 4 KB */
typedef struct { u32 lo, hi; } Reg;
static const Reg k_reg[] = {{A0, A1}, {T0, T1}, {K0, K1}}, k_reg_n[] = {{A0, A2}}, k_reg_k[] = {{K0, K1}};
#define NREG 3u
static const Reg *g_reg = k_reg;    /* the regions saved and compared: all three, or a sweep's own */
static u32 g_nreg = NREG;
static u8 *g_save, *g_after;    /* RAM before a case, after the one-go function */
static void ram_copy(u8 *to, const u8 *from, int all) {
    if (all) { memcpy(to, from, RAM_SIZE); return; }
    for (u32 i = 0; i < g_nreg; i++) memcpy(to + g_reg[i].lo, from + g_reg[i].lo, g_reg[i].hi - g_reg[i].lo);
}
static u32 ram_diff(const u8 *a, const u8 *b, int all) {    /* the first differing offset, ~0 none */
    for (u32 i = 0; i < (all ? 1 : g_nreg); i++) {
        const u32 lo = all ? 0 : g_reg[i].lo, hi = all ? RAM_SIZE : g_reg[i].hi;
        if (!memcmp(a + lo, b + lo, hi - lo)) continue;
        for (u32 o = lo; o < hi; o++) if (a[o] != b[o]) return o;
    }
    return ~0u;
}

/* ---- the reference's RAM accesses: any mirror, any alignment ---- */
static u32 g_ops_n, g_sto_n;    /* instructions and stores of the model */
static u32 ld32(u32 a) { u32 v; memcpy(&v, g_ram_arr + OP_OFF(a), 4); return v; }
static u32 ld16(u32 a) { u16 v; memcpy(&v, g_ram_arr + OP_OFF(a), 2); return v; }
static void st32(u32 a, u32 v) { memcpy(g_ram_arr + OP_OFF(a), &v, 4); g_sto_n++; }
static void st16(u32 a, u32 v) { const u16 h = (u16)v; memcpy(g_ram_arr + OP_OFF(a), &h, 2); g_sto_n++; }
static u32 canon(f32 f) { return f != f ? 0x7FC00000u : f2u(f); }

/* ---- the model of 0x8C0563AC ---- */
static void model_normals(Sh4 *c, u32 limit) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], L = S - 60u, M = r[4];
    g_ops_n = 20; g_sto_n = 0;
    for (u32 k = 0; k < 7; k++) st32(S - 4u - 4u * k, r[14 - k]);
    const u32 N = ld32(M + 4), V = ld32(M + 8);
    st32(L + 24, N);
    st32(L + 28, V);
    u32 v = 0, r1 = 0, cnt = 0;
    for (;;) {
        const u32 o = N + 12u * v;
        g_ops_n += 20;
        for (u32 k = 3; k--;) st32(o + 4u * k, 0);
        cnt = 0;
        const u32 ns = ld16(M + 20);
        st32(L + 20, ns);
        for (u32 s = 0; s < ns; s++) {
            const u32 e = ld32(M + 12) + 24u * s, nm = ld16(e + 2);
            u32 p = ld32(e + 4);
            g_ops_n += 27 + (s ? 2 : 0);
            st32(L, ld32(e + 12));
            st32(L + 12, nm);
            st32(L + 16, 0);
            r1 = 0;
            for (u32 k = 0; k < nm; k++) {
                const u32 len = ld16(p) & 0x3FFFu;
                p += 2;
                st16(L + 8, len);
                st32(L + 4, len - 2u);
                u32 f = ld32(L);
                g_ops_n += 25;
                for (u32 i = 0; i + 2 < len; i++, p += 2, f += 12) {
                    const u32 a = ld16(p), b = ld16(p + 2), d = ld16(p + 4);
                    g_ops_n += 17 + (v == a ? 13 : v == b ? 16 : v == d ? 19 : 0);
                    if (v == a || v == b || v == d) {
                        cnt = canon(u2f(cnt) + 1.0f);
                        for (u32 j = 0; j < 12; j += 4) st32(o + j, canon(u2f(ld32(o + j)) + u2f(ld32(f + j))));
                        r1 = f + 8;
                    }
                    if (g_ops_n > limit) return;
                }
                p += 4;
                st32(L + 16, k + 1);
            }
            g_ops_n += 9;
        }
        for (u32 j = 0; j < 12; j += 4) {
            const u32 q = canon(u2f(ld32(o + j)) / u2f(cnt));
            st32(o + j, q);
            if (j) fr[1 + j / 4] = q;
        }
        g_ops_n += 22;
        if (++v == V) break;
        g_ops_n += 2;
        if (g_ops_n > limit) return;
    }
    g_ops_n += 9;
    r[0] = 8; r[1] = r1; r[2] = N; r[3] = V; r[5] = N + 12u * (V - 1u); r[6] = V; r[7] = 0;
    fr[4] = cnt; fr[5] = 0x3F800000u; fr[6] = 0;
    c->sr |= 1;
    c->pc = c->pr;
}
/* the stores the model counts: 1 more a set (the strip counter's start) and 2 of 4 a strip are not the game's; the
 * game's count, from the description (checked against the interpreter in the -DONEPASS_REAL build) */
static u32 game_stores(const Sh4 *c0, u32 hits) {
    const u32 M = c0->r[4], V = ld32(M + 8), ns = ld16(M + 20);
    u32 per = 7;
    for (u32 s = 0; s < ns; s++) per += 4 + 4 * ld16(ld32(M + 12) + 24u * s + 2);
    return 9 + V * per + 3 * hits;
}

/* ---- the model of 0x8C605CEC (pc there: save) and 0x8C605D4A (restore) ---- */
static void model_context(Sh4 *c, u32 limit) {
    const u32 P = 0x8C890044u, PA = 0x8C88FBF4u, PB = 0x8C88FC14u;
    u32 *const r = c->r;
    u32 t;
    (void)limit;
    g_sto_n = 0;
    if (c->pc == 0x8C605CECu) {
        for (u32 k = 0; k < 16; k += 4) st32(P + k, ld32(ld32(PA) + 0x90u + k));
        st32(P + 16, ld32(ld32(PB)));
        st32(P + 28, ld32(ld32(PB) + 4));
        st32(P + 32, ld32(ld32(PB) + 12));
        t = !(ld32(0x8C88F56Cu) & 0x4000u);
        r[6] = ld32(PB);
        if (t) {
            r[0] = ld32(r[6] + 8);
            st32(P + 20, r[0]);
            r[2] = ld32(PB);
            r[1] = ld32(r[2] + 16);
            st32(P + 24, r[1]);
        } else {
            st32(P + 20, ld32(r[6] + 16));
            r[1] = ld32(PB);
            r[2] = ld32(r[1] + 8);
            st32(P + 24, r[2]);
            r[0] = 0x9Cu;
        }
        g_ops_n = t ? 41 : 42;
    } else {
        for (u32 k = 0; k < 16; k += 4) st32(ld32(PA) + 0x90u + k, ld32(P + k));
        st32(ld32(PB), ld32(P + 16));
        st32(ld32(PB) + 4, ld32(P + 28));
        st32(ld32(PB) + 12, ld32(P + 32));
        t = !(ld32(0x8C88F56Cu) & 0x4000u);
        r[6] = ld32(PB);
        r[7] = ld32(P + 20);
        st32(r[6] + (t ? 8 : 16), r[7]);
        const u32 w = ld32(P + 24), b = ld32(PB);
        st32(b + (t ? 16 : 8), w);
        r[1] = t ? b : w;
        r[2] = t ? w : b;
        r[0] = 0x9Cu;
        g_ops_n = t ? 41 : 43;
    }
    r[3] = 0x4000u; r[4] = P; r[5] = PB;
    c->sr = (c->sr & ~1u) | t;
    c->pc = c->pr;
}

/* ---- a case ---- */
enum { C_TAKEN, C_REP_AB, C_REP_AC, C_REP_BC, C_OUT_A, C_OUT_B, C_OUT_D, C_NOFACE, C_NAN, C_INF, C_DENORM, C_SETS, C_STRIPS,
       C_ZERO_RM, C_FLUSH, C_NEG0, C_EXACT, C_TOUCH, C_RAMEND, C_VMAX, C_LASTNONE,
       D_TYPE, D_NOSET, D_NOSTRIP, D_SHORT, D_V0, D_VBIG, D_ALIGN, D_OUTSIDE, D_PASTEND, D_WATCH_N, D_WATCH_S, D_SHARE,
       D_SHARE_NS, D_SLICE,
       K_SAVE, K_SAVE14, K_REST, K_REST14, K_SAME, K_NEW, K_RAMEND, K_TOUCH, K_WREAD, K_EXACT,
       KD_ALIGN, KD_OUTSIDE, KD_PASTEND, KD_COPY, KD_PTR, KD_EACH, KD_WATCH, KD_SLICE,
       S_APART, S_SHARE, S_LINE, S_LINE_D, SK_APART, SK_SHARE, SK_LINE, SK_LINE_D, NCELL };
static const char *const k_cell[NCELL] = {
    "taken", "a=b", "a=d", "b=d", "a out", "b out", "d out", "no face", "nan", "inf", "denormal", "sets", "strips",
    "round to zero", "flush to zero", "a result of -0", "exact slice", "touching", "ram end", "1024 vertices", "last vertex bare",
    "type", "no set", "no strip", "short strip", "no vertex", "too many vertices", "misaligned", "outside", "past the end",
    "watched normals", "watched stack", "shared bytes", "normals over stack", "slice",
    "save", "save, bit 14", "restore", "restore, bit 14", "the same pointers", "new pointers", "context at the ram end",
    "context touching", "watched line read", "context, exact slice", "context misaligned", "context outside",
    "context past the end", "context over the copy", "context over a pointer or the flags", "context over itself",
    "context watched", "context slice",
    "sweep, apart", "sweep, shared", "sweep, watched line beside", "sweep, watched line under",
    "context sweep, apart", "context sweep, shared", "context sweep, watched line beside", "context sweep, watched line under"};
static u64 g_cell[NCELL];
static u32 g_bad, g_shown;

static u32 mirror(void) { static const u32 m[4] = {0x8C000000u, 0x0C000000u, 0xAC000000u, 0x8E000000u}; return m[below(4)]; }

typedef struct { u32 o, n; int wr; } Blk;       /* a block: offset, bytes, written by the routine */
#define MAXSET 6
typedef struct {
    u32 V, ns, type[MAXSET], nm[MAXSET], len[MAXSET][9];
    u32 m, sets, ix[MAXSET], ixn[MAXSET], fn[MAXSET], fnn[MAXSET], N, S;    /* offsets and sizes */
} Mesh;

static u32 rand_f(int kind) {
    if (kind == 1) { static const u32 z[] = {0, 0x80000000u}; return z[below(2)]; }
    if (kind == 2) return (rnd() & 0x807FFFFFu) | (below(4) << 22 & 0x400000u);   /* denormal or 0 */
    if (kind == 3) return 0x7F800000u | (rnd() & 0x80000000u);
    if (kind == 4) return 0x7F800001u | (rnd() & 0x807FFFFFu);
    if (kind == 5) return (rnd() & 0x807FFFFFu) | (1u + below(3)) << 23;           /* 2^-126 .. 2^-123, either sign */
    if (kind == 6) return rnd() & 0x80000001u;                                     /* +-0 and the smallest float */
    return (rnd() & 0x807FFFFFu) | ((112u + below(24)) << 23);                     /* 2^-15 .. 2^8, either sign */
}

/* the blocks in random order from `at` up, touching (gap 0) or apart; returns the end */
static u32 lay(Blk **b, u32 n, u32 at, int *touch) {
    for (u32 i = n; i > 1; i--) { const u32 j = below(i); Blk *t = b[i - 1]; b[i - 1] = b[j]; b[j] = t; }
    for (u32 i = 0; i < n; i++) {
        const u32 gap = one_in(2) ? 0 : 4u * below(24);
        if (i && !gap) *touch = 1;
        at = (at + 3u) & ~3u;
        b[i]->o = at + gap;
        at = b[i]->o + b[i]->n;
    }
    return at;
}

static void fail(const char *what, u32 n, const char *fmt, ...) {
    g_bad++;
    if (g_shown++ >= 20) return;
    printf("MISMATCH case %u %s: ", (unsigned)n, what);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static int cmp_cpu(const char *what, u32 n, const Sh4 *a, const Sh4 *b) {
    const u32 bad = g_bad;
    for (int i = 0; i < 16; i++) if (a->r[i] != b->r[i]) fail(what, n, "r%d %08X, reference %08X", i, a->r[i], b->r[i]);
    for (int i = 0; i < 16; i++) if (a->fr[i] != b->fr[i]) fail(what, n, "fr%d %08X, reference %08X", i, a->fr[i], b->fr[i]);
    if (memcmp(a->xf, b->xf, sizeof a->xf)) fail(what, n, "xf");
    if (a->sr != b->sr) fail(what, n, "sr %08X, reference %08X", a->sr, b->sr);
    if (a->pr != b->pr || a->gbr != b->gbr || a->mach != b->mach || a->macl != b->macl || a->fpul != b->fpul ||
        a->fpscr != b->fpscr) fail(what, n, "pr, gbr, mach, macl, fpul or fpscr");
    if (a->mem_stores != b->mem_stores) fail(what, n, "stores %u, reference %u", a->mem_stores, b->mem_stores);
    return g_bad == bad;
}

/* the detector's future (game_native2.c g2st_idle_cmp's rule): equal, or both stale (a store since the last reset) */
static int idle_ok(const Sh4 *a, const Sh4 *b) {
    if (a->idle_exits != b->idle_exits) return 0;
    if (a->idle_stores != a->mem_stores && b->idle_stores != b->mem_stores) return 1;
    return a->idle_target == b->idle_target && a->idle_valid == b->idle_valid && a->idle_passes == b->idle_passes &&
           a->idle_stores == b->idle_stores && !(a->idle_valid && memcmp(a->idle_snap, b->idle_snap, sizeof a->idle_snap));
}

typedef s32 (*OneGo)(Sh4 *c, s32 left);
typedef void (*Model)(Sh4 *c, u32 limit);

/* run fn and the reference from *c0 and compare. must: 1 to be taken, 0 to be declined (a call that is taken all the same is
 * a mismatch as it stands, and nothing more is run). entry: the routine's address. mops, msto: the model's instruction and
 * store counts of the whole call. Returns 1 when taken. */
static int run_case(u32 n, const char *what, OneGo fn, Model model, u32 entry, const Sh4 *c0, int must, u32 mops, u32 msto) {
    const int all = n % 256 == 0;
    Sh4 a = *c0, b;
    ram_copy(g_save, g_ram_arr, all);
    const s32 cost = fn(&a, a.slice_left);
    if (!cost) {
        if (must == 1) fail(what, n, "declined");
        if (memcmp(&a, c0, sizeof a)) fail(what, n, "declined, but the CPU changed");
        const u32 d = ram_diff(g_ram_arr, g_save, all);
        if (d != ~0u) fail(what, n, "declined, but RAM %06X changed", d);
        ram_copy(g_ram_arr, g_save, all);
        return 0;
    }
    if (must == 0) {
        fail(what, n, "taken (%d instructions)", (int)cost);
        ram_copy(g_ram_arr, g_save, all);
        return 1;
    }
    if (cost > c0->slice_left) fail(what, n, "taken: %d instructions in a slice of %d", (int)cost, (int)c0->slice_left);
    a.pc = a.pr;
    a.slice_left -= cost;
    ram_copy(g_after, g_ram_arr, all);
    ram_copy(g_ram_arr, g_save, all);
    /* the model */
    b = *c0;
    model(&b, 0x7FFFFFFFu);
    b.slice_left -= (s32)mops;
    b.mem_stores += msto;
    if (cost != (s32)mops) fail(what, n, "%d instructions, the model %u", (int)cost, mops);
    cmp_cpu(what, n, &a, &b);
    u32 d = ram_diff(g_after, g_ram_arr, all);
    if (d != ~0u) fail(what, n, "RAM %06X: %02X, the model %02X", d, g_after[d], g_ram_arr[d]);
#ifdef ONEPASS_REAL
    /* the interpreter on the game's code, until it returns */
    ram_copy(g_ram_arr, g_save, all);
    b = *c0;
    b.pc = entry;
    b.slice_left = 0x7FFFFFFF;      /* (it charges a delay slot too: the slice counts, not the steps) */
    while (0x7FFFFFFF - b.slice_left < cost + 1000 && b.pc != c0->pr && !b.stop) sh4_step1_body(&b);
    const s32 ran = 0x7FFFFFFF - b.slice_left;
    if (ran != cost || b.stop) fail(what, n, "%d instructions, the interpreter %d (at %08X)", (int)cost, (int)ran, b.pc);
    cmp_cpu("(interpreter)", n, &a, &b);
    if (!idle_ok(&a, &b)) fail(what, n, "idle detector");
    d = ram_diff(g_after, g_ram_arr, all);
    if (d != ~0u) fail(what, n, "RAM %06X: %02X, the interpreter %02X", d, g_after[d], g_ram_arr[d]);
#endif
    (void)entry;
    return 1;
}

static void rand_cpu(Sh4 *c) {
    memset(c, 0, sizeof *c);
    for (int i = 0; i < 16; i++) { c->r[i] = rnd(); c->fr[i] = rnd(); c->xf[i] = rnd(); }
    c->sr = 0x40000000u | (rnd() & 1u);
    c->pr = 0x8C000000u | (rnd() & 0x00FFFFFEu);
    c->gbr = rnd(); c->mach = rnd(); c->macl = rnd(); c->fpul = rnd();
    c->fpscr = 0x00040001u;
    c->mem_stores = rnd();
    c->idle_target = one_in(2) ? 0x8C0565A4u : rnd();
    c->idle_stores = one_in(2) ? c->mem_stores : rnd();
    c->idle_valid = (int)below(2);
    c->idle_passes = below(9);
    for (int i = 0; i < IDLE_WORDS; i++) c->idle_snap[i] = rnd();
}

/* ---- the vertex normals ---- */
static void put32(u32 o, u32 v) { memcpy(g_ram_arr + o, &v, 4); }
static void put16(u32 o, u32 v) { const u16 h = (u16)v; memcpy(g_ram_arr + o, &h, 2); }

static void case_normals(u32 n) {
    Mesh h;
    memset(&h, 0, sizeof h);
    int why = -1, touch = 0;
    u32 seen[NCELL] = {0};
    /* what to build: mostly a call to take; else one reason to decline */
    if (one_in(4)) {
        static const u8 k_why[] = {D_TYPE, D_NOSET, D_NOSTRIP, D_SHORT, D_V0, D_VBIG, D_ALIGN, D_OUTSIDE, D_PASTEND, D_WATCH_N,
                                   D_WATCH_S, D_SHARE, D_SHARE, D_SHARE_NS, D_SLICE, D_SLICE};
        why = k_why[below(sizeof k_why)];
    }
    h.V = one_in(40) ? 1024 : one_in(8) ? 1 + below(3) : 1 + below(one_in(6) ? 200 : 40);
    if (why == D_V0) h.V = one_in(3) ? 0x80000000u | rnd() : 0;
    if (why == D_VBIG) h.V = 1025 + (one_in(2) ? 0 : below(400));
    h.ns = 1 + below(one_in(3) ? MAXSET : 3);
    const int big = h.V > 200;                      /* few faces then: the reference walks all of them a vertex */
    if (big) h.ns = 1;
    const u32 odd = below(h.ns);                    /* the set a set's reason to decline goes into */
    const u32 odds = below(2);
    for (u32 s = 0; s < h.ns; s++) {
        h.type[s] = 0xC000u | (rnd() & 0x3FFFu);
        if (why == D_TYPE && s == odd) h.type[s] = below(3) << 14 | (rnd() & 0x3FFFu);
        h.nm[s] = 1 + below(big ? 2 : one_in(3) ? 9 : 5);
        if (why == D_NOSTRIP && s == odd) h.nm[s] = 0;
        for (u32 k = 0; k < h.nm[s]; k++) {
            h.len[s][k] = 3 + below(big ? 4 : one_in(4) ? 38 : 6);
            if (why == D_SHORT && s == odd && k == (odds < h.nm[s] ? odds : 0)) h.len[s][k] = below(3);
            h.ixn[s] += 2 + 2 * h.len[s][k];
            if (h.len[s][k] > 2 && 12 * (h.len[s][k] - 2) > h.fnn[s]) h.fnn[s] = 12 * (h.len[s][k] - 2);
        }
        if (!h.fnn[s]) h.fnn[s] = 12;
        if (!h.ixn[s]) h.ixn[s] = 2;
    }
    if (why == D_NOSET) h.ns = 0;
    /* the blocks */
    Blk bm = {0, 24, 0}, bs = {0, 24 * (h.ns ? h.ns : 1), 0}, bn = {0, 12 * (h.V - 1u < 2000 ? h.V : 1), 1}, bf = {0, 60, 1};
    Blk bi[MAXSET], bx[MAXSET], *all[4 + 2 * MAXSET];
    u32 na = 0, bytes = 0;
    all[na++] = &bm; all[na++] = &bs; all[na++] = &bn; all[na++] = &bf;
    for (u32 s = 0; s < h.ns; s++) {
        bi[s] = (Blk){0, h.ixn[s], 0}; bx[s] = (Blk){0, h.fnn[s], 0};
        all[na++] = &bi[s]; all[na++] = &bx[s];
    }
    for (u32 i = 0; i < na; i++) bytes += all[i]->n + 4 + 96;
    int ramend = one_in(5) && bytes < T1 - T0;
    if (why == D_PASTEND) ramend = 1;
    lay(all, na, A0 + 64, &touch);
    if (ramend && bytes < T1 - T0) {                /* the last block ends at the last byte of RAM (4-byte aligned) */
        const u32 e = (all[na - 1]->o + all[na - 1]->n + 3u) & ~3u;
        for (u32 i = 0; i < na; i++) all[i]->o += T1 - e;
        if (all[na - 1]->n & 3u) all[na - 1]->o += 2;   /* (an index list of an odd number of halfwords) */
        seen[C_RAMEND] = 1;
    } else if (ramend) why = why == D_PASTEND ? -1 : why;
    if (why == D_PASTEND) {                         /* its last block one element past the end */
        Blk *const z = all[na - 1];
        const u32 by = z == &bf ? 0 : (z >= bi && z < bi + MAXSET) ? 2 : 4;
        if (!by) why = -1; else z->o += by;
    }
    if (why == D_SHARE || why == D_SHARE_NS) {      /* the normals or the stack over something: by a word up to all of it */
        Blk *const w = why == D_SHARE_NS ? &bn : one_in(2) ? &bn : &bf;
        Blk *t = &bf;
        if (why == D_SHARE) do t = all[below(na)]; while (t->wr);
        const u32 span = (w->n + t->n) / 4u - 1u;   /* starts that share at least a word */
        w->o = (t->o & ~3u) + 4u - w->n + 4u * below(span ? span : 1);
        if (w->o < A0 || w->o + w->n > RAM_SIZE) w->o = t->o & ~3u;
        /* the test's own check, byte ranges */
        int share = 0;
        for (u32 i = 0; i < na; i++)
            if (all[i] != w && (w->o < all[i]->o + all[i]->n && all[i]->o < w->o + w->n)) share = 1;
        for (u32 i = 0; i < na; i++)                /* the stack may now lie over the normals' neighbours too */
            if (all[i] != &bf && all[i] != w && (bf.o < all[i]->o + all[i]->n && all[i]->o < bf.o + bf.n)) share = 1;
        if (!share) return;
        if (w->o + w->n > RAM_SIZE) return;
    }
    /* addresses */
    const u32 mr = mirror();
    u32 M = (one_in(2) ? mr : mirror()) | bm.o, S = mr | bf.o, N = (one_in(2) ? mr : mirror()) | bn.o, P = mirror() | bs.o;
    S += 60;
    /* the contents */
    const int rare = one_in(3);                     /* vertex numbers from few vertices: repeats, vertices with no face */
    const int fz = one_in(4);                       /* flush to zero */
    const int tiny = one_in(fz ? 2 : 8);            /* the face normals of whole sets near the smallest float */
    for (u32 s = 0; s < h.ns; s++) {
        u32 p = bi[s].o;
        for (u32 k = 0; k < h.nm[s]; k++) {
            put16(p, h.len[s][k] | (rnd() & 0xC000u));
            p += 2;
            for (u32 i = 0; i < h.len[s][k]; i++, p += 2) {
                u32 v = below(rare ? (h.V + 3) / 4 : h.V);
                if (one_in(12)) v = h.V + (one_in(2) ? 0 : below(0x10000u - (h.V & 0xFFFFu)));
                if (one_in(9)) v = h.V - 1;
                if (i && one_in(7)) v = ld16(p - 2);
                if (i > 1 && one_in(7)) v = ld16(p - 4);
                put16(p, v);
            }
        }
        const int kind = one_in(4) ? 1 + (int)below(4) : 0;
        const int most = tiny ? 5 + (int)below(2) : 0;
        for (u32 i = 0; i + 4 <= bx[s].n; i += 4) put32(bx[s].o + i, rand_f(kind && one_in(6) ? kind : most));
        put32(bs.o + 24 * s, h.type[s] | h.nm[s] << 16);
        put32(bs.o + 24 * s + 4, mirror() | bi[s].o);
        put32(bs.o + 24 * s + 8, rnd());
        put32(bs.o + 24 * s + 12, mirror() | bx[s].o);
        put32(bs.o + 24 * s + 16, rnd());
        put32(bs.o + 24 * s + 20, rnd());
    }
    put32(bm.o, rnd());
    put32(bm.o + 4, N);
    put32(bm.o + 8, h.V);
    put32(bm.o + 12, P);
    put32(bm.o + 16, rnd());
    put32(bm.o + 20, h.ns | rnd() << 16);
    if (why == D_ALIGN) {
        const u32 k = below(6), by = one_in(2) ? 2 : 1;
        if (k == 0) M += by; else if (k == 1) S += by; else if (k == 2) put32(bm.o + 4, N + by);
        else if (k == 3) put32(bm.o + 12, P + by);
        else if (k == 4) put32(bs.o + 24 * odd + 4, ld32(bs.o + 24 * odd + 4) + 1);
        else put32(bs.o + 24 * odd + 12, ld32(bs.o + 24 * odd + 12) + by);
        if (k == 0) { /* the fields where the moved pointer finds them: a call to take but for the pointer */
            u8 t[24]; memcpy(t, g_ram_arr + bm.o, 24);
            if (bm.o + 24 + by > RAM_SIZE) return;
            memcpy(g_ram_arr + bm.o + by, t, 24);
        }
    }
    if (why == D_OUTSIDE) {
        static const u32 out[] = {0x04000000u, 0xA5000000u, 0xE0000000u, 0x00000000u, 0xFFFFFFF0u, 0x8B000000u, 0x90000000u};
        const u32 v = out[below(7)] + 4 * below(64), k = below(6);
        if (k == 0) M = v & ~3u; else if (k == 1) S = (v & ~3u) + 60; else if (k == 2) put32(bm.o + 4, v & ~3u);
        else if (k == 3) put32(bm.o + 12, v & ~3u);
        else if (k == 4) put32(bs.o + 24 * odd + 4, v & ~3u);
        else put32(bs.o + 24 * odd + 12, v & ~3u);
    }
    Sh4 c;
    rand_cpu(&c);
    c.r[4] = M; c.r[15] = S;
    u32 wl = ~0u;
    if (why == D_WATCH_N) wl = (bn.o + below(bn.n)) >> 5;
    if (why == D_WATCH_S) wl = (bf.o + below(60)) >> 5;
    const int rz = one_in(3);
    if (rz) fesetround(FE_TOWARDZERO);
    if (fz) FLUSH_ZERO(1);
    u32 mops = 0, msto = 0;
    if (why < 0 || why == D_SLICE || why == D_SHARE || why == D_SHARE_NS || why == D_WATCH_N || why == D_WATCH_S) {
        /* the model first, for the slice: the hits come out of its instruction count */
        ram_copy(g_after, g_ram_arr, 0);
        Sh4 t = c;
        model_normals(&t, 40000000u);
        mops = g_ops_n;
        ram_copy(g_ram_arr, g_after, 0);
        u32 hits = 0, F = 0;
        for (u32 s = 0; s < h.ns; s++) {
            u32 p = bi[s].o;
            for (u32 k = 0; k < h.nm[s]; k++) {
                const u32 ln = ld16(p) & 0x3FFFu;
                p += 2;
                for (u32 i = 0; i + 2 < ln && ln < 100; i++) {
                    const u32 a = ld16(p + 2 * i), b = ld16(p + 2 * i + 2), d = ld16(p + 2 * i + 4);
                    F++;
                    hits += (a < h.V) + (b < h.V && b != a) + (d < h.V && d != a && d != b);
                    seen[C_REP_AB] |= a == b && a < h.V; seen[C_REP_AC] |= a == d && a < h.V && a != b;
                    seen[C_REP_BC] |= b == d && b < h.V && a != b;
                    seen[C_OUT_A] |= a >= h.V; seen[C_OUT_B] |= b >= h.V; seen[C_OUT_D] |= d >= h.V;
                }
                p += 2 * ln;
                if (h.nm[s] > 1) seen[C_STRIPS] = 1;
            }
            for (u32 i = 0; i + 4 <= bx[s].n; i += 4) {
                const u32 x = ld32(bx[s].o + i) & 0x7FFFFFFFu;
                seen[C_NAN] |= x > 0x7F800000u; seen[C_INF] |= x == 0x7F800000u; seen[C_DENORM] |= x && x < 0x00800000u;
            }
        }
        if (why != D_SHARE && why != D_SHARE_NS) msto = game_stores(&c, hits);
    }
    const u32 full = mops;
    static const s32 k_more[] = {0, 1, 7, 100000, 0x3FFFFFFF};
    c.slice_left = full + (u32)k_more[below(5)] > 0x7FFFFFFFu ? 0x7FFFFFFF : (s32)(full + (u32)k_more[below(5)]);
    if (why == D_SLICE) c.slice_left = (s32)full - 1 - (one_in(2) ? 0 : (s32)below(full - 1));
    if (why >= 0 && why != D_SLICE) c.slice_left = 0x7FFFFFFF;
    if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
    const int taken = run_case(n, "normals", vn_call, model_normals, 0x8C0563ACu, &c, why < 0, full, msto);
    if (wl != ~0u) g_code_line[wl] = 0;
    if (fz) FLUSH_ZERO(0);
    if (rz) fesetround(FE_TONEAREST);
    if (why >= 0) g_cell[why]++;
    if (!taken) return;
    seen[C_TAKEN] = 1;
    seen[C_SETS] = h.ns > 1;
    seen[C_ZERO_RM] = (u32)rz;
    seen[C_FLUSH] = (u32)fz;
    seen[C_EXACT] = c.slice_left == (s32)full;
    seen[C_TOUCH] = (u32)touch;
    seen[C_VMAX] = h.V == VN_MAX;
    seen[C_LASTNONE] = ld32(bn.o + 12 * h.V - 12) == 0x7FC00000u;
    for (u32 v = 0; v < h.V && !seen[C_NOFACE]; v++) seen[C_NOFACE] = ld32(bn.o + 12 * v) == 0x7FC00000u;
    for (u32 v = 0; v < 3 * h.V && !seen[C_NEG0]; v++) seen[C_NEG0] = ld32(bn.o + 4 * v) == 0x80000000u;
    for (u32 i = 0; i < NCELL; i++) g_cell[i] += seen[i];
}

/* ---- the vertex normals: the sweeps ---- */
static int bytes_share(u32 a, u32 n, u32 b, u32 m) {
    for (u32 i = 0; i < n; i++) for (u32 j = 0; j < m; j++) if (a + i == b + j) return 1;
    return 0;
}
/* four small meshes: `at` the place of a set's index list in its first word (0, or 2: it begins in the middle of a word); the lists
 * end in the middle of one too. The second and the last have a strip that is longer than their last one. */
static const struct { u32 V, ns, nm[2], len[2][3], at[2]; } k_sweep[] = {
    {.V = 3, .ns = 1, .nm = {1}, .len = {{3}}, .at = {0}},
    {.V = 5, .ns = 2, .nm = {2, 1}, .len = {{6, 3}, {4}}, .at = {0, 2}},
    {.V = 2, .ns = 1, .nm = {1}, .len = {{4}}, .at = {2}},
    {.V = 1, .ns = 1, .nm = {3}, .len = {{3, 5, 4}}, .at = {2}}};
#define NSWEEP (sizeof k_sweep / sizeof k_sweep[0])
/* its blocks, 256 bytes apart: the model, the sets, the normals, the stack frame, then a list and its face normals a set */
enum { B_M, B_SETS, B_N, B_S, B_IX, B_FN, NBLK = B_IX + 4 };

/* one call on mesh k with its blocks at b[]: everything but the places is random. wl a watched line, ~0 none */
static void sweep_call(u32 n, u32 k, const Blk *b, u32 wl, int must) {
    const u32 V = k_sweep[k].V, ns = k_sweep[k].ns, mr = mirror();
    u32 hits = 0;
    for (u32 s = 0; s < ns; s++) {
        const Blk *const ix = &b[B_IX + 2 * s], *const fn = ix + 1;
        u32 p = ix->o;
        for (u32 j = 0; j < k_sweep[k].nm[s]; j++) {
            const u32 len = k_sweep[k].len[s][j];
            put16(p, len | (rnd() & 0xC000u));
            for (u32 i = 1; i <= len; i++) put16(p + 2 * i, below(V + 1));
            for (u32 i = 1; i + 2 <= len; i++) {
                const u32 x = ld16(p + 2 * i), y = ld16(p + 2 * i + 2), z = ld16(p + 2 * i + 4);
                hits += (x < V) + (y < V && y != x) + (z < V && z != x && z != y);
            }
            p += 2 + 2 * len;
        }
        for (u32 i = 0; i < fn->n; i += 4) put32(fn->o + i, rand_f(0));
        put32(b[B_SETS].o + 24 * s, 0xC000u | k_sweep[k].nm[s] << 16);
        put32(b[B_SETS].o + 24 * s + 4, mr | ix->o);
        put32(b[B_SETS].o + 24 * s + 12, mr | fn->o);
    }
    put32(b[B_M].o + 4, mr | b[B_N].o);
    put32(b[B_M].o + 8, V);
    put32(b[B_M].o + 12, mr | b[B_SETS].o);
    put32(b[B_M].o + 20, ns);
    Sh4 c;
    rand_cpu(&c);
    c.r[4] = mr | b[B_M].o;
    c.r[15] = (mr | b[B_S].o) + 60u;
    c.slice_left = 0x7FFFFFFF;
    u32 mops = 0, msto = 0;
    if (must) {                                     /* the counts, from the model */
        ram_copy(g_after, g_ram_arr, 0);
        Sh4 t = c;
        model_normals(&t, 40000000u);
        ram_copy(g_ram_arr, g_after, 0);
        mops = g_ops_n;
        msto = game_stores(&c, hits);
    }
    if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
    run_case(n, "normals (sweep)", vn_call, model_normals, 0x8C0563ACu, &c, must, mops, msto);
    if (wl != ~0u) g_code_line[wl] = 0;
}

static u32 sweep_normals(void) {
    u32 n = 1;
    g_reg = k_reg_n; g_nreg = 1;
    for (u32 k = 0; k < NSWEEP; k++) {
        const u32 ns = k_sweep[k].ns, nb = B_IX + 2 * ns;
        Blk b[NBLK] = {{0, 24, 0}, {0, 24 * ns, 0}, {0, 12 * k_sweep[k].V, 1}, {0, 60, 1}};
        for (u32 s = 0; s < ns; s++)
            for (u32 j = 0; j < k_sweep[k].nm[s]; j++) {
                const u32 len = k_sweep[k].len[s][j];
                b[B_IX + 2 * s].n += 2 + 2 * len;
                if (12 * (len - 2) > b[B_FN + 2 * s].n) b[B_FN + 2 * s].n = 12 * (len - 2);
            }
        for (u32 i = 0; i < nb; i++) b[i].o = A0 + 0x100u * (i + 1);
        for (u32 s = 0; s < ns; s++) b[B_IX + 2 * s].o += k_sweep[k].at[s];
        for (u32 w = B_N; w <= B_S; w++) {
            const u32 at = b[w].o;
            /* over every block, from one word before it to one word behind it */
            for (u32 t = 0; t < nb; t++) {
                if (t == w) continue;
                for (b[w].o = (b[t].o & ~3u) - b[w].n - 4; b[w].o <= b[t].o + b[t].n + 4; b[w].o += 4, n++) {
                    const int share = bytes_share(b[w].o, b[w].n, b[t].o, b[t].n);
                    sweep_call(n, k, b, ~0u, !share);
                    g_cell[share ? S_SHARE : S_APART]++;
                }
            }
            /* at every place in a line, a watched line near it */
            for (b[w].o = at; b[w].o < at + 32; b[w].o += 4)
                for (u32 l = (b[w].o >> 5) - 1; l <= ((b[w].o + b[w].n - 1) >> 5) + 1; l++, n++) {
                    const int under = bytes_share(l << 5, 32, b[w].o, b[w].n);
                    sweep_call(n, k, b, l, !under);
                    g_cell[under ? S_LINE_D : S_LINE]++;
                }
            b[w].o = at;
        }
    }
    g_reg = k_reg; g_nreg = NREG;
    return n - 1;
}

/* ---- the context copies ---- */
static s32 save_call(Sh4 *c, s32 left) { return kx_copy(c, 0, left); }
static s32 restore_call(Sh4 *c, s32 left) { return kx_copy(c, 1, left); }
static const u32 k_fix[4][2] = {{0x890044u, 36}, {0x88FBF4u, 4}, {0x88FC14u, 4}, {0x88F56Cu, 4}};
/* does [o, o + n) lie over one of the fixed words? 0 no, 1 the working copy, 2 a pointer or the flags, 3 both */
static u32 over_fixed(u32 o, u32 n) {
    u32 k = 0;
    for (u32 i = 0; i < 4; i++) if (bytes_share(o, n, k_fix[i][0], k_fix[i][1])) k |= i ? 2 : 1;
    return k;
}
/* an offset for n bytes of the context: anywhere, near the end of RAM, or beside (now and then over) a fixed block */
static u32 ctx_at(u32 n) {
    const u32 k = below(8);
    if (k == 0) return RAM_SIZE - n - 4u * below(one_in(2) ? 1 : 40);
    if (k < 4) {
        const u32 i = below(4), o = k_fix[i][0], m = k_fix[i][1];
        return one_in(2) ? o + m + 4u * below(3) : o - n - 4u * below(3);
    }
    if (k == 4) return K0 + 4u * below((K1 - K0 - n) / 4u);
    return A0 + 4u * below((A1 - A0 - n) / 4u);
}

static int in_ram(u32 a, u32 n) { return (a >> 26 & 7u) == 3u && a < 0xE0000000u && OP_OFF(a) + n <= RAM_SIZE; }
/* the fixed words, random but for the pointers */
static void ctx_words(u32 a, u32 b) {
    for (u32 k = 0; k < 36; k += 4) put32(0x890044u + k, rnd());
    put32(0x88F56Cu, rnd());
    put32(0x88FBF4u, a);
    put32(0x88FC14u, b);
}
static void ctx_cpu(Sh4 *c, u32 restore) {
    rand_cpu(c);
    c->sr = 0x40000000u | (rnd() & 0x3F3u);
    c->fpscr = 0x00040000u | (rnd() & 0x003BFFFFu);
    c->pc = restore ? 0x8C605D4Au : 0x8C605CECu;
}
/* one call with the pointers a and b, wl a watched line (~0 none), in a long slice */
static void ctx_call(u32 n, u32 a, u32 b, u32 restore, u32 wl, int must) {
    if (must) {                                     /* (else the words could be anywhere: whatever is there) */
        for (u32 k = 0; k < 16; k += 4) put32(OP_OFF(a + 0x90u) + k, rnd());
        for (u32 k = 0; k < 20; k += 4) put32(OP_OFF(b) + k, rnd());
    }
    ctx_words(a, b);
    const u32 bit = ld32(0x8C88F56Cu) >> 14 & 1u;
    Sh4 c;
    ctx_cpu(&c, restore);
    c.slice_left = 100000;
    if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
    run_case(n, restore ? "restore (fixed)" : "save (fixed)", restore ? restore_call : save_call, model_context, c.pc, &c, must,
             bit ? restore ? 43 : 42 : 41, 9);
    if (wl != ~0u) g_code_line[wl] = 0;
}

/* The program's first context calls, before any pair of pointers was tried: two that name nothing, then the pair the code
 * starts with, which it takes without a look, by the test's own rule. (All of RAM is compared: that pair may lie anywhere.) */
static void first_context(void) {
    const u32 a0 = g_kx_a, b0 = g_kx_b;
    const u32 xo = OP_OFF(a0 + 0x90u), bo = OP_OFF(b0);
    const int good = !((a0 | b0) & 3u) && in_ram(a0 + 0x90u, 16) && in_ram(b0, 20) && !over_fixed(xo, 16) && !over_fixed(bo, 20) &&
                     !bytes_share(xo, 16, bo, 20);
    for (u32 restore = 0; restore < 2; restore++) ctx_call(0, 1u, 1u, restore, ~0u, 0);
    if (!good) fail("context", 0, "the code starts with the pointers %08X and %08X", a0, b0);
    else for (u32 restore = 0; restore < 2; restore++) ctx_call(0, a0, b0, restore, ~0u, 1);
}

/* both pieces of the context at every word position over the fixed words, each other and a free place (from just before to
 * just behind); then each at every place in a line, a watched line near it, and the lines of the working copy */
static u32 sweep_context(void) {
    const u32 at[5][2] = {{k_fix[0][0], k_fix[0][1]}, {k_fix[1][0], 4}, {k_fix[2][0], 4}, {k_fix[3][0], 4}, {K0 + 0x100u, 20}};
    u32 pos[80], np = 0, n = 1;
    for (u32 i = 0; i < 5; i++) for (u32 o = at[i][0] - 24; o <= at[i][0] + at[i][1] + 4; o += 4) pos[np++] = o;
    g_reg = k_reg_k; g_nreg = 1;
    for (u32 i = 0; i < np; i++)
        for (u32 j = 0; j < np; j++)
            for (u32 restore = 0; restore < 2; restore++, n++) {
                const int share = over_fixed(pos[i], 16) || over_fixed(pos[j], 20) || bytes_share(pos[i], 16, pos[j], 20);
                ctx_call(n, (mirror() | pos[i]) - 0x90u, mirror() | pos[j], restore, ~0u, !share);
                g_cell[share ? SK_SHARE : SK_APART]++;
            }
    for (u32 restore = 0; restore < 2; restore++)
        for (u32 q = 0; q < 17; q++) {              /* A's words, then B's, at every place in a line; then P's (which stay) */
            const u32 xo = K0 + 0x100u + (q < 8 ? 4 * q : 0), bo = K0 + 0x200u + (q >= 8 && q < 16 ? 4 * (q - 8) : 0);
            const u32 o = q < 8 ? xo : q < 16 ? bo : 0x890044u, m = q < 8 ? 16 : q < 16 ? 20 : 36;
            for (u32 l = (o >> 5) - 1; l <= ((o + m - 1) >> 5) + 1; l++, n++) {
                const int under = restore ? bytes_share(l << 5, 32, xo, 16) || bytes_share(l << 5, 32, bo, 20)
                                          : bytes_share(l << 5, 32, 0x890044u, 36);
                ctx_call(n, (mirror() | xo) - 0x90u, mirror() | bo, restore, l, !under);
                g_cell[under ? SK_LINE_D : SK_LINE]++;
            }
        }
    g_reg = k_reg; g_nreg = NREG;
    return n - 1;
}

static void case_context(u32 n) {
    static u32 a_ok, b_ok;                          /* the pointers of the last case that was taken */
    const u32 restore = below(2);
    int why = -1;
    if (one_in(4)) why = KD_ALIGN + (int)below(KD_SLICE - KD_ALIGN + 1);
    const int same = a_ok && one_in(2) && (why < 0 || why == KD_WATCH || why == KD_SLICE);
    u32 a = a_ok, b = b_ok, xo, bo;
    if (!same) {
        do {
            xo = ctx_at(16); bo = ctx_at(20);
            if (why == KD_COPY) *(one_in(2) ? &xo : &bo) = 0x890044u - 12u + 4u * below(11);
            if (why == KD_PTR) *(one_in(2) ? &xo : &bo) = k_fix[1 + below(3)][0] - 4u * below(4);
            if (why == KD_EACH) { bo = ctx_at(20); xo = bo - 12u + 4u * below(8); if (xo + 16 > RAM_SIZE) continue; }
            const u32 f = over_fixed(xo, 16) | over_fixed(bo, 20);
            const int e = bytes_share(xo, 16, bo, 20);
            if (why == KD_COPY ? f == 1 && !e : why == KD_PTR ? f == 2 && !e : why == KD_EACH ? !f && e : !f && !e) break;
        } while (1);
        if (why == KD_PASTEND) { if (one_in(2)) xo = RAM_SIZE - 16u + 4u + 4u * below(3); else bo = RAM_SIZE - 20u + 4u + 4u * below(4); }
        a = (mirror() | xo) - 0x90u;
        b = mirror() | bo;
        if (why == KD_ALIGN) *(one_in(2) ? &a : &b) += 1u + below(3);
        if (why == KD_OUTSIDE) {
            static const u32 out[] = {0x04000000u, 0xA5000000u, 0xE0000000u, 0x00000000u, 0xFFFFFF00u, 0x8B000000u, 0x90000000u};
            const u32 v = out[below(7)] + 4 * below(32);
            if (one_in(2)) a = v - 0x90u; else b = v;
        }
    }
    xo = OP_OFF(a + 0x90u); bo = OP_OFF(b);
    if (why != KD_PASTEND && why != KD_OUTSIDE) {
        for (u32 k = 0; k < 16; k += 4) put32((xo & ~3u) + k, rnd());
        for (u32 k = 0; k < 20; k += 4) put32((bo & ~3u) + k, rnd());
    }
    ctx_words(a, b);
    const u32 bit = ld32(0x8C88F56Cu) >> 14 & 1u;
    Sh4 c;
    ctx_cpu(&c, restore);
    const s32 need = restore ? 43 : 42, cost = bit ? need : 41;
    static const s32 k_more[] = {0, 1, 7, 100000, 0x3FFFFFFF};
    c.slice_left = why == KD_SLICE ? (s32)below((u32)need) : need + k_more[below(5)];
    u32 wl = ~0u;
    if (why == KD_WATCH) {                          /* a line under a word to write */
        const u32 k = below(9);
        wl = (restore ? (k < 4 ? xo + 4 * k : bo + 4 * (k - 4)) : 0x890044u + 4 * k) >> 5;
    } else if (why < 0 && one_in(4)) {              /* a line that is only read: no reason to decline */
        const u32 l[3] = {(restore ? 0x890044u : xo) >> 5, (restore ? 0x890064u : bo) >> 5, 0x88F56Cu >> 5};
        wl = l[below(3)];
        const u32 w0 = wl << 5;
        if (restore ? bytes_share(w0, 32, xo, 16) || bytes_share(w0, 32, bo, 20) : bytes_share(w0, 32, 0x890044u, 36)) wl = ~0u;
        if (wl != ~0u) g_cell[K_WREAD]++;
    }
    if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
    const int taken = run_case(n, restore ? "restore" : "save", restore ? restore_call : save_call, model_context, c.pc, &c,
                               why < 0, (u32)cost, 9);
    if (wl != ~0u) g_code_line[wl] = 0;
    if (why >= 0) { g_cell[why]++; return; }
    if (!taken) return;
    a_ok = a; b_ok = b;
    g_cell[restore ? (bit ? K_REST14 : K_REST) : (bit ? K_SAVE14 : K_SAVE)]++;
    g_cell[same ? K_SAME : K_NEW]++;
    g_cell[K_RAMEND] += xo + 16 == RAM_SIZE || bo + 20 == RAM_SIZE;
    g_cell[K_EXACT] += c.slice_left == need;
    int touch = xo + 16 == bo || bo + 20 == xo;
    for (u32 i = 0; i < 4; i++)
        touch |= k_fix[i][0] + k_fix[i][1] == xo || k_fix[i][0] + k_fix[i][1] == bo || xo + 16 == k_fix[i][0] || bo + 20 == k_fix[i][0];
    g_cell[K_TOUCH] += touch;
}

int main(int argc, char **argv) {
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 4000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) : 20261222u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_x = 0x9E3779B97F4A7C15ull ^ ((u64)seed << 20 | seed);
    g_save = (u8 *)malloc(RAM_SIZE);
    g_after = (u8 *)malloc(RAM_SIZE);
    if (!g_save || !g_after) { printf("onepass: FAIL (out of memory)\n"); return 1; }
#ifdef ONEPASS_REAL
    if (!mem_init()) { printf("onepass: FAIL (mem_init)\n"); return 1; }
    sh4_init_tables();
    FILE *f = argc > 4 ? fopen(argv[4], "rb") : NULL;
    if (!f || fread(g_ram_arr, 1, RAM_SIZE, f) != RAM_SIZE) { printf("onepass: FAIL (no 16 MB main-RAM dump)\n"); return 1; }
    fclose(f);
#endif
    for (u32 i = 0; i < NREG; i++) for (u32 o = k_reg[i].lo; o < k_reg[i].hi; o += 4) put32(o, rnd());
    if (g_plant == 10) g_kx_a = g_kx_b = 1;
    for (u32 n = 0; n < cases; n++) case_normals(n);
    const u32 sn = sweep_normals(), bad = g_bad;
    first_context();
    for (u32 n = 0; n < 4 * cases; n++) case_context(n);
    const u32 sk = sweep_context();
    if (g_plant) {
        const int ok = g_plant > 6 && g_plant < 10 ? bad && g_bad > bad : g_bad > 0;
        printf("onepass: %s planted fault %d: %u mismatches in %u cases of the normals, %u in %u of the context\n",
               ok ? "OK" : "FAIL", g_plant, (unsigned)bad, (unsigned)cases, (unsigned)(g_bad - bad), (unsigned)(4 * cases));
        return !ok;
    }
    int empty = 0;
    {
        printf("cells:");
        for (u32 i = 0; i < NCELL; i++) { printf(" %s %llu;", k_cell[i], (unsigned long long)g_cell[i]); empty += !g_cell[i]; }
        printf("\n");
    }
    if (empty) printf("%d kinds of case never met\n", empty);
    printf("onepass: %s %u cases of the normals, %u of the context (seed %u), %u and %u fixed ones, %u mismatches%s\n",
           g_bad || empty ? "FAIL" : "OK", (unsigned)cases, (unsigned)(4 * cases), (unsigned)seed, (unsigned)sn, (unsigned)sk,
           (unsigned)g_bad,
#ifdef ONEPASS_REAL
           ", against the interpreter on the game's code"
#else
           ""
#endif
           );
    return g_bad || empty ? 1 : 0;
}
