# Performance

How speed is measured, where the time goes, what each change gave on the console, and what did not work. The console
decides; every number here says where it was measured (the New 3DS, or Azahar at which CPU clock), on what build, and
when. The open ideas are in [ROADMAP.md](ROADMAP.md); the design chapters behind the changes are in
[design/](design/README.md).

## Where it stands

Measured on one New 3DS in November 2026 with a build older than this tree; later changes are not measured on a console
yet. The game is **CPU-bound almost everywhere** on the New 3DS.

- **The app**: gameplay about 22 pictures a second in play (measured 2026-11-08, Windy Valley and Emerald Coast: 21.8,
  time under 15 pictures a second 5.4%), where 30 is full speed. The slowest acts run at 14-18 pictures a second: Sky
  Deck 3, Final Egg 2, Speed Highway 3, Windy Valley 2, Red Mountain 1 (measured 2026-10-31). Movies run at full speed
  nearly all the time.
- **Work speed** (the hardware test replaying a recorded session to field 21,300 on the console, measured 2026-11-08):

  | Category | Average work fps | 1% low | Time at full speed |
  |---|---|---|---|
  | movie | 72.4 | 10.1 | 94.8% |
  | cutscene | 49.0 | 24.4 | 31.5% |
  | gameplay | 39.6 | 19.0 | 3.8% |
  | menu/loading | 44.0 | 2.3 | 41.4% |
  | saving | 157.0 | 14.6 | 97.1% |
  | all | 46.1 | 9.1 | 27.4% |

- **The exact engine** is the reference on the PC; as a 3DS build of its own (not built any more) it reached 30.9 work
  fps in gameplay on the console (measured 2026-10-28), about half of full speed, and its movies, decoded by the game's
  own code, crawled at 7.8-8.6 work fps in the intro (Azahar at the 100% clock).

## What a speed change must keep

What matters is the game: given the same button presses, it must play out the same way, glitches included, so that no
player can tell the difference, in play or in timing. The emulated machine's own bookkeeping (counters, scheduling
details, the exact commands sent to the graphics chip) is not a goal in itself; it matters because the game can depend
on it.

That is why the gates exist: a change that keeps every gate line of [TESTING.md](TESTING.md) identical cannot change the
game. Every speed change runs the checks of CONTRIBUTING.md's table, without exception. A change whose effect a player
could see or feel (a skipped picture, a changed timing) ships as an option that is off by default, and is decided
case by case.

## The fps numbers

- **Work fps** (also "emulated fps"): emulated fields per second of work time (wall time minus the excluded time of log
  flushes and screenshots). It is the number on the `perf:` lines, the `end:` line's `avgfps` and every
  `tools/reports/benchreport.py` table. **59.94 is full speed** in the 60 Hz mode, **50** in the 50 Hz mode (Settings
  "Video mode"). Compare the two modes by game speed, work fps / 59.94 against work fps / 50; `benchreport.py`'s
  per-second path assumes 60 Hz (a 50 Hz report shows full% 0 and fps up to 50), so read a 50 Hz report by the work
  fps only ([design/video-timing.md](design/video-timing.md)).
- **Game fps** (`benchreport.py`): half of the work fps, capped at 30; 30 is full speed.
- **Bottom-screen fps:** the game's finished pictures (STARTRENDERs) per wall second, what a player sees, shown at the
  bottom right. **30 is full speed in normal play**, because the game draws every second field; it follows movies
  and menus as they draw.

So "30 fps on the bottom screen" is full speed, while "30 work fps" is half speed. Tables here use work fps unless they
say otherwise.

**Categories** (`benchreport.py --help` has the exact definitions): movie, cutscene, gameplay, menu/loading, saving, and
all, from a scene map (`start end category name` lines; the PC runner writes one with `SA_SCENELOG`). Per category:

- **avg** = fields / work time;
- **1% low:** game frames are non-overlapping pairs of fields from each scene's start; of W of them, the k = ceil(W/100)
  with the largest work give 1% low = 2k / their total work;
- **full%** = the share of game frames at 59.9 work fps or more (two fields in at most 33.39 ms): the share of game time
  at full speed.

## How to measure

- **The console decides.** The console runs at about a third of Azahar's speed at Azahar's 300% clock, and
  gains that live in the instruction cache (code layout, natives that shrink code) do not show in Azahar at all.
- **Azahar for A/B runs, in emulated time.** `bench: frame N at T s` lines and `bench_frames.csv` use the 3DS's
  `svcGetSystemTick`, so PC load does not change them. Test runs use the **100% CPU clock** (`$AzTestClock` in
  `tools/azahar/azcommon.ps1`): calibrated against a console run of the same build, Azahar at 300% ran 3.0x
  the console in gameplay, 2.95x in cutscenes, 2.5x in movies and 2.3x in menus and loading, so 100% is console-like in
  gameplay and cutscenes. Older Azahar numbers are at 300%: compare like with like. Azahar results are upper bounds (no
  cache model).
- **Not on the PC.** The PC interprets cheaply and pays cache misses Azahar does not model: one change cost -14% on the
  PC and -1.7% in Azahar.
- **Compare by frames, not by wall time.** Emulation is deterministic, so two builds compare by the time they need to
  reach the same field. Screenshots taken at equal wall times show different scenes.
- **Static estimates overshoot.** Counting ARM instructions with `arm-none-eabi-objdump` predicts direction and rough
  size, but measured gains came in at 70-83% of the estimates: scale them by about 0.75.
- **Profiling must stay cheap on the 3DS:** clock reads are system calls (about 117-150 ticks each in Azahar); one
  profiler version made about 17,000 per frame and cost 9-20%. Never compare a run that logged `where:` lines and probes
  with one that did not without saying so (about 1.5%).
- **Check that the build was really rebuilt** (its time is newer than the build start) before a run.

### On Azahar

```bash
EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh -j2       # the benchmark build; copy sarecomp3ds.3dsx away (the app's name)
tools/azahar/runseq.sh <recording> base/sarecomp3ds.3dsx run73 new/sarecomp3ds.3dsx run74
R=$(cygpath -m "$TEMP/sa-azahar-runs")
python -I tools/reports/benchreport.py "$R/run73/run73_log.txt" "$R/run74/run74_log.txt" --scenes <scene map> --end 21300
```

`runseq.sh --config` gives each run its own config lines (the drivers write every run's lines, with `card=0` and
`log=1`, into both `config.txt` and `test_config.txt`); `AZ_MIN` sets the minutes per run. The recording is a log the
app wrote with the log on and `record=1` and `audio_clock=emulated` (the Menu's Bug-report recording sets both;
[CONFIG.md](CONFIG.md)). The hardware test runs through `tools/azahar/azfx.ps1` (`-Replay`, `-HwConfig`;
[tools/azahar/README.md](../tools/azahar/README.md)). At the 100% clock runs stop at field 21,300 (`stop_at=21300`) like
the console's, and `benchreport.py --end 21300` matches. `python -I tools/reports/perframe.py <log> --range LO-HI`
splits ms per frame into SH-4, sound worker, render, present and GPU wait.

### On the console

The hardware test replays a recording uncapped to `stop_at=21300` (about 9-12 minutes) and writes a run folder
([CONSOLE_TESTING.md](CONSOLE_TESTING.md)); copy it back and read it:

```bash
python -I tools/reports/benchreport.py <run> <run2> --scenes <scene map> --end 21300
python -I tools/reports/whereprof.py <run>      # where: shares per category (--funcs FILE names the wpc: buckets)
python -I tools/reports/gpuab.py <run>          # the GPU knob table of a gpu_ab=1 run (design/gpu-ab.md)
python -I tools/reports/hwlog.py <run> <run>    # two runs field by field, crash and hang reports
```

A run needs the scene map of its own fast-mode recording: a scene map of an exact-mode recording does not line up with a
fast timeline after the first load. The `end:` line's `hashes N/N bad 0` says the replay matched.

## Azahar against the console

| Topic | Azahar | New 3DS |
|---|---|---|
| CPU | about one cycle per ARM instruction, no caches | 804 MHz ARM11 MPCore, 2 MB L2 shared with about 20 MB of hot code; about a third of Azahar's speed at 300%, CPI about 3.5, 45-49 instruction-cache misses per 1,000 instructions |
| Code region | not enforced | the image must end below `0x04000000` |
| GPU | command lists run at once | real latency and buffer races; a NaN vertex position hangs the PICA200 for good; with 2x2 SSAA about 45 ms a frame in Emerald Coast act 1, 25-26 ms without; texture fetch is the biggest cost |
| Cores | core 2 granted | core 2 is granted to the title, core 3 is usable; core 1 needs the app's CPU-time share (25% at start) |
| SD | a fixed delay per read (about 0.5-0.7 ms) | a random sector read about 4.3 ms, sequential reads about 4 MB/s, writes about 3 MB/s |
| FPU | presumably unfused `vmla` under flush-to-zero | VFPv2: chained `vmla` (the natives rely on it) |
| Performance counters | none (the `pmuph:` lines stay empty) | the `pmuph:` lines |

## Where the time goes

**On the console** (from the `where:` and `pmuph:` lines of the hardware tests):

- **The exact engine's first hardware test** (October 2026): gameplay 26.5 work fps against 83.6 on
  Azahar at 300%; CPI 3.52; 47.5 instruction-cache misses per 1,000 instructions; 33% of the cycles stalled on
  instruction fetch, 27% on data. GPU 36-40 ms a frame with 2x2 SSAA.
- **The exact engine's hardware test with the `where:` sampler**, gameplay: generated code 46.8% (v2 31.8,
  threaded 4.6, function tier 9.1, interpreter 1.3), natives 28.5% (Ninja 11.2, matrix 5.8, libm and the second set 8.0,
  others 3.5), TA and render 6.8%, present 1.4%, logging 12.8% (the hardware test's own logging, since fixed by the log
  writer thread), sound 0.9%, disc 0.2%. The emulation phase runs at CPI 3.96 with 49 instruction-cache misses per 1,000
  instructions, the render hook at CPI 3.0 with 6. **The console's problem is the instruction cache**: the gains of
  that time came mostly from running fewer instructions; the hot/cold split and the link order lowered the misses
  only from 47.3 to 44.4 per 1,000.
- **The hardware test** (fast engine), gameplay: the draw side (Ninja model module 25.3%, matrix 7.7%,
  Kamui and sprite drawers, the display list's DMA kick 2.3%) is about 41% of the emulation thread's time.
- **Logic against drawing** (Emerald Coast act 1): a logic step alone takes about 13.3 ms of a 16.7 ms step
  on the console, so dropping pictures cannot reach full speed until the core is faster.
- **The slow acts** (the app): pictures a second are about 45 / (SH-4 million instructions per picture);
  the slow areas run at 2.4-2.9 million instructions per picture, and full speed needs about 1.5. The cost per
  instruction follows the instruction cache (CPI = 2.20 + 0.024 x I-misses per 1,000, r = 0.88), and the profile is
  flat: the top 20 functions take 44% of the samples.

**On Azahar and the PC** (October 2026, before the console runs): the Ninja basic-model module was 63% of the
SH-4 instructions in Station Square before its natives; over a play replay 62.7% of all instructions then ran native,
37.1% generated, 0.16% interpreted; generated code ran about 10 ARM instructions per guest instruction, with block
boundaries 11-17% of the main thread; the TA vertex path 12-19% of the main thread in game (cut by the natives' direct
entry); the translucent sort 4-10% (`qsort`, then the radix sort).

## What the console runs taught

- **Test the exact file that ships.** Azahar runs only the `.3dsx`. The first CIAs, packed differently, had never
  started anywhere, and all of them crashed on the console at their first instruction: their code was compressed past
  the format's 16 MiB length. CIAs are never compressed since, and `tools/packaging/ciacheck.py` compares each CIA's
  code with its ELF.
- **The first replay froze** at field 18,381: a polygon of the game with NaN vertex positions hung the PICA200 for good
  (Azahar's rasteriser drops such triangles). The shader clamps positions to finite values since, and the app watches
  its GPU waits.
- **Threads that share a core slow the main thread.** With the sound worker, the render job, the log writer, the disc
  read-ahead and the where sampler all on core 2, the main thread's waits for sound tripled (28.7 to 83.2 ms a second)
  and ate most of the render job's gain. Each busy core got one purpose: the sound worker moved to core 3 (usable by the
  title, although libctru's header says normal applications cannot create threads there).
- **A system setting can slow the game from far away.** Raising the app's core-1 CPU-time share to 80% for a whole
  session made the game 7% slower (the emulation thread waited longer for the GPU, whose service runs on core 1). The
  share is raised only while a movie plays.
- **Logging is expensive on a console:** the hardware-test build spent about 280 ms in each two-second log flush (12% of
  a run) where Azahar spent 1 ms. A log writer thread on core 1 fixed it (excluded time 97 to 7.6 s per run).
- **The CPU probes** (`probe=1`): an L2 hit about 34 ns, RAM about 162 ns; a preload 128 bytes ahead cuts an
  L2 line from 41 to 17 ns; a call and return about 13 cycles; a float compare and branch 12 cycles against 5 for an
  integer one; a dependent `vmla` 8 cycles, four independent ones 2 each; the direct cache-flush call about 25 us per
  4 KiB against 39 us through the GSP service.
- **The GPU** (`gpu_ab=1`, [design/gpu-ab.md](design/gpu-ab.md)): SSAA off took Emerald Coast act 1 from 46 to 25 ms a
  frame; with every texture replaced by one 8x8 texture it went from 33 to 14 ms, so **texture fetch is the biggest GPU
  cost**. The game's own mip levels followed ([design/rendering.md](design/rendering.md) "Mip levels"). Without SSAA
  the model edges are jaggier and distant ground grainier; the apps default to it off.
- **The emulated sound clock** makes less than a second of sound per second while the game is slow, so a replay's sound
  cuts out below full speed. The app's real-time sound clock keeps it whole while its worker keeps up; earlier play
  sessions had gaps the old counter missed (Red Mountain had seconds of about 905 ms of sound with `underruns 0`); the
  `aud:` line now counts them ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)).
- A hash of the game's state every 3,000 fields costs a 106-162 ms freeze on the console, which is why play sessions
  have none unless they record (`record=1`).

## What each change gave on the console

Every row replays one recorded session (not published) on a New 3DS to field 21,300, matching every checkpoint; measured
October-November 2026; work fps per category. "-": not recorded.

**The exact engine's hardware test:**

| Build | Gameplay | Cutscene | Movie | Menu/loading | All |
|---|---|---|---|---|---|
| the first console build (froze at field 18,381) | 26.5 | - | - | - | - |
| + the NaN fix | 27.9 | 33.6 | about 24 | 35.2 | 31.9 |
| + address groups and the libm natives | - | - | - | - | 33.3 |
| + the hot/cold split alone | 29.7 | 35.6 | 24.2 | 36.5 | 33.7 |
| + the hot/cold split, the link order, register saves, hot globals, the log writer | 30.9 | 36.7 | 25.7 | 37.8 | 34.9 |

(The link order alone gave 33.5 all; the `where:` sampler cost about 1.5%.)

**The hardware test, fast engine** ([design/fast-apps.md](design/fast-apps.md) describes each change):

| Build | Gameplay | Cutscene | Movie | Menu/loading | All |
|---|---|---|---|---|---|
| the first fast build | 34.3 | 41.2 | 27.3 | 41.3 | 38.6 |
| + native movie decoding, the real-time clock, its own link order | 32.0 | 38.7 | **72.6** (98.3% at full speed) | 36.8 | 36.7 |
| + the render job and direct cache flush, the core-1 fix (SSAA on) | 35.2 | 44.7 | - | 43.8 | 41.9 |
| + SSAA off by default | 37.4 | 46.6 | - | - | 44.0 |
| + one purpose per core, `ta_defer` and direct links (SSAA off) | 37.2 (the row above read the same way: 37.0) | - | - | - | - |
| + call links and `aica_bulk`, the game's mip levels, the movie decoder's fix, return links, `cwindex`, the draw glue, `bottom_redraw` | 39.6 | 49.0 | 72.4 | 44.0 | 46.1 |

- The second row's rest-of-game loss was the core-1 share at 80% for the whole session (fixed in the next row).
- Against the build with `ta_defer` and direct links, on the same replay and settings, the last row's build did about 6%
  less work (5.6%; gameplay 7.9%): core-0 cycles per field -5.9%, front-cache lookups per field -73%, data-stall cycles
  -14%, GPU time per picture -41% (the mip levels). In play the same build drew 7.6% more pictures a second at the same
  places (gameplay 20.2 to 21.8; time under 15 pictures a second 13.8% to 5.4%).

## What did not work

- **Function-level regions:** 5-9% slower in Azahar; the later function tier, chosen by density from profiles, gained
  instead (+4.3% overall, +5.8% gameplay on Azahar).
- **The 60 fps aim:** drawing every logic step would need drawn steps 15-27% cheaper even on Azahar; the option stays in
  the PC checks only.
- **Hand-written code at -O2 or split hot/cold** (`HAND_O2`, `HAND_SPLIT`): built, not measured on a console, off by
  default ([ROADMAP.md](ROADMAP.md)).
- **Moving work to another core without moving the rest:** the render job took the render build off core 0 (its share
  of gameplay fell from 9.3% to 0.6%) but gained little until the other threads stopped sharing its core.

## Lessons

- Measure before building: counters, not the first idea, find the real cost.
- A silent fallback needs a loud check: one native at a link target turns every direct link off with a single log line;
  look for `links: N targets verified and watched` after any change to the native sets.
- A test build is not the player's build: judge sound in the app the player runs.
- Time each part of a slow operation before moving it to a thread.
- Disc reads were the biggest cheap win in Azahar (+11.4%): its fixed per-read delay punished small reads, so reads go
  in runs of up to 16 sectors.
- Choose hot regions by density, not by count; the same code then covers 69% of the internal branches instead of 63%.
- Two numbers from different clocks, builds or recordings do not compare; label every number with its device, build and
  date.
