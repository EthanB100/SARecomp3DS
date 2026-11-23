# Address groups

One RAM test per base value per block, exact, in every v2 block and function-tier member
(generator-level work).

**Measured first** (host block profile of play3b, gameplay, 11,144 fields; the hottest v2
blocks compiled for the 3DS and their main path counted with objdump):
- v2 code runs 7.4 guest instructions per block run; 21.4% of them are loads, 10.7% stores,
  5.1% `mov.l @(disp,PC)` (literal pool), 1.6% `mov.w @(disp,PC)`.
- A load costs about 7 ARM instructions (address add, `ldrb` of `g_ram_top`, compare,
  branch, `bic`, `add #0x08000000`, `ldr`), a store about 9-11 (the code-watch byte too).
  About 63% of the accesses share a base value with another access of the same block (stack
  pushes and pops through r15, struct fields, `@Rm+` runs, `@(R0,Rm)` with a constant or the
  same R0): each pays the full test again.

**What it does.** `group_scan` follows every general register through a block as (root,
offset): a root is a sum of atoms (a register at entry, or a value an instruction made), the
offset a constant. Only `mov`, `add #imm`, `mov #imm`, `mova`, `add Rm,Rn` and the accesses'
own post-increments and pre-decrements keep a relation; every other write (templates' write
sets, handler calls: every register they touch) makes a new atom. Accesses with the same root
form a group (two at least; starts within 4,095 bytes, stores within 96). At the group's first
access the block calls `mem_grp(b, span)` (loads only) or `mem_grp_st(b, span, s0, s1)`
(`mem.h`), with b the group's lowest address: it returns the host pointer of b if every access
of the group would take its fast path (main RAM; the same 16 MiB mirror, so start + k maps to
pointer + k; for stores no watched code word in the lines of their start addresses), else
NULL. Each access then reads or writes pointer + k, or, with NULL, does exactly the plain
access out of line (`mem_read32_nf`, `mem_w32_nf`...). The delay slot may join a group (it runs
after every check), never start one; the store-queue runs keep their own fast path.

**Why it is exact.** The addresses are fixed by the code (the group's offsets are proven by the
register analysis), and nothing between the check and an access can turn a fast access into a
slow one: a line becomes watched only through a lookup (`recomp.c` `watch_range`,
`recomp_code_ok`), never inside a block; a store only ever drops a watch. A failed check gives
every access its plain path, so the result is the same as before in every case.
`group_selfcheck` checks every group of every generated block independently: it runs the
block's register effects on random values (real semantics for the relation-keeping
instructions, a new random value for every other write) and asserts that each grouped access's
address is the group's base, evaluated where the generated code evaluates it, plus k
(regeneration stops on a failure). The host run summary counts the grouped accesses that took
the plain path (`address groups:`).

**The table does not change.** `sh4recomp.py`'s size model (`EST_V2_C`, calibrated on C text)
counts each v2 block's C without its groups, so the static groups the budget admits, the
block table, the threaded files, the library and `recomp_funcs.c` are byte-identical to the
installed set; only `recomp_blocks_NN.c` (now 22 files: the C is longer) and
`recomp_fblocks_00.c` change. 14,701 groups with 55,308 accesses in the v2 blocks.

**Static result** (the 400 hottest v2 blocks of play3b gameplay, regenerated and compiled for
the 3DS, main path weighted by runs): 6.74 to 5.99 ARM instructions per guest instruction
(-11.2%), code -4.8%. Dynamically 54% of the executed v2 accesses in play3b gameplay are in a
group (812 M behind 219 M checks). Function tier ARM 744,688 to 714,552 bytes (-4.0%). 3DS
images: bench `__end__` 0x0319F540 to 0x03065540 (-1,254 KiB: as much more linear memory); play
48,501 KiB (16,008 KiB spare under 0x04000000), data 48,666 KiB (15,844); both CIAs pass
`ciainfo.py`. Hardware-test build, play3b in Azahar with the DSP firmware: hashes 10/10, minimum
`linfree` 12,606 KiB at field 16,706 (main: 11,362), `texfail` 0, `evict` 0, `tafail` 0.

**Exact** (the base tree + the generator, regenerated through `tools/regen_tables.sh` with the
installed `funcs.txt`; the tier's regions are unchanged, so no new list): `tools/gates.sh` all OK
with the usual last lines (g5600 on three engines = si.txt, replay 5/5, 10/10 card EFF7BCEE,
26/26, replay-pf, bot, warp-script, g5600-fps60, fps60-replay, native-exits, native-selftest); the
`-frounding-math` runner (g5600 and replay; its 5,600 lines equal the normal runner's);
`fpfold_check.py` on every v2 file and the tier: only `B_8C02D278`, the known harmless case (also
on main's set); play3b per field recompiled == interpreter (31,835 lines) and with
`SA_NO_FUNCS=1` 10/10; a recorded session (az-0001) 53/53 (1 poke, 0 bad). Grouped accesses that
took the plain path: about 500 per field in play3b, 320 in az-0001 (the run summary).

**Azahar** (bench builds of the base tree and the branch, play3b, per category avg fps, 1% low,
full%; every one of the 28 hash lines identical between the two runs, the 10 inside the session
equal to the recording's):

| category | base | address groups |
|---|---|---|
| movie | 61.9, 18.8, 83.4% | 62.6 (+1.2%), 18.9, 86.9% |
| cutscene | 103.5, 53.1, 99.8% | 107.3 (+3.6%), 54.4, 99.9% |
| gameplay | 95.0, 45.0, 99.7% | 98.4 (+3.6%), 46.2, 99.8% |
| menu/loading | 87.1, 5.6, 93.1% | 89.3 (+2.5%), 5.6, 93.1% |
| saving | 258.7, 42.8, 99.4% | 266.1 (+2.9%), 43.1, 99.4% |
| all | 98.4, 18.7, 98.7% | 101.8 (+3.4%), 18.8, 98.8% |

SH-4 per field (perframe.py): Emerald Coast act 1 9.22 -> 8.86 ms (-3.9%), act 2 8.84 -> 8.46
(-4.3%), the Chaos 0 fight 12.10 -> 11.45 (-5.4%), the opening (fields 1-9253) 9.37 -> 8.98
(-4.2%); the sound worker, render and present unchanged. More than the static estimate (about
0.25 ms per gameplay field after the usual 0.75, extrapolated from the 400 hottest v2 blocks'
main paths, two thirds of the v2 instructions). movie1 (avg, 1% low, full%; the 18 hash lines
identical): movie 63.5, 44.8, 84.6% -> 64.4 (+1.3%), 45.4, 90.8%; cutscene 90.8, 52.0, 99.8% ->
94.2 (+3.7%), 53.3, 99.8%; gameplay (the Speed Highway demo) 90.6, 62.9, 100% -> 94.9 (+4.8%),
66.2, 100%; menu/loading 79.7, 4.9, 92.8% -> 80.5 (+1.0%), 4.8, 93.0%; all 75.0, 18.5, 92.2% ->
76.7 (+2.2%), 18.3, 95.0%.

On the tree merged with the base tree (3DS buttons, uncompressed CIAs: no core or host change)
g5600 and replay ran again (OK, the same lines), and both CIAs pass `ciacheck.py` and `ciainfo.py`
(play 48,501 KiB, data 48,666 KiB).

**Tried and not kept / not done** (measured):
- *RAM base in a register* for the remaining single accesses (`ldr v, [base, off]` instead of
  `add #0x08000000`): -0.3% on the same 400 blocks; not worth a register.
- *Calls and returns kept inside tier functions*: of the tier's exits in play3b gameplay, calls
  and returns between members of the same function are 0.1 M of 299 M edges; the cross-function
  ones (12.5 M: libm 8C10EEC4 / 8C10FAF8 / 8C10EF9A / 8C10E5F8 / 8C10D042 / 8C10E6F8, visibility
  8C09190C / 8C09105A, sort 8C02F5E0 / 8C02F63C, 8C01998E / 8C019BE6) are the fn60 batches'
  native targets (L, C, S). Merging those regions would be undone by the natives.
- *Baked literal pools*: no literal word of a hot v2 block lies inside its hashed bytes (the
  pools follow the function), so baking needs a second guard (an extended hash range watches the
  code between, a new runtime check); GCC already shares the base of nearby literal addresses (a
  literal load costs 1-2 ARM). Estimated 0.05-0.08 ms per gameplay field.
- *Tier entry prologues* (all locals loaded, a switch on c->pc): about 3,400 entries per gameplay
  field, mostly calls into small leaf functions (atanf, the visibility test, ...), again the
  fn60 natives' targets.
