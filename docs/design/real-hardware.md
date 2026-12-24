# Real hardware: memory, CIA, disc reads

## Memory

The program image must end below `0x04000000`, the end of the code region; `source/platform/3ds/image_limit.ld` checks
every link ([threaded-tier.md](threaded-tier.md), "Two limits on the 3DS"). The emulated RAM is not in the image:
`hwsys.c` overrides `__system_allocateHeaps` to map it at `0x0C000000`, then the fixed tables
([fixed-tables.md](fixed-tables.md)), then a fixed heap (`SA_HEAP_MB`, 22 MB) at `0x08000000`; the linear heap gets the rest.
A page with a pattern lies behind the RAM and one below the main stack, which is the front of the heap: `hw_guard_check`
looks at both once a second. `__libctru_exit` there gives all of it back to a 3dsx loader that goes on. The boot log's `sys: budget` line
shows the split; `linear_cap_mb` caps linear memory for comparisons. The app needs a New 3DS; if the heap does not fit,
`main()` says so before touching the RAM.

## CIA

`cia/sarecomp3ds.rsf` is the only RSF; `tools/packaging/build_cia.sh --hwtest` derives the hardware test's from it, so a
permission change reaches both. It asks for 124 MB, 804 MHz and L2 on a New 3DS, core 2, and `MaxCpu 0xD9` so that
`APT_SetAppCpuTimeLimit(80)` is allowed. Its access lists name only what the app uses: three network services for the
update check (`ac:u`, `soc:U`, `ssl:C`) and the system's installer for Update now (`am:net`), four services that
`build_cia.sh` removes from the hardware tests; no camera, microphone, friends or StreetPass.

`EnableCompress` stays `false`: the compressed length field is 24 bits, the code is past 16 MiB, and a compressed CIA
runs garbage. `ciacheck.py` checks the CIA's code is the ELF, `ciainfo.py` the header. Azahar runs only the `.3dsx`.
Build steps: [BUILDING.md](../BUILDING.md).

## Disc reads

A read-ahead worker (`gd_async_*`, `source/core/hw/hle.c`) with its own file handles reads the sectors after the game's
reads into 8 chunks of 16, never past the end of the file the command started in. The HLE takes a ready chunk, waits for
one in flight, or reads itself, so every command completes with the same bytes in the same syscall: only wall time
changes. `disc_core=main` turns it off ([CONFIG.md](../CONFIG.md)); host `SA_GD_THREAD=0`, `SA_GD_STATS=N`. The `perf:`
lines end with `gdhit`, `gdmiss`, `gdwait`, `gdwaitms`, `gdahead`, `gdwaste`.

A command of more than 16 sectors into main RAM is read by `gd_read_long`: requests of up to 128 sectors (301,056 bytes)
into a buffer of its own, the payloads copied straight to guest RAM. A request costs about 4.5 ms before the first byte, so
sixteen sectors at a time spend half their time waiting. Chunks the read-ahead holds are used, its unstarted reads inside
the command are taken back, and it starts again behind the command's end; its window stays as it was, because a file read by
one command has nothing behind it and a stream's pieces are short. A music chunk can wait behind one such request (about
33 ms by the measured speeds), but the SH-4 thread waits for that request too and the whole command takes less time than its
sixteens did. `gd_big=0` turns it off; host `SA_GD_BIG=0`.

Every level load reads some twenty files again (about 0.9 MB). A command that reads one whole file of up to 100 sectors is
kept in 2 MB of linear memory (`gd_keep_open`), and the next one for it is a copy: the same bytes to the same addresses
inside the same syscall. Music and movies are read in pieces, so they are never kept. The file unused for longest goes
first, and the renderer takes the memory back when an allocation fails. `gd_keep=0` turns it off; host `SA_GD_KEEP=0`.

## GPU buffers

Buffers the GPU reads flip after each present, and a texture a frame in flight may sample is never changed in place.
Azahar cannot show such races.

## The hardware test

`./build.sh --hwtest -j2`: replays `replay.txt` uncapped, stops with "DONE - safe to power off", and writes a run folder
under `sdmc:/3ds/sarecomp/logs/`. It reads `test_config.txt` when present, and offers runs A to D, each with a
`run<letter>.txt` (`run_selector`). Log writes happen every 2 s and are excluded from timing.
[CONSOLE_TESTING.md](../CONSOLE_TESTING.md) has the rest; `tools/reports/hwlog.py` compares runs.
