#pragma once
/* Host only: the pass "every object against every other" checked as a whole, with the game's own code for the pairs that touch
 * (core natives/routines.h rt_pairs, game_native.c gn_pairs; docs/design/natives.md, "Small routines"). paircheck.c says how.
 *
 *   SA_PAIRS_FORGE=n[:EVERY[:SEED]]  n forged passes at every EVERY-th pass of the running game (default 100) that finds two objects
 *                                    or more, then the planted faults; "pairs forge:" lines at the end. The game itself goes on as
 *                                    if nothing had been. Needs fast mode (SA_FAST=1), a session with objects in it and no other
 *                                    thread that writes main RAM (SA_GD_THREAD=0): the gate pairs-forge has the warp bot for that */

/* Reads SA_PAIRS_FORGE; nothing else happens without it. */
void pair_check_open(void);
/* The report. Returns how much is wrong: passes that differ, kinds of pair never met, planted faults not found. */
long pair_check_close(void);
