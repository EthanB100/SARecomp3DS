#pragma once

/* The function tier (tools/recomp/sh4gen_func.py, docs/design/function-tier.md "Function tier"): a few hot guest
 * functions compiled as one C function per entry, guest registers in C locals across the whole
 * function, internal branches as gotos. Generated into source/recomp/recomp_funcs.c (the table)
 * and recomp_fblocks_NN.c (the code) only when sh4recomp.py gets --funcs; without them the weak
 * empty tables of recomp_func_none.c stand in and the tier is absent.
 *
 * Exactness. A function is made of v2 blocks of the installed table (its members), generated
 * with the same templates; it runs only where the dispatcher would have run those blocks in the
 * same order, and leaves (to the block chain, RECOMP_NEXT) wherever it could not prove that:
 * - entry: the front cache gives the function for its entry block's PC only while every member's
 *   code bytes match (recomp.c func_pick: the members' own table entries, verdicts and watches);
 *   with c->irq_dirty set at entry it runs the plain entry block instead;
 * - an internal branch to member S jumps to S only if S fits what is left of the slice (the
 *   dispatcher's test), no interrupt can be pending (c->irq_dirty is tested after a delay slot or
 *   an idle check that can set it; every other place that can set it already leaves or takes the
 *   interrupt in the block code, and nothing sets it asynchronously: recomp.h), and no store
 *   since the function's entry hit watched code (c->code_gen, tested after blocks that store);
 * - a taken backward branch runs the interpreter's idle check (idle_back_fast / idle_back_slow
 *   below are idle_check split in two, so the locals are written back only for the full check);
 * - every exit writes back the locals any path to it may have changed, stores the slice and the
 *   PC exactly as the v2 block that ends there would.
 * The slice cost of the entry in the front cache is the entry block's; the function counts the
 * slice in a local and stores it at every exit. */

#include "core/recomp.h"

/* Written as SH4FUNC_ABI into the generated function files (FUNC_ABI in tools/recomp/sh4gen_func.py);
 * bump both when the members' calling contract or the helpers below change (2: idle_back_fast takes c,
 * the detector's state is in Sh4). */
#if defined(SA_FAST_SLICES)   /* the untimed set with slices: bit 0x200 */
#define RECOMP_FUNC_ABI 514
#elif defined(SA_FAST_UNTIMED)   /* the untimed set (docs/design/fast-generated-set.md): bit 0x100, no slice in the functions */
#define RECOMP_FUNC_ABI 258
#else
#define RECOMP_FUNC_ABI 2
#endif
#if defined(SH4FUNC_ABI) && SH4FUNC_ABI != RECOMP_FUNC_ABI
#error "source/recomp's function tier was generated for another recomp_func.h: regenerate it (tools/regen_tables.sh --funcs)"
#endif

/* A member block: the (pc, bytes, hash) of its entry in g_recomp_blocks. */
typedef struct RecompFuncMember {
    u32 pc;
    u32 bytes;
    u32 hash;
} RecompFuncMember;

/* One generated function, made of members[mem0 .. mem0 + nmem - 1]; the first nent of them are
 * its entries (one: a function that starts at its first member; more: it starts with a switch on
 * c->pc). A block that is the entry of several functions gets the first in the table. */
typedef struct RecompFunc {
    RecompFn fn;
    u32 mem0, nmem, nent;
} RecompFunc;

extern const RecompFuncMember g_recomp_func_members[];
extern const RecompFunc g_recomp_funcs[];
extern const unsigned g_recomp_func_count;
extern int g_recomp_func_enabled;   /* recomp.c; 0 before recomp_init turns the tier off (host SA_NO_FUNCS=1, 3DS config functier=0) */
u32 recomp_func_active(void);       /* the functions in use after recomp_init (0: the tier is off or absent) */

#if defined(SH4FUNC_ABI) && defined(SH4_OPS_ABI)   /* the generated function code (it includes sh4_ops.h first) */
/* idle_check(c, target, branch) for a backward branch (target < branch), in two parts: the
 * first does everything but the register comparison or snapshot and says whether that is due
 * (then the caller writes its locals back and calls the second). Together exactly idle_check. */
static inline int idle_back_fast(Sh4 *c, u32 target) {
    if (target != c->idle_target || c->mem_stores != c->idle_stores) {
        c->idle_target = target;
        c->idle_stores = c->mem_stores;
        c->idle_valid = 0;
        c->idle_passes = 0;
        return 0;
    }
    return !(++c->idle_passes & 3);
}
static inline void idle_back_slow(Sh4 *c) {
    if (c->idle_valid && idle_same(c)) {
        c->idle_exits++;
        sh4_stop(c);
        return;
    }
    idle_state(c, c->idle_snap);
    c->idle_valid = 1;
}
#endif

/* Host statistics (the run summary's "function tier" line): entries (functions run), gotos
 * (internal branches taken), leaves (internal branches that left instead: slice, interrupt or code
 * write), picks (lookups that gave a function), fails (lookups of an entry whose members did not
 * all match). */
typedef struct RecompFuncStats { u64 entries, gotos, leaves, picks, fails; } RecompFuncStats;
extern RecompFuncStats g_func_stats;
#ifndef __3DS__
#define FUNC_STAT(f) (g_func_stats.f++)
#else
#define FUNC_STAT(f) ((void)0)
#endif
