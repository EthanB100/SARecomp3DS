# SH-4 FPU: rounding, denormals, fsca

The game runs the FPU with FPSCR `0x00040001`: round toward zero, denormals flushed. All guest float arithmetic runs on
the host FPU, so the host must behave the same. Rounded to nearest, about a quarter of the game's results differ and
the attract-mode Speed Highway demo, recorded on a Dreamcast, loses Sonic off the course.

## Rounding

While `sh4_run` runs guest code the host FPU rounds as FPSCR.RM says (`source/core/sh4.c`, "host FPU rounding"), set at
entry and whenever RM changes, back to nearest on return. Host code inside `sh4_run` that is not guest arithmetic (the
translucent sort, the renderer, the TA's sprite corner) brackets itself with `sh4_fpu_host_begin`/`end`. Directed
rounding is exact IEEE, so x86 and the 3DS agree bit for bit.

Compilers fold constant float maths in round-to-nearest, and with `c` declared `restrict` they can carry a constant
through registers into a later operation. The current tables have only folds that round the same either way. After
every regeneration run `tools/recomp/fpfold_check.py` and the gates on a runner built with
`EXTRA_CFLAGS=-frounding-math`. The function tier ([function-tier.md](function-tier.md)) and the whole functions
([whole-functions.md](whole-functions.md)) are always compiled with it.

## No fused multiply-add

`fmac`, `fipr`, `ftrv` and the natives' `a*b+c` are separate operations on the SH-4 and the 3DS, so every host build
passes `-ffp-contract=off` (`tools/run_host.sh` does; add it to any other host build).

## Denormals

The 3DS VFP always flushes to zero. The host runner sets FTZ and DAZ; `SA_FTZ=0` keeps denormals, and the host then no
longer matches.

## The sign of a flushed zero

The one known difference between the PC and the 3DS: a flushed tiny negative result is -0 on the SH-4 and the PC but
+0 on the New 3DS's VFP11, which also reads a subnormal operand as +0. No FPSCR setting changes it. It is rare and is why one of the hardware test's
31 checkpoints differs by one bit on a console: a spring in Sky Deck act 3 whose zero only the same update reads before
it is overwritten. A compare, `ftrc` or `fabs` cannot tell -0 from +0; `1/x`, `atan2` or an integer read could, and no
recording has shown it.

## fsca

`fsca` reads `g_fsca_sin`, a quarter-turn sine table of 16,385 floats built at boot with integer maths, so every host
gets the same bits; the other quadrants come from symmetry. It equals `(float)sin(double)` on every entry.
