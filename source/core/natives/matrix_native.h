#pragma once

#include "core/recomp.h"

/* Native blocks for the Ninja library's matrix functions (matrix_native.c):
 * push/pop, load/store, translate, rotate, scale, point transforms and the
 * 4x4 inverse at 0x8C638E00-0x8C63A9FF, plus the determinant at 0x8C64F32C.
 * recomp_lookup_slow asks matrix_native_lookup right
 * after native_lookup; a block is used only while its code bytes match.
 * -DNO_NATIVE_MATRIX leaves them out; g_native_enabled = 0 (host:
 * SA_NO_NATIVE=1) switches them off together with the other native blocks.
 * Their instructions count in g_native_insns. */

int matrix_native_lookup(u32 pc, RecompFront *fe);
