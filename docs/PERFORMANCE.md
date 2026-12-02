# Performance

The game is CPU-bound almost everywhere on a New 3DS. Ordinary gameplay runs at about 22 fps, where 30 is full speed.
The hardware test's replay of the six slowest acts runs at 40.6 work fps on average (about 20 fps), and is at full
speed 12% of the time. Movies play at full speed. Open ideas are in [ROADMAP.md](ROADMAP.md).

## What a speed change must keep

Given the same button presses, the game must play out the same way, glitches included, so that no player can tell the
difference in play or timing. The emulated machine's own bookkeeping (counters, scheduling, the exact commands sent to
the GPU) is not a goal in itself, but the game can depend on it, and that is why the gates exist: a change that keeps
every line of [TESTING.md](TESTING.md) identical can't change the game.

Every speed change runs the checks its kind of change needs ([TESTING.md](TESTING.md), "Which checks a change needs").
A change a player could see or feel, such as a skipped picture or a changed timing, ships as an option that is off by
default.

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
- With 2x2 supersampling the GPU needed about 45 ms a frame in a busy stage, 25 without, which is why it's off by
  default.
- Threads that share a core slow the main thread, so each busy core has one job: emulation on 0, helpers on 1, the
  render job on 2, sound on 3.
- A state checkpoint costs a freeze of about 0.1 s, so play sessions have none unless they record.

## What didn't work

- Function regions chosen by size were slower; regions chosen by profile density became the function tier.
- Drawing every logic step for 60 fps would need each step much cheaper than it is; the mode stays in the PC checks.
- Moving the render build to another core gained little until the other threads stopped sharing that core.
