# Threaded tier and static code

The recompiler only translates blocks some trace saw, so content nobody
played ran interpreted (5-10 times slower on the 3DS). Static discovery
(`tools/recomp/sh4static.py`, docs/COVERAGE.md) finds about 1.9 M more
instructions on the disc: the rest of 1ST_READ, every stage, field, boss,
subgame, menu, Chao and event overlay. At v2's 77-152 bytes of ARM code per
guest instruction that would be 150-290 MB; the 3DS has room for about
20 MB more. So the generator has a second, compact tier.

**Tiers.** With `--v2`, a block whose trace count reaches `--hot-min`
(default 10,000; these blocks carry over 98.5% of executed instructions)
gets v2 code as before (FPU-mode copies, pieces); every other traced block
and every static record gets threaded code. `--hot-min 0` makes every traced
block v2 again (the generator before this tier, byte for byte), and
`--all-threaded` makes everything threaded (a test of the tier). The tier of
a block follows the hottest chain that reaches it, and a chain's count for
the tier is its entry's trace count plus the counts of the chains that fall
through into it: the tracer counts an entry only when it is jumped to (or
every 128 bytes of straight-line code), and with `--min-count 1` a chain
stops at every traced entry, so the code after a not-taken branch of a hot
loop often starts a chain whose entry the tracer saw a handful of times.
Without that inflow, play3b ran 1.70 G of its 32.0 G instructions (5.3%,
252 M block runs) in threaded code on the host and took 18-23% more CPU
time than the all-v2 tables; the busiest such block, `8C03FFB6`, has a
trace count of 4 and runs 1.4 M times. FPU-mode copies and pieces still
follow the entry's own count, so the C of every v2 block is identical to a
plain v2 regeneration of the same traces (checked: 22,574 of 22,574
functions on eight traces).

**Tier rules (the fast set).** `--tier-rules FILE` (`sh4recomp.py` and
`tools/regen_tables.sh`; only with `--untimed` and an explicit `--out`, so the
exact set is never made with rules) gives v2 code to blocks the global count
leaves threaded. The file has two kinds of lines, and `cap <KB>` (optional)
stops the run before anything is written when what the rules promote is
estimated above that:

- a **count rule** `<group|*> <LO-HI|*> <min>`: the `--hot-min` arithmetic
  for one manifest group (a dynamic trace's group column; the file name
  without `.satb` for a trace without a row; `*` for all traces) and one
  physical address range (`pc & 0x1FFFFFFF`, so the 0x0C9 and 0x8C9 mirrors
  of overlay code are one range). The generator keeps each entry's count per
  group and the inflow per group beside the global ones, and checks on every
  chain that the groups add up to the global count. A traced block that
  starts in the range gets v2 code when a chain reaching it has `min` in the
  group's traces. `* * 40000` is exactly `--hot-min 40000`; a rule that
  names a group no dynamic trace of the run has stops the run.
- a **pin** `pin <PC> <HASH> <BYTES>`: exactly one block, by the key a table
  row holds (pc, hash, bytes), traced or static, with the FPU-mode copy. A
  PC alone would not do: in overlay space a PC has about three threaded rows,
  the stages' different code at one address. A pin whose key this
  generation does not have is counted, not an error (a new trace moves block
  boundaries); a line that cannot name a block in main RAM (a PC or hash not
  eight hex digits, an odd PC, odd or zero bytes) stops the run, as does a
  range end that is not eight hex digits in main RAM. For a static pin the
  generator chains the static record that holds its PC before the size
  estimate, exactly as the admission of static
  records would, and adds only the pinned block; no range can promote static
  code, which nothing ever ran.

Three guards keep a block a rule would promote threaded, each counted: a
block v2 by its count starts at the same PC (in 1ST_READ and the libraries
any such block; elsewhere one that agrees on the shorter one's bytes), since
a second v2 row there would shadow one block or the other and takes a link
target away; the v2 generator cannot make the block (a block v2 by count
would stop the run there); the v2 block would need a rounding barrier (a
constant FPU operation: no set made with rules ships the first one). A rule
changes which function a table row names, never the row (the pc, hash and
bytes), so a function-tier list, the nolink list and a pin list stay valid
across a rules change, as long as the size budget still admits every static
group (promoted code is larger, and a dropped group drops rows: the group
table's `in` column is the check). Not a guard, but counted and named: a
promoted block that stands in front of a longer threaded block at its PC
with the same first bytes (the lookup takes v2 rows first, so the longer
one no longer runs from there; speed only). A count rule keeps the entry's
own `--fpu-spec-min` test for the FPU-mode copy, and the report counts the
promoted blocks that
have FPU code and no copy. With rules no block outside 1ST_READ and the
libraries is a link target, and a promoted static block is none (the links
pass sees traced blocks only, as without rules): design/fast-generated-set.md
"Tier rules". The run prints `tier rules:` lines (per rule the units,
instructions and v2 estimate; the pins found and not found; what the guards
held back; the link targets by region and those refused; the handlers the
promoted blocks bring into v2 code) and writes `recomp_rulecounts.txt` next
to `recomp_tiers.txt`: every traced block below `--hot-min` and every
promoted static block by its key, with its tier, rule, guard and per-group
counts; and `recomp_pins.txt`, one line per pin with what became of it
(v2 traced or static, v2 by its count anyway, held by which guard, or absent
from this generation). The call-link table filling up stops a run with
rules (nothing written). `regen_tables.sh --install` with rules runs
`tools/recomp/fpfold_check.py` on every v2 block file before it installs,
and a folded rounding-dependent operation in a block the rules promoted
stops it (the build compiles the block files without `-frounding-math`).
Without the option nothing changes: the same files, byte for byte, and the
same lines. A file of comments only, `* * 40000`, and `* * 40000` with
`--hot-min 4000000000` also give the installed set byte for byte, but only
because with the installed traces no exit links to a candidate outside the
link regions: with other traces the region rule alone can change the set's
links (never its tiers).

**Threaded code.** Same block boundaries, hashes and table entries as v2, so
either tier can serve any block; only the function differs:

- every instruction is one call to a shared routine specialised on its
  opcode, `Sh4 *k_XXXX(Sh4 *c) { op_name(c, 0xXXXX); return c; }`, in the
  generated library `source/recomp/recomp_klib.c`. Returning `c` keeps it
  in r0 from call to call, so a register op costs a single `bl`. Guest
  registers stay in `c->r`, so exits write nothing back. An opcode that
  only static blocks use, fewer than `--klib-min` (4) times, gets no
  routine and calls `kx(c, op)`, the interpreter's own handler;
- the code is position-independent. While a block runs, `c->pc` holds its
  entry PC (the dispatcher and every chained exit set it before the call,
  and no body instruction writes it), so PC-relative loads and `mova`
  (`kpc`), branch targets (read from the branch opcode in RAM, which the
  block's hash covers) and return addresses come from the entry PC and the
  instruction's index. The C of a block then depends only on its code
  bytes, and identical code at several addresses (pieces that overlap,
  0x0C/0x8C mirrors, and above all the event overlays' copies of the same
  library code) shares one function `T_<hash>`, with a table entry per
  address;
- a routine whose handler may set `irq_dirty` returns `c` with bit 0 set
  when it did (`THR_TAG`), so the block tests the returned register. After
  a store (the flag can then only come from a hardware register) the block
  leaves for the next instruction and the dispatcher takes the interrupt,
  which is what v2 does after a templated store that hit hardware
  (`cx_irqx`). After an SR write or a store-queue flush it does what v2's
  in-block check does (`cx_irqt`: take a pending interrupt, leave only if
  one was taken). A delay slot is not tested (the interpreter checks after
  the branch), and every exit helper clears the bit;
- every terminator is a tail call of an exit helper in
  `source/core/recomp_thr.c` (`cx_cut`, `cx_bt`, `cx_bra`, `cx_bsr`,
  `cx_rts`, ...) that sets pc, runs the idle-loop check where the
  interpreter's handler does, charges the slice and chains like
  `RECOMP_NEXT`. GCC forces these tail calls (`musttail` across different
  signatures); clang does not allow that and makes them as sibling calls at
  -O2, so on the host they rely on the optimiser (checked in the
  disassembly). Branches whose delay slot touches PR or the jump register
  keep the explicit order of the interpreter's handler.

The handlers run in the interpreter's order with the interpreter's code, so
the tier is exact by construction. Threaded files carry `SH4THR_ABI` next
to `SH4GEN_ABI`; `recomp_thr.h` refuses files generated for other helpers
(`RECOMP_THR_ABI`, `THR_ABI` in `sh4recomp.py`).

**Static records.** Count-0 records (`static_<group>.satb`, groups and
priorities from `build/trace/manifest.csv` via `--manifest`): they never
change the chains of traced blocks (their leaders are not in the chain
rules' set), are skipped where a traced block already starts with the same
bytes, end at the next leader of either kind or at the start of any
generated traced block (basic-block granularity, no overlap, and no longer
static variant that would be tried before a hot block), get no pieces,
FPU-mode copies or regions, and ignore `--min-count`. `--budget-kb N` adds
static groups in priority order (within a group in record order, which
static discovery sorts by call-graph distance from traced code) while the estimated
ARM size of the whole generated set stays within N, and prints where it
stopped. The generator writes `build/recomp_groups.txt` (per group:
records, blocks, instructions, estimated KB, in / partial / dropped) and
`build/recomp_tiers.txt` (every block's tier, kind, count, group) for the
per-tier size sums.

**Size model** (`EST_*` in `sh4recomp.py`, fit to devkitARM objects of the
Makefile's -O3): a threaded function costs -8.2 bytes + 24.1 per exit + 4.0
per library call + 12.0 per `kx`/`kpc` call + 20.0 per store test + 36.1 per
SR-write test, plus 16 bytes of table entry per block (the only cost of a
block whose code another block already has); a library routine 95 bytes;
v2 0.757 bytes per byte of function body; the directory 1 MiB.

**Run time** (`recomp.c`). The table is sorted by main-RAM offset, then PC,
then v2 before threaded, then longest first, and the generated rodata
`g_recomp_dir` holds for every 64-byte stretch of main RAM the index of its
first block (1 MiB). A lookup binary-searches its stretch (the busiest, the
event overlays' entry, holds about 1,100 blocks of 207 overlays) and scans
the PC's variants, which are contiguous; the first whose bytes match wins,
so a hot chain's v2 block or pieces are not shadowed by a cold chain's
longer threaded block over the same bytes. Nothing is built at start-up;
the only allocation is 4 bytes of verdict per block (epoch << 1 | result).
Only the variant that matches has its bytes watched for stores (a lookup
that finds none watches the PC's first word): watching every variant tried,
as before, also watched whatever data the current overlay keeps where other
overlays' static variants have code, and each store there emptied the front
cache. A cached rejection of unwatched bytes can only go stale towards a
missed match (interpreted, exact); every variant covers its PC's chunk, so
code loaded at the PC still bumps all their epochs. `recomp_lookup_fit` (the
cached block does not fit what is left of the slice; about 650 calls per
frame in play3b) starts its scan at the variant the front-cache slot holds
(`g_front_bi`, the table index next to each slot) instead of searching the
directory: every variant before it was rejected when the slot was filled,
and no watched store came since (it would have emptied the slot), so their
verdicts stand and the result is the full scan's.

**Library policy (`--klib-min K`).** Every opcode a traced threaded block
uses gets its routine; a static-only opcode needs K uses. Estimated total of
the full set below for K = 1 / 2 / 4 / 8 / 16 / 64 / never: 37,364 /
37,187 / 37,077 / 37,033 / 37,028 / 37,038 / 37,040 KB (library 16,506 /
14,422 / 12,950 / 12,122 / 11,770 / 11,670 / 11,667 routines; 0 / 2,084 /
5,518 / 9,694 / 13,275 / 15,680 / 15,979 calls through `kx`). K = 4 is
within 0.15% of the smallest set with a third of the `kx` calls of K = 16,
so it stays the default.

**The whole game: every trace (the installed set).** `tools/regen_tables.sh`
takes the five traces above, `attract.satb`, the coverage work's six warp-bot traces
(one per character, merged from 20 interpreter runs of the warp bot over
264 targets: 173,437 records, 119,782 of them not in the base traces), the
warp-bot prototype's two (Knuckles Red Mountain 2, Big Ice Cap 3:
`rm_k.satb`, `ic_b.satb`) and the coverage work's eight static groups (231,446 count-0
records), all in `build/trace`, with the groups and priorities of
`build/trace/manifest.csv` (`--cov DIR` takes the manifest and those traces
from a coverage folder's `traces/` instead, docs/COVERAGE.md). It prints the
command it runs:

    python tools/recomp/sh4recomp.py build/trace/boot_ss.satb build/trace/start40_5600.satb \
        build/trace/start40_9000b.satb build/trace/play1.satb build/trace/play3.satb \
        build/trace/attract.satb build/trace/warp_sonic.satb build/trace/warp_tails.satb \
        build/trace/warp_knuckles.satb build/trace/warp_amy.satb build/trace/warp_gamma.satb \
        build/trace/warp_big.satb build/trace/rm_k.satb build/trace/ic_b.satb \
        build/trace/static_*.satb \
        --min-count 1 --v2 --pieces 8 --piece-min 5000000 --hot-min 40000 \
        --fpu-spec-min 2000 --budget-kb 45000 --out build/regen \
        --report-dir build/regen.report --manifest build/trace/manifest.csv

(about 40 seconds to 2 minutes; `tools/regen_tables.sh --out DIR`
reproduces the installed `source/recomp` byte for byte, and `--install .`
installs a new set). The warp traces' counts are sums over long runs, so with
`--hot-min 10000` 45,159 blocks would be v2 (35.9 MB estimated) and no
static group would fit; 20,000 keeps only main, stages and part of the
fields, 30,000 drops part of the events, 40,000 is the lowest that keeps
every group (estimate 44,195 of 45,000 KB; 50,000: 42,813; 100,000:
38,860). 388,433 blocks at 208,526 PCs: 28,819 v2 (14,278 entries, 7,797
fall-through blocks, 6,744 pieces), 126,681 threaded traced blocks and
232,933 static ones, 154,914 threaded functions and 14,247 library
routines. The 28,819 v2 functions are identical to a plain v2 regeneration
of the same traces, the 155,500 traced blocks keep their boundaries and
hashes, and all of them as v2 would be 115.8 MB.

| devkitARM -O3, bench build (`arm-none-eabi-size`, `nm`) | KiB |
|---|---|
| v2 blocks (28,819) | 22,303 |
| threaded functions of traced blocks (79,344) | 7,727 |
| threaded functions only static blocks use (75,570) | 5,686 |
| library (14,272 routines) and exit helpers | 1,310 |
| block table (388,433 x 16 bytes) | 6,069 |
| block directory | 1,024 |
| generated code and data, total | 44,121 (estimate 44,195) |
| program image (text + data + bss) | 65,166 (play build 65,132) |
| the same after merging main's movie work and idle skip | 65,335 (play 65,300) |
| the same with the emulated RAM in the heap, not .bss (below) | 49,040 (play 49,005) |

**Two limits on the 3DS.** The first is the code region. The 3DS maps text,
rodata, data and bss from 0x00100000 into a region that ends at 0x04000000,
at most 0x03F00000 bytes = 64,512 KiB (3dbrew, with `SpecialMemoryArrange`
false as in `cia/sarecomp3ds.rsf`; the IPC buffer mapping area starts at
0x04000000; Citra uses the same constants). The 65,335 KiB image above,
with the 16 MiB emulated RAM in .bss, ended at 0x040C5618 in the play CIA's
exheader, about 790 KiB into the IPC area. It was never booted (the largest
image that ran in Azahar was 58,988 KiB), and Azahar's high-level kernel
might well have accepted what a console refuses. So on the 3DS the RAM is
no longer .bss: `mem.h` compiles in its address, 0x08000000
(`OS_HEAP_AREA_BEGIN`, `MEM_RAM_ADDR_3DS`), and `__system_allocateHeaps`
(`hwsys.c`) allocates the RAM plus `SA_HEAP_MB` there in one block, the RAM
first and newlib's heap after it. Generated code is unchanged; a RAM access
now adds the constant as an ARM immediate (`bic`, `add #0x8000000`, load or
store) where it loaded the array's address from a literal pool (`ldr`,
`bic`, register-offset load or store): the same instruction count, one data
load less, and 39 KiB less text. The play image is 49,005 KiB (bench 49,040), its bss ends
at 0x030DB620, 15,504 KiB below the end of the region. Every 3DS link
checks it: `source/platform/3ds/image_limit.ld` (an `ASSERT` added to
devkitARM's `3dsx.ld` through the Makefile's `LDFLAGS`) fails the link when
the end of bss, rounded to a page, passes 0x04000000, and
`tools/packaging/ciainfo.py` (which `tools/packaging/build_cia.sh` runs last) prints the region
from a CIA's exheader and exits with an error past it. `boot.txt` logs
`image_end` on the `sys: memtype` line and the RAM's share of the heap
allocation as `ram` on the `sys: heap` line.

The second is the commit limit (124 MB mode: 126,976 KiB = image + the
heap allocation, 16,384 KiB RAM + 22,528 KiB newlib heap, + linear memory).
Moving the RAM changes nothing there (16 MiB less image, 16 MiB more heap):
linear memory 39,056 KiB for the play build (92 KiB less than before: the
fit scan's 128 KiB `g_front_bi`, see "Run time", is bss), so play3's peak linear use
(26,571 KiB) leaves 12,485 KiB free (computed, not yet logged in Azahar;
target 10 MiB). That is now the limit that binds: image + RAM at most about
67,600 KiB (target 66,000) keeps the 10 MiB, which is where
`--budget-kb 45000` comes from; the code region would allow about 15 MiB
more. The figures before this change (65,335 KiB "target 66,000, hard
limit 67,600") were this commit arithmetic only. The heap also gets 1,517
KiB of block verdicts (was 684 KiB of index and per-block arrays). The Old
3DS 80 MB mode would need its own small tables. No such build is shipped:
the only recipe (`tools/recomp/sh4recomp.py <traces> --min-count 1000 --v2`) is a manual one that
overwrites the New 3DS tables in `source/recomp`, and an Old 3DS refuses
the New 3DS image at start.

(The images are smaller than above. The builds with the hand-written layout,
[Hand-written code: flags and layout](hand-written-layout.md), end at 0x02E31810 (play, 46,278 KiB),
0x02EA3E20 (hardware test, 46,735 KiB), 0x023FC518 (fast play, 35,825 KiB)
and 0x02488DB8 (fast hardware test, 36,387 KiB): 17.4 to 28.0 MiB below the
code-region limit. The fast builds (the two apps) are smaller because the untimed set has
no pieces and no store exits. Every KiB less image is a KiB more linear
memory; a run's `sys: budget` line has the real split.)

Checked with these tables (host): the 5,600-frame state lines identical for
the interpreter, recompiled code and recompiled code with the sound thread
and equal to the reference of that time (`state 5599 02255704 12015987 B63DA59D pc
8C65510C ta 45AA7EEC ex F64D216C`; later sound changes moved only the `ex`
column, TESTING.md has the current line); play3b 10/10, movie1 5/5, attract1
26/26 with its 78,000 per-frame state lines identical to the interpreter's;
the coverage work's warp bot to Red Mountain 5,2,3 and Ice Cap 8,3,7 identical to the
interpreter per frame; all 20 of the coverage work's coverage runs (`COV/runs.csv`,
264 targets, 652,207 frames) rerun recompiled with the trace runs'
environment are identical per frame to their interpreter state logs
(`COV/fitcheck/fit_runs_check.py`). Interpreted share (`insns - rins` of the
frame log): play3b 0.131% (the 35,150-block tables) / 0.108% (main's
52,254) → 0.072%, movie1 0.588% / 0.121% → 0.099%, attract1 1.141% /
0.118% → 0.090%; the coverage work's 263 bot windows 0.070% over their 378 G
instructions, at most 0.109% (level 29 act 5 as Knuckles and as Sonic),
where main's tables averaged 1.00% and reached 9.02%
(`COV/share.csv`). After merging main (warp bot, movie work, idle skip)
the 5,600-frame gate, play3b, movie1 and attract1 per frame pass again with
the same tables; `insns - rins` then also counts the instructions the idle
skip skips (0.16% of play3b, 3.62% of movie1, 2.63% of attract1), and
without them the interpreted share is 0.072%, 0.107% and 0.097%. With the RAM out of .bss, the
fit scan from the cached variant and the generator reading `sh4_optable.h`
(regeneration byte for byte identical to the installed set), all of it
passes again on the host: the 5,600-frame gate (all three == the
reference), play3b 10/10, movie1 5/5, attract1 26/26 and per frame == the
interpreter, and the coverage work's warp bot 5,2,3 (12,086 frames) and 8,3,7 (11,145)
per frame == the interpreter; the code checks (`verifies`, `rejects`) are
the same numbers as before the fit change.

Host speed (play3b, both builds run side by side, process CPU time; the
machine was shared, so only the ratio means anything): the new runtime with
main's own 52,254 all-v2 tables costs nothing (23.1 against 23.4 s, 35.6
against 36.5 s); the first full set cost 14-23% more CPU, the fall-through
inflow brought that to 15-16% and the v2-first order with matching-only
watching to 13% (43.3 against 38.3 s, 52.1 against 46.0 s, base traces and
static records, `--hot-min 10000`). The final set on a quiet machine:
23.7 against 20.9 s of CPU, 24.8 against 21.7 s of wall time (+14%; the
52,254-block tables' reference was 21.9 s), loading scenes 0.66 against
0.61 ms per frame, gameplay 0.92 against 0.80. What is left: threaded code
still runs 0.54% of play3b's instructions (174 M of 32.0 G in 19.7 M block
runs; the busiest, a 4-instruction loop at `8C0565F2` with a trace count of
1,484 and the static block before it, 12.6 M), and the lookups: 13.7 M slow
lookups of the 6 MB table and 1.5 MB verdict array (15.0 M with main's
tables, which fit the cache far better) and 20.7 M calls of
`recomp_lookup_fit` (10.8 M); in `rdtsc` timing of a scratch build the
lookups are 6-7% of the run with either table. Not within 3% of the all-v2
tables yet; ideas: counts from a recompiled run's trace instead of entry
counts, a hash index of PCs in rodata instead of the directory's binary
search, a larger or 2-way front cache, pieces only where a slice end
actually lands. With `recomp_lookup_fit` starting at the cached variant
(see "Run time"), play3b side by side on a quiet machine, wall time, three
pairs each: 21.08 s against 21.59 s for the same tables without it (-2.4%),
and 20.55 s against 18.16 s for the base tree with its 52,254 all-v2 tables
(+13.2%; +15.6% before, by the same ratio). `rdtsc` in a scratch build of
it (80.3 G cycles in all): slow lookups 4.7% of the run at 273 cycles each
(the directory's binary search 91, over 4.0 entries on average; the variant
scan 77, 1.06 variants; native lookups 44), `recomp_lookup_fit` 1.1% (43
cycles; 97% of its 20.7 M calls start at the cached variant). On the host
the rest of the gap is not the lookups (a hash index could save about the
binary search, under 1%); most likely it is the tables themselves (blocks
that were v2 in main's set run threaded here below `--hot-min 40000`, the
174 M instructions above), not measured further. Not measured on the 3DS: before any 3DS
hand-off, an Azahar A/B of main's tables against this set on play3b (and
attract1) has to compare the `bench:` frame times, `sys: budget`, the
`mem:` lines' `linfree`/`heapfree` and the eviction count; a hash index
of PCs in rodata for the slow lookup is the next step if the lookups show
there.

**First full set (static discovery, no warp-bot trace yet), used for the
measurements below.** With the five traces above, `attract.satb`, `rm_k`,
`ic_b` and the eight static groups:

    python tools/recomp/sh4recomp.py build/trace/boot_ss.satb build/trace/start40_5600.satb \
        build/trace/start40_9000b.satb build/trace/play1.satb build/trace/play3.satb \
        build/trace/attract.satb build/trace/rm_k.satb build/trace/ic_b.satb \
        build/trace/static_*.satb --min-count 1 --v2 --pieces 8 --piece-min 5000000 \
        --manifest build/trace/manifest.csv --budget-kb 45000

(55 s on the host; this set predates the fall-through inflow of the tier
and the v2-first order of the table). 373,710 blocks: 21,606 v2 (count >= 10,000: 11,243 entries, 6,894
fall-through blocks, 3,469 pieces), 61,629 threaded traced blocks and
290,475 static ones, in 146,396 threaded functions; the 123,063 static
blocks of the event overlays need only 3.3 MB because most of them share
their function with another overlay's copy. Every group fits (estimate
37,077 of 45,000 KB). The 21,606 v2 functions are identical to a plain v2
regeneration of the same traces (`--hot-min 0`, no static records), and the
83,235 traced blocks have the same boundaries and hashes with or without the
static records. All of them as v2 would have been 61.5 MB.

| devkitARM -O3, bench build | KiB |
|---|---|
| v2 blocks (21,606) | 16,529 |
| threaded functions of traced blocks (42,463) | 4,054 |
| threaded functions only static blocks use (103,933) | 7,956 |
| library (12,974 routines) and exit helpers | 1,202 |
| block table (373,710 x 16 bytes) | 5,839 |
| block directory | 1,024 |
| generated code and data, total | 36,606 (estimate 37,077) |
| program image (text + data + bss) | 57,648 |

The estimate per static group is 0.7-2.1% above the compiled size (main
3,423 / 3,376 KiB, stages 2,733 / 2,707, fields 721 / 714, bosses
1,118 / 1,104, subgames 253 / 251, menus 193 / 191, Chao 821 / 804, events
3,371 / 3,348). Image: 46,308 KiB with the 35,150 blocks of the first five
traces, 58,717 with the 52,254 all-v2 blocks of the attract regeneration,
57,648 with all 373,710 (the bottom-screen merge included): every block
below 10,000 runs is threaded now, so the whole game takes 1 MiB less than
the attract tables did. For this set (124 MB mode: commit limit 126,976 KiB =
image + the 22,528 KiB heap + linear memory): linear memory 46,800 KiB, so
play3's peak linear use (26,571 KiB) leaves 20,229 KiB free (computed, not
yet logged in Azahar; target 10 MiB). The heap gets 1,460 KiB of block
verdicts (was 684 KiB of index and per-block arrays).

Checked with the first set (host): the 5,600-frame state lines identical for
the interpreter, recompiled code and recompiled code with the sound thread
and equal to the reference of that time (`state 5599 02255704 12015987 B63DA59D pc
8C65510C ta 45AA7EEC ex F64D216C`; today's `ex` is 587D9E50); play3b 10/10, movie1 5/5, attract1
26/26 with its 78,000 per-frame state lines identical to the interpreter's;
the coverage work's warp bot to Red Mountain 5,2,3 and Ice Cap 8,3,7 (2,000 bot frames)
identical to the interpreter per frame; the prototype bot's six windows
below identical per frame to the runs with today's tables. Interpreted
share (`insns - rins` of the frame log): play3b 0.131% → 0.073% (main's
52,254-block tables: 0.108%), movie1 0.588% → 0.099% (0.121%), attract1
1.141% → 0.091% (0.118%); the warp windows below 0.07-0.08%.

Lookups with the first set's 373,710 blocks (up to 181 variants at one PC, `0x0CB80020` in
the event overlays; 1,093 blocks in the busiest 64-byte stretch): play3b
442 slow lookups per frame (main's tables 470), 122,896 code checks and
69,781 rejects in 31,835 frames (38,262 and 4,414): about 2 rejected
variants per frame, each a hash of one block's bytes. Content that ran
interpreted now looks up less often (Red Mountain 721 → 371 per frame, Windy
Valley 560 → 369, prototype bot runs against today's tables).

**Hold-out: content nobody played, from static discovery alone.** Tables
from the five traces, `attract.satb` and the static groups only (no
warp-bot trace: 372,782 blocks), against today's 35,150-block tables, on
the warp bot's windows (the cov_warp prototype's inputs, recompiled; share
of the window's executed instructions that ran interpreted):

| `SA_WARP` (level, act, character) | Today | Static discovery only | Final set |
|---|---|---|---|
| Windy Valley 2,2 as Tails (2,2,2), 1,000 bot frames | 10.11% | 0.070% | 0.067% |
| Red Mountain 5,2 as Knuckles (5,2,3), 2,000 | 4.74% | 0.078% | 0.073% |
| Final Egg 10,2 as Gamma (10,2,6), 1,000 | 2.26% | 0.072% | 0.067% |
| Ice Cap 8,3 as Big (8,3,7), 2,000 | 1.30% | 0.077% | 0.075% |
| Hot Shelter 12,0 as Big (12,0,7), 1,000 | 0.59% | 0.074% | 0.071% |
| Twinkle Park 3,1 as Amy (3,1,5), 1,000 | 0.55% | 0.072% | 0.068% |

That is the residual of tables that traced those windows (0.08% on Red
Mountain and Ice Cap with `rm_k`/`ic_b` in; the final set has the coverage work's warp
traces too). The per-frame state lines of all six runs are identical with
all three tables. the coverage work's own hold-out (docs/COVERAGE.md): of the 325,264
instructions the warp traces execute that the base traces lack, 99.983%
are in static blocks. What the residual is (the
full set's tables, `SA_INTERP_DUMP` over a whole run of the coverage work's bot to Red
Mountain 5,2,3 with 2,000 bot frames: boot, story start, warp and window,
`tools/recomp/interp_report.py`, 0.079% of 16.9 G instructions): 81.3%
`budget` (a matching block did not fit what was left of the slice), 8.2%
`slice-start` (the next slice starts inside that block), 6.6% `mid-block`
and 3.5% `mid-irqexit` (after a block left early), 0.2% `variant-untraced`
and 0.2% HLE; nothing `never` seen. The time-slice boundaries, not missing
code: pieces for the busiest of those blocks would take most of it.

**Regenerating as traces arrive.** `tools/regen_tables.sh` runs the final
set's command with every trace there is: the base traces and
`attract.satb` of `build/trace`, every warp-bot trace
`build/trace/manifest.csv` lists (kind other than `static`), the
prototype's two (`build/trace/rm_k.satb`, `build/trace/ic_b.satb`), and the
static groups (`build/trace/static_*.satb`), with `--budget-kb 45000` (the
commit-limit target of 66,000 KiB for image + emulated RAM, see "Two limits
on the 3DS", minus about 21,300 KiB that is not generated code: 4,918 KiB
of image and the 16,384 KiB RAM), `--hot-min 40000` and `--fpu-spec-min
2000`. A set that would pass the code region fails the 3DS link
(`image_limit.ld`) rather than reaching a console. The generator reads the
opcode patterns `g_pats` from `source/core/sh4_optable.h` (sh4.c before
the base tree; `tools/recomp/sh4static.py` likewise); with that, the script
reproduces the installed set byte for byte (checked: `diff -rq` of its
`--out` folder against `source/recomp` shows only `README.md` and
`arm7_static.inc`, which it does not make). It always runs this
repository's generator, writes only to `--out` (default `build/regen`;
`source/recomp` itself is refused) and prints the command first.
`--holdout` leaves out every warp-bot trace, `--install TREE` copies the
result into `TREE/source/recomp` (without the files' times, removing block
files the new set does not have), `--trace DIR` reads another trace folder
(a fresh checkout has no `build/trace`), `--cov DIR` takes the manifest, warp-bot,
prototype and static traces from a coverage folder's `traces/`
(docs/COVERAGE.md). More warp traces raise counts, so check the dropped
groups it prints and lower or raise `--hot-min`. After every regeneration
run the gates (`tools/gates.sh`) and the rounding check under "SH-4 FPU".
(This is the section `tools/regen_tables.sh`'s header calls "Regenerating the
tables".)

    tools/regen_tables.sh [--out DIR] [--install TREE] [--trace DIR] [--cov DIR]
                          [--budget-kb N] [--hot-min N] [--fpu-spec-min N] [--holdout]
                          [--funcs FILE | --no-funcs]
                          [--untimed [--slices [--links [--tskip] [--nolink FILE]]]]

**The two installed sets.** The numbers above are the set of the
threaded tier's merge; the function tier, address groups, register saves and
later regenerations changed the files since. The two sets (both game-derived,
never in git; the hash is the sha256 of the `sha256sum recomp_*.c` listing):
- `source/recomp`, the exact set, for the exact engine and every exact gate : `tools/regen_tables.sh --install .` (the function tier's list `build/trace/funcs.txt` is taken when it exists,
  [Function tier](function-tier.md));
- `source/recomp_fast`, the fast engine's untimed set (the two apps):
  `tools/regen_tables.sh --untimed --slices --links --tskip --nolink
  build/nolink_fast.txt --install . --trace <main checkout>/build/trace`
  (about 70 s). `--untimed` drops what fast mode does not need (store exits,
  pieces, most interrupt tests: `docs/design/fast-generated-set.md` sections 1-2);
  `--slices` keeps the slice accounting the fast runtime's budget yields need
  (stamp 515, `-DSA_FAST_SLICES`); `--links` and `--tskip` are the direct links (direct
  calls between v2 blocks, "Direct links" in `docs/design/fast-generated-set.md`);
  `build/nolink_fast.txt` (1,397 PCs) names the targets that must not be
  linked: 117 where a native answers the lookup, and 1,280 whose code differs
  when fast mode starts (movie and overlay code is not in RAM yet; function-tier
  entries and idle-skip heads the generator leaves out by itself). One such target in the set turns
  every link off at run time (`links_build` refuses); the boot log then lacks
  `links: 10041 targets verified and watched`. After a change of the natives,
  `fast_sync.def` or the tables, regenerate the fast set with an updated
  nolink list (recipe in `docs/design/fast-apps.md` "Direct links and `ta_defer`").
`./build.sh` reads the fast set's stamp and adds `-DSA_FAST_UNTIMED`,
`-DSA_FAST_SLICES`, `-DSA_FAST_LINKS` and `-DSA_FAST_CLINKS` itself (`SA_NO_LINKS=1` builds the
same set with the plain chain).
