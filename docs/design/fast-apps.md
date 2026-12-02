# The fast engine in the 3DS apps

Both apps are built with `-DSA_FAST_BUILD` and run the fast runtime ([fast-runtime.md](fast-runtime.md)) on the fast set
([fast-generated-set.md](fast-generated-set.md)); `hw.h` stops any other build. Config keys are in
[CONFIG.md](../CONFIG.md), console testing in [CONSOLE_TESTING.md](../CONSOLE_TESTING.md).

## The two apps

| | the app | the hardware test |
|---|---|---|
| build | `./build.sh -j2` | `./build.sh --hwtest -j2` (adds `-DSA_HWTEST`) |
| build directory | `build/3ds-fast` | `build/3ds-fast-hwtest` |
| output | `sarecomp3ds.3dsx`, `dist/sarecomp3ds.cia` | `sarecomp3ds-hwtest.3dsx`, `dist/sarecomp3ds-hwtest.cia` |
| title ID | `000400000FF35E00` | `000400000FF35F00` |
| `SA_FLAVOUR` in logs | `play-fast` | `hwtest-fast` |

`build.sh` reads the generated set's stamp and adds its flags; `SA_FAST_TABLES=exact` builds on the exact set,
`SA_NO_LINKS=1` without links. The app ignores `replay.txt` (`REPLAY_ON`), so a tester's recording never takes over.

## The app's Menu

`playwarp.c` runs the warp machine ([warp-machine.md](warp-machine.md)); `warpmenu.c` draws the Menu (Warp, Settings)
with the system font; `settings.c` saves the settings. The Menu never opens during a replay, and a page's keys count only
after it has been on screen with the key released.

If the guest CPU runs off into empty memory, the app stops instead of crawling: a field that meets `CPU_LOST_ILLEGAL`
(256) illegal instructions outside main RAM stops the game and shows `warpmenu_stopped()`. Counting changes no state.

## Threads and cores

| Core | Threads |
|---|---|
| 0 | the emulation thread, the watchdog, libctru's GSP and ndsp threads |
| 1 | disc read-ahead, `where:` sampler, pad sampler, bottom-picture loader, log writer, movie worker |
| 2 | the render job |
| 3 | the sound worker (else 2, else 1) |

One purpose per core: sharing one tripled the main thread's waits for sound. `sys: thread cores` says where each ran.

### Core 1

Core 1 is the system core, and holding a large share of it (`APT_SetAppCpuTimeLimit`) slows the services the
emulation thread waits for. So the share is 25% (`CORE1_BASE_PCT`), raised to `core1_limit` only while a movie plays
(`movie_native_set_busy_hook`).

## Render job

The render build (translucent order, index and batch build, HUD classification, cache flushes) reads nothing the guest
can change once STARTRENDER has taken its snapshot, so it runs on core 2 one frame behind (config `render_job`, default
1). Code: `source/platform/3ds/render_job.c`, `pvr_c3d.c` (`rj_render`, `rj_build`, `rj_apply`, `rj_join`),
`source/core/video/ta.c`, `render_job.h`, `source/core/game/pvr_hud.c`.

At STARTRENDER the emulation thread (E) takes the snapshot, joins the previous job, presents its frame, looks up every
polygon's texture and posts. The job thread (J) orders the frame, classifies the HUD, builds batches and indices,
flushes and releases the frame. Ownership rules (also stated in `ta.h` and the job-part comments):

1. One writer per datum, handed over by an atomic with release/acquire.
2. A frame's capture is read-only from STARTRENDER to its release; a held capture context is never written.
3. The job part reads no guest state: between the `job_part.h` (or `c3d_job_part.h`) includes, RAM, VRAM, register,
   log and E-side renderer names are undeclared, so the compiler refuses them.
4. Textures belong to E; J sees only opaque pointers.
5. The output buffers belong to J between post and join, written through `RjTarget` and reported in `RjResult`. Every
   E-side reader calls `rj_join` first, including the APT hook on suspend.
6. J does not log, call citro3d or write counters another thread reads; it sets its own FPU mode.
7. The TA's vertex array, written on core 0, is always flushed through the GSP. A job that cannot build drops its frame.
8. Verify mode (`-DPVR_RJ_VERIFY`) builds every frame twice and compares; `-DPVR_RJ_SLOW_MS` and `-DPVR_RJ_FAIL_EVERY`
   test lateness and failure.

`SA_RJ_CHECK=1|2` on the host builds every render both ways and compares; cache coherence only a console can test
(the `rjob:` line).

### ta_defer: the display-list DMA parse in the job

Config `ta_defer` (default 1, needs the render job; host `SA_TA_DEFER`). The game sends most of a frame's display list
in one DMA, and parsing it inside that store cost milliseconds. Now E keeps everything observable at the DMA (list-end
interrupts in order, parser state, polygon records, statistics, the TA hash) and copies the data; J decodes the
vertices before ordering. `ta_walk.h` is the parse's control logic compiled twice (`TA_WALK_DECODE`), so the halves
cannot disagree. Chunks with an open strip, sprites or no room take the old parse. `SA_TA_DEFER=2` runs both and
compares; `tests/ta_strips_check.c` checks random streams.

## Draw glue: the fused model draw

Config `drawglue` (default 1; `source/core/video/drawglue.h`). The Ninja model draw is a chain of natives, and every call
between them was an exit to the dispatcher. Now a caller calls the stage's native directly through `dg_run` and
continues when it returns. A stage is called only when the dispatcher would run that same native there now, and the
caller continues only when the stage returned to it with every entry test still true; anything else goes back to the
dispatcher.

A stage never enters generated code (`DG_NO_FALLBACK`): on the 3DS blocks keep no r4-r10
([register-saves.md](register-saves.md)), so a C caller would lose its registers. No host gate can see this class of bug.

## Call links and the AICA DMA

`aica_bulk` (a sound-RAM DMA as one queue operation), `ta_pld` (display-list prefetch) and `calllink`: on, exact.
