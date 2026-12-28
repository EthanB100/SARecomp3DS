/* The switch of the draw natives' second pass (ninja_native.h g_nj_draw). A file of its own: a global defined in
 * ninja_native.c would share a section anchor there and move the loads of untouched functions. */
#include "core/natives/ninja_native.h"

int g_nj_draw = NJD_DEFAULT;
int g_nj_lt_ok;
int g_nj_clip = NJC_DEFAULT; /* the near clip as plain code (ninja_native.h) */
int g_offscreen;             /* what lies outside the picture (offscreen.h) */
int g_off_wide;              /* ... with sides 50 dots out, for 3D above 15 px */
int g_unseen_on;             /* ... and a model there left at once (unseen.h) */
u32 g_unseen_left;
NjOut g_nj_out;
