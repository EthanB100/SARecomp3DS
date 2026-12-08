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
Accelerator, and the rest of the hardware state including the mixed audio.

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
tools/gates.sh --help
```

| Option | |
|---|---|
| `--exe EXE` | the runner to test |
| `--out DIR` | the work folder (default `build/gates`) |
| `--ref DIR` | another run's `--out`: `bot` and `warp-script` must also equal it |
| `--trace DIR` | the recordings (default `build/trace`) |
| `--si FILE`, `--si-fast FILE` | the reference state lines (default `build/host/si.txt`, `si_fast.txt`) |

Environment: `CLANG`, `EXTRA_CFLAGS`, `CONTENT`, `GDI`; `FAST_REF_EXE`, an exact runner for the fast gates' reference
runs (a runner linked with the fast set runs only in fast mode); `GATE_LOCKS`, mkdir locks to limit parallel runs;
`GATES_ALLOW_EMPTY=1` to accept a runner without generated code; `G5600_LAST` and the other `*_LAST` variables to
override an expected line.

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
   `build/gates/g5600/interp/state.txt` to `build/host/si.txt`.
3. `g5600-fast` writes `build/host/si_fast.txt` itself the first time.

A reference line changes only with an intended emulation change, and that change says which hash moved and why.

## The gates

Default list: `g5600 replay replay-pf bot warp-script g5600-fps60 fps60-replay`. The rest are run by name.

| Gate | Runs | Pass |
|---|---|---|
| `g5600` | 5,600 fields from boot (`SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1`): interpreter, generated code, generated code with the sound thread | all lines equal to each other and to `si.txt`; last `state 5599 02255704 12015987 B63DA59D pc 8C65510C ta 45AA7EEC ex 587D9E50` |
| `replay` | replays of `movie1_log.txt`, `play3b_log.txt`, `attract1_log.txt` | 5/5, 10/10 (card end hash `EFF7BCEE`), 26/26 |
| `replay-pf` | attract1 with state lines, both engines | all 78,000 lines equal; last `state 77999 17D58A33 7F235E8F 3CC2C7C6 pc 8C641F98 ta B5EB8F20 ex 3DF6A7AF` |
| `bot` | the warp bot to Red Mountain act 2 as Knuckles, Ice Cap act 3 as Big, and a chain, both engines | state and bot lines equal every field |
| `warp-script` | a scripted session of 28,000 fields with five warps, and its replay with the shadow check on both engines | replay OK (21 checkpoints, 18 pokes, 4 arrivals, 0 bad), shadow OK, state lines equal |
| `g5600-fps60` | `g5600` with the 60 fps mode (`SA_FPS60=1`) | lines equal, the same 10 cadence switches; last `state 5599 348B36C5 2F8CF8C9 33ABC203 pc 8C654FE0 ta DD0846FB ex 2C7F2F69` |
| `fps60-replay` | the adaptive 60 fps mode with scripted switches, recorded and replayed on both engines | replay OK, every switch where it was |
| `native-exits` | a `-DNATIVE_TEST_EXITS` runner, whose natives leave at pseudo-random points, on movie1 | 5/5, engines equal on all lines |
| `native-selftest` | a `-DNATIVE_SELFTEST` runner on movie1: sampled native calls re-run in the interpreter | 5/5, no `selftest MISMATCH`, the `shc_*`, `g2_*` and `nj_*` report lines |
| `g5600-fast` | `g5600` in fast mode (`SA_FAST=1`) | lines equal, no watchdog line, equal to `si_fast.txt`; last `state 5599 C8B6BF06 3188D6F2 878A2FE6 pc 8C051794 ta EE462321 ex A054FC2F` |
| `fast-replay` | play3b in fast mode with input locked per logic step to an exact run (`SA_STEPLOCK`), recorded, replayed on both engines | 10/10 on both, card end hash `D5C27203` |
| `fast-probe` | `g5600-fast` with unrequested lookups (`SA_LOOKUP_PROBE`) | all lines equal to `si_fast.txt`. Needs the fast set's runner (`--exe build/host-fast/sarecomp-host.exe`) and `FAST_REF_EXE`; the default runner fails it |
| `lag-replay` | Keep game speed ([design/lag-step.md](design/lag-step.md)): 9,400 fields with the lag step armed and scripted switches, recorded and replayed | replay OK, 3 of 3 checkpoints, 4 switches (0 bad), 358 lag pictures, last line `LAG_REPLAY_LAST` in `tools/gates.sh` |
| `g5600-50` | `g5600` in the 50 Hz mode (`SA_VIDEO=50`, exact mode) | lines equal, `video: mode 50`; last `state 5599 EC6374AC B16B7FC8 BED1E604 pc 8C051794 ta A6D4E58A ex E811BB8B` |
| `g5600-fast-50` | the same in fast mode; run it with the fast runner | lines equal, no watchdog line; last `state 5599 E6477DC9 71E1514D 896D3029 pc 8C051794 ta CAB2DCD1 ex 77934DB1` |
| `warp-script-50` | `warp-script` in fast mode at 50 Hz, recorded and replayed | replay OK, 21 of 21 checkpoints, 18 pokes, 4 arrivals; last `state 27999 C9AEDA45 F6029502 413736FE pc 8C051794 ta 1FA2E13A ex FA9E4C5E` |
| `warp-as` | warps as Big, back as Sonic and as Knuckles from a blank card in fast mode, recorded and replayed with the shadow check on both engines; then no card on the exact engine; then a death in the game frame after a request (Chaos 0, fast mode: the death at field 8440 takes the request of 8438), recorded and replayed on both engines | 3 arrivals, 3 `story_index` pokes, no failure; replays OK, shadow OK, state lines equal; no card: `waiting (the title loads: the game is inside a frame)`, `at the title`, no `story_start` poke; the death: `frame 8440 req 2 the game took another exit first (the level state left free play: level state 6`, then `req 2 arrived level 1 act 0`, no failure or cancel, its replays OK and equal |
| `proven-waits` | the fast runtime's proven waits ([design/fast-runtime.md](design/fast-runtime.md), "Waits the table does not list"): the second Chao garden entry of a session (blank card, Sonic's story, a warp as Tails through the Station Square garden and back as Sonic), 6,500 fields in fast mode with the rule off (`SA_FAST_PROVEN=0`) and on, and the negative control `SA_FAST_PROVEN=unsafe` (1,200 fields); compared by `tools/reports/proven_ab.py` with `SA_STATELOG_REGS` | `OK   proven-waits: 50 parks from field 3651; ram differs on 50 fields (3652-3701), regs on 51 (3651-3701), cpu on 2849 (the instruction count), all inside the wait; sound RAM, ta, warp and poke lines equal on 6500 fields; unsafe differs from field 446`. Sound RAM, the TA stream and the warp and poke lines must be equal on every field; main RAM, the registers without the instruction count, pc and ex outside the parked wait; the control must differ |
| `scene-skip` | the START skip ([design/scene-skip.md](design/scene-skip.md)): skipped scenes recorded and replayed; a skip moved off its scene must fail; skips on a card counted as the player's: the proven scenes and the open movies taken, a press in a scene's start-up kept until its level runs, movie 7 not | the recording `skip: N presses, 2 scenes, 1 movies skipped, 0 refused`; replays OK; the moved one `replay: FAILED`; Amy on the player's card `skip: 2 presses, 1 scenes, 1 movies skipped, 0 refused` (EV0061 has no row) and her card equal to the watched session's but play time, checksums and time stamp; Knuckles with a press in the first field of each scene and movie `3 presses, 1 scenes, 2 movies` (EV0080 cut at least 60 fields after its press, once its level runs) and its replay OK with `1 scene records (1 written, 0 refused), 2 movie stops`; movie 7 `0 presses` on the player's card, its state lines equal to the same session's without the press, `1 movies` on a closed one |
| `sound-driver` | the warp bot through Sand Hill in eight histories, fast mode, real-time sound clock ([design/sound.md](design/sound.md)); run it on the fast runner | `OK   sound-driver: Sand Hill on the real-time clock, 8 histories: no hung driver, key-ons to the end, 0 muted ...` |
| `walk-fuzz` | forged lists through the collision list-walk natives against the interpreter (`SA_WALK_FUZZ=200000`) | exit 0; `walk fuzz: 0 mismatches (0 needless declines, 0 RAM changes), 0 cells under 1000 in a mode` |
| `movie-pace` | the boot movies, exact and fast, through `tools/reports/movie_pace.py` | its lines fail on every tree (the targets predate the movie decoder); a change must leave its output identical to the tree before |

None of the gates outside the default list needs an unpublished recording except `fast-replay` and `movie-pace`.

### The yardstick

`tools/yardstick.sh --exe build/host-fast/sarecomp-host.exe` makes the benchmark recording: the warp bot plays Sonic
through the six slowest acts in fast mode (24,431 fields), then the recording is replayed on both engines. Since the bot
makes it, anyone can record it. Pass: `yardstick: OK` with 31/31 checkpoints, 28 pokes, 6 arrivals, card `23E53B21`.
`--skip-record` re-checks an existing recording.

- `SA_WARP_FOLLOWER=1` with another `--out`: the same route with Tails following. 33/33, 30 pokes, card `23E53B21`.
- `SA_VIDEO=50` with another `--out`: the route at 50 Hz. 34/34, 32 pokes, card `55347CC0`.

On a console the yardstick ends 30 of 31: the checkpoint at field 7249 differs by the sign of one flushed zero.

## tests/run.sh

Checks that need no game data, so a fresh clone can run them. Each prints one `OK` or `FAIL` line; most also plant
faults in a copy of the code and must find them. `tests/run.sh name ...` runs some; the exit code is the number that
failed.

| Check | Covers |
|---|---|
| `audio_limit` | the output gain and limiter |
| `ftrc` | float-to-integer conversion against the interpreter's |
| `ta_strips` | the fused strip submit and the deferred display-list parse against the per-vertex path |
| `texpg` | per-page texture signatures |
| `tex16` | 16-bit and mip-level texture decodes against a reference |
| `yuv_tex` | the movie texture path |
| `warp` | the warp machine on a fake RAM |
| `mpeg_avg` | the movie decoder's averages |
| `mpeg_idct` | the movie decoder's IDCT against a double-precision one, IEEE 1180's ranges |
| `settings` | `settings.txt`: allowed keys, the `# end` check, round trips, damaged files, reset, keys of earlier versions dropped |
| `padlatch` | every button press and release delivered, nothing invented or late |
| `lagpolicy` | Keep game speed's policy on a simulated console |
| `sections` | the Menu's place names and section numbers |
| `place_names` | the bottom screen's area names: the owner's three, none readable as another place |
| `njdraw`, `njcw`, `njlt` | the draw natives' second pass, each part off against on |
| `ltclamp` | the lighting clamp over every float pattern in four FPU modes |
| `sceneskip` | the scene skip and its replay on a fake RAM |
| `aica_quiet` | the mixer's quiet modes against the full mix: equal output and chip state |
| `hudfit` | every moved HUD element inside the 320x240 bottom screen |
| `froggy` | Froggy's model decoder and loader; with `SA_GDI` set also against your disc, else `SKIP` for that part |
| `arm7_decode` | the sound CPU's 24-bit address decode |
| `vmu_copy` | the card file's copy before the first skip on the player's own save: once a session, the file as last seen or written, two generations (not turned over when the copy already holds the file), a failed copy refuses the skip, a power cut after every file operation |
| `vmu_close` | the save file's close at the first warp: a save under way is written only if it ends with its FAT block, one already ended gets one attempt; never a mixture, nothing after; a sweep against the old freeze |
| `settings3d` | the same with the 3D game's table (`-DSA_3D`: four keys more) |
| `s3d`, `s3d_look` | the 3D flat-layer rule and shifts; the class changes, the looks and the cutscene focus |
| `s3d_cut`, `s3d_cutloop` | the cut at the pop-out limit against an independent check, and in the render job's batch build |
| `s3d_gpu` | the 3D apps' GPU words, the copied right eye and the guard file |
| `ta_cull` | the draw order's cull: margin 0 is the cull of the normal apps, bit for bit |
| `proven_wait` | the fast runtime's proof of a wait on small loops: waits proven, other loops refused by reason (a counter, a running timer, a device store, a store into code), every probe rolled back to the byte |

## Other checks

- 3DS builds: both apps link under `source/platform/3ds/image_limit.ld`, and every CIA passes
  `tools/packaging/ciainfo.py` and `ciacheck.py` ([BUILDING.md](BUILDING.md)).
- On a console: a hardware-test replay must end `hashes N/N bad 0` on its `end:` line; the yardstick ends `hashes 30/31
  bad 1` for the reason above ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)). Both hold only on the start-up image the
  recording was made on: the installer's snapshot for the yardstick, not the image the app prepares from the disc. `python -I tools/reports/hwlog.py <run>
  <run> ...` compares console, Azahar and PC runs field by field.
- The draw order: `tools/research/ta_sort_check.c` and `tsort_acc.c` check the sort against `qsort` and each mode
  against the per-pixel reference. They need saved frames, which are game data.
- Audio output: `tools/research/audio_sim.c` replays a run's samples and timing through the output controller.
- The fast engine's gameplay check: `tools/research/fastcheck.py` replays a recording in fast mode from the exact
  engine's state and classes every difference ([FASTCHECK.md](FASTCHECK.md)).

## Which checks a change needs

| Change | Checks |
|---|---|
| Emulation: core, recompiler, natives, AICA, timing | the default gates; `native-exits` and `native-selftest` for natives or the dispatcher; `walk-fuzz` for the list walks; `sound-driver` for the sound side, the ARM7 or the sound clock; both 3DS apps build |
| A new generated set | the default gates, the rounding check, the 3DS link |
| The fast runtime, the fast set, links, the render job, the draw glue | the default gates (exact mode must not move), `g5600-fast`, `fast-replay`, `fast-probe`, `lag-replay`, `sound-driver`, `proven-waits`, the yardstick; the 50 Hz gates for the runtime, natives or video timing; both 3DS apps build |
| Display only: bottom screen, HUD, renderer output, audio output | `g5600`, a 3DS build and a screenshot. A draw-order change also runs `ta_sort_check` and `tsort_acc` |
| The 3D game (`SA_3D` code, `pvr_s3d*.h`, the 3D tests) | `tests/run.sh`; `g5600` and `g5600-fast` unchanged; the normal app built and its program compared with the one before the change (they must be equal but for the build label: `arm-none-eabi-objcopy -O binary`); both 3D apps build; a look at both eyes in Azahar or on a console |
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

## Finding a desync

1. Run both engines with `SA_STATELOG=1` and the same inputs, clock start and card, and find the first differing line.
   A replay's first `MISMATCH` narrows it to 3,000 fields.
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
| Engines | `SA_NO_RECOMP`, `SA_NO_NATIVE`, `SA_NO_IDLE_SKIP`, `SA_NO_FUNCS`, `SA_FAST`, `SA_FAST_PROVEN`, `SA_AICA_THREAD`, `SA_GD_THREAD` |
| Runs and replays | `SA_STATELOG` (`SA_STATELOG_REGS=1`: a `regs` line per field, the CPU registers without the instruction count), `SA_FRAMELOG`, `SA_REPLAY`, `SA_RTC_BASE`, `SA_PRESS_START40`, `SA_HOLD`, `SA_VMU`, `SA_VIDEO` |
| The snapshot from the disc | `SA_PREPARE` (the app's first start when the content folder has no image), `SA_COLDBOOT=<folder>` (the PC tool: the image and its files into a folder; an image that is not the expected one
is kept as `coldboot-ram-different.bin` and the tool exits 3), `SA_COLD_FPCHECK`, `SA_COLD_FPSIM` ([design/boot-and-hle.md](design/boot-and-hle.md)) |
| Traces and profiles | `SA_TRACE_BLOCKS`, `SA_INTERP_DUMP`, `SA_IPROF_DIR`, `SA_BLKPROF`, `SA_SCENELOG` |
| Rendering | `SA_NO_RENDER`, `SA_DUMP_EVERY`, `SA_PVR_PICK`, `SA_PVR_DEBUG`, `SA_PVR_PIXSORT`, `SA_TSORT`, `SA_TLOCAL`, `SA_TEXSTATS` |
| Bottom screen model | `SA_HUD_SPLIT`, `SA_BOTTOM_BG`, `SA_BOTTOM_*` |
| Sound | `SA_WAV`, `SA_NO_MIX`, `SA_AICA_PEAKS`, `SA_AUDIO_CLOCK`, `SA_RTSIM_THREAD` |
| Warps | `SA_WARP`, `SA_WARP_SCRIPT`, `SA_WARP_SHADOW`, `SA_WARP_FOLLOWER`, `SA_WARP_UPGRADES`, `SA_BOT_SEED` ([COVERAGE.md](COVERAGE.md)) |
| Options | `SA_FPS60`, `SA_LAGSTEP`, `SA_SKIP`, `SA_MOVIE_NATIVE` |
| Natives | `SA_WALKCF`, `SA_WALK_FUZZ`, `SA_NJ_DRAW`, `SA_NJ_CHECK`, `SA_DN_STATS` |
| Fast engine research | `SA_STEPHASH`, `SA_STEPLOCK`, `SA_STEPX`, `SA_LOOKUP_PROBE`, `SA_SPAN_PROBE` ([FASTCHECK.md](FASTCHECK.md)) |
| Debugging | `SA_WATCH`, `SA_CALLS`, `SA_TRAP`, `SA_RAM_DUMPS`, `SA_PROF`, `SA_CODE_WRITES`, `SA_LOST_STOP` |
