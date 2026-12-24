#pragma once
/* The sphere query's far triangles (trifar.h), the guest's side: the loop's addresses, the switch, the counters, and
 * what the fast engine's matrix push does when the loop calls it (matrix_native.c mx_push_far; trifar.c).
 *
 * The loop, per candidate: a head of 58 straight instructions copies the candidate's edges, the sphere's place and
 * its motion into the routine's frame, then calls the matrix push. There the look-ahead steps over the candidates
 * that cannot be hit: it moves the two loop variables on, as the loop's end does (r12, the list entry; the count left
 * in the frame), and returns to the head for the candidate it stopped at, which the original code runs unchanged. The
 * head and what follows read nothing that a candidate leaves but fr12, which the C library's functions save on the
 * stack before the loop sets it again: the step sets it. */
#include "core/hw/mem.h"
#include "core/sh4.h"

#define TRIFAR_LO 0x8C029B00u       /* the routine (its hash is the guard, trifar.c) */
#define TRIFAR_BYTES 0xB80u
#define TRIFAR_HEAD 0x8C029BF6u     /* the head of a later candidate */
#define TRIFAR_PUSH 0x8C639BB0u     /* the matrix push */
#define TRIFAR_PUSH_RET 0x8C029C76u /* where the loop's push returns */
#define TRIFAR_HIT 0x8C02A00Au      /* a candidate is hit: the only place where results are written */
#define TRIFAR_NEXT 0x8C02A406u     /* the loop's end: the next candidate */
#define TRIFAR_END 0x8C02A416u      /* after the loop */
#define TRIFAR_FRAME 0xF4u          /* the frame's bytes from r15 on */
#define TRIFAR_LEFT 0x14u           /* in it: candidates left, this one included */
#define TRIFAR_HITS 0x8C73E340u     /* the query's hits so far */
#define TRIFAR_ERRNO_WORD 0x8C7AC048u
#define TRIFAR_ERRNO_NAN 0x44Du     /* what the C library writes there for a NaN */
#define TRIFAR_LIST_MAX 4096        /* longer lists are not looked at */

/* 1: far triangles are stepped over, by the fast engine's compiled code only (matrix_native.c's lookup; the exact
 * engine and the interpreter run them all). A query leaves the same memory either way, but the instruction count is
 * not the same: the apps turn it on (config trifar), the PC runner only with SA_TRIFAR=1, as its checks compare the
 * count with the interpreter's; a replay has the recording's state (core/game/replog.h replog_trifar_state). Read at
 * every call of the loop's push. */
extern int g_trifar_on;
extern u32 g_trifar_run, g_trifar_skipped; /* candidates run in full and stepped over, since the start */

#ifndef __3DS__
extern int g_trifar_plant; /* a planted fault (trifar.h TRIFAR_PLANT; host SA_TRIFAR_PLANT=k), never in a gate */
extern u64 g_trifar_note[2]; /* distance tests and classes computed by the look-ahead */
#define TRIFAR_PLANT(k) (g_trifar_plant == (k))
#endif

/* Do the routine's code, that of the functions its margins rest on, and their constants match? (a lookup's guard) */
int trifar_code_ok(void);
/* c at the loop's push: how many candidates from the current one on can be stepped over; 0 when anything is not as
 * the loop has it. *fr12: what the last of them would leave in fr12. Only reads the guest; it keeps what it found out
 * about the rest of the list for the loop's next push (trifar.h TrifarRun). */
s32 trifar_count(const Sh4 *c, u32 *fr12);
/* The same, and steps over them: 1 when it did (go on at TRIFAR_HEAD), 0: run the current one. */
int trifar_step(Sh4 *c);
#ifndef __3DS__
s32 trifar_count_anew(const Sh4 *c, u32 *fr12); /* for the checks: trifar_count with nothing kept; changes nothing */
#endif
