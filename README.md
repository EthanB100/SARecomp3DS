# Sonic Adventure 3DS

Play the Dreamcast's Sonic Adventure on a New Nintendo 3DS: every character's story, with 3D on the slider, the HUD on
the bottom screen and updates from inside the game. The app reads the game from your own copy of the European release.

This is an unofficial homebrew project in active development. The ready-to-install `sarecomp3ds.cia` is on the
[Releases page](https://github.com/EthanB100/sarecomp3ds/releases). The repository itself holds source code only.

**AI use:** The code and documentation are written by AI (Claude). I decide what gets built, test it on my own New 3DS
and release it.

**New here?** Check [what you need](#what-you-need), then follow the [setup guide](#install). It has four steps.

**Already playing?** See [Updating](#updating). [CHANGELOG.md](CHANGELOG.md) says what each version brings.

<table>
  <tr>
    <th>Emerald Coast</th>
    <th>Speed Highway</th>
    <th>Ice Cap</th>
  </tr>
  <tr>
    <td width="33%"><video src="https://github.com/user-attachments/assets/2bc745be-fd93-40a5-b1c0-1ee0b794d2e3" controls></video></td>
    <td width="33%"><video src="https://github.com/user-attachments/assets/2a607a5a-4773-477c-857f-ebe91a91b752" controls></video></td>
    <td width="33%"><video src="https://github.com/user-attachments/assets/dfbf15ca-bdab-4003-81c8-f60a360539f9" controls></video></td>
  </tr>
</table>

All three in one video, in higher quality: [watch it on YouTube](https://www.youtube.com/watch?v=TiuWS00elLg).

## What it adds

Beyond running the Dreamcast game, the 3DS version has:

- **3D on the slider, 800 pixels without it.** On a console with a 3D screen the 3D slider turns 3D on and sets its
  depth. All the way down, the top screen shows 800 pixels across instead of 400 ([below](#3d)).
- **The bottom screen.** The HUD (rings, time, lives), boss gauges, race displays and place names are drawn there; Egg
  Viper's long gauge and Big's fishing display stay on the top screen (not yet seen on a console). In the game's menus
  it shows the game's own menu picture; in stages and fields the background is black until you add pictures of your own
  ([docs/CONFIG.md](docs/CONFIG.md), `bottom_bg`). Froggy turns there on Sand Hill and, as Big, in Big's stages.
- **The Menu** (hold SELECT): warps, as any of the six characters, to the stages and bosses of that character's story
  (not to Chaos 6 as Big, nor to the fights between two characters) and to the adventure fields; and the settings.
- **Skipping** with START: after a warp, every story movie and almost every cutscene. On your own save, every story
  movie but one (on the Egg Carrier; checked on the PC, not yet seen on a console) and, of the cutscenes, at most the
  first scene of a story: Sonic's and Tails' are confirmed on a real save; Knuckles', Amy's and Big's were checked only
  on a test save and may not skip on yours. A warp as Knuckles into a story not yet started ends his opening movie by
  itself (seen on the PC and in an emulator, not yet on a console).
- **Game options:** Keep game speed, Tails follows Sonic, Reset rings at bosses, and the game's 50 Hz mode.
- **Saves on the SD card** (`sdmc:/3ds/sarecomp/vmu_a1.bin`), in the game's own memory-card format.
- **Updates from the game itself.** At each start the game asks GitHub for one small file that says whether a newer
  version is out. If one is, a page says so once for each version, and the Menu keeps a reminder for up to 14 days.
  "Update now" there (in the release CIA) downloads the new version, checks it and installs it over the game; your save
  and settings stay. Nothing about you or your game is sent, and Settings > Game > Check for updates turns it off
  ([Privacy](#privacy)).

## Status

The game runs from the boot movies through every story: action stages, bosses, adventure fields, sub-games and the
Chao gardens. A player has finished every character's story and the last fight with a published version (reported on
Reddit, 2026-12-23). Story movies play at full speed. The Menu, warps, the bottom-screen HUD and START skipping work on
a console.

It does not run at full speed (30 fps) everywhere. In five of the slowest acts one person's play of a test version of
0.5.0 averaged 28 to 30 fps, with 20 in the slowest second. The fight with Chaos 4 as Tails, slower than those until
0.5.1, averaged 29 fps with 0.5.2 (one fight, the 3D slider down). All of that is from a New 3DS XL;
[docs/PERFORMANCE.md](docs/PERFORMANCE.md) has the figures. Making it faster is ongoing work.

Known issues:

- A player of a published version reported that the last fight, Perfect Chaos, now and then stood still for a few
  seconds at a time. In the project's own fights it never did, and what made it stand still for that player is not
  found.
- In one of the project's own tests the opening film stopped for good. Two ways in which a film can stop like that are
  closed; whether it was one of them is not known. If a film stands still for you all the same, hold POWER until the
  console is off and start the game again.
- As Tails in Casinopolis the sound breaks up.
- Speed Highway's turning panels make a loud, harsh sound.
- A few stray bright pixels show around leaves.
- Not emulated yet: the sound chip's DSP effects, LFO and filter.

[docs/ROADMAP.md](docs/ROADMAP.md) has the rest of what is open.

## What you need

- **A New 3DS with custom firmware** (Luma3DS) and an app to install the game with: Universal-Updater or FBI. A New
  2DS XL may work too, but we haven't tried one. The original 3DS and 2DS are not supported.
- **Your own copy of the European Sonic Adventure** (PAL, MK-5100050), as a `.gdi` file with its tracks. The 3DS can't
  read the disc itself, and neither can an ordinary PC drive. Other kinds of disc copies (`.cdi`, `.chd`, `.cue`) won't
  work. **The American (NTSC) and Japanese releases don't work either:** they are different programs, and this app is
  built for the European one. It plays at 60 Hz, like the American release.
- **About 1.3 GB of free space** on your SD card. Nearly all of it is for the game's files.

Please don't ask us for the game or a disc image. We can't help with that, and we close such requests.

## Install

Already have an older version? Then you don't need all of this: see [Updating](#updating).

### 1. Copy the game to your SD card

Put the SD card into your PC and open the folder `3ds` on it. Make a folder called `sarecomp` in there, if you don't
have one yet. Then copy your `.gdi` file and **all** of its track files into it. Don't rename the tracks, and keep only
one `.gdi` in the folder.

When you're done, it should look something like this (your file names may be different):

```
SD card
└── 3ds
    └── sarecomp
        ├── game.gdi
        ├── track01.bin
        ├── track02.raw
        ├── track03.bin
        └── ... and every other track
```

In other places you'll see this folder written as `sdmc:/3ds/sarecomp/`. `sdmc:` is just the 3DS's name for the SD card.

### 2. Make sure you'll have sound

For sound, the game needs a file called `dspfirm.cdc` in the `3ds` folder. If you use other homebrew, it may already be
there. If not, run [DSP1](https://github.com/zoogie/DSP1) once from the Homebrew Launcher, and it makes the file from
your own console. Without it, the game is silent.

### 3. Install the app

Pick whichever is easier for you:

- **With Universal-Updater:** if you have [Universal-Updater](https://github.com/Universal-Team/Universal-Updater)
  on your 3DS, this is the easiest way. Connect the 3DS to the internet, open it, search for "Sonic Adventure 3DS" and
  install `sarecomp3ds.cia`. A brand-new version can take an hour or two to show up there.

- **With a QR code:** connect the 3DS to the internet and open FBI. Choose "Remote Install", then "Scan QR Code", and
  scan this one. It always installs the newest version:

  ![QR code that installs the newest sarecomp3ds.cia](docs/install-newest-qr.png)

- **By hand:** download `sarecomp3ds.cia` from the [Releases page](https://github.com/EthanB100/sarecomp3ds/releases)
  and copy it anywhere on your SD card. Then find it in FBI and choose "Install CIA".

### 4. Start the game

Open "Sonic Adventure" from the HOME Menu. The very first start takes longer, because the game prepares itself from your
files. The bottom screen says "Preparing the game from your disc" and counts up. Leave the console on until it says
"Ready". The result is kept on your SD card (as `postpal-main-ram.bin`), so later starts skip this.

The bottom screen then asks "Help improve the game?". If you say "Yes", the game keeps a log on your SD card from the
next start on. It is never sent anywhere, and you can change your mind later in the Menu (Settings, Log).

After that the opening movies play, and you're in. Have fun!

### Something not working?

Look for the message you see under [Troubleshooting](#troubleshooting). If it isn't there, open an
[issue](https://github.com/EthanB100/SARecomp3DS/issues) and tell us what happened. A log helps a lot:
[docs/LOGS.md](docs/LOGS.md) explains how to make one.

Want to build the app yourself, or change it? [docs/BUILDING.md](docs/BUILDING.md) shows how, on a Windows PC.

## Updating

When a new version is out and your 3DS is online, the game tells you at the start. Choose "Update now" on that page, or
later "Update to ..." in the Menu (hold SELECT): the game downloads the new version, checks it and installs it. You can
also install a new `sarecomp3ds.cia` over the game in any of the ways in [step 3](#3-install-the-app). Either way your
save, your settings and your game files stay as they are.

The two oldest versions can't update themselves, so they need Universal-Updater or FBI once:

- **0.2.0:** install the new `sarecomp3ds.cia` over it. That's it.
- **"Sonic Adventure 3D" (0.2.0-3d):** 3D is part of the one game now. Install Sonic Adventure, start it once, then
  delete Sonic Adventure 3D in System Settings (Data Management > Nintendo 3DS > Software). Both use the save and
  settings in `sdmc:/3ds/sarecomp/`, so your progress stays. The old rows 3D, Depth, Pop-out and Screen are gone, and
  what you chose there is not used any more, "3D: Off" included: the slider decides. At its top the depth is 1.75
  times that of the old strongest step.

## 3D

The 3D slider turns 3D on and sets its depth. All the way down the picture is flat, and the top screen shows it at
its full 800 pixels across instead of 400, for sharper edges and small text. Above that the picture is in 3D: gentle
just above the bottom, strongest at the top. Lower the slider if the depth is too strong. The game changes between the
two by itself, also while you play. The screen's depth is chosen for each kind of scene. Nothing comes out of the screen.

- **The depth is that of 0.5.1 with its switch "Stronger 3D" on,** 1.4 times as deep as with the switch off. The switch is
  gone. If the depth strains your eyes, lower the slider: a little above its middle the 3D is as deep as it was at the top
  with the switch off.
- At the top of the slider one eye can see a narrow **black strip** at the side of the picture in a few places: on the Egg
  Carrier's deck, in the first scene in Station Square and at moments in Red Mountain and Windy Valley. The game draws
  nothing there. Lower the slider and the strip gets narrower.
- **Of the game's menus** only the character select has depth, in the story and in Trial. The title screen and the other
  pages are flat, as are the pause box, the results, GAME OVER and the credits. With the slider up they show 400 pixels
  across.
- With **Supersampling** on (Off by default), the pictures drawn while the slider is up are drawn without it.
- In **Sky Chase** the picture is flat whatever the slider says: in 3D the aiming markers stood in front of their
  targets.
- A New 2DS XL has no 3D and should show 800 pixels; the project has not tried one.
- `stereo=0` in `config.txt` keeps 3D off whatever the slider says.

In five heavy stages on a New 3DS XL, without Supersampling, the game ran on average about 5% slower with the slider at
the top than with it all the way down (about 9% in Final Egg 2), and the 800 pixels cost on average about 1% against 400.
That was measured with the gentler 3D of before. The game itself has become faster since, so the share of 3D is probably
a little larger now. In the fight with Chaos 4, one of the slow places, one fight as Sonic averaged 29.5 fps with the
slider down and 28.1 in 3D (0.5.1, the gentler 3D), and one as Tails 29.5 and 27.0 (0.5.2, with Keep game speed On, as
the game ships). [docs/design/stereo-3d.md](docs/design/stereo-3d.md) says how it works.

## Troubleshooting

| The app shows | Do this |
|---|---|
| `No .gdi found in sdmc:/3ds/sarecomp` | Copy your `.gdi` and its tracks into that folder. The game reads no other form of a disc copy (`.cdi`, `.chd`, `.cue`). |
| `N .gdi files in ...` | Name yours `sa.gdi`, or add `gdi=<file name>` to `sdmc:/3ds/sarecomp/config.txt`. |
| `The copy of your disc on the SD card is not complete` or `The copy of your disc on the SD card seems to be damaged or not complete` | Copying the disc to the card broke off, or a track file is damaged. Copy the `.gdi` and all of its tracks to the SD card again, and take the card out only when the copy is done. If the message stays, look at the files you copy from: they may be cut off or damaged too. Your save is not touched. A modified disc cannot take the first start ([docs/MODS.md](docs/MODS.md)). |
| `The game could not be prepared from this disc` | The disc is not the European release, or a track file is missing: copy the `.gdi` and every track file again. |
| `The game could not be prepared on this console` | The disc's boot files passed their checks, but the image made is not the expected one: another file of your copy is modified or damaged, or the console computed something differently. If your disc is modified, start once with the unmodified disc ([docs/MODS.md](docs/MODS.md)); otherwise copy the tracks again and retry. If it stays, open an issue with `log.txt` ([docs/LOGS.md](docs/LOGS.md)): its `prepare:` lines say where. Meanwhile an image made on a PC (`tools/setup.sh`) copied to `sdmc:/3ds/sarecomp/` works. |
| `Ready. It could not be saved on the SD card` | Usually the card is full or locked. Free some space (16 MB), or every start prepares the game again. |
| `Not enough memory to prepare the game` | Start the app again; if it repeats, report it with the log ([docs/LOGS.md](docs/LOGS.md)). |
| `Boot failed` and `postpal-main-ram.bin is cut short`, `... is not the European release's snapshot` or `this app runs only the European Sonic Adventure` | `postpal-main-ram.bin` is damaged or of another release, or the disc is of another release. Only the European release runs (`disc_check=0` is for a modified European disc, not for another release). Delete `postpal-main-ram.bin`: the next start makes it again from your disc. |
| `could not open disc ...` | A track file is missing or misnamed: the names must match the `.gdi`'s lines. |
| `Not enough memory` ... `Install and launch the CIA` | You started a `.3dsx`. Install the CIA. |
| `This release needs a New 3DS.` | The Old 3DS and the original 2DS are not supported. |
| `The console refused the memory at ...` | Restart the console, then start the game again. If it says so once more, open an issue with the whole message. |
| `Update stopped` | The page says why. If the download stops every time, start the game again, hold SELECT and choose "Update to ...". If that fails too, install the new version by hand: its release page has the file and a QR code for FBI ([Install](#install), step 3). |
| `3D is switched off` | The last 3D picture was never finished, so 3D is off; the rest of the game is as before. The page says when 3D is tried again. Please open an issue ([docs/LOGS.md](docs/LOGS.md)). To let this version try again at once, delete `sdmc:/3ds/sarecomp/3d_check.txt`. |
| `SAVE ERR` on the bottom screen | Your last save could not be written: the SD card is full or failing. The game tries again by itself for a few seconds. The save before it is kept. |
| `NO SAVE` on the bottom screen | Your progress is not being saved: the tries after `SAVE ERR` are used up (your next save starts new ones), you chose to play without saving, or something else changed the save file while you played. Free some space on the SD card and start the game again. |
| `Audio: off (no DSP firmware?)`, no sound | `sdmc:/3ds/dspfirm.cdc` is missing: run DSP1 ([Install](#install), step 2). |

For anything else, turn the log on and look at [docs/LOGS.md](docs/LOGS.md).

## Controls

- Circle Pad: analog stick. D-Pad, L and R (triggers), START as on the Dreamcast.
- A and B jump, X and Y do the action (spin dash and so on). In the game's menus A is OK and B is back.
- Hold START and SELECT for two seconds to quit.
- Hold SELECT, or press ZL and ZR together, to open the Menu:
  - Warp: as any of the six characters, to the stages and bosses of that character's story (not to Chaos 6 as Big, nor
    to the fights between two characters) and to the adventure fields, on a temporary save that leaves yours untouched.
    If that story has not begun on your save, the first warp as Tails or Amy to Station Square, or as Knuckles or Big to
    the Mystic Ruins, plays its start first (half a minute to three minutes) and ends in Station Square, whichever area
    you chose: area 5 as Tails, 1 as Amy, 4 as Knuckles or Big.
  - Settings: picture, HUD and bottom screen, sound, buttons, game options and the log.
- Skipping with START (a story movie also with A). After a warp every movie and almost every cutscene can be skipped.
  On your own save only the story movies (all but one, on the Egg Carrier; checked on the PC, not yet seen on a console)
  and at most the first scene of Sonic's, Tails', Knuckles', Amy's and Big's story, when your saved story state matches
  a save it was checked on. That is confirmed on a real save for Sonic's and Tails' first scene; the other three were
  checked only on a test save (a fresh card), so they may not skip on yours. The game copies your save file to
  `vmu_a1_before_skip.bin` before the first skip of a session (if the copy fails, nothing is skipped). Any other scene
  plays; START there shows a note on the bottom screen.

Every setting and `config.txt` key is in [docs/CONFIG.md](docs/CONFIG.md).

## The Menu and its settings

Hold SELECT for half a second, or press ZL and ZR together, to open the Menu. Up and Down pick a row, A or Left and
Right change it, B goes back.

**Warp.** Pick a character and a place, then "Warp now". The first warp of a session asks once: after "Yes, warp" you
play on a temporary save, and your own save file is not written again until you start the game anew. While a warp is
on its way the bottom screen says so.

**Settings** has five groups. A value you change shows in gold until you leave Settings; one that applies at the next
start says so and stays gold until then.

| Group | What you can set |
|---|---|
| Picture | The picture's shape, supersampling (sharper, slower; Off by default), smooth text, and how sharp distant textures are |
| HUD and bottom screen | Where the HUD is drawn, the boss gauge, the bottom screen's pictures and their brightness, the progress bar, place names, the ring counter, the fps counter |
| Sound and buttons | A volume boost; the face buttons' layout |
| Game | Keep game speed (On by default: where the console cannot keep up, single pictures are skipped and the game slows down less or not at all), Tails follows Sonic, Reset rings at bosses (On by default: a boss starts with 0 rings, but not in Trial, nor the three robots Gamma fights inside a stage, nor the fights between two characters; Off: you keep your rings, as in the original game), Video mode (60 or 50 Hz), Check for updates and, at the bottom of the page, Check now (their help says how the last check went) |
| Log | The session log, and a recording for bug reports |

The 3D slider chooses between 800 pixels and 3D, so there is no row for either ([3D](#3d)).

While the game knows of a newer version (from this start's check or from Check now), the Menu's first page also has the
row "Update to X" (the release CIA only): it asks first, then downloads, checks and installs the new version, and closes
the game.

The last row resets every setting but the session log. Your choices are kept in `sdmc:/3ds/sarecomp/settings.txt`.
[docs/CONFIG.md](docs/CONFIG.md) says what each row does and lists the `config.txt` keys.

## Privacy

The game uses the internet only for its own updates: at each start (and when you choose Settings > Game > Check
now) to learn whether a newer version is out and, only when you choose Update now, to download that version.

- **When:** at each start, if the console is online, and each time you choose Check now, it asks GitHub for one small
  file of this project, from raw.githubusercontent.com, or from github.com if raw.githubusercontent.com answers with an
  error (such as "not found"). It asks while the game loads and never waits for the answer. If the console is not online
  within 10 seconds, it does not ask. If the network breaks off before GitHub has answered (the address is not found, no
  connection comes about, the answer stops half way), it asks once more two seconds later, unless the check has already
  taken more than 23 seconds. Both attempts together end after 30 seconds; only a search for the address can take longer.
- **What is sent:** an ordinary web request for that file, with nothing about you, your console, your save or your
  settings. GitHub sees your internet address, and anyone on your network can see that the console connected to
  GitHub.
- **What you see:** if a newer version is out, a page says so before play, once for each version. It lists up to four
  points on what changed, which the project writes into that small file; those that do not fit on the page are left out
  (the points are not yet seen on a console). A row "What's new" there opens a longer list, when the file has one (seen
  in an emulator, not yet on a console). A start that already shows the first-start question or the page "3D is
  switched off" leaves the page for a later one. While the check is On, the Menu keeps a reminder: from this start's
  answer, or for up to 14 days from an earlier one. The start does not wait for the answer: the page comes when the
  answer does, as long as you are not playing yet; a film or a demo is not interrupted. Once you play, a short note
  points to the Menu instead, and the page follows at the next start. If that start gets no answer before the title
  screen, the page has neither the points nor Update now; the Menu has Update now as soon as the answer is there. If the
  check could not run or finish (no wireless connection, no answer, GitHub busy, an answer that could not be read), a
  short note on the bottom screen says why, once, and only after that second attempt where there is one; nothing has to be
  closed and the start is not delayed. A reminder from an earlier start then stays. When you are up to date nothing is
  shown. The help of Settings > Game > Check for updates and of Check now says how the last check went.
- **Update now** (the release CIA, installed as a title): only when you choose it on that page or in the Menu, the
  game downloads the new version's release file from GitHub (github.com, which sends the download on to GitHub's file
  servers, `*.githubusercontent.com`), with the same kind of request and nothing else sent. It keeps the download in
  `sdmc:/3ds/sarecomp/update/` (a stopped download goes on from there next time), installs it only if its size and
  SHA-256 checksum equal those in the project's signed file, through the console's own installer, and then deletes
  it. Your save, settings and logs are not touched. If the download or its check fails, nothing is installed and the
  game you have stays as it is. Do not switch the console off while it installs: what that leaves has not been tried.
  While the installer writes, HOME does nothing and closing the lid does not put the console to sleep. The battery must
  not be low (or the charger must be in) and the SD card needs twice the file's size free, plus 8 MB.
- **What it does not do:** download anything else, or install anything you did not choose.
- **Wireless off:** the game does not connect at all, and the note says "Could not check for updates. No wireless
  connection." On a network without internet the request fails and the note says so.
- **Trust:** the connection is encrypted, but the game does not check GitHub's certificate. Instead the project signs
  the small file that names the newest version, its release file's size and SHA-256 and the points on what changed, and
  the game shows and installs only what a signed file names: a download whose size or SHA-256 differs is deleted. So a
  network that pretends to be GitHub cannot make the game install any file the project did not sign for. It can hide the
  message, make a download fail, or repeat an older answer the project itself signed (a version since replaced or
  withdrawn) to a console that has not yet seen a newer one; if you then choose Update now, that older version is what
  is installed. Like any program that goes online, the game relies on its network libraries (curl and Mbed TLS) having
  no flaw.
- **To turn it off:** Menu > Settings > Game > Check for updates > Off, or `update_check=0` in
  `sdmc:/3ds/sarecomp/config.txt` (you may create the file; a line the Menu saved in `settings.txt` wins over it). It
  applies from the next start; from then on the game never connects (Check now is greyed). The very first start already
  asks GitHub, before you can open the Menu: to prevent that, switch wireless off for it, or write the line first. The
  Menu's reset row turns the check on again, and so can "Sonic Adventure 3D" 0.2.0-3d when it saves its settings (the
  two games share `settings.txt`); `update_check=0` in `config.txt` is kept.

Versions 0.2.0 and 0.2.0-3d have no network code. The hardware test never connects.

The app writes only to its own folder, `sdmc:/3ds/sarecomp/` (the check keeps its last answer there, in `update.txt`,
and Update now its download, in `update/`), and Update now installs the new version over the game through the console's
installer. It keeps no log unless you turn one on. [docs/LOGS.md](docs/LOGS.md) says what a log holds and what never to
attach to an issue.

## How it works

This is not a port of the game's source. The 3DS runs the Dreamcast's own program through an SH-4 interpreter, code
recompiled ahead of time from the disc, and faster replacements for the hottest loops. The game's own sound driver runs
on an emulated sound chip, and its graphics are redrawn with citro3d. [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) has
the details.

## Documents

[docs/BUILDING.md](docs/BUILDING.md) to build it yourself; [CONTRIBUTING.md](CONTRIBUTING.md) to change the code;
everything else is in [docs/](docs/).

## Credits

- [pl_mpeg](https://github.com/phoboslab/pl_mpeg) by Dominic Szablewski (MIT): the movie decoder.
- [bannertool](https://github.com/carstene1ns/3ds-bannertool) by Steveice10 and carstene1ns (MIT): the HOME Menu
  banner's template.
- [devkitPro](https://devkitpro.org): devkitARM and libctru; [citro3d](https://github.com/fincs/citro3d) by fincs;
  [makerom](https://github.com/3DSGuy/Project_CTR) for CIAs.
- For the update check: [curl](https://curl.se), [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) and
  [zlib](https://zlib.net), built for the 3DS by devkitPro, and [Monocypher](https://monocypher.org) by Loup Vaillant
  (its Ed25519 check). Their licences are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- Sonic Adventure Recompiled by [SoNiCFReaK](https://github.com/sonicfreak1337), a PC project whose own page no longer
  opens: the CPU state after the PAL screen, first taken from the RAM snapshot its installer writes, and that snapshot,
  against which the app's own preparation from the disc was checked. No code was copied from it.
- [sonic-adventure](https://github.com/reshaped/sonic-adventure) by reshaped, the game's code rebuilt as source: some
  names of the game's functions in our documents. No code was copied from it.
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
