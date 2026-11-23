# Design documents

How each part of Sonic Adventure 3DS works, why it was built that way, and what was measured when it was built.
Chapters describe the code as it is; a measurement says where and on what it was taken. The overview of the code is in the folder READMEs
(`source/core/README.md` and the READMEs of its subfolders, `source/platform/`, `tools/README.md`).

Comparisons in the chapters name "the base": the code before the change being described.

## Chapters

| Area | Document |
|---|---|
| Boot and the BIOS | [boot-and-hle.md](boot-and-hle.md) |
| Video timing, the 60 fps mode (PC checks only) | [video-timing.md](video-timing.md), [fps60.md](fps60.md) |
| Rendering, sound, saves | [rendering.md](rendering.md), [sound.md](sound.md), [saves-vmu.md](saves-vmu.md), [sh4-fpu.md](sh4-fpu.md) |
| Skipping idle time | [idle-skip.md](idle-skip.md) |
| The recompiler and its tiers | [recompiler-blocks.md](recompiler-blocks.md) (block recompiler, v2), [threaded-tier.md](threaded-tier.md), [function-tier.md](function-tier.md), [address-groups.md](address-groups.md), [register-saves.md](register-saves.md), [fixed-tables.md](fixed-tables.md) |
| Native blocks | [natives.md](natives.md) (the hand-written sets in detail), [native-sets.md](native-sets.md) (the list) |
| Code layout and speed on the console | [hot-cold-split.md](hot-cold-split.md), [link-order.md](link-order.md), [hand-written-layout.md](hand-written-layout.md), [3ds-performance.md](3ds-performance.md), [real-hardware.md](real-hardware.md) |
| The fast engine and the 3DS apps | [fast-apps.md](fast-apps.md), [fast-runtime.md](fast-runtime.md), [fast-generated-set.md](fast-generated-set.md), [step-hash.md](step-hash.md), [gpu-ab.md](gpu-ab.md), [lag-step.md](lag-step.md) (the option Keep game speed) |
| Warping around the game | [warp-machine.md](warp-machine.md), [scene-skip.md](scene-skip.md) (skipping cutscenes and movies) |

## Why this is not a direct port of the PC project

The work started from the PC project Sonic Adventure Recompiled by SoNiCFReaK (credited in the README). No code was
copied from it; the project takes only *facts about the game* from it:

| Input | Source | Used for |
| --- | --- | --- |
| `postpal-main-ram.bin` (16 MB) | the PC project's installer output | RAM image right after the PAL 50/60 Hz screen |
| Post-PAL CPU registers | the PC project's source | the SH-4 register values after the PAL screen (facts about the running game, first read from the PC project's source; credited in the README) |
| GDI + tracks | your disc | all disc reads at run time |

Everything else is new code in `source/`. No tool or source file of this repository reads anything else of the PC
project: the recompiler works from block traces and static discovery
([recompiler-blocks.md](recompiler-blocks.md), [threaded-tier.md](threaded-tier.md)), the renderer captures the TA
stream instead of replacing Ninja/Kamui ([rendering.md](rendering.md)), and the native blocks were chosen from profiles.

## The 3DS apps and the engines

All builds go through `./build.sh -j2`; CIAs through `tools/packaging/build_cia.sh`, never compressed. Both apps run the
fast engine.

| app | build | files | title ID | `SA_FLAVOUR` in logs |
|---|---|---|---|---|
| the app (HOME Menu name "Sonic Adventure") | `./build.sh -j2` | `sarecomp3ds.3dsx`, `dist/sarecomp3ds.cia` | 000400000FF35E00 | `play-fast` |
| the hardware test (HOME Menu name "SA 3DS hardware test") | `./build.sh --hwtest -j2` | `sarecomp3ds-hwtest.3dsx`, `dist/sarecomp3ds-hwtest.cia` | 000400000FF35F00 | `hwtest-fast` |
| a benchmark build of the app | `EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh -j2` | `sarecomp3ds.3dsx`; a CIA only with `--test-build` | the app's | `play-fast-bench` |

The *exact* engine emulates every SH-4 cycle: the gates in [TESTING.md](../TESTING.md) hold for it, and its recordings
replay bit for bit. It runs in the PC test runner and is the reference. The *fast* engine runs the fast runtime
([fast-runtime.md](fast-runtime.md); time passes only while the guest waits) on its own generated set
`source/recomp_fast` ([fast-generated-set.md](fast-generated-set.md)), with the apps' defaults; its gates are
`g5600-fast`, `fast-replay`, `fast-probe` and the yardstick ([TESTING.md](../TESTING.md)).

The game's movie and audio decoders run as generated code (on the exact engine the movies run at 13-14% of full speed
on Azahar); the apps decode movies with pl_mpeg.

## The fps numbers

Work fps and the bottom-screen fps are defined in [../PERFORMANCE.md](../PERFORMANCE.md), "The fps numbers" (59.94 work
fps and 30 pictures a second are full speed). Measurements in these documents are work fps unless they say otherwise.
The older Azahar figures come from uncapped bench builds at Azahar's 300% CPU clock, which ran about 3.0 times as fast
as the console in gameplay (calibrated on a console run of the exact engine's hardware test), so they go well above
60; test and measurement runs use a console-like 100% clock (`$AzTestClock`, `tools/azahar/azcommon.ps1`).
