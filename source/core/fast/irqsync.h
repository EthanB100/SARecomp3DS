#pragma once
/* U1 research mode of the interrupt-timing study (host only, default off; docs/design/step-hash.md "Switches and tools";
 * the verdict is its section 7): interrupts delivered only at sync points, the way
 * the planned native core would have called the game's handlers, instead of at their exact cycle.
 *
 * SA_IRQ_SYNC=1 (interpreter only: the runner turns the recompiler off): an interrupt that becomes
 * acceptable while the CPU is not at a sync point stays pending (deferred) until it is. Sync points:
 *   - the game's waits: the frame wait's spin (0x8C051794-0x8C051799), the step wait's spin
 *     (0x8C0517FA-0x8C0517FF), Kamui's render wait (0x8C641F98-0x8C641FBF), the memory-card wait
 *     loops (their heads, found by shape at init: 24 in PAL v1.003), the CRI thread loop and server
 *     head in MOVIE.BIN (0x8CECF9FA, 0x8CECF91C), Kamui's wait for a table entry (0x8C650F46);
 *   - a BIOS syscall (0x8C001100-0x8C0011FF: the gdFs status polls go through the GD-ROM one);
 *   - an idle loop the idle detector found (a slice ended in a polling loop that stores nothing);
 *   - SLEEP.
 * The per-field events (VBLANK_IN, VBLANK_OUT, HBLANK) are queued, not merged, while deferred: each
 * one still runs its handler, as that native core would have called them once per field that passed, and the
 * next queued one is raised only after everything else pending is handled, so the fields' handlers run
 * one field after another in the Dreamcast's order (a vsync, the Maple completion it started, then the
 * next vsync). A watchdog forces delivery when an interrupt has been deferred
 * for more than SA_IRQ_SYNC_FORCE lines (default 2100, four fields), and logs where the CPU was (a
 * poll loop the list above misses, for the census); it stays forced until nothing is pending and no
 * field event is queued.
 *
 * SA_IRQ_SYNC=count: normal timing; only counts where interrupts are taken (at a sync point or in
 * the middle of code) and by which source.
 *
 * Off (the default) nothing of this runs: every gate is unchanged. */
#include "core/types.h"
#include "core/sh4.h"

enum { IRQSYNC_OFF = 0, IRQSYNC_DEFER = 1, IRQSYNC_COUNT = 2 };
extern int g_irq_sync;

void irqsync_init(int mode, u32 force_lines);
/* sh4_check_interrupts: an interrupt of INTEVT evt is acceptable now. 1: take it, 0: defer it (the
 * caller keeps irq_dirty set so the check runs again). */
int irqsync_allow(Sh4 *c, u32 evt);
/* sh4_check_interrupts, first (the cheap path while a deferral is on): 1 = still not at a sync point, check
 * nothing else (the caller keeps irq_dirty set). */
int irqsync_skip(const Sh4 *c);
/* sh4_check_interrupts found nothing pending (ends a deferral or a forced delivery) */
void irqsync_none(void);
/* dc_hw.c: holly_raise of `bits` when some were already pending (queue the per-field events) */
void irqsync_raise(u32 already);
/* dc_hw.c: the guest cleared `bits` in SB_ISTNRM (re-raise a queued event) */
void irqsync_ack(u32 bits);
/* dc_hw.c: every line start (the watchdog) */
void irqsync_line(void);
void irqsync_report(void);
