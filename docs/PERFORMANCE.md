# Performance

The game is CPU-bound almost everywhere on a New 3DS. Before 0.5.0 ordinary gameplay ran at about 22 fps, where 30 is
full speed, and the hardware test's replay of six of the slowest acts at 40.6 work fps on average (about 20 fps), at
full speed 12% of the time. Movies play at full speed. Open ideas are in [ROADMAP.md](ROADMAP.md).

The first part of 0.5.0's speed work (`trifar`, the bits of `routines` up to 32 and the bits 1 and 2 of `onepass`;
[CONFIG.md](CONFIG.md)) was measured on a New 3DS XL with replays of that recording, each switch on and off in turn
([CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The measuring key keymix"). The main processor's time for a picture in five
of its acts, in ms, worked out for the game itself (flat pictures at 800 dots; about 1 ms more than the test shows,
because the test waits for its sound, and the other cores then slow the main one less):

| Act | Without it | With it |
|---|---|---|
| Sky Deck 3 | 57.7 | 50.2 |
| Final Egg 2 | 38.9 | 37.0 |
| Speed Highway 3 | 27.8 | 25.0 |
| Windy Valley 1 | 47.2 | 43.0 |
| Windy Valley 2 | 52.0 | 46.5 |

The second part is `hidden_draw`, `whole`, `njclip`, `leaves`, the bits 8, 16 and 32 of `walkcf`, the bits 4, 8 and 16
of `onepass`, the bits of `routines` from 64 up, `ndsp_core`, `fbvram`, and the order of the code inside the program's
functions, which has no switch ([design/code-order.md](design/code-order.md)). What this page says of play with 0.5.0 is
from logs of its last test version, of 2026-12-24, unless it says "0.5.0 itself". That version lacked the last parts:
`offscreen`, the bit 8 of `njdraw`, the bit 16384 of `routines`, and main RAM at the address the game knows it by, which
has no switch either ([design/fixed-tables.md](design/fixed-tables.md)). Here is the main processor's time for a picture
in ms from replays of the same recording on the same console, as the test shows it and at 400 dots, so not to be
compared with the table above to the tenth. The first column is an older build without any of this work (2026-12-22).
The middle three are a test version of 2026-12-24, which lacked the small sprites (the bits 4096 and 8192 of `routines`)
and had 48 whole functions. The last is 0.5.0 itself, of 2026-12-25, with 78 of them. These four ran with
`hidden_draw=0`, because only then can a replay compare the game's memory; it was right at all 26 checkpoints of each:

| Act | Before | Old order of the code, `whole=0` | New order, `whole=0` | New order, `whole=1`, `stripidx=1` | 0.5.0 |
|---|---|---|---|---|---|
| Sky Deck 3 | 56.3 | 42.9 | 39.7 | 36.4 | 30.6 |
| Final Egg 2 | 36.1 | 30.3 | 28.4 | 26.1 | 25.1 |
| Speed Highway 3 | 26.8 | 21.3 | 19.9 | 18.5 | 16.3 |
| Windy Valley 1 | 44.9 | 36.5 | 33.6 | 31.2 | 27.4 |
| Windy Valley 2 | 51.6 | 40.3 | 37.1 | 33.2 | 27.1 |

In the mean of the five acts 0.5.0 needs 25.3 ms instead of 43.1; with `hidden_draw` on, as the game has it, it should
be a little less still. 88% of its pictures took no longer than the 33.4 ms of full speed, before it was 29%.

A mixed replay of the test version gave what the parts with a switch save, in the mean of the five acts: the new bits of
`onepass` 1.8 ms a picture, `leaves` 1.2, `njclip` 0.9, the bits 256, 512 and 1024 of `routines` 0.9, `hidden_draw` 0.5
(0.9 and 1.6 in Windy Valley 1 and 2, next to nothing in the others) and the new bits of `walkcf` 0.1. These figures and
the step to `whole=1` do not add up: a routine that runs as a whole function leaves less for the others to save. Such a
replay also reads about a tenth too high. The replay with `whole=1` had `stripidx=1` too, which is off in 0.5.0: about
0.5 ms of its step are that key's. `ndsp_core` and `fbvram` were off in the test version's three; together they saved
another 0.6 ms in a replay of their own, at `whole=0`. They are on in 0.5.0. The recording is a bot's route
(`tools/yardstick.sh`); in play the same acts take more time for a picture. Logs of one person's play on the same
console, before (2026-12-22 and 23) and with 0.5.0, in pictures a second (30 is full speed): 21 and 29 in Speed Highway
3, 26 and 30 in Emerald Coast 2, 22 and 27 in the last fight, whose slowest second had 13 and 20. The newer log, of
2026-12-24, also has 28 in Sky Deck 3 and Windy Valley 1, 29 in Final Egg 2 and 30 in Windy Valley 2; the slowest second
in these five acts had 20.

0.5.1 needs the same on this route: 25.1 ms in the mean of the five acts, in a replay of 2026-12-26 on the same console
(30.7, 24.2, 16.3, 27.3 and 27.1 in the order of the table). Two runs of one program differ by up to 0.24. What it gains
lies elsewhere. From logs of one person's play, in pictures a second: in Speed Highway 2 the slowest second had 28.5,
where the breaking glass took a test version of 0.5.0 down to 19 to 21. Chaos 4 as Sonic had 29.5 flat and 28.1 in 3D;
with 0.5.0 it was 25.6 and 19.4. As Tails it had 25.3 and 23.8. These are single fights, 34 to 98 seconds of each kind.
The smaller copies of far textures (`mipmake`) save the graphics chip 4.0 ms a picture in Final Egg 2 and the main
processor 0.9; in Sky Deck 3 they change nothing that can be measured.

New in 0.5.1 is also the bit 32768 of `routines` ([design/natives.md](design/natives.md), "A light that stands there many
times"). The game adds its main light to a list of up to 32 entries again after every death
and at every place, a stage's next act among them (only a change between the parts of the Mystic Ruins, or of the Past,
adds none), and did its work once for each entry; so what this saves grows with the session, and `tools/yardstick.sh`,
which visits six places, hardly shows it. The table gives the milliseconds saved with so many entries of that light, in
the mean of the pictures of about 40 seconds in a place (13 in the garden), and the one of eight kept pictures that
gains most. No console has measured it: the ARM instructions and cache misses of the finished program were counted in a
simulator for the kept pictures and turned into time by a formula that was fitted to a console; the means apply that
price to the game's own instructions, counted in every picture.

| Place | 2 entries, mean | 10, mean | 30, mean | 30, the picture that gains most |
|---|---|---|---|---|
| E-101 mkII | 0.2 | 0.7 | 1.9 | 36.8 to 31.3 |
| Chaos 4 | 0.2 | 0.6 | 1.6 | 31.4 to 28.0 |
| Chao Garden in Station Square | 0.2 | 0.9 | 2.5 | 19.4 to 13.6 |
| Sky Deck 3 as Knuckles | 0.1 | 0.2 | 0.7 | 28.4 to 25.8 |
| Final Egg 2 | 0.0 | 0.1 | 0.1 | 27.6 to 25.3 |

None of the 40 kept pictures got dearer; the 22 in which nothing asks for that light cost the same as before.

New in 0.5.2 is `trails` ([design/natives.md](design/natives.md), "The glowing trails"): what the game draws while Tails
holds his spin attack and while Sonic charges the Light Speed Dash. `tools/yardstick.sh` holds neither move. The table
gives the main processor's time for a picture in ms, `trails=0` and `trails=7`, in the mean of the pictures counted (one
before the button is pressed, three to five while it is held). This table is no measurement: it is the same count and
formula as above, times 0.87, by which logs of play were lower than that count so far. What a console measured is below.

| Place | Before the button | Held, `trails=0` | Held, `trails=7` |
|---|---|---|---|
| Tails, Windy Valley, the attack held | 27.2 | 33.0 | 29.9 |
| Tails, Chaos 4, the attack held | 23.1 | 29.5 | 26.4 |
| Sonic, Windy Valley 1, the lights gather (the picture with most) | 21.9 | 28.7 (33.1) | 23.7 (24.9) |
| Sonic, Windy Valley 1, charged | 21.9 | 26.6 | 23.5 |
| Sonic, Speed Highway 1, the lights gather (the picture with most) | 10.1 | 16.1 (21.0) | 11.6 (13.4) |
| Sonic, Speed Highway 1, charged | 10.1 | 15.0 | 11.8 |

Of it the two calls (`trails=1`) save 2.2 ms while Tails holds the attack and 3.2 in the mean while the lights gather,
the steps of Tails' trails 0.9, and the simple models round Sonic 3.1 once they stand there.

Of 330 kept pictures of all characters' places 16 ask for one of these routines at all. In four of them it saves 0.6 to
4.9 ms, in eleven it changes less than 0.1, and one of Speed Highway 2 becomes 0.2 dearer: it draws 46 simple models
with light, which are looked at and left to the game.

The other four changes of 0.5.2 are `objfar`, `tails_once`, `unseen` and `water` ([CONFIG.md](CONFIG.md)). All five were
measured on a New 3DS XL on 28 December 2026, with a test version of 0.5.2 (`39a67d55`) and a recording made for them
(18,550 fields, "Tails follows Sonic" Off, flat pictures at 800 dots). It ran three times: as the game ships, with the
five off, and with the switches mixed from picture to picture (`keymix=1`). In the first run all 41 checkpoints were equal
to the PC's, in the other two sound RAM was, which is all that can be compared there. The main processor's time for a
picture in ms:

| Place | Pictures | The five off | On | Saved | Longer than 33.3 ms, off and on | Graphics chip, off and on |
|---|---|---|---|---|---|---|
| Chaos 4, Tails | 744 | 36.3 | 29.6 | 6.7 | 74%, 17% | 16.4, 13.9 |
| Windy Valley 3, Tails | 635 | 28.0 | 22.0 | 5.9 | 28%, 15% | 12.2, 10.0 |
| Windy Valley 3, Tails, the attack held | 279 | 46.7 | 37.8 | 8.9 | 100%, 100% | 15.7, 13.5 |
| Chaos 4, Sonic | 642 | 30.5 | 27.5 | 3.0 | 29%, 6% | 13.8, 14.1 |
| Sky Deck 3, Sonic | 595 | 32.0 | 28.8 | 3.2 | 48%, 29% | 13.1, 13.1 |
| Sky Deck 3, Sonic, the dash charged | 350 | 24.9 | 20.7 | 4.2 | 3%, 0% | 8.4, 8.4 |
| Twinkle Park 2, Amy | 609 | 29.3 | 28.5 | 0.8 | 19%, 15% | 13.0, 13.0 |
| Hot Shelter 3, Gamma | 551 | 36.2 | 34.4 | 1.8 | 70%, 58% | 14.0, 14.1 |

The range of a saving is 0.1 to 0.6 ms (95%). In the mixed run `trails` saved 4.1 ms a picture while Tails held the attack
and 3.7 while Sonic charged the dash; in the mean of the eight rows `trails` saved 1.2, `unseen` 1.1, `tails_once` 0.6,
`objfar` 0.4 and `water` 0.3 (1.4 against Chaos 4 as Tails). A mixed run shows only a part of what `unseen`, `tails_once`,
`water` and `objfar` save ([CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The measuring key keymix"), so their figures do not add
up to the table's.

One person's play on the same console, slider down, "Keep game speed" Off, a test version of 0.5.1 (2026-12-26) and that of
0.5.2, in pictures a second and the share of seconds at full speed: Chaos 4 as Tails 25.4 and 29.4, 4% and 76% (68 and 107
seconds); Sky Deck 3 as Sonic 28.5 and 29.2, 66% and 82% (130 and 90 seconds). These are single plays.

## What a speed change must keep

Given the same button presses, the game must play out the same way, glitches included, so that no player can tell the
difference in play or timing. The emulated machine's own bookkeeping (counters, scheduling, the exact commands sent to
the GPU) is not a goal in itself, but the game can depend on it, and that is why the gates exist: a change that keeps
every line of [TESTING.md](TESTING.md) identical can't change the game.

Every speed change runs the checks its kind of change needs ([TESTING.md](TESTING.md), "Which checks a change needs").
A change a player could see or feel, such as a skipped picture or a changed timing, ships as an option. As a rule it is
off by default; the maintainer decided otherwise for two: Keep game speed is On since 0.5.2, and Tails does not follow
Sonic unless the player turns that on.

## The fps numbers

- Work fps: emulated fields per second of work time (wall time minus log flushes and screenshots). It's on the `perf:`
  lines, the `end:` line's `avgfps`, and in `tools/reports/benchreport.py`. 59.94 is full speed at 60 Hz, 50 at 50 Hz.
- Game fps: half the work fps, capped at 30.
- Bottom-screen fps: finished frames per second on the bottom screen, what the player sees. 30 is full speed in play.

So 30 fps on the bottom screen is full speed, and 30 work fps is half speed.

Reports split time into categories from a scene map: movie, cutscene, gameplay, menu/loading, saving. For each:

- the average work fps;
- the 1% low: the slowest 1% of game frames (pairs of fields);
- full%: the share of game frames at full speed.

Report all three per category, and keep work fps apart from bottom-screen fps. `benchreport.py --help` has the exact
definitions; it assumes 60 Hz, so read a 50 Hz report by work fps only.

## How to measure

- The console decides. Gains that live in the instruction cache, such as code layout, don't show in Azahar at all, and
  the PC tells you nothing about speed.
- Use Azahar for A/B runs at its 100% CPU clock, which is close to the console in gameplay and cutscenes. Its `bench:`
  lines use the 3DS's tick counter, so PC load doesn't change them. Treat Azahar results as upper bounds.
- Compare by fields, not wall time. Emulation is deterministic, so two builds compare by the time they need to reach
  the same field.
- Instruction counts from `arm-none-eabi-objdump` predict direction; real gains came in at about three quarters of the
  estimate.
- Profiling must stay cheap: clock reads are system calls on the 3DS. Say so when one run logged profiling lines and the
  other didn't.
- Check that the build was really rebuilt before a run.

### On Azahar

```bash
EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh -j2       # the benchmark build; copy sarecomp3ds.3dsx to a folder per build
tools/azahar/runseq.sh <recording> base/sarecomp3ds.3dsx run73 new/sarecomp3ds.3dsx run74
R=$(cygpath -m "$TEMP/sa-azahar-runs")
python -I tools/reports/benchreport.py "$R/run73/run73_log.txt" "$R/run74/run74_log.txt" --scenes <scene map> --end 21300
```

The recording is a log the app wrote with `record=1` and `audio_clock=emulated` ([CONFIG.md](CONFIG.md)). `runseq.sh
--config` gives each run its own config lines; `AZ_MIN` sets the minutes per run. The hardware test runs through
`tools/azahar/azfx.ps1` ([tools/azahar/README.md](../tools/azahar/README.md)). `python -I tools/reports/perframe.py
<log> --range LO-HI` splits the time of each frame into SH-4, sound, render, present and GPU wait.

### On the console

The hardware test replays a recording as fast as it can and writes a run folder
([CONSOLE_TESTING.md](CONSOLE_TESTING.md)). Copy it back and read it:

```bash
python -I tools/reports/benchreport.py <run> <run2> --scenes <scene map> --end 21300
python -I tools/reports/whereprof.py <run>      # where the time goes, per category
python -I tools/reports/gpuab.py <run>          # GPU times of a gpu_ab=1 run
python -I tools/reports/hwlog.py <run> <run>    # two runs field by field
```

The scene map must come from the same fast-mode recording. `hashes N/N bad 0` on the `end:` line says the replay
matched.

## Azahar and the console

| | Azahar | New 3DS |
|---|---|---|
| CPU | about one cycle per instruction, no caches | 804 MHz ARM11 with a 2 MB L2; about 3.5 cycles per instruction, dominated by instruction-cache misses |
| Code region | not enforced | the image must end below `0x04000000` |
| GPU | command lists run at once | real latency; a NaN vertex hangs the GPU; texture fetch is the biggest cost |
| Cores | core 2 granted | cores 2 and 3 usable; core 1 needs a CPU-time share |
| SD card | a fixed delay per read | a random read about 4 ms |
| Performance counters | none | the `pmuph:` lines |

## Where the time goes

- The emulation thread is the bottleneck. The model draw (the Ninja module and the matrix library) takes about 40% of
  its gameplay time; the rest is spread thinly over the game's code.
- A logic step alone takes about 13 ms of its 16.7 ms on the console, so skipping pictures can't reach full speed.
- Speed follows instructions per picture: the slow areas run 2.4 to 2.9 million SH-4 instructions per picture, and full
  speed needs about 1.5 million. The cost per instruction follows the instruction cache.
- Code that no trace reached runs in the slow form of the generated code: about 20 ARM instructions for one of the
  game's instead of 3.5 to 5. The glass that falls at the end of Speed Highway 2 and the rope bridge that breaks up at
  the end of Windy Valley 1 were such places. Both have tier rules now ([design/threaded-tier.md](design/threaded-tier.md)),
  and small models are drawn in one piece ([design/natives.md](design/natives.md)). Counted in the simulator on captured
  pictures, 0.5.0 against now: the glass 37.0 and 25.5 ms a picture (55 pictures), the bridge 25.4 and 21.9 (28; up to
  7.0 less in a single one), Perfect Chaos after a hit 23.6 and 21.4 (11). This is the game's own work for a picture;
  sound and the rest come on top. On a console only the glass has been played since (above).
- With 2x2 supersampling the GPU needed about 45 ms a frame in a busy stage, 25 without, which is why it's off by
  default.
- Threads that share a core slow the main thread, so each busy core has one job: emulation on 0, helpers on 1, the
  render job on 2, sound on 3.
- A state checkpoint costs a freeze of about 0.1 s, so play sessions have none unless they record.

## What didn't work

- Function regions chosen by size were slower; regions chosen by profile density became the function tier.
- Drawing every logic step for 60 fps would need each step much cheaper than it is; the mode stays in the PC checks.
- Moving the render build to another core gained little until the other threads stopped sharing that core.
- A shorter draw call: with 20 command words instead of citro3d's 30 a New 3DS XL drew 3 of 40 test lists wrong (50
  calls each, in a small picture nobody saw) and took longer for a list. An emulator draws them right.
- Making the triangles of the model draw's strips on the render job's core (`stripjob`,
  [design/fast-apps.md](design/fast-apps.md)) saved core 0 0.9 ms a picture and cost it 1.0 ms in the next, because core
  2 then copies 0.6 MB a picture through the memory both cores share, and core 0 waited longer for its own code and
  data. It is off: work that carries this much memory with it gains nothing on a second core. What came of it is
  `stripidx`, which makes no triangles at all. In the one replay that a New 3DS XL has drawn with it, it saved core 0
  about 0.5 ms a picture and the chip about 0.9 ms. It takes up to 3.3 MB more memory and has had no longer run, so it
  is off as well.
