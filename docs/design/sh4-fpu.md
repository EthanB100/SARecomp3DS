# SH-4 FPU: rounding, denormals, fsca

SA runs the SH-4 FPU with FPSCR 0x00040001: round toward zero (RM = 1) and
denormals flushed (DN = 1). Guest float arithmetic (interpreter, generated
blocks and native blocks alike) runs on the host FPU, so:

- **Rounding.** While `sh4_run` executes guest code the host FPU rounds as
  FPSCR.RM says: MXCSR.RC = 11 on x86, FPSCR.RMode (bits 23:22) = 11 on the
  3DS VFP for RM = 1 (`sh4.c`, "host FPU rounding"). It is set when `sh4_run`
  starts and whenever an instruction changes RM, and put back to nearest when
  `sh4_run` returns. Host code that runs inside `sh4_run` but is not guest
  arithmetic brackets itself with `sh4_fpu_host_begin/end`: STARTRENDER's
  sort and the platform renderer (citro3d included), and the TA's sprite
  corner. The TA's float-colour conversion is integer maths, the same in any
  mode. Directed rounding is exact IEEE on both hosts, so x86 and the 3DS
  still agree bit for bit (but for the sign of a flushed zero, under
  "Denormals" below). With everything rounded to nearest, about a
  quarter of the game's single-precision results differed from
  hardware, and the attract-mode Speed Highway demo (inputs recorded on a
  real Dreamcast) lost Sonic off the course at 00:21 instead of finishing.
  Compilers fold float maths on compile-time constants in round-to-nearest.
  The generator need not change for that to happen: the CPU pointer `c` is
  `restrict`, so the compiler itself carries a constant through the
  registers (`mov #imm`, `lds fpul`, `float`, or `fldi1`) into a later FPU
  operation and folds it. The current tables have 84 operations whose
  operands are all constants (fldi1 + fadd = 2.0, 0 + 0, sqrtf(2.0f)), all
  exact or rounding the same either way (none whose round-to-nearest and
  round-to-zero results differ), so they are built without
  `-frounding-math` (a host build with it gave the same 5,600 state lines).
  Any regeneration (new traces, a modded disc) can bring in a folded
  operation that rounds differently, in code the 5,600-frame gate may never
  reach, so re-check after every regeneration: build the host runner with
  `EXTRA_CFLAGS=-frounding-math` and run the gates on it
  (`EXTRA_CFLAGS=-frounding-math tools/gates.sh`), which must give the same
  results as the normal build.
- **Denormals.** The 3DS VFP always runs flush-to-zero (libctru's FPSCR
  0x03000000), which is what DN = 1 asks for (but for a zero's sign, next item). The host runner sets FTZ and
  DAZ by default; `SA_FTZ=0` (or `SA_NO_FTZ=1`) keeps IEEE denormals, for
  experiments only: the host then no longer matches the 3DS.
- **The sign of a flushed zero.** The one known difference between the PC
  and the 3DS. A non-zero result smaller than 2^-126 is flushed to zero. The
  SH-4 (DN = 1) and the PC (SSE's flush-to-zero) keep its sign, so a tiny
  negative result becomes -0 (0x80000000). The New 3DS's VFP11 in its
  flush-to-zero mode gives **+0** instead, and it also reads a subnormal
  operand as +0. The interpreter, the generated code and the natives on one
  host share that host's FPU mode, so each host agrees with itself, and the
  PC agrees with the SH-4. It is rare: in the yardstick recording (24,431
  fields) a negative result is flushed 7 times, all in one function of Sky
  Deck act 3 (a damped spring that settles towards zero), and in a
  31,835-field recording of play once, with no difference at any of its
  checkpoints. The yardstick's spring stores one such zero: on a console
  its checkpoint at field 7249 differs in the RAM column by that one bit
  (`check: frame 7249 replay MISMATCH`, `hashes 30/31 bad 1` on the
  `end:` line), and every other checkpoint, poke and arrival matches. That
  zero cannot reach the game there: until the stage's respawn writes the
  word again (field 7264), only the same spring update reads it, and a
  compare, `ftrc` or `fabs` cannot tell -0 from +0. A zero's sign could
  matter through `1/x`, `atan2` or a read of the bit as an integer; no
  recording has shown it. No FPSCR setting changes this on the VFP11; a
  repair would put the sign right in software after each result that is
  zero ([ROADMAP.md](../ROADMAP.md)).
- **No fused multiply-add.** `fmac`, `fipr`, `ftrv` and the native blocks'
  `a*b+c` are separate multiplies and adds, rounded each, on the SH-4 and in
  the 3DS build (VFPv2's `vmla` is chained, not fused). A compiler allowed
  to contract them into FMA instructions (a host build with `-march=native`,
  or any FMA target) silently stops matching 3DS recordings, so host builds
  pass `-ffp-contract=off`: `tools/run_host.sh`, and through it
  `tools/gates.sh` (add it by hand to any other host build command).
  Baseline x86-64 has no FMA, so builds without the flag match today.
- **fsca** reads `g_fsca_sin`, sin of the first quarter turn in 16,385 floats,
  built at boot in Q62 fixed point with integer maths only, so every host gets
  the same bits whatever its libm or rounding mode; the other quadrants come
  from symmetry, with exact 0 and +-1 at half and quarter turns. The table
  equals `(float)sin(double)` on all 16,385 entries; the libm path it
  replaces gave tiny non-zero values (6e-17) at half turns, the only 3 of the
  131,072 sin/cos results that change, and it depended on UCRT and newlib
  agreeing.
