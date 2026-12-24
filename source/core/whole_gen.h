#pragma once
/* What only the generated whole functions use (source/recomp_fast/recomp_whole_NN.c, tools/recomp/sh4gen_whole.py). The
 * rules are in whole.h. */
#include "core/sh4_ops.h"
#include "core/recomp.h"
#include "core/recomp_func.h"
#include "core/whole.h"

/* labels nobody jumps to and values nobody reads are left to the compiler */
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wunused-label"
#ifndef __clang__
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif

#if WHOLE_BUILT
/* The game's stack at a constant distance from r15 at the entry (sph is its address on the host), and r15 there. */
typedef u32 __attribute__((may_alias)) whole_u32;
typedef u16 __attribute__((may_alias)) whole_u16;
#define S32(o) (*(whole_u32 *)(sph + (o)))
#define S16(o) (*(whole_u16 *)(sph + (o)))
#define S8(o) (sph[(o)])
#define SP(o) (0x8C000000u + (u32)(sph - g_ram_arr) + (u32)(o))

/* Stores. c->mem_stores is the function's own business. To a constant address in the game's data without a test: no code is
 * watched there (whole.h WHOLE_DATA_LO). */
#define WHOLE_IS_DATA(a, n) (__builtin_constant_p(a) && (u32)(a) - WHOLE_DATA_LO < WHOLE_DATA_N - (u32)(n))
FORCEINLINE void whole_w8(u32 a, u8 v) {
    if (WHOLE_IS_DATA(a, 4)) { *MEM_RAM_PTR(a) = v; return; }
    (void)mem_w8(a, v);
}
FORCEINLINE void whole_w16(u32 a, u16 v) {
    if (WHOLE_IS_DATA(a, 4)) { memcpy(MEM_RAM_PTR(a), &v, 2); return; }
    (void)mem_w16(a, v);
}
FORCEINLINE void whole_w32(u32 a, u32 v) {
    if (WHOLE_IS_DATA(a, 4)) { memcpy(MEM_RAM_PTR(a), &v, 4); return; }
    (void)mem_w32(a, v);
}
/* an address group with stores (mem.h mem_grp_st) */
FORCEINLINE u8 *whole_grp_st(u32 b, u32 span, u32 s0, u32 s1) {
    if (WHOLE_IS_DATA(b, span + 4u)) return MEM_RAM_PTR(b);
    return mem_grp_st(b, span, s0, s1);
}

/* Behind a call to a whole function after which this one may not go on: it left itself, a test failed, or it came back to
 * another address. */
static inline s32 whole_end(Sh4 *c, u32 sp, s32 left) {
    return left == WHOLE_LEFT ? WHOLE_LEFT : whole_leave(c, c->pr, sp, left);
}

/* A native's called form and nothing else (cell k, which stands at pc), the state in c but for r15 = sp. For a jump at a
 * function's end (the native's return is the function's), for a native that begins inside a function, and for a call that
 * comes back at two places. Without a called form the game goes on at pc in the blocks: nobody could wait for it. */
static inline s32 whole_called(Sh4 *c, u32 k, u32 pc, u32 sp, s32 left) {
    const WholeCell *const q = &g_whole_cell[k];
    c->r[15] = sp;
    if (UNLIKELY(!q->fn)) (void)recomp_find(pc, left); /* the look-up fills the cell */
    if (LIKELY(q->call != NULL)) {
        WH_SET(c, WH_GET(q));
        const s32 v = q->call(c, left);
        WH_SET(c, WH_FN);
        if (LIKELY(v != WHOLE_REFUSED)) return v;
    }
    return whole_leave(c, pc, sp, left);
}

/* Behind whole_called for a call that comes back at two places: does the game go on at the second one, and may the function? */
static inline int whole_at(const Sh4 *c, u32 pc, u32 sp, s32 left) {
    return left == WHOLE_LEFT && c->pc == pc && c->r[15] == sp && !c->irq_dirty && c->slice_left >= WHOLE_ROOM && !(c->fpscr & (FPSCR_PR | FPSCR_SZ));
}

/* The end of a loop that neither stores nor calls, every fourth pass (idle_back_fast), the state in c but for r15 = sp: 1 =
 * nothing it reads can change before time passes, the slice is over. */
static inline int whole_idle(Sh4 *c, u32 pc, u32 sp, s32 left) {
    (void)whole_leave(c, pc, sp, left);
    idle_back_slow(c);
    return c->irq_dirty;
}
#endif
