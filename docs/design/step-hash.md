# The step hash and its mask

The step hash is the oracle of the native blocks and of the fast engine: after every logic step the exact host runner
hashes the game's own state, and an engine that drops the SH-4's timing must produce the same sequence of hashes for the
same inputs. The tool is host-only, logging only and off by default: `SA_STEPHASH` and the other switches in section 5
are in the host runner (`source/core/fast/stephash.c` and `irqsync.c` are empty units on the 3DS; `writers.c` is in
`source/platform/host/`).

- The mask has `rand` split out of `ctx_save`, an allocator-aware `heap` (`mask-heap` in the log header), and `frame_c`
  and `snd_mgr` as regions of their own (section 4). Step logs written before those changes are not comparable with
  new ones.
- The step hash is also the detector of the fast engine: `tools/research/fastcheck.py`
  ([../FASTCHECK.md](../FASTCHECK.md)) and the `fast-replay` gate use it with `SA_STEPLOCK`. The gate lines that go with
  it are in `tools/gates.sh` (`G5600_FAST_LAST`).
- Section 4's store counts and change shares are from three recordings, measured in October 2026.
- Section 7 is the interrupt-timing study (U1) that the fast runtime's rules come from.

## 1. What it is for

An engine without the SH-4's timing (the fast runtime, or a native replacement of game code) stops matching the exact
engine's state lines, so the replays stop proving anything by themselves. The bridge is a **step hash**:
after every logic step the exact host runner hashes the game's own state, and the other engine must
produce the same sequence of hashes for the same inputs ("reference-locked mode"). The hash covers game
state only. What another engine legitimately does differently (library internals, draw scratch, sound,
disc and DMA buffers, dead stack) is left out by the **mask**.

## 2. Where a step ends: the E points

`GameFrame` (`0x8C04E95A`) runs N logic steps (`0x8C04E714`) per game frame. Between two steps it calls
the **step wait** (`0x8C0517F6`: spin while the vsync countdown C `0x8C754E00` is above the steps left);
after the last step and the frame's per-frame passes (`0x8C08A3FA`, `0x8C08A664`, then the main loop's
`0x8C109CB2` and `0x8C0947E0`), the main loop (`0x8C053940`) calls the **frame wait** (`0x8C051790`: spin
while C > 0, then C = P, Kamui's present and render wait). Every logic step is therefore followed by
exactly one of the two waits, and the game does nothing between the end of the step and the wait's first
instruction that depends on time. That first instruction (`sts.l pr,@-r15` in both) is the **E point**.

- The hook runs before the instruction, with the CPU exactly there. Interrupts that the wait itself takes
  (the vsync that ends it) come after, so they are not in the hash of the step that waits for them.
- **Every engine logs the same lines.** The interpreter calls it through `g_interp_hook` (chained to any
  other hook). The recompiled engine meets it through a one-instruction native block at the two entries
  (`stephash_lookup`, asked first by `recomp.c`'s `lookup_blocks` only while the hash is on): the hook,
  then the instruction run by `sh4_step1`, exactly as the interpreter runs it. The block is used only
  while the code bytes there are PAL v1.003's (`sts.l pr,@-r15`), as every native block is. Arrivals
  are deduplicated by instruction position.
- Checked: g5600 with `SA_STEPHASH` on gives the same 5,600 state lines as `build/host/si.txt` on both
  engines (logging does not touch the state), and the interpreter's and the recompiled engine's step
  logs are byte-identical (3,216 E points). With the hash on, the recompiled replays still pass every
  checkpoint (movie1 5/5, play3b 10/10 with card EFF7BCEE, attract1 26/26, az-0001 53/53), and the
  interpreter runs of the census give the same E-point counts (play3b 22,814, attract1 45,086, movie1
  5,869; az-0001 has 61,533).
- Not E points: steps that never reach a wait. During a movie (MOVIE.BIN's blocking player) and during
  blocking loads the game sits in other loops; the next E point follows when the game returns to its main
  loop. Another engine compares at the same points.

## 3. The hash

Per region of the table below: four FNV-1a-64 lanes over the region's 8-byte words (word k into lane
k mod 4; a last 4 bytes into lane 0), folded to 32 bits (FNV-1a 32 over the eight lane halves).
**MASKED** = FNV-1a 32 over the values of the regions in the mask, in table order. **CPU** = FNV-1a 32
over r8-r15, pr and the wait's PC (the main loop's and GameFrame's callee-saved registers: the same in
any build that runs the same code path). Cost: about 1.5 ms per E point on the PC (16 MiB).

## 4. The mask

**The rule.** A byte is game state unless one of these holds for its region:
1. **Not the game's:** the BIOS work area, the interrupt entry's save area, saved CPU contexts.
2. **Dead stack:** below r15 at the E point (finished calls, interrupt frames). The live frames
   `[r15, 0x8C00F400)` (the main loop's and GameFrame's locals and saved registers) are in.
3. **Library internals a native piece replaces:** Ninja and Kamui globals and BSS, list pointers, the
   interrupt chain table, gdFs state, handles and the frozen SONICAD table, backup/VMS state, Kamui's
   vsync and render state, CRI ADX and sound-library work, MOVIE.BIN's work areas.
4. **Draw scratch:** the Ninja model module's work data, offset-colour tables, vertex buffer and GBR
   area, the 2D draw path's hot buffer, Kamui's list and vertex buffers.

Everything else is in: 1ST_READ's code and data (game tables, models, initialised globals, and the
motion and matrix results the Ninja library writes into game structures: game code reads them back), the
game's BSS (level, mode, frame-rate state, step total, players, objects, task lists, story flags), file
buffers, the heap and the overlay slots. Constant regions are in too: they cost nothing and catch a
stray write (the 60 fps option's code patches would show there).

**How the regions were found.** The writer census (`SA_WRITERS`) and the change counts
(`SA_STEPHASH_ACT`) over three recordings, interpreter, 124,835 fields in all: play3b (31,835 fields,
22,814 E points), attract1 (78,000; 45,086) and movie1 (15,000; 5,869), plus the
library addresses known from the code. Per region below: the stores
by the code region of the storing instruction ("game" 1ST_READ game code, "nm" the Ninja model module
8C036B00-8C039000, "libm" the SHC runtime and libm 8C10C99C-8C1121D4 (memcpy/memset for everyone),
"nlib" the library block 8C5FAEA0-8C641000 (Ninja, matrix, gdFs), "kamui" 8C641000-8C658000 (Kamui, CRI,
Maple/backup), "adx" 8C658000-8C66B3E8, "ovl" overlay code, "movie" MOVIE.BIN), in millions, and the
highest share of E points at which one of its 1 KiB pages changed. Regions that no CPU store reaches
but that change are written by the disc (GD DMA).

| Region | Range | Mask | Stores (M) by writer | Max change | Why |
|---|---|---|---|---|---|
| bios | 8C000000-8C00A000 | out | none | 0 | BIOS work RAM, syscall vectors, IP.BIN: constant, the BIOS's (a native build has no BIOS) |
| stack | 8C00A000-8C00F400 | live part | game 1468, libm 409, nlib 382, ovl 134, kamui 129, nm 98, adx 35 | 0.999 | the main stack (boot SP 8C00F3A4); only `[r15, top)` is hashed |
| vectors | 8C00F400-8C00F800 | in | none | 0 | exception vectors (VBR 8C00F400) |
| irq_work | 8C00F800-8C00FC00 | out | sys 0.8 (in handlers) | 0.57 | the interrupt entry's save area |
| sys_rest | 8C00FC00-8C010000 | in | none | 0 | constant |
| code | 8C010000-8C038C00 | in | game 12.8 | 0.49 | 1ST_READ code; game data words at 8C02D400-8C02DC00 change about every other step |
| nm_data | 8C038C00-8C039000 | out | nm 0.7 | 0.58 | the Ninja model module's work data |
| code_b | 8C039000-8C03D400 | in | game 0.1 | 0.001 | code and data written at start-up |
| nm_tables | 8C03D400-8C03EC00 | out | nm 231 | 0.21 | offset-colour tables (8C03D760) of the model module |
| code_c | 8C03EC00-8C1121D4 | in | game 1.1 | 0 | 1ST_READ code |
| data_0 | 8C1121D4-8C200000 | in | game 60, nlib 22 | 0.77 | game globals (event 8C19C030, exit request 8C19DD64, control 8C19E2E8, demo flag 8C1BFD60); motion and matrix results the Ninja library writes into game structures |
| data_1..4 | 8C200000-8C5FAEA0 | in | game 44, nlib 27 | 0.48 | game tables and models (four regions of 1 MiB) |
| libcode | 8C5FAEA0-8C5FB400 | in | none | 0 | library code |
| ctx_save, ctx_save_b | 8C5FB400-8C5FC000 without `rand` | out | libm 0.8, game 0.3, nlib 0.1 | 0.92 | saved CPU contexts (SR, PR, registers): the first U1 difference on the title screen was a saved PR here (8C60258A against the CRI loop 8CECF9FA) |
| rand | 8C5FBA48-8C5FBA4C | in | libm (the "libm" stores above) | | the SHC runtime's `rand()` state (rand `0x8C10D274`, 553 game call sites; srand `0x8C10D2DC`): game state |
| libcode_a | 8C5FC000-8C65E800 | in | none | 0 | library code |
| adx_irq | 8C65E800-8C65EC00 | out | adx 3.2, sys 0.8 (12% in handlers) | 0.58 | sound-library data written by the interrupt handler |
| libcode_b | 8C65EC00-8C673000 | in | adx 0.5, game 0.2 | 0 | library code and constant data |
| lib_globals | 8C673000-8C674000 | out | nm 13, nlib 10, kamui 0.7 | 0.79 | Ninja and Kamui globals (draw state) |
| libdata | 8C674000-8C67BC00 | in | none | 0 | library constant data |
| lib_bss_a | 8C67BC00-8C6B6400 | out | kamui 38, nlib 5.2, adx 2.2 | 0.56 | Kamui/ADX data, disc buffers, gdFs state 8C694620 and handles 8C6956A0, the SONICAD table 8C695A08 |
| bss | 8C6B6400-8C740000 | in | game 55, libm 12, nlib 5.7 | 0.91 | game BSS |
| bss_lvl | 8C740000-8C754C00 | in | nlib 39, game 18 | 1.0 | level/act 8C7492FA, level state 8C7492F4, lives 8C752B20, step total 8C752B28, video flag 8C754B44 |
| vsync_state, frame_c, vsync_st_b | 8C754C00-8C755000 | in | game 30 (some in handlers) | 0.59 | frame-rate state 8C754DFC-8C754E0C: the vsync callback 0x8C051810 counts C (8C754E00, its own region `frame_c`) down |
| bss_mode | 8C755000-8C760800 | in | game 19, ovl 2 | 0.46 | game mode 8C7608B0 |
| lib_bss_b | 8C760800-8C782800 | out | nlib 1.1, kamui 1.0 | 0.011 | Kamui and Ninja BSS (library writers only) |
| bss_b | 8C782800-8C789000 | in | game 4.1, nlib 3.3 | 0.71 | game BSS |
| nj_work | 8C789000-8C78A800 | out | nlib 184 | 0.79 | written by the Ninja library only, almost every step |
| bss_c | 8C78A800-8C78C540 | in | game 13 | 0.97 | restart point 8C78C4D0 |
| tmu_stamp | 8C78C540-8C78C548 | out | game 1.1 | 0.97 | TMU1 counter samples of the lag check (0x8C06C0C2, 0x8C06C118): raw timer reads (U1) |
| bss_p | 8C78C548-8C799000 | in | nlib 111, game 5.1 | 0.97 | players 8C78C548, player work 8C78C5A8 (the Ninja library writes their matrices) |
| bss_obj | 8C799000-8C79F000 | in | game 13 | 0.58 | story flags 8C799860, object list 8C79A30C, SET entries 8C79A318 |
| lib_bss_c | 8C79F000-8C7A0800 | out | nlib 0.5 | 0.002 | Ninja/Kamui BSS |
| bss_d, snd_mgr, periph | 8C7A0800-8C7A8000 | in | game 43, nlib 5.6; game 1.6 (some in handlers) | 0.80 | task lists 8C7A0C58-8C7A0C64, game globals; `snd_mgr` (8C7A641C-8C7A7D1C): the main loop's sound manager pass 0x8C109CB2 (toggle 8C7A6420, frame counter 8C7A6424, four slots of 0x63C bytes); `periph`: a peripheral status word at 8C7A7F30 that a periodic callback registered with the Maple library (0x8C10B9C0, via 0x8C64588C) rewrites from the controller and card responses |
| bss_d2 | 8C7A8000-8C7AC400 | in | libm 2.8 | 0 | game BSS |
| nj_vbuf | 8C7AC400-8C7B0C00 | out | nm 413, libm 4.7 | 0.80 | the Ninja vertex buffer 8C7AC820 |
| filebuf | 8C7B0C00-8C7EC800 | in | (disc) | 0.018 | file data read from the disc |
| draw_buf | 8C7EC800-8C7ED000 | out | nlib 734, game 24 | 0.94 | the hottest buffer of the 2D/sprite draw path, rewritten every drawn step |
| heap_pre, heap, heap_post | 8C7ED000-8C88F000 | in (heap: allocated blocks) | game 131, nlib 26, ovl 11, kamui 1 | 0.94 | the game heap 8C7EE820-8C87E830 (allocator-aware: only block headers and allocated blocks are hashed) and the data around it |
| lib_bss_d | 8C88F000-8C8A3400 | out | nlib 392, kamui 221, adx 136, nm 130, game 70, libm 25 | 1.0 | Ninja globals 8C88F524 (matrix stack pointer 8C88F538, vertex buffer pointer 8C88F58C), list pointers 8C890054/58, IRQ chain 8C893780, backup busy flags 8C894078, VMS flag 8C8A1150, Kamui vsync/render state 8C8A2EB8-8C8A3000 |
| snd_bss | 8C8A3400-8C8EC000 | out | adx 78, libm 15, nlib 7.9 | 0.80 | CRI ADX and sound-library work (10% in handlers) |
| bss_e | 8C8EC000-8C8FFC00 | in | none | 0 | constant in every run |
| gbr_area | 8C8FFC00-8C900000 | out | nm 947 | 0.87 | the model module's GBR area |
| ovl_0..5 | 8C900000-8CCA8000 | in | movie 882, game 63, ovl 54, adx 41, nlib 6.4 | 0.37 | overlay slots 0C900000, 0C920000, 0CB00000, 0CB80000 and the heap between them (six regions); during movies the decoder's buffers, during demos ADX buffers (ovl_4) |
| adx_stream | 8CCA8000-8CCE4000 | out | adx 127 | 0.24 | ADX stream buffers |
| heap_hi, heap_hi2 | 8CCE4000-8CEB0000 | in | game 114 | 0.002 | heap and decompression buffers |
| movie | 8CEB0000-8CF00000 | out | movie 12056 | 0.002 | MOVIE.BIN and its work areas while a movie plays; left over afterwards |
| kamui_lists | 8CF00000-8D000000 | out | kamui 0.1 (plus store-queue flushes) | 0.73 | Kamui's list buffers (0CF6xxxx) and vertex buffers |

About 13.9 MiB of the 16 MiB are in the mask (plus the live stack).

**Field and clock state stays in, on purpose.** The census with the handler attribution (movie1) finds handler stores in
four game pages: 8C754C00-8C755000 (`vsync_state`: the vsync callback 0x8C051810 counts the frame-rate countdown C
0x8C754E00 down), 8C7A7C00-8C7A8000 (`periph`: a counter at 8C7A7F30 that a periodic callback, 0x8C10B9C0, updates),
8C78C400-8C78C800 and 8C6B2000; and the game keeps a copy of the RTC time at 8C6B67A0. They depend on how many fields
passed and on clocks, and the U1 runs show that game logic reads them (the title's switch to the attract demo). A native
build reproduces them by calling the game's vsync handler once per field the reference spent and by answering clock
reads from the timeline (section 7). Only the raw TMU1 samples of the lag check
(`tmu_stamp`, 8 bytes) are out: they change with every interrupt's timing and feed only the lag decision, which never
fired.

## 5. Switches and tools (host runner, `source/platform/host/main.c`)

| Switch | Does |
|---|---|
| `SA_STEPHASH=path` | the step-hash log (format 2): a header, the region table (`# region i name lo hi mask|mask-live|mask-heap|out why`; `mask-live` is the live stack, `mask-heap` the allocator-aware heap), then one line per E point: `E n field.line pc steps mode MASKED CPU pad r0 r1 ...` (n: E points so far; field.line: fields completed and the scanline; pc: which wait; steps: the game's step total `0x8C752B28`; mode: game mode `0x8C7608B0`; pad: what the game's last Maple poll returned, `BBBBLLRRXXYY` hex; then one hash per region, masked or not) |
| `SA_STEPHASH_DUMP="n,n,..."` | main RAM (16 MiB) at those E points, as `<path>.ram_<n>.bin` (game data: never commit) |
| `SA_STEPHASH_ACT=path` | per 1 KiB page of main RAM: how many times it changed between consecutive E points |
| `SA_STEPLOCK=reference log` | research, with `SA_STEPHASH`: step-locked input. From E point n to n+1 every Maple poll returns the reference's pad of E point n+1; across a gap of the reference (more than 4 fields without an E point: movies, loads) and before the first E point, the per-field input of the reference's field (the replay's input shifted by the fields this run is behind or ahead, re-synchronised at every E point). The input half of the reference-locked mode |
| `SA_WRITERS=path` | interpreter only: every guest store (decoded from the opcode, delay slots included) counted per 1 KiB page and per writer: the code region of the storing instruction (sys, game, Ninja model module, SHC runtime/libm, library block, Kamui/CRI/Maple, ADX and other libraries, overlay, MOVIE.BIN) and whether it ran inside an exception or interrupt handler (from its VBR entry to its `rte`; the game runs with SR.RB = 1 all the time, so the register bank says nothing) |
| `SA_IRQ_SYNC=1` | U1 research mode (interpreter only): interrupts only at sync points (`source/core/fast/irqsync.h`) |
| `SA_IRQ_SYNC=count` | normal timing; counts the interrupts taken at a sync point and in the middle of code, by source |
| `SA_IRQ_SYNC_FORCE=lines` | the research mode's watchdog (default 2,100 lines, four fields) |

`python tools/research/stephash_cmp.py A.log B.log [--by index|step] [--show N]` pairs the E points of two logs
and reports the first difference (E point, field, regions), every stretch of differing E points (transient
or persistent), the field offset between the runs, the CPU hash, and the regions outside the mask. With
one log it prints how often each region changes. Exit code 0 only when every paired MASKED hash is equal.

All of it is host-only code (`#ifndef __3DS__` in the core files), off unless its switch is set: the
3DS builds compile the two new core files as empty units. With the switches off, `tools/gates.sh`
g5600, replay, g5600-fps60 and fps60-replay give their reference lines (TESTING.md).

## 6. Known limits

1. **Free memory is hashed like live memory**, except in the game heap (`heap` hashes only block headers and
   allocated blocks, without the dead part of event-thread stacks). The overlay slots and the high heap (`ovl_*`,
   `heap_hi*`) hold free blocks with leftovers: the movie decoder's buffers after every movie (MiB of picture data),
   ADX buffers in demos (`ovl_4`), and the dead frames of the event threads' stacks (an interrupt frame lands on
   whatever stack is active: a frame of the AICA DMA routine at 8C8274E4 in play3b). Another engine leaves other
   leftovers there: compare with `stephash_cmp.py --exclude ovl_0,ovl_1,ovl_2,ovl_3,ovl_4,ovl_5` and read heap
   differences by hand (`SA_STEPHASH_DUMP`).
2. **Reads are not censused yet.** A region is out because only library or handler code writes it; the
   mask must also never hide a byte that game code reads. The Ninja and Kamui
   globals in `lib_globals` and `lib_bss_d` (the game writes some of them too) are the candidates to
   check with the read census.
3. **Library state in game structures.** The Ninja library writes motion and matrix results into game
   data (`data_0`, `bss_p`); they are in the mask because game code reads them back. A native Ninja must
   keep those results bit-exact (it is plain maths, as the matrix natives are today).
4. **The live stack includes GameFrame's per-frame accumulator** (`@(8,r15)` at the step wait), which
   differed in the U1 runs without any other effect. A native GameFrame that keeps it in a register makes
   the live stack differ; then hash the stack from the main loop's frame up only.
5. **One version.** Addresses are PAL v1.003's (the E points check their code bytes; the region table
   does not). Mods that move data invalidate the table.
6. **Speed.** About 1.5 ms per E point; a 78,000-field replay with the hash costs about a minute more.
   The writer census and the research mode need the interpreter (about 10 times slower).

## 7. The interrupt-timing study (U1)

The fast runtime calls the game's interrupt handlers only at sync points. Whether the game's logic notices was measured
with a research mode of the interpreter, `SA_IRQ_SYNC=1` (host only, off by default; `source/core/fast/irqsync.c`,
`irqsync.h`): an interrupt is taken only when the CPU is at a sync point (the frame, step and render waits, the 24
memory-card wait loops, Kamui's table wait 0x8C650F46, the CRI loop in MOVIE.BIN, a BIOS call, an idle loop, SLEEP).
The per-field events (vsync, hblank) are queued, never lost, and each field's handlers run in Dreamcast order before
the next field's (vsync, then the Maple completion it started). A watchdog forces delivery after four fields without a
sync point and logs where (`SA_IRQ_SYNC_FORCE`). `SA_IRQ_SYNC=count` keeps normal timing and counts where the game
takes its interrupts. The research run was compared with the exact run of the same recording at every E point, with
step-locked input (`SA_STEPLOCK`), by `tools/research/stephash_cmp.py`.

**What it found.** The game logic is not sensitive to when within a field an interrupt is handled; it is sensitive to
how many fields pass and to clocks. Between two waits a step computes the same state whether its interrupts came in the
middle of it or at the next wait. What changes the game is (a) the number of vsync handler calls (fields) between
steps, (b) clock reads (the RTC, TMU1 and the sound library's progress), and (c) input arriving at another step. With
step-locked input the game's own state (level, mode, players, objects, task lists, game data) stayed equal at every E
point through the menus, four cutscenes, the Chaos 0 fight, Emerald Coast acts 1 and 2 with a death and a restart, and
the card saves; the one place where it drifted by itself, the Tails cutscene EV0006, follows the sound clock, and a run
that answers the sound-status and clock reads from the reference no longer shows it. In gameplay the game almost always
waits when the vsync comes (96% of them in play3b); the TA, CH2 and AICA DMA ends always come in the middle of code.

**The rules the fast runtime keeps** (`source/core/fast/fast.c`, `fast_sync.def`, [fast-runtime.md](fast-runtime.md)):
1. The game's interrupt handlers run at sync points only. The study found sync points a first list missed: Kamui's
   table wait (without it the title screen hangs) and 11 more memory-card wait loops (24 in all, listed in
   `fast_sync.def`).
2. Per field, in Dreamcast order: vsync (with Kamui's callback), hblank, then the completions they started (Maple),
   before the next field's vsync. Releasing queued vsyncs by priority instead let a second vsync beat the Maple DMA end,
   and the game skipped a quarter of its controller polls during movies.
3. The field count is part of the timeline: the vsync handler runs once per field, so the frame-rate countdown and the
   counters it drives match.
4. Clock reads come from the timeline (RTC, TMU1, the sound library's status and stream position).

`tools/research/fastcheck.py` uses this mode as its default engine `u1` ([../FASTCHECK.md](../FASTCHECK.md)); its
`--engine fast` checks the fast runtime itself. The research run is about ten times slower than a normal one
(interpreter).
