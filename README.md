# Sonic Adventure 3DS

An unofficial homebrew that runs the Dreamcast game **Sonic Adventure** (the European disc, PAL v1.003) on the
**New Nintendo 3DS**. The repository holds no game data and there are no builds to download: you build it from
your own disc. A `.cia` or `.3dsx` you build contains code generated from the game: keep it to yourself.
(Repository and file names: `sarecomp3ds`.)

It is not a port of the game's source (there is none). The 3DS runs the Dreamcast's own program:

- an SH-4 interpreter, the reference for everything, with high-level emulation of the Dreamcast's BIOS and hardware;
- a static recompiler that turns the game's SH-4 code into C ahead of time, from block traces and a static analysis of
  the disc's code (the generated C is made on your machine from your disc, never committed);
- hand-written native blocks for the hottest loops of the game (the Ninja model renderer, the matrix library, game
  loops), exact to the bit and guarded by hashes of the code they replace;
- the game's own ARM7 sound driver on an emulated AICA, played through the 3DS DSP;
- a renderer that captures the PowerVR2 display lists and redraws them with citro3d on the top screen; the game's
  HUD moves to the bottom screen.

The Old 3DS is too slow and is not supported. [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) explains how it works.

## Status

The game runs on the New 3DS from the boot movies through the menus into every story, the action stages, bosses,
adventure fields, sub-games and Chao gardens, **but not yet at full speed**: it is CPU-bound almost everywhere. In the
app gameplay runs at about 22 pictures a second (30 is full speed), measured on a New 3DS in November 2026 with a build
older than this tree; the slowest acts at 14-18, and movies at full speed nearly all the time. Missing or approximate:
shadows (modifier volumes), vertex fog, render to texture, the sound chip's DSP effects, LFO and filter
([docs/ROADMAP.md](docs/ROADMAP.md)). The numbers and how they are measured are in [docs/PERFORMANCE.md](docs/PERFORMANCE.md).

## The apps

| App (HOME Menu name) | What it is | Build command | CIA |
|---|---|---|---|
| **"Sonic Adventure"** | **the one to play**: the game's maths exact, timing relaxed where a player cannot notice it; movies decoded natively; the Menu with Warp and Settings (hold SELECT, or ZL+ZR) | `./build.sh -j2` | `dist/sarecomp3ds.cia` |
| "SA 3DS hardware test" (the hardware test) | the console test: replays a recording as fast as the console can and writes a run folder | `./build.sh --hwtest -j2` | `dist/sarecomp3ds-hwtest.cia` |

The PC test runner also has a slower engine that emulates every cycle: it is the reference the PC checks compare the
apps with ([docs/TESTING.md](docs/TESTING.md)). Each app has its own title ID, so they install side by side; they
share one folder on the SD card.

## What you need

| Input | Where it comes from |
|---|---|
| The disc | **Sonic Adventure, the European disc: PAL v1.003 (MK-5100050)**, your own, unmodified (the only PAL release of the full game; other regions' discs are different programs and are refused). A `.gdi` and its tracks (track names bare or in quotes); a CHD after `chdman extractcd -i disc.chd -o sa.gdi`; not a CDI ([docs/MODS.md](docs/MODS.md) for modded discs). Making an image of your own disc needs a Dreamcast and a dumping tool; this project cannot help with that, provides no image, and closes requests for the game, the image or the snapshot |
| The RAM snapshot `postpal-main-ram.bin` (16,777,216 bytes) | Main RAM after the PAL 50/60 Hz screen. Today it comes from the installer of the PC project Sonic Adventure Recompiled ([github.com/sonicfreak1337/SARecomp](https://github.com/sonicfreak1337/SARecomp); tested: v0.50.0-beta.1), which by its own README works from your own disc; [docs/BUILDING.md](docs/BUILDING.md) says where it writes it. A builder from the disc alone is on the roadmap |
| A New 3DS with custom firmware | Luma3DS, FBI to install CIAs, and `sdmc:/3ds/dspfirm.cdc` (run DSP1 once) for sound |
| A Windows PC | devkitPro, Git Bash, Python 3, LLVM clang; the PC test runner is Win32 code today |

## Building

[docs/BUILDING.md](docs/BUILDING.md) has the whole path: the toolchain, `tools/local.env` (your disc and snapshot
folders), a first build with no generated code, making the generated code from your disc, the two 3DS apps and their
CIAs (`tools/packaging/build_cia.sh`), and the PC test runner (`tools/run_host.sh`).

Be warned: a first build without generated code (the block below) proves your toolchain but runs at a few pictures a
second. The playable build needs the generated code, made from your own disc in several manual steps that take hours
([docs/BUILDING.md](docs/BUILDING.md), "From the disc to a generated set"); there is no one-command path yet. The speeds
under Status were measured with the project's own generated set, which is not published (it is made from the game). In short:

```bash
cp tools/local.env.example tools/local.env    # then fill in SA_GDI and SA_CONTENT
tests/run.sh                                  # the checks that need no game data
./build.sh -j2 && tools/packaging/build_cia.sh   # dist/sarecomp3ds.cia
```

## Installing and playing

Install the CIA with FBI: it gets the New 3DS's 124 MB memory mode and 804 MHz clock (a `.3dsx` from the Homebrew
Launcher may not get the memory and says so). Then put the game files on the SD card:

```
sdmc:/3ds/dspfirm.cdc                     DSP firmware (sound)
sdmc:/3ds/sarecomp/postpal-main-ram.bin   the RAM snapshot
sdmc:/3ds/sarecomp/sa.gdi + track01.bin, track02.raw, track03.bin   your disc
sdmc:/3ds/sarecomp/config.txt             optional settings (docs/CONFIG.md)
sdmc:/3ds/sarecomp/bottom/*.bg            optional bottom-screen pictures (tools/packaging/mkbottom.py)
```

The app keeps its own files in the same folder, `sdmc:/3ds/sarecomp/`: your memory card (`vmu_a1.bin`), your
settings (`settings.txt`) and, when you turn it on, the session log (`log.txt`). It makes no other folder.

- Without a `gdi=` line in `config.txt` the game opens `sa.gdi`, else the only `.gdi` in the folder.
- Controls: Circle Pad = analog stick, D-Pad, L/R = triggers, START; hold **START+SELECT** for two seconds to quit (in
  the hardware test pressing them quits). A and B jump, X and Y do the action (spin dash); in the game's menus A is OK
  and B is back.
- Hold SELECT or press ZL+ZR for the Menu: **Warp** (any stage as any character, on a temporary save), **Settings**, the
  log ([docs/CONFIG.md](docs/CONFIG.md), "The Menu's Settings").
- START skips a story cutscene, and START or A a story movie, as in Sonic Adventure DX (Settings, Game). On your own
  save only four cutscenes can be skipped so far (Sonic's first two, Amy's first two); the others and the movies play
  to the end there. After a warp (a temporary save) almost everything can be skipped. A skipped cutscene can leave
  small differences: characters elsewhere, another camera angle, chance decided differently
  ([docs/CONFIG.md](docs/CONFIG.md), `skip_cutscenes`). Press START, do not hold it.
- Tails does not follow Sonic in most stages by default, which makes busy stages faster (Settings, Game, "Tails
  follows Sonic"; [docs/CONFIG.md](docs/CONFIG.md), `tails_follows`).
- The bottom screen: in the game's menus (the title, the memory-card and file select, the main menu, the character
  select, Options) it shows the game's own menu picture, as on the top screen (on the title a still copy, with the
  game's logo); in levels and fields, the HUD over your own picture for the level, or black. The Settings row Pictures
  (`bottom_bg`) turns both off, and the row FPS counter (`bottom_fps`) hides the frame rate at the bottom right.
- Bottom-screen pictures: your own pictures as `NN_name.png` (`NN` from the list in `tools/packaging/mkbottom.py`),
  converted with `python -I tools/packaging/mkbottom.py <in> <out>`. A `default.bg` is shown where no other picture
  is, and in the game's menus instead of the game's picture. Keep pictures and `.bg` files out of git.

### What the builds write to your SD card

Everything stays on your SD card. The apps have no network code (the CIA does not ask for network, camera, microphone
or friend-list access; the `Dependency` list in `cia/sarecomp3ds.rsf` names system modules, which grants no access), and
on the SD card they touch only `sdmc:/3ds/sarecomp/` (plus reading the DSP firmware `sdmc:/3ds/dspfirm.cdc`).

Every file below is in `sdmc:/3ds/sarecomp/`, next to the game files.

- **The app** writes, by default, only your memory card (below) and, once you change a setting in the Menu or
  answer the first-start question, `settings.txt` (while it is being saved, briefly `settings.tmp` too; a
  `settings.txt` the app did not use at the start, because it lacks its last line `# end` or is too large, is kept as
  `settings.old` by the first save that replaces it). It keeps **no log** unless you turn the log on. An old
  `log.txt` from an earlier session stays on the card as it was. It never writes `config.txt`, and it ignores a
  `replay.txt` (only the hardware test replays one).
- **The first-start question.** At the first start, before the game begins, the bottom screen asks "Help improve the
  game?":

  > The app can keep a session log on your SD card: how the game runs (speed, where you are in the game, crashes),
  > your settings, and technical details of the console and SD card (model, system version, battery, card size, file
  > names).
  >
  > Nothing else is logged or saved. A log only helps if you attach it to a problem report.
  >
  > Your choice takes effect the next time you start the game. You can change it in Settings (hold SELECT while
  > playing).

  It offers `No, thanks` (selected when the page opens) and `Yes, keep a session log`; A chooses. The answer is saved
  as `log=0` or `log=1` in `settings.txt` and applies from the next start; if it cannot be saved, the question comes
  again at the next start. It is not asked when `config.txt` or `settings.txt` already has a `log=` line or a
  `record=1` line, or in the hardware test. Change the answer later in the Menu: Settings, Log, Session log. A
  `log=1` or `log=0` line in `config.txt` works only while `settings.txt` has no `log=` line; after the first-start
  answer it has one, and then the Menu, that line or deleting the file decides.
- **The session log** (when it is on): `log.txt`; the one before becomes `log_prev.txt`.
  It holds the build, the title ID and how it was started, the console's model, system version (it ends in the region
  letter), kernel and Luma version, the memory layout, the SD card's cluster size, size, free space and speed, whether
  the DSP firmware file is there, every setting (unknown `config.txt` lines copied as they are), the names of the
  `.gdi` files and of your bottom-screen pictures, a checksum of the memory card (not its contents), the battery once
  at the start, and once a second the speed, the sound's state, the 3D slider's position, where the program is (every
  10 seconds also which kind of translated code runs there, with a checksum of that code) and where you are in the
  game (mode, level, act, character, position); HOME and sleep, warps, disc reads and errors.
  After a crash it also writes
  `crash.txt`, after a stuck GPU wait `gpu_cmdlist.bin`. It never holds your name, friend code, serial
  number, MAC address, Mii, language, country or Wi-Fi settings: the app never reads them. The content has no date or
  time (times count seconds from the start; the file's own date is the console's clock). With the log off nothing of
  this is written, not even a crash report.
- **`record=1`** (the Menu's Settings, Log, **Bug-report recording**, which writes `record=1` and
  `audio_clock=emulated` together; or these lines in `config.txt`) makes the log a recording, for debugging: it adds the
  console's clock at the start (`rtc: base`), every controller change (`input:`), a state checkpoint every 50 seconds
  and, when your memory card holds saves, a copy of the card as the session started (`log_vmu.bin`). It needs the
  log: `record=1` turns the log on when neither `config.txt` nor `settings.txt` has a `log=` line, and `log=0`
  turns recording off. It replays your session exactly only with **`audio_clock=emulated`** as well: the app's default
  sound clock (`real`) follows wall time, and a replay refuses such a log. With the emulated clock the sound may cut out
  when the game runs slowly.
- **The hardware test** (HOME Menu name "SA 3DS hardware test") always logs and records: a tester installs it to make
  exactly these files. It reads `replay.txt` (and its card `replay_vmu.bin`), and `test_config.txt` instead of `config.txt` when
  that file exists ([docs/CONSOLE_TESTING.md](docs/CONSOLE_TESTING.md)). Each run writes a numbered folder
  (`logs/NNNN/`) with that log, `boot.txt`, a per-frame timing table (`frames.csv`), pictures of the game
  (`shots/`), a copy of a card with saves (`vmu.bin`) and, after a crash or a hang, a report of the program's state
  (`crash.txt`, `hang.txt`). A replay never writes your card; started without `replay.txt`, the hardware test is
  normal play on your card and saves to it.
- Your saves are `vmu_a1.bin` (and `vmu_a1.bak`, the save before a session's first save), loaded and saved in place.
  To bring a card from elsewhere, put it there as `vmu_a1.bin`. After a crash, Luma itself may offer to save a crash
  dump in `sdmc:/luma/dumps/arm11/`.

If you send a log to someone, it shows your settings and your console's model and firmware, and, with `record=1` or
from the hardware test, your inputs and when you started. To report a problem with the app: turn the log on (the Menu,
Settings, Log, Session log; a `log=1` line in `config.txt` only while `settings.txt` has no `log=` line), restart the
app, make the problem happen again, then send `log.txt`. A `log.txt` from an earlier session may still be on the card:
check that it is the new one (its date, and the `sys: build` line). Send only `log.txt` or a run folder (without its
`vmu.bin`, a copy of a memory card), never the whole `sarecomp` folder: your memory card sits next to the log
(`vmu_a1.bin`, `vmu_a1.bak`, `vmu_a1.tmp`, `log_vmu.bin`, `log_prev_vmu.bin`, `replay_vmu.bin`), and so do the
game files.

## Checks

The interpreter is the reference: the exact engine, the recompiled code and the native blocks give its state field for
field, and the apps' fast engine changes only timing a player cannot notice (the play app's own defaults that change the game,
such as the scene skip and Tails staying home, are listed in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), "Behaviour
choices"). `tools/gates.sh` runs the checks on the PC
test runner and prints one OK, FAIL or SKIP line each (SKIP: the check replays a recording that is not published); `tests/run.sh` runs the checks that need no game
data. [docs/TESTING.md](docs/TESTING.md) has every check and its expected lines; speed is measured on Azahar and decided
on the console ([docs/PERFORMANCE.md](docs/PERFORMANCE.md)).

## Documents

| Document | What it holds |
|---|---|
| [CONTRIBUTING.md](CONTRIBUTING.md) | the rules about game data, which checks a change needs, how to report a problem |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | how it works, part by part |
| [docs/BUILDING.md](docs/BUILDING.md), [docs/TESTING.md](docs/TESTING.md), [docs/PERFORMANCE.md](docs/PERFORMANCE.md) | building from a disc, the checks, measuring speed |
| [docs/CONFIG.md](docs/CONFIG.md), [docs/CONSOLE_TESTING.md](docs/CONSOLE_TESTING.md) | every `config.txt` key; the console test |
| [docs/design/](docs/design/README.md) | the detailed design of each part and why, with its measurements |
| [docs/COVERAGE.md](docs/COVERAGE.md), [docs/MODS.md](docs/MODS.md), [docs/DC_DX_DIFFERENCES.md](docs/DC_DX_DIFFERENCES.md) | code coverage without playing, modded discs, the Dreamcast and DX versions compared |
| [docs/ROADMAP.md](docs/ROADMAP.md), [docs/GLOSSARY.md](docs/GLOSSARY.md), [CHANGELOG.md](CHANGELOG.md) | what is open, the terms, the releases |

## Credits

- [pl_mpeg](https://github.com/phoboslab/pl_mpeg) by Dominic Szablewski (MIT): the apps' movie decoder.
- [bannertool](https://github.com/carstene1ns/3ds-bannertool) by Steveice10 and carstene1ns (MIT): the banner's CGFX
  template in `tools/packaging/mkbanner.py`.
- [devkitPro](https://devkitpro.org): devkitARM, libctru, and [citro3d](https://github.com/fincs/citro3d) by fincs;
  [makerom](https://github.com/3DSGuy/Project_CTR) (Project_CTR) for CIAs.
- The PC project Sonic Adventure Recompiled by SoNiCFReaK
  ([github.com/sonicfreak1337/SARecomp](https://github.com/sonicfreak1337/SARecomp), built on KatanaRecomp): the RAM
  snapshot its installer writes and the CPU state after the PAL screen. No code was copied from it.
- Flycast, MAME, Highly Theoretical and KallistiOS, whose sources document the Dreamcast's hardware; where this
  project follows one of them, the code says so.
- [Azahar](https://github.com/azahar-emu/azahar), the 3DS emulator the test scripts drive.

## Licence

Copyright (C) 2026 EthanB100 and contributors.

This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
version. This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See [LICENSE](LICENSE) for details.

In short, the project's own code is **`GPL-2.0-or-later`**. Third-party code in the repository keeps its own licence
([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).

The licence covers this project's code only. The repository contains no game data: no disc image, no RAM snapshot,
nothing generated from them. Bring your own legally obtained disc. This project is unofficial and is not affiliated
with or endorsed by SEGA, Sonic Team, CRI Middleware or Nintendo. "Sonic Adventure" and "Dreamcast" are trademarks of
SEGA; "Nintendo 3DS" is a trademark of Nintendo.
