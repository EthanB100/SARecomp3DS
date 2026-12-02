# The fast engine's gameplay check

The fast engine keeps the game's maths bit-exact and relaxes only timing, so its state can drift from the exact
engine's in ways a player never sees. `tools/research/fastcheck.py` finds every such difference in a recording, traces
it to a variable and a writer, and judges whether it matters. It runs on the PC only, needs a recording, and is not one
of the gates; the fast gates (`g5600-fast`, `fast-replay`, [TESTING.md](TESTING.md)) check each change.

The step hash it builds on is described in [design/step-hash.md](design/step-hash.md).

## 1. Classes

Each gameplay segment of the recording is run in the engine under test from the exact engine's own state at the
segment start, with the same input per controller poll. The game state is compared after every logic step (an "E
point"), and every difference gets a class:

| Class | What differs | Verdict |
|---|---|---|
| 0 | masked or library state, clock copies, field counters, timer stamps, debug meters, dead stack, free heap | not visible |
| 1 | a cosmetic phase off by at most 2 steps, confined | not visible; confirmed on pictures |
| 2 | an event, sound, camera move or animation starts or ends up to 2 steps early or late, same outcome after | judged on pictures |
| 3 | an outcome (position, hit, ring, score, path, spawn, flag, random number), input applied to another state, a changed step sequence, judder, an audible click, repeat or gap | visible: must be fixed |

The script is conservative: what it can't prove harmless is class 3.

## 2. The runs

All on the PC runner, at most two at a time. Every output is game-derived and stays outside the repository.

| Run | What |
|---|---|
| r1 | the reference: the exact runner on the recording, with the step log and the scene map |
| r2 | one per gameplay segment: the exact engine up to the segment, the engine under test from there, input locked to r1 |
| r3 | free play: the engine under test from boot, re-anchored at each segment start |
| r5 | the attract demos, no lock |

Engines (`--engine`): `exact`, `exact-interp` (must be silent), `u1` (the interrupt-timing study's mode, the default),
`fast` and `fast-line` (the fast runtime with the per-field and the per-line sound pass). To check the fast runtime,
pass `--engine fast`. Use a runner built from the exact tables (`build/host/sarecomp-host.exe`): a runner linked with
the fast set refuses to switch to fast mode inside a field.

## 3. What is compared

At every pair of E points:

| Check | Catches |
|---|---|
| the masked state per 1 KiB page, benign words zeroed | any difference in game memory |
| the benign words (clock copies) by value | class 0 items |
| the live stack and the main loop's press accumulator | input applied to another state |
| the TA stream between E points | geometry the masks hide |
| fields each picture stays on screen | judder |
| where each field ends | a field ending inside a logic step |
| the step sequence | control flow |
| the audio, in 4-field windows, flagged below 0.99 correlation | clicks, repeats, gaps (`--audio`) |

Triage of each first difference:

1. Both runs again with a state dump at that E point.
2. The differing words, named from `sa_vars.h`, `scene.h` and `fps60.h` (and a function map with `--funcs`).
3. Both runs again with `SA_WATCH` on those words and the interpreter from just before the segment: the first write
   that differs, with its PC, old and new value.
4. A cause: input, a clock read, the same write from other inputs, another step, another writer.
5. The spread, from the page diffs: transient, confined, or spreading into players, objects, flags or level state.

Triage also renders side-by-side pictures (exact, test, differing pixels in red) around each first difference.

## 4. Runner switches

The script drives these; they live in `source/platform/host/stepx.c` and all need `SA_STEPHASH`.

| Switch | Does |
|---|---|
| `SA_STEPX=path` | the extended step log and `path.pages` |
| `SA_STEPX_PAGES`, `SA_STEPX_WMASK` | which E points write page records; the benign words |
| `SA_STEPLOCK_POLLS`, `SA_STEPLOCK_ANCHORS` | lock input by poll index; re-anchor the lock at a game state |
| `SA_STEPSHOT=n,...`, `SA_STEPSHOT_DIR` | pictures at those E points |
| `SA_STEPX_U1_AT`, `SA_STEPX_INTERP_AT` | switch to the study's mode or the interpreter at an E point |
| `SA_STEPX_POKE` | test only: plant a difference |
| `SA_STEPX_MARK=a-b` | print markers at those E points |

The log has `X` lines per E point, `M` lines per controller poll and `F field pc pr sof1 rend e` lines per field.

## 5. Use

```
python -I tools/research/fastcheck.py check play3b --engine fast --runs r1,r2,r3 --audio --out <dir>
python -I tools/research/fastcheck.py report play3b --engine fast --out <dir>
python -I tools/research/fastcheck.py selftest --out <dir>
```

The other commands are the steps of `check`: `segments`, `run`, `compare`, `triage`, `pictures`, `passes` (both sound
passes). `python tools/research/fastcheck.py` with no command lists the options. Pass the same `--frames` to every
command of one check.

`check` and `report` exit 1 when the report has a class-3 item, 0 when it has none, 2 on a usage error. `selftest` runs
a long segment with the exact interpreter as the engine under test: the first part must be silent, and two planted
pokes must come out as class 0 and class 3.
