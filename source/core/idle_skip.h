#pragma once

/* Exact skip of idle polling passes (idle_skip.c, docs/design/idle-skip.md "Idle-pass
 * skip"). At a candidate head P (the CRI movie server's entry) a pass that
 * starts and ends in the same CPU state, with RAM unchanged and no interrupt,
 * HLE call or hardware access but the count of a stopped timer, is run once
 * in an observing interpreter. If it proves to be a no-op, the passes that
 * follow are not run: the slices they would fill are counted as executed and
 * the virtual position inside the pass is kept, until an interrupt can be
 * taken or the field ends. Then the CPU runs from P to that position (the
 * state the passes would have reached) and continues normally. */

#include "core/sh4.h"
#include "core/recomp.h"

enum { IS_OFF = 0, IS_VERIFY = 1, IS_SKIP = 2 };

/* What sh4_run does differently: IS_SKIP = the slices of a certified pass
 * are skipped (idle_skip_slice), IS_VERIFY = a verification pass continues
 * in the observing interpreter (idle_verify_run). */
extern int g_is_mode;
/* While set (bringing the CPU to its position in a skipped pass), no
 * interrupt is accepted (sh4_check_interrupts): the passes being replayed
 * ran before the one that is now pending was raised. */
extern int g_is_hold;
/* Interrupts accepted so far (sh4_check_interrupts). */
extern u32 g_is_accepts;
/* HLE calls handled so far (sh4_run). */
extern u32 g_is_hle;
/* 1: on; 0: never install a pass head (SA_NO_IDLE_SKIP=1 on the host);
 * -1: watch arrivals and count idle passes only (SA_IDLE_SKIP=count). */
extern int g_is_enabled;
/* Instructions of the current slice when sh4_run started it (the clock:
 * c->cycles + g_sh4_slice - c->slice_left). */
extern s32 g_sh4_slice;

/* recomp_lookup_slow's hook: the entry for a pass head (n = 1, the wrapper
 * that watches arrivals and otherwise runs the real block). */
int idle_skip_lookup(u32 pc, RecompFront *fe);
/* 1 if pc is a candidate head (whether or not the skip is on): recomp.c's function tier never
 * lets a generated function branch to one inside itself (tools/recomp/sh4gen_func.py reads the heads
 * from this file's g_heads). */
int idle_skip_is_head(u32 pc);
/* Start of a slice in skip mode: 1 = the whole slice was skipped (the caller
 * counts it as executed); 0 = the CPU was brought to its position in the
 * pass (skip mode ended) and the slice runs normally. */
int idle_skip_slice(Sh4 *c, s32 count);
/* Continue a verification pass (after sh4_run's slice prologue). */
void idle_verify_run(Sh4 *c);
/* End of a field (dc_run_frame): a skip in progress is brought to its
 * position so the field ends in the exact state, then idle_skip_reset: no
 * certificate survives a field end. */
void idle_skip_field_end(Sh4 *c);
/* Forget certificates and the last arrival, end skip mode (the CPU is
 * brought to its position, as at a field end) and abandon a verification in
 * progress (counted in rej[IS_REJ_RESET]). Call it after any host write to
 * guest RAM or a state restore (warp pokes), outside sh4_run. */
void idle_skip_reset(void);
/* Run exactly q instructions from the current state with interrupts held
 * and without counting them (sh4.c). */
void sh4_materialize(Sh4 *c, s32 q);
/* The entry recomp_lookup_slow would give pc without the idle-skip hook,
 * into *fe (recomp.c). */
const RecompFront *recomp_lookup_real(u32 pc, RecompFront *fe);

typedef struct IdleSkipStats {
    u64 skipped;          /* instructions not run (counted as executed) */
    u64 verify_insns;     /* instructions run in the observing interpreter */
    u64 mat_insns;        /* instructions run again to reach the position in a pass */
    u64 idle_run;         /* instructions of head-to-head passes that began and ended in the same CPU state, run normally */
    u32 arrivals;         /* arrivals at a head outside skip mode */
    u32 verifies, certified, entries, mats, mats_irq, mats_field, mats_test, breaks;
    u32 rej[16];          /* failed verifications (and refused entries) by reason, IS_REJ_* */
    u32 mats_reset;       /* materialisations by idle_skip_reset (skip mode inside a field) */
} IdleSkipStats;
extern IdleSkipStats g_is_stats;
/* IS_REJ_RESET: a verification abandoned by idle_skip_reset (a field ended during it) */
enum {
    IS_REJ_IRQ, IS_REJ_HLE, IS_REJ_STOP, IS_REJ_TRAP, IS_REJ_LONG, IS_REJ_SLOW_READ, IS_REJ_SLOW_STORE, IS_REJ_SQ,
    IS_REJ_LINES, IS_REJ_FETCH, IS_REJ_RAM, IS_REJ_CPU, IS_REJ_IDLE, IS_REJ_CODE, IS_REJ_PENDING, IS_REJ_RESET,
    IS_REJ_N
};
_Static_assert(IS_REJ_N <= 16, "IdleSkipStats.rej has 16 slots");
const char *idle_skip_reason(int r);

/* The fast runtime's proof that the CPU is in a wait (fast.c, "proven waits"; docs/design/fast-runtime.md
 * "Waits the table does not list"). From the current state, at P = c->pc, the observing interpreter above runs the
 * CPU until it comes back to P in exactly the state it left, every byte it stored back at its old value: the same
 * certificate as the exact skip's (nothing read outside main RAM but stopped timers, no interrupt, no HLE call, no
 * trap, no store-queue use, no code change), and no stop point of the fast runtime on the way (fast_probe_head:
 * those keep their own rules). An arrival at P in another state does not end it (an inner loop): it goes on up to
 * IS_MAX_PASS instructions. Then everything is put back as it was: a probe changes nothing, run or not, proven or
 * not (no instruction counted, no store kept, no device touched). With no time passing in fast mode, a proven
 * pass would repeat unchanged until time passes or an interrupt is taken. Returns 1 = proven, else -(reason + 1):
 * IS_REJ_* or IS_PROBE_HEAD. Fast mode only, outside sh4_run. */
enum { IS_PROBE_HEAD = IS_REJ_N };
int idle_probe_pass(Sh4 *c);
/* the probe's handler table (made once; 0 = no memory for it: no probes) */
int idle_probe_ready(void);
#ifndef __3DS__
/* host negative control (SA_FAST_PROVEN=unsafe): the probe proves any return to P, whatever the state */
extern int g_is_probe_unsafe;
#endif
