#pragma once
/* The glowing trails' switch and lookup, apart from the functions (trails.h), for the files that only ask for them. */
#include "core/recomp.h"

/* Config trails, the PC runner's SA_TRAILS: 1 the library's two calls, 2 the steps of Tails' trails, 4 the plain models. 0: the
 * game's own code. */
#define TRL_CALLS 1
#define TRL_STEPS 2
#define TRL_MODELS 4
#define TRL_BUILT (TRL_CALLS | TRL_STEPS | TRL_MODELS)
extern int g_trails;
int trails_lookup(u32 pc, RecompFront *fe);
