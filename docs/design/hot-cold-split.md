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

With counts from the game ([code-order.md](code-order.md)) the same script puts every function that ran in the counted
order, the project's own ones too; the rules above then hold only for generated functions without counts.

## Invariant

Only the place of code changes. `tools/layout/coldsplit_check.py PLAIN.elf MOVED.elf` compares every function of both
programs, moved ones in lockstep over both flow graphs, with constants, switch tables, calls and the data; `--plant 50`
shows that it finds planted faults. PLAIN must be the compiler's own output, never another build that went through the
pass: `COLDSPLIT=0`, or the raw twin of an ordered build ([code-order.md](code-order.md), "The proof").
`tests/run.sh code_order` does the same on a small program. Run both after any change to `coldsplit.py`; the objects
depend on the script.

A literal pool that GCC lays where the code runs on is jumped over: `b .Lskip`, the pool, `.Lskip:`. At the end of a block
that label means the next block and goes with it.
