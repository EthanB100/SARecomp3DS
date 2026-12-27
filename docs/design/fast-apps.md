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
| 0 | the emulation thread, the watchdog, libctru's GSP thread |
| 1 | disc read-ahead, `where:` sampler, pad sampler, bottom-picture loader, log writer, movie worker |
| 2 | the render job, libctru's ndsp thread |
| 3 | the sound worker (else 2, else 1) |

One purpose per core: sharing one tripled the main thread's waits for sound. `sys: thread cores` says where each ran.
The ndsp thread answers the DSP about 200 times a second, 35 us each time. libctru would make it on the game's core;
`ndsp_core=auto`, the default, places it on core 2 of a New 3DS, above the render job (`audio.c` wraps `threadCreate` at
link time).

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
7. The TA's vertex array, written on core 0, is always flushed through the GSP, and so is what the graphics chip reads of
   an arena (`stripidx`). A job that cannot build drops its frame.
8. Verify mode (`-DPVR_RJ_VERIFY`) builds every frame twice and compares; `-DPVR_RJ_SLOW_MS` and `-DPVR_RJ_FAIL_EVERY`
   test lateness and failure. The second completion writes the job's vertices again, after a larger HUD on the top
   screen (`hud_top_scale` over 100) was scaled in place, so run a verify build with the HUD on the bottom screen.

`SA_RJ_CHECK=1|2` on the host builds every render both ways and compares, the job at once (1) or only when the next
render comes (2: the line `rjcheck: late:` counts the jobs that waited for it, and it must be all of them); cache
coherence only a console can test (the `rjob:` line).

What the job leaves on its core is in the log's `rjob: frame` line, once a second: the longest job, and `rest_min_ms`,
the least time from a job's end to the moment E came for its result (0 when E had to wait; `rest_under3` and `waited`
count such jobs).

### ta_defer: the display-list DMA parse in the job

Config `ta_defer` (default 1, needs the render job; host `SA_TA_DEFER`). The game sends most of a frame's display list
in one DMA, and parsing it inside that store cost milliseconds. Now E keeps everything observable at the DMA (list-end
interrupts in order, parser state, polygon records, statistics, the TA hash) and copies the data; J decodes the
vertices before ordering. `ta_walk.h` is the parse's control logic compiled twice (`TA_WALK_DECODE`), so the halves
cannot disagree. Chunks with an open strip, sprites or no room take the old parse. `SA_TA_DEFER=2` runs both and
compares; `tests/ta_strips_check.c` checks random streams.

E looks at a frame's vertices in one place before J has made them: the part of a movie picture to decode
(`pvr_yuv_need.h`). It asks `ta_tri_waits` first, and a triangle that still waits gets the whole picture. Any other look
of E at the post must ask the same.

### stripjob: the model draw's strips in the job

Config `stripjob` (default 0; it needs the render job; host `SA_STRIPJOB`). It is off because on a console it gained
nothing ([PERFORMANCE.md](../PERFORMANCE.md), "What didn't work"); off, no arena is held, and a run of strips costs one
test in the native and one in `ta_strips`, whose path without it is a function of its own.

The natives send a model's strips to the TA with `ta_strips`, which writes three whole vertices for every triangle on
core 0. With `stripjob`, E does at once only what the game, the TA or the STARTRENDER can see: the frame's byte count,
the TA hash, the strip ring, the triangle count and every triangle's polygon. The strips' 32-byte vertex parameters and
their lengths stay in the capture context's arena, and a record says which triangle slots they fill. Whoever completes
the frame (J, together with `ta_defer`'s chunks) makes the triangles and the z range with the same code, `strips_make`.
Slots keep the order of arrival, so the draw order, the second eye, the cut at the screen plane, the HUD and a paused
picture see the same capture as before.

The fused strip natives build their vertices in the arena itself (`ta_strips_room`); strips from anywhere else are
copied into it. A native reads the last two vertices back from there for the store queue halves and the registers the
game can read.

Strips go the old way, inline, when the context was drawn already, the polygon shows a movie picture (E looks at those
vertices when it posts), the arena is full, or there is no memory for one; the log counts each reason. Single vertices,
open strips, sprites and the full-bright view never go through `ta_strips`. The arena is one block of linear memory per
context, taken when the context first needs it and kept, with room for 32,768 vertices; the largest picture met so far
has 28,542.

| Field | Written by | When |
|---|---|---|
| the arena, `sv svt slt swl`, the records `sr rn rend`, `snomem` | E | until the capture's first STARTRENDER; from then on read-only until no frame holds the context and the graphics chip has drawn it (`stripidx`) |
| `rdone`, `PvrFrame.dfr_first dfr_count`, the triangles of the records | the thread that completes the frame (J, or E where it needs the frame early) | while the frame holds the context; `rdone` with a release |
| `TaSlot.zpend` | E at the STARTRENDER, cleared by the completing thread | |
| `TaJobStats.strip_*`, `RenderJobSpan` | E | at the STARTRENDER, at the join |
| a job's run time and its end | J | before `pending` becomes 0 |

Both cores may write one cache line where a record's slots meet slots made inline, as with `ta_defer`'s chunks: E's
words come before the post, J's after it, and the cores' data caches are coherent. J cleans the range it wrote itself,
then the whole array goes through the GSP (rule 7). With `stripjob` the graphics chip never reads the arena.

`SA_STRIPJOB=2` makes every triangle both ways and compares. `tests/run.sh ta_stripjob` plays random streams, with a
render in the middle of a capture, a full arena and failing allocations, on one thread and with the job on a second one,
beside the next capture and held in the middle of its work; it finds fourteen planted faults. The gate `stripjob` compares
whole pictures, made at the STARTRENDER and late by the job alone (`SA_RJ_ALONE`), there also with every speed switch
mixed, and checks that the job made nothing outside the range J cleans.

### stripidx: drawn from where the strips were written

Config `stripidx` (default 0: it saves time, but takes up to 3.3 MB more memory and has had one short run on a console;
it needs the render job; host `SA_STRIPIDX`). `stripjob` gave the copying to another core and gained nothing, because
both cores share one memory. Here nobody copies. A strip's vertex parameter is one control word and then the 28 bytes of
a `PvrVert`, and the arena is memory that the graphics chip can read. So J writes only the index numbers of the vertices
in the arena, three for a triangle as ever (`ta_strip_idx.h`), and the chip fetches them there.

- **What goes into the arena:** every triangle of the opaque list, whole strips, strips that come a vertex at a time and
  single triangles. The other lists stay as they are, so a picture changes its source about once, where the opaque list
  ends. A polygon that shows a movie picture stays out, as with `stripjob`, and so does what an arena has no room for.
- **Which pictures:** one rule for a whole capture, settled at its TA_LIST_INIT by the renderer's answer at the last post
  (`g_ta_index_ok`): pictures without 3D outside the game's menus. The menus' mesh, 3D's classes and cut and the test key
  `gpu_ab` look at single triangles. The made levels need to know which polygons are flat; `ta_idx_flat` finds that out in
  the arena ([rendering.md](rendering.md), "Made levels"). If the answer is no at the STARTRENDER after all, J makes the
  triangles as with `stripjob`; `ta_frame_by_index` is the question, `ta_frame_order` and `ta_frame_strips` act on it.
- **E's part** is that of `stripjob` and the z range, because nobody looks at these vertices again: five instructions a
  vertex.
- **The chip's part:** a batch reads the vertex array, 28 bytes a vertex, or the arena, 32 bytes with a fifth component
  that skips the control word of the next vertex. The components must add up to the step. If they do not the chip can
  freeze, and no emulator shows that; a compile-time check holds the sizes, and the log is on the card before the run's
  first picture by index. With `stripidx=2` the control word is skipped first, not last: what the chip reads of a vertex
  is then one aligned block of 32 bytes, not parts of two. Whether that is faster only a console can say. A corner that
  two triangles share is worked out once only while the chip still keeps it: register `0x22D` says how many it keeps,
  and nobody here writes it (the hardware test's log has it, `@4018B4`).
- **An arena's life:** the chip reads it until the picture after it is on the screen, so `busy()` knows its address as it
  knows a vertex array's. A TA_LIST_INIT that finds the context's arena busy takes another one. About three are in use,
  1.1 MB each. Without a free one that capture goes the old way.
- **Cleaning:** E wrote the arena, so its used part goes through the GSP, and of the vertex array only what E made there
  itself, as a rule nothing. What J made it cleans on its own core.

`stripidx` goes before `stripjob`: with both on, `stripjob` acts in the pictures that are not drawn by index.

For a picture of the five slowest acts (their mean, counted on the PC) E writes 268 KB instead of 456 and runs about
211,000 ARM instructions less, 243 KB are cleaned for E's core instead of 542, and the chip reads 332 KB instead of 555.
In the one replay that a New 3DS XL has drawn with it (2026-12-24), E needed about 0.5 ms a picture less and the chip
about 0.9 ms.

`SA_STRIPIDX=2` makes every triangle both ways and compares. `tests/run.sh ta_stripidx` puts the frames of `ta_stripjob`'s
streams together from the index numbers and the arena, as the chip does; it finds seven planted faults. The gate `stripidx`
compares pictures as the chip draws them, and checks that all it reads was cleaned and that nothing is written over until
two renders later. None of this sees a wrong step or component: after a change to them the hardware test has to draw on
a console before an app with that change goes out.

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
