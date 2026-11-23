# tools/azahar: Azahar drivers

Scripts that run the two 3DS apps in [Azahar](https://github.com/azahar-emu/azahar) (a 3DS emulator) unattended, for
tests and benchmarks: a replay goes onto the emulated SD card, the app runs, its log or run folder is copied out.
Windows only (Windows PowerShell 5.1 and Git Bash). Azahar runs only the `.3dsx` files, never the CIAs.

## Setup

- A portable Azahar folder kept for this project (the folder that holds `azahar.exe`), named by `SA_AZAHAR` in
  `tools/local.env` (see `tools/local.env.example`) or in the environment; `AZAHAR` in the environment overrides it
  for one shell, and each driver's `-Azahar <folder>` for one run. There is no default: with none of the three the
  scripts stop with one line (exit code 2).
- The game files on its emulated SD card, `<SA_AZAHAR>\user\sdmc\3ds\sarecomp\` (README.md, "Installing and playing").
- Sound needs `sdmc:/3ds/dspfirm.cdc`, dumped from your own console: `azfx.ps1` installs it from the Azahar folder or
  from `SA_DSPFIRM`, `azboot.ps1` from the Azahar folder; `azrun.ps1` moves it aside for its run (benchmarks run
  without it) and puts it back.

PowerShell scripts run as `powershell -NoProfile -ExecutionPolicy Bypass -File tools\azahar\<script>.ps1 ...` (the
policy is lifted for that one process only).

## Scripts

| Script | App | What it does | Example |
|---|---|---|---|
| `azboot.ps1` | the play app, `sarecomp3ds.3dsx` (`./build.sh`) | one boot until its `perf:` lines pass `-Frame` (8000: past the boot movies, at the title); copies the run's `log.txt` out | `azboot.ps1 -App sarecomp3ds.3dsx -Tag b1 -OutDir <folder> -Frame 8000` |
| `azrun.ps1` | a benchmark build of the play app (`EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh`: uncapped, START taps, `bench_frames.csv`) | one benchmark run with an optional `replay.txt` and `config.txt` lines; copies the run's `log.txt` and `bench_frames.csv` out (`tools/reports/benchreport.py` reads them) | `azrun.ps1 -App b\sarecomp3ds.3dsx -Tag run73 -Replay <recording>_log.txt -Minutes 15` |
| `runseq.sh` | as `azrun.ps1` | several `azrun.ps1` runs one after another on one replay; `--config` gives each run its own `config.txt` lines; `AZ_MIN` sets the minutes per run | `tools/azahar/runseq.sh <recording>_log.txt base/sarecomp3ds.3dsx run73 new/sarecomp3ds.3dsx run74` |
| `azfx.ps1` | the hardware test, `sarecomp3ds-hwtest.3dsx` (`./build.sh --hwtest`) | a run followed through its run folder's log until it ends: `-Replay` goes to `replay.txt`, `-HwConfig` to `test_config.txt`; copies the run folder `logs/NNNN` out | `azfx.ps1 -App sarecomp3ds-hwtest.3dsx -Tag r1 -Replay <recording>\log.txt -HwConfig cfg.txt` |
| `azcommon.ps1` | | the shared helpers (paths, the lock, settings, the run's `config.txt`, backups and checks); dot-sourced by the others | |

A recording is a `log.txt` written with the log on and `record=1` and `audio_clock=emulated` (the Menu's Bug-report
recording, or both lines in `config.txt`; docs/CONFIG.md): the app's default `sound=real` makes a log the replay
refuses. The hardware test always records, on the emulated clock unless its config file says `audio_clock=real`. A
recording's scene map comes from the PC runner (`SA_SCENELOG`, docs/TESTING.md). The examples' `<recording>_log.txt` and
`<scene map>` stand for yours.

Both apps keep every file in one folder of the emulated SD card, `sdmc:/3ds/sarecomp/`: the card, `config.txt`,
`test_config.txt`, `settings.txt`, `log.txt`, `replay.txt`, the run files and the hardware test's run folders
`logs/NNNN`. File names below are in that folder.

Every run logs, and no run uses a memory card. Every driver puts `card=0` and `log=1` at the end of both config files
(`config.txt`, which the play app reads, and `test_config.txt`, which the hardware test reads instead), whatever your
own files say, so they hold whichever app is started, also the wrong one by mistake. `card=0`: the app runs without a
memory card, so a run never plays on your save `vmu_a1.bin` (a replay still uses its own `replay_vmu.bin`, read
only). `log=1`: the drivers follow `log.txt` or a run folder, and the play app's log is off unless a file turns it
on. With that `log=` line the play app also never stops at its first-start question ("Help improve the game?"),
which would wait for a button nobody presses. `azboot.ps1` and `azfx.ps1` (without
`-HwConfig`) keep your keys and add the two lines (`test_config.txt` on yours, else on your `config.txt`);
`azrun.ps1` runs on `-ConfigLines` and the two lines only. Your files are put back afterwards.

The play app's settings, `settings.txt` (written by the Menu's Settings and by the first-start question; read at
boot after `config.txt`, and its keys win), are moved aside for every run (all three drivers) and put back
afterwards, so a test run depends on `config.txt` alone and never on what a player set in the Menu. A leftover
`settings.tmp` (a save cut short) goes with it: the app would otherwise rename it to `settings.txt` at boot. The
hardware test never reads either file; `azfx.ps1` moves them for the case that the play app is started by mistake.

Your log files go aside the same way for every run: with the log on the play app renames `log.txt` to
`log_prev.txt` at start (deleting the older `log_prev.txt`), the same for `log_vmu.bin`, and writes `crash.txt`,
`hang.txt`, `crash_resume.txt`, `gpu_cmdlist.bin` or `bench_frames.csv` when that happens. So `log.txt`,
`log_prev.txt`, `log_vmu.bin`, `log_prev_vmu.bin` and those five are moved aside before the run; afterwards the ones
the run wrote are moved to the output folder's `run-files\` and yours are put back. The hardware test logs into its
run folder and leaves them alone.

A driver also refuses to start when its output folder `-OutDir\<Tag>` still holds copies of your files from an
earlier run (`user-backup\` or `USER_FILES_CHANGED.txt`): they may be the only copies from before a change, and the
new run would overwrite them. Use another `-Tag`, or put them back and remove that folder first.

Results go to `-OutDir` (default `%TEMP%\sa-azahar-runs\<Tag>\`), never into the repository. Delete them when done.
Reading them: `tools/reports/benchreport.py` (fps per category from a log and a scene map) and
`tools/reports/perframe.py` (ms per frame per component from the `perf:` lines:
`python -I tools/reports/perframe.py run71_log.txt --range 15000-21000`).

## What these scripts touch

- **One Azahar install:** the folder `SA_AZAHAR` names, and nothing else on the PC. They start its `azahar.exe`
  (one instance at a time) and close it at the end of the run.
- **`LOCK.txt` in that folder** while they use it. They refuse (or wait) while an `azahar.exe` runs or a `LOCK.txt`
  exists, so a run never starts while someone plays; they remove only the lock they wrote.
- **Its settings file** `user\config\qt-config.ini`: New 3DS mode, the emulated CPU clock (100% for test runs, which
  is close to the console's speed), the 3DS GPU timings, the GDB stub off. Edited in place; after the run, once its
  `azahar.exe` has exited, those four settings are put back to the values found before it. Until then the values
  are also kept in `azcfg-restore.txt` next to `LOCK.txt`: if a run cannot put them back (Azahar did not exit, the
  file could not be written, the script was stopped), it says so and the next run in that folder restores them
  first.
- **Its emulated SD card** `user\sdmc\3ds\sarecomp\`: the run's `replay.txt` and both config files (`config.txt`,
  which the play app reads, and `test_config.txt`, which the hardware test reads instead of `config.txt`); also
  `settings.txt`, `settings.tmp` and your log files (above), which no run gets. Whatever was there is moved aside
  (`<name>.<driver>-bak`) and put back, also when the run fails; a driver refuses to start when an earlier run's
  `<name>.<driver>-bak` of one of them is still there, so that file is never overwritten. Also `dspfirm.cdc`
  (above). The apps add their own files: the run's `log.txt` and the other log files (the play app; moved to the
  output folder's `run-files\` at the end, so a later run never reads a stale `bench_frames.csv`), the run folders
  `logs\NNNN` with `logs\next.txt` and `logs\latest.txt` (the hardware test, which takes the next free number).
  Nothing of yours there is deleted.
- **Your memory card is never used, moved or renamed:** `vmu_a1.bin` (with `vmu_a1.bak` and `vmu_a1.tmp`) is the
  save of anyone who plays on that emulated SD. Every run has `card=0`, so neither app opens it; the drivers leave
  the files where they are and only hash and copy them (below). Every driver refuses to start when a run file
  (`runA.txt` to `runD.txt`, which the hardware test reads over its config) has a `card=` line other than `card=0`;
  it looks before it waits for the lock and again once it holds it.
- **Your files are checked:** before a run every driver hashes your save states (`user\states`) and, in
  `sarecomp\`, the card with its `.bak` and `.tmp`, `config.txt`, `test_config.txt`, the play app's settings
  (`settings.txt`, `settings.tmp`, `settings.old`), its log files (above), `replay.txt`, `replay_vmu.bin` and the
  run files `runA.txt` to `runD.txt`, and copies them to the run's output folder (each copy verified by SHA-256);
  after the run, with its own files put back, it hashes them again. Nothing changed: the copy is deleted. Something
  changed, or a file appeared that was not there before: the copy is kept, `run.txt` names each file (CHANGED, NEW or
  GONE), `USER_FILES_CHANGED.txt` is written and the exit code is 4. A settings file that a run of the play app wrote
  while yours was aside is moved to the output folder's `run-made\` (never deleted), named in `run.txt` and
  `USER_FILES_CHANGED.txt`, and the exit code is 4; then yours is put back.
- **The end of a run, step by step:** closing Azahar, putting each file back, checking your files and removing the
  lock each run on their own. A step that fails (a file held open by another program, say) is named in `run.txt`
  (`WARNING: putting back config.txt: FAILED (...)`) and in `USER_FILES_CHANGED.txt`, the copies of your files are
  kept and the exit code is 4 (1 when the run itself stopped on an error, which PowerShell then prints); the steps
  after it still run, and the lock is removed either way. A file that was not put back stays as
  `<name>.<driver>-bak`, and the next run refuses to start until you put it back by hand.
- **A driver that was killed** (a command time-out, a closed window, a shutdown: no clean-up step runs) leaves
  `LOCK.txt`, your files as `<name>.<driver>-bak` (`config.txt.azboot-bak`, `log.txt.azboot-bak`, ...) and the run's
  `config.txt` and `test_config.txt` in place. Those end in `card=0`: the app then runs without a memory card, shows
  `NO SAVE` and saves nothing. Before anyone plays again: close Azahar, delete the run's `config.txt` and
  `test_config.txt` (they end in a block `# added by tools/azahar for this run`; yours, if you had one, is the
  `-bak`), rename every `<name>.<driver>-bak` back to `<name>` (a `replay.txt` or log file of the same name there is the
  run's: move it away first), and delete `LOCK.txt` only once you know that run is dead. Azahar's settings come back
  by themselves at the next run (`azcfg-restore.txt`); the copies in `-OutDir\<Tag>\user-backup` are there if a file
  of yours is missing.
- **Nothing else:** they send no keystrokes, write or load no save state, capture nothing from the PC's screen (the
  hardware test writes its own screenshots), and open no network connection. Nothing leaves the PC.

## Azahar facts these scripts rely on

| Fact | Consequence |
|---|---|
| Azahar rewrites `qt-config.ini` on exit and ignores a value whose `key\default=true` line says default | `Set-AzConfig` writes each key together with `key\default=false`, before every start |
| `cpu_clock_percentage=300` emulates the New 3DS's 804 MHz, but at about one cycle per instruction and with no caches: measured against a console it ran 3.0x the console's speed in gameplay (2.95x cutscenes, 2.5x movies, 2.3x menus and loading) | test and measurement runs use `$AzTestClock` = 100 (within a few percent of the console in gameplay and cutscenes); `azfx.ps1` and `azrun.ps1` take `-Clock N`; `Exit-AzLock` puts the settings found before the run back |
| Bench times (`bench: frame N at T s`) are emulated time | PC load does not change A/B results |
| Azahar has no instruction cache | a question about code size or layout is decided only on a console |
| A `.3dsx` has no title ID | Ctrl+V and "Load from Newest Slot" do nothing |
| After a state load the CPU runs at the wrong speed until the settings are applied again | Emulation > Configure... > OK after every load |
| Window captures are black while the PC's display is off | use the hardware test's own shots (`shots/*.bmp`; `tools/reports/img2png.py` makes PNGs or a contact sheet: `python -I tools/reports/img2png.py --sheet sheet.png 4 shots/*.bmp`) |
| Old 3DS mode runs core-1 threads on core 0 | the sound worker falls back to the main thread there |

**The hardware test's run selector:** the hardware test waits 10 seconds at start for a button (nothing is pressed
in an unattended run, so it takes Run A; a key that reaches Azahar's window may pick B, C or D) and then reads that
run file over `test_config.txt`. A run file left in the emulated SD's `sarecomp\` folder silently overrides the keys
`azfx.ps1` puts in `test_config.txt` (`stop_at`, shots): remove it, or use it on purpose (docs/CONSOLE_TESTING.md,
"The run selector"). The one key a run file may not set is `card` (other than `card=0`): the drivers then refuse to
start.
