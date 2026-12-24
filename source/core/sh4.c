/* SH-4 (SH7091) interpreter core.
 *
 * Table driven: every 16-bit opcode maps to a handler. Delayed branches run
 * their slot instruction inline. FPU arithmetic runs on the host FPU, which
 * follows the guest's rounding mode while guest code runs (see "host FPU
 * rounding" below). Denormal flushing is left to the host FPU: the 3DS VFP
 * runs in flush-to-zero mode and the host runner sets FTZ/DAZ by default,
 * as FPSCR.DN = 1 (the game's setting) asks for.
 */
#include "core/sh4.h"
#include "core/hw/mem.h"
#include "core/sh4_ops.h"
#include "core/recomp.h"
#include "core/idle_skip.h"
#include "core/fast/fast.h"
#include "core/natives/movie_native.h"
#include "core/natives/ninja_native.h" /* g_native_insns */
#ifdef SA_INTERP_PROFILE
#include "core/iprof.h"
#endif
#ifndef __3DS__
#include "core/fast/irqsync.h"
#endif

#include <math.h>

#if defined(__arm__)
/* VFP FPSCR: RMode is bits 23:22 (11 = toward zero). The SH-4 thread runs
 * with libctru's 0x03000000 (flush-to-zero, default NaN, nearest); only the
 * RMode bits change here. */
#define HOST_RC_MASK 0x00C00000u
static inline u32 host_fpcr_get(void) { u32 v; __asm__ volatile("vmrs %0, fpscr" : "=r"(v)); return v; }
static inline void host_fpcr_set(u32 v) { __asm__ volatile("vmsr fpscr, %0" : : "r"(v) : "memory"); }
#elif defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
/* SSE MXCSR: RC is bits 14:13 (11 = toward zero); FTZ/DAZ are kept. */
#include <xmmintrin.h>
#define HOST_RC_MASK 0x00006000u
static inline u32 host_fpcr_get(void) { return _mm_getcsr(); }
static inline void host_fpcr_set(u32 v) { _mm_setcsr(v); }
#else
#error "sh4.c: no host FPU rounding-mode control for this target"
#endif

/* irq_dirty starts at 1 (the invariant, sh4.h: any direct write to SR or interrupt-source state sets
 * it); the idle detector starts with no loop. */
Sh4 g_cpu = {.irq_dirty = 1, .idle_target = 0xFFFFFFFFu};
#if FAST_RT
/* an SR write lowered IMASK or cleared BL: the fast runtime (fast.h) takes pending interrupts there */
int g_sr_unmasked;
#endif

OpFn g_ops[65536];
void (*g_sh4_block_hook)(u32 pc);
#ifndef __3DS__
u32 *g_interp_hist; /* host profiling: interpreted instructions per 256-byte PC bucket, [0x10000..] = budget misses */
#endif
int g_illegal_logs;
u32 g_illegal_out; /* illegal instructions met outside main RAM (sh4.h cpu_lost_field) */
static u32 g_lost_seen, g_lost_fields;

u32 cpu_lost_field(void) {
    u32 n = g_illegal_out - g_lost_seen;
    g_lost_seen = g_illegal_out;
    if (n < CPU_LOST_ILLEGAL) return 0;
    g_lost_fields++;
    return n;
}

u32 cpu_lost_fields(void) { return g_lost_fields; }

/* irq_dirty is set only when the write can make a pending interrupt
 * acceptable: it clears BL or lowers IMASK (sh4_check_interrupts needs BL = 0
 * and a level above IMASK). Any other SR write (a bank switch, a higher mask,
 * setting BL) leaves every interrupt that was not acceptable before still
 * not acceptable, and every other source of a newly acceptable interrupt
 * (holly_raise*, TMU underflow, INTC/IML/IST register writes, AICA through
 * take_irq_req) sets the flag itself, so `irq_dirty == 0` still means
 * nothing can be taken. Blocks then run on through `stc sr; and; ldc sr`
 * bank switches instead of leaving at every SR write. */
void sh4_set_sr(Sh4 *c, u32 v) {
    v &= SR_MASK;
    u32 old = c->sr;
    CS(cs_sr(old, v));
    int old_bank = (old & SR_MD) && (old & SR_RB);
    int new_bank = (v & SR_MD) && (v & SR_RB);
    if (old_bank != new_bank) swap_gpr_bank(c);
    c->sr = v;
    if (((old & SR_BL) && !(v & SR_BL)) || (v & SR_IMASK) < (old & SR_IMASK)) {
        c->irq_dirty = 1;
#if FAST_RT
        g_sr_unmasked = 1;
#endif
    }
}

/* ---- host FPU rounding --------------------------------------------------
 *
 * FPSCR.RM selects round to nearest (0) or toward zero (1; 2 and 3 are
 * reserved and treated as nearest). The game runs with RM = 1 nearly all the
 * time (the boot state is FPSCR 0x00040001), and about a quarter of its
 * single-precision results differ from round-to-nearest. Guest arithmetic is
 * done by the host FPU (interpreter, generated blocks and native blocks
 * alike), so the host's rounding mode follows FPSCR.RM while guest code runs:
 * it is set when sh4_run starts (which covers boot_apply_postpal_state and
 * any other direct write of c->fpscr) and whenever an instruction changes RM,
 * and put back to nearest when sh4_run returns. Host work inside sh4_run that
 * is not guest arithmetic brackets itself with sh4_fpu_host_begin/end
 * (ta_start_render: the renderer); the TA parser converts colours with
 * integer maths so it does not care. IEEE directed rounding is exact on both
 * hosts (SSE and VFP), so x86 and the 3DS round every add, multiply, divide,
 * square root and int->float / double->float conversion identically; ftrc
 * truncates in any mode, and fsca uses a table (sh4_ops.h).
 *
 * g_fpu_rz caches the host mode: only the SH-4 thread changes it, and nothing
 * else on that thread touches the rounding bits. */
static int g_fpu_in_run; /* inside sh4_run: the host FPU follows FPSCR.RM */
static int g_fpu_rz;     /* the host FPU currently rounds toward zero */

static inline void fpu_set_rz(int rz) {
    if (rz == g_fpu_rz) return;
    u32 v = host_fpcr_get() & ~HOST_RC_MASK;
#if defined(__arm__)
    /* FZ | DN, as FPSCR.DN = 1 asks for: libctru already starts every thread
     * with them (0x03000000), so this changes nothing there, but the guest's
     * results no longer depend on that. */
    v |= 0x03000000u;
#endif
    host_fpcr_set(rz ? v | HOST_RC_MASK : v);
    g_fpu_rz = rz;
}

static inline int fpscr_rz(u32 fpscr) { return (fpscr & FPSCR_RM) == 1; }

int sh4_fpu_host_begin(void) {
    int saved = g_fpu_rz;
    fpu_set_rz(0);
    return saved;
}

void sh4_fpu_host_end(int saved) { fpu_set_rz(saved); }

void sh4_set_fpscr(Sh4 *c, u32 v) {
    v &= FPSCR_MASK;
    CS(cs_fpscr(c->fpscr, v));
    if ((v ^ c->fpscr) & FPSCR_FR) {
        for (int i = 0; i < 16; i++) {
            u32 t = c->fr[i]; c->fr[i] = c->xf[i]; c->xf[i] = t;
        }
    }
    c->fpscr = v;
    if (g_fpu_in_run) fpu_set_rz(fpscr_rz(v));
}

/* ---- table construction ------------------------------------------------ */

#include "core/sh4_optable.h"

/* ---- FSCA table ------------------------------------------------------------
 *
 * g_fsca_sin[k] = sin(k * pi / 0x8000) for k = 0..0x4000 as float bits,
 * rounded to nearest. Computed in Q62 fixed point (1.0 = 2^62) with integer
 * arithmetic only: Taylor series of sin (k <= 0x2000) or of cos of the
 * complement (k > 0x2000), so the argument is at most pi/4 and the series
 * converges in about 10 terms; the truncation error stays below 2^-56, far
 * under the 2^-24 a float keeps. The libm sin/cos used before could differ
 * between the host's UCRT and the 3DS's newlib, and with the host FPU in the
 * guest's rounding mode. */
u32 g_fsca_sin[0x4001];

/* 64 x 64 -> 128-bit product, as two halves. */
static void mul64(u64 a, u64 b, u64 *hi, u64 *lo) {
    u64 a0 = (u32)a, a1 = a >> 32, b0 = (u32)b, b1 = b >> 32;
    u64 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    u64 mid = (p00 >> 32) + (u32)p01 + (u32)p10;
    *lo = (mid << 32) | (u32)p00;
    *hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

/* Q62 product (truncated), for values below 4. */
static u64 qmul(u64 a, u64 b) {
    u64 hi, lo;
    mul64(a, b, &hi, &lo);
    return (hi << 2) | (lo >> 62);
}

/* Q62 value in [0, 1] to float bits, rounded to nearest (ties to even). */
static u32 q62_to_f32(u64 v) {
    if (!v) return 0;
    int msb = 63 - __builtin_clzll(v);     /* value = v * 2^-62 */
    int sh = msb - 23;                      /* sin(pi / 0x8000) ~ 2^-13.3: msb >= 48 */
    u64 m = v >> sh, rem = v & ((1ull << sh) - 1), half = 1ull << (sh - 1);
    if (rem > half || (rem == half && (m & 1))) m++;
    if (m >> 24) { m >>= 1; msb++; }
    return ((u32)(msb - 62 + 127) << 23) | ((u32)m & 0x7FFFFFu);
}

static void fsca_init(void) {
    const u64 PI_Q62 = 0xC90FDAA22168C235ull; /* pi * 2^62, rounded */
    u64 rs[16], rc[16];                       /* 1 / ((2i+2)(2i+3)), 1 / ((2i+1)(2i+2)) in Q62 */
    for (u32 i = 0; i < 16; i++) {
        rs[i] = (1ull << 62) / ((2 * i + 2) * (2 * i + 3));
        rc[i] = (1ull << 62) / ((2 * i + 1) * (2 * i + 2));
    }
    for (u32 k = 0; k <= 0x4000; k++) {
        int use_cos = k > 0x2000;
        u32 j = use_cos ? 0x4000 - k : k;   /* angle j * pi / 0x8000 <= pi / 4 */
        u64 hi, lo;
        mul64(j, PI_Q62, &hi, &lo);
        u64 x = (hi << 49) | (lo >> 15), x2 = qmul(x, x);
        u64 term = use_cos ? 1ull << 62 : x, sum = term;
        for (u32 i = 0; i < 16 && term; i++) {
            term = qmul(qmul(term, x2), use_cos ? rc[i] : rs[i]);
            if (i & 1) sum += term; else sum -= term;
        }
        g_fsca_sin[k] = q62_to_f32(sum);
    }
}

/* The guest's fmac, fipr, ftrv and the natives' a*b+c round each product
 * and each sum, as the SH-4 and the 3DS's VFP (vmla is not fused) do. A
 * compiler allowed to contract a*b+c into one fused multiply-add (an FMA
 * target such as -march=haswell, without -ffp-contract=off) rounds once:
 * (1+2^-12)^2 - (1+2^-11) is then 2^-24 instead of 0, and results quietly
 * stop matching the 3DS and its recordings. */
static void fpu_contract_check(void) {
    static int logged;
    volatile float a = 1.0f + 0x1p-12f, b = -(1.0f + 0x1p-11f);
    float r = a * a + b;
    if (r != 0.0f && !logged) {
        logged = 1;
        dc_log("fpu: this build fuses a*b+c (FMA contraction): results will not match the 3DS; rebuild with -ffp-contract=off\n");
    }
}

/* N18 (sh4_ops.h ftrc_f32 / ftrc_val): on the 3DS the conversion is the VFP's vcvt plus a NaN fix; this checks
 * it against the written-out rule (ftrc_ref) at every boot, on the instruction itself, for about 25,000 inputs:
 * every exponent and sign with a dozen mantissas, 8,193 consecutive floats either side of +-2^31 (where the
 * saturation starts), the NaN payloads at both ends of the NaN range, and the double boundaries. The exhaustive
 * sweep of all 2^32 floats is tests/ftrc_check.c. On the host both sides are the same code. A mismatch is
 * logged (the first few) and counted; it cannot be repaired at run time, so the boot goes on. */
static int ftrc_selfcheck(void) {
    int bad = 0, n = 0;
#define FTRC_F(bits_) do { \
        u32 b_ = (bits_); f32 f_ = u2f(b_); \
        volatile u32 got_ = ftrc_f32(f_); u32 want_ = ftrc_ref((f64)f_); \
        if (got_ != want_) { if (bad++ < 4) dc_log("ftrc: f32 %08X gives %08X, expected %08X\n", (unsigned)b_, (unsigned)got_, (unsigned)want_); } \
        n++; } while (0)
    static const u32 mant[] = {0, 1, 2, 0x155555, 0x2AAAAA, 0x3FFFFF, 0x400000, 0x400001, 0x555555, 0x6AAAAA, 0x7FFFFD, 0x7FFFFE, 0x7FFFFF};
    for (u32 e = 0; e < 512; e++)
        for (u32 m = 0; m < sizeof mant / sizeof mant[0]; m++) FTRC_F((e << 23) | mant[m]);
    for (s32 d = -4096; d <= 4096; d++) { FTRC_F(0x4F000000u + (u32)d); FTRC_F(0xCF000000u + (u32)d); }
    for (u32 d = 1; d <= 255; d++) { FTRC_F(0x7F800000u + d); FTRC_F(0xFF800000u + d); FTRC_F(0x7FC00000u + d); FTRC_F(0xFFC00000u + d); }
    FTRC_F(0x7FFFFFFFu); FTRC_F(0xFFFFFFFFu);
#undef FTRC_F
    static const u64 dbl[] = {
        0x0000000000000000ull, 0x8000000000000000ull, 0x0000000000000001ull, 0x8000000000000001ull, 0x000FFFFFFFFFFFFFull,
        0x3FE0000000000000ull, 0xBFE0000000000000ull, 0x3FF0000000000000ull, 0xBFF0000000000000ull,
        0x41DFFFFFFFC00000ull, /* 2147483647.0 */ 0xC1DFFFFFFFC00000ull, 0x41DFFFFFFFE00000ull, /* 2147483647.5 */
        0x41DFFFFFFFBFFFFFull, /* just under 2147483647 */ 0x41E0000000000000ull, /* 2^31 */ 0xC1E0000000000000ull,
        0xC1E0000000200000ull, /* -2147483648.5 */ 0xC1E0000000100000ull, 0xC1DFFFFFFFE00000ull, /* -2147483647.5 */
        0x41E0000000000001ull, 0xC1E0000000000001ull, 0x41E0000000100000ull, 0x4200000000000000ull, 0xC200000000000000ull,
        0x7FE0000000000000ull, 0xFFE0000000000000ull, 0x7FF0000000000000ull, 0xFFF0000000000000ull,
        0x7FF0000000000001ull, 0xFFF0000000000001ull, 0x7FF8000000000000ull, 0xFFF8000000000000ull, 0x7FFFFFFFFFFFFFFFull};
    for (u32 i = 0; i < sizeof dbl / sizeof dbl[0]; i++) {
        f64 v = u2d(dbl[i]);
        volatile u32 got = ftrc_val(v);
        u32 want = ftrc_ref(v);
        if (got != want && bad++ < 4) dc_log("ftrc: f64 %016llX gives %08X, expected %08X\n", (unsigned long long)dbl[i], (unsigned)got, (unsigned)want);
        n++;
    }
    if (bad) dc_log("ftrc: self-check FAILED: %d of %d values differ from the rule (sh4_ops.h ftrc_ref)\n", bad, n);
    else dc_log("ftrc: self-check ok (%d values)\n", n);
    return bad;
}

void sh4_init_tables(void) {
    fpu_contract_check();
    ftrc_selfcheck();
    fsca_init();
    const size_t npat = sizeof(g_pats) / sizeof(g_pats[0]);
    /* An opcode takes the first pattern it matches: from the last pattern to the first, each writes its own opcodes (its match
     * and every value of its free bits), 65,000 writes in all instead of 9 million comparisons (about 0.1 s of a start). */
    for (u32 op = 0; op < 65536; op++) g_ops[op] = op_illegal;
    for (size_t i = npat; i-- > 0;) {
        const u32 free_bits = ~(u32)g_pats[i].mask & 0xFFFFu, match = g_pats[i].match;
        if (match & free_bits) continue; /* (matches nothing) */
        u32 b = 0;
        do { g_ops[match | b] = g_pats[i].fn; b = (b - free_bits) & free_bits; } while (b);
    }
#ifndef __3DS__
    for (u32 op = 0; op < 65536; op++) { /* the PC looks every opcode up as well */
        size_t i = 0;
        while (i < npat && (op & g_pats[i].mask) != g_pats[i].match) i++;
        if (g_ops[op] != (i < npat ? g_pats[i].fn : op_illegal)) { dc_log("sh4: the opcode table is wrong at %04X\n", (unsigned)op); abort(); }
    }
#endif
}

/* ---- interrupts and main loop ----------------------------------------- */

#if FAST_RT
/* The acceptance itself, without the exact engine's hooks (the fast runtime, fast.c, decides when). */
int sh4_take_interrupt(Sh4 *c) {
    if (c->sr & SR_BL) return 0;
    u32 evt = 0;
    int level = intc_pending(&evt);
    if (level <= (int)((c->sr & SR_IMASK) >> 4)) return 0;
    c->ssr = c->sr;
    c->spc = c->pc;
    c->sgr = c->r[15];
    c->intevt = evt;
    sh4_set_sr(c, c->sr | SR_MD | SR_RB | SR_BL);
    c->pc = c->vbr + 0x600;
    c->sleeping = 0;
    g_is_accepts++;
    CS(cs_irq(evt, c->spc));
    return 1;
}
#endif

int sh4_check_interrupts(Sh4 *c) {
#ifdef RECOMP_LINKS_ON
    /* every clear of c->irq_dirty comes here next: while the direct links are dead it is set again (recomp.c) */
    if (UNLIKELY(g_links_dead)) recomp_links_gate(c);
#endif
#if FAST_RT
    if (UNLIKELY(g_fast)) return fast_check_interrupts(c); /* the fast runtime's rules (fast.h) */
#endif
    if (c->sr & SR_BL) return 0;
#ifndef NO_IDLE_SKIP
    /* bringing the CPU to its place in skipped idle passes (idle_skip.c):
     * those instructions ran before anything pending now was raised */
    if (UNLIKELY(g_is_hold)) return 0;
#endif
#ifndef __3DS__
    /* U1 research mode (irqsync.h; host only, off by default): while an interrupt waits for a sync point,
     * only the sync-point test runs after each instruction */
    if (UNLIKELY(g_irq_sync) && irqsync_skip(c)) { c->irq_dirty = 1; return 0; }
#endif
    u32 evt = 0;
    int level = intc_pending(&evt);
#ifndef __3DS__
    if (UNLIKELY(g_irq_sync)) {
        if (level == 0) irqsync_none(); /* nothing pending: a deferral or a forced delivery is over */
        if (level <= (int)((c->sr & SR_IMASK) >> 4)) return 0;
        if (!irqsync_allow(c, evt)) { c->irq_dirty = 1; return 0; } /* deferred: checked again after the next instruction */
    }
#endif
    if (level <= (int)((c->sr & SR_IMASK) >> 4)) return 0;
    c->ssr = c->sr;
    c->spc = c->pc;
    c->sgr = c->r[15];
    c->intevt = evt;
    sh4_set_sr(c, c->sr | SR_MD | SR_RB | SR_BL);
    c->pc = c->vbr + 0x600;
    c->sleeping = 0;
    g_is_accepts++;
    CS(cs_irq(evt, c->spc));
    return 1;
}

/* Host profiling (SA_INTERP_DUMP): called before every interpreted
 * instruction with how the interpreter was reached (INTERP_CTX_*, sh4.h). */
void (*g_interp_hook)(u32 pc, int ctx);
#ifndef __3DS__
/* Host profiling (SA_BLKPROF, platform/host/main.c): called after every compiled block the dispatcher
 * ran (with -DRECOMP_NO_CHAIN that is every block): its PC, function and slice cost as the front cache
 * gave them, c->pc after it and the instructions it ran. NULL normally. */
void (*g_blk_prof_hook)(u32 pc, void *fn, s32 n, u32 next, s32 ran);
#endif
#ifdef __3DS__
#define PROF_CTX(x) ((void)0)
#else
#define PROF_CTX(x) (ctx = (x))
#endif

#ifdef __3DS__
/* Register saves of the generated code (mem.h "SA_GEN_CALL_USED", docs/design/register-saves.md). The 3DS compiles the
 * v2 and function-tier blocks with -fcall-used-r4 ... -fcall-used-r10: they keep nothing in r4-r10 for
 * their caller. The dispatcher's call below, and whole.c's, which does the same for a function that waits for a call to come
 * back, are the only non-tail calls of other code into a block (natives,
 * the idle-pass skip and the threaded tier's exit helpers reach blocks by tail calls only, and a block
 * reaches them by tail calls), so this stub saves r4-r10 once per dispatch instead of every block saving
 * what it uses on every run. 8 registers: the stack stays 8-byte aligned.
 * The gc_<helper> trampolines are the generated code's calls of the memory slow paths (mem.h MEM_CALL1/2:
 * arguments in r0-r1, the caller's lr in r3, the return address in lr). They align the stack for the
 * helper, which keeps r4-r11 (AAPCS), and return with the caller's lr put back. They live here, next to
 * the stub, so that generated objects built for them never link with a dispatcher that lacks the stub. */
#if !defined(__arm__) || defined(__thumb__)
#error "sh4.c: recomp_enter and the gc_ trampolines are ARM-state code"
#endif
#define GC_TRAMP(fn) \
    ".pushsection .text.gc_" #fn ",\"ax\",%progbits\n" \
    ".arm\n.align 2\n.global gc_" #fn "\n.type gc_" #fn ", %function\n" \
    "gc_" #fn ":\n" \
    "\tmov r2, sp\n" \
    "\tbic r12, r2, #7\n" \
    "\tmov sp, r12\n" \
    "\tpush {r2, r3, r12, lr}\n"   /* the old sp, the caller's lr, a pad, the return address */ \
    "\tbl " #fn "\n" \
    "\tpop {r2, r3, r12, lr}\n" \
    "\tmov sp, r2\n" \
    "\tmov r12, lr\n" \
    "\tmov lr, r3\n" \
    "\tbx r12\n" \
    ".size gc_" #fn ", .-gc_" #fn "\n" \
    ".popsection\n"
__asm__(
    ".pushsection .text.recomp_enter,\"ax\",%progbits\n"
    ".arm\n.align 2\n.global recomp_enter\n.type recomp_enter, %function\n"
    "recomp_enter:\n"                 /* r0 = c, r3 = the block */
    "\tpush {r4-r10, lr}\n"
    "\tblx r3\n"
    "\tpop {r4-r10, pc}\n"
    ".size recomp_enter, .-recomp_enter\n"
    ".popsection\n"
    GC_TRAMP(mem_read8_slow) GC_TRAMP(mem_read16_slow) GC_TRAMP(mem_read32_slow)
    GC_TRAMP(mem_w8_other) GC_TRAMP(mem_w16_other) GC_TRAMP(mem_w32_other)
    GC_TRAMP(mem_read8_nf) GC_TRAMP(mem_read16_nf) GC_TRAMP(mem_read32_nf)
    GC_TRAMP(mem_w8_nf) GC_TRAMP(mem_w16_nf) GC_TRAMP(mem_w32_nf));
#undef GC_TRAMP
/* The call as GCC sees a call (r0-r3, r12, lr, d0-d7, the flags and memory may change), with the block in
 * r3 as the plain `blx r3` had it: a C call of recomp_enter(c, fn) made GCC spill the dispatch loop's
 * counters around it. */
static inline __attribute__((always_inline)) void recomp_call(RecompFn fn, Sh4 *c) {
    register Sh4 *r0_ __asm__("r0") = c;
    register RecompFn r3_ __asm__("r3") = fn;
    __asm__ volatile("bl recomp_enter" : "+r"(r0_), "+r"(r3_) : : "r1", "r2", "r12", "lr", "cc", "memory",
                     "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7");
}
#define RECOMP_CALL(fn, c) recomp_call((fn), (c))
#else
#define RECOMP_CALL(fn, c) fn(c)
#endif

void sh4_run(Sh4 *c, s32 count) {
    /* Every budget the front cache is tested against (recomp_find,
     * recomp_next_ok) is c->slice_left, which starts here and only goes
     * down (blocks, natives and the interpreter subtract). Keeping it below
     * RECOMP_NONE makes `n <= slice_left` reject a "none" entry for any
     * caller, not just today's one-scanline slices. Once per slice, outside
     * the block chain. */
    if (UNLIKELY(count >= RECOMP_NONE)) count = RECOMP_NONE - 1;
#ifndef NO_IDLE_SKIP
    /* Skipping certified idle passes (idle_skip.c): the whole slice counts as
     * executed, unless an interrupt became pending, in which case the CPU was
     * just brought to its place in the pass and the slice runs normally. */
    if (UNLIKELY(g_is_mode == IS_SKIP) && (WH_SET(c, WH_IDLE), idle_skip_slice(c, count))) {
        WH_SET(c, WH_OTH);
        c->slice_left = 0;
        c->stop = 0;
        c->cycles += (u64)count;
        return;
    }
#endif
    c->slice_left = count;
    c->stop = 0;
    g_sh4_slice = count;
#ifndef __3DS__
    int ctx = INTERP_CTX_SLICE;
#endif
    if (c->irq_dirty) { c->irq_dirty = 0; if (sh4_check_interrupts(c)) PROF_CTX(INTERP_CTX_IRQ); }
    if (c->sleeping) { WH_SET(c, WH_OTH); c->cycles += (u64)count; c->slice_left = 0; return; }
    g_fpu_in_run = 1;
    fpu_set_rz(fpscr_rz(c->fpscr));
#ifndef NO_IDLE_SKIP
    if (UNLIKELY(g_is_mode == IS_VERIFY)) idle_verify_run(c); /* a verification pass goes on */
#endif
#ifdef SA_INTERP_PROFILE
    int ip_gap = 0; /* the profile (iprof.h): a block or an HLE call ran since the last interpreted instruction */
#define IP_GAP() (ip_gap = 1)
#else
#define IP_GAP() ((void)0)
#endif
    /* Fixed for the whole slice: only boot (recomp_init) and the host runner's start-up change them. */
    const int use_blocks = g_recomp_enabled && !g_sh4_block_hook;
    u32 block_insns = 0; /* instructions run in blocks this slice (host statistics), added once below */
    while (c->slice_left > 0 && !c->stop) {
        u32 pc = c->pc;
        if (use_blocks) {
            const RecompFront *b = recomp_find(pc, c->slice_left);
            if (b) {
                s32 before = c->slice_left;
#ifndef __3DS__
                RecompFn bfn = b->fn;
                s32 bn = b->n;
#endif
                WH_SET(c, WH_GET(b)); /* the kind of the block entered (where.h); chain exits set their own */
                RECOMP_CALL(b->fn, c); /* 3DS: through recomp_enter, which saves r4-r10 (above) */
#ifndef __3DS__
                if (UNLIKELY(g_blk_prof_hook != NULL)) g_blk_prof_hook(pc, (void *)bfn, bn, c->pc, before - c->slice_left);
#endif
                block_insns += (u32)(before - c->slice_left);
                if (UNLIKELY(c->irq_dirty)) {
                    c->irq_dirty = 0;
                    int acc = sh4_check_interrupts(c);
                    (void)acc;
                    PROF_CTX(acc ? INTERP_CTX_IRQ : c->pc == c->spc ? INTERP_CTX_RTE : INTERP_CTX_IRQEXIT);
                } else PROF_CTX(INTERP_CTX_BLOCK);
                IP_GAP();
                continue;
            }
        }
#if MOVIE_NATIVE_ON
        /* the interpreter-only engine takes MPV's picture call natively too (the recompiled one finds it in
         * recomp_lookup_slow): native movie decoding is not the game's arithmetic, so both must use it */
        else if (UNLIKELY(pc == 0x8CED7F2Cu) && movie_native_interp(c)) continue;
#endif
#if FAST_RT
        /* fast mode: the sync points (fast_sync.def) run here, never in compiled code (recomp.c refuses it); the
         * runtime decides whether the CPU stops before this instruction */
        if (UNLIKELY(g_fast) && fast_head_maybe(pc) && fast_sync_hit(c, pc)) break;
#endif
#ifndef __3DS__
        if (UNLIKELY(g_interp_hist != NULL)) {
            const RecompFront *r = g_recomp_enabled ? recomp_lookup_slow(pc) : NULL;
            g_interp_hist[((pc >> 8) & 0xFFFF) + (r ? 0x10000u : 0u)]++;
        }
        if (UNLIKELY(g_interp_hook != NULL)) g_interp_hook(pc, ctx);
        PROF_CTX(INTERP_CTX_INTERP);
#endif
        if (UNLIKELY((pc & 0xFFFFF000u) == 0x8C001000u) && g_hle_page[(pc & 0xFFF) >> 1]) {
            CS(cs_hle(pc));
            WH_SET(c, WH_OTH);
            if (hle_dispatch(c, pc)) { c->slice_left--; g_is_hle++; IP_GAP(); continue; }
        }
        WH_SET(c, WH_INT);
#ifdef SA_INTERP_PROFILE
        /* the interpreted-PC profile (iprof.h; host runners built with it): counts only; the gap flag is a local,
         * so the block path stores nothing */
        if (UNLIKELY(g_iprof != NULL)) {
            iprof_insn(g_iprof, pc, ip_gap);
            ip_gap = 0;
        }
#endif
        if (UNLIKELY(g_sh4_block_hook != NULL)) {
            /* Record jump targets, plus a fresh entry every 128 bytes of
             * straight-line code: trace snapshots are 256 bytes, so long
             * branch-free runs (FPU matrix code) would otherwise have no block. */
            static u32 next_seq, entry;
            if (pc != next_seq || pc - entry >= 128) { g_sh4_block_hook(pc); entry = pc; }
            next_seq = pc + 2;
        }
        u16 op = mem_fetch16(pc);
        c->cur_pc = pc;
        CS(cs_exec(pc));
        c->pc = pc + 2;
        g_ops[op](c, op);
        c->slice_left--;
        if (UNLIKELY(c->irq_dirty)) {
            c->irq_dirty = 0;
            if (sh4_check_interrupts(c)) PROF_CTX(INTERP_CTX_IRQ);
            else if (op == 0x002B) PROF_CTX(INTERP_CTX_RTE);
        }
    }
#ifdef SA_INTERP_PROFILE
    if (UNLIKELY(g_iprof != NULL) && ip_gap) g_iprof->next = 0xFFFFFFFFu; /* the slice ended after a block */
#endif
#undef IP_GAP
    WH_SET(c, WH_OTH);
    g_recomp_stats.insns += block_insns;
    g_native_insns += c->native_insns; /* the natives' count (ninja_native.h NATIVE_INSNS) */
    c->native_insns = 0;
    g_fpu_in_run = 0;
    fpu_set_rz(0);
    s32 done = count - (c->slice_left > 0 ? c->slice_left : 0);
    c->cycles += (u64)done;
}

#ifndef NO_IDLE_SKIP
/* Skip mode ends (idle_skip.c): the CPU is at the head of a certified pass,
 * q instructions behind where the passes it skipped would have brought it.
 * Run those q with the normal engines as one slice of q (q never splits a
 * branch from its delay slot, so exactly q run), with no interrupt accepted
 * (they ran before anything now pending was raised) and without counting
 * them again (the skipped slices were counted). c->irq_dirty is kept: a
 * pending interrupt is then taken at the first point the pass allows, as it
 * would have been. Called outside sh4_run or before its slice set-up. */
void sh4_materialize(Sh4 *c, s32 q) {
    if (q <= 0) return;
    int dirty = c->irq_dirty;
    u64 cycles = c->cycles;
    s32 slice = g_sh4_slice;
    c->irq_dirty = 0;
    g_is_hold = 1;
    sh4_run(c, q);
    g_is_hold = 0;
    if (UNLIKELY(c->slice_left != 0 || c->stop)) {
        static int logged;
        if (logged++ < 8) dc_log("idle skip: materialising %d instructions ended at %d left (stop %d), pc %08X\n", (int)q,
                                 (int)c->slice_left, c->stop, c->pc);
    }
    c->cycles = cycles;
    g_sh4_slice = slice;
    if (dirty) c->irq_dirty = 1;
}
#endif
