/* The switch of the collision list walks in closed form (game_native.h g_walkcf_on; walkcf.h). A file of its own:
 * defined in game_native.c it shares g_cwi_on's section anchor there and moves gn_cwa's and gn_cwb's loads of it. */
#include "core/natives/game_native.h"

int g_walkcf_on = WCF_BUILT;
