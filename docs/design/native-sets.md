# Native sets

A native block is C that runs in place of a hot stretch of the game's code, in `source/core/natives/`;
[natives.md](natives.md) has the rules and details. Every native is exact: at each exit it leaves the registers, memory,
store queues and slice count the interpreter would (three exceptions, in the fast engine: `trifar.c`, `longline.c`
and `hidden.c`, below). It is used only while an FNV-1a hash of its code bytes matches, so a changed overlay or a mod
runs generated code instead.

`lookup_blocks` in `source/core/recomp.c` asks the sets in this order:

| Source | Holds | Compiled out by |
|---|---|---|
| `movie_native.c` | the movie picture decoder, for `0x8CED0000`-`0x8CEDFFFF` only | built only with `FAST_RT` or `-DMOVIE_NATIVE` |
| `trails.c` | the library's two calls for loose polygons in the world, the steps of Tails' trails, simple models without textures and light | - |
| `ninja_native.c` | the Ninja model draw: strip submit, transform, lighting, clipping | `-DNO_NATIVE_NINJA` |
| `game_native.c` | short hot loops and small routines: waits, searches, copies, PRS, card waits, paths, object distances, pairs of objects, small sprites and their headers, level pieces that can move (`pieces.h`), the library's lights (`lights.h`) | `-DNO_NATIVE_GAME` |
| `game_native2.c` | the mesh-set loop, model draw entries, Kamui context, a morphing model's vertex normals, `atanf`, `asinf`, `atan2` | `-DNO_NATIVE_GAME2` |
| `matrix_native.c` | the Ninja matrix library | `-DNO_NATIVE_MATRIX` |
| `shcdiv_native.c` | the SH C compiler's division helpers | `-DNO_NATIVE_SHCDIV` |

After the sets come the generated blocks. Where a whole function begins, the lookup gives out that function in the block's
place ([whole-functions.md](whole-functions.md), "In").

`matrix_leaf.c` holds a lean form of fifteen of `matrix_native.c`'s routines, for the calls as the game makes them
([natives.md](natives.md), "The matrix library's leaves"). `matrix_called.c` is the same text as ordinary C functions, by
which whole functions call these routines ([whole-functions.md](whole-functions.md), "Calls").
`walkcf.c`, `njdraw.c`, `onepass.c` and `routines.c` (with its host check) hold only run-time switches, in files of their
own so a new global moves no other code.
`trifar.c` is no block of its own: the fast engine's matrix push calls it for the sphere query, which then steps over the
triangles out of reach without counting their instructions ([natives.md](natives.md), "The sphere query's far
triangles"). `longline.c` does the same for the points of a very long line ([natives.md](natives.md), "A very long
line"). `hidden.c` is none either: the same push calls it in a step of the game that is not drawn, and it leaves the
drawing work out by a table made from the disc, `source/recomp/hidden_table.inc` (the same file, "The work of the step
that is not drawn").

`g_native_enabled = 0` (host `SA_NO_NATIVE=1`) turns every set off. `-DNATIVE_TEST_EXITS` takes random exits;
`-DNATIVE_SELFTEST` and `-DGAME2_SELFTEST` re-run sampled calls in the interpreter. The gates `native-exits` and
`native-selftest` run these ([TESTING.md](../TESTING.md)).

## The census

The sets were chosen from a census of where the interpreter spends its time. `tools/research/census_build.sh` builds a
host runner with `-DSA_CENSUS`; with `SA_CENSUS=dir` it logs, per scene category, hardware accesses by guest PC, poll
loops, readers and writers of the draw path's scratch RAM, odd control flow and every function entry with its callers.
`census_run.sh`, `census_report.py` and `census_funcs.py` run and read it. Hooks: `source/core/census.h`,
`source/platform/host/census.c`. Research logging only.
