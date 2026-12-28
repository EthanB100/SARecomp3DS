#pragma once
/* Whole functions: routines of the game translated in one piece (tools/recomp/sh4gen_whole.py makes them; the list is
 * tools/recomp/whole_functions.txt).
 *
 * The generated blocks are short: every one loads the game's registers from the CPU struct and writes them back, and a call
 * or a return goes from block to block. A whole function is the same code as one C function: the registers stay in the 3DS's
 * own across branches, loops and calls. It stands beside the blocks and never replaces them: whenever something is not as it
 * expects, it writes the CPU's state and the blocks go on from there.
 *
 *   s32 W_<pc>(Sh4 *c, s32 left, u8 *sph)
 *
 * c is the CPU, left what is left of the slice, sph the game's stack (the host's address of r15 at the entry). It gives back
 * the slice that is left, or WHOLE_LEFT.
 *
 * The one rule everything below rests on. Wherever code outside the function can run (a call, a leave), the CPU struct and
 * RAM hold the whole state as the blocks would have it: the registers, T, PR, FPUL, MACH, MACL, the slice, every stack word.
 * After a call the function takes nothing from before it but the constants and sph. So it does not matter who runs what
 * comes next, this function or the blocks, nor in which order the calls come back. A register may stay out of the struct
 * only across a call that runs no unknown code and is known neither to read nor to change it (a native, a whole function
 * whose calls are all such); a leave behind such a call writes it.
 *
 * Coming in. The look-up gives the function's row (WHOLE_ROW) for the entry's PC when every byte it rests on is as it was
 * translated from: its own code, its literals, the code of the whole functions that it calls directly (recomp_range_ok; the
 * bytes are watched, and a write there kills the direct links, so c->irq_dirty is set and the function leaves at its next
 * test). The row runs what stood behind it, the block, when it may not run the function (whole_may).
 *
 * Going back. rts: the function writes what the game can still read and returns; the row goes on at PR as a function of the
 * function tier does. WHOLE_LEFT: the state is written, c->pc is where the game goes on, and every function on the C stack
 * writes what it kept and returns WHOLE_LEFT too. A function leaves when the slice has less than WHOLE_ROOM left, when
 * c->irq_dirty is set (an interrupt, a stop, code written), when a call came back to another address, and where it has no
 * translation. The slice may end only in the blocks: so a yield stays on the interpreter's instruction.
 *
 * Calling. A whole function directly, in C. A native through its cell (WholeCell), which the look-up fills when it gives out
 * that PC's row, as it fills the call links, and which every invalidation empties: never by its name, for what runs there may
 * be another block (a switch, a native that is off, changed code). Everything else, and a native whose cell is empty or
 * without a called form, through whole_out: the dispatcher's loop until the call comes back.
 *
 * Coming back from whole_out. The callee is ordinary code and ends in a jump to the return address, which has a block of its
 * own: it must not run while the function waits. So the look-up gives every return address of a whole function to
 * whole_back, which returns to the one that waits when address and r15 are the ones it waits for, else runs the block. The
 * return links take the same way: RECOMP_RPUSH stores whole_back for these addresses, and RECOMP_LINK goes through the front
 * cache for the entries (recomp.h; the generated recomp_whole_marks.h names both).
 *
 * Only in fast mode: the exact engine never sees a whole function. */
#include "core/fast/fast.h"
#include "core/keymix.h"
#include "core/recomp.h"

#if FAST_RT && defined(RECOMP_LINKS_ON) && !defined(SA_UNTIMED_NOSLICE)
#define WHOLE_BUILT 1
#else
#define WHOLE_BUILT 0
#endif

/* config key whole (3DS), SA_WHOLE (host): 0 = the blocks. Read at the look-up, and by the rows in a mixed run (keymix.h). */
extern int g_whole_on;
extern int g_whole_n; /* the functions that may run: 0 without a table, before fast mode starts, and when a check failed */

/* what they did, for the log: calls that came in by a row, calls out through the dispatcher's loop, leaves (each once, not
 * once a frame), and rows that ran the block instead */
typedef struct WholeStats { u32 entries, outs, lefts, refused; } WholeStats;
extern WholeStats g_whole_stats;
int whole_say(char *line, u32 size); /* the log line; 0: this build has none */

/* The main thread's stack: its lowest byte. The whole functions stop nesting when less than WHOLE_KEEP bytes are left above
 * it. Until it is told (0) they do not run. */
#define WHOLE_KEEP 0x3000u
void whole_host_stack(const void *lowest);

typedef s32 (*WholeFn)(Sh4 *c, s32 left, u8 *sph);
typedef s32 (*WholeCalled)(Sh4 *c, s32 left); /* a native's called form, below */

#define WHOLE_LEFT (-0x40000000) /* the state is written: the game goes on at c->pc with c->slice_left */
#define WHOLE_REFUSED (-1)       /* from a called form only: it did nothing */
/* The slice that is left at every test is at least this much. The generator proves that no way from one test to the next is
 * longer (a call that comes back is a test, the called function's way to its first one counts); an ARM immediate. */
#define WHOLE_ROOM 8192

/* ---- the generated tables (source/recomp_fast/recomp_whole.c; empty ones: whole_none.c) ---- */
typedef struct WholeRange { u32 lo, bytes, hash; } WholeRange; /* code or literals, FNV-1a */
/* range0 .. range0 + nrange: all that the function and the whole functions it calls directly were made from */
typedef struct WholeRow { u32 pc; RecompFn row; WholeFn fn; u16 range0, nrange; } WholeRow;
extern const WholeRow g_whole_rows[];
extern const unsigned g_whole_row_count;
extern const WholeRange g_whole_ranges[];
extern RecompFn g_whole_behind[];           /* per row: what the look-up found there, the block or the tier's function */
extern const u32 g_whole_backs[];           /* the return addresses */
extern const unsigned g_whole_back_count;
extern const u32 g_whole_cell_pc[];         /* the constant call targets */
extern const unsigned g_whole_cell_count;

/* A call target as the look-up last gave it out: its row, and the native's called form when that row has one. */
typedef struct WholeCell {
    u32 pc;
    s32 n;
    RecompFn fn;
    WholeCalled call;
#ifdef SA_HWTEST
    u32 pad;            /* the where kind (where.h) */
#endif
} WholeCell;
extern WholeCell g_whole_cell[];

/* A native's called form: s32 f(Sh4 *c, s32 left), an ordinary C function. It does what the native does from the state in c,
 * and gives back
 *   the slice that is left (0 or more): done, and the game goes on at the return address, which it does not write anywhere;
 *   WHOLE_REFUSED: nothing done, nothing written (what the native hands to the game's code: the general way runs it);
 *   WHOLE_LEFT: done, or done up to somewhere, and the game goes on at c->pc, with c->slice_left. The way out for a native
 *     that ends at more than one place (the triangle filter's push, a push whose drawing nobody sees). The caller knows the
 *     places by its table and goes on there when it has a label for it, else it leaves.
 * It never jumps into a block and never interprets an instruction. c->pc and c->slice_left are its to write, whatever it gives
 * back: but for WHOLE_LEFT the caller takes neither from there. It cannot ask c->pc where it was called, for nobody writes that
 * before the call: a native that stands at several addresses and does not do the same at each has a called form per address (pc
 * below). The files of the natives name theirs in tables, which whole.c lists. A door of the mixed run needs a row too. */
typedef struct WholeCalledRow {
    RecompFn fn;        /* what the look-up gives out */
    WholeCalled call;
    u32 pc;             /* only for this address; 0: wherever fn stands */
} WholeCalledRow;       /* a table ends with {NULL, NULL, 0} */

/* A native's own switch, as its called form asks it: on = the switch's bit. A mixed run (keymix.h) turns the switches off in half
 * of the pictures; the called forms then answer all the same. Else a whole function would leave, or go the general way, in those
 * pictures, and the row "whole" would be charged with that. So the rows of such switches count the calls from blocks only. */
#if KEYMIX_BUILT
#define WHOLE_KEY(on) ((on) || keymix_mask() != 0)
#else
#define WHOLE_KEY(on) (on)
#endif

/* ---- the seam to recomp.c ---- */
void whole_refresh(void);                        /* fast mode starts: the tables are read, the checks done */
RecompFn whole_pick(u32 pc, RecompFn fn);        /* the look-up found the block fn at pc: the row to give out */
void whole_note(u32 pc, const RecompFront *fe);  /* the look-up gave fe out */
void whole_kill(void);                           /* the front cache was emptied */
void whole_links_built(void);                    /* the direct links verified again: mark the chunks of the rows too */
#ifndef __3DS__
void whole_probe(u32 pc, RecompFront *fe);       /* the look-up is about to give fe out: a test may take the native's place (below) */
#endif
void whole_back(Sh4 *c);                         /* the row of every return address */
/* recomp.c, for whole.c. Are the bytes of main RAM [lo, lo + bytes) the ones with this FNV-1a hash now? They are watched from
 * here on. epoch and ok: the caller's place for the verdict, 0 at the start (ninja_native.h recomp_code_ok: the natives'). */
int recomp_range_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok);
void recomp_links_mark(u32 pc, u32 bytes);       /* a store into the chunks of [pc, pc + bytes) kills the direct links */

/* ---- what the generated code uses ---- */
#if WHOLE_BUILT

#ifndef __3DS__
/* Host tests. All NULL or 0 in a normal run. */
extern int (*g_whole_hook)(Sh4 *c, u32 i);   /* before function i runs from its row or from a direct call, the state in c: 1: the
                                              * hook has run it, and the game goes on at c->pc; 0: go on (whole_run runs it) */
extern int (*g_whole_force)(u32 site);       /* at every test: 1 = leave here. site: g_whole_sites */
extern RecompFn (*g_whole_pick_hook)(u32 pc, RecompFn fn); /* the look-up gives out the block fn at pc (NULL: none): what to give out instead */
extern RecompFn (*g_whole_note_hook)(u32 pc, RecompFn fn); /* the same for whatever it gives out, natives too, before the cells copy it */
extern int g_whole_plant;                    /* a planted fault of the runtime (SA_WHOLE_PLANT=1 to WHOLE_PLANTS): the checks must
                                              * find each (tools/test/whole_plants.py) */
#define WHOLE_PLANTS 13
extern RecompFn (*g_whole_probe)(u32 pc, RecompFn fn, WholeCalled call); /* a native that has a called form: what stands there for
                                              * the blocks (platform/host/calledcheck.c). The cells keep the native itself */
/* The PC a leave goes on at; the row; WHOLE_SITE_*; and the registers that the leave does not write, for the code from that
 * PC on sets them before it reads them (bits: r0 to r15, T, fr0 to fr15). */
typedef struct WholeSite { u32 pc; u16 fn; u16 kind; u64 dead; } WholeSite;
extern const WholeSite g_whole_sites[];
extern const unsigned g_whole_site_count;
enum { WHOLE_SITE_LOOP, WHOLE_SITE_WHOLE, WHOLE_SITE_NATIVE, WHOLE_SITE_OUT, WHOLE_SITE_SR };
s32 whole_run(Sh4 *c, u32 i);                /* function i from the state in c, as its row runs it */
s32 whole_direct_hook(Sh4 *c, u32 i, s32 left, u8 *sph);
#define WHOLE_FORCED(site) (UNLIKELY(g_whole_force != NULL) && g_whole_force(site))
#define WHOLE_PLANT(k) (UNLIKELY(g_whole_plant == (k)))
#define WHOLE_DIRECT(c, i, fn, left, sph) (WHOLE_NEAR(#fn) ? g_whole_near((c), (left), (sph), (fn)) : \
    UNLIKELY(g_whole_hook != NULL) ? whole_direct_hook((c), (i), (left), (sph)) : fn((c), (left), (sph)))
#else
#define WHOLE_FORCED(site) 0
#define WHOLE_PLANT(k) 0
#define WHOLE_DIRECT(c, i, fn, left, sph) (WHOLE_NEAR(#fn) ? g_whole_near((c), (left), (sph), (fn)) : fn((c), (left), (sph)))
#endif
/* One routine that whole functions call in C has a native that stands only at times: the near list, while a level's sheet of water is known
 * (natives/water.c). A look-up would find it; a call in C asks here. fn: the whole function, for what the native does not answer. NULL: none
 * stands. (The name is compared by the compiler: no other call pays for it.) */
extern s32 (*g_whole_near)(Sh4 *c, s32 left, u8 *sph, WholeFn fn);
#define WHOLE_NEAR(name) (__extension__({ \
    _Static_assert(__builtin_strcmp(name, "W_8C029400") && __builtin_strcmp(name, "W_8C02D2E0") && __builtin_strcmp(name, "W_8C02A680") && \
                   __builtin_strcmp(name, "W_8C02B2D6") && __builtin_strcmp(name, "W_8C02D060") && __builtin_strcmp(name, "W_8C028EC2"), \
                   "a call in C of a routine at which a native of water.c can stand (water_stands), or of the one with the making in it:" \
                   " it needs a way as the near list's"); \
    !__builtin_strcmp(name, "W_8C028BFE") && UNLIKELY(g_whole_near != NULL); }))

/* The tests. After a call: may the function go on (a call that gave WHOLE_LEFT fails it as well)? At a loop's end, when
 * something in the loop stores or calls; and when nothing does (such a loop has the idle check too, as the blocks have it:
 * recomp_func.h idle_back_fast, idle_back_slow). */
#define WHOLE_STOP(c, left, site) (UNLIKELY((left) < WHOLE_ROOM) || UNLIKELY((c)->irq_dirty) || WHOLE_FORCED(site))
#define WHOLE_STOP_QUIET(left, site) (UNLIKELY((left) < WHOLE_ROOM) || WHOLE_FORCED(site))

/* The game's stack: r15 at an entry, with room for the frames below it. The rows check it once; the functions then read and
 * write their frames through sph without a test, for no code lies there (whole_refresh asks the table). */
#define WHOLE_STACK_LO 0x8C00A400u
#define WHOLE_STACK_N 0x5000u
/* The game's own memory above its program: no code is ever loaded there either. An access to a constant address in it needs
 * no test for watched code. */
#define WHOLE_DATA_LO 0x8C700000u
#define WHOLE_DATA_N 0x200000u
#define WHOLE_SPH(r15) MEM_RAM_PTR(r15)

extern uintptr_t g_whole_floor; /* the host stack's address below which nothing nests; the largest number: nothing runs */
static inline uintptr_t whole_host_sp(void) {
#if defined(__3DS__)
    uintptr_t v;
    __asm__("mov %0, sp" : "=r"(v));
    return v;
#else
    return (uintptr_t)__builtin_frame_address(0);
#endif
}
/* Too deep for one more? A whole function asks before a direct call that closes a circle of calls. */
#define WHOLE_DEEP() UNLIKELY(whole_host_sp() < g_whole_floor)

/* May a function run from its row, r15 = sp? */
static inline int whole_may(const Sh4 *c, u32 sp) {
    return !c->irq_dirty && c->slice_left >= WHOLE_ROOM && (!(c->fpscr & (FPSCR_PR | FPSCR_SZ)) || WHOLE_PLANT(11)) && !(sp & 3u) &&
           (sp - WHOLE_STACK_LO < WHOLE_STACK_N || sp - WHOLE_DATA_LO < WHOLE_DATA_N) && whole_host_sp() >= g_whole_floor;
}

/* A row: void F_<pc>(Sh4 *c). i = its number, w = the function. */
#ifndef __3DS__
#define WHOLE_HOOKED(c, i) (UNLIKELY(g_whole_hook != NULL) && g_whole_hook((c), (i)))
#else
#define WHOLE_HOOKED(c, i) 0
#endif
#if KEYMIX_BUILT
#define WHOLE_WANTED() g_whole_on
#else
#define WHOLE_WANTED() 1
#endif
#define WHOLE_ROW(name, i, w) \
void name(Sh4 *restrict c) { \
    const u32 sp_ = c->r[15]; \
    if (UNLIKELY(!whole_may(c, sp_)) || !WHOLE_WANTED()) { g_whole_stats.refused++; RECOMP_MUSTTAIL return g_whole_behind[i](c); } \
    g_whole_stats.entries++; \
    if (WHOLE_HOOKED(c, i)) RECOMP_NEXT(c); \
    const s32 left_ = w(c, c->slice_left, WHOLE_SPH(sp_)); \
    if (UNLIKELY(left_ == WHOLE_LEFT)) { g_whole_stats.lefts++; RECOMP_NEXT(c); } \
    c->slice_left = left_; \
    if (!WHOLE_PLANT(12)) c->r[15] = sp_; \
    c->pc = c->pr; \
    RECOMP_RPOPF(c); \
}

/* The general way out: c holds the state, c->pr = ret. Runs what the dispatcher would run from the callee on until the call
 * is back at ret with r15 as it is now. The slice that is left (WHOLE_ROOM or more), or WHOLE_LEFT. */
s32 whole_out(Sh4 *c, u32 k, u32 ret, s32 left);    /* to cell k's PC */
s32 whole_out_at(Sh4 *c, u32 pc, u32 ret, s32 left); /* to a computed one */

/* A call to a constant address (cell k), c->pr = ret and the state in c: the native's called form, else the general way. */
static inline __attribute__((always_inline)) s32 whole_call(Sh4 *c, u32 k, u32 ret, s32 left) {
    const WholeCell *q = &g_whole_cell[k];
    if (LIKELY(q->call != NULL)) {
        WH_SET(c, WH_GET(q));
        const s32 v = q->call(c, left);
        WH_SET(c, WH_FN);
        if (LIKELY(v != WHOLE_REFUSED)) return v;
    }
    return whole_out(c, k, ret, left);
}

/* A leave behind a call that came back (left_ != WHOLE_LEFT: the state is not handed over yet), at pc with r15 = sp */
static inline s32 whole_leave(Sh4 *c, u32 pc, u32 sp, s32 left) {
    if (!WHOLE_PLANT(10)) c->slice_left = left;
    c->r[15] = sp;
    c->pc = pc;
    return WHOLE_LEFT;
}
#endif /* WHOLE_BUILT */
