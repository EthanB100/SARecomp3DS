#pragma once

#include "core/recomp.h"

/* More native blocks for hot game and library code (game_native2.c): the
 * Ninja mesh-set loop with its material and polygon-header subroutines, the
 * Ninja model draw entries with their cull, the Kamui context save/restore,
 * two collision list walks and libm's atanf, asinf and atan2. lookup_blocks (recomp.c)
 * asks game_native2_lookup after game_native_lookup. Same contract and
 * switches as game_native.h: -DNO_NATIVE_GAME2 leaves them out,
 * g_native_enabled = 0 (host: SA_NO_NATIVE=1) turns them off at run time,
 * -DNATIVE_TEST_EXITS adds pseudo-random exits, -DGAME2_SELFTEST (and
 * -DNATIVE_SELFTEST) checks sampled runs against the interpreter (host). */

int game_native2_lookup(u32 pc, RecompFront *fe);

/* Routines answered in one go instead of instruction by instruction (onepass.h; docs/design/natives.md, "One pass"): the
 * same words, registers, instruction and store counts as the game's own code, or that code when a condition fails. A bit
 * per routine: ONEPASS_NORMALS the vertex normals of a morphed mesh, 0x8C0563AC (g2_normals); ONEPASS_CONTEXT Kamui's
 * context copied before and after a model draw, 0x8C605CEC and 0x8C605D4A (g2_kctx; 0 = one instruction after the
 * other, as before); ONEPASS_ARCS the maths library's asin 0x8C10E4EC and atan2 0x8C10E5E0 and 0x8C10D038 (g2_asin, g2_atan2,
 * g2_atan2w); ONEPASS_SMALL a small see-through model drawn in one piece (smallmodel.h; only with ONEPASS_MODEL and the draw
 * glue). ONEPASS_BUILT: the routines that are built; a bit outside it does nothing. Starts at ONEPASS_BUILT;
 * 0 = none in one go. 3DS config onepass, host SA_ONEPASS=mask. Read at every run of the natives. */
#define ONEPASS_NORMALS 1
#define ONEPASS_CONTEXT 2
#define ONEPASS_SETS 4
#define ONEPASS_MODEL 8
#define ONEPASS_ARCS 16
#define ONEPASS_SMALL 32
#define ONEPASS_BUILT (ONEPASS_NORMALS | ONEPASS_CONTEXT | ONEPASS_SETS | ONEPASS_MODEL | ONEPASS_ARCS | ONEPASS_SMALL)
extern int g_onepass;

/* The two arcs for another native (water.c), as the called forms of the whole functions give them: atan2(fr4, fr5) of 0x8C10D038 and
 * asin(fr4) of 0x8C10E4EC, the result in fr0; every register that the game's code may change is changed. 0: it says no, nothing done. */
int g2_arc_tan2(Sh4 *c);
int g2_arc_sin(Sh4 *c);
