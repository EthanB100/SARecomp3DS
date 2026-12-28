# Hardware test on a real 3DS

The hardware test is a second app, "SA 3DS hardware test" (title ID `000400000FF35F00`, built with `./build.sh
--hwtest`, packed as `sarecomp3ds-hwtest.cia`). It runs the game like the app and replays a recorded session
(`replay.txt`) as fast as the console can, writing detailed logs to a numbered run folder. You copy the folder back to
the PC and read it with the tools in `tools/reports/`.

Differences from the app:

- It always logs and records, and never reads the app's `settings.txt`.
- It reads `test_config.txt` instead of `config.txt` when that file exists, so a test doesn't depend on the player's
  settings. Every key is in [CONFIG.md](CONFIG.md).
- Its top screen shows 400 dots across while the 3D slider is down, the app's 800: `top800=1` in the config or a run
  file gives the app's picture. Such a run needs the slider all the way down, or `stereo=0`: with the slider up the
  picture is in 3D, also with run files made when `top800=1` still switched 3D off.
- A replay never touches your memory card. It uses the card the recording names: none, a blank card, or
  `replay_vmu.bin` if it is that session's card.
- Started without `replay.txt`, it's normal play on the app's card, `vmu_a1.bin`. A `card=0` line keeps the card out.

## What you need

- A New 3DS with Luma3DS and FBI, and the charger.
- `sarecomp3ds-hwtest.cia`, which you build yourself ([BUILDING.md](BUILDING.md), "The hardware test"): it is not
  on the Releases page.
- The game files the app needs, set up as in the [README](../README.md#install) (`tools/setup.sh` lays them out in
  `dist/sdcard`).
- A recording:
  - the yardstick, made on the PC with `SA_TRIFAR=1 SA_OBJFAR=1 SA_HIDDEN=1 SA_UNSEEN=1 tools/yardstick.sh` ([TESTING.md](TESTING.md)),
    so that it runs as the app does; anyone can make it, but it needs the fast PC runner;
  - or a session you record with the app: turn on the Menu's Settings, Log, Session log and Bug-report recording,
    restart, play, and use the `log.txt` it writes (and its `log_vmu.bin`, if any).
- About 50 MB free on the SD card for logs.

## Step 1: prepare the SD card

1. Check that `sdmc:/3ds/dspfirm.cdc` exists. If not, run DSP1 once from the Homebrew Launcher.
2. Check that `sdmc:/3ds/sarecomp/` holds the disc image and the `postpal-main-ram.bin` the recording was made on.
   A replay holds only on that image: the yardstick and the project's recordings were made on the PC installer's
   snapshot, so copy that file there (and keep it). The image the app prepares from the disc at its first start
   differs from it in 138 bytes the game never reads (four of them last into play), enough for every checkpoint to
   differ; the log then says that the start-up image is not the recording's.
3. Copy the recording to `sdmc:/3ds/sarecomp/replay.txt`, and its card, if it has one, to `replay_vmu.bin`.
4. Copy `sarecomp3ds-hwtest.cia` anywhere on the SD card.
5. Turn wireless off, turn the Luma plugin loader off (Rosalina menu, L + Down + Select), connect the charger.

The test's files sit in the same folder as the app's:

    sdmc:/3ds/sarecomp/replay.txt             the recording
    sdmc:/3ds/sarecomp/replay_vmu.bin         its card, if it needs one
    sdmc:/3ds/sarecomp/test_config.txt        optional: read instead of config.txt
    sdmc:/3ds/sarecomp/runA.txt .. runD.txt   optional run files ("The run selector")
    sdmc:/3ds/sarecomp/logs/NNNN/             run folders; logs/latest.txt names the newest

The app ignores `replay.txt` and `test_config.txt`.

## Step 2: install the CIA

1. Start FBI, go to SD, select `sarecomp3ds-hwtest.cia`, choose Install CIA.
2. "SA 3DS hardware test" appears on the HOME Menu. It has its own title ID, so the app stays as it is.

## Step 3: a short run

1. Create `sdmc:/3ds/sarecomp/test_config.txt` with one line: `stop_at=3000`.
2. Start "SA 3DS hardware test" from the HOME Menu, not from FBI.
3. Press nothing for 10 seconds to take Run A.
4. The bottom screen shows boot messages, then the speed and the HUD while the game plays on the top screen.
5. Don't press HOME or POWER. Wait for **DONE - safe to power off**, about two minutes plus the boot.
6. Press START to exit, or power off.

## Step 4: a full run

1. Change the line to `stop_at=0` (the last checkpoint of the recording) or `stop_at=21300`, or delete the file.
2. Start the test again and leave the console alone until DONE. Each start makes a new run folder.

## Step 5: what to copy back

Copy `sdmc:/3ds/sarecomp/logs/` to the PC, and after a crash the matching `crash_dump_*.dmp` from
`sdmc:/luma/dumps/arm11/`.

A run folder holds:

| File | What |
|---|---|
| `boot.txt` | system information and the boot |
| `log.txt` | everything logged, with lines once a second |
| `frames.csv` | one row of timing per field, times in microseconds |
| `shots/` | top-screen screenshots, every 1500 fields and in `shot_ranges` |
| `crash.txt`, `hang.txt` | only after a problem |
| `vmu.bin` | the run's card, when it held saves; leave it out when you send logs |

Never send the whole `sarecomp` folder: it holds your memory card and the game.

## Reading a run

```bash
python -I tools/reports/benchreport.py <run> --scenes <scene map> --end 21300   # speed per category
python -I tools/reports/hwlog.py <run> <run>                                    # compare runs, crashes, hangs
python -I tools/reports/whereprof.py <run> --scenes <scene map>                 # where the time goes
```

The scene map comes from replaying the same recording on the PC with `SA_SCENELOG` ([TESTING.md](TESTING.md)). In the
logs look for:

- one `check: frame N replay match` line per checkpoint, and `hashes N/N bad 0` on the `end:` line. The yardstick ends
  `hashes 30/31 bad 1`: its checkpoint at field 7249 differs by the sign of one flushed zero, which the game can't see.
  Both hold only on the image the recording was made on (step 1);
- in `boot.txt`: `links: N targets verified and watched` (not `direct links are OFF`), `mem: fixed tables ok`,
  `Sound: core req 3 actual 3`, `render_job: worker started, core 2`;
- the `end:` line's `reason`: `done`, `quit`, `user`, `apt-exit`, `script` or `guard`.

Shots of two runs of one replay must be byte-equal. Any other hash or picture difference means something isn't exact:
stop and open an issue with both run folders. One exception: two runs whose logs differ in the `fast: trifar on` or
`off` line, or in `fast: objfar`, have other CPU hashes and instruction counts by design, and `hwlog.py` then compares
their main and sound RAM; where their `fast: hidden on` or `off` lines or their `fast: water` lines differ it compares
sound RAM alone.

Lines you'll meet:

| Line | Says |
|---|---|
| `disc:`, `game:` | which disc image was opened; the identity check ([MODS.md](MODS.md)) |
| `boot:` | how long the start's own work took, and `ms a step:` each part of it: the opcode table, reading the memory image or its packed copy, hashing it, making the packed copy (once), the disc, then the links |
| `probe:` | the test's speed tests at start (`probes`): processor, memory and SD card, there also requests of 16, 64 and 128 sectors from 12 places of the disc image and 512 sectors in a row; `probe: code`: cycles for a line of eight instructions that is not in the instruction cache, with the lines one behind the other and with a line between them that never runs ([design/code-order.md](design/code-order.md)) |
| `sys: config ...`, `config: unknown keys:` | the values in force; keys or values not accepted |
| `engine: fast N <tables>[ sound=real]` | the engine version and generated set; `sound=real` recordings don't replay |
| `sys: replay.txt refused: ...` | why a recording wasn't used |
| `perf:` | once a second: work fps, speed, instruction counts |
| `flush:` | each write to the SD card; `thr 1` means the writer thread did it |
| `aud:` | once a second: sound made per second (`queued`, 1000 is real time), queue depth, `underruns`, worker load (`busy`, `stalls`); `dspfr`, how often the sound chip called libctru's thread (about 205 a second, more on the first line, which counts the start too), and `dspdrop`, the calls it got no answer to in time: 0, or the sound may have crackled there |
| `sound: driver stuck?` | the sound driver stopped taking commands |
| `gpu:` | GPU time per picture, flips and drops. `early`: pictures drawn before their turn (`present_early`), `ready`: those of them the chip had finished when the game asked for them, `nojob` and `nochip`: pictures drawn at their turn as the second core or the chip was not done; `swap A/N`: ms from the game's flip to the change of the screens, the mean of N pictures |
| `rjob: frame` | once a second: the render job on core 2: its time, the longest job, `rest_min_ms` (the least time between a job's end and the moment core 0 wanted it, 0 when core 0 waited), and the strips left to it a picture (none without `stripjob=1`); `most` is the fullest arena so far, of 32,768 vertices, `old` the calls that went the old way; `by_index` the pictures drawn by index (`stripidx`) ([design/fast-apps.md](design/fast-apps.md)) |

## Before a release

The PC checks run the natives in C. Their ARM code runs only on a 3DS or in an emulator, and an emulator's chip is not
the real one (it keeps the sign of a flushed zero, the console does not). So when a native, the generated code or the
fast runtime changed since the last release, the hardware test of the same commit replays a recording on a New 3DS
before the release is published. One run is enough, about nine minutes for 21,300 fields:

1. Run with every speed switch as the game has it. A line in the config or the run file wins over the program, so a file
   from an older version switches off what has come since: copy this version's files over it. Name no switch (`keymix`,
   `njdraw`, `offscreen`, `onepass`, `routines` and their like), or name each with the game's own value
   ([CONFIG.md](CONFIG.md)). Two lines are needed: `whole=1`, which the test leaves off, and `trifar=1` for a recording
   made without it. The log's `sys:` lines say what was in force: a run with `njdraw 3` where the game has 11, or
   `offscreen 0` where it has 7, has not tested what is published.
2. On the `end:` line every checkpoint must hold: `hashes N/N bad 0` when they were logged on a console from the same
   start-up image. With the yardstick, which is made on the PC, field 7249 and no other may differ (above). And `hwlog.py`
   must say that the checkpoints `compared the CPU, main RAM and sound RAM`. That takes a recording made as the game runs
   ("What you need": `SA_TRIFAR=1 SA_OBJFAR=1 SA_HIDDEN=1 SA_UNSEEN=1 SA_WATER=31`). With one made without those rules
   `hidden_draw=1`, `unseen=1` or `water=31` leaves sound RAM alone to compare, and `hidden_draw=0` with `unseen=0` and
   `water=0` compares everything, but not as the game runs.
3. `log.txt` must have `mx vmla: 1152 of 1152`: the matrix library's lean forms take two instructions for equal, and this
   tries them on the chip.

## If something goes wrong

- "Not enough memory ... Install and launch the CIA": you started a `.3dsx` from the Homebrew Launcher. Install the CIA.
- "This release needs a New 3DS": there is no build for the Old 3DS or the original 2DS.
- A crash screen: if it offers a dump, press A, power off, and copy the logs with that dump.
- A freeze: wait a minute. The test writes `hang.txt` after 20 seconds without progress. If the GPU hung, the run
  folder also gets `gpu_cmdlist.bin`.
- "Boot failed - see the log": the line under it gives the reason, such as a disc that isn't the European release or a
  missing track.
- Several `.gdi` files: add `gdi=<file name>` to the config file, or rename yours to `sa.gdi`.
- "Stopped: a memory guard changed": a store ran past the emulated RAM, or the main stack was too small. Open an issue with
  the run folder.

To mark a moment that looks wrong, press L and R together (or SELECT + R): the test saves a screenshot and logs the
field.

## The run selector

One config file serves up to four runs, A to D. At start the bottom screen asks "Run A, B, C or D: press A, B, X or Y
(A after 10 seconds)". The choice reads `runA.txt`, `runB.txt`, `runC.txt` or `runD.txt` after the config file, so its
keys override. The first `#` comment line of each run file is its label on that screen, so start each with a line such
as `# Run C: ssaa on`. The log says which run it was: `sys: run selector C file runC.txt found 1 ...`.

For an A/B, give the run files one differing key. The same replay then gives the same hash checks and equal shots, and
the difference in speed is the key's. Six keys need care:

- `keep_speed`: a replay ignores it and runs as recorded. Compare recordings made with and without it, or play live.
- `tails_follows=0` applies to any replay, but its checkpoints mismatch from the first one by design. Compare work per
  act, not hashes, and use the follower yardstick.
- `trifar`, `objfar`, `hidden_draw`, `unseen`, `tails_once` and `water`: a replay runs in its recording's state unless a file
  names the key, so name it in both run files (`trifar=0` and `trifar=1`, `water=0` and `water=31`). The yardstick replays in
  both states of each; a recording in which a load ends a field sooner does not ([TESTING.md](TESTING.md), "Recordings").
- `busword`: the same, but the other state gives the game other buttons while it uses the memory card: leave it out.

## Thread layout and defaults

Which core runs what is in [ARCHITECTURE.md](ARCHITECTURE.md); the keys that move threads are in
[CONFIG.md](CONFIG.md). The log's `sys: thread cores` line says where each thread ran.

The pad sampler logs one line about a second after start: `sys: pad sampler core N ...: 8 samples in M.M ms ...` when
it reads every pad sample the system takes, or `sys: pad sampler off (<why>)`, in which case the buttons are read once
per field and presses are still held for two fields.

## Where the time goes

Once a second the logs carry a `where:` line: a sampler thread on core 1 wakes about every millisecond, reads which
kind of code the emulation thread is running, and the line gives each kind's share of that second's samples.

```
where: frame N t T samples S v2 x thr x fn x int x nj x mx x lm x mv x nat x ta x prs x snd x gd x log x idle x oth x
pmuph: frame N set S emu c p0 p1 ren c p0 p1 prs c p0 p1
```

| Kind | Meaning |
|---|---|
| `v2`, `thr`, `fn`, `int` | v2 blocks, threaded blocks, function-tier functions, the interpreter |
| `nj`, `mx`, `lm`, `mv`, `nat` | natives: the model draw, matrix, libm and the second game set, movies, the rest |
| `ta`, `prs` | TA capture and render build; present and GPU wait |
| `snd`, `gd`, `log` | waits for sound, the disc, the log |
| `idle`, `oth` | idle skip and the frame limiter; everything else |

`thr` is told from `v2` by the block's address, which the link order blurs; take it as approximate.

`pmuph:` sums the CPU counters over the second per phase (`emu` emulation, `ren` the render hook, `prs` the present).
Counters are off in emulators. `whereprof=0` turns all of these lines off. `tools/reports/whereprof.py` prints them per
scene category with cycles per instruction and cache misses per 1000 instructions.

The hardware test also writes `wherefine:` (the natives' own shares) once a second, and every 10 seconds `wpc:`, a
histogram of the guest PC in 64-byte buckets. `whereprof.py --funcs FILE` joins the buckets to a function list
(`HEXADDR name` lines).

### The app's log

With its log on, the app writes `where:` (without the natives' split), `wpc:` and `wpk:`, plus `pmu:` and, once a
second, `pos: frame N mode M lv L act A ...`, where the player is. That's enough to find the slow stretches of a play
session.

### The kind of the sampled code

After each `wpc:` dump both apps write `wpk:` lines: which of the hot buckets the generated set runs only as threaded
code (`t`) or has no row for (`n`, interpreter or native). Buckets in the overlay area also carry a hash of their 64
code bytes so that stages sharing an address can be told apart. These are the candidates for a better translation
([design/threaded-tier.md](design/threaded-tier.md)).

```
wpk: frame N 8C0565C0:12:t 8C907600:31:t:1A2B3C4D 8C0F1E40:4:n ...
wpk: frame N buckets 240 v 228 t 9 n 3 ... us 310 ... map 1
```

The query reads the tables between fields and changes nothing the emulation reads. `map 1` means the set's row-kind map
was there; make it after every regeneration with `python -I tools/reports/whereprof.py --rowkind-c
source/recomp_fast/recomp_table.c source/recomp_fast/recomp_rowkind.c`. `whereprof.py RUN --table <recomp_table.c>`
prints the `t` and `n` buckets per category and the pin candidates for the next generation.

## More measuring lines (the hardware test)

All logging only; the app has none of them.

- The `where:` line ends with sub-shares: `strip` (copying the natives' strips into the TA capture) and the present's
  steps `p_pres`, `p_bot`, `p_fbeg`, `p_gpuw`, `p_draw`, `p_fend`, `p_flip`, `p_main`, which add up to `prs`.
- `pmu:` rotates ten pairs of CPU events, one second each, where the app rotates the first four: instructions and
  instruction-cache misses, data-cache misses, TLB and branch misses, stall cycles, micro-TLB misses, branches, PC
  changes, load/store stalls, evictions, data-cache accesses. On a New 3DS it also reads four more snoop-control
  counters.
- `swait:` every 10 seconds: the emulation thread's waits for the sound side as a histogram, by kind (`sync`, `hold`,
  `qfull`). Waits bunched near 1 ms mean the worker was asleep.
- libctru's sound thread runs on core 2 of a New 3DS, as in the app. `ndsp_core=0` puts it back on the game's core, to
  measure what it costs there or to hear whether the sound differs ([CONFIG.md](CONFIG.md), "Threads and cores").

## The measuring key draw_skip

`draw_skip` leaves out part of the model drawing so that two yardstick replays, one with the key and one without, show
what that work costs on the console. **The picture is wrong while it's on.** `1` skips the lighting of the models'
points, `2` skips the textured strips sent straight to the GPU, `3` both.

On the PC the game's memory stays equal at every logic step of the yardstick with `3`. That holds for these replays,
not for play. The replay's `check:` lines say `MISMATCH` with the key on, because the hashed memory includes the
drawing's buffers; its pokes and arrivals must stay `0 bad`. Compare `perf:` work fps, `frames.csv` and the `nj` share
of the two runs. The PC runner has the same switch, `SA_DRAW_SKIP`.

## The first pictures drawn by index

`stripidx=1` ([CONFIG.md](CONFIG.md)) tells the graphics chip to pass over four bytes between two corner points. The
chip's descriptions allow it, and a New 3DS XL has drawn a whole replay that way. A chip that does not take it stops at
the first picture, and no emulator shows that. So on any other model begin with one short run:

1. Replay any recording up to its first stage, in 2D, with `stripidx=1` in the run file (`runA.txt`; `2` in `runB.txt`
   and `0` in `runC.txt` save a trip to the PC), never in `config.txt`: an app that stops would stop at every start. The
   line `c3d: frame N first picture drawn by index next` is on the card before that picture; from then on `by_index` in
   the `rjob: frame` lines counts, and the top screen shows the game as ever.
2. If it stops there, the log ends with that line or with `gpu: wait` lines a second later, and the run folder has the
   chip's commands (`gpu_cmdlist.bin`). Then try `stripidx=2`. If that stops too, the key stays at `0`.
3. If it draws, compare `gpu_us` of the three runs, and look at the last number of the line `c3d: at the start: gpu
   regs` (`@4018B4`, how many finished corner points the chip keeps). `0` there means that it keeps none and works every
   shared corner out again.

On the New 3DS XL (2026-12-24) a picture took about 0.5 ms less on the main core and about 0.9 ms less on the chip. In
14 shots up to 5 dots in a hundred differed from the replay without the key, 98 in a hundred of them by 1 or 2 of 255
steps. The key is off because it takes up to 3.3 MB more memory and has had this one short run; its default is
`HW_CFG_STRIPIDX` in `source/platform/3ds/hw.h`.

## The measuring key keymix

Two runs of the same build differ by about 0.1 ms a picture, so one switch at a time takes a run each and small savings
stay hidden. With `keymix=1` one yardstick replay measures every switch of a table (`source/core/keymix.c`) at once:
from picture to picture each one is on or off anew, by a fixed pattern. Both ways of these switches give the same game,
so the checkpoints match as in any replay.

1. Replay the yardstick with `keymix=1`, `trifar=1`, `objfar=1`, `hidden_draw=1`, `unseen=1`, `water=31` and `whole=1` in the
   run file. A switch that is off at the start stays off and is left out: without the next five keys a recording from before
   those rules runs with them off, and the last brings in the routines translated in one piece, which the test leaves off.
   With `hidden_draw`, `unseen` or `water` among the switches the checkpoints compare sound RAM alone. `stripidx` and
   `stripjob`, off by default, come in with `stripidx=1` or `stripjob=1`; one of them, not both: `stripidx` goes first, and
   with both on each does its work in only a part of the pictures. `stripidx` only on a console that has drawn with it before
   ("The first
   pictures drawn by index"). The report repeats the log's line `keymix: left out: ...`: what it names was not measured.
   An `offscreen=0` or `njdraw=7` from an older run file does that.
2. `python -I tools/reports/keymix.py <run folder>`. With `--plain <run folder>`, a replay of the same recording without
   `keymix` (an older build's will do; several may be given), the ranges get a tenth to a fifth smaller.

It prints what each switch saves in ms a picture, act by act and as the mean of the acts, with its 95% range; what the
switch does to the picture after; and whether the parts add up: of every 16 pictures one has all switches on and one
has none. In the first run on a console, with 16 switches, the range was 0.06 to 0.09 ms for the mean of five acts
(0.14 for `trifar`, which changes the instruction count) and 0.1 to 0.2 ms in one act. More switches hardly widen it: 23
instead of 16, by 1% (`tests/keymix_tool_check.py --switches`, with a plain console run).

What to know when reading it:

- Pictures far off the others are held down, as a hiccup of the console is no switch's work. A large saving in few
  pictures looks the same and would read too small. So if any were held down there is a second pair of columns, "none
  held down", whose range holds in either case. If a switch was on in nearly all of the held-down pictures (or in nearly
  none), a line names it: read its second figure.
- A switch's figure is its worth with half of the others on. Two switches that do the same work read half of it each, so
  look at the line about pairs before dropping one. That line also says how large a pair's effect must be to show.
- `stripjob` moves time into the next picture (0.9 ms saved, 1.0 lost there): read its "picture after" too. `stripidx`
  saves in both, if it does what it is for. The table below says how much longer or shorter either makes the job, and
  `--col gpu_us` what they do to the chip's time, which is logged a picture later. The two ways of `stripidx` (1 and 2)
  take two runs without `keymix`: compare `gpu_us`.
- `offscreen` (what lies outside the picture) and `tails_once` also make the job shorter and spare the chip work: read
  their "picture after", the table below and `--col gpu_us` too.
- `unseen` (a model outside the picture left at once) works only in the pictures in which `offscreen` is on: half of the
  mixed ones. With all switches on, as in the game, it saves about twice its figure, and `offscreen` less than its own.
- `njdraw.8` (a mesh set's strips in one piece) does the work of `njdraw.1` too: with it on, that one hardly runs. The time
  samples see its triangles as part of the submit (`nj_tex`), not as the capture's strips (`ta_strips`).
- `offscreen` and `njdraw.8` share a part of their work: a model outside the picture needs no strips, neither in one piece
  nor in parts. The sum of the two figures is right; without one of them the game loses less than its figure, as the other
  then does more.
- `routines.32768` (a light that stands in the library's table many times) shows its worth only after some thirty places in
  one session, parts of the Mystic Ruins and of the Past not counted. The yardstick visits six: a figure near nothing there
  says nothing about a long session ([design/natives.md](design/natives.md), "A light that stands there many times").
- `routines.8`'s figure may be up to 0.015 ms too large: a door that only a mixed run has costs a little. For the same
  reason `routines.768` (a sprite's header) and `routines.12288` (its drawing state and itself) read about 4% too high in
  pictures full of sprites. A native that a whole function calls answers whatever its row says: where `whole` is on, such
  rows count the calls from blocks only.
- These two rows switch two bits at once. While `routines.12288` is on, `routines.768` has almost nothing left to answer, so
  its figure comes from the pictures in which the other is off; and `leaves` also holds the calls with data named
  `0x0C......`. A run tells what small sprites gain together, not what each part does. They are rare in most of the
  yardstick's acts and come by the hundred in the last fight: the two figures say nothing about that fight.
- `objfar` (the placed objects that are far away) keeps what it knows from picture to picture. In a mixed run it begins
  anew in every picture that follows one without it, which costs about half a search: add its "picture after" to its figure.
  The yardstick plays as Sonic, where it saves little; what it is for shows in a replay with Tails as the player.
- `trails` (the glowing trails) has work only while Tails holds his spin attack, while the lights gather for Sonic's Light
  Speed Dash and while they stand round him, and at a few effects like them. The yardstick holds neither: its figure there
  is nothing. Use a recording with both moves.
- `hidden_draw`'s figure is the switch alone. The look at every matrix push stays when the key is off, so both halves pay
  for it; against a version from before the rule it saves less.
- `tails_once` does something only while Tails is the player (or follows and spins his tails). The yardstick is Sonic's:
  for a figure replay a recording made with `SA_TAILS_ONCE=1 tools/yardstick.sh --chain "2:2,2@3000;17,0@3000"`, Windy
  Valley act 3 and Chaos 4 as Tails, or name `tails_once=1` in the run file.
- `water` says something only about a replay of the fight with the fourth Chaos: the yardstick has no sheet of water. There a
  picture with it that follows one without it writes the sheets' records in full once: read its "picture after" too.
- `walkcf.1` and `.4` read too large: off, those searches go step by step, slower than in any release
  ([design/natives.md](design/natives.md), "One pass").
- If the run did not reach its end, the first lines say so. The act that was cut short counts like a whole one.

With the key on, `frames.csv` has a column `mix`, the switches that are on in hex, and the log names the bits
(`keymix: pattern 1 mask 1F rows 1 walkcf.1 2 tails_once ...`) and the scenes (`scene: frame N gameplay Sky Deck act 2`).
Its last columns are about the render job: `extra`, the kind of extra work the picture's job will do (0 without
`keymix=2` or `3`), then a job that has ended: `jobf`, the field in which it was given to the second core, `job_us`, how
long it took, and `extra_us`, the extra work's part of that.

## The price of work on another core

Work that moves to the second core is not free. The cores share the larger cache and the memory, so the main core runs
slower beside it: the strips' triangles (`stripjob`) took 0.88 ms a picture from the main core and cost it 0.99 ms in the
next one. `keymix=2` measures what a millisecond of each kind of work costs. The render job of three pictures in four gets
about 2 ms of useless work at its start, of one kind, by a fixed pattern: arithmetic only, reading from the shared cache,
reading from the main memory, writing, writing and cleaning, or copying triangles as the strips did
(`source/core/extrawork.h` has the amounts). The game, its pictures and its sound stay the same. `keymix=3` does it beside
the mixed switches, in one run.

1. Replay the yardstick with `keymix=3`, `trifar=1`, `hidden_draw=1`, `unseen=1`, `whole=1` and `stripjob=0`. With the
   strips on, a job may get both works at once, and `copy` reads triangles that the second core made itself. In a picture
   drawn by index (`stripidx=1`) `copy` reads triangles that nobody made, from memory the main core has not just written:
   leave it off when it is the price of copying you want.
2. If you can, make a second replay on the same card without `keymix`, with the switches on.
3. `python -I tools/reports/keymix.py <run folder> --plain <the second run's folder>`.

A second table then has one column for each kind and for each switch that changes the job's work: how much longer the job
was, what the main core lost in the next picture, and the price: what it loses for each millisecond of job, and for each
KB read or written. The line under it says whether a job's price can be added up from its parts.

- Read the lines "pictures without sound wait". The hardware test makes its sound in step with the game, so the main core
  waits for it in most pictures, and while it waits a job costs it nothing. A player's game has no such wait. The second
  replay (`--plain`) says which pictures these are. Without it only acts count here in which hardly a picture waits.
- Look whose pictures those are. The heading counts them by act, and the report says so if one act has most of them: on
  the yardstick's route four of five are Windy Valley act 1's, so the line is that act's price and would not show another
  one elsewhere. Final Egg act 1 and Windy Valley act 0 have lines of their own, known to about 0.4 only; Sky Deck act 2
  and Speed Highway act 2 have none.
- To compare acts, let the title's demos run: the hardware test without `replay.txt`, with `keymix=2`, `audio_clock=real`,
  `card=0` and `stop_at=63000`, about 20 minutes without a button, read without `--plain`. The sound then runs by the wall
  time, as in the game, so no picture has that wait: the report says so, and every figure counts (tried in an emulator with
  the first demo, not on a console). The demos are Speed Highway act 0, Ice Cap act 2, Red Mountain act 2, Hot Shelter
  act 0, Windy Valley act 0 and Emerald Coast act 2. The test has no Menu and so no Warp page to other acts. A replay
  cannot do this, because it always makes the sound in step with the game: in the four acts above the wait is 7 to 12 ms a
  picture, and leaving out the mixing (`mix=0`) takes only about a quarter of it.
- A price is known to about 0.05 over all pictures and 0.07 without the sound wait (95% range, ms for each ms).
- "this picture" must be zero for the kinds of extra work: their jobs run beside the next picture. The tool says so if it
  is not. If the picture after the next one is changed too, it says that as well.
- `copy` is there as a check: its loss should be near the 0.99 ms of the strips. Two of three pictures in Speed Highway
  act 2 are too small for it: it reads the same 75 to 130 KB of them more than once, so its price for each KB is too low
  there.
- A loss that sits in few pictures looks like a hiccup and is held down. If any picture was, the price stands there a
  second time with none held down, and a line names the kind whose loss it is.
- Leave the 3D slider down (or set `stereo=0`). In 3D the main core waits for the graphics chip at times, and that wait
  would count as a price. The report says so if it ever waited.
- The work needs 2.4 MB. If the log says `keymix: no extra work: not enough memory for its buffers`, there was none.
- The run is slower than the game: do not read its speed as the game's.

## Where the top screen's pictures lie

`fbvram` ([CONFIG.md](CONFIG.md)) cannot change from picture to picture, so no mixed run measures it. Make two yardstick
replays of one build on one card, `fbvram=0` in one run file and `fbvram=1` in the other, both with `top800=1` (at 400
dots the screen reads half as much). The run file is read after the screens are made; the test then makes them again.
`sys: top screen's pictures` in each log says where they lie. The shots and the `topcmd` columns must be the same.

Read the time of the second logic step (`stamp:` and `st_ev`, "Stamps"), picture by picture: the chip has finished
drawing by then, so the screen's reads are what is left beside it. Two equal runs differ there by about 0.1%. The first
replay of this kind on a New 3DS XL (2026-12-24, at 400 dots, with `ndsp_core=2` as well) took 0.6 ms less for a
picture. Its shots were the same but for single dots, and two runs without the key differ in such dots too.

Then walk through the game on the console. A processor write to video memory ends the program there; the emulator lets it
pass. The first start's page, the title, play, the slider up and down, HOME and back at 800 dots and in 3D, the lid, a
save, the memory-card page, Settings, the exit.

## Probes

`probe=1` runs CPU probes before the game boots, about two seconds, and writes `probe:` lines to `boot.txt`: whether a
thread may be created on core 3, how often the system preempts core 0, the cost of the two cache-flush calls, and
timings of preloads, cold loads, branches and float operations. In Azahar the numbers mean nothing.

## The early depth probe

The graphics chip can drop a dot that lies behind what is drawn already before it reads the texture and works out the
colour. In the last fight a dot of the screen is painted about seven times and three of them are never seen, so this
could save milliseconds. But other projects lost whole tiles of their pictures with it, no document says how it works
inside, and an emulator does not have it. `earlydepth=1` lets the console answer (`earlydepth.h`): when the run is over
and its log is on the card, the chip draws a set of pictures of the game with the test off and on in turn, and every dot
is compared. The game itself never uses it. On a New 3DS XL (2026-12-26) the answer was no: with the test all 13 pictures
of the game came out differently, in both orders (8 of them do not come out the same twice without it either).

The pictures come from the file `earlydepth_pics.bin` in `sdmc:/3ds/sarecomp/`. Without the file only the made-up
pictures are drawn. The file is made from the game: it stays on your own card and PC. To make one:

1. Replay a recording with the hardware test, in an emulator or on a console, with
   `earlydepth_grab=5624,10050,15744` in the run file (fields, rising, at most 16) and `top800=1`. The run writes the
   picture that is drawn at or after each of those fields.
2. `python -I tools/research/earlydepth_pics.py FILE` lists what is in it: solid, cut-out and see-through batches, layers
   a dot. `--out NEW.bin FILE:5624="Sky Deck 3" ...` puts the chosen ones, with names, into one file.

Then put `earlydepth=1` into a run file, best with `top800=1` and `stereo=0`, and the file on the card. The probe
takes about three seconds a picture (an estimate). Do not press HOME meanwhile: the console answers after it. In
`log.txt`:

- `early: VERDICT: yes` or `no`, the probe's last line, with every reason in words. The rule stands in the line above it:
  yes only when every picture of the file, in both orders, and every made-up one comes out the same, and the pictures
  whose names begin with `Perfect Chaos` are drawn at least 2 ms sooner in the mean. A probe that did not run says no too,
  and why.
- `early: next: ...`: on the card before each picture is drawn. If the console freezes for good, the last of these lines
  names the picture that did it.
- `early: made-up picture: near ..., then a farther plane: dots that differ 0`: which shapes of near things the chip
  gets wrong, if any. With `squares of 8` right and `squares of 4` or `lines` wrong, it takes a tile for covered that is
  covered only in part.
- `early: made-up picture: a near plane, then 12 textured ones behind it: ... less for each layer`: what a hidden layer
  of the whole screen costs, and so what the test can save at best.
- `early: picture 3 "...": chip 21.40 ms, with the early test 18.90 (2.50 less); dots that differ 0`: the answer for one
  picture. `off against itself` must be 0, else the chip does not repeat itself and the comparison says nothing. `in 1 of
  4 rounds`: a fault that comes and goes.
- `round 2, the first that differs`, `first dot that differs` and `of the dots looked up`: that round's fault: how much,
  where, which batch it belongs to, its depth function, whether the early test was on for it, and whether something
  see-through or cut out lies before it.
- `near things first`: the same with the solid batches sorted. `by the order alone` counts the dots where two things lie
  at the same depth: they change with the order, whatever the early test does.
- `early: RESULT`: all pictures together.

It draws solid batches that write depth with the test, nothing else: `earlydepth_rule.h` has the rule and why. A list
that the chip does not finish within two seconds ends the probe: the log up to that step is on the card, one recovery is
tried, and if the chip does not come back the bottom screen says to hold POWER (nothing on the way there waits for the
chip). A start that finds the note `earlydepth_note.txt` of such a run leaves the probe out; `earlydepth=2` runs it again.

## Stamps

In gameplay both logic steps and the draw run inside one field and the other field only waits, so per-field times can't
show how a game frame splits. The hardware test stamps the runtime's steps with the system tick: each stop of the
emulation (frame wait, step wait, render wait, other waits, idle loops, interrupts, yields), the ends of logic steps,
and STARTRENDER. Stamps only read the clock; the game is the same with them on, and `whereprof=0` turns them off.

`frames.csv` gets the columns `st_run,st_adv,st_fix,st_nrun,st_nadv,st_pf,st_ps,st_pk,st_po,st_rd,st_lvl,st_ev`; `st_ev`
is the field's event list, `st_lvl` the time in the task that draws the level's own geometry (`0x8C0519C0`), in us. Once
a second the log has a `stamp:` line with the totals and the stamps' own cost.
`python -I tools/reports/benchreport.py <run> --stamps --scenes <map>` splits a game frame per category into the
emulation's parts and lists the intervals between stamped events.

### Where, by kind of field

The sampler also counts its samples by kind of field (`empty` until a STARTRENDER, `render` after) and by phase within
the field. Every 10 seconds the log gets `wfield:` lines and a per-kind PC histogram, `wpcf:`.
`python -I tools/reports/wfield.py RUN [--from N --to N --funcs F]` sums a window.

## Notes

- The checkpoint split time in Emerald Coast stays on the top screen with `hud=bottom`. The game draws it at a
  different depth than the HUD; that's expected.
- `hud_name=1` writes the boss's name over the gauge. Only Chaos 0 has been checked; report a wrong name with the boss,
  character and what was shown.
- Bottom-screen pictures: name your pictures `NN_anything.png`, with `NN` from the list in
  `tools/packaging/mkbottom.py`, or `Anything (LL).jpg` with the game's level number, and add `_act2` for one act. Run
  `python -I tools/packaging/mkbottom.py "<picture folder>" <out folder>` (`--dim 0.8` for brighter, `--preview <png
  folder>` to look) and copy the `.bg` files to `sdmc:/3ds/sarecomp/bottom/`. They're read at start. Never commit
  them.
- The progress bar follows the course through the stage's objects. In acts whose goal isn't known it stops at 95% until
  the act ends. It isn't shown for Knuckles and Big, in bosses, fields and cutscenes. Report a bar that stands still
  while you run, jumps ahead or never reaches the flag, with the stage, act and character.
- GPU time (`gpu_us`, the `gpu:` lines) covers both screens and supersampling. For the top screen alone, run with
  `hud=top` and `ssaa=0`.
- With `present_early` (the default) `prs`, `gpu_us` and the drawing's other columns stand in the field that drew the
  picture, often one or two before the one that shows it, and a picture that was done before its turn lacks the copy to
  the screen (about 0.5 ms) in `gpu_us`. In a replay the game then waits longer for the sound worker (`syncw`): the drawing
  used to lie before that wait. The replay's time grows by it, the work does not; in play there is no such wait. Compare
  with older logs at `present_early=0`.
- A frame in `frames.csv` is one field, 1/59.94 s (1/50 s with `video=50`).
- `frames.csv`'s `topcmd` and `topw` are the field's hash of the top screen's command words, with the words that
  hold an address left out, and their number (`0,0`: no top picture in that field). Two builds that draw the same
  pictures give the same values; a picture shown a field earlier or later in one run is a timing difference. A picture
  drawn by index has other words than the same picture made of triangles: compare runs with the same `stripidx`. The
  run's end has `s3d: entries` (how often each part of the 3D code ran, and what of it was made at the start; all
  `0` in a build without 3D code) and `topcmd: end` (the run's sum). `hwlog.py <run> <run>` compares them.
- The change between the flat picture at 800 dots and 3D without a hand on the slider: three runs of one replay, `flat`
  (`top800=1`, `stereo=0`), `pair` (`top800=0`, `stereo_force=15`, the slider up) and `mix` (`top800=1`,
  `top_switch=60`). `hwlog.py flat pair mix` says how many of the mix's pictures have the words of one or the other run.
  About 5% of the fields differ between any two runs, because the bottom screen's redraw follows the clock. Beyond that
  only the field of a change back to flat should match neither run: the last pair and the first flat picture both fall
  into it, and the next picture's field has none.
