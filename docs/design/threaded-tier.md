# Threaded tier

The recompiler only translates blocks some trace saw, and static discovery (`tools/recomp/sh4static.py`,
[COVERAGE.md](../COVERAGE.md)) finds the rest of the game's code on the disc. As v2 code all of it would be hundreds of
MB, so everything that is not hot gets a compact second tier.

## Tiers

A block whose trace count reaches `--hot-min` (40,000 in the installed sets) gets v2 code
([recompiler-blocks.md](recompiler-blocks.md)); every other traced block and every static record is threaded.
`--hot-min 0` makes everything v2, `--all-threaded` everything threaded. A chain's count includes the counts of the
chains that fall through into it, because the tracer counts an entry only when it is jumped to; otherwise the code after
a hot loop's not-taken branch would run threaded. The v2 blocks' C is identical to a plain v2 regeneration.

## Tier rules

Fast set only: `--tier-rules FILE` (with `--untimed` and an explicit `--out`) gives v2 code to blocks the global count
leaves threaded. A count rule `<group|*> <LO-HI|*> <min>` applies the `--hot-min` test to one manifest group and
physical address range; a pin `pin <PC> <HASH> <BYTES>` names one block by its table key; `cap <KB>` stops an oversized
run. `tools/recomp/pins_from_trace.py` writes the pins of a place from the block trace of a recording: a stage no trace had
reached runs its code in the slow form, however hot it is there. A key holds the PC as the table has it, all 32 bits: some
blocks have a row at `0C......` and one at `8C......`, and only the row of the address that runs counts. The generator
warns about pins that name no block. Guards keep a block threaded when a v2 block already starts at its PC or v2 cannot
make it. A rule changes which function a row names, never the row, so function-tier, nolink and pin lists stay valid. With rules only 1ST_READ and the
libraries hold link targets ([fast-generated-set.md](fast-generated-set.md)). The run writes `recomp_rulecounts.txt` and
`recomp_pins.txt`; `--install` runs `fpfold_check.py` first.

## Threaded code

Same boundaries, hashes and table entries as v2, so either tier can serve a block.

- Every instruction is one call to a routine specialised on its opcode in `recomp_klib.c`, returning `c` so it stays in
  r0. Opcodes only static blocks use, fewer than `--klib-min` (4) times, call the interpreter's handler (`kx`).
- The code is position-independent: `c->pc` holds the entry PC, so identical code at several addresses, above all the
  event overlays' library copies, shares one function `T_<hash>`.
- A routine that may set `irq_dirty` tags its return value (`THR_TAG`); the block then leaves (`cx_irqx`) or does v2's
  in-block check (`cx_irqt`).
- Every terminator tail-calls an exit helper in `source/core/recomp_thr.c` (`musttail` on GCC).

The handlers run in the interpreter's order, so the tier is exact by construction. `recomp_thr.h` refuses files made
for other helpers (`SH4THR_ABI`).

## Static records

Count-0 records (`static_<group>.satb`, grouped by `build/trace/manifest.csv`) never change traced chains. `--budget-kb
N` admits static groups in priority order while the estimated size (`EST_*` in `sh4recomp.py`) fits, and prints what was
dropped.

## Run time

The table is sorted by RAM offset, PC, v2 first, longest first, with `g_recomp_dir` indexing every 64 bytes of RAM; the
first matching variant wins. Only that variant is watched, so data an overlay keeps where others have code does not
empty the front cache.

## Two limits on the 3DS

The image must end below `0x04000000`, the end of the code region; `source/platform/3ds/image_limit.ld` fails any link
past it and `ciainfo.py` checks a CIA. The emulated RAM is therefore mapped in the heap area, not in `.bss`
([real-hardware.md](real-hardware.md)).

The limit that binds is the 124 MB mode's commit limit: every KiB of code is a KiB less linear memory for textures.
Keeping about 10 MiB free at peak allows about 66,000 KiB of image plus RAM, hence `--budget-kb 45000`. The apps' images
are about 36 MiB; `sys: budget` in the log has the real split.

## The whole game: every trace

`tools/regen_tables.sh` regenerates from every trace in `build/trace` (base traces, `attract.satb`, the warp-bot traces
the manifest lists, `rm_k.satb`, `ic_b.satb`, the static groups) with `--budget-kb 45000 --hot-min 40000
--fpu-spec-min 2000`, prints the command, and reproduces the installed set byte for byte. `--holdout` leaves out the
warp-bot traces, `--cov DIR` takes them from a coverage folder. More traces raise counts: check the dropped groups.

The installed sets, both game-derived: `source/recomp` (exact, `--install .`, with `build/trace/funcs.txt` when present)
and `source/recomp_fast` ([fast-generated-set.md](fast-generated-set.md)). [BUILDING.md](../BUILDING.md) has the steps.
After a regeneration run the gates and the rounding check ([sh4-fpu.md](sh4-fpu.md)). `tools/gates.sh` refuses a runner
built without a generated set.
