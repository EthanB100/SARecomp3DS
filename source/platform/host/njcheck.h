#pragma once
/* Host only: the switch and the self-check of the draw natives' second pass (core natives/ninja_native.h g_nj_draw;
 * docs/design/natives.md, "Strips bound for a RAM list", "The clip walk's all-in runs" and "The lighting clamp in
 * integer"). ninja_native.c calls these only in host builds.
 *
 *   SA_NJ_CLIP=mask    the bits of g_nj_clip (default NJC_DEFAULT; 0: the walk and the clipper segment by segment)
 *   SA_OFFSCREEN=mask  the bits of g_offscreen (default 0 here, 7 in the apps): what lies outside the picture is not sent
 *                      to the TA. At exit a line says what was left out
 *   SA_OFFSCREEN_WIDE=1  with it: the wide sides of 3D above 15 px (g_off_wide), 50 dots out instead of 32
 *   SA_NJ_DRAW=mask    the bits of g_nj_draw (default NJD_DEFAULT; 0: the first pass, as before)
 *   SA_NJ_CHECK=1      (on by default in a -DNATIVE_SELFTEST build, the native-selftest gate's) the self-check:
 *                      sampled runs of the RAM sink (the first SA_NJ_FIRST, default 256, then every
 *                      SA_NJ_EVERY-th, default 64; 1 checks every run) run again in the interpreter from a snapshot
 *                      of the CPU, the store queues, QACR0/1, all 16 MB and the code-line table, for as many
 *                      instructions as the sink charged; every register, T, fr, fpul, the PC it reaches, the slice,
 *                      both store queues, QACR, all 16 MB, the code-line table, code_gen and irq_dirty must be equal,
 *                      and a declined run must have changed nothing. The program goes on from the sink's own state.
 *                      At exit: "selftest nj_txram calls N checks C fails F short S declines D (changed X) insns I"
 *                      (short: an interpreter run that stopped before the sink's count, a failure too; declines: the
 *                      sampled runs that returned 0, X of them changed something, a failure too). A mismatch prints
 *                      "selftest MISMATCH nj_txram" (the first 40 with their differences) */
#include "core/sh4.h"

typedef int (*NjcTxFn)(Sh4 *c, s32 *pleft, u32 gen);
/* The RAM sink's run (tx_ram_fused), checked when SA_NJ_CHECK samples it. */
int njc_txram(Sh4 *c, s32 *pleft, u32 gen, NjcTxFn fn);

/* The clip walk's run of all-in triangles (cw_run, NJD_CWRUN), checked the same way under SA_NJ_CHECK (its own
 * sample count): the interpreter runs from the triangle head 0x8C037D5A for as many instructions as the run charged,
 * with every pref of a store-queue address taken as a record of the vertex instead of a send (the run keeps its
 * vertices pending: neither run sends anything to the TA). The recorded vertices (address and eight words, in order)
 * must equal the ones the run appended to w at *pnp, the store queues the snapshot's with the run's last two
 * vertices in their halves, and everything else as for the sink. Line at exit: "selftest nj_cwrun calls N checks C
 * fails F short S declines D (changed X) verts V insns I". */
typedef u32 (*NjcCwFn)(Sh4 *c, s32 *pleft, u32 gen, u32 *pnp, u32 *pa0);
u32 njc_cwrun(Sh4 *c, s32 *pleft, u32 gen, u32 *pnp, u32 *pa0, u32 (*w)[8], NjcCwFn fn);

/* The lighting's batch with the clamp in integer (lt_clamp_loop, NJD_LTCLAMP), checked the same way under
 * SA_NJ_CHECK (its own sample count): the interpreter runs from the loop head 0x8C0373D2 for as many instructions as
 * the batch charged and must stand at the PC it returned (0x8C0373D2 or the tail 0x8C037436) with everything equal as
 * for the sink. Line at exit: "selftest nj_light calls N checks C fails F short S passes P
 * insns I". */
typedef u32 (*NjcLtFn)(Sh4 *c, s32 *pleft, u32 n);
u32 njc_ltclamp(Sh4 *c, s32 *pleft, u32 n, NjcLtFn fn);
