#pragma once
/* Host only: the proof instruments of the drawing work that a step which is not drawn leaves out (core
 * natives/hidden.h; docs/design/natives.md, "The work of the step that is not drawn").
 *
 *   SA_HIDDEN_SHADOW=1     the interpreter runs every piece that the fast engine would leave out; beside it the row says
 *                          what it would write. "hidden shadow:" lines at exit. A mismatch is a stack word or a register
 *                          that the row has with another value, a store of the piece to anywhere else, or a register
 *                          that the row does not set and the game reads before it sets it again, or a judged call of
 *                          tools/recomp/sh4live.py that is not as judged. And every vertex weld
 *                          whose first inverse is left out: what stands behind the second one, and that nothing loads
 *                          the first
 *   SA_HIDDEN_FORGE=dir    the forged test (hid_forge, called by main.c after boot, then exit): every row of the table,
 *                          with its stage's program loaded from dir (tools/recomp/hiddentab.py images), on forged
 *                          registers, stacks, objects and trees, against the game's code in the interpreter; and
 *                          vertex welds on forged matrices
 *   SA_HIDDEN_SEED=x       another seed for it
 *   SA_HIDDEN_MASK=1       the state lines' hash of main RAM leaves out the words that are not the same with the rule
 *                          on (hid_mask), and the "regs" lines the registers (hid_masking), so that two runs can be
 *                          compared field by field
 *   SA_HIDDEN_PLANT=k      a planted fault (hidden.h HIDDEN_PLANT), to prove the instruments: only the gate `hidden` */

/* Reads SA_HIDDEN_PLANT and SA_HIDDEN_MASK, once. */
void hid_env(void);
/* The shadow: chains itself to g_interp_hook; the report returns the number of mismatches. */
void hid_shadow_open(void);
long hid_shadow_report(void);
/* The forged test: returns the number of mismatches. */
long hid_forge(const char *dir);
/* on: the words that differ with the rule on read 0; off: they are as they were (around a hash of main RAM). Does
 * nothing without SA_HIDDEN_MASK=1. */
void hid_mask(int on);
int hid_masking(void);
