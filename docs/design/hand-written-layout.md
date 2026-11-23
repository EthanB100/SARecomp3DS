# Hand-written code: flags and layout

**Why.** The console stalls 33% of its cycles on instruction fetch (44 I-cache misses per 1000 instructions) and the
hand-written code owns 27-44% of the gameplay misses (a PC cache model). Another port of this game (SARecomp) measured
-13.7% CPU per draw from a hot-first function order on a PC. Two changes, both in the build only (no `.c` or `.h`
changed). `HANDOPT=0` on the make line builds as before. The Makefile tracks neither `HANDOPT`, `HAND_O2` nor
`HAND_SPLIT`: delete the hand-written objects when switching.

**`-O2` per file, available, off.** `HAND_O2` (comma separated, default empty: `./build.sh --hwtest -j2
HAND_O2=ta.o,hle.o`) compiles the named files at `-O2` (the last `-O` wins over the global `-O3`; delete their objects
when switching). Same C, same IEEE semantics (`-ffp-contract=off` stays). Text bytes of the nine candidates' objects
(`.text*`, the fast hardware test, `arm-none-eabi-size`), and below what they cost on Azahar:

| file | -O3 | -O2 | change |
|---|---|---|---|
| ta.c | 48,208 | 35,568 | -26.2% |
| hle.c | 22,520 | 18,572 | -17.5% |
| dc_hw.c | 18,228 | 15,308 | -16.0% |
| main.c | 37,256 | 33,380 | -10.4% |
| hwlog.c | 53,360 | 25,624 | -52.0% |
| aica.c | 18,352 | 14,152 | -22.9% |
| pvr_c3d.c | 42,524 | 36,384 | -14.4% |
| bottom_c3d.c | 22,008 | 20,384 | -7.4% |
| pvr_hud.c | 7,660 | 5,220 | -31.9% |
| render_job.c | 2,080 | 2,064 | -0.8% (kept at -O3) |

Azahar, the fast hardware test, 100% clock, the fast replay to field 21,300 (emulated seconds of work; no caches, so
this prices instructions and memory accesses only, not the gain; every run matched all 7 replay checkpoints):

| build | work (s) | against HANDOPT=0 |
|---|---|---|
| `HANDOPT=0` (all `-O3`, the old order) | 610.9 | |
| `HANDOPT=1`, `HAND_O2` empty (the default: the new order only) | 611.1 | +0.02% |
| `aica pvr_c3d bottom_c3d pvr_hud` at `-O2` | 613.0 | +0.34% |
| those and `hle dc_hw main hwlog` | 613.2 | +0.37% |
| all nine | 615.3 | +0.71% |

`-O2` costs instructions on paths that run every field (`ta.c` alone is +0.34%); whether the smaller footprint buys more
back on the console is for one A/B run (`HAND_O2` empty against all nine), so the default list is empty.

Measured, not applied (a console A/B decides): `mem.c` 9,740 -> 3,220 bytes at `-O2` (-67%: the memory slow paths,
called from generated code), `sh4.c` -15%, `recomp.c` -7%, `idle_skip.c` -26%, `fps60.c` -38%, `scene.c` -47%.
`tools/recomp/fpfold_check.py` (a copy with `-O2` and the build's `-D`s): `ta.c` `gs_refine_run` (and
`gs_sample_edges`, which `-O2` does not inline) show the folded operations they already showed at `-O3` (display-only
translucent sort); `main.c` the same five time-conversion functions at both levels; `hle.c`, `dc_hw.c`, `aica.c`,
`pvr_hud.c`: none; the natives (`-O3`): none.

**Hot functions first.** `tools/layout/handorder.py` turns a host profile into the block between the
`HANDHOT-BEGIN` and `HANDHOT-END` comment lines of `source/platform/3ds/textorder.ld`: the sections `.text.F` of the
hand-written functions the emulation thread runs, most executed first, right after crt0, `.init` and the libgcc routines
(`*(.text)`), before the other non-generated code and before the generated functions. The builds that link with
`build/linkorder_fast.ld` get the same block: the Makefile inserts it after that file's `*(.text)` line
(`textorder_eff.ld` in the build directory). Every file pattern in it starts with `*`: ld takes a file name without a
wildcard for a file it must find, and a build without `-DSA_FAST_BUILD` (the exact engine's 3DS builds of that day) did
not link `fast.o`. Profile: `tools/layout/handorder_regen.sh` builds the host runner with clang's source-based coverage
(`-fprofile-instr-generate -fcoverage-mapping` on `source/core` and `source/platform/host`, the fast set plain), runs
play3b and the session (`SA_SESSION`) in fast mode locked to an exact run's step log (as `linkorder_regen.sh`) and
attract1 from boot, and `llvm-cov export`s them (about 20 minutes the first time, the runner builds dominate).
`handorder.py` weights a function by its line executions (the innermost clang region's count for each line, summed over
the function: a loop body counts per iteration), keeps the functions up to 99% of the weighted total that run at least
once in 20 fields, plus every function that runs at least once in 4 fields, leaves out the sound chip and the movie
decoder (other cores on the console: `aica.c` except its posts, `arm7.c`, `movie_native.c`), and appends the libc/libm
functions the hot code calls (`memcpy memset memmove memcmp sqrtf sqrt qsort` and the `__ieee754` square roots). The
3DS-only files (`source/platform/3ds`: `hwsys.c`, `fastapp.c` ...) have no host profile and stay in file order
behind the block. The block names the project's own functions only (no game data). Remake it after the sources change a
lot (section names of static functions and their `.part`/`.constprop` clones come from the objects of the build
directories you pass).

Hot block, measured on the fast hardware test's link maps (the block names 309 sections; 6 of them are not in
its objects):

| | before (`HANDOPT=0`) | after (the default) |
|---|---|---|
| bytes of the hot hand-written sections | 247,132 | 247,132 |
| address range | 0x102FBC-0x1C1610 (779,860 bytes) | 0x100FB0-0x13D51C (247,148 bytes) |
| 4 KB pages | 89 | 62 |
| 32-byte lines | 7,836 | 7,724 |
| text segment of the ELF | 26,626,304 | 26,626,296 |

The exact engine's 3DS builds of that day (bench build, 283 of the sections exist there): one range of 235,336 bytes at
0x100FB0-0x13A708, 59 pages, 7,356 lines. The generated hot code starts behind the rest of the non-generated code
(0x13D51C-0x1A3000, 0.4 MB of never-hot hand-written code and libraries).

**The hot/cold split of hand-written files: measured, off by default.** The Makefile can split any hand-written object
like the generated code (`HAND_SPLIT=ta.o,hle.o` on the make line; `--edge-freq` in `tools/layout/coldsplit.py`), and
the cold parts of the six candidate objects are placed next to the hot block when it is on. It is off because GCC's
static block counts, which that pass uses, say almost nothing about what these files run. `tools/layout/blockprof.py`
joins the pass's decisions (`COLDSPLIT_DUMP=FILE`) with the host profile (each GCC block's `.loc` positions in a `-g1
-dA` compile give the innermost clang region around them). play3b, the split of the first version of this branch
(`--freq 0.005 --edge-freq 0.15`):

| file | instructions moved | of the moved ones that have a profile: in blocks that run on > 5% of the calls | executed instructions that would run in the cold section |
|---|---|---|---|
| ninja_native.c | 49% | 93% | 42% |
| matrix_native.c | 31% | 97% | 51% |
| game_native.c | 32% | 86% | 17% |
| game_native2.c | 54% | 89% | 27% |
| ta.c | 30% | 82% | 8% |
| hle.c | 23% | 60% | 5% |

Tightening the thresholds does not help: with `--freq 0.0002` and the edge rule off the pass moves 0-26% of the files,
and 86-95% of the profiled moved instructions of ninja_native, game_native, game_native2 and hle still run on more than
5% of the calls (ta.c 55%; matrix_native moves nothing). What a profile finds cold in these functions (blocks that run
on at most 5% of the calls) is 5-13% of the profiled code, and the pass finds 10-54% of it. Every moved hot block costs
two taken branches and keeps its cache lines in use, so the split would add work without shrinking the working set. A
profile-guided split (block hotness from the host profile, as `blockprof.py` reads it) would move 5-9% of these files;
the line numbers of such a table go stale with every edit of the `.c` files, so it was not built (PGO is the
proper route).

**`tools/layout/coldsplit.py` fixes** (they also change the generated code): a pool load with GCC's trailing `@ int`
comment (`vldr.64 d7, .L5 @ int`: 64 of the fast set's functions were left alone for it), a literal pool in the middle
of a block (`b .Lskip`, pool, `.Lskip:`, more code: the block is cut in two), byte-offset switch tables (`ldrb` + `add
pc`: dispatch and targets stay together, like the halfword tables), and pool copies inside a moved block longer than the
`vldr` reach (1 KB). Functions left alone in the fast set's generated files: 66 of 177,531 before, 3 after. Of the three
files tried against the old pass on today's headers, `recomp_blocks_00` left 3 functions alone and `recomp_fblocks_00`
28 of its 78 (27 byte switch tables, 1 pool use; the function tier is the hottest game code); the new pass's output is
the old pass's, label numbers aside, except for exactly those functions. `tools/layout/coldsplit_check.py` follows byte
tables, accepts a literal that points to another place of the read-only data when the 64 bytes there are the same
(another object order or text size), and no longer mistakes a `vldr` of `s30`/`s31`/`d15` for a load into pc.

**Checks** (the fast hardware test unless said; measured when the exact engine's 3DS builds still existed):
- `tools/layout/coldsplit_check.py` of a `COLDSPLIT=0` build (generated code unsplit, same hand-written objects) against
  the build as committed: 191,780 generated functions compared, 5,930,769 instruction pairs, 266 switch tables followed,
  one mismatch, `B_8C0373EA_9B3DF696_12` (the known `-g0` scheduling of two loads); all 193,290 functions: 48
  mismatches, all of the known kinds (crt0 words, libgcc routines with several entries, the image-end literal in
  `startup`/`hw_image_size`/ `hw_sys_header`, `pc_thread`'s `.data` address). Hand-written functions: none (they are not
  split by default; a build with the six candidates split, `-O2`, was also compared: no mismatch, 6.1 M pairs, 293
  tables).
- Azahar 100%, `azfx.ps1`, the fast replay to field 21,300: DONE, hashes 7/7 on
  every build above.
- Every 3DS build of that day links through `image_limit.ld` (the link fails past 0x04000000): the fast hardware test
  0x02488DB8, the fast play build 0x023FC518, the exact engine's data 0x02E59D00, play 0x02E31810, bench 0x02E3A820 and
  hardware test 0x02EA3E20 (17.4-28.0 MiB to spare). The two fast builds' CIAs (uncompressed): `ciainfo.py` ok (28,684 /
  28,124 KiB to spare), `ciacheck.py` "the CIA's code is the ELF".
- `tools/recomp/fpfold_check.py`: no new folded operation.
- Not run: the host gates (nothing they test changed: no `.c`/`.h` file, the host runner ignores the Makefile).

**What the console must show** (Azahar has no caches: the console run decides): on the same replay against the
previous build, `icmiss/1k` and the work per field. The hot hand-written code is one range of 241 KiB instead of 247 KiB
spread over 780 KiB, so the pages it touches fall by 30% (89 -> 62) and the lines by 1.4%: expect a small gain in the
hand-written share of the I-fetch stall (11.5% of cycles), at most 0.5%. If the instruction-fetch stalls do not fall,
this layout is not the lever; the candidates left are the `-O2` of
`ta.c`/`hle.c`/`dc_hw.c`/`main.c`/`hwlog.c`/`mem.c`/`sh4.c`/ `recomp.c` (Azahar prices the first five at +0.7% in
instructions), PGO, and the platform-side code the host profile does not see.
