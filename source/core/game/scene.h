#pragma once
/* Scene classifier: every field of Sonic Adventure (DC PAL v1.003) as movie,
 * cutscene, gameplay, menu, loading or saving, from the game's own state.
 * Reads main RAM only (between frames), so it never changes emulated state.
 * Used by the host runner's scene map (platform/host/scenelog.c,
 * SA_SCENELOG) and the warp machine (warp.c: the results latch).
 *
 * The variables (1ST_READ.BIN and its Katana libraries; found by RAM snapshot
 * diffs over the play3 and play2 replays and checked against frame dumps and
 * the code that uses them; see docs/design/3ds-performance.md, "Scene maps"):
 *
 *   0x8C7608B0 u32  game mode: 1 SEGA logo (boot, and the return to the
 *                   title after a demo), 8 boot movies, A/B title and menus,
 *                   0x10 start of a story, 4 action stage or boss,
 *                   5 adventure field (level code also tests 9, trial)
 *   0x8C7492F4 u16  level state: 0x15/0x16 load, 4 level start (fade-in,
 *                   title or mission card, about 100 frames), 0xF running,
 *                   0x10 paused, 7 restart chosen on the pause menu, 6 death,
 *                   8 last death (game over), 2/3 restart after a death,
 *                   0x12/0x13 GAME OVER screen, 5 level end (save,
 *                   fade-out), 9 exit to another level, 0x11/0/1 level
 *                   change, 0xD/0x14 demo end/switch; 0x15 all through the
 *                   menus
 *   0x8C7492FA u16  level (SADX IDs: 1 Emerald Coast, 15 Chaos 0, 26
 *                   Station Square, ...), 0x8C7492FC u16 act
 *   0x8C19C030 s32  event (story cutscene) being played, -1 none; the id
 *                   is the number of its EVxxxx.PRS file (hex)
 *   0x8C19E2E8 u8   control enabled (the game's EnableControl /
 *                   DisableControl flag): 0 in events and scripted
 *                   sequences (boss intros, emblem screen, deaths)
 *   0x8C19E2E9 u8   player 1's controller enabled: 0 from the goal or the
 *                   boss's defeat to the next level, and in boss intros
 *   0x8C1BFD60 u32  an attract-mode demo is playing (from the title screen)
 *   0x8C760CF0 u8   a counter of the menu module's memory pool: 0 until the
 *                   title screen's first allocation, so 0 in game modes A/B
 *                   = the title screen is still loading (black)
 *   0x8C8A2EFC u32  the Kamui vsync callback: the Sofdec movie player's
 *                   frame hook (inside the MOVIE.BIN overlay at
 *                   0x8CEB0000-0x8CEDFFFF) while a movie plays, 0x8C64162C
 *                   otherwise. A movie runs inside one blocking call (boot
 *                   movies and the story's FMVs both load MOVIE.BIN), so the
 *                   game mode does not change for it.
 *   0x8C8A1150 u32  the VMS (memory card) library is saving a file (1 from
 *                   the first block write to the end of the read-back)
 *
 * Rules, in order:
 *   movie     the vsync callback points into the MOVIE.BIN overlay
 *   saving    the VMS library is saving
 *   loading   game mode 1 (SEGA logo), 8 (between the boot movies), 0x10,
 *             and A/B while the title screen loads
 *   menu      game modes A/B (or a mode this map does not know, with level
 *             state 0x15); in a level: pause (0x10), GAME OVER (0x12/0x13),
 *             and the results: from the frame player 1's controller goes
 *             off while control stays on in a running level (the goal or
 *             the boss's defeat) until an event starts, the level ends
 *             (victory pose, score tally, emblem screen, fade-out) or
 *             control and player 1's controller are both on again in a
 *             running level (the game's own short stretches without the
 *             controller, about 100 fields in Twinkle Park act 0)
 *   cutscene  an event is playing; a running level with control off and no
 *             results (boss intro, other scripted sequences)
 *   gameplay  a running level with control and player 1's controller on;
 *             deaths (level state 6 and 8)
 *   loading   any other level state: level loads, level start (title card,
 *             fade-in, mission card), level end, restarts, level changes
 * A demo gets " (demo)" in its names, a game mode the rules do not know
 * " [mode N]". */
#include "core/types.h"

enum { SC_MOVIE, SC_CUTSCENE, SC_GAMEPLAY, SC_MENU, SC_LOADING, SC_SAVING, SC_NCAT };

/* The results latch (the only state the rules keep): one context per
 * observer, stepped exactly once per boundary. */
typedef struct SceneCtx { int results; u32 prev_p1; } SceneCtx;
void scene_ctx_init(SceneCtx *s);

/* One boundary's reading of the variables and its classification. */
typedef struct SceneInfo {
    u32 mode, ls, lv, act;
    s32 ev;
    u32 ctrl, p1, demo, pool, vcb, vms;
    int results; /* the latch after this boundary */
    int known;   /* a game mode the rules know */
    int in_menus;
    int movie;   /* the vsync callback is inside MOVIE.BIN */
    int cat;     /* SC_* */
} SceneInfo;

/* Read the variables, step the latch, classify. */
void scene_read(SceneCtx *s, SceneInfo *out);
/* The scene's name ("Red Mountain act 2: event EV0031", "title and menus", ...)
 * into name[n]; returns its length. */
int scene_name(const SceneInfo *i, char *name, int n);
const char *scene_cat_name(int cat);
/* SADX level names, NULL for an unused id */
const char *scene_level_name(u32 lv);
