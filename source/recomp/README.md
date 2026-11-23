# Generated recompiler blocks

This folder holds the **exact set**: SH-4 code of the game turned into C ahead of time. Only this
README is in git. Everything else here is derived from the game's own code, so it is **not
committed** (`.gitignore`: `source/recomp/recomp_*.c`, `source/recomp/arm7_static.inc`,
`source/recomp.new/`) and must never be uploaded.

`tools/recomp/sh4recomp.py` writes the `recomp_*.c` files from block traces (`SA_TRACE_BLOCKS`) and static
discovery (docs/design/recompiler-blocks.md, "Block recompiler"; docs/COVERAGE.md):

- `recomp_blocks_NN.c`: v2 blocks (hot code, `tools/recomp/sh4gen_v2.py`);
- `recomp_tblocks_NN.c`: threaded blocks (cold and static code, `tools/recomp/sh4gen_thr.py`, helpers in
  `source/core/recomp_thr.c`);
- `recomp_klib.c`: the threaded tier's opcode library (`k_XXXX`);
- `recomp_fblocks_NN.c` and `recomp_funcs.c`: the function tier, hot guest functions compiled as one
  C function each (`tools/recomp/sh4gen_func.py`, from the list `build/trace/funcs.txt`). Without a list,
  `source/core/recomp_func_none.c` stands in;
- `recomp_table.c`: every block, sorted by PC.

`tools/recomp/arm7gen.py` writes `arm7_static.inc` (the sound CPU's driver code).

Without these files the builds fall back to the interpreter and the native blocks (`RECOMP_EMPTY`),
far slower, and `tools/gates.sh` refuses such a runner (`GATES_ALLOW_EMPTY=1` accepts it).

## How to make or install the set

`tools/regen_tables.sh --install <tree>` generates the set from the traces in `build/trace` and the
manifest, and installs it into `<tree>/source/recomp` (through `source/recomp.new`, one rename per
file, `recomp_table.c` last). It removes leftover `recomp_*.c` and keeps this README and
`arm7_static.inc`. Regenerate only through that script, never from a `build/trace/*.satb` glob (it does
not reproduce the installed set).

To copy the set into a new checkout by hand, copy **without preserving times** (plain
`cp`, then `touch`), or make links stale objects, and delete files the new set does not have: a stale
`recomp_*.o` that is still linked duplicates `B_` symbols. After a new fast set (below), rebuild the link-order list
(`tools/layout/linkorder_regen.sh`, which writes `build/linkorder_fast.ld`), or new functions land in the cold tail of
`.text`. Re-running `linkorder_regen.sh` concerns the fast set (`source/recomp_fast`) only: the 3DS apps do not use a
link-order list for the exact set.

Check an installed set by its hash: the first 8 hex digits of the sha256 of the output of
`sha256sum recomp_*.c`, run in this folder (docs/BUILDING.md, "Checking a set"). A set made from the same traces by the
same generator has the same hash; a different trace set gives a different but equally exact set.

## The fast set is a sibling folder

The 3DS apps (the play app and the hardware test) link a different set, `source/recomp_fast/` (also not committed:
`source/recomp_fast*/`), made with `tools/regen_tables.sh --untimed --slices --links --tskip --nolink
build/nolink_fast.txt --install .` (`--trace <folder>` if your traces are not in `build/trace`). It has the same kinds
of files, but the blocks do not leave after a store (time passes only while the CPU waits, so the interrupt check
happens only at the unmask points), no block runs through a wait loop listed in `source/core/fast/fast_sync.def` (the
runtime owns those ranges), `--slices` keeps the slice accounting for the runtime's budget yields, and the v2 blocks
jump to each other directly (`SH4GEN_LINKS`, `g_recomp_links`). Its stamp is `SH4GEN_ABI 515`. `arm7_static.inc` stays
in this folder: `arm7.c` includes it by path. `./build.sh` (and `--hwtest`) links the fast set when it exists
(`-DSA_FAST_UNTIMED`, and `-DSA_FAST_SLICES`, `-DSA_FAST_LINKS` from the table's stamps) and the exact set otherwise.
docs/design/fast-generated-set.md and docs/design/fast-apps.md describe it.
