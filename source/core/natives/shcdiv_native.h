#pragma once

#include "core/recomp.h"

/* Native blocks for the SHC division helpers of 1ST_READ (shcdiv_native.c): __divls, __divlu, __modls and
 * __modlu at 0x8C10C99C-0x8C10CC77, the integer division routines of Hitachi's SH C compiler runtime, with the
 * same contract as ninja_native.c. recomp_lookup_slow asks shcdiv_native_lookup after the other natives.
 * -DNO_NATIVE_SHCDIV leaves them out; g_native_enabled = 0 (host: SA_NO_NATIVE=1) switches them off at run
 * time like the other natives. */

int shcdiv_native_lookup(u32 pc, RecompFront *fe);

extern u64 g_shcdiv_insns; /* guest instructions run by these blocks (also counted in g_native_insns) */
