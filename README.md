# Sonic Adventure 3DS

Sonic Adventure 3DS runs the Dreamcast game Sonic Adventure (the European disc, PAL v1.003) on the New Nintendo 3DS.
It is not a port of the game's source: the 3DS runs the Dreamcast's own program through an SH-4 interpreter, code
recompiled ahead of time from the disc, and hand-written replacements for the hottest loops. The game's own sound
driver runs on an emulated sound chip, and its graphics are redrawn with citro3d.

This is an unofficial homebrew project. Each release on the
[Releases page](https://github.com/EthanB100/sarecomp3ds/releases) has a ready-to-install `sarecomp3ds.cia`. You
need your own disc to play. The repository itself holds source code only.

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) explains how it works.

## What you need

- A New 3DS or New 2DS with custom firmware (Luma3DS) and FBI.
- Your own Sonic Adventure disc, European release PAL v1.003 (MK-5100050), as a `.gdi` with its tracks.

This project cannot help you get the game or a disc image, and closes requests for them.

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

## What this version adds

Beyond running the Dreamcast game, the 3DS version has:

- **The bottom screen.** The HUD (rings, time, lives), boss gauges, race displays and place names are drawn there,
  over a picture per level; you can use pictures of your own. Froggy turns there on Sand Hill and in Big's stages.
- **The Menu** (hold SELECT): warps to any stage, boss or field as any of the six characters, and the settings.
- **Skipping** with START: after a warp, every story movie and almost every cutscene. On your own save, every story
  movie but one (on the Egg Carrier) and, of the cutscenes, at most the first scene of a story: Sonic's and Tails'
  are confirmed on a real save; Knuckles', Amy's and Big's were checked only on a test save and may not skip on
  yours.
- **Game options:** Keep game speed, Tails follows Sonic, and the game's 50 Hz mode.
- **Saves on the SD card**, in the game's own memory-card format.
- **No network, and no log** unless you turn one on.
- **A 3D version**, a separate release: the top screen in stereoscopic 3D ([below](#the-3d-version)).

## Install

1. Get `sarecomp3ds.cia`: download it from the [Releases page](https://github.com/EthanB100/sarecomp3ds/releases), or
   let FBI fetch it (step 4).
2. Copy your `.gdi` and its track files into `sdmc:/3ds/sarecomp/` on the SD card. Keep the track names the `.gdi`
   lists.
3. Sound needs `sdmc:/3ds/dspfirm.cdc`, dumped from your own console. If your card doesn't have it, run
   [DSP1](https://github.com/zoogie/DSP1) once from the Homebrew Launcher.
4. Copy the CIA anywhere on the SD card, select it in FBI and choose "Install CIA". Or, with the console online, open
   FBI's "Remote Install", choose "Scan QR Code" and scan this code, which installs version 0.2.0:

   ![QR code that installs sarecomp3ds.cia, version 0.2.0](docs/install-qr.png)
5. Start "Sonic Adventure" from the HOME Menu.

The very first start prepares the game from your disc: the bottom screen says "Preparing the game from your disc"
and counts up until it says "Ready". Leave the console on until then. The result is kept on the SD card as
`sdmc:/3ds/sarecomp/postpal-main-ram.bin`, so later starts skip this.

At the first start the bottom screen also asks "Help improve the game?". "No, thanks" keeps no log; you can change it
later in the Menu (Settings, Log). Then the boot movies play.

To build the app yourself, or to change it, follow [docs/BUILDING.md](docs/BUILDING.md): one command,
`tools/setup.sh`, on a Windows PC.

## The 3D version

"Sonic Adventure 3D" is the same game with the top screen in stereoscopic 3D; the 3D slider sets how deep it looks.
It is a separate release, [v0.2.0-3d](https://github.com/EthanB100/sarecomp3ds/releases/tag/v0.2.0-3d), with its own
file, `sarecomp3ds-3d.cia`. Install it as above (download it, or scan this code in FBI's "Scan QR Code"):

![QR code that installs sarecomp3ds-3d.cia, the 3D version 0.2.0](docs/install-qr-3d.png)

It installs beside the normal game under the name "Sonic Adventure 3D", needs the same files in `sdmc:/3ds/sarecomp/`
and shares that folder's save and settings with it.

With 3D on, the game runs about 5% slower on the console and the graphics chip has about twice the work; with 3D off
or the slider down it costs nothing measurable. In the Menu, Settings, 3D: **3D** on or off, **Depth** (how deep at
the slider's top), **Pop-out** (things nearer than the screen come out of it) and **Screen** (where the screen sits in
the picture's depth: by scene, fixed, or at your character).

**Screen** has three modes:

- **By scene** (the default): the screen's depth is chosen for each kind of scene. In stages and fields it sits near
  your character, in boss fights and the Chao gardens nearer still.
- **Fixed**: the screen sits at one depth, wherever you are.
- **Character**: the screen follows your character, who then stands at the screen while things nearer than him come
  out a little. In play this mode keeps a small pop-out of its own, so the Pop-out row then acts only in cutscenes
  and menus.

The 3D version is newer and less tested than the normal game. [docs/design/stereo-3d.md](docs/design/stereo-3d.md)
says how it works.

## Troubleshooting

| The app shows | Do this |
|---|---|
| `No .gdi found in sdmc:/3ds/sarecomp` | Copy your `.gdi` and its tracks into that folder. |
| `N .gdi files in ...` | Name yours `sa.gdi`, or add `gdi=<file name>` to `sdmc:/3ds/sarecomp/config.txt`. |
| `The game could not be prepared from this disc` | The disc is not PAL v1.003, or not whole: copy the `.gdi` and every track file again. A modified disc cannot be prepared ([docs/MODS.md](docs/MODS.md)). |
| `The game could not be prepared on this console` | The disc's boot files passed their checks, but the image made is not the expected one: another file of your copy is damaged, or the console computed something differently. Copy the tracks again and retry; if it stays, open an issue with `log.txt` ([docs/LOGS.md](docs/LOGS.md)): its `prepare:` lines say where. Meanwhile an image made on a PC (`tools/setup.sh`) copied to `sdmc:/3ds/sarecomp/` works. |
| `Ready. It could not be saved on the SD card` | Usually the card is full or locked. Free some space (16 MB), or every start prepares the game again. |
| `Not enough memory to prepare the game` | Start the app again; if it repeats, report it with the log ([docs/LOGS.md](docs/LOGS.md)). |
| `Boot failed` and `... is not the Sonic Adventure PAL v1.003 snapshot` or `this app runs only the European Sonic Adventure` | `postpal-main-ram.bin` or the disc is of another release. Only PAL v1.003 runs. Delete `postpal-main-ram.bin`: the next start makes it again from your disc. |
| `could not open disc ...` | A track file is missing or misnamed: the names must match the `.gdi`'s lines. |
| `Not enough memory` ... `Install and launch the CIA` | You started a `.3dsx`. Install the CIA. |
| `This release needs a New 3DS.` | The Old 3DS is not supported. |
| `Audio: off (no DSP firmware?)`, no sound | `sdmc:/3ds/dspfirm.cdc` is missing: run DSP1 (Install, step 3). |

For anything else, turn the log on and look at [docs/LOGS.md](docs/LOGS.md).

## Controls

- Circle Pad: analog stick. D-Pad, L and R (triggers), START as on the Dreamcast.
- A and B jump, X and Y do the action (spin dash and so on). In the game's menus A is OK and B is back.
- Hold START and SELECT for two seconds to quit.
- Hold SELECT, or press ZL and ZR together, to open the Menu:
  - Warp: any stage, boss or field as any of the six characters, on a temporary save that leaves yours untouched.
  - Settings: picture, HUD and bottom screen, sound, buttons, game options and the log.
- Skipping with START (a story movie also with A). After a warp every movie and almost every cutscene can be
  skipped. On your own save only the story movies (all but one, on the Egg Carrier) and at most the first scene of
  Sonic's, Tails', Knuckles', Amy's and Big's story, when your saved story state matches a save it was checked on.
  That is confirmed on a real save for Sonic's and Tails' first scene; the other three were checked only on a test
  save (a fresh card), so they may not skip on yours. The game copies your save file aside before the first skip of
  a session (if the copy fails, nothing is skipped). Any other scene plays, and the bottom screen says so.

Every setting and `config.txt` key is in [docs/CONFIG.md](docs/CONFIG.md).

## The Menu and its settings

Hold SELECT for half a second, or press ZL and ZR together, to open the Menu. Up and Down pick a row, A or Left and
Right change it, B goes back.

**Warp.** Pick a character and a place, then "Warp now". The first warp of a session asks once: after "Yes, warp" you
play on a temporary save, and your own save file is not written again until you start the game anew. While a warp is
on its way the bottom screen says so.

**Settings** has five groups. A value you changed this session shows in gold; a row that applies at the next start
says so.

| Group | What you can set |
|---|---|
| Picture | The picture's shape, supersampling (sharper, slower), smooth text, how sharp distant textures are |
| HUD and bottom screen | Where the HUD is drawn, the boss gauge, the bottom screen's pictures and their brightness, the progress bar, place names, the ring counter, the fps counter |
| Sound and buttons | A volume boost; the face buttons' layout |
| Game | Keep game speed, Tails follows Sonic, Skip cutscenes, Skip movies, Video mode (60 or 50 Hz) |
| Log | The session log, and a recording for bug reports |

The last row resets every setting but the session log. Your choices are kept in `sdmc:/3ds/sarecomp/settings.txt`.
[docs/CONFIG.md](docs/CONFIG.md) says what each row does and lists the `config.txt` keys.

## Privacy

The app has no network code and writes only to its own folder, `sdmc:/3ds/sarecomp/`. It keeps no log unless you turn
one on. [docs/LOGS.md](docs/LOGS.md) says what a log holds and what never to attach to an issue.

## Documents

[docs/BUILDING.md](docs/BUILDING.md) to build it yourself; [CONTRIBUTING.md](CONTRIBUTING.md) to change the code;
everything else is in [docs/](docs/).

## Credits

- [pl_mpeg](https://github.com/phoboslab/pl_mpeg) by Dominic Szablewski (MIT): the movie decoder.
- [bannertool](https://github.com/carstene1ns/3ds-bannertool) by Steveice10 and carstene1ns (MIT): the HOME Menu
  banner's template.
- [devkitPro](https://devkitpro.org): devkitARM and libctru; [citro3d](https://github.com/fincs/citro3d) by fincs;
  [makerom](https://github.com/3DSGuy/Project_CTR) for CIAs.
- [Sonic Adventure Recompiled](https://github.com/sonicfreak1337/SARecomp) by SoNiCFReaK: the CPU state after the
  PAL screen, first taken from the RAM snapshot its installer writes, and that snapshot, against which the app's own
  preparation from the disc was checked. No code was copied from it.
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
