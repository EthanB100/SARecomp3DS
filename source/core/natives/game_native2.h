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
