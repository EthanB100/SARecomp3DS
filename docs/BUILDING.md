# Building it yourself

Most people don't need this guide: install the ready CIA from the Releases page, as the
[README](../README.md#install) says. This guide is for building the app from source, to change it or to mod it.
Part 1 builds it from your disc on a Windows PC: install the programs, run one command, copy one folder to the SD
card. Part 2 is for developers.

Nothing you make here may be shared: the generated code, the builds and everything else made from your disc stay on
your machine ([CONTRIBUTING.md](../CONTRIBUTING.md) has the rule).

# Part 1: building the app from your disc

## 1. What you need

- A New 3DS or New 2DS XL with custom firmware (Luma3DS) and FBI. The Old 3DS and the original 2DS are too slow and
  not supported.
- Your own Sonic Adventure disc, the European release (PAL, product MK-5100050), as a `.gdi` with its track
  files. No other release runs. Convert a `.chd` first with `chdman extractcd -i disc.chd -o disc.gdi`; a CDI does not
  work ([MODS.md](MODS.md) "Accepted disc images").
- A Windows PC with 8 GB of RAM and about 4 GB of free space.

## 2. Install the programs

In a PowerShell window:

```powershell
winget install --id Git.Git -e
winget install --id Python.Python.3.12 -e
winget install --id Microsoft.VisualStudio.2022.BuildTools -e --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.Llvm.Clang --includeRecommended"
```

The last one is Visual Studio's C++ build tools with clang, for the PC program that traces the game. A Visual Studio
you already have works too, with "Desktop development with C++" and "C++ Clang tools for Windows".

Two more have no winget package:

- **devkitPro**: run the installer from [devkitPro's releases](https://github.com/devkitPro/installer/releases),
  install into `C:\devkitPro` and tick the 3DS development components. Then add the update check's three libraries
  (curl, Mbed TLS and zlib for the 3DS; `3ds-curl` brings the other two), in PowerShell:

  ```powershell
  C:\devkitPro\msys2\usr\bin\pacman.exe -S --needed 3ds-curl
  ```

  It adds the packages `3ds-curl`, `3ds-mbedtls` and `3ds-zlib`. `tools/setup.sh` checks for them and says how to
  install them if they are missing.
- **makerom v0.19.0**: download the Windows zip from
  [Project_CTR's releases](https://github.com/3DSGuy/Project_CTR/releases) and compare its SHA-256 with the one the
  page shows. You put `makerom.exe` into the repository folder in step 3.

## 3. Run setup

Open Git Bash (from the Start menu) and run:

```bash
git clone https://github.com/EthanB100/sarecomp3ds.git
cd sarecomp3ds
python -m pip install -r tools/requirements.txt
```

Move `makerom.exe` into the new `sarecomp3ds` folder, then run setup with the path of your `.gdi` in quotes:

```bash
tools/setup.sh "C:/games/sa/sa.gdi"
```

It checks every program first, then your disc. Then it makes the RAM snapshot, `postpal-main-ram.bin`, the picture
of the Dreamcast's memory the app starts the game from: the PC runs the game's own start-up code from your disc (about
a minute, most of it building the PC runner) into `build/snapshot`. If something is missing or wrong it says what and how to fix it, and stops
before anything long starts. Then it says how long the rest takes: one and a half to three
hours the first time, almost all of it the PC playing the game unattended to find the code it runs. At the end it
builds the app (up to 10 minutes) and lays out the SD card's files in `dist/sdcard`.

You can stop it at any time with Ctrl+C. Run the same command again and it goes on where it stopped. After the first
run, `tools/setup.sh` with no disc path is enough: it saved your settings in `tools/local.env`.

For a first playable app sooner, add `--quick` (about 45 minutes in all). The bot then plays only three short
chains, so more of the game runs slower. Run setup again later without `--quick`: it keeps what is done and adds the
rest.

Other options: `--snapshot DIR` to use a folder that already holds `postpal-main-ram.bin` (one the PC project
Sonic Adventure Recompiled's installer wrote is found by itself and also used), `--sd DIR` to write the SD card's files straight
into a folder or drive instead of `dist/sdcard`, `--check` to run the checks and stop (with no snapshot given or found it still makes one from your disc first). `tools/setup.sh --help` lists them.

A ZIP of the repository from GitHub works as well as `git clone`; the app's log then names its build "nogit".

## 4. Put it on the 3DS

Setup ends with these steps:

1. Copy everything inside `dist/sdcard` to the root of your SD card. It holds `cias/sarecomp3ds.cia` and
   `3ds/sarecomp/` with your disc as `sa.gdi`, its tracks and the snapshot (so the app's first start needs not make
   it), about 1.2 GB. On the same drive as your
   disc the tracks in `dist/sdcard` are links, not copies, so they take no extra space on the PC.
2. Sound needs `sdmc:/3ds/dspfirm.cdc`, dumped from your own console. If your card doesn't have it, run
   [DSP1](https://github.com/zoogie/DSP1) once from the Homebrew Launcher.
3. In FBI, browse to `cias/sarecomp3ds.cia` and choose "Install CIA".
4. Start "Sonic Adventure" from the HOME Menu. A `.3dsx` started from the Homebrew Launcher does not get the memory
   it needs.

At the first start the bottom screen asks "Help improve the game?". "No, thanks" keeps no log; you can change it
later in the Menu (Settings, Log). Then the boot movies play.

The app keeps its save card, settings and log in `sdmc:/3ds/sarecomp/` and writes nowhere else.

## Troubleshooting

| You see | Do this |
|---|---|
| `MISSING: ...` from setup | Install what it names with the command it prints, open a new Git Bash, run setup again. |
| `checkdisc: the disc is ...` | Your disc is another release. No other release can run. |
| `checkdisc: track N is missing` | The track files must sit next to the `.gdi`, named as its lines say. |
| `setup.sh: stopped at the snapshot step` | The PC runner's build log is `build/snapshot-runner/build.log`, the preparation's `build/snapshot-runner/coldboot.log`. Usually the disc is not whole or not the European release. |
| `checkdisc: ... is not the ... snapshot` | The folder setup found or `--snapshot` names holds another release's snapshot. Give no `--snapshot` and empty `SA_CONTENT`: setup makes it from your disc. |
| `no file C:...` from setup | Put the path in quotes. |
| `setup.sh: stopped at the set step` | The step's log is in `build/make_set/`. Run setup again: it resumes. |
| `Mixed build` on the 3DS | Delete `build/3ds-fast` and `dist/sarecomp3ds.cia`, then run setup again. |
| The PC runs out of memory while building | Close other programs; one generated file needs up to 3.5 GB. Setup builds one file at a time on a PC with less than about 7 GB. |
| The link stops with `program image ... ends past 0x04000000` | The set is too big for the 3DS. Generate it again with a lower `--budget-kb` (part 2, "What `make_set.sh` runs"). |
| The game runs, but very slowly everywhere | Check that `source/recomp_fast/recomp_table.c` exists, delete `dist/sarecomp3ds.cia` and run setup again. |
| `regen_tables.sh: no base trace ...` | It expects the project's own traces. Use `tools/setup.sh` or `tools/make_set.sh`. |

What the 3DS shows when a file on the SD card is missing or wrong is in the README's
[Troubleshooting](../README.md#troubleshooting); copying `dist/sdcard` to the card again fixes most of it. For anything
else, turn the log on and look at [LOGS.md](LOGS.md).

# Part 2: for developers

## The steps by hand

`tools/setup.sh` runs these; each works on its own too.

1. Settings: `cp tools/local.env.example tools/local.env` and fill in `SA_GDI` (your `.gdi`) and `SA_CONTENT` (the
   snapshot folder; empty takes the newest one the PC project's installer wrote, else the one setup made from your
   disc in `build/snapshot`, which the tools then find by themselves). `DEVKITPRO_WIN`, `MAKEROM` and `CLANG` only
   when they are not where the tools look. A variable set in your shell wins over the file. Setup writes this file
   when there is none and never changes an existing one.
2. `tests/run.sh`: the checks that need no game data (10 to 20 minutes, two at a time, longer on a busy PC; `-j N` for more). Setup skips them.
3. `tools/make_set.sh [--quick]`: the generated set (below).
4. `./build.sh -j2`, then `tools/packaging/build_cia.sh`, which ends with `ciacheck: OK: the CIA's code is the ELF`.
   A line `CIA CHECK FAILED` means the CIA must not go to a console: it keeps the name `sarecomp3ds.cia.part`, so nothing
   takes it for a finished one. Without your own pictures in `assets/` ("CIAs"
   below) the HOME Menu banner shows the title as plain text.
5. The SD card:

   ```
   sdmc:/3ds/dspfirm.cdc                         DSP firmware
   sdmc:/3ds/sarecomp/postpal-main-ram.bin       the snapshot (else the app makes it at its first start)
   sdmc:/3ds/sarecomp/sa.gdi                     your disc
   sdmc:/3ds/sarecomp/track01.bin ...            and its tracks, as the .gdi names them
   sdmc:/cias/sarecomp3ds.cia                    anywhere FBI can browse to
   ```

   The app opens `gdi=<file name>` from `sdmc:/3ds/sarecomp/config.txt` if set, else `sa.gdi`, else the only `.gdi`
   in the folder.

`tools/disc/checkdisc.py` is setup's check of the disc and the snapshot, against the same table the app checks
(`source/core/hw/gameid_tab.h`).

## Making the generated set

The generated set is the game's own code turned into C on your PC. It is what makes the app playable. The recompiler
translates only code it has seen run, so the PC first plays the game in its interpreter and records which code runs.
`tools/make_set.sh` reads your disc and snapshot from `tools/local.env`, prints each step with a rough time, and ends
with `make_set: the generated set is ready`. What it does, in order:

1. Builds the PC runner (under a minute).
2. Traces the boot and the attract demos, two runs side by side (about 15 minutes).
3. Lets the warp bot play every stage, boss, field and sub-game of the six stories, two at a time
   (`tools/recomp/chains.txt`, 20 chains; about an hour).
4. Scans every program file on the disc for code nobody played (under a minute).
5. Writes the set into `source/recomp_fast` (a minute or two).
6. Compiles the sound driver into `source/recomp/arm7_static.inc` (seconds).
7. Reads the drawing work of every program on the disc into `source/recomp/hidden_table.inc`: what the app leaves out in
   a step of the game that nobody sees (a minute or two).
8. Builds the set's own PC runner and checks the direct links between blocks; targets that don't verify go into
   `build/nolink_fast.txt` and the set is made again without them (10 to 20 minutes).
9. Writes some of the game's routines once more, each as one C function, beside the set (under a minute;
   [design/whole-functions.md](design/whole-functions.md)).

With the app the repository folder grows to about 1.5 GB. Everything it writes is made from your disc and stays out
of git: `build/`, `source/recomp_fast/` and the files named above are ignored.

The warp step ends with a line like `warp: 20 runs, 252 targets: 231 ok, 15 partial, 3 no control, 3 failed`. A
few targets the bot doesn't reach or leaves early are normal; `build/make_set/targets.csv` lists them.

A rerun goes on where the last one stopped: a chain that was cut off runs again from its start, and a step whose
output is there and whose inputs have not changed is skipped. The recompiler and the other tools that write the set count
as inputs too, by what is in them, since a set made by an older one can keep a fault that is cured. So after an update of
the source that changes one of them, `tools/make_set.sh` (or `tools/setup.sh`) makes those steps again: 20 to 30 minutes,
without playing the chains again, and the next `./build.sh` compiles the set again, up to all of it when the kept objects
(part 2, "Kept objects") have none of it. **The version that brought this rule in does so once for everybody who builds**, because no set
says yet which tools made it. `--force` redoes everything, `--redo STEP` one step and
those after it, `--help` lists the options. If a step fails, the script stops with the step's name and its log in
`build/make_set/`. A warp-bot chain that fails is only a warning: the set is made without it, and `done.txt` or `err.txt`
in `build/cov/<chain>_trace/` says why.

## The hardware test

`./build.sh --hwtest -j2` and `tools/packaging/build_cia.sh --hwtest` make `dist/sarecomp3ds-hwtest.cia`, "SA 3DS
hardware test", title ID `000400000FF35F00`. It installs beside the app (`000400000FF35E00`) and shares its SD folder.
[CONSOLE_TESTING.md](CONSOLE_TESTING.md) says what it does. One checkout builds one app at a time.

## What `make_set.sh` runs

Each step's command is in `tools/make_set.sh`; the logs are in `build/make_set/`. In short:

| Step | Tool | Writes |
|---|---|---|
| `runner` | `tools/run_host.sh --build-only` | `build/host/sarecomp-host.exe`, the interpreter-only runner |
| `boot` | the runner with `SA_NO_RECOMP=1 SA_TRACE_BLOCKS`: 9,000 fields with `SA_PRESS_START40=1 SA_ARM7_READS=1 SA_ARM7_PCS SA_RAM_DUMP=9000`, and 78,000 fields untouched | `build/trace/start40.satb`, `attract.satb`, `arm7_pcs.txt`, `build/make_set/aram.bin` |
| `warp` | `tools/recomp/covrun.py matrix --kind trace`, then `satbtool.py manifest` and `covrun.py report` | `build/cov/<chain>_trace/`, `build/trace/warp_<chain>.satb`, the manifest's `dyn` rows |
| `static` | `tools/recomp/sh4static.py run` | `build/trace/static_*.satb`, the manifest's `static` rows |
| `generate` | `python tools/recomp/sh4recomp.py <every trace> --min-count 1 --v2 --hot-min 40000 --fpu-spec-min 2000 --budget-kb 45000 --untimed --sync-def source/core/fast/fast_sync.def --slices --links --tskip --clinks --manifest build/trace/manifest.csv [--nolink build/nolink_fast.txt]` | `source/recomp_fast/recomp_*.c`, `build/regen-fast.report/` |
| `arm7` | `tools/recomp/arm7gen.py` | `source/recomp/arm7_static.inc` |
| `hidden` | `tools/recomp/hiddentab.py make` | `source/recomp/hidden_table.inc` |
| `links` | `RECOMP_DIR=source/recomp_fast tools/run_host.sh --build-only`, then 600 fields with `SA_LINKS_LIST` | `build/host-fast/sarecomp-host.exe`, `build/nolink_fast.txt` |
| `whole` | `python tools/recomp/sh4recomp.py --whole tools/recomp/whole_functions.txt --out source/recomp_fast --image <postpal-main-ram.bin>` | `source/recomp_fast/recomp_whole.c`, `recomp_whole_NN.c`, `recomp_whole_marks.h` |

The recompiler runs under plain `python`, not `python -I`: it imports its sibling modules. `--budget-kb 45000` keeps
the code inside the 3DS's memory (the recompiler prints the static groups it drops to stay under it); `--hot-min` is
a run count from which a block gets the fastest code. `--chains FILE` gives the script your own chains file; its
format is at the top of `tools/recomp/chains.txt`, the level numbers are in [COVERAGE.md](COVERAGE.md).

## The exact set

The PC checks run the exact engine on its own set in `source/recomp`. Make it from the same traces with the timed
options:

```bash
python tools/recomp/sh4recomp.py build/trace/start40.satb build/trace/attract.satb build/trace/warp_*.satb \
  build/trace/static_*.satb --min-count 1 --v2 --pieces 8 --piece-min 5000000 \
  --hot-min 40000 --fpu-spec-min 2000 --budget-kb 45000 --manifest build/trace/manifest.csv \
  --report-dir build/regen.report --out source/recomp
```

`tools/regen_tables.sh` wraps both commands for the project's own trace folder: it needs six base traces by name
(`boot_ss`, `start40_5600`, `start40_9000b`, `play1`, `play3`, `attract`), two of them recordings of play that are not
published. Its `--help` lists the options; it prints the command it runs.

## Recordings of your own play

A session the app recorded (the Menu's Settings, Log, Bug-report recording) replays on the PC runner with
`SA_REPLAY=<log.txt>`. Add `SA_NO_RECOMP=1 SA_TRACE_BLOCKS=<file>.satb` to trace it, give it a manifest row with
`satbtool.py manifest`, and it covers bosses, events and moves the bot never reaches.

## Optional tiers

- **The function tier** (`tools/recomp/funcprof.sh`, then `--funcs build/trace/funcs.txt`) and **the link order**
  (`tools/layout/linkorder_regen.sh`, writing `build/linkorder_fast.ld`) both profile the project's own recordings by
  default and do not run without them. Without them the app works, a little slower; without the link order the link
  uses file order.
- **The order of the code** (`tools/layout/order_regen.sh`, after the link order): counts the game's pictures in a
  simulator and moves the code that never runs out of the way ([design/code-order.md](design/code-order.md)). It needs
  the disc, the snapshot and about an hour, no recording. Without it the app works, a little slower. Make it again for
  every release: a function that changed since the counts is only left as the compiler wrote it.
- **Tier rules** (`--tier-rules FILE`, the fast set only) name blocks that get the ordinary form of the code although no
  trace says that they are hot ([design/threaded-tier.md](design/threaded-tier.md)). A place that no trace reached, such as
  the end of a stage the bot never sees, runs in the slow form. `tools/recomp/pins_from_trace.py` writes the rules for it from
  the trace of a recording that goes there ("Recordings of your own play" above); its head has the command. Keep the rules
  file beside your traces (`build/trace/`) and name it at every generation: the set does not remember it, and a set made
  without it is slow there again. A pin that names no block does nothing; the generator then ends with a `WARNING` and
  says when the block is there at another address (the main program lies at `8C......`, the stages mostly at `0C......`).

## Checking a set

A set's name is the first 8 hex digits of `sha256sum recomp_*.c | sha256sum`, run in its folder, without the whole
functions (`ls recomp_*.c | grep -v whole | xargs sha256sum | sha256sum`). The same traces and generator give the same
hash. The whole functions are made for one set: a new set removes them, and the step `whole` makes them again. After a new
set: the gates and the rounding check (`EXTRA_CFLAGS=-frounding-math tools/gates.sh`), then 3DS builds of both apps
([TESTING.md](TESTING.md)).

Copy generated files between checkouts with plain `cp` and then `touch` them. A copy that keeps old modification
times makes make link stale objects (duplicate `B_` symbols).

| Generated file | Made by | Needed by |
|---|---|---|
| `source/recomp_fast/recomp_*.c` | `tools/make_set.sh` | the apps (without it they link the exact set, or the interpreter only) |
| `source/recomp_fast/recomp_whole*` | the step `whole` | optional: without them the app runs the blocks alone |
| `source/recomp/recomp_*.c` | the exact set above | the PC runner and the gates |
| `source/recomp/arm7_static.inc` | `tools/recomp/arm7gen.py` | optional: the sound CPU compiled |
| `source/recomp/hidden_table.inc` | `tools/recomp/hiddentab.py make` | optional: without it the app runs the drawing work of a step that nobody sees, as `hidden_draw=0` ([design/natives.md](design/natives.md), "The work of the step that is not drawn"), and the build and the log say so |
| `build/trace/*` | host runs, `sh4static.py`, `funcprof.sh` | the generators |
| `build/nolink_fast.txt` | `SA_LINKS_LIST` runs | the fast set's links |
| `build/linkorder_fast.ld` | `tools/layout/linkorder_regen.sh` | optional: a faster console build |
| `build/blockorder/` | `tools/layout/order_regen.sh` | optional: a faster console build |

## What `build.sh` does

- It builds the app, or the hardware test with `--hwtest`, and sets their defines itself. Both carry the 3D code,
  which is used only when the console can show 3D ([design/stereo-3d.md](design/stereo-3d.md)); there is no separate
  3D build (`--3d` is refused). Test switches go in
  `EXTRA_CFLAGS` (for example `EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh` for the Azahar benchmark build). Plain `make`
  stops: the defines come from `build.sh`.
- It keeps each build folder's flags (`build/3ds-fast/cflags.txt`) and deletes only the objects a flag change reaches.
- It links the fast set when `source/recomp_fast/recomp_table.c` exists (`SA_FAST_TABLES=exact` links the exact set,
  `SA_NO_LINKS=1` turns the links off).
- It uses the order of the code when the folder `build/blockorder` exists (`SA_BLOCKORDER=0` leaves it out); switching
  it on or off makes that build folder's objects again.
- It lets two 3DS builds compile at once on the PC; a third prints "waiting for a 3DS build slot".
- It takes the generated code's objects (nearly all of the time) from the store of kept objects when they are there
  ("Kept objects" below), in any checkout of the PC.
- It writes `source/platform/3ds/build_id.h`, so every log names its build.

Every link checks that the image ends below `0x04000000` (`source/platform/3ds/image_limit.ld`). Azahar does not
enforce this; a console does.

## CIAs

`build_cia.sh` packages the app and `--hwtest` the hardware test. It runs `vramcheck.py` on the program ([TESTING.md](TESTING.md), "Other checks") and `ciainfo.py` and `ciacheck.py` on every CIA, and keeps the ELF as `build/elf/<build id>-<play or hwtest>-<hash>.elf` for
crash reports (the hash is the ELF's own: the game and the hardware test of one release have the same build id).
`tools/reports/hwlog.py` picks the ELF that says the log's build id and flags, and says so when only another one is there. It
refuses a build with test switches unless you pass `--test-build`, a program that is not the one the last `./build.sh` was
to make (a build that stopped, or that still waits or works, leaves the one of before), and with `--release` a program
that is not exactly the commit that is checked out. **CIAs are never compressed**
(`EnableCompress: false` in `cia/sarecomp3ds.rsf`): compressed code past 16 MiB overflows the format's length field
and the console runs garbage. Azahar runs only the `.3dsx`, so a CIA that works there proves nothing about the CIA.

Your own banner sound, icon and banner picture go in `assets/` (git-ignored) and are never committed:
`assets/banner_sound.wav` (16-bit PCM, 32728 Hz, at most 3 seconds), `assets/icon.png` (48x48), `assets/banner.png`
(best at 512x256). `SA_BANNER_SOUND` and `SA_BANNER_IMAGE` name other files; `SA_BANNER_BACK` and `SA_BANNER_FRONT`
make a two-layer banner with the front layer standing out in 3D (`SA_BANNER_DEPTH`, default 6). The headers of
`tools/packaging/build_cia.sh` and `tools/packaging/mkbanner.py` have the details.

## The PC runner

`tools/run_host.sh [fields]` builds and runs it; `--build-only` only builds. `RECOMP_DIR=source/recomp_fast` builds
the fast set's runner in `build/host-fast/`. It always compiles with `-ffp-contract=off`, so the PC computes what the
3DS computes; add the flag to any other PC build. Its `SA_*` switches are in [TESTING.md](TESTING.md).

## Kept objects

Compiled files are kept in `%LOCALAPPDATA%\sa3ds\objcache` and used again by every checkout on the PC
(`tools/objbuild.py`), so a runner after a change in one core file takes well under a minute. An object is found by
what goes into it, never by a file's time: the source after the preprocessor, the flags that change code, the compiler.
Only the files a change reaches are compiled again, in every flavour. Each kept object is checked against its hash when
it is read.

- `SA_OBJCACHE=0` builds without the store, `SA_OBJCACHE_DIR` moves it, `SA_OBJCACHE_MB` is its size (6,000; the
  objects not used for longest go first, none used in the last two hours). Deleting the folder is safe.
- `tools/objbuild.py runner --verify` compiles everything once more, compares, and takes a wrong object out of the store;
  `stats` says what is kept.
- A 3DS build with the order of the code (`build/blockorder`) keeps the compiler's assembly instead of the object: a new
  order needs only the short steps behind it.
- The runner's program is the same with and without the store. `objbuild.py same A.exe B.exe` compares two of the same
  file name, but for the link's own record of the `.pdb`.

## What the tools touch outside the repository

- `build.sh`: a `subst` drive letter while it builds (only for a path with spaces) and the build-slot folders in
  `%LOCALAPPDATA%\sarecomp3ds\build-slots`.
- `tools/azahar/*`: one Azahar folder and its emulated SD card
  ([tools/azahar/README.md](../tools/azahar/README.md)).
- `tools/setup.sh --sd DIR`: this app's files in `DIR` (`cias/sarecomp3ds.cia`, and in `3ds/sarecomp/` the disc,
  its tracks and the snapshot). It only adds or replaces those files.
- Nothing writes to your disc or snapshot folders, and no tool opens a network connection
  (`tools/test/update_server.py` only listens, for the update check's tests).
