# Glossary

| Term | Meaning |
|---|---|
| 1% low | the work fps over the slowest 1% of game frames (pairs of fields) of a category ([PERFORMANCE.md](PERFORMANCE.md)) |
| ADX | CRI's ADPCM audio format (the game's music, voices and movie sound) |
| AICA | the Dreamcast's sound chip (64 channels and an ARM7 CPU); `core/sound/aica.c` |
| ARAM | the AICA's 2 MB sound RAM |
| ARM7 | the AICA's CPU, running the game's sound driver `MASARU.DRV`; `core/sound/arm7.c`, `arm7_static.inc` |
| app, the | the play app, `./build.sh` (HOME Menu name "Sonic Adventure"); [README.md](../README.md), "The apps" |
| Azahar | a 3DS emulator (a Citra fork), the stand-in for the New 3DS in A/B runs; test runs use its 100% CPU clock |
| az-0001 | a recorded play session on Azahar that several design chapters measure with (not published) |
| bench build | the benchmark build, `-DSA_AUTOSTART`: uncapped, START taps, `bench_frames.csv` |
| block | a run of guest code from an entry to an exit; recompiled into a C function |
| bottom-screen fps | the number at the bottom right of the bottom screen: the game's finished pictures per wall second; 30 is full speed in normal play. Not work fps |
| CIA | an installable 3DS title; it gets the 124 MB memory mode and 804 MHz |
| citro3d / PICA200 | the 3DS GPU library / the 3DS GPU |
| code watch | the per-32-byte-line, per-word watch that sees stores into code and invalidates blocks |
| commit limit | the 3DS memory budget: image + heap + linear memory = 126,976 KiB in the 124 MB mode |
| converted cadence | what the 60 fps option makes of the gameplay cadence (2,2): (1,1), a picture every logic step |
| core-1 share | the part of core 1 (the system core: GSP, FS, DSP) the app may use (`APT_SetAppCpuTimeLimit`): 25%, raised to `core1_limit` only while a movie plays |
| direct links | in the fast set, a static exit calls its target v2 block directly instead of going through the front cache; all are off if any target fails the boot check |
| emulated fps | = work fps |
| engine line | `engine: fast <abi> ...` in a fast session's log; the apps replay only recordings of their own engine version |
| exact engine | the timed engine: cycle-exact timing, the reference the PC checks compare with; not a 3DS app of its own |
| F1 / F2 / F2s | the short names the code, `build.sh` and the generators' messages give the fast runtime on the exact set / on the untimed generated set without / with the slice accounting; F2s is the apps' set (`source/recomp_fast`) |
| fast engine | what both 3DS apps run, the app (`./build.sh`) and the hardware test (`./build.sh --hwtest`): exact maths, relaxed timing |
| fast runtime | `core/fast/fast.c`: fields in which emulated time passes only while the CPU waits, interrupts at sync points; off in the exact engine |
| field | one vblank of the emulated Dreamcast (`dc_run_frame`); 59.94 a second in the 60 Hz mode |
| fixed-address tables | the code-watch lines, the front cache and the RAM-test table at `0x0C000000`, `0x0C100000`, `0x0C200000` on the 3DS, so generated code builds their bases with one `mov` |
| fps60 | the 60 fps mode of the exact engine, PC checks only (host `SA_FPS60`, the gates `g5600-fps60` and `fps60-replay`); the 3DS apps refuse the config key `fps60` |
| front cache | the 32K-entry direct-mapped cache in front of the block table |
| full% | the share of game frames at full speed (59.9 work fps or more) |
| function tier | hot regions of v2 blocks compiled as one C function each (`recomp_fblocks_*.c`) |
| GDI | the Dreamcast disc image format (a descriptor and track files) |
| HLE | high-level emulation: BIOS calls and devices serviced natively |
| hardware test, the | the second 3DS app, `./build.sh --hwtest` (`-DSA_HWTEST`; HOME Menu name "SA 3DS hardware test"): replays a recording as fast as the console can and writes a run folder ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)) |
| hwtest | = the hardware test |
| idle skip | ending a slice at a wait loop (idle-loop detection) / skipping proven movie-server passes (the idle-pass skip) |
| interp profile | a PC profile of interpreted PCs (`-DSA_INTERP_PROFILE`, `SA_IPROF_DIR`) |
| Kamui / Ninja | SEGA's low-level graphics library / the 3D model library the game uses |
| manifest | `build/trace/manifest.csv`: which traces enter the generated set, their groups and priorities |
| Maple | the Dreamcast's controller bus (pads, VMU) |
| Menu | the play app's menu (hold SELECT, or ZL+ZR): Warp and Settings ([CONFIG.md](CONFIG.md), "The Menu's Settings") |
| MILESRACE | `MILESRACE.PRS`, the textures of Tails' race display, reused as the progress bar |
| native block | hand-written exact C for a guest function or loop |
| nolink list | `build/nolink_fast.txt`: the PCs no direct link may target; game-derived, never committed |
| overlay | code loaded at run time at a fixed slot (stages, events, MOVIE.BIN); blocks are hash-checked per variant |
| N1a, N18 | labels of two design items that the code still carries: N1a in the step hash's region notes (`stephash.c`: regions shown to be game state), N18 in `sh4_ops.h` (the ARM rule for `ftrc`'s conversion) |
| picture | one finished image of the game; 30 a second is full speed in the 60 Hz mode (25 in 50 Hz) |
| piece | a short variant (at most 8 instructions) of a hot block, so slice ends stay translated |
| play3b | a recorded play session the gates replay (boot to Emerald Coast; not published) |
| poke | a logged RAM write of the warp machine (`poke:` line), applied verbatim by replays |
| post-PAL snapshot | `postpal-main-ram.bin`, main RAM right after the 50/60 Hz screen |
| present (`flip` / `now`) | config `present`: show a render when the game flips the display to it (default) / at the end of its own field |
| PRS / PVM / PVR | SEGA's LZ77 compression / texture archive / texture formats |
| PvrFrame | the core's platform-neutral captured frame handed to the renderers |
| real-time sound clock | config `audio_clock=real` (the app's default): the sound worker runs the AICA and ARM7 by wall time, so sound keeps tempo when the game is slow; the emulated clock (`audio_clock=emulated`) is used by the exact engine, the hardware test and every replay |
| recording | a session log that replays exactly: RTC start, inputs per field, checkpoints, the starting card (`record=1` with the log on; in the app also `audio_clock=emulated`: the Menu's Bug-report recording sets `record` and `audio_clock`, and needs the Session log on) |
| render job | the render build (draw order, batches, HUD) run on a worker on core 2, one frame behind (`render_job=1`, the apps) |
| replay | re-running a recording's inputs (and pokes) with its checkpoints checked |
| Run A / B / C / D | the hardware test's runs, chosen at start with A / B / X / Y: `runA.txt` ... `runD.txt` over `test_config.txt` (else `config.txt`) |
| run selector | the hardware test's start screen that picks Run A, B, C or D |
| satb | the block-trace file format (`'SATB'`) |
| scene map | `start end category name` lines classifying fields (movie, cutscene, gameplay, menu/loading, saving) |
| session log | the play app's `log.txt` (in `sdmc:/3ds/sarecomp/`, as every file of the apps): off by default (the first-start question, the Menu's Settings or `log=1` turn it on; `log=1` in `config.txt` only while `settings.txt` has no `log=` line); the hardware test always logs, into its run folders ([CONFIG.md](CONFIG.md) `log`) |
| SET file | a level's object layout (`SETxxyyC.BIN`) |
| settings file | the play app's `settings.txt`, written by the Menu's Settings and the first-start question; it wins over `config.txt` for its keys ([CONFIG.md](CONFIG.md), "The Menu's Settings") |
| SH-4 | the Dreamcast's CPU (200 MHz Hitachi SH7750) |
| slice | the instructions run per scanline (6,355 in the 60 Hz mode); hardware advances between slices |
| Sofdec / MPV | CRI's movie system / its MPEG decoder (the game's `MOVIE.BIN` overlay) |
| SSAA | 2x2 supersampling of the top screen (`ssaa`); off by default in the apps |
| state line | `state N CPU RAM ARAM pc PC ta TA ex EX`, the per-field hash line of `SA_STATELOG` |
| static record | a count-0 trace record from static discovery |
| sync point | a guest wait listed in `source/core/fast/fast_sync.def` where the fast runtime lets time pass and takes interrupts |
| TA | the PowerVR2's Tile Accelerator, which takes display lists |
| ta_defer | config `ta_defer=1` (the default): the emulation thread only copies and walks the display list's DMA; the render job decodes the vertices |
| TCW / TSP / ISP / PCW | PowerVR2 texture, shading, depth and polygon control words |
| temporary save | the copy of the save in memory after the first warp of a session; the save file is not written again until the app restarts |
| test_config.txt | the hardware test's config file, read instead of `config.txt` when it exists, so a test's runs do not depend on the player's config; the play app never reads it ([CONFIG.md](CONFIG.md)) |
| test keys | config keys for unattended test runs, never in `settings.txt`: e.g. `card=0`, `replay_any` (all in [CONFIG.md](CONFIG.md), "Test keys") |
| threaded tier | the compact recompiler tier: one library call per instruction |
| tsort | config `tsort` (0-3, default 2): how translucent triangles are put in drawing order |
| untimed | the fast runtime's model: emulated time stands still while guest code runs and passes only at waits |
| v2 | the faster recompiler tier: registers in C locals, inline templates (the name has nothing to do with the fast engine) |
| VMU | the Dreamcast memory card (Visual Memory Unit); `vmu_a1.bin` |
| warp bot / warp machine | the PC runner's automatic player for coverage (`SA_WARP`) / the shared core that makes warps and logs them (`core/game/warp.c`) |
| work fps | emulated fields per second of work time (wall time minus excluded log time): the `perf:` / `end:` / benchreport number, 59.94 = full speed. Not the bottom-screen fps |
| yardstick | a recording of the six slowest acts made by the warp bot (`tools/yardstick.sh`), replayed on the console |
| yield | the fast runtime parking the CPU for one field of time after two fields of instructions without a wait (a long load) |
| YUV converter | the PowerVR2 unit that turns movie macroblocks into a texture |
