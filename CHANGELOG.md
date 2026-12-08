# Changelog

## 3D version, v0.2.0-3d - 2026-12-08

A separate release of 0.2.0 with the top screen in stereoscopic 3D: `sarecomp3ds-3d.cia`, "Sonic Adventure 3D",
installs beside the normal game and shares its save and settings. The 3D slider sets the depth; the Menu has a 3D
group (3D, Depth, Pop-out, Screen); a guard turns 3D off if a 3D picture ever fails to finish. It is the same game as
0.2.0; with 3D on it runs about 5% slower. Built with `./build.sh --3d`; the normal app is built without it.

## 0.2.0 - 2026-12-08

The first public release. Its release page has a ready-to-install `sarecomp3ds.cia`, which FBI can also fetch by
scanning the README's QR code. Playing needs only your disc.

- Sonic Adventure (the European release) on the New 3DS, from the boot movies through every story, not yet at full
  speed.
- The game's own code through an interpreter, code recompiled from your disc and hand-written native blocks; the
  game's own sound driver on an emulated ARM7 and AICA; the graphics redrawn with citro3d.
- The first start prepares the game from your disc, once, and keeps the result on the SD card.
- The bottom screen: the HUD, boss gauges, race displays, place names, your own picture per level; Froggy turns
  there on Sand Hill and in Big's stages.
- The Menu (hold SELECT, or ZL+ZR): Warp to any stage as any character on a temporary save, and Settings. The
  bottom screen says "Loading..." while a warp waits.
- START skips every story movie and almost every cutscene after a warp. On your own save it skips every story movie
  but one (on the Egg Carrier) and, of the cutscenes, at most the first scene of Sonic's, Tails', Knuckles', Amy's
  and Big's story, when your saved story state matches a save it was checked on (confirmed on a real save for
  Sonic's and Tails'); your save file is copied aside before the first skip of a session.
- Options: Keep game speed, Tails follows Sonic, Video mode (60 or 50 Hz).
- A wait in which the game only polls the memory card is passed at once; the config key `proven_waits=0` turns that
  off.
- No network code; no log unless you turn it on.
- One command, `tools/setup.sh`, goes from your disc to the files for the SD card; `tools/make_set.sh` makes the
  generated code.
- The hardware test, a second app for console benchmarks and replays.
- For contributors: the PC runner, the checks (`tools/gates.sh`, `tests/run.sh`) and the game-data guard.

Known issues are in [README.md](README.md) and [docs/ROADMAP.md](docs/ROADMAP.md).
