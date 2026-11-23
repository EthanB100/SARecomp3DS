#pragma once
/* The fast mode's sync table against the generated tables: the startup self-check
 * (docs/design/fast-generated-set.md). The table is source/core/fast/fast_sync.def (the rule for every engine in fast
 * mode: no compiled code runs into, through or chains into a range). The runtime (fast.c / recomp.c)
 * refuses, in fast mode, every generated block whose bytes [pc, pc + bytes) touch a range, every function of the
 * function tier with such a member, and every native whose entry lies in one; this file only checks and reports:
 *   - the untimed set (F2: tools/recomp/sh4recomp.py --untimed reads the same .def) must have no block that starts in a
 *     range, whose instructions cover one, or whose hashed bytes touch one, and no function with such a member:
 *     the generator cuts its blocks before every sync PC (and clamps their hashed bytes), so a nonzero count means
 *     the set was generated from another fast_sync.def: regenerate it;
 *   - for the exact set (F1) the counts say how many blocks the fast mode's lookup refuses (the waits' own blocks).
 * recomp_init calls fast_sync_selfcheck() after the function tier is resolved; it logs in an F2 build (one line, and
 * a warning per range a block touches), silently elsewhere; fast_sync_report() logs the result (the runtime calls it
 * when fast mode starts, for F1). Nothing here changes a lookup or the emulation.
 *
 * Built on the host and in the 3DS apps (-DSA_FAST_BUILD). */
#include "core/types.h"

#if !defined(__3DS__) || defined(SA_FAST_BUILD)
#define FAST_SYNC_BUILD 1
#endif

#ifdef FAST_SYNC_BUILD
typedef struct FastSyncRange {
    u32 lo, hi;         /* guest PCs (0x8C mirror), [lo, hi] inclusive: hi is the range's last instruction */
    const char *kind;   /* the .def's kind as written (FS_WAIT, FS_EPOINT, ...) */
    const char *name;
} FastSyncRange;

/* The range containing pc (main RAM, any mirror), or -1. */
int fast_sync_find(u32 pc);
/* The first range one of the n straight-line instructions from pc (pc .. pc + 2 (n - 1)) lies in, or -1. */
int fast_sync_cover(u32 pc, u32 n);
/* The first range the bytes [pc, pc + bytes) touch, or -1 (the runtime's refusal rule). */
int fast_sync_bytes(u32 pc, u32 bytes);

typedef struct FastSyncCheck {
    u32 blocks;         /* table entries checked */
    u32 start;          /* blocks that start inside a range */
    u32 cover;          /* blocks whose instructions cover a range */
    u32 touch;          /* blocks whose hashed bytes touch a range (the runtime refuses these in fast mode) */
    u32 funcs, fbad;    /* function-tier functions, and those with a member that touches a range */
    int done;
} FastSyncCheck;
/* recomp_init: check every table entry and function (the result: fast_sync_report()). */
void fast_sync_selfcheck(void);
/* Log the check (one summary line, then one line per range that blocks touch: which engine owns it). */
void fast_sync_report(void);
#endif
