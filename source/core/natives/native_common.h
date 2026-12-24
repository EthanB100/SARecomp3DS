#pragma once
/* Helpers shared by the native blocks (ninja_native.c, game_native.c,
 * matrix_native.c, shcdiv_native.c) and the idle-pass skip (idle_skip.c).
 *
 * idle_skip.c compiles a second copy of the handlers with observing memory
 * accessors by including sh4_optable.h (and with it sh4_ops.h) under macros:
 * it includes this header only after that block, when sh4_ops.h is already
 * in, so these bodies always use the real accessors and g_ops. */
#include "core/sh4_ops.h"

#if defined(__GNUC__) || defined(__clang__)
#define NATIVE_COMMON_UNUSED __attribute__((unused))
#else
#define NATIVE_COMMON_UNUSED
#endif

/* One interpreted instruction, exactly as the loop body of sh4_run: the body,
 * for a file's own step function (shcdiv_native.c counts its steps in the
 * self-test), and sh4_step1 itself. sh4_step1 is not declared inline: each
 * file's copy stays an ordinary static function that the compiler inlines or
 * calls as it did with the per-file copies (devkitARM -O3 gives the same
 * instructions as before for every user). */
FORCEINLINE NATIVE_COMMON_UNUSED void sh4_step1_body(Sh4 *c) {
    u32 pc = c->pc;
    u16 op = mem_fetch16(pc);
    c->cur_pc = pc;
    c->pc = pc + 2;
    g_ops[op](c, op);
    c->slice_left--;
}
static NATIVE_COMMON_UNUSED void sh4_step1(Sh4 *c) { sh4_step1_body(c); }

/* The natives' slice fit tests (docs/design/fast-generated-set.md): a segment, a batch or a whole native
 * runs only if its instruction count fits what is left of the slice, else the native leaves at the segment's
 * head in the exact SH-4 state. NOFIT(x) wraps a "does not fit" test (left < n), FITS(x) a "fits" one
 * (left >= n). A build of the exact set compiles x itself. The untimed set (-DSA_FAST_UNTIMED: fast mode only, where the
 * runtime keeps c->slice_left at RECOMP_NONE - 1 and no field ends at a slice) compiles them to constants: every
 * segment and every batch the native's own data tests accept runs, which is what a huge slice gives F1 too, so the
 * state after a native is the same. The charges (left -= n) stay (statistics; ninja_native.c reads them for T after
 * a full segment), and so do the code-watch, FPU-mode and data exits and NATIVE_TEST_EXITS. No float result
 * changes: only where a native stops. (x is still evaluated, for its warnings; it has no side effects.) The set
 * with slices (-DSA_FAST_SLICES) keeps them: there a budget end is a yield point every engine meets on the same
 * instruction. */
#ifdef SA_UNTIMED_NOSLICE
#define NOFIT(x) ((void)(x), 0)
#define FITS(x) ((void)(x), 1)
#else
#define NOFIT(x) (x)
#define FITS(x) (x)
#endif

/* T = (x != 0), the other SR bits kept. */
#define SET_T(c, x) ((c)->sr = ((c)->sr & ~1u) | (u32)((x) != 0))

/* No 32-byte line of main-RAM offsets [o, o + n) (n >= 1, o + n <= RAM_SIZE)
 * holds watched code: plain host stores there do what the guest's would
 * (MEM_RAM_WATCH would not call mem_code_write, so no store can move
 * c->code_gen or raise an interrupt). */
static inline NATIVE_COMMON_UNUSED int ram_unwatched(u32 o, u32 n) {
    for (u32 l = o >> 5; l <= (o + n - 1) >> 5; l++)
        if (g_code_line[l]) return 0;
    return 1;
}

/* The same for the k lines from line l0 on, four flags at a time (little
 * endian on both hosts; k constant gives straight code). Reads up to three
 * flags past the last line: the caller makes sure l0 + k + 3 <= RAM_SIZE >> 5. */
FORCEINLINE NATIVE_COMMON_UNUSED int ram_unwatched_w(u32 l0, u32 k) {
    const u8 *L = g_code_line + l0;
    u32 acc = 0, i = 0;
    for (; i + 4 <= k; i += 4) { u32 w; memcpy(&w, L + i, 4); acc |= w; }
    if (i < k) { u32 w; memcpy(&w, L + i, 4); acc |= w & (0xFFFFFFFFu >> (32 - 8 * (k - i))); }
    return acc == 0;
}

/* A read range [a, a+n) inside main RAM, one mirror: there mem_read32 is a plain load at MEM_RAM_PTR (aligned or
 * not), so a native may read it directly. */
static inline NATIVE_COMMON_UNUSED int ram_in(u32 a, u32 n) {
    return n && MEM_RAM(a) && n <= RAM_SIZE - (a & (RAM_SIZE - 1));
}

/* The idle detector (sh4_ops.h idle_check) and a search answered in one step (game_native.c: the cwindex index, the list
 * walks in closed form). Does the search's first backward branch to target reset the detector? */
static inline NATIVE_COMMON_UNUSED int idle_resets(const Sh4 *c, u32 target) {
    return c->idle_target != target || c->mem_stores != c->idle_stores;
}

/* sh4_ops.h idle_state into the detector's own snapshot. On the 3DS the sixteen registers go as one block (raw words through
 * the VFP's registers: no value is interpreted). */
static inline NATIVE_COMMON_UNUSED void idle_snapshot(Sh4 *c) {
#if defined(__3DS__)
    u32 *const o = c->idle_snap;
    __asm__("vldmia %2, {s0-s15}\n\tvstmia %1, {s0-s15}"
            : "=m"(*(u32(*)[16])o) : "r"(o), "r"(c->r), "m"(*(const u32(*)[16])c->r)
            : "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11", "s12", "s13", "s14", "s15");
    o[16] = c->sr; o[17] = c->gbr; o[18] = c->mach; o[19] = c->macl; o[20] = c->pr; o[21] = c->fpul;
#else
    idle_state(c, c->idle_snap);
#endif
}

/* The idle detector after the m >= 1 backward branches (to target) of one search that stores nothing, the first of
 * which resets it (idle_resets). Passes 2..m count; every 4th compares the registers with the snapshot taken 4 passes
 * before and takes a new one. The search's pointer register differs in every pass (distinct nodes of an acyclic list;
 * the items' addresses), so no compare matches and nothing stops: what stays is the snapshot of the last 4th pass,
 * j = 1 + 4 * floor((m - 1) / 4). This takes it from the registers now; the caller puts in pass j's moving registers
 * and T. Returns j (0: no snapshot; the old snapshot words stay, as idle_check leaves them on a reset). */
static inline NATIVE_COMMON_UNUSED u32 idle_after(Sh4 *c, u32 target, u32 m) {
    c->idle_target = target;
    c->idle_stores = c->mem_stores;
    c->idle_passes = m - 1;
    if (m - 1 < 4) { c->idle_valid = 0; return 0; }
    c->idle_valid = 1;
    idle_snapshot(c);
    return 1 + 4 * ((m - 1) / 4);
}

/* Test builds (NATIVE_TEST_EXITS, NATIVE_SELFTEST): a deterministic
 * pseudo-random choice, true once in (mask + 1); each file keeps its own
 * seed and mask, so the test runs are unchanged. */
static inline NATIVE_COMMON_UNUSED int native_test_rng(u32 *seed, u32 mask) {
    *seed = *seed * 1103515245u + 12345u;
    return ((*seed >> 16) & mask) == 0;
}
