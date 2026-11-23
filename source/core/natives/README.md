# source/core/natives: hand-written exact replacements of hot game code

A native block runs in place of a hot routine of the game and leaves the guest exactly as the routine would; the gates
`native-exits` and `native-selftest` (`tools/gates.sh`) check them against the interpreter.

| Files | What |
|---|---|
| `ninja_native.c/h` | the Ninja library's basic-model draw path |
| `njdraw.c`, `ltclamp.h` | the switch of the draw path's second pass (`g_nj_draw`, a file of its own so that no natives' file moves) and the lighting's clamp in integer with its boot sample (checked by `tests/ltclamp_check.c`) |
| `matrix_native.c/h` | the Ninja library's matrix functions |
| `game_native.c/h`, `game_native2.c/h` | other hot loops of the game and its libraries, in two sets picked from instruction profiles |
| `walkcf.c/h` | the switch of the collision list walks in closed form (config `walkcf`) and the hooks of their host proof (`source/platform/host/walkcheck.c`; empty on the 3DS) |
| `shcdiv_native.c/h` | the 32-bit division helpers of the SH C compiler runtime the game is linked with |
| `native_common.h` | helpers shared by the natives and the idle skip |
| `movie_native.c/h`, `pl_mpeg_sa.h`, `mpeg_swar.h` | the fast engine's native movie decoding: pl_mpeg adapted (`pl_mpeg_sa.h`, generated from `third_party/pl_mpeg` by `tools/packaging/pl_mpeg_sa_gen.py`) and its four-pixel averages |
