# source/core/natives: hand-written exact replacements of hot game code

A native block runs in place of a hot routine of the game and leaves the guest exactly as the routine would; the gates
`native-exits` and `native-selftest` (`tools/gates.sh`) check them against the interpreter. `trifar`, `longline`
and `hidden` alone leave the instruction count out (docs/design/natives.md).

| Files | What |
|---|---|
| `ninja_native.c/h` | the Ninja library's basic-model draw path |
| `njdraw.c`, `ltclamp.h` | the switch of the draw path's second pass (`g_nj_draw`, a file of its own so that no natives' file moves) and the lighting's clamp in integer with its boot sample (checked by `tests/ltclamp_check.c`) |
| `texstrips.h` | a mesh set's textured strips in one piece, from the call to the return (config `njdraw`, bit 8), part of `ninja_native.c`; checked by `tests/texstrips_check.c` and `tests/njdraw_check.c` |
| `nearclip.h` | the near-clip walk and the triangle clipper as plain code (config `njclip`), part of `ninja_native.c`; checked by `tests/njcw_check.c` |
| `offscreen.h` | what lies outside the picture is not sent to the chip (config `offscreen`): the question on a model's points; used by `onepass_draw.h`, `ninja_native.c` and `nearclip.h`; checked by `tests/offscreen_check.c` and `tests/njcw_check.c` |
| `matrix_native.c/h` | the Ninja library's matrix functions |
| `matrix_leaf.c/h` | a lean form of fifteen of them (config `leaves`) for the calls as the game makes them; any other call goes to `matrix_native.c`. Checked by `tests/matrix_leaf_check.c` |
| `matrix_called.c` | the same text compiled once more as ordinary C functions: the called forms, by which whole functions call them ([docs/design/whole-functions.md](../../../docs/design/whole-functions.md)) |
| `game_native.c/h`, `game_native2.c/h` | other hot loops of the game and its libraries, in two sets picked from instruction profiles |
| `walkcf.c/h` | the switch of the searches in closed form (config `walkcf`) and the hooks of their host proof (`source/platform/host/walkcheck.c`; empty on the 3DS) |
| `onepass.c/h` | the routines `game_native2.c` answers in one go and their switch (config `onepass`; checked by `tests/onepass_check.c`) |
| `onepass_draw.h` | the same for the model draw's own steps, the loop over the mesh sets and a model's cull and frame (checked by `tests/onepass_draw_check.c`) |
| `onepass_arc.h` | the same for the maths library's asin and atan2 (checked by `tests/onepass_arc_check.c`, and by `tools/research/libm_check.c` on the game's own code) |
| `routines.c/h` | the small routines `game_native.c` answers with less work, their switch (config `routines`) and their host check against the interpreter (forged calls: `tests/routines_check.c`) |
| `trifar.h`, `trifar_guest.h`, `trifar.c` | the sphere query's far triangles (config `trifar`, the fast engine only): the test and its margins, a pure function; the loop's addresses; what the matrix push does with it. Proofs: `source/platform/host/tricheck.c`, `tests/trifar_check.c` |
| `longline.c/h` | a very long search along a line (config `routines`, bit 2048, the fast engine only): the matrix push goes on along it over the points out of the box's reach. Checked by `tests/longline_check.c` |
| `hidden.c/h`, `hidden_table.c/h` | the drawing work of a step that is not drawn (config `hidden_draw`, the fast engine only): what the matrix push does instead of it, and the table of what each piece leaves; and the inverse that nobody reads. The table is a generated file, `source/recomp/hidden_table.inc` (`tools/recomp/hiddentab.py make`, never committed); a build without it leaves nothing out. Proofs: `source/platform/host/hidcheck.c`, `tests/hidden_table_check.py` |
| `shcdiv_native.c/h` | the 32-bit division helpers of the SH C compiler runtime the game is linked with |
| `native_common.h` | helpers shared by the natives and the idle skip |
| `movie_native.c/h`, `pl_mpeg_sa.h`, `mpeg_swar.h` | the fast engine's native movie decoding: pl_mpeg adapted (`pl_mpeg_sa.h`, generated from `third_party/pl_mpeg` by `tools/packaging/pl_mpeg_sa_gen.py`) and its four-pixel averages |
