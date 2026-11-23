# Native blocks

## The Ninja blocks (`source/core/natives/ninja_native.c`)

Hand-written C for the hottest guest loops, all in the Ninja library's
basic-model draw module (static 1ST_READ code). Each block covers one
function:

| Block | Function | Entry PCs |
|---|---|---|
| textured strip submit | writes every TA vertex of a model (type 3, from the vertex buffer and UVs); environment-mapped variant at `0x8C037A5C` | `0x8C037990`, `0x8C0379AC`, `0x8C0379E0`, `0x8C037A5C`, `0x8C037A6E`, `0x8C037ABA` |
| transform | XMTRX × point, near count, projection into the vertex buffer through the store queues | `0x8C037294`, `0x8C0372D8` |
| lighting | light vector into object space, then per normal a palette-LUT index into base colour and offset colour | `0x8C037350`, `0x8C0373D2`, `0x8C037436` |
| near-clip walker | for models with a near point: strips walked as triangles with out codes, strips re-emitted, mixed triangles sent to the clipper | `0x8C037CCC`, `0x8C037CFA`, `0x8C037D5A`, `0x8C037E5E`, `0x8C037E80` |
| triangle clipper | Sutherland-Hodgman against z = 1 in register bank 0, colours lerped in 8.8 fixed point (`dmuls.l`), 3 or 4 output vertices | `0x8C037EE0`, `0x8C037EF2`, `0x8C038004`, `0x8C0381C4`, `0x8C037FE0`, `0x8C03828E` |

`recomp_lookup_slow` asks `native_lookup` first, so a native block wins for
its PCs while its code bytes still hash to the recorded value (same epoch
cache and code watch as generated blocks). Rules that keep them bit-identical:

- The code is cut into segments between loop heads (function entry, strip
  head, one vertex or one pass of two points, last vertex, exit), each with
  a fixed SH-4 instruction count (or a count fixed by data known before the
  segment runs, such as near points or clamped indices). A segment runs only
  if its maximum fits in the slice; otherwise the block leaves at the
  segment's first PC with the exact SH-4 state, and smaller blocks or the
  interpreter finish the slice. The table cost is 1: if nothing fits, the
  block interprets one instruction.
- After every store-queue flush and slow store it leaves at the next
  instruction when an interrupt is pending or a store hit watched code. The
  transform and lighting loops instead check their whole batch up front: all
  outputs in main RAM and in no watched code line. Such stores can neither
  raise an interrupt nor touch code (and nothing inside a block marks a
  line), so those loops only leave at a loop head. If the check fails, they
  leave the pass to generated code. The walker and the clipper check the
  same way for their scratch areas (gbr+0x44..0x53, the clip records at
  0x8C8FFEC0..0x8C8FFFD7; the next line can be stage code).
- `ldc r0,sr` (the clipper's bank switches) goes through `sh4_set_sr`,
  which swaps the bank and sets `irq_dirty` only if the write clears BL
  or lowers IMASK (a bank switch does neither). The native segment still
  ends right after it; its exit chains on like generated code, and only
  when the flag is set does it return to the dispatcher, which checks
  interrupts before the next entry continues.
- Memory goes through the same `mem_*`/`g_sq`/`mem_sq_flush` paths in
  program order (stale store-queue words stay identical); main-RAM reads
  with no store in between may be deferred. Floats use the expressions of
  `sh4_ops.h` with `FCANON`. Data the code reads (UV scale, 0.5, 127.5,
  light vector, screen parameters, LUT) is read live.
- Guest quirks are kept: the transform divides w/z (not 1/z) for even points
  after the first, transforms and counts one point past an odd `nbPoint`,
  and reads one or two points ahead; lighting writes two entries when
  `nbPoint` <= 1; `ftrc` saturation and NaN give the same LUT index; the
  clipper treats z = 1 as neither in front nor behind and then emits stale
  output records, as the guest does.

The walker and the clipper write the opaque list straight to the TA, which
the state hash does not cover, so they were also checked with a scratch
build that hashes every byte reaching `ta_fifo_write` (plus bank 0,
MACH/MACL and the store queues at each write): identical to the
interpreter over 5,600 frames and to a no-native run over the replay.

Over the 27,000-frame play-session replay the five blocks run 28.1% of all
executed SH-4 instructions (submit alone: 11.5%, with transform and
lighting: 21.1%); over the 5,600-frame START-every-40 run, 31.1% (submit
alone: 14.6%). Before, the clip path was about 8% of executed instructions,
and most of the clipper ran in the interpreter (no generated block after
its first `ldc sr`). ARM instructions on the common path (fall-through
walk of the 3DS objects): the submit's vertex loop is about 90 per vertex
against 140 for the generated one. The transform is about 46 per point
against about 300, and the lighting about 29 per normal against about 256.
A walker triangle that continues a strip takes roughly 185 against about
570 in 7 chained blocks; in every case the TA parse is unchanged. The
generated versions are split into a block at every conditional skip, so
each pass chains 3 to 7 blocks, reloads FPU registers in each and calls
`mem_sq_flush`.
`-DNO_NATIVE_NINJA` leaves them out, `SA_NO_NATIVE=1` turns them off on the
host, and a `-DNATIVE_TEST_EXITS` build leaves at pseudo-random segment heads
and interrupt points to test the exit states (it must still verify).

**TA direct entry.** When a native block's `pref` would send a vertex to the
TA polygon FIFO (the queue's QACR names area 4, sub-address below
0x00800000), the block still writes the store-queue words but then calls
`ta_strip_vertex` (ta.c) instead of `mem_sq_flush`: no flush, area decode,
`ta_fifo_write` loop or parameter dispatch. It does exactly what
`ta_fifo_write` does with that one 32-byte parameter (byte count, `g_pbuf`,
strip, captures, z range) and returns 0 without touching anything when the
parser would not take it as a whole 32-byte vertex; the block then flushes
the normal way. Its inline case is a Gouraud, packed-colour, 32-bit-UV,
textured polygon in a list STARTRENDER draws (`g_vfast`, recomputed wherever
one of its inputs changes), whose `PvrVert` is the parameter's words 1-7 as
they are; a triangle that needs the capture array to grow goes to
`emit_tri`. Alpha-list vertices (written to RAM, DMA'd later) and all other
TA input keep the old path. ARM11 instructions per FIFO vertex on the
fall-through path (objdump): 264 from `mem_sq_flush` to the end of
`emit_tri`, 96-97 in `ta_strip_vertex`; with the submit loop's own work, 354
-> 180. Checked with a scratch harness that hashes, at every STARTRENDER and
TA_LIST_INIT, everything the renderer reads in the `PvrFrame` and every TA
parser static and capture context, plus the TA byte stream: identical to the
previous build over the play-session replay (15,079 renders), and the same
with `SA_TA_SLOW=1`. `SA_TA_SLOW=1` (host) keeps the old path for A/B
runs.

**Strips bound for a RAM list (`tx_ram_fused`).** A
quarter of the strip submit's calls write their strips not to the TA but
into a display list in main RAM (both QACRs name area 3; a channel-2 DMA
sends the list to the TA a field later): about 1,530 vertices a picture in
the yardstick's six acts, which ran one VERT segment and one `mem_sq_flush`
each. With `g_nj_draw` bit `NJD_TXRAM` (config `njdraw`, host
`SA_NJ_DRAW`; default on) the submit chooses its sink once per call at the
first strip head: the TA (`tx_fused`, as before), else a RAM list
(`tx_ram_ok`: both QACRs area 3, the colour and vertex-buffer windows and
the counter word as for the TA), else the segments. The RAM sink runs whole
plain strips (count 2 to 0x8000, the cost fits the slice, `r14` 32-byte
aligned inside the store-queue area, the output's lines in one mirror and
unwatched, the index and UV lists in main RAM) and writes each vertex's 8
words to `0x0C000000 | (r14 & 0x03FFFFE0)` as the flush would, in program
order: a vertex's reads come after the previous vertex's stores and before
its own (stores through a `may_alias` type), so an output over an input
reads what the segments read; the strip's last two vertices are copied for
the store queues before the counter's store; `mem_stores` moves by 2 + 8 n a
strip, as on the segments. The environment-mapped submit keeps its paths:
its segments read the 0.5 at `0x8C038F14` for every vertex, which a vertex
line over that word would change. ARM11 instructions a vertex (objdump of
the play app's object): 36 against 83 for the VERT segment plus 40 in
`mem_sq_flush`. Proof: `tests/run.sh njdraw` (the forged test: forged
states through the native with the bit off and on, everything compared at
every return and all 16 MB after; four planted faults found) and the host
self-check `SA_NJ_CHECK=1` (sampled runs against the interpreter from a
full snapshot, [TESTING.md](../TESTING.md)).

**The clip walk's all-in runs (`cw_run`).** The
near-clip walk (`nj_clip_walk`) emits each vertex of a strip by itself: the
CPU structure, the store queue, one `ta_strip_vertex`. With `g_nj_draw` bit
`NJD_CWRUN` (default on; `g_tx_fused = 0` turns it off too) a run of
consecutive all-in triangles, from a triangle head to a triangle head or the
strip's end, is one local loop whose vertices go into the fused strips'
buffer and stay pending. Where the walk closes the strip (a triangle with a
vertex out, the strip's end) its closing vertex is appended and the strip
goes to the TA whole (`ta_strips`; where it declines, one by one); before
any other triangle, at every exit and before the clipper the pending
vertices are sent one by one, and the store-queue halves then get the last
two. A run starts only where every vertex would have taken the TA's inline
path (TA direct, both QACRs area 4, `ta_strip_fast()`), with `r11` =
0xE0000000, `r7` = 0, `r14` aligned with a budget of two vertices or more
below the polygon FIFO's end, the colour and vertex windows in main RAM and
the window words gbr+68..87 outside the vertex window (a triangle's 1/z is
read before its store to gbr+80), and the index and UV spans in main RAM;
each triangle passes today's fit test before its first store. A vertex
parameter raises no interrupt and every read between an append and its send
is a main-RAM read, so the deferral is invisible to the guest; the TA gets
the same parameters in the same order. Proof: `tests/run.sh njcw` (the walk
and the clipper on forged states with the bit off and on, in the fused
draw's build; five planted faults found) and the self-check
`SA_NJ_CHECK=1` (sampled runs against the interpreter, the interpreter's
store-queue flushes recorded and compared with the run's vertices).

**The lighting clamp in integer (`lt_clamp_loop`).** The lighting's loop turns two palette positions a pass into
indices 0..255 and counts the guest's clamping moves (one instruction
each, part of the charge). The first pass decides on the float
(`lut_index`: four compares a pass, each a VFP compare whose flags go to
the ARM). With `g_nj_draw` bit `NJD_LTCLAMP` each position is converted
once (`ltclamp.h` `lt_cvt`: ARM's `vcvt.s32.f32` alone, which truncates,
saturates and gives 0 for a NaN), clamped in integer (`usat`) and a move
counted when the integer is outside 0..255. For every non-NaN float that is
`lut_index`'s index and move; a NaN gives the same index 0 but no move, so
the loop keeps the sum of its positions and, when that sum is not finite (a
NaN, an infinity or an overflow), counts the batch's moves again the old way
from the same normals. A batch takes this path only when its normals
overlap neither output and the two outputs do not overlap (RAM offsets):
nothing the batch stores can change what the recount reads, and the
registers the loop leaves (the last table words, the last normals) are read
back from where it stored or read them. ARM11 instructions a pass (objdump
of the play app's object): 48 with no flag transfer, against 58 with four.
The PC runs a model of the instruction, so the bit is off by default: at
the first native lookup a boot sample puts the edge floats (NaNs,
infinities, -1 and its neighbours, 255 to 257, +-2^31, the largest floats,
denormals) through the instruction itself against `lut_index` and logs
`nj clamp: N of N`; the clamp is used only in a session whose sample held.
Proof: `tests/run.sh ltclamp` (every float pattern in four host FPU modes,
and the sum's guard), `tests/run.sh njlt` (the lighting on forged states
with the bit off and on; NaNs, infinities, overflows, overlaps, both
rounding modes; two planted faults found) and the self-check
`SA_NJ_CHECK=1` (sampled batches against the interpreter).

**Game and library loops (`source/core/natives/game_native.c`).** A second table,
asked right after `native_lookup`, takes short loops outside the Ninja draw
path whose cost was mostly block dispatch (2-13 instructions per pass, one
to four generated blocks each): the Kamui render-done wait at `0x8C641F98`
(its idle callback is run inline when its code is `rts ; nop`, read live),
the per-object visibility loop at `0x8C09133E` (culled objects stay
native, including the sphere-test leaf at `0x8C09105A`, which is hashed as
a second range; a visible one leaves to the generated code), the recursive
subtree search at `0x8C056678` (it follows the PC on the real SH-4 stack
and leaves when a return goes outside its two call sites), the vertex
normal accumulation at `0x8C0565A4`, list and record searches at
`0x8C028C5E`, `0x8C028FA6`, `0x8C02901C`, `0x8C029B58`, `0x8C02D2EE`,
`0x8C64E6EE` and `0x8C664A3C`, the motion-key scan at `0x8C057C1C` and
binary search at `0x8C03FEC6`, the poll at `0x8C051794`, the byte fill at
`0x8C107E0E` and word copy at `0x8C652480` (runs of passes in plain RAM
become one `memset` or word loop), PRS decompression at `0x8C04C5E0` (byte
runs batched the same way), the lerp at `0x8C055E54` and the libm
polynomial at `0x8C10FAD4`. Same rules as above, plus one: every taken
backward branch calls `idle_check` with the registers in `*c`, because most
of these loops do not store and the idle detector is what ends the wait
loop's slices; only passes of loops that store on every pass skip it, as
the generated code does. `recomp_code_ok`'s epoch is the newest over every
256-byte chunk a hashed range touches, and its watch covers the range's
code words, so a store anywhere in the range is seen. Over the 27,000-frame
replay they run 8.3% of all SH-4 instructions (native share 11.5% ->
19.8%). `-DNO_NATIVE_GAME` leaves them out, `SA_NO_NATIVE=1` and
`-DNATIVE_TEST_EXITS` cover them too, and `SA_GAME_NATIVE_STATS=1` prints
instructions per block on the host.

**The collision world's searches with an index (`gn_cwa`, `gn_cwb`;
`cwindex`).** The two searches at `0x8C028FA6` and `0x8C02901C` belong to the
collision world routine `0x8C028EC2`, which matches the item array at
`0x8C754E34` (12-byte records: flags, key; count s16 at `0x8C754E30`) against
the linked list at `[0x8C02D548]` (next, -, key) once per step: loop 1 looks up
every item in the list (new ones go to two arrays on the stack), loop 2 looks up
every list node in the items (a node whose item is gone, flagged or the special
key at `0x8C73ED04` is taken out by a call of `0x8C02CF48`). Each search is a
walk, so the routine costs the product of the two sizes (Sky Deck act 3: 4% of
the console's time). The blocks now run each loop as a whole (entered where the
walks were, so no regenerated set is needed) and answer each search from an
index made once per run of the block: key -> the first list position (loop 1) or
the first item (loop 2) with that key, which is where the walk stops. The answer
leaves what the walk leaves: the found node or item, the compare registers, T,
the instruction count of the whole walk (`7q + 6` or `7L`; `8q + 4` or `8n`), and
the idle detector after the walk's backward branches (the first resets it, the
snapshots of every 4th pass never match because the walk's pointer moves, so only
the last snapshot stays and is computed). An indexed answer is used only when the
whole walk fits in the slice and its first backward branch resets the detector;
otherwise, and on entry in the middle of a walk, the walk runs. Inside a run no
other code runs and nothing else writes RAM: loop 2 stores nothing (it leaves at
the call), loop 1 only to its two arrays and `0x8C73ED04`, and a store into the
RAM span of the list's nodes (or outside main RAM) drops the index; the list head
is read before every search. The blocks hash `0x8C028F6A` +0x9A and `0x8C029010`
+0x6A. Exact in every engine (the charge is the walk's), so it is on everywhere:
`g_cwi_on` (3DS config `cwindex`, default 1; host `SA_CWI=0`) = 0 runs the old
walks. Host `SA_CWI_ORACLE=1` runs the old walk beside every indexed answer on a
copy of the CPU and compares every register, SR, the instruction count and the
idle detector (`cwi oracle:` line; `SA_GAME_NATIVE_STATS=1` adds `cwi loop N:`
lines with the index's counts).

**The list walks in closed form (`walkcf`).** The key searches
`gn_listc` (`0x8C02D2EE`) and `gn_liste` (`0x8C029B58`) walk a list (next at +0,
key at +8) node by node: per node a head of 3 instructions (the key, compared)
and a continue point of 3 (the link, tested, the backward branch with its
`idle_check`). A run of either native is one search, so it can be answered in
one pass: a plain host loop over the nodes with direct loads, then one write of
what the walk leaves (game_native.c `wcf_keylist`, `wcf_keytry`). Found at node
q the walk costs `6q + 3 - 3e`, at the list's end after L nodes `6L - 3e` (e = 1
when the run enters at the continue point, where the first node's key was
already compared by the code before it: on the installed sets every fresh
`gn_liste` search does); the key register, the pointer, T = 1, and the idle
detector after its m backward branches (`idle_after`, native_common.h, as `cwindex`'s index: the first
branch resets it, the snapshots of every 4th branch never match because the
pointer moves, only the last snapshot stays and is computed). The answer is
given only when the walk's switch bit is on, every node lies in main RAM inside
one mirror, the walk has at most `WCF_MAX` (4,096) backward branches, the whole
walk fits the slice, and the first backward branch resets the detector or there
is none; otherwise nothing has been written and the walk runs node by node from
its entry. The answer hands over where the node-by-node code goes on (a found
exit, a tail with its own slice test), so the chain, link and return tests see
what they saw. No entry PC, hashed range or set changes.

The proximity walk `g2_walk` (game_native2.c `wcf_walktry`, the second game
set's two loops over 24-byte records) is answered the same way from its two
continue points (`0x8C02D398`, `0x8C02D3E6`), where most of its runs enter
(the rest enter at the epilogue, which has no walk; the continue points hold 99%
of its instructions on the yardstick): the exact test returns there, and the
generated blocks of a loop's first record branch there. A record costs 4 (the link) and 6 (its head, the bound
compare), then 6, 11 or 16 more for the distance test that fails, or 16 and the
call of the exact test when all three pass. Its float state is not a formula:
the closed form runs the same float helpers on locals in the same order, so the
last record leaves `fr0`-`fr2` and `fr15` as the node-by-node walk does (which
of them are still raw included), in either rounding mode. Its heads (re-entries
after a slice end) and its epilogue make no attempt.

`g_walkcf_on` (walkcf.c; 3DS config `walkcf`, default 7, a bit per walk: 1
`gn_listc`, 2 `gn_liste`, 4 `g2_walk`; 8, the item search `gn_listd`, is not
built; host `SA_WALKCF=mask`) = 0 runs the walks node by node. The host's proof
(platform/host/walkcheck.c, docs/TESTING.md): `SA_WALK_ORACLE=1` runs the
interpreter on a copy of the CPU beside every answer, bounded by the slice as
`sh4_run` is, and compares the answer's PC and slice and then the whole CPU
struct (every register, the detector with all 22 snapshot words, the counters);
`SA_WALK_FUZZ=n` drives the natives themselves on forged lists (every entry,
every ending and length class, nodes outside main RAM, unaligned or in other
mirrors, cycles, every detector state, slices around the walk's cost; for `g2_walk` ties on every compare,
inexact sums, overflows, NaNs, infinities, denormals and signed zeros in the
records, the query and the bounds, each in both rounding modes) against the
interpreter; `SA_WALK_PLANT=k` plants a fault that both must report. The
forged test is the only check of the endings no recording reaches (no key
search ends at its list's end, no loop B run ends at its list's end) and of
the hand-over into the tails, which the oracle does not follow: after any
change to these three natives run the optional gate `walk-fuzz`
(`tools/gates.sh walk-fuzz`). The detector's closed form is verified on the PC
only, as `cwindex`'s is: the console's hashes do not hold the detector, nor the values
a walk leaves that the game overwrites before it reads them (T at the bound,
`fr15` before the epilogue restores it, a raw `fr2` after a failed third test).

**Memory-card wait (`gn_vmuwait`).** Every wrapper of a Katana backup
library call in 1ST_READ ends in the same loop, `while (status(port) ==
-1)`: `jsr @r14 ; mov.l @r13,r4 ; cmp/eq #-1,r0 ; bt` (13 copies, from
`0x8C010B42` to `0x8C053AD4`), with r14 = `0x8C603324` (pushes pr, calls
`0x8C647BE4`, which reads the port's busy flag at
`0x8C894078 + 128 * port + 4`). The library's Maple server clears the flag
between frames, so during
an in-game save ("NOW SAVING") the game spins in `0x8C011580` and
`0x8C0115BE` for whole frames: 21 instructions per pass, 3.3 M instructions
a frame (the session's file creation at the file screen does not wait
this way). The push of pr is a store, so `idle_check` never ends these
slices, and ending them early would not be exact anyway (the executed
instruction count is part of the CPU hash). What is exact: within a slice
nothing but the SH-4 writes RAM, and a busy pass only sets r0, r3, r4, pr
and T to the same values and rewrites the stack word below r15 with the
same return address. So when that word is plain RAM (no watched code) and
is neither the port word nor the flag, the block runs one pass the normal
way and then counts the passes that still fit in the slice (21
instructions and one store each) without running them; registers, memory,
executed-instruction count, store count and idle-detector state end as
after the interpreted passes, and the tail that does not fit runs in the
generated code, so the slice ends on the same instruction. The three code
ranges (loop, status call, leaf, each with its literal) are hashed;
`GameNativeBlock` has a third range for this. In the play3 replay's 421 full
save-wait frames it covers 3,308,869 of the 3,336,375 instructions a frame
(1.40 G over the session); host time per frame 3.13 ms (main) → 1.40 ms
(generated code only, the play3 trace) → 0.12 ms. 3DS estimate (objdump, ~1
cycle per ARM instruction in Azahar at 804 MHz): main's path is about 490
ARM instructions per pass (97 ms of SH-4 time per frame, measured: 9 fps);
the six chained generated blocks of a pass are 254 (12 per SH-4
instruction: about 50 ms a frame, 15-18 fps); with the block about 750 per
scanline (the block, one interpreted instruction and the partial pass at
the slice ends), 0.5 ms a frame, so these frames run at the frame limit.
The play3 replay (per-frame state, interpreter against recompiled +
threaded sound) stays identical over all 31,835 frames with 10/10
checkpoints and the card's end hash `EFF7BCEE`.

**Matrix functions (`source/core/natives/matrix_native.c`).** The Ninja matrix
library at `0x8C638E00-0x8C63A9FF` runs about 8% of all instructions over a
play session, in calls of 4-48 instructions (the object-tree walker calls
push, translate, rotate, scale and pop for every node). Native blocks cover
push/pop (`0x8C639BB0`/`0x8C639AD8`), load/store of XMTRX, translate,
rotate X/Y/Z/ZXY, scale, point and vector transforms, normalize, length,
signed square root, sin/cos, and the 4x4 inverse (`0x8C638FF0`, 627
instructions per call): its determinant (`0x8C64F32C`) and the adjugate
tail after that call (`0x8C638FFA`, 535 instructions) are written out with
the guest's exact expression shapes. Each call is one segment: it runs whole only
if it fits in the slice, FPSCR.PR = SZ = 0, every load is in main RAM and
every store lands in main RAM on lines without watched code. Otherwise the
block interprets one instruction and the generated code continues; the rare
in-memory-matrix variants of rotate and scale always go that way. Under
those conditions nothing can observe a store before the block returns, so a
store sequence is written as its final bytes (in program order where a later
load could see it). `recomp_lookup_slow` asks `matrix_native_lookup` after
`native_lookup`; `-DNO_NATIVE_MATRIX` leaves the blocks out, `SA_NO_NATIVE=1`
turns them off with the others, and `-DNATIVE_TEST_EXITS` also sends
pseudo-random calls to the interpreter. Over the run40 replay the native
share goes from 11.5% to 19.1% of executed instructions. ARM instructions
per call (3DS build, likely path): push about 720 generated against 290
native, pop 330 against 150, inverse tail 2,700 against roughly 550; the
generated code pays most for `fschg` pairs (SZ is checked per instruction,
every 64-bit move is two checked stores) and for the dispatch between its
48-instruction pieces.

## The second game set (`source/core/natives/game_native2.c`)

Picked from an instruction-weighted profile of the play2 replay (27,368
frames): a scratch interpreter copy counted executed instructions per PC
(delay slots run inside the branch handler and are not counted, which
undercounts call-heavy code), and the code ranges the existing native blocks
hash were taken out. Largest non-native regions at the time:

| Region | Share | Code |
|---|---|---|
| `0x8C037460-0x8C03798F` | 2.7% | Ninja mesh-set loop with its material, alpha and polygon-header subroutines (about 25 generated blocks per mesh) |
| `0x8C65B178-0x8C65B373` | 2.2% | ADX decoder (streamed music) |
| `0x8C036FFC-0x8C037293` | 0.8% | Ninja model draw entries and sphere cull |
| `0x8C605CEC-0x8C605DA7` | 0.7% | Kamui context save / restore around model and sprite draws |
| `0x8C02D368-0x8C02D40F` | 0.6% | two collision list walks (no stores) |

`lookup_blocks` (recomp.c) asks `game_native2_lookup` right after
`game_native_lookup`, through an entry-PC bit filter like the first set's
(`g_g2_bits`). The blocks (the game's ADX audio decoder is middleware code, which this project does not
translate by hand: it runs as generated blocks):

| Block | Entries | Segments |
|---|---|---|
| mesh-set loop | `0x8C0376D0` (bsr'd by the model entries), loop head `0x8C0376DA`, every return address of its inline subroutines, the strip-call returns `0x8C0377FA`, `7816`, `7836`, `7852` | one per basic block (1-38 instructions); the subroutines `0x8C037618`, `7638`, `767C`, `76B0`, the alpha patch `0x8C037872` (byte or word variant, its 11-instruction loop batched) and the four header writers `0x8C037460`, `74D4`, `7538`, `75B0` (store queue, QACR0/1, `pref`) run inline; `jsr` to the strip routines `0x8C037990`, `7C3C`, `7CCC`, `8668` leaves |
| model entries | `0x8C03700C`, `0x8C037098`, `0x8C037108` and the returns from transform, lighting, mesh and the Kamui calls | one per basic block; the cull `0x8C03718C` and the parameter-word helper `0x8C036FFC` (reached by a backward `bra` from entry B) run inline; `bsr` transform / lighting / mesh and `jsr 0x8C605CEC` / `0x8C605D4A` leave |
| Kamui context | `0x8C605CEC` (save), `0x8C605D4A` (restore) | one per call (41 / 42 and 41 / 43 instructions) |
| list walks | `0x8C02D368`, `0x8C02D3B6`, the continue points `0x8C02D398` / `0x8C02D3E6` after the exact test, the epilogue `0x8C02D3EE` | 6 / 6 / 5 / 5 per record, 4 to the next; `bsr 0x8C02D410` leaves |

Rules on top of the ones above:

- Each block family depends on one hashed range, its code and literal pools
  (the mesh code spans 1.3 KB, six chunks); `recomp_code_ok`'s epoch covers
  every chunk of a range.
- Every entry PC runs its code check on each full lookup, so the front
  cache's second level never keeps a lookup of an entry (recomp.c keeps only
  lookups that ran no native code check); a PC the entry filter rejects
  reads no code and may be kept.
- Calls inside a block's code run inline with pr set as the guest sets it.
  Calls out of it leave with pc = callee and pr set, so the callee's own
  block chains in; the return addresses are entries of the block.
- Code that runs once per call or block (ADX prologue, block heads, tail
  and epilogue, the model entries and the cull, the Kamui context) calls the
  `sh4_ops.h` handlers with constant opcodes; they inline, and the semantics
  are the interpreter's by construction. Pc-relative loads are the hashed
  literals.
- The other float arithmetic goes through `g2_fadd`, `g2_fsub`, `g2_fmul`,
  `g2_fmac` (FCANON, SH-4 operand order), one place to change if the FPU
  emulation changes.
- The loops whose passes always store (ADX samples, alpha patch) skip
  `idle_check`, as `game_native.c` explains; every other taken backward
  branch calls it.

Over the play2 replay (32.2 G instructions) these blocks run 6.9% of all
SH-4 instructions: mesh 2.77%, ADX 2.11%, model entries 0.85%, Kamui context
0.65%, walks 0.54%. Native share 62.7% -> 69.6%. Host CPU time for the
replay is unchanged within noise (31-34 s with and without, x86 runs the
generated chains well); the gain is for the in-order ARM11. From the 3DS
objects (`arm-none-eabi-objdump`, -O3): the ADX inner loop is about 48 ARM
instructions per byte against 128 for the generated loop block, and the mesh
loop replaces about 24 generated blocks per mesh on its common path (about
3,300 ARM instructions of block code, each block ending in a chain check)
with one native run. Azahar (bench builds of the earlier tree and of this
set on it, play3b to its end): all categories 91.6 -> 92.8 fps (+1.3%),
cutscenes 98.0 -> 99.6 (+1.5%, full speed 97.5 -> 98.9%), gameplay 85.2 ->
86.3 (+1.3%, 1% low 42.0 -> 42.1, full speed 97.1 -> 97.4%); SH-4 time per
field 9.70 -> 9.52 ms (the same -2% in every scene range checked). movie1:
all 72.2 -> 72.8 (+0.8%), movies 62.9 -> 63.1 (full speed 78.1 -> 80.0%),
cutscenes 85.8 -> 87.1 (+1.5%), gameplay 79.8 -> 81.0 (+1.5%). The
gain is far below the native share's +8 points: these blocks run about as
many ARM instructions per guest instruction as the generated code (the
model entries and the Kamui context are mostly `sh4_ops.h` handler calls
on registers in memory); what they save is block boundaries and lookups.

Verification: the 5,600-frame state check is identical (also
with `-DNATIVE_TEST_EXITS`), the replay matches its 9 checkpoints, and the
per-frame state lines over all 27,368 replay frames are identical between
the interpreter and the recompiler with all native blocks (also with
`-DNATIVE_TEST_EXITS`).

On the base (the set brought over with one range per
family, the entry filter and the self-test; every instruction of the five
families checked again against the snapshot's disassembly, and all 368
handler calls against `sh4_optable.h`):

- Native share over play3b (32.0 G instructions) 62.4% -> 70.6% (mesh
  1.07 G, ADX 0.78 G, model entries 0.33 G, Kamui context 0.24 G, walks
  0.18 G); over az-0001 (81.5 G) 60.4% -> 69.0%. Slow lookups per field over
  play3b 432 -> 425; the second level answers 93.8% of them (94.4% before:
  entry PCs are never kept), `SA_L2_CHECK=1`: 12.7 M hits looked up again,
  0 differ.
- All host gates (`g5600`, `g5600-fps60`, `fps60-replay`, `replay`,
  `replay-pf`, `bot`, `warp-script`, `native-exits`, `native-selftest`) OK with
  unchanged last lines; az-0001 replays 53/53 (card `9FDF8C4F`).
- play3b per frame (31,835 state lines with `ta` and `ex`): recompiled +
  natives, `-DNATIVE_TEST_EXITS`, the self-test build and the self-test
  build with test exits all equal the interpreter.
- Self-test: play3b 7,772 checks (with test exits 13,668; every 1,024th run
  50,839), az-0001 with test exits 36,218 (every 512th run: 280,809),
  attract1 13,559, movie1 (the `native-selftest` gate) 2,716: no
  difference, no skipped run.
- 3DS: the play image ends at `0x030D0298` (15,548 KiB to spare), the data
  image at `0x030F97A0` (15,384 KiB); both CIAs pass `tools/packaging/ciainfo.py`.
  The set adds about 50 KB of code. Like the other natives, gcc turns some
  `a * b + c` of these blocks into `vmla` where the interpreter runs `vmul`
  and `vadd`: exact under the unfused-VMLA assumption already noted for the
  natives (section "Open items").

Largest non-native regions left after this set (same profile): the Ninja
sprite draw around `0x8C63EDF4` (1.0%, many small calls), the Kamui strip
parameter setup `0x8C655560` (0.9%, plus `0x8C654DA0` 0.5%, long straight
blocks), libm `atanf` `0x8C10EEC4` (0.8%, branchy, calls the polynomial
kernel), the motion evaluation `0x8C057B00` (0.8% plus its 0.9% key loop,
calls the matrix blocks) and the animation node callbacks `0x8C0400A0` /
`0x8C040150` with the key interpolation `0x8C03FF90` (0.6%).

Self-test (host): `-DGAME2_SELFTEST`, and every `-DNATIVE_SELFTEST` build
(so the `native-selftest` gate covers these blocks too), runs the first
`SA_G2_FIRST` (256) and then every `SA_G2_EVERY`-th (4096) run of each family
natively and again in the interpreter from a snapshot (CPU, store queues,
QACR0/1, 16 MB RAM, the idle detector, the store counter) and compares
everything, store-queue flushes included (address, target, the 8 words; the
reference run logs a flush to the TA instead of sending it again, so the TA
gets each once and the state lines stay those of a normal run). Lines
`selftest g2_mesh calls ... fails 0`, and `selftest MISMATCH g2_...` with the
differences.

`-DNO_NATIVE_GAME2` leaves the blocks out, `SA_NO_NATIVE=1` and
`-DNATIVE_TEST_EXITS` cover them too, `SA_GAME_NATIVE_STATS=1` prints
instructions, runs and single steps per block, and
`SA_GAME_NATIVE2_MASK=bits` (host) keeps only some of them (1 mesh, 2 walks,
4 model entries, 8 Kamui context, 16 atanf, 32 scalbn, 128 asinf, 256 atan2, 512 atan2's wrapper) for A/B runs.

## The SHC division helpers (`source/core/natives/shcdiv_native.c`)

Same contract and rules as the Ninja blocks. `recomp_lookup_slow` asks `shcdiv_native_lookup` after the other
natives; each entry depends on the FNV-1a hashes of its code bytes, one piece per 256-byte chunk.

- `__divls` `0x8C10C99C`, `__divlu` `0x8C10CA50`, `__modls` `0x8C10CAF8`, `__modlu` `0x8C10CBC0` (1ST_READ), the integer
  division routines of Hitachi's SH C compiler runtime: closed forms for r0, r1, T, Q, M, the pushed stack words and
  the cost (79, 73, 86/89, 76 instructions); a zero divisor is left to the interpreter. The movie player calls them
  hundreds of times per movie frame (TMU-to-microsecond conversion, ring-buffer positions): 1.34 M calls in the first
  2,600 frames of the state-check run.

`-DNO_NATIVE_SHCDIV` leaves the blocks out, `SA_NO_NATIVE=1` turns them off with the other natives,
`-DNATIVE_TEST_EXITS` adds random declines, and `-DNATIVE_SELFTEST` (host; gate `native-selftest`) runs sampled calls
natively and again in the interpreter from a snapshot of CPU, store queues, RAM and the idle detector, and reports any
difference (`SA_DV_EVERY`, `SA_DV_FIRST` set the sampling; lines `selftest shc_divls ...`). The same flag turns on the
second set's self-test (`game_native2.c`, above).

The movie decoder's kernels (the middleware in `MOVIE.BIN`) have no natives: the exact engine runs that code as
generated blocks, and the fast engine decodes movie pictures with pl_mpeg (`movie_native.c`).
