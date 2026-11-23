/* The function tier's tables when source/recomp has none (no recomp_funcs.c: generated only with
 * tools/recomp/sh4recomp.py --funcs; recomp_func.h). Weak, so the generated table replaces them; in a
 * file of their own, so no compiler sees the empty values where the tables are read. */
#include "core/recomp_func.h"

__attribute__((weak)) const RecompFuncMember g_recomp_func_members[1] = {{0, 0, 0}};
__attribute__((weak)) const RecompFunc g_recomp_funcs[1] = {{0, 0, 0, 0}};
__attribute__((weak)) const unsigned g_recomp_func_count = 0;
