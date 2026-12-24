#pragma once
/* Host only: the proof instruments of the sphere query's far triangles (core natives/trifar.h, trifar_guest.h;
 * docs/design/natives.md, "The sphere query's far triangles").
 *
 *   SA_TRIFAR_SHADOW=1     the interpreter runs everything while the look-ahead decides beside it: "tri shadow:" lines at
 *                          exit. A mismatch is a candidate it would have stepped over that the game hits, a word that
 *                          stepping over it would have left different after the query (or read inside it), a live
 *                          register or a loop variable that differs where the loop goes on
 *   SA_TRIFAR_FUZZ=n       the forged test (tri_fuzz, called by main.c after boot, then exit): n single triangles near
 *                          the margins' boundary and n / 8 whole queries through the game's own code in the interpreter
 *   SA_TRIFAR_SEED=x       another seed for it
 *   SA_TRIFAR_PLANT=k      a planted fault (trifar.h TRIFAR_PLANT), to prove the instruments; never in a gate */

/* Reads SA_TRIFAR_PLANT, once. */
void tri_env(void);
/* The shadow: chains itself to g_interp_hook; the report returns the number of mismatches. */
void tri_shadow_open(void);
long tri_shadow_report(void);
/* The forged test: returns the number of mismatches. */
long tri_fuzz(long n);
