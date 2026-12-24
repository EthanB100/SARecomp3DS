# Block recompiler and recompiler v2

Traced SH-4 blocks become C that is compiled into the apps and the PC runner, and the result must match the interpreter
exactly, so every replay tests it. The tiers are in [threaded-tier.md](threaded-tier.md) and
[function-tier.md](function-tier.md).

## Block recompiler

`SA_TRACE_BLOCKS=build/trace/x.satb tools/run_host.sh N` records every block the interpreter entered;
`tools/regen_tables.sh` turns the traces into `source/recomp` (game-derived; [BUILDING.md](../BUILDING.md)).

Each block calls the interpreter's handlers with constant opcodes, inlined from `sh4_ops.h`. Exactness rules: an
interrupt check follows only handlers that can set `irq_dirty` (`recomp_irq_taken`), and after a store that hit hardware
the block leaves; a block runs only if it fits the slice; backward branches keep the idle check.

Stale generated code would quietly stop matching, so every block file has `#define SH4GEN_ABI n` and `sh4_ops.h` refuses
anything but its `SH4_OPS_ABI`. When you change what generated code computes, bump both and `ABI` in `sh4recomp.py`.

`recomp.c` finds blocks through a front cache (`RECOMP_FRONT_BITS`) and a directory of the block table. Every block
carries an FNV hash of its code bytes, because overlays reuse addresses. Code words are watched in 32-byte lines; a store
or DMA into one bumps `code_gen` and `recomp_invalidate` empties the affected slots. A read-only DMA uses
`mem_phys_ptr_ro`.

## Recompiler v2

`tools/recomp/sh4gen_v2.py` keeps the registers a block uses in C locals and emits about 70 instruction kinds as inline
templates; anything else calls its handler, syncing only what it touches.

- Fall-through blocks are emitted too, and chains end where another entry begins, so no block leaves where none starts.
- Pieces (`--pieces 8`): hot blocks get short variants, and `recomp_lookup_fit` runs the longest that fits the slice.
- On the 3DS main RAM lies at the game's own address: an access clears the mirror bits and compares the top byte, and a store
  looks at its line's byte in the same branch ([fixed-tables.md](fixed-tables.md)). On the PC one byte-table load on the top
  address byte (`g_ram_top`) tests all mirrors, `g_ram_top[a >> 24] > g_code_line[line]` for a store.
  [address-groups.md](address-groups.md) shares the test within a block.
- `mem_wN()` returns nonzero only for hardware stores; a block's first store bumps the store counter once.
- A normal exit ends in `RECOMP_NEXT`, which does the dispatcher's check (`fe->pc == pc && fe->n <= slice_left &&
  !c->irq_dirty`) and tail-calls the next block. `-DRECOMP_NO_CHAIN` turns chaining off.

Code that holds a CPU pointer must use it (`c->irq_dirty`), never `g_cpu`: blocks and natives declare `c` restrict, and
GCC then reorders the two. Code without one uses `g_cpu`.

## Verification

With `SA_STATELOG=1` the host runner prints after every field a hash of the CPU, main RAM and sound RAM, then the PC,
`ta` (everything sent to the TA) and `ex` (store queues, control registers, timers, Holly, AICA, ARM7, the mixed audio).
A run with `SA_NO_RECOMP=1` and one without must match line for line; the gates in [TESTING.md](../TESTING.md) do this
over fixed recordings. `SA_INTERP_DUMP=<file>` with `tools/recomp/interp_report.py` shows what still runs interpreted.

## Old 3DS

No Old 3DS build is shipped, and the app refuses to start on one. Its 80 MB memory mode only holds a much smaller
generated set: the same traces through `tools/recomp/sh4recomp.py` with `--min-count 1000 --v2`, written over the
normal set. Nobody has made or tested one recently.
