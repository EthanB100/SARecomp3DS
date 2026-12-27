/* The switch of the draw natives' second pass (ninja_native.h g_nj_draw). A file of its own: a global defined in
 * ninja_native.c would share a section anchor there and move the loads of untouched functions. */
#include "core/natives/ninja_native.h"

int g_nj_draw = NJD_DEFAULT;
int g_nj_lt_ok;
int g_nj_clip = NJC_DEFAULT; /* the near clip as plain code (ninja_native.h) */
int g_offscreen;             /* what lies outside the picture (offscreen.h) */
int g_off_wide;              /* ... with sides 50 dots out, for Stronger 3D */
NjOut g_nj_out;
