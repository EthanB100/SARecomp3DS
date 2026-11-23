#pragma once
/* Upgrades assist table (warp_upgrades.c). */
#include "core/types.h"

typedef struct WarpUpgrade {
    u8 ch;            /* character id (sawarp.h); 0xFF ends the table */
    u8 size;          /* 1, 2 or 4 bytes */
    u32 addr;         /* main-RAM address */
    u32 bits;         /* the value written (the event flags: exactly 1) */
    const char *name; /* short, no spaces: logged as "upgrade:<name>" */
} WarpUpgrade;
extern const WarpUpgrade g_warp_upgrades[];
