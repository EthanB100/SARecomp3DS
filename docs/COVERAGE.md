# Coverage: block traces without playing

The results section below was measured on 2026-10-20 with PAL v1.003; the tools are described as they are. The warp
bot (`SA_WARP`, `source/platform/host/warpbot.c`) shares the warp machine (`source/core/game/warp.c`) with the app's
Menu. The traces (`warp_*.satb`, `static_*.satb`, `manifest.csv`) are in `build/trace/` (not in git: they hold game
code). Tables are generated from the manifest by `tools/regen_tables.sh`, never from a `build/trace/*.satb` glob
(BUILDING.md, "From the disc to a generated set"; source/recomp/README.md); the same manifest makes the exact set
(`source/recomp`) and the apps' untimed set (`source/recomp_fast`, `regen_tables.sh --untimed --slices`;
[design/fast-generated-set.md](design/fast-generated-set.md)).

The static recompiler translates only the blocks that block traces
(`build/trace/*.satb`, host `SA_TRACE_BLOCKS`) have seen; everything else runs
in the exact but 5-10x slower interpreter. This page describes two ways to get
traces of game code nobody has played on the host:

1. **Dynamic traces from the warp bot** (`SA_WARP`, host runner): the game is
   taken to a chosen level, act and character and the bot moves the player.
2. **Static traces of all code on the disc** (`tools/recomp/sh4static.py`): count-0
   records for every block a static analysis of the program images finds.

Both produce the usual trace format (`'SATB'`, u32 n, n records of {u32 pc,
u32 hash = FNV-1a of the first 64 code bytes, u32 count, u8 code[256]}).
Static records have count 0; the tracer's counts start at 1.

What no bot reaches (bosses fought to the win, story events, each character's
moves, the goals) comes from real play: a recorded session replayed on the
host runner with `SA_TRACE_BLOCKS` gives a trace that `satbtool.py diff` and
`manifest` take like the bot's (the project's recordings are not
published).

## The warp bot (`SA_WARP`)

Host runner switches (`source/platform/host/warpbot.c`):

| Variable | Meaning |
|---|---|
| `SA_WARP=lv,act,char` | one target, e.g. `5,2,3` = Red Mountain act 2 as Knuckles |
| `SA_WARP=char:lv,act;lv,act;...` | a chain of targets for one character; `s` = the story's own first level, only as the first target (later the runner refuses it: "'s' only as the first target"); `lv,act@N` = N bot frames for that target |
| `SA_BOT_FRAMES=N` | bot frames per target (default 3000) |
| `SA_BOT_SEED=n` | seed of the bot's inputs (default 1) |
| `SA_BOT_LIVES=1` | infinite lives (lives counter refilled between frames), so a chain survives a GAME OVER |
| `SA_BOT_SHOTS=n` | n frame dumps per target window, `build/host/shot_TT_K.ppm` (the renderer runs only for the 4 frames before each) |
| `SA_INTERP_BOT_ONLY=1` | with `SA_INTERP_DUMP`: count only the bot's windows |

With `SA_TRACE_BLOCKS` and `SA_WARP`, the runner also writes
`<trace>.first.txt`: per record `pc hash count first_frame bot_entries`
(the frame a block was first entered, and its entries inside bot windows).
Without `SA_WARP` the runner behaves as before.

Character ids (SADX numbering): Sonic 0, Tails 2, Knuckles 3, Amy 5, Gamma 6,
Big 7. Level ids are SADX's: 0 Hedgehog Hammer, 1 Emerald Coast, 2 Windy
Valley, 3 Twinkle Park, 4 Speed Highway, 5 Red Mountain, 6 Sky Deck, 7 Lost
World, 8 Ice Cap, 9 Casinopolis, 10 Final Egg, 12 Hot Shelter, 15 Chaos 0,
16 Chaos 2, 17 Chaos 4, 18 Chaos 6, 19 Perfect Chaos, 20 Egg Hornet, 21 Egg
Walker, 22 Egg Viper, 23 ZERO, 24 E-101 Beta, 25 E-101 mkII, 26 Station
Square, 29 Egg Carrier (outside), 32 Egg Carrier (inside), 33 Mystic Ruins,
34 the Past, 35 Twinkle Circuit, 36/37 Sky Chase acts 1/2, 38 Sand Hill,
39-41 the Chao Gardens (Station Square, Egg Carrier, Mystic Ruins), 42 Chao
Race (names in `source/core/game/scene.c`).

How it gets there (PAL v1.003 addresses):

- The boot uses the `SA_PRESS_START40` pattern (title, Adventure, Sonic's
  story). When the story starts (game mode u32 `0x8C7608B0` becomes `0x10`,
  frame 1175) the bot writes the character (u16 `0x8C749308`, what
  SetCharacter `0x8C04F692` writes) before the game's
  `ChangeCharacter(GetCharacter())` runs, so that character's story plays
  (intro FMV, events, motion files). Writing the character later, at a level
  change, skips the `k_mot`/`b_mot` loads; Big then hangs in the assert loop
  at `0x8C057FDC`.
- When the game itself asks for a level change (level-exit request u16
  `0x8C19DD64` == 3 while the level state u16 `0x8C7492F4` == `0xF`), the
  bot overwrites the destination (next level u16 `0x8C749302`, next act u16
  `0x8C749304`). After 30 frames of free play it makes the request itself the
  way SetNextLevelAndAct (`0x8C04F794`) does: destination plus exit request 3.
  The game does its own level change from there (level state 9, `0x11`,
  `0x15`, the game-mode switch, the load).
- After each target's window the next target is requested the same way
  (from free play, or by redirecting the game's own request after a goal or
  a beaten boss). This works from action stages, bosses and fields alike.
- A target counts as reached when the level change has happened and the
  target level runs with control on (or after 3,600 frames in the level
  without control: long boss intros). A target not reached within 4,800
  frames fails and the chain goes on. After a window with no free play for
  600 frames (`FORCE_FRAMES` in `source/core/game/warp.c`; control flags stay off
  on Ice Cap's snowboard) the machine asks anyway, once the level has run 30
  frames in a row (level state `0xF`, no event, no exit request; for the bot
  also a level stuck in its start, level state 4). The first version of the
  bot waited 900 frames and asked every 900 frames. With no free play for
  9,000 frames outside the windows the chain ends (`STUCK_TIMEOUT` in
  `warpbot.c`).
- Lives: s8 at `0x8C752B20` (RAM diffs over a death: 4 -> 3).

Only data the game's own API functions write is touched, between frames,
from guest state alone, so warp runs are as deterministic as any other host
run: the interpreter and the recompiled build match frame for frame, and no
code bytes change.

### The warp machine (`source/core/game/warp.h`)

The bot does not write the game's variables itself: it is a client of the
warp machine (`source/core/game/warp.c`), which the 3DS app's Menu and
the host's scripted sessions (`SA_WARP_SCRIPT`, `source/platform/host/warprun.c`)
use too, so a bot run with `SA_FRAMELOG` replays like a played session
(docs/design/warp-machine.md).
`warpbot.c` keeps only the chains, the bot's inputs, the windows and the log
lines. The calls, between frames (a boundary N is after field N ran):

| Function | Does |
|---|---|
| `warp_init(poke_cb, log_cb, dry)` | sets the machine up with the platform's poke and log callbacks (`warprun.c` on the host) |
| `warp_set_story_char(frame, ch)` | the session character, written at the first story start (game mode `0x10`), before the game's `ChangeCharacter(GetCharacter())` runs |
| `warp_arm(frame, lv, act, via)` | arms a warp; `WARP_VIA_BOT`: any level, same-level steps direct. Returns the request number, or a refusal (`-WARP_REF_*`) |
| `warp_boundary(frame)` | once per boundary, after that boundary's checks: makes every write (the request after 30 boundaries of free play, a redirect of the game's own exit request, or a forced request), each one a logged `poke:` line, and decides the outcome (`warp:` lines) |
| `warp_status(&st)` | the state (`WARP_IDLE`, `WARP_ARMED`, `WARP_REQUESTED`), whether a warp may be armed now (`can_arm`), the character's state (`WARP_CHAR_APPLIED` once written) and the last request's outcome (`WARP_OUT_ARRIVED`, `WARP_OUT_ARRIVED_OTHER`, `WARP_OUT_REJECTED`, `WARP_OUT_FAILED`, `WARP_OUT_HUNG`, `WARP_OUT_CANCELLED`) with its counter `outcome_seq` |
| `warp_cancel(frame)` | withdraws an armed warp |
| `warp_set_lives(on)` | the lives refill (`SA_BOT_LIVES=1`): lives back to 4 when below |
| `warp_set_bot_mode(on)` | the bot's rules: a forced request also from a level stuck in its start |

The game's state comes from `source/core/game/sawarp.h`: `sa_free_play()` (game
mode 4/5, level state `0xF`, control on, no event, no exit request),
`sa_game_exit_pending()` (the game asks to leave the level: exit request 3,
level state `0xF`), the `sa_rd8`/`sa_rd16`/`sa_rd32` readers and the game
variables' addresses (`SA_V_LEVEL`, `SA_V_ACT`, ...); every write goes
through `sa_write()`.

The bot: it gives the boot's START pattern until the machine has written
the character (`WARP_CHAR_APPLIED`), then arms each target with
`warp_arm(frame, lv, act, WARP_VIA_BOT)` as soon as `can_arm` is set and
waits for the outcome (`outcome_seq` moves). An arrival starts the target's
window; any other outcome fails the target and the chain goes on. An `s`
target (only as the first target) needs no warp: its window starts after
30 frames of free play in the story's own first level. The bot's inputs are a function of the seed, the target
index and the frame (deterministic PRNG, never host time): runs forward with
direction changes, jumps, the camera triggers, and per character moves:
spin dash and homing attack (Sonic), flying (Tails), glide, punch and dig
(Knuckles), hammer (Amy), lock-on fire and hover (Gamma), rod cast and reel
(Big).

Log lines: `warpbot: target i reached level L act A char C mode M at frame
F`, `warpbot: target i end frame F: ... recompiled X% (native Y%),
interpreted Z%` (the window's share; recompiled runs only), `warpbot: target
i done: N bot frames, G in gameplay, O on target`, `warpbot: target i
FAILED ...`, `warpbot: summary: ...`.

Example (a trace of Knuckles in Red Mountain act 2 and Lost World act 1):

    SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_NO_RECOMP=1 SA_STATELOG=1 \
    SA_TRACE_BLOCKS=k.satb SA_SCENELOG=scenes.txt SA_BOT_LIVES=1 \
    SA_WARP="3:5,2;7,1" sarecomp-host.exe <content> <gdi> 1000000

The run ends after the last target's window.

## Static discovery (`tools/recomp/sh4static.py`)

    python tools/recomp/sh4static.py run --gdi <game.gdi> --work <scratch dir> --out <dir> \
        [--traces build/trace/*.satb ...] [--content <content dir>] [--manifest <manifest.csv>]
    python tools/recomp/sh4static.py holdout --work <scratch dir> --base <traces...> --new <traces...>

(`--traces` here only names the traces that static discovery learns its opcode model
from and whose records it leaves out. It does not generate tables: that is
`tools/regen_tables.sh`, from the manifest.)

`run` reads everything at run time; nothing game-derived is stored in the
repo:

- 1ST_READ from `boot.bin` in the content dir (the RAM image the game runs),
  the low-RAM exception vectors from `postpal-main-ram.bin`;
- the overlays from the disc's data track (`tools/disc/gdls.py`), PRS-decompressed
  (`tools/disc/prs.py`, a port of SEGA's LZ77 variant) into `<work>/files`;
- an opcode-likelihood model: per instruction handler, log(P(op | traced
  code) / P(op | 1ST_READ's data region 8C120000-8C5F0000)) from `--traces`.

Load slots (overlays are loaded without relocation, so RAM holds the file's
bytes):

| Slot | Images |
|---|---|
| 8C010000 | 1ST_READ (code at 8C010000-8C1121D2 and the Katana libraries 8C5FAEA0-8C66B3E6) |
| 0C900000 | STG*, B_*, ADV00/02/03, ADV01OBJ, MINICART, SHOOTING, SBOARD, AL_MAIN, ADVERTISE, SUMMARY, ALERTWND |
| 0C920000 | ADV0100, ADV0130 (with ADV01OBJ) |
| 0CB00000 | TIKAL_PROG (with ADV03) |
| 0CB80000 | EV*.PRS (the ones whose first word points into the slot), AL_GARDEN00-02, AL_RACE (with AL_MAIN) |
| 8CEB0000 | MOVIE.BIN (raw) |
| 8C00F000 | the exception vectors (VBR 8C00F400) |

2_DP.BIN, SG_DPLDR.BIN, MAIGO.BIN, *.DRV and data files are left out; a
slot file counts as code when it has SHC function shapes (rts and
`sts.l pr,@-r15`).

Discovery per image: recursive descent from the entries (slot base or the
file's header pointers; for 1ST_READ its entry, the post-PAL PC and the
vectors) through direct branches, bsr, jsr/jmp through a register loaded
from a literal, and SHC `braf` switch tables; then pointer candidates, to a
fixpoint: literal values loaded by known code, every aligned data word of
the image and 1ST_READ words pointing into the slot; then prologue-looking
addresses in gaps and the address after each known function. A candidate is
accepted only if a trial descent from it finds no invalid or privileged
opcode, does not run into known data, reads only r4-r7/r15 before writing
them on its entry path, and scores at least 3 under the model. After the
overlays, their calls and data pointers into 1ST_READ are followed too.

Record PCs (leaders): function entries, branch targets, return addresses
after bsr/jsr/bsrf, switch cases, accepted pointers, the tracer's 128-byte
cuts of straight-line code, and the resume points after `ldc ...,sr` and
`pref` (interrupts are taken there). Mirrors: 1ST_READ, MOVIE.BIN and the
vectors run at 8C (plus AC where a reference uses the uncached mirror);
overlay code runs at 0C unless a reference uses 8C (then both are emitted);
branches and bsr inherit the caller's mirror, jsr/jmp targets take their
literal's.

Output: one count-0 trace per group, in priority order `static_main`
(1ST_READ, MOVIE.BIN, vectors), `static_stages`, `static_fields` (ADV*,
TIKAL_PROG), `static_bosses`, `static_subgames`, `static_menus`,
`static_chao`, `static_events`. Records whose (pc, hash) is already in
`--traces` are left out. Inside a file, records are ordered by call-graph
distance from traced code, then image and address. `<work>/static_state.json`
keeps the result for `holdout` (plain JSON, so a work folder from someone else
runs no code), `<work>/report.txt` the verification. Only plain ISO9660 names
(A-Z, 0-9, `_`, ending in `.PRS` or `.BIN`) are extracted, and only into
`<work>/files`; `tools/disc/gdls.py` accepts only plain track names in a `.gdi`.

Correctness does not depend on precision: blocks are hash-checked at run
time and keep interpreter semantics, so a false positive only costs code
size and a miss only costs speed.

## Recording the matrix (`tools/recomp/covrun.py`)

A chains file lists one chain per line, `name|char|targets|seed|bot frames`
(targets as in `SA_WARP` after `char:`). Then:

    python tools/recomp/covrun.py matrix --exe <host runner> --runs <dir> --chains <file> \
        --kind trace|today|probe --content <content dir> --gdi <game.gdi> \
        [--jobs 2] [--locks <dir with emu1/emu2 mkdir locks>]
    python tools/recomp/covrun.py report --runs <dir> --chains <file> --base <traces...> \
        --csv-runs runs.csv --csv-targets targets.csv [--statelogs <dir>]

Each run gets its own directory `<name>_<kind>/` (the runner writes
`build/host/` relative to its working directory) with `log.txt`,
`state.txt`, `scenes.txt`, `scenes_raw.txt` and, per kind:

- `trace`: `SA_NO_RECOMP=1 SA_TRACE_BLOCKS=trace.satb` (plus
  `trace.satb.first.txt`): the trace, and at the same time the pure
  interpreter's per-frame reference;
- `today`: recompiled with the tables the runner was built with,
  `SA_INTERP_DUMP=idump.txt SA_INTERP_BOT_ONLY=1 SA_BOT_SHOTS=3`: each
  target's interpreted share (`warpbot: target i end ...` lines) and the
  per-frame interpreter == recompiled check against the trace run;
- `probe`: recompiled without the state log, a quick look at which targets
  work (about 1,000 fields/s on the PC against 60-90 for the interpreter).

All kinds share `SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_BOT_LIVES=1
SA_SCENELOG SA_SCENELOG_RAW` and, for trace and today, `SA_STATELOG=1`.
`report` marks a target ok when the bot's own count (game mode 4/5, the
target's level/act and the character) and the scene log (game mode 4/5 at
the target's level/act) both cover at least 90% of its bot window.

With `--locks`, each run holds one of the two shared emulator slots
(`emu1`/`emu2` mkdir locks, an `owner` file inside) only while its emulator
runs, and waits 25 s after giving one back before taking the next, so other
users of the slots, polling every 5-15 s, get their turn.

`tools/recomp/satbtool.py merge` merges the per-run traces (by (pc, hash), counts
summed), `diff` shows what a trace adds to a base set, `stats` counts, and
`manifest` writes the dynamic rows of a coverage manifest.

## The coverage manifest

`manifest.csv`: `file,kind,group,priority,records,insns,notes`, one row per
trace file. kind is `dyn` (warp-bot traces, counts as recorded) or `static`
(count 0). insns counts each record's own block (to the next record of the
same file or an unconditional transfer and its slot), i.e. the distinct
instructions the file covers; static rows add the estimated threaded size at
17 bytes per instruction. Static groups have priorities 1-8 in the order
above, so a budget can take a prefix. Traces of played sessions are `dyn`
rows too; they stay with their recordings, not in `build/trace`, so they
enter the tables only through the manifest's budget.

## Results (2026-10-20, PAL v1.003)

Outputs (scratch, never committed; the final traces are also copied into
`build/trace`): `coverage/traces/warp_<character>.satb` and
`static_<group>.satb` with `manifest.csv`, `coverage/chains.txt`,
`runs.csv`, `targets.csv`, `statelogs/<run>.state.txt` (the interpreter
runs' state lines) and `contact/<run>.png` (three frames per target).

### The matrix

20 chains, one per character and kind, 264 targets: the action stages from
the disc's `SETxxyyC.BIN` files (levels 0-10 and 12, bosses 15-19, C = S
Sonic, M Tails, K Knuckles, A Amy, E Gamma, B Big), the bosses 20-25 and
16-18 with their story characters, every act of the fields 26, 29, 32, 33
and 34 for each character, the subgames 35-38, the Chao areas 39-42 and
each character's story start (`s@2000`: the intro FMV, the events and the
first free play). A recompiled probe of every chain came first (about 1,000
fields/s); targets that failed there were left out of the traced chains:

- Sonic in level 0 acts 0 and 1 (`SET0000S`, `SET0001S`): the level loads
  and stays in level state 4 (its start); Hedgehog Hammer is Amy's.
- Tails in Emerald Coast act 1 (`SET0101M`): the game sends Tails back to
  Station Square at once.

Ice Cap's snowboard (8,2) and Perfect Chaos (19,0) end their chains: in the
probes, free play never came back after their windows (a 3,000-frame
snowboard window ended the chain; Perfect Chaos needed 10,000 frames to the
next target).

Pilot (Speed Highway 4,0 and Mystic Ruins 33,1 with 4,000 bot frames, Speed
Highway again with seed 2): blocks first seen after bot frame 3,000 carry
0.006% of a window's executed instructions; seed 2 adds 0.015% new
instruction addresses over seed 1 (below the 0.05% bar), so one seed and
3,000 bot frames per stage or boss, 800 per field act and character, 1,500
per subgame and Chao area.

The trace runs (interpreter, `SA_NO_RECOMP=1`) took 652,207 frames, 3.7
emulator-hours on two slots (2.5 h wall).

Result per target (`targets.csv`): 232 ok, 5 without geometry, 21 partial,
3 short, 2 without control, 4 failed (264 traced targets plus the 3
probe-only failures). ok = the bot's count and the scene log both show the
target level/act (and, for the bot, the character) in game mode 4/5 for at
least 90% of the window, with the level drawn. No geometry = on target by
both counts, but every shot of the window is black (Sonic's action stages
below; `targets.csv` lists them as ok).
Partial = the player walked into a neighbouring act or level during the
window (still field code, traced under that act). Short = the game left the
level after 1 frame (Egg Carrier outside act 5 for Sonic, Tails and
Knuckles). No control = on target, but the window ran in the boss's intro
event (Perfect Chaos as Sonic, Chaos 6 as Big). Failed: the three probe-only
targets above, and Gamma's Egg Carrier inside act 5, where the request ends
in the Egg Carrier Chao Garden (level 40) instead.

Some targets run without their level geometry (every shot black): Sonic in
Final Egg act 2 (he falls out of the level; 9.0% interpreted, the most of
any target), Final Egg act 3 and Hot Shelter acts 1-3 (their `SET` files
exist, the levels are not Sonic's), Egg Carrier outside act 4 for every character and
act 3 for Tails, Egg Carrier inside act 0 for Gamma. Their objects and the
character code still ran.

Interpreted share today (the today reruns: recompiled with today's tables,
the bot windows only): median 0.42%, mean 1.00% over 263 targets; 8 targets
above 5% (Final Egg act 2 as Sonic 9.0%, Sky Deck as Tails 5.3-7.8% and as
Sonic 5.1-6.7%, ZERO as Amy 5.1%), 31 between 2 and 5% (The Past act 2, the
Egg Carrier and Mystic Ruins Chao Gardens, Sky Chase, Chaos 4/6, Casinopolis
act 2). Every one of the 20 today reruns matched its interpreter trace run
frame for frame.


#### Action stages, bosses and story starts

| Character | Level | Act | Result | On target (bot / scene log) | Interpreted today |
|---|---|---|---|---|---|
| Sonic | story start |  | ok | 100.0% / 100.0% | 0.10% |
| Sonic | Hedgehog Hammer | 0 | failed: probe only (recompiled): level 0 act 0 loads but stays in level state 4 (the level start) for Sonic; not reached in 4800 frames, then no free play for 6000 frames; the game's SET0000S is a leftover (Hedgehog Hammer is Amy's) | - | - |
| Sonic | Hedgehog Hammer | 1 | failed: probe only (recompiled): level 0 act 1 as Sonic, same as act 0 (level state 4, not reached in 4800 frames) | - | - |
| Sonic | Emerald Coast | 0 | ok | 100.0% / 100.0% | 0.12% |
| Sonic | Emerald Coast | 1 | ok | 100.0% / 100.0% | 0.09% |
| Sonic | Emerald Coast | 2 | ok | 100.0% / 100.0% | 0.10% |
| Sonic | Windy Valley | 0 | ok | 100.0% / 100.0% | 0.25% |
| Sonic | Windy Valley | 1 | ok | 100.0% / 100.0% | 0.77% |
| Sonic | Windy Valley | 2 | ok | 100.0% / 100.0% | 0.79% |
| Sonic | Twinkle Park | 0 | ok | 100.0% / 100.0% | 2.61% |
| Sonic | Twinkle Park | 1 | ok | 100.0% / 100.0% | 0.35% |
| Sonic | Twinkle Park | 2 | ok | 100.0% / 100.0% | 0.31% |
| Sonic | Speed Highway | 0 | ok | 100.0% / 100.0% | 0.09% |
| Sonic | Speed Highway | 1 | ok | 100.0% / 100.0% | 0.41% |
| Sonic | Speed Highway | 2 | ok | 100.0% / 100.0% | 1.25% |
| Sonic | Red Mountain | 0 | ok | 100.0% / 100.0% | 0.17% |
| Sonic | Red Mountain | 1 | ok | 100.0% / 100.0% | 1.23% |
| Sonic | Sky Deck | 0 | ok | 100.0% / 100.0% | 6.37% |
| Sonic | Sky Deck | 1 | ok | 100.0% / 100.0% | 6.71% |
| Sonic | Sky Deck | 2 | ok | 100.0% / 100.0% | 5.09% |
| Sonic | Lost World | 0 | ok | 100.0% / 100.0% | 0.60% |
| Sonic | Lost World | 1 | ok | 100.0% / 100.0% | 0.47% |
| Sonic | Lost World | 2 | ok | 100.0% / 100.0% | 0.34% |
| Sonic | Ice Cap | 0 | ok | 100.0% / 100.0% | 0.40% |
| Sonic | Ice Cap | 1 | ok | 100.0% / 100.0% | 0.74% |
| Sonic | Ice Cap | 2 | ok | 100.0% / 100.0% | 0.10% |
| Sonic | Casinopolis | 0 | ok | 100.0% / 100.0% | 1.09% |
| Sonic | Casinopolis | 1 | ok | 100.0% / 100.0% | 2.42% |
| Sonic | Casinopolis | 2 | ok | 100.0% / 100.0% | 1.24% |
| Sonic | Casinopolis | 3 | ok | 100.0% / 100.0% | 2.31% |
| Sonic | Final Egg | 0 | ok | 100.0% / 100.0% | 0.38% |
| Sonic | Final Egg | 1 | ok | 100.0% / 100.0% | 1.31% |
| Sonic | Final Egg | 2 | no geometry: on target, but every shot black (the player fell out of the level) | 100.0% / 100.0% | 9.02% |
| Sonic | Final Egg | 3 | no geometry: on target, but every shot black | 100.0% / 100.0% | 0.15% |
| Sonic | Hot Shelter | 0 | ok | 100.0% / 100.0% | 0.10% |
| Sonic | Hot Shelter | 1 | no geometry: on target, but every shot black | 100.0% / 100.0% | 0.10% |
| Sonic | Hot Shelter | 2 | no geometry: on target, but every shot black | 100.0% / 100.0% | 0.12% |
| Sonic | Hot Shelter | 3 | no geometry: on target, but every shot black | 100.0% / 100.0% | 0.10% |
| Sonic | Chaos 0 | 0 | ok | 100.0% / 100.0% | 0.10% |
| Sonic | Chaos 2 | 0 | ok | 100.0% / 100.0% | 1.32% |
| Sonic | Chaos 4 | 0 | ok | 100.0% / 100.0% | 2.92% |
| Sonic | Chaos 6 | 0 | ok | 100.0% / 100.0% | 2.66% |
| Sonic | Perfect Chaos | 0 | no control: on target, but no frame with control on in the window (an event or control off) | 100.0% / 100.0% | 1.75% |
| Sonic | Egg Hornet | 0 | ok | 100.0% / 100.0% | 0.56% |
| Sonic | Egg Viper | 0 | ok | 100.0% / 100.0% | 2.12% |
| Tails | story start |  | ok | 100.0% / 100.0% | 0.52% |
| Tails | Emerald Coast | 1 | failed: probe only (recompiled): Emerald Coast act 1 as Tails: the level starts (level state 5) and the game sends Tails back to Station Square act 4 at once (on target 3%); SET0101M is not in Tails' story | - | - |
| Tails | Windy Valley | 2 | ok | 100.0% / 100.0% | 0.61% |
| Tails | Speed Highway | 0 | ok | 100.0% / 100.0% | 0.52% |
| Tails | Sky Deck | 0 | ok | 100.0% / 100.0% | 5.34% |
| Tails | Sky Deck | 1 | ok | 100.0% / 100.0% | 6.81% |
| Tails | Sky Deck | 2 | ok | 100.0% / 100.0% | 7.84% |
| Tails | Ice Cap | 2 | ok | 100.0% / 100.0% | 0.20% |
| Tails | Casinopolis | 1 | ok | 100.0% / 100.0% | 2.91% |
| Tails | Chaos 4 | 0 | ok | 100.0% / 100.0% | 3.60% |
| Tails | Egg Hornet | 0 | ok | 100.0% / 100.0% | 0.60% |
| Tails | Egg Walker | 0 | ok | 100.0% / 100.0% | 1.08% |
| Knuckles | story start |  | ok | 100.0% / 100.0% | 0.64% |
| Knuckles | Speed Highway | 2 | ok | 100.0% / 100.0% | 1.05% |
| Knuckles | Red Mountain | 2 | ok | 100.0% / 100.0% | 0.35% |
| Knuckles | Sky Deck | 2 | ok | 100.0% / 100.0% | 4.05% |
| Knuckles | Lost World | 1 | ok | 100.0% / 100.0% | 1.20% |
| Knuckles | Casinopolis | 0 | ok | 100.0% / 100.0% | 1.54% |
| Knuckles | Chaos 2 | 0 | ok | 100.0% / 100.0% | 1.20% |
| Knuckles | Chaos 4 | 0 | ok | 100.0% / 100.0% | 0.87% |
| Knuckles | Chaos 6 | 1 | ok | 100.0% / 100.0% | 2.52% |
| Amy | story start |  | ok | 100.0% / 100.0% | 0.58% |
| Amy | Hedgehog Hammer | 0 | ok | 100.0% / 100.0% | 0.47% |
| Amy | Twinkle Park | 1 | ok | 100.0% / 100.0% | 0.57% |
| Amy | Twinkle Park | 2 | partial: on target 22% (bot) 22% (scene log); then level 3 act 3 for 2327 frames | 22.4% / 22.4% | 1.05% |
| Amy | Final Egg | 0 | ok | 100.0% / 100.0% | 1.11% |
| Amy | Hot Shelter | 0 | ok | 100.0% / 100.0% | 0.10% |
| Amy | Hot Shelter | 1 | ok | 100.0% / 100.0% | 0.45% |
| Amy | ZERO | 0 | ok | 100.0% / 100.0% | 5.07% |
| Gamma | story start |  | ok | 100.0% / 100.0% | 0.26% |
| Gamma | Emerald Coast | 0 | ok | 100.0% / 100.0% | 0.17% |
| Gamma | Windy Valley | 0 | ok | 100.0% / 100.0% | 0.09% |
| Gamma | Red Mountain | 1 | ok | 100.0% / 100.0% | 0.95% |
| Gamma | Final Egg | 2 | ok | 100.0% / 100.0% | 3.21% |
| Gamma | Hot Shelter | 2 | ok | 100.0% / 100.0% | 0.35% |
| Gamma | E-101 Beta | 0 | ok | 100.0% / 100.0% | 0.32% |
| Gamma | E-101 mkII | 0 | ok | 100.0% / 100.0% | 3.84% |
| Big | story start |  | ok | 100.0% / 100.0% | 0.76% |
| Big | Emerald Coast | 2 | ok | 100.0% / 100.0% | 0.10% |
| Big | Twinkle Park | 1 | ok | 100.0% / 100.0% | 0.39% |
| Big | Ice Cap | 3 | ok | 100.0% / 100.0% | 1.02% |
| Big | Hot Shelter | 0 | ok | 100.0% / 100.0% | 0.14% |
| Big | Chaos 6 | 0 | no control: on target, but no frame with control on in the window (an event or control off) | 100.0% / 100.0% | 2.78% |

#### Fields (800 bot frames per act and character)

| Field | Act | ok | Partial (characters) | Interpreted today (min-max) |
|---|---|---|---|---|
| Station Square | 0 | 6/6 | - | 0.33-0.99% |
| Station Square | 1 | 4/6 | Amy 61.8%, Tails 52.5% | 0.12-0.41% |
| Station Square | 2 | 6/6 | - | 0.11-0.24% |
| Station Square | 3 | 4/6 | Amy 37.0%, Tails 33.9% | 0.10-0.68% |
| Station Square | 4 | 5/6 | Sonic 34.0% | 0.09-0.36% |
| Station Square | 5 | 1/6 | Amy 88.1%, Gamma 48.4%, Big 60.1%, Tails 50.1%, Sonic 65.5% | 0.30-0.65% |
| Egg Carrier (outside) | 0 | 6/6 | - | 0.18-0.23% |
| Egg Carrier (outside) | 1 | 6/6 | - | 0.30-0.55% |
| Egg Carrier (outside) | 2 | 6/6 | - | 0.10-0.29% |
| Egg Carrier (outside) | 3 | 1/6 | Amy 20.5%, Knuckles 71.0%, Gamma 38.2%, Big 38.2%, Sonic 17.0% | 0.11-0.27% |
| Egg Carrier (outside) | 4 | 6/6 | - | 0.34-0.46% |
| Egg Carrier (outside) | 5 | 3/6 | Knuckles short, Tails short, Sonic short | 0.13-0.37% |
| Egg Carrier (inside) | 0 | 6/6 | - | 0.14-0.52% |
| Egg Carrier (inside) | 1 | 6/6 | - | 0.22-0.49% |
| Egg Carrier (inside) | 2 | 6/6 | - | 0.41-0.55% |
| Egg Carrier (inside) | 3 | 4/6 | Knuckles 53.9%, Sonic 64.9% | 0.20-0.37% |
| Egg Carrier (inside) | 4 | 6/6 | - | 0.11-0.19% |
| Egg Carrier (inside) | 5 | 5/6 | Gamma failed | 0.12-0.81% |
| Mystic Ruins | 0 | 6/6 | - | 0.16-0.42% |
| Mystic Ruins | 1 | 5/6 | Gamma 51.6% | 0.12-0.41% |
| Mystic Ruins | 2 | 6/6 | - | 0.56-0.91% |
| Mystic Ruins | 3 | 6/6 | - | 0.23-0.54% |
| The Past | 0 | 5/6 | Knuckles 25.0% | 0.71-2.06% |
| The Past | 1 | 5/6 | Knuckles 38.1% | 0.23-1.01% |
| The Past | 2 | 6/6 | - | 2.84-4.78% |

#### Subgames and Chao (1,500 bot frames)

| Level | Act | Characters ok | Interpreted today (min-max) |
|---|---|---|---|
| Twinkle Circuit | 0 | Sonic, Knuckles, Amy, Tails, Big, Gamma | 1.61-2.02% |
| Twinkle Circuit | 1 | Sonic | 1.79-1.79% |
| Twinkle Circuit | 2 | Sonic | 1.31-1.31% |
| Twinkle Circuit | 3 | Sonic | 1.50-1.50% |
| Twinkle Circuit | 4 | Sonic | 1.92-1.92% |
| Twinkle Circuit | 5 | Sonic | 1.65-1.65% |
| Sky Chase 1 | 0 | Sonic, Tails | 2.70-2.88% |
| Sky Chase 2 | 0 | Sonic, Tails | 2.61-2.73% |
| Sand Hill | 0 | Sonic, Tails | 0.68-0.94% |
| SS Chao Garden | 0 | Sonic, Knuckles, Amy, Tails | 1.47-1.87% |
| EC Chao Garden | 0 | Sonic, Knuckles, Gamma | 3.28-3.54% |
| MR Chao Garden | 0 | Sonic, Knuckles, Big | 2.83-3.24% |
| Chao Race | 0 | Sonic, Tails | 0.79-0.87% |

### The warp traces

| File | Records | Own insns | Records not in the base traces |
|---|---|---|---|
| `warp_sonic.satb` (s1 s2 s3 s5 fs) | 96,735 | 711,931 | 53,348 |
| `warp_tails.satb` (t1 ft x1) | 59,396 | 494,260 | 26,643 |
| `warp_knuckles.satb` (k1 fk x2) | 64,281 | 520,652 | 29,916 |
| `warp_amy.satb` (a1 fa x3) | 55,856 | 505,495 | 23,691 |
| `warp_gamma.satb` (e1 fe x4) | 52,406 | 460,062 | 21,869 |
| `warp_big.satb` (b1 fb x5) | 47,536 | 415,007 | 18,125 |
| all six together | 173,437 (84,675 PCs) | 1,303,646 | 119,782 |

Base traces: `boot_ss`, `start40_5600`, `start40_9000b`, `play1`, `play3`
and `attract`. Many of the new records are hash variants of the same PCs
(code next to live data in the Katana libraries and low RAM changes its
first 64 bytes at run time), so records outnumber PCs two to one.

### Static discovery

| Group | Images | Records | Insns | Est. threaded MB (17 B/insn) |
|---|---|---|---|---|
| main (1ST_READ rest, MOVIE.BIN, vectors) | 3 | 42,934 | 380,666 | 6.47 |
| stages | 12 | 38,398 | 327,220 | 5.56 |
| fields | 7 | 11,797 | 86,174 | 1.46 |
| bosses | 11 | 13,194 | 117,747 | 2.00 |
| subgames | 3 | 4,598 | 39,157 | 0.67 |
| menus | 3 | 2,858 | 23,108 | 0.39 |
| chao | 5 | 9,427 | 87,467 | 1.49 |
| events | 207 | 108,240 | 862,399 | 14.66 |
| all but events | 44 | 123,206 | 1,061,539 | 18.0 |

(251 images, 81 s; records already in the base traces are left out.)

Verification:

- (a) traced records of the covered images: 42,667 match a static record
  byte for byte. The rest are known misses: 11,865 mid-block PCs (resume
  points after interrupts, preceded by arbitrary instructions), 46 PCs whose
  first 64 bytes change at run time (live data next to code, 29,223 hash
  variants) and 131 PCs not found (MOVIE.BIN 94, 1ST_READ 36 computed-jump
  entries, ADV02 1).
- (b) hold-out: of the 325,264 instructions the warp traces execute that the
  base traces lack, 99.983% lie in static blocks (99.987% counting to block
  ends). These shares count instruction addresses. By record, (pc, hash),
  37% of the warp traces' records match a static record (99.71% of their
  weight). The 55 misses: EV0180 `0CB81BD8-0CB81C30` (44) and `0CB81AE6`,
  EV003A `0CB817A0-0CB817A8` (4), SHOOTING `0C902644-0C90264A` (3), ADV03
  `0C900418-0C90041C` (2), AL_MAIN `0C902DD2` (1).
- (c) 1ST_READ's data region 8C120000-8C5F0000: no static instruction.

### Gates

On the host runner with the warp bot and the tables of that day
(`source/recomp` with `attract.satb`, 52,254 blocks):

- 5,600 frames (`SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1
  SA_STATELOG=1`): interpreter == recompiled == recompiled +
  `SA_AICA_THREAD=1`, last line `state 5599 02255704 12015987 B63DA59D pc
  8C65510C ta 45AA7EEC ex F64D216C`. Later sound changes (the mix's headroom and
  interpolation, the listener's envelope: docs/design/sound.md) changed only the `ex`
  column, on purpose; the current line is in docs/TESTING.md (`G5600_LAST` in
  `tools/gates.sh`).
- play3b 10/10 and movie1 5/5 checkpoints (`SA_REPLAY`).
- `SA_WARP` 5,2,3 (Knuckles, Red Mountain act 2) and 8,3,7 (Big, Ice Cap
  act 3): recompiled == interpreter every frame (12,086 and 11,145 frames).
- The core move of the warp primitives changed nothing: 5,2,3 and 8,3,7 and
  the chain `0:s@300;8,2@600;5,0@300;26,1@300` match the earlier warp bot
  per frame, with identical warpbot log lines.
- Every matrix run: the rerun (recompiled) against the trace run
  (interpreter), per frame (`interp_vs_recomp_per_frame` in `runs.csv`).

`tools/gates.sh bot` runs the three bot gates (5,2,3, 8,3,7 and the chain,
each on both engines, with `SA_RTC_BASE=2400000000`); `--ref DIR` compares
them with an earlier run's folder, and `tools/gates.sh` with no gate names
runs these with the others. The default list is `g5600 replay replay-pf bot
warp-script g5600-fps60 fps60-replay` (the 5,600 frames, the replays, the warp
machine's scripted session `warp-script`, and the two 60 fps gates). The fast-engine gates
(`g5600-fast`, `fast-replay`, `movie-pace`) and the native test builds
(`native-exits`, `native-selftest`) are named on the command line.

### Not done

- An object tour (teleporting the player to the object positions of each
  level's `SET` file so every object type of a layout loads) and a scripted
  menu tour (Trial menus, options, emblem screen): static discovery covers
  that code (stages, menus) as count-0 records instead.
- Events (`static_events`, about 14.7 MB threaded) only fit the 3DS budget
  with a position-independent dedupe; the dynamic traces include the events
  the story starts and the bosses ran.
