#pragma once
/* Sonic Adventure (DC PAL v1.003) game variables and entry points that the
 * port reads (and the warp machine writes), in one place: the warp
 * primitives (sawarp.h, warp.c), the scene classifier (scene.c), the bottom
 * screen's level info (bottom_info.c) and the boss gauge (pvr_hud.c). A
 * retarget to another game version changes them here. Main RAM, cached
 * mirror (0x8C......); scene.h describes most of them. The level names (SADX
 * level ids) are in one table, scene_level_name (scene.c). */
#include "core/types.h"
#include "core/hw/mem.h"

#define SA_V_GAMEMODE 0x8C7608B0u   /* u32: 4 action stage or boss, 5 field, 0x10 story start */
#define SA_V_LSTATE 0x8C7492F4u     /* u16 level state: 0xF = the level runs */
#define SA_V_LEVEL 0x8C7492FAu      /* u16 (s16) level, SADX ids; the act follows */
#define SA_V_ACT 0x8C7492FCu        /* u16 */
#define SA_V_NEXT_LEVEL 0x8C749302u /* u16 */
#define SA_V_NEXT_ACT 0x8C749304u   /* u16 */
#define SA_V_CHAR 0x8C749308u       /* u16 */
#define SA_V_PREV_LEVEL 0x8C7492F6u /* u16 the previous level: written by the level load (current to previous, then
                                       next to current); a stage's pause-menu Quit asks for it (warp_doors.h) */
#define SA_V_PREV_ACT 0x8C7492F8u   /* u16 the previous act (an area of a field) */
#define SA_V_ENTRANCE 0x8C749306u   /* u16 the entrance: which start of a field's area the next arrival uses (0 the
                                       area's main way in: the station, the tunnel, the plaza) */
#define SA_V_EXIT_REQ 0x8C19DD64u   /* u16 level-exit request: 3 = go to the next level/act */
#define SA_V_EVENT 0x8C19C030u      /* s32 running event, -1 = none */
#define SA_V_CTRL 0x8C19E2E8u       /* u8 control on */
#define SA_V_CTRL_P1 0x8C19E2E9u    /* u8 player 1 control on */
#define SA_V_LIVES 0x8C752B20u      /* s8 lives (4 at a story start, minus one per death) */
#define SA_V_RINGS 0x8C752B24u      /* s16 rings in hand (the HUD's counter) */
#define SA_V_TIME_MIN 0x8C752B21u   /* s8 minutes of the stage timer (routine 0x8C08A664 compares with 99) */
#define SA_V_TIME_SEC 0x8C752B22u   /* s8 seconds */
#define SA_V_TIME_FRAMES 0x8C752B23u /* s8 frames, shown as the hundredths (MM:SS:CC) */
#define SA_V_CASINO_BANK 0x8CAF3490u /* s32 Sonic's Casinopolis: the rings banked in the vault (STG09's data, valid only
                                        while level 9 is loaded; 0 at its load from the field; act changes keep it) */
#define SA_CASINO_VAULT 400         /* the vault opens at 400 banked rings ("O KINWALL", "O KIN": signed >= 400) */
#define SA_V_VMS_SAVE 0x8C8A1150u   /* u32 the VMS library is saving a file (no request then) */
#define SA_V_VSYNC_CB 0x8C8A2EFCu   /* u32 Kamui vsync callback: inside MOVIE.BIN while a movie plays */
#define SA_V_PLAYER1 0x8C78C5A8u    /* u32 player 1's work (pwp), 0 = no player object yet (upgrades assist) */
#define SA_V_EVFLAGS 0x8C799860u    /* u8[512] the story's event flags, 1 = set (the upgrades are some of them) */
#define SA_V_EF_STORY_SONIC 0x8C7998A8u /* u8 event flag 0x48 (inferred: Sonic's story finished); one of the story
                                           conditions that let Tails follow Sonic in Emerald Coast, Twinkle Park 1-2,
                                           Speed Highway 1 and 3, Red Mountain 1-2, Lost World 1-2 and Final Egg
                                           (the warp machine's follower setting, warp.h; a test setting only) */
#define SA_V_NO_FOLLOWER 0x8C78C18Cu /* u32 the game's "no follower now" word: non-zero, the follower check gives
                                        Sonic no Tails; read by that check, the follower loader (which clears it
                                        when it makes Tails) and the AI; set and cleared by Twinkle Park's and Lost
                                        World's stage code. Not part of the save (the warp machine's tails
                                        setting, warp.h) */
#define SA_V_DEMO 0x8C1BFD60u      /* u32 an attract-mode demo is playing (set from its start on the title
                                       screen until the title loads again; game mode 4/5 meanwhile) */
#define SA_V_MENU_POOL 0x8C760CF0u  /* u8 a counter of the menu module's memory pool (scene.h) */
#define SA_V_PAUSE_SEL 0x8C74930Cu  /* u16 the pause menu's cursor, 0 (Continue) when it opens; Up from 0 wraps to the
                                       last item, Quit (a field: Continue, Quit; a stage: Continue, Restart, Quit) */
#define SA_MOVIE_LO 0x8CEB0000u     /* MOVIE.BIN overlay (184,592 bytes) */
#define SA_MOVIE_HI 0x8CEE0000u

/* the bottom screen's course progress (bottom_info.c) */
#define SA_V_PLAYER0 0x8C78C548u    /* the first player object */
#define SA_V_RESTART 0x8C78C4D0u    /* the restart point */
#define SA_V_OBJLIST 0x8C79A30Cu    /* the object list */
#define SA_V_SET_FIRST 0x8C79A318u  /* the level's SET entries: first, count */
#define SA_V_SET_COUNT 0x8C79A31Cu
#define SA_FN_SAVE_POINT 0x0C064E80u /* object main routines, compared without the P1 bits */
#define SA_FN_CAPSULE 0x0C062580u
#define SA_FN_BALLOON 0x0C059D60u

/* Reads of main RAM at a game address (any mirror), unaligned allowed. */
static inline u32 sa_rd8(u32 a) { return g_ram[a & (RAM_SIZE - 1)]; }
static inline u32 sa_rd16(u32 a) { u16 v; memcpy(&v, g_ram + (a & (RAM_SIZE - 1)), 2); return v; }
static inline u32 sa_rd32(u32 a) { u32 v; memcpy(&v, g_ram + (a & (RAM_SIZE - 1)), 4); return v; }
/* size 1, 2 or 4 bytes */
static inline u32 sa_rd(u32 a, int size) { return size == 1 ? sa_rd8(a) : size == 2 ? sa_rd16(a) : sa_rd32(a); }
