# Function tier

A few hot guest functions become one C function each, with the guest registers in C locals across the function and the
branches between its blocks as `goto`s. A small v2 block spends most of its instructions on the block boundary; a goto
costs a few.

Config `functier=1` is the 3DS default; `functier=0`, or `SA_NO_FUNCS=1` on the host, turns it off. It is generated only
with a list (`tools/regen_tables.sh --funcs LIST`) into `recomp_fblocks_NN.c` and `recomp_funcs.c`, leaving every other
file byte-identical. Without them the empty tables of `source/core/recomp_func_none.c` stand in.

## How it works

- `tools/recomp/sh4func_prof.py` joins the blocks a `SA_BLKPROF` profile saw run by static branches and falls (never
  calls, returns or natives) and ranks regions by internal branches per byte up to `--budget-kb`.
- Members are the table's v2 blocks emitted on the function's locals (`Gen.member`), keyed by (pc, hash, bytes), so a
  list survives regeneration where the code did not change.
- Every member is entered through a switch on `c->pc`; `--lean` keeps only the PR = SZ = 0 copy of FPU code.
- Hot registers are C locals, cold ones used in place; an exit writes back what a path may have changed.
- A goto tests only what the dispatcher would: the slice, a pending interrupt where one could arise, and `code_gen`
  after a store. Backward branches run the idle check (`idle_back_fast`, `idle_back_slow`).
- `func_pick` (`recomp.c`) puts a function in the front cache when its entry is looked up and every member matches.
  Calls, returns, computed jumps and idle-skip heads leave the function.

GCC sees constants across members and could fold FPU maths in round-to-nearest, so the function files are compiled
with `-frounding-math`, the generator places barriers at member boundaries, and `regen_tables.sh` stops on a fold that
`fpfold_check.py` finds ([sh4-fpu.md](sh4-fpu.md)).

## Making the list

`tools/recomp/funcprof.sh --fast [--session DIR]` profiles fast-mode replays on the fast set with the tier off and runs
`sh4func_prof.py --budget-kb 900 --entries 0 --switch --lean --norm`, writing `funcs_fast.txt` in its work folder.
`regen_tables.sh` takes `build/trace/funcs.txt` by default, or `--funcs FILE`; one list serves both sets. The list is
game-derived. The budget is 900 KB because code costs linear memory and only a console can show whether more pays.


## Which functions pay

The density rule weighs an entry like a goto, but an entry loads every local and an exit writes them back, so a function
entered on every call that runs two or three blocks can cost more than plain v2 blocks with links. `--keep-model` drops
regions where a cost model (`KEEP_PARAMS`, `--keep-param`) says the tier loses, per gameplay frame of each profile;
`--keep-report FILE` lists every candidate. `funcprof.sh` does not use it today.
