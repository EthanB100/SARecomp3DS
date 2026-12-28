#!/bin/bash
# The yardstick: a deterministic fast-mode recording of the game's slowest acts, made with the host runner's warp bot.
#
# Why: the other console speed tests replay play3b (the game's start and Emerald Coast), which does not contain the
# code that makes the slowest acts slow. The yardstick plays Sonic through Sky Deck act 3 (6,2), Final Egg act 2 (10,1),
# Speed Highway act 3 (4,2), Windy Valley acts 1 and 2 (2,0 and 2,1) and Red Mountain act 1 (5,0), 3,000 bot frames each,
# from a cold boot (SA_WARP chain, infinite lives, a fresh memory card), and records it as a self-replaying log (SA_FRAMELOG:
# input:, poke:, warp: and hash: lines). The same log replays on the console's hardware test (sarecomp3ds-hwtest,
# sdmc:/3ds/sarecomp/replay.txt), and here on both engines of the host runner: recompiled and interpreter must agree
# with the recording at every checkpoint and on the card's end hash. The bot ends the run itself when its chain is done
# (about field 24,430), so the last hash: line is the last multiple of 3,000 before that.
#
# The recording uses a fixed clock base (SA_RTC_BASE=2400000000, as the g5600 gate): a re-recording with the same runner,
# chain and frames is identical but for the host-timing lines (bench:, end:): grep -v them to compare. The replays read the base from the log.
#
# usage: tools/yardstick.sh --exe RUNNER [--out DIR] [--chain CHAIN] [--frames N] [--skip-record] [--keymix]
#        tools/yardstick.sh --help   this text
#   --exe RUNNER    the fast host runner (RECOMP_DIR=source/recomp_fast tools/run_host.sh --build-only ->
#                   build/host-fast/sarecomp-host.exe); required
#   --out DIR       work folder (default build/yardstick): record/, recomp/, interp/ (build/ is git-ignored: the
#                   recordings are game-derived data and must never be committed)
#   --chain CHAIN   the SA_WARP chain (default "0:6,2@3000;10,1@3000;4,2@3000;2,0@3000;2,1@3000;5,0@3000")
#   --frames N      the field limit of every run (default 27100; the bot stops the recording earlier)
#   --skip-record   verify the existing DIR/record/log.txt only
#   --keymix        one more replay, keymix/: the switch mixer turns every speed switch of its table on or off anew from
#                   picture to picture (source/core/keymix.h), and the extra work for the render job is done beside it
#                   (extrawork.h; SA_KEYMIX=3 is both); the same game, no change inside a display list, and nothing
#                   written outside the extra work's buffers
#                   (mixrec/, mixrec.replay/: also a short session that is recorded so, and its replay)
# env:   CONTENT / GDI as for tools/run_host.sh (default: SA_CONTENT and SA_GDI from tools/local.env)
#        SA_WARP_FOLLOWER=1  the follower yardstick: the recording gets the warp machine's follower setting (one
#                      poke: line, event flag 0x48 at the first level start, so Tails follows Sonic in all six acts;
#                      source/core/game/warp.h). Every other SA_* of the caller is removed from every run; the
#                      replays need nothing (the poke: line makes the write). Use another --out: the recording
#                      differs from the plain yardstick's from that poke on.
#        SA_VIDEO=50   the route recorded in the game's 50 Hz mode (the play app's Settings row "Video mode": 50 Hz;
#                      docs/design/video-timing.md); the replays take the mode from the log's "video: mode" line. A
#                      60 Hz recording does not replay in 50 Hz and back: use another --out.
#        SA_TRIFAR=1   the recording made as the 3DS apps run, with the sphere query's far triangles stepped over
#                      (docs/design/natives.md); without it they all run, as in every recording from before that. The
#                      log's "fast: trifar on|off" line says which, and a replay takes it, on the console too: use
#                      another --out. The interpreter always runs them all, so its replay of such a recording compares
#                      main and sound RAM.
#        SA_OBJFAR=1   the same for the placed objects that are far away, passed over as the apps do ("fast: objfar on|off")
#        SA_HIDDEN=1   the same for the drawing work of a step that is not drawn, left out as the apps do ("fast: hidden
#                      on|off"); the interpreter's replay then compares sound RAM.
#        SA_UNSEEN=1   the same for a model outside the picture, left at once ("fast: unseen on|off", core natives/unseen.h;
#                      with SA_OFFSCREEN=7).
#        SA_TAILS_ONCE=1  the same for Tails drawn once in a picture ("fast: tails once on|off"): it does something only with a
#                      --chain that plays as Tails ("2:2,2@3000;17,0@3000").
#        SA_WATER=31   the same for a sheet of water as one thing ("fast: water N"). All six together: as the apps run.
# output: one line "yardstick: OK|FAIL ..." with the checkpoint counts, the card hash and the arrival field of every
#         target; details and the per-run out.txt are in DIR. Exit 0 on OK, 1 on FAIL, 2 on a usage error.
# Pass criteria (as gate_fast_replay in tools/gates.sh): "replay: OK, N of N checkpoints match" with N the recording's
# hash count, 0 bad pokes and arrivals, "replay: a fast build's recording", no "fast: watchdog", equal "vmu: end" hashes; the
# recording's bot ran every target; and in no run a line that says the 3DS would have ended the game there (GONE_LINES).
case "${1:-}" in
    -h|--help) sed -n '2,/^set -u/p' "$0" | sed '$d'; exit 0 ;;
    '') sed -n '2,/^set -u/p' "$0" | sed '$d'; exit 2 ;;
esac
set -u
cd "$(dirname "$0")/.." || exit 2
REPO=$PWD
. "$REPO/tools/localenv.sh"
EXE= OUT=build/yardstick FRAMES=27100 SKIP=0 MIX=
FOLLOWER=${SA_WARP_FOLLOWER:-0}
case $FOLLOWER in ''|0) FOLLOWER=0 ;; *) FOLLOWER=1 ;; esac
VIDEO=${SA_VIDEO:-60}
case $VIDEO in 50|60) ;; *) echo "yardstick.sh: SA_VIDEO must be 60 or 50" >&2; exit 2 ;; esac
TRIFAR=${SA_TRIFAR:-0}
case $TRIFAR in ''|0) TRIFAR=0 ;; *) TRIFAR=1 ;; esac
OBJFAR=${SA_OBJFAR:-0}
case $OBJFAR in ''|0) OBJFAR=0 ;; *) OBJFAR=1 ;; esac
HIDDEN=${SA_HIDDEN:-0}
case $HIDDEN in ''|0) HIDDEN=0 ;; *) HIDDEN=1 ;; esac
UNSEEN=${SA_UNSEEN:-0}
case $UNSEEN in ''|0) UNSEEN=0 ;; *) UNSEEN=1 ;; esac
TAILS=${SA_TAILS_ONCE:-0}
case $TAILS in ''|0) TAILS=0 ;; *) TAILS=1 ;; esac
WATER=${SA_WATER:-0}
case $WATER in ''|0) WATER=0 ;; esac
CHAIN="0:6,2@3000;10,1@3000;4,2@3000;2,0@3000;2,1@3000;5,0@3000"
while [ $# -gt 0 ]; do
    case $1 in
        --exe) EXE=${2:-}; shift 2 ;;
        --out) OUT=${2:-}; shift 2 ;;
        --chain) CHAIN=${2:-}; shift 2 ;;
        --frames) FRAMES=${2:-}; shift 2 ;;
        --skip-record) SKIP=1; shift ;;
        --keymix) MIX=keymix; shift ;;
        *) echo "yardstick.sh: unknown option $1 (see the header for the usage)" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] && [ -f "$EXE" ] || { echo "yardstick.sh: --exe RUNNER is required (a built fast host runner)" >&2; exit 2; }
EXE=$(cygpath -m "$(realpath "$EXE")")
mkdir -p "$OUT" || exit 2
OUT=$(realpath "$OUT")
sa_content
GDI=${GDI:-${SA_GDI:-}}
[ -n "$GDI" ] || sa_require SA_GDI "the Dreamcast disc image, the .gdi file"
[ -d "$CONTENT" ] && [ -f "$GDI" ] || { echo "yardstick.sh: no content folder or GDI (set SA_CONTENT, SA_GDI)" >&2; exit 2; }
CONTENT_W=$(cygpath -m "$CONTENT")
GDI_W=$(cygpath -m "$GDI")

# the runner's lines for a game that went where the 3DS would end it (as run1 in tools/gates.sh, which says more): lost in
# empty memory, or a store past the end of RAM. The run goes on after them, with exit code 0
GONE_LINES='^cpu: frame [0-9]*: lost: \|^cpu: lost fields [1-9]\|^cpu: lost fields 0, .* RAM [1-9]\|^mem: frame [0-9]*: a guest store reached the pad'
# run DIR ENV... : the runner in DIR (it writes there), SA_* of the caller removed, out.txt and rc
run() {
    local d=$1 v clean=()
    shift
    rm -rf "$d"
    mkdir -p "$d"
    for v in $(compgen -e); do case $v in SA_*) clean+=(-u "$v") ;; esac; done
    local t0=$SECONDS
    (cd "$d" && env "${clean[@]}" "$@" "$EXE" "$CONTENT_W" "$GDI_W" "$FRAMES" > out.txt 2>&1)
    echo "$?" > "$d/rc"
    echo "  ${d#$OUT/}: exit $(cat "$d/rc"), $((SECONDS - t0)) s" >&2
    local gone
    gone=$(grep -am1 "$GONE_LINES" "$d/out.txt" | tr -d '\r' | sed 's/;* the 3DS would.*//' | cut -c1-120)
    [ -n "$gone" ] || ! grep -aq '^run: .* recomp blocks ' "$d/out.txt" || grep -aq '^cpu: lost fields 0, ' "$d/out.txt" ||
        gone="no line 'cpu: lost fields' at its end"
    [ -z "$gone" ] || why="$why; ${d#$OUT/}: the 3DS would have ended the game ($gone)"
}
fail() { echo "yardstick: FAIL: ${1#;}"; exit 1; }

why=
REC=$OUT/record
if [ $SKIP = 0 ]; then
    fo=()
    [ $FOLLOWER = 1 ] && fo=(SA_WARP_FOLLOWER=1)
    [ $VIDEO = 50 ] && fo+=(SA_VIDEO=50)
    [ $TRIFAR = 1 ] && fo+=(SA_TRIFAR=1)
    [ $OBJFAR = 1 ] && fo+=(SA_OBJFAR=1)
    [ $HIDDEN = 1 ] && fo+=(SA_HIDDEN=1)
    [ $UNSEEN = 1 ] && fo+=(SA_UNSEEN=1 SA_OFFSCREEN=7)
    [ $TAILS = 1 ] && fo+=(SA_TAILS_ONCE=1)
    [ $WATER != 0 ] && fo+=(SA_WATER=$WATER)
    run "$REC" SA_FAST=1 SA_VMU=fresh SA_RTC_BASE=2400000000 SA_WARP="$CHAIN" SA_BOT_LIVES=1 SA_NO_RENDER=1 \
        SA_FRAMELOG=. SA_SCENELOG=map.txt "${fo[@]}"
    [ "$(cat "$REC/rc")" = 0 ] || why="$why; recording exit $(cat "$REC/rc")"
fi
[ -f "$REC/log.txt" ] || fail "$why; no $REC/log.txt"
grep -q '^engine: fast ' "$REC/log.txt" || why="$why; the recording has no engine: fast line"
grep -q '^vmu: a1 fresh' "$REC/log.txt" || why="$why; the recording has no fresh card"
grep -qE "^video: mode $VIDEO( |$)" "$REC/log.txt" || why="$why; the recording is not in the $VIDEO Hz mode"
[ $TRIFAR = 0 ] || grep -q '^fast: trifar on' "$REC/log.txt" || why="$why; SA_TRIFAR=1 but the recording has the far triangles run"
[ $OBJFAR = 0 ] || grep -q '^fast: objfar on' "$REC/log.txt" || why="$why; SA_OBJFAR=1 but the recording asks for every placed object"
[ $HIDDEN = 0 ] || grep -q '^fast: hidden on' "$REC/log.txt" || why="$why; SA_HIDDEN=1 but the recording has that work run"
[ $TAILS = 0 ] || grep -q '^fast: tails once on' "$REC/log.txt" || why="$why; SA_TAILS_ONCE=1 but the recording draws Tails three times"
[ $UNSEEN = 0 ] || grep -q '^fast: unseen on' "$REC/log.txt" || why="$why; SA_UNSEEN=1 but the recording draws every model"
OFFS=; ! grep -q '^fast: unseen on' "$REC/log.txt" || OFFS=SA_OFFSCREEN=7 # a replay leaves the models only if it asks where they are
[ $WATER = 0 ] || grep -q "^fast: water $WATER" "$REC/log.txt" || why="$why; SA_WATER=$WATER but the recording has another state of it"
nf=$(grep -c '^poke: .* follower:story_flag_48$' "$REC/log.txt")
if [ $FOLLOWER = 1 ]; then
    [ "$nf" -ge 1 ] || why="$why; SA_WARP_FOLLOWER=1 but the recording has no follower poke"
elif [ "$nf" -ne 0 ] && [ $SKIP = 0 ]; then why="$why; a follower poke without SA_WARP_FOLLOWER=1"; fi
# every target run and nothing behind it ("0 of 6 targets run, 0 failed (the run ended first)" is not that)
tr -d '\r' 2>/dev/null < "$REC/out.txt" | grep -q '^warpbot: summary: \([1-9][0-9]*\) of \1 targets run, 0 failed$' ||
    [ $SKIP = 1 ] || why="$why; not every bot target ran: $(grep -m1 '^warpbot: summary' "$REC/out.txt" || echo no summary)"
nh=$(grep -c '^hash: ' "$REC/log.txt")
np=$(grep -c '^poke: ' "$REC/log.txt")
na=$(grep -c '^warp: .* arrived ' "$REC/log.txt")
card=$(grep -m1 '^vmu: end' "$REC/out.txt" 2>/dev/null | grep -o 'hash [0-9A-F]*')
lasth=$(grep '^hash: ' "$REC/log.txt" | tail -1 | awk '{print $3}')
arr=$(grep '^warp: .* arrived ' "$REC/log.txt" | awk '{printf "%s%s", (n++ ? "," : ""), $3}')
LW=$(cygpath -m "$REC/log.txt")
ALLON="SA_NJ_DRAW=15 SA_TRIFAR=1 SA_OBJFAR=1 SA_STRIPJOB=1 SA_STRIPIDX=1 SA_OFFSCREEN=7" # the mixer mixes what is on at the start: here also the switches whose default is off
if [ -n "$MIX" ]; then # a short session recorded while the switches are mixed: its replay must know that, and hold
    f=$FRAMES; FRAMES=6100
    run "$OUT/mixrec" SA_FAST=1 SA_VMU=fresh SA_RTC_BASE=2400000000 SA_WARP="0:6,2@600" SA_BOT_LIVES=1 SA_NO_RENDER=1 \
        SA_FRAMELOG=. SA_KEYMIX=3 $ALLON
    run "$OUT/mixrec.replay" SA_REPLAY="$(cygpath -m "$OUT/mixrec/log.txt")" SA_NO_RENDER=1
    FRAMES=$f
    mh=$(grep -c '^hash: ' "$OUT/mixrec/log.txt")
    [ "$mh" -ge 3 ] && grep -q "^replay: OK, $mh of $mh checkpoints match" "$OUT/mixrec.replay/out.txt" ||
        why="$why; mixrec: $(grep -m1 '^replay: \(OK\|FAILED\)' "$OUT/mixrec.replay/out.txt" || echo no replay verdict) ($mh checkpoints)"
fi
for k in recomp interp $MIX; do
    if [ $k = interp ]; then run "$OUT/$k" SA_REPLAY="$LW" SA_NO_RENDER=1 SA_NO_RECOMP=1
    elif [ $k = keymix ]; then run "$OUT/$k" SA_REPLAY="$LW" SA_NO_RENDER=1 SA_KEYMIX=3 $ALLON
    else run "$OUT/$k" SA_REPLAY="$LW" SA_NO_RENDER=1 $OFFS; fi
    o=$OUT/$k/out.txt
    r=$(grep -m1 '^replay: \(OK\|FAILED\)' "$o")
    case $r in "replay: OK, $nh of $nh checkpoints match"*) ;; *) why="$why; $k: ${r:-no replay verdict}" ;; esac
    case $r in *"(0 bad)"*"(0 bad)"*) ;; *) why="$why; $k: bad pokes or arrivals" ;; esac
    [ "$(grep -m1 '^vmu: end' "$o" | grep -o 'hash [0-9A-F]*')" = "$card" ] || why="$why; $k: card end differs"
    grep -q "^replay: a fast build's recording" "$o" || why="$why; $k: not replayed in fast mode"
    grep -qE "^video: mode $VIDEO( |$)" "$o" || why="$why; $k: not replayed in the ${VIDEO} Hz mode"
    grep -q '^fast: watchdog' "$o" && why="$why; $k: a watchdog line"
    [ $k != keymix ] || grep -q '^keymix: OK: ' "$o" || why="$why; $k: $(grep -m1 '^keymix: FAULT' "$o" || echo no verdict of the mixer)"
done
[ "$nh" -ge 10 ] || why="$why; only $nh checkpoints"
[ "$na" -eq 6 ] || [ "$CHAIN" != "0:6,2@3000;10,1@3000;4,2@3000;2,0@3000;2,1@3000;5,0@3000" ] || why="$why; $na arrivals, not 6"
if [ -z "$why" ]; then
    hz=; [ $VIDEO = 50 ] && hz=" (50 Hz)"
    mix=; [ -z "$MIX" ] || mix=" and with $(grep -m1 '^keymix: pattern ' "$OUT/keymix/out.txt" | grep -o 'rows .*' | wc -w | awk '{print ($1 - 1) / 2}') switches mixed"
    echo "yardstick: OK: $nh of $nh checkpoints on both engines$mix$hz (last at field $lasth), $np pokes, $na arrivals" \
         "(fields $arr), card $card$([ "$nf" -gt 0 ] && echo ", follower pokes $nf")"
else
    fail "$why (checkpoints $nh, arrivals at fields $arr, card $card)"
fi
