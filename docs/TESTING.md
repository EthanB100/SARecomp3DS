# Testing

How Sonic Adventure 3DS proves that it stays exact, what each check runs and what it must print, which checks anyone can run, and
how to find the first frame where two runs part. [CONTRIBUTING.md](../CONTRIBUTING.md) says which checks a change needs;
this page is the reference behind it.

## The principle

Emulation is **deterministic**: the same inputs, RTC start and memory card give the same state on every field, whatever
the engine (interpreter, v2 and threaded blocks, the function tier, natives, idle skip, the sound thread) and whatever
the host (x86 or the 3DS), with one known exception: the 3DS flushes a tiny negative float result to +0 where the
SH-4 and the PC keep -0 ([design/sh4-fpu.md](design/sh4-fpu.md), "The sign of a flushed zero"). The interpreter (`SA_NO_RECOMP=1`) is the reference, and every speed-up is checked by
comparing state lines with it. A recording therefore replays exactly, which makes recorded sessions both benchmarks and
test cases.

**The state line** (PC `SA_STATELOG=1`, 3DS `-DSA_STATELOG`), after every field:

```
state N CPU RAM ARAM pc PC ta TA ex EX
```

hashes of the CPU, main RAM (with the memory card's image folded in) and sound RAM, the PC, `ta` (everything the game
sent to the TA area since boot, the natives' direct vertices included) and `ex` (store queues, banked and control
registers, timers, Holly, P4 and AICA registers, AICA channels, ARM7 registers and the mixed audio). State logs always
mix audio, so `ex` does not depend on whether sound plays.

**Checkpoints** in session logs: `hash: frame N CPU RAM ARAM` every 3,000 fields (in recordings). A PC replay prints
`replay check frame N: match|MISMATCH` and `replay: OK|FAILED, X of Y checkpoints match`, and exits with 3 on any
mismatch. Replays with warps add `P pokes (0 bad), W arrivals (0 bad)`.

The interpreter-against-recompiler check cannot see a bug in code both share (the instruction handlers, the hardware
models, the BIOS emulation): those need independent ground truth, such as the attract demos (recorded by SEGA on a real
Dreamcast), the ADX headers' sample rates, the PowerVR2's documented behaviour, or other emulators.

## `tools/gates.sh`

```bash
tools/gates.sh                              # the default list on a fresh build of this tree
tools/gates.sh g5600                        # one gate
tools/gates.sh --exe build/host/x.exe g5600 replay native-exits
EXTRA_CFLAGS=-frounding-math tools/gates.sh # the rounding check (must give the same results)
```

Each gate runs the PC runner (built from this tree unless `--exe` names one) in its own folder under `--out` (default
`build/gates`) and prints one line: `OK`, `FAIL` or `SKIP`. Options: `--ref DIR` (bot and warp-script must also equal a
reference run's), `--trace DIR` (the recordings), `--si FILE`, `--si-fast FILE` (the reference state lines).
Environment: `CLANG`, `EXTRA_CFLAGS`, `CONTENT`, `GDI`, `GATE_LOCKS` (mkdir locks to share emulator slots), `G5600_LAST`
and its siblings (the expected last lines), `FAST_REF_EXE` (an exact runner for the fast gates' reference runs: a runner
that links the fast set runs only in fast mode), `GATES_ALLOW_EMPTY=1` (accept a runner without recompiled code).

**Exit code:** the number of failed gates; **2** when none failed but one was skipped or checked without its reference
file. A gate whose input is an unpublished recording prints `SKIP <gate>: needs the maintainer's recording
<file>` when the file is missing; `g5600` without `--si` and `g5600-fast` without `--si-fast` compare the engines and
the last line only, say so on their OK line and count as skipped. A skip is never a pass; the printed lines tell a skip
from two failures.

**What you can run without the unpublished recordings:** `g5600`, `g5600-fps60`, `fps60-replay`, `bot`, `warp-script`,
`lag-replay`, `g5600-fast` and then `fast-probe` (from the `si_fast.txt` your `g5600-fast` writes), `walk-fuzz`, the
50 Hz gates (`g5600-50`, `g5600-fast-50`, `warp-script-50`), the yardstick's recording step, and `tests/run.sh`. The
replays of recorded play (`replay`, `replay-pf`, `fast-replay`,
`movie-pace`, `native-exits`, `native-selftest`) need recordings that are not published: they skip.
The checks that matter most, interpreter == recompiled on every field, run on anyone's machine.

The expected lines below hold for the reference RAM snapshot; another snapshot gives other lines (the interpreter is
still the reference). If your interpreter's last `g5600` line differs from the one below, your snapshot differs: make
your own reference (`si.txt`) from the interpreter before your change and compare against it. To make `build/host/si.txt`: run `g5600` once; if the interpreter's last line is the one below,
copy `build/gates/g5600/interp/state.txt` to `build/host/si.txt` (or pass `--si FILE`).

### The gates and their expected lines

Default list: `g5600 replay replay-pf bot warp-script g5600-fps60 fps60-replay`.

| Gate | What it runs | Pass |
|---|---|---|
| `g5600` | 5,600 fields with `SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1`: interpreter, recompiled, recompiled + `SA_AICA_THREAD=1` | all 5,600 lines equal to each other and to `si.txt`; last line `state 5599 02255704 12015987 B63DA59D pc 8C65510C ta 45AA7EEC ex 587D9E50` |
| `replay` | `SA_REPLAY` of `movie1_log.txt` (15,000 fields), `play3b_log.txt` (31,835) and `attract1_log.txt` (78,000), recompiled | movie1 5/5, play3b 10/10 (card end hash `EFF7BCEE`), attract1 26/26 |
| `replay-pf` | attract1 with `SA_STATELOG=1`, recompiled and interpreter | all 78,000 lines equal; last `state 77999 17D58A33 7F235E8F 3CC2C7C6 pc 8C641F98 ta B5EB8F20 ex 3DF6A7AF` |
| `bot` | the warp bot: `SA_WARP=5,2,3` (Knuckles, Red Mountain act 2), `8,3,7` (Big, Ice Cap act 3) and a chain, both engines | state and warp-bot lines equal every field (12,086, 11,145 and 10,976 fields) |
| `warp-script` | the warp machine's scripted session (`SA_WARP_SCRIPT`, 28,000 fields, a blank card, five warps) and its replay with `SA_WARP_SHADOW=1` on both engines | replay OK (21 checkpoints, 18 pokes, 4 arrivals, 0 bad), shadow OK, state lines equal |
| `g5600-fps60` | the g5600 run with `SA_FPS60=1`, interpreter and recompiled | 5,600 lines equal, the same 10 cadence switches; last `state 5599 348B36C5 2F8CF8C9 33ABC203 pc 8C654FE0 ta DD0846FB ex 2C7F2F69` |
| `fps60-replay` | mode 2 with scripted wishes (`SA_FPS60_WANT`, 9,400 fields) recorded, then replayed on both engines | replay OK with every fps60 switch where it was (11 switches, 0 bad), state lines equal |
| `native-exits` | a `-DNATIVE_TEST_EXITS` runner (the natives leave at pseudo-random points) on movie1 | 5/5, recompiled == interpreter on all 15,000 lines |
| `native-selftest` | a `-DNATIVE_SELFTEST` runner on movie1: sampled calls of the SHC division helpers and the second native set re-run in the interpreter from a snapshot, and the draw natives' second pass (`SA_NJ_CHECK`, on by default in this build) | 5/5, no `selftest MISMATCH`, the `shc_*`, `g2_*` and `nj_*` report lines (`nj_light` has `calls 0` while its bit is off by default) |
| `g5600-fast` | the g5600 run in fast mode (`SA_FAST=1`): interpreter, recompiled, recompiled + `SA_AICA_THREAD=1` | 5,600 lines equal, no watchdog line, equal to `si_fast.txt`; last `state 5599 C8B6BF06 3188D6F2 878A2FE6 pc 8C051794 ta EE462321 ex A054FC2F` (engine ABI 3) |
| `fast-replay` | play3b in fast mode, input locked per logic step to an exact run (`SA_STEPLOCK`), recorded, then replayed on both engines | 10/10 checkpoints on both, card end hash `D5C27203` |
| `fast-probe` | the g5600-fast run with lookups nobody asked for (`SA_LOOKUP_PROBE`) | all lines equal to `si_fast.txt`: fast-mode state never depends on which code was looked up. Its call-link half needs the fast set's runner (`--exe build/host-fast/sarecomp-host.exe`) and `FAST_REF_EXE` |
| `lag-replay` | the lag step, the app's "Keep game speed" ([design/lag-step.md](design/lag-step.md)): the g5600-fast boot to 9,400 fields with `SA_LAGSTEP=2` armed at field 500 (`SA_LAGSTEP_FROM`) and scripted wishes (`SA_LAGSTEP_WANT`: on from field 1000, Station Square's twin GameFrame and the Chaos 0 fight; off, on, off in the fight), recorded (`SA_FRAMELOG`), then replayed on both engines; the interpreter's replay also counts the sound library's server (`SA_CALLS=8C643ED8`) in the lag runs | replay OK, 3 of 3 checkpoints, 4 lag switches (0 bad); the recording's last state line `LAG_REPLAY_LAST`; 358 lag pictures (4 in the twin), all fired, 0 missed; the server once a lag picture in the fields inside lag runs (352 times in 1,056 fields); 9,400 state lines equal on both engines |
| `movie-pace` | the boot movies of play3b and movie1 with `SA_MOVIELOG`, exact and fast | `tools/reports/movie_pace.py`'s targets. Its picture targets predate the pl_mpeg decoder, so its lines FAIL on every tree: it is a before/after comparison, and a change keeps its output identical to a run of the tree before the change |
| `scene-skip` | the scene skip ([design/scene-skip.md](design/scene-skip.md)), `SA_SKIP=1`: Amy's opening on a blank card (7,500 fields, `SA_WARP_SCRIPT="1100:char 5"`) with EV0060, story movie 4 (pressed in its start-up) and EV0061 skipped (`SA_SKIP_AUTO=60`), recorded on the recompiled engine and replayed with `SA_WARP_SHADOW=1` on both engines; the recording with its first scene skip moved 100 fields before its scene; Amy's session (13,000 fields) with `SA_SKIP_REAL=1` and the card image written (`SA_VMU=<file>`), and without the skip; Sonic's (6,000 fields) and Knuckles' (3,600) with `SA_SKIP_REAL=1`, Knuckles' also without; g5600 with `SA_SKIP=1`; `SA_SKIP_PAD=1` with `SA_PRESS_START40=1` | the recording `skip: N presses, 2 scenes, 1 movies skipped, 0 refused`; both replays `replay: OK`, `replay skip: 2 scene records (2 written, 0 refused), 1 movie stops`, shadow OK, state lines equal to the recording's; the moved one `replay skip MISMATCH` and `replay: FAILED`; the real card: Amy `skip: 2 presses, 2 scenes, 0 movies skipped, 0 refused` (EV0060 and EV0061, the movie not taken) and her card after the save equal to the watched session's but the play time and the record's checksum (bytes 0x18A80-81, 0x18A84-85), the file's CRC (0x18E46-47) and the directory's time stamp (0x1FA15-16), Sonic `skip: 2 presses, 2 scenes` with the `scene_skip:flag_01` repair, Knuckles `skip: 0 presses, 0 scenes, 0 movies skipped, 0 refused` and state lines equal to his watched session's; g5600's last line `G5600_LAST`; SA_SKIP_PAD refused. Needs no recording; optional (not in the default list) |
| `sound-driver` | the warp bot through Sand Hill in eight histories (`SNDDRV_RUNS`: Tails act 0 with bot seeds 1 and 2, Tails act 1, Sonic act 1, and Sonic and Tails after the Mystic Ruins, Twinkle Park or Casinopolis; up to 12,000 fields each) in fast mode with the real-time sound clock (`SA_AUDIO_CLOCK=real`, the play app's path; [design/sound.md](design/sound.md), "The ARM7's address space"); run it on the fast runner | `OK   sound-driver: Sand Hill on the real-time clock, 8 histories: no hung driver, key-ons to the end, 0 muted; most ARM7 instructions in 60 fields after the arrival / key-ons in the last 1,000 fields / far accesses: t0 W/K/F, ...`: in each, after the arrival in level 38, no two 60-field reports in a row of 4,000,000 or more ARM7 instructions (a hung driver runs 5.6 million and more), key-ons in the last 1,000 fields, no muted stream block in rtsim's windows after the arrival, and ARM7 accesses at 0x810000 and above after the arrival (a request the stage's bank lacks came and passed). On the fast runner: worst 1.6 to 2.2 million. Needs no recording; optional (not in the default list), but required for every change to the sound side, the ARM7 or the sound clock |
| `walk-fuzz` | the collision list walks' forged test (`SA_WALK_FUZZ=200000`) on the runner and, when set, on `FAST_REF_EXE`: forged lists through `gn_listc`, `gn_liste` and `g2_walk` against the interpreter ([design/natives.md](design/natives.md), "The list walks in closed form") | exit 0; `walk fuzz: 200000 cases per walk, mask 7 (built 7), plant 0`; `walk fuzz: 0 mismatches (0 needless declines, 0 RAM changes), 0 cells under 1000 in a mode`. Needs no recording; the only check of the walks' endings no recording reaches: run it after any change to those natives |
| `g5600-50` | the g5600 run in the game's 50 Hz mode (`SA_VIDEO=50`, exact mode): interpreter, recompiled, recompiled + `SA_AICA_THREAD=1` | 5,600 lines equal, `video: mode 50`; last `state 5599 EC6374AC B16B7FC8 BED1E604 pc 8C051794 ta A6D4E58A ex E811BB8B` (`G5600_50_LAST`). No reference file: the engines are compared with each other |
| `g5600-fast-50` | the same in fast mode (`SA_FAST=1 SA_VIDEO=50`; run it with the fast gates' `--exe`) | 5,600 lines equal, no watchdog line, `video: mode 50`; last `state 5599 E6477DC9 71E1514D 896D3029 pc 8C051794 ta CAB2DCD1 ex 77934DB1` (`G5600_FAST_50_LAST`) |
| `warp-script-50` | the warp-script session in fast mode and 50 Hz (`SA_FAST=1 SA_VIDEO=50`, the same script, 28,000 fields), recorded (`SA_FRAMELOG`), then replayed on both engines with the shadow check; the replays take the mode from the log's `video: mode 50` line | replay OK, 21 of 21 checkpoints, 18 pokes (0 bad), 4 arrivals (0 bad); shadow OK (40 lines); 28,000 state lines equal to the recording's on both engines, the last `state 27999 C9AEDA45 F6029502 413736FE pc 8C051794 ta 1FA2E13A ex FA9E4C5E` (`WARP_SCRIPT_50_LAST`) |

The fast gates, `lag-replay`, `walk-fuzz` and the 50 Hz gates are optional (not in the default list). `sound-driver`
is required for every change to the sound side, the ARM7 or the sound clock (CONTRIBUTING.md's table), and every gate
fails a run whose sound driver hangs: two 60-field reports in a row of 4 million or more ARM7 instructions after field
1,500 (`run()` in `tools/gates.sh`). The 50 Hz gates
are the check of the play app's Settings row "Video mode" ([design/video-timing.md](design/video-timing.md)): run them
after a change to the fast runtime, the natives or the video timing, since every recording and every other gate runs in
60 Hz. They are self-consistency checks: the engines (and a recording and its replays) agree with each other in
50 Hz, and the two `g5600` lines and `warp-script-50`'s last line are pinned, but no recorded play and no step-locked
comparison with the exact engine (`fast-replay`) runs in 50 Hz, and no person has played it; enough for an option that
is off by default. `lag-replay` is the check of any
change to the lag step (`source/core/fast/lagstep.c`, its hook in `fast.c`, the `lag:` lines of `replog.c`); with the
step off nothing of it runs (the play app arms it only when the player turns it on), so `g5600-fast` and the other fast
gates must not move. Its recording arms the step at field 500, as the play app does when the player turns it on, and
its replays arm it at 0; it pins the recording's last state line (`LAG_REPLAY_LAST` in `tools/gates.sh`) and its 358
lag pictures. **The yardstick** (`tools/yardstick.sh --exe
<fast runner>`) is a recording of the six slowest acts made by the warp bot (24,431 fields in fast mode): it records
once, then replays on both engines: 31/31 checkpoints, 28 pokes, 6 arrivals, card `23E53B21`. Because the bot makes it,
anyone can record it. On a console its replay ends 30/31: the checkpoint at field 7249 (Sky Deck act 3) differs in the
RAM column by the sign of one flushed zero, which the game cannot see ([design/sh4-fpu.md](design/sh4-fpu.md), "The
sign of a flushed zero"); every other checkpoint, poke and arrival matches.
**The follower yardstick** is the same route with Tails in all six acts (`SA_WARP_FOLLOWER=1 tools/yardstick.sh --exe
<fast runner> --out <another folder>`; the warp machine's follower setting, one more `poke:` line at field 1,320 and,
as the route differs from there, one more lives refill): 33/33 checkpoints, 30 pokes, 6 arrivals at the same fields,
card `23E53B21`. Without the switch the script records the plain yardstick, whose hash lines it must reproduce.
**The 50 Hz yardstick** is the same route recorded in the game's 50 Hz mode (`SA_VIDEO=50 tools/yardstick.sh --exe
<fast runner> --out <another folder>`; a 60 Hz recording does not replay in 50 Hz, and the replays take the mode from
the log): 34/34 checkpoints, 32 pokes, 6 arrivals (fields 3758, 7006, 10255, 13502, 16724, 20581), card `55347CC0`.

Other reference end states of the 5,600-field run: with `SA_VIDEO=50` the `g5600-50` row above; with `SA_VMU=fresh`
`state 5599 25FE5418 65329CD5 908C8B84 pc 8C63EF12 ta 507F3738 ex 21BA3BDC`. A reference line changes only with an
intended emulation change, and the change says which hash moved and why.

**The 5,600-field check by hand** (what `g5600` does; each run in its own folder, at most two at once):

```bash
tools/run_host.sh --build-only
X="$PWD/build/host/sarecomp-host.exe"
C=$(cygpath -m "$SA_CONTENT"); G=$(cygpath -m "$SA_GDI")
mkdir -p "$TEMP/g5600_i" && cd "$TEMP/g5600_i" && SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 \
    SA_STATELOG=1 SA_NO_RECOMP=1 "$X" "$C" "$G" 5600 | grep '^state ' > state.txt
# again without SA_NO_RECOMP, and with SA_AICA_THREAD=1; then cmp the three state.txt files
```

Clear inherited `SA_*` variables first (`gates.sh` does): a leftover `SA_VMU` or `SA_VIDEO` changes the result.

## Other checks

**`tests/run.sh`** builds and runs the checks that need no game data, one OK or FAIL line each (`tests/<name>_check.c`;
most also find faults planted in a copy of the code):

| Check | What it proves |
|---|---|
| `audio_limit` | the output gain and limiter |
| `ftrc` | the float-to-integer conversion against the interpreter's |
| `ta_strips` | the fused strip submit against the per-vertex path |
| `texpg` | the per-page texture signatures |
| `tex16` | 16-bit and mip-level texture decodes against an independent reference |
| `yuv_tex` | the movie texture path |
| `warp` | the warp machine on a fake RAM: the upgrades, the follower and Tails settings, a warp as another character with its time-outs, the doors and the entrance, sections through a field, the results reading; nothing written with no warp armed |
| `mpeg_avg` | the movie decoder's four-pixel averages, both modes |
| `mpeg_idct` | the story movies' IDCT (`plm_sa_idct_flt`) against a double-precision IDCT: IEEE 1180's ranges and every single coefficient |
| `settings` | the play app's settings file (`source/platform/3ds/settings.c` without its 3DS half): the key whitelist, the `# end` check, round trips, cut and junk files, the marks of this launch, Reset and the Bug-report recording row |
| `padlatch` | the buttons' latch and the pad ring's samples (`padlatch.h`): every press and release delivered, two fields at least, nothing invented or late; `padsample.c`'s merge on a model in the test |
| `lagpolicy` | the policy of Keep game speed (`lagstep.c` with `-DLAGSTEP_POLICY_ONLY`) on a simulated console: no flapping, the player's switch, a scene change |
| `sections` | the Menu's place names (`warp_targets.c`): stages in Menu order, sections numbered per character, the names outside the story, no internal act number |
| `njdraw`, `njcw`, `njlt` | the draw natives' second pass on forged states, each bit off against on: the strip submit's RAM sink, the clip walk's all-in runs, the lighting's clamp in integer |
| `ltclamp` | the clamp's conversion over every float pattern in four host FPU modes, and the batch's guard |
| `sceneskip` | the scene skip (`sceneskip.c`) and its replay (`replog.c`) on a fake RAM: the waits, the press rules, the restart frame, the player's own card, attract mode, the boot's movies, recorded skips replayed whole or refused whole |
| `aica_quiet` | the sound mixer's quiet modes 1-3 against mode 0 on forged channels: every output sample and the chip state equal ([design/sound.md](design/sound.md)) |
| `hudfit` | the bottom screen's guard (`pvr_hud.h`): every moved HUD element inside the 320x240 screen, unchanged when inside, scaled only when larger, the aspect kept |
| `froggy` | Froggy on Sand Hill's bottom screen (`froggy.c`): the decoder on a model made in the test and broken copies refused, the loader's refusals, the turn's arithmetic; with your disc image (`SA_GDI`) also the loader against the two hashes and pictures in `build/tests/froggy/`, else `SKIP` for that part |
| `arm7_decode` | the sound CPU's 24-bit address decode against a model at random addresses, and the sound driver's layer walk that hung in Sand Hill: it must end in sound RAM ([design/sound.md](design/sound.md), "The ARM7's address space") |

- **3DS builds:** both apps (`./build.sh` and `./build.sh --hwtest`) link under `source/platform/3ds/image_limit.ld`
  and every CIA passes `tools/packaging/ciainfo.py` and `ciacheck.py` ([BUILDING.md](BUILDING.md)).
- **On the console:** a hardware-test run of a recording must end with `hashes N/N bad 0` on its `end:` line
  ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)), with one known exception: the yardstick ends `hashes 30/31 bad 1`, its
  checkpoint at field 7249 differing by the sign of one flushed zero ([design/sh4-fpu.md](design/sh4-fpu.md)). `python -I tools/reports/hwlog.py <run> <run> ...` compares console,
  Azahar and PC runs field by field.
- **The draw order** (`tools/research/ta_sort_check.c`, `tsort_acc.c`; they need saved frames, which are game data):
  the radix sort against `qsort`, the cull and the grid repair, synthetic frames at every limit, a repair that blinks
  between consecutive renders, and the accuracy of each mode against the per-pixel reference.
- **Audio output:** `tools/research/audio_sim.c` replays a run's real samples and timing through the output controller.
- **The fast engine's gameplay check** ([FASTCHECK.md](FASTCHECK.md)): `tools/research/fastcheck.py` runs every
  gameplay segment of a recording in fast mode from the exact engine's state, input locked per controller poll, compares
  the game state after every logic step, and classes each difference from 0 (not visible) to 3 (must be fixed). It is
  host-only and needs a recording.

## Which checks a change needs

| Change | Checks |
|---|---|
| Emulation (core, recompiler, natives, AICA, timing, idle skip, memory) | the default gates (`g5600-fps60` and `fps60-replay` for any change to the core or `source/core/game/fps60.c`); `native-exits` and `native-selftest` when natives or the dispatcher change (`walk-fuzz` for `gn_listc`, `gn_liste` and `g2_walk`); per-field interpreter == recompiled on the recordings the change can reach; 3DS builds of both apps; an Azahar A/B for a speed claim |
| A new generated set | the default gates, the rounding check, the 3DS link, then the link order; an Azahar A/B for speed |
| The fast runtime, the fast set, links, `ta_defer`, the render job, the draw glue | the default gates (exact mode must not move) and `g5600-fast`, `fast-replay`, `fast-probe`, `lag-replay`, the yardstick; `movie-pace` when movies are touched; after a native change the boot line `links: ... verified`; 3DS builds of both apps; an Azahar run of the hardware test (hash checks, shots equal to the base) |
| Display only (bottom screen, HUD drawing, renderer output, audio output) | `g5600` (proves the state is untouched), a 3DS build, and a look: a screenshot from the app. No replay campaigns. A draw-order change also runs `ta_sort_check` and `tsort_acc` |
| PC tools, docs | their own checks; comments only: equal preprocessed source before and after |

Never skip a gate because it is slow; skip it only when the change cannot reach what it tests, and say so.

## Recordings

A recording is a session log with the RTC start, every controller change per field, checkpoints and the starting card
(in the app the log on with `record=1` and `audio_clock=emulated`: the Menu's Bug-report recording, or both lines
in `config.txt`; always in the hardware test; `SA_FRAMELOG=<dir>` on the PC). It replays only on builds with the same
emulated behaviour: an intended emulation change can make old recordings stop matching, which is not a bug (say so,
re-record, and keep the old build's runner for the old ones).

The gate recordings live in `build/trace/` and are not published (they are recordings of play, derived
from the game):

| Recording | What | Fields, checkpoints |
|---|---|---|
| `movie1_log.txt` | an unattended PC boot (no card, 60 Hz): boot movies, title, a demo cutscene and the Speed Highway demo | 15,000, 5 |
| `play3b_log.txt` | a recorded play session (not published), recorded on the 3DS by an exact-engine build: boot, Station Square, Chaos 0, Emerald Coast, a cutscene; 854 inputs, 4 card saves; the benchmark replay | 31,835, 10 (card `EFF7BCEE`) |
| `attract1_log.txt` | an unattended PC boot with no input: the boot movies and six attract cutscene and demo pairs | 78,000, 26 |
| the yardstick | `tools/yardstick.sh`: the warp bot through the six slowest acts, in fast mode, seeded | 24,431, 31 |

To make one: play the app with the log on and the Menu's Bug-report recording on (Settings, Log; or `record=1` and
`audio_clock=emulated` in `config.txt`, with the log on), or run the PC runner with `SA_FRAMELOG`; copy the log, replay
it on the PC with `SA_REPLAY=log.txt SA_NO_RENDER=1 SA_SCENELOG=map.txt` (the scene map feeds the benchmarks), and trace
it with `SA_NO_RECOMP=1 SA_TRACE_BLOCKS` for the generator.

A recording of either app is a fast-engine recording (its header has an `engine: fast <abi>` line). The PC runner
replays it only in fast mode (`replay: a fast build's recording (engine: fast N): fast mode`); it refuses it with
`SA_FAST=0`, from another engine ABI, and when it was made on the real-time sound clock (` sound=real` on the engine
line: the app's default without `audio_clock=emulated`). So the apps' recordings serve fast-mode runs and benchmarks
on the PC, but never the exact-mode gates (`replay`, `replay-pf`, `fps60-replay`): their recordings are exact-engine
recordings, made by the PC runner or by earlier exact builds. On the console a recording is replayed by the hardware
test and the benchmark build (`sdmc:/3ds/sarecomp/replay.txt`); the play app ignores `replay.txt`.

## Reading a desync

1. **Find the first differing field.** Run both engines with `SA_STATELOG=1` (the same inputs, RTC start and card) and
   compare the `state` lines. A replay's first `MISMATCH` gives a 3,000-field window; narrow it with `SA_STATELOG`.
2. **Read which hash moved.** Only `ta` or `ex`: the TA stream or registers, AICA, audio, not RAM. RAM: a store the game
   can see. ARAM only: the sound side. The PC first: control flow.
3. **Bisect the engine:** `SA_NO_NATIVE=1`, `SA_NO_IDLE_SKIP=1`, `SA_TA_SLOW=1`, `SA_GD_THREAD=0`, without
   `SA_AICA_THREAD`, and the `-DRECOMP_NO_CHAIN`, `-DNATIVE_TEST_EXITS`, `-DNATIVE_SELFTEST`, `-DIDLE_SKIP_TEST` builds.
4. **Look inside:** `SA_RAM_DUMPS=a,b,...` (main and sound RAM after those fields), `SA_WATCH="addr:size,..."` (every
   change of those variables with the PC and PR), `SA_CALLS="pc,..."` (function entries with r4-r6), `SA_TRAP=pc` (first
   arrivals with the 64 PCs before), `SA_PROF=1`, `python -I tools/recomp/sh4dis.py <ram.bin> <addr> <count>` (and
   `--xref <value>` for literal-pool references).
5. **If the interpreter and the recompiled code agree but the game is wrong,** the bug is in shared code: compare with
   independent ground truth (above).

## PC runner switches

`tools/run_host.sh N` builds and runs N fields; `source/platform/host/main.c` reads every switch, with a comment at its
`getenv`. An on/off switch is on for any value but `0`. The families:

| Switches | Do |
|---|---|
| `SA_NO_RECOMP=1`, `SA_NO_NATIVE=1`, `SA_NO_IDLE_SKIP=1`, `SA_NO_FUNCS=1` | engines off |
| `SA_STATELOG=1`, `SA_FRAMELOG=dir`, `SA_REPLAY=log` | state lines; a self-replaying log with `frames.csv`; a replay |
| `SA_RTC_BASE=2400000000`, `SA_PRESS_START40=1`, `SA_PRESS_START=1`, `SA_HOLD=mask` | fixed clock; START now and then (the 3DS benchmark's pattern); held buttons |
| `SA_VIDEO=50`, `SA_VMU=path\|fresh\|none`, `SA_FTZ=0`, `SA_AICA_THREAD=1`, `SA_GD_THREAD=0` | 50 Hz mode; the card; IEEE denormals (experiments only); the sound thread; no disc read-ahead |
| `SA_TRACE_BLOCKS=x.satb`, `SA_INTERP_DUMP=f`, `SA_IPROF_DIR=d`, `SA_BLKPROF` | traces; the interpreted-instruction dump for `tools/recomp/interp_report.py`; interpreted-PC profiles; block profiles |
| `SA_SCENELOG=map`, `SA_SCENELOG_RAW=f` | a scene map; the variables behind it |
| `SA_NO_RENDER=1`, `SA_DUMP_EVERY=N`, `SA_DUMP_FROM=F`, `SA_RENDER_SPARSE=1`, `SA_FULLBRIGHT=1` | no rendering; picture dumps; render only before dumps; a debug view |
| `SA_PVR_PICK=x,y`, `SA_PVR_DEBUG=N`, `SA_PVR_TRIS=1`, `SA_PVR_FOG=1`, `SA_PVR_PIXSORT=1`, `SA_PVR_SKIP_TSP`, `SA_PVR_SORT_SUM`, `SA_TEX_DUMP=1`, `SA_TALOG=path`, `SA_PVRHASH=path`, `SA_BATCH_STATS=1`, `SA_VRAMLOG=path[,every]` | renderer debugging: the triangles at a pixel, render state every N renders (with every triangle, with the fog table), the per-pixel reference order, one TSP word left out, the old sort key, texture dumps, what went to the TA per field, a hash per frame, draw-batch counts, VRAM writes |
| `SA_TSORT=0..3`, `SA_TLOCAL=0..2` | the translucent order and the local-pair pass (the 3DS keys `tsort`, `tlocal`) |
| `SA_TEXSTATS=1` (`_ONLY`, `_PAGES`, `_SHADOW`, `_THRESH`, `_TRACE`) | the 3DS texture cache replayed on the PC: hits, decodes, holds, mip use; only the statistics; the pre-pass threshold; unflagged VRAM writes; the hold threshold; one texture's uses |
| `SA_HUD_SPLIT=N` (`SA_HUD_AT`, `SA_HUD_FAST`, `SA_HUD_LIST`, `SA_HUD_FLAGS`, `SA_HUD_GAUGE`, `SA_HUD_NAME`), `SA_BOTTOM_BG=dir`, `SA_BOTTOM_DIM`, `SA_BOTTOM_GAME_BG=0`, `SA_BOTTOM_PROGRESS=0`, `SA_BOTTOM_NAMES=0`, `SA_BOTTOM_RINGS=0`, `SA_BOTTOM_FROGGY=0`, `SA_PROGRESS_LOG` | the host model of both 3DS screens (GAUGE, GAUGEMISS, OVERLAP lines) and the bottom screen's pieces, the game's menu picture included (`SA_BOTTOM_GAME_BG=0` turns it off; a `default.bg` in `SA_BOTTOM_BG` wins over it; DUMP lines end with `menu-picture tiles N title-quads N synthcol C race N`; `SA_HUD_FLAGS=1` adds a FLAGS line per render to compare two builds' tags; [design/rendering.md](design/rendering.md), "Bottom-screen HUD") |
| `SA_FPS60=0\|1\|2`, `SA_FPS60_WANT="F:30;F:60;..."`, `SA_FPS60_FROM=F`, `SA_FPS60_NOFIX=1`, `SA_FPS60_TRACE`, `SA_FPS60_SITES=F` | the 60 fps option: the mode, scripted wishes, the start field, effect fixes off, a trace, the effect-fix sites' code |
| `SA_WAV=out.wav`, `SA_WAV_INDEX=f`, `SA_NO_MIX=1`, `SA_AICA_DBG=f` (`_FROM`, `_TO`, `_SH4`, `_PCM`, `_REGS`; a `-DAICA_DEBUG` runner), `SA_AICA_PEAKS=f`, `SA_STREAMCHECK=1` | the mix; per-key-on and per-slot levels in a window of samples; mix peaks; the streamed-sound check |
| `SA_WARP=lv,act,char`, `SA_BOT_LIVES=1`, `SA_BOT_FRAMES`, `SA_BOT_SEED`, `SA_BOT_SHOTS`, `SA_WARP_SCRIPT=...`, `SA_WARP_SHADOW=1`, `SA_WARP_LIVES=0`, `SA_WARP_UPGRADES=0\|1\|2`, `SA_WARP_FOLLOWER=1`, `SA_WARP_TAILS=0` | the warp bot; the warp machine's scripted sessions (`SA_WARP_UPGRADES=2`: the play app's upgrades, from the first warp on) and their replay check; the follower setting for script and bot sessions (event flag 0x48 at the first level start: Tails follows Sonic in every act the game gives him, [design/warp-machine.md](design/warp-machine.md); never in the play app); the tails setting off for script and bot sessions (the game's "no follower now" word at every level start while Sonic plays; a replay ignores it) |
| `SA_LAGSTEP=0\|1\|2\|3`, `SA_LAGSTEP_FROM=F`, `SA_LAGSTEP_WANT="F:1;F:0;..."`, `SA_LAGSTEP_SIM=p`, `SA_LAG_TRACE=1` | the lag step ([design/lag-step.md](design/lag-step.md)), fast mode from the first field: the mode (`SA_LAGSTEP_FROM`: armed before field F, as the play app arms it when the player turns it on; not in a replay, which arms at 0) (1 always, 2 selective, 3 behind; a replay runs in its log's `lag: mode`, which `SA_LAGSTEP` overrides, and refuses a recording of another step); scripted wishes for modes 2 and 3 (the gate `lag-replay`); the 3DS policy on simulated work, a field's SH-4 instructions over 940,000 taking 100/p of a field (deterministic: a late picture on a fast PC; `lagpol:` lines); a `lagtrace:` line per gameplay field in any mode (instructions, renders, the frame total, the countdown C, the body index, the step counts, the AICA key-ons and bulk DMAs so far) |
| `SA_FAST=1`, `SA_FAST_FROM=f`, `SA_FAST_FROM_E=n`, `SA_FAST_WATCHDOG_MS=ms`, `SA_FAST_MOVIE=off`, `SA_AUDIO_CLOCK=real`, `SA_RTSIM_THREAD=1` | the fast runtime ([design/fast-runtime.md](design/fast-runtime.md) section 2) and the real-time sound clock, simulated |
| `SA_MOVIE_NATIVE=game\|shadow\|sync\|ahead\|deferred`, `SA_MOVIELOG=path`, `SA_MOVIE_BENCH=1` (`_ALL`) | native movie decoding (shadow compares every picture with the game's decoder); a per-field movie log for `tools/reports/movie_pace.py`; the decoder's speed on the disc's movies, then exit |
| `SA_TA_DEFER=1\|2`, `SA_TA_PLD`, `SA_AICA_BULK=0`, `SA_NO_FUSED=1`, `SA_TA_SLOW=1`, `SA_RJ_CHECK=1\|2`, `SA_DRAWGLUE=0`, `SA_DRAWGLUE_STATS=1` | the fast engine's speed switches and their host proofs; fused strips off; the old TA path |
| `SA_WALKCF=mask`, `SA_WALK_ORACLE=1`, `SA_WALK_FUZZ=n` (`SA_WALK_SEED`), `SA_WALK_PLANT=k` | the collision list walks in closed form (the 3DS key `walkcf`; [design/natives.md](design/natives.md), "The list walks in closed form"): which walks (0 none); the interpreter beside every answer, bounded by the slice, the whole CPU compared (one `walk oracle:` line a walk: compares, mismatches, declines checked); n forged searches per walk through the natives against the interpreter in both rounding modes, then exit (`walk fuzz` lines); a planted fault (1 the fit test skipped, 2 a snapshot word wrong, 3 the cost one too high) that both instruments must report: never in a gate. `SA_GAME_NATIVE_STATS=1` adds the `walkcf` counters (runs, answers and declines per walk and entry) and the `walk cell <walk> <entry> <ending> <m class>: N` lines (answers per cell) |
| `SA_LOST_STOP=1`, `SA_POKE16=F:ADDR=V,...` | the game's CPU lost in empty memory (core `sh4.h` `cpu_lost_field`: a field that met at least 256 illegal instructions outside main RAM): every run logs a `cpu: frame F: lost` line for such a field and ends with `cpu: lost fields N, illegal instructions outside main RAM M` (0 and 0 in every gate's run); `SA_LOST_STOP=1` ends the run there, as the play app stops; `SA_POKE16` (test only) writes a u16 into main RAM at boundary F, e.g. `11000:8C7492F6=5` with the crawl's script to plant a fault once seen on a console |
| `SA_DN_STATS=file` | the draw natives' and the collision list walks' counters per act of the yardstick, written at exit (`source/platform/host/dnstats.h`; host only) |
| `SA_NJ_DRAW=mask`, `SA_NJ_CHECK=1` (`SA_NJ_FIRST=n`, `SA_NJ_EVERY=n`) | the draw natives' second pass (the 3DS key `njdraw`; 0: the first pass); its self-check: sampled runs of the strip submit's RAM sink and of the clip walk's all-in runs (the first 256, then every 64th, each counted apart) and of the lighting's batches with the clamp in integer run again in the interpreter from a snapshot of the CPU, the store queues, QACR and all 16 MB, everything compared (the walk's vertices as the interpreter's store-queue flushes would send them); `selftest nj_txram ... fails 0`, `selftest nj_cwrun ... fails 0` and `selftest nj_light ... fails 0` at exit (`platform/host/njcheck.h`). Their forged tests are `tests/run.sh njdraw njcw njlt`; `tests/run.sh ltclamp` sweeps the clamp over every float |
| `SA_LINKS_LIST=file`, `SA_LOOKUP_PROBE`, `SA_FRONTLOG=f`, `SA_RL_CHECK` | the links' failed targets (for the nolink list); lookups nobody asked for; the front cache per field; the return links' check |
| `SA_SPAN_PROBE=N`, `SA_SPAN_NOMAP=1` | the console's `wpk:` query (`recomp_span_kind`) at every N-th boundary of a script, bot or replay session, over every 64-byte stretch with table rows: the state the lookups read must not change (`span probe: ... state unchanged` at the end, with the kinds and the work a stretch), and the run's state and hash lines must equal a run without it; `SA_SPAN_NOMAP=1` ignores the set's row-kind map ([CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The kind of the sampled code") |
| `SA_STEPHASH=log`, `SA_STEPLOCK=ref`, `SA_STEPX=...`, `SA_WRITERS=f`, `SA_IRQ_SYNC=1`, `SA_CENSUS=dir` (a `tools/research/census_build.sh` runner) | research, logging only: the step hash and its locked replays ([design/step-hash.md](design/step-hash.md)), the gameplay check's page hashes, the writer census, the interrupt-timing study ([design/step-hash.md](design/step-hash.md) section 7), the census of where the interpreter spends its time ([design/native-sets.md](design/native-sets.md)) |
| `SA_WATCH`, `SA_CALLS` (`SA_CALLS_MAX`), `SA_TRAP`, `SA_RAM_DUMP(S)`, `SA_PROF=1`, `SA_PROF_FROM=F`, `SA_TIMING=1` | debugging (above); the PC profile from field F; host timing |
| `SA_CODE_WRITES=1`, `SA_INTERP_PROF=1`, `SA_AICA_ACCESS=1`, `SA_ARM7_READS=1`, `SA_ARM7_PCS=f`, `SA_GD_STATS=N`, `SA_GD_LOG_MAX=N`, `SA_IDLE_LOG=f` | histograms at exit: stores into code, interpreted PCs, AICA register accesses, the ARM7's reads and executed words (for `tools/recomp/arm7gen.py`); disc-read statistics and how many `gd:` lines; idle-skip events |

A scripted pause and Quit to the title for host tests: add `SA_WARP_SCRIPT="9000:btn 8,4;9100:btn 20,4;9140:btn
20,4;9300:btn 4,6;9500:btn 8,6"` to the g5600 boot; it reaches the title (game mode `0xA`) at field 9506.
