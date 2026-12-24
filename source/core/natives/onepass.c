/* The switch of the routines answered in one go (game_native2.h g_onepass; onepass.h). A file of its own, as walkcf.c: a
 * global defined in game_native2.c would share a section anchor there and move the loads of untouched functions. */
#include "core/natives/game_native2.h"

int g_onepass = ONEPASS_BUILT;
