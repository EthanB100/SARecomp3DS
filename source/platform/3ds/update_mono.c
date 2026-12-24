/* Monocypher 4's main file (third_party/monocypher/monocypher.c, unchanged) for the update check's Ed25519 check
 * (update_sig.c). It is compiled here, not from its own folder, so that the Makefile needs no folder of its own and
 * the hardware test and the benchmark builds get none of it (SETTINGS_ON, hw.h); the optional Ed25519 file cannot
 * share this file's unit (both define a hash_reduce). Host: -DUPD_NO_3DS. */
#ifndef UPD_NO_3DS
#include "hw.h"
#endif

#if defined(UPD_NO_3DS) || SETTINGS_ON
#include "third_party/monocypher/monocypher.c"
#endif
