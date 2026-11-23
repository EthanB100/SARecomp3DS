# Register saves of the generated code

**Why.** The console is instruction-cache bound (console runs: CPI 3.6, about 45 I-misses per 1000
instructions), and almost every v2 block and function-tier function pushed and popped callee-saved
registers on its hot path: 1,186 of the 1,238 functions of `recomp_blocks_05.o`, for example
`push {r4-r8, lr}` + `sub sp` at entry and `add sp` + `pop` before the chain's `bx`. Blocks reach each other
by tail calls (`RECOMP_NEXT`), so the saves protect only the registers of whoever called the chain.

**Who calls generated code.** Only `sh4_run` calls a block without a tail call (`b->fn(c)`). Everything else enters by
tail call: `RECOMP_NEXT` in blocks and natives (`musttail`), the natives' fallbacks (`ninja_native.c` native_fallback),
the idle-pass skip's `is_wrap`, the threaded tier's exit helpers (`CX_NEXT`, `THR_TAIL`), the function tier's exits to
its members (108 `musttail` calls, no other call of a block). Natives, idle skip and the step hash are reached through
the front cache, i.e. from `sh4_run` or by tail calls. No `setjmp`/`longjmp`. Checked in the linked hardware-test and
play images: no `bl` from normal code (veneers followed) into generated code, nor into any normal function that
can tail-jump into it (80 natives, `is_wrap`, 11 `cx_` exits and the threaded blocks); their `blx` calls are the
interpreter's op tables only, and `sh4_run`'s are its hooks and `recomp_enter`. In the generated code lr is written only
by calls and restores from the stack, every function with a real call saves lr, and all trampoline calls (162,446 in the
hardware-test image) are unconditional and follow `mov r3, lr`. The play CIA passes `ciainfo.py` (17,076 KiB to spare)
and `ciacheck.py`.

**What it does** (3DS build only; the host runner's sources preprocess to the same text as before):
- The Makefile compiles `recomp_blocks_NN.c` and `recomp_fblocks_NN.c` with `-DSA_GEN_CALL_USED`,
  `-fcall-used-r4` ... `-fcall-used-r10` and `-ffixed-lr` (`GEN_CALL_USED`). r11 stays callee-saved: GCC
  refuses `-fcall-used` for the frame pointer ("cannot use 'r11' as a call-used register"), so a function
  that needs 13 registers still pushes `{fp}`. d8-d15 stay callee-saved too (51 of the 1,238 functions
  `vpush` one or more; saving all eight in the stub would cost 16 transfers per dispatch).
- `sh4_run` calls a block through `recomp_enter` (`sh4.c`, ARM asm): `push {r4-r10, lr}; blx r3; pop
  {r4-r10, pc}`, once per dispatch instead of once per block run. The call is an asm `bl` with the block
  in r3 and the clobbers of a call: a C call `recomp_enter(c, fn)` made GCC spill two of the dispatch
  loop's counters around it; the asm form keeps the loop as it was (registers renamed only).
- The memory slow paths of generated code (`mem.h` `MEM_CALL1`/`MEM_CALL2`: `mem_readN_slow`,
  `mem_wN_other`, `mem_readN_nf`, `mem_wN_nf`) are asm calls of trampolines `gc_<helper>` (`sh4.c`), and
  the asm tells GCC exactly what an AAPCS function may change: r0-r3, r12, d0-d7 (ARMv6: VFPv2, d0-d15),
  the flags and memory. So r4-r10 stay live across a slow path as before. The call site is `mov r3, lr;
  bl gc_X`; the trampoline aligns sp to 8 bytes (a function GCC thinks is a leaf can run with sp 4 off),
  saves the caller's lr (r3: r12 is what a linker veneer may change) and calls the helper, which keeps
  r4-r11 and d8-d15.
- `-ffixed-lr`: GCC allocates lr before r4 and then has to save it, which put `push {lr}` back on most hot
  paths. Fixed, lr always holds the return address; GCC still saves it around real calls.
- Other out-of-line calls of generated code stay plain C calls (`mem_sq_flush`, `sh4_check_interrupts`,
  `sh4_set_sr`, `sh4_set_fpscr`, `sqrtf`, the handler table): GCC treats r4-r10 as lost across them and
  spills what is live. They are 1.9% of the generated-function runs of play3b (`mem_sq_flush` 1.2%, each
  a 32-byte TA write).
- The threaded tier and its library keep the normal ABI: a threaded block pushes `{r4, lr}`, which is lr
  plus 8-byte alignment, and would push `{r3, lr}` instead.
- Link guard: the trampolines live in `sh4.o` with the stub, so generated objects built for them cannot
  link with a dispatcher without the stub. The other mix (new dispatcher, old blocks) is merely slower.

**Why it is exact.** Only register allocation and the calling sequence change. Every non-tail entry
into generated code saves r4-r10, every tail call passes them on untouched, and GCC never relies on a
register an asm call clobbers. The asm calls carry `volatile` and a `memory` clobber, so memory is as
visible to the helper as for a real call.

**Measured** (hardware-test build of the base tree against the branch; objdump of every generated object;
weights from an `SA_BLKPROF` profile of play3b on a `-DRECOMP_NO_CHAIN` host runner, 633 M generated
function runs):
- A plain `-fcall-used` build (no trampolines, lr free) on 60 blocks of `recomp_blocks_05.c`: code +27%,
  every function still had a prologue (`push {lr}` + `sub sp`); only the registers moved fell (385 -> 91).
  With the trampolines and `-ffixed-lr`: code -6%, 26 of the 60 without any push.
- v2 text 21,879,312 -> 20,785,416 bytes (-5.0%), function tier 727,656 -> 708,904 (-2.6%) (the linked
  sections of the two hardware-test maps; together -1,112,648 bytes, the code segment -1,112,560). v2 blocks with
  a prologue 27,491 -> 7,241 of 28,819; tier functions push `{fp}` (+ `vpush {d8}` in some) where they
  pushed nine registers. Image end 0x030CF520 -> 0x02FBF520 (-1,088 KiB of code region and of the commit
  budget, i.e. as much more linear memory); the CIA passes `ciainfo.py` and `ciacheck.py`.
- The 2,000 functions run most often in play3b (1,917 v2, 57 tier, 26 threaded; 82.9% of the runs):
  instructions 620,290 -> 595,424 (-4.0%), bytes 2,547,732 -> 2,449,068 (-3.9%), functions with a
  prologue 1,927 -> 526 (the rest: `push {fp}` for a thirteenth register, `vpush {d8...}`, or lr around a
  real call). Per run, prologue plus the average exit's epilogue: 3.21 -> 1.08 instructions, registers
  stored and loaded 9.33 -> 1.36. Over all 48,215 functions that ran: 3.16 -> 1.08 and 9.00 -> 1.32, i.e.
  1.32 G fewer ARM instructions and 4.86 G fewer register transfers over the replay (about 41,000
  instructions and 153,000 register transfers per field).
- Every other object of the build is identical after `strip -g` except `sh4.o` and `hwlog.o` (the build id):
  the threaded tier, its library, the table, natives and platform code are unchanged.
- The 1,974 v2/tier functions among those 2,000, before and after (checked by a script on the
  disassembly): every trampoline call follows `mov r3, lr`; no direct call of a wrapped helper is
  left; lr is written only by restores; a function with a real call saves lr; no function pushes r4-r10;
  the sets of helpers called, of tail-call targets and of data symbols are the same. 1,905 pass every
  check; 69 differ only in which constants sit in the literal pool (GCC derives the same value from
  another pool word, e.g. a guest PC from its RAM address, or makes 1.0f with an immediate move).

**Azahar** (hardware-test builds, the play3b replay to field 30,000, `tools/azahar/azfx.ps1`): both
runs 10/10 checkpoints, their 10 hash lines identical to each other and to the recording. Work 303.02 ->
300.90 s (-0.7%); avg fps (1% low) per category: gameplay 95.2 -> 96.0 (+0.8%; 46.8 -> 46.8), cutscene
105.1 -> 105.8 (+0.7%), menu/loading 87.9 -> 88.3 (+0.5%), saving 359.7 -> 364.9 (+1.4%), movie 61.9 ->
61.8 (-0.1%: movies run native), all 99.0 -> 99.7 (+0.7%). SH-4 per field 8.58 -> 8.54 ms (the opening,
fields 1-9253: 9.04 -> 8.95). Azahar charges about one cycle per instruction and has no caches, so it sees
only the removed instructions; what the console gains from 8 fewer register transfers per block run and
4% less hot code (it is instruction-fetch bound) needs the console A/B.

**Exactness gates.** Host: every host translation unit preprocesses to the same text as on main (clang
-E -P with the runner's flags, also with `-DNATIVE_TEST_EXITS`, `-DNATIVE_SELFTEST` and
`-frounding-math`: 99 of 99 identical each), so every host gate runs the code it ran before; run anyway on
the branch, `tools/gates.sh` g5600, replay, replay-pf, bot, warp-script, g5600-fps60 and fps60-replay are all OK with
the TESTING.md lines, and so are native-exits and native-selftest (the `-frounding-math` runner was not run:
its text is identical too). 3DS: the Azahar replay above (the only engine that runs the new code).
