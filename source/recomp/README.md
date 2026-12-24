# Generated recompiler blocks

This folder holds the exact set: the game's SH-4 code turned into C ahead of time, for the PC runner and the checks.
Only this README is in git. Everything else here is made from the game and is never committed or uploaded
(`.gitignore`: `source/recomp/recomp_*.c`, `source/recomp/arm7_static.inc`, `source/recomp/hidden_table.inc`,
`source/recomp.new/`).

`tools/recomp/sh4recomp.py` writes:

- `recomp_blocks_NN.c`: v2 blocks, the hot code (`tools/recomp/sh4gen_v2.py`);
- `recomp_tblocks_NN.c` and `recomp_klib.c`: threaded blocks for cold and static code, and their opcode library
  (`tools/recomp/sh4gen_thr.py`);
- `recomp_fblocks_NN.c` and `recomp_funcs.c`: the optional function tier (`tools/recomp/sh4gen_func.py`); without it
  `source/core/recomp_func_none.c` stands in;
- `recomp_table.c`: every block, sorted by PC.

`tools/recomp/arm7gen.py` writes `arm7_static.inc`, the sound CPU's driver as C, and `tools/recomp/hiddentab.py`
`hidden_table.inc`, the table of the drawing work that a step which nobody sees leaves out
(`source/core/natives/hidden_table.c` takes it in). Both stay in this folder for both sets.

The 3DS apps link the fast set in the sibling folder `source/recomp_fast/` (also never committed): the same kinds of
files, generated with `--untimed --slices --links`. Without it they link this set; without either, the interpreter
only (`RECOMP_EMPTY`), which `tools/gates.sh` refuses unless `GATES_ALLOW_EMPTY=1`.

[docs/BUILDING.md](../../docs/BUILDING.md) says how to make both sets from your disc and how to check one by its hash.
Copy a set into another checkout with plain `cp`, then `touch`, and delete files the new set does not have: kept
modification times or a stale `recomp_*.o` make the link fail with duplicate `B_` symbols.
