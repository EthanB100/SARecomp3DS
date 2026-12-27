#!/bin/bash
# Make the order of the code inside the functions of the 3DS apps from counts of the real game, again for every release
# and after larger changes of the source (docs/design/code-order.md): the folder build/blockorder, which ./build.sh and
# ./build.sh --hwtest use from then on. An old order costs speed, never behaviour: a function whose code changed since the
# counts is left as the compiler wrote it.
#
# usage: tools/layout/order_regen.sh [--exe RUNNER] [--work DIR] [--caps DIR] [--replays FILE] [--keep] [--only play|hwtest]
#                                    [--places N] [--set SWITCHES] [--also SWITCHES] [--no-plain] [--jobs N] [--hurry]
#                                    [--prove|--check]
#                                    [--] [build.sh's flags for the app, e.g. --release -j2]
#   --exe RUNNER    the PC runner of the fast set (default: build one, build/host/captures.exe)
#   --work DIR      the counts, the programs without and with the order, logs (default build/code-order)
#   --caps DIR      the captures (default WORK/caps): 16.8 MB each, about 9 GB for the warp bot's tour alone. A source whose
#                   captures are there already is not run again: they serve every version of the app
#   --replays FILE  recordings of your own play beside the tour, one NAME=LOG[,FIELDS] a line (tools/layout/captures.py)
#   --keep          leave the captures there at the end (as always with --caps)
#   --only APP      only the app (play) or only the hardware test (hwtest); default both, as a release needs. One order
#                   serves both: --only hwtest needs --prove or --check
#   --places N      only N pictures of each place are counted for the order (all: some 900 pictures, 10 minutes for each
#                   app). What an earlier order knows of code that did not run this time is kept
#   --set "NAME=VALUE ..."   variables of the program (switches of the core) for the counts, where they shall not be as the
#                   app sets them for a player: those the simulator sets by itself (armsim.c, the list on[], which
#                   tests/run.sh order_tools compares with the app). Code behind a switch that is off looks as if it never
#                   ran: it is laid with the cold code
#   --also "NAME=VALUE ..."  count every picture a second time with these set as well, and make the order from both: for
#                   code that only runs with a switch on, say in a mixed run of the hardware test
#   --no-plain      without the app of step 1, which is a third of the time: step 6 then compares with the compiler's own
#                   program, in the states and in the misses
#   --jobs N        N simulators at a time (2)
#   --hurry         the simulators at normal priority: on a PC full of other work they get next to nothing below it
#   --prove         no new order: steps 1, 5 and 6 for the order that is there, on the source as it is now
#   --check         only steps 5 and 6, on the programs in WORK
# Everything made here comes from the game: it stays in build/ and is never committed.
# Steps (the simulators two at a time and below normal priority), each for both apps:
#   1. the app without the order (SA_BLOCKORDER=0): the program that all other checks know
#   2. captures: the machine's state at the start of a picture in every stage, fight, town and sub-game, and of what the
#      game runs beside a picture in six places (captures.py)
#   3. counts: the app with the order as it is, empty the first time (then every object says where its blocks lie); the
#      simulator runs the app's own code over every capture (blockorder.py count)
#   4. the order (blockorder.py order; code that did not run keeps its line of the earlier order), and the app again: only
#      the short steps after the compiler run
#   5. the proof that this app, and the one of step 1 too, is the program the compiler wrote (coldsplit_check.py, with planted
#      faults): step 4 also links the compiler's own files as they are (the Makefile's RAWTWIN), and that is what both are
#      compared with. Two programs that went through coldsplit.py can have the same fault
#   6. one picture of each place with both: the same end state in all; the misses without and with the order, group by group
REPO=$(cd "$(dirname "$0")/../.." && pwd)
. "$REPO/tools/localenv.sh"
cd "$REPO" || exit 1
EXE= WORK= CAPS= REPLAYS= KEEP= WHAT=make APPS="play hwtest" SET= ALSO= PLACES=0 REF=plain SIMS=()
while [ $# -gt 0 ]; do
    case $1 in
    --exe) EXE=$2; shift 2 ;;
    --work) WORK=$2; shift 2 ;;
    --caps) CAPS=$2; shift 2 ;;
    --replays) REPLAYS=$2; shift 2 ;;
    --keep) KEEP=1; shift ;;
    --only) APPS=$2; shift 2 ;;
    --places) PLACES=$2; shift 2 ;;
    --set) SET=$2; shift 2 ;;
    --also) ALSO=$2; shift 2 ;;
    --no-plain) REF=raw; shift ;;
    --jobs) SIMS+=(--jobs "$2"); shift 2 ;;
    --hurry) SIMS+=(--hurry); shift ;;
    --prove) WHAT=prove; shift ;;
    --check) WHAT=check; shift ;;
    --) shift; break ;;
    -h|--help) sed -n '2,/^REPO=/p' "$0" | sed '$d'; exit 0 ;;
    *) break ;;
    esac
done
[ $# -gt 0 ] || set -- -j2
fail() { echo "order_regen.sh: $*" >&2; exit 1; }
say() { echo "order_regen: $(date +%H:%M) $*"; }
case "$WHAT $APPS" in *" play hwtest"|*" play"|"prove hwtest"|"check hwtest") ;; *) fail "--only play, or --only hwtest with --prove or --check" ;; esac
PY=${SA_PYTHON:-python}
m() { cygpath -m "$1" 2>/dev/null || echo "$1"; }
WORK=${WORK:-$REPO/build/code-order}; mkdir -p "$WORK" || exit 1
[ -n "$CAPS" ] && KEEP=1 || CAPS=$WORK/caps   # a folder you named is never removed
T="$(m "$REPO")/tools/layout"
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(date +%s)}   # the programs that are compared carry the same label
build() { # build WHEN APP FLAG...: the app, kept as WORK/WHEN-APP.elf
    local n=$1-$2 app=$2 e=sarecomp3ds.elf f=() x
    [ $app = play ] || { e=sarecomp3ds-hwtest.elf; f=(--hwtest); }
    shift 2
    for x in "$@"; do [ "$x $app" = "--release hwtest" ] || f+=("$x"); done   # (a hardware test is never a release)
    [ "${n%%-*}" != order ] || f+=(RAWTWIN=1)
    say "   ./build.sh ${f[*]} ($n)"
    ./build.sh "${f[@]}" > "$WORK/build-$n.txt" 2>&1 || { tail -5 "$WORK/build-$n.txt"; fail "the build $n failed ($WORK/build-$n.txt)"; }
    cp "$e" "$WORK/$n.elf" || exit 1
    [ "${n%%-*}" != order ] || mv "${e%.elf}-raw.elf" "$WORK/raw-${n#*-}.elf" || exit 1
}
count_as() { # FOLDER ELF SWITCHES PLACES
    local f=() v
    for v in $3; do f+=(--set "$v"); done
    "$PY" -I "$T/blockorder.py" count --elf "$(m "$WORK/$2.elf")" --caps "$(m "$CAPS")" --out "$(m "$WORK/$1")" --places "$4" "${SIMS[@]}" "${f[@]}" || fail "the counts ($1)"
}
count() { count_as "$1" "$1" "$SET" "$2"; [ -z "$ALSO" ] || count_as "$1-also" "$1" "$SET $ALSO" "$2"; }
compare() { # APP [-also]
    "$PY" -I "$T/blockorder.py" compare --before "$(m "$WORK/$REF-$1$2")" --after "$(m "$WORK/order-$1$2")" | tee "$WORK/compare-$1$2.txt"
    [ "${PIPESTATUS[0]}" = 0 ] || fail "a picture ends in another state: do not use this order (delete build/blockorder)"
}
have() { ls "$CAPS"/*.cap > /dev/null 2>&1; }

if [ $WHAT != check ]; then
    [ $WHAT = make ] || [ -n "$(ls build/blockorder 2>/dev/null)" ] || fail "no order in build/blockorder to prove"
    [ $WHAT = prove ] || [ -f build/linkorder_fast.ld ] || fail "no build/linkorder_fast.ld: the functions that never ran need it (tools/layout/linkorder_regen.sh)"
    if [ $REF = plain ]; then
        say "1. without the order"
        export SA_BLOCKORDER=0
        for app in $APPS; do build plain $app "$@"; done
    fi
    export SA_BLOCKORDER=1
    mkdir -p build/blockorder || exit 1
fi
if [ $WHAT = make ]; then
    if [ ! -f "$CAPS/all.done" ]; then
        say "2. captures"
        if [ -z "$EXE" ]; then
            EXE=$REPO/build/host/captures.exe
            OUT=$EXE RECOMP_DIR=source/recomp_fast sh tools/run_host.sh --build-only > "$WORK/runner.txt" 2>&1 || { tail -5 "$WORK/runner.txt"; fail "the PC runner does not build"; }
        fi
        "$PY" -I "$T/captures.py" --exe "$(m "$EXE")" --out "$(m "$CAPS")" ${REPLAYS:+--replays "$(m "$REPLAYS")"} > "$WORK/captures.txt" 2>&1 ||
            { grep -i "fail\|error" "$WORK/captures.txt" | head -5; fail "captures ($WORK/captures.txt)"; }
        tail -1 "$WORK/captures.txt"; touch "$CAPS/all.done"
    fi
    say "3. counts"
    H=() C=("$(m "$WORK/count-play")")
    [ -z "$ALSO" ] || C+=("$(m "$WORK/count-play-also")")
    for app in $APPS; do
        build count $app "$@"
        count count-$app "$PLACES"
        [ $app = play ] && continue
        H=(--hwtest "$(m "$WORK/count-$app.elf")" "$(m "$WORK/count-$app")")
        [ -z "$ALSO" ] || H+=("$(m "$WORK/count-$app-also")")
    done
    say "4. the order"
    O=$(m "$REPO/build/blockorder")
    "$PY" -I "$T/blockorder.py" order --elf "$(m "$WORK/count-play.elf")" --counts "${C[@]}" "${H[@]}" --older "$O" --out "$O" || fail "the order"
fi
[ $WHAT = check ] || for app in $APPS; do build order $app "$@"; done
for app in $APPS; do
    say "5. the proof ($app)"
    "$PY" -I "$T/coldsplit_check.py" "$(m "$WORK/raw-$app.elf")" "$(m "$WORK/order-$app.elf")" --plant 50 | tee "$WORK/proof-$app.txt"
    [ "${PIPESTATUS[0]}" = 0 ] || fail "this app is NOT proven the compiler's own program: do not use this order (delete build/blockorder)"
    [ $REF = plain ] || continue
    "$PY" -I "$T/coldsplit_check.py" "$(m "$WORK/raw-$app.elf")" "$(m "$WORK/plain-$app.elf")" | tee "$WORK/proof-plain-$app.txt"
    [ "${PIPESTATUS[0]}" = 0 ] || fail "the app without the order is NOT the compiler's own program: a fault in the split by GCC's guess (tools/layout/coldsplit.py)"
done
if have; then
    for app in $APPS; do
        say "6. a picture of each place ($app)"
        count $REF-$app 1
        count order-$app 1
        compare $app
        [ -z "$ALSO" ] || compare $app -also
    done
    [ -n "$KEEP" ] || [ $WHAT != make ] || rm -rf "$CAPS"
else
    say "6. SKIP: no captures in $CAPS (the pictures' end states are not compared)"
fi
say "done: build/blockorder is in use; SA_BLOCKORDER=0 ./build.sh, or no such folder, builds without it"
