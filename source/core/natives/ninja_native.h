#pragma once

#include "core/recomp.h"
#include "core/natives/offscreen.h" /* g_offscreen, g_nj_out: what lies outside the picture is not sent */

/* Native blocks: hand-written exact C replacements for the hottest SH-4
 * loops (ninja_native.c). recomp_lookup_slow asks native_lookup first, so a
 * native block wins for its PC while its code bytes match. Build with
 * -DNO_NATIVE_NINJA to leave them out; g_native_enabled = 0 (host:
 * SA_NO_NATIVE=1) switches them off at run time. Like recompiled blocks they
 * are only used while g_recomp_enabled is set. */

int native_lookup(u32 pc, RecompFront *fe);

/* recomp.c: is [lo, lo+bytes) still the code with this FNV-1a hash? Caches
 * the verdict per chunk epoch in `epoch` and `ok` (ok bit 1 = checked, bit 0
 * = match) and watches the bytes for stores, exactly like a generated block. */
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok);

extern int g_native_enabled;
extern u64 g_native_insns; /* guest instructions run by native blocks (sh4_run folds Sh4.native_insns into it) */
/* A native's exit counts its instructions (statistics only: the perf: line, iprof, the host's lines): a
 * 32-bit add through c, on a line the natives touch anyway, instead of a literal load of the global's
 * address (a D-side read of the native's pool line) and a 64-bit add; sh4_run adds the field to g_native_insns when it
 * returns. */
#define NATIVE_INSNS(c, n) ((c)->native_insns += (u32)(n))
/* The textured strip submit's fused strips (ninja_native.c, tx_fused and
 * tx_env_fused: whole strips at once, their vertices to the TA in one
 * ta_strips call): 0 (host: SA_NO_FUSED=1) sends every strip through the
 * per-vertex segments, for A/B checks. */
extern int g_tx_fused;
/* The measuring key draw_skip (the hardware test's test key, docs/CONFIG.md "Test keys"; the host runner's
 * SA_DRAW_SKIP): measurement only, 0 (off) by default, and the picture is wrong while it is on. Bit 1
 * (DRAW_SKIP_LIGHT): the palette lighting 0x8C037350 returns at once from its entry: it keeps its store into gbr+64
 * and charges the instructions and the store count a run without a clamped palette index would; the vertex buffer's
 * fourth words and the offset-colour table 0x8C03D760 keep what they held. A model whose lighting would write past
 * the vertex buffer's region (0x8C7B0C00: the game's own overflow into file buffers) or the tables' (0x8C03EC00) is
 * lit as today. Bit 2 (DRAW_SKIP_STRIPS): the textured
 * strip submit's fused strips (tx_fused, tx_env_fused: every vertex to the TA polygon FIFO) build and send no
 * vertices; their counts, index and UV pointers, the strip counter at gbr+68, r14 (the list pointer), the charge
 * and the store count advance as today, and fr0-fr6, fpul and the store-queue halves are today's too (the last
 * strip's last two vertices are built for them; a stale queue word would reach the file buffers through the
 * transform's overflowing fourth words when the game skips a model's lighting). Built in the
 * hardware test and the host runner only (docs/CONSOLE_TESTING.md, "The measuring key draw_skip"). */
#if !defined(__3DS__) || defined(SA_HWTEST)
#define DRAW_SKIP_BUILT 1
#define DRAW_SKIP_LIGHT 1
#define DRAW_SKIP_STRIPS 2
extern int g_draw_skip;
#else
#define DRAW_SKIP_BUILT 0
#endif
/* The draw natives' second pass (docs/design/natives.md, "Strips bound for a RAM list", "The clip
 * walk's all-in runs" and "The lighting clamp in integer"), a bit per change, read at every run of the natives.
 * The state is identical either way:
 *   NJD_TXRAM   1  the textured strip submit's plain strips whose store queues name main RAM (both QACRs area 3)
 *                  written straight to RAM, whole strips at once, instead of one segment and one flush a vertex
 *   NJD_CWRUN   2  the near-clip walk's runs of all-in triangles bound for the TA batched: their vertices kept and
 *                  sent with the strip's closing vertex in one ta_strips call, instead of one store-queue vertex and
 *                  one ta_strip_vertex each
 *   NJD_LTCLAMP 4  the lighting's palette index clamped in integer after one conversion (ltclamp.h), instead of
 *                  four float compares a pass; off by default (its boot sample logs
 *                  "nj clamp: N of N"); used only in a session whose boot sample held (g_nj_lt_ok)
 *   NJD_ONCE    8  a mesh set's plain strips in one piece, from the call to the return (texstrips.h): everything asked
 *                  once, and each vertex written straight into the captured triangles (or, with bit 1, the RAM list)
 * NJD_BUILT: the bits that exist in this tree (a bit outside it does nothing); NJD_DEFAULT: the bits on by default.
 * g_tx_fused = 0 turns NJD_TXRAM, NJD_CWRUN and NJD_ONCE off too. 3DS config njdraw, host SA_NJ_DRAW=mask. Defined in njdraw.c
 * (a file of its own: a global defined in a natives' file moves the code of untouched functions through the section
 * anchor). */
#define NJD_TXRAM   1
#define NJD_CWRUN   2
#define NJD_LTCLAMP 4
#define NJD_ONCE    8
#define NJD_BUILT   (NJD_TXRAM | NJD_CWRUN | NJD_LTCLAMP | NJD_ONCE)
#define NJD_DEFAULT (NJD_TXRAM | NJD_CWRUN | NJD_ONCE)
extern int g_nj_draw;
/* NJD_LTCLAMP's boot sample: 0 not made yet, 1 held, -1 failed (set at the first native lookup; njdraw.c) */
extern int g_nj_lt_ok;
/* The near clip as plain code (nearclip.h; docs/design/natives.md, "The near clip as plain code"), a bit per part,
 * read at every run of the walk. The state is identical either way:
 *   NJC_DROP    1  the triangles of a strip that lie wholly in front of the near plane skipped in one loop
 *   NJC_CUT     2  a triangle with one or two vertices in front cut by one routine, without the clipper's six entries
 *   NJC_WALK    4  whole strips walked in locals, their vertices sent in one batch (a strip the near plane passes
 *                  through only with bit 2)
 * NJC_BUILT: the bits that exist in this tree. 3DS config njclip, host SA_NJ_CLIP=mask. Defined in njdraw.c. */
#define NJC_DROP    1
#define NJC_CUT     2
#define NJC_WALK    4
#define NJC_BUILT   (NJC_DROP | NJC_CUT | NJC_WALK)
#define NJC_DEFAULT NJC_BUILT
extern int g_nj_clip;
