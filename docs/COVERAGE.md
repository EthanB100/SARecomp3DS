# Coverage without playing

The recompiler translates only blocks that a trace has seen. Everything else runs in the interpreter: correct, but five
to ten times slower on the 3DS. Two tools find the game's code without anyone playing it:

1. the warp bot, which takes the game to any level, act and character on the PC runner and moves the player, recording
   a dynamic trace;
2. static discovery, which analyses every program file on the disc and writes count-0 records for every block it
   finds.

Both write the usual trace format: `SATB`, a u32 count, then records of {u32 pc, u32 FNV-1a hash of the first 64 code
bytes, u32 run count, 256 code bytes}. Traces go to `build/trace/` and are never committed: they hold game code.
`tools/make_set.sh` makes them and the generated set from them ([BUILDING.md](BUILDING.md)).

What no bot reaches (bosses fought to the end, story events, goals) comes from real play: replay a recording on the PC
runner with `SA_TRACE_BLOCKS` and add its trace like the bot's.

Correctness never depends on coverage. Blocks are hash-checked at run time, so a false positive costs only code size
and a miss costs only speed.

## The warp bot

| Variable | Meaning |
|---|---|
| `SA_WARP=lv,act,char` | one target, such as `5,2,3`: Red Mountain act 2 as Knuckles |
| `SA_WARP=char:lv,act;lv,act;...` | a chain of targets for one character. `s` as the first target is the story's own first level; `lv,act@N` gives that target N bot frames |
| `SA_BOT_FRAMES=N` | bot frames per target (default 3000) |
| `SA_BOT_SEED=n` | seed of the bot's inputs (default 1) |
| `SA_BOT_LIVES=1` | infinite lives, so a chain survives a GAME OVER |
| `SA_BOT_SHOTS=n` | n picture dumps per target |
| `SA_INTERP_BOT_ONLY=1` | with `SA_INTERP_DUMP`, count only the bot's windows |

Characters: Sonic 0, Tails 2, Knuckles 3, Amy 5, Gamma 6, Big 7. Levels follow the SADX numbering (names in
`source/core/game/scene.c`): 1 to 12 the action stages, 15 to 25 the bosses, 26 to 34 the adventure fields, 35 to 38
the sub-games, 39 to 42 the Chao areas.

```
SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_NO_RECOMP=1 SA_STATELOG=1 \
SA_TRACE_BLOCKS=k.satb SA_SCENELOG=scenes.txt SA_BOT_LIVES=1 \
SA_WARP="3:5,2;7,1" sarecomp-host.exe <content> <gdi> 1000000
```

With `SA_TRACE_BLOCKS` the runner also writes `<trace>.first.txt`, the field each block was first entered.

How it works: the bot boots with the `SA_PRESS_START40` pattern, writes the character just as the story starts so that
character's story loads, then asks the warp machine (`source/core/game/warp.c`) for each target. The warp machine
redirects the game's own next level change, or makes the request itself after 30 fields of free play, the way the
game's own level-change function does. Only variables the game's API writes are touched, between fields, so warp runs
are as deterministic as any other: the interpreter and the generated code match field for field. The bot's inputs
are a function of the seed, the target and the field: running, jumping, the camera, and each character's moves.

A target counts as reached when its level runs with control on. One not reached within 4,800 fields fails and the
chain goes on; after 9,000 fields without free play the chain ends. The log has `warpbot: target i reached ...`,
`warpbot: target i end ...` with the interpreted share, and a `warpbot: summary:` line.

The warp machine is the same one the app's Warp menu and the scripted sessions (`SA_WARP_SCRIPT`) use, so a bot run
with `SA_FRAMELOG` replays like a played session. The game state it reads is in `source/core/game/sawarp.h`.

## Static discovery

```
python -I tools/recomp/sh4static.py run --gdi <game.gdi> --work <scratch dir> --out <dir> \
    [--traces build/trace/*.satb ...] [--content <content dir>] [--manifest <manifest.csv>]
python -I tools/recomp/sh4static.py holdout --work <scratch dir> --base <traces...> --new <traces...>
```

`run` reads the main program from the content folder and the overlays from the disc's data track, decompressed into
`<work>/files`; nothing game-derived is stored in the repository. `--traces` names traces to learn an opcode model from
and to leave out of the output; it doesn't generate tables.

Overlays load without relocation, at fixed slots:

| Slot | Images |
|---|---|
| `8C010000` | 1ST_READ (the main program and the Katana libraries) |
| `0C900000` | stages, bosses, fields, sub-games, the Chao main module and small menus |
| `0C920000` | ADV0100, ADV0130 |
| `0CB00000` | TIKAL_PROG |
| `0CB80000` | the events `EV*.PRS`, the Chao gardens and race |
| `8CEB0000` | MOVIE.BIN |
| `8C00F000` | the exception vectors |

Discovery runs a recursive descent from each image's entries through branches, calls and switch tables, then accepts
pointer candidates that a trial descent finds plausible: no invalid or privileged opcode, no run into known data, and
a good score under the opcode model.

The output is one count-0 trace per group, in priority order: `static_main`, `static_stages`, `static_fields`,
`static_bosses`, `static_subgames`, `static_menus`, `static_chao`, `static_events`. Records already in `--traces` are
left out. Within a file, records are ordered by call-graph distance from traced code, so a size budget can take a
prefix. `<work>/report.txt` holds the checks; `holdout` measures how much of a new trace the static records cover.

Checked against played traces, the static records covered over 99.9% of the instructions the warp traces added, and
found no instruction in 1ST_READ's data region.

## The coverage matrix

`tools/recomp/covrun.py` runs many bot chains and reports per target:

```
python -I tools/recomp/covrun.py matrix --exe <host runner> --runs <dir> --chains <file> \
    --kind trace|today|probe --content <content dir> --gdi <game.gdi> [--jobs 2] [--locks <dir>]
python -I tools/recomp/covrun.py report --runs <dir> --chains <file> --base <traces...> \
    --csv-runs runs.csv --csv-targets targets.csv [--statelogs <dir>]
```

A chains file has one chain per line: `name|char|targets|seed|bot frames`. `tools/recomp/chains.txt` covers every
story target of the six characters; `tools/recomp/chains-quick.txt` holds the `bot` gate's three chains. The kinds:

- `trace`: the interpreter with `SA_TRACE_BLOCKS`, which is also the per-field reference;
- `today`: the generated code built into the runner, with each target's interpreted share, compared field by field
  with the trace run;
- `probe`: a quick look at which targets work.

`report` marks a target ok when the bot and the scene log both put the player on it for at least 90% of its window.
`--locks` makes runs share two emulator slots with other users.

`matrix` skips the chains that are finished (`exit 0` in the run's `done.txt`), so the same command goes on where it
stopped. One Ctrl+C ends it with its runners at once (exit code 130). A runner that ends badly and a chain that cannot be
played do not stop the others; the last line names them, with exit code 3 for the first and 1 for the second. A chain whose
game was lost (it went where the 3DS would end it, [TESTING.md](TESTING.md), "Running the gates") has ended badly too: its
trace has a hole from there on. `make_set.sh` leaves such a trace out of the set and plays the chain again.

`tools/recomp/satbtool.py` merges traces (`merge`), shows what one adds to a base (`diff`), counts (`stats`) and writes
the dynamic rows of the manifest (`manifest`).

## The manifest

`manifest.csv` has one row per trace file: `file,kind,group,priority,records,insns,notes`. `kind` is `dyn` (bot or
played traces) or `static`. `insns` counts the distinct instructions the file covers; static rows also estimate the
threaded code size. Static groups get priorities 1 to 8 in the order above, so a budget can take a prefix.

## Results

With one seed and 3,000 bot frames per stage or boss (800 per field act and character), the matrix reached 232 of 264
targets fully. The rest were partial (the player walked into a neighbouring act), ran without geometry, stayed in a
boss intro, or failed: Sonic in Hedgehog Hammer, Tails in Emerald Coast act 1, Gamma in the Egg Carrier's inside act 5.
With the tables built from those traces, the median target ran 0.42% of its instructions in the interpreter; the
highest were Sonic in Final Egg act 2 (9%) and Sky Deck (5 to 8%).

Static discovery of all events adds about 14.7 MB of threaded code, which doesn't fit the 3DS budget; the events the
story starts and bosses run are covered by the dynamic traces.
