# Address groups

A guest memory access in generated code costs about 7 ARM instructions for a load and 9 to 11 for a store. Most
accesses in a block share a base value with another (stack pushes, struct fields, `@Rm+` runs), and each paid the full
RAM test again. Address groups test once per base value per block, in every v2 block and function-tier member.

## How it works

`group_scan` in `tools/recomp/sh4gen_v2.py` follows every register through a block as a root plus a constant offset.
Only `mov`, `add #imm`, `mov #imm`, `mova`, `add Rm,Rn` and the accesses' own increments keep a relation; any other write
makes a new root. Accesses with the same root form a group (starts within 4,095 bytes, stores within 96).

At the group's first access the block calls `mem_grp(b, span)` or, with stores, `mem_grp_st(b, span, s0, s1)`
(`source/core/hw/mem.h`, "Address groups"). It returns the host pointer of the lowest address b when every access would
take its fast path (main RAM, one mirror, no watched code under the stores), else NULL. Each access then uses pointer +
k, or with NULL does the plain access out of line. A delay slot may join a group but never start one.

## Why it is exact

The offsets are proven by the register analysis, and nothing between the check and an access can make it slow: a line
becomes watched only at a lookup, never inside a block, and a store only drops a watch. A failed check gives every
access its plain path. `group_selfcheck` runs every group's register effects on random values and asserts each address
is the base plus k; regeneration stops on a failure. The host's `address groups:` line counts groups that fell back.

The size model ignores groups, so they change only `recomp_blocks_NN.c` and `recomp_fblocks_NN.c`, never the table.
