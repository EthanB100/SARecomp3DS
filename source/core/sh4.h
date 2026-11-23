#pragma once

#include "core/types.h"
#include "core/where.h"

/* The fast engine's untimed tables (docs/design/fast-generated-set.md): a build with -DSA_FAST_UNTIMED links the untimed set
 * (source/recomp_fast, tools/regen_tables.sh --untimed); with -DSA_FAST_SLICES too, that set keeps the slice
 * accounting (--untimed --slices: the fast runtime's budget yields). SA_UNTIMED_NOSLICE: the set without slices,
 * whose blocks, exit helpers and natives neither read nor need c->slice_left. */
#if defined(SA_FAST_UNTIMED) && !defined(SA_FAST_SLICES)
#define SA_UNTIMED_NOSLICE 1
#endif
#if defined(SA_FAST_SLICES) && !defined(SA_FAST_UNTIMED)
#error "SA_FAST_SLICES needs SA_FAST_UNTIMED (the untimed set with slices)"
#endif

/* SR bits */
#define SR_T   0x00000001u
#define SR_S   0x00000002u
#define SR_IMASK 0x000000F0u
#define SR_Q   0x00000100u
#define SR_M   0x00000200u
#define SR_FD  0x00008000u
#define SR_BL  0x10000000u
#define SR_RB  0x20000000u
#define SR_MD  0x40000000u
#define SR_MASK 0x700083F3u

/* FPSCR bits */
#define FPSCR_RM 0x00000003u
#define FPSCR_DN 0x00040000u
#define FPSCR_PR 0x00080000u
#define FPSCR_SZ 0x00100000u
#define FPSCR_FR 0x00200000u
#define FPSCR_MASK 0x003FFFFFu

/* Field order (docs/design/fixed-tables.md "Fixed tables and the CPU struct"). The generated blocks, the
 * natives and the chain test read and write a handful of fields on almost every block run; they sit in two
 * 32-byte lines (Sh4 is aligned to 32 bytes, so a line is a cache line on the 3DS: 32-byte lines, 16 KB L1D):
 *   bytes 128-159   sr, pr, pc, cur_pc, fpscr, fpul, fr[0], fr[1]
 *   bytes 320-351   slice_left, stop, (where), irq_dirty, mem_stores, code_gen, idle_target, idle_stores
 * The register file keeps the order that idle_skip.c snapshots with one memcpy per run (r first, pr last
 * of the 34 words r .. pr; fpscr .. xf; expevt .. tra: its _Static_asserts), and everything before
 * irq_dirty is SH-4 state that boot_apply_postpal_state (hle.c) clears with one memset up to it. The
 * asserts after the struct pin all of this. */
typedef struct __attribute__((aligned(32))) Sh4 {
    u32 r[16];
    u32 r_bank[8];      /* inactive bank of R0-R7 */
    u32 gbr, vbr, ssr, spc, sgr, dbr, mach, macl;
    u32 sr;
    u32 pr;             /* last of the 34 words r .. pr (idle_skip.c) */
    u32 pc;             /* address of the next instruction to fetch */
    u32 cur_pc;         /* address of the instruction currently executing */
    u32 fpscr, fpul;
    u32 fr[16];         /* current FP bank (FR0-FR15) */
    u32 xf[16];         /* other FP bank (XF0-XF15) */

    /* interrupt / exception bookkeeping */
    u32 expevt, intevt, tra;
    int in_delay_slot;
    int sleeping;

    /* execution accounting */
    u64 cycles;         /* total guest instructions executed */
    _Alignas(32) s32 slice_left; /* instructions remaining in the current slice */
    int stop;           /* aborts the current slice; set it only with sh4_stop() */
#ifdef SA_HWTEST
    volatile u32 where; /* hardware-test profiling marker (where.h): the kind of code running now. Not emulated state. */
#endif

    /* ---- Engine state reached through the CPU pointer (from irq_dirty on) ----
     * Not SH-4 state: dc_cpu_hash and the state lines leave it out, and
     * boot_apply_postpal_state (hle.c) clears only the fields above irq_dirty.
     * These were globals; the hot paths (generated blocks, natives, the
     * handlers) hold c, so a field here costs one load from c where a global
     * cost a literal-pool load of its address, then the load, and a literal
     * word in every function.
     * Rule: code that holds a CPU pointer reaches these fields through it
     * (c->irq_dirty), never through g_cpu. Generated blocks and natives
     * declare c restrict, and GCC may then reorder a g_cpu.x access against
     * a c->x one in the same function (after inlining too). Code without a
     * CPU pointer (hardware models, HLE, mem.c) uses g_cpu.
     * A call into such code (a store's slow path, mem_sq_flush) can change
     * c->code_gen, c->mem_stores and c->irq_dirty behind a restrict c. GCC
     * (3DS) treats every call as a barrier there. Clang (host runner) does
     * not always: clang 22 drops the reload of c->code_gen in
     * "gen = c->code_gen; f(a); if (c->code_gen != gen)" when f is not
     * passed c (checked; a volatile c->irq_dirty read before the
     * comparison, as in the natives' STOP_NOW, keeps it). In the natives and
     * the function tier the code_gen loads were the same with and without
     * restrict, function by function, on both compilers. New
     * code that compares c->code_gen (or c->mem_stores) after a call must be
     * checked the same way. */

    /* Non-zero when an interrupt may have become acceptable (and on every
     * stop); cleared only right before sh4_check_interrupts (sh4_run,
     * recomp_irq_taken), so 0 means nothing can be taken. Any direct write to
     * SR or to interrupt-source state must set it: sh4_set_sr does for SR, the
     * holly/TMU/INTC writers do for theirs, and a state restore
     * (boot_apply_postpal_state, any future reset or savestate load) sets it
     * outright. 1 at start (sh4.c). Was the global g_irq_dirty. */
    volatile int irq_dirty;
    /* Count of guest stores (any size, any area; generated blocks count once
     * per block): the idle-loop detector compares it. A counter, not a flag:
     * game_native2.c compares it arithmetically. Was g_mem_stores. */
    u32 mem_stores;
    /* The code watch's generation (recomp.h): bumped by every store into
     * watched code; natives and the function tier compare it. Was g_code_gen. */
    u32 code_gen;
    /* The idle-loop detector (sh4_ops.h idle_check); were g_idle_target,
     * g_idle_stores, g_idle_valid, g_idle_snap, g_idle_passes and
     * g_sh4_idle_exits. idle_target starts at 0xFFFFFFFF (sh4.c). The front
     * cache the chain test reads (recomp.h g_recomp_front) is not a field any
     * more: a fixed address on the 3DS (mem.h), a global on the host. */
#define IDLE_WORDS 22 /* r0-r15, sr, gbr, mach, macl, pr, fpul */
    u32 idle_target, idle_stores;
#ifdef SA_FAST_LINKS
    /* The return links (recomp.h RECOMP_RPOP): the slice a hit needs (RL_NEED; 0x7FFFFFFF =
     * the switch off, no hit). After idle_stores: in the play app the last word of the hot line (the hardware
     * test's line ends at idle_stores: it has where). */
    s32 rl_need;
#endif
    /* Guest instructions run by native blocks since sh4_run last folded them into g_native_insns (ninja_native.h
     * NATIVE_INSNS): one add through c instead of a literal load and a 64-bit add on a global. */
    u32 native_insns;
    int idle_valid;
    u32 idle_passes;
    u32 idle_snap[IDLE_WORDS];
    u64 idle_exits;     /* slices ended by the detector (statistics) */
#ifdef SA_FAST_LINKS
    /* The return links' cache (recomp.h RECOMP_RPUSH / RECOMP_RPOP): slot (pc >> 1) & 31 holds a return address a
     * call stored and its v2 block, a verified link target. 256 bytes on the 3DS, its own cache lines. */
    _Alignas(32) struct Sh4RetLink { u32 pc; void (*fn)(struct Sh4 *c); } rl[32];
#endif
} Sh4;

_Static_assert(offsetof(Sh4, sr) / 32 == offsetof(Sh4, pr) / 32 && offsetof(Sh4, pr) / 32 == offsetof(Sh4, pc) / 32 &&
               offsetof(Sh4, pc) / 32 == offsetof(Sh4, fpscr) / 32, "Sh4: sr, pr, pc and fpscr share one 32-byte line");
_Static_assert(offsetof(Sh4, slice_left) / 32 == offsetof(Sh4, idle_stores) / 32 &&
               offsetof(Sh4, slice_left) / 32 == offsetof(Sh4, irq_dirty) / 32 &&
               offsetof(Sh4, slice_left) / 32 == offsetof(Sh4, code_gen) / 32 &&
               offsetof(Sh4, stop) / 32 == offsetof(Sh4, mem_stores) / 32, "Sh4: the engine's hot fields share one 32-byte line");
_Static_assert(offsetof(Sh4, pr) - offsetof(Sh4, r) == 33 * 4 && offsetof(Sh4, xf) + 16 * 4 - offsetof(Sh4, fpscr) == 34 * 4 &&
               offsetof(Sh4, tra) - offsetof(Sh4, expevt) == 2 * 4, "Sh4: the snapshot ranges of idle_skip.c stay contiguous");
_Static_assert(offsetof(Sh4, cycles) < offsetof(Sh4, irq_dirty) && offsetof(Sh4, slice_left) < offsetof(Sh4, irq_dirty) &&
               offsetof(Sh4, stop) < offsetof(Sh4, irq_dirty) && offsetof(Sh4, tra) < offsetof(Sh4, irq_dirty) &&
               offsetof(Sh4, sleeping) < offsetof(Sh4, irq_dirty) && offsetof(Sh4, mem_stores) > offsetof(Sh4, irq_dirty) &&
               offsetof(Sh4, code_gen) > offsetof(Sh4, irq_dirty) && offsetof(Sh4, idle_target) > offsetof(Sh4, irq_dirty) &&
               offsetof(Sh4, native_insns) > offsetof(Sh4, irq_dirty),
               "Sh4: SH-4 state before irq_dirty (cleared by boot_apply_postpal_state), engine state after it");
#ifdef SA_FAST_LINKS
_Static_assert(offsetof(Sh4, rl) > offsetof(Sh4, irq_dirty) && offsetof(Sh4, rl) % 32 == 0 &&
               offsetof(Sh4, rl) + sizeof(((Sh4 *)0)->rl) <= 4096, "Sh4: the return links' cache is engine state, a word "
               "offset from c that one ldr/str reaches");
#endif

extern Sh4 g_cpu;

/* Abort the current slice. Every stop must go through here: block chaining
 * (RECOMP_NEXT in recomp.h) tests only c->irq_dirty, not c->stop, so a stop
 * that left the flag clear would let chains run past it. */
static inline void sh4_stop(Sh4 *c) {
    c->stop = 1;
    c->irq_dirty = 1;
}

void sh4_init_tables(void);
void sh4_set_sr(Sh4 *c, u32 v);
void sh4_set_fpscr(Sh4 *c, u32 v);

/* Host FPU rounding (sh4.c). While sh4_run executes guest code the host FPU
 * rounds as FPSCR.RM says (RM = 1: toward zero); everywhere else it rounds to
 * nearest. Host float work that runs inside sh4_run but is not guest
 * arithmetic (the renderer called from STARTRENDER) brackets itself with
 * these: begin switches to round-to-nearest and returns what to restore. */
int sh4_fpu_host_begin(void);
void sh4_fpu_host_end(int saved);

/* Run up to `count` instructions (fewer if an event stops the slice). */
void sh4_run(Sh4 *c, s32 count);

/* Raise an interrupt if one is pending and accepted. Returns non-zero if taken. */
int sh4_check_interrupts(Sh4 *c);

/* Interrupt controller interface (implemented in dc_hw.c). Returns the
 * highest-priority pending interrupt level and its INTEVT code. */
int intc_pending(u32 *intevt);

/* HLE hook: called when execution reaches a hooked address.
 * Returns non-zero if the hook handled the call (pc updated). */
int hle_dispatch(Sh4 *c, u32 pc);
extern u8 g_hle_page[4096 / 2];

/* Optional: called with the PC of every executed block start (any PC reached
 * other than by falling through). Used by the host runner to collect code
 * for the recompiler. NULL normally. */
extern void (*g_sh4_block_hook)(u32 pc);

/* Host profiling: how the interpreter was reached before an instruction. */
enum {
    INTERP_CTX_SLICE,   /* start of a time slice */
    INTERP_CTX_BLOCK,   /* a compiled block ended normally */
    INTERP_CTX_IRQEXIT, /* a compiled block left early (irq_dirty), no interrupt taken */
    INTERP_CTX_IRQ,     /* an interrupt was just accepted */
    INTERP_CTX_RTE,     /* return from an exception handler */
    INTERP_CTX_INTERP,  /* the previous instruction was interpreted too */
};
extern void (*g_interp_hook)(u32 pc, int ctx);  /* per-halfword flag inside the 0x8C001000 page */

/* The game's CPU lost in empty memory (the stop instead of a crawl). Main RAM is area 3 (0x0C000000-0x0FFFFFFF in
 * every P0-P3 mirror); empty memory outside it reads as 0x0000, an illegal instruction, so a CPU that has left the
 * game's code meets one every two bytes. op_illegal (sh4_ops.h) counts each illegal instruction it meets at an address
 * outside main RAM in g_illegal_out; cpu_lost_field, called once after each field, gives the field's count when it is
 * at least CPU_LOST_ILLEGAL (512 bytes of empty memory walked in one field: the PC's exact engine walks about 525
 * instructions a field there, the console's fast engine about a million), else 0. A healthy run never meets one: the
 * gates' runs print the totals ("cpu: lost fields"), all zero. Counting only: no emulated state changes. */
#define CPU_LOST_ILLEGAL 256u
extern u32 g_illegal_out;
u32 cpu_lost_field(void);
u32 cpu_lost_fields(void); /* fields cpu_lost_field reported so far */
