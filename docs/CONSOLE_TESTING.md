# Hardware test on a real 3DS

The hardware test is a second app, "SA 3DS hardware test" (title ID `000400000FF35F00`, built with `./build.sh
--hwtest`, packed as `sarecomp3ds-hwtest.cia`). It runs the game like the app and replays a recorded session
(`replay.txt`) as fast as the console can, writing detailed logs to a numbered run folder. You copy the folder back to
the PC and read it with the tools in `tools/reports/`.

Differences from the app:

- It always logs and records, and never reads the app's `settings.txt`.
- It reads `test_config.txt` instead of `config.txt` when that file exists, so a test doesn't depend on the player's
  settings. Every key is in [CONFIG.md](CONFIG.md).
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
  - the yardstick, made on the PC with `tools/yardstick.sh` ([TESTING.md](TESTING.md)); anyone can make it, but it
    needs the fast PC runner;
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
stop and open an issue with both run folders.

Lines you'll meet:

| Line | Says |
|---|---|
| `disc:`, `game:` | which disc image was opened; the identity check ([MODS.md](MODS.md)) |
| `sys: config ...`, `config: unknown keys:` | the values in force; keys or values not accepted |
| `engine: fast N <tables>[ sound=real]` | the engine version and generated set; `sound=real` recordings don't replay |
| `sys: replay.txt refused: ...` | why a recording wasn't used |
| `perf:` | once a second: work fps, speed, instruction counts |
| `flush:` | each write to the SD card; `thr 1` means the writer thread did it |
| `aud:` | once a second: sound made per second (`queued`, 1000 is real time), queue depth, `underruns`, worker load (`busy`, `stalls`) |
| `sound: driver stuck?` | the sound driver stopped taking commands |
| `gpu:` | GPU time per picture, flips and drops |

## If something goes wrong

- "Not enough memory ... Install and launch the CIA": you started a `.3dsx` from the Homebrew Launcher. Install the CIA.
- "This release needs a New 3DS": there is no Old 3DS build.
- A crash screen: if it offers a dump, press A, power off, and copy the logs with that dump.
- A freeze: wait a minute. The test writes `hang.txt` after 20 seconds without progress. If the GPU hung, the run
  folder also gets `gpu_cmdlist.bin`.
- "Boot failed - see the log": the line under it gives the reason, such as a disc that isn't the European release or a
  missing track.
- Several `.gdi` files: add `gdi=<file name>` to the config file, or rename yours to `sa.gdi`.
- "Stopped: the memory guard after the emulated RAM changed": a store ran past the emulated RAM. Open an issue with the
  run folder.

To mark a moment that looks wrong, press L and R together (or SELECT + R): the test saves a screenshot and logs the
field.

## The run selector

One config file serves up to four runs, A to D. At start the bottom screen asks "Run A, B, C or D: press A, B, X or Y
(A after 10 seconds)". The choice reads `runA.txt`, `runB.txt`, `runC.txt` or `runD.txt` after the config file, so its
keys override. The first `#` comment line of each run file is its label on that screen, so start each with a line such
as `# Run C: ssaa on`. The log says which run it was: `sys: run selector C file runC.txt found 1 ...`.

For an A/B, give the run files one differing key. The same replay then gives the same hash checks and equal shots, and
the difference in speed is the key's. Two keys change the game and need care:

- `keep_speed`: a replay ignores it and runs as recorded. Compare recordings made with and without it, or play live.
- `tails_follows=0` applies to any replay, but its checkpoints mismatch from the first one by design. Compare work per
  act, not hashes, and use the follower yardstick.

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
- The test key `ndsp_core` moves libctru's sound thread off the game's core, to measure what it costs
  ([CONFIG.md](CONFIG.md), "Test keys").

## The measuring key draw_skip

`draw_skip` leaves out part of the model drawing so that two yardstick replays, one with the key and one without, show
what that work costs on the console. **The picture is wrong while it's on.** `1` skips the lighting of the models'
points, `2` skips the textured strips sent straight to the GPU, `3` both.

On the PC the game's memory stays equal at every logic step of the yardstick with `3`. That holds for these replays,
not for play. The replay's `check:` lines say `MISMATCH` with the key on, because the hashed memory includes the
drawing's buffers; its pokes and arrivals must stay `0 bad`. Compare `perf:` work fps, `frames.csv` and the `nj` share
of the two runs. The PC runner has the same switch, `SA_DRAW_SKIP`.

## Probes

`probe=1` runs CPU probes before the game boots, about two seconds, and writes `probe:` lines to `boot.txt`: whether a
thread may be created on core 3, how often the system preempts core 0, the cost of the two cache-flush calls, and
timings of preloads, cold loads, branches and float operations. In Azahar the numbers mean nothing.

## Stamps

In gameplay both logic steps and the draw run inside one field and the other field only waits, so per-field times can't
show how a game frame splits. The hardware test stamps the runtime's steps with the system tick: each stop of the
emulation (frame wait, step wait, render wait, other waits, idle loops, interrupts, yields), the ends of logic steps,
and STARTRENDER. Stamps only read the clock; the game is the same with them on, and `whereprof=0` turns them off.

`frames.csv` gets the columns `st_run,st_adv,st_fix,st_nrun,st_nadv,st_pf,st_ps,st_pk,st_po,st_rd,st_ev`; `st_ev` is
the field's event list. Once a second the log has a `stamp:` line with the totals and the stamps' own cost.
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
- A frame in `frames.csv` is one field, 1/59.94 s (1/50 s with `video=50`).
