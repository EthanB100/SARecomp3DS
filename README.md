# Sonic Adventure 3DS

Sonic Adventure 3DS runs the Dreamcast game Sonic Adventure (the European disc, PAL v1.003) on the New Nintendo 3DS.
It is not a port of the game's source: the 3DS runs the Dreamcast's own program through an SH-4 interpreter, code
recompiled ahead of time from your disc, and hand-written replacements for the hottest loops. The game's own sound
driver runs on an emulated sound chip, and its graphics are redrawn with citro3d.

This is an unofficial homebrew project. The repository holds no game data and there are no builds to download: you
build it from your own disc, and what you build stays with you.

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) explains how it works.

## What you need

- A New 3DS or New 2DS with custom firmware (Luma3DS) and FBI. The Old 3DS is too slow.
- Your own Sonic Adventure disc, European release PAL v1.003 (MK-5100050), as a `.gdi` with its tracks. No other
  release runs.
- The RAM snapshot `postpal-main-ram.bin`, made from your disc by the installer of the PC project
  [Sonic Adventure Recompiled](https://github.com/sonicfreak1337/SARecomp).
- A Windows PC with devkitPro, Git for Windows, Python 3 and clang.

This project cannot help you get the game, a disc image or the snapshot, and closes requests for them.

## Status

The game runs from the boot movies through every story: action stages, bosses, adventure fields, sub-games and the
Chao gardens. Story movies play at full speed. The Menu, warps, the bottom-screen HUD and START skipping work on a
console.

It does not run at full speed. The game is CPU-bound almost everywhere; on the six slowest acts the console averages
about 20 fps (30 is full speed).

Known issues:

- As Tails in Casinopolis the sound breaks up.
- Speed Highway's turning panels make a loud, harsh sound.
- A few stray bright pixels show around leaves.
- Not drawn yet: shadows (modifier volumes), vertex fog, render to texture.
- Not emulated yet: the sound chip's DSP effects, LFO and filter.

[docs/ROADMAP.md](docs/ROADMAP.md) has the rest of what is open.

## Quick start

[docs/BUILDING.md](docs/BUILDING.md) has every step. In short:

1. Install devkitPro (3DS), Git for Windows, Python 3, clang and makerom.
2. Run the Sonic Adventure Recompiled installer with your disc to get the snapshot.
3. Clone this repository, copy `tools/local.env.example` to `tools/local.env` and fill in your disc and snapshot.
4. `tools/make_set.sh`: the PC plays the game in its interpreter and generates the code from your disc. This is the
   long step: one and a half to three hours, unattended.
5. `./build.sh -j2` and `tools/packaging/build_cia.sh`, then install `dist/sarecomp3ds.cia` with FBI.
6. Copy the disc, its tracks and the snapshot to `sdmc:/3ds/sarecomp/`, and the DSP firmware to
   `sdmc:/3ds/dspfirm.cdc`.

## Controls

- Circle Pad: analog stick. D-Pad, L and R (triggers), START as on the Dreamcast.
- A and B jump, X and Y do the action (spin dash and so on). In the game's menus A is OK and B is back.
- Hold START and SELECT for two seconds to quit.
- Hold SELECT, or press ZL and ZR together, to open the Menu:
  - Warp: any stage, boss or field as any of the six characters, on a temporary save that leaves yours untouched.
  - Settings: picture, HUD and bottom screen, sound, buttons, game options and the log.
- START skips a story cutscene, START or A a story movie, as in Sonic Adventure DX. On your own save only four
  cutscenes can be skipped so far (Sonic's and Amy's first two); after a warp almost every scene can.

Every setting and `config.txt` key is in [docs/CONFIG.md](docs/CONFIG.md).

## Privacy

The app has no network code and writes only to its own folder, `sdmc:/3ds/sarecomp/`. It keeps no log unless you turn
one on. [docs/LOGS.md](docs/LOGS.md) says what a log holds and what never to attach to an issue.

## Documents

[docs/BUILDING.md](docs/BUILDING.md) to build and install; [CONTRIBUTING.md](CONTRIBUTING.md) to change the code;
everything else is in [docs/](docs/).

## Credits

- [pl_mpeg](https://github.com/phoboslab/pl_mpeg) by Dominic Szablewski (MIT): the movie decoder.
- [bannertool](https://github.com/carstene1ns/3ds-bannertool) by Steveice10 and carstene1ns (MIT): the HOME Menu
  banner's template.
- [devkitPro](https://devkitpro.org): devkitARM and libctru; [citro3d](https://github.com/fincs/citro3d) by fincs;
  [makerom](https://github.com/3DSGuy/Project_CTR) for CIAs.
- [Sonic Adventure Recompiled](https://github.com/sonicfreak1337/SARecomp) by SoNiCFReaK: the RAM snapshot its
  installer writes and the CPU state after the PAL screen. No code was copied from it.
- Flycast, MAME, Highly Theoretical and KallistiOS, whose sources document the Dreamcast's hardware.
- [Azahar](https://github.com/azahar-emu/azahar), the 3DS emulator the test scripts drive.

## Licence

Copyright (C) 2026 EthanB100 and contributors.

This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
version. This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See [LICENSE](LICENSE) for details.
Third-party code keeps its own licence ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).

This project is unofficial and is not affiliated with or endorsed by SEGA, Sonic Team, CRI Middleware or Nintendo.
"Sonic Adventure" and "Dreamcast" are trademarks of SEGA; "Nintendo 3DS" is a trademark of Nintendo.
