# Function tier

The function tier is installed in every build (rollout below); config `functier=1` is the default on
the 3DS, `functier=0` or host `SA_NO_FUNCS=1` turns it off. The list in use has 89 functions,
made from the fast set's profile and used by both sets ("The fast set's list" below).

The function tier, exact. A few hot guest functions become
one C function each, with the guest registers in C locals across the whole function and the branches between its blocks
as `goto`s. Generated only with `tools/regen_tables.sh --funcs LIST` (`sh4recomp.py --funcs`), into
`recomp_fblocks_NN.c` and the table `recomp_funcs.c`; every other generated file stays byte-identical (checked against
the installed set). Without the two files the weak empty tables of `source/core/recomp_func_none.c` stand in and nothing
changes.

**Why an earlier `--regions` try was 5-9% slower** (read from
its generator; the code is gone):
1. *No FPU-mode copies.* `region()` built every member with `spec=False`,
   and 28,623 of 29,488 v2 blocks were region members, so nearly all FPU
   code lost its PR = SZ = 0 copy (FR in float locals, inline FPU
   templates) and went through the handlers again.
2. *The goto test was a full chain test.* `REGION_GOTO_OK` checked the
   slice, `c->stop`, `irq_dirty` and the target's front-cache slot (slot,
   pc, gen, n, fn): five loads, the same work as `RECOMP_NEXT`'s test, so a
   goto saved only the tail call and the prologue.
3. *Union write-back on taken branches.* With an idle check (every taken
   conditional branch and `bra`, forward ones included) `go()` wrote back
   the union of all members' written registers and stored `c->pc` before
   the goto. 72% of block ends are conditional branches.
4. *Union loads and a switch at every entry, union stores at every exit.*
   Regions grouped up to 32 neighbouring blocks by address (gaps up to 256
   bytes), not by control flow, so entries from calls and returns often ran
   one or two members and paid the whole union both ways.

**What the tier does instead.**
- *Regions from control flow and a profile.* `tools/recomp/sh4func_prof.py` reads
  a block profile (host `SA_BLKPROF=file [SA_BLKPROF_SCENES=map]` with a
  `-DRECOMP_NO_CHAIN` runner, so every block returns to the dispatcher,
  which logs its run and the PC after it), joins the generated blocks that
  ran by the static branches and falls the profile saw taken (calls,
  returns and computed jumps do not join; a PC that ran as a native block
  is never a member), and takes the `--top` regions with the most internal
  branches. Each gets a function per main entry (`F`, `--entries`, the
  blocks entered from outside at least 5% of the time) and, with
  `--switch`, one more that every member enters through a switch on
  `c->pc` (`R`: re-entries after a slice end, returns from calls, the other
  entries). The list holds each member's (pc, hash, bytes) and run count.
- *Members are the table's v2 blocks.* `Gen.member` (sh4gen_v2.py) emits a
  member with the same templates as its v2 block, without declarations, on
  the function's locals. The generator checks that every member has its
  unit's shape (n, bytes, fall).
- *Locals.* Every register a reachable member uses is loaded once at entry,
  so a local always holds the guest's value; the hot ones (used by members
  holding at least 3% of the runs, at most 10) are C locals, the others are
  used where they live (`#define rK (c->r[K])` inside the function), so the
  compiler does not spill copies of cold registers. T is a local; FR are
  float locals in the FPU-mode copy (`if (!(fpscr & (PR | SZ)))`, kept at
  function level), whose branches stay gotos only while the static mode is
  still PR = SZ = 0.
- *Write-back.* A block-level may-write analysis over the members: an exit
  (or a handler call's sync) writes back the locals some path from the
  entry to it may have changed, plus T and the FR locals the same way.
- *The goto test* is exactly the dispatcher's, made cheap: the member fits
  the slice (`sl`, a local slice counter, stored at every exit); no
  interrupt is pending (`irq_dirty` is tested only after a delay slot
  that can set it or a stopping idle check: everything else that can set
  it already leaves or takes the interrupt in the block code, and nothing
  sets it asynchronously); no store since the entry hit watched code
  (`c->code_gen == gen0`, only after blocks that store). A taken backward
  branch runs the interpreter's idle check (`idle_back_fast` /
  `idle_back_slow` in recomp_func.h are `idle_check` split so the locals
  are written back only for the comparison or snapshot).
- *Entry.* recomp.c `func_pick`: when a lookup (full or second level) finds
  a block that is a function's entry, the front cache gets the function, if
  every member's bytes match (each member's own verdict and watch, the
  answer cached until `code_gen` moves); a function with `irq_dirty`
  set at entry tail-calls its entry block. Calls, returns and computed
  jumps leave the function (RECOMP_NEXT), as do idle-skip heads (every
  arrival there must reach the front cache; the generator reads them from
  `idle_skip.c`'s `g_heads`, and `func_init` turns off a function with a
  member at one, `idle_skip_is_head`, in case a list predates a head) and
  native entry PCs (never members: a PC the profile saw run as a native
  block is left out). `func_init` sizes the entry table from the list (a
  power of two at least twice the entries).

- *Lean lists* (`--lean`, an `O lean` line): a function with FPU code
  gets only its PR = SZ = 0 copy, and in another mode its entry block
  runs; with `--entries 0 --switch` (one switch function per region) the
  code is about a third.

**Making it** (the list is game-derived: it lives in `build/trace/funcs.txt`,
never in git):

    tools/recomp/funcprof.sh [--session DIR]
    tools/regen_tables.sh --install .

(`funcprof.sh` profiles play3b and attract1 from `--trace`; `--session DIR` adds a recorded session folder, `log.txt`
with its scene map `host/scenes.txt`.)

(`SA_NO_FUNCS=1` was read after `dc_boot` until this pass, so it did not
turn the tier off; it is read before it now, and `funcprof.sh` fails if a
profile run had the tier on.) `tools/recomp/funcprof.sh` builds a
`-DRECOMP_NO_CHAIN` runner
(`build/funcprof/prof.exe`), replays play3b, attract1 and each `--session`
with `SA_BLKPROF` (the tier off, `SA_NO_FUNCS=1`; every replay must end
OK) and runs `tools/recomp/sh4func_prof.py --budget-kb 900 --entries 0 --switch
--lean --norm` on the profiles into `build/trace/funcs.txt`.
`tools/regen_tables.sh` takes `TRACE/funcs.txt` when it exists (`--funcs
FILE` another list, `--no-funcs` none), generates the tier with the tables
and runs `tools/recomp/fpfold_check.py` on the new `recomp_fblocks_NN.c`: a folded
rounding-dependent operation fails the run before anything is installed.
The Makefile and `tools/run_host.sh` compile the function files with
`-frounding-math` (nothing rounding-dependent is evaluated at compile
time), so a fold the check missed cannot reach a build either.

The host runner's summary has a `function tier:` line (entries, internal
branches taken, branches that left, picks, fails); `SA_NO_FUNCS=1` turns
the tier off. The members' keys are code hashes, so a list made on one
table set keeps working after a regeneration for the code that did not
change (the generator reports listed members it no longer has).

**The fast set's list.** The first list was made from profiles of the exact set, before the libm and game natives, the
native movies and the untimed set; in the untimed set 124 of its 1,361 members did not exist.
`tools/recomp/funcprof.sh --fast` profiles what the fast engine runs: the exact runner makes step logs of play3b and a
recorded Azahar session (`SA_SESSION`; az-0001 for this list), the fast runner (`RECOMP_DIR=source/recomp_fast`,
`-DRECOMP_NO_CHAIN`) replays each in fast mode step-locked to them and records it (attract1 from boot), each fast
recording is replayed with `SA_NO_FUNCS=1 SA_BLKPROF`, and `sh4func_prof.py --table source/recomp_fast` chooses with the
same method and numbers as before (`--budget-kb 900 --entries 0 --switch --lean --norm`). The list's keys (pc, hash,
bytes) are the same in both sets: the list from the fast profile has 0 missing members in the exact set and in the untimed set, so
one list serves both. `--cover LIST` reports how much of a profile an existing list holds, by category. The list: 89
functions, 1,354 members (was 78 / 1,237 in the untimed set): 56.1% of the profile's block runs and 71.9% of its internal branches
(gameplay 60.0% / 75.3%) against 51.0% / 65.9% (54.2% / 68.9%) for the installed list; host: +8.8% internal branches
taken per field in play3b. Azahar 100% (fast-hwtest, play3b to field 21300): +0.2% in all categories over the old list;
the tier as a whole (`functier=0` against 1) is worth +3.7% all, +4.2% gameplay. Regenerate both sets whenever the
natives, fast_sync.def or the table change; the same change moved `op_ftrc` to `ftrc_val(fN)` (the float entry,
one `vcvt.f64.f32` less per site). A 1,250 KB budget (129 functions) was priced too: +0.3% on Azahar, where there are no
caches; the console decides whether the bigger code pays against the I-cache, so the 900 KB list stays.

**Direct links in the profile's graph.** Since the direct links, a v2 block leaves to a constant target
by `RECOMP_LINK(c, B_x, 0x..u, ...)`, which stores the PC inside the macro; `sh4func_prof.py` read only the
`c->pc = 0x..u; ... RECOMP_NEXT` form, so on an earlier fast set it saw none of the 12,769 linked static exits
(13,204 (block, target) pairs in 8,525 of the 22,100 v2 blocks; the other 435 pairs are linked `bsr`s, which are
calls). It reads both forms now. A region is no longer cut at a link, so a list made from the fast set can find
functions joined across links. `--cover` of an existing list keeps its count of internal branches but divides it by
more static branches (the installed list: 75.0% of them before, 58.0% after, over six fast-set profiles:
the yardstick recording and one act of each other character).

**Which functions pay (`--keep-model`).** The density rule weighs an entry like one goto; the boundary of
a tier function costs more: an entry loads every local (about 50 ARM instructions on the path to the switch's jump),
an exit writes back what any path may have changed (about 22 plus one or two a local), where a goto costs about 3.5.
A function entered on every call that runs two or three blocks then costs more than its members as plain v2 blocks
with their links. `--keep-model` keeps a region only when the model says the tier pays: per region T (an entry:
18 + 1.2 x locals + 3 x log2(members); an exit: 22 + the write-back; a goto: 3.5, 6.5 after a member that may store)
against V (each member's own loads, FPU test and stores, 9 for a link or 18 through the front cache at each goto
and each static exit, by whether the target could be a link target, 19 at each other exit through a call link, the
return links or the front cache, and at each arrival at a member that could be a link target 14 x 0.85 less for a
return, 9 less for a static exit of a v2 block), a picture of each profile (its scene map's gameplay fields),
averaged over the profiles with equal weight; a region with V - T at or below -0.5 k a picture is left out before the
density ranking, and the budget goes to the next regions that pass. A member (or a static exit's target) could become
a link target when it has one v2 row in main RAM and no idle-skip head, no `--keep-nolink` line and no end in a chunk
where overlays disagree (read back from the set: a chunk where no link target starts or ends, but a v2 block that
could have been one does). The constants are `KEEP_PARAMS` (counted in the 3DS objects; `--keep-param` changes one,
e.g. for the cheaper boundary of a later generator). The model has no object, so it does not see the cases GCC peels
out of a function's switch (a cheaper entry): it can drop a function whose hot entry is peeled. On the same six
profiles it puts 17 of the installed list's 89 functions out (15 of the 17 a hand model with the object put out),
and a list made with it holds 68 functions instead of 75. `--keep-report FILE` writes every candidate region with T,
V and V - T per profile.

**Measured first** (host, play3b replay with `SA_BLKPROF` on a
`-DRECOMP_NO_CHAIN` runner, 11,144 gameplay fields). Per gameplay field
60,960 block runs: 55,383 v2, 703 threaded, 4,875 native. Their exits:
63.9% static branches or falls between generated blocks (38,959 per
field), 12.1% calls, 10.1% returns, 4.4% `bsr`, 8.0% from natives, 0.7%
computed jumps. The branches concentrate: 26,805 regions, the top 10 / 30
/ 50 / 100 / 200 hold 12,968 / 22,553 / 26,555 / 31,262 / 34,789 of them per
field. The hot regions are loops of tiny blocks (8C028C3E: 49 blocks of 2-17
instructions, entered about twice a field, 1,580 internal branches per
field). A v2 block of three instructions (`B_8C028CA8`: load, `tst`, `bf`)
runs 39 ARM instructions on its path, about 30 of them block boundary
(prologue and frame 6, T into `c->sr` 3, register and PC stores 3, slice
3, chain test 10, tail call 3). Estimate before building: the 40 regions'
24,400 internal branches per gameplay field (18,200 in cutscenes) at about
20 ARM instructions each, scaled by 0.75: about 0.45 ms of 9.4 (5%).

**The prototype** (`--top 40 --entries 3 --switch`): 114 functions (74
with one entry, 40 switch functions), 2,498 members, 4,167 KB of C, 2,837
KB of ARM with the table (the image grows by about 2.9 MiB: play 51,748
KiB with 12,760 KiB spare under 0x04000000, data 51,913 KiB with 12,596;
both CIAs pass `ciainfo.py`). Host play3b: 19,611 internal
branches taken per field (3,077 function entries, 708,036 leaves in all,
the profile's 18,900 internal branches of these regions per field covered),
slow lookups 432 -> 372 per field.

**Exact:** the regenerated block files are byte-identical to the installed
set; `tools/gates.sh` all OK (g5600 on all three engines and = si.txt,
replay 5/5, 10/10 card EFF7BCEE, 26/26, replay-pf 78,000 lines, bot, warp-script,
g5600-fps60, fps60-replay) and native-exits (movie1 5/5, recompiled ==
interpreter on 15,000 lines). The lean variant: g5600 = si.txt, play3b 10/10.

**Constant FPU operations across members.** The gates cannot see a compile-time fold on a path they do not run, so the
function files were also compiled with and without `-frounding-math` (`tools/recomp/fpfold_check.py`: fewer
rounding-dependent operations in the normal build means one was folded). The first prototype had folds in
`F_`/`R_8C10FAF8`, and so did the installed v2 block `B_8C10FB7E`: `ftrc` then `float` of FPUL, where GCC threads the
saturated path of `ftrc_val` and computes float(0x7FFFFFFF) in round-to-nearest (2^31) while the guest rounds to zero
(2147483520). That is a v2 bug as old as the template (95 v2 blocks have an `ftrc` followed by a `float`; the gates
never reach the saturated path). Fixed for everything in `sh4_ops.h` (the saturated results pass an empty asm; no cost
on the normal path), and the generator now also puts opaque barriers at a member's start on any constant `fold_scan`
says a member branching there may leave (general registers, FR, FPUL), and never takes a block that writes FPSCR as a
member. With both, nothing folds in the function files or any v2 block file (the one other hit, `B_8C02D278`, is its two
FPU-mode copies' identical 1/sqrt computed once, no fold). On that build the `tools/gates.sh` default list ran again
(all equal, all the same last lines; native-exits had run on the first prototype only and native-selftest not at all:
both ran on the merged tree, below); play image 51,744 KiB (12,764 KiB spare), data 51,909 KiB (12,600), `ciainfo.py`
passed for both. Its Azahar play3b run against the same base: gameplay 91.6 (+7.5%), 1% low 44.1, full 99.4%; cutscene
103.7 (+5.7%), 50.1, 99.7%; menu/loading +2.9%; saving +1.3%; movie 0; all 96.9 (+5.8%); SH-4 in Emerald Coast 9.43 ms
per field: the same as the prototype.

**Azahar** (bench builds of the base tree and the prototype, play3b, per
category avg fps, 1% low, full%):

| category | base | function tier |
|---|---|---|
| movie | 61.2, 18.4, 77.2% | 61.2, 18.5, 77.2% |
| cutscene | 98.0, 47.8, 97.5% | 103.8 (+5.9%), 49.9, 99.7% |
| gameplay | 85.2, 41.8, 97.1% | 91.7 (+7.6%), 44.2, 99.5% |
| menu/loading | 83.0, 5.5, 92.7% | 85.6 (+3.1%), 5.5, 92.8% |
| saving | 248.2, 42.1, 99.4% | 254.2 (+2.4%), 42.0, 99.4% |
| all | 91.6, 18.2, 96.5% | 97.0 (+6.0%), 18.3, 98.4% |

SH-4 thread per field (perframe.py): Emerald Coast 10.24 -> 9.43 ms, the
Chaos 0 fight 13.33 -> 12.20 ms, the opening cutscenes 10.63 -> 9.88 ms;
the sound worker unchanged. Per scene of the map every one gains or stays
(gameplay -3.9 to -8.0%, cutscenes -2.8 to -8.6%, menus up to -6.9%) except
the NOW SAVING after Emerald Coast (+0.11 ms per field, 281 fields).
movie1 (avg fps, 1% low, full%): movie 62.9, 43.3, 78.2% -> 62.8, 43.3,
77.7% (the same 15.91 ms of work per field); cutscene 85.8, 49.4, 99.8%
-> 90.9 (+5.9%), 51.1, 99.8%; gameplay (the Speed Highway demo: not in
the profile, the gain is shared code) 79.8, 55.0, 94.7% -> 87.3 (+9.3%),
59.8, 99.5%; menu/loading 77.7 -> 78.2; all 72.2 -> 74.1 (+2.6%).

The lean variant (`--top 40 --entries 0 --switch --lean`: 40 switch
functions, 1,137 members, 1,293 KB of C, 872 KB of ARM, a third of the
prototype) on play3b: gameplay 90.2 (+5.8%), cutscene 102.2 (+4.2%),
menu/loading +2.1%, all 95.6 (+4.4%): three quarters of the gain for a
third of the code (the switch on every entry and the entry block where
the FPU mode differs cost the rest).

**Rollout (second pass, on the base: game natives 2, fused
strips, tlocal=2, tsort).** The prototype's list predated `game_native2.c`
(85 of its members lay in the list walks, model entries and mesh loop that
are natives now), so it was not installed.
- *Profiles* of the merged tree (`tools/recomp/funcprof.sh`, tier off): play3b
  (10/10), attract1 (26/26) and a recorded session, az-0001 (53/53), each
  scaled to the same weight (`--norm`).
- *Choice by density* (`sh4func_prof.py --budget-kb`): regions ranked by
  (internal branches - entries) per guest byte, filled up to an estimated
  ARM size; on these profiles 900 KB covers 69.3% of the internal branches
  by density against 63.1% for the top 40 by count (about the same code).
  The list: 78 lean switch functions, 1,361 members, 1,284 KB of C, 761
  KiB of ARM plus a 17 KiB table (the estimate, 899 KB, runs about 15%
  high). It holds 68.1 / 69.3 / 70.6% of the internal branches of play3b /
  attract1 / az-0001 (gameplay 69.8 / 74.2 / 72.0%); none of its members is
  in a native's range.
- *Exact:* the regenerated files other than the tier's are byte-identical
  to main's set; `fpfold_check.py` clean (regen's own check); the 3DS object
  of `recomp_fblocks_00.c` carries `-frounding-math` (its DWARF producer
  line) and is the same size as without it. `tools/gates.sh` on the merged
  tree with the list, all OK with the usual last lines: g5600 (three
  engines = si.txt), g5600-fps60, fps60-replay, replay (5/5, 10/10 card
  EFF7BCEE, 26/26), replay-pf (78,000 lines), bot, warp-script, native-exits
  (movie1 5/5, recompiled == interpreter on 15,000 lines) and
  native-selftest (movie1 5/5, no mismatch; the shc and GAME2 self-test
  lines present). The whole runner built
  with `-frounding-math` (`EXTRA_CFLAGS=-frounding-math tools/gates.sh g5600
  replay`): the same 5,600 lines and replay results as the normal build.
  az-0001 on the gates' runner: 53/53. Internal branches taken per field
  (host): az-0001 21,356, play3b 17,991 (2,648 function entries), attract1
  18,219, movie1 12,777.
- *The final tree* (the base tree with the sound clipping fix merged
  in, which changes only the `ex` column) ran it all again against main's new
  references: g5600 (ex EF149412, three engines = si.txt), g5600-fps60 (ex
  FB2ACF0C), fps60-replay, replay (5/5, 10/10 card EFF7BCEE, 26/26),
  replay-pf (ex 5FD4AF59), bot, warp-script, native-exits, native-selftest, the
  `-frounding-math` runner (g5600 and replay, its 5,600 lines equal to the
  normal runner's), az-0001 53/53, and play3b with `SA_NO_FUNCS=1` (10/10,
  0 function entries): all OK.
- *3DS images* (the final tree): play 49,753 KiB (14,756 KiB spare under
  0x04000000), data 49,918 KiB (14,592); both CIAs pass `ciainfo.py`. The bench image grows by
  772 KiB (49,016 to 49,788 KiB).

**Azahar** (bench builds of the base tree and the merged tree with the list,
play3b, per category avg fps, 1% low, full%):

| category | base | function tier |
|---|---|---|
| movie | 61.4, 18.5, 79.3% | 61.9 (+0.7%), 18.8, 83.1% |
| cutscene | 99.8, 51.2, 99.8% | 103.6 (+3.8%), 53.1, 99.8% |
| gameplay | 90.5, 43.2, 98.2% | 95.7 (+5.8%), 45.0, 99.7% |
| menu/loading | 84.7, 5.5, 92.9% | 87.2 (+3.0%), 5.6, 93.1% |
| saving | 253.2, 42.2, 99.4% | 259.1 (+2.3%), 42.8, 99.4% |
| all | 94.7, 18.2, 98.1% | 98.8 (+4.3%), 18.7, 98.7% |

SH-4 per field (perframe.py): Emerald Coast 9.67 -> 9.01 ms (-6.8%), the
Chaos 0 fight 12.72 -> 12.11 (-4.8%), the opening cutscene 9.31 -> 8.78
(-5.7%), the Tails cutscene 9.34 -> 9.07 (-2.9%). movie1: movie 63.1, 43.4,
80.2% -> 63.5 (+0.7%), 44.8, 84.5%; cutscene 87.6 -> 90.9 (+3.7%), 1% low
50.2 -> 52.0; gameplay (the Speed Highway demo) 84.7, 58.4, 98.7% -> 91.0
(+7.4%), 63.0, 100%; menu/loading 78.1 -> 79.3; all 73.3 -> 75.0 (+2.3%).
Every replay checkpoint matched (10/10, 5/5). The gain is smaller than the
prototype's on the earlier tree (+7.5% gameplay) because main's natives now run part
of what the prototype's regions held (the list walks, model entries and mesh
loop), and the list is a third of the prototype's code, spread over three
profiles.

A larger budget, measured once (`--budget-kb 1400`: 122 functions, 2,042
members, 1,251 KiB of ARM; 75.7 / 76.5 / 78.1% of the internal branches),
play3b against the same base: gameplay 96.3 (+6.4%), 1% low 45.2;
cutscene 104.1 (+4.3%); menu/loading +3.2%; saving +3.7%; all 99.2
(+4.8%); `perf:` linfree minimum 11,070 KiB. Half a point more for 0.47 MB
more code (and as much less linear memory), measured where there is no
cache: the installed list stays at 900 KB until the New 3DS shows how the
code behaves in its real caches.

**Linear memory.** Every KB of image is a KB less linear memory (hwsys.c:
the linear heap is what the image, RAM and heap leave), and the textures
live there. play3b on the bench builds (min of the `perf:` lines' linfree,
no DSP firmware): base 12,438 KiB, function tier 11,542 KiB (-896), no
evictions; `free_for_textures` at start 27,041 -> 26,273 KiB. The play
build's memory log (hardware-test build of the merged tree, play3b replay
in Azahar with the DSP firmware, 10/10): minimum `linfree` (`linmin`)
11,362 KiB at field 16,706 (entering Emerald Coast), `texfail` 0, `evict` 0,
`tafail` 0, `tadrop` 0; textures peak at 12,766 KiB. That keeps the 10 MiB
target with 1.1 MiB to spare. (The prototype's 2.8 MB list would have
left about 9.1 MiB on this base.)

**Still open:** the warp bot's content in the profiles; the New 3DS check,
where the code meets a real cache (Azahar has none); a regeneration of the
list whenever the tables or the natives change (`tools/recomp/funcprof.sh`, then
`tools/regen_tables.sh`; since then `tools/recomp/funcprof.sh --fast` for the list
both sets share, and both sets regenerated after it).
