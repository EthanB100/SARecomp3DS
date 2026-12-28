#pragma once
/* A sheet of water as one thing (docs/design/natives.md, "The water as one thing"; config water).
 *
 * The water of the fourth Chaos is two sheets of 330 triangles each. At every step the game makes both anew for its
 * collisions, though only the heights of their points change, and then walks through all of them at every question: what lies
 * near a sphere, how high the ground is under a point, what stands around it in six directions. The triangles over a point
 * are the same ones in every step. So a sheet is looked at once, and from then on
 *
 *   WA_MAKE   its records stay where they are, in their lists' order, and only their heights are written again: the middle's, the
 *             three corners', the radius
 *   WA_LATE   not even that: a record gets its heights when a question comes to it
 *   WA_LISTS  the questions about the records look only at those that can answer: near lists (0x8C028BFE), six ways (0x8C029400),
 *             the heights in a piece's list (0x8C02D2E0)
 *   WA_OVER   and the height over a model (0x8C02CA00), which reads the model as it is now, only at the triangles over the point
 *   WA_FLIGHT and one more, in every stage: the question of Tails' flight (0x8C02BC60) is over before it begins when the game is
 *             going to refuse every triangle of the piece anyway
 *
 * What is a sheet is told by its content, not by an address or a stage: a piece that the game makes again in every step, with
 * its angles 0, its scales 1 and nothing below it, whose points keep x and z, and whose strips, materials and place stay the
 * same. All of that is compared at every making and at every question about the model; anything else, and the game's own
 * way is gone, for this piece in this step. A piece that does not hold still is left alone for longer and longer.
 *
 * What a question gives is the game's own answer in all its words: the triangles that are looked at are tested by the game's
 * steps in the game's order, on the same records. Those that are left out could not pass: a triangle is looked at when the point
 * lies in its box, widened by more than the rounding of the game's sums can add (water.c wa_room).
 *
 * While no sheet is known, no native stands at the questions but the flight's: those routines are the whole functions' there.
 *
 * The fast engine alone does this: the counts of instructions are not the game's. */
#include "core/fast/fast.h"
#include "core/recomp.h"
#include "core/sh4.h"
#include "core/whole.h"

#if WHOLE_BUILT && !defined(NO_NATIVE_GAME) && !defined(G2_SELFTEST) && !defined(SA_CENSUS)
#define WATER_BUILT 1
#else
#define WATER_BUILT 0
#endif

#define WA_FLIGHT 1
#define WA_OVER 2
#define WA_MAKE 4
#define WA_LISTS 8      /* (only with WA_MAKE) */
#define WA_LATE 16      /* (only with both of them) */
#define WA_ALL 31
#define WA_KEPT 0x1800u /* an answer leaves the stack as the game's routine leaves it, so far below its r15 (water.c, "the stack") */

/* The questions */
#define WA_AT_NEAR 0x8C028BFEu
#define WA_AT_WAYS 0x8C029400u
#define WA_AT_FLIGHT 0x8C02BC60u
#define WA_AT_OVER 0x8C02CA00u
#define WA_AT_HEIGHTS 0x8C02D2E0u
#define WA_AT_MAKING 0x8C02907Au    /* and where the pieces of a step are made (game_native.c gn_pieces) */

/* The parts that are on, 0: the old way. The fast engine alone turns them on (config water; the PC runner with SA_WATER), and
 * a replay has its recording's state (core/game/replog.h), as for trifar. */
extern int g_water;

/* The natives of the addresses above */
int water_lookup(u32 pc, RecompFront *fe);
/* May something of this file stand at pc, now or later, or does it have to know of everyone who comes there? No call and no jump may go past
 * the look-up at such a place: with WA_LATE the game's code would read records whose heights nobody has written yet, and a table would speak
 * of records that a making gave to others (recomp.c links_build, func_pick; core/whole.h WHOLE_DIRECT) */
int water_stands(u32 pc);
int water_on(void);     /* is any part on, or can one be in this run (a mixed one, one that the check looks at)? */

/* The making's side (pieces.h, game_native.c). water_pass: the pieces of this step are about to be made, by the native or by the
 * game (c: at 0x8C02907A). water_make: the piece of the model at obj, its node at N (host), takes its old records again: the
 * last one of its list, or 0: make it. The registers are as behind the game's own making (r6: what that one is to be). water_made: it was made the long way. */
#if WATER_BUILT
void water_pass(const Sh4 *c);
u32 water_make(Sh4 *c, u32 obj, u8 *N, u32 *r6);
void water_made(u32 obj, u8 *N);
#else
static inline void water_pass(const Sh4 *c) { (void)c; }
static inline u32 water_make(Sh4 *c, u32 obj, u8 *N, u32 *r6) { (void)c; (void)obj; (void)N; (void)r6; return 0; }
static inline void water_made(u32 obj, u8 *N) { (void)obj; (void)N; }
#endif
/* All that is kept is thrown away: main RAM was written from outside the game (recomp.c recomp_init) */
void water_forget(void);

/* Since the start: flights refused at the door, heights over the model, sheets renewed, near lists, six ways, heights in a list,
 * questions left to the game while its door stood, sheets learned, sheets given up, records made whole for a reader */
typedef struct WaterStats { u32 flight, over, made, near, ways, heights, declined, learned, dropped, settled; } WaterStats;
extern WaterStats g_water_stats;
static inline u32 water_answers(const WaterStats *s) { return s->flight + s->over + s->near + s->ways + s->heights; }
int water_say(char *line, u32 size); /* the log line; 0: nothing to say */

#ifndef __3DS__
extern int g_wa_plant;  /* a planted fault, to prove the checks (SA_WATER_PLANT=k): platform/host/watercheck.h names them */
#define WA_PLANT(k) (UNLIKELY(g_wa_plant == (k)))
/* the PC runner's look at every answer (platform/host/watercheck.c): before it, after it, and when the game is left to answer.
 * (WA_LEFT: it goes on in the middle.) at: one of the questions' addresses, or 0x8C02907A for the making */
enum { WA_BEFORE, WA_AFTER, WA_DECLINED, WA_LEFT };
extern void (*g_wa_watch)(Sh4 *c, u32 at, int what);
int water_ask(Sh4 *c, u32 at);  /* one of the questions, asked by the check: 0 not answered, below 0 left in the middle.
                                 * at 0: no question, the records are made whole as for a reader of the game's */
/* The records that wait for their heights: on: they get them for the check's own reading (and what lay there is kept), off: they are as they were.
 * water_spoil: numbers of chance into all that wait. Both do nothing when none waits */
void water_true(int on);
u32 water_open_door(void);      /* an address where the game's code would read them past this file, or 1 more: where a door stands behind a door; 0: none */
void water_spoil(u32 (*chance)(void));
#else
#define WA_PLANT(k) 0
#endif
#if !defined(__3DS__) && WATER_BUILT
#define WA_WATCH(c, at, what) do { if (UNLIKELY(g_wa_watch != NULL)) g_wa_watch((c), (at), (what)); } while (0)
#else
#define WA_WATCH(c, at, what) ((void)0)
#endif
