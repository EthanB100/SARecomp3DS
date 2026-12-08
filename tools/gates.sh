#!/bin/bash
# The PC checks of Sonic Adventure 3DS (docs/TESTING.md): runs of the host runner, one
# after another, each in its own folder (the runner writes build/host/*
# relative to the folder it runs in). Prints one OK, FAIL or SKIP line per gate.
#
# Exit code: the number of failed gates; 2 when none failed but one was skipped or checked without its reference
# file (a SKIP is never a pass; the lines tell it from two failures). A gate whose input is one of the maintainer's
# own recordings (--trace: movie1_log.txt, play3b_log.txt, attract1_log.txt; replay, replay-pf, fast-replay,
# movie-pace, native-exits, native-selftest) prints "SKIP <gate>: needs the maintainer's recording <file>" when the
# file is missing. g5600 without --si and g5600-fast without --si-fast compare the engines and the last line only
# (g5600-fast then writes --si-fast, which fast-probe needs); their OK line says so, and they count as skipped.
# bot, warp-script, g5600-fps60, fps60-replay, lag-replay and sound-driver need no private file. Every gate also fails
# when one of its runs has a hung sound driver (two 60-field reports in a row of 4 million or more ARM7 instructions
# after field 1,500: run()).
#
# usage: tools/gates.sh [options] [gate ...]
#   gates (default: g5600 replay replay-pf bot warp-script g5600-fps60 fps60-replay):
#     g5600            5,600 fields (SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1
#                      SA_STATELOG=1): interpreter, recompiled, recompiled + SA_AICA_THREAD=1; all
#                      5,600 state lines equal to each other and to --si; the last one is G5600_LAST
#     replay           recompiled replays (SA_REPLAY) of movie1 (5/5), play3b (10/10), attract1 (26/26)
#     replay-pf        attract1 with SA_STATELOG=1: recompiled == interpreter on all 78,000 lines
#     bot              the warp bot (SA_RTC_BASE=2400000000 SA_STATELOG=1 SA_NO_RENDER=1): SA_WARP=5,2,3,
#                      8,3,7 and the chain 0:s@300;8,2@600;5,0@300;26,1@300, recompiled == interpreter
#                      every frame, the same warpbot lines; with --ref also equal to the reference
#     warp-script      the warp machine's scripted session (SA_WARP_SCRIPT: 28,000 fields, blank card, five
#                      warps) and its replay with the shadow check (SA_WARP_SHADOW=1) on both engines: replay
#                      OK, shadow OK, the same state lines; with --ref also equal to the reference
#     g5600-fps60      the g5600 run with the 60 fps option on (SA_FPS60=1, core fps60.h): interpreter ==
#                      recompiled on all 5,600 lines, the last one G5600_FPS60_LAST; the same cadence switches
#     fps60-replay     mode 2 (adaptive) with scripted wishes (SA_FPS60_WANT, 9,400 fields, SA_FRAMELOG) and
#                      its replay on both engines: replay OK with every fps60 switch where it was, state
#                      lines equal to the recording's
#     scene-skip       (optional) the scene skip (core/game/sceneskip.h, SA_SKIP=1): Amy's opening on a blank card
#                      (7,500 fields) with EV0060, story movie 4 (pressed in its start-up) and EV0061 skipped
#                      (SA_SKIP_AUTO=60), recorded on the recompiled engine and replayed with the shadow check on
#                      both engines (replay OK, 2 scene records and 1 movie stop written, state lines equal); the
#                      recording with its first scene skip moved before its scene (replay skip MISMATCH, failed);
#                      the card counted as the player's (SA_SKIP_REAL=1) and its image written: Amy's proven scene
#                      EV0060 and her movie (file index 5, open there) skipped, EV0061 (no row) not pressed, the
#                      card after her save equal to the watched session's but the play time, the checksums and the
#                      time stamp; Sonic's proven EV0001 skipped (with its flag repair), EV002B (no row) not
#                      pressed; Knuckles' opening with a press in the first
#                      field of each scene and movie: his movie (index 6) stopped, his scene EV0080 (proven) cut
#                      only once its level runs (60 fields or more after the press), the movie after it stopped
#                      too, the recording replayed on the interpreter (OK, 1 scene record, 2 movie stops, state
#                      lines equal); movie 7 (index 8, made to play by a poke of the movie queue in his
#                      story, fast mode): a press not taken on the player's card (state lines as the same session
#                      without the module and the press), the stop on a closed one; the
#                      g5600 run with SA_SKIP=1 and no press: the g5600 lines;
#                      SA_SKIP_PAD=1 with SA_PRESS_START40=1: refused
#     native-exits     a -DNATIVE_TEST_EXITS build: movie1 5/5, recompiled == interpreter every frame
#     native-selftest  a -DNATIVE_SELFTEST build: movie1 5/5 and no selftest MISMATCH; the self-tests of the SHC
#                      division helpers (shcdiv_native.c: their shc_* lines, required) and game_native2.c (g2_*)
#   optional, the fast runtime (core fast.h, docs/design/fast-runtime.md; not in the default list):
#     g5600-fast       the g5600 run in fast mode (SA_FAST=1): interpreter == recompiled == recompiled +
#                      SA_AICA_THREAD=1 on all 5,600 lines, no watchdog line; equal to --si-fast when that file
#                      exists (else written there: the reference of a new engine abi); the last line is
#                      G5600_FAST_LAST
#     fast-replay      play3b in fast mode from boot, input locked per step to an exact run's step log
#                      (SA_STEPLOCK), recorded (SA_FRAMELOG), then the recording replayed on both engines:
#                      every checkpoint and the card's end hash
#     fast-probe       the g5600-fast run on the recompiled engine with lookups nobody asked for (SA_LOOKUP_PROBE=clinks,
#                      and table/8 every field): all 5,600 lines equal to --si-fast (the guest state may not depend
#                      on the code watch; docs/design/fast-runtime.md "Known behaviour"). Its clinks half needs a runner
#                      of the fast set with call links: --exe build/host-fast/sarecomp-host.exe (RECOMP_DIR=
#                      source/recomp_fast tools/run_host.sh --build-only) with FAST_REF_EXE set to an exact runner;
#                      the default runner fails it with "clinks: no lookup probe"
#     lag-replay       the lag step, the play app's "Keep game speed" (core/fast/lagstep.h): the g5600-fast boot to
#                      9,400 fields with SA_LAGSTEP=2 armed at field 500 (SA_LAGSTEP_FROM, as the play app arms it
#                      when the player turns it on) and scripted wishes (SA_LAGSTEP_WANT: on from field 1000,
#                      Station Square's twin GameFrame and the Chaos 0 fight; off, on, off in the fight), recorded
#                      (SA_FRAMELOG), then replayed on both engines: every lag decision line where it was (0 bad),
#                      state lines equal to the recording's, whose last line is LAG_REPLAY_LAST and whose lag
#                      pictures are LAG_REPLAY_STEPS; the recording's third body fired in every lag picture
#                      (missed 0), and the sound library's server ran about once a lag picture (SA_CALLS on the
#                      interpreter's replay: the vsync countdown crosses 0 by a vsync)
#     movie-pace     the boot movies of play3b (800 fields) and movie1 (7,100) with SA_MOVIELOG, exact (on
#                      FAST_REF_EXE when set) and fast: tools/reports/movie_pace.py's targets (movie length, at most one
#                      field of instructions per movie field, renders every 2 fields, the same distinct pictures,
#                      95% of exact's sequence in order, no yield), no watchdog line (docs/design/fast-runtime.md "Movies")
#     sound-driver     the warp bot through Sand Hill in eight histories (Tails and Sonic, acts 0 and 1, after a
#                      fresh boot or another stage) in fast mode with the real-time sound clock (SA_AUDIO_CLOCK=real),
#                      up to 12,000 fields each: the sound driver never hangs (no two 60-field reports in a row of 4
#                      million ARM7 instructions after the arrival), key-ons in the last 1,000 fields, no muted stream
#                      block, ARM7 accesses at 0x810000 and above after the arrival (the repaired walk ran)
#                      (docs/design/sound.md "The ARM7's address space"). Needs no private file; run it for every
#                      change to the sound side or the ARM7
#   optional, the warp machine:
#     warp-as          a warp as another character (warp_arm_as, the drive: core/game/warp.c) on the apps' engine
#                      (SA_FAST=1), where the story start's game mode 0x10 lasts less than one field: a blank card,
#                      Sonic's story, warps as Big, back as Sonic and as Knuckles (his opening movie); recorded,
#                      replayed with the shadow check on both engines: 3 arrivals, the title's story index written
#                      each time, no failure (a recap of the story so far needs a card further in than a script gets:
#                      tests/warp_check.c covers its presses). Then no card on the exact engine, where the
#                      quit ends inside the title's blocking load: no write there (a write there left the title's
#                      module in the story start's mode, a black screen), the title left to the player. And a death
#                      in the game frame after a request (fast mode, blank card, Chaos 0: the death at field 8440
#                      takes the request of 8438): the warp withdraws its writes, waits for the restart and arrives;
#                      recorded and replayed with the shadow check on both engines
#     proven-waits     the fast runtime's proven waits (core/fast/fast.c, docs/design/fast-runtime.md "Waits the
#                      table does not list"): the second Chao garden entry of a session (a blank card, Sonic's story,
#                      a warp as Tails through the Station Square garden and back as Sonic through it, 6,500 fields,
#                      fast mode) with the rule off (SA_FAST_PROVEN=0) and on, and the negative control
#                      (SA_FAST_PROVEN=unsafe, 1,200 fields); tools/reports/proven_ab.py: at least one park; sound
#                      RAM, the TA stream and the warp: and poke: lines equal on every field; main RAM, the registers
#                      without the instruction count (SA_STATELOG_REGS), pc and ex equal outside the parked wait; the
#                      control differs. Needs no private file
#   optional, the natives:
#     walk-fuzz        the collision list walks' forged test (SA_WALK_FUZZ=200000: forged lists through the natives
#                      gn_listc, gn_liste and g2_walk against the interpreter, every entry and ending, both rounding
#                      modes; docs/design/natives.md "The list walks in closed form") on the runner and, when set, on
#                      FAST_REF_EXE: exit 0, every built walk on, 0 mismatches, 0 needless declines, 0 RAM changes,
#                      no cell under 1000 in a mode. The only check of the endings no recording reaches: run it
#                      after any change to those three natives
#   --exe EXE    the runner to test (default: tools/run_host.sh builds this tree into OUT/sarecomp-host.exe)
#   --out DIR    the work folder (default build/gates): every run in DIR/<gate>/<run>/, made again
#   --ref DIR    the --out folder of a reference (for example the base commit's): bot and warp-script must equal it
#   --trace DIR  the replay logs movie1_log.txt, play3b_log.txt, attract1_log.txt (default build/trace)
#   --si FILE    the 5,600-field reference state lines (default build/host/si.txt; missing: g5600 checks the last
#                line only)
#   --si-fast FILE  the same in fast mode (default build/host/si_fast.txt; missing: g5600-fast writes it)
# env: CLANG, EXTRA_CFLAGS (the default build), CONTENT, GDI as tools/run_host.sh;
#      GATE_LOCKS="DIR1 DIR2 ...": every emulator run first takes one of these mkdir locks (waiting
#      until one is free) and gives it back when it ends; G5600_LAST overrides the expected last line;
#      GATES_ALLOW_EMPTY=1 accepts a runner without recompiled blocks (RECOMP_EMPTY: no source/recomp
#      tables). Without it such a build stops the gates, and a gate whose recompiled run reports
#      'recomp blocks 0' (an --exe runner) fails: its "recompiled" runs were the interpreter.
#      FAST_REF_EXE: fast-replay's exact reference run on this runner instead of --exe (needed when --exe links
#      an untimed set, docs/design/fast-generated-set.md: it runs only in fast mode).
REPO=$(cd "$(dirname "$0")/.." && pwd)
. "$REPO/tools/localenv.sh"
OUTDIR=$REPO/build/gates
TRACE=$REPO/build/trace
SI=$REPO/build/host/si.txt
SI_FAST=$REPO/build/host/si_fast.txt
EXE=
REF=
GATES=()
while [ $# -gt 0 ]; do
    case $1 in
    --exe) EXE=$2; shift 2 ;;
    --out) OUTDIR=$2; shift 2 ;;
    --ref) REF=$2; shift 2 ;;
    --trace) TRACE=$2; shift 2 ;;
    --si) SI=$2; shift 2 ;;
    --si-fast) SI_FAST=$2; shift 2 ;;
    -h|--help) sed -n '2,/^REPO=/p' "$0" | sed '$d'; exit 0 ;;
    -*) echo "gates.sh: unknown option $1" >&2; exit 64 ;;
    *) GATES+=("$1"); shift ;;
    esac
done
[ ${#GATES[@]} -gt 0 ] || GATES=(g5600 replay replay-pf bot warp-script g5600-fps60 fps60-replay)
# the expected last lines the caller set (they win over both tables below)
LAST_VARS="G5600_LAST G5600_FPS60_LAST G5600_FAST_LAST G5600_50_LAST G5600_FAST_50_LAST"
LAST_VARS="$LAST_VARS WARP_SCRIPT_50_LAST LAG_REPLAY_LAST"
LAST_SET=" "
for v in $LAST_VARS; do eval "[ -n \"\${$v+x}\" ]" && LAST_SET="$LAST_SET$v "; done
# The "ex" column hashes the mixed audio: a change to the mix alone (output only, such as the AICA mix's headroom,
# its interpolation or the listener's envelope, docs/design/sound.md) moves it and no other column.
G5600_LAST=${G5600_LAST:-"state 5599 02255704 12015987 B63DA59D pc 8C65510C ta 45AA7EEC ex 587D9E50"}
PF_LAST=${PF_LAST:-"state 77999 17D58A33 7F235E8F 3CC2C7C6 pc 8C641F98 ta B5EB8F20 ex 3DF6A7AF"}
# the 60 fps option's 5,600-field run (SA_FPS60=1) and mode 2's scripted wishes (9,400 fields: the Chaos 0
# fight from field 8410 on, two switches back to 30 (one at the frame wait's render wait) and two to 60).
G5600_FPS60_LAST=${G5600_FPS60_LAST:-"state 5599 348B36C5 2F8CF8C9 33ABC203 pc 8C654FE0 ta DD0846FB ex 2C7F2F69"}
# the g5600 run in fast mode (FAST_ENGINE_ABI 3, FAST_YIELD_FIELDS 2): its last line; change its CPU, RAM, sound RAM,
# pc and ta columns only with the fast runtime's rules (and then the engine abi); the ex column also moves with an
# output-only change of the mix. Abi 2 runs the boot movie before the first START press on the movie clock
# (docs/design/fast-runtime.md "Movies"); abi 3 decodes that movie's 54 pictures natively.
G5600_FAST_LAST=${G5600_FAST_LAST:-"state 5599 C8B6BF06 3188D6F2 878A2FE6 pc 8C051794 ta EE462321 ex A054FC2F"}
# the 50 Hz mode's 5,600-field runs (SA_VIDEO=50): exact mode (docs/TESTING.md's SA_VIDEO=50 line) and fast mode
G5600_50_LAST=${G5600_50_LAST:-"state 5599 EC6374AC B16B7FC8 BED1E604 pc 8C051794 ta A6D4E58A ex E811BB8B"}
G5600_FAST_50_LAST=${G5600_FAST_50_LAST:-"state 5599 E6477DC9 71E1514D 896D3029 pc 8C051794 ta CAB2DCD1 ex 77934DB1"}
WARP_SCRIPT_50_LAST=${WARP_SCRIPT_50_LAST:-"state 27999 C9AEDA45 F6029502 413736FE pc 8C051794 ta 1FA2E13A ex FA9E4C5E"}
FPS60_WANT="8600:30;8800:60;9000:30;9200:60"
FPS60_FIELDS=9400
# the lag step's scripted wishes (lag-replay): on before Station Square (field 1176, the twin GameFrame), then off, on,
# off in the Chaos 0 fight (from field 7541 in fast mode)
LAG_WANT="1000:1;8200:0;8600:1;9000:0"
LAG_FIELDS=9400
LAG_FROM=500 # armed before field 500, as the play app arms it when the player turns the row On; the replay arms at 0
# the recording's last state line and its lag pictures (lag-replay): a change that moves the lag pictures' state fails
LAG_REPLAY_LAST=${LAG_REPLAY_LAST:-"state 9399 F4C63905 BA703388 E61A109A pc 8C051794 ta 98EAABB2 ex 633B8E26"}
LAG_REPLAY_STEPS=${LAG_REPLAY_STEPS:-358}
WARP_SCRIPT="1100:char 3;12000:warp 5,2;16000:warp 7,1;20000:warp 16,0;24000:warp 26,1"
# warp-as: warps as Big (Twinkle Park), back as Sonic (Emerald Coast), as Knuckles (Casinopolis); and no card
WARP_AS_SCRIPT="1400:warp 3,1,7;9400:warp 1,0,0;11000:warp 9,0,3"
WARP_AS_FIELDS=14500
WARP_AS_NOCARD="4000:warp 3,2,5"
WARP_AS_NOCARD_FIELDS=9000
# warp-as's death case: to Chaos 0, then a warp whose request falls in the game frame before Sonic's death there
WARP_DEATH_SCRIPT="3000:warp 15,0;8408:warp 1,0"
WARP_DEATH_FIELDS=9400
CHAIN="0:s@300;8,2@600;5,0@300;26,1@300"

mkdir -p "$OUTDIR" || exit 64
OUTDIR=$(cd "$OUTDIR" && pwd)
[ -z "$REF" ] || REF=$(cd "$REF" && pwd) || exit 64
sa_content
GDI=${GDI:-${SA_GDI:-}}
[ -n "$GDI" ] || sa_require SA_GDI "the Dreamcast disc image, the .gdi file"
[ -n "$CONTENT" ] && [ -d "$CONTENT" ] || { echo "gates.sh: no content folder (set SA_CONTENT in tools/local.env, or CONTENT)" >&2; exit 64; }
[ -f "$GDI" ] || { echo "gates.sh: no disc image $GDI (set GDI)" >&2; exit 64; }
CONTENT_W=$(cygpath -m "$CONTENT")
GDI_W=$(cygpath -m "$GDI")
# The lines above hold for the PC installer's snapshot, on which the maintainer's references and recordings were made.
# The image made from the disc (tools/setup.sh, the app's first start) differs from it in 138 bytes the game never
# reads (four of them last into play), so it gives the same lines but for the RAM column (docs/TESTING.md,
# "Reference lines on your machine"). With that image in the content folder the gates that need no recording expect
# its own last lines, measured on the PC; a line the caller set still wins, and any other image keeps the table above
# (set your own lines).
IMAGE=$(python -I "$(cygpath -m "$REPO/tools/disc/checkdisc.py")" --kind "$CONTENT_W" 2>/dev/null)
if [ "$IMAGE" = prepared ]; then
    for kv in \
        "G5600_LAST=state 5599 02255704 2FD358AC B63DA59D pc 8C65510C ta 45AA7EEC ex 587D9E50" \
        "G5600_FPS60_LAST=state 5599 348B36C5 5A4703B6 33ABC203 pc 8C654FE0 ta DD0846FB ex 2C7F2F69" \
        "G5600_FAST_LAST=state 5599 C8B6BF06 CAA7ABAD 878A2FE6 pc 8C051794 ta EE462321 ex A054FC2F" \
        "G5600_50_LAST=state 5599 EC6374AC 5CD6CEBB BED1E604 pc 8C051794 ta A6D4E58A ex E811BB8B" \
        "G5600_FAST_50_LAST=state 5599 E6477DC9 3884E46A 896D3029 pc 8C051794 ta CAB2DCD1 ex 77934DB1" \
        "WARP_SCRIPT_50_LAST=state 27999 C9AEDA45 75B31017 413736FE pc 8C051794 ta 1FA2E13A ex FA9E4C5E" \
        "LAG_REPLAY_LAST=state 9399 F4C63905 7A0E6D0F E61A109A pc 8C051794 ta 98EAABB2 ex 633B8E26"; do
        case "$LAST_SET" in *" ${kv%%=*} "*) ;; *) eval "${kv%%=*}=\${kv#*=}" ;; esac
    done
    echo "gates: the content folder holds the image prepared from the disc: its own expected last lines" \
         "(the replays of the maintainer's recordings need the installer's snapshot)" >&2
fi

build() { # build EXE [cflags]: tools/run_host.sh --build-only
    echo "gates: building $1${2:+ with $2}" >&2
    OUT=$1 EXTRA_CFLAGS="$EXTRA_CFLAGS${2:+ $2}" sh "$REPO/tools/run_host.sh" --build-only > "$1.build.txt" 2>&1 ||
        { cat "$1.build.txt" >&2; return 1; }
    # a tree without generated tables builds a RECOMP_EMPTY runner: every "recompiled" run is the interpreter
    if grep -q RECOMP_EMPTY "$1.build.txt"; then
        grep RECOMP_EMPTY "$1.build.txt" >&2
        if [ "$GATES_ALLOW_EMPTY" = 1 ]; then
            echo "gates: GATES_ALLOW_EMPTY=1: going on with a runner without recompiled blocks" >&2
        else
            echo "gates: refusing a runner without recompiled blocks (generate source/recomp first," \
                 "docs/design/threaded-tier.md; GATES_ALLOW_EMPTY=1 accepts it)" >&2
            return 1
        fi
    fi
}
if [ -z "$EXE" ]; then
    EXE=$OUTDIR/sarecomp-host.exe
    build "$EXE" || exit 64
fi
[ -f "$EXE" ] || { echo "gates.sh: no runner $EXE" >&2; exit 64; }
EXE=$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")

HELD=
lock_take() {
    [ -n "$GATE_LOCKS" ] || return 0
    while :; do
        for l in $GATE_LOCKS; do
            mkdir -p "$(dirname "$l")"
            if mkdir "$l" 2>/dev/null; then HELD=$l; return 0; fi
        done
        sleep 10
    done
}
lock_give() { [ -z "$HELD" ] || rmdir "$HELD" 2>/dev/null; HELD=; }
trap 'lock_give' EXIT
trap 'lock_give; exit 130' INT TERM

# run DIR FRAMES [VAR=value ...]: the runner EXE (or $RUN_EXE) in DIR, emptied first, with only the given
# SA_ switches; its output in DIR/out.txt, its exit code in DIR/rc, its state lines in DIR/state.txt
run() {
    local d=$1 n=$2 v clean=()
    shift 2
    rm -rf "$d"
    mkdir -p "$d"
    for v in $(compgen -e); do case $v in SA_*) clean+=(-u "$v") ;; esac; done
    lock_take
    local t0=$SECONDS
    (cd "$d" && env "${clean[@]}" "$@" "${RUN_EXE:-$EXE}" "$CONTENT_W" "$GDI_W" "$n" > out.txt 2>&1)
    local rc=$?
    lock_give
    echo "$rc" > "$d/rc"
    grep '^state ' "$d/out.txt" > "$d/state.txt"
    echo "  ${d#$OUTDIR/}: exit $rc, $(wc -l < "$d/state.txt") state lines, $((SECONDS - t0)) s" >&2
    # a recompiled run needs a runner with recompiled blocks ('run: ... recomp blocks N', N > 0): with a
    # RECOMP_EMPTY runner (--exe, or GATES_ALLOW_EMPTY=1) it is the interpreter and proves nothing
    case " $* " in *" SA_NO_RECOMP=1 "*) ;; *)
        local nb
        nb=$(grep -m1 -o 'recomp blocks [0-9]*' "$d/out.txt" | grep -o '[0-9]*$')
        [ "${nb:-0}" -gt 0 ] || EMPTY="$EMPTY ${d#$OUTDIR/}(${nb:-no run: line})" ;;
    esac
    # a hung sound driver in any run (docs/design/sound.md "The ARM7's address space"): two 60-field reports in a row
    # with HUNG_ARM or more ARM7 instructions after field 1,500 (a level load gives one such report, a driver stuck in
    # a loop runs its whole budget, 128 instructions a sample, every report)
    local hung
    hung=$(awk -v max=$HUNG_ARM '
        /^frame [0-9]+:/ { f = $2 + 0 }
        /^  aica: arm / { i = $3 + 0
            if (pi && f > 1500 && i - pi >= max) { if (++row >= 2 && !at) at = f } else row = 0
            pi = i }
        END { if (at) print at }' "$d/out.txt")
    [ -z "$hung" ] || HUNG="$HUNG ${d#$OUTDIR/}(from field about $hung)"
}
HUNG_ARM=4000000
rc_of() { cat "$1/rc" 2>/dev/null || echo "?"; }
last_state() { tail -1 "$1/state.txt"; }
FAILS=0
HUNG= # the current gate's runs with a hung sound driver (run)
EMPTY= # the current gate's recompiled runs without recompiled blocks (run)
ok() {
    if [ -n "$HUNG" ]; then
        fail "${1%%:*}: the sound driver hung (two reports in a row of $HUNG_ARM or more ARM7 instructions):$HUNG"
        return
    fi
    if [ -n "$EMPTY" ] && [ "$GATES_ALLOW_EMPTY" != 1 ]; then
        fail "${1%%:*}: recompiled runs without recompiled blocks:$EMPTY (a RECOMP_EMPTY runner;" \
             "GATES_ALLOW_EMPTY=1 accepts it)"
        return
    fi
    echo "OK   $*${EMPTY:+ (GATES_ALLOW_EMPTY: no recompiled blocks in$EMPTY)}"
    EMPTY=
}
fail() { echo "FAIL $*"; FAILS=$((FAILS + 1)); EMPTY=; HUNG=; }
SKIPS=0   # gates skipped: a private input is missing
PARTIAL=0 # gates checked without their reference file (g5600, g5600-fast)
skip() { echo "SKIP $*"; SKIPS=$((SKIPS + 1)); EMPTY=; HUNG=; }
# partial MSG: the OK line of a gate checked without its reference file, counted (exit 2 when nothing failed)
partial() {
    local f0=$FAILS
    ok "$*"
    [ $FAILS -ne $f0 ] || PARTIAL=$((PARTIAL + 1))
}
# need GATE FILE...: true when every file is there; else one SKIP line naming the missing ones
need() {
    local gate=$1 f miss= n=0
    shift
    for f in "$@"; do [ -s "$f" ] || { miss="$miss $f"; n=$((n + 1)); }; done
    [ $n = 0 ] && return 0
    if [ $n = 1 ]; then skip "$gate: needs the maintainer's recording$miss"
    else skip "$gate: needs the maintainer's recordings$miss"; fi
    return 1
}
# same A B: the two files are identical (missing or empty counts as different)
same() { [ -s "$1" ] && [ -s "$2" ] && cmp -s "$1" "$2"; }
# ref_same FILE (relative to the work folder): equal to the reference's, or no --ref
ref_same() { [ -z "$REF" ] || same "$OUTDIR/$1" "$REF/$1"; }
replay_line() { grep -m1 '^replay: \(OK\|FAILED\)' "$1/out.txt"; }

gate_g5600() {
    local g=$OUTDIR/g5600 e=(SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1)
    run "$g/interp" 5600 "${e[@]}" SA_NO_RECOMP=1
    run "$g/recomp" 5600 "${e[@]}"
    run "$g/aica" 5600 "${e[@]}" SA_AICA_THREAD=1
    local why= nosi=
    [ "$(wc -l < "$g/interp/state.txt")" -eq 5600 ] || why="$why; interpreter $(wc -l < "$g/interp/state.txt") lines"
    same "$g/interp/state.txt" "$g/recomp/state.txt" || why="$why; recompiled != interpreter"
    same "$g/interp/state.txt" "$g/aica/state.txt" || why="$why; sound thread != interpreter"
    if [ -s "$SI" ]; then
        grep '^state ' "$SI" > "$g/si.txt"
        same "$g/interp/state.txt" "$g/si.txt" || why="$why; != $SI"
    else
        nosi=1 # without the reference lines: the engines and the last line only
    fi
    [ "$(last_state "$g/interp")" = "$G5600_LAST" ] || why="$why; last line '$(last_state "$g/interp")'"
    for k in interp recomp aica; do [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"; done
    if [ -n "$why" ]; then fail "g5600:${why#;}"
    elif [ -z "$nosi" ]; then ok "g5600: interpreter == recompiled == sound thread == si.txt (5,600 lines); $G5600_LAST"
    else partial "g5600: interpreter == recompiled == sound thread (5,600 lines); $G5600_LAST; not compared line by" \
                 "line: no $SI (the maintainer's reference lines; --si FILE)"
    fi
}

gate_g5600_fps60() {
    local g=$OUTDIR/g5600-fps60 e=(SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 SA_FPS60=1)
    run "$g/interp" 5600 "${e[@]}" SA_NO_RECOMP=1
    run "$g/recomp" 5600 "${e[@]}"
    local why=
    [ "$(wc -l < "$g/interp/state.txt")" -eq 5600 ] || why="$why; interpreter $(wc -l < "$g/interp/state.txt") lines"
    same "$g/interp/state.txt" "$g/recomp/state.txt" || why="$why; recompiled != interpreter"
    for k in interp recomp; do grep '^fps60: field ' "$g/$k/out.txt" > "$g/$k/fps60.txt"; done
    same "$g/interp/fps60.txt" "$g/recomp/fps60.txt" || why="$why; fps60 switch lines differ (or none)"
    [ "$(last_state "$g/interp")" = "$G5600_FPS60_LAST" ] || why="$why; last line '$(last_state "$g/interp")'"
    for k in interp recomp; do [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"; done
    if [ -z "$why" ]; then
        ok "g5600-fps60: interpreter == recompiled (5,600 lines, $(grep -c ' cadence ' "$g/recomp/fps60.txt") switches); $G5600_FPS60_LAST"
    else fail "g5600-fps60:${why#;}"; fi
}

gate_fps60_replay() {
    local g=$OUTDIR/fps60-replay why= rec=$OUTDIR/fps60-replay/record
    mkdir -p "$g"
    run "$rec" $FPS60_FIELDS SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 SA_FPS60=2 \
        SA_FPS60_WANT="$FPS60_WANT" SA_FRAMELOG=.
    local lw
    lw=$(cygpath -m "$rec/log.txt")
    run "$g/recomp" $FPS60_FIELDS SA_REPLAY="$lw" SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" $FPS60_FIELDS SA_REPLAY="$lw" SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    local nw ns n30
    nw=$(grep -c '^fps60: frame .* want ' "$rec/log.txt")
    ns=$(grep -c '^fps60: field .* cadence .* from ' "$rec/log.txt")
    n30=$(grep -c '^fps60: field .* cadence 2,2 from 1,1' "$rec/log.txt")
    [ "$nw" -ge 4 ] && [ "$n30" -ge 2 ] || why="$why; recording: $nw want lines, $n30 switches back to 30 (the script made too few)"
    for k in recomp interp; do
        local l
        l=$(replay_line "$g/$k")
        case $l in "replay: OK"*"fps60 switches (0 bad)"*) ;; *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        same "$rec/state.txt" "$g/$k/state.txt" || why="$why; $k state lines != the recording's"
    done
    if [ -z "$why" ]; then ok "fps60-replay: mode 2, $nw wishes, $ns switches ($n30 back to 30); $(replay_line "$g/recomp" | sed 's/ \[.*//');" \
                          "state lines equal on both engines ($FPS60_FIELDS)"
    else fail "fps60-replay:${why#;}"; fi
}

gate_replay() {
    local g=$OUTDIR/replay why= res= name n want
    need replay "$TRACE/movie1_log.txt" "$TRACE/play3b_log.txt" "$TRACE/attract1_log.txt" || return
    for x in "movie1 15000 5" "play3b 31835 10" "attract1 78000 26"; do
        set -- $x
        name=$1 n=$2 want=$3
        run "$g/$name" "$n" SA_REPLAY="$(cygpath -m "$TRACE/${name}_log.txt")" SA_NO_RENDER=1
        local l
        l=$(replay_line "$g/$name")
        case $l in
        "replay: OK, $want of $want checkpoints match"*) res="$res, $name $want/$want" ;;
        *) why="$why; $name: ${l:-no verdict (exit $(rc_of "$g/$name"))}" ;;
        esac
        local card
        card=$(grep -m1 '^vmu: end' "$g/$name/out.txt" | grep -o 'hash [0-9A-F]*')
        [ -z "$card" ] || res="$res (card $card)"
    done
    if [ -z "$why" ]; then ok "replay:${res#,}"; else fail "replay:${why#;}"; fi
}

gate_replay_pf() {
    local g=$OUTDIR/replay-pf why= r
    need replay-pf "$TRACE/attract1_log.txt" || return
    r=SA_REPLAY="$(cygpath -m "$TRACE/attract1_log.txt")"
    run "$g/recomp" 78000 "$r" SA_NO_RENDER=1 SA_STATELOG=1
    run "$g/interp" 78000 "$r" SA_NO_RENDER=1 SA_STATELOG=1 SA_NO_RECOMP=1
    [ "$(wc -l < "$g/recomp/state.txt")" -eq 78000 ] || why="$why; $(wc -l < "$g/recomp/state.txt") lines"
    same "$g/recomp/state.txt" "$g/interp/state.txt" || why="$why; recompiled != interpreter"
    [ "$(last_state "$g/recomp")" = "$PF_LAST" ] || why="$why; last line '$(last_state "$g/recomp")'"
    for k in recomp interp; do
        case $(replay_line "$g/$k") in "replay: OK, 26 of 26"*) ;; *) why="$why; $k: $(replay_line "$g/$k")" ;; esac
    done
    if [ -z "$why" ]; then ok "replay-pf: attract1 recompiled == interpreter on 78,000 lines; $PF_LAST"
    else fail "replay-pf:${why#;}"; fi
}

# the warpbot lines without the engine's own share figures
bot_lines() { grep '^warpbot:' "$1/out.txt" > "$1/warpbot.txt"; sed 's/; [0-9]* insns, recompiled .*//' "$1/warpbot.txt" > "$1/warpbot_common.txt"; }

gate_bot() {
    local g=$OUTDIR/bot why= res=
    local e=(SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_STATELOG=1)
    for x in "k523 5,2,3" "b837 8,3,7" "chain $CHAIN"; do
        set -- $x
        local name=$1 w=$2
        run "$g/$name/recomp" 200000 "${e[@]}" SA_WARP="$w"
        run "$g/$name/interp" 200000 "${e[@]}" SA_WARP="$w" SA_NO_RECOMP=1
        bot_lines "$g/$name/recomp"
        bot_lines "$g/$name/interp"
        same "$g/$name/recomp/state.txt" "$g/$name/interp/state.txt" || why="$why; $name: recompiled != interpreter"
        same "$g/$name/recomp/warpbot_common.txt" "$g/$name/interp/warpbot_common.txt" ||
            why="$why; $name: warpbot lines differ"
        grep -q '^warpbot: summary' "$g/$name/recomp/out.txt" || why="$why; $name: no warpbot summary"
        for f in recomp/state.txt interp/state.txt recomp/warpbot.txt interp/warpbot.txt; do
            ref_same "bot/$name/$f" || why="$why; $name/$f != reference"
        done
        res="$res, $w $(wc -l < "$g/$name/recomp/state.txt") frames"
    done
    if [ -z "$why" ]; then ok "bot:${res#,}${REF:+; equal to the reference}"; else fail "bot:${why#;}"; fi
}

gate_warp_script() {
    local g=$OUTDIR/warp-script why=
    mkdir -p "$g"
    local rec=$g/record
    run "$rec" 28000 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_SCRIPT="$WARP_SCRIPT" \
        SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    # the log's deterministic lines (not the build date, the host's timing)
    grep -E '^(rtc|video|vmu|input|hash|warp|poke):' "$rec/log.txt" > "$rec/log_det.txt" 2>/dev/null
    local lw
    lw=$(cygpath -m "$rec/log.txt")
    run "$g/recomp" 28000 SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" 28000 SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        local l s
        l=$(replay_line "$g/$k")
        s=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/$k/out.txt")
        grep -E '^(replay|shadow): ' "$g/$k/out.txt" | grep -v '^replay: [0-9]' > "$g/$k/verdict.txt"
        case $l in "replay: OK"*) case $l in *"not reached"*) why="$why; $k: $l" ;; esac ;;
                   *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        case $s in "shadow: OK"*) ;; *) why="$why; $k: ${s:-no shadow verdict}" ;; esac
        same "$rec/state.txt" "$g/$k/state.txt" || why="$why; $k state lines != the recording's"
    done
    [ "$(wc -l < "$rec/state.txt")" -eq 28000 ] || why="$why; recording: $(wc -l < "$rec/state.txt") state lines"
    for f in record/state.txt record/log_det.txt recomp/verdict.txt interp/verdict.txt; do
        ref_same "warp-script/$f" || why="$why; $f != reference"
    done
    if [ -z "$why" ]; then
        ok "warp-script: $(replay_line "$g/recomp" | sed 's/ \[.*//'); $(grep -m1 '^shadow: OK' "$g/recomp/out.txt");" \
           "state lines equal (28,000)${REF:+; equal to the reference}"
    else fail "warp-script:${why#;}"; fi
}

gate_warp_as() {
    local g=$OUTDIR/warp-as why= k
    mkdir -p "$g"
    local rec=$g/record
    run "$rec" $WARP_AS_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
        SA_WARP_SCRIPT="$WARP_AS_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    local lw na
    lw=$(cygpath -m "$rec/log.txt")
    na=$(grep -cE '^warp: frame [0-9]+ req [0-9]+ arrived level ' "$rec/log.txt")
    [ "$na" -eq 3 ] || why="$why; $na arrivals in the recording (3 wanted)"
    [ "$(grep -c ' story_index$' "$rec/log.txt")" -eq 3 ] || why="$why; not 3 story_index pokes"
    grep -qE '^warp: .* (failed|cancelled|at the title|buttons back)' "$rec/log.txt" &&
        why="$why; $(grep -m1 -E '^warp: .* (failed|cancelled|at the title|buttons back)' "$rec/log.txt")"
    run "$g/recomp" $WARP_AS_FIELDS SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" $WARP_AS_FIELDS SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        local l s
        l=$(replay_line "$g/$k")
        s=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/$k/out.txt")
        case $l in "replay: OK"*) case $l in *"not reached"*) why="$why; $k: $l" ;; esac ;;
                   *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        case $s in "shadow: OK"*) ;; *) why="$why; $k: ${s:-no shadow verdict}" ;; esac
        grep -q "^replay: a fast build's recording" "$g/$k/out.txt" || why="$why; $k: not replayed in fast mode"
        same "$rec/state.txt" "$g/$k/state.txt" || why="$why; $k state lines != the recording's"
    done
    # no card, exact engine: the quit's last field starts the title's blocking load, so the first boundary in game
    # mode 0xA is inside it: no write there; the title runs and is left to the player
    local nc=$g/nocard
    run "$nc" $WARP_AS_NOCARD_FIELDS SA_RTC_BASE=2400000000 SA_VMU=none SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
        SA_WARP_SCRIPT="$WARP_AS_NOCARD" SA_FRAMELOG=. SA_NO_RENDER=1
    grep -q '^warp: .* waiting (the title loads: the game is inside a frame)' "$nc/log.txt" ||
        why="$why; no card: no 'the title loads' line"
    grep -q '^warp: .* at the title (the title runs' "$nc/log.txt" || why="$why; no card: not left at the title"
    grep -q ' story_start$' "$nc/log.txt" && why="$why; no card: game mode written"
    # a death in the game frame after a request (warp.c request_lost): Sonic at Chaos 0 with no input dies at field
    # 8440 in fast mode on a blank card, and the warp armed at 8408 requests at 8438: the death takes the exit request.
    # The life is lost as watching; the warp withdraws its writes, waits for the restart and arrives. Recorded, replayed
    # with the shadow check on both engines (a replay keeps the recording's fields)
    local dr=$g/death
    run "$dr" $WARP_DEATH_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
        SA_WARP_SCRIPT="$WARP_DEATH_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    grep -q '^warp: frame 8440 req 2 the game took another exit first (the level state left free play: level state 6' \
        "$dr/log.txt" || why="$why; death: the death at 8440 did not take the request of 8438 (the death's field moved?)"
    grep -qE '^warp: frame [0-9]+ req 2 arrived level 1 act 0 ' "$dr/log.txt" || why="$why; death: no arrival after it"
    grep -qE '^warp: .* (failed|cancelled)' "$dr/log.txt" &&
        why="$why; death: $(grep -m1 -E '^warp: .* (failed|cancelled)' "$dr/log.txt")"
    lw=$(cygpath -m "$dr/log.txt")
    for k in recomp interp; do
        local l s x=
        [ $k = interp ] && x=SA_NO_RECOMP=1
        run "$g/death-$k" $WARP_DEATH_FIELDS SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 $x
        l=$(replay_line "$g/death-$k")
        s=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/death-$k/out.txt")
        case $l in "replay: OK"*) case $l in *"not reached"*) why="$why; death-$k: $l" ;; esac ;;
                   *) why="$why; death-$k: ${l:-no verdict (exit $(rc_of "$g/death-$k"))}" ;; esac
        case $s in "shadow: OK"*) ;; *) why="$why; death-$k: ${s:-no shadow verdict}" ;; esac
        same "$dr/state.txt" "$g/death-$k/state.txt" || why="$why; death-$k state lines != the recording's"
    done
    if [ -z "$why" ]; then
        ok "warp-as: 3 arrivals (Big, Sonic, Knuckles) in fast mode;" \
           "$(replay_line "$g/recomp" | sed 's/ \[.*//'); $(grep -m1 '^shadow: OK' "$g/recomp/out.txt");" \
           "state lines equal; no card: no write inside the title's load, the title left to the player;" \
           "a death after the request: withdrawn, armed again, arrived ($(replay_line "$g/death-recomp" | sed 's/ \[.*//'))"
    else fail "warp-as:${why#;}"; fi
}

# proven-waits: the fast runtime's proven waits (core/fast/fast.c), off against on, and the unsafe control: Sonic's
# story, a warp as Tails to Casinopolis through the Station Square Chao garden, then back as Sonic through it again:
# the second garden entry of a session, whose entry save crawled 13.6 s on a console
PROVEN_SCRIPT="1100:char 0;1668:menu 9,1,2;3500:menu 9,0,0"
PROVEN_FIELDS=6500
PROVEN_UNSAFE_FIELDS=1200
gate_proven_waits() {
    local g=$OUTDIR/proven-waits l
    local e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_LIVES=0 SA_WARP_UPGRADES=2
             SA_SKIP=1 SA_SKIP_AUTO=60 SA_WARP_SCRIPT="$PROVEN_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_STATELOG_REGS=1
             SA_NO_RENDER=1)
    run "$g/off" $PROVEN_FIELDS "${e[@]}" SA_FAST_PROVEN=0
    run "$g/on" $PROVEN_FIELDS "${e[@]}"
    run "$g/unsafe" $PROVEN_UNSAFE_FIELDS "${e[@]}" SA_FAST_PROVEN=unsafe
    l=$(python -I "$(cygpath -m "$REPO/tools/reports/proven_ab.py")" "$(cygpath -m "$g/off")" "$(cygpath -m "$g/on")" \
        "$(cygpath -m "$g/unsafe")" 2>&1 | tail -1)
    case $l in "OK   "*) ok "${l#OK   }" ;;
               "FAIL "*) fail "${l#FAIL }" ;;
               *) fail "proven-waits: no verdict (${l:-nothing}; exits $(rc_of "$g/off") $(rc_of "$g/on") $(rc_of "$g/unsafe"))" ;;
    esac
}

SKIP_SESSION=(SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_SCRIPT="1100:char 5" SA_WARP_LIVES=0
              SA_WARP_UPGRADES=0 SA_STATELOG=1 SA_NO_RENDER=1)
gate_scene_skip() {
    local g=$OUTDIR/scene-skip why= n=7500 k l
    mkdir -p "$g"
    run "$g/record" $n "${SKIP_SESSION[@]}" SA_SKIP=1 SA_SKIP_AUTO=60 SA_FRAMELOG=.
    local lw
    lw=$(cygpath -m "$g/record/log.txt")
    grep -E '^skip: [0-9]' "$g/record/out.txt" > "$g/record/summary.txt"
    grep -q '^skip: [0-9]* presses, 2 scenes, 1 movies skipped, 0 refused' "$g/record/summary.txt" ||
        why="$why; recording: $(cat "$g/record/summary.txt")"
    run "$g/recomp" $n SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" $n SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        l=$(replay_line "$g/$k")
        case $l in "replay: OK"*) ;; *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        grep -q '^replay skip: 2 scene records (2 written, 0 refused), 1 movie stops' "$g/$k/out.txt" ||
            why="$why; $k: $(grep -m1 '^replay skip:' "$g/$k/out.txt")"
        grep -q '^shadow: OK' "$g/$k/out.txt" || why="$why; $k: no shadow OK"
        same "$g/record/state.txt" "$g/$k/state.txt" || why="$why; $k state lines != the recording's"
    done
    # a drifted recording: the first scene skip's record and writes 100 fields earlier (before its scene began)
    local sf
    sf=$(grep -m1 '^skip: frame [0-9]* scene ' "$g/record/log.txt" | cut -d' ' -f3)
    awk -v f="$sf" '($1 == "skip:" || ($1 == "poke:" && $NF ~ /^scene_skip:/)) && $3 == f { $3 = f - 100 } { print }' \
        "$g/record/log.txt" > "$g/drift.txt"
    run "$g/drift" $n SA_REPLAY="$(cygpath -m "$g/drift.txt")" SA_STATELOG=1 SA_NO_RENDER=1
    grep -q '^replay skip MISMATCH' "$g/drift/out.txt" && grep -q '^replay: FAILED' "$g/drift/out.txt" ||
        why="$why; drifted replay: $(replay_line "$g/drift")"
    # the player's own card (SA_SKIP_REAL=1), its image written (SA_VMU=file): Amy's proven scene EV0060 and her story
    # movie (movie 4, file index 5: open there) are skipped, EV0061 (no row: its cut leaves things behind in free play)
    # is not pressed and plays; the card after the save at the end of her opening equals
    # the watched session's but the play time and the record's checksum (file bytes 0x18A80-81, 0x18A84-85), the
    # file's CRC (0x18E46-47) and the directory's time stamp (0x1FA15-16)
    local c
    rm -f "$g/real.card" "$g/watched.card"
    run "$g/real" 13000 "${SKIP_SESSION[@]}" SA_SKIP=1 SA_SKIP_AUTO=60 SA_SKIP_REAL=1 \
        SA_VMU="$(cygpath -m "$g/real.card")" SA_VMU_RW=1
    run "$g/watched" 13000 "${SKIP_SESSION[@]}" SA_VMU="$(cygpath -m "$g/watched.card")" SA_VMU_RW=1
    grep -q '^skip: 2 presses, 1 scenes, 1 movies skipped, 0 refused' "$g/real/out.txt" &&
        grep -q '^skip: frame [0-9]* movie$' "$g/real/out.txt" &&
        grep -q '^skip: frame [0-9]* scene EV0060 char 5' "$g/real/out.txt" &&
        ! grep -q '^skip: frame [0-9]* press scene EV0061' "$g/real/out.txt" ||
        why="$why; real card: $(grep -m1 '^skip: [0-9]' "$g/real/out.txt")"
    if [ -s "$g/real.card" ] && [ -s "$g/watched.card" ]; then
        c=$(cmp -l "$g/real.card" "$g/watched.card" | awk '{ printf "%X ", $1 - 1 }')
        for k in $c; do case $k in 18A80|18A81|18A84|18A85|18E46|18E47|1FA15|1FA16) ;;
            *) why="$why; real card: the card differs from the watched one at $k ($c)"; break ;; esac; done
        case " $c " in *" 18A80 "*) ;; *) why="$why; real card: the play time is equal ($c): no save after the skips?" ;; esac
    else why="$why; real card: no card image (no save)"; fi
    # Sonic's opening on the player's card: EV0001 skipped (with its flag repair); EV002B (no row) plays
    run "$g/realS" 6000 "${SKIP_SESSION[@]/1100:char 5/1100:char 0}" SA_SKIP=1 SA_SKIP_AUTO=60 SA_SKIP_REAL=1
    grep -q '^skip: 1 presses, 1 scenes, 0 movies skipped, 0 refused' "$g/realS/out.txt" &&
        grep -q 'scene_skip:flag_01$' "$g/realS/out.txt" ||
        why="$why; real card, Sonic: $(grep -m1 '^skip: [0-9]' "$g/realS/out.txt")"
    # Knuckles' opening on the player's card with a press in the first field of each scene and movie
    # (SA_SKIP_AUTO=1): his story movie (movie 5, file index 6: open there) is stopped; his first scene EV0080 (a
    # proven row whose context matches a blank card) is pressed in the level's start and cut only once the level
    # runs and the scene's start task has gone (sceneskip.h, "A press in a scene's start-up": at least 60 fields
    # after the press); the story movie that follows the cut (open there too) is stopped as well; the recording
    # replays on the interpreter with the shadow check (the stops and the cut where they were, state lines equal to
    # the recording's)
    run "$g/realK" 3600 "${SKIP_SESSION[@]/1100:char 5/1100:char 3}" SA_SKIP=1 SA_SKIP_AUTO=1 SA_SKIP_REAL=1 \
        SA_FRAMELOG=.
    grep -q '^skip: 3 presses, 1 scenes, 2 movies skipped, 0 refused' "$g/realK/out.txt" ||
        why="$why; real card, Knuckles: $(grep -m1 '^skip: [0-9]' "$g/realK/out.txt")"
    local kp kc
    kp=$(grep -m1 '^skip: frame [0-9]* press scene EV0080' "$g/realK/out.txt" | cut -d' ' -f3)
    kc=$(grep -m1 '^skip: frame [0-9]* scene EV0080 char 3' "$g/realK/out.txt" | cut -d' ' -f3)
    [ -n "$kp" ] && [ -n "$kc" ] && [ $((kc - kp)) -ge 60 ] ||
        why="$why; real card, Knuckles: EV0080 pressed at '$kp', cut at '$kc' (not deferred past the level's start)"
    run "$g/realKr" 3600 SA_REPLAY="$(cygpath -m "$g/realK/log.txt")" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 \
        SA_NO_RECOMP=1
    case $(replay_line "$g/realKr") in "replay: OK"*) ;; *) why="$why; real card, Knuckles' replay: $(replay_line "$g/realKr")" ;; esac
    grep -q '^replay skip: 1 scene records (1 written, 0 refused), 2 movie stops' "$g/realKr/out.txt" ||
        why="$why; real card, Knuckles' replay: $(grep -m1 '^replay skip:' "$g/realKr/out.txt")"
    same "$g/realK/state.txt" "$g/realKr/state.txt" || why="$why; real card, Knuckles: replay state lines != the recording's"
    # movie 7 (file index 8) on the player's card: Knuckles' story in fast mode, the game's own player path made to
    # play it by a poke of the movie queue word (7 for the game's 2 at boundary 8170), a script press at 8300: not
    # taken on the player's card, stopped on a closed one (so it plays there); the press not taken leaves the game as
    # the same session with no skip module and no press (m7watch: state lines equal)
    local m7=(SA_FAST=1 SA_POKE16=8170:8C7A7F1C=7 SA_SKIP=1)
    run "$g/m7closed" 8400 "${SKIP_SESSION[@]/1100:char 5/1100:char 3;8300:skip}" "${m7[@]}"
    run "$g/m7real" 8400 "${SKIP_SESSION[@]/1100:char 5/1100:char 3;8300:skip}" "${m7[@]}" SA_SKIP_REAL=1
    run "$g/m7watch" 8400 "${SKIP_SESSION[@]/1100:char 5/1100:char 3}" SA_FAST=1 SA_POKE16=8170:8C7A7F1C=7
    same "$g/m7real/state.txt" "$g/m7watch/state.txt" ||
        why="$why; movie 7, real card: the press not taken changed the game (state lines != the session without it)"
    grep -q '^skip: 1 presses, 0 scenes, 1 movies skipped, 0 refused' "$g/m7closed/out.txt" ||
        why="$why; movie 7, closed card: $(grep -m1 '^skip: [0-9]' "$g/m7closed/out.txt")"
    grep -q '^skip: 0 presses, 0 scenes, 0 movies skipped, 0 refused' "$g/m7real/out.txt" ||
        why="$why; movie 7, real card: $(grep -m1 '^skip: [0-9]' "$g/m7real/out.txt")"
    # g5600 with the module live and no press
    run "$g/g5600" 5600 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 SA_SKIP=1
    [ "$(last_state "$g/g5600")" = "$G5600_LAST" ] || why="$why; g5600 with SA_SKIP=1: '$(last_state "$g/g5600")'"
    run "$g/pad" 10 SA_PRESS_START40=1 SA_SKIP=1 SA_SKIP_PAD=1 SA_NO_RECOMP=1 # refused before the first field
    grep -q 'SA_SKIP_PAD takes skip presses from the pad' "$g/pad/out.txt" && [ "$(rc_of "$g/pad")" != 0 ] ||
        why="$why; SA_SKIP_PAD with SA_PRESS_START40 not refused"
    if [ -z "$why" ]; then
        ok "scene-skip: $(replay_line "$g/recomp" | sed 's/ \[.*//');" \
           "$(grep -m1 '^replay skip:' "$g/recomp/out.txt");" \
           "state lines equal on both engines ($n); drifted: MISMATCH; real card: the proven scenes and the open movies" \
           "skipped, the card as watched but play time, checksums and time stamp, unproven scenes and movie 7 not" \
           "taken; g5600 unchanged"
    else fail "scene-skip:${why#;}"; fi
}

gate_g5600_fast() {
    local g=$OUTDIR/g5600-fast e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1) why= k
    run "$g/interp" 5600 "${e[@]}" SA_NO_RECOMP=1
    run "$g/recomp" 5600 "${e[@]}"
    run "$g/aica" 5600 "${e[@]}" SA_AICA_THREAD=1
    [ "$(wc -l < "$g/interp/state.txt")" -eq 5600 ] || why="$why; interpreter $(wc -l < "$g/interp/state.txt") lines"
    same "$g/interp/state.txt" "$g/recomp/state.txt" || why="$why; recompiled != interpreter"
    same "$g/interp/state.txt" "$g/aica/state.txt" || why="$why; sound thread != interpreter"
    for k in interp recomp aica; do
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"
        grep -q '^fast: watchdog' "$g/$k/out.txt" && why="$why; $k: a watchdog line"
        grep -q '^fast: 5600 fields' "$g/$k/out.txt" || why="$why; $k: not in fast mode"
    done
    [ -z "$G5600_FAST_LAST" ] || [ "$(last_state "$g/interp")" = "$G5600_FAST_LAST" ] ||
        why="$why; last line '$(last_state "$g/interp")'"
    local ref="written to $SI_FAST"
    if [ -s "$SI_FAST" ]; then
        grep '^state ' "$SI_FAST" > "$g/si_fast.txt"
        same "$g/interp/state.txt" "$g/si_fast.txt" && ref="== $SI_FAST" || why="$why; != $SI_FAST"
    elif [ -z "$why" ]; then
        mkdir -p "$(dirname "$SI_FAST")" && cp "$g/interp/state.txt" "$SI_FAST" || why="$why; cannot write $SI_FAST"
    fi
    if [ -n "$why" ]; then fail "g5600-fast:${why#;}"
    elif [ "$ref" = "== $SI_FAST" ]; then
        ok "g5600-fast: interpreter == recompiled == sound thread (5,600 lines, $ref); $(last_state "$g/interp")"
    else # no reference lines: the engines and the last line only; this run's lines are written as the reference
        partial "g5600-fast: interpreter == recompiled == sound thread (5,600 lines, $ref); $(last_state "$g/interp");" \
                "not compared line by line: there was no $SI_FAST (the maintainer's reference lines; --si-fast FILE)"
    fi
}

gate_fast_probe() {
    # the g5600 run in fast mode with lookups nobody asked for (host SA_LOOKUP_PROBE, recomp.c): the guest state must
    # not depend on what the recompiler looked up and so watched. "clinks" is the first call-link version's pattern (it
    # moved field 207 before the movie native's fix); table/8 every field watches far more
    local g=$OUTDIR/fast-probe e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1) why= k
    if [ ! -s "$SI_FAST" ]; then
        skip "fast-probe: needs the reference state lines $SI_FAST (g5600-fast writes them when they are missing: run it first)"
        return
    fi
    run "$g/clinks" 5600 "${e[@]}" SA_LOOKUP_PROBE=clinks
    run "$g/table8" 5600 "${e[@]}" SA_LOOKUP_PROBE=table/8 SA_LOOKUP_PROBE_ALL=1
    grep '^state ' "$SI_FAST" > "$g/si_fast.txt"
    for k in clinks table8; do
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"
        grep -q '^lookup probe: [1-9]' "$g/$k/out.txt" || why="$why; $k: no lookup probe (a runner without it, or no such PCs)"
        same "$g/$k/state.txt" "$g/si_fast.txt" || why="$why; $k != $SI_FAST from $(diff "$g/si_fast.txt" "$g/$k/state.txt" | grep -m1 -o '^> state [0-9]*' | sed 's/> state /field /')"
    done
    if [ -z "$why" ]; then ok "fast-probe: g5600-fast with lookups nobody asked for (clinks, table/8) == $SI_FAST; $(grep -h -m1 '^lookup probe: .*passes' "$g/table8/out.txt")"
    else fail "fast-probe:${why#;}"; fi
}

gate_fast_replay() {
    local g=$OUTDIR/fast-replay why= k
    need fast-replay "$TRACE/play3b_log.txt" || return
    mkdir -p "$g"
    local r=SA_REPLAY="$(cygpath -m "$TRACE/play3b_log.txt")"
    # the reference is an exact run: FAST_REF_EXE gives a runner with the exact tables when --exe links an untimed set
    # (docs/design/fast-generated-set.md: such a runner runs only in fast mode)
    RUN_EXE=$FAST_REF_EXE run "$g/ref" 31835 "$r" SA_NO_RENDER=1 SA_STEPHASH=ref.log
    grep -q '^fast: fast mode on' "$g/ref/out.txt" &&
        why="$why; the exact reference ran in fast mode (--exe links an untimed set: set FAST_REF_EXE to an exact runner)"
    run "$g/record" 31835 SA_FAST=1 "$r" SA_NO_RENDER=1 SA_STEPHASH=fast.log SA_STEPLOCK="$(cygpath -m "$g/ref/ref.log")" \
        SA_FRAMELOG=.
    grep -q '^engine: fast ' "$g/record/log.txt" || why="$why; the recording has no engine: fast line"
    local nh card
    nh=$(grep -c '^hash: ' "$g/record/log.txt")
    card=$(grep -m1 '^vmu: end' "$g/record/out.txt" | grep -o 'hash [0-9A-F]*')
    local lw
    lw=$(cygpath -m "$g/record/log.txt")
    run "$g/recomp" 31835 SA_REPLAY="$lw" SA_NO_RENDER=1
    run "$g/interp" 31835 SA_REPLAY="$lw" SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        case $(replay_line "$g/$k") in "replay: OK, $nh of $nh checkpoints match"*) ;;
            *) why="$why; $k: $(replay_line "$g/$k")" ;; esac
        [ "$(grep -m1 '^vmu: end' "$g/$k/out.txt" | grep -o 'hash [0-9A-F]*')" = "$card" ] || why="$why; $k: card end differs"
        grep -q '^replay: a fast build.s recording' "$g/$k/out.txt" || why="$why; $k: not replayed in fast mode"
        grep -q '^fast: watchdog' "$g/$k/out.txt" && why="$why; $k: a watchdog line"
    done
    [ "${nh:-0}" -ge 10 ] || why="$why; the recording has $nh checkpoints"
    if [ -z "$why" ]; then ok "fast-replay: play3b in fast mode (step-locked), $nh of $nh checkpoints on both engines, card $card"
    else fail "fast-replay:${why#;}"; fi
}

# The 50 Hz mode (the play app's Settings row "Video mode", config video=50; docs/design/video-timing.md):
# g5600-50 is g5600 with SA_VIDEO=50 (exact mode), g5600-fast-50 is g5600-fast with SA_VIDEO=50, and warp-script-50
# records the warp script in fast mode and 50 Hz and replays it on both engines (the recording's "video: mode 50"
# line sets the mode; no SA_VIDEO in the replays). Neither has a line-by-line reference file: the engines are
# compared with each other on every line, and the last line with G5600_50_LAST / G5600_FAST_50_LAST /
# WARP_SCRIPT_50_LAST.
gate_g5600_50_run() { # gate_g5600_50_run NAME LAST [SA_FAST=1]
    local name=$1 last=$2 g=$OUTDIR/$1 why= k
    shift 2
    local e=(SA_VIDEO=50 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 "$@")
    run "$g/interp" 5600 "${e[@]}" SA_NO_RECOMP=1
    run "$g/recomp" 5600 "${e[@]}"
    run "$g/aica" 5600 "${e[@]}" SA_AICA_THREAD=1
    [ "$(wc -l < "$g/interp/state.txt")" -eq 5600 ] || why="$why; interpreter $(wc -l < "$g/interp/state.txt") lines"
    same "$g/interp/state.txt" "$g/recomp/state.txt" || why="$why; recompiled != interpreter"
    same "$g/interp/state.txt" "$g/aica/state.txt" || why="$why; sound thread != interpreter"
    for k in interp recomp aica; do
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"
        grep -qE '^video: mode 50( |$)' "$g/$k/out.txt" || why="$why; $k: no 'video: mode 50' line"
        case " $* " in *" SA_FAST=1 "*)
            grep -q '^fast: watchdog' "$g/$k/out.txt" && why="$why; $k: a watchdog line"
            grep -q '^fast: 5600 fields' "$g/$k/out.txt" || why="$why; $k: not in fast mode" ;;
        esac
    done
    [ "$(last_state "$g/interp")" = "$last" ] || why="$why; last line '$(last_state "$g/interp")'"
    if [ -z "$why" ]; then ok "$name: interpreter == recompiled == sound thread (5,600 lines, 50 Hz); $last"
    else fail "$name:${why#;}"; fi
}
gate_g5600_50() { gate_g5600_50_run g5600-50 "$G5600_50_LAST"; }
gate_g5600_fast_50() { gate_g5600_50_run g5600-fast-50 "$G5600_FAST_50_LAST" SA_FAST=1; }

gate_warp_script_50() {
    local g=$OUTDIR/warp-script-50 why= k
    mkdir -p "$g"
    local rec=$g/record
    run "$rec" 28000 SA_FAST=1 SA_VIDEO=50 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 \
        SA_WARP_SCRIPT="$WARP_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    grep -qE '^video: mode 50( |$)' "$rec/log.txt" || why="$why; the recording has no 'video: mode 50' line"
    grep -q '^engine: fast ' "$rec/log.txt" || why="$why; the recording has no engine: fast line"
    local lw na
    lw=$(cygpath -m "$rec/log.txt")
    na=$(grep -c '^warp: .* arrived ' "$rec/log.txt")
    run "$g/recomp" 28000 SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" 28000 SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        local l s
        l=$(replay_line "$g/$k")
        s=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/$k/out.txt")
        case $l in "replay: OK"*) case $l in *"not reached"*) why="$why; $k: $l" ;; esac ;;
                   *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        case $s in "shadow: OK"*) ;; *) why="$why; $k: ${s:-no shadow verdict}" ;; esac
        grep -qE '^video: mode 50( |$)' "$g/$k/out.txt" || why="$why; $k: not replayed in 50 Hz"
        grep -q "^replay: a fast build's recording" "$g/$k/out.txt" || why="$why; $k: not replayed in fast mode"
        grep -q '^fast: watchdog' "$g/$k/out.txt" && why="$why; $k: a watchdog line"
        same "$rec/state.txt" "$g/$k/state.txt" || why="$why; $k state lines != the recording's"
    done
    [ "$(wc -l < "$rec/state.txt")" -eq 28000 ] || why="$why; recording: $(wc -l < "$rec/state.txt") state lines"
    [ "$na" -ge 4 ] || why="$why; $na arrivals in the recording"
    [ "$(last_state "$rec")" = "$WARP_SCRIPT_50_LAST" ] || why="$why; last line '$(last_state "$rec")'"
    if [ -z "$why" ]; then
        ok "warp-script-50: $(replay_line "$g/recomp" | sed 's/ \[.*//');" \
           "$(grep -m1 '^shadow: OK' "$g/recomp/out.txt");" \
           "state lines equal (28,000, fast mode, 50 Hz); $(last_state "$rec")"
    else fail "warp-script-50:${why#;}"; fi
}

# sound-driver: the sound driver keeps running through Sand Hill (docs/design/sound.md "The ARM7's address space").
# The warp bot rides Sand Hill in fast mode with the play app's real-time sound clock (rtsim.c), in eight histories
# (SNDDRV_RUNS: either character, either act, from a fresh boot or after another stage, two bot seeds; each hung on
# the old decode 5 to 16 s after the arrival). The stage's board asks for a program its bank lacks, and with
# the old decode the driver's note-on then walked a layer list through addresses that read 0 and hung (on the
# console: stuck loops, no more key-ons, the music stream unfed). Required in each: arrived in level 38; after
# the arrival no two 60-field reports in a row with SNDDRV_MAX_ARM or more ARM7 instructions (a hung driver runs its
# full budget, 128 a sample: 5.6 million and more; a level load gives one such report); key-ons in the run's last
# 1,000 fields; no muted stream block after the arrival (rtsim's field lines); and ARM7 accesses at 0x810000 and above (the runner's
# "far" count, arm7.h g_arm7_far): the refused request was met and its walk ended, so the run tested the repair.
SNDDRV_FIELDS=12000
SNDDRV_MAX_ARM=4000000
# name|SA_WARP|SA_BOT_SEED
SNDDRV_RUNS="t0|38,0,2|1 t0s2|38,0,2|2 t1|38,1,2|1 s1|38,1,0|1 s-mr|0:33,0@1500;38,1@5000|1 s-tp|0:3,0@1500;38,1@5000|1
t-mr|2:33,0@1500;38,0@5000|1 t-cp|2:9,1@1500;38,0@5000|1"
gate_sound_driver() {
    local g=$OUTDIR/sound-driver why= r name wv seed summ=
    for r in $SNDDRV_RUNS; do
        IFS='|' read -r name wv seed <<< "$r"
        run "$g/$name" $SNDDRV_FIELDS SA_FAST=1 SA_AUDIO_CLOCK=real SA_NO_RENDER=1 SA_RTC_BASE=2400000000 \
            "SA_WARP=$wv" SA_BOT_FRAMES=5000 SA_BOT_SEED=$seed
        local o=$g/$name/out.txt at
        [ "$(rc_of "$g/$name")" = 0 ] || why="$why; $name: exit $(rc_of "$g/$name")"
        at=$(grep -m1 -o 'warp: frame [0-9]* req [0-9]* [a-z-]*arrived level 38 ' "$o" | awk '{ print $3 }')
        if [ -z "$at" ]; then why="$why; $name: never arrived in Sand Hill"; continue; fi
        # "frame N:" report lines, each followed by its "  aica: arm I instr, key-ons K, ..., far F" line
        local bad worst kon tot far
        read -r bad worst kon tot far < <(awk -v at="$at" -v max=$SNDDRV_MAX_ARM '
            /^frame [0-9]+:/ { f = $2 + 0 }
            /^  aica: arm / { i = $3 + 0; k = $6 + 0; fr = $NF + 0; n++; F[n] = f; K[n] = k
                if (f > at && pi) { if (i - pi >= max) { if (++row == 2) bad++ } else row = 0
                                    if (i - pi > worst) worst = i - pi }
                if (f <= at) fa = fr
                pi = i }
            END { kl = 0; for (j = 1; j <= n; j++) if (F[j] <= F[n] - 1000) kl = K[j]
                  printf "%d %d %d %d %d\n", bad, worst, K[n] - kl, K[n], fr - fa }' "$o")
        [ "${bad:-1}" = 0 ] || why="$why; $name: the driver hung (two reports in a row of $SNDDRV_MAX_ARM or more, worst $worst)"
        [ "${kon:-0}" -gt 0 ] || why="$why; $name: no key-on in the last 1,000 fields (key-ons $tot)"
        [ "${far:-0}" -gt 0 ] || why="$why; $name: no ARM7 access at 0x810000 and above after the arrival (the repair untested)"
        # muted blocks in rtsim's 600-field windows that begin after the arrival (a stage before Sand Hill on a slow
        # interpreter-only runner, or a level load, can starve the stream for a moment; a hung driver mutes thousands)
        local mu
        mu=$(awk -v at="$at" '/^rtsim: field [0-9]+ wall / { f = $3 + 0
                 for (j = 4; j < NF; j++) if ($j == "muted") m = $(j + 1) + 0
                 if (f - 600 >= at) { s += m; n++ } }
             END { if (n) print s }' "$o")
        [ "${mu:-x}" = 0 ] || why="$why; $name: muted stream block entries after the arrival ${mu:-(no rtsim field line)}"
        summ="$summ, $name ${worst:-?}/${kon:-?}/${far:-?}"
    done
    if [ -z "$why" ]; then
        ok "sound-driver: Sand Hill on the real-time clock, 8 histories: no hung driver, key-ons to the end, 0 muted;" \
           "most ARM7 instructions in 60 fields after the arrival / key-ons in the last 1,000 fields / far accesses:${summ#,}"
    else fail "sound-driver:${why#;}"; fi
}

gate_lag_replay() {
    local g=$OUTDIR/lag-replay why= rec=$OUTDIR/lag-replay/record k
    mkdir -p "$g"
    run "$rec" $LAG_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 \
        SA_LAGSTEP=2 SA_LAGSTEP_FROM=$LAG_FROM SA_LAGSTEP_WANT="$LAG_WANT" SA_FRAMELOG=.
    local lw
    lw=$(cygpath -m "$rec/log.txt")
    run "$g/recomp" $LAG_FIELDS SA_REPLAY="$lw" SA_STATELOG=1 SA_NO_RENDER=1
    # the interpreter's replay also logs every entry of the sound library's server (SA_CALLS) and the step count of
    # every gameplay field (SA_LAG_TRACE), logging only: the server is the vsync callback's zero branch's work that
    # step 1 skipped (lagstep.h)
    run "$g/interp" $LAG_FIELDS SA_REPLAY="$lw" SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1 SA_CALLS=8C643ED8 \
        SA_CALLS_MAX=100000 SA_LAG_TRACE=1
    local nw non noff endl steps fired missed twin
    nw=$(grep -c '^lag: frame .* want ' "$rec/log.txt")
    non=$(grep -c '^lag: field .* on total ' "$rec/log.txt")
    noff=$(grep -c '^lag: field .* off total ' "$rec/log.txt")
    endl=$(grep -m1 '^lag: end ' "$rec/out.txt")
    steps=$(echo "$endl" | sed -n 's/.* steps \([0-9]*\) .*/\1/p')
    twin=$(echo "$endl" | sed -n 's/.* twin \([0-9]*\) .*/\1/p')
    fired=$(echo "$endl" | sed -n 's/.* fired \([0-9]*\) .*/\1/p')
    missed=$(echo "$endl" | sed -n 's/.* missed \([0-9]*\) .*/\1/p')
    [ "$nw" -ge 4 ] && [ "$non" -ge 2 ] && [ "$noff" -ge 2 ] ||
        why="$why; recording: $nw want lines, $non on and $noff off lines (the script made too few)"
    [ -n "$steps" ] && [ "$steps" -ge 100 ] && [ "${twin:-0}" -ge 1 ] && [ "$fired" = "$steps" ] && [ "$missed" = 0 ] ||
        why="$why; recording: ${endl:-no lag: end line} (want 100+ steps, 1+ in the twin, all fired, 0 missed)"
    [ "$(wc -l < "$rec/state.txt")" -eq $LAG_FIELDS ] || why="$why; recording: $(wc -l < "$rec/state.txt") state lines"
    [ "$steps" = "$LAG_REPLAY_STEPS" ] || why="$why; recording: $steps lag pictures (the reference: $LAG_REPLAY_STEPS)"
    [ "$(tail -n 1 "$rec/state.txt")" = "$LAG_REPLAY_LAST" ] ||
        why="$why; recording: last state line $(tail -n 1 "$rec/state.txt") (the reference: $LAG_REPLAY_LAST)"
    grep -q "^lag: mode 2 .*" "$rec/log.txt" && [ "$(grep -c '^lag: mode ' "$rec/log.txt")" = 1 ] ||
        why="$why; recording: not one mode line"
    grep -q '^lag: mode 2 effective 2 code ok step 2' "$rec/log.txt" || why="$why; recording: no step 2 mode line"
    for k in recomp interp; do
        local l
        l=$(replay_line "$g/$k")
        case $l in "replay: OK"*"lag switches (0 bad)"*) ;;
            *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        grep -q '^replay: a fast build.s recording' "$g/$k/out.txt" || why="$why; $k: not replayed in fast mode"
        same "$rec/state.txt" "$g/$k/state.txt" || why="$why; $k state lines != the recording's"
    done
    # the sound server in lag runs: a field inside a run of lag pictures (the step count rose over the 3 fields before
    # it and over the 3 after it) gets the server about once a lag picture of 3 fields; step 1 gave it none
    local srv lagf
    read -r srv lagf < <(awk '
        $1 == "lagtrace:" { for (i = 2; i < NF; i++) if ($i == "steps") st[$3 + 0] = $(i + 1) + 0 }
        $1 == "call:" && $6 == "8C643ED8" { c[$3 + 0]++ }
        END {
            for (f in st)
                if ((f - 3) in st && (f + 3) in st && st[f] > st[f - 3] && st[f + 3] > st[f]) { n++; s += c[f] }
            print s + 0, n + 0
        }' "$g/interp/out.txt")
    [ "${lagf:-0}" -gt 300 ] && [ $((srv * 4)) -ge "$lagf" ] ||
        why="$why; the sound server ran ${srv:-?} times in ${lagf:-?} fields inside lag runs (want one a lag picture)"
    if [ -z "$why" ]; then
        ok "lag-replay: mode 2, $nw wishes, $non on and $noff off lines, $steps lag pictures ($twin in the twin," \
           "all fired), the sound server $srv times in $lagf fields inside lag runs;" \
           "$(replay_line "$g/recomp" | sed 's/ \[.*//'); state lines equal on both engines ($LAG_FIELDS)"
    else fail "lag-replay:${why#;}"; fi
}

gate_movie_pace() {
    local g=$OUTDIR/movie-pace why= x n name
    need movie-pace "$TRACE/play3b_log.txt" "$TRACE/movie1_log.txt" || return
    mkdir -p "$g"
    for x in "play3b 800" "movie1 7100"; do
        name=${x% *}
        n=${x#* }
        local r=SA_REPLAY="$(cygpath -m "$TRACE/${name}_log.txt")"
        RUN_EXE=$FAST_REF_EXE run "$g/$name-exact" "$n" "$r" SA_NO_RENDER=1 SA_MOVIELOG=ml.txt
        grep -q '^fast: fast mode on' "$g/$name-exact/out.txt" &&
            why="$why; $name: the exact run ran in fast mode (--exe links an untimed set: set FAST_REF_EXE)"
        run "$g/$name-fast" "$n" "$r" SA_NO_RENDER=1 SA_MOVIELOG=ml.txt SA_FAST=1
        grep -q '^fast: watchdog' "$g/$name-fast/out.txt" && why="$why; $name: a watchdog line"
        python -I "$(cygpath -m "$REPO/tools/reports/movie_pace.py")" "$(cygpath -m "$g/$name-exact/ml.txt")" \
            "$(cygpath -m "$g/$name-fast/ml.txt")" "$name" > "$g/$name.txt" 2>&1 ||
            why="$why; $(grep -h 'FAIL' "$g/$name.txt" | sed 's/^ *//' | tr '\n' ' ')"
    done
    if [ -z "$why" ]; then
        ok "movie-pace: $(grep -h 'distinct\|same order' "$g/play3b.txt" "$g/movie1.txt" | sed 's/^ *//; s/ ok  : /: /' |
            tr '\n' ';' | sed 's/;$//')"
    else fail "movie-pace:${why#;}"; fi
}

gate_test_build() { # gate_test_build NAME CFLAG: movie1 on a test build, recompiled == interpreter
    local name=$1 flag=$2 g=$OUTDIR/$1 why= nshc=0 ng2=0
    need "$name" "$TRACE/movie1_log.txt" || return
    mkdir -p "$g"
    build "$g/runner.exe" "$flag" || { fail "$name: the $flag build failed"; return; }
    local r
    r=SA_REPLAY="$(cygpath -m "$TRACE/movie1_log.txt")"
    RUN_EXE=$g/runner.exe run "$g/recomp" 15000 "$r" SA_NO_RENDER=1 SA_STATELOG=1
    case $(replay_line "$g/recomp") in "replay: OK, 5 of 5"*) ;; *) why="$why; $(replay_line "$g/recomp")" ;; esac
    if [ "$name" = native-exits ]; then
        RUN_EXE=$g/runner.exe run "$g/interp" 15000 "$r" SA_NO_RENDER=1 SA_STATELOG=1 SA_NO_RECOMP=1
        same "$g/recomp/state.txt" "$g/interp/state.txt" || why="$why; recompiled != interpreter"
    else
        local m
        m=$(grep -c '^selftest MISMATCH' "$g/recomp/out.txt")
        [ "$m" = 0 ] || why="$why; $m selftest mismatches"
        # the self-tests' report lines: the division helpers' (shc_*) must be there (the flag reached the build);
        # game_native2's (g2_*) appear once one of its blocks ran
        nshc=$(grep -c '^selftest shc_' "$g/recomp/out.txt")
        ng2=$(grep -c '^selftest g2_' "$g/recomp/out.txt")
        [ "$nshc" -gt 0 ] || why="$why; no selftest lines of the SHC division helpers"
    fi
    if [ -z "$why" ]; then ok "$name: movie1 5/5$( [ "$name" = native-exits ] && echo ", recompiled == interpreter (15,000 lines)" || echo ", no selftest mismatch ($nshc shc, $ng2 g2 report lines)")"
    else fail "$name:${why#;}"; fi
}

gate_walk_fuzz() { # the forged test of the list walks in closed form, on --exe and on FAST_REF_EXE when set
    local g=$OUTDIR/walk-fuzz why= x name exe sum
    mkdir -p "$g"
    for x in "runner|$EXE" ${FAST_REF_EXE:+"ref|$FAST_REF_EXE"}; do
        name=${x%%|*}
        exe=${x#*|}
        RUN_EXE=$exe run "$g/$name" 1 SA_WALK_FUZZ=200000
        EMPTY= # the test exits after boot, before the run's "recomp blocks" line: it drives the natives itself
        [ "$(rc_of "$g/$name")" = 0 ] || why="$why; $name: exit $(rc_of "$g/$name")"
        grep -q '^walk fuzz: 200000 cases per walk, mask \([0-9]*\) (built \1), plant 0$' "$g/$name/out.txt" ||
            why="$why; $name: $(grep -m1 '^walk fuzz: [0-9]* cases' "$g/$name/out.txt" || echo 'no walk fuzz line')"
        sum=$(grep -m1 '^walk fuzz: [0-9]* mismatches' "$g/$name/out.txt")
        [ "$sum" = "walk fuzz: 0 mismatches (0 needless declines, 0 RAM changes), 0 cells under 1000 in a mode" ] ||
            why="$why; $name: ${sum:-no summary line}"
    done
    if [ -z "$why" ]; then
        ok "walk-fuzz: 200,000 forged cases per walk$( [ -n "$FAST_REF_EXE" ] && echo " on both runners"), 0 mismatches;" \
           "answered $(grep -h '^walk fuzz [a-z0-9_]*: ' "$g/runner/out.txt" | sed 's/^walk fuzz \([a-z0-9_]*\): .*answered \([0-9]*\).*/\1 \2/' |
               tr '\n' ',' | sed 's/,$//; s/,/, /g')"
    else fail "walk-fuzz:${why#;}"; fi
}

for gt in "${GATES[@]}"; do
    case $gt in
    g5600) gate_g5600 ;;
    replay) gate_replay ;;
    replay-pf) gate_replay_pf ;;
    bot) gate_bot ;;
    warp-script) gate_warp_script ;;
    g5600-fps60) gate_g5600_fps60 ;;
    fps60-replay) gate_fps60_replay ;;
    g5600-fast) gate_g5600_fast ;;
    fast-replay) gate_fast_replay ;;
    fast-probe) gate_fast_probe ;;
    lag-replay) gate_lag_replay ;;
    g5600-50) gate_g5600_50 ;;
    g5600-fast-50) gate_g5600_fast_50 ;;
    warp-script-50) gate_warp_script_50 ;;
    warp-as) gate_warp_as ;;
    proven-waits) gate_proven_waits ;;
    movie-pace) gate_movie_pace ;;
    native-exits) gate_test_build native-exits -DNATIVE_TEST_EXITS ;;
    native-selftest) gate_test_build native-selftest -DNATIVE_SELFTEST ;;
    walk-fuzz) gate_walk_fuzz ;;
    scene-skip) gate_scene_skip ;;
    sound-driver) gate_sound_driver ;;
    *) fail "$gt: no such gate" ;;
    esac
done
if [ $SKIPS -gt 0 ] || [ $PARTIAL -gt 0 ]; then
    echo "gates: $FAILS failed, $SKIPS skipped, $PARTIAL checked without their reference file" \
         "(exit $( [ $FAILS -gt 0 ] && echo $FAILS || echo 2): not a pass)"
fi
[ $FAILS -gt 0 ] && exit $FAILS
[ $SKIPS -gt 0 ] || [ $PARTIAL -gt 0 ] && exit 2
exit 0
