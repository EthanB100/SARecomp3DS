# 3DS performance work

- The 3DS status screen shows ms per second for SH-4, AICA/ARM7, render and
  present, a render breakdown (texture lookup, triangles, flush), texture
  decodes/s, evictions and free linear memory.
- `log.txt` gets a `bench: frame N at T s` line every 250 frames, in 3DS time.
  Emulation is deterministic, so two builds compare by the time they reach
  the same frame.
- **Per-field timing and lows (`bench_frames.csv`, `tools/reports/benchreport.py`).**
  The benchmark build (`EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh`, not the hardware test,
  whose `frames.csv` has the same data) writes `sdmc:/3ds/sarecomp/bench_frames.csv`:
  per emulated field its number, `work` (3DS ticks without logging, flushes,
  hashes, shots, saves and sleep, the time `bench:` adds up), `wall`, `fcyc`
  (its emulated length in SH-4 cycles) and the `frames.csv` flag bits in hex
  (1 rendered, 2 presented; renders in bits 16-23). Lines are formatted with
  u32 arithmetic after the field's time is taken, into a 32 KB buffer that
  the log flush writes once half full (every 4-15 s); that time goes to the
  next field's excluded time like the other logging. `benchframes:` lines
  every 2,500 fields give its cost (`rec_us` per field, total write ms); by
  the disassembly a line is about 450 ARM instructions (11 per digit,
  divisions by 10 as multiplies) plus its two clock reads, about 1.5 us at
  804 MHz: 0.01% of a 16.7 ms field, and one SD write of 16 KB every few
  seconds. `config.txt` `csv=0` turns it off; the app without the switch has
  none of it. The `sys: replay` line now ends with `session_end N`, the recorded
  session's last `perf:`/`end:` frame (play3: 31,835), so reports stop where
  the replay ends (Azahar runs on past it).
  `python -I tools/reports/benchreport.py <tag>_log.txt [...] --scenes map.txt`
  reports per category (movie, cutscene, gameplay, menu/loading, saving,
  all; a scene map has lines `start end category name`, inclusive frames):
  frames, average emulated fps (fields / work time), 1% and 0.1% lows,
  full% and the game-fps equivalents (half, capped at 30), and the %
  change against the first run. **1% low:** game frames are non-overlapping
  pairs of consecutive fields from the start of each scene (the game draws
  every second field, so each pair holds one render field and one cheap
  one); with W of them in a category, the k = ceil(W/100) with the largest
  work time give 1% low = 2k / their total work time (the 0.1% low: k =
  ceil(W/1000)). full% is the share of game frames at >= 59.9 emulated fps
  (2 fields in at most 33.39 ms), which is also the share of game time.
  Runs without the file (early Azahar runs) are reported from their
  `perf:` lines instead: every field at its second's `ftavg` (the totals
  match the `bench:` work to 0.01%), and lows over whole seconds, labelled
  `1%low(1s)`; comparisons with such a run use the per-second figures for
  both. `--help` has the exact definitions.
- Texture cache: 1,024 slots in the linear heap. Lookup goes through a
  hash index on (TCW, size), and a texture is validated by the write epochs of
  the VRAM pages it reads plus a palette signature. The old linear search cost
  95–136 ms/s in busy scenes and now costs 3–5.
  - With `TexValid` / `TexPg` (`pvr_tex.c`) a texture keeps, for
    each VRAM page it reads, the page epoch at its last check and the hash of
    its own bytes in that page, so a page write makes it read only that page
    (the earlier rule hashed the whole texture), and it is decoded again
    exactly when the bytes it reads or its palette differ. The state of up to
    1,024 textures comes from fixed pools (blocks of 4, 16, 64 and 256 pages,
    8 bytes a page, about 107 KB); a texture without a block (over 256 pages,
    pools used up) and the scan-order YUV pictures keep the sum of the epochs
    and, when that moved, one whole-texture hash (none for the pictures: a page
    write decodes again). `tests/texpg_check.c` compares the verdict with a
    byte-for-byte truth on random textures and writes.
  - The whole-texture hash seed used to hold the polygon's whole TSP word; a
    texture asked for with another blend or filter mode then "changed" and was
    decoded again for nothing (284 of 4,100 decodes in az-0001, 23 of 1,774 in
    play3b). The seed now holds only the size bits the decode reads.
  - It saves almost no work (Azahar, bench build, play3b 351.4 s of work
    before and 351.2 s after, every category within 0.4%; movie1 209.34 and
    209.36 s). Per render play3b and az-0001 make 580-660 `get_tex` calls
    (500-565 of them repeats of a texture already seen in the render) and 78-92
    first lookups, and hash 230-250 words, 2/3 of them the one-time hash of a
    new cache entry; the page-by-page rule hashes 3% fewer words in play3b and
    1.5% fewer in az-0001. The perf line's `tex` (0.46 ms a render) is not that
    work: every 16th call is timed with two clock reads (system calls, 117-150
    ticks each in Azahar), about 40 pairs a render.
- **Movie pictures.** Sofdec sends every picture through the YUV converter
  (420 macroblocks, 320x448) into one of two 512x512 scan-order YUV422
  textures with stride 320 (0x140000 and 0x1C0000, used alternately). Over
  the play2 replay that is 1,149 pictures in 1,979 renders, and each picture
  is decoded exactly once (its first use after the converter wrote it), so
  there is no repeated work to cache away. The decode itself was the cost:
  59 ARM instructions per texel (`pvr_tex_decode` 42, the tiled RGBA8 upload
  17) plus the content hash (11 per word), 16.4 M per picture.
  `pvr_tex_decode_yuv_pica()` writes the RGBA8 texture directly: per 2x2
  block (four consecutive words in Morton order) one chroma lookup when both
  rows carry the same U and V, a texel in five ARMv6 instructions (luma byte,
  table load, `uqadd8` of the positive channel offsets, `uqsub8` of the
  negative ones, store), and the 37% of texels past the stride (they re-read
  the next image row's pairs) copied from texels already written. That is 11
  instructions per converted texel, 1.7 per copied one, 2.0 M per picture.
  The content hash is skipped for these textures (it never matched: a page
  write was always a new picture). `tests/yuv_tex_check.c` checks the words
  against the generic path for every (Y, U, V), every size, stride, mipmap
  and address, and on VRAM dumps of movie frames.
- **16-bit textures.** Every other texture SA decodes is 1555,
  565 or 4444 (play3b: 1,494 decodes, 10.6 M texels; az-0001: 3,421 and
  24.1 M; 565 VQ mipmapped and 565 twiddled mipmapped are most of them, then
  scan-order 1555, 4444 VQ and twiddled; no palette, bump or strided ones;
  host `SA_TEXSTATS` "texkind:" lines). The generic path cost about 59 ARM
  instructions a texel for them too. They are PICA 16-bit formats of the same
  bits: RGB565 is the PVR value, RGBA5551 the 1555 value rotated left by 1,
  RGBA4 the 4444 value rotated left by 4 (the 8-bit expansions keep the top
  bits). `pvr_tex_decode_pica16()` writes the tiles directly, two texels a
  word: a twiddled 8x8 tile is 64 consecutive PVR texels (square blocks are at
  least 8x8), and a 2x2 block is four consecutive texels in both orders, so a
  block is two words rearranged with two halfword packs and the 16 blocks of a
  tile move by a fixed permutation; a VQ codebook entry is such a block and
  the 16 codes of a tile are consecutive; a scan-order row gives one word per
  texel pair. About 2 (565 twiddled) to 5 (4444 VQ) instructions a texel.
  Other formats, and twiddled or scan-order textures whose reads wrap around
  the end of VRAM, keep the generic path. `tests/tex16_check.c` compares the
  texels with the generic decode + upload: every 16-bit value of each format,
  every format 0-7, every size 8..1024 x 8..1024, twiddled, mipmapped, VQ,
  scan order, every `TEXT_CONTROL` stride, addresses at the end of VRAM and
  random textures, each written twice over different fills with guard words.
  Decodes are rare, so the gain is small and sits in the fields that decode:
  Azahar, bench build, play3b work 351.20 s (the page signatures alone) to
  350.88 s, 351.36 s on the base tree; a field that decodes a screen's
  textures is 15-28 ms faster (one at the start of the title screen 43.5 to
  15.5 ms, the Station Square load 41.0 to 14.4 ms, Emerald Coast's 52.5 to
  27.0 ms); movie1 209.34 to 209.17 s. The 1% lows do not move: the slowest fields are
  disc loads of 300-790 ms. About 30-45 ns saved a texel, against 54-57
  instructions a texel from the instruction counts. 161 in-app screenshots of
  a play3b replay (hardware-test build) are byte-identical before and after.
- **YUV converter (ta.c).** The picture's CH2 DMA (215,040 bytes, 560
  macroblocks) ran inside the SH-4 time at about 3,300 ARM instructions per
  macroblock: a 384-byte copy into `g_yuv_buf`, then 512 `yuv_put` calls
  (mask, dirty mark, byte store). Whole 420 macroblocks that start at a block
  boundary of the stream now go straight from the DMA source
  (`yuv_mb420_direct`): per two texture rows of an 8x8 block, one chroma row
  is spread into `u | v << 16` pairs and each luma word into two
  `y0 << 8 | y1 << 24` halves (`uxtb16`, `pkhbt`, `pkhtb`, one inline-asm
  block of 47 instructions for 8 words on the 3DS, the same expressions in C
  elsewhere), stored as 32-bit words; the dirty pages are marked once per
  macroblock (rows are at most 2,048 bytes apart, so the 4 KB pages the 16
  rows touch are exactly those between the first byte's and the last
  byte's). About 960 ARM instructions per macroblock with the call and the
  position update (2.5 per DMA byte) against about 3,300 (8.6: 4 x 774 in
  `yuv_block8`, the copy and the rest). Rows that would wrap at the end of
  VRAM or are not 4-byte aligned, 422 blocks and blocks split across writes
  keep the byte path;
  `g_yuv_buf`, the position, the block count, `ta_yuv_init` and the YUV-end
  interrupt are as before (the last whole block is copied into `g_yuv_buf`,
  which no hash covers). At the first use `yuv_selftest` runs both
  converters on four macroblocks into scratch memory and keeps the byte
  path if they differ (the 3DS asm is not run on the host). Checked with
  VRAM hashes every third field of movie1 frames 0-7100 against
  the old byte path (an A/B build at the time): identical. The converter was about
  1.37 ms of a movie field (run 61); at 0.29 of the instructions that is
  0.8-1.0 ms less per field.
- **Store-queue flush (mem.c).** `mem_sq_flush` to main RAM whose 32-byte
  line holds no watched code (the movie decoder's output, 3,459 flushes per
  movie field, and the game's store-queue copies) is one 32-byte copy and
  `mem_stores += 8`, the effect of the eight `mem_write32` it did before
  (all eight take the fast path into that one aligned line): 44 ARM
  instructions instead of about 160, about 0.5 ms less per movie field.
- GPU state is cached per batch. The fog LUT is bound once per frame and
  present does not wait for vsync.
- AICA mixing is skipped while emulation runs below 50% speed (audio would
  not play anyway). Channels still advance, so the state is unchanged.
  (Only with `audio_gate=1`: by default the sound plays, and is mixed, at
  any speed; see "Sound".)
- **Sound on a second core.** `aica_run` (AICA + ARM7, 10–14% of 3DS time in
  game) runs on a worker thread: on the New 3DS's core 2 if the system grants
  it, else on core 1 (80% time limit, the worker naps when idle), else on the
  main thread. The SH-4 thread posts each line's cycles (`aica_post`) and the
  worker runs them in order, one or more lines behind. `aica_sync()` waits for
  the worker before every SH-4 access to AICA registers, sound RAM
  (`area_read`/`area_write`/`mem_phys_ptr`, so DMA too) and before state
  hashes, so the SH-4 sees exactly the single-threaded state. The one event that
  cannot be delayed is an AICA → SH-4 interrupt; SA raises none (MCIEB stays 0
  over a whole play session). One would reach the SH-4 a line late and be
  counted in `late_irqs`. The audio ring is single-producer/single-consumer
  with acquire/release indices. Host: `SA_AICA_THREAD=1` (same hashes, checked
  frame by frame over 5,600 frames and against the 3DS replay checkpoints).
  The log says which core sound uses; the status line shows `snd2` (worker
  busy time) instead of `aica`. Config `sound_core=main` keeps it on the main
  thread. Azahar (New 3DS mode) grants core 2 and runs it in parallel: +6.9%
  over a play-session replay, +7.7% in Emerald Coast, checkpoints identical.
  Whether a homebrew title gets core 2 on real hardware still had to be
  checked: it does (console runs log `Sound: core req 2 actual 2 ... decision
  worker`). The apps put the worker on core 3 first ("The sound worker's core and
  the real-time sound clock" under "Sound"). SH-4 stores to sound RAM (the game streams audio with about 300
  word stores per frame) do not sync: they go into the worker's queue and are
  applied between lines exactly where they happened; the RTC is read from the
  SH-4 thread's copy of the sample clock. That left about 60 syncs per second
  (driver status reads) and gave another +1.7%.
- Draw batches: consecutive polygons with the same ISP/TSP/TCW words and list
  share one batch (one `C3D_DrawArrays`), e.g. rings, level chunks with one
  material and sorted translucent triangles. 1,061 → 754 batches per frame
  over a play session; present 84 → 66 ms/s, +1.7%.
- **GPU vertex path** (the only one: the CPU vertex path it replaced was
  removed). The vertex shader `pvr_gpu.v.pica` does what the render loop
  did per vertex (clip position from x, y, 1/w with the frame's zmin/zscale as
  uniforms, colours from the ARGB bytes, offset brightness, table fog: the
  octave of 1/w x density by compares, 16/2^e from a uniform table, the 128
  FOG_TABLE entries as 65 uniform vec4s read through `a0`). The TA captures
  into linear memory (`ta_set_vert_hooks`); the shader reads its 28-byte
  `PvrVert` records in place, and render() only writes a u16 index buffer in
  draw order (about 24 ARM instructions per triangle instead of about 300).
  The depth range comes from the TA (`PvrFrame.vert_zmin/zmax`, kept while
  capturing). A vertex array that a rendered or in-flight frame still reads is
  "busy": TA_LIST_INIT then captures into a pooled spare and the old one is
  recycled after `C3D_FrameBegin`, so the GPU never waits (SA alternates two
  parameter buffers, one LIST_INIT per frame). `PVR_RAW_CMDS` (default on)
  writes the per-batch state (depth, alpha test, blend, TexEnv 0-2, texture
  unit 0, attribute window) and the `C3D_DrawElements` command sequence
  straight into the command buffer: citro3d's draw path re-walks all state
  flags and 2 x 96 uniform dirty flags per draw. The background quad still
  goes through citro3d, which sends citro3d's own state once per frame.
  `C3D_FrameEnd(GX_CMDLIST_FLUSH)`: every buffer the GPU reads is flushed when
  written, so citro3d's per-frame flush of the whole 48 MB linear heap goes
  (costly on hardware, not visible in Azahar; `config.txt`
  `frameend_flush=0` brings it back on both paths). Host check of the assembled
  shader against the CPU math (PICA interpreter, 1.24 M vertices of a replayed
  play session): float32 semantics (Azahar) < 1e-4 px, depth and fog exact;
  float24 model < 0.03 px, depth < 3.5e-5 of the range, fog < 0.004/255.
  Note: the devkitPro Makefile makes every object depend on the generated
  shader headers, so editing a `.v.pica` rebuilds the whole tree.
- `gpuwait` (status line and `perf:` lines) is the time `C3D_FrameBegin`
  waits for the GPU to finish the previous frame. It stays at 0 in Azahar with
  GPU timing on, so present time is CPU work (command building and submit).
- The SH-4/AICA split (`run_lines_timed`, dc_hw.c): the whole line loop is
  timed exactly; the line ends (TMU, `aica_post`) are timed on one line in 32
  at a phase drawn anew each frame and scaled; the SH-4 part is the rest.
  Each clock read is a system call (117 ticks, about 350 CPU cycles, in
  Azahar): its cost (cheapest of 16 back-to-back pairs, every 256 frames) is
  taken out of every interval and shows up in "other". Render time (it runs
  inside the SH-4 slice, at the STARTRENDER write), disc reads and sound
  waits are timed exactly via `g_prof_exact` and never scaled. Before,
  sh4_run was timed on every 8th line at phase 0 (3 reads per 8 lines, 79 of
  625 lines scaled by 8, each interval inflated by one read times 8). Host
  check over the play2 replay (instrumented copy, every line also timed,
  thread-cycle clock at about 780 cycles a read): the old figure was 5.6% high
  (about 1.8% from the fixed phase and the line count, 632 lines' worth for
  625, and 3.9% from the reads); the new one is within 0.1% of the per-line
  sum (line ends within 3%). The loop's own few instructions per line stay in
  the SH-4 part.
- **Session tracker and replay.** `log.txt` records the RTC base (`rtc:`),
  every controller change by frame (`input:`), a `perf:` line per second and a
  state hash every 3,000 frames (`hash:`). Emulation is deterministic, so a
  play session replays exactly: on the host with `SA_REPLAY=log.txt` (it
  prints `replay check frame N: match/MISMATCH`, which hashes differ, and a
  final `replay: OK/FAILED, N of M checkpoints match` line; any mismatch
  makes the exit code 3) and on the 3DS by copying the log to
  `sdmc:/3ds/sarecomp/replay.txt`. Replays of a real play session are the
  main benchmark now. A recording only replays on builds with the same
  emulated behaviour: sessions recorded before the FPU rounding and AICA
  slot fixes (`build/trace/play2_log.txt` included) no longer
  match their checkpoints and need re-recording. Replayed on the fixed
  build (before the video timing change), play2 followed the recording
  through boot, Station Square and the cutscenes and left it in the Chaos 0
  fight (frames 9,000-9,300): Sonic no longer won it and reached GAME OVER
  near frame 12,300. With the video timing as well (play2 then runs in mode
  50 with the new field length), it misses every checkpoint from frame
  3,000 on.
- **Scene maps.** `SA_SCENELOG=path` (host runner, `scenelog.c`) classifies
  every frame of a run as movie, cutscene, gameplay, menu, loading or saving
  from the game's own state and writes `start_frame end_frame category name`
  lines (inclusive, frame N = the N-th field, the numbering of `hash:`,
  `bench:` and `perf:` lines and of the frame dumps); `SA_SCENELOG_RAW=path`
  also logs every change of the variables it reads. It only reads main RAM
  after each frame: the 5,600-frame state lines and the play3 checkpoints are
  the same with it on. The variables (found by diffing RAM snapshots across
  the play3 and play2 replays, checked against the code that uses them and
  against frame dumps):

  | Address | Meaning |
  |---|---|
  | `0x8C7608B0` u32 | game mode: 1 SEGA logo, 8 boot movies, A/B title and menus, 0x10 story start, 4 action stage or boss, 5 adventure field |
  | `0x8C7492F4` u16 | level state: 0x15/0x16 load, 4 level start (title or mission card, fade-in, about 100 frames), 0xF running, 0x10 pause, 7 restart from the pause menu, 6 death, 8 last death, 2/3 restart, 0x12/0x13 GAME OVER, 5 level end (save, fade-out), 9 exit into another level, 0x11/0/1 level change; 0x15 in the menus |
  | `0x8C7492FA` / `0x8C7492FC` u16 | level (SADX numbering: 1 Emerald Coast, 15 Chaos 0, 26 Station Square) and act |
  | `0x8C19C030` s32 | event (story cutscene) playing, -1 none; the id is its `EVxxxx.PRS` number in hex (play3: 0001, 002B, 0002, 0003, 0006) |
  | `0x8C19E2E8` u8 | control enabled (the game's EnableControl/DisableControl): 0 in events, boss intros, the emblem screen, deaths |
  | `0x8C19E2E9` u8 | player 1's controller enabled: 0 from the goal or the boss's defeat to the next level, and in boss intros |
  | `0x8C1BFD60` u32 | an attract-mode demo is playing |
  | `0x8C760CF0` u8 | a counter of the menu module's memory pool, 0 until the title screen's first allocation (title still loading) |
  | `0x8C8A2EFC` u32 | Kamui's vsync callback: Sofdec's frame hook `0x8CECFA68` (inside the `MOVIE.BIN` overlay at `0x8CEB0000`) while a movie plays, `0x8C64162C` otherwise. A movie is one blocking call (for the story's FMVs `0x8C10B780`, which a level change calls for a pending movie), so the game mode does not change for it |
  | `0x8C8A1150` u32 | the VMS library is saving a file (first block write to the end of the read-back, 140 frames per save) |

  Rules, first match wins: movie (callback in the overlay), saving (VMS
  save), loading (game modes 1, 8 and 0x10, and A/B before the title
  appears), menu (game modes A/B: title and menus), cutscene (an event),
  menu (a level's results: from the frame player 1's controller goes off
  while control stays on in a running level, latched until an event, the
  level's end or the controller's return: victory pose, score tally, emblem
  screen; a stretch of play without the controller, such as a ride, ends when
  the controller comes back), gameplay (a running
  level with both controls on; deaths), cutscene (a running level with
  control off: boss intros and other scripted sequences without an event),
  menu (pause, GAME OVER), loading (every other level state: loads, level
  starts with their title and mission cards, level ends, restarts). Demos get
  `(demo)` in their names, unknown game modes `[mode N]`; runs under 8 frames
  (the frames between an event's end and the next state) join a neighbour.

  Maps (git-ignored, names written from frame dumps, categories exactly the
  switch's): `build/trace/play3_scenes.txt`, 34 ranges: cutscene 15,824
  frames, gameplay 11,144, menu 2,670, loading 915, saving 701, movie 581.
  `build/trace/play2_scenes.txt` (mode 50, what today's builds do with that
  log: the whole intro movie, five lives lost at Chaos 0, GAME OVER, the
  title and two attract demos, each a cutscene and a level), 37 ranges.
  `build/trace/attract1_scenes.txt` (the unattended attract1 boot, see
  "Attract demos" under the block recompiler), 87 ranges, the demos named
  `(demo: Sonic)` and so on after the character seen in frame dumps.
  Every boundary of the play3 map was checked in dumps every 3 frames around
  it, and dumps every 100 frames over both replays; the boundaries agree
  with the disc-file timeline (each level's files load inside its loading
  range, `EVxxxx.PRS` one or two frames before its event, `SCORE_*.PRS`
  within two frames of the results' start).
  For a new recording: replay it with `SA_REPLAY=log.txt SA_NO_RENDER=1
  SA_SCENELOG=map.txt`, then check a few boundaries with `SA_DUMP_EVERY`. The
  rules hold for what play3, play2 and a test with the pause menu contain;
  other content (the story's FMVs, Chao gardens, trial and mission modes,
  other characters) is untested: a new game mode shows up as `[mode N]`,
  and `SA_SCENELOG_RAW` shows which variable to look at.
- **Frame limiter.** Builds without `SA_AUTOSTART` never run ahead of real
  time (`svcSleepThread`); light scenes went past 70 fps and looked
  fast-forwarded. Benchmark builds stay uncapped. Each field waits its
  emulated length (`DcStats.field_cycles`: 59.9 fields per second in video
  mode 60, 50 in mode 50), and the speed figures (`perf:` speed, the status
  console %, the 50% audio gate of `audio_gate=1`) are emulated seconds per wall second;
  `bench:` lines end with the emulated time (`emu N s`).
- **ARM7 driver compiled.** `tools/recomp/arm7gen.py` turns the sound driver's
  executed ARM PCs (`SA_ARM7_PCS` trace) into `source/recomp/arm7_static.inc`:
  a switch over PCs calling the always-inline `arm7_step` with constant
  opcodes. It is validated against sound RAM at load and dropped for a PC when
  its code word changes. +5% on the 3DS.
- Hottest guest code: the vertex submission loops around `0x8C0379E0` (35% of
  executed SH-4 instructions). They write each vertex to the store queue and
  flush it with `pref`. The textured strip submit now runs as a native block
  (see above).
