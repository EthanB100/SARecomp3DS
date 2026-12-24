# Roadmap

What is missing, what is open, and where help is welcome.

## Known issues

- Not full speed everywhere. The game is CPU-bound almost everywhere: before 0.5.0 six of the slowest acts averaged
  about 20 fps in the hardware test on a console (30 is full speed) and were at full speed 12% of the time. What 0.5.0's
  speed work brings there is in [PERFORMANCE.md](PERFORMANCE.md).
- A player of a published version reported that the last fight, Perfect Chaos, now and then stood still for a few
  seconds at a time. In the project's own fights it never did, and what made it stand still for that player is not
  found.
- As Tails in Casinopolis the sound breaks up.
- Speed Highway's turning panels make a loud, harsh sound.
- Coming back from the HOME Menu while music plays, there was a short crack in the sound. This version fades the sound
  there; whether the crack is gone is not yet heard on a console.
- A few stray bright pixels show around leaves (the cut-out drawing, `tcut`).

## Missing or approximate

- Rendering ([design/rendering.md](design/rendering.md)): modifier volumes (shadows), vertex fog, user tile clips,
  render to texture, bump maps, per-vertex offset colour (drawn as brightness only), mip levels below 8x8.
- Sound ([design/sound.md](design/sound.md)): the AICA's DSP effects, LFO and filter. Release tails are short.
  Sound-effect banks the game loaded before the RAM snapshot are missing until a stage loads its own.
- Of the Last Story only Perfect Chaos can be reached by Warp (two cutscenes, 3 minutes 54 seconds at full speed, which
  START skips, then the fight). The versus fights and the fields' time-of-day states cannot.

## Not yet confirmed on a console

- Unusual SD layouts: a `._sa.gdi` file, several `.gdi` files, a `gdi=` naming a missing file; a `config.txt` with a
  BOM or an over-long line; the memory messages; `disc_check=0`.
- The VMU clock, and a long session that never trips the RAM guard.
- Modded discs ([MODS.md](MODS.md)).
- The 50 Hz video mode and its sound.
- Keep game speed's second step and its calmer policy ([design/lag-step.md](design/lag-step.md)).
- START skipping the first scene of Knuckles', Amy's and Big's story on your own save (proven on the PC on a fresh
  card only: whether a played save ever matches is not known), and a story movie there. The first scene of Sonic's
  and of Tails' story is confirmed.
- The lighting clamp (`njdraw` bit 4, built but off).
- The top screen's 800 dots with Supersampling, and what a New 2DS XL shows
  ([design/stereo-3d.md](design/stereo-3d.md)).
- What the [CHANGELOG](../CHANGELOG.md) marks as not yet seen, checked or run on a console.
- `present_early` ([design/rendering.md](design/rendering.md), "A picture drawn before its turn"): the time it takes off
  the way from a button to the picture, and the HOME Menu, the closed lid and the 3D slider while a picture waits.
- The black start without waiting ([design/boot-and-hle.md](design/boot-and-hle.md)): whether the film begins in the same
  field, with its sound.
- The timing of the button sampler's ring.
- Boss names beyond Chaos 0, and the progress bar beyond Sonic's Emerald Coast.
- The render job's verify build (`-DPVR_RJ_VERIFY`), the HOME Menu with a render job in flight, and the cross-core
  cache flush.

## Open technical work

- The sign of a flushed zero ([design/sh4-fpu.md](design/sh4-fpu.md)): the 3DS gives +0 where the SH-4 gives -0. It is
  harmless in play; a repair would set the sign in software after each zero result.
- The natives on the console: a hardware-test mode that checks the native blocks against the interpreter, as
  `-DNATIVE_SELFTEST` does on the PC.
- The fast runtime ([design/fast-runtime.md](design/fast-runtime.md)): menu inputs can reach the game one logic step
  later than in the exact engine; the hang report has no fast-runtime state.
- The 60 fps option ([design/fps60.md](design/fps60.md); the exact engine only): some state still updates twice as
  fast, and the overlays' code is unreviewed.
- Knuckles' attract demo dies five times in Red Mountain, which a recorded demo should not. Not investigated.
- `movie-pace` needs new targets for the pl_mpeg decoder ([TESTING.md](TESTING.md)).
- Generator cleanups that change every generated file and so wait for a regeneration.
- Level names live in three places (`source/core/game/scene.c`, `tools/recomp/interp_report.py`,
  `tools/packaging/mkbottom.py`).

## Speed ideas not yet tried

- The model draw and transform work on a worker core. One piece of it, the strips' triangles, gained nothing there
  ([PERFORMANCE.md](PERFORMANCE.md), "What didn't work"): both cores share one memory.
- Hot textures in VRAM: texture fetch is the console GPU's biggest cost.
- Leaner block boundaries in the generated code, and more of the game's routines as whole functions
  ([design/whole-functions.md](design/whole-functions.md)): only a part of them is translated that way.
- A picture skip that keeps gameplay at full speed when a picture would be late.

## Help wanted

- Console testing on other New 3DS units with the hardware test ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)).
- A Linux or macOS PC runner, and the shell scripts without Git Bash.
- CI that runs `tests/run.sh` and a devkitPro compile of the app.
- Clean-room natives for the game's MPEG and ADX decoders, written from the public format descriptions.

## Deferred on purpose

- Mod support beyond patched files: an SD override folder, `.cue`, CDI and CHD images ([MODS.md](MODS.md)).
- Options for Sonic Adventure DX's behaviour, each a logged setting so replays stay exact.
- The sound CPU's emulated speed: changing it changes the game's state and every recording.
- An Old 3DS build: it would need its own small generated set and would run at about 4 fps.
