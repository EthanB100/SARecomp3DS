# Hardware test on a real 3DS

The target is the New 3DS. The hardware test is a second app, "SA 3DS hardware test" (`000400000FF35F00`, built with
`./build.sh --hwtest`, packed as `sarecomp3ds-hwtest.cia`; purple icon), next to the app itself ("Sonic Adventure",
`000400000FF35E00`). It runs the game the same way as the app and adds the run selector, the stamps, the probes and the
GPU A/B knobs. Both apps keep every file in one folder, `sdmc:/3ds/sarecomp/`, next to the game files; file names on this
page without a folder are in it. Every config key and its default is in [CONFIG.md](CONFIG.md).

The hardware test plays back a recorded play session (`replay.txt`) as fast as the console can. It writes detailed logs
to the SD card, always: it ignores `log=0`, never asks the app's first-start question and never reads the app's
`settings.txt`, so its runs repeat. It reads `test_config.txt` instead of the player's `config.txt` when that file
exists, so a test's runs do not depend on the player's settings either. You copy the logs back to the PC, where
`tools/reports/hwlog.py` compares them with the same run in the Azahar emulator.

**Your saves.** A replay never reads or writes your memory card: it runs with the card its recording names (the `vmu:`
line of `replay.txt`): none for recordings made without a card, a blank card for a session that started with one, and
for a session that started from saved data the file `replay_vmu.bin`, but only if it is that session's card (same
hash). A missing or different `replay_vmu.bin` gives a blank card and a warning, and the replay then stops matching the
recording once the game reads the card. **Started without `replay.txt`, the hardware test is normal play on the
app's own card `vmu_a1.bin`** (the boot screen says `No replay.txt: normal play, not a benchmark.`): it loads that card
and saves to it in place, as the app does. A `card=0` line in `test_config.txt` or a run file keeps the card out
(nothing read or written; the boot screen says `No memory card (card=0): no saves.` and the bottom screen `NO SAVE`
beside the fps; [CONFIG.md](CONFIG.md), "Test keys"). The test writes only into `sdmc:/3ds/sarecomp/` (its run folders
under `logs/`, `logs/latest.txt` and `logs/next.txt`, and the card in normal play) and never touches other games.

Recording a session with the app: the app keeps no log by default, and a recording lives in the log. Turn on the
Menu's Settings, Log, Bug-report recording (it needs the Session log on as well, and writes `record=1` and
`audio_clock=emulated` into `settings.txt`), or put `record=1` and `audio_clock=emulated` in
`sdmc:/3ds/sarecomp/config.txt` (with no `log=` line in either file, `record=1` turns the log on; `log=0` turns the
recording off; [CONFIG.md](CONFIG.md), `log`), then restart the app (the app's logs are no recordings otherwise: no
start time, no inputs, no card copy, no checkpoints; and a log made on the app's default real-time sound clock,
` sound=real` on its `engine:` line, is refused by every replay). The log `sdmc:/3ds/sarecomp/log.txt` is then a
recording, and a session from saved data also writes the card it started from to `log_vmu.bin` next to it (the next
launch moves both to `log_prev.txt` and `log_prev_vmu.bin`, so a crashed session's pair is kept). Copy that `log.txt`
as `replay.txt` and its `log_vmu.bin` as `replay_vmu.bin` in the same folder for the hardware test (the app itself
ignores `replay.txt`: it never replays). A `replay.txt` without the start time (`rtc: base`) is refused: `replay.txt not
used: not a recording`. The hardware test always records; in a run folder
the card is `vmu.bin`.

The app keeps a copy of the save from before the session's first save in `vmu_a1.bak`. If `vmu_a1.bin` cannot be
read at start, the game says so before it starts and plays without saving (press A); the card files are left as they
are. The same happens when `vmu_a1.bin` is missing but `vmu_a1.bak` is there: copy `vmu_a1.bak` to `vmu_a1.bin` to get
those saves back, or delete `vmu_a1.bak` to start a new card. A save is written to the SD card as soon
as the game finishes it (while it still shows "NOW SAVING").

## What you need

- A recording. Make the yardstick on the PC with `tools/yardstick.sh` (the warp bot plays it, so anyone can make it;
  it needs the fast PC runner, so a generated fast set, [BUILDING.md](BUILDING.md); [TESTING.md](TESTING.md), "The
  yardstick"; on a console it ends with one expected mismatch, below), or record your own session with the app (Menu, Settings, Log, Bug-report
  recording) and use its `log.txt` as `replay.txt`. The project's own recordings are not published.
- A New 3DS with Luma3DS and FBI.
- The file `sarecomp3ds-hwtest.cia`, which you build yourself (do not pass it on).
- The file `replay.txt` (the recorded session), for `sdmc:/3ds/sarecomp/replay.txt`. The hardware test refuses a
  recording made by another version of the app, or one made with real-time sound: it would not match (the screen says
  `replay.txt not used:` and why, the log has the details; `replay_any=1` skips the version check).
- The charger.
- About 1.4 GB free on the SD card for the game files, plus about 50 MB for logs.

## Step 1: prepare the SD card (once)

1. DSP firmware: the file `sdmc:/3ds/dspfirm.cdc` must exist. If it does not,
   run DSP1 once from the Homebrew Launcher. It creates the file.
2. Game files: the folder `sdmc:/3ds/sarecomp/` must contain:
   - `sa.gdi` and its tracks `track01.bin`, `track02.raw`, `track03.bin`
     (Sonic Adventure PAL v1.003, MK-5100050; track names bare or in quotes),
   - `postpal-main-ram.bin` (exactly 16,777,216 bytes: the RAM snapshot, README, What you need).

3. Copy `replay.txt` into `sdmc:/3ds/sarecomp/` (and its `replay_vmu.bin`, if it has one).
4. Copy `sarecomp3ds-hwtest.cia` anywhere on the SD card.

The SD card then holds:

    sdmc:/3ds/dspfirm.cdc                     DSP firmware (sound)
    sdmc:/3ds/sarecomp/sa.gdi                 the disc's .gdi
    sdmc:/3ds/sarecomp/track01.bin            its tracks (track03.bin is the 1.1 GB data track)
    sdmc:/3ds/sarecomp/track02.raw
    sdmc:/3ds/sarecomp/track03.bin
    sdmc:/3ds/sarecomp/postpal-main-ram.bin   the RAM snapshot
    sdmc:/3ds/sarecomp/config.txt             optional: the app's options (the test reads it too, below)
    sdmc:/3ds/sarecomp/bottom/*.bg            optional: bottom-screen pictures (see Notes)

and, in the same folder, the hardware test's own files and the app's:

    sdmc:/3ds/sarecomp/replay.txt             the recording (its header has an engine: fast line)
    sdmc:/3ds/sarecomp/replay_vmu.bin         its card, if the recording needs one
    sdmc:/3ds/sarecomp/test_config.txt        optional: read instead of config.txt when it exists
    sdmc:/3ds/sarecomp/runA.txt .. runD.txt   the run files ("The run selector" below)
    sdmc:/3ds/sarecomp/logs/NNNN/             its run folders; logs/latest.txt names the newest
    sdmc:/3ds/sarecomp/vmu_a1.bin             the app's memory card (and vmu_a1.bak): your saves
    sdmc:/3ds/sarecomp/log.txt                the app's session log (and log_prev.txt), when its log is on
    sdmc:/3ds/sarecomp/settings.txt           the app's menu Settings (the hardware test never reads it)

Which `.gdi` the game opens: files whose names start with a dot are skipped
(macOS leaves `._sa.gdi` next to the real one); a `gdi=<file name>` line in
`config.txt` (in the hardware test: in `test_config.txt` when that file
exists) names the file; else `sa.gdi`; else the only `.gdi` in the folder.
With several and none of these, the game lists them and refuses to start.

Before a run:

- Turn wireless off.
- If the Luma plugin loader is on, turn it off in the Rosalina menu
  (L + Down + Select).
- Connect the charger.

## Step 2: install the CIA

1. Start FBI from the Homebrew Launcher.
2. Go to SD, select `sarecomp3ds-hwtest.cia`, choose Install CIA.
3. Exit FBI. The title "SA 3DS hardware test" (purple icon) is now on the HOME Menu.

To update later, install the new CIA the same way. It replaces the old hardware test only: it has its own title ID
(`000400000FF35F00`), so the app (`000400000FF35E00`, "Sonic Adventure") on the same 3DS stays as it is. To remove
it: FBI > Titles > the title > Delete Title.

The app ignores `replay.txt`, so a recording left in the folder never takes over the app's next start. Delete
`replay.txt` when the tests are done if you want to start the hardware test for normal play. A `.3dsx` of this app is
`sarecomp3ds-hwtest.3dsx`, so copying it to `sdmc:/3ds/` never replaces the app's `sarecomp3ds.3dsx`.

## Step 3: short test run first

1. Create the file `sdmc:/3ds/sarecomp/test_config.txt` (the hardware test reads it instead of
   `sdmc:/3ds/sarecomp/config.txt` when it exists; the app never reads it) with this one line:

       stop_at=3000

2. Start "SA 3DS hardware test" from the HOME Menu. Do not use FBI's launch option. It
   first asks which run to start ("The run selector" below): press nothing
   for 10 seconds to take Run A.
3. The CIA runs in the New 3DS's 124 MB mode: there is no restart.
4. The bottom screen shows boot messages, then the game starts on the top
   screen. While the game runs, the bottom screen shows only the speed (fps)
   and, in levels, the game's HUD; everything else goes to the log.
5. Do not press HOME or POWER while it runs. (HOME works on the New 3DS but would
   pause the run.)
6. Wait until the bottom screen says **DONE - safe to power off**. At the New 3DS's
   present speed (35 to 42 work fps on average) frame 3000 comes after roughly
   two minutes of replay, plus the boot.
7. Press START to exit, or simply power off. The console may restart.
8. Copy the logs to the PC (see Step 5). To report a problem, open an issue with the run folder (CONTRIBUTING.md,
   Reporting a problem).

## Step 4: full run

1. Edit `test_config.txt`: change the line to `stop_at=0`, or delete the file.
   The run then stops at the last checkpoint in `replay.txt`. A line
   `stop_at=21300` stops it at field 21,300 instead (about 12 minutes).
2. Start the game again, as in Step 3.
3. Leave the console alone with the charger connected.
4. Wait for **DONE - safe to power off**, then copy the logs.

Every start makes a new log folder, so nothing is overwritten.

## Step 5: what to copy back

What these files hold, and what the app writes: README.md, "What the builds write to your SD card". Copy these to the
PC:

- the folder `sdmc:/3ds/sarecomp/logs/` (one numbered folder per run),
- after a crash, this app's Luma crash dump: the `crash_dump_*.dmp` in `sdmc:/luma/dumps/arm11/` whose file time is
  the crash's (Luma keeps every title's dumps in that folder; copy only ours).

Never copy or send the whole `sarecomp` folder: it also holds your memory card (`vmu_a1.bin`, `vmu_a1.bak`,
`vmu_a1.tmp`), the app's card copies (`log_vmu.bin`, `log_prev_vmu.bin`, `replay_vmu.bin`) and the game files. A run
folder holds `vmu.bin` whenever the run's card had saves: your own card in normal play (no replay), the recording's card
(`replay_vmu.bin`) in a replay. Leave it out when you send the logs.

A run folder contains:

- `boot.txt`: system information, written right at the start.
- `log.txt`: everything the game logged, plus a line per second.
- `frames.csv`: one line of timing data per game frame (`# sarecomp frames v2` in its first line). Every time in it
  is in microseconds (`tick_hz 1000000`; `3ds_hz` is the console's tick); a frame's end is `t0_us` from the first line
  plus the `wall` of every frame up to it, exactly; `flags` has no leading zeros. `gpu_us` is the GPU time of the
  pictures that finished since the line before (flag bit `0x8000000` says one did; 0 without it).
- `shots/`: screenshots of the top screen (every 1500 frames, and every frame of `shot_ranges`).
- `crash.txt` or `hang.txt`: only if something went wrong.

Lines worth knowing in these files:

- `disc: NAME (N .gdi files in the folder)`: the disc that was opened (see
  Step 1); with several, the others follow as `disc: also in the folder, not
  used: ...`.
- `game: snapshot ... check N`: the boot's identity (docs/MODS.md); a
  refused snapshot or disc is the last line before `boot: dc_boot FAILED`.
- `sys: heap ... ram NK guard 4K at ADDR`: the emulated RAM, then a 4 KiB
  guard gap that is checked once per second.
- `config: line N longer than 319 characters ignored`: that line of the
  config file was skipped whole.
- `config: unknown keys: <key or key=value> ...`: the keys the app does not
  know, whole (the end of the `sys: config` line lists them too, where the
  line may be cut); only when there are some. `sys: bottom fps N`: the
  `bottom_fps` setting.
- `flush: frame F n K bytes B ms X maxms Y thr W sync S chk C wlog L wcsv V
  qwait Q qwaitms QM iowait I iowaitms IM trunc T drop D`: one write to the SD
  card (the one before this line), its bytes and milliseconds, the longest so
  far. `thr 1`: the log writer thread wrote it (the game did not wait for
  it); `thr 0`: the game's thread did. Its parts: `sync` waiting for the sound
  worker first (`thr 0` only), `chk` the save-state check (emulators only),
  `wlog` the `log.txt` write, `wcsv` the `frames.csv` write. Totals so far:
  `qwait`/`qwaitms` how often and how long the game waited for the writer (a
  buffer half nearly full, or everything to the card before the end, HOME or
  sleep), `iowait`/`iowaitms` how often and how long a screenshot or another
  file waited while the writer wrote. `trunc` counts log lines cut at 767
  characters, `drop` lines lost because the buffer was full (a full or
  failing card: `error` follows).
- `aud: frame F clock real queued Q ms/s depth A-B ms target T underruns U ... dmafall D late L busy B piecemax P
  stalls S stallms M slider3d Z`: the sound, once a second, with the real-time sound clock (the play app's default).
  `queued` is the ms of sound made per second (1000 = real time), `depth` the lowest and highest queue the sound
  worker saw (85 or more is normal; 12 is the floor: the queue held only the 512 samples just made), `underruns` the
  gaps of about 5 ms (one DSP frame) or more that the worker saw: the queue was empty when it looked (each one fades
  the next sound in over 6 ms). `late`: the times the worker queued
  sound when the DSP had less than one of its frames left, so a shorter gap is likely (an estimate; no fade). The
  worker makes sound in pieces of 64 samples (about 1.5 ms of sound): `busy` is the wall time inside its pieces, in ms
  a second (1000 = the whole second; time the worker was off its core in the middle of a piece counts too),
  `piecemax` the longest piece of the second (ms), `stalls` the pieces over 3 ms and `stallms` their time in ms a
  second. `slider3d` is the position of the 3D slider (0.00 to 1.00). These are timing counters and a slider position:
  no input and nothing personal. How to read them, in the seconds where `queued` is under 1000 and `holds` is 0 (a
  line with `holds` above 0, such as the first after the Menu, counts its pieces over a longer time than the
  second it divides by): sound is lost in gaps (`underruns` + `late`) and in total by what `queued` lacks to 1000.
  While the worker is behind it works without a break, so `busy` reads 800 to 1000 whatever the cause; `stalls`,
  `stallms` and `piecemax` tell the causes apart. **The worker lost its core** to something else: `stalls` in the
  tens, `piecemax` of 5 ms or more, and `stallms` about as large as what `queued` lacks to 1000. **The sound itself
  was more work than one core**: `stalls` 0 or a few, `piecemax` under about 3 ms, and `busy` minus `stallms` near
  1000. A core taken in slices under about 2 ms looks like the second case: the fields cannot tell them apart. The
  line ends with `ch C quiet Q lazy Z paid P keyons K far F`: the mixer's channels a sample (all, of them stepped quietly, of those stepped lazily), the nibbles a second the
  lazy ones' owed decoding took, key-ons a second, and the sound CPU's accesses a second at 0x810000 and above (only
  the 24-bit decode serves them: the sound driver's walk after a sound the stage's bank lacks,
  [design/sound.md](design/sound.md) "The ARM7's address space"). **A stuck sound driver** shows as `ch` frozen at
  one value, `keyons` 0, `dma` 0 and `muted` in the thousands while a stage plays, and the `perf:` line's `arm7k`
  growing by about 3,000 to 4,400 a second (128 instructions a sample of the sound made) instead of about 1,100 to
  1,200; the first such second also logs `sound: driver stuck? frame F: N ARM7 instructions a sample, pc P lr L r2
  R` once. `far` above 0 in Sand Hill with everything else normal means a sound request the stage's bank lacks
  came and passed (with the 24-bit decode the driver's walk ends at once).
- `end: ... reason R`: why the run ended (`done`, `quit`, `user`,
  `apt-exit`, `script`, or `guard`, see below).
- `resume: v1 ...` (Azahar only): a save state was loaded, so the SD card holds what another timeline wrote. The
  session goes on in the next run folder, whose `log.txt` starts with this record: the parent folder, how many of
  its `log.txt` and `frames.csv` bytes belong to this timeline and their CRC-32 (`frames.csv` starts with a `#`
  record line). The app writes the record into its one `log.txt`, after what the other timeline wrote.
  Joining parent and child into one log is left to the reader: no tool here does it (`source/platform/3ds/hwlog.c`
  describes the records).
- `engine: fast 3 <tables> fast[ sound=real]` in the log header (the engine ABI, the generated set linked: `exact`,
  `untimed` or `untimed-slices`, and whether the real-time sound clock was on; a recording with `sound=real` cannot be
  replayed); `sys: fast config card C replay_any N audio_clock X audio_hold_ms N refused ...` (`card 1`, or `0` with
  `card=0`; the app's own keys, and the one it refuses: `fps60`; `audio_hold_ms 0` means the
  default, 250); `sys: audio_clock real|emulated` (what was used, and `sys: audio_clock emulated: replay.txt is replayed
  ...` when a replay forced it); `sys: replay.txt engine E abi N sound S; this build: engine fast abi M` (what the
  recording's header says), then `sys: replay.txt refused: ...` (a recording of another engine or version, or one made
  on the real-time sound clock, not replayed; the screen shows the same reason) or `sys: replay.txt: engine check
  skipped (replay_any=1)`; in the hardware test, `sys: run selector X file runX.txt found F lines N chosen by B after T
  ms`.

## If something goes wrong

- **"Not enough memory ... Install and launch the CIA"**: you started a
  `.3dsx` from the Homebrew Launcher on a New 3DS: the CIA runs in its 124 MB
  mode.
- **"This release needs a New 3DS"**: a build with the full recompiler tables was
  started on an Old 3DS. There is no Old 3DS build.
- **A crash screen (Luma or "An exception occurred")**: if it offers to save
  a dump, press A. Then power off. Copy the logs and this crash's Luma
  dump (the `crash_dump_*.dmp` of that time). The file `crash.txt` in the
  run folder has the details.
- **The game freezes**: wait one minute. The game writes `hang.txt` by itself
  after 20 seconds without progress. Then hold POWER to switch off and copy
  the logs. A long disc load can look like a freeze; the log notes when it
  continues. If the picture stopped because the 3DS's graphics chip never
  finished a frame, the game tries once to carry on after 2 seconds, and the
  run folder also gets `gpu_cmdlist.bin`: copy it with the logs.
- **The screen stays black after the restart**: hold POWER to switch off.
  Copy `sdmc:/3ds/sarecomp/logs/` anyway. `boot.txt` shows how far it got.
- **"Cannot write logs to the SD card"**: the card is full or write-locked.
- **"Boot failed - see the log"**: the line under it is the reason (the
  core's last log line), for example a RAM snapshot or disc that is not PAL
  v1.003 (docs/MODS.md, `disc_check`), or a disc that cannot be opened:
  `could not open disc <path>: <reason>`, such as `cannot open track03.bin
  (the data track)` or `track 3: unsupported sector size 2336 (2048 or 2352)`.
- **"N .gdi files in sdmc:/3ds/sarecomp"** with a list: name the disc with
  a `gdi=<file name>` line in `config.txt` (in the hardware test: in
  `test_config.txt` when that file exists), or rename it to `sa.gdi`.
  **"gdi=... not found"**: that line names a file that is not there.
- **"Stopped: the memory guard after the emulated RAM changed"**: the run
  stopped itself (end reason `guard`; the log has `error: main stack
  overflow or RAM-end overrun into the guard gap (offset N)`). This is a bug
  in the app, or with a mod, its code storing past the end of RAM (the stock
  game never does; a host replay of the session shows that case as `mem:
  frame N: a guest store reached the pad after RAM`): open an issue with the
  run folder (CONTRIBUTING.md, Reporting a problem). START exits.

You can mark a moment that looks wrong: press L and R together during the
replay (or SELECT + R). The game saves a screenshot and notes the frame.

## config.txt options

Every key, with its default: [CONFIG.md](CONFIG.md).

## The run selector (the hardware test)

One title and one config file (`test_config.txt`, else `config.txt`) serve a test set's runs, up to four, A to D. At
start, before anything is logged or booted, the bottom screen asks **"Run A, B, C or D: press A, B, X or Y (A after 10
seconds)"** and lists each run with the label its file gives itself: the first `#` comment line of `runA.txt` ..
`runD.txt` (33 characters fit; the parser skips comments), else `runX.txt over test_config.txt` (`runX.txt over
config.txt` without a `test_config.txt`), or `test_config.txt only, no runX.txt` (`config.txt only, no runX.txt`) when
the file is missing. After the choice the screen says `Run X (runX.txt read)` or `Run X (runX.txt missing)`. So a test
describes its own runs: start each run file with a line such as `# Run C: ssaa on`. B, X or Y counts while it is held
(hold it while the title starts) or pressed during the 10 seconds; A needs a new press after the first second (the title
is usually started with A, and that press is still down at the first scan); nothing pressed for 10 seconds is Run A. The
choice reads `runA.txt` (A), `runB.txt` (B), `runC.txt` (X) or `runD.txt` (Y) **after** the config file: same parser and
range checks, its keys override the config file's (a missing file means the config file alone). Keys that `main()` has
used before the screen exists (`linear_cap_mb`) belong in the config file; `tsort`, `tlocal` and `functier` are applied
again after the choice. The log says which run it was, in boot.txt as well: `sys: run selector C file runC.txt found 1
lines 6 chosen by X after 2310 ms label "Run C: ssaa on"` (the letter, the file, whether it was there, how many key
lines it had, the button, the wait, the label). The `sys: config` line that follows shows the values after the override.
The wait is not part of the log's times (they start after the choice). Platform code only: the emulation does not depend
on the choice except through the keys the file sets. The app has no selector.

A test that compares two settings gives the runs files that differ in one key only (the same replay then gives the same
hash checks and byte-equal shots, and the difference of `where:`, `frames.csv` and the per-field work is the setting's).
**Keep game speed** (`keep_speed`, [design/lag-step.md](design/lag-step.md)) is the exception: it changes the game's
state, so a replay ignores the key and runs as its recording did. For its console A/B, replay a recording made with
the step on (the PC's `SA_LAGSTEP` with scripted wishes, as the gate `lag-replay` makes one) against one made with it
off at the same place, or play live (no `replay.txt`) with `keep_speed=1` in one run file and `keep_speed=0` in the
other; `keep_speed_rule=behind|selective|always` picks the rule (the app's is `behind`). The log's `lagps:` lines
give the lag pictures a second.
**Tails follows Sonic** (`tails_follows`) changes the game's state too, but the hardware test can apply it to any
replay: `tails_follows=0` in one run file (the boot screen says `Tails follows Sonic: off (test key)`) and nothing, or
`tails_follows=1`, in the other. The run with it off sends Tails home at every level start (logged `poke:` lines ending
`option:tails_home`), so its hash checks mismatch from the first one by design; compare the two runs' work per act
(`perf:`, `frames.csv`), not their hashes. The follower yardstick (TESTING.md, `SA_WARP_FOLLOWER=1`) is the recording
to use: it has Tails in all six slow acts.
The reference runs stop at field 21,300 (`stop_at=21300`), take a screenshot every 1500 fields and in short ranges
(`shot_ranges`), and need no button after the choice; a run takes about 12 minutes.

**What to look for in a run** (`logs/NNNN/`, one new folder per start):

- `boot.txt`: `sys: run selector ...`; `sys: config ...` with the values in force; `links: 10041 targets verified and
  watched` (the number depends on the generated set; if it says `do not verify: direct links are OFF`, the links did not
  work on the console); `mem: fixed tables ok`; `ftrc: self-check ok`; `Sound: core req 3 actual 3`; `render_job: worker
  started, core 2`.
- `log.txt`: one `check:` line per checkpoint of the recording (`check: frame N replay match`); the `rjob:` lines (deferred chunks, dropped
  0, asserts 0, joins that waited); the `where:` and `wherefine:` lines; the `aud:` underruns; `frames.csv` and
  `shots/`.
- One mismatch is expected: in the yardstick, `check: frame 7249 replay MISMATCH` and `hashes 30/31 bad 1` on the
  `end:` line. The 3DS flushes a tiny negative float result to +0 where the SH-4 and the PC keep -0, and one such
  zero sits in Sky Deck act 3's RAM at that checkpoint; the game cannot see it
  ([design/sh4-fpu.md](design/sh4-fpu.md), "The sign of a flushed zero").
- The shots of two runs of one replay must be byte-equal to each other (and to Azahar's). Any other difference in a
  picture or a hash check means a native block is not exact: stop and open an issue with both run folders (CONTRIBUTING.md,
  Reporting a problem); do not repeat the run.
- The verdict: per category (movie, cutscene, gameplay, menu/loading, saving) the average work fps, the 1% low and the
  share of time at full speed. The PMU's instruction-cache misses per 1000 instructions (`pmuph:` lines) say why a
  change helped or not.

## Thread layout and defaults

The cores each thread runs on and the defaults: [design/fast-apps.md](design/fast-apps.md), "Core 1", and
[CONFIG.md](CONFIG.md). The log's `sys: thread cores` line says where each thread ran.

The pad sampler (`padsample.c`; not in a replay) logs one line about a second after the start (up to five when its
check is repeated), once its check of the system's pad ring is over:

```
sys: pad sampler core N prio 0xNN: 8 samples in M.M ms, S samples in E ms, wakes every P ms
sys: pad sampler off (<why>): the buttons are read once per field
```

The first says the ring behaves as described (8 samples per round of M.M ms, about 34 by public documentation, never
measured on a console by this project) and every sample since the last field reaches the game; the second gives the
reason (an Old 3DS, a thread that did not run on core 1, a ring that failed the check; a failure that may pass, such
as a late wake, is checked again, up to five seconds, and the line names the last reason) and means each field takes
one snapshot, every press and release still held for two fields. When the sampler ran, the log
ends with `sys: pad ring copies C odd O history-full H ring-misses M`: C counts the thread's copies of the ring, O
those whose new samples did not match the index's advance (a copy taken while the system was between two of its
writes: expected 0); H counts samples dropped while no field ran for more than about a second (a long load; the
Menu and HOME do not count); M counts copies of the ring that failed. A recording (`record=1`) also ends with
`sys: pad fields F samples S saved presses P releases R`: P and R count the presses and releases delivered although
the button was already back when the field began (a snapshot would have missed them).

## Where the time goes (`where:` and `pmuph:` lines)

The hardware test (`-DSA_HWTEST`; the host runner does not have them) logs two
more lines once a second, next to `perf:` and `pmu:`, so a run on the console shows how the emulation time splits.
Logging only: nothing the emulation computes changes, and a replay's checkpoints and hashes are the same.
`whereprof=0` in `config.txt` turns both off.

**The app's log.** To find the slow areas of a play session, the app
(`log.txt`, when its log is on; with the log off the sampler thread is not started) also logs:
- `where:` once a second and `wpc:` every 10 seconds, from the same sampler on core 1 (`whereprof.c`). It has no
  where-marks (`WH_SET` is the hardware test's), so `where:` splits only the renderer's and the waits' steps (`ta`,
  `prs`, `snd`, `gd`, `log`) from the rest (`oth`), and `wpc:` counts the guest PC while the main loop runs the field
  (`PH_EMU`). Joined to a function list (`tools/reports/whereprof.py --funcs`), `wpc:` gives the share of each game
  routine per stretch of play.
- `pmu:` once a second: the counters were already on in the app, only the line was missing. It is the same line
  and rotation as the hardware test's first four sets (the hardware test rotates ten, "More measuring lines (the
  hardware test)").
- `pos:` once a second (the app only): `pos: frame N mode M lv L act A ls S ev E ch C ctrl CP xyz X Y Z bar B`.
  These are the game mode, level, act, level state, event, character, control (all, then player 1), player 1's position
  (`-` without a player) and the bottom screen's stage progress (0..1, `-` without a bar). It names the place of each
  second, so slow stretches can be compared across sessions. The cost on the emulation thread is a few RAM reads and two
  counter reads a second; the sampler runs on core 1. `whereprof=0`
  and `pmu=0` turn those two off.

```
where: frame N t T samples S v2 x thr x fn x int x nj x mx x lm x mv x nat x ta x prs x snd x gd x log x idle x oth x
pmuph: frame N set S emu c p0 p1 ren c p0 p1 prs c p0 p1
```

**`where:`** A sampler thread on core 1 (core 2 if core 1 is refused; config `whp_core`; never the emulation thread's
core, and not on an Old 3DS) wakes about every millisecond (`svcSleepThread`), reads the emulation thread's marker, and
counts it. It takes no lock and never waits for the emulation. The line gives each kind's share of the second's `S`
samples in percent (`S` is about 800 to 1000 when the console keeps its 1 ms timer, about 500 in Azahar; the shares are
what matters). In Azahar `svcGetProcessorID` returns stale values, so the check that the sampler is not on the emulation
core is skipped there, and `pmuph:` is absent (`pmu` is off in emulators; `pmu=1` forces it on and the counters read
zero). The marker is `Sh4.where` (core `where.h`; a volatile word at the end of the CPU struct, so a generated block's
store is one `str` off its `c` register), set with a plain store at transitions:

| kind | meaning | set where |
| --- | --- | --- |
| `v2` | generated v2 block | the dispatcher (`sh4_run`) and every chain exit (`RECOMP_NEXT`, `CX_NEXT` in `recomp_thr.c`) store the kind of the front-cache entry they enter; the kind is filled into `RecompFront.pad` when `recomp_lookup_slow` fills the slot |
| `thr` | threaded block | the same; told from `v2` by the address of its function (the image links the v2 blocks, the function tier, the threaded library, then the threaded blocks; the lowest threaded address is logged at start-up: `sys: whereprof sampler ... thr band from 0x...`) |
| `fn` | function-tier function | the same (the entry's function differs from its block's own) |
| `int` | interpreter | `sh4_run` before every interpreted instruction; also the single steps a native or the idle wrapper falls back to |
| `nj` `mx` `lm` `mv` `nat` | natives: Ninja draw (`ninja_native.c`), matrix, libm, the SHC division helpers and `game_native2.c`, the movie native (`movie_native.c`), the others (`game_native.c`) | the same, from the lookup (`lookup_blocks`) that found the native |
| `ta` | TA capture / render hook | `g_emu_where` = `EW_RENDER`, `EW_C3D_RENDER`, `EW_C3D_BUILD`, `EW_C3D_TEX` (the STARTRENDER handler and `pvr_c3d_render`) |
| `prs` | present and GPU wait | `g_emu_where` = `EW_C3D_PRESENT`, `EW_C3D_FLIP`, `EW_C3D_DRAW`, `EW_C3D_BOTTOM`, `EW_C3D_GPU_WAIT`; and main.c around `pvr_c3d_present` |
| `snd` | sound sync wait | `g_emu_where` = `EW_AICA_SYNC`, `EW_AICA_QFULL` |
| `gd` | disc wait or read on the main thread | `g_emu_where` = `EW_GD_WAIT`, `EW_GD_READ` |
| `log` | log write and flush | `hwlog_printf` and `hwlog_flush` on the main thread (with the log writer thread a flush is a hand-over, plus any wait for the writer: `qwait` on the `flush:` lines; the SD writes themselves only with `log_thread=0`); main.c around the once-a-second block and the frames.csv line |
| `idle` | idle skip, frame limiter sleep | the idle-skip wrapper entry and `idle_skip_slice` in `sh4_run`; main.c around the limiter's sleep |
| `oth` | everything else | HLE calls, timers, AICA post, input, hashing; `sh4_run` puts it back when it returns |

The sampler reads `g_emu_where` (the core's and the renderer's nested steps) first and the marker only while it says
`EW_GUEST`. Chained generated blocks jump to each other directly: the kind is stored at each chain exit from the next
entry's tag, so it follows the chain, but a native that runs a generated block inside itself (`native_fallback`) shows
that block's kind, and the host work a block does (a TA store, an AICA register write) counts as the block's kind.
Costs: one load and one store per block entered, in the hardware test only (its ELF is a little larger than the app's;
the app has no where-marks).

**`pmuph:`** The CPU counters (`ccnt` and the current event pair `p0`, `p1`; the same rotation as the `pmu:` lines,
`set` 0 inst/icmiss, 1 dcrmiss/dcwmiss, 2 tlbmiss/brmiss, 3 stall_inst/stall_data; the hardware test: 0-9, see
"More measuring lines (the hardware test)") summed over the second per phase:
`emu` = `dc_run_frame` without the render hook, `ren` = the render hook (`pvr_c3d_render`), `prs` = the present
(`pvr_c3d_present`, plus the screenshot capture on the frame that takes one). A phase boundary costs three SVC reads; a
frame has four to six. The raw deltas are logged; absent when the counters are off (emulators, `pmu=0`).

**Reading them:** `python -I tools/reports/whereprof.py <run folder or log.txt> --scenes MAP` prints, per scene
category (movie, cutscene, gameplay, menu/loading, saving), the average fps, the `where:` shares, and per phase the
cycles share, CPI, instruction-cache misses per 1000 instructions, data-cache and TLB misses per 1000 cycles and the
stall shares. MAP is the scene map of the replayed recording (`start end category name` lines, the format
`tools/reports/benchreport.py` reads); without one, or with `--scenes none`, everything is one `all` row.

**`wherefine:` and `wpc:`.** The same samples also feed two more logs, same switch (`whereprof=0`
turns them off too). `wherefine:` once a second lists the natives' own shares (percent of the same samples; they are
part of `nj`, `mx` and `lm` above, the `where:` line is unchanged): `nj_tex nj_tr nj_lt nj_cw nj_cl` (`ninja_native.c`:
texture strips, transform, light, clip walk, clipper), `mx_*` (`matrix_native.c`, one per native: push, pop, get, load,
calcpt, calcvec, trans, transv, scale, rotzxy, rotx, roty, rotz, norm, len, ssqrt, sincos, cos, det, inv) and `g2_*`
(`game_native2.c`: mesh, walk, model, kctx, atan, scalbn, asin, atan2, atan2w). The kind is stored in the
front-cache entry by the native's lookup (core `where.h`: `WH_FILL_FINE`, kept by `WH_FILL`), so the marker carries it
with no store of its own at the native's entry. `wpc:` every 10 seconds is the guest PC histogram: while the emulation
thread runs guest or native code (kinds `v2` to `nat`) each sample counts `Sh4.pc` (every block exit stores the next
block's PC before it jumps, so it is the entry of the block, native or function-tier function that runs) in a 64-byte
bucket of main RAM (a PC in any mirror of main RAM counts in the same bucket, printed with its 0x8C address: the
stage overlays run at 0x0C9xxxxx). A line lists `address:samples`
pairs (the bucket's first guest byte, hex, 3+ samples; 40 to a line),
a closing line `wpc: frame N t T samples S shown K rest R bucket 64` sums the window. A guest PC says where in the
game's code the console time goes, including the time of the dispatcher and the exits that the previous block's kind
would otherwise take: `python -I tools/reports/whereprof.py RUN --funcs FILE` joins the buckets to a function list
(lines `HEXADDR name`, for example a Ghidra export; `--top N` rows per category) and prints the native kinds and the
hottest functions per scene category. The tier switch and dispatcher time is not a kind of its own yet (it needs a store
in `sh4.c`/`recomp.c`; the histogram shows it as the PC of the block that was running).

**The kind of the sampled code (`wpk:`).** Right after each `wpc:` dump, both apps write which of the
dump's listed buckets hold code that the generated set runs only as threaded code or has no row for at all, so that an
ordinary play session shows which game code would gain from a better translation (see
[design/threaded-tier.md](design/threaded-tier.md), "Tier rules"). Same switch (`whereprof=0`), same log (opt-in in the app):

```
wpk: frame N 8C0565C0:12:t 8C907600:31:t:1A2B3C4D 8C0F1E40:4:n ...
wpk: frame N buckets 240 v 228 t 9 n 3 st 66 sn 9 written 12 dropped 0 over 0 us 310 pcs 750 rows 1580 bytes 13900 map 1
```

What it holds, exactly: for at most 30 buckets (15 a line, the most samples first) the bucket's guest address (hex,
its first byte, as in `wpc:`), its samples of this dump, its kind (`t`: table rows match the code in RAM and none of
them is a v2 row; `n`: no row matches, so the interpreter or a native block runs there) and, for buckets at
0x8C900000 and above (the stage overlays, the events' and the movie's code), the FNV-1a hash of the bucket's 64 code
bytes in hex, which tells the stages' code at the same address apart; then one summary line: the dump's listed buckets
by kind (`v` the buckets whose matching rows include a v2 row, counted but not written), the samples of the `t` and
`n` buckets, how many were written and how many were not (`dropped`, the fewest samples), listed buckets past the
first 512 (`over`, not looked at), the line's own time in microseconds, the table query's work (PCs and rows examined,
code bytes hashed) and whether the set's row-kind map was there (`map`). That is game code addresses, counts, a time
and hashes of game code: no code bytes, no input, nothing of the card, nothing personal.

How it is made: on the main thread after the dump, between two fields (the sampler is not touched), `recomp_span_kind`
(`recomp.c`) looks at the table rows that start in each listed bucket, takes for each PC the first row whose bytes match
the code in RAM now (the variant the lookup would take; a cached verdict whose chunks are unwritten is reused, else
the bytes are hashed) and asks whether it is a v2 row. It is read-only for everything the emulation reads (no verdict,
watch, epoch, front-cache, second-level, link or function-tier state, no statistic); its only memory is a bit a table
row (48 KB, made at the first dump). Natives are not asked (their checks mark watched code): a native's bucket says
`n` or `t` from the rows beside it. Which rows are v2 is in the set's row-kind map, `recomp_rowkind.c` beside the
table (`python -I tools/reports/whereprof.py --rowkind-c source/recomp_fast/recomp_table.c
source/recomp_fast/recomp_rowkind.c`, after every regeneration; generated and git-ignored like the table; `map 1`).
Without it (`map 0`) only the direct-link targets and the function-tier members are known as v2, so `t` also holds
hot v2 code nothing links to and the overlays' v2 rows, and the buckets at 0x8C900000 and above are written first
(below it the PC side classifies the `wpc:` buckets itself: one variant a PC there).

What it costs: nothing in the sampler (unchanged) and nothing between dumps. At a dump the query examines first the
PCs of a bucket that have a v2 row, then the others only until one matches, so a `v` or `t` bucket is usually
decided by one or two PCs. Counted on the PC (`SA_SPAN_PROBE`, [TESTING.md](TESTING.md), the yardstick's replay, every
stretch of main RAM that has table rows): 3.1 PCs, 6.6 rows and 58 code bytes hashed a stretch on average; a console
dump lists 237 buckets on average and 301 at most (play logs on a New 3DS), and even if every row
of those buckets had to be hashed it would be 4,400 rows and 85,000 bytes. The first dump also builds the 48 KB
bitmap when the set has no map (about 14,000 table searches, once). The `us` field is the console's own measurement.
The log: at most 30 entries of at most 26 characters and the summary, 980 bytes in the worst case a dump (every 10
seconds).

Reading it: `python -I tools/reports/whereprof.py RUN --table <the set's recomp_table.c> [--ram DUMP,...] [--pins
FILE]` prints per scene category the `t` and `n` buckets with their share of the `wpc:` samples and the line's cost,
and the pin candidates: the threaded rows of the `t` buckets (for buckets at 0x8C900000 and above only with a PC RAM
dump of the same stage, `SA_RAM_DUMPS`, whose bucket hash equals the console's; game data, never in git) and of the
`wpc:` buckets below 0x8C900000 that hold threaded rows only, as tier-rules lines `pin PC HASH BYTES` weighted by the
console's samples. A bucket that also holds a v2 row gives no candidate (its samples are most likely the v2 code's).

The `thr` kind of the `where:` line (the table above) is told by the address of a block's function. Since the link
order (`build/linkorder_fast.ld`) puts the hot functions of both tiers first, that split is not exact: in one hardware
test build 30,212 threaded functions lie below the band's start (they count as
`v2`) and 18,113 v2 functions above it (they count as `thr`), measured with `arm-none-eabi-nm` on its ELF. The `wpk:`
line does not use the address.

## More measuring lines (the hardware test)

Four more measurements and one test key. Logging only, except the key, which is off by default and changes only the core that libctru's sound thread runs on:
nothing the emulation computes changes, and a replay's checkpoints and hashes are the same with all of it. The app
has none of it (its `where:` and `pmu:` lines lack these fields, and it does not know the key).

**Sub-shares of the `where:` line.** The hardware test's `where:` line ends with nine more fields, in percent of the
same samples as the kinds before them, with two decimals:

```
where: frame N ... oth x strip x p_pres x p_bot x p_fbeg x p_gpuw x p_draw x p_fend x p_flip x p_main x
```

| field | the samples taken while | set where |
| --- | --- | --- |
| `strip` | the natives' strips are copied into the TA capture: `ta_strips` (a whole run of strips, three copies of each corner) and `ta_strip_vertex` (one vertex: the clip walk, the clipper and a declined run) | `g_emu_where` = `EW_TA_STRIP` around both (`ta.c`). Such a sample still counts under the kind around it (normally `nj`, `nj_tex`, `nj_cw` or `nj_cl`), as before the mark: `strip` is a part of those, not an addition |
| `p_pres` | a present outside the steps below: the bottom screen's picture and progress bar (`bottom_c3d_frame`, its reads of the game), choosing what to draw, the non-blocking frame begin of a bottom-only redraw | `EW_C3D_PRESENT` |
| `p_bot` | the bottom screen's pass inside a frame | `EW_C3D_BOTTOM` |
| `p_fbeg` | the frame begin (`C3D_FrameBegin` through `gpu_frame_begin`) without its GPU wait | `EW_C3D_FBEGIN` (new) |
| `p_gpuw` | waiting there for the GPU to finish the previous frame | `EW_C3D_GPU_WAIT` |
| `p_draw` | the top frame's commands, after the frame begin | `EW_C3D_DRAW` |
| `p_fend` | the frame end (`C3D_FrameEnd`: the command list's flush and submission, the display transfer) | `EW_C3D_FEND` (new) |
| `p_flip` | a present made by the render hook at a flip, before its frame begin | `EW_C3D_FLIP` |
| `p_main` | `main.c`'s own marker around the present, with no renderer step | the marker `WH_PRS` |

The `p_` fields add up to `prs`. A share times the second's milliseconds of main-thread work a picture gives
milliseconds a picture: with `strip` 2.00 at 51.3 ms a picture the copy costs about 1.0 ms. The strip mark costs
about 10 instructions a vertex call (a load, two stores and the wrapper's register pressure) and a few a strip, under
0.1 ms a picture, the same in every run of this build; `strip` includes it. The frame begin and end marks cost a call each.

**More counters (`pmu:`).** Both apps write the CPU counters once a second while they are on (`pmu`, not in emulators):

```
pmu: frame N t T set S <event> n <event> n ccnt C mhz M scu0 n ... scu3 n [scu4 n ... scu7 n] clk K l2 L
```

`ccnt` is core 0's cycles in that second (everything on core 0: the emulation thread, libctru's threads, the kernel),
the two events are the second's pair, and `scu0`-`scu3` the snoop control unit's counters for the whole chip (line
fills missed by core 0 and by the sound worker's core, external reads and writes). The app rotates the first four
pairs. The hardware test rotates ten, so each pair gets one second in ten:

| set | events | for |
| --- | --- | --- |
| 0 | `inst` `icmiss`: instructions executed, instruction-cache misses | |
| 1 | `dcrmiss` `dcwmiss`: data-cache read and write misses | |
| 2 | `tlbmiss` `brmiss`: main TLB misses, mispredicted branches | |
| 3 | `stall_inst` `stall_data`: cycles stalled for lack of instructions, by a data hazard | |
| 4 | `itlbmiss` `dtlbmiss`: instruction and data micro-TLB misses | large pages for code: worth nothing under about 5 per 1000 cycles |
| 5 | `br` `brnp`: branch instructions, branches not predicted | how many fetch bubbles taken branches make |
| 6 | `pcchg` `folded`: software changes of the PC (taken branches, returns), folded branches | the same, with the bubbles' count |
| 7 | `lsufull` `sbdrain`: cycles stalled with the load/store unit full, store-buffer drains | the write path |
| 8 | `dcevict` `sbmerge`: data-cache line evictions, writes merged in the store buffer | the write path |
| 9 | `dcread` `dcwrite`: data-cache reads and writes | the miss rates of set 1 per access |

On a New 3DS the hardware test also counts four more SCU events (`scu4` line fills of core 0 that hit another core's
cache, `scu5` line migrations, `scu6` line fills missed by core 2, the render job's, `scu7` those that hit); these have
no overflow interrupt and are never reset, so the line prints what they counted since the previous line. `boot.txt`
says whether the kernel took them: `sys: pmu scu4-7 rc ... active 1`. `pmuph:` (above) keeps its shape: its `set`
is 0 to 9. `python -I tools/reports/whereprof.py RUN` prints sets 4 to 9 per phase (each event per 1000 cycles of its
own seconds) and the sub-shares per category; `tools/reports/hwlog.py` prints every set's events per 1000 cycles and
the SCU counters' averages.

**Sound waits (`swait:`).** Every 10 seconds, one line per kind of wait that happened, the emulation thread's waits for
the sound side as a histogram:

```
swait: frame N t T secs 10 kind sync|hold|qfull waits W ms M max_us X <lower edge>:<count> ...
```

`sync` is the wait at a sound register access while the sound worker is behind (the emulated clock: replays and the
hardware test's default), `hold` the real-time clock's hold of the sound side (`audio_clock=real`), `qfull` a full
sound queue. `W` waits took `M` ms in all, the longest `X` microseconds; each `<lower edge>:<count>` pair counts the
waits from that many microseconds up to the next edge (edges 0, 50, 100, 200, 300 ... 1000, 1100, 1200, 1400, 1700,
2000, 3000, 5000, 10000). Waits bunched between 900 and 1200 us say the worker was asleep (it sleeps in 1 ms steps when
it has nothing to do) and a wake-up would save most of them; spread out, they are work. `hwlog.py` sums them over the
run.

**The test key `ndsp_core`** ([CONFIG.md](CONFIG.md), "Test keys"). libctru's sound (ndsp) thread wakes once per DSP
frame, about 200 times a second, at a priority above the game's, on the process's default core, which is core 0, the
game's. `ndsp_core=3` (or `2`) makes that thread on core 3 (or 2) instead: the hardware test links with
`-Wl,--wrap=threadCreate`, and while `ndspInit` runs the wrap gives a thread that asks for the default core the key's
core (libctru has no other way to choose it). The screen-event (GSP) thread stays where it is. `boot.txt` says what
happened: `sys: ndsp thread core req 3 made there` (or `refused: the default core`, `(libctru's default core)` with the
key off); `log.txt`, on the `sys: thread cores` line's heels, `sys: ndsp thread core 3 (reported at its first DSP
frame; -1: none yet) config ndsp_core 3 made 1`. The game and the sound are the same either way; only the cores' time differs,
so two runs of one replay, the second with the key, measure what the thread costs the game (`perf:` fps, `pmu:`
cycles and instruction-cache misses).

## The measuring key draw_skip (the hardware test)

**A measuring key, not a setting: the picture is wrong while it is on.** `draw_skip` ([CONFIG.md](CONFIG.md), "Test
keys") leaves out part of the work of the game's model draws (the hand-written natives of the Ninja library's model
module, `source/core/natives/ninja_native.c`), so that two runs of the yardstick replay, one without the key and one
with it, show on the console's own clock what that work costs the main thread. It is the ceiling of moving that work
off the main thread: the work is left out, not moved, and whatever moving it would cost is not in the figure.

| bit | left out | what still happens | what the picture shows |
| --- | --- | --- | --- |
| 1 | the palette lighting of a model's points (`0x8C037350`): it returns at once | its store of the offset-colour table's address into the model module's work area; the instructions it would count and its store count, for a run whose palette indices need no clamping (one instruction a clamped index less than the full routine). A model so large that its lighting would write past the vertex buffer's region (the game's own overflow into the file buffers, 1,196 points in play3b) or past the offset-colour tables is lit as today | the models' colours are whatever an earlier model left in the vertex buffer and the offset-colour table |
| 2 | the textured strip submit's whole strips that go straight to the graphics chip's polygon list (its fused path): no vertex is built or sent | the strip counts and the index, UV and list pointers advance and the strip counter is written as before; the instructions and the store count are the same, and so are the registers and the store queues it leaves (it builds the last strip's last two vertices for them) | those strips are missing; strips bound for the game's RAM lists and every strip of a near model are drawn |

`3` is both. On the PC, with `3`, the replays of the yardstick and the follower yardstick keep the game's memory (the
step hash's mask) equal at every logic step, and the card's end hash, against runs without the key (on the
interpreter and on the recompiled runner); what differs is the drawing's own memory (the vertex buffer's colour words,
the offset-colour tables, Kamui's lists), registers the lighting leaves behind, and the bytes sent to the graphics chip. That is a property of these replays, not a
guarantee for any play: in play3b a 1,196-point model's vertex buffer runs past its region into the file buffers (as on
the Dreamcast), and 55 of those words then differ (a colour carried there through the store queue); random colours in
place of the skipped lighting reach the game's heap through the near-clip's colour arithmetic (its MACH, which a
context save stores). The key is for the yardstick replay whose PC check passed, nothing else. The replay's
`check: frame N replay MISMATCH` lines are therefore expected with the key on (their memory hash includes the drawing's
buffers); its warp pokes and arrivals must stay `0 bad` (the `replay:` and `end:` lines), and the run must reach its
end. `log.txt` says `sys: draw_skip 3 config 3` (with the key off `sys: draw_skip 0 config 0`). The host runner has
the same switch, `SA_DRAW_SKIP=3`.

What to read: the `perf:` work fps and `frames.csv`'s ms a picture of the same acts in the two runs, and the `where:`
lines' `nj` share (the Ninja natives) and `strip` sub-share. Use it only in a replay; a session played with it on is a
session with a wrong picture.

## Probes (`probe=1`; the hardware test)

`probe=1` in `config.txt` runs the CPU probes once at start, before the game boots (about two seconds; `boot.txt`,
lines `probe: ...`; on Azahar the numbers mean nothing, the lines only show that it works).

| line | what it answers |
| --- | --- |
| `probe: core3 svcCreateThread rc ...` and `probe: core2 ...` | whether an application may create a thread on core 3 (the result code of `svcCreateThread` with processor id 3, then 2 as the control) and which core the thread reports. A core of its own for the render job would need this. |
| `probe: sched core 0 busy 200 ms: N gaps of 30+ us ...` | how often the system takes core 0 from a busy thread for 30 us or more in 200 ms, the total lost and the longest gap: the preemption libctru's and the system's threads cause before any of ours runs. |
| `probe: flush svcFlushProcessDataCache rc ... us: 4K a 64K b 256K c 1M d \| GSPGPU_FlushDataCache rc ... us: ...` | whether the flush SVC is allowed for linear memory in this build (the rc), and microseconds per call against the GSP flush (an IPC round trip), after a `memset` of the whole range. |
| `probe: cpu clock ... MHz` | the clock Luma reports (0 in Azahar); cycle figures in the next lines are the ns figures times this clock. |
| `probe: cpu pld_L2_128K ns/line plain .. pld+128 .. pld+256 ..`, `pld_RAM_4M` | whether `pld` fills a line ahead: one word of every 32-byte line plus six dependent ops, over a 128 KB walk (in the L2, past the L1D) and a 4 MB walk (past the L2). A clear drop with `pld` means it does. |
| `probe: cpu load ns cold64K .. warm .. movimm .. cold_x4 ..` | an independent load from a cold 32-byte line (64 KB footprint, L2) against the same line again and against `mov #imm`: the price of a literal-pool or front-cache line miss in an in-order pipeline; `cold_x4` is four cold loads used together, to see whether misses overlap. |
| `probe: cpu branch ns/site nop .. b .. bx_adr .. cmp+beq .. bl+bxlr ..` | the shapes of a chain exit: a direct `b`, an indirect `bx` through a register, a compare and conditional branch, and a call and return pair (32 sites per pass; targets static, as at a chain exit). |
| `probe: cpu vfp ns vcmpe+vmrs+ble .. cmp+ble .. vmov_roundtrip ..`, `ns/op vmla_dep .. vmla_4indep .. vadd_dep ..`, `ns/pair vpush+vpop_d8 .. vpush+vpop_d8-d15 ..` | the float compare with its flag transfer against an integer one, `vmov` between core and VFP registers, the latency of a dependent `vmla` against four independent chains, and the price of saving a callee-saved double (and eight) around a slow path. |

## Stamps (the hardware test)

The app runs both logic steps of a game frame and its draw inside one emulated field (the other field only
waits), so `frames.csv`'s per-field times could not say how a game frame splits. The hardware test
(`-DSA_HWTEST` with `-DSA_FAST_BUILD`) therefore stamps the runtime's own steps with the system tick.
Logging only: the stamps read the clock and store into a private record; the g5600-fast state lines, the replays' hashes
and everything the game computes are the same with them on (checked with the host runner built with `-DSA_STAMPS` and a
stub clock). `whereprof=0` turns them off (the sites then cost one load and a branch; the columns read zero). The app
does not contain them.

What is stamped (core `where.h` "stamps", `fast.c`, `dc_hw.c`):

- every `sh4_run` call of the runtime and the stop that ended it: `F` the game's frame wait (`0x8C051794`), `S` its step
  wait (`0x8C0517FA`), `K` Kamui's render wait (`0x8C641F98`), `W` another wait (the card waits, Kamui's table wait),
  `P` the movie server's poll, `B` a BIOS stub or line wait, `I` the idle detector's loop, `A` an interrupt that became
  acceptable at a sync point, `Q` the park point of a yield, `Y` the yield budget, `O` anything else (the movie clock's
  event);
- the E points `e` (the frame wait's entry `0x8C051790`: the last logic step and the frame's passes are done) and `g`
  (the step wait's entry `0x8C0517F6`: a logic step is done), seen by the interpreter at those two addresses (they join
  the runtime's stop points as markers that never stop: no interrupt is taken there, no state changes);
- STARTRENDER: `R` when the game writes the register, `T` when the runtime's handler (`ta_start_render`: the TA parse,
  the translucent sort, the render build, a present inside the hook) returns;
- per field: the microseconds inside `sh4_run` (`st_run`, which includes the work natives, the render hook and the sound
  waits do inside it) and inside `dc_fast_advance` (`st_adv`: the device clock, the sound post), in the runtime's own
  field work (`st_fix`: the field's begin, `field_ended`, the scene classifier), the number of both calls (`st_nrun`,
  `st_nadv`), the spin passes the game's waits made before they stopped (`st_pf` frame, `st_ps` step, `st_pk` render
  wait, `st_po` others) and the clock reads the stamps made (`st_rd`).

`frames.csv` has these as the last columns: `st_run,st_adv,st_fix,st_nrun,st_nadv,st_pf,st_ps,st_pk,st_po,st_rd,st_ev`.
`st_ev` is the event list of the field: tokens `<code><us>[:<instructions>]` joined by `/`, `us` the microseconds since
the field's start (just before `dc_run_frame`), `instructions` on a stop the guest instructions that run executed; `-`
when empty, a trailing `+N` counts events that did not fit (48 a field). Once a second the log has `stamp: frame N t T
fields F | ms/s run .. adv .. fix .. | per field ms ... | calls .. events .. dropped .. | spin passes ... | startrender
N handler X ms | clock reads A a field, B ms/s = C% of the emulation`: the last figure is the stamps' own cost (clock
reads times the tick cost the start-up measured, `sys: stamps on: ... clock read X ticks`). Measured on Azahar at 100%
(the fast replay to field 11200): a clock read costs 350 ticks there (69 on a New 3DS, `probe: tick_cost`), a field takes 12 reads in gameplay and in cutscenes (0.05% of the emulation on Azahar, about 0.01% on the
console), 16 in menus and loads, about 30 in a movie field (0.2% on average over the boot movies, up to 1.4% in the
busiest second, on Azahar; about a fifth of that on the console). The same replay with `whereprof=0` (no stamps, no
sampler) took 329.2 s of work against 328.4 s with them: the difference is below the run-to-run noise.

**Reading them:** `python -I tools/reports/benchreport.py <run> --stamps --scenes <map>` adds, per scene category, the
time of a game frame split into work, emu (`dc_run_frame`), run, adv, fix, the rest of emu, and the platform's part
(work minus emu), the calls and passes per game frame, and a table of the intervals between consecutive stamped events
(`^` the field's start, `$` its end): `wait` intervals follow a stop (the device clock passes, an interrupt is taken),
`run` intervals are guest, native and host work, `fix` the field's begin; with the share of the game frame's work, and
ns per guest instruction for the `r>stop` runs. In a gameplay frame the pairs show the logic and the draw: the run from
the render wait's return to `g` is the first logic step with the draw, `g` to `e` the second step and the frame's
passes, `e` to `F` the frame wait's first pass, `R>T` the render hook, `K` the wait for the render done; the empty
second field shows what a field with nothing to do still costs (`st_fix`, `st_adv`, the platform's part).
`tools/reports/hwlog.py` prints the thread cores, the probe lines and the stamps' per-second averages.

**Where, by kind of field (`wfield:` and `wpcf:`).** The stamps say how long each interval of a field takes,
not what runs in it. In the hardware test the where-sampler also counts every sample by kind of field and
by phase of the field, from the stamp record the emulation thread fills (read-only): a field is `empty` while it has no
STARTRENDER stamped, `render` after it; the phase is the number of stamp events so far (1: the first run; a gameplay
render field's `R>T` is phase 4; the time after a field's last event, up to the next field's start, stays with its last
phase). Every 10 seconds, with `wpc:`, `wfield: frame N kind empty|render phase P samples S <where: kind> <samples> ...`
(one line per kind and phase that had samples) and `wpcf: frame N kind empty|render <address>:<samples> ...` (the guest
PC histogram of that kind of field, as `wpc:`). Two more histograms of 512 KB are allocated (none if the memory is not
there). `python -I tools/reports/wfield.py RUN [--from N --to N --funcs F]` sums a window: per kind of field the phases,
the kinds and the hottest guest code, and with `frames.csv` beside the log the ms a field (the window's wall time over
its samples is what one sample stands for). On Azahar at 100% (a recorded session to field 21300) the empty second field of
a gameplay frame is mostly the sound sync waits (emulated clock) and one 64-byte bucket of guest code, `0x8C650CC0`, the
Kamui function that starts the channel-2 DMA of the display list to the TA (`SB_C2DST`): `ch2_dma` parses the DMA'd list
(`ta_fifo_write`) inside that store, 3.0 ms in the Chaos 0 fight, 1.2 ms in Emerald Coast act 1. That is the draw's TA
capture, not a fixed per-field cost.

## Notes

- **The checkpoint split time stays on the top screen.** In Emerald Coast,
  the time shown for a moment when Sonic passes a checkpoint (five large
  digits at the bottom right) is not moved to the bottom screen with
  `hud=bottom`. This is by design: the game draws it at a different depth
  than its HUD (the digits sit at 1/w about 0.1, the HUD at 1/3 to 2/3), so
  the HUD detection leaves it on top. It is not a bug to report.
- **Boss names over the health gauge (off by default).** With `hud_name=1` and
  `hud=bottom` the app writes the boss's name (Chaos 0, Chaos 2,
  Chaos 4, Chaos 6, Perfect Chaos, Egg Hornet, Egg Walker, Egg Viper, ZERO,
  E-101 Beta, E-101 mkII) over the gauge, in the fps text's font. The name
  comes from the game's level number; only Chaos 0 has been checked so far.
  Fights outside the boss levels (Gamma's E-103 to E-105, for example) keep
  the game's "Target:" label. If a fight shows the wrong name, or the label
  and no name, open an issue with the boss, the character and what was shown (CONTRIBUTING.md,
  Reporting a problem).
- **Bottom-screen pictures.** Put your pictures (PNG or JPG, any size) in
  one folder, named `NN_anything.png` with `NN` the number from the list in
  `tools/packaging/mkbottom.py` (01 Emerald Coast ... 36 Chao Race, 37 the default for
  the title, menus and movies; a cutscene inside a level keeps that level's
  picture) or `Anything (LL).jpg` with `LL`
  the game's level number; add `_act2` for a picture of one act only (only
  the action stages, 01-11, and the adventure fields, 23-27, have acts of
  their own: elsewhere an act is ignored, with a warning unless it is act 1,
  and "Sky Chase act 2" in a name is Sky Chase 2 itself, not an act). Run
  `python -I tools/packaging/mkbottom.py "<picture folder>" <out folder>` (`--dim 0.8`
  for brighter pictures, `--preview <png folder>` to see the result) and
  copy the `.bg` files to `sdmc:/3ds/sarecomp/bottom/`. Without a 37 (`default.bg`) the game's menus show the
  game's own menu picture on the bottom screen; with one, `default.bg` wins there. They are cropped to
  4:3, scaled to 320x240 and darkened so the HUD stays readable. A picture
  loads when the level changes (the log gets a `bottom: picture` line with
  its load time); the folder is read at start, so restart the game after
  adding files. `python -I tools/packaging/mkbottom.py --placeholders <out folder>`
  writes test pictures (a colour and the level's name) for every entry.
- **Place names and the field ring counter.** With a level's picture the
  bottom left shows the place's name in the game's subtitle font (one line
  higher if the fps text is long); in the adventure fields the game's own
  ring counter sits at the top left (the game itself shows none there), and
  at 0 rings its digits pulse red as in a stage. If a name is missing,
  wrong, or drawn in the 3DS system font (the log's `bottom: place names`
  line says which font), open an issue that says where (CONTRIBUTING.md, Reporting a problem).
- **Stage progress bar.** In action stages (Emerald Coast to Final Egg and
  Hot Shelter) the bar is the game's own race bar from Tails' stages, with
  Sonic's or Tails' head, or Amy's or E-102's life icon, moving from the start
  (left) to the goal (right). If the log's `bottom:` line says the bar is
  drawn instead (`MILESRACE.PRS not read`), the drawn bar shows the player's
  way past the save points (ticks) to the goal (flag). It follows the course through
  the stage's rings, dash panels, springs and enemies, so it should move
  whenever the player runs ahead, stand still only on side paths and when
  the player turns back, go back only to the save point after a death, and
  reach the flag at the goal. In Tails' races the bar is the game's own race
  display, moved from the top screen with the HUD (both racers' heads); with
  `hud=top` it stays on the top screen and the bottom shows no bar, with
  `hud=off` the bottom's own bar shows, following the race's own path. With
  `bottom_progress=1` there must be exactly one bar in every setting
  (`bottom_progress=0`: only the game's, on the HUD's screen; none with
  `hud=off`). In acts whose goal is not
  known (most first and second acts, all of E-102's and Amy's Hot Shelter)
  the end is a guess: the marker stops at 95% until the act ends (the drawn
  bar's flag is dimmer). Not shown for Knuckles and Big (their goals are not on a
  course), in bosses, adventure fields and cutscenes; `docs/design/rendering.md`
  lists which act gets which route. Only Sonic's Emerald Coast has been
  checked against a played session (and parts of the attract demos): if the
  bar is wrong in a stage (stands still while you run, jumps ahead, never
  reaches the flag, stays full or missing after an act change), open an
  issue with the stage, act, character and where it happened (CONTRIBUTING.md, Reporting a problem).
- **GPU time covers both screens.** The `gpu_us` column of `frames.csv` and
  `draw_avg` / `draw_max` of the `gpu:` lines measure the whole GPU work of
  a frame: the top screen, the bottom screen (HUD and fps) and, when `ssaa`
  is on, the supersampling. To measure the top screen alone, run with
  `hud=top` and `ssaa=0`.
- **Frames and speed.** A frame is one field of the game's 60 Hz mode, 1/59.94 s (1/50 s with `video=50`). The
  `speed` of the `perf:` lines is emulated time per real time (100% = Dreamcast speed), and `bench:` lines end with the
  emulated time (`emu`). A `replay.txt` of another version of the app (or a log with no
  `engine:` line) is refused (`replay.txt not used: it was made by another version of the app`): record a new session
  for benchmarks.
