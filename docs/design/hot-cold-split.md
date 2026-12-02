# Hot/cold split

Most of each generated function is code that almost never runs (interrupt exits, memory slow paths, chain failures),
and GCC places it between the main path and the literal pool, so cold code sits among all the hot code. On a console
that is instruction-cache bound, moving it out matters; Azahar has no caches and cannot show it.

## Hot/cold split

GCC refuses `-freorder-blocks-and-partition` on ARM because of literal pools, so `tools/layout/coldsplit.py` splits the
assembly. The Makefile compiles `recomp_blocks_*`, `recomp_tblocks_*` and `recomp_fblocks_*` with `-g0 -dA -S`, runs the
pass, and assembles with `--fatal-warnings`. `COLDSPLIT=0` turns it off.

- A block is cold when every way in is an unlikely edge or comes from a cold block, or, in v2 and threaded code, when
  GCC estimates it below `COLDSPLIT_FREQ` (0.005) of the entry. The function tier sets that to 0: its entry switch
  spreads the count over every member. Entry blocks and switch dispatches and targets never move.
- Cold blocks go to `.coldtext.F`. `3dsx.ld` names no such section, so every link uses an ordering file that places them
  after the hot code: `source/platform/3ds/textorder.ld`, or `build/linkorder_fast.ld` ([link-order.md](link-order.md)).
- A block whose fall-through moved gets an explicit `b`; moved literal loads use pool copies placed after the block.
  Anything not understood leaves the function as GCC wrote it.

## Invariant

Only the place of code changes. `tools/layout/coldsplit_check.py PLAIN.elf SPLIT.elf` walks every generated function of
both ELFs in lockstep and requires the same instructions apart from branch and literal offsets, the same call targets
and literal values. Run it after any change to `coldsplit.py`; the objects depend on the script.
