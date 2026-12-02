# Real hardware: memory, CIA, disc reads

## Memory

The program image must end below `0x04000000`, the end of the code region; `source/platform/3ds/image_limit.ld` checks
every link ([threaded-tier.md](threaded-tier.md), "Two limits on the 3DS"). The emulated RAM is not in the image:
`hwsys.c` overrides `__system_allocateHeaps` to map it at `0x08000000`, then a fixed heap (`SA_HEAP_MB`, 22 MB), then
the fixed tables ([fixed-tables.md](fixed-tables.md)); the linear heap gets the rest. The boot log's `sys: budget` line
shows the split; `linear_cap_mb` caps linear memory for comparisons. The app needs a New 3DS; if the heap does not fit,
`main()` says so before touching the RAM.

## CIA

`cia/sarecomp3ds.rsf` is the only RSF; `tools/packaging/build_cia.sh --hwtest` derives the hardware test's from it, so a
permission change reaches both. It asks for 124 MB, 804 MHz and L2 on a New 3DS, core 2, and `MaxCpu 0xD9` so that
`APT_SetAppCpuTimeLimit(80)` is allowed. Its access lists name only what the app uses: no network, camera, microphone,
friends or StreetPass.

`EnableCompress` stays `false`: the compressed length field is 24 bits, the code is past 16 MiB, and a compressed CIA
runs garbage. `ciacheck.py` checks the CIA's code is the ELF, `ciainfo.py` the header. Azahar runs only the `.3dsx`.
Build steps: [BUILDING.md](../BUILDING.md).

## Disc reads

A read-ahead worker (`gd_async_*`, `source/core/hw/hle.c`) with its own file handles reads the sectors after the game's
reads into 8 chunks of 16, never past the end of the file the command started in. The HLE takes a ready chunk, waits for
one in flight, or reads itself, so every command completes with the same bytes in the same syscall: only wall time
changes. `disc_core=main` turns it off ([CONFIG.md](../CONFIG.md)); host `SA_GD_THREAD=0`, `SA_GD_STATS=N`. The `perf:`
lines end with `gdhit`, `gdmiss`, `gdwait`, `gdwaitms`, `gdahead`, `gdwaste`.

## GPU buffers

Buffers the GPU reads flip after each present, and a texture a frame in flight may sample is never changed in place.
Azahar cannot show such races.

## The hardware test

`./build.sh --hwtest -j2`: replays `replay.txt` uncapped, stops with "DONE - safe to power off", and writes a run folder
under `sdmc:/3ds/sarecomp/logs/`. It reads `test_config.txt` when present, and offers runs A to D, each with a
`run<letter>.txt` (`run_selector`). Log writes happen every 2 s and are excluded from timing.
[CONSOLE_TESTING.md](../CONSOLE_TESTING.md) has the rest; `tools/reports/hwlog.py` compares runs.
