#pragma once
/* The fast engine's untimed runtime, built on the semantics of the exact engine's untimed mode (an earlier study);
 * the design is in docs/design/fast-runtime.md. The game's maths stays exact (every engine runs the same instructions with the same
 * handlers); only time is relaxed:
 *
 * - The device clock (video lines and their interrupts, TMU, the AICA's posts and so the RTC and the sound
 *   status, the render-done countdown, GD DMA ends) passes only while the CPU waits, event by event (to the next
 *   line where something happens); the CPU runs in no time. A field keeps the exact engine's line structure and
 *   ends when the clock passes its last line, which can only happen while the CPU waits.
 * - The CPU waits at a sync stop (source/core/fast/fast_sync.def: the frame, step, render, table and card waits, the
 *   movie server, BIOS polls), at an idle loop the idle detector proves, at SLEEP, or at a yield: after
 *   FAST_YIELD_FIELDS fields' cycles of instructions without any time passing (a long load, a movie decoding),
 *   the CPU parks where it is and one field of time passes there (deterministic, the exact engine's
 *   slice mechanism on every engine). A yield whose loop idle_skip.c's probe proves to be a wait (a pass that
 *   changes nothing) arms the proven waits (fast.c): from then on that wait parks as soon as the probe proves it
 *   again, instead of after the budget, at the same emulated time. Two fields of instructions: a heavy gameplay
 *   frame runs its two steps back to back (about one field of instructions) without reaching it, so gameplay
 *   never lags. One field of time:
 *   never two vsyncs without the CPU running in between (a one-field button press reaches the movie player).
 * - Interrupts are taken only (1) by the runtime at those stops and (2) where the code itself unmasks them (an SR
 *   write that clears BL or lowers IMASK: ldc sr, rte), as the hardware does for one that was pending while
 *   masked (the untimed mode's rule). Device raises (holly_raise) do not set c->irq_dirty in fast mode, so no block, chain or
 *   native leaves because of an event. Holly's normal interrupts become visible in ISTNRM one raise at a time,
 *   in raise order (a later completion never overtakes an earlier one; the render done, which needs
 *   two lines of device time, always comes after the completions the code raised).
 * - No compiled code runs in a sync range: recomp.c refuses every block (generated, function tier, native) that
 *   touches one, so the ranges run in the interpreter, whose per-instruction test (sh4.c) stops there.
 *
 * Deterministic by itself: the interpreter, the recompiled engine and the sound thread stop, deliver and advance
 * the clocks at the same instructions (the gate g5600-fast). Off unless g_fast is set; with g_fast == 0 nothing
 * here runs (the exact gates). Compiled in the 3DS apps (SA_FAST_BUILD) and on the host runner; the exact
 * engine's 3DS builds, no longer made, did not contain it (FAST_RT 0). */
#include "core/types.h"
#include "core/sh4.h"

#if defined(SA_FAST_BUILD) || !defined(__3DS__)
#define FAST_RT 1
#else
#define FAST_RT 0
#endif

/* The engine a fast session's log names ("engine: fast <abi> <tables> <runtime>"; the 3DS platform's
 * fastapp.h, the host runner's SA_FRAMELOG). Bump it whenever a fast recording of the previous value would no
 * longer replay (a change of the runtime's timing rules, the sync table, the yield budget). */
#define FAST_ENGINE_ABI 3 /* 2: the movie clock (fast.c); 3: native movie decoding (movie_native.c) */
/* the yield budget, in fields of cycles (fast.c; changing it changes fast recordings: bump FAST_ENGINE_ABI) */
#define FAST_YIELD_FIELDS 2

#if FAST_RT

extern int g_fast;            /* fast mode is on: dc_run_frame runs dc_run_field_fast */
extern int g_sr_unmasked;     /* sh4.c: an SR write (or an interrupt-mask register write) may have made a pending
                                 interrupt acceptable: the next sh4_check_interrupts is an unmask point */

/* fast_init after dc_boot (and after the 60 fps option's set-up): builds the sync table, checks it against the
 * code and logs which engine owned each range; 0 if fast mode cannot run (the 60 fps
 * option). Then fast mode starts either between two fields (fast_start: from the next field on; at boot: from
 * the first) or inside the exact line loop: fast_switch_request() at an instruction boundary (the step hash's
 * E point hook) stops the slice, and dc_run_frame hands the rest of that field to the fast runtime at the line
 * it is on. No phase rule is needed: both modes keep the exact engine's line structure. */
int fast_init(void);
void fast_start(void);
/* the lag step (lagstep.h) is in effect: the frame and step waits' E points become heads (never stops) */
void fast_epoints_on(void);
/* the platform's, called at the game's step wait (0x8C0517F6: a picture's first logic step is done, the second waits for
 * its time) when the E points are heads (fast_epoints_on). Inside sh4_run: it changes nothing of the guest's. NULL: none. */
extern void (*g_fast_step_hook)(void);
void fast_switch_request(void);
extern int g_fast_switch;     /* set by fast_switch_request until dc_run_frame takes it */

/* SA_FAST_AICA=line (host): the sound side also advances by the CPU's own instructions, a
 * line's cycles per line's worth of instructions (the TMU and the video clock do not). Set before fast_init. */
extern int g_fast_aica_line;

/* Proven waits (fast.c; docs/design/fast-runtime.md "Waits the table does not list"): after a yield, a wait the sync
 * table does not list parks as soon as idle_skip.c's probe proves its pass changes nothing, instead of after the
 * yield budget. 1 by default; host SA_FAST_PROVEN=0 turns it off (today's yields, for A/B proofs),
 * SA_FAST_PROVEN=unsafe proves any pass that comes back (a negative control: its runs must differ). */
extern int g_fast_proven;
/* idle_skip.c's probe: 1 if pc is a stop point fast_sync_hit may act on (the probe never crosses one) */
int fast_probe_head(u32 pc);
/* host diagnosis (SA_FAST_OVL_OFF=1): without the Chao garden's two listed card waits (heads and guarded ranges), to
 * see the proven waits take those too */
#ifdef __3DS__
#define g_fast_ovl_off 0
#else
extern int g_fast_ovl_off;
#endif
/* host diagnosis (SA_FAST_YIELDS=1): a "yield at" line for every yield, not only for the first of a stretch (in gameplay:
 * for the first 200). Two runs whose steps are not equally long are cut at other instructions, so a field may differ at
 * any cut of a level load, and a comparison needs the place of each */
#ifdef __3DS__
#define g_fast_yields_all 0
#else
extern int g_fast_yields_all;
#endif

/* The movie clock (fast.c): while a movie plays, time also passes with the CPU's instructions (docs/design/fast-runtime.md
 * "Movies"). 1 by default; 0 (host SA_FAST_MOVIE=off) is for diagnosis only (not for recordings). */
extern int g_fast_movie_clock;

/* One field in fast mode (dc_run_frame calls it while g_fast is set). */
void dc_run_field_fast(void);
/* dc_run_frame's line loop after a fast_switch_request: the rest of this field runs in fast mode (the line clock
 * is at a line that has started and not ended, as the fast runtime keeps it between its advances). */
void fast_takeover(void);
/* recomp.c: forget the lookups made under the other mode (the front cache, the second level) and work out which
 * function-tier functions touch a sync range (refused in fast mode). */
void recomp_fast_refresh(void);

/* sh4.c's hooks. fast_sync_hit: the interpreter is about to execute pc in fast mode; 1 = stop here (the CPU
 * does not execute it; c->stop is set). fast_check_interrupts replaces sh4_check_interrupts in fast mode;
 * sh4_take_interrupt is the plain acceptance (sh4.c). */
int fast_sync_hit(Sh4 *c, u32 pc);
int fast_check_interrupts(Sh4 *c);
int sh4_take_interrupt(Sh4 *c);
extern u8 g_fast_head_filter[8192]; /* bit (pc >> 1) & 0xFFFF: pc may be a stop (fast_sync_hit decides) */
static inline int fast_head_maybe(u32 pc) {
    u32 h = (pc >> 1) & 0xFFFFu;
    return (g_fast_head_filter[h >> 3] >> (h & 7)) & 1;
}

/* recomp.c's lookup refusal: 1 if guest code [pc, pc + bytes) touches a sync range (any kind), or one of the overlay
 * card waits' guarded ranges while their bytes are in RAM (fast.c k_ovl_sig: the Chao garden's two loops). */
int fast_sync_touch(u32 pc, u32 bytes);
/* 1 if pc lies in a guarded range whose bytes are in RAM now: a refusal that holds only until other code is loaded
 * there (recomp.c watches pc's first word and keeps the verdict no longer than a lookup that no variant matched). */
int fast_sync_guarded(u32 pc);

/* Statistics and reports (host summary, 3DS log). */
typedef struct FastStats {
    u64 fields, stops_wait, stops_accept, stops_poll, stops_bios, stops_idle, stops_sleep, stops_park, stops_other;
    u64 takes_runtime, takes_unmask, advances, lines, yields, yields_gameplay, nonwait_ends, nonwait_gameplay;
    u64 watchdog;
    u64 movie_fields, movie_events; /* fields on the movie clock; its event advances */
    u64 proven_parks, probes;       /* proven waits (fast.c): parks after a proof; probes made */
} FastStats;
extern FastStats g_fast_stats;
void fast_report(void (*out)(const char *line));
/* The reason the last field ended (for logs): the kind of the stop the CPU was parked at and its PC. */
const char *fast_field_end_kind(u32 *pc);
/* An optional platform clock in milliseconds: with it, a field that runs longer than g_fast_watchdog_ms is logged once
 * (the watchdog never changes guest state). The apps give the wall clock, the PC runner its thread's processor time. */
extern u64 (*g_fast_clock_ms)(void);
extern u32 g_fast_watchdog_ms;

/* dc_hw.c: the device clock in fast mode. dc_fast_field_begin: a field starts (dc_run_frame's prologue and
 * line 0's start). dc_fast_advance: time passes from the current line to the next line where something happens
 * (an interrupt line, the render done, a GD DMA end, the field end), at most max_lines; returns 1 when the field
 * ended (dc_run_frame's epilogue ran). dc_fast_line: the current line; dc_fast_lines: the field's line count;
 * dc_fast_field_cycles: one field of cycles (the yield budget). */
void dc_fast_field_begin(void);
int dc_fast_advance(u32 max_lines, u32 *passed);
u32 dc_fast_line(void);
u32 dc_fast_lines(void);
u32 dc_fast_field_cycles(void);
/* the lines dc_fast_advance(~0) would pass now, without passing them (the movie clock's next event) */
u32 dc_fast_event_lines(void);
/* SA_FAST_AICA=line: post n cycles to the sound side only */
void dc_fast_aica_cycles(u32 n);
/* dc_hw.c: Holly's raise groups waiting behind the visible ones (fast mode; hashed into the CPU hash) */
u32 dc_fast_holly_queued(void);
/* dc_hw.c: the visible ISTNRM bits, read without the guest's side effects (logs) */
u32 dc_fast_istnrm(void);

#endif /* FAST_RT */
