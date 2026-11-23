#!/bin/bash
# Remake the hot block of source/platform/3ds/textorder.ld (the hand-written code placed first in .text, B02;
# docs/design/hand-written-layout.md "Hand-written code: flags and layout") from a host profile of the fast engine.
#
# usage: tools/layout/handorder_regen.sh [--work DIR] [--objs DIR]... [--profiles-only | --list-only] [--no-write]
#   --work DIR   the instrumented runner, the exact reference runner, the runs and their coverage (default
#                build/handorder; game-derived, never commit)
#   --objs DIR   a 3DS build directory whose hand-written objects give the section names (default
#                build/3ds-fast-hwtest, then build/3ds-fast when they exist): build the apps first
#   --profiles-only  steps 1-3;  --list-only  step 4 from the coverage already in the work folder
#   --no-write   print the report only
# Steps (at most two emulators at once, SA_NO_RENDER=1; about 10 minutes the first time, the runner builds dominate):
#   1. the instrumented fast runner: source/core and source/platform/host with clang's source-based coverage
#      (-fprofile-instr-generate -fcoverage-mapping), the generated F2s set (source/recomp_fast) plain
#   2. the exact reference runner (build/host-style, source/recomp): its step logs lock the fast runs, as in
#      tools/layout/linkorder_regen.sh
#   3. play3b and the session: the exact run (SA_STEPHASH), then the fast run locked to it (SA_FAST, SA_STEPLOCK) with
#      the counters; attract1 in fast mode from boot; llvm-profdata merge, llvm-cov export -> cov.json each.
#      "replay: FAILED" at the checkpoints of the fast runs is expected (the exact log's hashes cannot match)
#   4. tools/layout/handorder.py with the three coverages (weights 1, 1, 0.5), the sound chip's and the movie decoder's
#      objects left out (other cores), the libc/libm functions the hot code calls, and --write
# env: CONTENT, GDI as tools/run_host.sh; TRACE (default build/trace, in a worktree the main checkout's);
#      SESSION (default SA_SESSION: an extra recorded session folder with log.txt and host/scenes.txt; its length is
#      the scene map's last field; skipped when missing)
REPO=$(cd "$(dirname "$0")/../.." && pwd)
. "$REPO/tools/localenv.sh"
cd "$REPO" || exit 1
WORK=; OBJS=(); STEPS=all; WRITE=1
while [ $# -gt 0 ]; do
    case $1 in
    --work) WORK=$2; shift 2 ;;
    --objs) OBJS+=("$2"); shift 2 ;;
    --profiles-only) STEPS=profiles; shift ;;
    --list-only) STEPS=list; shift ;;
    --no-write) WRITE=; shift ;;
    -h|--help) sed -n '2,/^REPO=/p' "$0" | sed '$d'; exit 0 ;;
    *) echo "handorder_regen.sh: unknown argument $1" >&2; exit 64 ;;
    esac
done
[ -n "$WORK" ] || WORK=$REPO/build/handorder
if [ ${#OBJS[@]} = 0 ]; then
    for d in build/3ds-fast-hwtest build/3ds-fast; do [ -d "$d" ] && OBJS+=("$d"); done
fi
[ ${#OBJS[@]} -gt 0 ] || { echo "handorder_regen.sh: no 3DS build directory (build an app first, or --objs)" >&2; exit 64; }
if [ -z "$TRACE" ]; then
    TRACE=$REPO/build/trace
    [ -f "$TRACE/play3b_log.txt" ] || TRACE=$(cd "$(git -C "$REPO" rev-parse --git-common-dir)/.." && pwd)/build/trace
fi
SESSION=${SESSION:-${SA_SESSION:-}}
SESSION_N=   # the session's length: the end of its scene map (made by replaying the whole session)
[ -f "$SESSION/host/scenes.txt" ] && SESSION_N=$(tail -1 "$SESSION/host/scenes.txt" | cut -d' ' -f2)
sa_content
GDI=${GDI:-${SA_GDI:-}}
[ -n "$GDI" ] || sa_require SA_GDI "the Dreamcast disc image, the .gdi file"
# clang as tools/run_host.sh finds it (CLANG, else on PATH, else Visual Studio's); llvm-profdata and llvm-cov sit next to it
CL=${CLANG:-$(command -v clang 2>/dev/null)}
CL=${CL:-"/c/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang.exe"}
LLVMBIN=$(dirname "$CL")
PY=python; "$PY" -c "import sys" >/dev/null 2>&1 || PY=py
mkdir -p "$WORK/obj" "$WORK/objp" || exit 1
WORK=$(cd "$WORK" && pwd)
m() { cygpath -m "$1"; }
PROF=$WORK/prof_fast.exe
REF=$WORK/ref_exact.exe

if [ "$STEPS" != list ]; then
    [ -d source/recomp_fast ] || { echo "handorder_regen.sh: no source/recomp_fast (the F2s set)" >&2; exit 64; }
    [ -d source/recomp ] || { echo "handorder_regen.sh: no source/recomp (the exact set)" >&2; exit 64; }
    [ -d "$CONTENT" ] && [ -f "$GDI" ] || { echo "handorder_regen.sh: no content folder or disc image (SA_CONTENT, SA_GDI)" >&2; exit 64; }
    FLAGS="-O2 -std=c11 -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -w"
    echo "handorder_regen: instrumented fast runner"
    for f in source/recomp_fast/*.c; do
        b=$(basename "$f" .c)
        [ -f "$WORK/obj/$b.o" ] && [ "$WORK/obj/$b.o" -nt "$f" ] && continue
        extra=""; case $b in recomp_fblocks_*) extra=-frounding-math ;; esac
        "$CL" $FLAGS $extra -c "$f" -o "$WORK/obj/$b.o" || exit 1
    done
    for f in source/core/*.c source/core/*/*.c source/platform/host/*.c; do
        "$CL" $FLAGS -fprofile-instr-generate -fcoverage-mapping -c "$f" -o "$WORK/objp/$(basename "$f" .c).o" || exit 1
    done
    "$CL" $FLAGS -fprofile-instr-generate "$WORK"/obj/*.o "$WORK"/objp/*.o -o "$PROF" || exit 1
    echo "handorder_regen: exact reference runner"
    OUT=$REF RECOMP_DIR=source/recomp sh "$REPO/tools/run_host.sh" --build-only > "$WORK/ref_build.txt" 2>&1 ||
        { tail -20 "$WORK/ref_build.txt"; exit 1; }

    clean=()
    for v in $(compgen -e); do case $v in SA_*) clean+=(-u "$v") ;; esac; done
    rec() { # NAME LOG FIELDS [exact]: the runs of one recording, in WORK/NAME
        local name=$1 log=$2 n=$3 d=$WORK/$1 lock=()
        rm -rf "$d"; mkdir -p "$d/ref" "$d/fast"
        if [ -n "$4" ]; then
            (cd "$d/ref" && env "${clean[@]}" SA_NO_RENDER=1 SA_REPLAY="$(m "$log")" SA_STEPHASH=ref.log "$REF" "$(m "$CONTENT")" "$(m "$GDI")" "$n" > out.txt 2>&1)
            lock=(SA_STEPHASH=fast.log SA_STEPLOCK="$(m "$d/ref/ref.log")")
        fi
        (cd "$d/fast" && env "${clean[@]}" SA_NO_RENDER=1 SA_FAST=1 SA_REPLAY="$(m "$log")" "${lock[@]}" \
            LLVM_PROFILE_FILE="$(m "$d/fast")/p_%p.profraw" "$PROF" "$(m "$CONTENT")" "$(m "$GDI")" "$n" > out.txt 2>&1)
        "$LLVMBIN/llvm-profdata.exe" merge -o "$d/all.profdata" "$d"/fast/p_*.profraw &&
            "$LLVMBIN/llvm-cov.exe" export "$PROF" -instr-profile="$(m "$d/all.profdata")" --format=text > "$d/cov.json"
        rm -f "$d"/fast/p_*.profraw
        echo "  $name: $(ls -la "$d/cov.json" 2>/dev/null | awk '{print $5}') bytes of coverage"
    }
    echo "handorder_regen: profiles"
    [ -z "$SESSION_N" ] || cp "$SESSION/log.txt" "$WORK/session_log.txt" 2>/dev/null
    rec play3b "$TRACE/play3b_log.txt" 31835 exact &
    [ -n "$SESSION_N" ] && [ -f "$WORK/session_log.txt" ] && rec session "$WORK/session_log.txt" "$SESSION_N" exact &
    wait
    rec attract1 "$TRACE/attract1_log.txt" 78000
fi
[ "$STEPS" != profiles ] || { echo "handorder_regen: coverage done in $WORK"; exit 0; }

echo "handorder_regen: the list"
COV=()
for r in "play3b|1|31835" "session|1|${SESSION_N:-0}" "attract1|0.5|78000"; do
    IFS='|' read -r name w n <<< "$r"
    [ -s "$WORK/$name/cov.json" ] && COV+=(--cov "$(m "$WORK/$name/cov.json")" "$w" "$n")
done
[ ${#COV[@]} -gt 0 ] || { echo "handorder_regen.sh: no coverage in $WORK" >&2; exit 1; }
OB=(); for d in "${OBJS[@]}"; do OB+=(--objs "$d"); done
W=(); [ -z "$WRITE" ] || W=(--write source/platform/3ds/textorder.ld)
"$PY" -I tools/layout/handorder.py "${COV[@]}" "${OB[@]}" \
    --skip-obj aica.o,arm7.o,movie_native.o \
    --keep aica_post,aica_aram_write,aica_read,aica_write,aica_sync_slow \
    --share 0.99 --touch 0.25 \
    --libs memcpy,memset,memmove,memcmp,sqrtf,sqrt,__ieee754_sqrtf,__ieee754_sqrt,qsort \
    "${W[@]}" --report | tee "$WORK/handorder_report.txt" | tail -3
