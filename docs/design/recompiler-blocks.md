# Block recompiler and recompiler v2

## Block recompiler (first stage)

`tools/recomp/sh4recomp.py` turns a block trace into C:

1. Record: `SA_TRACE_BLOCKS=build/trace/x.satb tools/run_host.sh N` (plus
   `SA_PRESS_START=1` or other inputs; the script builds the runner first and
   runs it in the repository, see its header for `CLANG`, `EXTRA_CFLAGS`,
   `OUT`, `CONTENT` and `GDI`). This saves every distinct block the
   interpreter entered (PC, a 256-byte code snapshot, run count).
2. Generate: `tools/regen_tables.sh --out build/regen` runs the generator on
   the traces `build/trace/manifest.csv` lists, the base traces and the
   static ones, with the installed tables' options (`--min-count 1 --v2
   --pieces 8 --piece-min 5000000 --hot-min 40000 --fpu-spec-min 2000
   --budget-kb 45000 --manifest build/trace/manifest.csv`; it prints the
   whole command first), and `--install .` copies the result into
   `source/recomp` (`recomp_blocks_NN.c`, `recomp_tblocks_NN.c`,
   `recomp_klib.c`, `recomp_table.c`). Both builds compile them
   automatically. Do not hand the generator `build/trace/*.satb`: that glob
   also takes the warp-bot and static traces without their manifest groups.
   `--v2` is optional: v2 is the only generator (the first one is gone), and
   the flag is still accepted so old command lines keep working.

`source/recomp` is not in git, so every tree must regenerate it after a
change to what generated code computes (a template in `tools/recomp/sh4gen_v2.py` or
an inline helper in `sh4_ops.h`). Stale blocks would compile and quietly stop
matching the interpreter, so `sh4_ops.h` refuses them in two ways. Every block
file starts with `#define SH4GEN_ABI n`, and `sh4_ops.h` stops with an
`#error` unless n equals its `SH4_OPS_ABI` (bump both, and `ABI` in
`sh4recomp.py`, with such a change). Files from before the fsca table (ABI 2)
have no stamp and call libm `sin`/`cos`, so `sh4_ops.h` also poisons those
two names.

Each block is a C function that calls the interpreter's handlers with constant
opcodes. `sh4_ops.h` makes them `static inline`, so the compiler specialises
every instruction (a typical 5-instruction block becomes about 25 ARM
instructions, against about 225 through the interpreter's dispatch). Branches
and delay slots are emitted inline. Exactness rules:

- An interrupt check follows only the handlers that can set `irq_dirty`
  (stores, SR/FPSCR writes, `pref`, ...; the generator classifies the
  handler bodies). SR writes set the flag only when they clear BL or lower
  IMASK (`sh4_set_sr`), such as the `ldc`/`rte` that end an
  interrupt-disabled section; a bank switch or a higher mask leaves it
  clear. After a handler call that set it, the
  check does what the dispatcher does between blocks (`recomp_irq_taken`:
  clear the flag, take a pending interrupt), and the block leaves only if an
  interrupt was taken. After a store that hit hardware the block leaves and
  the dispatcher checks.
- A block runs only if it fits in the scanline's remaining slice (a shorter
  piece variant may, see below).
- Backward branches keep the idle-loop check.

With these rules the recompiled build is bit-identical to the interpreter: the
same TA bytes, disc sectors and frames at every checkpoint, which makes it its
own test.

At run time, `recomp.c` finds blocks through a direct-mapped front cache and a
directory of the (sorted) block table, see [Threaded tier](threaded-tier.md). Overlays
reuse addresses, so every block carries an FNV hash of its code bytes. The
code bytes a cached verdict depends on are watched in 32-byte lines with a
per-word filter: a store or DMA into a watched code word (not into data
next to the code) drops the line's watch, marks its 256-byte chunk
written, bumps `code_gen` and empties the front cache. A block is hashed
again before use when the newest epoch over every chunk its bytes touch
has changed, and variants of the same PC (different overlays) are tried in
turn. Untranslated code runs in the interpreter.

First trace (boot to Station Square): 14,050 blocks, 7,979 with 20+ runs
translated. Host CPU time for 1,740 frames went from 9.0 s to 5.9 s (x86
interprets cheaply); the ARM11 is where the gain matters.

## Recompiler v2 (`--v2`, `tools/recomp/sh4gen_v2.py`)

The current generator keeps the guest registers a block uses in C locals
(loaded at entry, written back at every exit) and emits about 70 instruction
kinds as inline C templates: moves, ALU, compares, shifts, carries, loads,
stores, FPU memory moves, `pref`. Everything else still calls the handler,
syncing only the registers that handler touches (`load_access()` reads the
handler bodies). Other rules:

- Fall-through blocks (after a not-taken branch or a length cut) are emitted
  too, so most of a function runs translated. A snapshot's chain stops where
  another traced entry with the same bytes has its own chain, and a chain
  that runs off the end of its 256-byte snapshot ends at the last such entry
  inside it (or at the snapshot end, where the tracer's next 128-byte entry
  starts), so no block leaves at a PC where no block starts. The variants of
  a PC are tried longest first.
- **Pieces** (`--pieces 8 --piece-min 5000000`). At the end of a slice the
  next block usually does not fit; the interpreter then ran up to the slice
  end and, in the next slice, from inside that block to the next block start.
  Blocks whose trace count x length reaches `--piece-min` also get variants
  cut into pieces of at most 8 instructions (starts on a 16-byte grid, so
  overlapping blocks share them). The front cache keeps the whole block;
  when it does not fit, `recomp_lookup_fit` runs the longest matching
  variant that does, and the next slice reaches a piece start within 7
  interpreted instructions. Native blocks whose first segment does not fit
  use the same lookup before stepping one instruction.
- A loop whose body always stores keeps its registers in locals across the
  back edge (it can never pass the idle check).
- **Memory fast path.** The game uses three main-RAM mirrors heavily: 0x8C,
  0x0C (about 60,000 accesses per frame) and 0x8E. `mem.h` tests all of them
  with one byte-table load indexed by the top address byte. The table
  (`g_ram_top`) is a compile-time constant (on the host; on the 3DS a
  table at a fixed address, where `MEM_RAM` computes a constant
  address itself), so a constant address (every
  `mov.l @(disp,PC)` literal) folds to a plain load. A store needs one
  compare: `g_ram_top[a >> 24] > g_code_line[line]` holds exactly for main
  RAM outside watched code lines. Store-queue writes (`0xE0000000`, where
  every TA vertex is built) are inline too, tested next. A store into a
  watched line (`mem_code_write`, then the store) and everything else go
  out of line.
- Recompiled stores use `mem_wN()`, which returns nonzero only for slow-path
  (hardware) stores, so the interrupt check runs only after those. The block's
  first store bumps the store counter once; idle detection only needs to know
  whether it changed.
- **Block chaining.** A normal exit ends in `RECOMP_NEXT`. It makes the
  dispatcher's own front-cache check for the next PC (valid, fits in the slice,
  not stopped, no pending interrupt) and tail-calls that block
  (`musttail`, so chains don't grow the stack). Otherwise it returns to the
  dispatcher. `-DRECOMP_NO_CHAIN` turns chaining off. The check is
  `fe->pc == pc && fe->n <= slice_left && !c->irq_dirty`: an entry without
  a block has the cost `RECOMP_NONE` (INT32_MAX, never below a slice, which
  `sh4_run` keeps under it) and fn = NULL, and every stop goes through
  `sh4_stop`, which also sets `irq_dirty`.
- **Engine state in the CPU structure** (ABI 3). The interrupt
  flag (`irq_dirty`), the store counter (`mem_stores`), the code-watch
  generation (`code_gen`), the idle detector (`idle_target`, `idle_stores`,
  `idle_valid`, `idle_passes`, `idle_snap`, `idle_exits`) are fields at the end of `Sh4`
  (sh4.h), no longer globals (`g_irq_dirty`, `g_mem_stores`, `g_code_gen`,
  `g_idle_*`, `g_sh4_idle_exits`). Generated code, natives and the handlers hold `c`,
  so each access is one load from `c` where a global took a literal-pool
  load of its address first, and a literal word in every function. Rules:
  - code that holds a CPU pointer goes through it (`c->irq_dirty`), never
    through `g_cpu`: blocks and natives declare `c` restrict, and GCC then
    reorders a `g_cpu.x` access against a `c->x` one in the same function
    (inlined helpers included; checked with devkitARM 15). Code without a
    CPU pointer (dc_hw.c, hle.c, mem.c, recomp.c) uses `g_cpu`; a call is a
    barrier, so that is safe from out-of-line functions;
  - the handlers store through `mem_write8c/16c/32c(c, a, v)` (sh4_ops.h,
    counting in `c->mem_stores`); mem.h's `mem_write8/16/32` count in
    `g_cpu.mem_stores`, for code without a CPU pointer;
  - `mem_stores` stays a counter: game_native2.c's libm guard compares it
    arithmetically (`idle_stores == mem_stores + pre + nst`);
  - none of it is SH-4 state: `dc_cpu_hash` and the state lines leave it
    out, and `boot_apply_postpal_state` clears only the fields before
    `irq_dirty`. A test tool that runs natives on its own `Sh4`
    (tools/research/libm_check.c) keeps the store counter and the detector there.
  The generated text only renames (`c->mem_stores++`, `c->irq_dirty`,
  `c->code_gen`, `idle_back_fast(c, ...)`): mapped back, a regeneration
  equals the installed set function for function; the v2 files split at
  other points (longer text against `FILE_BYTES`), the order is the same.
- **Front cache.** 2^`RECOMP_FRONT_BITS` 16-byte entries (default 15: 32K
  entries, 512 KB, on the 3DS too: over the play2 replay 16K entries make
  1,465 slow lookups per frame against 572; see docs/CONSOLE_TESTING.md for
  the hardware A/B). The slot folds the upper PC bits in
  (`(pc >> 1) ^ (pc >> (BITS + 1))`), because the overlay area repeats
  routines at power-of-two strides. A store into watched code
  (`mem_code_write`, or a DMA that writes through `mem_phys_ptr`; a DMA
  that only reads uses `mem_phys_ptr_ro`) calls `recomp_invalidate`, which
  empties the slots filled since the last one (a 256-entry fill log) or,
  once the log has overflowed, the whole table.

Current tables come from two traces, boot to Station Square and START-every-40
for 5,600 frames:

    python tools/recomp/sh4recomp.py build/trace/boot_ss.satb build/trace/start40_5600.satb --min-count 1 --v2

That gives 27,236 blocks, 10,093 of them fall-through; they cover 96–99% of
executed instructions in game. The generated files are game-derived and stay
out of git.

Current build (October 2026) adds a trace of a real play session (title to
Emerald Coast) and drops rarely run blocks:

    python tools/recomp/sh4recomp.py build/trace/boot_ss.satb build/trace/start40_5600.satb \
        build/trace/start40_9000b.satb build/trace/play1.satb --min-count 20 --v2

30,039 blocks instead of 42,874 (code 38.4 → 28.4 MB) at the same speed in
Azahar (+0.1%); 99.1% of the session's instructions run translated.

**Where the interpreted 0.9% came from.** `SA_INTERP_DUMP=<file>` makes the
host runner charge every interpreted instruction to its entry (PC, code hash,
how the interpreter was reached, what the block table had there, plus rejects
by PC); `python tools/recomp/interp_report.py <file> --min-count 20 <traces...>`
classifies it against the traces. Replay of the 27,000-frame session
(`run40_log.txt`, 32.1 G instructions) with the tables above:

| Cause | Share of interpreted |
|---|---|
| A block left after `ldc Rn,sr` (97.5%) or a hardware store and the rest ran in the interpreter up to the next block start (`0x8C037EF2` in the Ninja module alone: 77.6 M instructions) | 42.8% |
| A block left at a PC where no block starts: chains cut at the end of their 256-byte snapshot, with that short variant tried before the full one; native blocks stepping one instruction | 22.1% |
| Slice end: the next block did not fit the rest of the slice (16.0%), and the next slice began inside it (14.0%) | 30.0% |
| Rarely traced entries: nearly all slice starts or the exits above landing on PCs traced fewer than 20 times | 5.1% |
| Untraced code and missing overlay variants | <0.1% |

Rejects (the 3DS "bad" count, about 1,700 per replay at 1,350 PCs, mostly
overlay areas after a load) cost 27,000 interpreted instructions in all:
another variant matches, or the code there runs rarely. The fixes are the
in-block interrupt check after handler calls, chains that end where another
chain starts, and pieces (above). The same session then runs 99.89%
translated (36 M instructions interpreted, nearly all within 7 instructions
of a slice boundary), and the START-every-40 run 99.90%. A trace of the
replay itself (`SA_TRACE_BLOCKS` while replaying) adds 1,570 blocks for
+0.002 points, so it is not used:

    python tools/recomp/sh4recomp.py build/trace/boot_ss.satb build/trace/start40_5600.satb \
        build/trace/start40_9000b.satb build/trace/play1.satb --min-count 20 --v2 \
        --pieces 8 --piece-min 5000000

32,323 blocks (2,320 of them pieces); ARM code of the generated files
(`arm-none-eabi-size`, -O3) 27.9 → 29.8 MB, all of it the pieces (without
them 27.9 MB). Host CPU time for the replay: 41.3 → 40.5 s.

None of those traces ever saved to a memory card, so the in-game save
wait (see `gn_vmuwait` under native blocks) ran 4 of its 21 instructions per
pass in the interpreter: 19% of the 3.3 M instructions of every save frame,
about 9 fps on the 3DS while "NOW SAVING" shows (421 frames in the play3
session, 46 s instead of 7).
The next tables added a trace of the whole play3 replay (fresh card, four
saves; `SA_TRACE_BLOCKS=build/trace/play3.satb` with `SA_REPLAY`, 41,908
entries, 386 s on the host):

    python tools/recomp/sh4recomp.py build/trace/boot_ss.satb build/trace/start40_5600.satb \
        build/trace/start40_9000b.satb build/trace/play1.satb build/trace/play3.satb \
        --min-count 20 --v2 --pieces 8 --piece-min 5000000

The wait loop's entries have counts of 22-67 M, so any `--min-count` takes
them; 20 is kept so the other traces lose nothing. 35,150 blocks (2,765
pieces), 38.9 MB of C (was 35.6), 3DS `.text` 24.64 → 26.80 MB. Over the
play3 replay the interpreted share drops from 0.99% to 0.13% of all
instructions (0.09% without native blocks); in the 421 full save-wait frames
from 637,204 interpreted instructions a frame (19.1%) to 1,331 (0.04%).
With `--min-count 100` the same five traces give 30,811 blocks (35.1 MB of
C), with 1000 23,980 (29.0 MB), if the code size ever matters more.

**Attract demos (current tables).** When nobody presses anything, the title
screen plays demos, and none of them was traced: on the 3DS they ran partly
interpreted (in an Azahar run, fields 20,400-24,800, which is Tails' Ice
Cap demo below, at 89-92% recompiled and 30-49 emulated fps, and Knuckles'
Red Mountain at 40-60 fps, against 99.5-99.9% and 60-90 fps in traced
scenes). The recording
`build/trace/attract1_log.txt` (git-ignored, like every trace) is an
unattended host boot: no input at all, mode 60, no card,
`SA_RTC_BASE=2400000000`, 78,000 fields, recorded with `SA_FRAMELOG`, so it
replays itself (26 checkpoints); `build/trace/attract1_scenes.txt` is its
scene map (`SA_SCENELOG`, with each demo's character added from frame dumps
every 500 fields). After the boot movies (206-7,042) and the title the game
plays six demo pairs, each after the SEGA logo and the title: an event
cutscene, then a level demo. The boot movies come back after every third
pair, and the cycle (62,736 fields) repeats from frame 70,750; the recording
ends after the first pair of the second cycle.

| Fields | Character | Event (cutscene) | Level demo (SADX act index) |
|---|---|---|---|
| 8,014-14,868 | Sonic | EV001B, Egg Carrier outside | Speed Highway act 0 |
| 16,027-25,007 | Tails | EV000D, Mystic Ruins | Ice Cap act 2 (snowboard race) |
| 26,168-33,091 | Knuckles | EV0028, Mystic Ruins | Red Mountain act 2 |
| 41,104-46,726 | Amy | EV0012, Station Square | Hot Shelter act 0 |
| 47,886-55,420 | Gamma | EV00B7, Egg Carrier inside | Windy Valley act 0 |
| 56,581-62,746 | Big | EV00D4, Emerald Coast | Emerald Coast act 2 (fishing) |

The Knuckles demo does not play as recorded: Knuckles dies at the same
point five times (every 853 fields) and the demo ends on GAME OVER. A
recorded demo should not do that, so this is probably an emulation
difference like the one the FPU rounding fix cured in the Speed Highway
demo (not investigated yet). The trace is the same unattended run with
`SA_TRACE_BLOCKS=build/trace/attract.satb` (63,130 entries, 1,058 s on the
host; the interpreter's hashes equal a recompiled run's at every
checkpoint):

    python tools/recomp/sh4recomp.py build/trace/boot_ss.satb build/trace/start40_5600.satb \
        build/trace/start40_9000b.satb build/trace/play1.satb build/trace/play3.satb \
        build/trace/attract.satb --min-count 20 --v2 --pieces 8 --piece-min 5000000

52,254 blocks (3,707 pieces; was 35,150), 57.9 MB of C in 34 block files
(was 38.9 MB in 23), 3DS `.text` 26.11 → 38.54 MB (`arm-none-eabi-size`
text, code plus rodata, 26.82 → 39.52 MB), program image 45.2 → 57.3 MiB.
Of the attract trace's entries with 20 or more runs, 13,211 were in no
other trace: 6,825 at `0x8C010000-0x8C1FFFFF`, 1,366 at
`0x8C200000-0x8C6FFFFF`, 4,093 at `0x8C900000` and up, 449 below
`0x8C010000` and 478 in the movie overlay (whose other 1,573 entries the
older traces already had). That is the code of five more characters
and six more levels and events, run often, not a long tail of rare blocks:
`--min-count 100` still gives 45,194 blocks (51.2 MB of C), so 20 is kept.

Interpreted share of all guest instructions (host, `insns - rins` of the
`SA_FRAMELOG` frames.csv; recompiled and native blocks count as
translated), over the attract1 replay, with the old and the new tables:

| Demo | Event | Level demo | Level demo, interpreted per field |
|---|---|---|---|
| Sonic | 1.71% → 0.17% | 2.65% → 0.13% | 30,200 → 1,390 |
| Tails | 0.44% → 0.16% | 9.02% → 0.20% | 111,200 → 2,470 |
| Knuckles | 0.46% → 0.17% | 3.44% → 0.09% | 40,400 → 1,020 |
| Amy | 0.19% → 0.09% | 0.66% → 0.09% | 7,620 → 1,050 |
| Gamma | 0.34% → 0.09% | 4.80% → 0.09% | 77,500 → 1,450 |
| Big | 0.33% → 0.09% | 1.03% → 0.10% | 12,000 → 1,100 |

(each column includes the loads before it, the level demo also its level
start and deaths; the per-field figure is over its gameplay ranges). Boot
movies 0.144% → 0.112%, the whole replay 1.141% → 0.118%. The other
replays gain a little too: play3b 0.131% → 0.108%, movie1 0.588% → 0.121%
(its Egg Carrier event and Speed Highway demo are the first attract pair).
Not measured on the 3DS yet; interpreted instructions cost 5-10 times a
translated one there, so the Tails, Gamma and Knuckles demos should gain
the most. Checked with these tables: the 5,600-frame state lines are
identical for the interpreter, recompiled code and recompiled code with the
sound thread (mode 60 and `SA_VIDEO=50`, the references under "Video timing
and modes"), play3b replays 10/10, movie1 5/5, attract1 26/26 with its
78,000 per-frame state lines identical between the interpreter and
recompiled code.

Memory (New 3DS): the image grows by 12.1 MiB, and linear memory is what
is left after the image and the fixed heap, so it shrinks by as much.
Computed from the section sizes and the `sys: budget` line of earlier
Azahar sessions (124 MB commit limit; not yet logged with these tables):
linear memory about 56.8 → 44.6 MiB, free at the start of the game loop
about 50.4 → 38.3 MiB, `free_for_textures` (that minus the 5.25 MiB vertex
estimate) about 45.1 → 33.0 MiB. The play3 session's largest use of linear
memory while running (textures and the GPU path's vertex arrays: free
53,779K at the start, 34,543K at the lowest) was 18.8 MiB, so about 19 MiB
stay free at that peak. Each further trace of new content will add code at
this rate (about 0.9 MB of `.text` per 1,000 new trace entries), so
function-level compilation or a per-trace `--min-count` will matter once
more of the game is traced. The Old 3DS tables (`--min-count 1000`, 80 MB
mode) were not regenerated: they are a manual recipe that overwrites the
New 3DS tables in place (`tools/recomp/sh4recomp.py <traces> --min-count 1000 --v2`), and no Old
3DS build is shipped.

**Verification.** The host runner with `SA_STATELOG=1` prints a hash of the
CPU, main RAM and sound RAM after every frame, then the PC and two more
hashes (`dc_extra_hash`): `ta`, everything the guest wrote to the TA area
since boot (polygon FIFO and YUV streams, direct texture writes), and `ex`,
the store queues, banked and control registers, TMU, Holly and P4 register
files, AICA registers and channels, ARM7 registers and the mixed audio.
Native blocks that only emit TA data are covered by `ta`: a test build whose
native strip submit flipped one colour bit per vertex left the first three
hashes identical for 3,000 frames and changed `ta` from frame 713. The
direct TA entry (`ta_strip_vertex`, which native blocks use instead of
`ta_area_write`) adds each vertex it takes to the same stream, so `ta` does
not depend on the path a vertex took (interpreted runs have no native
blocks and send everything through `ta_area_write`). A run with
`SA_NO_RECOMP=1` and one without must match line for line. Use
`SA_RTC_BASE=2400000000` (fixed clock) and `SA_PRESS_START40=1`, the 3DS
auto-START pattern. Every generator change is checked this way over 5,600
frames (boot, movies, menus, Station Square, Chaos 0), in video mode 60 (the
default) and with `SA_VIDEO=50`; the reference end states are under "Video
timing and modes". The 3DS build with `-DSA_STATELOG` writes the same lines
to `log.txt`, which should match the PC in every field (not re-checked on the
3DS since the FPU rounding change and the `ta`/`ex` fields). State logs
always mix audio, whatever `SA_NO_MIX` or the 3DS's audio gate (speed >= 50%,
DSP firmware) say, so `ex` does not depend on whether sound plays. The
checkpoint `hash:` lines of play logs keep their three hashes.
