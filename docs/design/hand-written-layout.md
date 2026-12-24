# Hand-written code: flags and layout

The hand-written code is a large share of the console's instruction-fetch misses in gameplay. Three build-only levers
exist; only the first is on. `HANDOPT=0` turns them all off. The Makefile tracks neither `HANDOPT`, `HAND_O2` nor
`HAND_SPLIT`: delete the hand-written objects when you switch.

## Hot functions first (on)

`source/platform/3ds/textorder.ld` holds a block between `HANDHOT-BEGIN` and `HANDHOT-END`: the `.text.F` sections of the
hand-written functions the emulation thread runs most, placed right after crt0, `.init` and `*(.text)`. With
`build/linkorder_fast.ld` the Makefile inserts the same block (`textorder_eff.ld` in the build directory).

`tools/layout/handorder_regen.sh` remakes it from a clang coverage profile of fast-mode replays; `handorder.py` keeps the
functions carrying 99% of the weight, leaves out code that runs on other cores (sound, movie decoder) and appends the
libc and libm functions the hot code calls. Every file pattern starts with `*`, since ld treats a bare name as a file it
must find. The block names only the project's own functions, so it is committed. Remake it after large source changes.

## `-O2` per file (off)

`HAND_O2=ta.o,hle.o` compiles those objects at `-O2`: smaller, but more instructions on hot paths. Only a console can
say which pays, so the list is empty.

## Hot/cold split of hand-written files (off)

`HAND_SPLIT=ta.o,hle.o` applies [hot-cold-split.md](hot-cold-split.md) to the named objects. GCC's static block counts say
almost nothing about what these files run (`tools/layout/blockprof.py` shows most moved code is hot), so it is off:
counts from the game do it instead ([code-order.md](code-order.md)).

## Checks

These change only placement or optimisation level: run `tools/layout/coldsplit_check.py` against a `COLDSPLIT=0` build
and `tools/recomp/fpfold_check.py`. The host runner does not use the Makefile.
