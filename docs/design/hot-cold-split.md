# Hot/cold split

Why: the first New 3DS run stalled a third of its cycles on instruction fetch (47.5
I-cache misses per 1000 instructions where generated code runs). Azahar models no caches.

**What GCC did before.** `-freorder-blocks-and-partition` is refused on ARM ("not supported on this
architecture": arm.c turns it off because it cannot place literal pools for a split function).
GCC's block reordering already put each function's main path first and its rare paths (the
`UNLIKELY(hw_) && UNLIKELY(g_irq_dirty)` exits that write every register back, the memory slow
paths, the chain-failure returns) after it, then the literal pool. So a hot block was
`[main path][rare paths][pool]`, and the next function followed: cold code sat between all hot
code, and the pool the main path loads from sat behind the cold code.

**What the split does** (Makefile rule for `recomp_blocks_*`, `recomp_tblocks_*`,
`recomp_fblocks_*`; `COLDSPLIT=0` turns it off):
- compile to assembly with `-dA` (GCC prints every basic block with its estimated count and the
  probability of each incoming edge; `-g0`, because CFI cannot follow moved code; checked: `-g0
  -dA` gives the same code as `-g`);
- a block is cold when every way into it is an unlikely edge (GCC's guess at most 10.5%, which is
  what `__builtin_expect` gives) or comes from a cold block; v2 and threaded blocks also when GCC
  estimates them below 0.5% of the entry (not the function tier: its entry switch spreads the entry
  count over every member PC); switch edges ("adjusted" quality) never count as unlikely; the entry
  block, switch dispatches and switch targets never move;
- cold blocks go to the section `.coldtext.F` of their function F (one symbol `F.cold`). `3dsx.ld` names
  no such section: the link always uses a section ordering file that puts them at the end of
  `.text`, after all hot code (`source/platform/3ds/textorder.ld`, or the game-derived
  `build/linkorder_fast.ld`, `build/linkorder.ld` in the exact engine's 3DS builds: see [The
  link-order tool](link-order.md) and "Hot/cold split and link order together");
- a block whose fall-through now lives in the other section gets an explicit `b`; literal loads in
  moved code use copies of the pool words placed after the moved block (pc-relative range); pools
  stay with the hot code; anything not understood (byte switch tables, a pool word used other than
  by a load) leaves the function as GCC wrote it; the assembler runs with `--fatal-warnings`.

**Exactness:** only the place of code changes. `tools/layout/coldsplit_check.py PLAIN.elf SPLIT.elf` walks
every generated function of both ELFs in lockstep over its control-flow graph (internal
unconditional branches transparent, every other word identical except branch and literal offsets,
the same call targets, the same literal values or symbols, switch tables followed, a one-to-one
pairing of instructions). Plus the play3b hardware-test replay in Azahar (checkpoints).

**Measured (2026-10-27, hardware test against the base tree):**
- per file: 53-58% of the instructions of the v2 functions that have cold blocks move, 49% in the
  function tier (68 of 78 functions; 10 with byte switch tables stay whole), 20-28% in the threaded tier;
- `.text` 38.36 MB -> 25.18 MB, `.coldtext` 14.13 MB: +0.95 MB of code (added branches, pool copies),
  image end +928 KiB (49,549 KiB; 14,960 KiB below the code-region limit), so about 0.9 MiB less linear
  memory; long-branch veneers 169 -> 29 (the hot text is now below 32 MB);
- the top 2,000 units of the fn60 block profiles (play3b, az-0001, the fps60 run; about 90% of the
  generated-code cost): 3,507 KiB of whole functions in 1,702 pages over 35.2 MiB before; 1,436 KiB of
  hot parts in 1,087 pages over 22.8 MiB after (2,242 KiB moved out). Top 100: 699 -> 346 KiB;
- `coldsplit_check`: 198,058 generated functions, 8,686,929 instruction pairs, 298 switch tables
  followed; one difference, `B_8C0373EA_9B3DF696_12`, where `-g0` alone (no split) schedules two
  independent loads differently from `-g` (GCC's debug-dependent scheduling; same code with and
  without `-dA`);
- Azahar play3b hardware-test replay of that build: frame 30000, hashes 10/10, the same hash lines as
  the replay. Azahar cannot show the speed (no caches): the console decides.
