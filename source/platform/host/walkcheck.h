#pragma once
/* Host only: the proof instruments and counters of the collision list walks in closed form (core natives/walkcf.h,
 * game_native.h g_walkcf_on; docs/design/natives.md, "The list walks in closed form"). The natives call these through
 * the hooks of walkcf.h, which are empty on the 3DS.
 *
 *   SA_WALKCF=mask       which walks answer in closed form (0: none; default WCF_BUILT)
 *   SA_WALK_ORACLE=1     the interpreter beside every answer, on a copy of the CPU, bounded by the slice as sh4_run
 *                        is: the answer's PC and slice and then the whole CPU struct (memcmp) must equal it; every
 *                        decline must have left every byte. "walk oracle:" lines at exit, with the compares per cell
 *   SA_WALK_FUZZ=n       the forged test (wcf_fuzz, called by main.c after boot, then exit): n forged searches per
 *                        built walk through the natives themselves against the interpreter, in both rounding modes
 *   SA_WALK_PLANT=k      a planted fault, to prove the instruments (1 the fit test skipped, 2 a snapshot word
 *                        wrong, 3 the cost one too high); never in a gate
 *   SA_GAME_NATIVE_STATS=1  also the "walkcf" counter lines at exit: per walk and entry the runs, answers, nodes,
 *                        instructions, declines by cause; the answered share of the runs and of the family's
 *                        instructions */
#include "core/natives/walkcf.h"
#include "core/sh4.h"

extern int g_wcf_oracle, g_wcf_plant;

typedef struct WcfCount { u64 runs, answers, nodes, insns, noatt, decl[WCF_ND]; } WcfCount;
extern WcfCount g_wcf_n[WCF_NW][2];  /* per walk and entry */
extern u64 g_wcf_cells[WCF_NCELL];   /* answers per cell (WCF_CELL) */
extern u64 g_wcf_fam[WCF_NW];        /* the walk's native: every instruction it charged */

/* Reads SA_WALKCF, SA_WALK_ORACLE, SA_WALK_PLANT once (game_native_lookup's first call, or the forged test). */
void wcf_env(void);

static inline void wcf_run(int w, int e) { g_wcf_n[w][e].runs++; }
/* A run at an entry that makes no attempt (g2_walk's heads and epilogue). */
static inline void wcf_noatt(int w, int e) { g_wcf_n[w][e].noatt++; }
static inline void wcf_answer(int w, int e, int cell, u32 nodes, s32 cost) {
    g_wcf_n[w][e].answers++;
    g_wcf_n[w][e].nodes += nodes;
    g_wcf_n[w][e].insns += (u64)cost;
    g_wcf_cells[cell]++;
}
static inline void wcf_fam(int w, s32 n) { g_wcf_fam[w] += (u64)n; }

/* A declined attempt; entry: the oracle's copy of the CPU at the attempt (NULL: oracle off or no copy). */
void wcf_decline(int w, int e, int why, const Sh4 *c, const Sh4 *entry);
/* The oracle: the interpreter from a copy of c for cost instructions, bounded by the slice as sh4_run is. */
void wcf_ref(Sh4 *ref, const Sh4 *c, s32 cost);
/* The oracle's compare, after the answer is written (c's pc and slice_left are still the entry's): the answer's pc
 * and slice left against the copy's, then the whole struct. */
void wcf_cmp(int w, int cell, const Sh4 *c, Sh4 *ref, s32 cost, u32 pc, s32 left);

/* The forged test (SA_WALK_FUZZ=n): returns the number of mismatches. */
long wcf_fuzz(long n);
