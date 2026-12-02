# 3DS performance work

Speed measures without a note of their own. How to measure is in [PERFORMANCE.md](../PERFORMANCE.md).

## Measuring

The benchmark build (`EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh -j2`) writes `bench_frames.csv` (per field: work time
without logging and sleep, wall time, emulated length, flags); the hardware test's `frames.csv` has the same. `python -I
tools/reports/benchreport.py <log> --scenes map.txt` reports per category the average fps, 1% and 0.1% lows over game
frames, and the share at full speed (`--help` defines them). `run_lines_timed` (`dc_hw.c`) splits SH-4 from sound
time; render, disc and sound waits go through `g_prof_exact`.

## Scene maps

`SA_SCENELOG=path` (host, `scenelog.c`; rules shared in `source/core/game/scene.c`) classifies each field as movie,
cutscene, gameplay, menu, loading or saving from the game's state, as `start end category name` lines; it only reads RAM.
`SA_SCENELOG_RAW=path` logs every change of its variables:

| Address | Meaning |
|---|---|
| `0x8C7608B0` u32 | game mode: 1 SEGA logo, 8 boot movies, A/B title and menus, 0x10 story start, 4 stage or boss, 5 field |
| `0x8C7492F4` u16 | level state: 0xF running, 0x10 pause, 4 level start, 6 death, 5 level end, 0x12/0x13 GAME OVER |
| `0x8C7492FA`, `0x8C7492FC` u16 | level (SADX numbering) and act |
| `0x8C19C030` s32 | story event playing, -1 none |
| `0x8C19E2E8`, `0x8C19E2E9` u8 | control enabled; player 1's controller enabled |
| `0x8C1BFD60` u32 | attract demo playing |
| `0x8C8A2EFC` u32 | Kamui's vsync callback, inside `MOVIE.BIN` during a movie |
| `0x8C8A1150` u32 | the card library is saving |

The rules, first match wins, are in `scene.c`. For a new recording run
`SA_REPLAY=log.txt SA_NO_RENDER=1 SA_SCENELOG=map.txt`, then check boundaries with `SA_DUMP_EVERY`.

## Textures and GPU

- The texture cache (1,024 slots) keeps per VRAM page the write epoch and a hash of its own bytes (`TexValid`), so a
  texture is decoded again exactly when its bytes change (`tests/texpg_check.c`).
- 1555, 565 and 4444 textures go straight into PICA tiles (`pvr_tex_decode_pica16`, `tests/tex16_check.c`); movie
  pictures straight into tiled RGBA8 (`pvr_tex_decode_yuv_pica`, `tests/yuv_tex_check.c`); whole YUV macroblocks skip
  the byte path (`yuv_mb420_direct`, self-tested at first use).
- The vertex shader reads captured vertices in place (`ta_set_vert_hooks`); the CPU writes only indices.
  `PVR_RAW_CMDS` writes draw state straight into the command buffer. Editing a `.v.pica` rebuilds the whole tree.

## CPU and sound

With the emulated clock `aica_sync` waits for the sound worker before any SH-4 access to the sound side, while SH-4
stores go into its queue (host check `SA_AICA_THREAD=1`). The ARM7 driver is compiled from an `SA_ARM7_PCS` trace by
`tools/recomp/arm7gen.py` into `source/recomp/arm7_static.inc`.
