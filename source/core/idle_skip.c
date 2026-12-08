/* Exact skip of idle polling passes (docs/design/idle-skip.md "Idle-pass skip").
 *
 * The CRI movie framework runs a decoder thread that calls its server
 * (0x8CECF91C) in an endless loop. While the decoder waits for the audio
 * clock, a whole pass (about 5,470 instructions: timer reads, the 32-slot
 * handle walk, about 675 stores that rewrite the values already there) leaves
 * RAM and every CPU register exactly as it found them, for up to ~280 passes
 * in a row, until an interrupt changes something. The idle detector
 * (sh4_ops.h) cannot see it: every pass stores, and a pass is most of a
 * scanline, so it never repeats inside one slice.
 *
 * Why skipping such passes is exact. A pass from head P with CPU state S and
 * RAM R reads only RAM, its own registers and (here) the counter of a stopped
 * timer channel, which only a guest write changes. If one such pass, run in
 * the observing interpreter below, ends at P in state S with every byte it
 * stored back at its old value, no interrupt taken, no HLE call, no hardware
 * access and no store-queue use, then the next pass starts from the same
 * inputs and does the same again. Nothing outside the guest changes those
 * inputs before an interrupt is accepted (every DMA copies when the guest
 * writes its start register; line starts and ends only raise interrupts,
 * count running timers and run the sound side), so every following pass is
 * the same no-op until then. The passes form a periodic instruction stream
 * of period L, the pass length, and the CPU state at any point is the state
 * at offset q of one pass, q = elapsed instructions mod L (with one
 * adjustment: when a slice ends on a delayed branch its slot runs too, as
 * the interpreter does, so slice ends never split a branch from its slot;
 * the pass's slot offsets are recorded).
 *
 * Mechanism. recomp_lookup_slow gives the head P an entry of cost 1 whose
 * function (is_wrap) sees every arrival at P (blocks chain into it through
 * the front cache, the dispatcher finds it there, the interpreter loop asks
 * the front cache first). An arrival after a short pass that began in the
 * same CPU state, with no interrupt or HLE call in between, starts a
 * verification: the next pass runs in a copy of the interpreter whose
 * memory accessors observe (stores save each touched 32-byte line once,
 * slow reads are checked, slow stores, store-queue stores and flushes,
 * traps, HLE, stops and accepted interrupts fail it). It executes exactly
 * what the interpreter executes; failing only stops the observation. At the
 * next arrival the pass is certified if the saved lines equal RAM and CPU
 * state, store queues, idle-detector state (the store counter normalised to
 * "stores since the last reset or not"), TSTR and code_gen equal their
 * start values. Then skip mode: the rest of the slice and every following
 * slice are counted as executed without running anything (sh4_run), the
 * position q advancing, until at a slice start an interrupt is pending (the
 * side-effect-free intc_pending; irq_dirty is what says something may have
 * changed) or the field ends (dc_run_frame). Then sh4_materialize runs q
 * instructions from P with the normal engines, interrupts held (they ran
 * before what is now pending was raised) and not counted again, and
 * execution continues normally, so the interrupt is taken where it would
 * have been. Within a field the certificate stays valid while no interrupt
 * has been accepted, so the next arrival at P in state S skips again without
 * a new verification; the field end drops it (idle_skip_field_end), as does
 * idle_skip_reset after a host write to guest RAM.
 *
 * -DNO_IDLE_SKIP leaves it out; SA_NO_IDLE_SKIP=1 (host) turns it off;
 * -DIDLE_SKIP_TEST adds a deterministic RNG that declines skips, ends skip
 * mode at random slice starts (materialising at random q), drops
 * certificates and starts verifications of arbitrary passes.
 */
#include "core/idle_skip.h"
#include "core/hw/mem.h"
#include "core/hw/dc_hw.h"
#include "core/natives/ninja_native.h" /* recomp_code_ok */
#include "core/fast/fast.h"            /* fast_probe_head (the fast runtime's probe) */
extern int g_sr_unmasked;              /* sh4.c (put back after a probe) */

#include <stdlib.h>

int g_is_mode, g_is_hold;
u32 g_is_accepts, g_is_hle;
int g_is_enabled = 1;
s32 g_sh4_slice;
IdleSkipStats g_is_stats;

#ifndef NO_IDLE_SKIP

#define IS_MAX_PASS 8192 /* longest pass verified, in instructions */
#define IS_LINES 1024    /* distinct 32-byte lines a verified pass may store into */
#define IS_BACKOFF 64    /* arrivals without a new verification after a failed one (or until an interrupt) */

/* ---- observing memory accessors (verification interpreter) ------------------ */

static int g_v_fail; /* first failure of the pass being verified: IS_REJ_* + 1, 0 = none */
static u32 g_v_tstr; /* TSTR when it started */
static u32 g_vl_key[IS_LINES * 2]; /* open addressing: line index + 1 */
static u32 g_vl_line[IS_LINES];
static u8 g_vl_data[IS_LINES][32]; /* each line's bytes before the pass's first store into it */
static u32 g_vl_n;

static inline void v_fail(int r) {
    if (!g_v_fail) g_v_fail = r + 1;
}

static void v_line(u32 l) {
    u32 h = (l * 2654435761u) >> (32 - 11); /* 11 bits: IS_LINES * 2 slots */
    for (;;) {
        u32 k = g_vl_key[h];
        if (k == l + 1) return;
        if (!k) break;
        h = (h + 1) & (IS_LINES * 2 - 1);
    }
    if (g_vl_n >= IS_LINES) { v_fail(IS_REJ_LINES); return; }
    g_vl_key[h] = l + 1;
    g_vl_line[g_vl_n] = l;
    memcpy(g_vl_data[g_vl_n], g_ram_arr + (l << 5), 32);
    g_vl_n++;
}

/* the fast runtime's probe (idle_probe_pass): set for its one slice. In a probe nothing may change outside the CPU
 * and the saved lines (it is rolled back): an access the certificate refuses does not happen at all. */
static int g_is_probe, g_probe_r;

/* Before a store of `size` bytes at a: main RAM saves the touched lines,
 * anything else fails the pass (the store itself still happens, through the
 * normal accessor; in a probe it does not, nor a store to a watched code line
 * or to a line that could not be saved). Returns 1 when the store happens. */
static int v_store(u32 a, u32 size) {
    if (LIKELY(MEM_RAM(a))) {
        if (UNLIKELY(g_is_probe) && !MEM_STORE_FAST(a)) { v_fail(IS_REJ_CODE); return 0; }
        u32 off = a & (RAM_SIZE - 1), last = (off + size - 1) & (RAM_SIZE - 1);
        v_line(off >> 5);
        if ((last >> 5) != (off >> 5)) v_line(last >> 5);
        return !(g_is_probe && g_v_fail);
    }
    v_fail((a >> 26) == (0xE0000000u >> 26) ? IS_REJ_SQ : IS_REJ_SLOW_STORE);
    return !g_is_probe;
}

/* A read outside main RAM: only TSTR (part of the certificate) and the
 * counter of a stopped TMU channel (only a guest write changes it) keep the
 * pass's inputs fixed. Same decode as area_read: P4, or its area-7 mirror.
 * Returns 1 when the read happens (in a probe a refused read does not: it
 * reads 0, and the probe is rolled back). */
static int v_slow_read(u32 a) {
    u32 p = a & 0x1FFFFFFFu;
    u32 x = a >= 0xE0000000u ? a : p >= 0x1C000000u ? (p | 0xE0000000u) : 0;
    if (x >= 0xFF000000u) {
        u32 r = x & 0xFFFFFFFCu;
        if (r == 0xFFD80004u) return 1;
        for (u32 n = 0; n < 3; n++)
            if (r == 0xFFD8000Cu + 12u * n && !((g_v_tstr >> n) & 1)) return 1;
    }
    v_fail(IS_REJ_SLOW_READ);
    return !g_is_probe;
}

static inline u8 vr8(u32 a) {
    if (LIKELY(MEM_RAM(a))) return *MEM_RAM_PTR(a);
    return v_slow_read(a) ? mem_read8_slow(a) : 0;
}
static inline u16 vr16(u32 a) {
    if (LIKELY(MEM_RAM(a))) { u16 v; memcpy(&v, MEM_RAM_PTR(a), 2); return v; }
    return v_slow_read(a) ? mem_read16_slow(a) : 0;
}
static inline u32 vr32(u32 a) {
    if (LIKELY(MEM_RAM(a))) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }
    return v_slow_read(a) ? mem_read32_slow(a) : 0;
}
/* the handlers' counted stores (sh4_ops.h sh4_write8 etc.), observed */
static inline void vw8(Sh4 *c, u32 a, u8 v) { int ok = v_store(a, 1); c->mem_stores++; if (ok) (void)mem_w8(a, v); }
static inline void vw16(Sh4 *c, u32 a, u16 v) { int ok = v_store(a, 2); c->mem_stores++; if (ok) (void)mem_w16(a, v); }
static inline void vw32(Sh4 *c, u32 a, u32 v) { int ok = v_store(a, 4); c->mem_stores++; if (ok) (void)mem_w32(a, v); }
static inline u16 vfetch16(u32 a) {
    if (UNLIKELY((a & 0x1C000000u) != 0x0C000000u)) v_fail(IS_REJ_FETCH);
    return mem_fetch16(a);
}
static void vsq_flush(u32 a) {
    v_fail(IS_REJ_SQ);
    if (!g_is_probe) mem_sq_flush(a);
}

/* The handlers of sh4_ops.h once more, with the accessors above; the delay
 * slot (exec_slot) dispatches through this table too. */
#define mem_read8 vr8
#define mem_read16 vr16
#define mem_read32 vr32
#define mem_write8c(c, a, v) vw8(c, a, v)
#define mem_write16c(c, a, v) vw16(c, a, v)
#define mem_write32c(c, a, v) vw32(c, a, v)
#define mem_fetch16 vfetch16
#define mem_sq_flush vsq_flush
#define g_ops (*g_is_vops)
#include "core/sh4_optable.h"
#undef mem_read8
#undef mem_read16
#undef mem_read32
#undef mem_write8c
#undef mem_write16c
#undef mem_write32c
#undef mem_fetch16
#undef mem_sq_flush
#undef g_ops

OpFn (*g_is_vops)[65536];
extern OpFn g_ops[65536]; /* the interpreter's own table (sh4.c) */
/* only now (sh4_ops.h is in, g_ops declared): its helpers use the real
 * accessors and the interpreter's table */
#include "core/natives/native_common.h"

static void v_trapa(Sh4 *c, u16 op) {
    v_fail(IS_REJ_TRAP);
    op_trapa(c, op);
}

/* g_pats in reverse, so the first matching pattern wins as in sh4_init_tables;
 * each pattern's opcodes are enumerated over its free bits. */
static int vops_init(void) {
    if (g_is_vops) return 1;
    OpFn (*t)[65536] = (OpFn (*)[65536])malloc(sizeof(*t));
    if (!t) {
        dc_log("idle skip: no memory for the verification table: off\n");
        g_is_enabled = 0;
        return 0;
    }
    for (u32 op = 0; op < 65536; op++) (*t)[op] = op_illegal;
    for (size_t i = sizeof(g_pats) / sizeof(g_pats[0]); i-- > 0;) {
        u32 fr = (u32)(u16)~g_pats[i].mask, s = 0;
        if (g_pats[i].match & fr) continue; /* can never match */
        do {
            (*t)[g_pats[i].match | s] = g_pats[i].fn;
            s = (s - fr) & fr;
        } while (s);
    }
    for (u32 op = 0xC300; op <= 0xC3FF; op++) (*t)[op] = v_trapa;
    g_is_vops = t;
    return 1;
}

/* ---- state snapshots ------------------------------------------------------------ */

/* Every architectural register: r0-r15, the other bank, SR, GBR, VBR, SSR,
 * SPC, SGR, DBR, MACH, MACL, PR (contiguous in Sh4), FPSCR, FPUL, FR, XF
 * (contiguous), EXPEVT, INTEVT, TRA. PC is the head. */
typedef struct { u32 a[34], b[34], e[3]; } IsCpu;
_Static_assert(offsetof(Sh4, pr) - offsetof(Sh4, r) == 33 * 4, "Sh4 r..pr must be contiguous");
_Static_assert(offsetof(Sh4, xf) + 16 * 4 - offsetof(Sh4, fpscr) == 34 * 4, "Sh4 fpscr..xf must be contiguous");
_Static_assert(offsetof(Sh4, tra) - offsetof(Sh4, expevt) == 2 * 4, "Sh4 expevt..tra must be contiguous");

static inline void cpu_get(const Sh4 *c, IsCpu *s) {
    memcpy(s->a, c->r, sizeof s->a);
    memcpy(s->b, &c->fpscr, sizeof s->b);
    memcpy(s->e, &c->expevt, sizeof s->e);
}
/* c's registers equal snapshot s (the general registers first: they differ
 * soonest when they differ at all) */
static inline int cpu_eq(const Sh4 *c, const IsCpu *s) {
    return !memcmp(s->a, c->r, sizeof s->a) && !memcmp(s->b, &c->fpscr, sizeof s->b) &&
           !memcmp(s->e, &c->expevt, sizeof s->e);
}

/* Idle-detector state, normalised: only whether a store happened since its
 * last reset matters (idle_check compares the counters for equality), and
 * the counter itself is engine dependent (generated blocks count once). */
typedef struct { u32 target, valid, passes, eq, snap[IDLE_WORDS]; } IsIdle;
static inline void idle_get(const Sh4 *c, IsIdle *s) {
    s->target = c->idle_target;
    s->valid = (u32)c->idle_valid;
    s->passes = c->idle_passes;
    s->eq = c->idle_stores == c->mem_stores;
    memcpy(s->snap, c->idle_snap, sizeof s->snap);
}
static inline int idle_eq(const Sh4 *c, const IsIdle *s) {
    IsIdle n;
    idle_get(c, &n);
    return !memcmp(&n, s, sizeof n);
}

typedef struct {
    u32 pc, n, tstr, code_gen, accepts;
    IsCpu cpu;
    IsIdle idle;
    u32 sq[16];
    u8 slot[IS_MAX_PASS / 8 + 1]; /* bit o: offset o is a delay slot run with its branch */
} IsPass;

static IsPass g_v;          /* the pass being verified */
static IsPass g_cert;       /* the certified pass (n = its length L) */
static int g_cert_valid;
static u32 g_q;             /* skip mode: offset in the certified pass */
static struct { int valid; u64 t; u32 accepts, hle, code_gen; IsCpu cpu; } g_last; /* previous arrival */
static u32 g_backoff, g_backoff_accepts;

static inline int slot_at(const IsPass *p, u32 o) { return (p->slot[o >> 3] >> (o & 7)) & 1; }

/* Offset after a slice of `count` instructions starting at offset q of the
 * periodic pass stream: q + count, or one more when that lands on a delay
 * slot (the slice's last instruction was its branch, which runs the slot). */
static u32 pos_advance(u32 q, s32 count) {
    u32 L = g_cert.n, e = q + (u32)count;
    if (e >= L) {
        e -= L; /* a slice is about one pass: rarely a division */
        if (e >= L) e %= L;
    }
    if (slot_at(&g_cert, e)) e = e + 1 == L ? 0 : e + 1;
    return e;
}

static inline int irq_pending(const Sh4 *c) {
    u32 evt;
    if (c->sr & SR_BL) return 1; /* not the polling state: never skip under BL */
    return intc_pending(&evt) > 0;
}

#ifdef IDLE_SKIP_TEST
static u32 g_test_rng = 0x2545F491u;
static int test_roll(u32 one_in) {
    u32 r = g_test_rng;
    r ^= r << 13;
    r ^= r >> 17;
    r ^= r << 5;
    g_test_rng = r;
    return r % one_in == 0;
}
#define TEST_ROLL(n) test_roll(n)
#else
#define TEST_ROLL(n) 0
#endif

/* ---- heads -------------------------------------------------------------------- */

typedef struct {
    u32 pc, lo, bytes, hash; /* FNV-1a of the code bytes lo..lo+bytes-1 */
    u32 epoch;
    u8 ok;
    u32 real_gen;            /* code_gen the real entry was looked up at (0 = never) */
    RecompFront real;        /* what recomp_lookup_slow gives pc without the hook */
} IsHead;

/* The CRI server (0x8CECF91C-0x8CECF9F1), the decoder thread's loop around
 * it (to 0x8CECFA15) and their literals (to 0x8CECFA67), movie overlay. */
static IsHead g_heads[] = {
    {.pc = 0x8CECF91Cu, .lo = 0x8CECF91Cu, .bytes = 0x14Cu, .hash = 0x095F5556u}, /* the rest 0 (real: NULL fn) */
};
#define IS_NHEADS (sizeof(g_heads) / sizeof(g_heads[0]))

static void is_wrap(Sh4 *c);

int idle_skip_is_head(u32 pc) {
    for (u32 i = 0; i < IS_NHEADS; i++)
        if (g_heads[i].pc == pc) return 1;
    return 0;
}

int idle_skip_lookup(u32 pc, RecompFront *fe) {
    if (!g_is_enabled) return 0;
    for (u32 i = 0; i < IS_NHEADS; i++) {
        IsHead *h = &g_heads[i];
        if (h->pc != pc) continue;
        if (!recomp_code_ok(h->lo, h->bytes, h->hash, &h->epoch, &h->ok) || !vops_init()) return 0;
        fe->n = 1; /* always fits: every arrival comes here */
        fe->fn = is_wrap;
        return 1;
    }
    return 0;
}

/* ---- verification --------------------------------------------------------------- */

#if !defined(__3DS__)
int g_is_probe_unsafe; /* host negative control only (idle_skip.h) */
#endif

static void v_end_fail(int r) {
    if (g_is_probe) { /* the probe's own result: no statistics, no back-off (those are the exact skip's) */
        g_is_mode = IS_OFF;
        g_probe_r = -(r + 1);
        return;
    }
    g_is_mode = IS_OFF;
    g_is_stats.rej[r]++;
    g_backoff = IS_BACKOFF;
    g_backoff_accepts = g_is_accepts;
}

static void v_start(const Sh4 *c) {
    g_v.pc = c->pc;
    g_v.n = 0;
    g_v.tstr = g_v_tstr = dc_tmu_tstr();
    g_v.code_gen = c->code_gen;
    g_v.accepts = g_is_accepts;
    cpu_get(c, &g_v.cpu);
    idle_get(c, &g_v.idle);
    memcpy(g_v.sq, g_sq, sizeof g_v.sq);
    memset(g_v.slot, 0, sizeof g_v.slot);
    memset(g_vl_key, 0, sizeof g_vl_key);
    g_vl_n = 0;
    g_v_fail = 0;
    g_is_mode = IS_VERIFY;
}

/* Skip mode from here: nothing may be pending (it would be taken now). */
static int skip_enter(Sh4 *c) {
    if (irq_pending(c)) { g_is_stats.rej[IS_REJ_PENDING]++; return 0; }
    s32 s = c->slice_left;
    g_q = pos_advance(0, s);
    g_is_stats.skipped += (u64)s;
    g_is_stats.entries++;
    c->slice_left = 0;
    c->irq_dirty = 0; /* what the dispatcher would do: nothing is pending */
    g_is_mode = IS_SKIP;
    return 1;
}

/* At P after a verified pass: certify it if it changed nothing. */
static void v_finish(Sh4 *c) {
    int r = -1;
    if (g_v_fail) r = g_v_fail - 1;
    else if (g_is_accepts != g_v.accepts) r = IS_REJ_IRQ;
    else if (c->code_gen != g_v.code_gen) r = IS_REJ_CODE;
    else if (!cpu_eq(c, &g_v.cpu)) r = IS_REJ_CPU;
    else if (!idle_eq(c, &g_v.idle) || memcmp(g_sq, g_v.sq, sizeof g_v.sq) || dc_tmu_tstr() != g_v.tstr) r = IS_REJ_IDLE;
    else
        for (u32 i = 0; i < g_vl_n; i++)
            if (memcmp(g_vl_data[i], g_ram_arr + (g_vl_line[i] << 5), 32)) { r = IS_REJ_RAM; break; }
    if (r >= 0) { v_end_fail(r); return; }
    g_cert = g_v;
    g_cert_valid = 1;
    g_is_mode = IS_OFF;
    g_is_stats.certified++;
    if (!TEST_ROLL(4)) skip_enter(c);
}

/* The probe at an arrival at P (not the first instruction): 1 = the probe ended (proven, or failed), 0 = go on.
 * The proof is v_finish's, with one difference: an arrival whose registers or stored lines differ from the start
 * (an inner loop through P, a pass that consumed a change) is not a failure, the observation goes on to the next
 * arrival within IS_MAX_PASS instructions. Whatever arrival matches proves the same thing: the instructions from
 * the start to it, run from this state, end in this state. */
static int probe_arrival(Sh4 *c) {
    if (g_is_accepts != g_v.accepts) { v_end_fail(IS_REJ_IRQ); return 1; }
    if (c->code_gen != g_v.code_gen) { v_end_fail(IS_REJ_CODE); return 1; }
    if (memcmp(g_sq, g_v.sq, sizeof g_v.sq) || dc_tmu_tstr() != g_v.tstr) { v_end_fail(IS_REJ_IDLE); return 1; }
#if !defined(__3DS__)
    if (g_is_probe_unsafe) { g_is_mode = IS_OFF; g_probe_r = 1; return 1; } /* the negative control: no state check */
#endif
    if (!cpu_eq(c, &g_v.cpu) || !idle_eq(c, &g_v.idle)) return 0;
    for (u32 i = 0; i < g_vl_n; i++)
        if (memcmp(g_vl_data[i], g_ram_arr + (g_vl_line[i] << 5), 32)) return 0;
    g_is_mode = IS_OFF;
    g_probe_r = 1;
    return 1;
}

/* The observing interpreter: the loop body of sh4_run's interpreter path,
 * until the slice ends, the pass returns to its head, or the observation
 * fails (the instruction that failed it has run, exactly as interpreted;
 * the normal loop simply continues). Checks that would change what the
 * interpreter does (HLE, a trap) fail before the instruction. */
void idle_verify_run(Sh4 *c) {
    if (g_is_accepts != g_v.accepts) {
        v_end_fail(IS_REJ_IRQ);
        if (g_is_probe) c->stop = 1; /* every way out of a probe stops sh4_run's loop (idle_probe_pass rolls back) */
        return;
    }
    u64 used_all = 0;
    while (c->slice_left > 0) {
        if (c->stop) { v_end_fail(IS_REJ_STOP); break; }
        u32 pc = c->pc;
        if (pc == g_v.pc && g_v.n) {
            if (!g_is_probe) { v_finish(c); break; }
            if (probe_arrival(c)) break;
        }
        if (g_v.n >= IS_MAX_PASS) { v_end_fail(IS_REJ_LONG); break; }
#if FAST_RT
        /* the probe never runs over a stop point of the fast runtime: there its own rules apply (fast_sync_hit) */
        if (UNLIKELY(g_is_probe) && fast_probe_head(pc)) {
            g_is_mode = IS_OFF;
            g_probe_r = -(IS_PROBE_HEAD + 1);
            break;
        }
#endif
        if (UNLIKELY((pc & 0xFFFFF000u) == 0x8C001000u) && g_hle_page[(pc & 0xFFF) >> 1]) { v_end_fail(IS_REJ_HLE); break; }
        if ((pc & 0x1C000000u) != 0x0C000000u) { v_end_fail(IS_REJ_FETCH); break; }
        u16 op = mem_fetch16(pc);
        if ((op & 0xFF00) == 0xC300) { v_end_fail(IS_REJ_TRAP); break; }
        s32 before = c->slice_left;
        c->cur_pc = pc;
        c->pc = pc + 2;
        (*g_is_vops)[op](c, op);
        c->slice_left--;
        u32 used = (u32)(before - c->slice_left); /* 2: a branch and its delay slot */
        if (used == 2 && g_v.n + 1 < IS_MAX_PASS) g_v.slot[(g_v.n + 1) >> 3] |= (u8)(1u << ((g_v.n + 1) & 7));
        g_v.n += used;
        used_all += used;
        if (UNLIKELY(c->irq_dirty)) {
            /* (a probe never asks: the fast runtime's interrupt rules have side effects; it is rolled back. A stop,
             * sh4_stop, sets irq_dirty too: named as the stop it is) */
            if (g_is_probe) { v_end_fail(c->stop ? IS_REJ_STOP : IS_REJ_IRQ); break; }
            c->irq_dirty = 0;
            if (sh4_check_interrupts(c)) { v_end_fail(IS_REJ_IRQ); break; }
        }
        if (UNLIKELY(g_v_fail)) { v_end_fail(g_v_fail - 1); break; }
        /* a stop (idle exit, illegal opcode, sleep) would end the slice early with
         * another alignment: never certify a pass that raised one */
        if (UNLIKELY(c->stop)) { v_end_fail(IS_REJ_STOP); break; }
    }
    if (UNLIKELY(g_is_probe)) {
        /* the probe ends with its observation (sh4_run's loop stops here; idle_probe_pass rolls everything back) */
        if (g_is_mode != IS_VERIFY) c->stop = 1;
        return;
    }
    g_is_stats.verify_insns += used_all;
}

int idle_probe_ready(void) { return vops_init(); }

/* The fast runtime's proof of a wait (idle_skip.h). The pass runs in the observing interpreter inside one slice of
 * sh4_run (its FPU set-up), then everything it changed is put back: the CPU structure, the stored lines (saved before
 * their first store), the unmask flag and the counters it moved. Nothing else can have changed: in a probe a store
 * outside plain main RAM, a refused read, a store-queue flush and an interrupt check do not happen, and HLE calls
 * and traps fail before they run. */
int idle_probe_pass(Sh4 *c) {
    if (g_is_mode != IS_OFF || c->irq_dirty || c->sleeping || !vops_init()) return -(IS_REJ_STOP + 1);
    static Sh4 save;
    save = *c;
    int unm = g_sr_unmasked;
    u32 accepts = g_is_accepts, hle = g_is_hle;
    s32 slice = g_sh4_slice;
    v_start(c);
    g_is_probe = 1;
    g_probe_r = 0;
    sh4_run(c, IS_MAX_PASS + 4); /* the observation ends inside it: back at P, a failure, or IS_MAX_PASS */
    if (g_is_mode == IS_VERIFY) { /* (cannot happen: the slice outlasts IS_MAX_PASS) */
        g_is_mode = IS_OFF;
        if (!g_probe_r) g_probe_r = -(IS_REJ_LONG + 1);
    }
    g_is_probe = 0;
    for (u32 i = g_vl_n; i-- > 0;) memcpy(g_ram_arr + (g_vl_line[i] << 5), g_vl_data[i], 32);
    *c = save;
    g_sr_unmasked = unm;
    g_is_accepts = accepts;
    g_is_hle = hle;
    g_sh4_slice = slice;
    return g_probe_r;
}

/* ---- skip mode ------------------------------------------------------------------ */

static void materialize(Sh4 *c, u32 *counter) {
    g_is_mode = IS_OFF;
    (*counter)++;
    g_is_stats.mats++;
    g_is_stats.mat_insns += g_q;
    sh4_materialize(c, (s32)g_q);
}

int idle_skip_slice(Sh4 *c, s32 count) {
    if (UNLIKELY(c->irq_dirty)) {
        if (irq_pending(c) || dc_tmu_tstr() != g_cert.tstr || c->code_gen != g_cert.code_gen) {
            materialize(c, &g_is_stats.mats_irq);
            return 0;
        }
        c->irq_dirty = 0; /* as sh4_run: nothing can be taken */
    }
    if (TEST_ROLL(8)) {
        materialize(c, &g_is_stats.mats_test);
        return 0;
    }
    g_q = pos_advance(g_q, count);
    g_is_stats.skipped += (u64)count;
    return 1;
}

void idle_skip_field_end(Sh4 *c) {
    if (g_is_mode == IS_SKIP) materialize(c, &g_is_stats.mats_field);
    /* RAM is never re-checked when a certificate is reused: drop it, so a host
     * write between fields (a warp poke, a state load) cannot meet a stale one.
     * Free in practice: every field starts with an accepted interrupt. */
    idle_skip_reset();
}

void idle_skip_reset(void) {
    /* Skip mode ends here: the CPU is brought to its place in the pass, as at
     * a field end (which has done so before it calls this; a reset inside a
     * field, between slices, gets the same). A verification in progress is
     * abandoned, counted as a rejection. Neither changes what runs next. */
    if (g_is_mode == IS_SKIP) materialize(&g_cpu, &g_is_stats.mats_reset);
    else if (g_is_mode == IS_VERIFY) {
        g_is_mode = IS_OFF;
        g_is_stats.rej[IS_REJ_RESET]++;
    }
    g_cert_valid = 0;
    g_last.valid = 0;
}

/* ---- arrivals at a head --------------------------------------------------------- */

/* Returns 1 when it used the slice (skip mode, or a verification ran). */
static int arrival(Sh4 *c) {
    g_is_stats.arrivals++;
    if (g_cert_valid) {
        if (g_cert.pc == c->pc && g_cert.accepts == g_is_accepts && g_cert.code_gen == c->code_gen &&
            g_cert.tstr == dc_tmu_tstr() && !TEST_ROLL(16)) {
            if (cpu_eq(c, &g_cert.cpu) && idle_eq(c, &g_cert.idle) && !memcmp(g_sq, g_cert.sq, sizeof g_sq)) {
                if (TEST_ROLL(4)) return 0;
                return skip_enter(c);
            }
            g_is_stats.breaks++; /* not expected while no interrupt was taken */
        }
        g_cert_valid = 0;
    }
    u64 t = c->cycles + (u64)(s64)(g_sh4_slice - c->slice_left);
    int clean = g_last.valid && t > g_last.t && t - g_last.t <= IS_MAX_PASS && g_last.accepts == g_is_accepts &&
                g_last.hle == g_is_hle && g_last.code_gen == c->code_gen && cpu_eq(c, &g_last.cpu);
    if (clean) g_is_stats.idle_run += t - g_last.t;
    g_last.valid = 1;
    g_last.t = t;
    g_last.accepts = g_is_accepts;
    g_last.hle = g_is_hle;
    g_last.code_gen = c->code_gen;
    if (!clean) cpu_get(c, &g_last.cpu); /* else it holds these values already */
    if (g_is_enabled < 0) return 0; /* counting only */
    if (g_backoff && g_backoff_accepts != g_is_accepts) g_backoff = 0;
    if (TEST_ROLL(32)) clean = 1, g_backoff = 0;
    if (g_backoff) { g_backoff--; return 0; }
    if (!clean) return 0;
    s32 before = c->slice_left;
    v_start(c);
    g_is_stats.verifies++; /* the exact skip's verifications (a probe's v_start is not one) */
    idle_verify_run(c);
    return c->slice_left != before;
}

static void is_wrap(Sh4 *c) {
    IsHead *h = &g_heads[0];
    for (u32 i = 1; i < IS_NHEADS && h->pc != c->pc; i++) h = &g_heads[i];
    if (LIKELY(!g_is_hold) && g_is_mode == IS_OFF) {
        s32 before = c->slice_left;
        if (arrival(c)) {
            /* the dispatcher counts what this entry used as block instructions (host statistics) */
            g_recomp_stats.insns -= (u64)(before - c->slice_left);
            return;
        }
    }
    /* the block the dispatcher would run here without the hook */
    if (h->real_gen != c->code_gen) {
        recomp_lookup_real(c->pc, &h->real);
        h->real_gen = c->code_gen;
    }
    if (h->real.n <= c->slice_left) { RecompFn f = h->real.fn; WH_SET(c, WH_GET(&h->real)); RECOMP_MUSTTAIL return f(c); }
    const RecompFront *fit = recomp_lookup_fit(c->pc, c->slice_left);
    if (fit) { RecompFn f = fit->fn; WH_SET(c, WH_GET(fit)); RECOMP_MUSTTAIL return f(c); }
    WH_SET(c, WH_INT);
    sh4_step1(c); /* (a head is never an HLE address) */
}

const char *idle_skip_reason(int r) {
    static const char *const names[IS_REJ_N] = {"irq", "hle", "stop", "trap", "long", "slowread", "slowstore", "sq",
                                                "lines", "fetch", "ram", "cpu", "idle", "code", "pending", "reset"};
    return r >= 0 && r < IS_REJ_N ? names[r] : r == IS_PROBE_HEAD ? "head" : "?";
}

#else /* NO_IDLE_SKIP */

int idle_skip_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; return 0; }
int idle_skip_slice(Sh4 *c, s32 count) { (void)c; (void)count; return 0; }
void idle_verify_run(Sh4 *c) { (void)c; }
void idle_skip_field_end(Sh4 *c) { (void)c; }
void idle_skip_reset(void) {}
const char *idle_skip_reason(int r) { (void)r; return "?"; }
int idle_probe_pass(Sh4 *c) { (void)c; return -(IS_REJ_STOP + 1); }
int idle_probe_ready(void) { return 0; }
#if !defined(__3DS__)
int g_is_probe_unsafe;
#endif

#endif
