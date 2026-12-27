# Design notes

How each part works; the overview is [ARCHITECTURE.md](../ARCHITECTURE.md).

- [boot-and-hle.md](boot-and-hle.md): starting from the RAM snapshot; BIOS calls.
- [video-timing.md](video-timing.md): field length; 60 Hz and 50 Hz.
- [sh4-fpu.md](sh4-fpu.md): rounding, denormals, `fsca`.
- [saves-vmu.md](saves-vmu.md): the memory card and the save file's safety rules.
- [sound.md](sound.md): the AICA, the ARM7 driver, audio output.
- [rendering.md](rendering.md): TA capture, the renderer, the translucent sort, the bottom screen.
- [real-hardware.md](real-hardware.md): memory layout, the CIA, disc reads, the hardware test.
- [recompiler-blocks.md](recompiler-blocks.md): the block model and the v2 generator.
- [threaded-tier.md](threaded-tier.md): compact code for everything cold; the 3DS size limits.
- [function-tier.md](function-tier.md): hot guest functions as single C functions.
- [whole-functions.md](whole-functions.md): routines of the game in one piece, with their loops and calls.
- [address-groups.md](address-groups.md): one RAM test per base value per block.
- [register-saves.md](register-saves.md): generated code without callee-saved registers.
- [fixed-tables.md](fixed-tables.md): tables at fixed addresses; the CPU struct's layout.
- [idle-skip.md](idle-skip.md): skipping idle loops and idle passes.
- [native-sets.md](native-sets.md): the native sets and their switches.
- [natives.md](natives.md): the natives' rules and each set in detail.
- [hot-cold-split.md](hot-cold-split.md): rare paths out of the hot text.
- [code-order.md](code-order.md): the order inside and between the functions, by counts from the game.
- [link-order.md](link-order.md): hot-first order of the generated functions.
- [own-code-layout.md](own-code-layout.md): the flags and the order of the code that is not generated.
- [3ds-performance.md](3ds-performance.md): measuring, scene maps, texture and GPU paths.
- [fast-runtime.md](fast-runtime.md): time that passes only while the guest waits.
- [fast-generated-set.md](fast-generated-set.md): the fast engine's generated set and its links.
- [fast-apps.md](fast-apps.md): the two apps, their threads, the render job, the draw glue.
- [step-hash.md](step-hash.md): the per-step state hash that checks the fast engine.
- [lag-step.md](lag-step.md): "Keep game speed".
- [warp-machine.md](warp-machine.md): warping between levels and characters.
- [scene-skip.md](scene-skip.md): skipping cutscenes and movies with START.
- [fps60.md](fps60.md): the 60 fps option (PC checks only).
- [gpu-ab.md](gpu-ab.md): measuring GPU costs on a console.
- [update-notes.md](update-notes.md): the update notice's "what is new" points.
