# Architecture

There is no source code of Sonic Adventure to port. The 3DS runs the Dreamcast's own program, the SH-4 code of the
European release, and makes it fast enough with:

- an SH-4 interpreter, the reference for everything, with high-level emulation of the BIOS and the hardware;
- a static recompiler that turns the game's code into C ahead of time;
- native blocks, faster replacements for the hottest loops, exact to the bit and guarded by hashes of the code they replace;
- an idle skip for the game's wait loops.

Around them sit the game's own ARM7 sound driver on an emulated AICA, a renderer that captures the PowerVR2 display
lists and redraws them with citro3d, the HUD moved to the bottom screen, a memory card in a file, and logs and replays.

The design notes in `docs/design/` go deeper into each part. Terms are in [GLOSSARY.md](GLOSSARY.md).

```
                         +------------------------------ one emulated field (dc_run_frame) -----------------+
 postpal-main-ram.bin -> | SH-4: per scanline slice  ->  lookup  -> native block | whole function | v2 block  |
 (16 MiB snapshot)       |         (front cache)  | threaded block | function tier | idle skip | interpreter    |
 GDI tracks (disc)  ---> | HLE: BIOS calls, GD-ROM (read-ahead worker), Maple (pad, VMU), Holly, TMU, DMA    |
                         | TA capture -> PvrFrame at STARTRENDER -> platform renderer (citro3d / PC software) |
                         | AICA + ARM7 (the game's driver) -> sound worker thread -> audio_ctl -> ndsp         |
                         +-----------------------------------------------------------------------------------+
     3DS: main.c loop, frame limiter, logs (hwlog.c), bottom screen; the app adds the Menu (Warp, Settings)
     fast engine: untimed fields (fast.c), render job on core 2, sound worker on core 3
```

## Two engines

- The exact engine emulates every cycle of every field. Its recordings replay bit for bit. It runs in the PC test
  runner and is the reference the checks compare against.
- The fast engine runs in both 3DS apps. The game's maths stays bit-exact; only time is relaxed: emulated time moves
  while the game waits, not while it computes. See "The fast engine" below.

## Where the code is

| Folder | What |
|---|---|
| `source/core/` | portable C11 shared by the 3DS app and the PC runner: the CPU and the generated-code runtime, then `hw/`, `sound/`, `video/`, `natives/`, `fast/`, `game/` |
| `source/platform/3ds/` | the 3DS app: main loop, renderer, bottom screen, audio output, logs, config, the Menu |
| `source/platform/host/` | the PC test runner: every `SA_*` switch, a software renderer, the warp bot |
| `source/recomp/`, `source/recomp_fast/` | generated code, made on your machine from your disc; never in git |
| `tools/` | generators, checks, packaging, reports ([tools/README.md](../tools/README.md)) |
| `tests/` | checks that need no game data (`tests/run.sh`) |
| `third_party/` | pl_mpeg ([THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)) |

`source/core/README.md` and `source/platform/README.md` describe the files.

## Boot

The core loads a 16 MiB RAM snapshot taken on the game's 50/60 Hz selection screen and restores the CPU state of that
moment. BIOS calls go to stubs that the core services natively, and GD-ROM commands read the disc image's tracks.
Hardware state that the snapshot lacks is rebuilt from what the game had programmed: the interrupt masks and the video
registers. VRAM and sound RAM are lost with the snapshot, so the boot loads the sound driver from the disc and starts it
as the game did.

When the SD card holds no snapshot (or the PC runner's content folder, with `SA_PREPARE=1`), the start first makes it
from the disc: the game's own start-up code runs on the interpreter up to that screen, and the image is checked against
its expected hash before it is written ([design/boot-and-hle.md](design/boot-and-hle.md)).

The boot checks that the snapshot and the disc are the European release's (`source/core/hw/gameid.c`,
[MODS.md](MODS.md)); every log has a `game:` line that replays compare.

## Video timing: the field

One `dc_run_frame` call is one field, one vblank. Its length in SH-4 cycles comes from the video registers, as on the
hardware: 50 fields a second in PAL, 59.94 in NTSC. Timers, the AICA and the clock all follow the same cycles.

The game paces itself per vblank. In gameplay it runs two logic steps per game frame of two fields and draws only the
first, so 30 fps is full speed. Cutscenes run one step per game frame, menus one step per field.

The game stores its 50/60 choice in RAM. `video=60`, the default, makes it pick 60 Hz; `video=50` keeps its own 50 Hz
mode, 25 fps at full speed, with the game's make-up steps keeping its pace
([design/video-timing.md](design/video-timing.md)). A replay runs in the mode it was recorded in.

The PC runner also has a 60 fps mode that draws every logic step (`SA_FPS60`, [design/fps60.md](design/fps60.md)). The
3DS apps refuse it.

## The SH-4 interpreter

`source/core/sh4.c` runs the full integer and FPU instruction set through a 64K handler table. The handlers are in
`sh4_ops.h`, shared with the generated code; their opcode patterns are in `sh4_optable.h`, also read by the generators.

- Work runs in scanline slices. Hardware advances only at slice boundaries, and a delayed branch never splits from its
  slot. Every engine keeps these rules.
- A backward branch that returns with the same registers and no store in between ends the slice early. Most vblank and
  render waits end this way.
- The game runs the FPU with round toward zero and denormals flushed. The host FPU is set to the same while guest code
  runs. No build may fuse a multiply-add: every build passes `-ffp-contract=off` and a boot self-test checks it
  ([design/sh4-fpu.md](design/sh4-fpu.md)).
- Hot CPU fields live in the `Sh4` structure. Code that holds the CPU pointer `c` must use `c->`, never `g_cpu.`.

## The static recompiler

The recompiler turns block traces into C ahead of time. Code without a translation still runs in the interpreter, five
to ten times slower on the 3DS, so coverage only affects speed.

- Traces: the PC runner records every block the interpreter entered (`SA_TRACE_BLOCKS`), and
  `tools/recomp/sh4static.py` finds the code of every program file on the disc without playing
  ([COVERAGE.md](COVERAGE.md)).
- The v2 tier (`tools/recomp/sh4gen_v2.py`) turns hot blocks into C with guest registers in locals, chained by tail
  calls ([design/recompiler-blocks.md](design/recompiler-blocks.md)).
- The threaded tier (`tools/recomp/sh4gen_thr.py`) turns everything else into one call per instruction: about 12 bytes
  of code per instruction, against 77 to 152 for v2 ([design/threaded-tier.md](design/threaded-tier.md)).
- The function tier (`tools/recomp/sh4gen_func.py`) turns hot loops of small blocks into one C function each
  ([design/function-tier.md](design/function-tier.md)).
- Whole functions (`tools/recomp/sh4gen_whole.py`, the fast engine only) are routines of the game as one C function each,
  loops and calls included ([design/whole-functions.md](design/whole-functions.md)).

At run time (`source/core/recomp.c`) a lookup finds the block for a PC through a front cache. Every block carries a
hash of its code bytes, because the game's overlays reuse addresses. Any store or DMA into code is caught and forces a
re-hash. A block runs only if it fits the rest of the slice. Every generated file is stamped with its generator's ABI
number, and a mismatch fails to compile.

On the 3DS the hot generated code is compiled with extra call-clobbered registers and no prologue
([design/register-saves.md](design/register-saves.md)). Normal C may therefore enter generated code only by a tail call
or through `recomp_enter`.

## Native blocks and the idle skip

Native blocks are C that replaces the hottest guest code, under the same contract as a generated block: the lookup
tries them first, and a native runs only while the hashes of all its code ranges match, so a changed overlay or a mod
simply gets none. Each is cut into segments with fixed instruction counts so it can stop exactly at a slice boundary.
Floats are computed with the same expressions in the guest's order ([design/natives.md](design/natives.md)). Four files
go further, in the fast engine alone: `trifar.c`, `longline.c`, `objfar.c`, `water.c` and `hidden.c` leave out work that
cannot change the game, and do not count its instructions.

| File | What |
|---|---|
| `ninja_native.c` | the model draw: strip submit, transform, lighting, clipping |
| `matrix_native.c`, `matrix_leaf.c` | the matrix library; its short routines in a lean form |
| `trifar.c` | what a moving sphere can hit: the triangles out of its reach are passed over |
| `longline.c` | a very long search along a line: the points that nothing can touch are passed over |
| `objfar.c` | which of a stage's objects come near: those that the players cannot have reached yet are passed over |
| `water.c` | a level's sheet of water keeps its triangles, and the questions about it look only at those that can answer |
| `hidden.c` | the drawing work of a step that is not drawn is left out, by a table made from the disc |
| `game_native.c`, `game_native2.c` | game loops: waits, searches, PRS decompression, collision searches, list walks, a few libm functions |
| `trails.c` | the glowing trails that the game draws as loose polygons; simple models without textures and light |
| `shcdiv_native.c` | the compiler runtime's integer division |
| `source/core/idle_skip.c` | proves a pass of the movie server's polling loop changes nothing and skips repeats until an interrupt ([design/idle-skip.md](design/idle-skip.md)) |

The 3DS flushes a tiny negative float result to +0 where the SH-4 keeps -0. This moves one state checkpoint of the
benchmark replay by one bit and changes nothing in the game.

## Memory on the 3DS

- The 3DS maps the program image into a region that ends at `0x04000000`. A real console enforces this; Azahar does
  not. So the emulated 16 MiB of RAM sits in the heap area, and every 3DS link checks the image against
  `source/platform/3ds/image_limit.ld`.
- Its address there is `0x0C000000`, the Dreamcast's own: an access clears the mirror bits of the game's address and has the
  pointer. Three lookup tables sit at fixed heap addresses so generated code can build their bases with one instruction
  ([design/fixed-tables.md](design/fixed-tables.md)).
- In the New 3DS's 124 MB mode, image, heap and linear memory must fit in 126,976 KiB. The generated code's size budget
  comes from that ([BUILDING.md](BUILDING.md)).
- CIAs are never compressed. The compressed code's length field has 24 bits; an image over 16 MiB wraps it and the
  console runs garbage. `tools/packaging/ciainfo.py` and `ciacheck.py` check every CIA.
- An Old 3DS can't hold the tables and is refused. A `.3dsx` from the Homebrew Launcher may not get the 124 MB mode;
  install the CIA.

## Rendering

The core never rasterises. `source/core/video/ta.c` parses the Tile Accelerator stream into a `PvrFrame` and hands it
to the platform at STARTRENDER ([design/rendering.md](design/rendering.md)).

- The PowerVR2 sorts translucent pixels; the 3DS can't, so the app sorts whole triangles and repairs the order on a
  pixel grid where depths disagree (`tsort`).
- Textures in every Dreamcast format are decoded from VRAM (`pvr_tex.c`) and cached; the 3DS decodes straight into the
  GPU's tiled layout. The game's mip levels are used down to 8x8.
- The 3DS renderer (`source/platform/3ds/pvr_c3d.c`) reads the TA's vertices in place in its shader, maps depth to the
  frame's 1/w range, computes fog per vertex from the PVR's fog table, and stretches the picture over the top screen:
  800 dots across with the 3D slider down, two eyes of 400 with it up ([design/stereo-3d.md](design/stereo-3d.md)).
- A picture is shown when the game points the display at it, as on a Dreamcast.
- A NaN vertex position hangs a real 3DS GPU for good, so the shader clamps every position and the app watches its GPU
  waits.
- Not done: bump maps. Not built, because the game never uses them: modifier volumes (its shadows are ordinary polygons,
  and they are drawn), vertex fog, render to texture.

The PC runner has a software renderer (`source/platform/host/pvr_soft.c`) with the full blend, depth and texture model.

## Sound

- The game's own sound driver runs on an ARMv4 interpreter (`source/core/sound/arm7.c`), with its executed code also
  compiled ahead of time by `tools/recomp/arm7gen.py`.
- The AICA (`aica.c`) has 64 channels, the slot monitor, timers, interrupts and a stereo mix. Not done: the DSP
  effects, LFO and filter ([design/sound.md](design/sound.md)).
- The AICA and ARM7 run on a worker thread on another core. Before every SH-4 access to sound registers or sound RAM
  the CPU waits for the worker, so the game sees exactly the single-threaded state.
- Audio output (`source/platform/3ds/audio.c`, `audio_ctl.c`) keeps about 90 ms queued, may slow playback by up to 1%
  to ride through slow moments, and has a gain with a soft limiter.
- In the app the sound runs by wall time (`audio_clock=real`), so a slow game keeps its music at tempo. The hardware
  test and every replay use the emulated clock, which is repeatable.
- Sound needs `sdmc:/3ds/dspfirm.cdc`, the DSP firmware dumped on your console.

## Disc reads

`source/core/hw/hle.c` reads the disc image's tracks through an ISO9660 reader. A read-ahead worker fetches the game's
sequential streams early; every command still completes in the same call with the same bytes, so only wall time
changes.

## Saves

The memory card is a standard 128 KB VMU image in controller A's first slot, `sdmc:/3ds/sarecomp/vmu_a1.bin`. It's
written once the game's save has finished, through a temporary file that is read back before it replaces the card;
`vmu_a1.bak` keeps the card from before the session's first save. If anything about the file is uncertain, the session
runs without a card and writes nothing ([design/saves-vmu.md](design/saves-vmu.md)).

The card is part of the machine state: logs record the card a session started with, and a replay uses that card and
never writes it.

## Input

With `buttons=1`, the default, A and B are the Dreamcast's A (jump) and X and Y its B (action); in the game's menus B
is back. START and the D-pad map one to one, the Circle Pad is the analog stick, L and R the triggers. SELECT, ZL and
ZR never reach the game. Holding START+SELECT quits, and so does the game's own way to the Dreamcast's menu
(A+B+X+Y+START on the SEGA logo, in the opening movie and on the title screen; `hle_left`, `core/hw/hle.h`); in the
app SELECT or ZL+ZR opens the Menu.

The game reads the pad once per picture, which is two fields in play. So that no press is lost when emulation runs
slowly, `padsample.c` collects every pad sample the system took since the last field, and the latch (`padlatch.h`)
holds every press and release for at least two fields. The controller answers in every field, also while the game uses
the memory card ([design/saves-vmu.md](design/saves-vmu.md), "The controller during a save"). Recordings store the
Dreamcast's buttons per field, so button layout and speed never change how a recording replays.

## The bottom screen

Everything here only reads emulated memory and one disc file, so the game is never affected.

| Piece | Source |
|---|---|
| The HUD (time, rings, lives, boss gauge) | the game's own polygons, moved by `source/core/game/pvr_hud.c` |
| Background | the game's menu picture in its menus; elsewhere your own `.bg` pictures in `sdmc:/3ds/sarecomp/bottom/` |
| Progress bar | the game's race display, along a route built from the act's objects |
| Place name | the game's subtitle font |
| Black with the top screen | in levels and fields all of this screen, the place's name and the fps too, is as dark as the game makes its whole picture, and black until a new place fades in: the game's own fades over its HUD, else black laid by the renderer (`pvr_hud_dark`, `pvr_hud.c`). The new place's name and picture come together |
| Ring counter in the adventure fields | the game's ring sprite and digits |
| fps | the 8x8 console font, the only place it's used |

The keys are under "Bottom screen and HUD" in [CONFIG.md](CONFIG.md).

## Logs and replays

- The app keeps no log unless you turn it on. With the log on it writes `log.txt`; with `record=1` the log is also a
  recording: the start time, every controller change, state checkpoints and the starting card (`log_vmu.bin`).
- The hardware test replays `replay.txt` as fast as it can and writes a numbered run folder `logs/NNNN/`
  ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)).
- A recording replays exactly: give it to the hardware test as `replay.txt` (with its card as `replay_vmu.bin`), or to
  the PC runner with `SA_REPLAY`. A replay checks every checkpoint and refuses a recording of another engine version.
  Only recordings made with `audio_clock=emulated` replay.
- The app ignores `replay.txt`, so a test file left in the folder can't take over a player's start.

## The warp machine

`source/core/game/warp.c` takes over the game's own next level change to go to a chosen level and act. Every RAM write
it makes is logged as a `poke:` line, so a replay applies and checks the same writes. It serves the PC runner's warp
bot ([COVERAGE.md](COVERAGE.md)), its scripted sessions (a gate) and the app's Warp menu. After the first warp of a
session the save file is no longer written, and the character gets its upgrades at every level start.

## Mods

A mod is a modded image of the European disc. Replaced, moved or resized files and texture mods work; changed overlay
code runs in the interpreter until the tables are made again from the modded disc. Patches of the main program and
other versions of the game don't work ([MODS.md](MODS.md)). Every game address the app reads is in
`source/core/game/sa_vars.h`.

## Game addresses

The European release, main RAM, cached mirror. Level numbers follow the SADX numbering (1 Emerald Coast, 15 Chaos 0,
26 Station Square).

| Address | Type | Meaning |
|---|---|---|
| `0x8C7608B0` | u32 | game mode: 1 SEGA logo, 8 boot movies, 0xA/0xB title and menus, 0x10 story start, 4 action stage or boss, 5 adventure field |
| `0x8C7492F4` | u16 | level state: 0xF running, 0x10 pause, 4 level start, 6 death, 9 exit, 0x12/0x13 GAME OVER, 0x15/0x16 load |
| `0x8C7492FA` / `FC` | u16 | level / act; the previous level at `0x8C7492F6` |
| `0x8C749302` / `04` | u16 | next level / act |
| `0x8C749308` | u16 | character (Sonic 0, Tails 2, Knuckles 3, Amy 5, E-102 6, Big 7) |
| `0x8C19C030` | s32 | story event playing (`EVxxxx.PRS` number), -1 none |
| `0x8C752B20` | s8 | lives; `0x8C752B24` s16 rings |
| `0x8C754B44` | u32 | the game's 50/60 Hz choice (0 = 60 Hz) |
| `0x8C78C5A8` | u32 | player 1's work (0 = no player object yet) |
| `0x8C799860` | u8[512] | story event flags |

Overlay load slots: `0x8C010000` 1ST_READ, `0x0C900000` stages, bosses, fields and sub-games, `0x0CB00000`
TIKAL_PROG, `0x0CB80000` events and the Chao gardens, `0x8CEB0000` MOVIE.BIN ([COVERAGE.md](COVERAGE.md)).

## The fast engine

The exact engine reached about half of full speed on a console, so the apps drop cycle-exact timing where a player
can't notice it ([design/fast-runtime.md](design/fast-runtime.md), [design/fast-apps.md](design/fast-apps.md)).

- Every instruction runs the same handlers, templates and natives as in the exact engine.
- The device clock stands still while guest code runs and jumps to the next event when the game waits. The waits are
  listed in `source/core/fast/fast_sync.def`.
- Movies are decoded natively by an adapted pl_mpeg (`source/core/natives/movie_native.c`).
- The fast engine has its own generated set (`source/recomp_fast/`), built without timing exits, with blocks linked
  directly to each other where that is safe ([design/fast-generated-set.md](design/fast-generated-set.md)).
- The render build runs on core 2, one frame behind, from a snapshot taken at STARTRENDER.
- The step hash and `tools/research/fastcheck.py` check that the game plays the same as on the exact engine
  ([FASTCHECK.md](FASTCHECK.md)).

| Core | Threads |
|---|---|
| 0 | emulation, the watchdog, libctru's GSP and DSP threads |
| 1 | disc read-ahead, samplers, the picture loader, the log writer, the movie worker |
| 2 | the render job |
| 3 | the sound worker |

| | The app | The hardware test |
|---|---|---|
| Build | `./build.sh` | `./build.sh --hwtest` |
| Title ID | `000400000FF35E00` | `000400000FF35F00` |
| Reads | `config.txt`, `settings.txt` | `test_config.txt` or `config.txt`, `replay.txt`, `runA.txt` to `runD.txt` |
| Sound clock | real time | emulated |
| Extras | the Menu | the run selector, probes, GPU timing windows |

## Behaviour choices

Where the app could follow the Dreamcast, Sonic Adventure DX or its own taste, these are the defaults. Most are keys in
[CONFIG.md](CONFIG.md). [DC_DX_DIFFERENCES.md](DC_DX_DIFFERENCES.md) lists the other differences.

| Topic | Choice |
|---|---|
| Rings and music | The Dreamcast's: rings carry into bosses and fields, and field music restarts at area doors. With `boss_rings=1` the eleven boss levels start with 0 rings in Adventure |
| Video mode | The game's 60 Hz mode; its 50 Hz mode with `video=50`. Never faster than real time |
| Picture | Stretched over the whole top screen: 800 dots across with the 3D slider down (400 in an emulator), 3D with it up; supersampling off |
| HUD | On the bottom screen, with the game's own graphics |
| Buttons | A and B jump, X and Y act |
| Sound | Pitch may drop by up to 1% to cover slowdowns; sound plays at any speed |
| Tails | Doesn't follow Sonic in most stages (`tails_follows=0`); the hardware test keeps the game's behaviour |
| Skipping scenes | After a warp, START skips almost every cutscene and START or A every movie; on your own save every movie but the Egg Carrier's and at most the first scene of Sonic's, Tails', Knuckles', Amy's and Big's story, when the saved story state matches a proven context ([design/scene-skip.md](design/scene-skip.md)) |
| Windy Valley wall-break | A remaining whistle comes from the ARM7's emulated speed; changing it would change every recording, so it stays |
| Old 3DS | Not supported |
