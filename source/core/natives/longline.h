#pragma once
/* The search along a line, when the line is very long (config routines, bit 2048).
 *
 * A player against an object's box (0x8C033CDC): the game does not only ask whether he is in it. From where he was one step
 * ago to where he is it goes along the line (0x8C032D98), a point every 2.5 units, and asks for each point whether it lies in
 * the box, about 200 instructions; the first that does is where he is put. Mostly he has moved by less than 2.5 units. But a
 * player who was somewhere else a step ago makes a long line: "Tails follows Sonic" keeps Tails 1,000,000 units up until he is
 * wanted, and when Red Mountain began three boxes asked for 400,014 points each, 241 million instructions in one step of the
 * game: it stood still for seconds.
 *
 * The fast engine's matrix push, which the search calls for each point, then goes on along the line itself: over the points
 * that are out of the box's reach for sure, up to the first that is not (longline_ahead). The place is added up step by step as
 * the loop does it, because each sum's rounding is part of the place. The game's own code then runs that point's pass and all
 * later ones, at least the last two. A pass that finds nothing leaves nothing behind but the loop's variables and words
 * that the next pass writes again. As for the sphere query's far triangles (trifar_guest.h) the instructions of the points
 * passed over are not counted: with them the game's clock would run on for the fields that they took. */
#include "core/sh4.h"

#define LONGLINE_PUSH_RET 0x8C031AB6u /* where the push returns to that is called for a point */
/* c at the matrix push, called for a point (pr is LONGLINE_PUSH_RET): goes on along the line when it is long. */
void longline(Sh4 *c);
