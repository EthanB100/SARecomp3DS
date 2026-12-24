# tools/azahar: Azahar drivers

These scripts run the two 3DS apps in [Azahar](https://github.com/azahar-emu/azahar) unattended, for tests and
benchmarks: a replay goes onto the emulated SD card, the app runs, and its log or run folder is copied out. Windows
only (Windows PowerShell 5.1 and Git Bash). Azahar runs the `.3dsx` files, never the CIAs; `novram.sh` packs a test title
that it starts too.

## Setup

- A portable Azahar folder used only for this project (the one that holds `azahar.exe`), named by `SA_AZAHAR` in
  `tools/local.env`. `AZAHAR` in the environment or a driver's `-Azahar <folder>` overrides it. With none of them
  the scripts stop (exit code 2).
- The game files on its emulated SD card, `<SA_AZAHAR>\user\sdmc\3ds\sarecomp\` (as on a console,
  [docs/BUILDING.md](../../docs/BUILDING.md)).
- For sound, your console's `dspfirm.cdc`: `azfx.ps1` installs it from the Azahar folder or from `SA_DSPFIRM`,
  `azboot.ps1` from the Azahar folder. `azrun.ps1` moves it aside (benchmarks run without sound) and puts it back.

Run a script as `powershell -NoProfile -ExecutionPolicy Bypass -File tools\azahar\<script>.ps1 ...`; the policy is
lifted for that one process only.

## Scripts

| Script | App | What it does | Example |
|---|---|---|---|
| `azboot.ps1` | the app (`./build.sh`) | one boot until its `perf:` lines pass `-Frame` (8000 is past the boot movies); copies `log.txt` out | `azboot.ps1 -App sarecomp3ds.3dsx -Tag b1 -OutDir <folder> -Frame 8000` |
| `azrun.ps1` | the benchmark build (`EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh`) | one benchmark run with an optional replay and `config.txt` lines; copies `log.txt` and `bench_frames.csv` out | `azrun.ps1 -App b\sarecomp3ds.3dsx -Tag run73 -Replay <recording>_log.txt -Minutes 15` |
| `runseq.sh` | as `azrun.ps1` | several `azrun.ps1` runs in a row on one replay; `--config` gives each its own lines, `AZ_MIN` the minutes | `tools/azahar/runseq.sh <recording>_log.txt base/sarecomp3ds.3dsx run73 new/sarecomp3ds.3dsx run74` |
| `azfx.ps1` | the hardware test (`./build.sh --hwtest`) | one run followed through its run folder until it ends; `-Replay` becomes `replay.txt`, `-HwConfig` `test_config.txt`; copies `logs/NNNN` out | `azfx.ps1 -App sarecomp3ds-hwtest.3dsx -Tag r1 -Replay <recording>\log.txt -HwConfig cfg.txt` |
| `novram.sh` | the app, or `--hwtest` | packs the built program as a title without any video memory, where Azahar's log names each access to it, and counts them: a write by the processor would end the game on a console ([docs/TESTING.md](../../docs/TESTING.md), "Other checks"). It does not start Azahar | `tools/azahar/novram.sh`, a run by hand, `tools/azahar/novram.sh --count <Azahar folder>/user/log/azahar_log.txt` |
| `azcommon.ps1` | | shared helpers, dot-sourced by the others | |

A recording is a log made with the Bug-report recording on ([docs/LOGS.md](../../docs/LOGS.md)); the hardware test
always records. Results go to `-OutDir` (default `%TEMP%\sa-azahar-runs\<Tag>\`), never into the repository: delete
them when done. `tools/reports/benchreport.py` gives fps per category from a log and a scene map;
`tools/reports/perframe.py` gives milliseconds per frame per component.

## What these scripts touch

- **One Azahar folder**, the one `SA_AZAHAR` names. They start its `azahar.exe`, one instance at a time, and close it
  at the end.
- **`LOCK.txt`** in that folder while they run. They refuse while an `azahar.exe` runs or a `LOCK.txt` exists, so a
  run never starts while someone plays, and they remove only the lock they wrote.
- **Four settings in `user\config\qt-config.ini`**: New 3DS mode, the CPU clock (100%), the GPU timings, the GDB stub
  off. After the run they are put back. Until then the old values are also in `azcfg-restore.txt`, and the next run
  restores them first if a run could not.
- **The emulated SD card's `sarecomp\` folder.** Every run gets `card=0`, `log=1` and `update_check=0` at the end of
  both `config.txt` and `test_config.txt`, so neither app opens a memory card, the play app never waits at its
  first-start question and never checks for updates. In an emulator the game draws the top screen at 400 dots by itself:
  Azahar's window shows only the first 400 of 800 columns. `top800=1` in a run's lines asks for the 800 dots all the
  same. Your `config.txt`, `test_config.txt`, `replay.txt`, `settings.txt`, `settings.tmp` and log files are moved aside as
  `<name>.<driver>-bak` and put back afterwards, also when the run fails. A driver refuses to start while an earlier
  run's `-bak` file is still there. The run's own log files end up in the output folder's `run-files\`.
- **Your memory card is never used, moved or renamed.** `vmu_a1.bin` and its `.bak` and `.tmp` stay where they are. A
  driver refuses to start when a run file (`runA.txt` to `runD.txt`) has a `card=` line other than `card=0`.
- **Your files are checked.** Before a run every driver hashes your save states (`user\states`) and the files above,
  and copies them to the output folder. After the run it hashes them again. If anything changed or appeared, it keeps
  the copies, names each file in `run.txt` and `USER_FILES_CHANGED.txt`, and exits with code 4. A driver also refuses
  to start when its output folder still holds such copies from an earlier run.
- **No network.** The drivers also add `update_check=0` to every run's `config.txt` and `test_config.txt` (and your
  `settings.txt` is moved aside, as above), so no emulator run contacts GitHub; the drivers themselves open no
  connection.
- **Nothing else.** No keystrokes, no save states written or loaded, no screen captures.

A driver that was killed (a time-out, a closed window, a shutdown) cleans up nothing. It leaves `LOCK.txt`, your files
as `<name>.<driver>-bak`, and the run's `config.txt` and `test_config.txt`, which end in `card=0`: the app would then
run with `NO SAVE` and save nothing. Before anyone plays again:

1. Close Azahar.
2. Delete the run's `config.txt` and `test_config.txt` (they end in a block `# added by tools/azahar for this run`).
3. Rename every `<name>.<driver>-bak` back to `<name>`, moving the run's file of that name away first.
4. Delete `LOCK.txt`, once you know that run is dead.

Azahar's settings come back by themselves at the next run. The copies in `-OutDir\<Tag>\user-backup` are there if a
file of yours is missing.

## Azahar facts these scripts rely on

| Fact | Consequence |
|---|---|
| Azahar rewrites `qt-config.ini` on exit and ignores a value marked `key\default=true` | the drivers write each key with `key\default=false` before every start |
| At a 300% CPU clock Azahar ran about 3 times the console's speed in gameplay | test and measurement runs use 100%, within a few percent of the console in gameplay and cutscenes; `azfx.ps1` and `azrun.ps1` take `-Clock N` |
| Bench times are emulated time | PC load does not change A/B results |
| Azahar has no instruction cache | code size and layout questions are decided only on a console |
| A `.3dsx` has no title ID | Ctrl+V and "Load from Newest Slot" do nothing |
| After a state load the CPU runs at the wrong speed | choose Emulation > Configure > OK after every load |
| Window captures are black while the PC's display is off | use the hardware test's own `shots/*.bmp` (`tools/reports/img2png.py` makes PNGs or a contact sheet) |

## The hardware test's run selector

The hardware test waits 10 seconds at start for a button. Nothing is pressed in an unattended run, so it takes Run A
and reads `runA.txt` over `test_config.txt`. A run file left in the emulated SD's `sarecomp\` folder therefore
overrides the keys `azfx.ps1` sets (`stop_at`, shots): remove it, or use it on purpose
([docs/CONSOLE_TESTING.md](../../docs/CONSOLE_TESTING.md)).
