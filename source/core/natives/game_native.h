#pragma once

#include "core/recomp.h"

/* Native blocks for hot game and library loops outside the Ninja draw path
 * (game_native.c): a polling wait, list and array searches, block fill and
 * copy, PRS decompression and two small float loops. recomp_lookup_slow asks
 * game_native_lookup after native_lookup. Same contract and switches as
 * ninja_native.h: -DNO_NATIVE_GAME leaves them out, g_native_enabled = 0
 * (host: SA_NO_NATIVE=1) turns them off at run time. */

int game_native_lookup(u32 pc, RecompFront *fe);
/* the search over the placed objects with one player, 0x8C09133E, 0x8C0914BA, 0x8C0914BE, 0x8C0914C2: also called by
 * objfar.c, which stands in front of it, when it leaves a search to the game */
void gn_cull(Sh4 *c);

/* 1 (default): the collision world routine 0x8C028EC2's two loops answer their list searches from an index, exactly
 * as the walks would (game_native.c gn_cwa/gn_cwb; cwindex). 0: the walks (gn_lista, gn_listb).
 * 3DS config cwindex, host SA_CWI=0. Read at every run of the blocks. */
extern int g_cwi_on;

/* The searches answered in closed form (docs/design/natives.md, "The searches in closed form"): one pass over the data
 * with the loop's exact results, instruction count and idle-detector state, or the loop pass by pass when a condition
 * fails. A bit per search: WCF_LISTC the list search 0x8C02D2EE (game_native.c gn_listc), WCF_LISTE the list search
 * 0x8C029B58 (gn_liste), WCF_WALK the walk over a contact list 0x8C02D398 / 0x8C02D3E6 (game_native2.c g2_walk),
 * WCF_LISTD the item search 0x8C028C5E (gn_listd), WCF_KEYS the scan over motion keys 0x8C057C1C (gn_keys),
 * WCF_BSEARCH the search by halves 0x8C03FEE0 (gn_bsearch). WCF_BUILT: the searches that have a closed form in this
 * build; a bit outside it does nothing. Starts at WCF_BUILT; 0 = every search pass by pass.
 * 3DS config walkcf, host SA_WALKCF=mask. Read at every run of the blocks. */
#define WCF_LISTC 1
#define WCF_LISTE 2
#define WCF_WALK 4
#define WCF_LISTD 8
#define WCF_KEYS 16
#define WCF_BSEARCH 32
#define WCF_BUILT (WCF_LISTC | WCF_LISTE | WCF_WALK | WCF_LISTD | WCF_KEYS | WCF_BSEARCH)
#define WCF_MAX 4096u   /* the backward branches a closed-form answer covers (longer: the loop itself) */
extern int g_walkcf_on;

/* Small routines answered with less work (routines.h; docs/design/natives.md, "Small routines"): the same results,
 * instruction counts and idle-detector state (behind RTN_COPY, RTN_PIECES and RTN_LIGHTS the detector may hold something else, but
 * only where its next question starts it anew). A bit per routine; RTN_BUILT: the ones in this build, a bit outside it does
 * nothing. Starts at RTN_BUILT; 0 = as before. 3DS config routines, host SA_ROUTINES=mask. Read at every run of the blocks.
 * Nine of them (gn_path, gn_range, gn_pairs, gn_head, gn_hcopy, gn_state, gn_sprite, gn_pieces, gn_lights_...) have no older code behind
 * the switch: with the bit off the lookup leaves their entries to the generated code, so set it before the game starts (only the
 * hardware test's keymix changes it later: core/keymix.h). */
#define RTN_TREE 1      /* the search for a joint in a skeleton, 0x8C056678 (gn_tree) */
#define RTN_PATH 2      /* the place on a path at a given distance, 0x8C089738 (gn_path) */
#define RTN_NEAR 4      /* which objects of the level come near, 0x8C09133E (gn_cull) */
#define RTN_RANGE 8     /* whether an object is near enough to stay, 0x8C09190C and 0x8C091928 (gn_range) */
#define RTN_COPY 16     /* words copied into or out of video memory, 0x8C652480 (gn_copy) */
#define RTN_SCAN 32     /* the record scan, 0x8C664A3C (gn_scan) */
#define RTN_PRS 64      /* files unpacked, 0x8C04C5E0 (gn_prs) */
#define RTN_FIND 128    /* the search for a record, 0x8C64E6EE (gn_search) */
#define RTN_HEAD 256    /* a polygon header built from the drawing state, 0x8C654DA0 (gn_head) */
#define RTN_HCOPY 512   /* that header handed to the library, 0x8C655560 (gn_hcopy) */
#define RTN_PAIRS 1024  /* every object against every other, 0x8C0342E0 (gn_pairs) */
#define RTN_LINE 2048   /* a very long search along a line, 0x8C032D98: the matrix push it calls goes on along it (longline.h) */
#define RTN_STATE 4096  /* one item of that state set, header build and copy in it: 0x8C63FA28, 0x8C63FA58, 0x8C605568 (gn_state) */
#define RTN_SPRITE 8192 /* a small sprite drawn, with all that it calls, 0x8C63EEB4 (gn_sprite) */
#define RTN_PIECES 16384 /* the level's pieces that can move, made into collision triangles, 0x8C02907A (gn_pieces, pieces.h) */
#define RTN_LIGHTS 32768 /* a light that stands in the library's table many times: its work done once (gn_lights_..., lights.h) */
#define RTN_BUILT (RTN_TREE | RTN_PATH | RTN_NEAR | RTN_RANGE | RTN_COPY | RTN_SCAN | RTN_PRS | RTN_FIND | RTN_HEAD | RTN_HCOPY | \
                   RTN_PAIRS | RTN_LINE | RTN_STATE | RTN_SPRITE | RTN_PIECES | RTN_LIGHTS)
extern int g_routines;
