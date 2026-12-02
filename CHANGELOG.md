# Changelog

## Unreleased

- One command, `tools/setup.sh`, goes from your disc to the files for the SD card: it checks the programs, the disc
  and the snapshot, makes the generated code and builds the app and its CIA. The build guide is five steps.

## 0.1.0 - 2026-12-02

The first public release. Its release page has a ready-to-install `sarecomp3ds.cia`: playing needs only your disc
and, for now, the RAM snapshot. Building it yourself is for developers and modders.

- Sonic Adventure (PAL v1.003) on the New 3DS, from the boot movies through every story, not yet at full speed.
- The game's own code through an interpreter, code recompiled from your disc and hand-written native blocks; the
  game's own sound driver on an emulated ARM7 and AICA; the graphics redrawn with citro3d.
- The bottom screen: the HUD, boss gauges, race displays, place names, your own picture per level.
- The Menu (hold SELECT, or ZL+ZR): Warp to any stage as any character on a temporary save, and Settings.
- START skips story cutscenes and movies, as in Sonic Adventure DX.
- Options: Keep game speed, Tails follows Sonic, Video mode (60 or 50 Hz).
- No network code; no log unless you turn it on.
- One command, `tools/make_set.sh`, makes the generated code from your disc; the build guide takes you from nothing
  to playing.
- The hardware test, a second app for console benchmarks and replays.
- For contributors: the PC runner, the checks (`tools/gates.sh`, `tests/run.sh`) and the game-data guard.

Known issues are in [README.md](README.md) and [docs/ROADMAP.md](docs/ROADMAP.md).
