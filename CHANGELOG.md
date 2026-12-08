# Changelog

## 0.2.0 - 2026-12-08

Playing now needs only your disc. The release page's `sarecomp3ds.cia` can also be installed by scanning the
README's QR code in FBI.

- The first start prepares the game from your disc, once, and keeps the result on the SD card
  (`postpal-main-ram.bin`). Until now that file came from the installer of another project. The PC runner makes the
  same file (`SA_COLDBOOT`), byte for byte.
- One command, `tools/setup.sh`, goes from your disc to the files for the SD card: it checks the programs and the
  disc, makes the RAM snapshot from the disc when no folder with one is given or found, makes the generated code and
  builds the app and its CIA. The build guide is four steps.
- Froggy, who turns on Sand Hill's bottom screen, now also turns in Big's stages while you play Big, smaller and over
  the level's picture.
- A warp as another character no longer stops at the recap of the story so far, and the recap shown is that
  character's. Once the game has quit for such a warp, a time limit no longer drops it; without a memory card the
  title's load no longer ends in a black screen: the warp then waits at the title for you to choose Adventure and
  that character, or to cancel it in the Menu. Choosing Trial there cancels it, and the last story never counts as
  Sonic's. A warp made while the game is saving no longer drops that save from the SD card.
- On your own save, START now skips the story movies (all but the one on the Egg Carrier) and the story scenes that
  were checked on the PC; such a scene is skipped there only when your save matches the one it was checked with. The
  first skip of a session copies your save file aside (`vmu_a1_before_skip.bin`); if that copy fails, the scene plays
  on. START in a scene that can't be skipped on your own save says so on the bottom screen.
- START pressed in the first moments of a scene is no longer taken at once: the scene is cut as soon as its level
  has finished starting, so the game goes on as it does after watching.
- A death (or a Quit, a restart, any exit of the game's own) in the very moment a warp starts no longer leaves the
  warp stuck "in flight" for over a minute: you lose the life as you would without the warp, and the warp then goes,
  or can be cancelled. A warp the game did not take, or one whose level change the game sent somewhere else, leaves
  nothing behind that could send a later exit of the game's own to the warp's destination.
- While a warp is on its way and the game has drawn nothing for about a second (a load, a save), the bottom screen
  says "Loading..." in the warp's line.
- The second entry into a Chao garden in a session (after a warp as another character, say) should no longer show a
  still picture for about 14 seconds: the game waits there for the memory card, and the app now sees by itself that
  the game only waits and lets the time pass at once. On the PC that wait went from 51 fields of spinning to one, and
  the game did exactly the same as before. The time on a console is not measured yet: about 3 seconds instead of 14
  is a guess. A loop that also reads a device, or that the app has not seen spin once, runs as before. The config
  key `proven_waits=0` turns this off.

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
