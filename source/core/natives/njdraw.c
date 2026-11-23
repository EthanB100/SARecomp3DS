/* The switch of the draw natives' second pass (ninja_native.h g_nj_draw). A file of its own: a global defined in
 * ninja_native.c would share a section anchor there and move the loads of untouched functions. */
#include "core/natives/ninja_native.h"

int g_nj_draw = NJD_DEFAULT;
int g_nj_lt_ok;
