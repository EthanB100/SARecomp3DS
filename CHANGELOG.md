# Changelog

Each release lists what changed for players (the game on the console, new `config.txt` keys, fixes) and for
contributors (checks, tools). Versions follow [semantic versioning](https://semver.org); before 1.0 nothing is promised
between versions.

## 0.1.0 - unreleased

The first public release: source code and documents. There are no builds to download, and there will not be: a
build contains code generated from the game, so you make it from your own disc and keep it to yourself.

What it does:

- **Sonic Adventure on the New 3DS**, from the boot movies through the menus into every story, the action stages,
  bosses, adventure fields, sub-games and Chao gardens, not yet at full speed (about 22 pictures a second in
  gameplay, 30 is full speed; [docs/PERFORMANCE.md](docs/PERFORMANCE.md)). It needs the European disc, PAL v1.003, and
  a RAM snapshot (README, What you need). The Old 3DS is not supported.
- **How:** the game's own SH-4 program runs on an interpreter, code recompiled to C ahead of time from your disc, and
  hand-written native blocks for its hottest loops, exact and guarded by hashes; the game's own sound driver runs on an
  emulated ARM7 and AICA; the PowerVR2 display
  lists are redrawn with citro3d ([docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)).
- **The bottom screen** holds the game's HUD, boss gauges, race displays and the place name; the game's own menu
  picture in its menus; your own picture per level (`tools/packaging/mkbottom.py`), and on Sand Hill the game's own
  Froggy, turning in the middle of the screen.
- **Saves** on the SD card (`vmu_a1.bin`), loaded and saved in place.
- **The Menu** (hold SELECT, or ZL+ZR), which opens again where you left it: **Warp** to any stage, boss, field or
  sub-game as any of the six characters, on a temporary save with the character's upgrades (your save file is not
  written until the app restarts); **Settings** for the picture, the HUD and bottom screen, sound and buttons, the game
  and the log, kept in `settings.txt`.
- **START skips** story cutscenes and movies, as in Sonic Adventure DX: on a temporary save almost all of them, on your
  own save the cutscenes proven so far (Sonic's first two, Amy's first two) (`skip_cutscenes`, `skip_movies`).
- **Options** in Settings, Game: Keep game speed (Off by default; the game slows down less when the console cannot
  keep up), Tails follows Sonic (Off by default: no Tails behind Sonic in most stages, which makes busy stages faster;
  On is the original game), Video mode (60 Hz by default; 50 Hz is the game's European mode, up to 25 pictures a
  second).
- **Privacy:** no network code; no log unless you turn it on (the first start asks); a log never holds your name,
  friend code, serial number or Wi-Fi settings (README, What the builds write to your SD card).
- **The hardware test**, a second app that replays a recording as fast as the console can and writes a run folder
  ([docs/CONSOLE_TESTING.md](docs/CONSOLE_TESTING.md)).

For contributors:

- The PC test runner with the exact engine, the reference every change is checked against; `tools/gates.sh` (the
  checks that replay a recording, among them `sound-driver`, which every change to the sound side runs),
  `tests/run.sh` (the checks that need no game data), and [docs/TESTING.md](docs/TESTING.md) with every expected line.
- `tools/check_public.py`, the guard that keeps game data out of the repository, on every push and pull request.
- The path from a disc to the generated code is manual and takes hours ([docs/BUILDING.md](docs/BUILDING.md)).

Known limits:

- Not yet at full speed; missing or approximate: shadows (modifier volumes), vertex fog, render to texture, the sound
  chip's DSP effects, LFO and filter ([docs/ROADMAP.md](docs/ROADMAP.md)).
- Not yet confirmed on a console: the 50 Hz mode, Keep game speed, and the other items in
  [docs/ROADMAP.md](docs/ROADMAP.md).
- Building needs a Windows PC; the RAM snapshot comes from another project's installer; there is no one-command build
  of the generated code yet.
- Only the European PAL v1.003 disc runs; other regions' releases are different programs.
