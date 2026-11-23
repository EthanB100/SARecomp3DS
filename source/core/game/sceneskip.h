#pragma once
/* Skipping story cutscenes and story movies with START, as in Sonic Adventure DX (docs/design/scene-skip.md).
 *
 * One module for the 3DS play app and the PC runner. It watches three game words at every boundary of a live
 * session (the game mode, the event id, the scene handle; reads only), takes a press of Dreamcast START (in a
 * story movie also A) from the pad word the game would see, and at a later boundary, when every check of the
 * design's section 1.2 (scenes) or 1.3 (movies) passes, makes the skip as boundary writes through sa_write:
 *
 *   a story movie: MOVIE.BIN's player state 0x8CECF044 from 1 (playing) to 4 (stop requested), the intro's own
 *     stop. The platform's stop fence (sceneskip_init's fence callback) runs first: every queued native picture
 *     lands, and the native decoder decodes inline until the movie is gone.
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
 * skipped, and story movies only when the table opens them. Without a press the module writes nothing and logs
 * nothing.
 *
 * Field counts: a request waits at most SKIP_WAIT_MAX boundaries; SELECT must stay up SKIP_SETTLE fields after a
 * press (START+SELECT quits the app). */
#include "core/types.h"
#include "core/hw/dc_hw.h"

#define SKIP_WAIT_MAX 120
#define SKIP_SETTLE 2
#define SKIP_NEUTRAL_MAX 600 /* the neutral pad after a scene skip ends after this many fields at most */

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
#define SK_FRAME_BYTES 68u       /* the restart frame: 17 words below the stack top */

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
/* A scene proven on the PC for an open card (docs/design/scene-skip.md): allowed there only for this character and
 * while the scene's code window hashes as listed (taken once, at the registration) */
typedef struct SkipProven {
    u16 ev;      /* the event */
    u16 chr;     /* the character the proof ran with (SA_V_CHAR) */
    u16 win;     /* the code window's length at the scene's entry */
    u32 hash;    /* FNV-1a of the window */
} SkipProven;
extern const u16 g_skip_denied[];       /* the scenes that never register themselves; 0xFFFF ends the list */
extern const SkipRepair g_skip_repair[]; /* ev 0xFFFF ends the list */
extern const SkipProven g_skip_proven[]; /* scenes allowed on an open card; ev 0xFFFF ends the list */
extern const int g_skip_movies_open;     /* 1: story movies may be skipped on an open card too (scene-skip.md) */
extern const struct SkipSig { u32 off, fnv; } g_skip_movie_sig[2]; /* MOVIE.BIN's bytes (16 at each offset) */

/* log: every skip:/poke: line (no newline); fence(1): a movie stop is about to be written (live or replayed),
 * fence(0): the movie has gone (the native decoder's own mode again). Either may be NULL. live = 0: the module
 * only watches (a replay: the log's records make the writes). */
void sceneskip_init(void (*log)(const char *line), void (*fence)(int on), int live);
/* The two Settings rows (applied at once) */
void sceneskip_set_rows(int cutscenes, int movies);

/* Input phase of field `frame` (the pad word the game would see, after the replay's input and the warp machine's
 * neutral pad, before dc_set_input): a new press makes a request; the taken button is masked until released, and
 * further presses until the scene or movie ends; after a scene skip the pad is neutral until the event changes.
 * select_held: the 3DS SELECT (no Dreamcast button). pad_presses = 0 (the PC runner): presses come only from
 * sceneskip_request; the masks and the neutral pad still apply. */
void sceneskip_input(u32 frame, DcInput *in, int select_held, int closed, int pad_presses);
/* A press from a script (the PC runner's "skip" command): a request if a skip is possible here. */
void sceneskip_request(u32 frame, int closed);
/* Boundary `frame`, after the warp machine's: the watch, then a pending request's checks and writes. busy: the
 * warp machine drives the game (warp_busy); room: the session log can take the record. */
void sceneskip_boundary(u32 frame, const SkipCpu *cpu, int closed, int busy, int room);

/* A replay applies a logged movie stop (replog.h): the stop fence, as the live skip has it */
void sceneskip_replay_stop(void);

/* What a press would do now (at the last boundary): SKIP_NONE, SKIP_SCENE or SKIP_MOVIE (the hint) */
int sceneskip_possible(int closed);
/* +1 at every new scene or movie (the hint's "from the moment a press would be taken") */
u32 sceneskip_context(void);
/* Counters and the last skip, for the session's end and the crash record */
typedef struct SkipStats { u32 presses, scenes, movies, refused, last_frame; int last_kind, last_ev; } SkipStats;
const SkipStats *sceneskip_stats(void);
/* The restart frame's writes for thread t (the 11 words), as the live skip makes them; returns the count. */
int sceneskip_frame_words(u32 t, u32 top, u32 entry, const SkipCpu *cpu, u32 *addr, u32 *val);
/* The FNV-1a of n bytes of RAM at a */
u32 sceneskip_fnv(u32 a, u32 n);
/* A story movie plays now (the vsync callback in MOVIE.BIN, MOVIE.BIN's bytes, not the boot) */
int sceneskip_movie_on(void);
