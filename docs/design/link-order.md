# Link order

## The link-order tool (`tools/layout/linkorder.py`)

This section and the next describe the method as it was first built, for the exact engine's 3DS builds (no longer made)
and their list `build/linkorder.ld`; the two apps link with the fast set's list, `build/linkorder_fast.ld`, made the
same way from fast-mode profiles ("The fast set's own list" below).

**Why.** The first New 3DS run stalled 33% of its cycles on instruction fetch (47.5 I-cache misses
per 1000 instructions). The 3DS link placed the generated functions in file order (guest PC order, v2 and
threaded tiers in separate files), so the code one field runs was spread over 36 MiB of `.text`.

**What.** `-ffunction-sections` was already on. When the list exists (`build/linkorder.ld` for the exact engine's builds,
`build/linkorder_fast.ld` for the apps), the Makefile links with `-Wl,--section-ordering-file=` and the list (GNU ld 2.43+;
`LINKORDER=` on the make line ignores it; the link otherwise uses `source/platform/3ds/textorder.ld`,
file order with the hot/cold split's cold parts at the end, and the ELF relinks when the file in use changes or the
choice between the two, `textorder.stamp`). ld puts the listed input sections at the start of `.text`, so the file
starts with `KEEP(*(.crt0))` and `KEEP(*(.init))` (the console and the Homebrew Launcher start at the first byte), then
`*(.text)` and every non-generated `.text.*` in the usual file order (core, natives, platform, libraries: about 1 MiB),
then the executed generated functions, then (from the default script) the rest. `image_limit.ld` is unchanged; ld adds
long-branch stubs for the cold code at the end that calls the front (the image grows by about 4 KiB).

**The list** (`tools/layout/linkorder.py`, game-derived: it names the game's blocks, so it stays in `build/` and is
never committed). Inputs: a link map of either app (the generated sections are the same), the set (then `source/recomp`)
(table index to function, function tier members, klib calls of threaded blocks) and `SA_BLKPROF` profiles
of a `-DRECOMP_NO_CHAIN` host runner with the function tier on, with per-level gameplay categories. The
`b` lines carry a FIELDS column since this change (the fields in which the block ran). A function's touch
probability in a category is the share of that category's fields in which it ran (categories merged across
profiles by name; play3's hand-named stages are aliased to the game state's names). Order:
- `common`: run in at least 30% of the gameplay fields (time-weighted over the levels; at 30 fps per-frame
  code runs in about half of the fields), most often run first;
- one band per category, levels first by playing time (gameplay counts double), then cutscenes, movies,
  menus, loading, saving: the functions whose highest touch probability is there, most often run first;
- `rare` (below 2% everywhere): by instructions run per byte;
- klib routines run in every field a calling threaded block runs in; `--c3` orders by call-chain
  clustering instead (weight only, for comparison: it left the pages per field unchanged).

```
# all of it: tools/layout/linkorder_regen.sh (the fast set's list: "The fast set's own list" below)
# by hand (the exact list's recipe; the fast list profiles fast recordings instead):
# the runner (tier on: no SA_NO_FUNCS): OUT=build/host/prof.exe EXTRA_CFLAGS=-DRECOMP_NO_CHAIN tools/run_host.sh --build-only
# one profile per recording (2-4 min each; the replay must end OK); the scene map needs per-level gameplay
# categories gp_<Level>_<act>: the game-state maps (SA_SCENELOG, attract1_scenes, a session's host/scenes.txt)
# say "gameplay" with the level in the name column ("Chaos 0 act 0"): tools/layout/linkorder_scenes.py makes them
SA_REPLAY=build/trace/play3b_log.txt SA_NO_RENDER=1 SA_BLKPROF=play3b.txt SA_BLKPROF_SCENES=<map> \
    build/host/prof.exe <content> <gdi> 31835
python -I tools/layout/linkorder.py --map <hardware-test map> --table source/recomp \
    --out build/linkorder.ld play3b.txt session.txt attract1.txt      # then the 3DS builds relinked
python -I tools/layout/linkorder.py --map <map> --table source/recomp --fields <per-field profile> <profiles>
    # measurements only: span and pages of 90%/99% of the weight; pages and lines per sampled field
    # (a per-field profile: a scene map whose categories are single fields, at most 31 per run)
```
Remake the list after a regeneration of the tables or a new tier list (functions it names that no longer
exist are ignored; new ones land in the cold tail): "Hot/cold split and link order together" lists the steps.

**Measured** (play3b + az-0001 + attract1 profiles, the base tree tables, hwtest map; per-field samples are
30 single-field categories in play3b's Chaos 0 / Emerald Coast fights and 30 in az-0001's Egg Hornet, Mystic
Ruins, Windy Valley and Station Square):

| | file order | ordered |
|---|---|---|
| span holding 90% of the executed weight (2,341 functions, 4,197 KiB) | 36,318 KiB | 16,364 KiB |
| span holding 99% (16,157 functions, 11,867 KiB) | 36,400 KiB | 17,559 KiB |
| 4 KiB pages of all executed generated code (84,218 functions, 23,075 KiB) | 7,449 | 5,770 |
| 4 KiB pages touched per play3b gameplay field | 1,564 | 1,256 (-20%) |
| 4 KiB pages touched per az-0001 gameplay field | 1,741 | 1,373 (-21%) |
| 64 KiB pages per field (play3b / az-0001) | 217 / 237 | 193 / 211 |
| 32-byte lines per field (whole functions) | 90,959 / 101,175 | 89,885 / 99,965 (-1.2%) |

The lesson in the last row: a gameplay field runs about 4,300-4,700 generated functions holding about 2.8-3.1
MiB of code (v2 blocks are 2.1 MiB of it in Emerald Coast; the 2 MiB L2 cannot hold it), and no order can
make that smaller: link order shrinks pages (TLB reach, DRAM page locality) and the 90% span, not the
footprint. Fewer instruction-fetch stalls need smaller code per guest instruction (v2 is 77-152 bytes).
Whether the pages matter is for the console A/B (Azahar models no caches or TLB).

## Hot/cold split and link order together

The console runs (play3b to field 21300) measured each on its own against the previous build: the split
+1.2% all-category work fps, the order +0.8%; I-cache misses per 1000 instructions 45.6 ->
45.0 and 44.4. The combined build merges both onto the base tree and makes them one layout.

**`.text` (one output section, the code segment) with `build/linkorder.ld`:**
```
0x00100000  crt0, .init, .text, the non-generated .text.* in file order   (about 1 MiB: core, natives, libs)
            the executed generated functions' hot parts (.text.F), by touch probability    the hot span
            their cold parts (.coldtext.F), in the same order                 right after the hot span
            the other generated functions (never run in the profiles), file order
            the other cold parts, file order; then 3dsx.ld's rest (glue, .fini)
```
Without the list `source/platform/3ds/textorder.ld` gives file order with all cold parts at the end.
- **One cold section per function** (`tools/layout/coldsplit.py` writes `.coldtext.F`; it wrote one `.coldtext` per
  file): only then can the list place each cold part.
- **Always an ordering file:** ld refuses ordering statements for an output section the main script does not
  have ("output section '.coldtext' must already exist"), and an `INSERT AFTER .text` script does not work
  after 3dsx.specs' `-T 3dsx.ld` (".text not found for insert"). So the cold parts go into `.text`, after all
  hot code, by a section ordering file that every link passes; without one, ld would make every
  `.coldtext.F` an output section of its own. `textorder.stamp` in the build folder relinks the ELF when the
  link switches between the two files.
- **The executed functions' cold parts right after the hot span:** every one of them is within branch range
  (+-32 MiB) of its hot part, so ld adds no long-branch stubs between the two parts of a function. Left in
  file order after all of `.text` (the naive combination), 1,804 executed functions would have been more than
  32 MiB from their cold parts (a model on the symbols of the split-only build), with their stubs placed by ld inside
  the hot span. The cold blocks that do run (the interrupt exits after a hardware store, slow paths) sit
  together, near the hot code.
- **The list's sizes are the hot parts'** (the map of a split build): the rare band's density and the
  measurements count what is in the hot span; the profiles cannot tell which cold blocks ran, so the cold
  parts are reported apart.

**After every regeneration of the tables** (or a new tier list); the list is game-derived and per tables, one
list for both apps (today the fast set's list, the same steps):
1. install the tables, then `./build.sh -j2` (either app): compiles them (split) and links with the old list
   or `textorder.ld`; its map gives the new names and hot sizes. An old list still links (names it lists that
   no longer exist are ignored), but new functions land in the cold tail.
2. `tools/layout/linkorder_regen.sh`: the profiling runner (`-DRECOMP_NO_CHAIN`, about 7 minutes), scene maps (the
   play3b pre-run once, 35 s; attract1 and the session (`SA_SESSION`, when set) have game-state maps), the profiles
   two at a time (play3b, attract1, the session and two per-field sample runs: about 8 minutes with az-0001 as the
   session), the list and the report (20 s). Its
   `--profiles-only` runs during step 1 (the profiles need only the tables), `--list-only` after it.
3. `./build.sh -j2` and `./build.sh --hwtest -j2`: relinks only (about 3 minutes).
4. check: Azahar play3b hardware-test replay 10/10. When the generator changed (new code shapes for
   `coldsplit.py`), prove the split again: a `COLDSPLIT=0` build of the same tree in another checkout, then
   `tools/layout/coldsplit_check.py PLAIN.elf SPLIT.elf` (generated functions: `--only '^[BTRk]_[0-9A-F]'`).
A fresh checkout has no list: run step 2 there, or copy a `build/linkorder_fast.ld` made for the same tables.

**Measured** (October 2026; profiles play3b + attract1 + az-0001 of the base's tables, the same for every column;
hardware-test maps; per-field samples: 30 gameplay fields spread evenly over play3b's and over az-0001's
gameplay; "order only" is linkorder.py's prediction on the base's map, the other columns are real links):

| | the base tree | split only | order only | both (combined) |
|---|---|---|---|---|
| top 2,000 functions (88.9% of the weight): code | 3,820 KiB | 1,552 KiB | 3,820 KiB | 1,552 KiB |
| their 32-byte lines / 4 KiB pages | 123,452 / 1,880 | 50,852 / 1,222 | 123,022 / 1,398 | 50,431 / 757 |
| their span (= the span holding 90% of the weight) | 36,646 KiB | 23,773 KiB | 16,542 KiB | 9,228 KiB |
| span holding 99% (16,157 functions) | 36,730 KiB | 23,830 KiB | 17,745 KiB | 9,656 KiB |
| 4 KiB pages of all executed generated code (84,218 functions) | 7,513 | 4,871 | 5,832 | 3,516 |
| 4 KiB pages per gameplay field (play3b / az-0001) | 1,453 / 1,513 | 1,045 / 1,088 | 1,164 / 1,221 | 789 / 829 (-46% / -45%) |
| 64 KiB pages per field | 208 / 214 | 151 / 156 | 182 / 186 | 118 / 122 |
| 32-byte lines per field | 84,243 / 88,126 | 45,128 / 47,303 | 83,286 / 87,090 | 44,191 / 46,297 (-48%) |

- Top 100 functions (54.5% of the weight): 757 KiB in 248 pages over 19,785 KiB on main; 341 KiB in 144
  pages over 9,208 KiB together (458 KiB of cold parts moved out).
- The executed functions' 37,351 cold parts (9,991 KiB) start exactly where the hot span ends (0x00FC4230).
- Image 49,885 KiB (main 48,957: +928 KiB, all from the split; 14,624 KiB below the code-region limit).
  Long-branch stubs 214 (main 170): one 8-byte `__fini` stub inside the hot span, the rest in the never-run
  tail; the base's stubs on run code (to sinf, sqrtf, qsort... at the end of its `.text`) are gone, the
  libraries are in front now.

**Exactness** (only the place of code changes):
- `tools/layout/coldsplit_check.py` the base's hardware-test ELF against the split and order build's: 198,058 generated functions, 8,771,613 instruction pairs, 298 switch tables
  followed, one mismatch: `B_8C0373EA_9B3DF696_12`, the `-g0` scheduling of two independent loads that
  the split-only build found (the same code with and without the split). The 1,275 other functions give 63
  mismatches, all of known kinds: the checker's limits on crt0's data words, libgcc's routines with several
  entry symbols, `ldr pc` and the stubs (the kinds the split-only run showed); the image end in
  literals (`startup`, `hw_image_size`, `hw_sys_header`: +928 KiB); the build id's first character, which
  GCC inlines (`hang_report`, `hw_on_exception`: '9' against '5'); and pc-relative offsets in libctru's romfs
  code (`romfs_dirnext`, `searchForFile`), which differ by exactly the distance that code moved relative to
  the data.
- Azahar play3b hardware-test replay of that build (the replay's `replay.txt` and `config.txt`): frame
  30000, hashes 10/10, every hash line the same as the split-only run's. Azahar has no
  caches or TLB: it cannot show the speed (work 302.9 s, about the base's); the console decides.
- `tools/gates.sh` (default list) on the combined build's host runner: all seven OK with the TESTING.md lines (the host
  runner is unaffected but for `SA_BLKPROF`'s FIELDS column). All three exact 3DS builds of that day, linked with the
  same list, pass `image_limit.ld`, `tools/packaging/ciainfo.py` and `ciacheck.py`: play 49,460 KiB, data 49,625 KiB,
  hardware test 49,885 KiB (14.6-15.0 MiB to spare).

**With the register saves.** The register-save build (above, "Register saves of
the generated code") calls its memory slow paths through inline asm (`mov r3, lr; bl gc_<helper>`), and GCC
wraps every ARM inline asm in `.syntax divided` ... `.arm` / `.syntax unified`. `coldsplit.py` took those lines
for unknown directives and pinned every block holding one (142,785 pinned blocks in the v2 files, 153 after):
the slow paths stayed hot (23-28% of the split v2 functions' instructions moved, 30-63% after; the top 2,000
functions' hot code 2,574 KiB instead of 1,497). The pass
now lets those three lines move with their block (`ASM_WRAP`), and the cold-split objects depend on
`tools/layout/coldsplit.py`. A list made from that first map then left the new cold parts in the tail, beyond the
+-32 MiB of a conditional branch (`relocation truncated to fit: R_ARM_JUMP24`), so `linkorder.py` now lists the
cold part of every ordered function whether its map shows one or not. Measured on the hardware-test map of that day
(with the fixed-address tables, both fixes): top 2,000 functions 1,497 KiB of hot code (48,672 lines, 734 pages, span
8,754 KiB), cold parts of the executed functions 8,912 KiB right after the hot span; per gameplay field 762 /
801 pages of 4 KiB and 42,185 / 44,309 lines of 32 bytes (play3b / az-0001); image end 0x02F945C8 (47,697 KiB,
main 48,957). `coldsplit_check` against a `COLDSPLIT=0` build of the same commit: 199,358 functions, 8,563,476
instruction pairs, the same single generated mismatch (`B_8C0373EA_9B3DF696_12`) and the same 63 others.

## The fast set's own list (`build/linkorder_fast.ld`)

The exact list names the exact set's functions and was made from exact runs; the untimed set (`source/recomp_fast`,
docs/design/fast-generated-set.md) has mostly the same names but runs other code at other times, so the two apps
(`./build.sh`, `./build.sh --hwtest`; `SA_FAST_BUILD`) take `build/linkorder_fast.ld` (else `textorder.ld`). The exact
list `build/linkorder.ld` served only the exact engine's 3DS builds; nothing makes or reads it any more. Switching the
list relinks (the stamp holds the list's name).
Game-derived like the other list: never commit it. A regeneration that keeps every function name (the direct links and
the nolink list did) links with the same list; one that changes names needs a new list.

`tools/layout/linkorder_regen.sh` makes it (about 10 minutes with the two runners built): the exact reference runner
(`build/host/linkref.exe`, source/recomp) replays play3b and the session (`SA_SESSION`) with `SA_STEPHASH`; the
fast-mode runner (`build/host/linkprof_fast.exe`, source/recomp_fast with
`-DRECOMP_NO_CHAIN`) replays all three exact recordings in fast mode (`SA_FAST=1`, play3b and the session step-locked to
the reference's step log, attract1 from boot; the exact log's checkpoints cannot match, "replay: FAILED" in those runs
is expected) with `SA_FRAMELOG` and `SA_SCENELOG`, so the fast run's own scene map and a fast recording come out; those
fast logs are replayed with `SA_BLKPROF` (every one ends "replay: OK": 10 checkpoints for play3b, 26 for attract1, 53
for az-0001 as the session) and sampled per field as for the exact list. The session's log is copied into the work
folder (`build/linkorder-fast/src_session`) first: the original is only read. `--map` defaults to the newest
`build/3ds-fast*/*.map`: build either app once first (any list), then `--profiles-only` / `--list-only` as above, then
`./build.sh -j2` and `./build.sh --hwtest -j2` (the hardware test relinks in 40 seconds).

**Measured** (hardware-test map; profiles of the three fast recordings; 30 gameplay fields each of
play3b and az-0001; "textorder" is the link of the same objects with `textorder.ld`):

| | textorder | linkorder_fast.ld |
|---|---|---|
| top 2,000 functions (91.1% of the weight): code | 1,313 KiB | 1,313 KiB |
| their 32-byte lines / 4 KiB pages | 43,048 / 877 | 42,644 / 586 |
| their span (= the span holding 90% of the weight) | 17,001 KiB | 5,904 KiB |
| span holding 99% (11,119 functions) | 17,092 KiB | 6,007 KiB |
| 4 KiB pages of all executed generated code (56,474 functions) | 3,170 | 1,969 |
| 4 KiB pages per gameplay field (play3b / az-0001) | 505 / 586 | 361 / 418 (-29% / -29%) |
| 64 KiB pages per field | 75 / 86 | 48 / 55 |
| 32-byte lines per field | 26,235 / 30,526 | 25,734 / 29,878 (-2%) |

The untimed set under `textorder.ld` already touches far fewer pages per field than the exact set did with the split
alone (1,045 / 1,088): untimed code has no per-slice bookkeeping, and fewer functions run per field (2,418 / 2,828,
793 / 923 KiB). Image end 0x0251B9A8 (hardware test) against 0x0251B9A0 with `textorder.ld`.

**Checked:** the list only moves sections.
- `tools/layout/coldsplit_check.py` (with `--nm-a/--nm-b` files made by devkitARM's nm: the tool's built-in
  `/c/devkitPro` path does not run from Windows Python) on the fast hardware-test ELF against a `COLDSPLIT=0` build of
  the same commit (17 s): generated functions 191,780 compared, 5,868,544 instruction pairs, 233 switch tables followed,
  one mismatch, `B_8C0373EA_9B3DF696_12` (the same `-g0` scheduling of two loads as above); all functions 193,113, 59
  mismatches = that one and 58 non-generated of the known kinds (crt0 words, libgcc, `ldr pc` tables, image-end and
  build-id literals, libctru).
- The exact 3DS builds of that day: for the plain, hardware-test and data flags the old and new Makefile choose the same
  ordering file (`build/linkorder.ld`); not rebuilt, so not compared byte for byte.
- Both fast builds link through `image_limit.ld` (images end 0x024BE728 and 0x0251B9A8), `tools/packaging/ciainfo.py`
  and `tools/packaging/ciacheck.py` OK. Azahar (the hardware test, the fast replay of the joined build,
  stop_at 21300): DONE, 7/7 checkpoints, 6 watchdog lines; speed as before the layout (gameplay 92.1 avg fps; the
  emulator has no caches).
