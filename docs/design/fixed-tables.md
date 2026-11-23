# Fixed tables and the CPU struct

**Why.** The console stalls 33% of its cycles on instruction fetch (44 I-misses per 1000 instructions) and 28% on data;
the generated code carried 3.0 literal-pool loads per hot function (the address of `g_ram_top`, of `g_code_line`, PC
constants), loaded the front cache's base from the CPU struct on every chain test, kept about 30% of the memory
slow-path tails inline in hot function bodies, and read its bookkeeping from four 32-byte lines of `Sh4`. Header-level
changes only: the generator and the generated sets are untouched (`source/recomp` and `source/recomp_fast`
compile as they are against the new headers), and every exact gate stays identical.

**Three tables at fixed addresses (3DS only; the host keeps its arrays).**
- `g_code_line` (512 KiB) at `0x0C000000`, `g_recomp_front` (512 KiB) at `0x0C100000` and `g_ram_top` (256 bytes, a page
  of its own) at `0x0C200000` (`mem.h` `MEM_*_ADDR_3DS`). `__system_allocateHeaps` (`hwsys.c`) maps each with its own
  `MEMOP_ALLOC` right after the RAM + guard + newlib heap allocation (which is unchanged and ends at `0x0A601000` at the
  most; static asserts keep the tables apart from it and from each other), fills `g_ram_top`, and subtracts the 1 MiB +
  4 KiB from the linear heap. They are 1 MiB of the former `.bss` (the image shrank by that much: `bss` 4,134,208 to
  3,085,056 bytes in the fast hardware-test ELF; the commit budget changed by the 4 KiB page only). A table that is not
  mapped where asked panics at boot (`svcBreak`), and `mem_init` checks them again from the running core:
  `svcQueryMemory` per table (base, size, read/write), all 256 bytes of `g_ram_top`, and logs `mem: fixed tables ok:
  code_line 0C000000 (512 KiB), front 0C100000 (512 KiB), ram_top 0C200000 (256 bytes)`. Every address is an ARM
  modified immediate (a compile-time check in `hwsys.c`).
- **How a base is made** (`mem.h` `MEM_FIXED_BASE`): an asm that only moves the constant into a register
  (`mov rN, #imm`). A plain constant pointer is worse than the pool load it replaces: GCC folds the constant into every
  use (`lsr; add rN, rN, #imm; ldrb rN, [rN]` against `ldrb rN, [rBase, rIdx, lsr #24]`), +2.6% hot code on
  `recomp_blocks_00.c`. With the asm (not volatile, so GCC merges and hoists it like a value) the same file has -1.2%
  hot code and no pool word for the three bases. `MEM_RAM(a)` of a constant address computes the answer at compile
  time (`__builtin_constant_p`), so every PC-relative literal load still folds to a plain load.
- The front cache leaves the CPU struct (`Sh4.front` is gone): `recomp_next_entry` indexes `g_recomp_front` directly,
  which saves a load per chain test. The host indexes the array by symbol.
- `mem.h` keeps no per-file `g_ram_top` on the 3DS (25 copies of 256 bytes in the fast ELF).
- **Fallback: `-DSA_NO_FIXED_TABLES`**. The console must accept three extra `MEMOP_ALLOC`s
  at `0x0C000000`, `0x0C100000` and `0x0C200000`; Azahar does, a real kernel is not proven, and a refusal is a black
  screen (a panic in `__system_allocateHeaps`, before any log). The switch (`mem.h` `SA_FIXED_TABLES`, 1 on the 3DS
  unless the macro is set) turns the three tables back into ordinary arrays, as on the host:
  `g_code_line` and `g_recomp_front` are 1 MiB of `.bss` again (defined in `recomp.c`), `g_ram_top` a `static const`
  table per file, `hwsys.c` maps nothing extra and `mem_init` logs no `mem: fixed tables` line. Same generated code and
  the same results (the host compiles exactly this variant); the code loads the table addresses from literal pools again
  (the cost the fixed tables remove). `./build.sh --hwtest -j2 EXTRA_CFLAGS=-DSA_NO_FIXED_TABLES` builds it
  (its CIA has the hardware test's title). (A New 3DS accepts the three mappings: console runs log
  `mem: fixed tables ok: code_line 0C000000 (512 KiB), front 0C100000 (512 KiB), ram_top
  0C200000 (256 bytes)` and `ftrc: self-check ok (24096 values)` on the console's VFP11, so the fallback was not
  needed.)

**The hot fields of `Sh4` in two 32-byte lines** (`sh4.h`, `Sh4` aligned to 32 bytes). `sr, pr, pc, cur_pc, fpscr,
fpul, fr[0], fr[1]` fill bytes 128-159; `slice_left, stop, (where), irq_dirty, mem_stores, code_gen, idle_target,
idle_stores` fill bytes 320-351. Constraints that decided the order (pinned by `_Static_assert`s after the struct):
`idle_skip.c` snapshots r .. pr (34 words, `r` first and `pr` last), fpscr .. xf and expevt .. tra with one memcpy
each, and `boot_apply_postpal_state` (hle.c) clears everything before `irq_dirty` with one memset (so SH-4 state,
`cycles`, `slice_left`, `stop` and `where` stay before it, `mem_stores`, `code_gen` and the idle fields after it).
Static count over `recomp_blocks_00.c` of the fast set: distinct Sh4 lines touched per function 5.23 to 3.89
(accesses 15.8 to 14.3). **No ABI bump:** `SH4GEN_ABI` stamps generated *text* (a renamed field, a changed template),
and none changes here; the objects compile against the new header and make rebuilds them through the `.d` files.
`FAST_ENGINE_ABI` is for recordings that would no longer replay, and none is affected (`g5600-fast` keeps its last
line).

**The memory slow-path tails move out of the hot text.** The group checks were `(MEM_RAM(b) && o + span <
RAM_SIZE) ? ptr : 0` with `LIKELY(p != 0)` at each access; jump threading separated the two, GCC guessed the tails at
29-50%, and about 30% stayed inline. Each failing test is now its own `UNLIKELY` branch in `mem_grp` / `mem_grp_st`.
`recomp_blocks_00.c` (fast set): `bl gc_*` in the hot text 2,581 to 52 (6,794 to 9,307 in the cold text); the function
tier file `recomp_fblocks_00.c`: 1,277 to 359. The 99.99% form of the plan
(`__builtin_expect_with_probability` at 0.99, 0.999, 0.9999) was measured on both files and is no better (hot calls
76-81 and 432-463, more hot instructions): the structure was the cause, not the weight.

**Dropped: d0-d7 saved by the trampolines.** A plan had the `gc_` trampolines save d0-d7 so the asm can drop its d0-d7 clobbers and floats stay
out of s16+ (`vpush {d8}`). Counted on the host (the play3b replay, 31,835 fields, `MEM_CALL` sites of generated code
only): 6.7 M `mem_w32_other`, 16.0 M `mem_w32_nf`, 2.6 M `mem_read32_slow`, 0.2 M others = about 800 trampoline calls
per field, each of which would pay `vpush {d0-d7}` + `vpop {d0-d7}` (about 20 cycles on the VFP11: 16,000 cycles per
field, 0.07%). The gain is the 10% of the v2 functions that push d8 (185 of 1,814 in `recomp_blocks_00.c`): about 5
cycles per run of such a function, 0.09% of a field by the same arithmetic. Cost and gain are equal within what a
console A/B can resolve, so the change is not made. (A variant that saves only in the rare trampolines does not help:
the hot ones, the 32-bit stores, are the ones FPU blocks call.)

**`ftrc` through `vcvt`** (`sh4_ops.h` `ftrc_f32`, `ftrc_val`; the rule written out in C stays as `ftrc_ref`, the
host's code). `vcvt.s32.f32` / `.f64` truncates toward zero whatever FPSCR.RMode says and saturates exactly as the rule
does, except that a NaN gives 0 where the rule gives `0x80000000`: one `v != v` (a `vcmp` and a conditional move) fixes
that. 5 instructions (`vcmp, vcvt, vmrs, vmov, movne`) instead of three compares with constants from the pool. The
saturated results come out of the asm, so an earlier fold (float of FPUL on the saturated path computed in
round-to-nearest) cannot return. **Check:** `tests/ftrc_check.c` compares `ftrc_ref`, an integer-only derivation from
the bit fields (`spec32`, `spec64`) and the fast path on all 2^32 float bit patterns, the same through the double entry,
every exponent x sign x 12 mantissas of doubles, 2^17 consecutive doubles either side of +-2^31 and +-(2^31-1), and 2^28
pseudo-random doubles: 0 mismatches on the host. Built for the 3DS it is a homebrew app (build line in the file) that
runs the sweep on the VFP and writes `sdmc:/ftrc_check.txt`; `sh4_init_tables` also checks about 25,000 inputs against
`ftrc_ref` at every boot (`ftrc: self-check ok (N values)` in the boot log), on the console's own VFP11.

**Checked** (2026-10-29, host runners built from the final tree; every exact gate identical):
- host: `tools/gates.sh` g5600 (interpreter == recompiled == + sound thread == si.txt, `state 5599 02255704 12015987
  B63DA59D pc 8C65510C ta 45AA7EEC ex EF149412`), replay (movie1 5/5, play3b 10/10 card EFF7BCEE, attract1 26/26),
  replay-pf, bot (5,2,3 and 8,3,7 and the chain), warp-script, g5600-fps60, fps60-replay, native-exits, native-selftest;
  on the fast runner g5600-fast (`C8B6BF06 3188D6F2 878A2FE6 ... 6FF76276`) and fast-replay (10/10, card D5C27203);
  fastcheck play3b segment 0 with `--engine fast`: the rows of docs/design/fast-runtime.md (19 "fields per E point", 2
  one-E-point stack transients, presentation the same); `fpfold_check.py` on the 21 + 14 files with ftrc: only
  `B_8C02D278`; `ftrc_check`: 0 mismatches over all 2^32 floats (both entries) and 806 M doubles.
- 3DS: all six 3DS builds of that day link through `image_limit.ld` (play 18,231 KiB spare, hardware test 17,838, data
  18,109, fast 28,723, fast hardware test 28,317); bss -1,048,512 bytes in each. Generated code, hot / cold / total
  text: fast 18.33 / 6.78 / 25.11 MB to 17.64 / 7.50 / 25.15 (hot -3.7%, total +0.16%), fast hardware test 18.58 / 6.82
  / 25.40 to 17.90 / 7.54 / 25.44, play (= bench = data) 23.24 / 12.72 / 35.97 to 22.27 / 13.71 / 35.98; the v2 blocks
  alone -8.2% to -8.6% hot. Over all v2 and tier functions (fast hardware test): hot instructions -7.4%, hot
  literal-pool loads -34%, `bl gc_*` in the hot text -92%.
- Azahar 100%: the fast hardware-test build replays a host fast recording (7 of 7 checkpoints to field 21,300; the final
  build 2 of 2 to 6,100), the exact hardware-test build play3b to field 30,000 (10 of 10); the boot logs show the
  addresses above and `ftrc: self-check ok (24096 values)`; the ARM build of `ftrc_check` sweeps all 2^32 floats and
  17.9 M doubles through the emulated VFP: 0 mismatches.

**Open (other packages' files):** `tools/layout/coldsplit.py` leaves a function alone when one of its moved blocks has a
pool load GCC annotated (`vldr.64 d7, .L9366` followed by a tab and `@ int`: its `re_ldrpool` ends in `$`). That
limitation was there (38 functions of the fast set's v2 files, 52 of the exact set's), and the new code generation hits
it more often (64 and 75; two of them in `recomp_blocks_00.c` with 732 and 522 instructions, all of them now in the hot
text). Allowing a trailing comment in the regex recovers them. (Fixed: `coldsplit.py` handles the
trailing `@ int` comment, mid-block pools and byte switch tables; the fast set's generated functions left unsplit went
from 66 to 3. See "`tools/layout/coldsplit.py` fixes" under [Hand-written code: flags and
layout](hand-written-layout.md).)
