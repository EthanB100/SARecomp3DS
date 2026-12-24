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
#        SA_OBJCACHE=0 builds without the store of compiled objects (tools/objbuild.py: its folder, its size);
#        SA_NO_LINKS=1 a set made with --links without its direct links (the A/B build)
#        SA_PYTHON     the Python 3 that runs tools/objbuild.py (else python)
# The runner writes build/host/* relative to the folder it runs in: this script
# runs it in the repository.
case "${1:-}" in -h|--help) sed -n '2,/^cd /p' "$0" | sed '$d'; exit 0 ;; esac
cd "$(dirname "$0")/.." || exit 1
. "$PWD/tools/localenv.sh"
RD=${RECOMP_DIR:-source/recomp}
if [ -z "${OUT:-}" ]; then
    # an untimed set (docs/design/fast-generated-set.md) by its stamp: 259 --untimed, 515 --untimed --slices
    if grep -qE '^#define SH4GEN_ABI (259|515)$' "$RD/recomp_table.c" 2>/dev/null; then OUT=build/host-fast/sarecomp-host.exe
    else OUT=build/host/sarecomp-host.exe; fi
fi
mkdir -p build/host
[ -f source/recomp/hidden_table.inc ] || echo "run_host.sh: no source/recomp/hidden_table.inc (tools/make_set.sh" \
    "makes it): this runner leaves no drawing work out, SA_HIDDEN=1 does nothing" >&2
# the compiler's flags, the set's switches and the link are tools/objbuild.py's
"${SA_PYTHON:-python}" -I tools/objbuild.py runner --recomp-dir "$RD" --out "$OUT" -- $EXTRA_CFLAGS || exit 1
[ "$1" = "--build-only" ] && { echo "built $OUT"; exit 0; }
sa_content
[ -n "$CONTENT" ] || sa_require SA_CONTENT "the folder with the RAM snapshot postpal-main-ram.bin"
GDI=${GDI:-${SA_GDI:-}}
[ -n "$GDI" ] || sa_require SA_GDI "the Dreamcast disc image, the .gdi file"
"$OUT" "$(cygpath -m "$CONTENT")" "$(cygpath -m "$GDI")" "${1:-240}" build/host/out.ppm
