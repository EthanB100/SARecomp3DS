# Native blocks

The hand-written sets in detail; [native-sets.md](native-sets.md) lists them and their switches.

## The contract

A native must leave exactly the state the interpreter would:

- Code is cut into segments between loop heads, each with a fixed instruction count. A segment runs only if it fits the
  slice; otherwise the block leaves at its first PC and generated code or the interpreter finishes. The table cost is 1.
- After a store-queue flush or slow store the block leaves if an interrupt is pending or watched code was hit.
- `ldc ...,sr` goes through `sh4_set_sr` and ends the segment.
- Memory goes through the same paths in program order; floats use `sh4_ops.h`'s expressions; guest quirks are kept.
- Every taken backward branch calls `idle_check`, except in loops that store on every pass.
- Each block depends on FNV-1a hashes of its code ranges and literal pools.

## The Ninja blocks

`ninja_native.c`, asked first: the textured strip submit, the transform, the lighting, the near-clip walker and the
triangle clipper. A vertex for the TA FIFO goes through `ta_strip_vertex`, which does exactly what `ta_fifo_write`
would (`SA_TA_SLOW=1` keeps the old path).

`g_nj_draw` (config `njdraw`, host `SA_NJ_DRAW`, default 3) switches the second pass below. Proofs: `tests/run.sh
njdraw`, `njcw`, `njlt` (forged states with each bit off and on, planted faults) and `SA_NJ_CHECK=1`.

### Strips bound for a RAM list

`tx_ram_fused`, bit 1. A quarter of the submit's calls write into a display list in main RAM. The submit picks its sink
once per call (TA, RAM list, else segments) and the RAM sink writes each vertex where the flush would, in program order,
moving `mem_stores` as the segments do.

### The clip walk's all-in runs

`cw_run`, bit 2. A run of triangles with every vertex in front is one loop whose vertices stay pending and go to the TA
as a whole strip; they are sent before any other triangle, exit or clip. Vertex parameters raise no interrupt, so the
deferral is invisible.

### The lighting clamp in integer

`lt_clamp_loop`, bit 4, off by default. Palette positions become indices with one `vcvt.s32.f32` and `usat` instead of
four float compares, matching the float path for every non-NaN; a non-finite batch is recounted the old way. The PC only
models the instruction, so a boot sample runs the edge floats through it and logs `nj clamp: N of N`; the clamp is used
only when that holds. `tests/run.sh ltclamp` checks every float.

## The first game set

`game_native.c`: short hot loops whose cost was block dispatch (waits, visibility, searches, fills and copies, PRS
decompression, motion keys, normals). `SA_GAME_NATIVE_STATS=1` prints per-block counts.

### The collision world's searches with an index

The collision searches (`gn_cwa`, `gn_cwb`; config `cwindex`, host `SA_CWI=0`) answer two nested list walks from an
index built per run, leaving what the walk leaves, including its instruction count and the idle detector's state.
`SA_CWI_ORACLE=1` compares every answer with the walk.

### The list walks in closed form

Config `walkcf` (default 7: 1 `gn_listc`, 2 `gn_liste`, 4 `g2_walk`; host `SA_WALKCF`). A run of these searches is
answered in one pass, then one write of what the node-by-node walk leaves, with the instruction count by formula and the
idle detector after its branches (`idle_after`). Only when every node is in one main-RAM mirror, the walk has at most
`WCF_MAX` branches and fits the slice; otherwise the walk runs. `g2_walk` keeps its float state by running the same
helpers in the same order. `SA_WALK_ORACLE=1` compares every answer with the interpreter, `SA_WALK_FUZZ=n` drives the
natives on forged lists, and `SA_WALK_PLANT=k` plants a fault. After any change run the gate `walk-fuzz`: it is the
only check of endings no recording reaches.

### Card waits and matrices

`gn_vmuwait`: a save spins in a card-status loop whose passes store the same word, so the idle detector never ends it;
the block runs one pass and counts the rest that fit, ending the slice on the same instruction.

`matrix_native.c`: each matrix call is one segment that runs only if it fits and every access is in plain RAM.

## The second game set

`game_native2.c`, behind an entry filter (`g_g2_bits`): the mesh-set loop, the model draw entries, Kamui context save
and restore, the proximity walk, `atanf`, `asinf`, `atan2`. The ADX decoder is middleware and stays generated code. Calls
out of a block leave with pc = callee; once-per-call code calls `sh4_ops.h` handlers with constant opcodes. The self-test
(`-DGAME2_SELFTEST`) re-runs sampled calls in the interpreter; `SA_GAME_NATIVE2_MASK` keeps only some families.

## The SHC division helpers

`shcdiv_native.c`: `__divls`, `__divlu`, `__modls`, `__modlu` as closed forms for the registers, stack words and cost; a
zero divisor goes to the interpreter. `-DNATIVE_SELFTEST` samples them (`SA_DV_EVERY`, `SA_DV_FIRST`).
