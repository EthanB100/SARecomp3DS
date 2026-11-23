#!/bin/bash
# Make the function tier's list (docs/design/function-tier.md "Function tier"): block profiles of recordings on a
# -DRECOMP_NO_CHAIN host runner (every block returns to the dispatcher, which logs it: SA_BLKPROF),
# then tools/recomp/sh4func_prof.py. The list is game-derived: it lives in build/trace (never in git), where
# tools/regen_tables.sh picks it up.
#
# usage: tools/recomp/funcprof.sh [--fast] [--out FILE] [--work DIR] [--budget-kb N] [--exe EXE] [--ref-exe EXE]
#                          [--trace DIR] [--session DIR ...] [--cover LIST ...]
#   --fast         the FAST SET'S list: profile the fast engine's own sessions, on the
#                  untimed set source/recomp_fast (F2s), see "Fast mode" below
#   --out FILE     the list (default build/trace/funcs.txt; with --fast WORK/funcs_fast.txt, so that the
#                  trace folder's list stays as it is: regen_tables.sh --funcs FILE takes it)
#   --work DIR     the runner and the profiles (default build/funcprof, with --fast build/funcprof-fast)
#   --budget-kb N  estimated ARM code of the functions (default 900; sh4func_prof.py --budget-kb). Every
#                  KB of code is a KB less linear memory on the 3DS (textures): docs/design/threaded-tier.md
#   --exe EXE      a -DRECOMP_NO_CHAIN runner of this tree already built (default: tools/run_host.sh
#                  builds WORK/prof.exe; with --fast the untimed set's, WORK/prof_fast.exe)
#   --ref-exe EXE  --fast only: the exact runner (source/recomp) whose step logs lock the input of the fast
#                  recordings (default: built as WORK/ref.exe)
#   --trace DIR    the recordings (default build/trace, in a worktree the main checkout's): play3b_log.txt with
#                  play3_scenes.txt and attract1_log.txt with attract1_scenes.txt are always profiled
#   --session DIR  also a recorded session folder (DIR/log.txt, its scene map DIR/host/scenes.txt), e.g.
#                  the folder SA_SESSION names (tools/local.env; the scripts read it, an interactive shell does not)
#   --cover LIST   after the choice, sh4func_prof.py --cover: how much of the profile an existing list (for
#                  example the installed build/trace/funcs.txt) covers, by category; repeatable
# env: CONTENT, GDI as tools/run_host.sh
# The profiles run with the installed tables (source/recomp: sh4func_prof.py reads their blocks) and the
# tier off (SA_NO_FUNCS=1), one runner at a time; each replay must end OK. The list keys members by
# (pc, code hash, bytes), so it outlives a regeneration for the code that did not change. Then:
#     tools/regen_tables.sh --install .        (with TRACE/funcs.txt: the tier is generated too)
# Fast mode (--fast; tools/layout/linkorder_regen.sh does the same for the link order): a fast run is not an
# exact run (its fields fall on other game frames), so the exact recordings cannot be profiled as they are.
#   1. the exact runner replays play3b and each --session with SA_STEPHASH (the step logs);
#   2. the untimed-set runner replays each of them in fast mode step-locked to that log (SA_STEPLOCK) and
#      RECORDS it (SA_FRAMELOG, with the game-state scene map SA_SCENELOG); attract1 is recorded from boot;
#   3. the scene maps become one category per level (tools/layout/linkorder_scenes.py);
#   4. each fast recording is replayed (the runner enters fast mode by itself) with the tier off and
#      SA_BLKPROF: the profile of what the fast engine runs (natives, native movies and the untimed set's
#      blocks as they are today);
#   5. sh4func_prof.py --table source/recomp_fast: the same method and numbers as the exact list.
# A recording that is already in WORK (rec_NAME/log.txt with its "engine: fast" line, NAME_levels.txt) and an exact
# run's step log (ref_NAME/ref.log) are reused: delete them to make them again. The recordings and profiles are game-derived: never commit them.
set -e
REPO=$(cd "$(dirname "$0")/../.." && pwd)
. "$REPO/tools/localenv.sh"
OUTF=
WORK=
BUDGET=900
EXE=
REFEXE=
TRACE=
FAST=0
SESS=()
COVER=()
while [ $# -gt 0 ]; do
    case $1 in
    --fast) FAST=1; shift ;;
    --out) OUTF=$2; shift 2 ;;
    --work) WORK=$2; shift 2 ;;
    --budget-kb) BUDGET=$2; shift 2 ;;
    --exe) EXE=$2; shift 2 ;;
    --ref-exe) REFEXE=$2; shift 2 ;;
    --trace) TRACE=$2; shift 2 ;;
    --session) SESS+=("$2"); shift 2 ;;
    --cover) COVER+=("$2"); shift 2 ;;
    -h|--help) sed -n '2,/^set -e/p' "$0" | sed '$d'; exit 0 ;;
    *) echo "funcprof.sh: unknown argument $1" >&2; exit 64 ;;
    esac
done
if [ "$FAST" = 1 ]; then
    TABLE=source/recomp_fast
    [ -n "$WORK" ] || WORK=$REPO/build/funcprof-fast
    [ -n "$OUTF" ] || OUTF=$WORK/funcs_fast.txt
else
    TABLE=source/recomp
    [ -n "$WORK" ] || WORK=$REPO/build/funcprof
    [ -n "$OUTF" ] || OUTF=$REPO/build/trace/funcs.txt
fi
if [ -z "$TRACE" ]; then   # a worktree has no build/trace: the main checkout's then
    TRACE=$REPO/build/trace
    [ -f "$TRACE/play3b_log.txt" ] || TRACE=$(cd "$(git -C "$REPO" rev-parse --git-common-dir)/.." && pwd)/build/trace
fi
mkdir -p "$WORK"
WORK=$(cd "$WORK" && pwd)
TRACE=$(cd "$TRACE" && pwd)
[ -f "$REPO/$TABLE/recomp_table.c" ] || { echo "funcprof.sh: no $TABLE tables" >&2; exit 64; }
sa_content
GDI=${GDI:-${SA_GDI:-}}
[ -n "$GDI" ] || sa_require SA_GDI "the Dreamcast disc image, the .gdi file"
[ -n "$CONTENT" ] && [ -d "$CONTENT" ] || { echo "funcprof.sh: no content folder (set SA_CONTENT in tools/local.env, or CONTENT)" >&2; exit 64; }
m() { cygpath -m "$1"; }
if [ -z "$EXE" ]; then
    if [ "$FAST" = 1 ]; then EXE=$WORK/prof_fast.exe; RD=$TABLE; else EXE=$WORK/prof.exe; RD=source/recomp; fi
    echo "funcprof: building $EXE (-DRECOMP_NO_CHAIN, $RD)"
    OUT=$EXE RECOMP_DIR=$RD EXTRA_CFLAGS="-DRECOMP_NO_CHAIN" sh "$REPO/tools/run_host.sh" --build-only > "$WORK/build.txt" 2>&1 ||
        { cat "$WORK/build.txt" >&2; exit 1; }
fi
EXE=$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")
if [ "$FAST" = 1 ]; then   # the exact runner of the step logs (an untimed runner runs only in fast mode)
    if [ -z "$REFEXE" ]; then
        REFEXE=$WORK/ref.exe
        echo "funcprof: building the exact reference runner $REFEXE"
        OUT=$REFEXE RECOMP_DIR=source/recomp sh "$REPO/tools/run_host.sh" --build-only > "$WORK/ref_build.txt" 2>&1 ||
            { cat "$WORK/ref_build.txt" >&2; exit 1; }
    fi
    REFEXE=$(cd "$(dirname "$REFEXE")" && pwd)/$(basename "$REFEXE")
fi
PROFS=()

# run NAME FIELDS VAR=value ...: the runner (or $RUN_EXE) in WORK/NAME with only these SA_ switches (and
# SA_NO_RENDER=1); its output in WORK/NAME/out.txt, its exit code in WORK/NAME/rc. A nonzero exit is no error
# here: a fast run of an exact log ends "replay: FAILED" (its fields are not the exact run's), and still records.
run() {
    local d=$WORK/$1 n=$2 v clean=() rc
    shift 2
    rm -rf "$d"; mkdir -p "$d"
    for v in $(compgen -e); do case $v in SA_*) clean+=(-u "$v") ;; esac; done
    local t0=$SECONDS
    (cd "$d" && env "${clean[@]}" SA_NO_RENDER=1 "$@" "${RUN_EXE:-$EXE}" "$(m "$CONTENT")" "$(m "$GDI")" "$n" > out.txt 2>&1) && rc=0 || rc=$?
    echo "$rc" > "$d/rc"
    echo "  $(basename "$d"): exit $rc, $((SECONDS - t0)) s, $(grep -m1 '^replay: \(OK\|FAIL\)' "$d/out.txt" | cut -c1-60)"
}
# at most two emulators at once
pair() { "$@" & if [ "$(jobs -rp | wc -l)" -ge 2 ]; then wait -n || exit 1; fi; }

# the replay must end OK and the tier must have been off: block profile of a replay
prof() { # prof TAG FRAMES LOG SCENES
    local d=$WORK/$1
    echo "funcprof: $1 ($2 fields)"
    run "$1" "$2" SA_REPLAY="$(m "$3")" SA_NO_FUNCS=1 SA_BLKPROF="$(m "$WORK/$1.txt")" SA_BLKPROF_SCENES="$(m "$4")"
    local r
    r=$(grep -m1 '^replay: \(OK\|FAIL\)' "$d/out.txt" || true)
    case $r in "replay: OK"*) ;; *) echo "funcprof.sh: the $1 replay did not end OK" >&2; exit 1 ;; esac
    # the profile must see the blocks: an installed tier would run whole regions unseen
    if grep -q '^recomp: function tier' "$d/out.txt"; then
        echo "funcprof.sh: the function tier was on in the $1 run (SA_NO_FUNCS=1 ignored?)" >&2; exit 1
    fi
    PROFS+=("$(m "$WORK/$1.txt")")
}

if [ "$FAST" = 0 ]; then
    prof play3b 31835 "$TRACE/play3b_log.txt" "$TRACE/play3_scenes.txt"
    prof attract1 78000 "$TRACE/attract1_log.txt" "$TRACE/attract1_scenes.txt"
    for s in "${SESS[@]}"; do
        [ -f "$s/log.txt" ] && [ -f "$s/host/scenes.txt" ] || { echo "funcprof.sh: no $s/log.txt or $s/host/scenes.txt" >&2; exit 64; }
        # the session's length: the end of its scene map (made by replaying the whole session)
        n=$(tail -1 "$s/host/scenes.txt" | cut -d' ' -f2)
        prof "$(basename "$s")" "$n" "$s/log.txt" "$s/host/scenes.txt"
    done
else
    # the recordings: name|exact log|fields|locked (1: step-locked to an exact run, 0: from boot)
    RECS=("play3b|$TRACE/play3b_log.txt|31835|1" "attract1|$TRACE/attract1_log.txt|78000|0")
    for s in "${SESS[@]}"; do
        [ -f "$s/log.txt" ] && [ -f "$s/host/scenes.txt" ] || { echo "funcprof.sh: no $s/log.txt or $s/host/scenes.txt" >&2; exit 64; }
        RECS+=("$(basename "$s")|$s/log.txt|$(tail -1 "$s/host/scenes.txt" | cut -d' ' -f2)|1")
    done
    have() { grep -q '^engine: fast ' "$WORK/rec_$1/log.txt" 2>/dev/null && [ -s "$WORK/${1}_levels.txt" ]; }
    echo "funcprof: fast recordings (exact step logs, then the fast runs that record)"
    refrun() { RUN_EXE=$REFEXE run "$@"; }
    for r in "${RECS[@]}"; do
        IFS='|' read -r name log n locked <<< "$r"
        have "$name" && continue
        [ "$locked" = 0 ] || [ -s "$WORK/ref_$name/ref.log" ] || pair refrun "ref_$name" "$n" SA_REPLAY="$(m "$log")" SA_STEPHASH=ref.log
    done
    wait
    for r in "${RECS[@]}"; do
        IFS='|' read -r name log n locked <<< "$r"
        have "$name" && continue
        [ "$locked" = 0 ] || [ -s "$WORK/ref_$name/ref.log" ] ||
            { echo "funcprof.sh: the exact run of $name made no step log ($WORK/ref_$name/out.txt)" >&2; exit 1; }
    done
    for r in "${RECS[@]}"; do
        IFS='|' read -r name log n locked <<< "$r"
        have "$name" && continue
        LOCK=()
        [ "$locked" = 0 ] || LOCK=(SA_STEPHASH=fast.log SA_STEPLOCK="$(m "$WORK/ref_$name/ref.log")")
        pair run "rec_$name" "$n" SA_FAST=1 SA_REPLAY="$(m "$log")" SA_FRAMELOG=. SA_SCENELOG="$(m "$WORK/${name}_scenes.txt")" "${LOCK[@]}"
    done
    wait
    for r in "${RECS[@]}"; do
        IFS='|' read -r name log n locked <<< "$r"
        have "$name" && continue
        grep -q '^engine: fast ' "$WORK/rec_$name/log.txt" 2>/dev/null && [ -s "$WORK/${name}_scenes.txt" ] ||
            { echo "funcprof.sh: the fast recording of $name failed ($WORK/rec_$name/out.txt)" >&2; exit 1; }
        python -I "$(m "$REPO/tools/layout/linkorder_scenes.py")" "$(m "$WORK/${name}_scenes.txt")" --levels "$(m "$WORK/${name}_levels.txt")" |
            sed 's/^/  /'
    done
    for r in "${RECS[@]}"; do
        IFS='|' read -r name log n locked <<< "$r"
        prof "$name" "$n" "$WORK/rec_$name/log.txt" "$WORK/${name}_levels.txt"
    done
fi
mkdir -p "$(dirname "$OUTF")"
cd "$REPO"
CARGS=()
for c in "${COVER[@]}"; do CARGS+=(--cover "$(m "$c")"); done
python -I tools/recomp/sh4func_prof.py --table "$TABLE" --budget-kb "$BUDGET" --entries 0 --switch --lean --norm \
    "${CARGS[@]}" --out "$(m "$OUTF")" "${PROFS[@]}" | tee "$WORK/regions.txt" | grep -v '^[0-9A-F]\{8\} '
