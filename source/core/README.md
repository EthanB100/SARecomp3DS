# source/core: the emulator core

Platform-independent C, shared by the 3DS app (`source/platform/3ds`) and the PC test runner (`source/platform/host`).
This folder holds how the game's code runs; the rest of the Dreamcast and the game-specific parts are in subfolders.

| Files | What |
|---|---|
| `sh4.c/h`, `sh4_ops.h`, `sh4_optable.h` | the SH-4 interpreter: the instruction handlers (shared with the generated code) and the opcode table |
| `recomp.c/h`, `recomp_thr.c/h`, `recomp_func.h`, `recomp_func_none.c` | the runtime of the recompiled blocks in `source/recomp`: lookup, code verification, the threaded and function tiers |
| `idle_skip.c/h` | the exact skip of the game's idle polling passes |
| `iprof.c/h`, `where.h`, `census.h` | profiling hooks: the interpreted-PC profile, the hardware test's "where" marker, the census of where the interpreter spends its time (host only) |
| `types.h` | the integer types |

| Subfolder | What |
|---|---|
| `hw/` | the memory map and the Dreamcast hardware outside the CPU: Holly, boot ROM services, disc, VMU |
| `sound/` | the AICA sound chip and its ARM7 |
| `video/` | the tile accelerator, the texture decoder, the render job's interface |
| `natives/` | hand-written exact replacements of hot game code, and the native movie decoder |
| `fast/` | the fast engine's untimed runtime |
| `game/` | Sonic Adventure knowledge: game variables, scenes, warps, replays, the HUD split, the 60 fps option |

Files include each other by their path from `source/` (`#include "core/hw/mem.h"`). The generated code includes four
headers of this folder as `../core/...`, which is why the CPU and the recompiled-code runtime stay at this level.
