#!/bin/sh
# Build and run the headless PC test runner against the local game data.
# usage: tools/run_host.sh [frames]      build, then run that many fields (default 240);
#                                        the last picture goes to build/host/out.ppm
#        tools/run_host.sh --build-only  build only
#        tools/run_host.sh --help        this text
# env:   CLANG         the compiler (environment or tools/local.env), else clang on PATH, else Visual Studio's
#                      LLVM clang (named on a printed line)
#        EXTRA_CFLAGS  more compiler flags, e.g. -DSA_INTERP_PROFILE or -DNATIVE_TEST_EXITS
#        OUT           the runner's path (default build/host/sarecomp-host.exe; build/host-fast/... for the untimed set)
#        RECOMP_DIR    the generated tables (default source/recomp, the exact set); source/recomp_fast (made by
#                      tools/regen_tables.sh --untimed) builds the runner of the fast set, the apps' untimed set:
#                      -DSA_FAST_UNTIMED, fast mode only (docs/design/fast-generated-set.md)
#        CONTENT       the folder with the RAM snapshot (default SA_CONTENT; else the newest content-* folder the
#                      PC installer wrote, named on a printed line: tools/localenv.sh sa_content)
#        GDI           the disc image (default SA_GDI; both settings live in tools/local.env)
#        SA_*          the runner's switches (source/platform/host/main.c), e.g. SA_PRESS_START=1
#                      taps START now and then
# The runner writes build/host/* relative to the folder it runs in: this script
# runs it in the repository.
case "${1:-}" in -h|--help) sed -n '2,/^cd /p' "$0" | sed '$d'; exit 0 ;; esac
cd "$(dirname "$0")/.." || exit 1
. "$PWD/tools/localenv.sh"
if [ -n "$CLANG" ]; then
    CL=$CLANG
elif CL=$(command -v clang 2>/dev/null); then
    :
else
    CL="/c/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang.exe"
    [ -x "$CL" ] || { echo "run_host.sh: no clang found (set CLANG in tools/local.env or the environment)" >&2; exit 1; }
    echo "run_host.sh: CLANG is not set and no clang is on PATH: using $CL" >&2
fi
RD=${RECOMP_DIR:-source/recomp}
RECOMP_FLAGS=""
# an untimed set (docs/design/fast-generated-set.md) by its stamp: 259 --untimed, 515 --untimed --slices
if grep -q '^#define SH4GEN_ABI 259$' "$RD/recomp_table.c" 2>/dev/null; then
    RECOMP_FLAGS="-DSA_FAST_UNTIMED"; OUT=${OUT:-build/host-fast/sarecomp-host.exe}
elif grep -q '^#define SH4GEN_ABI 515$' "$RD/recomp_table.c" 2>/dev/null; then
    RECOMP_FLAGS="-DSA_FAST_UNTIMED -DSA_FAST_SLICES"; OUT=${OUT:-build/host-fast/sarecomp-host.exe}
fi
# a set made with --links (SH4GEN_LINKS, docs/design/fast-generated-set.md "Direct links") gets its direct links; SA_NO_LINKS=1 builds the
# same set with the plain chain in every RECOMP_LINK (the A/B build)
if grep -q '^#define SH4GEN_LINKS 1$' "$RD/recomp_table.c" 2>/dev/null && [ "${SA_NO_LINKS:-}" != 1 ]; then
    RECOMP_FLAGS="$RECOMP_FLAGS -DSA_FAST_LINKS"
    # call links (SH4GEN_CLINKS), only with the direct links
    if grep -q '^#define SH4GEN_CLINKS 1$' "$RD/recomp_table.c"; then RECOMP_FLAGS="$RECOMP_FLAGS -DSA_FAST_CLINKS"; fi
fi
OUT=${OUT:-build/host/sarecomp-host.exe}
mkdir -p build/host "$(dirname "$OUT")"
if [ ! -f "$RD/recomp_table.c" ]; then
    RECOMP_FLAGS="-DRECOMP_EMPTY"
    echo "run_host.sh: WARNING: no $RD/recomp_table.c: this runner has no recompiled blocks" \
         "(RECOMP_EMPTY), so a 'recompiled' run is the interpreter" >&2
fi
# -ffp-contract=off: no fused multiply-add, or the host stops matching the 3DS (docs/design/sh4-fpu.md)
# The function tier's files (recomp_fblocks_NN.c, tools/recomp/sh4gen_func.py) also get -frounding-math, as in
# the Makefile: no rounding-dependent FPU operation is evaluated at compile time (in round-to-nearest)
# where the guest may round to zero (docs/design/function-tier.md "Function tier"). They are compiled first, into
# objects in a folder of this build (a relative path: no spaces).
FBD=build/host/fblocks.$$
FBO=""
for f in "$RD"/recomp_fblocks_*.c; do
    [ -f "$f" ] || continue
    mkdir -p "$FBD" || exit 1
    o=$FBD/$(basename "${f%.c}").o
    "$CL" -O2 -g -std=c11 -Isource $RECOMP_FLAGS -Wall -ffp-contract=off -frounding-math -D_CRT_SECURE_NO_WARNINGS \
        $EXTRA_CFLAGS -c "$f" -o "$o" || { rm -f "$FBD"/*.o; rmdir "$FBD"; exit 1; }
    FBO="$FBO $o"
done
# the core's files in basename order across its folders (the link order of the one folder it was before)
CORE_C=$(ls source/core/*.c source/core/*/*.c | awk -F/ '{print $NF, $0}' | LC_ALL=C sort | cut -d' ' -f2)
"$CL" -O2 -g -std=c11 -Isource $RECOMP_FLAGS -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS \
    $EXTRA_CFLAGS $CORE_C $(ls "$RD"/*.c 2>/dev/null | grep -v '/recomp_fblocks_') \
    source/platform/host/*.c $FBO -o "$OUT"
RC=$?
[ -z "$FBO" ] || { rm -f "$FBD"/*.o; rmdir "$FBD"; }
[ $RC = 0 ] || exit 1
[ "$1" = "--build-only" ] && { echo "built $OUT"; exit 0; }
sa_content
[ -n "$CONTENT" ] || sa_require SA_CONTENT "the folder with the RAM snapshot postpal-main-ram.bin"
GDI=${GDI:-${SA_GDI:-}}
[ -n "$GDI" ] || sa_require SA_GDI "the Dreamcast disc image, the .gdi file"
"$OUT" "$(cygpath -m "$CONTENT")" "$(cygpath -m "$GDI")" "${1:-240}" build/host/out.ppm
