#pragma once
/* Host only: SA_UNSEEN_MASK=1 zeroes, around the state lines' hashes, the words of main RAM that are not the same when models
 * outside the picture are left at once (core natives/unseen.h names them): the points' colours, the clipper's records, the
 * see-through list and what says how far it goes, saved on the stack and by an interrupt too; and the store queues. So a run with the switch on
 * and one without it have equal lines, if the game is the same. (With SA_HIDDEN_MASK=1 beside it: the saved registers fr0 to
 * fr11 and FPUL, hidcheck.h.) A rule changes the count of instructions, so an interrupt may stop the library's walk over its
 * sound buffer in another turn: in such a line the registers saved then are left out as well.
 * SA_TAILS_MASK=1: the stack words that the model draw leaves below r15, for Tails drawn once (core natives/tailsonce.h).
 * SA_WATER_MASK=1: the pool of the level's movable pieces with its lists, whose records a renewed sheet of water keeps in
 * another order, the stack deep below r15 and the unused places of the matrix stack (core natives/water.h); that the records
 * are the game's in all their words is watercheck.h's to say. */
void unseen_mask(int on);
int unseen_mask_walk(void);         /* the last line was such a one: the CPU's copies of those registers are left out too */
