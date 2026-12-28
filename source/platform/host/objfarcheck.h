#pragma once
/* Host only: the proof of the placed objects that are too far away (core natives/objfar.h; docs/design/natives.md).
 *
 *   SA_OBJFAR_CHECK=1      beside every answer the interpreter runs the game's own search from the same state, on a copy of the CPU,
 *                          to the next place that comes in or to the search's end. Where it stops, every register and
 *                          the stack word must be the answer's (fr0 aside, where only a place further back wrote it). So no
 *                          step can miss a place, bring in one too many or take another order. "objfar check:" lines at
 *                          the end; a mismatch is exit code 8. So is a session that says little: one in which the game
 *                          met an illegal instruction (the moves below can crash it) or the warp bot did not run a target
 *   SA_OBJFAR_TOUR=u       with it: the player is carried u units a step from one placed object to the next
 *   SA_OBJFAR_JUMP=n       every n-th step he is thrown to a place near one of them
 *   SA_OBJFAR_JUMP2=n      the same for the other player
 *   SA_OBJFAR_HIDE=n       every n-th step the other player is gone for seven steps: the search changes its form
 *   SA_OBJFAR_KILL=n       every n-th step a place that has no living object is marked as the game marks one whose object
 *                          is not to come back
 *   SA_OBJFAR_RESTART=n    every n-th step the game's own routine for a restart runs behind the search
 *   SA_OBJFAR_GAME=1       the game goes on with the answers of its own search: a crash that these moves bring about comes
 *                          there too, and is then not the rule's doing
 *   SA_OBJFAR_SEED=x       another seed for all that
 *   SA_OBJFAR_PLANT=k      a planted fault (objfar.h OF_PLANT) */

/* Reads the switches above; nothing else happens without them. */
void objfar_check_open(void);
/* The report. missed: the warp bot's targets that were not run. Returns 0 when every search was the game's and the session
 * went its whole way. */
long objfar_check_close(int missed);
