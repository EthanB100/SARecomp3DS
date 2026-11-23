# The untimed generated set of the fast engine

The 3DS apps (the fast engine) link their own generated set, `source/recomp_fast`: the traces, tiers and function list
of the exact set, without what fast mode never needs (store exits, pieces, most interrupt tests), and with direct, call
and return links between blocks (sections 6-8). The runtime and the sync table are described in
[fast-runtime.md](fast-runtime.md) (`source/core/fast/fast_sync.def`, `fast.c`). The exact set (`source/recomp`) and the
exact engine are unchanged: the generator without `--untimed` gives the exact set byte for byte, and every core object
of the exact engine compiled to the same bytes (checked on the exact engine's 3DS builds, which are no longer made).

## Current state

- Both 3DS apps link the untimed set with slices, made with `--untimed --slices --links --tskip --nolink
  build/nolink_fast.txt` (section 6); `tools/regen_tables.sh` adds the call links (section 7) and the return links
  (section 8) to `--links`. The set's stamp is `SH4GEN_ABI 515` and it carries `SH4GEN_LINKS 1`, `SH4GEN_CLINKS 1` and
  `SH4GEN_RLINKS`.
- Sections 1 to 5 are the design and its checks. Section 6 describes the direct links between v2 blocks, with the
  nolink list and the trap that turns the links off without any message on the screen. Sections 7 and 8 are the call
  links and the return links.
- On Azahar (100% clock) the links alone took the total work of the replay from 587.5 s to 579.3 s (-1.4%; gameplay +1.5%). Azahar does not model
  caches or branch prediction, and the links save instructions, table lookups and indirect branches, so the console may
  differ.
- What the console log must show for the links: `links: 10041 targets verified and watched` in `boot.txt` (section 6,
  "The nolink list and the links OFF trap"). The count depends on the set.
## 1. Two variants

**Use the variant with slices.** The runtime (`fast.c`) ends a long stretch without a wait at a budget of one field's
instructions (a yield): only the variant with slices ends that slice on the interpreter's instruction, and only it keeps
`c->cycles` exact, which `dc_cpu_hash` (every `state` line) hashes. The plain variant is for a later hop-counter yield;
its host runner differs from the interpreter in the CPU column even when the guest state is the same.

| | plain (`--untimed`) | with slices (`--untimed --slices`) |
|---|---|---|
| Slice accounting | none: no `c->slice_left` in blocks, exit helpers or the function tier; the natives' fit tests compile out | exact: exits charge the slice, chains and gotos test the fit (the runtime's budget yields fall on the interpreter's instruction) |
| Chain test | `fe->pc == c->pc && fe->fn != NULL && !c->irq_dirty` | the exact one (`fe->n <= c->slice_left` too) |
| Yields the runtime can use | PC-based ones (a sync range: the interpreter counts) | budget ends (the runtime's model) |
| ABI stamps (`SH4GEN_ABI`, `SH4THR_ABI`, `SH4FUNC_ABI`) | 259, 259, 258 | 515, 515, 514 |
| Build flags | `-DSA_FAST_UNTIMED` | `-DSA_FAST_UNTIMED -DSA_FAST_SLICES` |

Common to both (against the exact set):
- **No store exits.** A templated store no longer tests `hw_ && c->irq_dirty` and leaves; the threaded tier has no
  `cx_irqx`. In fast mode a store never sets `c->irq_dirty` (the devices only record pending bits).
- **The interrupt check only at the unmask points.** After a handler that may set `c->irq_dirty` in fast mode
  (`tools/recomp/sh4recomp.py load_irq_handlers_ut`: `ldc Rm,sr` and `ldc.l @Rm+,sr` in a block body; the branches,
  `rte`, `trapa`, `sleep` and illegal opcodes end a block anyway) the block does what the exact block does
  (`recomp_irq_taken`: the runtime decides whether anything is accepted there). Not after stores, store-queue flushes or
  FPSCR writes. The threaded tier tags only those routines (`kxt` for the ones without a library routine; `kx` is
  untagged in an untimed build).
- **No pieces** (`--pieces` is ignored): nothing runs a shorter variant.
- **Sync ranges.** No block starts in, runs through or chains into a PC of `source/core/fast/fast_sync.def` (whatever
  its kind) or the step hash's two E points (0x8C051790, 0x8C0517F6, added even if the .def lacks them): a block is cut
  just before such a PC and leaves for it (the runtime's fast-mode lookup refuses it, so the interpreter runs the
  range), a delayed branch whose slot is one is left out with it, a trace entry inside a range gets no block, and the
  chain goes on after the range, so the code a wait falls out into still has blocks. A block's hashed bytes (`bytes`,
  which cover two bytes past its last instruction) are clamped at the first sync PC, so the runtime's rule "refuse a
  block whose bytes touch a range" refuses no untimed block.
- **The function tier** keeps the `c->irq_dirty` test after its idle checks (a stop inside a function must still stop)
  and after a delay slot that can set it, and the code-watch test (`c->code_gen == gen0`) after members that store.
  Members that were pieces in the exact set are gone (they never run in fast mode); the functions stay.
- Kept byte for byte: templates, FPU-mode copies, `FCANON`, address groups, the memory fast paths, the constant-fold
  barriers, the idle check at backward branches, `c->mem_stores`, the code watch, overlay variants. The table keeps
  each block's real instruction count `n`.

## 2. Making and building it

```
tools/regen_tables.sh --untimed [--slices] --install . --trace "<main repo>/build/trace"
    # the manifest's generation (the same traces, groups and function list as the exact set) plus
    # sh4recomp.py --untimed [--slices] --sync-def source/core/fast/fast_sync.def, without pieces; the function
    # tier's files go through tools/recomp/fpfold_check.py as for the exact set; installs into source/recomp_fast
    # (ignored by git, like source/recomp). Regenerate after every change of fast_sync.def.
RECOMP_DIR=source/recomp_fast tools/run_host.sh --build-only     # the fast host runner: build/host-fast/sarecomp-host.exe
./build.sh -j2                   # the app with the untimed set (build/3ds-fast)
./build.sh --hwtest -j2          # the hardware test (build/3ds-fast-hwtest)
SA_FAST_TABLES=exact ./build.sh -j2   # the app on the exact set

# the current set: slices, with the direct links of section 6 (and the call and return links); about 70 s
tools/regen_tables.sh --untimed --slices --links --tskip --nolink build/nolink_fast.txt --install . --trace "<main repo>/build/trace"
SA_NO_LINKS=1 ./build.sh -j2   # the same set with the plain chain in every RECOMP_LINK (the A/B build)
```

`build.sh` and `run_host.sh` read the set's stamp from `recomp_table.c` (259: `--untimed`, 515: `--slices`) and add the
flags. A file of one set in a build of the other fails to compile (`sh4_ops.h`, `recomp_thr.h`, `recomp_func.h`).
`build.sh` refuses the set without slices (259) unless `SA_FAST_NOSLICE=1` (a test build): its compiled loops
never reach the runtime's budget yield, so a wait outside the sync table would hang the console. `build.sh`
links `source/recomp_fast`; for a second set on the host, copy it (plain `cp`, then `touch`) into another
`source/recomp_fast_<name>/` (ignored by git; it must sit next to `source/core`: the files include `../core/sh4_ops.h`)
and point `RECOMP_DIR` there. An untimed build runs only in fast mode: the host runner of one turns fast mode on from
the first field and refuses `SA_FAST=0`, `SA_FAST_FROM` and `SA_FAST_FROM_E` (an exact stretch needs the exact tables);
its fast log names the set (`engine: fast 3 untimed-slices fast` at the current engine abi 3,
`docs/design/fast-runtime.md`; the 3DS apps' engine line too). `build.sh` and `tools/run_host.sh` also add
`-DSA_FAST_LINKS` when the set carries `SH4GEN_LINKS 1` (section 6).

`--tier-rules FILE` (this set only; `design/threaded-tier.md` "Tier rules") gives v2 code to blocks under `--hot-min` by
a count per trace group and address range, or one block by its key (a pin). A rule changes which function a row names,
never the row, so the same set without the file is the installed one byte for byte. A set made with rules needs more
than a regeneration: the links pass of section 6 under rules ("Tier rules" there), a new nolink pass, the fold check of
its v2 block files (`tools/recomp/fpfold_check.py` on `recomp_blocks_NN.c`: the build gives `-frounding-math` to the
function tier's files only; `regen_tables.sh --install` with rules runs it on the block files and stops on a fold in a
block the rules promoted, and without `--install` prints the command), and per-field runs of the recordings its
promoted code comes from (`recomp_rulecounts.txt` and `recomp_pins.txt` in the report folder name every promoted block
by its key).

## 3. The natives

`native_common.h` `NOFIT(x)` / `FITS(x)` wrap every slice fit test of the natives (`SEG()`, `left < n`,
`c->slice_left < n`, `cost > left`, the batch sizes' `left >= n`: 192 lines in ninja_native.c, game_native.c,
game_native2.c, matrix_native.c and shcdiv_native.c). Builds on the exact set compile the same expression (every object
identical); the plain variant (not the one with slices) compiles them to constants, so every segment and batch the data tests accept runs, as a
huge slice gives the exact natives too. The charges (`left -= n`) stay: statistics, and ninja_native.c sets T from
them after a full segment. The divisions that size batches (`(u32)left / 30`) still read `c->slice_left`: the runtime
keeps it large and positive in fast mode. No float result changes. The natives that cover waits (gn_poll, gn_wait,
gn_vmuwait) are refused by the runtime in fast mode (their entries lie in sync ranges).

## 4. The sync ranges at run time

- **The lookup refusal is the runtime's** (`recomp.c` with `fast.c`'s `fast_sync_touch`): in fast mode no
  generated block, function or native whose bytes touch a range runs; the interpreter stops there. An untimed block
  never touches one (section 1), so nothing of the untimed set is refused.
- **Two startup self-checks.** `fast.c`'s `fast_init` probes every range's PCs through the lookup in fast mode ("0 in
  fast mode"). `source/core/fast/fast_sync.c` (host and `SA_FAST_BUILD` only; a 3DS build without it does not link it):
  `fast_sync_selfcheck()` at the end of `recomp_init` counts the table's blocks that start in a range, whose
  instructions cover one or whose hashed bytes touch one, and the functions with such a member. An untimed build logs
  `sync: self-check of 33 ranges: 0 of 382247 blocks start in one, 0 cover one, 0 touch one ...` (a warning if anything
  is nonzero: the set was made from another fast_sync.def); elsewhere it is silent, and `fast_sync_report()` logs it.
  It changes no lookup.

## 5. Checked

The exact set regenerated by these generators is the installed one byte for byte, and the untimed set with slices gives
the interpreter's state lines in fast mode: `g5600-fast` (the fast interpreter == the exact tables == the untimed set ==
the untimed set with the sound thread, on all 5,600 lines) and `fast-replay` (a fast recording replayed on both engines)
check it on every change ([../TESTING.md](../TESTING.md)); the plain variant without slices differs in the CPU column
(`c->cycles`), which is why the variant with slices is the one the apps use. The generated code is about 30% smaller than
the exact set's (3DS hardware-test ELFs, instructions and literal words: 25.6 against 36.9 MB).

## 6. Direct links between v2 blocks

A static exit of a v2 block (a branch, the fall-through of a conditional, `bsr`, a block cut) ended in the chain test:
`c->pc = K; c->slice_left -= n; RECOMP_NEXT(c)`, i.e. store the PC, look up the front-cache entry of K (a 512 KB table:
one almost-always-cold cache line), compare its PC, its cost and `c->irq_dirty`, and jump through the entry's function
pointer. About 17 ARM instructions, one D-line and an indirect branch per exit. With `--links` the generator knows the
block that the lookup would run at K and calls it directly:

```
RECOMP_LINK(c, B_8C04BCDA_5BAA2ACF_16, 0x8C04BCDAu, 9, 7, c->sr = (c->sr & ~1u) | T;);    /* recomp.h */
  = { s32 sl_ = c->slice_left - 9; c->slice_left = sl_;
      if (LIKELY(sl_ >= 7 && !c->irq_dirty)) { WH_SET(c, WH_V2); return B_8C04BCDA_5BAA2ACF_16(c); }   /* a tail call: b */
      <the cold part: T store>; c->pc = 0x8C04BCDAu; return; }
```

(`WH_SET` is the `where:` sampler's marker, one store. The `return` is a forced tail call, `RECOMP_MUSTTAIL`. Both are
in the macro in `source/core/recomp.h`.)

- **The link.** No front-cache entry, no PC constant, no `bx`. The target's cost is a constant (`n` of its table
  row).
- **The lazy exit state.** `c->pc` is stored on the return path only (nothing in a block reads it: handlers use
  `c->cur_pc`, set before the call; the dispatcher reads it after a block returned, and every return path of a v2 block
  stores it). With `--tskip` the T store (`c->sr = (c->sr & ~1u) | T`: 3 instructions) is moved to the return path too
  when the target kills T: its first instruction that touches T writes it, with no read of T, no handler call and no
  exit before it (`Gen.last_tkill`, both FPU copies; nothing can see `c->sr` between the two blocks). An exit with an
  idle check (a backward branch) keeps the T store: `idle_check` compares `c->sr`.
- **What is linked** (`tools/recomp/sh4recomp.py`, `Links` in `sh4gen_v2.py`): the PC has exactly one v2 row (the lookup
  tries v2 rows first, in table order; threaded rows of the PC only matter when the v2 bytes differ, which the runtime
  verifies), is no entry of a function-tier function (the front cache hands those to the function) and no idle-skip
  head, is not in `--nolink FILE` (targets that fail the runtime's check, below), and lies in code that no overlay
  replaces: per 256-byte chunk of RAM the bytes of every traced unit of the set (v2 and threaded) are compared, and a
  chunk where two units disagree is mutable. The pass runs before the static records are admitted, so their code takes
  no part in the comparison. The function tier's members and the threaded tier do not link. A link is always to a v2
  block; the dynamic exits (`rts`, `jsr @Rn`, `jmp`) are unchanged.
- **With tier rules** ("Tier rules" below) only 1ST_READ and the libraries hold link targets.
- **Validity: `c->irq_dirty`.** Every exit already tests it, so a link costs no extra test. `g_recomp_links` (in
  `recomp_table.c`, with `SH4GEN_LINKS`) lists the targets some exit uses. When fast mode starts (`recomp_fast_refresh`)
  recomp.c verifies each: its block is in the table, its bytes match the code now, and a lookup of its PC gives exactly
  that block (no native, no idle-skip entry, no function, no sync range); the chunks of the targets are marked and their
  words watched. A store into a watched code word of a marked chunk (`code_line_written`) sets `g_links_dead` and
  `c->irq_dirty`; `sh4_check_interrupts` (the one place every clear of `c->irq_dirty` is followed by) keeps
  `c->irq_dirty` set while the links are dead and tries `links_build` again when `c->code_gen` moved (else every 4,096th
  call). Dead links mean no block chains at all (the dispatcher runs each one) until they verify again: slow, never
  wrong. A target that fails at the first check keeps the links off for the whole session and is logged (`links: target
  8CED2xxx: code differs`, at most 12 such lines); the host's `SA_LINKS_LIST=file` collects them, and `--nolink file`
  regenerates without them. Details, and why this is a trap, in "The nolink list and the links OFF trap" below.
- **Measured** (the links alone: the fast hardware test, v2 objects, the set without links against the set with
  them; static code size, not console speed): hot instructions -6.8% (1,670,362 -> 1,556,998), hot text -6.8% (6,682,052
  -> 6,228,656 bytes), cold text +2.0%, indirect chain jumps `bx rN` in hot code 30,839 -> 18,308, hot literal-pool
  loads 44,231 -> 31,055; 16,631 exits are links (10,092 targets), 2,170 of them skip the T store; in the play3b profile
  40% of the v2 exits of gameplay (Emerald Coast act 1: 6,938 of 17,501 per field) are links. The block files declare
  every link target `noinline`: without it GCC copied a target defined in the same file into its callers (hot text +2.6%
  instead of -6.8%). The dynamic exits (44% of the v2 exits: 61% of the calls go into natives) are not touched.
- **Switches.** Generator: `tools/regen_tables.sh --untimed --slices --links [--tskip] [--nolink FILE]` (the table
  carries `SH4GEN_LINKS 1`). Build: `build.sh` and `tools/run_host.sh` add `-DSA_FAST_LINKS` for such a set;
  `SA_NO_LINKS=1` builds the same set without it, where `RECOMP_LINK` is the old sequence (`cold; c->pc = K; charge;
  RECOMP_NEXT`): the same generated text, the plain chain (the A/B build). Without `--links` the generated text is the
  old one, byte for byte.
- **Tests.** `g5600-fast`, `fast-replay`, the host's `SA_LINKS_KILL=n,m` (kills the links at those fields; the run must
  stay equal to the interpreter's and log `links: ... ON` again).

- **With a native at a link target.** A native at a link target makes `links_build` refuse and the links stay off, so
  the set must be regenerated with the new targets in `--nolink`. Result of one such regeneration: 14,182 of the 22,100 v2 blocks can be linked to, 16,528 exits link to 10,041
  targets (2,165 skip the T store). The generator reported why the other 7,918 blocks cannot be targets: 664 have other
  v2 rows at the PC, 1,327 are function-tier entries, 1,397 are in the nolink list and 4,530 lie in code that an overlay
  replaces. The function names are the same as without links, so the hot-first link order (`linkorder_fast.ld`) is
  unchanged.

### The nolink list and the links OFF trap

**The nolink list** is `build/nolink_fast.txt` (game-derived, never committed). It is passed to the generator with
`--nolink FILE`: one PC in hex per line, `#` starts a comment, and a PC in the list is never made a link target. One
list had 1,397 PCs:
- 1,280 marked `code differs`: when fast mode starts, the target block's bytes do not match the code in RAM (movie and
  overlay code is not in RAM at the start);
- 117 marked `a lookup gives another block (native or idle-skip entry)`: 66 of them entries of the native sets and 51
  of a third native set that was tried and removed (a superset is harmless).

The list is a superset for every configuration: a PC that is a native only in some builds is in the list too, so the
same set serves them all (a longer list than needed is harmless). A file in the right format is the only input; the
generator does not check the list against the code.

**When the list must be remade.** Whenever a native set gets a new or moved entry (another native file), or the set is
generated from other traces. The recipe:
1. Build the fast host runner from the new code with the current set (its links will fail, which is the point).
2. Run it for a few hundred fields (`SA_FAST=1`) with `SA_LINKS_LIST=<file>`. Every target that fails the first check is
   appended as `PC # reason`. The file gets a block of lines at every retry, so `sort -u` it (45,645 lines for 51
   targets in one run).
3. Merge the PCs into `build/nolink_fast.txt`.
4. Regenerate: `tools/regen_tables.sh --untimed --slices --links --tskip --nolink build/nolink_fast.txt --install .
   --trace "<main repo>/build/trace"` (about 70 s), then rebuild.
5. Check that the boot log says `links: 10041 targets verified and watched` (the number is the set's target count; it
   changes when the set changes).

**The links OFF trap.** If one target fails the check that `links_build` (`source/core/recomp.c`) runs when fast mode
starts (`recomp_fast_refresh`), all the links are off, not only that one:
- The cause is always a mismatch between the generated set and what the build links or what RAM holds: a native or an
  idle-skip entry at a target's PC ("a lookup gives another block"), a function-tier function in front of it, a block
  that touches a sync range, another instruction count, no such block in the table, or other code in RAM ("code
  differs"). These are the reasons the log prints after the PC.
- While the links are dead, `recomp_links_gate` (called from `sh4_check_interrupts`, where every clear of `c->irq_dirty`
  ends up) keeps `c->irq_dirty` set. Every exit tests that word, so **no block chains at all**: the dispatcher runs each
  block. That must be slower than the build without links (`SA_NO_LINKS=1`), which still chains through the front cache
  (by construction; nobody has measured a dead-links run).
- The gate tries `links_build` again when the code generation moved, else on every 4,096th call. A native stays a
  native, so it fails again and the links stay off for the whole session.
- **Nothing else notices.** The emulation stays exact, so `g5600-fast`, `fast-replay` and the console's hash checks all
  pass. The player sees no message. The only evidence is in the log: up to 12 lines `links: target 8CED2xxx: <reason>`
  and `links: N of M targets do not verify: direct links are OFF (chaining stops until they do)`, instead of `links:
  10041 targets verified and watched` (on Azahar it appeared twice per boot). A speed measurement taken without that
  line proves nothing about the links.
- Check the line in every console log: if it says "do not verify: direct links are OFF", the links did not work on the
  console.
- A code write into a linked 256-byte chunk (`code_line_written`) also kills the links; that case is meant (an overlay
  loading) and they come back when the targets verify again (`links: the 10041 targets verify again: direct links are
  ON`). The host test `SA_LINKS_KILL=n,m` makes the same thing happen at those fields, and the run must stay equal to
  the interpreter's.

### Tier rules

A set made with `--tier-rules FILE` (`design/threaded-tier.md` "Tier rules") changes the links pass in two ways:
- **No block outside the link regions is a link target**, the blocks v2 by their count included. The link regions are
  1ST_READ and the libraries, physical 0x0C010000-0x0C1FFFFF and 0x0C5F0000-0x0C6FFFFF: code no stage replaces. A
  target in overlay space that verifies when fast mode starts and is replaced when a stage loads turns every link off
  for the rest of that stage, and no gate or hash shows it. Every target an exit of the installed set uses lies in
  those regions already (12,549, 9,191 in 1ST_READ and 3,358 in the libraries); the rule refuses 123
  candidates outside them (113 above 0x0CC00000, 9 in overlay space, 1 elsewhere) that no exit links to, so the set
  stays the same. A new trace can lift overlay blocks over `--hot-min` that exits do link to, and then the rule changes
  the set. The generator prints the candidates and the targets used by region and the candidates it refused (`tier
  rules: link targets by region: ...`).
- **A promoted static block is no link target and takes no part in the chunk comparison**, as no static record does.
  It still counts as a v2 row of its PC, and the guard on blocks v2 by count keeps it away from a linked PC. Its own
  exits link, call-link and push return links like those of any v2 block.

Every promoted block in the link regions is a new target candidate the runtime has never checked, so a set made with
rules gets its own nolink pass (the recipe above, with a list file of its own: the controls of the option name the
installed list) and the boot line `links: N targets verified and watched` with no later `links:` line in every proof
run. The call-link entries are numbered in PC order, `0x0C9xxxxx` before `0x8C0xxxxx`: promoted overlay blocks with
call exits take their entries first, and the generator's `N more exits found the table full` then costs 1ST_READ's hot
call sites: with rules the generator stops there and writes nothing.

## 7. Call links into natives and blocks

The direct links cover only static exits. The dynamic ones (`rts`, `jsr @Rn`, `jmp @Rn`: 44% of the v2 exits, and 61% of the
calls go into natives) still ended in the chain test on the 512 KB front cache, whose line for the PC is nearly always
cold; on the console a call into a small native and its return cost 200-700 cycles for 10-60 instructions of work
(measured by the console profile). Most calls are the SHC sequence `mov.l @(disp,PC),Rn ... jsr @Rn`: the target is a
literal word.

- **Generator** (`tools/recomp/sh4gen_v2.py` `CallLinks`; `tools/recomp/sh4recomp.py --clinks`, which
  `tools/regen_tables.sh` passes with `--links` unless `--no-clinks`). In the v2 blocks (not the function tier's
  members, not the threaded tier), a `jsr @Rn` or `jmp @Rn` whose Rn holds a literal word of the block's own trace
  snapshot (the last write to Rn before the branch is that `mov.l @(disp,PC)`; the delay slot does not count: the target
  is read before it) leaves through `RECOMP_CLINK(c, i)` instead of `RECOMP_NEXT(c)`; entry i belongs to the word's
  value K. The table
  `g_recomp_clink_pc[]` in `recomp_table.c` lists the PCs; the set carries `SH4GEN_CLINKS 1`, and `build.sh` /
  `tools/run_host.sh` add `-DSA_FAST_CLINKS` (with `-DSA_FAST_LINKS` only: `SA_NO_LINKS=1` builds both as the plain
  chain, `RECOMP_CLINK = RECOMP_NEXT`, the plain chain exactly). One set had 3,375 such exits (both FPU
  copies counted), 3,008 of them `jsr`, through 3,197 entries (706 call targets, the rest the return points of a first design, see section 8). The literal
  value comes from the snapshot, but nothing trusts it: see below.
- **The entries** (`recomp.h` `RECOMP_CLINK`, `recomp.c` "call links"): `g_recomp_clink_fe[i]` is a private front-cache
  entry (16 bytes; on the 3DS in the `ram_top` fixed allocation after its first page, `mem.h` `MEM_CLINK_OFF_3DS`, 4,096
  entries, so the base is one `mov` like the front cache's). The exit takes it when the front cache's own chain test
  passes on it (`recomp_next_ok`: its PC equals `c->pc`, which is the register as it is at run time, it fits the slice,
  `c->irq_dirty` is clear), else it tail-calls `recomp_clink_miss` = `RECOMP_NEXT`. A changed literal word, an empty
  entry, a full slice or a pending interrupt only take the old way.
- **Filled only as copies of the front cache.** `recomp_lookup_slow`, when it fills the front-cache slot of one of these
  PCs (a 16K hash, `clink_note`), copies the slot into the entry. **Emptied** at every event that empties the front
  cache: `recomp_invalidate` (a store or DMA into watched code) and `front_empty_all` (init, fast-mode start, a flush).
  Between those events a front-cache answer does not change, so neither does the copy, and an exit through an entry runs
  exactly what `RECOMP_NEXT` would run. The first version filled the entries by lookups of its own at field starts:
  those lookups' side effects alone (the code watch on PCs the game was not running at the time) moved the fast
  5,600-field run at field 207, with no entry ever taken (host `SA_CLINK_CHECK=4`). The cause was not
  the call links: the movie native refused a picture whose output buffer held a watched code word and handed it to the
  game's decoder, which gives other pixels and costs millions of instructions instead of 1,000, so the guest state
  depended on what the recompiler had watched (`docs/design/fast-runtime.md` section 4, item 6). Fixed there; the host's
  `SA_LOOKUP_PROBE=clinks` repeats that version's lookups and now leaves every state line as it was (`tools/gates.sh
  fast-probe`). The design still makes no lookup of its own: the dispatcher's lookups are enough, and cheaper.
- **Return points** are not in the table: the return links of section 8 replace a first design that stored a return
  address's entry index in `c->clink_ret`. The table holds call targets only (706 entries instead of 3,197), and a set
  that still has `RECOMP_CLINK_CALL` must be regenerated.
- **Switch:** config `calllink` (the apps, default 1; read when an entry would be filled): 0 leaves every entry
  empty, so every such exit takes the front cache, at the cost of the failed test (about 8 instructions per
  call). Host `SA_CLINKS=0`. The `sys: fast levers ... calllink N (call links compiled in this build)` line and `clinks:
  3197 call-link entries ... filled from the front cache` in the log.
- **Host checks:** `SA_CLINK_CHECK=2` compares every exit taken through an entry with what the front cache (or its
  lookup) gives at that moment and logs a mismatch (none in g5600-fast, none in 60.9 M hits of the fast play3b replay);
  3 takes an entry only where the front cache holds the PC; 4 never takes one. The host's exit line `clinks: on 1: N entries, ...`.
- **Size** (fast hardware-test ELF, against the same tree without the call links): v2 objects 13,776,104 -> 13,794,948
  bytes (+0.14%), the 2,000 hottest blocks of the play3b profile 2,509,860 -> 2,510,692 bytes (+0.03%), natives +3.1 KB;
  .bss +106 KB (the hash and the live list; the table is in the fixed allocation).

## 8. Return links, and the natives' counter in Sh4

A study of the exits ranked "slim exits" first: on the console a hot ARM instruction costs about 4 cycles
(I-misses that hit L2), and the direct links' gain came with 16% fewer D-read misses, front-cache reads that stopped. After
direct links (6) and call links (7) the returns were the dynamic exits left: every `rts` of a v2 block or a
function-tier function, and every native exit, went through the front cache's chain test (a hash, a line of the 512 KB
table, an indirect branch).

- **Return links** (`recomp.h` `RECOMP_RPUSH` / `RECOMP_RPOP`; generator `tools/recomp/sh4gen_v2.py` `RLinks`, on with
  `--links`, `--no-rlinks` in `tools/recomp/sh4recomp.py` and `tools/regen_tables.sh`; the table stamps
  `SH4GEN_RLINKS`).
  - A v2 block's `jsr`, `bsr` or `bsrf` whose return address R starts a v2 block that the links may target (section 6,
    and a slice cost of at most `RL_NEED` 64) stores R and that block in `c->rl`, a 32-slot cache in `Sh4` (slot
    `(R >> 1) & 31`, 8 bytes each on the 3DS): two stores through c; R and the block are constants. R becomes a link
    target, so `links_build` verifies it when fast mode starts like every other target.
  - Every `rts` of a v2 block (`RECOMP_RPOP`) or of a function-tier member (`RECOMP_RPOPF`), and every native exit
    (`RECOMP_RET`: `MX_RET`, `GN_EXIT`, `G2_CHAIN`, `NATIVE_OUT`, the ninja exit), looks at the slot of `c->pc`: when
    its PC is `c->pc`, `c->irq_dirty` is clear and the slice has `rl_need` left, it calls the block. Otherwise it
    tail-calls `recomp_rl_miss`, the front cache's chain test out of line (so a return site carries about 12
    instructions instead of the inline chain test's 14, and a native exit about 12 instead of 23).
  - With the draw glue (`core/video/drawglue.h`): a native that a fused caller called as a stage
    (`g_dg_ret` set) returns to that caller before its `RECOMP_RET`, so a return link never takes a stage into generated
    code (`DG_NO_FALLBACK`: on the 3DS a block keeps no r4-r10 for a C caller).
  - **Exact** as the direct links are: an entry pairs R only with the block the generator links R to; a lookup at R
    gives that block while the links verify, and while they do not, `c->irq_dirty` stays set and no return takes an
    entry. A slot that holds another PC only misses. **Nothing is looked up**: the entries come from the generated calls
    (the `fast-probe` gate). The slots are never emptied (an entry stays right as long as the links verify again).
  - Replaces the one-slot return link of the first call-link design (`c->clink_ret`, section 7): the call-link table
    holds call targets only, 706 entries instead of 3,197 (11 KB instead of 51 KB).
  - The new targets: 391 return points did not verify on the first try (overlay code that differs at fast-mode start,
    and PCs where the lookup gives a native), so they went into `build/nolink_fast.txt` (1,397 -> 1,788 PCs) as section
    6 says. One set: 3,851 call sites store a return link, 2,535 v2 `rts` and 229 function-tier `rts` sites
    take it; 12,549 link targets (was 10,041).
  - **Switch:** config `retlink` (the apps, default 1; applied at boot and after the run selector), host
    `SA_RETLINK=0`: `rl_need` = 0x7FFFFFFF, no slice fits, every return takes the out-of-line chain test (the calls
    still store). boot.txt: `sys: exits retlink N (return links compiled in this build), native counter in Sh4`.
  - **Host checks:** `SA_RL_CHECK=1` compares every hit with what the front cache (or its lookup) gives: 80.4 M hits on
    the fast play3b recording to field 21,300, 0 different. The exit lines `rlinks: on N: ...` give hits and misses per
    kind. The other shapes below were simulated beside the real cache by a host-only simulator (removed since).
  - **Hit rates** (host, the fast play3b recording to field 21,300): v2 `rts` 69.4% (60.5 M returns), function-tier
    `rts` 33.1% (15.9 M), native exits 31.6% (104.5 M). The cache is close to ideal (a PC ever stored: 70.7 / 34.4 /
    31.7%; 64 slots, a folded index or a searched stack add under one point; a plain stack of 8 or 16 loses 10 points).
    The misses are returns to PCs that are no link target: mostly into function-tier functions (8C057B54 and 8C057B9C,
    the animation hierarchy, about 3 M each), then native segment entries and threaded code. Covering the tier's return
    points needs an entry tagged with `c->code_gen` (a tier function's validity is run-time state).
- **The natives' counter** (`ninja_native.h` `NATIVE_INSNS`): a native exit adds its instructions to the
  32-bit `c->native_insns` (one `ldr/add/str` through c) instead of a literal load of `&g_native_insns` (a D-side read
  of the native's pool line) and a 64-bit add; `sh4_run` folds the field into `g_native_insns` when it returns, so every
  reader is unchanged (the 21,300-field host run counts the same 12,791,272,886 native instructions as the base). It has no
  run-time switch: its gain is the bytes it removes, and a test in every exit would put them back.
- **Size** (fast hardware-test ELF against the base's): the 2,000 hottest v2/tier blocks of the play3b profile +0.07% bytes
  per block run, all v2 blocks +0.05%, the function tier -0.4%; game_native, game_native2, matrix_native and
  ninja_native -4,172 bytes of text together (-2.7%; `mx_ssqrt` 620 -> 476 bytes). `.text` +19.9 KB, `.rodata` +20 KB
  (the links table's 2,508 new targets, minus the call-link table's 2,491 entries). Image ends 0x024D6FB8 (hardware
  test) and 0x02445648 (play).
- **Azahar** (100% clock, the play3b recording to field 21,300; 7/7 checks and 22/22 shots byte-equal in every run):
  work to field 21,250 the base 570.9 s, `retlink=1` 570.0 s, `retlink=0` 575.7 s; gameplay 31.3 / 31.4 / 31.1 work fps.
  Azahar counts instructions (no caches): with the switch on it is about the base's count; off is 0.8% above the base
  (it pays for the pushes and the out-of-line chain test without the hits). The console decides.
