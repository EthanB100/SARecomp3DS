# The fast engine's gameplay check

Host only, logging only, off by default. The step hash it builds on, and the interrupt-timing study whose research
mode is its default engine: [design/step-hash.md](design/step-hash.md).

## Status

- **What it shows.** `tools/research/fastcheck.py` and `source/platform/host/stepx.c` are host-only, logging-only and
  off by default; the check is not part of `tools/gates.sh` and cannot run on the console. On a recorded session's six
  gameplay segments the game state was equal apart from the benign regions (the step-hash mask), and the presentation
  was the same ([design/fast-runtime.md](design/fast-runtime.md)). In the Chaos 0 segment the report had 19 "class 3"
  rows, all of them "fields per E point differ": a false positive of that rule for a runtime that has no CPU time.
- **Which engine.** Its default engine `u1` is the interrupt-timing study's mode
  ([design/step-hash.md](design/step-hash.md) section 7); pass `--engine fast` (or `--engine fast-line`) to check the
  fast runtime, with the switches `SA_FAST=1`, `SA_FAST_FROM_E={E}` and `SA_FAST_AICA=line` (the table `ENGINES` in the
  script). It has not been run on the current generated set; the fast hash gates (`g5600-fast`, `fast-replay`) check
  every change instead.
- **It runs on a runner with the exact tables.** The `fast` engine's r2 runs switch to fast mode inside a field
  (`SA_FAST_FROM_E`), and a runner that links the untimed set refuses that switch
  ([design/fast-generated-set.md](design/fast-generated-set.md) section 2). The default `--exe` is
  `build/host/sarecomp-host.exe`, which `tools/run_host.sh` builds from the exact tables (a runner with an untimed set
  goes to `build/host-fast/` instead). The untimed set is compared with the exact tables by the hash gates and by a
  replay instead ([design/fast-generated-set.md](design/fast-generated-set.md) section 5).

## 1. What it answers

The fast engine (the 3DS apps) keeps the game's maths bit-exact and relaxes timing. The rule:
gameplay differences must not be noticeable. The check runs every gameplay segment of a recording in the test mode,
starting from the exact engine's own state at the segment start, with the same input per controller poll, and compares
the game state after every logic step. Every difference is traced to bytes, a variable, a writer and a cause, then
classed:

| Class | What differs | Verdict |
|---|---|---|
| 0 | masked or library state, clock copies, field counters, TMU stamps, debug meters, dead stack and free heap | not visible |
| 1 | a cosmetic phase off by at most 2 steps, confined | not visible; confirmed on pictures |
| 2 | an event, sound, camera move or animation starts or ends at most 2 steps earlier or later, the same outcome afterwards | judged on pictures first |
| 3 | an outcome (position, hit, ring, score, path, spawn, flag, RNG), input on another state (the pad, or GameFrame's accumulator of press bits), a step sequence change, judder, an audible click, repeat or gap, fields per step in gameplay | visible: must be fixed |

`tools/research/fastcheck.py` applies it automatically and conservatively: what it cannot prove harmless is class 3.

## 2. The runs

All on the host runner, at most two at a time (`--slots`), below-normal priority; every output is game-derived and
stays outside the repository.

| Run | What | How |
|---|---|---|
| r1 | the reference | the exact recompiled runner on the recording, with the step log, the extended log, the scene map (and the audio with `--audio`) |
| r2 | the main detector, one per gameplay segment | the exact engine to the segment's first E point, the test mode from there (`--engine`), input locked per controller poll to r1; compared to the segment's end plus `--post` E points (300). Every difference was born in test-mode gameplay |
| r3 | free play | the test mode from boot, locked per poll and re-anchored at every segment start by game state; entry differences and whether they spread. The overlay slots are left out here only (other leftovers in free memory) |
| r5 | the demos | attract1/movie1 (input from the disc): the test mode from boot, no lock, anchored by state |

Engines (`--engine`): `exact` (recompiled), `exact-interp` (the exact interpreter from the segment on: must be silent),
`u1` (the U1 research mode from the segment on: the development stand-in), `fast` and `fast-line` (the fast runtime:
the per-field sound and the per-line sound, the two sound passes; the switch names are now fixed: `SA_FAST=1`,
`SA_FAST_FROM_E={E}` for r2 and `SA_FAST_AICA=line` for `fast-line`; `--engine-env`/`--free-env` still add or override).

## 3. What is compared at every paired E point

| Check | Source | What it catches |
|---|---|---|
| the masked state with the benign words zeroed (`W`), per 1 KiB page | `SA_STEPX` X lines and `.pages` | all in-mask regions, the `ovl_*` slots included; per page, so one benign word does not blind a region |
| the benign words by value (the RTC copies 8C6B67A0 and 8C7A7F30) | X `bw` | the benign words: reported as class 0 |
| the live stack with GameFrame's accumulator zeroed; the accumulator by value | X `SK`, `acc` | step-hash.md 6.4 |
| the TA stream between the E points | X `ta` (`dc_ta_ep_take`) | geometry the masks hide (native draw batches) |
| STARTRENDERs between the E points | X `rend` | the render-done order (information) |
| the display: fields each picture stays on screen, in order | F lines (`FB_R_SOF1` after each field) | judder |
| fields per E point | F lines | presentation; class 3 for the fast engines (a fast field ends only at a wait) |
| field ends outside the frame, step and render waits inside gameplay | F lines (`pc`, `pr`) | a field ending inside a step (the game's lag-compensation step could fire: GameFrame adds a step when TMU1 says the frame overran, [design/step-hash.md](design/step-hash.md) section 7) |
| the pad and the main loop's registers | E lines | input applied to another state |
| the audio: 4-field windows, best normalised cross-correlation within 2 fields of shift, flagged below 0.99 or sound against silence | `--audio` (`SA_WAV`, `SA_WAV_INDEX`) | clicks, repeats or gaps in the sound |
| the step sequence (wait and step total per pair) | E lines | a break inside gameplay is class 3 |

Triage of each first difference (`triage`): both runs again with `SA_STEPHASH_DUMP` at that E
point, the differing masked words with their names (a table from `sa_vars.h`, `scene.h` and `fps60.h`; the
census function map with `--funcs`), then both runs again with `SA_WATCH` on the first words and `SA_STEPX_MARK`, the
interpreter from just before the segment (`SA_STEPX_INTERP_AT`): the first write that differs (E point, PC, PR, old,
new) and a cause (input, a clock read, the same write from other inputs, another step, another writer). Step 5, the
spread, comes from the page diffs: transient, confined, or spreading into players, objects, tasks, flags or level
state.

Pictures (made by `triage` in its first pass of reruns; `pictures` redraws them): both runs again with
`SA_STEPSHOT` (the first STARTRENDER after the listed E points, rendered with `pvr_soft`): one pair every 150 steps,
every first divergence with the 10 steps on either side; side-by-side PNGs (exact | test | differing pixels in red) and
one contact sheet per segment.

## 4. Runner switches (`source/platform/host/stepx.c`; all need `SA_STEPHASH`)

| Switch | Does |
|---|---|
| `SA_STEPX=path` | the extended step log (format below) and `path.pages` |
| `SA_STEPX_PAGES=all\|0\|a-b,...` | which E points write page records (ranges: a full snapshot at the first of each) |
| `SA_STEPX_WMASK=addr:size,...\|none` | the benign words (default `8C6B67A0:8,8C7A7F30:4`) |
| `SA_STEPLOCK_POLLS=ref stepx log` | with `SA_STEPLOCK`: the lock by poll index: poll k after E point n returns the reference's poll k after its E point n + d (its last one if it had fewer) |
| `SA_STEPLOCK_ANCHORS=refE:mode:lv:act:ls:ev:ctrl:p1[:k];...` | re-anchor the lock (and d) at the k-th entry into that state (an E point with it after one without it) since the previous anchor: that E point is the reference's refE. fastcheck counts k in r1 (play3b's Chaos 0 state appears for one E point in the boss intro, E5098, before the fight, E5400: k = 2); without `SA_STEPLOCK` only d moves (r5) |
| `SA_STEPSHOT=n,...`, `SA_STEPSHOT_DIR=dir` | pictures at those E points (the reference's numbering) |
| `SA_STEPX_U1_AT=n` | the U1 research mode and the interpreter from E point n (the slice ends there, so reruns switch at the same instruction) |
| `SA_STEPX_INTERP_AT=n` | the exact interpreter from E point n (for `SA_WATCH`) |
| `SA_STEPX_POKE=n:addr:size:value,...` | test only: a planted divergence right after E point n |
| `SA_STEPX_MARK=a-b` | `mark: E n field f d` on stdout at those E points |

Core hooks (host only, `#ifndef __3DS__`, nothing runs while they are unset): `g_stephash_ext` (stephash.c, called at
every E point), `stephash_steplock_shift` (the lock's index offset, 0 by default), `g_maple_pad_hook` (dc_hw.c, each
GET_CONDITION's pad), `dc_ta_ep_take` (dc_hw.c, the TA stream hash restarted per E point, while `g_state_extra`).

The log (`# stepx 1`):
- `X n field.line pc mode lv act ls ev ctrl p1 demo C ta rend W SK acc bw d` per E point;
- `M e k pad [L|l]` per controller poll (e: E points so far; L locked, l the reference's last poll at that E point);
- `F field pc pr sof1 rend e` after each field.

`path.pages`: `SXPG`, version 1, 16384 pages, base 8C000000, 1024; per E point `n`, `count` (bit 31: full snapshot),
then `count` pairs (page, hash).

## 5. Use

```
python -I tools/research/fastcheck.py segments play3b --out <dir>        # the gameplay segments of a recording (needs its r1 run, else the scene map only)
python -I tools/research/fastcheck.py run play3b --runs r1,r2 --engine u1 --segs 0 --frames 11400 --audio --out <dir>
python -I tools/research/fastcheck.py compare play3b --engine u1 --frames 11400 --out <dir>
python -I tools/research/fastcheck.py triage play3b --engine u1 --frames 11400 --out <dir>     # with the pictures
python -I tools/research/fastcheck.py report play3b --engine u1 --frames 11400 --out <dir>   # <dir>/play3b/report_u1.md
python -I tools/research/fastcheck.py check play3b --engine fast --runs r1,r2,r3 --audio --out <dir>   # all of it
python -I tools/research/fastcheck.py passes play3b --engine fast --line-engine fast-line --out <dir>     # the two sound passes
python -I tools/research/fastcheck.py selftest --out <dir>
```

Other options (`python tools/research/fastcheck.py` with no command prints them all): `--exe` (the runner; default the
main checkout's `build/host/sarecomp-host.exe`), `--post N` (E points compared after a segment's end in r2, default
300), `--slots N` (emulator processes at once, 1 or 2, default 2), `--funcs PATH` (the census function map, to name
writer functions), `--trace DIR`, `--max-triage N` (default 3), `--log`/`--scenes` (another recording), `--line-engine`
(the sound-per-line side of `passes`, default `fast-line`). Environment: `FASTCHECK_OUT` (the default output folder),
`FASTCHECK_PRIORITY=normal` (the runs at normal priority; below-normal ones can get as little as 1.4% of the CPU on a
busy PC). Exit codes: `check` and `report` return 1 when the report has a class-3 item and 0 when it has none; `run`,
`compare`, `triage` and `pictures` return 0; 2 means a usage error (no recording, an unknown engine, no command).
`pictures REC` redraws the side-by-side pictures that `triage` makes.

`--frames` is part of r1's identity: pass the same value to every command of one check. Reruns are grouped: the
triage reruns r1 and each r2 run once with RAM dumps and the shots, then once with `SA_WATCH`; a run whose
environment did not change is not run again.

`selftest` runs r1 and one r2 run of a long gameplay segment (play3b's Chaos 0 fight) with the exact interpreter from
the segment's start, split in two for the check: the first 700 E points must be silent (exact interpreter against
exact recompiled, through the lock by poll index); in the rest, a 10-E-point poke of the save's RTC stamp must be found
one E point later as a benign word only (class 0), and a poke of the lives counter one E point later, persistent,
named `lives` by the triage, written in the test run only, class 3.
