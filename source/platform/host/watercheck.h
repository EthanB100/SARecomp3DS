#pragma once
/* Host only: the proof of the sheets of water (core natives/water.h; docs/design/natives.md).
 *
 *   SA_WATER_CHECK=1     beside every answer the interpreter runs the game's own routine from the same state, on a copy of the CPU, and
 *                        what it wrote is taken back. The question's words, what comes back in r0, the registers that a routine
 *                        keeps, the nodes, the near list and the pieces' list must be the answer's; at a making every node
 *                        and every record in its list's order, by content (which free record a triangle has is not the game's to
 *                        see). Every 64th time all of main RAM: nothing written elsewhere. And at every question: has a piece been made since
 *                        the last making that was seen? "water check:" lines at the end, exit code 9 on a mismatch
 *   SA_WATER_FORGE=n     with it: behind every answer n more questions of the same kind, at places of the check's own: anywhere over
 *                        the sheet and beside it, on corners, on edges, on a list's border; near lists that get full, with the game's
 *                        message and without, and slices that are nearly over, so that the native hands the game back in the middle:
 *                        the interpreter goes on from there to the return. Every 23rd making gets such a slice too. For Tails' flight:
 *                        points at the edge of what the game refuses, far away, next to 0, numbers that are none
 *   SA_WATER_BEND=n      every n-th making the sheet is another one for a step: a point moved sideways, the piece moved, turned or
 *                        scaled, a strip's point exchanged, a height that is no number; and up to eight times a piece that stands still
 *                        is made again beside its place
 *   SA_WATER_JUNK=1      behind every answer the dead words of the stack, the unused places of the matrix stack and the scratch registers
 *                        are overwritten (the dead words below WA_KEPT), behind a sheet's making the dead words, and behind every making the heights of the records that
 *                        wait for them: whoever reads them shows
 *   SA_WATER_DIGEST=f    a line to the file f for every making: a hash of main RAM without the stack, the unused places of the matrix stack, the records and the words
 *                        that only the making reads. Two runs of a recording, SA_WATER=0 and 31, must give the same file (with the same bends too)
 *   SA_WATER_WIN=1       in the fight with the fourth Chaos his health is 1 whenever it is more, off and on alike, so that one hit
 *                        ends it. A line at the end: "water fight: won at making N, then level L act A", or not won
 *   SA_WATER_SEED=x      another seed for all that
 *   SA_WATER_PLANT=k     a planted fault: 1 a flight refused too early, 2 the triangles' boxes too small, 3 the last height over a model instead of
 *                        the nearest, 4 a radius without its third corner, 5 the corners of every other triangle not exchanged, 6 the near
 *                        list's first two exchanged, 7 the window of the near list too short, 8 a still piece's table kept when it
 *                        is made anew (with SA_WATER_BEND), 9 the last record left out when all are made whole for a reader, 10 the room around a triangle's middle forgotten, 11 above and below left out, 12 a point that
 *                        moved sideways not seen (with SA_WATER_BEND), 13 nor anything else about the piece (the same), 14 the
 *                        piece's flags not given back, 15 a record named in the near list without its heights,
 *                        16 Casinopolis as every other level, 17 the generator's function around the making used all the same:
 *                        a stage's first pieces are made and nobody sees it (the full runner alone has it),
 *                        18 behind the door of a reader of the records the same door: it would stand for ever,
 *                        19 the registers not as the game's own making leaves them, 20 r15 not put back
 *                        behind the call for the pieces near (with SA_WATER_FORGE); and in what the answers leave on the stack: 21 the
 *                        model's words not counted off (flight, over a model), 22 a height that looked at a triangle and found
 *                        nothing leaves no trace, 23 the first triangle near the six ways' point instead of the last, 24 the triangles that
 *                        stand on their edge forgotten (with SA_WATER_FORGE), 25 the node of a renewed sheet; and 26 a flight
 *                        refused by a hair too early (with SA_WATER_FORGE) */

/* Reads the switches above; nothing else happens without them. */
void water_check_open(void);
/* The report. Returns the number of mismatches. */
long water_check_close(void);
