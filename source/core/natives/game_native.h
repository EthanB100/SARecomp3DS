#pragma once

#include "core/recomp.h"

/* Native blocks for hot game and library loops outside the Ninja draw path
 * (game_native.c): a polling wait, list and array searches, block fill and
 * copy, PRS decompression and two small float loops. recomp_lookup_slow asks
 * game_native_lookup after native_lookup. Same contract and switches as
 * ninja_native.h: -DNO_NATIVE_GAME leaves them out, g_native_enabled = 0
 * (host: SA_NO_NATIVE=1) turns them off at run time. */

int game_native_lookup(u32 pc, RecompFront *fe);

/* 1 (default): the collision world routine 0x8C028EC2's two loops answer their list searches from an index, exactly
 * as the walks would (game_native.c gn_cwa/gn_cwb; cwindex). 0: the walks (gn_lista, gn_listb).
 * 3DS config cwindex, host SA_CWI=0. Read at every run of the blocks. */
extern int g_cwi_on;

/* The collision list walks answered in closed form (docs/design/natives.md, "The list walks in
 * closed form"): one pass over the nodes with the walk's exact results, instruction count and idle-detector state,
 * or the walk node by node when a condition fails. A bit per walk: WCF_LISTC the key search 0x8C02D2EE
 * (game_native.c gn_listc), WCF_LISTE the key search 0x8C029B58 (gn_liste), WCF_WALK the proximity walk 0x8C02D398 /
 * 0x8C02D3E6 (game_native2.c g2_walk), WCF_LISTD the item search 0x8C028C5E (gn_listd). WCF_BUILT: the walks that
 * have a closed form in this build; a bit outside it does nothing. Starts at WCF_BUILT; 0 = the walks node by node.
 * 3DS config walkcf, host SA_WALKCF=mask. Read at every run of the blocks. */
#define WCF_LISTC 1
#define WCF_LISTE 2
#define WCF_WALK 4
#define WCF_LISTD 8
#define WCF_BUILT (WCF_LISTC | WCF_LISTE | WCF_WALK)
#define WCF_MAX 4096u   /* the most backward branches a closed-form answer covers (longer: the walk itself) */
extern int g_walkcf_on;
