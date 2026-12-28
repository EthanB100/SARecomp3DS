#pragma once
/* What a replay checks and applies from a session log (host SA_REPLAY, the
 * 3DS replay.txt): the hash checkpoints, the warp machine's pokes and its
 * arrivals, in growable arrays (a long session has thousands of hash
 * lines; the old fixed arrays dropped every line after the 256th).
 *
 *   hash: frame N CPU RAM ARAM
 *   poke: frame N wB AAAAAAAA VALUE old OLD req K why
 *   warp: frame N req K arrived|arrived-other|route-arrived level L act A char C mode M after T...
 *   game: snapshot S ok|OTHER file F disc "PRODUCT" "VERS" area "AREA" ok|OTHER dir D stock|resynced:M|skipped
 *         1st stock|moved|record-differs|content-differs|unchecked check C   (the boot's identity, gameid.h)
 *
 * Only complete lines count (ending in a newline, every field present):
 * closing Azahar can cut the last line of a log in the middle. At boundary
 * N, after the hash checks of N: replog_boundary checks the arrivals of N
 * (before any write), then applies the pokes of N in log order with
 * warp_apply_logged (the value each replaces is checked; written anyway).
 * A poke outside main RAM, misaligned or of another size is reported as
 * INVALID and not applied (RAM is not read for it).
 *
 * The 60 fps option's lines (fps60.h): the first "fps60: mode M video V from F" line (fps60_mode,
 * fps60_from; have_fps60), every "fps60: frame F want 60|30" (mode 2's wishes, fed back with
 * replog_fps60_wants at the input phase of field F) and every "fps60: field F line L cadence A,B"
 * switch (checked in order against this run's switches with replog_fps60_switch).
 *
 * The lag step's lines (core/fast/lagstep.h) the same way: the first "lag: mode M" line (have_lag, lag_mode), every
 * "lag: frame F want 1|0" (fed back with replog_lag_wants) and every "lag: field F line L on|off total N" (checked in
 * order with replog_lag_switch). Mode 4 writes one line a lag picture, "lag: third F line L total N": the wish for field
 * F and the decision to check, both.
 *
 * The fast runtime's proven waits (core/fast/fast.h): the first "fast: proven waits on|off" line (have_proven,
 * proven). A checkpoint hashes the CPU with its instruction count, which the rule changes inside a wait, so a replay
 * runs in the recording's state; a log without the line was made before the rule: off.
 *
 * The sphere query's far triangles (core/natives/trifar_guest.h): the first "fast: trifar on|off" line (have_trifar,
 * trifar; a log without it was made before the rule: off). They change the instruction count too, so a level's load can
 * end a field sooner with them, and every input recorded after it would come a field off: a replay runs in the
 * recording's state (replog_trifar_state). A key that names the other state holds, to compare the two on one recording;
 * the checkpoints then compare without the CPU's hash (replog_hash_ok).
 *
 * The placed objects that are too far away (core/natives/objfar.h): the first "fast: objfar on|off" line (have_objfar,
 * objfar; none: off), and all the rest as for the far triangles.
 *
 * The work of the step that is not drawn (core/natives/hidden.h): the first "fast: hidden on|off" line (have_hidden,
 * hidden; none: off), and a replay runs in that state, for the same reason. In the other one some words of main RAM that
 * nothing reads are not the recording's either: the checkpoints then compare sound RAM alone.
 *
 * A model outside the picture left at once (core/natives/unseen.h): the first "fast: unseen on|off" line (have_unseen,
 * unseen; none: off), and all the rest as for the step that is not drawn.
 * Tails drawn once (core/natives/tailsonce.h): the first "fast: tails once on|off" line (have_tails_once, tails_once;
 * none: off), and all the rest as for the step that is not drawn.
 * The sheets of water (core/natives/water.h): the first "fast: water N" line (have_water, water: the parts that are on, 0 none; no
 * line: none), and a replay runs with those (replog_water_state). With others the records lie in another order and dead words of
 * the stack differ, which nothing reads: the checkpoints then compare sound RAM alone.
 *
 * The game's own Sound Output (core/hw/dc_hw.h dc_set_sound_output): the first "sound: output mono|stereo" line names the
 * choice the session started with (have_sound, sound: 1 mono); a log without it was made before the choice was kept:
 * stereo. A change in the session is the game's own doing, and a replay makes it again.
 *
 * The controller bus's list (core/hw/dc_hw.h g_busword): the first "maple: busword on|off" line (have_busword,
 * busword; none: off, a recording from before the rule), and a replay reads the list in that state: in the other one
 * the game gets the pad in fields in which the recorded one got none, from the first use of the memory card on. A key
 * that names the other state holds; the checkpoints are compared in full, and those after such a field may differ.
 *
 * The first game: line is kept. At the first boundary it is compared with
 * this run's (g_replog_game_now, set by gameid.c at boot): the snapshot and
 * file hashes, IP.BIN's product, version and area, the SONICAD hash and
 * state and the 1ST_READ.BIN verdict (when only one run hashed the content,
 * its moved counts as record-differs and its content-differs as whatever
 * the other run says). A difference gives one report line,
 * "replay game MISMATCH: recorded <fields> now <fields>" (the differing
 * fields), and is not counted as a failure; when the file hash (the
 * start-up image) differs, a second line says so in plain words (a recording
 * made on the PC installer's snapshot replayed after the app prepared its
 * own image from the disc, or the other way round). A log without the line, or a
 * run without gameid (unit checks), compares nothing. */
#include "core/types.h"

typedef struct RepHash { u32 frame, h[3]; } RepHash;
typedef struct RepPoke { u32 frame, addr, val, old, req, seq; int size, kind; } RepPoke; /* kind REPLOG_PK_* */
typedef struct RepSkip { u32 frame, ev, thread, top, sp, oldsp, pokes; } RepSkip; /* a "skip: ... scene" record */
enum { REPLOG_PK_PLAIN, REPLOG_PK_SCENE, REPLOG_PK_FLAG, REPLOG_PK_MOVIE };
typedef struct RepArrive { u32 frame, req, lv, act, ch, mode, seq; } RepArrive;
typedef struct RepFps { u32 frame, a, b; } RepFps; /* want: frame, a = 60|30; switch: field, a = line, b = P*10+N */

typedef struct RepLog {
    RepHash *hash;
    u32 nhash, chash, ihash;
    RepPoke *poke;
    u32 npoke, cpoke, ipoke;
    RepArrive *arr;
    u32 narr, carr, iarr;
    RepFps *fwant, *fsw;
    u32 nfwant, cfwant, ifwant, nfsw, cfsw, ifsw;
    int have_fps60, fps60_mode;
    u32 fps60_from;
    RepFps *lwant, *lsw; /* the lag step: want: frame, a = 1|0; switch: field, a = line, b = on << 31 | total */
    u32 nlwant, clwant, ilwant, nlsw, clsw, ilsw;
    int have_lag, lag_mode;
    u32 lsw_ok, lsw_bad;
    int have_proven, proven; /* the first "fast: proven waits on|off" line (core fast.h): the rule's state */
    int have_trifar, trifar; /* the first "fast: trifar on|off" line (core natives/trifar_guest.h) */
    int have_objfar, objfar; /* the first "fast: objfar on|off" line (core natives/objfar.h) */
    int have_unseen, unseen; /* the first "fast: unseen on|off" line (core natives/unseen.h) */
    int have_hidden, hidden; /* the first "fast: hidden on|off" line (core natives/hidden.h) */
    int have_tails_once, tails_once; /* the first "fast: tails once on|off" line (core natives/tailsonce.h) */
    int have_water, water;   /* the first "fast: water N" line (core natives/water.h): the parts that are on */
    int have_sound, sound;   /* the first "sound: output mono|stereo" line (core dc_hw.h): 1 mono */
    int have_busword, busword; /* the first "maple: busword on|off" line (core hw/dc_hw.h) */
    RepSkip *skip; /* the scene skips' records (sceneskip.h) */
    u32 nskip, cskip, iskip, skip_ok, skip_bad, movie_stops;
    u32 seq;
    u32 poke_ok, poke_bad, arr_ok, arr_bad, fsw_ok, fsw_bad;
    u32 first_bad; /* first boundary with a bad poke or arrival, 0 = none */
    int oom;       /* out of memory while loading: lines were dropped */
    char game[224]; /* the first game: line, without "game: " and the newline */
    int have_game, game_done;
} RepLog;

enum { REPLOG_NONE, REPLOG_HASH, REPLOG_POKE, REPLOG_ARRIVE, REPLOG_GAME, REPLOG_FPS60, REPLOG_LAG, REPLOG_SKIP };

/* The skips of core/game/sceneskip.h. A "skip: frame N scene EVxxxx char C thread T top P sp S oldsp O pokes K"
 * record groups the "scene_skip:" pokes of boundary N. At N the group is checked first: the handle holds the
 * descriptor, the descriptor's thread is T, the word at T+20 is P, T's state is 1, T+16 holds O, the current thread
 * is not T, r15 lies outside [T, P], the PC outside the thread library (g_replog_cpu), the group is ten words inside
 * [P - 68, P), T+16 with P - 68 and at most one byte in the story flags, K pokes. Pass: all are written (the frame
 * words' old values are not compared: leftover stack bytes; a flag's is, as an ordinary poke's). Fail: none is, and
 * "replay skip MISMATCH frame N <check>" counts as one bad poke. A scene_skip: poke without its record is INVALID.
 * A "movie_skip:stop" poke is an ordinary poke; g_replog_movie_stop runs just before it (the stop fence). */
extern int (*g_replog_cpu)(u32 *pc, u32 *r15);
extern void (*g_replog_movie_stop)(void);

/* This run's game: line without "game: " (gameid.c sets it in dc_boot; NULL: none). */
extern const char *g_replog_game_now;
/* 1 once the game: comparison found that the start-up image (the line's file hash) is not the recording's: every
 * checkpoint's RAM hash then differs. game_compare reports it in plain words after the MISMATCH line, and the
 * platforms' verdicts give the reason. */
extern int g_replog_image_differs;

void replog_init(RepLog *r);
void replog_free(RepLog *r);
/* "sound: output mono" 1, "sound: output stereo" 0, any other line -1 */
int replog_sound_output(const char *line);
/* One line of the log (as read by fgets). Returns REPLOG_* for a line it keeps. */
int replog_line(RepLog *r, const char *line);
/* After the last line: sorts each array by frame, keeping the log order within a frame. */
void replog_finish(RepLog *r);
/* The hash checkpoints of boundary `frame` (*n of them, 0 if none). Call with ascending frames. */
const RepHash *replog_hashes(RepLog *r, u32 frame, u32 *n);
/* One of them against this run's hashes: CPU, main RAM, sound RAM. without: 1 without the CPU's (this run counts other
 * instructions than the recorded one, as the state of the far triangles or of the far objects differs, and that hash has
 * the count in it),
 * 2 without main RAM's too (the state of the work of the step that is not drawn differs). */
static inline int replog_hash_ok(const RepHash *h, u32 cpu, u32 ram, u32 aram, int without) {
    return (without >= 1 || h->h[0] == cpu) && (without >= 2 || h->h[1] == ram) && h->h[2] == aram;
}
/* The far triangles' state of a run, that of the work of the step that is not drawn and that of the bus's list. key: 0
 * or 1 where a config file or the environment names it, else -1; recorded: the log's state, -1 without its line; dflt:
 * the state of a run that is no replay and names nothing. */
static inline int replog_trifar_state(int key, int replaying, int recorded, int dflt) {
    return key >= 0 ? key != 0 : replaying ? recorded > 0 : dflt;
}
/* 1 for a replay in the other state than its recording's (what the checkpoints leave out: replog_hash_ok). */
static inline int replog_trifar_no_cpu(int state, int replaying, int recorded) {
    return replaying && state != (recorded > 0);
}
/* The parts of the sheets of water (g_water), the same rule for a number: the key's (below 0: not named), in a replay the recording's (below 0:
 * none, so 0), else dflt. */
static inline int replog_water_state(int key, int replaying, int recorded, int dflt) {
    return key >= 0 ? key : !replaying ? dflt : recorded > 0 ? recorded : 0;
}
/* Boundary `frame`: arrival checks, then the logged pokes. report() gets a line
 * (no newline) per arrival check and per bad poke (and, at the first call, a
 * game: difference). Returns the mismatches. */
int replog_boundary(RepLog *r, u32 frame, void (*report)(const char *line));
/* The input phase of field `frame` (before it runs): the logged fps60 wishes of that frame, each
 * given to want() (fps60_want). */
void replog_fps60_wants(RepLog *r, u32 frame, void (*want)(u32 frame, int draw60));
/* This run made a switch (the text of its "fps60: field ..." line): checked against the next
 * logged one; report() gets a line for a mismatch. Returns 1 when it matched. */
int replog_fps60_switch(RepLog *r, const char *line, void (*report)(const char *line));
/* Logged switches this run has not made (when it ended at `frame`). */
u32 replog_fps60_switches_after(const RepLog *r, u32 frame);
/* The lag step (core/fast/lagstep.h): the logged wishes of field `frame` (before it runs), each given to want()
 * (lagstep_want); a decision line of this run checked against the next logged one (1: matched); the logged decision
 * lines this run has not made (when it ended at `frame`). */
void replog_lag_wants(RepLog *r, u32 frame, void (*want)(u32 frame, int on));
int replog_lag_switch(RepLog *r, const char *line, void (*report)(const char *line));
u32 replog_lag_switches_after(const RepLog *r, u32 frame);
/* Pokes and arrivals logged after `frame` (not reached by the replay). */
u32 replog_pokes_after(const RepLog *r, u32 frame);
u32 replog_arrivals_after(const RepLog *r, u32 frame);
