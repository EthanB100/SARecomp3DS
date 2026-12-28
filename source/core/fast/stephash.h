#pragma once
/* The step hash: the detector that compares a fast run with an exact one (docs/design/step-hash.md; host only,
 * logging only).
 *
 * After every logic step the game enters one of its two waits: the step wait (0x8C0517F6, between
 * the steps of a game frame) or the frame wait (0x8C051790, after the last step and the frame's
 * per-frame passes). At the first instruction of either (an "E point"), before anything of the wait
 * runs, the hook hashes the game's own state: main RAM through the MASK (the regions that are game
 * state; library internals, draw scratch, sound, disc and DMA buffers and the stack are left out,
 * each for a reason given in the table in stephash.c and in docs/design/step-hash.md), region by
 * region, plus the main loop's registers. Two engines agree when the same inputs give the same sequence of
 * masked hashes (the reference-locked mode; docs/design/step-hash.md).
 *
 * Every engine gives the same lines: the interpreter through g_interp_hook (chained), the
 * recompiled engine through a one-instruction native block at the two entries (stephash_lookup,
 * asked first by recomp.c's lookup only while the hash is on). The block runs the wait's first
 * instruction (sts.l pr,@-r15) exactly as the interpreter, after the hook. Off (the default),
 * nothing of this runs and nothing changes.
 *
 * The log (SA_STEPHASH=path): a header, the region table, then one line per E point:
 *   E <n> <field>.<line> <pc> <steps> <mode> <MASKED> <CPU> <pad> <region hashes...>
 * n: E points so far (from 0); field: fields completed (dc_stats()->frames) and the scanline; pc:
 * which wait; steps: the game's own step total (u32 0x8C752B28); mode: the game mode (u32
 * 0x8C7608B0); MASKED: the hash of every region in the mask; CPU: r8-r15, pr and the wait's pc; pad:
 * the controller state the game's last Maple poll returned (buttons, l, r, x, y in hex); then one hash
 * per region of the table (masked or not) in table order.
 *
 * Step-locked input (SA_STEPLOCK=reference log, research): from each E point n to the next, every
 * Maple poll returns the reference's pad of E point n + 1 instead of the replay's per-field input, so
 * a run whose steps fall on other fields (another interrupt timing, the fast runtime) still gives each
 * step the input the reference's step had: the input half of that locked mode. */
#include "core/types.h"
#include "core/recomp.h"
#include "core/hw/dc_hw.h"

#define STEPHASH_FRAME_WAIT 0x8C051790u
#define STEPHASH_STEP_WAIT 0x8C0517F6u

typedef struct StepRegion {
    const char *name;
    u32 lo, hi;     /* guest addresses (0x8C mirror), [lo, hi) */
    int in_mask;    /* 1: game state, hashed into MASKED; 0: reported only; 2: the stack, its live part [r15, hi) in;
                     * 3: the game heap, its allocated blocks and headers in (stephash.c hash_heap) */
    const char *why;
} StepRegion;

extern int g_stephash_on;

/* Host: open the log (path) and turn the hook on. dumps: "n1,n2,..." E points after which main RAM is
 * written to <path>.ram_<n>.bin (NULL: none). act: per-page change counts between consecutive E points,
 * written to <act> at close (NULL: none). Returns 0 on error. */
int stephash_open(const char *path, const char *dumps, const char *act);
void stephash_close(void);
/* The E-point hook (pc = the wait's entry, CPU at its first instruction). Deduplicated by position. */
void stephash_at(u32 pc);
/* recomp.c lookup: the one-instruction native block at the two entries while the hash is on. */
int stephash_lookup(u32 pc, RecompFront *fe);
/* Step-locked input: load the reference log's pads and fields (0 on error). For the field the host is
 * about to run: STEPLOCK_PAD: use *in (the reference step's pad); STEPLOCK_GAP: use the per-field input of
 * field + *field_offset (the reference's field for it: across movies and loads, and before the first E
 * point); STEPLOCK_OFF: not locked. */
enum { STEPLOCK_OFF = 0, STEPLOCK_PAD = 1, STEPLOCK_GAP = 2 };
int stephash_steplock_open(const char *ref);
int stephash_steplock_mode(int *field_offset, DcInput *in);
/* The region table (the mask). in_mask: 0 out, 1 in, 2 the stack (its live part in), 3 the heap (allocated blocks in). */
const StepRegion *stephash_regions(int *n);
u64 stephash_points(void);
/* The fast engine's gameplay check (host platform/host/stepx.c, docs/FASTCHECK.md): called at every E point n
 * (0-based) after its line is written and before the step lock reads the reference, NULL (the default) for nothing. */
extern void (*g_stephash_ext)(u32 pc, u64 n);
/* Around the regions' hashes, 1 before and 0 after: words out of them that a rule leaves otherwise by design (host
 * unseenmask.h, SA_UNSEEN_MASK=1). NULL (the default): every word as it is. */
extern void (*g_stephash_mask)(int on);
/* Step lock re-anchoring (stepx.c): from now on the reference's E point r is paired with this run's r - d
 * (default d = 0: the same index). */
void stephash_steplock_shift(s64 d);
s64 stephash_steplock_offset(void);
