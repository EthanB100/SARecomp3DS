# Testing

Emulation here is deterministic: the same inputs, clock start and memory card give the same state on every field,
whatever the engine and whatever the host. The interpreter is the reference. Every speed-up (generated code, natives,
the idle skip, the sound thread) is checked by comparing its state with the interpreter's, field by field. The same
property makes every recording both a test case and a benchmark.

The one known difference between hosts: the 3DS flushes a tiny negative float result to +0 where the SH-4 and the PC
keep -0 ([design/sh4-fpu.md](design/sh4-fpu.md)). The game can't see it.

Comparing engines can't find a bug in code they share, such as the instruction handlers or the hardware models. For
those you need outside ground truth: the attract demos SEGA recorded on a real Dreamcast, documented hardware behaviour,
other emulators.

## State lines and checkpoints

With `SA_STATELOG=1` the PC runner prints one line per field:

```
state N CPU RAM ARAM pc PC ta TA ex EX
```

These are hashes of the CPU, main RAM (with the memory card folded in), sound RAM, the PC, everything sent to the Tile
Accelerator, and the rest of the hardware state including the mixed audio. The runner first prints `statelog: hash 3`:
the state lines have a hash of their own (`source/core/hw/statehash.h`), several times faster over the 18 MB than the one of the
checkpoints below and, unlike it, not blind to words of which only the top bits change (the signs of two floats).
`SA_STATELOG=old` prints the lines as they were before it, `both` prints both (`oldstate N ...`).

A recording carries `hash: frame N CPU RAM ARAM` checkpoints every 3,000 fields. A replay prints `replay: OK, X of Y
checkpoints match` (or `FAILED`) and exits with 3 on a mismatch. Replays with warps add `P pokes (0 bad), W arrivals
(0 bad)`.

## Running the gates

`tools/gates.sh` builds the PC runner from this tree (or takes one with `--exe`), runs each gate in its own folder
under `build/gates`, and prints one line per gate: `OK`, `FAIL` or `SKIP`.

```bash
tools/gates.sh                              # the default list
tools/gates.sh g5600                        # one gate
tools/gates.sh --exe build/host/x.exe g5600 replay native-exits
EXTRA_CFLAGS=-frounding-math tools/gates.sh # the rounding check: same results expected
EXTRA_CFLAGS=-DSA_GUEST_RAM tools/gates.sh  # main RAM at 0x0C000000, reached as on the 3DS (design/fixed-tables.md): same results, but not for whole-shadow
tools/gates.sh --help
```

| Option | |
|---|---|
| `--exe EXE` | the runner to test |
| `--out DIR` | the work folder (default `build/gates`) |
| `--ref DIR` | another run's `--out`: `bot` and `warp-script` must also equal it |
| `--jobs N` | N runs at once (default 1): runs of one gate that need nothing of each other go side by side, with the same verdicts |
| `--trace DIR` | the recordings (default `build/trace`) |
| `--si FILE`, `--si-fast FILE` | the reference state lines (default `build/host/si.txt`, `si_fast.txt`), by either hash |
| `--both` | every state line and expected last line by both hashes |

Environment: `CLANG`, `EXTRA_CFLAGS`, `CONTENT`, `GDI`; `FAST_REF_EXE`, an exact runner for the fast gates' reference
runs (a runner linked with the fast set runs only in fast mode); `GATE_LOCKS`, mkdir locks to limit parallel runs;
`GATES_ALLOW_EMPTY=1` to accept a runner without generated code; `G5600_LAST` and the other `*_LAST` variables to
override an expected line.

The gates also judge a runner of an older branch, whose state lines have the older hash: they see it in the runner and
expect the older lines (`*_LAST_OLD`). Reference lines made before the hash changed still serve: a new runner then
prints both, and so it does for a gate whose last line is not written down by the new hash yet. Two signs that change in
all engines alike pass such lines, so put new ones in their place (below).

The exit code is the number of failed gates, or 2 when none failed but one was skipped. A skip is never a pass.

Every gate also fails a run whose sound driver hangs: two 60-field reports in a row of 4 million or more ARM7
instructions after field 1,500.

### What runs on your machine

Some gates replay recordings of play that aren't published (they're derived from the game). Without them `replay`,
`replay-pf`, `fast-replay`, `movie-pace`, `native-exits` and `native-selftest` print `SKIP <gate>: needs the
maintainer's recording <file>`. Everything else runs anywhere, including the most important check: interpreter equals
generated code on every field.

### Reference lines on your machine

The expected lines below hold for the reference RAM snapshot, the one the PC installer wrote, on which the
maintainer's references and recordings were made. The snapshot made from your disc (`tools/setup.sh`, or the app's
first start) gives the same lines in every column but RAM: the image differs in 138 bytes the game never reads
(scratch, timer and stack values of the installer's run); four of them last into play and change the RAM column. `gates.sh` knows which of the two is in the content folder (by its hash) and
then expects that one's last lines in the gates that need no recording (`g5600`, `g5600-fps60`, `g5600-50`,
`g5600-fast`, `g5600-fast-50`, `warp-script-50`, `lag-replay`, `scene-skip`), so an unchanged tree prints OK with either
image and a FAIL still means a moved line. The replays of the maintainer's recordings need the installer's snapshot.
With any other snapshot set the `*_LAST` lines yourself. In every case the interpreter is the reference:

1. Before your change, run `tools/gates.sh g5600`. Without `si.txt` it compares the engines and the last line only, and
   counts as skipped.
2. If the interpreter's last line is the expected one, or you accept your snapshot's, copy
   `build/gates/g5600/interp/out.txt` to `build/host/si.txt`.
3. `g5600-fast` writes `build/host/si_fast.txt` itself the first time.

A reference line changes only with an intended emulation change, and that change says which hash moved and why.

## The gates

Default list: `g5600 replay replay-pf bot warp-script g5600-fps60 fps60-replay`. The rest are run by name.

| Gate | Runs | Pass |
|---|---|---|
| `g5600` | 5,600 fields from boot (`SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1`): interpreter, generated code, generated code with the sound thread | all lines equal to each other and to `si.txt`; last `state 5599 27B7891B D111013B 478134D9 pc 8C65510C ta 614D5E70 ex AB4DFBEC` |
| `replay` | replays of `movie1_log.txt`, `play3b_log.txt`, `attract1_log.txt` | 5/5, 10/10 (card end hash `EFF7BCEE`), 26/26 |
| `replay-pf` | attract1 with state lines, both engines | all 78,000 lines equal; last `state 77999 684D9230 80C8FE3A 3E006323 pc 8C641F98 ta C46DD867 ex F7E3254C` |
| `bot` | the warp bot to Red Mountain act 2 as Knuckles, Ice Cap act 3 as Big, and a chain, both engines | state and bot lines equal every field |
| `warp-script` | a scripted session of 28,000 fields with five warps, and its replay with the shadow check on both engines | replay OK (21 checkpoints, 18 pokes, 4 arrivals, 0 bad), shadow OK, state lines equal |
| `g5600-fps60` | `g5600` with the 60 fps mode (`SA_FPS60=1`) | lines equal, the same 10 cadence switches; last `state 5599 F3DCB29D 47341B31 E3E5ED03 pc 8C654FE0 ta 7B2C38FA ex 24DAB09D` |
| `fps60-replay` | the adaptive 60 fps mode with scripted switches, recorded and replayed on both engines | replay OK, every switch where it was |
| `native-exits` | a `-DNATIVE_TEST_EXITS` runner, whose natives leave at pseudo-random points, on movie1 | 5/5, engines equal on all lines |
| `native-selftest` | a `-DNATIVE_SELFTEST` runner on movie1: sampled native calls re-run in the interpreter | 5/5, no `selftest MISMATCH`, the `shc_*`, `g2_*` and `nj_*` report lines |
| `g5600-fast` | `g5600` in fast mode (`SA_FAST=1`) | lines equal, no watchdog line, equal to `si_fast.txt`; last `state 5599 C1817B29 60EB3066 21AE7A81 pc 8C051794 ta FEFB9E15 ex 8FC5331F` |
| `first-start` | the app's first start: no start-up image in the content folder (`SA_PREPARE`, [design/boot-and-hle.md](design/boot-and-hle.md)), as with every new player; the image made from the disc by the app and by the PC tool (`SA_COLDBOOT`), written, 5,600 fields played in fast mode; then a second start from that folder | both images are the expected one (`A4D70978`), the second start does not make it again, lines equal; last `state 5599 C1817B29 7DB7330A 21AE7A81 pc 8C051794 ta FEFB9E15 ex 8FC5331F` |
| `fast-replay` | play3b in fast mode with input locked per logic step to an exact run (`SA_STEPLOCK`), recorded, replayed on both engines | 10/10 on both, card end hash `D5C27203` |
| `fast-probe` | `g5600-fast` with unrequested lookups (`SA_LOOKUP_PROBE`) | all lines equal to `si_fast.txt`. Needs the fast set's runner (`--exe build/host-fast/sarecomp-host.exe`) and `FAST_REF_EXE`; the default runner fails it |
| `lag-replay` | Keep game speed ([design/lag-step.md](design/lag-step.md)): 9,400 fields with the lag step armed and scripted switches, recorded and replayed | replay OK, 3 of 3 checkpoints, 4 switches (0 bad), 358 lag pictures, last line `LAG_REPLAY_LAST` in `tools/gates.sh` |
| `g5600-50` | `g5600` in the 50 Hz mode (`SA_VIDEO=50`, exact mode) | lines equal, `video: mode 50`; last `state 5599 EE19DFC8 5A7E3AA6 6081B548 pc 8C051794 ta F1E35006 ex 0F7467C5` |
| `g5600-fast-50` | the same in fast mode; run it with the fast runner | lines equal, no watchdog line; last `state 5599 CC7A5BD3 60A48DBF 00172751 pc 8C051794 ta 2FD6F06B ex 9865BA3D` |
| `warp-script-50` | `warp-script` in fast mode at 50 Hz, recorded and replayed | replay OK, 21 of 21 checkpoints, 18 pokes, 4 arrivals; last `state 27999 9411C323 B9624DE4 71587CDB pc 8C051794 ta 667BD87A ex A8126C49` |
| `warp-as` | warps as Big, back as Sonic and as Knuckles from a blank card in fast mode, recorded and replayed with the shadow check on both engines; then no card on the exact engine; then a death in the game frame after a request (Chaos 0, fast mode: the death at field 8440 takes the request of 8438), recorded and replayed on both engines; then a warp as Knuckles with the scene skip live (`SA_SKIP=1`), whose opening movie the drive ends, against the same warp with the rule off | 3 arrivals, 3 `story_index` pokes, no failure; replays OK, shadow OK, state lines equal; no card: `waiting (the title loads: the game is inside a frame)`, `at the title`, no `story_start` poke; the death: `frame 8440 req 2 the game took another exit first (the level state left free play: level state 6`, then `req 2 arrived level 1 act 0`, no failure or cancel, its replays OK and equal; the movie case: `movie end on`, the drive's `press START (the story's movie)`, the skip's `skip: frame N movie`, Knuckles arrived at least 600 fields before the same warp with `SA_WARP_MOVIE_END=0` (where none of these lines appear), its replays OK and equal |
| `proven-waits` | the fast runtime's proven waits ([design/fast-runtime.md](design/fast-runtime.md), "Waits the table does not list"): the second Chao garden entry of a session (blank card, Sonic's story, a warp as Tails through the Station Square garden and back as Sonic), 6,500 fields in fast mode with the rule off (`SA_FAST_PROVEN=0`) and on, and the negative control `SA_FAST_PROVEN=unsafe` (1,200 fields); compared by `tools/reports/proven_ab.py` with `SA_STATELOG_REGS` | `OK   proven-waits: 50 parks from field 3651; ram differs on 50 fields (3652-3701), regs on 51 (3651-3701), cpu on 2849 (the instruction count), all inside the wait; sound RAM, ta, warp and poke lines equal on 6500 fields; unsafe differs from field 446`. Sound RAM, the TA stream and the warp and poke lines must be equal on every field; main RAM, the registers without the instruction count, pc and ex outside the parked wait; the control must differ |
| `scene-skip` | the START skip ([design/scene-skip.md](design/scene-skip.md)): skipped scenes recorded and replayed; a skip moved off its scene must fail; skips on a card counted as the player's: the proven scenes and the open movies taken, a press in a scene's start-up kept until its level runs, movie 7 not | the recording `skip: N presses, 2 scenes, 1 movies skipped, 0 refused`; replays OK; the moved one `replay: FAILED`; Amy on the player's card `skip: 2 presses, 1 scenes, 1 movies skipped, 0 refused` (EV0061 has no row) and her card equal to the watched session's but play time, checksums and time stamp; Knuckles with a press in the first field of each scene and movie `3 presses, 1 scenes, 2 movies` (EV0080 cut at least 60 fields after its press, once its level runs) and its replay OK with `1 scene records (1 written, 0 refused), 2 movie stops`; movie 7 `0 presses` on the player's card, its state lines equal to the same session's without the press, `1 movies` on a closed one |
| `stripjob` | the model draw's strips left to the render job ([design/fast-apps.md](design/fast-apps.md)): the warp bot through three busy acts in fast mode with `SA_STRIPJOB` 0, 1 and 2, and with the render job alone making every picture (`SA_RJ_ALONE`), at once the old way, late the new way, and late with every speed switch turned on or off from picture to picture (`SA_KEYMIX=1`) | state lines of the first five runs equal, the mixed run's but for the CPU's column; the pictures (`SA_PVRHASH`, `SA_RJ_ALONE`) equal; `keymix: OK`; `stripjob check: ... differences: vertices 0, polygon index 0, z range 0` over at least 10,000 records, and as many in each run with strips; `rjcheck: ... 0 differ`; `rjcheck: late: N of N jobs had not begun when the next render came`; `rjcheck: cleaning: ... 0 made outside` |
| `stripidx` | the opaque triangles drawn by index numbers from where the strips were written ([design/fast-apps.md](design/fast-apps.md)), in `stripjob`'s three acts: `SA_STRIPIDX` 0, 1 and 2 with nobody asking for a picture by index, then the render job alone and late: off, on, and on with every speed switch mixed; then a short act with each of the planted faults `SA_RJ_PLANT=index`, `busy`, `clean` and `plain` | state lines and pictures as for `stripjob`, a picture being what the graphics chip draws, triangle by triangle; `stripidx check: ... differences: vertices 0, polygon index 0, z range 0`; `rjcheck: by index: ... 0 differ; ... 0 corners drawn that nobody cleaned` over at least 3,000 pictures (1,000 in the mixed run); `rjcheck: gpu: ... 0 changed meanwhile`; the four faults found |
| `offscreen` | what lies outside the picture not sent to the chip ([design/natives.md](design/natives.md)), in `stripjob`'s three acts: `SA_OFFSCREEN` 0 and 7, hashed at the STARTRENDER; then the render job alone and late: off, on, on by index, and on with every speed switch mixed. The hashes leave out every triangle that lies whole more than 31.9 dots beyond one edge (`SA_PVRHASH_IN=31.9`). The control: a short act with 200 dots instead | the state lines but for the TA's column, and the registers, equal (the mixed run's but for the CPU's column too); what lies inside the pictures equal, with the range of depths and the drawing order; at least 1,000 models and 1,000 cut triangles left out, no picture of another size; the control's pictures differ |
| `sound-driver` | the warp bot through Sand Hill in eight histories, fast mode, real-time sound clock ([design/sound.md](design/sound.md)); run it on the fast runner | `OK   sound-driver: Sand Hill on the real-time clock, 8 histories: no hung driver, key-ons to the end, 0 muted ...` |
| `walk-fuzz` | forged data through the natives of the game's searches against the interpreter (`SA_WALK_FUZZ=200000`); with any one instruction of a search's code changed its native must be refused | exit 0; `walk fuzz: 0 mismatches (0 needless declines, 0 RAM changes), 0 cells under 1000 in a mode` |
| `called-forms` | the natives' called forms, by which the routines translated in one piece call them (`whole.h` WholeCalled, `calledcheck.c`), on a runner of the fast set: Sky Deck act 3 with samples of every form's calls beside the interpreter (the CPU, RAM and the store queues), two more of each from a changed state; three acts with every call through the forms; five planted faults | at least 30 forms, `0 differ`, the state lines of the plain runs, each planted fault found. `SKIP` when the set has no such routines |
| `trifar` | the sphere query's far triangles ([design/natives.md](design/natives.md)): 400,000 forged triangles and 50,000 forged lists through the game's own code (`SA_TRIFAR_FUZZ=400000`), the nine planted faults (`SA_TRIFAR_PLANT=1` to `9`), then two warp bot sessions in fast mode with the rule off and on (`SA_TRIFAR=1`) | `tri fuzz: 0 mismatches`; every planted fault found; off and on equal on every field in main RAM, sound RAM, the PC, the TA stream, `ex` and the registers without the instruction count; candidates stepped over |
| `hidden` | the drawing work of a step that is not drawn ([design/natives.md](design/natives.md)): every row of its table with its stage's program loaded, on forged registers, stacks and object trees, and vertex welds on forged matrices, against the game's own code (`SA_HIDDEN_FORGE`); ten planted faults there (`SA_HIDDEN_PLANT` 1 to 4 and 6 to 11); then two warp bot sessions: shadowed on the interpreter (`SA_HIDDEN_SHADOW=1`), and in fast mode with the rule off, on, and turned on or off with every other speed switch from picture to picture (`SA_HIDDEN=1`, `SA_HIDDEN_MASK=1`, `SA_KEYMIX=1`). Needs the disc, Python with NumPy and the table (`source/recomp/hidden_table.inc`; without it `SKIP`) | `hidden forge: 0 mismatches`, every row of the table came up and accepted cases; every planted fault found; `hidden shadow: 0 mismatches`; off, on and mixed equal on every field in main RAM without the named words, the registers without those that a row does not set, sound RAM, the PC, the TA stream and `ex`; as many pieces and inverses left out as the shadow counted; the drawn step's pieces left out too (fault 5) differs |
| `whole-shadow` | the routines translated in one piece (below, "Whole functions"), on the fast runner: five acts with the functions off, on and leaving at random, then samples of their calls beside the interpreter with every way out, changed data, changed code and forged callees | state lines, registers and pictures equal; at least 70 functions compared, `functions with a fault: 0`. `SKIP` when the set has no whole functions. **In 0.5.0 it ends with `FAIL` for the routine `8C073018`, a false alarm of the check** (below, "Whole functions") |
| `pairs-forge` | the pass over all pairs of objects ([design/natives.md](design/natives.md), `rt_pairs`) as a whole, with the game's own code for the pairs that touch: in a warp bot session in fast mode 150 passes at every 100th one of the game, with rows, places and sizes forged out of its objects (`SA_PAIRS_FORGE=150:100`), native against interpreter; then six planted faults | `pairs forge: ... places of the game, 0 wrong`; every kind of pair met; every planted fault found; `pairs forge: OK` |
| `movie-pace` | the boot movies, exact and fast, through `tools/reports/movie_pace.py` | its lines fail on every tree (the targets predate the movie decoder); a change must leave its output identical to the tree before |

None of the gates outside the default list needs an unpublished recording except `fast-replay` and `movie-pace`.

### The yardstick

`tools/yardstick.sh --exe build/host-fast/sarecomp-host.exe` makes the benchmark recording: the warp bot plays Sonic
through six of the slowest acts in fast mode (24,431 fields), then the recording is replayed on both engines. Since the
bot makes it, anyone can record it. Pass: `yardstick: OK` with 31/31 checkpoints, 28 pokes, 6 arrivals, card
`23E53B21`. `--skip-record` re-checks an existing recording.

- `SA_WARP_FOLLOWER=1` with another `--out`: the same route with Tails following. 33/33, 30 pokes, card `23E53B21`.
- `SA_VIDEO=50` with another `--out`: the route at 50 Hz. 34/34, 32 pokes, card `55347CC0`.
- `SA_TRIFAR=1` with another `--out`: the route as the apps run it, with the sphere query's far triangles stepped over
  ("Recordings"). 31/31, 28 pokes, card `23E53B21`, and the same inputs as the plain one.
- `SA_HIDDEN=1`: the same for the drawing work of a step that is not drawn. To measure the apps' speed on a console take
  the recording made with both: the plain one runs there as it was made, with all that work done.
- `--keymix`: one more replay with the switch mixer and its extra work on ([CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The
  measuring key keymix"): the same checkpoints and card, and `keymix: OK`, no switch changed inside a display list and
  nothing written outside the extra work's buffers. It also records a short session with the mixer on and replays it. Run
  it when a switch joins the mixer's table, or a switched part or the extra work changes. (`hidden_draw` is not in it, as
  the checkpoints could then compare sound RAM alone: the gate `hidden` mixes it.)

On a console the yardstick ends 30 of 31: the checkpoint at field 7249 differs by the sign of one flushed zero.

### Whole functions

Some routines of the game run translated in one piece (`source/core/whole.h`, made by `tools/recomp/sh4gen_whole.py`). Such
a function may leave at every one of its tests, and the blocks do the rest; a recording takes few of those ways, so the
check takes them on purpose. `source/platform/host/wholecheck.c`, on a fast runner whose set has the functions, takes a
sample of all their calls out of any run and does each of them again, the interpreter's run beside it. Everything is
undone after each run, so the game goes on as without the check: its state lines stay the same. Exit code 3 with any
difference; the first ones are printed with the registers and bytes that differ.

| Setting | What it does to a sampled call | Its line |
|---|---|---|
| `SA_WHOLE_SHADOW=1` | the interpreter first, then the function: registers, instruction count, RAM, video and sound RAM, the hardware's registers | `whole-shadow: functions N, compared N ... failed 0` |
| `SA_WHOLE_LEAVES=N` (2) | N of its tests taken as failed, the least tried first: the function leaves there and the blocks go on | `whole-leaves: ways out N, taken N ... failed 0` |
| `SA_WHOLE_BEND=N` (0) | N times with words of its data and arguments changed: the ways that a recording never takes | `whole-bent: ... failed 0` |
| `SA_WHOLE_GOALS=N` (0) | N aimed changes as long as a branch on its way has a side that no compared call took: the word or argument that decides the branch is changed towards that side | with `whole-bent`; `whole-goals: ... with something new N` |
| `SA_WHOLE_STORM=N` (0) | N times as the dispatcher runs it, with leaves at random, slices that end inside, functions that are refused and stores into code | `whole-storm: ... failed 0`. A run that the blocks alone get wrong as well is counted apart |
| `SA_WHOLE_FORGE=N` (0) | N times with one of its callees replaced by a routine that does what no routine need do: comes back to another address or never, changes the FPU's mode, a word of its caller's frame or its caller's code, calls the function again, lets an interrupt in; or another whole function comes back with a register changed that it had put on the stack, or to another address | `whole-forged: ... failed 0`, and a line a kind |
| `SA_WHOLE_PATCH=N` (0) | N times with a constant or an instruction of the functions changed beforehand, or with the FPU in another mode | `whole-patched: ... failed 0` |
| `SA_WHOLE_REF=1` | the blocks and natives as they are set are the reference, not the interpreter: for the apps' own switches (`SA_TRIFAR=1` and others), with which some natives do less than the game's code does. Without forged callees and changed code | `whole-shadow: against the blocks and natives as they are set` |
| `SA_WHOLE_FIRST=N` (64), `SA_WHOLE_EVERY=N` (512) | the sample: the first N calls of each function, then one in N | |
| `SA_WHOLE_ONLY=PC,...`, `SA_WHOLE_SEED=N`, `SA_WHOLE_END=1` | these functions only; other random numbers; the end at the first fault | |
| `SA_WHOLE_COVER=FILE` | writes which instructions and branches were compared; `tools/test/whole_cover.py --image <postpal-main-ram.bin> [--missing] FILE ...` adds up the files of several runs and names what is left | |
| `SA_WHOLE_FORCE=N[:SEED]` | (alone, without the check) the whole run with a leave at one test in N: the state lines must be those of a run without it | |

- `tools/gates.sh --exe <fast runner> whole-shadow` runs the warp bot through five acts with the functions off (`SA_WHOLE=0`),
  on, on with forced leaves, and twice with the check: against the interpreter with all of the above, and against the blocks
  with the apps' switches. Pass: `OK   whole-shadow: N fields and N pictures equal ...; beside the interpreter N functions,
  N calls, 0 differ`. A longer run is any recording: `SA_REPLAY=<log>` with the settings of the table.
- **In 0.5.0 this gate ends with `FAIL`: a false alarm of the check for one routine, `8C073018`, which moves Sonic.**
  The check's changed data can hold a denormal number (closer to zero than a normal float can be). The SH-4, the 3DS and
  the PC runner take it as zero. But the PC's compiler compares the bits of such a word with zero in the blocks and the
  number in the whole function, so the two go different ways, and the function goes the interpreter's. In the run with
  the apps' switches the blocks are the reference. So that run says `whole-shadow: WRONG 8C073018 ... bent ...` and
  `functions with a fault: 1` and ends with 3. The run beside the interpreter may name the routine too, but adds
  `the blocks alone are wrong too` and does not count it. The game's own sums never leave such a number there, and on a
  console the blocks compare the number as well. It is this alarm only when the line `bent:` has a value from `1` to
  `7FFFFF`, or from `80000001` to `807FFFFF`, at `8C81EAC4` or `8C81F7C8`. Anything else is a fault, but for two slips
  of the gate itself: its first run in a new folder also says `on: the registers differ from off's`, because it compares
  with a file that it writes one step later (run it again), and on a runner built with `-DSA_GUEST_RAM` the check does
  not put main RAM back after a trial call, so use a runner without it.
- `tools/test/whole_plants.py` plants faults and asks the check to find each: 13 in the runtime (`SA_WHOLE_PLANT`), 26 kinds
  of mistakes in the generated C, each with a build of its own (`--build`), and mistakes in the lists that the generator reads
  (`--make`): a register that is said to survive a native and doesn't. `--deep` names a second run, on the
  functions that a fault changed, for what the first run didn't find. With the gate as the run:
  `python -I tools/test/whole_plants.py --exe build/whole-plants/fast.exe --run "tools/gates.sh --exe {exe} --out build/whole-plants/gate whole-shadow"`.
- A field may end inside a function. The interrupt that is taken there saves registers that the code never reads again, and
  a leave doesn't write those, so two words in the interrupt's own frame may differ for one field between the functions on
  and off. Any other difference is a fault.

## tests/run.sh

Checks that need no game data, so a fresh clone can run them. Each prints one `OK` or `FAIL` line; most also plant
faults in a copy of the code and must find them. `tests/run.sh name ...` runs some; the exit code is the number that
failed. `-j N` sets how many processes run at once (2). A run with a planted fault may stop at the first case that shows
it; the runs without one always do every case.

| Check | Covers |
|---|---|
| `audio_limit` | the output gain and limiter |
| `audio_dsp` | the sound output and libctru's sound thread: the exit closes the game also when the thread or the sound chip no longer answers, and the log's counts of the chip's frames lose none; `audio.c`'s own functions against a model of the library; a copy that does not ask for a sign first and one that sets the running count to 0 must fail |
| `audio_quiet` | the sound's way out of the game and back into it: HOME, a closed lid, the Menu (`audio.c`, "Quiet"). The real-time clock's own code and the sound worker's loop (`tests/cut_functions.py`) on a simulated DSP, console and game: 1,200 cases without a crack, without old sound and without lost music; with `audio_quiet=0` the same cases must show them; seven copies with a part taken out must fail |
| `ftrc` | float-to-integer conversion against the interpreter's |
| `ta_strips` | the fused strip submit and the deferred display-list parse against the per-vertex path |
| `ta_stripjob` | strips left to the render job (`stripjob`) against the per-vertex path on random streams: display-list chunks, single vertices, renders in the middle of a capture, a full arena, failing allocations, strips built in place, movie pictures; the same with the job on a second thread, beside the next capture and held in the middle of its work, and with frames given back before anything was made; fourteen planted faults found |
| `ta_stripidx` | the opaque triangles left in the arena for the graphics chip (`stripidx`), on the same streams: most frames put together from the index numbers and the arena, as the chip does it, the others completed after all; an arena that is full in most pictures, a spare one that is there one time in three, the job on a second thread; seven planted faults found |
| `texpg` | per-page texture signatures |
| `tex16` | 16-bit and mip-level texture decodes against a reference |
| `yuv_tex` | the movie texture path |
| `warp` | the warp machine on a fake RAM, also with the scene skip beside it in a place that begins with a scene (START from the scene's first field, another warp chosen in it, a scene that leads on); the confirmation page's remarks fit their place; the replay log's parser, and the state a replay runs the far triangles in |
| `mpeg_avg` | the movie decoder's averages |
| `mpeg_idct` | the movie decoder's IDCT against a double-precision one, IEEE 1180's ranges |
| `settings` | `settings.txt`: allowed keys, the `# end` check, round trips, damaged files, reset, keys of earlier versions dropped, Pictures' earlier values read as On; `top800` and `stereo`, which have no row in the Menu, taken from `config.txt` (`hwsys.c`'s lines) |
| `padlatch` | every button press and release delivered, nothing invented or late; the timed holds (quit, a touch, the Menu's) never end early when the console's clock steps back |
| `lagpolicy` | Keep game speed's policy on a simulated console |
| `sections` | the Menu's place names and section numbers |
| `place_names` | the bottom screen's area names: the three chosen ones, none readable as another place |
| `njdraw`, `njcw`, `njlt` | the draw natives' second pass, each part off against on |
| `texstrips` | a mesh set's strips in one piece (`texstrips.h`) with the capture itself (`ta.c`) against the submit in parts, on forged states: the CPU at every return, every byte of RAM, every captured triangle, the range of depths, the log's hash of the TA's stream, and nothing written behind the arrays; every kind of set it must leave to the parts; planted faults |
| `nearclip` | the near clip as plain code (`nearclip.h`) against the walk and the clipper on forged states: the whole CPU, the store queues, every byte of RAM and the vertices sent; all parts, each alone; aimed cases (the slice's end, odd depths, a watched word, the ends of the buffers, lists over the places stored to, any register bank); the same with what lies outside the picture not sent; planted faults |
| `offscreen` | the question whether a model lies outside the picture (`offscreen.h`), on every edge's floats and on models of points, against doubles; the strips of such a model, not sent, against the strips sent: the CPU, the store queues, every byte of RAM and the range of depths; planted faults |
| `ltclamp` | the lighting clamp over every float pattern in four FPU modes |
| `onepass` | the routines answered in one go (`onepass.h`) on forged calls and fixed sweeps (every place of the written words over and beside the words read, and every watched line) against models of the game's code: results, registers, counts, every byte, and which calls must be declined; planted faults must be reported |
| `onepass_draw` | the model draw's own steps in one go (`onepass_draw.h`): forged models and mesh sets, run with these forms and with the ones that go step by step, around stand-ins for the stages that change registers, write over the words read next, leave elsewhere or use up the slice, with watched lines and an interrupt already pending; every event on the way, the whole CPU, RAM, the store queues; every way through the code must be taken, planted faults must be reported |
| `onepass_arc` | asin and atan2 in one go (`onepass_arc.h`) beside the forms before them: every pair of edge numbers, quotients around every step of the library's split, both rounding modes, odd stacks, watched lines, slices and constants; the whole CPU and RAM; every way through the code must be taken, planted faults must be reported |
| `routines` | the small routines answered with less work (`routines.h`) on forged calls against models of the game's code: results, registers, counts, the idle detector, every byte, and which calls must be declined; planted faults must be reported. The models are written by hand: after a change also run the test built with `-DROUTINES_REAL`, against the game's own code (the test's head has the command; it needs your RAM snapshot). Which routine the look-up gives out it does not see: a comparison with a bit switched off asks for `calls 0` on that side (`SA_GAME_NATIVE_STATS=1`) |
| `native_lookup` | which routine the look-up of `game_native.c` gives out: every address of its table and no other; for every value of the `routines` switches a native exactly when its bit is on; nothing when any one byte of the code it stands for is changed (the test names that code by hand; the `routines` test built with `-DROUTINES_REAL` changes every byte that the game's own run of the answers used); in a mixed run (`keymix`) a door that follows the switch. Planted faults must be reported |
| `pieces` | the level's pieces that can move made into collision triangles in one go (`pieces.h`) on forged calls against a model of the game's code: one to five pieces with models below and beside each other, every kind of set, strips from none to 1,025 points, points and matrices that are no numbers, free lists of any length and order, watched code, pointers that are none; the CPU, the counts, the pools, the lists, both stacks, and how many of the pieces are answered; planted faults must be reported. As for `routines`, after a change also run the form with `-DPIECES_REAL`. A native for a fight or a level must also leave the words that freed memory holds as the game leaves them: Chaos 4 and Tikal's waiting look read such words |
| `longline` | the very long search along a line (`longline.c`): forged lines past, towards and through a box, from far away, with steps near the rounding and odd numbers in every part; no point passed over may lie in the box, the place must be the same bits, odd calls must be left alone; planted faults must be reported |
| `trifar` | the sphere query's far triangles (`trifar.h`) against a model of the game's test: 2 million forged triangles, needles among them, 250,000 lists, odd input, nine planted faults |
| `matrix_leaf` | the matrix library's leaves (`matrix_leaf.c`): a million forged calls of the fifteen routines, the lean form against the block of `matrix_native.c` (the whole CPU, RAM, what follows, and that it answers exactly the calls its gate should take); data named `0x0C......` for the five that take it; the lookup for every value of the key `leaves`; nineteen planted faults. The same calls through the forms that whole functions call (`matrix_called.c`, `whole.h`), those of the square root, the sine and the cosine too: the CPU and RAM of the block, no word written when one refuses, every form in its table; the same faults must be found there |
| `arm_builds` | the 3DS builds that nobody makes every day still compile: every hand-written file through the 3DS compiler (syntax only, nothing linked) with the switches of the fallback without the fixed tables, main RAM at its old place, a set without links or without slices, the exact set and no generated code; `matrix_leaf.c` and `matrix_called.c`, which have assembly, in full in each. Needs devkitPro; prints `SKIP` without it, and `tests/run.sh` counts that as passed |
| `hidden_table` | the table of the drawing work that a step which is not drawn leaves out (`source/recomp/hidden_table.inc`, a generated file: without it only the tool is checked and the rest says `SKIP`): the operations' numbers against the header's and the tool's, every row's form (nothing can refuse after the first write, nothing is loaded that the row has written, every stack word in its range), that the code described by hand is among the hashed ranges, and that the shadow watches the judged calls of `sh4live.py`; with `SA_GDI` set also made again from your disc by `tools/recomp/hiddentab.py` and compared, about a minute |
| `vsh_corner` | corners whose place is not a number, infinite or extreme, through the text of every vertex program that draws the game's corners (`pvr_*.v.pica`), in the chip's number format: what comes out is finite, and a corner without a place lands behind the far plane. A real console never finishes a picture otherwise. Every instruction of the guard taken out once must be found |
| `sceneskip` | the scene skip and its replay on a fake RAM |
| `aica_quiet` | the mixer's quiet modes against the full mix: equal output and chip state |
| `hudfit` | every moved HUD element inside the 320x240 bottom screen; a display moves whole or stays whole (a level's HUD, the fishing display, boss gauges of 1 to 7 units with every length of their fill and frame, the results screen), each piece at its place, the gauge's "Target:" on no other piece, and the gauge and its label 7 pixels or more from the time, the rings and the lives; Sky Chase's score and Tornado gauge: moved in its two levels only, on neither screen over anything else, act 2's boss gauge included; six copies of the rules with a part taken out must fail |
| `hudtop` | the larger HUD on the top screen (`pvr_hud_top.h`), by hand and on 200,000 random pictures: one scale per part, about its corner or edge, never over the wanted one, inside the picture, and no two parts meet that did not before |
| `hud_once` | the render job classifies a frame's HUD once, also at the title and in levels with the HUD on top, where the bottom screen and the larger HUD on the top screen both want it: `pvr_c3d.c`'s own functions with the real classifier on 40,000 pictures, against a model that classifies anew for each: flags, count, info, the bottom screen's darkness, every vertex; a copy that classifies twice and one that takes an answer where there is none must fail |
| `tnear` | pictures on a surface (`cmd_tnear`): every draw loop of the renderer writes the depth map's two numbers before its first translucent batch; against a model of the chip (rounding or cutting) no picture in the plane of a floor or a hair above it loses a pixel, and nothing that lies behind is shown |
| `early_pic` | a picture drawn before its turn (`present_early`, [design/rendering.md](design/rendering.md)): the renderer's own functions, cut out of `pvr_c3d.c`, `bottom_c3d.c` and `early_pic.h`, against a model of citro3d's queue, the chip and the two screens. 5,000 random scripts of renders, flips, dropped pictures, field ends and step waits, the HUD, texts, the Menu, screenshots, the 3D slider and the HOME Menu, with a slow and a quick chip, are played with the key at 0, 1 and 2: the same pictures in the same order, each with its own HUD and mode, none before the game's flip, no copy into a buffer that is being swapped in. Sixteen planted faults are found |
| `picflat` | the flat pictures' rule (`pvr_picflat.h`): one depth within float rounding, a tilt refused; a level setting a 3D model left over is set back to normal on an item box's picture and on nothing else (a model, a light in the world, another depth); the level the chip then takes that picture from, on all six targets of the top screen: the full picture at rest however it rounds, where the game's own word gives the 16x16 copy; `texsharp`'s steps on every target, on top of every level setting the game can send, and that the last one gives a floor the Dreamcast's level; its way back and forth where the chip has no room: no picture further from the last than the rule allows, at rest for every price of a level |
| `froggy` | Froggy's model decoder and loader, and by the bottom pass's source that he shows in the same places with Pictures On and Off, with Off over black, at one place and in every picture the game draws; his size, his turn, the tone behind him and the Pictures row's help as chosen; with `SA_GDI` set also against your disc, else `SKIP` for that part: the middle of his drawn pixels on his place over the turn and never more than 5 pixels from it, every pose clear of the HUD, the place name and the fps. A planted fault for each rule must be found |
| `arm7_decode` | the sound CPU's 24-bit address decode |
| `vmu_copy` | the card file's copy before the first skip on the player's own save: once a session, the file as last seen or written, two generations (not turned over when the copy already holds the file), a failed copy refuses the skip, a power cut after every file operation |
| `vmu_close` | the save file's close at the first warp: a save under way is written only if it ends with its FAT block, one already ended gets one attempt; never a mixture, nothing after; a sweep against the old freeze |
| `s3d`, `s3d_look` | the 3D flat-layer rule and shifts; the class changes, the levels never shown in 3D, the looks and the cutscene focus |
| `s3d_cut`, `s3d_cutloop` | the cut at the screen plane's limit against an independent check, and in the render job's batch build (for both picture shapes: the loop's parameters must be those of the picture's own width) |
| `s3d_src` | the 3D strength lines in the source text: `pvr_c3d.c`'s post, sample and present call the shared helpers (near limit, effective pop-out, the slider's strength, held strength), and the PC picture models take the same pop-out; the one program's wiring: libctru's display mode set only inside `pvr_c3d_top_mode` (all of `source/` but the generated code), the setter called from its four places (after the start only for a picture inside its frame, for the text console and at the exit), each input of the start's decision read once from where it must come, the guard's file read only when the decision asks and after everything arming needs was made, everything taken back on a no (the 3D program included), 3D linked only on yes, the texts' rule and the Supersampling row's 3D sentences as the decision says (each sentence pinned, the help band measured with every variant), no word of the 800 dots in the Menu or `settings.txt`, the notice page as the guard says, the post's slider-down branch whole and its look only in a pair, the 800-dot decision's inputs read from where they must come (a missing `top800` line, the emulator's own answer) and its word in the log, each picture on the target of its kind (the three targets' sizes and transfers, the build's level bias, the present's target, transfer, scissor and mode asked once, the picture taken back from 3D, the screenshots' width, the pair's left eye, the knob's target), the hold at the slider's bottom end, the defaults of `top800`, `ssaa3d` and `top_switch`, the app's one update name and title; the flat pictures' rule as one body in `pvr_c3d.c` and in its PC copy `rjcheck.c`, its word joining and drawing the batches, on for every target and off with `mipflat=0` or `mips=0` |
| `s3d_gpu` | the 3D GPU words, the copied right eye and the guard file; the notice page's promise (whether a stop lasts) against the next start |
| `s3d_plan` | the start's one decision whether 3D can be shown (`s3d_plan.h`): every input, the 2DS family, a model that cannot be read (no 3D), Supersampling and `ssaa3d`, the test keys, the guard file read last; the texts' rule (`s3d_model_3d`, `s3d_can3d`: nothing mentions 3D on a 2DS or with the model unread) and the Supersampling row's sentences (`s3d_help_ssaa`) agree with it in every state. What each picture is shown as (`s3d_show`: target, scale, the screen's mode) against the table written out in the test, and in a model of the screen's two buffers: every sequence of six steps (the slider, a render, a present, the framebuffer view, the bottom screen alone) and long random ones with a hung graphics chip at any moment, with 800 dots and Supersampling on and off and 3D armed or not: the screen never reads a buffer in another picture's mode, also with the text console at the end. The hold at the slider's bottom end. 800 dots or 400 (`s3d_top800`): every model and an unread one, a console and an emulator, the game and the hardware test, with and without a `top800` line. That the app feeds the decision, the texts and each picture from this rule is `s3d_src`'s |
| `badge_fit` | the bottom screen's status line (`badge_fit.h`): every sentence it can show, taken from where it is made (the update's notes called, the warp's, the Menu's and the scene skip's lines read from the source), fits whole in one or two lines; planted long sentences fail |
| `topcmd` | the hardware tests' hash of the top screen's command words (`topcmd_hash.h`, `frames.csv`'s `topcmd`): it leaves out exactly the registers that hold an address and the padding words, also inside a consecutive write, and every other one of the 1024 registers changes it; and every count of the `s3d: entries` line is counted and printed in `pvr_c3d.c` |
| `ta_cull` | the draw order's cull: margin 0 is the cull of a frame that is not a 3D pair, bit for bit |
| `update_check` | the update check's pure core (`update_core.c`, Monocypher's Ed25519 check): RFC 8032's vectors, signed fixtures, every refusal (a flipped byte, a CR, a BOM, a wrong channel, a lower `seq`, bad versions, truncations, junk), the version compare and a half-read version left untouched, weak (all-zero) keys refused, `update_source.h`'s two keys both set or both zero (a fork's), the page rule, the "point" lines of what is new (own game only, at most 4 of 56 bytes, a bad point ignored and never refused, hostile notices, unknown line kinds ignored), the failure notes and Check now's texts, `update.txt` for both games (damaged lines, a file too full for both games' lines), every player text and the state text fitting a heap buffer of exactly its size; Update now's pure core (`update_dl.c`): SHA-256 against FIPS 180-4's vectors, the manifest's file fields, the download address and the redirect rule, every HTTP status's meaning for the part, Content-Range, the resume rule, the match, the path rule (nothing outside `sdmc:/3ds/sarecomp/update/`, and neither game touches the other's files there, with each rule's edges), when a second try follows a failed one and with which sockets, the checks before (a battery or an SD card that cannot be read refuses nothing), every page of every state and the Menu's line word for word and at their longest; also built and run under the address and undefined-behaviour sanitisers |
| `update_verify` | `build/host/update_verify.exe`, the PC tool the release routine runs on a manifest: a signed fixture accepted, a changed one and the wrong channel refused |
| `update_keys` | `tests/update/keycheck-k1.txt` and `keycheck-k2.txt` verify with the keys in `update_source.h`; prints `SKIP` while the keys are not set (all zero), and `tests/run.sh` counts that as passed |
| `update_state` | when `update.txt` is written: `update.c`'s own functions (`tests/cut_functions.py`) on a real file: an answer that comes in play or in the Menu, Check now's too, waits for the next pause or the exit, then one write if it changed something; a copy that writes Check now's answer at once must fail |
| `update_late` | the update page that comes a moment after the start: `update.c`'s own functions (`tests/cut_functions.py`) on 40,000 starts, field by field from the logo over movies, the title and its demos to play: the page at the first field from the answer's on at which nothing is being played, one at most, never in a movie, a demo, play or the Menu; else the line on the bottom screen; a start without a page is not paused; eleven copies with a rule taken out must fail |
| `update_install` | Update now's install step and its hold of HOME and sleep: `update.c`'s seven functions cut out unchanged by `tests/update/install_extract.py` and run on two threads against models of AM, FS and APT (a finished install only from bytes whose second hash matched, B and an exit at every moment, the hold released, a wrong file deleted and cancelled, an SD card that does not say how much is free, a failure's reason in the log once, also when the game is closed before the page looks again or once the page has shown it, and no page that promises the installed game is as it was once the installer has begun); six copies with one repair taken out (the second hash, B in the hold's wait, no commit after the exit, unknown free space taken for none, the reason at the close, that reason only once) must fail. Windows hosts only (its model uses Windows' thread calls); elsewhere it prints `SKIP`, counted as passed |
| `update_download` | Update now's download, as the game ships it (the default of `update_rcvbuf` is read from `hwsys.c`: plain sockets, one try) and with a receive buffer of 32 KB as the default, which no version ships (two tries, and what `update.txt` keeps of a failed one): the whole of `update.c`'s step 2, with that file's reader and writer, cut out unchanged by `tests/update/install_extract.py --download` and run on one thread and a clock of its own against models of the network services, sockets, curl, a scripted GitHub, the SD card, AM and APT. As it ships: fifteen ways an update can fail on the network, each with its wait, its page, the part that stays, no line in `update.txt`, and the next Update now that goes on from there, in the same start and after a new one; B, and a closed game, in the first silence. With the buffer, fixed scenarios with their ends and times (a server that takes the connection and never answers the first time, then answers; a changed socket that never gets an answer; one that spoils the network for the whole start, where the next start comes through; an `update.txt` that is missing, damaged or from another version, and a card that does not take it; no name found after a changed socket; a cut, short or silent download that goes on from its last byte; both tries failing, with the longest waits; soc that opens again only after a while, or not at all; no name, no Wi-Fi, sign-in pages; a kept file that cannot be opened or read; B, the HOME Menu, sleep and the app's end; `update_rcvbuf`). Then 3,000 random sessions of both against the rules that always hold (as it ships one try and no changed socket, else at most two tries and only plain sockets after a failed buffer, at later starts too; every wait ends, all that was opened is closed, the kept part loses nothing to the network, only the signed file is installed, one log line for each request with no address in it, and an update that comes through once the network is well); 17 copies with one rule taken out must fail. No console's sockets are proven by it |
| `bottom_bg` | the player's own bottom pictures: `bottom_c3d.c`'s own functions with a counted number of free blocks. Both textures are made at the start, so a picture always has one when memory is short in play; on a tour of nine places a picture whose load ends between two presents shows without a further cause, and until it is there neither the former place's picture nor the new name shows; three copies, one without each, must fail |
| `bottom_dark` | the bottom screen goes dark with the top one (`pvr_hud_dark`, `pvr_hud.c`): the changes of place as the game draws them, picture by picture, with the HUD on the bottom screen and elsewhere: dark from the old place's fade-out to the new one's fade-in, also from one area of a field to the next, in a scene's own fades, in the empty picture between the two fades of a scene that begins in a field, and at GAME OVER; the menus as they are; 3,000,000 random pictures; what counts as black, a scene's fade at full black, an opaque polygon, too; five copies with a part of the rule taken out must fail |
| `gd` | the disc layer's ways of serving a command (`source/core/hw/hle.c`: by parts, with long requests, from the kept files, with and without the read-ahead worker) on a made-up disc, whole and cut short: every byte and the bytes round it, what the memory layer is told, the counters; planted faults must be reported. On a run of the PC runner, `SA_GD_CHECK=1` reads every command again with handles of its own and compares |
| `snapcopy` | the packed copy of the start-up image (`source/core/hw/snapcopy.c`) on a card in memory: made and read back; cut at every length, changed in every byte, of another `.bin` (time, size), without a time, of an image whose hash is not a known one: refused and deleted; an image with one changed bit, writes that fail, a card that keeps other bytes, no room, no memory: no copy made; planted faults must be reported |
| `code_order` | the order of the code inside the functions (`tools/layout/coldsplit.py`; [design/code-order.md](design/code-order.md)) on a small program that the 3DS compiler makes: 13 orders of its blocks, one of them by the compiler's guess, each proven the program the compiler wrote by `coldsplit_check.py` and run in the simulator with the same results; 17 planted faults must be found. Without devkitPro `SKIP` |
| `boot_refusal` | the line a refused start ends with (`gameid.c`): another release's disc is named, with where a modified European disc is explained and no key that skips the check; every line fits what the 3DS shows |
| `fbvram` | only the chip writes video memory, first of all the top screen's pictures ([design/rendering.md](design/rendering.md)): every statement in the sources that names an address in video memory is known to the check, function by function, however it is spaced or broken over lines, and the other ways to such an address in libctru and citro3d (by a pointer to the function too) are closed; the linker's four wraps are there, and video memory is still mapped read-only. A new, a changed and a missing statement fail; after a change that is meant, `python -I tests/fbvram_check.py --list` prints them as they are, to be read and taken over. 32 planted faults are found |
| `disc_wording` | no document, no string the app shows or logs and no string of a tool names the disc's version number ("the European release" instead; code comments and the header check values may), and the app messages that `README.md`'s troubleshooting table and `docs/MODS.md`'s boot checks quote are the app's own strings; the message about a cut-off `postpal-main-ram.bin` says its cure, and README's row the same one |
| `check_public_key` | the guard's key rule (`tools/check_public.py`): a private key as a PEM file, OpenSSL's text dump and the bare PKCS#8 prefix in base64 and in hex refused with LF and with CR LF line ends, a public key and ordinary text passed, the key file names refused; git ignores and the guard refuses the start-up image and its packed copy, also under a name of one's own |
| `hwlog` | `tools/reports/hwlog.py`'s comparison of two hardware-test runs whose far triangles were in different states: by main and sound RAM; runs in the same state by the CPU's hash too, as before |
| `vmu_open` | opening the card file at the start (`vmu_store_open`): every outcome by what is on the card (whole, half, wrong size, unreadable, missing, with and without a temporary file and a backup); the power cut after every step of a save, then after every step of the next start: always the whole card from before or after the save; writes that go wrong without a word, and a file another program changed: replaced only by a whole card, after a whole backup; ten copies with a rule taken out must fail |
| `state_hash` | the state lines' hash beside the checkpoints': 960,000 differences of one byte, one word, one bit and two words swapped, on short states and on 16 MB, seen by both; the top bits of two to eight words, among them every three of 64 words, by the state lines' |
| `proven_wait` | the fast runtime's proof of a wait on small loops: waits proven, other loops refused by reason (a counter, a running timer, a device store, a store into code), every probe rolled back to the byte |
| `keymix` | the switch mixer (`keymix.c`): its pattern, that only switches that are on are mixed and nothing else is touched, one change per STARTRENDER after the renderer has the picture, the log's lines, the doors for switches that the lookup reads; the extra work for the render job (`extrawork.c`): its pattern, which picture's job gets which kind, how much each kind reads and writes, nothing written outside its buffers or in the picture, too little memory |
| `objbuild` | the store of compiled objects (`tools/objbuild.py`, [BUILDING.md](BUILDING.md) "Kept objects") on a small tree of its own: a changed header builds what includes it and nothing else, file times count for nothing, a new header that would shadow another is seen, damaged or swapped objects are noticed and never used, a header changed and put back while a file compiles, two sources with one file name, two builds at once, a 3DS object with line numbers taken by a checkout at another place (that part needs devkitARM and says SKIP without it) |
| `keymix_tool` | `tools/reports/keymix.py`: savings planted in an invented run are found and the 95% ranges hold them; a large saving in few pictures, which the first figure misses, is named and right in the second, and hiccups name no switch; a saving of instructions in few pictures; `--plain`; a run folder read back picture by picture; the same pattern as the mixer's |
| `keymix_price` | the same tool's second table: what each kind of extra work costs the main core is planted in an invented run, less in the pictures that wait for the sound, and found with and without them; the 95% ranges hold; an effect in the wrong picture is named, and so is a loss that sits in few pictures, which the lines with none held down then give right; an act with most of the pictures without sound wait is named; a run on the game's own sound clock, which has no such wait, is told from a replay; a run folder read back; the same pattern as the C side's |
| `keymix_log` | the columns about the render jobs (`mix`, `extra`, `jobf`, `job_us`, `extra_us`), which only the 3DS writes: the lines of `pvr_c3d.c` and `main.c` that note a job and write a row, cut out unchanged (`tests/cut_functions.py`) and run in a model of the game's loop (jobs joined early, late or two in one field, pictures without a job), write a run folder; `keymix.py` must find every job beside its own picture and read the planted prices; six copies with a fault (a field too early, no note, the next picture's kind, the whole job as extra work, two columns the wrong way round, the switches read a picture late) must fail |

## Other checks

- 3DS builds: both apps link under `source/platform/3ds/image_limit.ld`, and every CIA passes
  `tools/packaging/ciainfo.py` and `ciacheck.py` ([BUILDING.md](BUILDING.md)).
- A 3DS build with `build/blockorder` (every release): `tools/layout/coldsplit_check.py RAW.elf APP.elf --plant 50` must end
  `0 mismatches` and `0 not found` against the compiler's own output (`RAWTWIN=1`), and `tools/layout/blockorder.py compare` must say that every picture ends in the same
  state; `tools/layout/order_regen.sh` runs both for both apps, `--prove` for an order that is there
  ([design/code-order.md](design/code-order.md)). No PC gate sees the order.
- Video memory is the chip's to write ([design/rendering.md](design/rendering.md), "The top screen's pictures"). A write
  by the processor ends the game on a console, and Azahar lets it pass, so three checks look for one. `fbvram` above reads
  the sources. `tools/packaging/vramcheck.py <program>.elf` reads the linked program with its libraries;
  `build_cia.sh` runs it and refuses a program in which a function it does not know takes such an address. Whoever adds a
  name there has read that function. Once before a release, `tools/azahar/novram.sh` packs the program as a title in which
  nothing is mapped at video memory's place. Azahar's log then names every access: play it from the start through a movie,
  the title, the Menu, Settings, a stage, the 3D slider and a stop page, and `novram.sh --count <log>` must find 0 writes.
- On a console: a hardware-test replay must end `hashes N/N bad 0` on its `end:` line; the yardstick ends `hashes 30/31
  bad 1` for the reason above ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)). Both hold only on the start-up image the
  recording was made on: the installer's snapshot for the yardstick, not the image the app prepares from the disc. `python -I tools/reports/hwlog.py <run>
  <run> ...` compares console, Azahar and PC runs field by field. Every gate runs the natives in C, never their ARM
  code, so such a replay is a step of every release whose natives or generated code changed
  ([CONSOLE_TESTING.md](CONSOLE_TESTING.md), "Before a release").
- The draw order: `tools/research/ta_sort_check.c` and `tsort_acc.c` check the sort against `qsort` and each mode
  against the per-pixel reference. They need saved frames, which are game data.
- Audio output: `tools/research/audio_sim.c` replays a run's samples and timing through the output controller.
- The fast engine's gameplay check: `tools/research/fastcheck.py` replays a recording in fast mode from the exact
  engine's state and classes every difference ([FASTCHECK.md](FASTCHECK.md)).

## Which checks a change needs

| Change | Checks |
|---|---|
| Emulation: core, recompiler, natives, AICA, timing | the default gates; `native-exits` and `native-selftest` for natives or the dispatcher; `called-forms` for a native with a called form; `walk-fuzz` for the searches; `trifar` and `hidden` for the matrix push, `trifar` for the sphere query's far triangles, `hidden` for the work of a step that is not drawn; `pairs-forge` for the pass over all pairs of objects; `sound-driver` for the sound side, the ARM7 or the sound clock; both 3DS apps build |
| A new generated set | the default gates, the rounding check, the 3DS link |
| The fast runtime, the fast set, links, the render job, the draw glue | the default gates (exact mode must not move), `g5600-fast`, `fast-replay`, `fast-probe`, `lag-replay`, `sound-driver`, `proven-waits`, `trifar` and `hidden` (the only gates that run with the far triangles stepped over, and with the work of a step that is not drawn left out, as the apps do), `stripjob` and `stripidx` (the TA's strips, the capture contexts, the render job, what the graphics chip reads), the yardstick; the 50 Hz gates for the runtime, natives or video timing; both 3DS apps build |
| The start and the disc layer (`coldboot.c`, `gameid.c`, `hle.c`'s disc commands) | `tests/run.sh`; `g5600`, `g5600-fast`, `first-start`; both 3DS apps build |
| Whole functions: `whole.h`, `whole.c`, `sh4gen_whole.py` and its two lists, a native with a called form | the fast runtime's row; `whole-shadow`; all of `whole_plants.py`; the check over the yardstick; the yardstick with `--keymix`; `native-exits` and `native-selftest` for a native; both 3DS apps build |
| Display only: bottom screen, HUD, renderer output, audio output | `g5600`, a 3DS build and a screenshot. A draw-order change also runs `ta_sort_check` and `tsort_acc` |
| 3D (`s3d_*`, the 3D parts of `pvr_c3d.c`, `pvr_s3d*.h`, the 3D tests) | `tests/run.sh`; `g5600` and `g5600-fast` unchanged; both apps build; the hardware test's top-screen hash (`topcmd`) and the `s3d: entries` counts with the slider down equal before and after the change; a look at both eyes in Azahar or on a console |
| The update check (`update*.c`, `update_source.h`, `version.h`, the RSF's services, `build_cia.sh`) | `tests/run.sh`; `g5600` and `g5600-fast` unchanged (the PC runner never compiles it); the 3DS apps `./build.sh` and `--hwtest` built with their CIAs: services 15 (the play app) and 11 (the hardware test), no network or install symbol in the hardware test's ELF (`build_cia.sh` checks both); the maintainer also builds the play app with `--release` (Update now) |
| The warp machine or the scene skip (`warp*.c`, `sceneskip*.c`, `sawarp.c`, `scene.c`, their platform glue) | `tests/run.sh`; `g5600 bot warp-script warp-script-50 warp-as scene-skip proven-waits g5600-fast`, each line unchanged unless the change means to move it; both apps build |
| Comments only | equal preprocessed source before and after |

Skip a gate only when the change can't reach what it tests, and say so.

## Recordings

A recording is a session log with the clock start, every controller change per field, checkpoints and the starting
card. Make one with the app (the Menu's Settings, Log, Bug-report recording; or `record=1` and `audio_clock=emulated`
with the log on), with the hardware test (always), or with the PC runner (`SA_FRAMELOG=<dir>`).

The apps' recordings are fast-engine recordings (an `engine: fast <abi>` line). The PC runner replays them only in fast
mode and refuses one from another engine version or one made on the real-time sound clock (` sound=real` on the engine
line). The exact-mode gates use exact-engine recordings kept in `build/trace/`:

| Recording | What | Fields, checkpoints |
|---|---|---|
| `movie1_log.txt` | unattended boot: movies, title, a demo | 15,000, 5 |
| `play3b_log.txt` | a play session: Station Square, Chaos 0, Emerald Coast | 31,835, 10 |
| `attract1_log.txt` | unattended boot with no input: six attract demos | 78,000, 26 |

An intended emulation change can make old recordings stop matching. Say so and record again.

A recording names the state of the fast runtime's proven waits (`fast: proven waits on` or `off`;
[design/fast-runtime.md](design/fast-runtime.md)), and a replay runs in that state, on the PC and in the hardware test:
the rule changes the instruction count inside a wait, which every checkpoint hashes. A recording made before the rule
has no such line and replays with the rule off. `SA_FAST_PROVEN=0` or `1` on the PC overrides it.

The same goes for the sphere query's far triangles (`fast: trifar on` or `off`; [design/natives.md](design/natives.md)):
a level's load can end a field sooner with them stepped over, and from there on every recorded input would come a field
off. `SA_TRIFAR=0` or `1` on the PC, or a `trifar` line in the hardware test's config or run file, overrides the
recording's state. A replay in the other state compares main and sound RAM at its checkpoints, and it holds only where no
load ends in another field. The interpreter (`SA_NO_RECOMP=1`) and a run with `SA_NO_NATIVE=1` step over nothing, whatever
the key says: they follow a recording made with `trifar on` up to the first load that ends a field sooner.

A recording made while the switch mixer runs (`keymix`) changes that state from picture to picture and says so
(`keymix: other instruction counts: trifar, hidden_draw`). The PC runner replays it by main and sound RAM, or with
`hidden_draw` in the line by sound RAM alone. The hardware test does not read that line: its replay of such a recording
says `MISMATCH`.

And for the drawing work of a step that is not drawn (`fast: hidden on` or `off`; `SA_HIDDEN`, the key `hidden_draw`). In
the other state some words of main RAM that nothing reads are not the recording's: the checkpoints compare sound RAM
alone.

## Finding a desync

1. Run both engines with `SA_STATELOG=1` and the same inputs, clock start and card, and find the first differing line.
   A replay's first `MISMATCH` narrows it to 3,000 fields. With a recording that says `fast: trifar on` (the apps' do)
   give both runs `SA_TRIFAR=0`: the interpreter steps over nothing, so they would part at the first load that ends a
   field sooner.
2. See which hash moved. Only `ta` or `ex`: the TA stream, registers or audio. RAM: a store the game can see. Only
   ARAM: the sound side. The PC first: control flow.
3. Switch parts off: `SA_NO_NATIVE=1`, `SA_NO_IDLE_SKIP=1`, `SA_TA_SLOW=1`, `SA_GD_THREAD=0`, no `SA_AICA_THREAD`, and
   the `-DRECOMP_NO_CHAIN`, `-DNATIVE_TEST_EXITS`, `-DNATIVE_SELFTEST`, `-DIDLE_SKIP_TEST` builds.
4. Look inside: `SA_RAM_DUMPS=a,b` (RAM after those fields), `SA_WATCH="addr:size,..."` (every change of a variable),
   `SA_CALLS="pc,..."` (function entries), `SA_TRAP=pc`, `SA_PROF=1`, and
   `python -I tools/recomp/sh4dis.py <ram.bin> <addr> <count>`.
5. If the engines agree but the game is wrong, the bug is in shared code: compare with outside ground truth.

## PC runner switches

`tools/run_host.sh N` builds the runner and runs N fields. `source/platform/host/main.c` reads every switch, each
documented at its `getenv`. An on/off switch is on for any value but `0`. Clear leftover `SA_*` variables before a
comparison; `gates.sh` does.

| Family | Main switches |
|---|---|
| Engines | `SA_NO_RECOMP`, `SA_NO_NATIVE`, `SA_NO_IDLE_SKIP`, `SA_NO_FUNCS`, `SA_FAST`, `SA_FAST_PROVEN`, `SA_FAST_EPOINTS`, `SA_AICA_THREAD`, `SA_GD_THREAD`, `SA_SNAPCOPY`, `SA_GD_KEEP`, `SA_GD_BIG`, `SA_GD_CHECK` |
| Runs and replays | `SA_STATELOG` (`old`, `both`: "State lines" above; `SA_STATELOG_REGS=1`: a `regs` line per field, the CPU registers without the instruction count), `SA_FRAMELOG`, `SA_REPLAY`, `SA_RTC_BASE`, `SA_PRESS_START40`, `SA_HOLD`, `SA_VMU`, `SA_VIDEO` |
| The snapshot from the disc | `SA_PREPARE` (the app's first start when the content folder has no image), `SA_COLDBOOT=<folder>` (the PC tool: the image and its files into a folder; an image that is not the expected one
is kept as `coldboot-ram-different.bin` and the tool exits 3), `SA_COLD_FPCHECK`, `SA_COLD_FPSIM` ([design/boot-and-hle.md](design/boot-and-hle.md)) |
| Traces and profiles | `SA_TRACE_BLOCKS`, `SA_INTERP_DUMP`, `SA_IPROF_DIR`, `SA_BLKPROF`, `SA_SCENELOG` |
| Rendering | `SA_NO_RENDER`, `SA_DUMP_EVERY`, `SA_PVR_PICK`, `SA_PVR_DEBUG`, `SA_PVR_PIXSORT`, `SA_TSORT`, `SA_TLOCAL`, `SA_TEXSTATS` |
| Bottom screen model | `SA_HUD_SPLIT`, `SA_HUD_DARK` (its darkness), `SA_HUD_MEET` (what the larger HUD on top would cover), `SA_BOTTOM_BG`, `SA_BOTTOM_*` |
| Sound | `SA_WAV`, `SA_NO_MIX`, `SA_AICA_PEAKS`, `SA_AUDIO_CLOCK`, `SA_START_RUSH`, `SA_RTSIM_THREAD` |
| Warps | `SA_WARP`, `SA_WARP_SCRIPT`, `SA_WARP_SHADOW`, `SA_WARP_FOLLOWER`, `SA_WARP_UPGRADES`, `SA_BOT_SEED` ([COVERAGE.md](COVERAGE.md)) |
| The last fight | `SA_CHAOS7=1`: a bot plays Perfect Chaos to the end after a warp to 19,0 as Sonic, for a recording (`SA_CHAOS7_RINGS`, `SA_CHAOS7_LONG`, `SA_CHAOS7_LOG`; the whole command is at the top of `source/platform/host/chaos7bot.c`) |
| Options | `SA_FPS60`, `SA_LAGSTEP`, `SA_SKIP`, `SA_MOVIE_NATIVE` |
| Natives | `SA_WALKCF`, `SA_WALK_FUZZ`, `SA_ROUTINES`, `SA_ROUTINES_CHECK`, `SA_PAIRS_FORGE`, `SA_LONGLINE_SHADOW`, `SA_TRIFAR`, `SA_TRIFAR_SHADOW`, `SA_TRIFAR_FUZZ`, `SA_TRIFAR_SEED`, `SA_TRIFAR_PLANT`, `SA_HIDDEN`, `SA_HIDDEN_SHADOW`, `SA_HIDDEN_FORGE`, `SA_HIDDEN_SEED`, `SA_HIDDEN_PLANT`, `SA_HIDDEN_MASK`, `SA_MX_LEAF`, `SA_NJ_DRAW`, `SA_NJ_CLIP`, `SA_OFFSCREEN`, `SA_NJ_CHECK`, `SA_ONEPASS`, `SA_DN_STATS`, `SA_WHOLE` (`0`: the blocks alone), `SA_WHOLE_SHADOW` and the other `SA_WHOLE_*` (the whole functions beside the interpreter: `wholecheck.c` lists them), `SA_WHOLE_OUTS` (the callees that whole functions call the long way out, `whole.c`), `SA_CALLED_CHECK` and the other `SA_CALLED_*` (the natives' called forms on the calls of a run: `calledcheck.c` lists them); `SA_KEYMIX` (1: every switch on or off anew per picture; 2: extra work for the render job; 3: both; `SA_KEYMIX_LOG`, `SA_KEYMIX_PLANT`, `SA_EXTRAWORK_PLANT`: `keymix_host.c`) |
| Whole functions | `SA_WHOLE` (0: the blocks run), `SA_WHOLE_SHADOW` and the other `SA_WHOLE_*` ("Whole functions" above), `SA_WHOLE_FORCE`, `SA_WHOLE_PLANT` |
| Render job | `SA_RJ_CHECK=1` or `2` and the other `SA_RJ_*` (`rjcheck.c` lists them), `SA_TA_DEFER`, `SA_STRIPJOB`, `SA_STRIPIDX` (each `1` on, `2` both ways and compared), `SA_PVRHASH=<file>` (a hash of every picture's capture), `SA_PVRHASH_IN=<dots>` (the same, and `SA_RJ_ALONE`'s, without the triangles that lie whole more than so many dots beyond one edge) |
| Fast engine research | `SA_STEPHASH`, `SA_STEPLOCK`, `SA_STEPX`, `SA_LOOKUP_PROBE`, `SA_SPAN_PROBE` ([FASTCHECK.md](FASTCHECK.md)) |
| Debugging | `SA_WATCH`, `SA_CALLS`, `SA_TRAP`, `SA_RAM_DUMPS`, `SA_PROF`, `SA_CODE_WRITES`, `SA_LOST_STOP` |
