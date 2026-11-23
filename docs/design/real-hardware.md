# Real hardware: memory, CIA, hardware test build

- **Memory.** With the whole game's tables the program image is about 48
  MiB (44 MB of generated code and tables; it must end below 0x04000000,
  the end of the code region, which every link checks: "Two limits on the
  3DS" under [Threaded tier](threaded-tier.md)). The 16 MB emulated RAM is not in the image:
  `hwsys.c` overrides libctru's `__system_allocateHeaps`, which maps it at
  the fixed address `mem.h` compiles in (0x08000000, the start of the heap
  area) ahead of a fixed newlib heap (`SA_HEAP_MB` 22;
  `SA_HEAP_MB_O3DS` 16 in the Old 3DS modes;
  VRAM 8 MB, sound RAM 2 MB, a 2 MB decode scratch, TA capture, recompiler
  index, stacks) and the linear (GPU) heap gets the rest. TA capture peaked
  at 3.1 MB in a play-session replay with the CPU vertex path (since removed); with the GPU
  vertex path its vertex arrays (about 2.8 MB of that, plus pooled spares
  for busy arrays, `mem: vertlin`) are in linear memory next to the
  textures and only polygons and indices stay in the heap, so the Old 3DS
  heap gives those 3 MB back to the linear heap (not re-measured on an Old
  3DS). The Old 3DS uses the 80 MB mode (96 MB crashed HOME Menu on a real
  console) with tables generated with `--min-count 1000` (about 19 MB of
  code, 98.9% of a replay's instructions translated) and, in the Old 3DS
  modes, a 1 MB command buffer, an RGB565 framebuffer-view texture and (CPU
  path only) 24K-triangle vertex buffers (replay peak 15,540; the GPU path's
  index buffers are 2 x 0.4 MB at 48K triangles): about 15 MiB of linear
  memory was left for textures with the CPU path. The New 3DS (124 MB, the
  whole game's tables) has about 38 MiB of linear memory (45 MiB with the
  attract tables, 56 MiB before them; computed, see "Two limits on the
  3DS"). If the heap does not fit at all (a .3dsx under
  the Homebrew Launcher on an Old 3DS runs in 64 MB mode) main() says that
  the CIA is needed, instead of crashing before main; the RAM is then not
  mapped (main() stops before anything touches it). `boot.txt` has a
  `sys: budget` line with the whole split (its `heap` is the whole heap
  allocation, the RAM included).
  `config.txt` `linear_cap_mb` caps the usable linear heap (one ballast
  block) for like-for-like comparisons between models. Boot logs every
  region size and `mem:` lines per stage; allocation failures are logged
  with their size (mem.c, recomp.c, ta.c, hle.c, pvr_c3d.c, audio.c).
  (The image and linear-memory figures in this bullet are those of the
  threaded tier's merge. The apps' images are about 36 MiB, see the note at the end of "Two limits on
  the 3DS"; three fixed tables at 0x0C000000-0x0C200FFF take 1 MiB + 4 KiB out of the linear heap,
  "Fixed tables and the CPU struct".)
- **CIA.** `cia/sarecomp3ds.rsf` (makerom v0.19.0, verified): Old 3DS
  SystemMode 80MB (the console restarts into it at launch; HOME Menu cannot
  run there, so the app blocks HOME; `tools/packaging/build_cia.sh --o3ds-mode
  96` builds the 96 MB variant), New 3DS 124MB + 804 MHz + L2, CanAccessCore2,
  MaxCpu 0xD9 (so `APT_SetAppCpuTimeLimit(80)` is allowed under Luma), kernel
  2.44, title ID 000400000FF35E00 (the app; process name SA3DS, product code
  CTR-H-SA3DS). Its access lists name only what the app
  opens: 11 services (the RSF lists them with their users: no network, camera,
  microphone, friends or StreetPass) and the SVCs up to 88 (none of the
  debugger, other-process or Backdoor calls of the homebrew template).
  `tools/packaging/build_cia.sh` packages the ELF with the existing SMDH icon
  and a banner from `tools/packaging/mkbanner.py` (a port of bannertool's
  makebanner, MIT; the app's shows a private `assets/banner.png` when there
  is one, `docs/BUILDING.md`); check the result with
  `tools/packaging/ciainfo.py` (it also prints whether an Old 3DS would refuse
  the image: the 80 MB mode holds about 40 MiB). `cia/sarecomp3ds.rsf` is the
  only RSF: the hardware test's
  (000400000FF35F00, process name SA3DShw, product code CTR-H-SA3DSHW) is
  generated from it into `dist/sarecomp3ds-hwtest.rsf` with its own process
  name, product code and unique id, so a permission change reaches both titles
  (`tools/packaging/build_cia.sh [--hwtest]`; its header keeps the list of
  title IDs that are reserved).
  `EnableCompress` stays `false`: the compressed code's length field is 24
  bits, the app's code is past 16 MiB, and every compressed CIA ran garbage. `tools/packaging/ciacheck.py` checks that the CIA's code is
  the ELF byte for byte; Azahar runs only the `.3dsx`, so it proves nothing
  about a CIA. makerom: `MAKEROM` (`tools/local.env`), else `PATH`, else (with
  a printed line) devkitPro's `tools/bin` or
  `%LOCALAPPDATA%/SARecomp/tools/makerom.exe`. A build with test switches (any
  `EXTRA_CFLAGS` besides the switches `build.sh` sets) is refused unless
  `--test-build` is given (`*-test.cia`, banner TEST). The boot's
  not-enough-memory message depends on the model: a New 3DS is told to install
  the CIA (124 MB mode), an Old 3DS with the whole game's tables that the
  release needs a New 3DS (`hw_old3ds_80mb_fits`).
- **Sound worker on hardware.** Core 2 is tried only on a New 3DS; the Old
  3DS gets core 1 with a configurable CPU-time limit. The worker reports the
  core it really runs on; if it shares the main thread's core (Azahar's Old
  3DS mode) or never starts, sound stays on the main thread. (The apps
  try core 3 first, then core 2, then core 1, and go on to the next core in
  those cases. "The sound worker's core and the real-time
  sound clock" under "Sound".) An idle worker
  parks on a LightEvent (Dekker hand-off, see aica.c) instead of spinning
  through its core-1 budget; SH-4-side waits yield after a short spin. The
  host checks this with `SA_AICA_THREAD=1 SA_AICA_PARK=1` (same hashes).
- **Exact timing.** Disc reads, waits for the sound worker (sync and full
  queue) and log writes inside the SH-4 slice are timed exactly and added
  through `g_prof_exact`, like the render; before, they were multiplied by
  8 on sampled lines and missed on the others. Disc tracks and the RAM
  snapshot are read unbuffered, in runs of up to 16 sectors (one file-system
  call each instead of 2-3 per sector), with a small read-ahead cache.
- **Disc read-ahead worker** (`gd_async_*` in hle.c/hle.h; 3DS `config.txt`
  `disc_core`, host `SA_GD_THREAD=0` turns it off). A worker thread with its
  own file handles reads the sectors that follow the game's DMA reads into
  8 chunks of 16 raw sectors (294 KB of heap): per sequential stream (two,
  least recently used replaced) up to the end of the command plus 16
  sectors (new stream) or twice the command (16-64, once it continued),
  at most 80 sectors past the read position and never past the end of the
  ISO9660 file the command starts in (extents read from the disc's
  directories at start). The HLE copies a sector from a READY chunk, waits
  for one the worker is reading, and reads anything else itself exactly as
  before (a chunk not yet started is taken back), so every command
  completes in the same syscall with the same bytes: emulated time and
  state do not change, only wall time. Chunk states are handed over with
  compare-and-swap and Dekker pairs (parked worker, waiting SH-4 thread)
  like the sound worker's. 3DS: core 1 on a New 3DS (app CPU share 25% if
  nothing set more), else core 2 next to the sound worker at a higher
  priority; if it never starts or lands on the main core (and on the Old
  3DS, whose core 1 belongs to sound) reads stay synchronous. `perf:` lines
  end with `gdhit` (sectors from the read-ahead), `gdmiss` (SD reads by the
  main thread), `gdwait`/`gdwaitms` (waits for a read in flight), `gdahead`
  (worker reads) and `gdwaste` (worker reads never used), per second; the
  hwtest `disc:` line has the same and `busyms`. Host: `SA_GD_STATS=N`
  prints a `gd:` line every N frames, and every run ends with `gd: total`.
  Over the play2 inputs (host): main-thread SD reads 2,924 -> about 420
  (peak 213 -> 49 per emulated second, 90% of the sectors from the
  read-ahead). A virtual-time model of the 3DS with Azahar's SD delay
  (scratch only) put the main thread's disc time at 20.5 -> 10.3 s, and
  outside the ~40 heaviest load frames (back-to-back reads with nothing to
  overlap) at 12.1 -> 2.4 s: the 5-10 ms stalls while music or movies
  stream mostly go; loads stay bound by the card.
- **GPU buffer reuse.** The CPU path's vertex buffer and the GPU path's
  index/background buffer set flip after each present (render always fills
  the one the GPU is not reading; the GPU path's TA vertex arrays are
  "busy" while the pending or in-flight frame reads them, see above), and a
  texture the frame in flight may sample is never rewritten or freed in
  place (new C3D_Tex, old one freed after the next FrameBegin); the
  out-of-memory eviction (textures, or a TA vertex array on the GPU path)
  skips those textures too. Azahar runs GPU command lists at once, so it
  never showed these races.
- **The hardware test** (`./build.sh --hwtest -j2`, `-DSA_HWTEST`, see
  [../CONSOLE_TESTING.md](../CONSOLE_TESTING.md)): replays `replay.txt`
  uncapped (normal play with the limiter on the app's card if there is none),
  stops at the last checkpoint with "DONE - safe to power off", and writes
  `sdmc:/3ds/sarecomp/logs/NNNN/`: `boot.txt` (system, memory, clocks,
  Luma/emulator, probes), `log.txt` (all existing lines; `perf:` and `bench:`
  get fields appended; new typed lines `snd: disc: mem: gpu: pmu: bat: apt:
  check: shot: flush: end:`), `frames.csv` (one row per frame: exact ticks per
  category, deterministic instruction counts and CPU hash, flags, performance
  counters), `shots/` (BMP of the shown framebuffer every 1500 frames and on
  L+R), `crash.txt` (exception handler on every thread, raw FS writes only)
  and `hang.txt` (watchdog). Logs are buffered in RAM and written with raw FS
  calls and FS_WRITE_FLUSH every 2 s between frames, after syncing the sound
  worker; that time, hashes, shots and console output are measured and
  excluded from the frame timing. The app, when its log is on (off by default;
  [CONFIG.md](../CONFIG.md) `log`), keeps `sdmc:/3ds/sarecomp/log.txt` (the
  previous one becomes `log_prev.txt`). `config.txt` changes the sound core,
  core-1 limit, frame-end flush, screenshot and flush intervals, stop frame
  and linear cap without a rebuild. `tools/reports/hwlog.py` compares runs
  (hardware, Azahar, host `SA_FRAMELOG=dir`). Everything of both apps is in
  `sdmc:/3ds/sarecomp/`: the hardware test replays `replay.txt` (a fast
  recording; the play app ignores it), reads `test_config.txt` when it exists
  (else `config.txt`), writes `logs/NNNN/`, and at start asks "Run A, B, C or
  D" (A after 10 s or a new A press; hold B, X or Y while the title starts for
  B, C or D), then reads `run<letter>.txt` over the config (`main.c`
  `run_selector`; [../CONSOLE_TESTING.md](../CONSOLE_TESTING.md) "The run
  selector").
