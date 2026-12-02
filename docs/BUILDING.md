# Building and installing

This guide takes you from nothing to playing on your New 3DS. Part 1 is the path for a player; part 2 is for
developers.

Nothing you make here may be shared: the generated code, the builds and everything else made from your disc stay on
your machine ([CONTRIBUTING.md](../CONTRIBUTING.md) has the rule).

Plan on an afternoon. Most of it is the PC tracing the game in step 7, which runs unattended.

# Part 1: from nothing to playing

## 1. What you need

- A New 3DS or New 2DS with custom firmware (Luma3DS) and FBI. The Old 3DS is too slow and is not supported.
- Your own Sonic Adventure disc, the European release PAL v1.003 (product MK-5100050), as a `.gdi` with its track
  files. No other release runs. Convert a `.chd` first with `chdman extractcd -i disc.chd -o disc.gdi`; a CDI does not
  work ([MODS.md](MODS.md) "Accepted disc images").
- A Windows PC with 8 GB of RAM or more and several GB of free disc space. The scripts need Windows today.

## 2. Install the tools

1. **devkitPro.** Run the devkitPro installer for Windows (devkitpro.org) into `C:\devkitPro` and select the 3DS
   development tools. If you install with pacman instead, `pacman -S 3ds-dev` in devkitPro's MSYS2 shell. The build
   uses devkitPro's own MSYS2 shell, devkitARM, libctru, citro3d and picasso.
2. **Git for Windows.** Every command in this guide runs in its Git Bash.
3. **Python 3** (3.12 is tested) on `PATH`, then the two packages a few tools need:

   ```bash
   python -m pip install -r tools/requirements.txt    # numpy and Pillow; run it after step 3
   ```
4. **clang for Windows**, for the PC runner that traces the game. The clang of Visual Studio's "C++ Clang tools"
   component works; the scripts find it there by themselves, or set `CLANG` in step 5.
5. **makerom v0.19.0** from [Project_CTR's releases](https://github.com/3DSGuy/Project_CTR/releases), to make the
   CIA. Compare the SHA-256 the release page gives with your download. Put `makerom.exe` on `PATH` or set `MAKEROM`
   in step 5.

## 3. Get the source

```bash
git clone https://github.com/EthanB100/sarecomp3ds.git
cd sarecomp3ds
```

A path without spaces is simplest. A path with spaces works too: `build.sh` maps it to a spare drive letter while it
builds.

## 4. Get the RAM snapshot

The app starts the game from a picture of the Dreamcast's memory taken on the 50/60 Hz screen,
`postpal-main-ram.bin` (16,777,216 bytes). Today it comes from the installer of the PC project
[Sonic Adventure Recompiled](https://github.com/sonicfreak1337/SARecomp) by SoNiCFReaK, which builds it from your own
disc. This project was made and tested with release v0.50.0-beta.1
(`SonicAdventureRecompiled-0.50.0-beta.1-Windows.exe`); later releases are untested.

Run that installer with your disc. It writes a folder
`%LOCALAPPDATA%\SARecomp\experimental-content\content-<numbers>\` that holds `postpal-main-ram.bin` and `boot.bin`.
You need both on the PC; the 3DS needs only `postpal-main-ram.bin`. Note the folder's name: you give it to the tools in
the next step.

## 5. Tell the tools where things are

```bash
cp tools/local.env.example tools/local.env
```

Edit `tools/local.env` (it is never committed). Use forward slashes.

| Key | Set it to |
|---|---|
| `SA_GDI` | your `.gdi`, for example `C:/games/sa/sa.gdi` (its tracks next to it) |
| `SA_CONTENT` | the snapshot folder from step 4, for example `C:/Users/you/AppData/Local/SARecomp/experimental-content/content-123` (empty: the tools use the newest `content-*` folder there) |
| `DEVKITPRO_WIN` | only if devkitPro is not in `C:/devkitPro` |
| `MAKEROM`, `CLANG` | only if they are not on `PATH` |

The file explains the other keys. A variable set in your shell wins over the file.

## 6. A first build

This proves the toolchain. It has no generated code yet, so the app it makes runs only the interpreter and is far too
slow to play.

```bash
tests/run.sh       # 22 checks that need no game data, each prints OK (5 to 10 minutes)
./build.sh -j2     # about a minute; ends with sarecomp3ds.3dsx in the repository folder
```

The build warns `source/recomp/recomp_table.c is missing: interpreter-only build`. That is expected here.

## 7. Make the generated set

The generated set is the game's own code turned into C on your PC. It is what makes the app playable. The recompiler
translates only code it has seen run, so the PC first plays the game in its interpreter and records which code runs.
One script does all of it:

```bash
tools/make_set.sh
```

It reads your disc and snapshot from `tools/local.env`, prints each step with a rough time, and ends with
`make_set: the generated set is ready`. What it does, in order:

1. Builds the PC runner (under a minute).
2. Traces the boot and the attract demos, two runs side by side (about 15 minutes).
3. Lets the warp bot play every stage, boss, field and sub-game of the six stories, two at a time
   (`tools/recomp/chains.txt`, 20 chains; one to two hours).
4. Scans every program file on the disc for code nobody played (under a minute).
5. Writes the set into `source/recomp_fast` (a minute or two).
6. Compiles the sound driver into `source/recomp/arm7_static.inc` (seconds).
7. Builds the set's own PC runner and checks the direct links between blocks; targets that don't verify go into
   `build/nolink_fast.txt` and the set is made again without them (10 to 20 minutes).

In all it takes about one and a half to three hours, almost all of it unattended. With the app of step 8 the
repository folder grows to about 1.5 GB. Everything it writes is made from your disc and stays out of git:
`build/` and `source/recomp_fast/` are ignored.

The warp step ends with a line like `warp: 20 runs, 252 targets: 231 ok, 15 partial, 3 no control, 3 failed`. A
few targets the bot doesn't reach or leaves early are normal; `build/make_set/targets.csv` lists them.

You can stop it at any time with Ctrl+C. Run it again and it goes on where it stopped: a chain that was cut off runs
again from its start, and a step whose output is there and whose inputs have not changed is skipped. `--force`
redoes everything, `--redo STEP` one step and those after it, `--help` lists the options.

For a first playable set sooner, `tools/make_set.sh --quick` plays three short chains instead of the full list
(about 40 minutes in all). The app then runs more of the game in the interpreter, slower in the stages nobody played.
Run `tools/make_set.sh` later without `--quick`: it keeps what is done and adds the rest.

If a step fails, the script stops with the step's name and its log in `build/make_set/`. A warp-bot chain that fails
is only a warning: the set is made without it, and `build/cov/<chain>_trace/err.txt` says why.

## 8. Build the app and its CIA

```bash
./build.sh -j2                      # 5 to 10 minutes: sarecomp3ds.3dsx and .elf
tools/packaging/build_cia.sh        # seconds: dist/sarecomp3ds.cia
```

`build_cia.sh` checks the CIA and ends with `ciacheck: OK: the CIA's code is the ELF`. A line `CIA CHECK FAILED`
means the CIA must not go to a console. Without your own pictures in `assets/` ("CIAs" in part 2) the HOME Menu
banner shows the title as plain text.

## 9. Put the files on the SD card

```
sdmc:/3ds/dspfirm.cdc                         DSP firmware (step 10)
sdmc:/3ds/sarecomp/postpal-main-ram.bin       the snapshot from step 4
sdmc:/3ds/sarecomp/sa.gdi                     your disc
sdmc:/3ds/sarecomp/track01.bin ...            and its tracks, as the .gdi names them
sdmc:/cias/sarecomp3ds.cia                    anywhere FBI can browse to
```

The app opens `sa.gdi`, or the only `.gdi` in the folder. With another name and several `.gdi` files there, add
`gdi=<file name>` to `sdmc:/3ds/sarecomp/config.txt`. The app keeps its save card, settings and log in the same
folder and writes nowhere else.

## 10. The DSP firmware

Sound needs `sdmc:/3ds/dspfirm.cdc`, dumped from your own console. If the file is not there, run the DSP1 homebrew
([zoogie/DSP1](https://github.com/zoogie/DSP1)) once from the Homebrew Launcher; it writes the file. Many
custom-firmware setups have done this already.

## 11. Install with FBI

Open FBI, browse to the CIA on the SD card and choose "Install CIA". The HOME Menu then shows "Sonic Adventure". Start
the game from there: a `.3dsx` started from the Homebrew Launcher does not get the memory it needs.

## 12. First start

The bottom screen asks "Help improve the game?". "No, thanks" keeps no log; you can change it later in the Menu
(Settings, Log). Then the game loads the snapshot and the disc and the boot movies play.

## Troubleshooting

| You see | Do this |
|---|---|
| `No .gdi found in sdmc:/3ds/sarecomp` | Copy the `.gdi`, its tracks and the snapshot into that folder. |
| `N .gdi files in ...` | Name your disc `sa.gdi`, or add `gdi=<file name>` to `config.txt`. |
| `Boot failed` and `missing .../postpal-main-ram.bin` | The snapshot is not in `sdmc:/3ds/sarecomp/`. |
| `postpal-main-ram.bin is not the Sonic Adventure PAL v1.003 snapshot` | The snapshot comes from another release or is damaged; make it again (step 4). |
| `disc is "..." ...: this app runs only the European Sonic Adventure, PAL v1.003` | Your disc is another release. No other release can run. |
| `could not open disc ...` | A track file is missing or misnamed: the names must match the `.gdi`'s lines. |
| `Not enough memory` ... `Install and launch the CIA` | You started a `.3dsx`. Install the CIA (step 11). |
| `Audio: off (no DSP firmware?)`, no sound | `sdmc:/3ds/dspfirm.cdc` is missing (step 10). |
| `Mixed build` | Delete `build/3ds-fast` and build again. |
| The PC runs out of memory while building | Build with `./build.sh -j1`: one generated file needs up to 3.5 GB. |
| The link stops with `program image ... ends past 0x04000000` | The set is too big for the 3DS. Generate it again with a lower `--budget-kb` (part 2, "What `make_set.sh` runs"). |
| The game runs, but very slowly everywhere | Check that `source/recomp_fast/recomp_table.c` exists, then rebuild (step 8). |
| `regen_tables.sh: no base trace ...` | It expects the project's own traces. Use `tools/make_set.sh` (step 7). |

For anything else, turn the log on and look at [LOGS.md](LOGS.md).

# Part 2: for developers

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
| `links` | `RECOMP_DIR=source/recomp_fast tools/run_host.sh --build-only`, then 600 fields with `SA_LINKS_LIST` | `build/host-fast/sarecomp-host.exe`, `build/nolink_fast.txt` |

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
- **Tier rules** (`--tier-rules FILE`, the fast set only) are described in
  [design/threaded-tier.md](design/threaded-tier.md).

## Checking a set

A set's name is the first 8 hex digits of `sha256sum recomp_*.c | sha256sum`, run in its folder. The same traces and
generator give the same hash. After a new set: the gates and the rounding check
(`EXTRA_CFLAGS=-frounding-math tools/gates.sh`), then 3DS builds of both apps
([TESTING.md](TESTING.md)).

Copy generated files between checkouts with plain `cp` and then `touch` them. A copy that keeps old modification
times makes make link stale objects (duplicate `B_` symbols).

| Generated file | Made by | Needed by |
|---|---|---|
| `source/recomp_fast/recomp_*.c` | step 7 (`tools/make_set.sh`) | the apps (without it they link the exact set, or the interpreter only) |
| `source/recomp/recomp_*.c` | the exact set above | the PC runner and the gates |
| `source/recomp/arm7_static.inc` | `tools/recomp/arm7gen.py` | optional: the sound CPU compiled |
| `build/trace/*` | host runs, `sh4static.py`, `funcprof.sh` | the generators |
| `build/nolink_fast.txt` | `SA_LINKS_LIST` runs | the fast set's links |
| `build/linkorder_fast.ld` | `tools/layout/linkorder_regen.sh` | optional: a faster console build |

## What `build.sh` does

- It builds the app, or the hardware test with `--hwtest`, and sets their defines itself. Test switches go in
  `EXTRA_CFLAGS` (for example `EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh` for the Azahar benchmark build). Plain `make`
  stops: the defines come from `build.sh`.
- It keeps each build folder's flags (`build/3ds-fast/cflags.txt`) and deletes only the objects a flag change reaches.
- It links the fast set when `source/recomp_fast/recomp_table.c` exists (`SA_FAST_TABLES=exact` links the exact set,
  `SA_NO_LINKS=1` turns the links off).
- It lets two 3DS builds compile at once on the PC; a third prints "waiting for a 3DS build slot".
- It writes `source/platform/3ds/build_id.h`, so every log names its build.

Every link checks that the image ends below `0x04000000` (`source/platform/3ds/image_limit.ld`). Azahar does not
enforce this; a console does.

## CIAs

`build_cia.sh` runs `ciainfo.py` and `ciacheck.py` on every CIA and keeps the ELF as `build/elf/<build id>.elf` for
crash reports. It refuses a build with test switches unless you pass `--test-build`. **CIAs are never compressed**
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

## What the tools touch outside the repository

- `build.sh`: a `subst` drive letter while it builds (only for a path with spaces) and the build-slot folders in
  `%LOCALAPPDATA%\sarecomp3ds\build-slots`.
- `tools/azahar/*`: one Azahar folder and its emulated SD card
  ([tools/azahar/README.md](../tools/azahar/README.md)).
- Nothing writes to your disc or snapshot folders, and no tool opens a network connection.
