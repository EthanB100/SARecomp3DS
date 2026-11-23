#!/bin/bash
# Remake build/linkorder_fast.ld, the hot-first link order of the 3DS apps (tools/layout/linkorder.py;
# docs/design/link-order.md "The link-order tool"), for the current fast set. Run it after every regeneration of
# the fast set (source/recomp_fast) or a new tier list: the list names generated functions, and the functions it
# does not name land in the cold tail of .text. Then ./build.sh and ./build.sh --hwtest relink with it (only the
# link runs). The profiles are of fast mode on the fast set source/recomp_fast (F2s), not of exact runs: see
# "Fast mode" below. (The list of the exact set, build/linkorder.ld, served only the exact 3DS builds, which are
# gone; no 3DS build reads it.)
#
# usage: tools/layout/linkorder_regen.sh [--map MAP] [--work DIR] [--exe EXE] [--ref-exe EXE] [--no-out | --profiles-only | --list-only]
#   --map MAP   the link map of a 3DS build of the current fast set (default: the newest build/3ds-fast*/*.map).
#               With the hot/cold split (the default) its sizes are the hot parts'. A map from before a
#               regeneration of the set gives a wrong list: build first (either app, with or without an old list)
#   --work DIR  profiles, scene maps and logs (default build/linkorder-fast): game-derived, never commit them
#   --exe EXE   an existing profiling runner of the fast set (default: build one, build/host/linkprof_fast.exe)
#   --ref-exe EXE  the exact runner whose step logs lock the input of the fast recordings (default: build one,
#               build/host/linkref.exe)
#   --no-out    only the measurements of MAP's layout; build/linkorder_fast.ld stays as it is
#   --profiles-only  steps 1-3 (they need no map: run them while the 3DS build makes one)
#   --list-only      step 4 from the profiles already in the work folder
# env: CONTENT, GDI as tools/run_host.sh; TRACE (default build/trace, in a worktree the main checkout's: play3b_log.txt, attract1_log.txt,
#      attract1_scenes.txt); SESSION (default SA_SESSION: an extra recorded session folder, log.txt and
#      host/scenes.txt; its length is the scene map's last field; skipped when missing)
# Fast mode (the only mode): a fast run is not an exact run (its fields fall on other game frames), so the exact recordings
#   cannot be profiled; each is first replayed in fast mode and RECORDED (SA_FAST=1 SA_FRAMELOG, the scene map from
#   the same run): play3b and the session step-locked to an exact run's step log (SA_STEPHASH + SA_STEPLOCK, as
#   tools/gates.sh fast-replay does), attract1 from boot. The fast logs are what steps 2 and 3 profile (a fast log
#   replays in fast mode by itself). The session's log is copied into the work folder first: the recording itself
#   is only read.
# Steps (at most two emulators at once, SA_NO_RENDER=1):
#   1. the runner: tools/run_host.sh with -DRECOMP_NO_CHAIN (the dispatcher sees every block it runs; the
#      function tier on, as on the 3DS)
#   2. per recording the scene map of its fast recording (the game's state), one category per level from it
#      (tools/layout/linkorder_scenes.py), then the SA_BLKPROF profile; every replay must end "replay: OK"
#   3. per-field samples: 30 gameplay fields of play3b and of the session (runs that stop after the last one)
#   4. tools/layout/linkorder.py --report --out build/linkorder_fast.ld (the measurements of MAP's layout and the
#      predicted one: the top 2,000 functions, the spans holding 90% / 99% of the weight, pages per field)
REPO=$(cd "$(dirname "$0")/../.." && pwd)
. "$REPO/tools/localenv.sh"
cd "$REPO" || exit 1
MAP=
WORK=
EXE=
REFEXE=
NOOUT=
STEPS=all
while [ $# -gt 0 ]; do
    case $1 in
    --map) MAP=$2; shift 2 ;;
    --work) WORK=$2; shift 2 ;;
    --exe) EXE=$2; shift 2 ;;
    --ref-exe) REFEXE=$2; shift 2 ;;
    --no-out) NOOUT=1; shift ;;
    --profiles-only) STEPS=profiles; shift ;;
    --list-only) STEPS=list; shift ;;
    -h|--help) sed -n '2,/^REPO=/p' "$0" | sed '$d'; exit 0 ;;
    *) echo "linkorder_regen.sh: unknown argument $1" >&2; exit 64 ;;
    esac
done
TABLE=$REPO/source/recomp_fast
OUTLD=$REPO/build/linkorder_fast.ld
[ -n "$WORK" ] || WORK=$REPO/build/linkorder-fast
[ -f "$TABLE/recomp_table.c" ] || { echo "linkorder_regen.sh: no untimed set $TABLE (tools/regen_tables.sh --untimed --slices)" >&2; exit 64; }
if [ "$STEPS" != profiles ]; then
    # the app builds in build/3ds-fast, the hardware test in build/3ds-fast-hwtest
    if [ -z "$MAP" ]; then MAP=$(ls -t build/3ds-fast*/*.map 2>/dev/null | head -1); fi
    [ -z "$MAP" ] || MAP=$(cd "$(dirname "$MAP")" && pwd)/$(basename "$MAP")
    [ -f "$MAP" ] || { echo "linkorder_regen.sh: no link map (build the 3DS target first, or --map)" >&2; exit 64; }
    [ "$MAP" -nt "$TABLE/recomp_table.c" ] ||
        echo "linkorder_regen.sh: WARNING: $MAP is older than $TABLE/recomp_table.c (a map of other tables?)" >&2
fi
if [ -z "$TRACE" ]; then   # a worktree has no build/trace: the main checkout's then
    TRACE=$REPO/build/trace
    [ -f "$TRACE/play3b_log.txt" ] || TRACE=$(cd "$(git -C "$REPO" rev-parse --git-common-dir)/.." && pwd)/build/trace
fi
SESSION=${SESSION:-${SA_SESSION:-}}
sa_content
GDI=${GDI:-${SA_GDI:-}}
[ -n "$GDI" ] || sa_require SA_GDI "the Dreamcast disc image, the .gdi file"
[ -d "$CONTENT" ] && [ -f "$GDI" ] || { echo "linkorder_regen.sh: no content folder or disc image (SA_CONTENT, SA_GDI)" >&2; exit 64; }
PY=python; "$PY" -c "import sys" >/dev/null 2>&1 || PY=py
mkdir -p "$WORK" || exit 1
WORK=$(cd "$WORK" && pwd)
m() { cygpath -m "$1"; }

# the exact recordings: name, replay log, fields, scene map (not read: the fast recordings below make the maps used)
RECS=("play3b|$TRACE/play3b_log.txt|31835|" "attract1|$TRACE/attract1_log.txt|78000|$TRACE/attract1_scenes.txt")
# the session: its length is the end of its scene map (made by replaying the whole session), as in funcprof.sh
if [ -f "$SESSION/log.txt" ] && [ -f "$SESSION/host/scenes.txt" ]; then
    RECS+=("session|$SESSION/log.txt|$(tail -1 "$SESSION/host/scenes.txt" | cut -d' ' -f2)|$SESSION/host/scenes.txt")
fi
# fast mode: the exact recordings are replayed in fast mode and recorded again (below); the session's log is copied
# into the work folder first (the recording itself is only read). RECS then names the fast logs.
EXACTRECS=("${RECS[@]}")
RECS=()
for r in "${EXACTRECS[@]}"; do
    IFS='|' read -r name log n scenes <<< "$r"
    RECS+=("$name|$WORK/rec_$name/log.txt|$n|$WORK/${name}_scenes.txt")
done
PROFS=()
FIELDS=()
for r in "${RECS[@]}"; do
    IFS='|' read -r name log n scenes <<< "$r"
    PROFS+=("$(m "$WORK/$name/prof.txt")")
    [ "$name" = attract1 ] || FIELDS+=(--fields "$(m "$WORK/pf_$name/prof.txt")")
done

if [ "$STEPS" != list ]; then
if [ -z "$EXE" ]; then
    EXE=$REPO/build/host/linkprof_fast.exe; RD=source/recomp_fast
    echo "linkorder_regen: building the profiling runner $EXE"
    OUT=$EXE RECOMP_DIR=$RD EXTRA_CFLAGS="-DRECOMP_NO_CHAIN" sh "$REPO/tools/run_host.sh" --build-only > "$WORK/runner_build.txt" 2>&1 ||
        { tail -20 "$WORK/runner_build.txt"; exit 1; }
fi
[ -f "$EXE" ] || { echo "linkorder_regen.sh: no runner $EXE" >&2; exit 64; }
EXE=$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")   # the runs start in their own folders
# the exact runner of the step logs (an untimed runner runs only in fast mode)
if [ -z "$REFEXE" ]; then
    REFEXE=$REPO/build/host/linkref.exe
    echo "linkorder_regen: building the exact reference runner $REFEXE"
    OUT=$REFEXE RECOMP_DIR=source/recomp sh "$REPO/tools/run_host.sh" --build-only > "$WORK/refrunner_build.txt" 2>&1 ||
        { tail -20 "$WORK/refrunner_build.txt"; exit 1; }
fi
[ -f "$REFEXE" ] || { echo "linkorder_regen.sh: no exact runner $REFEXE" >&2; exit 64; }
REFEXE=$(cd "$(dirname "$REFEXE")" && pwd)/$(basename "$REFEXE")

# run NAME FIELDS VAR=value ...: the runner in WORK/NAME with only these SA_ switches (and SA_NO_RENDER=1)
run() {
    local d=$WORK/$1 n=$2 v clean=()
    shift 2
    rm -rf "$d"; mkdir -p "$d"
    for v in $(compgen -e); do case $v in SA_*) clean+=(-u "$v") ;; esac; done
    local t0=$SECONDS
    (cd "$d" && env "${clean[@]}" SA_NO_RENDER=1 "$@" "${RUN_EXE:-$EXE}" "$(m "$CONTENT")" "$(m "$GDI")" "$n" > out.txt 2>&1)
    echo "$?" > "$d/rc"
    echo "  $(basename "$d"): exit $(cat "$d/rc"), $((SECONDS - t0)) s, $(grep -m1 '^replay: \(OK\|FAILED\)' "$d/out.txt" | cut -c1-60)"
}
# at most two emulators at once
pair() { "$@" & if [ "$(jobs -rp | wc -l)" -ge 2 ]; then wait -n; fi; }

echo "linkorder_regen: fast recordings (play3b and the session step-locked to an exact run)"
refrun() { RUN_EXE=$REFEXE run "$@"; }
mkdir -p "$WORK/src_session"
for r in "${EXACTRECS[@]}"; do
    IFS='|' read -r name log n scenes <<< "$r"
    if [ "$name" = session ]; then cp "$log" "$WORK/src_session/log.txt" || exit 1; fi
    [ "$name" = attract1 ] || pair refrun "ref_$name" "$n" SA_REPLAY="$(m "$([ "$name" = session ] && echo "$WORK/src_session/log.txt" || echo "$log")")" SA_STEPHASH=ref.log
done
wait
for r in "${EXACTRECS[@]}"; do
    IFS='|' read -r name log n scenes <<< "$r"
    [ "$name" != session ] || log=$WORK/src_session/log.txt
    LOCK=()
    [ "$name" = attract1 ] || LOCK=(SA_STEPHASH=fast.log SA_STEPLOCK="$(m "$WORK/ref_$name/ref.log")")
    pair run "rec_$name" "$n" SA_FAST=1 SA_REPLAY="$(m "$log")" SA_FRAMELOG=. SA_SCENELOG="$(m "$WORK/${name}_scenes.txt")" "${LOCK[@]}"
done
wait
for r in "${RECS[@]}"; do
    IFS='|' read -r name log n scenes <<< "$r"
    grep -q '^engine: fast ' "$log" 2>/dev/null && [ -s "$scenes" ] ||
        { echo "linkorder_regen.sh: the fast recording of $name failed ($WORK/rec_$name/out.txt)" >&2; exit 1; }
done

echo "linkorder_regen: scene maps"
for r in "${RECS[@]}"; do
    IFS='|' read -r name log n scenes <<< "$r"
    [ -s "$scenes" ] || { echo "linkorder_regen.sh: no scene map for $name ($scenes)" >&2; exit 1; }
    "$PY" -I "$(m "$REPO/tools/layout/linkorder_scenes.py")" "$(m "$scenes")" --levels "$(m "$WORK/${name}_levels.txt")" \
        --fields "$(m "$WORK/${name}_fields.txt")" > "$WORK/${name}_scenes_log.txt" || exit 1
    head -1 "$WORK/${name}_scenes_log.txt" | sed 's/^/  /'
done

echo "linkorder_regen: profiles"
for r in "${RECS[@]}"; do
    IFS='|' read -r name log n scenes <<< "$r"
    pair run "$name" "$n" SA_REPLAY="$(m "$log")" SA_BLKPROF="$(m "$WORK/$name/prof.txt")" \
        SA_BLKPROF_SCENES="$(m "$WORK/${name}_levels.txt")"
    if [ "$name" != attract1 ]; then   # per-field samples (attract1's demos repeat the same levels)
        last=$(sed -n 's/^last //p' "$WORK/${name}_scenes_log.txt")
        pair run "pf_$name" "$((last + 1))" SA_REPLAY="$(m "$log")" SA_BLKPROF="$(m "$WORK/pf_$name/prof.txt")" \
            SA_BLKPROF_SCENES="$(m "$WORK/${name}_fields.txt")"
    fi
done
wait
fi
for r in "${RECS[@]}"; do
    IFS='|' read -r name log n scenes <<< "$r"
    grep -q '^replay: OK' "$WORK/$name/out.txt" && [ -s "$WORK/$name/prof.txt" ] ||
        { echo "linkorder_regen.sh: the $name profile run failed ($WORK/$name/out.txt)" >&2; exit 1; }
    [ "$name" = attract1 ] || [ -s "$WORK/pf_$name/prof.txt" ] ||
        { echo "linkorder_regen.sh: the pf_$name sample run failed ($WORK/pf_$name/out.txt)" >&2; exit 1; }
done
[ "$STEPS" != profiles ] || { echo "linkorder_regen: profiles done in $WORK"; exit 0; }

echo "linkorder_regen: the list"
OUTARG=(--out "$(m "$OUTLD")")
[ -z "$NOOUT" ] || OUTARG=()
"$PY" -I "$(m "$REPO/tools/layout/linkorder.py")" --map "$(m "$MAP")" --table "$(m "$TABLE")" --report \
    "${OUTARG[@]}" "${FIELDS[@]}" "${PROFS[@]}" | tee "$WORK/linkorder_report.txt"
exit "${PIPESTATUS[0]}"
