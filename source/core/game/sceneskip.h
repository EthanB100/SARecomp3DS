#pragma once
/* Skipping story cutscenes and story movies with START (docs/design/scene-skip.md).
 *
 * One module for the 3DS play app and the PC runner. It watches three game words at every boundary of a live
 * session (the game mode, the event id, the scene handle; reads only), takes a press of Dreamcast START (in a
 * story movie also A) from the pad word the game would see, and at a later boundary, when every check of the
 * design's section 1.2 (scenes) or 1.3 (movies) passes, makes the skip as boundary writes through sa_write:
 *
 *   a story movie: MOVIE.BIN's player state 0x8CECF044 from 1 (playing) to 4 (stop requested), the intro's own
 *     stop. The platform's stop fence (sceneskip_init's fence callback) runs first: every queued native picture
 *     lands, and each later one is waited for in its call until the movie is gone.
 *   a story cutscene: what the game's dormant skip routine 0x8C049A12 writes: a restart frame of ten words below
 *     the scene thread's stack top and the thread's saved stack pointer, so that the thread resumes at the scene's
 *     end function 0x8C049744; for the scenes of the repair table one story flag byte more.
 *
 * Every write is logged: "skip: frame N movie" or "skip: frame N scene EVxxxx char C thread T top P sp S oldsp O
 * pokes K", then one "poke:" line per write ("movie_skip:stop", "scene_skip:frame", "scene_skip:sp",
 * "scene_skip:flag_XX"); a request dropped gives "skip: frame N refused <why>" and a press taken "skip: frame N
 * press scene EVxxxx|movie". A replay (replog.h) repeats the record whole or reports a mismatch.
 *
 * The save's rule (design 2.1): nothing is taken, masked or written unless the session's card is closed
 * (`closed`: the 3DS's vmu_sd_closed(), the PC runner's card unless SA_SKIP_REAL=1), read at the press and again
 * at the boundary that writes; on an open card (the player's own save) only the scenes of the proven list
 * (sceneskip_table.c: event, character and code window, each proven on the PC: docs/design/scene-skip.md) may be
 * skipped (its context checked against the player's saved state when the scene begins), and story movies only those
 * whose file index the table opens (g_skip_movies_open); there a START in a scene or movie that is not open gives the
 * note (sceneskip_note), once per scene; for a proven scene whose context differs the note's log line names the
 * first byte that differs. Without a press the module writes
 * nothing and logs nothing.
 *
 * A press in a scene's start-up (design "A press in a scene's start-up"): while the scene's start task
 * (SK_STARTTASK) is in a task list, the level is in its start (SA_V_LSTATE == SK_LSTATE_START) or its camera has no
 * place of its own yet (SK_CAMSTART: Perfect Chaos), a scene request is kept and waits; the cut is taken at the first
 * parked boundary after all three have passed, on every kind of save. A scene in a running level with no start task
 * and a camera that has a place is not deferred.
 *
 * Field counts: a request waits at most SKIP_WAIT_MAX boundaries (the wait for the start-up not counted, its camera's
 * part at most SKIP_CAM_MAX); SELECT must stay up SKIP_SETTLE fields after a press (START+SELECT quits the app). */
#include "core/types.h"
#include "core/hw/dc_hw.h"

#define SKIP_WAIT_MAX 120
#define SKIP_SETTLE 2
#define SKIP_NEUTRAL_MAX 600 /* the neutral pad after a scene skip ends after this many fields at most */
#define SKIP_CAM_MAX 240     /* a press waits at most this many boundaries for the camera alone */

/* the game's words the module reads and writes (PAL v1.003) */
#define SK_HANDLE 0x8C7491ECu    /* u32 the scene's registration: the descriptor's address while a scene runs */
#define SK_DESC 0x8C7491E0u      /* the scene descriptor: word 0 the scene's entry, word 1 its thread */
#define SK_CURTHR 0x8C7A0948u    /* u32 the thread running now */
#define SK_ENDFN 0x8C049744u     /* the scene's end function and the common end */
#define SK_THREXIT 0x8C0999ECu   /* the thread exit */
#define SK_FRAMEWAIT 0x8C049A8Eu /* the parked scene thread's resume address, in the frame wait 0x8C049A60 */
#define SK_THRLIB_LO 0x8C099900u /* the thread library */
#define SK_THRLIB_HI 0x8C099D00u
#define SK_GBR 0x8C8FFE00u       /* the GBR of every measured skip */
#define SK_MV_STATE 0x8CECF044u  /* MOVIE.BIN's player state: 0 starting, 1 playing, 4 stop requested */
#define SK_MV_FILE 0x8CECF030u   /* u32 MOVIE.BIN's index of the file it plays: a story movie's number + 1 (the boot's
                                    playlist 0 and 1, -1 after it) */
#define SK_FRAME_BYTES 68u       /* the restart frame: 17 words below the stack top */
#define SK_TASKS 0x8C79EF8Cu     /* the game's eight task lists: word l the first task of list l (task +0 the next,
                                    +16 its main routine) */
#define SK_STARTTASK 0x8C0494CAu /* the main routine of a scene's start task: made by the scene's start routine
                                    0x8C0499C0 with the switch 0x8C1BDF1C (no drawing) set, it holds that at 1 for 16 game
                                    frames, then writes 0 and deletes itself (docs/design/scene-skip.md, "A press in a
                                    scene's start-up") */
#define SK_TASKS_MAX 4096u       /* a walk of one list stops after this many tasks */
#define SK_LSTATE_START 4u       /* the level state (SA_V_LSTATE) of a level's start (fade-in, title card, about 100
                                    frames): an exit asked for then is taken only at its end, by another path (a fade
                                    of about 120 fields after the player had control) */
#define SK_CAMFRAMES 0x8C6B6FB8u /* u32 the frames of the level's camera, from 0 at a level's or an act's start (its
                                    task 0x8C0197BA adds one a game frame, in scenes too) */
#define SK_CAMSTART 60u          /* only after this many of them does the camera (0x8C01A078) pass smoothly from one
                                    mode to the next; before, it stands at once where the new mode puts it. When a
                                    scene ends the game takes the mode of the level's first camera region (0x8C01951E)
                                    without the region's parameters. Most modes begin where the camera stands; one
                                    with a start function goes by its parameters alone, and with none it stands
                                    straight above the player: the direction to him is 0/0, and nothing of the level
                                    is drawn from then on, in later levels too. A scene that is watched ends long
                                    after these frames, so the game never meets it. Of the disc's camera files those
                                    of Emerald Coast 1, Final Egg 3 and Perfect Chaos begin with such a mode; of the
                                    three only Perfect Chaos begins with a scene */
#define SK_CAMREGIONS 0x8C6B6FA4u /* -> the level's camera regions, 64 bytes each: +0 u8 the mode */
#define SK_CAMMODES 0x8C6B6F94u  /* -> the camera's modes, 16 bytes each: +12 the start function, or 0 */

enum { SKIP_NONE, SKIP_SCENE, SKIP_MOVIE };

/* The CPU values a scene skip reads (the boundary's) */
typedef struct SkipCpu { u32 pc, r15, gbr, mach, macl, fr12, fr13, fr14, fr15; } SkipCpu;

/* The table (sceneskip_table.c): a description of the game's behaviour, made offline */
typedef struct SkipRepair {
    u16 ev;      /* the event */
    u16 flag;    /* the story flag (SA_V_EVFLAGS + flag) */
    u8 val, op;  /* op 0: write val; 1: OR val */
    u16 win;     /* the code window's length at the scene's entry, 0: not measured (the scene is not skippable) */
    u32 hash;    /* FNV-1a of the window */
} SkipRepair;
/* One byte of a proven row's context: a saved byte (the save record, the flags and seen bytes, the lives, the
 * character) that the scene and the story code after it read before anything wrote it, with the value it had in
 * the proof */
typedef struct SkipCtx { u32 addr; u8 val; } SkipCtx;
/* A scene proven on the PC for an open card (docs/design/scene-skip.md): allowed there only for this character,
 * while the scene's code window hashes as listed and while every byte of the row's context holds the proof's value
 * (both taken once, at the registration, when the scene begins). A scene may have several rows (several proven
 * contexts): it is open when one of them matches. */
typedef struct SkipProven {
    u16 ev;      /* the event */
    u16 chr;     /* the character the proof ran with (SA_V_CHAR) */
    u16 win;     /* the code window's length at the scene's entry */
    u32 hash;    /* FNV-1a of the window */
    u16 nctx;    /* the context's bytes */
    const SkipCtx *ctx;
} SkipProven;
extern const u16 g_skip_denied[];       /* the scenes that never register themselves; 0xFFFF ends the list */
extern const SkipRepair g_skip_repair[]; /* ev 0xFFFF ends the list */
extern const SkipProven g_skip_proven[]; /* scenes allowed on an open card; ev 0xFFFF ends the list */
/* The story movies open on an open card, by MOVIE.BIN's file index (SK_MV_FILE): bit i opens index i (0..15), read at
 * the press and again at the stop (scene-skip.md "Movies on the player's own save") */
extern const u16 g_skip_movies_open;
extern const struct SkipSig { u32 off, fnv; } g_skip_movie_sig[2]; /* MOVIE.BIN's bytes (16 at each offset) */

/* log: every skip:/poke: line (no newline); fence(1): a movie stop is about to be written (live or replayed),
 * fence(0): the movie has gone (pictures are decoded ahead again). Either may be NULL. live = 0: the module
 * only watches (a replay: the log's records make the writes). */
void sceneskip_init(void (*log)(const char *line), void (*fence)(int on), int live);
/* The two switches, cutscenes and movies, applied at once (3DS apps: always 1, 1; PC runner: SA_SKIP_ROWS) */
void sceneskip_set_rows(int cutscenes, int movies);
/* Research only (the proving tool's negative control, SA_SKIP_NODEFER=1 in the PC runner): 0 takes a scene skip
 * while the scene's start task still runs instead of deferring it (sceneskip_input). Default 1. */
void sceneskip_set_defer(int on);
/* The platform's guard before a skip on an open card (the player's own save), after sceneskip_init: called at the
 * boundary that would write, once every other check has passed, never on a closed card. 0: the skip is not taken
 * ("skip: frame N refused card-copy", the scene or movie plays on; a new press may try again). The 3DS: the copy of
 * the card file before the first skip of a session (vmu_sd_skip_copy). NULL (the default): no guard. */
void sceneskip_set_guard(int (*guard)(u32 frame));

/* Input phase of field `frame` (the pad word the game would see, after the replay's input and the warp machine's
 * neutral pad, before dc_set_input): a new press makes a request; the taken button is masked until released, and
 * further presses until the scene or movie ends; after a scene skip the pad is neutral until the event changes.
 * select_held: the 3DS SELECT (no Dreamcast button). pad_presses = 0 (the PC runner): presses come only from
 * sceneskip_request; the masks and the neutral pad still apply. */
void sceneskip_input(u32 frame, DcInput *in, int select_held, int closed, int pad_presses);
/* A press from a script (the PC runner's "skip" command): a request if a skip is possible here. */
void sceneskip_request(u32 frame, int closed);
/* Boundary `frame`, after the warp machine's: the watch, then a pending request's checks and writes. busy: the
 * warp machine drives the game (warp_busy: no longer once a warp has reached its destination, so the scene a place
 * begins with is taken from its first moment); room: the session log can take the record. */
void sceneskip_boundary(u32 frame, const SkipCpu *cpu, int closed, int busy, int room);

/* A replay applies a logged movie stop (replog.h): the stop fence, as the live skip has it */
void sceneskip_replay_stop(void);

/* What a press would do now (at the last boundary): SKIP_NONE, SKIP_SCENE or SKIP_MOVIE (the hint) */
int sceneskip_possible(int closed);
/* +1 at every new scene or movie (the hint's "from the moment a press would be taken") */
u32 sceneskip_context(void);
/* The note for the player (the 3DS's bottom line): on an open card, a new press of START (from the pad) in a story
 * scene or movie that a temporary save could skip but this card may not (not proven, movie 7). Once per scene or
 * movie; logged "skip: frame N not open on the player's own save: scene EVxxxx" (or "movie file I"); START still
 * reaches the game. Returns the number of notes so far (a new one when it changes) and the last one's kind
 * (SKIP_SCENE or SKIP_MOVIE). */
u32 sceneskip_note(int *kind);
/* Counters and the last skip, for the session's end and the crash record */
typedef struct SkipStats { u32 presses, scenes, movies, refused, last_frame; int last_kind, last_ev; } SkipStats;
const SkipStats *sceneskip_stats(void);
/* The restart frame's writes for thread t (the 11 words), as the live skip makes them; returns the count. */
int sceneskip_frame_words(u32 t, u32 top, u32 entry, const SkipCpu *cpu, u32 *addr, u32 *val);
/* The FNV-1a of n bytes of RAM at a */
u32 sceneskip_fnv(u32 a, u32 n);
/* A story movie plays now (the vsync callback in MOVIE.BIN, MOVIE.BIN's bytes, not the boot) */
int sceneskip_movie_on(void);
