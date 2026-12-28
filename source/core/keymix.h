#pragma once
/* One run that measures every switch: the hardware test's key keymix (docs/CONSOLE_TESTING.md, "The measuring key
 * keymix"), SA_KEYMIX=1 on the PC runner.
 *
 * Many speed changes have a switch, and both ways of a switch give the same game. Two runs, one with a switch and one
 * without, differ by a tenth of a millisecond a picture for other reasons. With the mixer on, every switch of its table
 * is on or off anew for each picture, by a fixed pattern that looks random: one replay then holds thousands of pictures
 * of both ways of every switch, side by side, and tools/reports/keymix.py reads off what each of them saves.
 *
 * The moment of a change is the end of STARTRENDER's platform hook. The lists of the picture that is done are closed
 * and handed to its render job, and no list of the next picture has begun. The game starts a render in its interrupt
 * handler, and the fast engine takes an interrupt only where the game's program waits (docs/design/fast-runtime.md):
 * in the 14,047 pictures of the yardstick always for the last picture's render, or in the movies' server. So no routine
 * and no native is under way, and all the work of one picture, from its STARTRENDER to the next, is done one way. The
 * hook is taken only when the mixer starts: with keymix=0 nothing is added to any path.
 *
 * A row belongs in the table (keymix.c) when both ways give the same game, field for field (the PC runner's whole
 * recording with the mixer on proves it: docs/TESTING.md), and when the emulation thread reads the switch at every use.
 * What the render job does with a picture must follow from what the picture's capture holds, not from the switch.
 *
 * A second thing can be mixed the same way, with or without the switches: extra work of several kinds for the render job,
 * which says what work on the second core costs the main core (extrawork.h). */
#include "core/types.h"

#if !defined(__3DS__) || defined(SA_HWTEST)
#define KEYMIX_BUILT 1
#else
#define KEYMIX_BUILT 0 /* the play app: this header's pattern is not used and keymix.c is empty */
#endif

/* The pattern, a function of the picture's number alone (0 is the first STARTRENDER after the start), so every run has
 * the same one and the tool can check the log against it (tools/reports/keymix.py has the same few lines). Bit i is
 * row i, 1 = on. Of every 16 pictures one has every switch on and one has every switch off, at places that change from
 * block to block; in the others each switch is on or off by itself, half and half. Change KEYMIX_PATTERN when this
 * changes. */
#define KEYMIX_PATTERN 1
static inline u32 keymix_hash(u32 x) {
    x = (x + 1u) * 0x9E3779B9u; /* the fractions of the golden ratio and of the square root of 3 */
    x = (x ^ x >> 15) * 0xBB67AE85u;
    x = (x ^ x >> 13) * 0x9E3779B9u;
    return x ^ x >> 16;
}
static inline u32 keymix_pattern(u32 n) {
    const u32 b = keymix_hash(n >> 4 | 0x80000000u), on = b & 15u, off = (on + 1u + (b >> 4 & 0xFFFFu) % 15u) & 15u;
    return (n & 15u) == on ? 0xFFFFFFFFu : (n & 15u) == off ? 0u : keymix_hash(n);
}

#if KEYMIX_BUILT
#include "core/recomp.h"
/* Takes the render hook (after the platform has set its own) and mixes from the next STARTRENDER on. what: the key's
 * value, KEYMIX_SWITCHES (the table's switches) and KEYMIX_EXTRA (extra work for the render job: extrawork.h, which has to
 * be open by then). Only switches that are on now are mixed: one that its own key turned off stays off. Call it before the
 * game's first instruction: what the lookup has given out by then it keeps, and no door is in it. Returns how many rows
 * are mixed, the extra work as one (0: nothing, and the hook is left alone). */
enum { KEYMIX_SWITCHES = 1, KEYMIX_EXTRA = 2 };
int keymix_start(int what);
/* The rows that are on now, read from the switches themselves: frames.csv's column mix. */
u32 keymix_word(void);
/* The rows mixed: 0 before keymix_start or when there are none. */
u32 keymix_mask(void);
/* The kind of extra work (extrawork.h XW_*) that the job of the picture being drawn now does, 0 none: frames.csv's column
 * extra. The platform's hook reads it when it posts that job, at the next STARTRENDER. */
u32 keymix_extra(void);
/* What a replay's checkpoints leave out while the mixer runs, whatever state its recording was made in (core/game/replog.h
 * replog_hash_ok): 1 the CPU's hash, when a mixed row changes how many instructions the game's processor counts; 2 main
 * RAM's too, when one also changes words there that nothing reads; else 0. */
int keymix_counts(void);
/* The log's lines: 0 which bit is which row, 1 what was left out and why, 2 the rows that change the instruction count,
 * 3 the rows whose work another core does beside the next picture, 4 and 5 the extra work's (extrawork.h). Returns the
 * length, 0 when there is nothing to say. */
#define KEYMIX_LINES 6
int keymix_say(int which, char *line, int size);

/* Doors: a native that the lookup itself gives out or not by a switch (the answer is kept, so the switch is not read at
 * every use). While keymix_mask() is not 0 the lookup must give a door instead, whatever the switch says then:
 *
 *   static void gn_x_door(Sh4 *c) {
 *       if (SWITCH_X) RECOMP_MUSTTAIL return gn_x(c);
 *       RECOMP_MUSTTAIL return keymix_behind(c);
 *   }
 *
 * keymix_behind runs what the lookup would have found at c->pc without the native (recomp.c recomp_lookup_behind). */
void keymix_behind(Sh4 *c);
/* Where it keeps what stands behind the door at pc: 32 places, one for each door of today (tests/native_lookup_check.c looks), since two
 * doors in one place throw each other out and make a look-up at every call. The factor was found by trying. */
#define KEYMIX_PLACES 32
static inline u32 keymix_place(u32 pc) { return pc * 0xDA4C4D61u >> 27; }
void recomp_lookup_behind(u32 pc, RecompFront *fe);
#endif

#ifndef __3DS__
/* The PC runner's check that a change never falls inside a list (platform/host/keymix_host.c). */
int keymix_host_start(void);          /* reads SA_KEYMIX and its companions; 1 when the mixer is on */
void keymix_host_field(u32 field);    /* after a field: SA_KEYMIX_LOG's line */
void keymix_flip(u32 row);            /* the planted fault: a mixed row (counted from 0) turned over at once */
u32 keymix_pictures(void);            /* the changes so far */
#endif
