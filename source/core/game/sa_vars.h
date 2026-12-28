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
#define SA_LEVEL_BOSS_FIRST 15      /* the boss levels, Chaos 0 to E-101 mkII: the game's level load puts the rings */
#define SA_LEVEL_BOSS_LAST 25       /* to 0 for the levels up to 14, 35 and 38 only (8C04E3AA), not for these */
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
#define SA_V_STORY_IDX 0x8C78B39Du /* u8 the title's story index (0 Sonic, 1 Tails, 2 Knuckles, 3 Amy, 4 Big, 5 Gamma,
                                       6 the last story): the title's Adventure sets it with the character; the story
                                       start's recap of the story so far (game mode 0x11) shows that story's */
#define SA_V_LAST_STORY 0x8C1BFF5Cu /* u32 the last story chosen (1) or not: the title's Adventure sets it with the
                                       story index, the title's load (game mode 0xA) writes it too */
#define SA_V_RESET_LATCH 0x8C19E320u /* u8 the soft reset is under way: set (0x8C050AC2) while A+B+X+Y+START are
                                       held, the game then leaves for the title by itself (any mode, the recap's -2
                                       return too) and clears it once the title runs (0x8C050AC8, game mode 0xB) */
#define SA_V_MENU_POOL 0x8C760CF0u  /* u8 a counter of the menu module's memory pool (scene.h) */
#define SA_V_PAUSE_SEL 0x8C74930Cu  /* u16 the pause menu's cursor, 0 (Continue) when it opens; Up from 0 wraps to the
                                       last item, Quit (a field: Continue, Quit; a stage: Continue, Restart, Quit) */
/* Where the SH-4 waits between two game frames (fps60.h has the main loop's pacing): the main loop's frame wait,
 * its spin while the vsync countdown is above 0, with the main loop's return address in pr; and the render wait it
 * calls next (its loop, the frame wait's return address saved at @(8,r15), and above the render wait's 40 bytes the
 * frame wait's own saved pr, the main loop's return address when the main loop called it; the frame wait has a second
 * caller, at 0x8C053ADE/0x8C053AE4, after the main loop has ended). The warp machine writes the game mode only there
 * (warp.h warp_set_cpu). */
#define SA_PC_FRAME_WAIT_LO 0x8C051794u
#define SA_PC_FRAME_WAIT_HI 0x8C05179Au
#define SA_PC_FRAME_WAIT_RET 0x8C05399Eu
#define SA_PC_RENDER_WAIT_LO 0x8C641F98u
#define SA_PC_RENDER_WAIT_HI 0x8C641FC0u
#define SA_PC_RENDER_WAIT_RET 0x8C0517E2u
#define SA_RENDER_WAIT_FW_PR 40u /* r15 + this in the render wait's loop: the frame wait's saved pr */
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
#define SA_FN_SCENE_CHANGER 0x0C0349CCu /* "C SCENECHANGER"; its z angle: level << 8 | entrance << 4 | act it leads to */
#define SA_FN_BALLOON 0x0C059D60u

/* Reads of main RAM at a game address (any mirror), unaligned allowed. */
static inline u32 sa_rd8(u32 a) { return g_ram[a & (RAM_SIZE - 1)]; }
static inline u32 sa_rd16(u32 a) { u16 v; memcpy(&v, g_ram + (a & (RAM_SIZE - 1)), 2); return v; }
static inline u32 sa_rd32(u32 a) { u32 v; memcpy(&v, g_ram + (a & (RAM_SIZE - 1)), 4); return v; }
/* size 1, 2 or 4 bytes */
static inline u32 sa_rd(u32 a, int size) { return size == 1 ? sa_rd8(a) : size == 2 ? sa_rd16(a) : sa_rd32(a); }
