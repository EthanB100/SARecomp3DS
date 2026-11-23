# Architecture

How Sonic Adventure 3DS runs Sonic Adventure on a New 3DS, from the snapshot and the disc to a picture and sound, one emulated
field at a time. Each section is a summary; the detail, with the measurements behind each choice, is in
[design/](design/README.md). The build, test and speed manuals are [BUILDING.md](BUILDING.md), [TESTING.md](TESTING.md)
and [PERFORMANCE.md](PERFORMANCE.md); terms are in [GLOSSARY.md](GLOSSARY.md).

## The idea

There is no source code of the game to port. The 3DS runs the Dreamcast's own program, the SH-4 code of Sonic Adventure
PAL v1.003, and makes it fast enough in four ways, none of which changes what the game computes:

- an **SH-4 interpreter** that is the reference for everything, with high-level emulation of the BIOS and the hardware;
- a **static recompiler** that turns the game's code into C ahead of time, in three tiers;
- hand-written **native blocks** for the hottest loops, exact to the bit and guarded by hashes of the code they replace;
- an exact **idle skip** for the game's wait loops.

Around them: the game's own ARM7 sound driver on an emulated AICA, a renderer that captures the PowerVR2 display lists
and redraws them with citro3d, the game's HUD moved to the bottom screen, a memory card in a file, logs and replays.

Every engine leaves exactly the same state as the interpreter, field for field, and the gates check it
([TESTING.md](TESTING.md)). Two engines use these pieces:

- the **exact engine** emulates every cycle of every field; its recordings replay bit for bit and it is the reference.
  It runs in the PC test runner, where the gates compare the other engines with it;
- the **fast engine** keeps the game's maths exact and relaxes only time: emulated time passes only while the game waits
  ("The fast engine" below). Both 3DS apps run it: the app ("Sonic Adventure") and the hardware test.

```
                         +------------------------------ one emulated field (dc_run_frame) -----------------+
 postpal-main-ram.bin -> | SH-4: per scanline slice  ->  lookup  -> native block | v2 block | threaded block  |
 (16 MiB snapshot)       |                             (front cache)  | function tier | idle skip | interpreter |
 GDI tracks (disc)  ---> | HLE: BIOS calls, GD-ROM (read-ahead worker), Maple (pad, VMU), Holly, TMU, DMA    |
                         | TA capture -> PvrFrame at STARTRENDER -> platform renderer (citro3d / PC software) |
                         | AICA + ARM7 (the game's driver) -> sound worker thread -> audio_ctl -> ndsp         |
                         +-----------------------------------------------------------------------------------+
     3DS: main.c loop, frame limiter, logs (hwlog.c), bottom screen; the play app adds the Menu (Warp, Settings)
     fast engine: untimed fields (fast.c), render job on core 2, sound worker on core 3 with a real-time clock
```

## Where the code is

| Folder | What |
|---|---|
| `source/core/` | portable C11, shared by the 3DS app and the PC test runner: the CPU and the recompiled-code runtime at the top, then `hw/`, `sound/`, `video/`, `natives/`, `fast/`, `game/` ([source/core/README.md](../source/core/README.md) and the subfolders' READMEs) |
| `source/platform/3ds/` | the libctru/citro3d app: main loop, renderer, bottom screen, audio output, logs, config, the Menu (Warp and Settings) ([source/platform/README.md](../source/platform/README.md)) |
| `source/platform/host/` | the PC test runner (Windows): every `SA_*` switch, a software renderer, the warp bot, research hooks |
| `source/recomp/`, `source/recomp_fast/` | the generated code, made on your machine from the game; never in git ([BUILDING.md](BUILDING.md)) |
| `tools/` | generators, gates, packaging, reports, research ([tools/README.md](../tools/README.md)) |
| `tests/` | the checks that need no game data (`tests/run.sh`) |
| `cia/` | the CIA's RSF and icons |
| `third_party/` | pl_mpeg ([THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)) |

## Boot and the BIOS

([design/boot-and-hle.md](design/boot-and-hle.md).) The core loads the 16 MiB RAM snapshot taken on the game's 50/60 Hz
selection screen, applies the CPU state of that moment (PC `0x8C053CA2`) and services the BIOS calls the snapshot routes
to stubs at `0x8C001100 + 0x20*n` natively; GD-ROM commands read the GDI's tracks. Registers that were not in the
snapshot are restored from what the game itself had programmed: the interrupt masks (without them the game spins at
`0x8C051794` waiting for vblank) and the video registers from Kamui's copy at `0x8C8A2F6C`.

- **Lost with the snapshot:** VRAM (textures uploaded before it stay black until reloaded), the Holly registers
  (`GLOB_TILE_CLIP` gets a 640x480 default) and the sound RAM. The boot therefore loads the sound driver
  `/SONICAD/MASARU.DRV` from the disc and starts it, as the game did. Sound-effect banks loaded before the snapshot stay
  missing until a stage loads its own.
- **Identity checks** (`core/hw/gameid.c`, [MODS.md](MODS.md)): the snapshot's program and the disc's IP.BIN must be
  PAL v1.003 (`disc_check`). One `game:` line sums it up in every log; replays compare it.
- **The game's file table:** the game never reads the disc directory again, so the boot rewrites its frozen `/SONICAD`
  table where a modded disc moved or resized files.
- **Clock:** the boot writes the video mode (below) and the RTC base (`SA_RTC_BASE` on the PC; the console's clock on
  the 3DS, logged as `rtc:` so that a replay starts from the same time).

## Video timing: the field

([design/video-timing.md](design/video-timing.md).) One `dc_run_frame` is one **field** (one vblank). Its length in SH-4
cycles comes from the SPG registers as on hardware: PAL 576i 4,000,000 cycles (50.000 fields a second), NTSC 480i
3,336,375 cycles (59.945). The timers, the AICA (44,100 samples per 200 M cycles) and the RTC follow the same cycles, so
everything happens per emulated second.

- The game paces itself per vblank (its frame wait at `0x8C051790`); a game frame is two fields.
  `SetFrameRate(vsyncs, steps)` (`0x8C051760`) sets the cadence: events and cutscenes (2,1), one logic step per game
  frame; gameplay, adventure fields included, (2,2), two logic steps per game frame, drawn only on the first; title and
  menus (1,1). In its 50 Hz mode the game adds make-up steps.
- The game's 50/60 choice is a u32 at `0x8C754B44` (0 = 60 Hz); the snapshot holds 1. `video=60` (the default) writes 0
  at boot and the game programs NTSC itself at field 206; `video=50` keeps PAL (25 pictures a second): the PC runner's
  `SA_VIDEO=50`, and the apps' Settings row "Video mode" (off by default;
  [design/video-timing.md](design/video-timing.md)).
- A replay runs in the mode of its log's `video: mode` line.

**The 60 fps mode** (`fps60`, off by default; PC checks only; [design/fps60.md](design/fps60.md)). Mode 1 draws every
logic step in gameplay (cadence (1,1): the same 60 steps a second, each drawn); mode 2 switches between 30 and 60 by a
policy that predicts whether the console keeps up. The change is made in guest RAM at exact sync points, so the
interpreter and the recompiled code stay identical; effects that would run twice as fast are fixed by hash-checked code
patches. Game logic differs between 30 and 60 pictures (the game's draw gate is step-gated), so a session replays only
in its own mode, and every switch is logged. The mode is kept with its gates on the PC but not developed further: the
console does not reach a steady 30 yet. The 3DS apps refuse it (the fast engine has no 60 fps mode).

## The SH-4 interpreter and the FPU

`core/sh4.c` executes the full integer and FPU instruction set through a 64K handler table. The handlers live in
`sh4_ops.h` (`static inline`, shared by the interpreter and the generated code), their opcode patterns in
`sh4_optable.h` (also read by the generators and `tools/recomp/sh4static.py`).

- **Slices.** Work is done per scanline slice (6,355 instructions in the 60 Hz mode). Hardware advances only at slice
  boundaries, and a delayed branch never splits from its slot. Every engine follows these rules.
- **Idle loops.** A taken backward branch that comes back to the same target with identical integer registers and no
  guest store in between ends the slice early. Nothing the game can observe changes; most vblank and render-done waits
  end this way.
- **Interrupts.** `irq_dirty` is set only by what can make an interrupt pending or unmask one; every stop goes through
  `sh4_stop`. The engine's hot fields (`irq_dirty`, the store counter, `code_gen`, the idle detector) live in the `Sh4`
  structure, so code that holds the CPU pointer `c` must use `c->`, never `g_cpu.`.
- **FPU** ([design/sh4-fpu.md](design/sh4-fpu.md)). The game runs FPSCR `0x00040001`: round toward zero, denormals
  flushed. The host FPU rounds as FPSCR.RM says while guest code runs (MXCSR on x86, VFP RMode on the 3DS); the 3DS VFP
  always flushes denormals, the PC sets FTZ and DAZ. **No fused multiply-add anywhere:** every host build passes
  `-ffp-contract=off` and a boot self-test checks it; the ARM11's `vmla` is chained, not fused. Compile-time constant
  folding rounds to nearest, so constant FPU operations get barriers. `fsca` reads a 16,385-entry sine table built
  with integer maths at boot.

## The static recompiler

([design/recompiler-blocks.md](design/recompiler-blocks.md), [threaded-tier.md](design/threaded-tier.md),
[function-tier.md](design/function-tier.md).) The recompiler turns **block traces** into C ahead of time. Code without a
translation still runs, in the interpreter (5-10 times slower on the 3DS), so coverage is a speed question, never a
correctness one.

- **Traces.** `SA_TRACE_BLOCKS=x.satb` on the PC runner records every distinct block the interpreter entered: its PC, a
  hash of its first 64 code bytes, its run count and 256 code bytes. Static records (count 0) come from
  `tools/recomp/sh4static.py`, which finds the code of every program file on the disc ([COVERAGE.md](COVERAGE.md)).
- **v2 tier** (`tools/recomp/sh4gen_v2.py`) for hot blocks: guest registers in C locals, about 70 instruction kinds as
  inline templates and the rest through the handlers, FPU-mode copies, short **pieces** of hot blocks so that slice ends
  rarely fall back to the interpreter, chaining by tail calls, and a memory fast path (one table test per base register
  per block, "address groups"). About 77-152 bytes of ARM code per guest instruction.
- **Threaded tier** (`tools/recomp/sh4gen_thr.py`) for everything else, cold traced blocks and every static record: one
  call per instruction into a shared library routine, about 12 bytes per instruction, exact by construction.
- **Function tier** (`tools/recomp/sh4gen_func.py`): hot regions (loops of small v2 blocks joined by static branches)
  become one C function each, with registers in locals across the region and internal branches as gotos, taken only
  where the dispatcher would run the same block next. The list of regions comes from block profiles
  (`build/trace/funcs.txt`, game-derived). Config `functier=0` turns it off.

**Run time** (`core/recomp.c`). A direct-mapped **front cache** (2^15 entries) sits in front of a sorted table and a
directory of every 64 bytes of RAM. Every block carries a hash of its code bytes; the game's overlays reuse addresses,
so the variants of a PC are tried in turn. A **code watch** (32-byte lines, per-word mask) sees any store or DMA into
code: it bumps `code_gen`, empties the front cache and forces a re-hash. A block runs only if it fits the rest of the
slice; `recomp_lookup_fit` finds a shorter piece that does.

**Exactness rules** of the generated code: interrupt checks only after handlers that can set `irq_dirty`; a store that
hit hardware ends the block; backward branches keep the idle check; every file is stamped with its generator's ABI
number, and `sh4_ops.h` refuses a mismatch, so a stale generated file cannot compile quietly.

**On the 3DS only:** the v2 and function-tier files are compiled with `-fcall-used-r4`...`-r10` and `-ffixed-lr`, so
their hot paths have no prologue ([design/register-saves.md](design/register-saves.md)). Normal code may therefore enter
generated code only by a tail call or through `recomp_enter`; a plain C call of a block would return with the caller's
registers destroyed, on the 3DS only. Three tables sit at fixed addresses in the heap area (`0x0C000000` the code-watch
lines, `0x0C100000` the front cache, `0x0C200000` the RAM test), so generated code builds their bases with one `mov`
([design/fixed-tables.md](design/fixed-tables.md)). The generated code is also split into hot and cold parts and linked
in a hot-first order ([design/hot-cold-split.md](design/hot-cold-split.md), [link-order.md](design/link-order.md)).

## Native blocks and the idle skip

([design/natives.md](design/natives.md), [native-sets.md](design/native-sets.md), [idle-skip.md](design/idle-skip.md).)
Hand-written C for the hottest guest code, under the same contract as a generated block: the lookup asks the native
tables first, and a native runs only while the hashes of all its code ranges match (a changed overlay or a mod simply
gets none). Its code is cut at loop heads into segments with fixed instruction counts; a segment runs only if it fits
the slice, else the block leaves at the segment's first PC in the exact SH-4 state. Floats use the handlers' expressions
in the guest's order, and the guest's quirks are kept.

| Set | File | What |
|---|---|---|
| Ninja model module | `ninja_native.c` | textured and environment-mapped strip submit, transform, lighting, near-clip walker, triangle clipper; whole strips go to the TA in one call (28.1% of all instructions over a play replay) |
| Matrix library | `matrix_native.c` | push/pop, load/store, translate, rotate, scale, transforms, normalise, sin/cos, the 4x4 inverse |
| Game loops | `game_native.c` | the render-done wait, the visibility loop, list and subtree searches, motion keys, PRS decompression, fills and copies, the memory-card save wait, the collision world's searches from an index (config `cwindex`), the collision list walks in closed form (config `walkcf`) |
| Second game set | `game_native2.c` | the mesh loop, model entries, the Kamui context, list walks (the proximity walk in closed form, config `walkcf`), and the libm functions atanf, asinf and atan2 |
| SHC division helpers | `shcdiv_native.c` | the compiler runtime's integer division, in closed form |
| Idle-pass skip | `core/idle_skip.c` | proves that a pass of the movie server's polling loop changes nothing, then skips the following passes until an interrupt |
| Draw glue | `core/video/drawglue.c` | the fast engine's apps only (config `drawglue`): the model draw's natives call each other as C functions instead of leaving through the dispatcher, only where the dispatcher would run that native there |

The game's movie and audio decoders (CRI's Sofdec and ADX) run as generated code (on the exact engine the movies run
at 13-14% of full speed on Azahar); the apps decode movies with pl_mpeg ("The fast engine" below).

The natives' `vmul` + `vmla` chains are exact only if `vmla` is not fused under flush-to-zero and default-NaN, which
holds on the ARM11. There is no on-device self-test. The console replays match their state checkpoints with the
natives running, but for one known difference of the host's FPU, not of the natives: the 3DS flushes a tiny negative
float result to +0 where the SH-4 and the PC keep -0, which moves one checkpoint of the yardstick by one bit
([design/sh4-fpu.md](design/sh4-fpu.md), "The sign of a flushed zero").

## Memory on the 3DS

([design/real-hardware.md](design/real-hardware.md).)

- **The code region.** The 3DS maps text, rodata, data and bss from `0x00100000` into a region that ends at
  `0x04000000`. Azahar does not enforce this; a real 3DS does. The emulated 16 MiB RAM is therefore not in the image:
  `hwsys.c` maps it at `0x08000000` (the start of the heap area) together with the newlib heap, and RAM accesses compile
  to the same instruction count as before. Every 3DS link checks the limit (`source/platform/3ds/image_limit.ld`);
  `tools/packaging/ciainfo.py` reads the region from the CIA and `ciacheck.py` compares the CIA's code with the ELF.
- **CIAs are never compressed** (`EnableCompress: false`): the compressed code's length field has 24 bits, a compressed
  image past 16 MiB wraps it, and the console runs garbage.
- **The commit limit:** in the 124 MB mode, image + heap (RAM + 22 MiB) + linear memory (textures, vertex arrays) =
  126,976 KiB. The generated code's budget (`--budget-kb`, [BUILDING.md](BUILDING.md)) comes from it.
- `boot.txt` logs `sys: memtype ... image_end`, `sys: heap 08000000 ... ram 16384K guard 4K` and the budget split;
  `mem:` lines track linear and heap memory. A 4 KiB guard gap after the RAM is checked every second.
- **Old 3DS:** not supported. Its 80 MB mode cannot hold the full tables; such a console is told "This release needs a
  New 3DS". A `.3dsx` started from the Homebrew Launcher may not get the 124 MB mode and is told to install the CIA.

## Rendering

([design/rendering.md](design/rendering.md).) The core never rasterises: `core/video/ta.c` parses the Tile Accelerator
stream into a platform-neutral `PvrFrame` and calls the platform's render hook at STARTRENDER.

- **Capture.** `TA_LIST_INIT` opens a capture context keyed by the parameter buffer; every global parameter and vertex
  type is parsed and strips become triangles. STARTRENDER picks the context `PARAM_BASE` names.
- **Draw order:** opaque, punch-through, translucent. The PowerVR2 sorts translucent fragments per pixel; the app
  orders whole triangles (config `tsort`, default 2): a radix sort by a clamped depth key, off-screen triangles culled,
  and a 16-pixel grid that checks the order and repairs it with a topological sort where depths disagree. The PC runner
  has a per-pixel reference (`SA_PVR_PIXSORT=1`). A local-pair pass (`tlocal`, default 2: in story cutscenes) fixes
  layered close-ups such as Sonic's eyes.
- **Textures** (`core/video/pvr_tex.c`): twiddled, scan-order, strided and VQ textures in every format, decoded from
  VRAM; the 3DS caches them (1,024 slots, validity by VRAM page signatures) and decodes the 16-bit formats and movie
  pictures straight into the PICA200's tiled layout. Mip-mapped textures carry their levels of 8x8 and up (config
  `mips`; [design/rendering.md](design/rendering.md) "Mip levels").
- **The PC renderer** (`source/platform/host/pvr_soft.c`): an edge-function rasteriser with the full PVR blend, depth
  and texture model, writing into VRAM like the hardware.
- **The 3DS renderer** (`source/platform/3ds/pvr_c3d.c`): the vertex shader `pvr_gpu.v.pica` reads the TA's vertex
  records in place; depth is the frame's 1/w range, so the PVR's compare modes map one to one; fog is computed exactly
  per vertex from the PVR fog table; the picture fills the 400x240 screen (`aspect`, default `stretch`; `4:3` gives the
  bars back); 2x2 supersampling is config `ssaa` (off by default). GPU buffers flip
  after each present, and a texture the frame in flight may sample is never rewritten in place.
- **When a render is shown** (`present`, default `flip`): as on the Dreamcast, when the game points the display at its
  buffer, one render later than its own end. The HUD goes to the bottom screen in the same present.
- **Text windows** (`text_filter`): the subtitles and hint windows are drawn with bilinear filtering of a recognised
  text quad, so that the letters survive the 400x240 screen ([design/rendering.md](design/rendering.md) "Text windows").
- **Not done:** modifier volumes (shadows), vertex fog and per-vertex offset colour on the 3DS, the user tile clip on
  the 3DS, render to texture, bump maps, mip levels below 8x8.
- **A NaN vertex position hangs a real PICA200 for good.** The shader clamps every position to a finite value, and the
  3DS app watches its GPU waits (a `gpu: wait` line, a dump of the stuck command list for
  `tools/reports/picadump.py`, one recovery attempt).

## Sound

([design/sound.md](design/sound.md).)

- **ARM7** (`core/sound/arm7.c`): an ARMv4 interpreter for the game's own sound driver. It sleeps on a backward branch
  that returns to the same state with no store or AICA read in between, until a FIQ or an SH-4 write wakes it.
  `tools/recomp/arm7gen.py` compiles the driver's executed code into `source/recomp/arm7_static.inc`, validated against
  sound RAM at load.
- **AICA** (`core/sound/aica.c`): 64 channels (PCM16, PCM8, ADPCM, loops, pitch, the release envelope; the attack and
  decay phases shape the output only), the slot monitor, timers and interrupts, a stereo mix with the hardware's dB
  laws and 12 dB of headroom (18 bits, the output its top 16), and linear interpolation. Not done: the DSP effects,
  LFO, filter, and the attack and decay phases in the chip state the game reads
  ([design/sound.md](design/sound.md)).
- **The sound worker.** The AICA and the ARM7 run on a worker thread on another core (core 3, else core 2).
  The SH-4 thread posts each line's cycles; `aica_sync()` waits for the worker before every SH-4
  access to AICA registers or sound RAM and before state hashes, so the SH-4 sees exactly the single-threaded state.
- **Audio output** (`source/platform/3ds/audio.c`, `audio_ctl.c`; output only, no emulated state): a 90 ms target depth
  with a controller that sets the DSP's playback rate (at most 1% slower, `audio_stretch`), soft fades over underruns,
  an output gain (`audio_gain_db`, default 6) with a soft limiter. Sound plays at any speed (`audio_gate=0`).
- **The real-time sound clock** (the play app's default, `audio_clock=real`): the worker runs the AICA and ARM7 by wall
  time, so a slow game keeps its sound at tempo and pitch; stream data the game could not refill in time is muted,
  never replayed. The hardware test, every replay, `audio_clock=emulated` and the PC runner (by default) use the
  emulated clock, which makes less than a second of sound per second while the game runs slow.
- Sound needs `sdmc:/3ds/dspfirm.cdc` (made by running DSP1 once on the console).

## Disc reads

`core/hw/hle.c` reads the GDI's tracks (TOSEC bare names or Redump quoted names; 2352- or 2048-byte sectors) through an
ISO9660 reader. The 3DS opens `gdi=<name>` from `config.txt`, else `sa.gdi`, else the only `.gdi` in
`sdmc:/3ds/sarecomp/`. Reads go in runs of up to 16 sectors into a small cache, and a **read-ahead worker** (core 1)
fetches the game's sequential streams ahead; every command still completes in the same call with the same bytes, so
emulated state and time do not change, only wall time. Loads stay disc-bound.

## Saves

([design/saves-vmu.md](design/saves-vmu.md).) A VMU in controller A's slot 1, a standard raw 128 KB image, answering the
Maple storage, LCD and clock functions. The card file (`core/hw/vmu_store.c`, one set of rules for both platforms) is
`sdmc:/3ds/sarecomp/vmu_a1.bin`, loaded and saved in place. It is written between fields once the game's save has
finished, through a temporary file that is read back before it replaces the card, with `vmu_a1.bak` kept from before a
session's first save. Anything uncertain (an unreadable file, a `.bak` without its card, a file changed by another
program) means no memory card and nothing written for the session, with a message at boot.

The card image is machine state: its hash folds into the RAM hash, logs record the card a session started with, and a
replay uses that card and never writes it. The hardware test started without a replay is normal play on the same card.
The test key `card=0` runs either app without a memory card, as the benchmark build always does (unattended test
runs; [CONFIG.md](CONFIG.md), "Test keys").

## Input

`main.c` `map_buttons`. With `buttons=1` (the default) A and B are the Dreamcast's A button (jump, OK) and X and Y its B
button (the action, such as the spin dash); in the game's menus B is back. `buttons=0` maps by name (the only way to
press the Dreamcast's X and Y). START and the D-pad map one to one, the Circle Pad is the analog stick, L and R the
analog triggers. SELECT, ZL and ZR never reach the game. **START+SELECT** quits (held for two seconds in the play app,
where a SELECT hold opens the Menu); a finger held on the bottom screen for half a second cycles the HUD.
The buttons are not one snapshot per field: `padsample.c` takes every pad sample the system wrote since the last field
(a thread on core 1 keeps a history of them for long fields), and the latch (`padlatch.h`, tested by
`tests/padlatch_check.c`) delivers every press and every release it saw for at least two fields, so one of the game's
polls (it acts on the pad once per picture) always sees it, however slowly the emulation runs. The Circle Pad is read
once per field. A replay gets the logged input untouched, and a recording logs what was delivered.
Replays record the Dreamcast's buttons per field, never per time, so the layout and the speed of a build do not change
how a recording replays.

## The bottom screen

([design/rendering.md](design/rendering.md), "Bottom-screen HUD" and the sections after it.) Everything here only reads
main RAM, VRAM and one disc file: emulated state never changes, so these are display-only changes.

| Piece | Where | Source |
|---|---|---|
| The game's HUD (time, rings, lives, boss gauge) | the corners, at the Dreamcast's pixel size | the game's own polygons, moved by `core/game/pvr_hud.c` |
| Background picture | behind everything | in the game's menus the game's own menu picture, drawn again from the top screen's textures (`PVR_HUD_UNDER`; the title's rippling picture as eight still quads, `PVR_HUD_MESH`, with the game's logo over them); elsewhere your own pictures as `sdmc:/3ds/sarecomp/bottom/*.bg` (`tools/packaging/mkbottom.py`; never commit them), whose `default.bg` also wins in the menus |
| Progress bar | the middle, action stages only | the game's race display (`MILESRACE.PRS`), along a route built from the act's objects |
| Place name | bottom left | the game's subtitle font |
| Field ring counter | top left, in the adventure fields | the game's ring sprite and digits |
| fps | bottom right | the game's finished pictures per second (30 is full speed in normal play), with a save warning (`NO SAVE`, `SAVE ERR`) before it; `bottom_fps=0` hides the count; the 8x8 console font is used only here |

The bottom screen is redrawn only when what it shows changed (`bottom_redraw`). Config keys: `hud`,
`hud_gauge`, `hud_name`, `bottom_bg`, `bottom_dim`, `bottom_progress`, `bottom_names`, `bottom_rings`, `bottom_fps`,
`bottom_redraw` ([CONFIG.md](CONFIG.md)).

## Logs and replays

- **The app** keeps no log by default (`log=0`: nothing at all is written). With the log on (the first-start question,
  the Menu's Settings, or `log=1`; `log=1` in `config.txt` only while `settings.txt` has no `log=` line) it
  writes `sdmc:/3ds/sarecomp/log.txt` (the previous one becomes `log_prev.txt`): the build, the console, the
  settings, the battery once at the start, the speed and the position in the game once a second. With `record=1` the
  log is also a **recording**: the RTC start, every controller change, state checkpoints and the card the session
  started with (`log_vmu.bin`). It replays only if it was made with `audio_clock=emulated` too: a session on the
  real-time sound clock (`sound=real` on its `engine:` line) is refused.
  README.md, "What the builds write to your SD card", lists it all.
- **The hardware test** replays `sdmc:/3ds/sarecomp/replay.txt` uncapped, stops at the last checkpoint with "DONE - safe
  to power off" and writes a numbered run folder `logs/NNNN/` there: `boot.txt`, `log.txt`, `frames.csv` (one row per
  field: time per category, instruction counts, the CPU hash), `shots/`, and after a problem `crash.txt` or `hang.txt`.
  It also writes the `where:` sampler's lines and CPU counters ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)). It always
  logs and records, on the emulated sound clock.
- Logs are buffered in RAM and written by a log writer thread on core 1.
- A recorded `log.txt` replays exactly: copy it as `sdmc:/3ds/sarecomp/replay.txt` (and its `log_vmu.bin` as
  `replay_vmu.bin` next to it) for the hardware test or the benchmark build, or run it on the PC with `SA_REPLAY` in
  fast mode. The play app ignores `replay.txt` (`hw.h` `REPLAY_ON`): in the one folder a tester's recording would
  otherwise take over the player's next start. A replay checks every checkpoint (`replay: OK, N of N checkpoints
  match`); a log without `rtc: base` is refused as "not a recording", and a recording of another engine or engine
  version is refused too (the `engine:` line).

## The warp machine

([design/warp-machine.md](design/warp-machine.md), [COVERAGE.md](COVERAGE.md).) `core/game/warp.c` takes over the game's
own next level change to go to a chosen level and act, between fields; each RAM write is logged as a `poke:` line, so a
replay applies and checks the same writes. It serves the PC runner's warp bot (`SA_WARP`, coverage without playing), its
scripted sessions (`SA_WARP_SCRIPT`, a gate) and the play app's Menu (hold SELECT or press ZL+ZR, then Warp; a page
before the first warp says that from that warp on the save file is not written again this session: the game plays on
with the card in memory, and the character gets its upgrades at every level start; its Settings pages write
`settings.txt`, [CONFIG.md](CONFIG.md); it does not open while a replay runs).

## Mods

([MODS.md](MODS.md).) A mod is a modded GDI of PAL v1.003. Files patched in place, moved or resized files and texture
mods work; changed overlay code runs interpreted (exact, slower) until the tables are made again from the modded disc.
New files, patches of the main program `1ST_READ.BIN` (the program is the snapshot's) and other disc versions do not.
Every hard-coded game address the app reads is in `source/core/game/sa_vars.h`.

## Game addresses

PAL v1.003, main RAM, cached mirror. Most are in `sa_vars.h` and `scene.h`; level numbers follow the SADX numbering
(1 Emerald Coast, 15 Chaos 0, 26 Station Square).

| Address | Type | Meaning |
|---|---|---|
| `0x8C7608B0` | u32 | game mode: 1 SEGA logo, 8 boot movies, 0xA/0xB title and menus, 0x10 story start, 4 action stage or boss, 5 adventure field |
| `0x8C7492F4` | u16 | level state: 0xF running, 0x10 pause, 4 level start, 6 death, 9 exit, 0x12/0x13 GAME OVER, 0x15/0x16 load |
| `0x8C7492FA` / `FC` | u16 | level / act; the previous level at `0x8C7492F6` |
| `0x8C749302` / `04` | u16 | next level / act; `0x8C19DD64` u16 exit request (3 = go) |
| `0x8C749308` | u16 | character (Sonic 0, Tails 2, Knuckles 3, Amy 5, E-102 6, Big 7) |
| `0x8C19C030` | s32 | story event playing (`EVxxxx.PRS` number), -1 none |
| `0x8C752B20` | s8 | lives; `0x8C752B24` s16 rings |
| `0x8C1BFD60` | u32 | an attract-mode demo is playing |
| `0x8C8A1150` | u32 | the VMS library is saving |
| `0x8C8A2EFC` | u32 | Kamui's vsync callback (inside `MOVIE.BIN` at `0x8CEB0000` while a movie plays) |
| `0x8C754B44` | u32 | the game's 50/60 Hz choice (0 = 60 Hz) |
| `0x8C78C5A8` | u32 | player 1's work (0 = no player object yet) |
| `0x8C799860` | u8[512] | story event flags |
| `0x8C036F60`-`0x8C038EFF` | code | the Ninja basic-model draw module |
| `0x8C638E00`-`0x8C63A9FF` | code | the Ninja matrix library |
| `0x8C051794`, `0x8C641F98` | code | the vblank wait, Kamui's render-done wait |
| `0x8C08A202` | code | the HUD routine (time, rings, lives) |

Overlay load slots ([COVERAGE.md](COVERAGE.md) "Static discovery"): `0x8C010000` 1ST_READ, `0x0C900000` stages, bosses,
fields and sub-games, `0x0C920000` ADV0100/0130, `0x0CB00000` TIKAL_PROG, `0x0CB80000` events and the Chao gardens,
`0x8CEB0000` MOVIE.BIN.

## The fast engine

([design/fast-apps.md](design/fast-apps.md), [fast-runtime.md](design/fast-runtime.md),
[fast-generated-set.md](design/fast-generated-set.md).) The exact engine reached about half of full speed in gameplay on
the console, so the 3DS apps drop cycle-exact timing where a player cannot notice it. The rules:

- **the game's maths stays bit-exact:** every instruction runs the same handlers, templates and natives as in the exact
  engine;
- **only time is relaxed:** interrupts are taken at sync points, with no cycle accounting between waits;
- the step hash and `tools/research/fastcheck.py` are the detector: a gameplay difference is explained and judged
  ([FASTCHECK.md](FASTCHECK.md));
- the exact engine stays the reference: the PC runner runs either engine (`SA_FAST`), and the gates compare them.

| | the app ("Sonic Adventure") | the hardware test ("SA 3DS hardware test") |
|---|---|---|
| Build | `./build.sh` | `./build.sh --hwtest` |
| Title ID | `000400000FF35E00` | `000400000FF35F00` |
| Files | `sdmc:/3ds/sarecomp/` (log, card, `settings.txt`); reads `config.txt`; ignores `replay.txt` | the same folder: `logs/NNNN/`; reads `replay.txt`, `test_config.txt` (else `config.txt`), `runA.txt`-`runD.txt`; without a replay it plays on the app's card |
| Sound clock | real time (`audio_clock`; the benchmark build: emulated while replaying) | emulated (repeatable runs) |
| Extras | the Menu (Warp, Settings) | the run selector (Run A-D at start), the GPU A/B knobs, probes |

- **The untimed runtime** (`core/fast/fast.c`). The device clock (video lines and their interrupts, the timers, the
  AICA's posts, the RTC, the render-done countdown, the GD DMA end) stands still while guest code runs and moves to the
  next event when the CPU waits. The waits are the sync points listed in `core/fast/fast_sync.def` (frame, step and
  render waits, the memory-card waits, the movie server, the BIOS stubs), loops the idle detector proves, SLEEP, and
  yields after two fields of instructions without a wait.
- **Movies** are decoded natively by an adapted pl_mpeg (`core/natives/movie_native.c`, `pl_mpeg_sa.h` generated from
  `third_party/pl_mpeg`) whose rounding was matched against the game's pictures; on the console movies run at full speed
  nearly all the time.
- **The untimed generated set** (`source/recomp_fast`): the same traces generated without store exits, with interrupt
  checks only where the code unmasks them and no block inside a sync range; about 30% smaller than the exact set. Its v2
  blocks call each other directly where a static exit's target is a v2 block that no overlay replaces (**direct
  links**), calls through a literal word leave through a private front-cache entry (**call links**), and returns try a
  small cache of return points first (**return links**). At boot every link target is checked; if any resolves to
  another block, all links switch off with one log line (`links: ... direct links are OFF`).
- **The render job** (`render_job`, default 1): the render build (draw order, batches, HUD classification) runs on a
  worker on core 2, one frame behind, from a snapshot taken at STARTRENDER; it reads no guest state. **`ta_defer`**
  (default 1): the emulation thread only copies and walks each display list's DMA, keeping everything the guest can
  observe; the render job decodes the vertices. One parser walk (`core/video/ta_walk.h`) is compiled for both halves.
- **Threads and cores:**

  | Core | Threads |
  |---|---|
  | 0 | the emulation thread, the watchdog, libctru's GSP and DSP threads |
  | 1 | disc read-ahead, the where sampler, the pad sampler, the picture loader, the log writer, the movie worker; under the app's 25% CPU-time share, raised while a movie plays |
  | 2 | the render job |
  | 3 | the sound worker |

- Both apps refuse `fps60` (they take `video=50`, the Settings row "Video mode"), and replay only recordings of their
  own engine version (the `engine:` line after `sys: build`) made on the emulated sound clock.

## Behaviour choices

Where the app could follow the Dreamcast, the DX release or its own taste, these are the choices made. Each is a
config key where a player might want the other one ([CONFIG.md](CONFIG.md)).

| Topic | Choice |
|---|---|
| Rings and music | The Dreamcast's behaviour: rings carry into bosses and fields, and the field music restarts at area doors, because the game's own code does so ([DC_DX_DIFFERENCES.md](DC_DX_DIFFERENCES.md) G1, G2). DX-style behaviour belongs to a possible DC/DX option, each change a logged key so replays stay exact |
| Video mode and frame cap | The game's own 60 Hz mode (`video=60`; its 50 Hz mode is the option `video=50`); the app never runs ahead of real time |
| Picture | Stretched over the whole 400x240 top screen (`aspect=stretch`); SSAA off (`ssaa=0`) |
| HUD | On the bottom screen, at its original places, with the game's own graphics and fonts |
| Buttons | A and B jump, X and Y act (`buttons=1`); B is back in the game's menus |
| Sound | Pitch changes of at most 1% to cover slowdowns (`audio_stretch=1`); sound at any speed (`audio_gate=0`); the real-time sound clock in the play app |
| Draw order | Translucent triangles repaired per 16-pixel grid (`tsort=2`); the local-pair pass in story cutscenes only (`tlocal=2`: always would cost 4.4% of the work time on Azahar) |
| Wall-break sound | The remaining whistle in Windy Valley comes from the ARM7's emulated speed; changing that speed changes the game's state and every recording, so it stays |
| Tails | In the play app Tails does not follow Sonic in most stages (`tails_follows=0`, the Menu's Settings "Tails follows Sonic": Off); `1` is the Dreamcast's behaviour. The hardware test keeps the game's behaviour |
| Skipping scenes | In the play app START skips story cutscenes and movies as in Sonic Adventure DX (`skip_cutscenes=1`, `skip_movies=1`), on your own save only for the scenes proven so far ([design/scene-skip.md](design/scene-skip.md)); `0` gives the Dreamcast's behaviour |
| 60 fps | A mode of the PC checks only; the apps refuse it |
| Old 3DS | Not supported (about 4 fps) |
