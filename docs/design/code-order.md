# The order of the code, by counts from the game

The console's main core waits for code: its instruction cache holds 16 KB, one picture runs through hundreds of KB, and
two thirds of the code in the functions that run never runs. It lies between the code that does, fills cache lines with it
and is fetched along behind branches. GCC cannot move it on ARM ([hot-cold-split.md](hot-cold-split.md)), and its guess
of what is rare is wrong for much of the project's own code. So the order comes from counts: a build step, made again for
every release, that changes the place of code and nothing else.

## What it does

- In every function that ran, the blocks that ran stay in `.text.F`; all others go to `.coldtext.F`, behind all busy code. A
  block stays when it runs in more than one of twenty calls of its function (`--rare .05`).
- The busy blocks lie so that the way the game takes most from a block goes straight on: the heaviest ways first, the entry
  in front, then the busiest pieces first. Branches are turned round where that needs it.
- The functions that ran lie first, each right behind the one that calls it most (`functions.ld`).
- A function without counts stays as it would be without this step: the project's own as GCC wrote them, generated ones
  with the cold split by GCC's guess. So does a function whose code changed since the counts: the order file names it by a
  hash of its code. **An old order costs speed, never behaviour.**
- By the simulator's counts the step saves less in a program that runs whole functions ([whole-functions.md](whole-functions.md))
  than in one without them. So what each of the two saves alone must not be added.

## Making it

`tools/layout/order_regen.sh -- --release -j2` runs all steps for both apps; it needs the disc, the snapshot, the fast set and
`build/linkorder_fast.ld` ([link-order.md](link-order.md)). It leaves the folder `build/blockorder`, which `./build.sh` and
`./build.sh --hwtest` use from then on (`BLOCKORDER=1`, set by `build.sh`). `SA_BLOCKORDER=0`, or no such folder, builds as
without the step; switching remakes the objects. The hardware test is counted too: its own functions take the time
and are other code, so without counts of their own they would stay in the compiler's order, and it would measure too little.

| Step | Tool | |
|---|---|---|
| captures | `captures.py`, `SA_CAPTURE` of the PC runner (`source/platform/host/capture.c`) | the machine's state where the game begins to compute a picture: the warp bot's tour of every stage, fight, town and sub-game of all six characters, and recordings if you name some |
| counts | `blockorder.py count`, `armsim/` | the finished 3DS program computes each picture in a simulator, five times, and the last one counts (a native that learns the game's pieces, such as the water's, has learned them by then): how often every block ran, which way its branches went, who calls whom, what the caches would do |
| order | `blockorder.py order` | counts to `build/blockorder/X.txt` for each object X, `functions.ld` and `functions-hwtest.ld` |
| build | `coldsplit.py --order --marks` | C to assembly (`X.cs1.s`, kept: a new order needs only the steps behind it), the blocks moved, the assembler |
| proof | `coldsplit_check.py`, `blockorder.py compare` | below |

Every object of such a build says in `.debug_sablk` (not loaded, not in the 3dsx or the CIA) where each block lies: the next
counts are read with it, whatever order the program has. Captures, counts and orders are made from the game and are never
committed. The captures serve every version of the app.

`--places 1` counts one picture of every place, for a quick run; functions that did not run in it keep the lines of the
order before. Code that runs only with a switch on (a row of the hardware test's mixed run) gets its counts with
`--also NAME=1`, a variable of the program. The simulator runs with the switches as the app sets them for a player without a
`config.txt` (`armsim.c`, the list `on[]`; `tests/run.sh order_tools` compares the two), and `--set NAME=VALUE` changes one:
code behind a switch that is off looks as if it never ran and lies cold. `--no-plain` leaves out
the builds without the order, a third of the time: the pictures are then compared with the compiler's own program.

What runs beside the picture function is counted too: the interrupts with their handlers (the pads, the vertical blank, the
clock) and what the main loop calls (the music server, the start of the chip). `captures.py` records one more run, "outside":
six places, by the interpreter, a capture at each of these entries until the next picture begins (`SA_CAPTURE_OUTSIDE`). Such a
capture brings the interrupt controller's and the timers' state with it; the simulator starts it with empty caches, because
that is how the picture leaves them, and a routine that waits is counted up to its wait. In the order it weighs as if it came
once with a picture of every place, and the functions that run only there lie behind the picture's: mixed with them, the
pictures miss up to 5% more.

Every place (level, act, character) weighs the same in the counts, so that the order does not fit one route: with every
picture of five slow acts left out of the counts, those acts gain nearly as much in the simulator as with them.
`blockorder.py order --test`, `--without` and `--map`, then `count --map`, repeat such a trial without a build.

The simulator covers the game's picture function with its drawing commands and the game's code beside it. The sound chip, the
second half of the drawing, the bottom screen and loads have no counts and stay as they are.

## The proof

No gate of the PC runner sees this step: it changes only what the 3DS toolchain makes. So each order is proven:

- `tools/layout/coldsplit_check.py PLAIN.elf MOVED.elf` compares every function of both programs, word for word or by a
  walk in lockstep over both flow graphs, with all constants, switch tables, calls and the data (its header says what must
  hold). `--plant 50` puts about 600 faults of 13 kinds into the moved code and requires that it finds each. PLAIN is what
  the compiler wrote: the same `X.cs1.s` with no tool of ours before the assembler, linked like the app (`RAWTWIN=1`
  makes it beside an ordered build: `sarecomp3ds-raw.elf`). A build with `SA_BLOCKORDER=0` does not do for that: it has
  gone through the split by GCC's guess, and two programs that both went through `coldsplit.py` can have the same fault
  and agree, as one jump of a hardware test once did. `order_regen.sh` holds that build against the compiler's too.
  `order_regen.sh --prove -- --release -j2` builds both apps of a later commit without and with the order that is there,
  and proves them.
- A proof with nothing wrong and every planted fault found notes the SHA-256 of MOVED in `build/proven.txt`, and
  `build_cia.sh --release` packs only a program that is noted there. Every build makes another file, also one of the same
  commit: build nothing between the proof and the packing. An app without an order is proven in the same way, with an empty
  folder `build/blockorder`.
- `blockorder.py compare`: a captured picture of every place ends in the same main RAM, registers and floats in both.
- `tests/run.sh code_order`: the same on a small program without game data, 13 orders, run in the simulator.

A crash dump's addresses belong to the moved program: `coldsplit_check.py PLAIN.elf MOVED.elf --where ADDRESS...` gives the
place in the plain one. Objects of an ordered build carry no line numbers.

## What it brings

Only a console can say: Azahar has no caches. On a New 3DS XL the order of 0.5.0's first test version saved about 2.4 ms
a picture, in the mean of five slow acts (2026-12-24; [PERFORMANCE.md](../PERFORMANCE.md) has the table). The hardware
test prints one line at its start, `probe: code`: what a line of code costs that comes from memory, and what a line that
never runs costs behind a branch. To measure the whole, compare two hardware tests of one commit, with and without the
folder, on the same recording (their logs differ in `image_end`, line `sys: memtype`); the difference between two builds
that only move code is about .3 ms by itself, so judge the whole and not single functions.
