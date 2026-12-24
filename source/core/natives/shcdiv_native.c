/* Native blocks for the SHC division helpers of 1ST_READ (0x8C10C99C-0x8C10CC77): __divls, __divlu, __modls and
 * __modlu, the 32-bit integer division routines of Hitachi's SH C compiler runtime that the game is linked with.
 *
 * The contract is the one of ninja_native.c: a block runs the guest code at its PC exactly as the interpreter
 * would. Each helper is one segment with a fixed SH-4 instruction count: it runs only if it fits in the slice;
 * otherwise (or when a precondition fails) the block interprets one instruction. The table cost is 1.
 *
 * How the blocks stay exact:
 *  - Every precondition is checked before anything changes: a non-zero divisor, the stack words they push lie
 *    in main RAM (no mirror wrap) and in no watched code line (so no store can move c->code_gen), the slice.
 *  - Every entry depends on the hash of its code bytes, checked per 256-byte chunk with recomp_code_ok (same
 *    epochs and store watch as generated blocks).
 *
 * -DNATIVE_SELFTEST builds a host check: sampled calls run natively, then again in the interpreter from a full
 * snapshot (CPU, store queues, 16 MB RAM, idle-detector state), and every difference is reported. The same flag
 * turns on the self-test of game_native2.c. */
#include "core/natives/shcdiv_native.h"
#include "core/natives/ninja_native.h"
#include "core/sh4_ops.h"
#include "core/natives/native_common.h"
#include "core/whole.h" /* the called forms */

u64 g_shcdiv_insns;

#ifdef NO_NATIVE_SHCDIV
int shcdiv_native_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; return 0; }
#else

#ifdef NATIVE_SELFTEST
/* What a block did besides RAM, for the self-test: interpreted instructions (any of them may touch hardware). */
static u32 g_st_steps;
#define ST_COUNT(x) ((x)++)
#else
#define ST_COUNT(x) ((void)0)
#endif

/* One interpreted instruction (native_common.h), counted in the self-test. */
static void dv_step(Sh4 *c) {
    ST_COUNT(g_st_steps);
    sh4_step1_body(c);
}

static inline u8 *RP(u32 a) { return MEM_RAM_PTR(a); }
static inline void wr32(u32 a, u32 v) { memcpy(RP(a), &v, 4); }

/* [a, a+n) is main RAM inside one 16 MB mirror, so RP(a) + i == RP(a + i). */
static inline int ram_span(u32 a, u32 n) { return MEM_RAM(a) && n <= RAM_SIZE - (a & (RAM_SIZE - 1)); }

/* ... and no byte of it lies in a watched code line: plain stores into it
 * cannot change c->code_gen (lines only become watched in lookups). */
static inline int ram_span_w(u32 a, u32 n) {
    if (!ram_span(a, n)) return 0;
    return ram_unwatched(a & (RAM_SIZE - 1), n);
}

static inline void dv_count(s32 n) { g_shcdiv_insns += (u64)n; g_native_insns += (u64)n; }

#ifdef NATIVE_TEST_EXITS
/* Test build: also decline at pseudo-random calls, as if the slice ended there; a verify run must still match
 * line for line. */
static u32 g_dv_rng = 7;
#define TEST_EXIT() native_test_rng(&g_dv_rng, 7)
#else
#define TEST_EXIT() 0
#endif

/* Block definitions: DV_BLOCK(name) { ... DV_DONE(c); } */
#ifdef NATIVE_SELFTEST
typedef void (*DvCore)(Sh4 *c);
static void dv_selftest(Sh4 *c, DvCore core, const char *name);
#define DV_BLOCK(name)                                                      \
    static void name##_core(Sh4 *restrict c);                               \
    static void name(Sh4 *c) { dv_selftest(c, name##_core, #name); }        \
    static void name##_core(Sh4 *restrict c)
#define DV_DONE(c) return
#else
#define DV_BLOCK(name) static void name(Sh4 *restrict c)
#define DV_DONE(c) RECOMP_NEXT(c)
#endif

/* ---- the four helpers -------------------------------------------------------
 *
 * In: r1 = dividend N, r0 = divisor D. Each pushes scratch registers below
 * r15, runs 32 rotcl/div1 steps and returns with r15 unchanged. The closed
 * forms reproduce r0, r1, T, Q, M, the stack words and the instruction
 * counts of the normal path (checked against an exact emulation of the
 * instruction sequences on 5 M random and edge inputs per helper plus all
 * d in [-300, 300], n in [-3000, 3000]). A zero divisor (an errno store,
 * never seen) and stacks outside plain RAM are left to the interpreter.
 * neg = sign(N) ^ sign(D), bitwise (N = 0 counts as positive).
 *
 *   __divls 0x8C10C99C  79 insns  r0 = r1 = q (INT_MIN / -1 = INT_MIN), T = neg && q == 0,
 *                                 M = D >> 31, Q = M ^ !((q - neg) & 1); pushes r2, r3
 *   __divlu 0x8C10CA50  73 insns  r0 = r1 = N / D, T = 0, Q = !(q & 1), M = 0; pushes r2
 *   __modls 0x8C10CAF8  86/89     r0 = N % D (x % -1 = 0), r1 = ((q - neg) >> 1) | neg << 31;
 *                                 89 if ((q - neg) & 1) == neg: T = sign(N) == sign(D),
 *                                 Q = sign(N), M = sign(D); else 86: T = 0, Q = sign(N),
 *                                 M = 0; pushes r2, r3, r4
 *   __modlu 0x8C10CBC0  76 insns  r0 = N % D, r1 = q >> 1, T = q & 1, Q = !(q & 1), M = 0;
 *                                 pushes r3, r4 */
#define DV_DIVLS 0x8C10C99Cu
#define DV_DIVLU 0x8C10CA50u
#define DV_MODLS 0x8C10CAF8u
#define DV_MODLU 0x8C10CBC0u

static inline void set_tqm(Sh4 *c, u32 t, u32 q, u32 m) {
    c->sr = (c->sr & ~(SR_T | SR_Q | SR_M)) | (t ? SR_T : 0) | (q ? SR_Q : 0) | (m ? SR_M : 0);
}

/* Each helper on the state in c, whatever calls it: its instructions, or 0: declined, nothing written. */
#define DV_CORE(name) static inline __attribute__((always_inline)) s32 name(Sh4 *restrict c, const s32 left)

DV_CORE(dv_divls) {
    const u32 D = c->r[0], N = c->r[1], sp = c->r[15];
    if (UNLIKELY(D == 0 || NOFIT(left < 79) || !ram_span_w(sp - 8, 8) || TEST_EXIT())) return 0;
    c->mem_stores++;
    wr32(sp - 4, c->r[2]);
    wr32(sp - 8, c->r[3]);
    const s32 sd = (s32)D, sn = (s32)N;
    const u32 q = sd == -1 ? 0u - N : (u32)(sn / sd);
    const u32 neg = (N >> 31) ^ (D >> 31), qp = q - neg;
    c->r[0] = q;
    c->r[1] = q;
    set_tqm(c, neg && q == 0, (D >> 31) ^ (~qp & 1), D >> 31);
    return 79;
}

DV_CORE(dv_divlu) {
    const u32 D = c->r[0], N = c->r[1], sp = c->r[15];
    if (UNLIKELY(D == 0 || NOFIT(left < 73) || !ram_span_w(sp - 4, 4) || TEST_EXIT())) return 0;
    c->mem_stores++;
    wr32(sp - 4, c->r[2]);
    const u32 q = N / D;
    c->r[0] = q;
    c->r[1] = q;
    set_tqm(c, 0, ~q & 1, 0);
    return 73;
}

DV_CORE(dv_modls) {
    const u32 D = c->r[0], N = c->r[1], sp = c->r[15];
    if (UNLIKELY(D == 0 || !ram_span_w(sp - 12, 12) || TEST_EXIT())) return 0;
    const s32 sd = (s32)D, sn = (s32)N;
    const u32 q = sd == -1 ? 0u - N : (u32)(sn / sd);
    const u32 rem = sd == -1 ? 0u : (u32)(sn % sd);
    const u32 sN = N >> 31, sD = D >> 31, neg = sN ^ sD, qp = q - neg;
    const int lng = (qp & 1) == neg;
    const s32 n = lng ? 89 : 86;
    if (UNLIKELY(NOFIT(left < n))) return 0;
    c->mem_stores++;
    wr32(sp - 4, c->r[2]);
    wr32(sp - 8, c->r[3]);
    wr32(sp - 12, c->r[4]);
    c->r[0] = rem;
    c->r[1] = (qp >> 1) | (neg << 31);
    if (lng) set_tqm(c, sN == sD, sN, sD);
    else set_tqm(c, 0, sN, 0);
    return n;
}

DV_CORE(dv_modlu) {
    const u32 D = c->r[0], N = c->r[1], sp = c->r[15];
    if (UNLIKELY(D == 0 || NOFIT(left < 76) || !ram_span_w(sp - 8, 8) || TEST_EXIT())) return 0;
    c->mem_stores++;
    wr32(sp - 4, c->r[3]);
    wr32(sp - 8, c->r[4]);
    const u32 q = N / D;
    c->r[0] = N % D;
    c->r[1] = q >> 1;
    set_tqm(c, q & 1, ~q & 1, 0);
    return 76;
}

/* The blocks. */
#define DV_HELPER(name, core) DV_BLOCK(name) { \
    const s32 n = core(c, c->slice_left); \
    if (UNLIKELY(!n)) { dv_step(c); return; } \
    c->pc = c->pr; \
    c->slice_left -= n; \
    dv_count(n); \
    DV_DONE(c); \
}
DV_HELPER(shc_divls, dv_divls)
DV_HELPER(shc_divlu, dv_divlu)
DV_HELPER(shc_modls, dv_modls)
DV_HELPER(shc_modlu, dv_modlu)

#if WHOLE_BUILT
/* The called forms, for the whole functions (whole.h WholeCalled); none in the self-test's build, which compares the blocks. */
#ifndef NATIVE_SELFTEST
#define DV_CALLED(name, core) static s32 name(Sh4 *restrict c, s32 left) { \
    const s32 n = core(c, left); \
    if (UNLIKELY(!n)) return WHOLE_REFUSED; \
    dv_count(n); \
    return left - n; \
}
DV_CALLED(divls_called, dv_divls)
DV_CALLED(divlu_called, dv_divlu)
DV_CALLED(modls_called, dv_modls)
DV_CALLED(modlu_called, dv_modlu)
#endif
const WholeCalledRow k_dv_called[] = {
#ifndef NATIVE_SELFTEST
    {shc_divls, divls_called, 0}, {shc_divlu, divlu_called, 0}, {shc_modls, modls_called, 0}, {shc_modlu, modlu_called, 0},
#endif
    {NULL, NULL, 0},
};
#endif

/* ---- code pieces and table ------------------------------------------------ */

/* FNV-1a of the code bytes, one piece per 256-byte chunk. recomp_code_ok takes the maximum epoch over every
 * chunk of a range and watches its bytes per 32-byte line with a word filter (recomp.h). */
typedef struct DvPiece { u32 lo, bytes, hash; } DvPiece;

static const DvPiece k_pieces[] = {
    /* [0x8C10C99C, 0x8C10CC78) */
    {0x8C10C99Cu, 0x064u, 0xD0AB8338u},
    {0x8C10CA00u, 0x100u, 0x113ACD01u},
    {0x8C10CB00u, 0x100u, 0x39D0EDE7u},
    {0x8C10CC00u, 0x078u, 0x94E2646Eu},
};
#define DV_NPIECES (sizeof(k_pieces) / sizeof(k_pieces[0]))
static u32 g_piece_epoch[DV_NPIECES];
static u8 g_piece_ok[DV_NPIECES];

typedef struct DvEntry {
    u32 pc;
    u32 lo, hi;     /* code bytes the block depends on: [lo, hi) */
    RecompFn fn;
} DvEntry;

static const DvEntry k_entries[] = {
    {DV_DIVLS, 0x8C10C99Cu, 0x8C10CA50u, shc_divls},
    {DV_DIVLU, 0x8C10CA50u, 0x8C10CAF8u, shc_divlu},
    {DV_MODLS, 0x8C10CAF8u, 0x8C10CBC0u, shc_modls},
    {DV_MODLU, 0x8C10CBC0u, 0x8C10CC78u, shc_modlu},
};
#define DV_NENTRIES (sizeof(k_entries) / sizeof(k_entries[0]))

/* Every piece overlapping [lo, hi) still has its recorded hash. */
static int dv_code_ok(u32 lo, u32 hi) {
    for (unsigned i = 0; i < DV_NPIECES; i++) {
        const DvPiece *p = &k_pieces[i];
        if (p->lo >= hi || p->lo + p->bytes <= lo) continue;
        if (!recomp_code_ok(p->lo, p->bytes, p->hash, &g_piece_epoch[i], &g_piece_ok[i])) return 0;
    }
    return 1;
}

int shcdiv_native_lookup(u32 pc, RecompFront *fe) {
    if (!g_native_enabled) return 0;
    if (pc - 0x8C10C99Cu >= 0x2DCu) return 0;  /* the helpers' range */
    for (unsigned i = 0; i < DV_NENTRIES; i++) {
        const DvEntry *e = &k_entries[i];
        if (e->pc != pc) continue;
        if (!dv_code_ok(e->lo, e->hi)) return 0;
        fe->n = 1;  /* the block checks the slice itself */
        fe->fn = e->fn;
        return 1;
    }
    return 0;
}

/* ---- host self-test --------------------------------------------------------- */

#ifdef NATIVE_SELFTEST
#include <stdio.h>
#include <stdlib.h>

static struct { DvCore fn; const char *name; u32 calls, checks, fails, skips; u64 insns; } g_st[8];
static int g_st_n;
static u32 g_st_every = 4096, g_st_first = 256;
static u8 *g_st_ram0, *g_st_ram1;
static u32 g_st_reported;

static void st_report(void) {
    for (int k = 0; k < g_st_n; k++)
        printf("selftest %-16s calls %10u insns %12llu checks %7u fails %u skips %u\n", g_st[k].name,
               (unsigned)g_st[k].calls, (unsigned long long)g_st[k].insns, (unsigned)g_st[k].checks, (unsigned)g_st[k].fails,
               (unsigned)g_st[k].skips);
}

#define ST_CMP(field) do { if (a->field != b->field) { if (g_st_reported < 40) printf("  %s: native %08X interp %08X\n", #field, (unsigned)a->field, (unsigned)b->field); bad = 1; } } while (0)

static int st_compare(const Sh4 *a, const Sh4 *b) {
    int bad = 0;
    for (int i = 0; i < 16; i++) ST_CMP(r[i]);
    for (int i = 0; i < 8; i++) ST_CMP(r_bank[i]);
    ST_CMP(sr); ST_CMP(gbr); ST_CMP(vbr); ST_CMP(ssr); ST_CMP(spc); ST_CMP(sgr); ST_CMP(dbr);
    ST_CMP(mach); ST_CMP(macl); ST_CMP(pr); ST_CMP(pc); ST_CMP(fpscr); ST_CMP(fpul);
    for (int i = 0; i < 16; i++) ST_CMP(fr[i]);
    for (int i = 0; i < 16; i++) ST_CMP(xf[i]);
    ST_CMP(slice_left);
    ST_CMP(stop); ST_CMP(sleeping);
    return bad;
}

/* The blocks call no idle_check, so the detector's state may differ from the interpreter's without any effect
 * (every helper stores its scratch registers, so the next check resets the state anyway: c->mem_stores moved);
 * only its exits count. */
static int st_idle_exits_cmp(u64 a, u64 b) {
    if (a != b && g_st_reported < 40)
        printf("  idle detector: native exits %llu, interp exits %llu\n", (unsigned long long)a, (unsigned long long)b);
    return a != b;
}

static void dv_selftest(Sh4 *c, DvCore core, const char *name) {
    int k;
    for (k = 0; k < g_st_n && g_st[k].fn != core; k++) {}
    if (k == g_st_n) {
        if (!g_st_ram0) {
            g_st_ram0 = (u8 *)malloc(RAM_SIZE);
            g_st_ram1 = (u8 *)malloc(RAM_SIZE);
            if (getenv("SA_DV_EVERY")) g_st_every = (u32)atoi(getenv("SA_DV_EVERY"));
            if (getenv("SA_DV_FIRST")) g_st_first = (u32)atoi(getenv("SA_DV_FIRST"));
            atexit(st_report);
        }
        g_st[k].fn = core;
        g_st[k].name = name;
        g_st_n++;
    }
    u32 n = g_st[k].calls++;
    if (!(n < g_st_first || n % g_st_every == 0)) {
        const s32 before = c->slice_left;
        core(c);
        g_st[k].insns += (u64)(before - c->slice_left);
        return;
    }
    const Sh4 c0 = *c;
    u32 sq0[16], sq1[16];
    memcpy(sq0, g_sq, sizeof(sq0));
    memcpy(g_st_ram0, g_ram_arr, RAM_SIZE);
    const u32 gen0 = c->code_gen;
    const int irq0 = c->irq_dirty;
    const u32 it0 = c->idle_target, is0 = c->idle_stores, ip0 = c->idle_passes, ms0 = c->mem_stores;
    const int iv0 = c->idle_valid;
    const u64 ix0 = c->idle_exits;
    u32 isnap0[IDLE_WORDS];
    memcpy(isnap0, c->idle_snap, sizeof(isnap0));
    const u32 steps0 = g_st_steps;
    core(c);
    const Sh4 c1 = *c;
    const int irq1 = c->irq_dirty;
    /* A change of c->irq_dirty may come from hardware an interpreted instruction touched (it cannot be
     * replayed), or only from a stop with no interpreted instruction: such a call is checked too. */
    const int stop_only = c1.stop && g_st_steps == steps0;
    if (c->code_gen != gen0 || (irq1 != irq0 && !stop_only)) { g_st[k].skips++; return; } /* cannot replay that */
    const u64 exits1 = c->idle_exits;
    memcpy(sq1, g_sq, sizeof(sq1));
    memcpy(g_st_ram1, g_ram_arr, RAM_SIZE);
    const s32 ran = c0.slice_left - c1.slice_left;
    g_st[k].insns += (u64)ran;
    /* the reference: the interpreter from the same state, for as many instructions */
    *c = c0;
    memcpy(g_sq, sq0, sizeof(sq0));
    memcpy(g_ram_arr, g_st_ram0, RAM_SIZE);
    c->idle_target = it0;
    c->idle_stores = is0;
    c->idle_passes = ip0;
    c->idle_valid = iv0;
    c->mem_stores = ms0;
    c->idle_exits = ix0;
    memcpy(c->idle_snap, isnap0, sizeof(isnap0));
    c->irq_dirty = irq0;
    while (c0.slice_left - c->slice_left < ran && !c->stop) dv_step(c);
    g_st[k].checks++;
    int bad = st_compare(&c1, c);
    bad |= st_idle_exits_cmp(exits1, c->idle_exits);
    if (c->irq_dirty != irq1) {
        bad = 1;
        if (g_st_reported < 40) printf("  c->irq_dirty: native %d interp %d\n", irq1, (int)c->irq_dirty);
    }
    if (memcmp(sq1, g_sq, sizeof(sq1))) {
        bad = 1;
        if (g_st_reported < 40) printf("  store queues differ\n");
    }
    if (memcmp(g_st_ram1, g_ram_arr, RAM_SIZE)) {
        bad = 1;
        if (g_st_reported < 40)
            for (u32 i = 0, shown = 0; i < RAM_SIZE && shown < 8; i++)
                if (g_st_ram1[i] != g_ram_arr[i]) {
                    printf("  RAM %08X: native %02X interp %02X\n", (unsigned)(0x8C000000u + i), g_st_ram1[i], g_ram_arr[i]);
                    shown++;
                }
    }
    if (bad) {
        g_st[k].fails++;
        if (g_st_reported++ < 40)
            printf("selftest MISMATCH %s at %08X (call %u, %d insns)\n", name, (unsigned)c0.pc, (unsigned)n, (int)ran);
        fflush(stdout);
    }
    /* continue from the interpreter's state */
}
#endif /* NATIVE_SELFTEST */

#endif /* NO_NATIVE_SHCDIV */
