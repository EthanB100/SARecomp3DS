#pragma once
/* The drawing work of a step that is not drawn (docs/design/natives.md, "The work of the step that is not drawn").
 *
 * When a picture takes two fields or more the game runs its objects once for every step and draws one of the steps;
 * [HIDDEN_STEP] is 0 in the step it draws. In the others the objects still prepare their drawing: matrix push, rotate,
 * move, walk the object tree, pop; only the model draws at the end of it return at once. Nothing of a piece between a
 * push and its pop is ever looked at again but the words it leaves on the stack, which later routines may read before
 * they set them, and the registers its routine keeps for its caller.
 *
 * So at the matrix push the fast engine looks up the push's return address in a table (hidden_table.h). A row holds
 * what the piece would leave: the stack words, each from a register, a constant or a word in memory, and the
 * registers. hidden_step works them out, writes them and goes on after the pop. A place where the tool that makes the
 * table could not prove every one of them from the code has no row: there the game's own code runs, and so it does when
 * something is not as the row says.
 *
 * And in every step an inverse that nobody reads. For a vertex weld between two bones the loop at 0x8C07A49C copies both
 * matrices and inverts the copies where they lie. A weld of kind 2, and nearly every one is, reads the second inverse
 * alone, and every stack word that the first one leaves is written again by the second. So where an inverse asks for its
 * determinant hidden_inverse sends the first one of such a weld straight back to the loop; its copy stays as it is. Not
 * when the second bone is still unknown: the loop then goes on without the second inverse, and the first one's stack
 * words stay. A second matrix with the determinant 0 leaves no stack words either: hidden_again then sends the loop back
 * to the weld's start, and it does both in full. */
#include "core/natives/hidden_table.h"
#include "core/sh4.h"

#define HIDDEN_STEP 0x8C754E08u     /* the step of the picture; 0: the one that is drawn */
#define HIDDEN_PUSH 0x8C639BB0u     /* the matrix push */
#define HIDDEN_POP 0x8C639AD8u      /* the pop */
#define HIDDEN_WELD 0x8C07A784u     /* the weld loop, before a weld's first copy */
#define HIDDEN_WELD_1 0x8C07A7A6u   /* where the first inverse goes back to */
#define HIDDEN_WELD_2 0x8C07A7ECu   /* and the second */
#define HIDDEN_WELD_MX 0x8C798658u  /* the first copy */

/* 1: the pieces are left out, by the fast engine's compiled code only (matrix_native.c's lookup; the exact engine and
 * the interpreter run them all). The game goes on alike either way, but the count of instructions and some words that
 * nothing reads are not the same: the apps turn it on (config hidden_draw), the PC runner only with SA_HIDDEN=1; a
 * replay has the recording's state (core/game/replog.h). Read at every push of a step that is not drawn. */
extern int g_hidden_on;
extern u32 g_hidden_left, g_hidden_ran; /* pieces left out, and pieces with a row that ran in full, since the start */
extern u32 g_hidden_inv;                /* inverses left out */

#ifndef __3DS__
extern int g_hidden_plant;  /* a planted fault, to prove the checks (host SA_HIDDEN_PLANT=k, the gate `hidden`): 1 the
                             * lowest stack word of a row not written, 2 written with another value, 3 the last
                             * register of a row with another value, 4 rows used without their stage's code, 5 pieces
                             * left out in the step that is drawn too, 6 a tree's frames one word off, 7 a weld's
                             * first inverse left out when its second bone is unknown too, 8 and no way back when the
                             * second matrix has no inverse, 9 loads from the words that a piece writes, 10 stores
                             * into a line of watched code, 11 the way back also for an inverse that no weld called */
/* the forged test sees every operation of a row before it runs, and the temporaries (host hidcheck.c) */
extern void (*g_hidden_trace)(const Sh4 *c, u32 op, const u32 *t);
#define HIDDEN_PLANT(k) (UNLIKELY(g_hidden_plant == (k)))
#else
#define HIDDEN_PLANT(k) 0
#endif

/* Is the main program's code the one that the table was made from? (a lookup's guard) No in a build without the table. */
int hidden_code_ok(void);
/* The first row of the place that c's PR names, for the stage in memory now; NULL: none */
const HidRow *hidden_row(const Sh4 *c);
/* c at the matrix push, called from row's place: writes what the piece leaves, sets the registers and the PC to where
 * the game goes on, and returns 1. Else the CPU stays as it was: 0 when something is not as this row says (another row
 * of the place may fit), -1 when a tree's walk had to stop: what it wrote by then the piece is going to write itself,
 * and no other row may be tried. */
int hidden_leave(Sh4 *c, const HidRow *row);
/* All of it for a push in a step that is not drawn: 1 when the piece is left out, 0: run it */
int hidden_step(Sh4 *c);
/* c at the determinant, called by an inverse that goes back to HIDDEN_WELD_1. 1: it is left out, and c is back there */
int hidden_inverse(Sh4 *c);
/* c behind the determinant, which is 0. 1: the weld's first inverse was left out, and c is at HIDDEN_WELD to do both */
int hidden_again(Sh4 *c);

/* What is kept of a place. Its row: until a store into watched code, as every range that a "yes" rests on is watched. (A
 * "no" can only go stale the safe way: the piece runs.) And the stack pointers that have been let through. */
typedef struct HidPlace {
    u32 pr, gen;
    const HidRow *row;              /* the first one for the stage in memory now; NULL: none */
    u32 sp, mx, depth, max;
    u32 unused;
} HidPlace;
extern HidPlace g_hid_place[256];
#define HID_PLACE(pr) (&g_hid_place[((pr) >> 1) & 255u])
/* Is it known that the push's place has no row? Two in three pushes are of such a one. */
static inline int hidden_none(const Sh4 *c) {
    const HidPlace *p = HID_PLACE(c->pr);
    return p->pr == c->pr && !p->row && p->gen == c->code_gen;
}
