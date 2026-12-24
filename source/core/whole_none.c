/* The whole functions' tables when the generated set has none (whole.h; no source/recomp_fast/recomp_whole.c). Weak, so the
 * generated ones replace them; in a file of their own, so no compiler sees the empty values where the tables are read. */
#include "core/whole.h"

__attribute__((weak)) const WholeRow g_whole_rows[1] = {{0}};
__attribute__((weak)) const unsigned g_whole_row_count = 0;
__attribute__((weak)) const WholeRange g_whole_ranges[1] = {{0}};
__attribute__((weak)) RecompFn g_whole_behind[1] = {0};
__attribute__((weak)) const u32 g_whole_backs[1] = {0};
__attribute__((weak)) const unsigned g_whole_back_count = 0;
__attribute__((weak)) const u32 g_whole_cell_pc[1] = {0};
__attribute__((weak)) const unsigned g_whole_cell_count = 0;
__attribute__((weak)) WholeCell g_whole_cell[1] = {{0}};
#if WHOLE_BUILT && !defined(__3DS__)
__attribute__((weak)) const WholeSite g_whole_sites[1] = {{0}};
__attribute__((weak)) const unsigned g_whole_site_count = 0;
#endif
