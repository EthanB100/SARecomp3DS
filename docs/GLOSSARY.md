# Glossary

| Term | Meaning |
|---|---|
| 1% low | the work fps over the slowest 1% of game frames in a category ([PERFORMANCE.md](PERFORMANCE.md)) |
| AICA, ARAM | the Dreamcast's sound chip, with 64 channels and an ARM7 CPU; its 2 MB sound RAM |
| ARM7 | the AICA's CPU, which runs the game's sound driver |
| Azahar | a 3DS emulator, used for A/B speed runs at its 100% CPU clock |
| benchmark build | the app built with `-DSA_AUTOSTART`: always logs, replays `replay.txt` uncapped, writes `bench_frames.csv` |
| block | a run of guest code from an entry to an exit; the recompiler turns each into a C function |
| bottom-screen fps | finished frames per second on the bottom screen, what the player sees; 30 is full speed in play |
| CIA | an installable 3DS title; it gets the New 3DS's 124 MB memory mode |
| direct links | in the fast set, a block calls its successor directly instead of through the front cache; all switch off if any target fails the boot check |
| E point | the end of a logic step, where the step hash and the gameplay check compare state |
| exact engine | cycle-exact emulation, the reference the PC checks compare with |
| fast engine | what both 3DS apps run: exact maths, relaxed timing |
| field | one vblank of the emulated Dreamcast, one `dc_run_frame` call; 59.94 a second at 60 Hz. A game frame is two fields |
| front cache | the direct-mapped cache in front of the block table |
| full% | the share of game frames at full speed |
| function tier | hot loops of small blocks compiled as one C function each |
| GDI | a Dreamcast disc image: a descriptor and track files |
| hardware test | the second 3DS app, `./build.sh --hwtest`: replays a recording and writes a run folder ([CONSOLE_TESTING.md](CONSOLE_TESTING.md)) |
| HLE | high-level emulation: BIOS calls and devices serviced natively |
| idle skip | ending a slice early at a proven wait loop |
| Kamui, Ninja | SEGA's low-level graphics library; its 3D model library |
| manifest | `build/trace/manifest.csv`: which traces go into a generated set, with groups and priorities ([COVERAGE.md](COVERAGE.md)) |
| Maple | the Dreamcast's controller bus |
| Menu | the app's menu (hold SELECT, or ZL+ZR): Warp and Settings ([CONFIG.md](CONFIG.md)) |
| native block | hand-written exact C for a hot guest function or loop |
| overlay | code loaded at run time at a fixed address: stages, events, the movie player |
| poke | a logged RAM write of the warp machine, applied and checked by replays |
| PvrFrame | the core's captured frame, handed to a renderer |
| real-time sound clock | `audio_clock=real`, the app's default: the sound runs by wall time and keeps tempo when the game is slow. Replays use the emulated clock |
| recording | a session log that replays exactly: start time, inputs per field, checkpoints, the starting card |
| render job | the render build run on core 2, one frame behind |
| run selector | the hardware test's start screen: Run A to D, each with its run file |
| SATB | the block-trace file format |
| scene map | `start end category name` lines that split a run into movie, cutscene, gameplay, menu/loading and saving |
| SH-4 | the Dreamcast's CPU |
| slice | the instructions run per scanline; hardware advances between slices |
| snapshot | `postpal-main-ram.bin`, the game's main RAM on its 50/60 Hz screen |
| state line | `state N CPU RAM ARAM pc PC ta TA ex EX`, the per-field hash line ([TESTING.md](TESTING.md)) |
| static record | a count-0 trace record from static discovery |
| step hash | a hash of the game's state at every E point, for comparing engines ([FASTCHECK.md](FASTCHECK.md)) |
| sync point | a guest wait where the fast engine lets time pass and takes interrupts (`source/core/fast/fast_sync.def`) |
| TA | the PowerVR2's Tile Accelerator, which receives display lists |
| test keys | config keys for unattended runs, never in `settings.txt` ([CONFIG.md](CONFIG.md)) |
| threaded tier | the compact recompiler tier: one library call per instruction |
| v2 | the fast recompiler tier: registers in C locals, inline code |
| VMU | the Dreamcast memory card; `vmu_a1.bin` |
| warp bot, warp machine | the PC runner's automatic player; the shared code that makes and logs warps |
| whole function | a routine of the game translated as one C function, with its loops and calls |
| work fps | emulated fields per second of work time; 59.94 is full speed. Not the bottom-screen fps |
| yardstick | a recording of six of the slowest acts made by the warp bot (`tools/yardstick.sh`) |
