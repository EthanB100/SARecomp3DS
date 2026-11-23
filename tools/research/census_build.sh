#!/bin/sh
# Build the native-port census runner (docs/design/native-sets.md): the host runner with -DSA_CENSUS and without
# the generated tables (-DRECOMP_EMPTY), so it is the pure SH-4 interpreter and compiles in about 20 seconds
# (no source/recomp needed). The census hooks are logging only; they are compiled in only here.
# usage: tools/research/census_build.sh [OUT]       default OUT: build/host/census-host.exe   (--help: this text)
# env:   CLANG         the compiler (environment or tools/local.env), else clang on PATH, else Visual Studio's
#                      LLVM clang (named on a printed line), as tools/run_host.sh
#        EXTRA_CFLAGS  more compiler flags
# Run it with SA_CENSUS=<dir> (tools/research/census_run.sh does, and sets the other switches).
case "${1:-}" in -h|--help) sed -n '2,/^cd /p' "$0" | sed '$d'; exit 0 ;; esac
cd "$(dirname "$0")/../.." || exit 1
. "$PWD/tools/localenv.sh"
if [ -n "$CLANG" ]; then
    CL=$CLANG
elif CL=$(command -v clang 2>/dev/null); then
    :
else
    CL="/c/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang.exe"
    [ -x "$CL" ] || { echo "census_build.sh: no clang found (set CLANG in tools/local.env or the environment)" >&2; exit 1; }
    echo "census_build.sh: CLANG is not set and no clang is on PATH: using $CL" >&2
fi
OUT=${1:-build/host/census-host.exe}
mkdir -p "$(dirname "$OUT")"
# -ffp-contract=off: no fused multiply-add, or the host stops matching the 3DS (docs/design/sh4-fpu.md)
"$CL" -O2 -g -std=c11 -Isource -DRECOMP_EMPTY -DSA_CENSUS -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS $EXTRA_CFLAGS \
    source/core/*.c source/core/*/*.c source/platform/host/*.c -o "$OUT" || exit 1
echo "built $OUT"
