# Roadmap

What is missing, what is open, and where help is welcome. Nothing here has a date or an owner; an item names the
document that explains it. Speed numbers are in [PERFORMANCE.md](PERFORMANCE.md).

## Missing or approximate

- **Rendering** ([design/rendering.md](design/rendering.md)): modifier volumes (shadows), vertex fog, per-vertex offset
  colour (drawn as a brightness only), the user tile clip on the 3DS, render to texture, bump maps, mip levels below
  8x8.
- **Sound** ([design/sound.md](design/sound.md)): the AICA's DSP effects, LFO, filter; the attack and decay phases of
  the envelope exist for the listener only (a faded voice stays allocated until the game stops it, and release tails
  are short); sound-effect banks the game loaded before the RAM snapshot
  stay missing until a stage loads its own; after a slow load the restarted area music can be heard up to a second
  late.
- **Speed:** full speed in gameplay (the game is CPU-bound; about 22 pictures a second in play, 14-18 in the slowest
  acts, measured on a New 3DS in November 2026, [PERFORMANCE.md](PERFORMANCE.md)).

## Open technical work

- **Exact middleware decoders:** a clean-room native for the game's MPEG movie decoder and for its ADX audio decoder,
  written from the public format descriptions and checked bit for bit against the game's own output, would give the
  exact engine full movie speed (it runs the middleware as generated code: 13-14% of full speed in the intro on
  Azahar) and save the app a little console time.
- **The natives on the device:** a hardware-test mode that runs the native blocks against the interpreter on the
  console (the PC's `-DNATIVE_SELFTEST` on the 3DS). The console replays match their checkpoints, which checks
  them only indirectly.
- **The sign of a flushed zero** ([design/sh4-fpu.md](design/sh4-fpu.md)): the 3DS gives +0 where the SH-4 and the
  PC give -0 for a tiny negative float result. A repair would set the sign in software after each zero result (in the
  generator's float emitters, the natives and the interpreter); a state hash that sees bit-31 differences in pairs
  would also help (two such differences cancel in today's RAM column).
- **The render job on hardware:** the HOME menu with a render job in flight and the cross-core cache flush are not
  provable on the PC or in Azahar.
- **The fast runtime** ([design/fast-runtime.md](design/fast-runtime.md) "Known behaviour and open items"): menu inputs
  can reach the game one logic step later than in the exact engine; the hang report has no fast-runtime state.
- **Recompiler rejects:** the `perf:` lines' `bad` count rose with the full tables (probably threaded variants'
  verdicts); a negative-lookup cache would answer it.
- **Generator cleanups** (each changes every generated file, so they wait for a regeneration): the threaded tier's
  tagged-pointer fix in the generator, a second hash per block variant, dropping `in_delay_slot`, the generated code's
  compiler warnings.
- **Draw order** (`tsort`): a few heavy frames (Egg Hornet's smoke) still give up at the work budget; the worst-case
  cost was not measured on a console.
- **The 60 fps option** ([design/fps60.md](design/fps60.md); the exact engine only, the app refuses it): 13 gate sites
  still update state twice as fast, about 600 gate sites in the overlays are unreviewed, Amy's effect fixes were never
  seen in a scene.
- **Knuckles' attract demo** dies five times at the same spot in Red Mountain, which a recorded demo should not: an
  emulation difference in shared code, not investigated.
- **`movie-pace`:** its picture targets predate the pl_mpeg decoder, so its FAIL lines are read as a before/after
  comparison against a run of the tree before the change ([TESTING.md](TESTING.md)); it needs new targets.
- **Hand-written code:** `HAND_O2` and `HAND_SPLIT` wait for a console A/B.
- **Not yet confirmed on a console** (this tree as a whole has not run on one; the console runs so far were of
  earlier versions):
  - SD layouts (a `._sa.gdi` file, several `.gdi` files, a `gdi=` naming a missing file), a `config.txt` with a BOM or
    an over-long line, the memory messages, `disc_check=0`, the VMU clock (no recording reads it), a long session never
    tripping the RAM guard;
  - modded discs ([MODS.md](MODS.md));
  - the 50 Hz video mode: no person has played it, and its sound queue is not measured
    ([design/video-timing.md](design/video-timing.md), [TESTING.md](TESTING.md));
  - Keep game speed's step 2 and its calmer policy ([design/lag-step.md](design/lag-step.md));
  - the cut-out leaves' second pass, `tcut=1` (measured on the PC model only; [design/rendering.md](design/rendering.md));
  - the layered HOME Menu banner's depth ([BUILDING.md](BUILDING.md));
  - the lighting clamp (`njdraw` bit 4, built but off; [design/natives.md](design/natives.md));
  - the pad ring's timing ([CONSOLE_TESTING.md](CONSOLE_TESTING.md), "Thread layout and defaults");
  - boss names beyond Chaos 0 and the progress bar beyond Sonic's Emerald Coast
    ([CONSOLE_TESTING.md](CONSOLE_TESTING.md), "Notes");
  - the render job's verify build (`-DPVR_RJ_VERIFY`);
  - the sound driver in Sand Hill after the ARM7's 24-bit address decode (checked on the PC by the `sound-driver`
    gate; [design/sound.md](design/sound.md), "The ARM7's address space");
  - the Menu as it is now (Warp and Settings, reopening where it was left);
  - Froggy on Sand Hill's bottom screen drawn by the 3DS's GPU, and the bottom screen's fit guard for moved HUD
    elements;
  - START skips on your own save ([design/scene-skip.md](design/scene-skip.md), "The player's own save").
- **Level names** are kept in `source/core/game/scene.c`, `tools/recomp/interp_report.py` and
  `tools/packaging/mkbottom.py`: one table would do.

## Speed ideas not yet tried

- The Ninja draw and transform work on a worker core, in exact phases: the whole TA parse through one ordered ring to
  core 2, then the transform and strip submit of eligible models, then the lighting (an estimate: +3.5%, +6% and
  +8% in gameplay after each phase).
- Hot textures in VRAM (texture fetch is the console GPU's biggest cost).
- Leaner block boundaries in the generated code, one shared exit tail, natives for the Kamui header builders (4-5% of
  the Chaos 0 fight).
- A budget-aware picture skip, so that gameplay keeps full speed when a picture would be late; claim mode for static
  scenery; native graphics; adaptive SSAA once the game
  is smooth without it.

## Deferred on purpose

- Mod support, second phase ([MODS.md](MODS.md)): an SD override folder, logged patches, `.cue`/CDI/CHD images, patches
  of the main program.
- A Dreamcast/DX behaviour option ([DC_DX_DIFFERENCES.md](DC_DX_DIFFERENCES.md)): each DX behaviour a logged config key,
  so replays stay exact.
- The ARM7's emulated speed (the Windy Valley wall-break whistle): changing it changes the game's state and every
  recording.
- The Last Story, the versus fights and the fields' time-of-day states are not reachable by the warp machine.
- An Old 3DS app: it would need its own small generated set, and runs at about 4 fps.
- One replay input parser for both platforms; a truly unmapped guard page after the emulated RAM.

## Help wanted

- **Console testing** on other New 3DS units: the hardware test and its run folders
  ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)).
- **A snapshot builder** that makes `postpal-main-ram.bin` and the CPU state from the disc alone, so that no PC install
  is needed.
- **A bootstrap script** from a disc and a snapshot to both generated sets (traces, static discovery, the manifest, the
  generators), with a measured share of the code nobody has played.
- **A Linux or macOS PC runner** (Win32 threads and Windows paths today) and the shell scripts without Git Bash.
- **CI:** `tests/run.sh` with clang on Linux and a devkitPro compile of the app (`./build.sh`) without generated code;
  the workflow runs only the game-data guard today.
- **The CIA's permissions:** a second pass over the system calls (71-81, 85-88) and the dependency list.
- **Small cleanups:** one shared FNV-1a helper (eight copies; it must stay bit-identical, the hashes are in the state
  lines); the generators' "Generated by" line names a tool's old path (changing it changes every generated file);
  the `data_*` functions of `playwarp.c` and `datarun_*` of the host's `warprun.c` want better names (the host's `data:
  session` log line is in recordings: check `warp-script`'s reference before renaming it); a default bottom-screen picture for the title, menus
  and movies.
