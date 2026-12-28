#pragma once
/* Tails, drawn once (docs/design/natives.md, "Tails drawn once"; config tails_once).
 *
 * While Tails is the player the game draws him three times in every picture (its routine at 0x8C0BA760): once as he is,
 * then two more times, see-through, at the very same place. Before each of the two it turns his two tails a little
 * further: that is the blur of the turning tails, and it can be seen. But both times it draws all the rest of him again
 * too, 26 of 28 models, each of them exactly on the first one: the same corners, the same picture and light, on
 * something solid. Nobody can see those.
 *
 * So the models of the first drawing are remembered, each with its matrix, when what they drew hides what lies behind it:
 * solid strips, and strips of the see-through list whose alpha is full (his materials ask for that list here and there). In the two
 * drawings after it a model that was remembered with the same matrix, bit for bit, is left at once, by the way the game
 * itself leaves a model in a step that is not drawn. A tail that has moved has another matrix and is drawn. So is
 * everything where the first drawing was another one: curled up it is the ball, and the two others are his body.
 *
 * Which drawing it is says the routine that draws an animated object (0x8C040942): before it walks the tree it has a
 * context loaded, after it stored; the native of those two calls (game_native2.c g2_kctx) comes by here. The address the
 * drawing goes back to names the place in Tails' routine. Nothing is remembered or left out outside of these drawings,
 * and what was remembered is gone when the next first drawing begins.
 *
 * The game's own work goes on alike; fewer triangles go into the picture's list, and what only drawing writes (the list,
 * its pointers, scratch) differs. Not in Casinopolis, which stays as it is. */
#include "core/sh4.h"

#define TO_MODEL 0x8C037098u    /* the entry of the model draw that the walk calls */
#define TO_WALK 0x8C040808u     /* and where that call goes back to */
#define TO_LOADED 0x8C040962u   /* where the load of the context goes back to: the walk comes next */
#define TO_MAX 48               /* he has 28 models */

enum { TO_NONE, TO_FIRST, TO_AGAIN };   /* the drawing that runs now: none of these, the first one, one of the two after it */

typedef struct TailsOnce {
    u32 now;                    /* TO_*: read at every model */
    u32 open;                   /* a model of the first drawing is being drawn: model[n], mx[n] */
    u32 ret;                    /* where this drawing goes back to: the store with that PR ends it */
    u32 n, at;                  /* the models remembered; where the next one is looked for first */
    u32 again;                  /* the drawings that may still follow the first one */
    u32 frame, player;          /* the registers r15 and r13 of the first drawing: the same call of the routine */
    u32 list;                   /* the see-through list's end when that model began */
    u32 model[TO_MAX], mx[TO_MAX][16];
} TailsOnce;
extern TailsOnce g_to;

/* 1: on. The fast engine alone turns it on (config tails_once; the PC runner with SA_TAILS_ONCE=1), and a replay has its
 * recording's state (core/game/replog.h), as for hidden_draw: the counts of instructions differ. */
extern int g_tails_once;
extern u32 g_to_left, g_to_drawn;   /* models left out, and drawn in the two drawings after the first, since the start */

/* The context's load (store 0) or store at c's PR and stack: the drawing that begins or ends there. */
void to_mark(const Sh4 *c, int store);
/* A model that the walk draws, at the entry TO_MODEL while a drawing runs: 1 when it lies there already and is left out
 * (the caller leaves as the game does while a step is not drawn), 0 when it is drawn. */
int to_model(const Sh4 *c);
/* That model was drawn (g_to.open): it is remembered when it was finished and all that it drew hides what lies behind. */
void to_drew(const Sh4 *c);

/* A model at the entry `pc` that belongs to such a drawing. The registers are asked first: most models are drawn from
 * elsewhere, and every read of g_to in between would be one more line of the small cache that the draw has just emptied. */
#define TO_HERE(c, pc) (UNLIKELY((pc) == TO_MODEL && (c)->pr == TO_WALK) && g_to.now)

/* At the load and the store of a context, before the native does it */
#define TO_MARK(c, store) do { \
    if (UNLIKELY((c)->pr == TO_LOADED || g_to.now)) to_mark((c), (store)); \
} while (0)

#ifndef __3DS__
extern int g_to_plant;  /* a planted fault, to prove the checks (SA_TAILS_PLANT=k, tests/tailsonce_check.c): 1 the matrix is
                         * not compared (the blur goes too), 2 a word of it is not, 3 the second drawing's models are
                         * remembered too, 4 so is what can be seen through, 5 what was remembered stays for the next picture,
                         * 6 models of other objects are looked up too, 7 only the first eight can be found, 8 a model
                         * that its draw did not finish is remembered, 9 Casinopolis as every other place */
#define TO_PLANT(k) (UNLIKELY(g_to_plant == (k)))
/* the PC runner's look at every model of these drawings (host tailscheck.c): what became of it, and the remembered one */
enum { TO_SAW_FIRST, TO_SAW_LEFT, TO_SAW_DRAWN };
extern void (*g_to_saw)(const Sh4 *c, int what, u32 i);
#else
#define TO_PLANT(k) 0
#endif
