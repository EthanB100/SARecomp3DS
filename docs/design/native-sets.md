# Native sets

A native block is C code that replaces a run of generated or interpreted SH-4 code. The sets live in
`source/core/natives/`. They were chosen from a count of where the interpreter spent its time (the census tools in
`tools/research/census_*`, PC runner switch `SA_CENSUS=dir`). Every native is exact: at each exit
it leaves the same registers, memory, store queues and slice count as the interpreter would. It is used only while the
FNV-1a hashes of the code bytes it was written for match, so a changed overlay or a mod gets no native block.
`lookup_blocks` in `source/core/recomp.c` asks the sets in the order below, and the first one that answers wins.

| # | Source | What it holds | Left out by | In which builds |
|---|---|---|---|---|
| 1 | `movie_native.c` | the movie picture decoder (pl_mpeg adapted to Sofdec's rounding), at MPV's picture call `0x8CED7F2C`; asked only for addresses in `0x8CED0000`-`0x8CEDFFFF` | compiled only where `FAST_RT` is set or with `-DMOVIE_NATIVE` | both 3DS apps and the PC runner (fast mode) |
| 2 | `ninja_native.c` (`native_lookup`) | the Ninja model module: strip submit, transform, lighting, clipping | `-DNO_NATIVE_NINJA` | all |
| 3 | `game_native.c` | the first game set: short hot loops of 2 to 13 SH-4 instructions (the render-done and frame waits, collision and object list walks, binary search, Kamui's record search, fills and copies, PRS decompression, motion keys, the per-object visibility loop, normals) and the memory-card wait `gn_vmuwait` at 13 of the 24 card waits | `-DNO_NATIVE_GAME` | all |
| 4 | `game_native2.c` | the second game set: the mesh-set loop and its material routines, the model draw entries, Kamui context save and restore, the libm functions atanf, asinf and atan2 with its errno wrapper | `-DNO_NATIVE_GAME2` | all |
| 6 | `matrix_native.c` | the Ninja matrix library | `-DNO_NATIVE_MATRIX` | all |
| 7 | `shcdiv_native.c` | the SHC division helpers (the compiler runtime's `__divls`, `__divlu`, `__modls`, `__modlu`). | `-DNO_NATIVE_SHCDIV` | all |

`g_native_enabled = 0` (host: `SA_NO_NATIVE=1`) turns every set off at run time. The host also has `-DNATIVE_TEST_EXITS`
(random exits at segment heads; no state line may change) and sampled self-tests that re-run native calls in the
interpreter from a snapshot: `-DNATIVE_SELFTEST` (the SHC division helpers' calls; it switches on the self-test of the
second game set as well) and `-DGAME2_SELFTEST`. "First" and "second game set" in the documents mean `game_native.c` and
`game_native2.c`. The `#` column is only the lookup order. Two generated code sets are not in git either (`.gitignore`):
`source/recomp/*` (the exact set) and `source/recomp_fast/*` (the untimed set of the fast engine).
