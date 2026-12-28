#pragma once
/* Sonic Adventure (DC PAL v1.003) warp primitives: the game variables, their
 * reads and the one write primitive the warp machine (warp.c, warp.h) is
 * built on (the variables and reads: sa_vars.h). The machine writes only what the game's own API functions write
 * (SetCharacter 0x8C04F692, SetNextLevelAndAct 0x8C04F794), from guest state
 * alone, between frames, so a run stays as deterministic as any other
 * (interpreter == recompiled) and no code byte changes.
 *
 * Warps, the story's character and the assists go through warp.h, which logs
 * every write as a poke: line so a session replays: warp_arm (a level/act,
 * from the 3DS Menu, the host's SA_WARP_SCRIPT or the warp bot),
 * warp_status, warp_set_story_char (written at the story start, game mode
 * 0x10, before the game's ChangeCharacter runs: a character written later, at
 * a level change, skips the k_mot/b_mot loads and Big hangs in an assert
 * loop) and warp_set_lives. Do not write these variables directly: such a
 * write is not in the session log.
 *
 * Level ids are SADX's (scene.c has the names); character ids are in the
 * enum below. docs/COVERAGE.md describes the method.
 *
 * Every guest-RAM write goes through sa_write(), the one write primitive:
 * a direct main-RAM store that does not bump the store counter (the idle-loop
 * detector's counter), with the code-line watch of a guest store and
 * idle_skip_reset() after it. The warp machine (warp.c), which
 * logs and replays every write as a poke: line, uses it for recording and
 * for replay alike, so both sides change the state the same way. */
#include "core/types.h"
#include "core/game/sa_vars.h" /* the game variables (SA_V_*) and the sa_rd* reads */

enum { SA_CHAR_SONIC = 0, SA_CHAR_TAILS = 2, SA_CHAR_KNUCKLES = 3, SA_CHAR_AMY = 5, SA_CHAR_GAMMA = 6,
       SA_CHAR_BIG = 7 };

/* The one write primitive (between frames only): stores size (1, 2, 4) bytes
 * of v at main-RAM address a, as a guest store would minus the store counter,
 * then idle_skip_reset(). */
void sa_write(u32 a, int size, u32 v);

/* The game's start of (lv, act) for character ch: the address of its row in the character's start table {s16 level, s16
 * act, f32 x, y, z, s32 y angle}, 0 without one. The six tables lie one behind the other from SA_STARTS to SA_STARTS_END,
 * each ended by its row of level 43. A level load puts the player there when it has no restart point for the act. */
#define SA_STARTS 0x8C19C438u
#define SA_STARTS_END 0x8C19D964u
#define SA_START_ROW 0x14u
u32 sa_start_row(int ch, int lv, int act);

/* the player can move: game mode 4/5, the level runs, control on, no event, no exit request */
int sa_free_play(void);
/* the game itself asks to leave the level (goal, beaten boss, a field exit, game over) */
int sa_game_exit_pending(void);
