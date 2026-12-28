#pragma once
/* The placed objects that are too far away (docs/design/natives.md, "The placed objects that are far away"; config objfar).
 *
 * A stage has a list of up to 1,023 places where objects stand. Once in every step the game goes through all of it and
 * measures how far each place is from the player, to bring in what comes near: 565 to 976 places, and nearly all of them
 * are far away, as they were in the step before. With two players (Sonic against Tails, Tails' own stages) the other one
 * is asked about too, by a routine that no other native shortens.
 *
 * An object 300 units outside its range cannot come in before the player has gone 300 units. So for every place the
 * room that is left is kept, and the way the players have gone since is added up, step by step. Only a place whose room
 * is used up is asked for again. All the others are passed over, sixteen at a time by the least room among them.
 *
 *   kept         whole numbers, 1/64 of a unit, for the player and for the other one. The way is rounded up and the room
 *                down (2/64 less, and a millionth of the distance for the rounding of the game's own sums), so an error
 *                can only make a place be asked for too early. Past 2^30 all begins anew
 *   looked at    in every step: a place whose object lives, its flags alone (it may go at any time, and the place is then
 *                free again), and one that the game was told to bring in (it may have had no room for it). A place that is dead (its
 *                object is not to come back) sleeps until one of the list's own routines wakes it
 *   thrown away  all of it: at the head of each of the five routines that write the list (clear, add, release, compact,
 *                reset), when the search changes its form or the other player comes or goes, when the list or the
 *                stage's table of objects is another one, in the first step of a stage, when somebody jumps a million
 *                units or is nowhere (not a number), after every search that the game ran itself, and at a new start
 *
 * What is to come in is decided for the whole list first; then the walk goes from one such place to the next. The game's own
 * code brings each of them in, from the instruction behind its test, with the registers and the stack word that the test
 * leaves, and in the order of the list. At the end the registers are again those that the last places leave.
 *
 * Declined, so that the game searches itself: Casinopolis, which stays as it is; a place with a kept position (bit 1; none was
 * ever seen); pointers outside main RAM; a watched stack word; another FPU mode.
 *
 * The fast engine alone does this: the walk's count of instructions is not the game's (OF_CHARGE for every place). */
#include "core/recomp.h"
#include "core/sh4.h"

#define OF_LO 0x8C091000u           /* both searches, their tests, the list's routines and all their constants */
#define OF_BYTES 0x8A4u
#define OF_HASH 0xCE593271u

#define OF_LIST 0x8C79A320u         /* the list, 16 bytes a place: +2 s16 flags, +8 the place's record, +12 the range */
#define OF_COUNT 0x8C79A31Cu        /* s16 */
#define OF_MAX 1023u                /* the game never makes it longer */
#define OF_OWNER 0x8C79A30Cu        /* leads to the stage's table of objects */
#define OF_VISIBLE 0x8C1C0E18u      /* 0 until the first search of a stage has run */
#define OF_LEVEL 0x8C7492FAu        /* s16 */
#define OF_CASINO 9
#define OF_ALWAYS 0xC2C80000u       /* -100: the range of an object that has none and is always there */
#define OF_RANGE 0x481C4000u        /* 400 squared: of one that has none */
#define OF_OTHER 0x44C80000u        /* 40 squared: the other player's */

/* the search with two players: r11 the place, r8 the places behind it, r12 the other player's position, r10 the record,
 * r9 the object's row; and with one: r12, r9, none, r11, r10 */
#define OF_TWO 0x8C091260u          /* the loop's end, where a search begins too */
#define OF_TWO_NEXT 0x8C09125Eu     /* where the bringing in comes back to when there was no room for the object */
#define OF_TWO_BACK 0x8C091266u     /* the branch back, on the next place already: the block that has brought one in runs to here */
#define OF_TWO_TOP 0x8C091120u
#define OF_TWO_YES 0x8C0911BAu      /* bring it in */
#define OF_TWO_END 0x8C09126Au
#define OF_TWO_PR 0x8C0911B4u
#define OF_ONE 0x8C0914BEu
#define OF_ONE_NEXT 0x8C0914BAu
#define OF_ONE_BACK 0x8C0914C2u
#define OF_ONE_YES 0x8C091416u
#define OF_ONE_END 0x8C0914C6u
#define OF_ONE_PR 0x8C091410u

/* the routines that write the list */
#define OF_CLEAR 0x8C0915EEu
#define OF_ADD 0x8C09162Eu
#define OF_RELEASE 0x8C09168Eu
#define OF_COMPACT 0x8C091720u
#define OF_RESET 0x8C0917D0u

#define OF_CHARGE 70                /* instructions counted for a place, looked at or not: what a test costs the game */

/* 1: on. The fast engine alone turns it on (config objfar; the PC runner with SA_OBJFAR=1), and a replay has its recording's
 * state (core/game/replog.h), as for trifar: the counts of instructions differ, the game's memory does not. Read at the
 * lookup and, in a mixed run (core/keymix.h), at the beginning of every search. */
extern int g_objfar_on;
extern u32 g_objfar_left, g_objfar_seen; /* places passed over and asked for in full, since the start */

/* The natives of the addresses above. */
int objfar_lookup(u32 pc, RecompFront *fe);
/* All that is kept is thrown away: main RAM was written from outside the game (recomp.c recomp_init). */
void objfar_forget(void);

#ifndef __3DS__
extern int g_of_plant;  /* a planted fault, to prove the checks (SA_OBJFAR_PLANT=k, tests/objfar_check.c): 1 the room is 60
                         * units too large, 2 clear, add, release and compact throw nothing away, 3 reset does not, 4 a
                         * place whose object lives sleeps, 5 nothing is thrown away at a change of form, 6 the other
                         * player's way is not added, 7 a place that was brought in sleeps, 8 the stack word is left,
                         * 9 Casinopolis as every other stage, 10 a jump counts as standing still, 11 the group's least
                         * room is its last place's, 12 not a number counts as standing still, 13 another list is taken for
                         * the old one: 2 and 3, and neither its length nor its table nor a stage's first step is looked at */
#define OF_PLANT(k) (UNLIKELY(g_of_plant == (k)))
/* the PC runner's look at every answer (platform/host/objfarcheck.c): before it, after it, and when the game is left to search
 * itself */
enum { OF_BEFORE, OF_AFTER, OF_DECLINED };
extern void (*g_of_watch)(Sh4 *c, int what);
#else
#define OF_PLANT(k) 0
#endif
