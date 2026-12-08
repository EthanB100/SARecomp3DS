#!/bin/sh
# The checks that need no game data (tests/*_check.c): each is built with the host clang and run, and prints one
# OK or FAIL line. They need no disc, no RAM snapshot and no generated code, so a fresh clone can run them.
# usage: tests/run.sh [CHECK...]    CHECK: audio_limit ftrc ta_strips texpg tex16 yuv_tex warp mpeg_avg mpeg_idct
#                                   settings padlatch lagpolicy sections njdraw njcw njlt ltclamp sceneskip aica_quiet
#                                   hudfit froggy arm7_decode vmu_close vmu_copy proven_wait place_names settings3d
#                                   s3d s3d_cut s3d_look s3d_gpu ta_cull s3d_cutloop (default: all)
#        tests/run.sh --help        this text
# env:   CLANG   the compiler (environment or tools/local.env), else clang on PATH, else Visual Studio's LLVM clang
#                (named on a printed line), as tools/run_host.sh
# The programs and their output go to build/tests/. Exit code: the number of checks that failed (a check that does
# not build fails). Each check's own header says what it covers.
case "${1:-}" in -h|--help) sed -n '2,/^cd /p' "$0" | sed '$d'; exit 0 ;; esac
cd "$(dirname "$0")/.." || exit 1
. "$PWD/tools/localenv.sh"
if [ -n "$CLANG" ]; then
    CL=$CLANG
elif CL=$(command -v clang 2>/dev/null); then
    :
else
    CL="/c/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang.exe"
    [ -x "$CL" ] || { echo "run.sh: no clang found (set CLANG in tools/local.env or the environment)" >&2; exit 1; }
    echo "run.sh: CLANG is not set and no clang is on PATH: using $CL" >&2
fi
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) LM= ;; *) LM=-lm ;; esac   # Windows' C runtime has the maths
B=build/tests
mkdir -p "$B" || exit 1
ALL="audio_limit ftrc ta_strips texpg tex16 yuv_tex warp mpeg_avg mpeg_idct settings padlatch lagpolicy sections"
ALL="$ALL njdraw njcw njlt ltclamp sceneskip aica_quiet hudfit froggy arm7_decode vmu_close vmu_copy proven_wait"
ALL="$ALL place_names settings3d s3d s3d_cut s3d_look s3d_gpu ta_cull s3d_cutloop"
FAILS=0

cc() { # NAME FLAGS...: build tests/NAME_check.c (and the files after it) into $B/NAME.exe
    n=$1; shift
    "$CL" -O2 "$@" -o "$B/$n.exe" > "$B/$n.build.txt" 2>&1
}
result() { # NAME OK? DETAIL
    if [ "$2" = 0 ]; then echo "OK   $1: $3"; else echo "FAIL $1: $3"; FAILS=$((FAILS + 1)); fi
}
run() { # NAME [ARGS...]: run it, output to $B/NAME.txt; sets RC and LAST (its last line)
    n=$1; shift
    "$B/$n.exe" "$@" > "$B/$n.txt" 2>&1
    RC=$?
    LAST=$(tail -1 "$B/$n.txt" | tr -d '\r')
}

check() {
    case $1 in
    audio_limit)
        cc audio_limit -std=c11 -ffp-contract=off -Isource tests/audio_limit_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run audio_limit; result $1 $RC "$LAST" ;;
    ftrc)
        cc ftrc -std=c11 -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/ftrc_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run ftrc; result $1 $RC "$LAST" ;;
    ta_strips)
        # modes 0 and 1 (per vertex against whole strips), 0, 2 and 3 (the deferred DMA parse), 4 and 5 (the render
        # job's protocol): each group must print identical lines, but for the ta_defer statistics lines the deferred
        # modes add at the end; mode 3's own check line must count no difference
        cc ta_strips -std=gnu11 -w -ffp-contract=off -Isource tests/ta_strips_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        bad=0
        for m in 0 1 2 3 4 5; do
            "$B/ta_strips.exe" 20000 $m 2> "$B/ta_strips_$m.err" > "$B/ta_strips_$m.out" || bad=1
            grep -v '^ta_defer' "$B/ta_strips_$m.out" | tr -d '\r' > "$B/ta_strips_$m.txt"
        done
        for p in "0 1" "0 2" "0 3" "4 5"; do
            set -- $p
            cmp -s "$B/ta_strips_$1.txt" "$B/ta_strips_$2.txt" || { bad=1; echo "  ta_strips: modes $1 and $2 differ"; }
        done
        d=$(grep '^ta_defer check:' "$B/ta_strips_3.out" | sed 's/.*differences://')
        case "$d" in
        "") bad=1; echo "  ta_strips: no ta_defer check line in mode 3" ;;
        *[1-9]*) bad=1; echo "  ta_strips: mode 3:$d" ;;
        esac
        nl=$(grep -c . "$B/ta_strips_0.txt")
        result ta_strips $bad "modes 0=1, 0=2=3, 4=5 on 20000 iterations ($nl lines), mode 3's check: no difference" ;;
    texpg)
        cc texpg -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/texpg_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run texpg; result $1 $RC "$LAST" ;;
    tex16)
        cc tex16 -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/tex16_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run tex16; result $1 $RC "$LAST" ;;
    yuv_tex)
        cc yuv_tex -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/yuv_tex_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run yuv_tex; result $1 $RC "$LAST" ;;
    warp)
        cc warp -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/warp_check.c source/core/game/warp.c \
            source/core/game/sawarp.c source/core/game/scene.c source/core/game/warp_targets.c \
            source/core/game/warp_doors.c \
            source/core/game/replog.c || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run warp; result $1 $RC "$LAST" ;;
    mpeg_avg)
        cc mpeg_avg -std=c11 -Isource tests/mpeg_avg_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run mpeg_avg; result $1 $RC "$LAST" ;;
    mpeg_idct)
        # the movie decoder's second-mode IDCT (source/core/natives/pl_mpeg_sa.h) against a double-precision one
        cc mpeg_idct -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/mpeg_idct_check.c $LM \
            || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run mpeg_idct; result $1 $RC "$LAST" ;;
    settings)
        # the play app's settings file (source/platform/3ds/settings.c without its 3DS half)
        cc settings -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/settings_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run settings; result $1 $RC "$LAST" ;;
    settings3d)
        # the same with the 3D build's table (-DSA_3D: its four keys stereo, stereo_depth, stereo_pop, stereo_look)
        cc settings3d -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -DSA_3D -Isource tests/settings_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run settings3d; result $1 $RC "$LAST" ;;
    padlatch)
        # the 3DS pad latch and the pad ring's samples (source/platform/3ds/padlatch.h)
        cc padlatch -std=c11 -Wall -Isource tests/padlatch_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run padlatch; result $1 $RC "$LAST" ;;
    s3d)
        # the stereo 3D build's flat-layer rule and shifts (source/core/video/pvr_s3d.h), as the 3DS and the host use them
        cc s3d -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/s3d_check.c $LM || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run s3d; result $1 $RC "$LAST" ;;
    s3d_cut)
        # the stereo 3D cut at the pop-out limit (source/core/video/pvr_s3d_cut.h) against a brute check written apart
        # from it (tests/s3d_brute.h): made and random triangles, shared edges, the flat picture, the budget
        cc s3d_cut -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/s3d_cut_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run s3d_cut; result $1 $RC "$LAST" ;;
    s3d_look)
        # stereo 3D's class changes, looks and cutscene focus (source/core/video/pvr_s3d*.h)
        cc s3d_look -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/s3d_look_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run s3d_look; result $1 $RC "$LAST" ;;
    s3d_gpu)
        # the 3D build's second eye (the right eye's vectors, the shares of the command list), its two shader programs
        # (the 3D file without its marked blocks is main's) and the guard against a hang (source/platform/3ds/
        # s3d_pair.h, s3d_guard.c)
        cc s3d_gpu -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/s3d_gpu_check.c \
            source/platform/3ds/s3d_guard.c $LM || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run s3d_gpu source/platform/3ds/pvr_gpu.v.pica source/platform/3ds/pvr_gpu3d.v.pica; result $1 $RC "$LAST" ;;
    s3d_cutloop)
        # the 3D build's batch loop with the cut (source/platform/3ds/s3d_cutloop.h, the render job's) against the loop
        # without it: the one-eye view draws the same triangles, the pair's view the pieces where their parents were
        cc s3d_cutloop -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/s3d_cutloop_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run s3d_cutloop; result $1 $RC "$LAST" ;;
    ta_cull)
        # the draw order's off-screen cull with the 3D build's side margin (source/core/video/ta_cull.h): margin 0 is
        # the cull before the margin bit for bit, margins against a plain float reference
        cc ta_cull -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/ta_cull_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run ta_cull; result $1 $RC "$LAST" ;;
    hudfit)
        # the bottom screen's guard: nothing moved from the top picture leaves the 320x240 screen (core pvr_hud.h)
        cc hudfit -std=c11 -Wall -ffp-contract=off -Isource tests/hudfit_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run hudfit; result $1 $RC "$LAST" ;;
    lagpolicy)
        # the lag step's policy, "Keep game speed" (source/core/fast/lagstep.c, the policy alone)
        cc lagpolicy -std=c11 -Wall -ffp-contract=off -DLAGSTEP_POLICY_ONLY -Isource tests/lagpolicy_check.c \
            source/core/fast/lagstep.c || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run lagpolicy; result $1 $RC "$LAST" ;;
    sections)
        # the Menu's place names: sections numbered per character (source/core/game/warp_targets.c); the
        # bottom screen's area names (source/core/game/place_names.c)
        cc sections -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/sections_check.c \
            source/core/game/warp_targets.c source/core/game/scene.c source/core/game/place_names.c \
            || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run sections; result $1 $RC "$LAST" ;;
    place_names)
        # the bottom screen's area names are unmistakable: none could be read as another place
        # (source/core/game/place_names.c against every level and field name), pinned to the owner's three rows
        cc place_names -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/place_names_check.c \
            source/core/game/place_names.c source/core/game/scene.c source/core/game/warp_targets.c \
            || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run place_names; result $1 $RC "$LAST" ;;
    njdraw)
        # the draw natives' second pass (core natives/ninja_native.h g_nj_draw): the strip submit on forged states,
        # its RAM sink against the segments; then each planted fault must be found
        cc njdraw -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DSA_FAST_UNTIMED \
            -DSA_FAST_SLICES -DSA_FAST_LINKS -DSA_FAST_CLINKS -DNO_DRAWGLUE tests/njdraw_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run njdraw 4000
        bad=$RC; detail=$LAST
        for p in "1 1000" "2 1000" "3 6000" "4 1000"; do
            set -- $p
            "$B/njdraw.exe" $2 7 $1 > "$B/njdraw_plant$1.txt" 2>&1 ||
                { bad=1; echo "  njdraw: planted fault $1 not found"; }
        done
        result njdraw $bad "$detail; planted faults 1-4 found" ;;
    njcw)
        # the draw natives' second pass, the clip walk's runs of all-in triangles (NJD_CWRUN): the walk and the
        # clipper on forged states with the bit off and on, in the fused draw's build; again with a TA model that
        # changes state (list ends, polygon headers, 64-byte vertices); then each planted fault
        cc njcw -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES \
            -DSA_FAST_LINKS -DSA_FAST_CLINKS tests/njcw_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run njcw 4000
        bad=$RC; detail=$LAST
        "$B/njcw.exe" 4000 20261118 0 1 > "$B/njcw_dyn.txt" 2>&1 ||
            { bad=1; echo "  njcw: $(tail -1 "$B/njcw_dyn.txt" | tr -d '\r')"; }
        for p in "11 12000" "12 6000" "13 2000" "14 1000" "15 2000"; do
            set -- $p
            "$B/njcw.exe" $2 7 $1 > "$B/njcw_plant$1.txt" 2>&1 || { bad=1; echo "  njcw: planted fault $1 not found"; }
        done
        result njcw $bad "$detail; the TA model changing state matched; planted faults 11-15 found" ;;
    njlt)
        # the draw natives' second pass, the lighting's clamp in integer (NJD_LTCLAMP): the lighting on forged states
        # with the bit off and on; then each planted fault
        cc njlt -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES \
            -DSA_FAST_LINKS -DSA_FAST_CLINKS -DNO_DRAWGLUE tests/njlt_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run njlt 4000
        bad=$RC; detail=$LAST
        for p in "21 2000" "22 2000"; do
            set -- $p
            "$B/njlt.exe" $2 7 $1 > "$B/njlt_plant$1.txt" 2>&1 || { bad=1; echo "  njlt: planted fault $1 not found"; }
        done
        result njlt $bad "$detail; planted faults 21-22 found" ;;
    ltclamp)
        # the lighting's clamp in integer over every float in four host FPU modes, and the batch's guard
        cc ltclamp -std=c11 -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/ltclamp_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run ltclamp; result $1 $RC "$LAST" ;;
    sceneskip)
        # the scene skip and its replay (source/core/game/sceneskip.c, replog.c) on a fake RAM, a table of its own
        cc sceneskip -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/sceneskip_check.c \
            source/core/game/sceneskip.c source/core/game/sawarp.c source/core/game/replog.c source/core/game/warp.c \
            source/core/game/scene.c source/core/game/warp_targets.c source/core/game/warp_doors.c \
            source/core/game/warp_upgrades.c || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run sceneskip; result $1 $RC "$LAST" ;;
    aica_quiet)
        # the mixer's quiet step for channels nobody can hear (source/core/sound/aica.c aica_set_quiet): every mode
        # against mode 0 on forged channels, outputs and state equal; then each planted fault must be found
        cc aica_quiet -std=gnu11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/aica_quiet_check.c \
            || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run aica_quiet 6000
        bad=$RC; detail=$LAST
        planted="1 2 3 4 5 6 7 8 9 10 11 12 13 14 15"
        for p in $planted; do
            "$B/aica_quiet.exe" 6000 7 $p > "$B/aica_quiet_plant$p.txt" 2>&1 \
                && { bad=1; echo "  aica_quiet: planted fault $p not found"; }
        done
        detail="$(grep -o '^modes [^;]*' "$B/aica_quiet.txt"); $detail"
        result aica_quiet $bad "$detail; planted faults $planted found" ;;
    vmu_close)
        # closing the card file at the first warp (source/core/hw/vmu_store.c vmu_store_close_step) on a fake VMU
        # and files with write failures, in the 3DS order: the save under way or the one before, never a mixture or a
        # save the game starts after the close, no write after it, never worse than the old freeze (a sweep)
        cc vmu_close -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/vmu_close_check.c \
            source/core/hw/vmu_store.c || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run vmu_close; result $1 $RC "$LAST" ;;
    vmu_copy)
        # the card file's copy before the first skip on the player's own save (vmu_store.c vmu_store_copy): once a
        # session, the file as last seen or written, two generations, a power cut after every file operation
        cc vmu_copy -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/vmu_copy_check.c \
            source/core/hw/vmu_store.c || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run vmu_copy; result $1 $RC "$LAST" ;;
    proven_wait)
        # the fast runtime's proof of a wait (source/core/idle_skip.c idle_probe_pass): small loops on the whole core
        # (no generated code: RECOMP_EMPTY), proven or refused by the certificate's reason, every probe rolled back
        cc proven_wait -std=c11 -w -ffp-contract=off -DRECOMP_EMPTY -D_CRT_SECURE_NO_WARNINGS -Isource \
            tests/proven_wait_check.c $(ls source/core/*.c source/core/*/*.c) source/platform/host/dnstats.c \
            source/platform/host/njcheck.c source/platform/host/walkcheck.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run proven_wait; result $1 $RC "$LAST" ;;
    froggy)
        # Froggy on the bottom screen (source/core/game/froggy.c): the decoder on a model made here, the
        # turn's arithmetic; with the player's disc image (SA_GDI, tools/local.env) also the loader against the
        # hashes, the counts, the swept boxes on Sand Hill and Big's stages and pictures (the disc part says SKIP
        # without it). The pictures are made from the game: they go to $B/froggy/ (build/ is ignored), never into a
        # tracked path
        cc froggy -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/froggy_check.c \
            source/core/game/froggy.c source/core/hw/prs.c $LM || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        mkdir -p "$B/froggy"
        run froggy "${SA_GDI:-}" "$B/froggy"; result $1 $RC "$LAST" ;;
    arm7_decode)
        # the ARM7's address decode (source/core/sound/arm7.c): loads and stores at random addresses against the model
        # (24 bits, sound RAM and the registers repeated), and the sound driver's layer walk that hung in Sand Hill;
        # then each planted fault must be found
        cc arm7_decode -std=gnu11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource \
            tests/arm7_decode_check.c || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run arm7_decode 200000
        bad=$RC; detail=$(grep -o '^decode: .*differ' "$B/arm7_decode.txt")
        for p in 1 2; do
            "$B/arm7_decode.exe" 200000 7 $p > "$B/arm7_decode_plant$p.txt" 2>&1 \
                && { bad=1; echo "  arm7_decode: planted fault $p not found"; }
        done
        result arm7_decode $bad "$detail, $(grep -o '^walk: .*' "$B/arm7_decode.txt"); planted faults 1 2 found" ;;
    *)
        result "$1" 1 "no such check (checks: $ALL)" ;;
    esac
}

for c in ${*:-$ALL}; do check "$c"; done
exit $FAILS
