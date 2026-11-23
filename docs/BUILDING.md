# Building

From a disc image and the RAM snapshot to the two 3DS apps (the app and the hardware test), their CIAs and the PC test
runner. The repository holds no game data
and no code generated from the game: you make it on your machine from your own disc, and it never goes into git
([CONTRIBUTING.md](../CONTRIBUTING.md), "Never commit game data").

The scripts are written for Windows today (Git Bash for the shell scripts, Windows PowerShell 5.1 for the Azahar
drivers, a Win32 PC test runner). A Linux or macOS runner is a [ROADMAP](ROADMAP.md) item.

## What you need

| What | Notes |
|---|---|
| devkitPro with devkitARM, libctru and citro3d | default folder `C:\devkitPro` (`DEVKITPRO_WIN` names another); `build.sh` runs make inside devkitPro's msys2 |
| Git for Windows (Git Bash) | runs `build.sh` and the tools' shell scripts |
| Python 3 on `PATH` | run the tools as `python -I tools/<folder>/<tool>.py`, with `cygpath -m` paths on Windows; a few tools need numpy or Pillow: `python -m pip install -r tools/requirements.txt` |
| LLVM clang | for the PC test runner and `tests/run.sh`: `CLANG`, else `clang` on `PATH`, else Visual Studio's LLVM clang (named on a printed line) |
| Project_CTR makerom v0.19.0 | for CIAs ([releases](https://github.com/3DSGuy/Project_CTR/releases)): `MAKEROM`, else `makerom` on `PATH`. The release page shows a SHA-256 for each zip: compare it with your download before you unpack it. `tools/packaging/build_cia.sh` prints the SHA-256 of the `makerom.exe` it runs |
| Azahar (optional) | a portable copy kept for this project, for the drivers in `tools/azahar/` |
| The disc | **Sonic Adventure PAL v1.003 (MK-5100050)**, your own, unmodified: the `.gdi` and its tracks (track names bare or in quotes; a CHD after `chdman extractcd`, [MODS.md](MODS.md) "Accepted disc images"). Only the European PAL v1.003 disc runs (the only PAL release of the full game; other regions' discs are refused) ([MODS.md](MODS.md) for modded discs) |
| The RAM snapshot `postpal-main-ram.bin` | 16,777,216 bytes: main RAM right after the PAL 50/60 Hz screen. Today it comes from the installer of the PC project Sonic Adventure Recompiled by SoNiCFReaK ([github.com/sonicfreak1337/SARecomp](https://github.com/sonicfreak1337/SARecomp)): the release this project was built and tested with is v0.50.0-beta.1 (`SonicAdventureRecompiled-0.50.0-beta.1-Windows.exe`; later releases not tested), which works from your own disc (its README: the game's files come from your disc, none ship with the installer) and writes it to `%LOCALAPPDATA%\SARecomp\experimental-content\content-*\`. A builder that makes it from the disc alone is a [ROADMAP](ROADMAP.md) item |

## Local settings: `tools/local.env`

Copy `tools/local.env.example` to `tools/local.env` (git-ignored) and fill it in. A variable set in the environment wins
over the file; use forward slashes in paths. The shell scripts read it through `tools/localenv.sh`, the Python tools
through `tools/localenv.py`, the Azahar drivers through `tools/localenv.ps1`.

| Key | For |
|---|---|
| `SA_GDI` | the disc image (its tracks next to it): every host run, gate and replay |
| `SA_CONTENT` | the folder that holds `postpal-main-ram.bin`; empty: the newest `content-*` folder the PC project's installer (README, What you need) wrote, named on a printed line |
| `DEVKITPRO_WIN` | devkitPro's folder (default `C:/devkitPro`) |
| `SA_PYTHON` | the python that runs `tools/layout/coldsplit.py` during a 3DS build (default: the first on `PATH` that runs) |
| `SA_BUILD_SLOTS`, `SA_BUILD_SLOTS_DIR` | how many 3DS builds may compile at once on the PC (default 2; 0 = no limit) and the folder of their slots (default `%LOCALAPPDATA%\sarecomp3ds\build-slots`) |
| `MAKEROM`, `CLANG` | the tools above |
| `SA_AZAHAR` | the portable Azahar folder of `tools/azahar/` |
| `SA_SESSION` | an extra recorded session folder (`log.txt` and its scene map `host/scenes.txt`, the layout of `funcprof.sh --session`) that the layout tools and `fastcheck.py` also profile (optional) |
| `SA_DSPFIRM` | your console's `dspfirm.cdc`, for the Azahar runs' sound (optional) |
| `SA_ALLOWED_EMAILS`, `SA_CHECK_IDENTITY` | the commit-address check of `tools/check_public.py` (CONTRIBUTING.md) |

## A first build, with no generated code

A fresh clone has no generated code, and everything still builds: without `source/recomp/recomp_table.c` (and without
a fast set) the PC runner and the apps run the interpreter and the native blocks only (`RECOMP_EMPTY`): far slower, with
the same results.

```bash
tests/run.sh                       # the checks that need no game data
tools/run_host.sh 600              # the PC runner: builds build/host/sarecomp-host.exe, runs 600 fields
./build.sh -j2                     # the app, interpreter only: sarecomp3ds.3dsx
```

`tools/gates.sh` refuses a runner without recompiled code unless `GATES_ALLOW_EMPTY=1` (its "recompiled" runs would be
the interpreter); `GATES_ALLOW_EMPTY=1 tools/gates.sh g5600` compares the interpreter with itself and checks the final
line ([TESTING.md](TESTING.md)).

## From the disc to a generated set

The generated code is what makes the builds fast. Every step below reads the game, so everything it writes stays out of
git. A script that does it in one go is a [ROADMAP](ROADMAP.md) item. The speeds in this repository were measured with the
reference set, made from traces that include two recordings of play, which are not published. A set made from your own traces is
as exact and may be faster or slower.

1. **Traces** (`*.satb`, in `build/trace/`): which code the game runs. The PC runner writes one for any run with
   `SA_NO_RECOMP=1 SA_TRACE_BLOCKS=<file>.satb` (the interpreter sees every block):
   - unattended boots: `SA_PRESS_START40=1` (START now and then: title, Sonic's story, the Chaos 0 fight) or no input at
     all (the boot movies and the attract demos);
   - the warp bot: `SA_WARP=<level>,<act>,<character>` plays a chosen act by itself; `tools/recomp/covrun.py` runs the
     whole matrix of levels and characters and writes a manifest ([COVERAGE.md](COVERAGE.md));
   - your own play: a log the app recorded with the log on and `record=1` and `audio_clock=emulated` (the Menu's
     Bug-report recording, or both lines in `config.txt`), replayed with `SA_REPLAY=log.txt` (the PC runner replays it
     in fast mode);
   - static discovery, once a few traces of the kinds above exist (its opcode model learns from them):
     `python -I tools/recomp/sh4static.py run --gdi <your.gdi> --work <dir> --out build/trace --manifest
     build/trace/manifest.csv` finds the code of every program file on the disc (it reads `boot.bin` from the snapshot
     folder too) and writes count-0 traces in groups (`static_main`, `_stages`, `_fields`, `_bosses`, `_subgames`,
     `_menus`, `_chao`, `_events`) with their manifest rows ([COVERAGE.md](COVERAGE.md) "Static discovery").

   `tools/recomp/satbtool.py` merges, diffs and counts traces and writes manifest rows.
2. **The manifest** `build/trace/manifest.csv` (`file,kind,group,priority,records,insns,notes`) says which traces enter
   the set, in which group and priority; static groups are added in priority order while the budget allows.
3. **Generate the exact set:** `tools/recomp/sh4recomp.py <traces...> --v2 --min-count 1 --hot-min 40000 --pieces 8
   --piece-min 5000000 --fpu-spec-min 2000 --budget-kb 45000 --manifest build/trace/manifest.csv --out build/regen`
   (`--help` explains each option). `tools/regen_tables.sh` runs exactly this command over the reference set's traces
   (six base traces, two of them recordings of play, plus the warp-bot and static traces) and prints it
   first: use it as the template for your own list. Name your traces explicitly; a glob takes files without their
   manifest rows. `--hot-min` is a run count, so fewer or shorter traces need a lower value. `--budget-kb 45000` keeps
   the generated code within the 3DS's memory ([ARCHITECTURE.md](ARCHITECTURE.md) "Memory on the 3DS"); the generator
   prints what it dropped.
4. **Install it** into `source/recomp/`: `tools/regen_tables.sh --install .` does it for its own output; by hand, copy
   `build/regen/recomp_*.c` with plain `cp` (no `-p`), `touch` them, and delete `recomp_*.c` files the new set does not
   have. A copy that keeps old modification times makes make link stale objects (duplicate `B_` symbols).
5. **The sound driver** (optional; without it the ARM7 is interpreted): `tools/recomp/arm7gen.py <aram.bin>
   <arm7_pcs.txt>` writes `source/recomp/arm7_static.inc` from a sound-RAM dump (`SA_RAM_DUMP=N`) and the driver's
   executed words (`SA_ARM7_READS=1 SA_ARM7_PCS=<file>`).
6. **The function tier** (optional): `tools/recomp/funcprof.sh` profiles recordings on a special runner and writes
   `build/trace/funcs.txt`; the generator adds the tier when the file exists. It profiles the reference set's recordings by
   default (`--trace`, `--session`). To keep only the functions the tier pays for, run
   `tools/recomp/sh4func_prof.py ... --keep-model` on the profiles it made
   ([design/function-tier.md](design/function-tier.md), "Which functions pay").
7. **The fast set** (`source/recomp_fast/`, for the two apps): `tools/regen_tables.sh --untimed --slices
   --links --tskip --nolink build/nolink_fast.txt --install .` (or the same options of `sh4recomp.py`:
   `--untimed --sync-def source/core/fast/fast_sync.def --slices --links --tskip --clinks --nolink FILE`, no pieces).
   `build/nolink_fast.txt` lists the PCs no direct link may target: run the fast PC runner with `SA_LINKS_LIST=<file>`
   for a few hundred fields, merge the PCs it reports (`sort -u`), regenerate, and check the boot line `links: N targets
   verified and watched` ([design/fast-generated-set.md](design/fast-generated-set.md)). Without a fast set the apps
   link the exact one. `--tier-rules FILE` (optional, this set only) gives v2 code to blocks below `--hot-min`: a
   count per trace group and address range, or one block by its table key
   ([design/threaded-tier.md](design/threaded-tier.md) "Tier rules"); the file is game-derived and lives next to the
   traces. A set made with rules gets its own nolink
   pass, the fold check of its block files and per-field runs of the recordings its new code comes from
   ([design/fast-generated-set.md](design/fast-generated-set.md) "Tier rules").
8. **The link order** (optional): `tools/layout/linkorder_regen.sh` profiles recordings in fast mode and writes
   `build/linkorder_fast.ld`, the hot-first order of the fast set's generated functions
   ([design/link-order.md](design/link-order.md)). Remake it after every new fast set, or new functions land in the
   cold tail. Without the file the link uses `source/platform/3ds/textorder.ld` (file order).

**Why your set is as exact as anyone's.** Every generated block is the interpreter's own handlers in the interpreter's
order, and every block carries a hash of the code bytes it was made from: code that differs at run time (an overlay, a
mod, a block your traces never saw) is simply not run from the set. A set made from other traces covers other code and
runs at another speed, but its state is the interpreter's, field for field, and the gates prove it on your machine
([TESTING.md](TESTING.md)). What a contributor cannot reproduce is only the reference set and the gates that replay its unpublished
recordings (they print `SKIP`).

**Checking a set:** a set is named by the first 8 hex digits of the sha256 of the `sha256sum recomp_*.c` output made
inside its folder (`cd source/recomp && sha256sum recomp_*.c | sha256sum`). The same traces and generator give the same
hash. After a regeneration: the gates, the rounding check (`EXTRA_CFLAGS=-frounding-math tools/gates.sh` must give the
same results), a 3DS build of both apps, then the link order.

| Generated or derived file | Made by | Needed by |
|---|---|---|
| `source/recomp/recomp_*.c` (the exact set) | `sh4recomp.py` / `tools/regen_tables.sh` | the PC runner and the gates; the apps when there is no fast set; without it `RECOMP_EMPTY` |
| `source/recomp/arm7_static.inc` | `tools/recomp/arm7gen.py` | optional: the ARM7 runs compiled (the apps and the PC runner) |
| `source/recomp_fast/*` (the fast set) | `tools/regen_tables.sh --untimed ...` | optional: the apps and the fast PC runner |
| `build/trace/*` (traces, the manifest, `funcs.txt`, recordings, scene maps) | host runs, `sh4static.py`, `funcprof.sh` | the generators |
| `build/nolink_fast.txt` | `SA_LINKS_LIST` runs | the fast set with links |
| `build/linkorder_fast.ld` | `tools/layout/linkorder_regen.sh` | optional: faster builds on the console |

A new clone or worktree has none of these: copy them from a checkout that has them (plain `cp`, then `touch`), or
make them.

## The 3DS builds

| App | Command | Output (objects in) | CIA (title ID) | HOME Menu title |
|---|---|---|---|---|
| the app | `./build.sh -j2` | `sarecomp3ds.3dsx`, `.elf`, `.smdh` (`build/3ds-fast`) | `tools/packaging/build_cia.sh` -> `dist/sarecomp3ds.cia` (`000400000FF35E00`) | Sonic Adventure |
| the hardware test ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)) | `./build.sh --hwtest -j2` | `sarecomp3ds-hwtest.3dsx`, `.elf`, `.smdh` (`build/3ds-fast-hwtest`) | `tools/packaging/build_cia.sh --hwtest` -> `dist/sarecomp3ds-hwtest.cia` (`000400000FF35F00`) | SA 3DS hardware test |
| benchmark (for Azahar) | `EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh -j2` | `sarecomp3ds.3dsx` (uncapped, START taps, no card; it always logs and records, like the hardware test) | only as a `--test-build` CIA | |

Both apps run the fast engine (`-DSA_FAST_BUILD`; the hardware test adds `-DSA_HWTEST`): exact maths, with timing
relaxed where a player cannot notice it, and movies decoded with pl_mpeg ([ARCHITECTURE.md](ARCHITECTURE.md) "The fast
engine"). The exact engine, which keeps every emulated cycle's timing, is the reference on the PC: the PC runner and
the gates ([TESTING.md](TESTING.md)).

`./build.sh` (its `--help` has every option):

- builds the app with no flag and the hardware test with `--hwtest`; it sets `-DSA_FAST_BUILD` and `-DSA_HWTEST` itself,
  so `EXTRA_CFLAGS` may not contain them; test switches such as `-DSA_AUTOSTART` go in `EXTRA_CFLAGS`. The Makefile run without
  `build.sh` stops: `EXTRA_CFLAGS lacks -DSA_FAST_BUILD: build through ./build.sh`;
- runs make with `-j2` unless you give a job count (`-jN`): one compiler process on a generated file needs up to about
  3.5 GB of RAM;
- keeps each build directory's flags (`build/3ds-fast`, `build/3ds-fast-hwtest`, `cflags.txt`) and deletes the objects
  a flag change affects, so a change of test switches needs no clean (plain `make` does not track `EXTRA_CFLAGS`);
  `EXTRA_CFLAGS` may not contain `"` or `\`. `EXTRA_CFLAGS` and make's arguments are trusted input (make and the
  compile commands interpret them): never build with flags copied from an untrusted source;
- writes `source/platform/3ds/build_id.h` (`git describe`, the time and the flags), so every log and crash report names
  its build; the two apps share it, so one checkout builds one app at a time (a second build waits);
- maps the checkout to a free drive letter with `subst` for the build when its path has a space (GNU make cannot cope
  with spaces), and removes the mapping afterwards;
- lets at most two 3DS builds compile at once on the PC (folders in the slots folder; dead or 4-hour-old slots are taken
  over); a third prints "waiting for a 3DS build slot";
- picks the fast set's flags from `source/recomp_fast/recomp_table.c` when it exists (`SA_FAST_TABLES=exact` links the
  exact set instead; `SA_NO_LINKS=1` builds a links set with its links off, for an A/B).

Every 3DS link checks that the image ends below the code region's end `0x04000000`
(`source/platform/3ds/image_limit.ld`); Azahar does not enforce this, a real 3DS does. The Makefile also splits the
generated code into hot and cold parts (`COLDSPLIT=0` turns it off) and orders it by the link-order list; `HANDOPT=1`
(the default) puts the hottest hand-written functions first
([design/hand-written-layout.md](design/hand-written-layout.md)).

**CIAs.** `tools/packaging/build_cia.sh [--hwtest]` packs the app you just built into `dist/` (`sarecomp3ds.cia`, or
`sarecomp3ds-hwtest.cia` with `--hwtest`), each app with its own title ID, so they install side by side (FBI). It runs
`tools/packaging/ciainfo.py` (the memory region and modes) and `tools/packaging/ciacheck.py` (the CIA's code is the
ELF, byte for byte) on every CIA, keeps the ELF as `build/elf/<build id>.elf` for crash reports, and refuses a build
with test switches unless `--test-build` is given (its CIA name ends in `-test`, its banner says `TEST BUILD` or `TEST
DEBUG`, and it keeps the app's title ID). The app's RSF is `cia/sarecomp3ds.rsf`; the hardware test's is made from it
(`dist/sarecomp3ds-hwtest.rsf`, its own process name, product code and title ID). The banners say `SONIC ADVENTURE`
on crimson and `SONIC ADVENTURE 3DS TEST` on purple (`tools/packaging/mkbanner.py --theme play` / `hwtest`; the app's
shows your own picture instead when you have one, below), and the committed icons are `cia/icon.png` and
`cia/icon-hwtest.png` (`tools/packaging/mkicon.py`), so the HOME Menu tells them apart. **CIAs are never compressed**
(`EnableCompress: false` in `cia/sarecomp3ds.rsf`): compressed code past 16 MiB wraps the format's 24-bit length and
the console runs garbage. Azahar runs only the `.3dsx`, so a CIA that works there proves nothing about the CIA.

**Banner sound, icon and banner picture** (optional, git-ignored, in `assets/`). These may be game audio or art: they
are never committed (`.gitignore` covers `assets/`, and `tools/check_public.py` refuses them). A clone without them
gets the drawn banner, the committed icon and a silent banner.

- **Sound.** The HOME Menu plays a short sound when the app is selected. `build_cia.sh` puts the WAV named by
  `SA_BANNER_SOUND`, else `assets/banner_sound.wav`, into the banner of both apps (16-bit PCM, 32728 Hz, stereo or
  mono, at most 3 seconds; `tools/packaging/mkbanner.py --sound` refuses anything else; without one the banner has a
  quarter second of silence). Example: `ffmpeg -i in.mp3 -t 3 -ar 32728 -ac 2 -c:a pcm_s16le
  assets/banner_sound.wav`.
- **Icon.** A 48x48 `assets/icon.png` replaces the app's HOME Menu icon `cia/icon.png` (the Makefile's `ICON`; the
  hardware test keeps its own).
- **Banner picture.** The picture on the top screen when the app is selected in the HOME Menu: `SA_BANNER_IMAGE`, else
  `assets/banner.png` (`tools/packaging/mkbanner.py --image`, which needs Pillow, `tools/requirements.txt`). A PNG or
  JPEG of any size: it is fitted inside the banner's 512x256 texture keeping its shape and centred, and the rest is
  see-through. The banner is a 2:1 panel in the middle of the top screen, so a 2:1 picture fills it and a square one
  fills its height (256 of the texture's 512x256 texels); a picture of 512x256 or larger, cut to the shape you want,
  looks best. The texture has 16 levels per colour, so the tool dithers the colours. Only the app's banner takes it:
  the hardware test keeps its purple text banner and a `--test-build` CIA its `TEST BUILD` text. A named picture that
  is missing stops the app's CIA (`banner picture not found`), as a missing sound stops any CIA.
  The picture's panel is larger than the text banners' (`mkbanner.py --plate -18,18,-8.5,9.5`: about 351x175 pixels of
  the top screen instead of 253x127); `SA_BANNER_PLATE` sets the plate (`-13,13,-7.5,5.5` a smaller one). Its texture
  (`mkbanner.py --texture 512x256`) has about 1.46 texels a screen pixel there, so the picture is never magnified;
  `SA_BANNER_TEXTURE=256x128` makes a 256x128 banner texture. The HOME Menu takes a banner model of
  at most 512 KiB once decompressed, so 512x256 is the largest 2:1 texture (and only at 16 bits a texel).
- **Banner in two layers (3D).** `SA_BANNER_BACK` and `SA_BANNER_FRONT` name two pictures of the same size, each
  see-through where the other shows (for example the character and the logo, laid out as in the flat picture): the
  app's banner then draws each on a plate of its own (`mkbanner.py --layers`, both in one texture), the front one
  `SA_BANNER_DEPTH` model units nearer (default 6), so that it stands out
  with the 3D slider up and looks like the flat picture with the slider down: `SA_BANNER_CAMERA` (default 46; 0 turns
  it off) makes the front plate smaller by (camera - depth) / camera, its size for a perspective camera that far away
  (`mkbanner.py --depth-camera`). The HOME Menu's camera is not published: 46 units is a 30-degree view at the
  measured 9.75 pixels a unit. They win over `assets/banner.png`; with `SA_BANNER_IMAGE` also set the CIA
  build stops. The banner's material writes no depth, so the plates are drawn in order (`bnrcheck.py` checks it) and a
  wrong depth sign can only sink the front plate, never cut it. The layered banner's depth is not yet confirmed on a
  console: if the front picture stands behind, build with `SA_BANNER_DEPTH=-6 SA_BANNER_CAMERA=0` (the size camera
  assumes the front plate is nearer, so with a negative depth it would make it larger).
  `tools/packaging/bnrcheck.py FILE.bnr [--render OUT.png]` reads any banner back, checks its structure (the CIA
  build runs it on every banner) and draws it on a 400x240 top screen as the HOME Menu shows it with the slider down.

## The PC test runner

`tools/run_host.sh [fields]` builds and runs it (`--build-only` builds; `OUT=...` names the executable;
`RECOMP_DIR=source/recomp_fast` builds the fast set's runner in `build/host-fast/`, which runs in fast mode only). It
always compiles with `-ffp-contract=off`, so the PC computes what the 3DS computes (but for the sign of a flushed zero,
[design/sh4-fpu.md](design/sh4-fpu.md)); add the flag by hand to any
other host build. The runner takes `<content dir> <gdi> [fields] [out.ppm]` and writes `build/host/*` relative to the
folder it runs in. Its `SA_*` switches are in [TESTING.md](TESTING.md). Test builds take `EXTRA_CFLAGS`:
`-DNATIVE_TEST_EXITS`, `-DNATIVE_SELFTEST`, `-DIDLE_SKIP_TEST`, `-DSA_INTERP_PROFILE`, `-DAICA_DEBUG`,
`-DRECOMP_NO_CHAIN`, `-frounding-math`. The census of where the interpreter spends its time has its own runner (`tools/research/census_build.sh`).

## Memory and time

- `-j2` (each compile of a generated file needs several GB of RAM; `-j3` at most on a 6-thread PC); one PC-runner build
  at a time; two emulator processes at once at most (`tools/gates.sh` runs its gates one after another).
- `build/` grows to several GB (traces, runners, gate folders): remove copies and run folders you no longer need.
- How long things take (a 6-thread PC): a 3DS app 8-10 minutes clean (the generated objects dominate) and
  under a minute after a hand-written change, the PC runner 4-14 minutes, the default gates about 45 minutes, all of
  them about 3 hours.

## What the tools touch outside the repository

- `build.sh`: a `subst` drive letter while it builds (only when the path has a space); the build-slot folders.
- `tools/azahar/*`: one Azahar folder (`SA_AZAHAR`), its `qt-config.ini` (four settings edited, then put back as found;
  until then also kept in that folder's `azcfg-restore.txt`), its emulated SD card (the run's `replay.txt` and both
  config files, `config.txt` and `test_config.txt`, with `card=0` and `log=1` so that no run opens the memory card,
  whichever app starts; the play app's settings and log files; all moved aside and put back), a `LOCK.txt` while it
  runs, and output and verified backups of your states, card and config in `%TEMP%\sa-azahar-runs\<tag>\`
  ([tools/azahar/README.md](../tools/azahar/README.md), "What these scripts touch"). PowerShell scripts run as
  `powershell -NoProfile -ExecutionPolicy Bypass -File ...`: the policy is lifted for that one process only.
- `tools/local.env` names the folders the tools read (the disc, the snapshot). Nothing writes to them, and no tool
  opens a network connection.
