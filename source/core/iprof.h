#pragma once
/* Interpreted-PC profile: where the interpreter
 * runs (a compile-time option, SA_INTERP_PROFILE; the host runner writes it
 * with SA_IPROF_DIR). Older 3DS builds wrote the same windows on the SD card;
 * the recompiler's tables can learn code from them.
 *
 * Per interpreted instruction (sh4_run's interpreter branch, after HLE
 * calls): a 256-byte PC bucket count; the first instruction of a run (or a
 * jump target inside one, or the next instruction after a block or an HLE
 * call; a run goes on across slices) opens an entry keyed by (PC, first code
 * word) in an
 * open-addressing table, whose code hash is the tracer's key (FNV-1a of the
 * 64 code bytes, as SA_TRACE_BLOCKS and SA_INTERP_DUMP store it), so offline
 * tools can find the 256 trace bytes in the disc images.
 *
 * Counts only: guest state is the same with the profile on or off (the 5,600-field check is unchanged in a
 * -DSA_INTERP_PROFILE build with the profile on).
 * Windows: a new window starts whenever (game mode, level, act) changes at a
 * boundary (iprof_window); the platform dumps the closing one (iprof_dump)
 * and resets the counters (iprof_reset). */
#include "core/types.h"

#define IPROF_BUCKETS 0x10000u /* 256-byte buckets of the 16 MB of main RAM */
#define IPROF_ENTRIES 16384u
#define IPROF_SLOTS 32768u

typedef struct IprofEnt { u32 pc, word, hash, entries; u64 insns; } IprofEnt;

typedef struct Iprof {
    u32 next;      /* PC of the next instruction if the run goes on (0xFFFFFFFF: none) */
    IprofEnt *cur; /* the open entry */
    u64 *bucket;   /* [IPROF_BUCKETS] (64-bit: a hot interpreted loop fills 32 bits in minutes) */
    IprofEnt *ent; /* [IPROF_ENTRIES] */
    u16 *index;    /* [IPROF_SLOTS], entry index + 1, 0 = empty */
    u32 n, dropped;
    IprofEnt spill; /* the entry of every run once the table is full */
    /* the window */
    u64 i0, r0, n0; /* instruction counters at the window's start */
    u32 win, from, mode, lv, act, ch;
    int have;
} Iprof;

extern Iprof *g_iprof;

/* Allocate and enable (g_iprof); 0 when out of memory. */
int iprof_init(void);
/* A new run of interpreted instructions starts at pc (opens or finds its entry). */
void iprof_entry(u32 pc);
/* sh4_run, per interpreted instruction: gap = a block or an HLE call ran since the
 * previous interpreted instruction (sh4_run keeps it in a local; at the end of a
 * slice that ended after a block it sets next to 0xFFFFFFFF). */
static inline void iprof_insn(Iprof *p, u32 pc, int gap) {
    p->bucket[(pc >> 8) & (IPROF_BUCKETS - 1)]++;
    if (pc != p->next || gap) iprof_entry(pc);
    p->cur->insns++;
    p->next = pc + 2;
}

typedef struct IprofWindow { u32 win, from, to, mode, lv, act, ch; } IprofWindow;
/* At each boundary: 1 when (game mode, level, act) differs from the window's;
 * *closing describes the window that ended (its counters are still in place:
 * dump them, then iprof_reset). The first call only records the key. */
int iprof_window(u32 frame, IprofWindow *closing);
/* Empty the counters; a new window (number +1) starts after boundary frame. */
void iprof_reset(u32 frame);
/* The window's profile as text into buf[cap] (like snprintf: returns the
 * length it needs; truncated to cap - 1):
 *   <header>
 *   # insns I recomp R native N interp P entries E dropped D
 *   B 8C912300 123456              (interpreted instructions per bucket)
 *   E 8C912344 3F2A11C0 0 255 120 5400   (pc hash ctx cls entries insns,
 *                                     the host SA_INTERP_DUMP format) */
int iprof_dump(char *buf, int cap, const char *header);
/* The size iprof_dump needs now (an upper bound). */
int iprof_dump_size(void);
