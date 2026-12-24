# Register saves of the generated code

Generated blocks reach each other by tail calls, so the callee-saved registers each block pushed and popped protected
only whoever started the chain. On the 3DS the v2 and function-tier blocks save no r4-r10; the dispatcher saves them once
per dispatch. Most hot blocks lose their prologue.

## What the build does

The Makefile compiles `recomp_blocks_NN.c` and `recomp_fblocks_NN.c` with `GEN_CALL_USED`: `-DSA_GEN_CALL_USED`,
`-fcall-used-r4` to `-r10`, `-ffixed-lr`. `matrix_leaf.c` gets the same flags: a file of native blocks only
([natives.md](natives.md), "The matrix library's leaves").

- `sh4_run` calls a block through `recomp_enter` (`source/core/sh4.c`): `push {r4-r10, lr}; blx r3; pop {r4-r10, pc}`,
  invoked by an asm `bl` so GCC does not spill the dispatch loop around a C call.
- The memory slow paths (`MEM_CALL1`/`MEM_CALL2`, `source/core/hw/mem.h`) are asm calls of trampolines `gc_<helper>`
  whose clobbers are exactly an AAPCS call's, so r4-r10 stay live across them. The call site is `mov r3, lr; bl gc_X`.
- `-ffixed-lr` stops GCC allocating lr first and then saving it.
- r11 (GCC refuses it) and d8-d15 stay callee-saved; other C calls (`mem_sq_flush`, `sh4_set_sr`, `sqrtf`) stay plain.
- The threaded tier keeps the normal ABI. The host runner is unchanged.

## Invariants

- Generated code is entered only through `recomp_enter` or by a tail call (natives, `is_wrap`, threaded exits, member
  exits). A new plain call from C into generated code would let a block destroy the caller's r4-r10. There is no
  `setjmp`/`longjmp`.
- The trampolines live in `sh4.o` with `recomp_enter`, so blocks built for them cannot link with a dispatcher without it.

The host never runs this code; a hardware-test replay with its checkpoints is the check.
