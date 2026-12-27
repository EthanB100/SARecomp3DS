# source/platform: the two front ends of the core

`3ds/` is the app that runs on the New 3DS (libctru and citro3d); `host/` is the PC test runner (Windows, Win32 threads)
that the gates and the research tools drive. Both compile the same `source/core`.
[docs/ARCHITECTURE.md](../../docs/ARCHITECTURE.md) describes how the pieces fit.

## 3ds/

| Files | What |
|---|---|
| `main.c` | the app: boot, the field loop and frame limiter, input, replays, the two apps (the play app and the hardware test), the hardware test's run selector |
| `pvr_c3d.c`, `pvr_gpu.v.pica`, `pvr_gpu_rgb.v.pica`, `c3d_flush.h` | the renderer: captured PowerVR2 frames drawn with citro3d on the top screen; the texture cache |
| `render_job.c`, `c3d_job_part.h` | the render job's worker on core 2 and the marker of the renderer's job part |
| `bottom_c3d.c/h`, `ui.v.pica` | the bottom screen: the game's HUD, pictures, progress bar, place names, the fps and text |
| `audio.c`, `audio_ctl.c/h`, `audio_limit.h` | audio output through ndsp: queue depth and playback rate, fades, output gain and limiter |
| `hw.h`, `hwsys.c` | memory layout at boot, `config.txt` (the hardware test: `test_config.txt` when it exists; `settings.txt` over it), the log rules, system information, CPU counters |
| `hwlog.c` | the SD card logger, the crash handler and the hang watchdog |
| `hwprobe.c`, `whereprof.c` | the hardware test's probes (`probe=1`) and the `where:` sampler (both apps; in the play app only while the log is on) |
| `padsample.c`, `padlatch.h` | the buttons: every pad sample since the last field (a sampler thread on core 1) and the latch that holds each press and release for two fields; `padlatch.h` needs no 3DS and is checked by `tests/padlatch_check.c` |
| `vmu_sd.c/h` | the memory card's file on the SD card |
| `fastapp.c/h` | what the fast engine needs from the platform: its engine line, the replay check and the sound clock |
| `playwarp.c/h`, `warpmenu.c/h` | the play app's Menu (Warp on the core's warp machine, the Settings pages) and the first-start question |
| `settings.c/h` | the play app's settings file `settings.txt` (the Menu's Settings); its first half needs no 3DS and is checked by `tests/settings_check.c` |
| `image_limit.ld`, `textorder.ld` | the link's code-region check and the default section order |
| `build_id.h` | written by `build.sh` at every build (the build's id and flags; not in git) |

## host/

| Files | What |
|---|---|
| `main.c`, `host_env.h` | the runner: `sarecomp-host <content_dir> <gdi> [fields] [out.ppm]` and every `SA_*` switch (documented at its `getenv`; the families are in [docs/TESTING.md](../../docs/TESTING.md)) |
| `pvr_soft.c` | the software renderer, writing into VRAM like the hardware |
| `vmu_host.c` | the memory card's file on the PC |
| `warpbot.c`, `warprun.c` | the warp bot (`SA_WARP`) and the warp machine's scripted sessions and replays |
| `scenelog.c` | scene maps (`SA_SCENELOG`) |
| `render_job_host.c`, `rjcheck.c`, `rtsim.c` | the render job, its equality check, and the real-time sound clock simulated on the PC |
| `hud_split.c`, `texstats.c`, `movielog.c` | checks of the HUD split, the texture cache and movie pacing |
| `stepx.c`, `writers.c`, `census.c` | research: the gameplay check's page hashes, the writer census, the census of where the interpreter spends its time |
| `walkcheck.c/h` | the searches in closed form: their counters, the oracle (`SA_WALK_ORACLE`), the forged test (`SA_WALK_FUZZ`, the gate `walk-fuzz`) and the planted faults |
| `paircheck.c/h` | the pass over all pairs of objects as a whole, on forged rows of the running game's objects, native against interpreter (`SA_PAIRS_FORGE`, the gate `pairs-forge`) |
| `dnstats.c/h` | the draw natives' and the list walks' counters per act (`SA_DN_STATS`) |
| `njcheck.c/h` | the draw natives' second pass: its host switch (`SA_NJ_DRAW`) and its self-check against the interpreter (`SA_NJ_CHECK`) |
| `keymix_host.c` | the switch mixer and its extra work on the PC (`SA_KEYMIX`), the check that a switch never changes inside a display list, and the fences round the extra work's buffers |
