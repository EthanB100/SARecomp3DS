#!/bin/sh
# The checks that need no game data (tests/*_check.c): each is built with the host clang and run, and prints one
# OK or FAIL line. They need no disc, no RAM snapshot and no generated code, so a fresh clone can run them.
# usage: tests/run.sh [-j N] [CHECK...]    CHECK: audio_limit ftrc ta_strips ta_stripjob ta_stripidx texpg tex16 yuv_tex warp
#                                   mpeg_avg mpeg_idct settings padlatch lagpolicy sections njdraw texstrips njcw nearclip offscreen njlt ltclamp
#                                   onepass onepass_draw onepass_arc routines native_lookup pieces longline sceneskip aica_quiet
#                                   hudfit hudtop hud_once picflat froggy arm7_decode vmu_close vmu_copy vmu_open proven_wait state_hash
#                                   place_names s3d s3d_cut s3d_look s3d_gpu ta_cull s3d_cutloop s3d_src s3d_plan topcmd
#                                   badge_fit trifar matrix_leaf arm_builds update_verify update_check update_keys
#                                   update_install update_download update_state bottom_bg bottom_dark boot_refusal
#                                   disc_wording check_public_key hwlog keymix keymix_tool keymix_price keymix_log gd snapcopy
#                                   fbvram hidden_table vsh_corner tnear early_pic objbuild code_order audio_dsp audio_quiet update_late
#                                   (default: all)
#        -j N   N processes at once (default 2): first the checks that split their own work, one after another, then
#               the others side by side. The lines come in the list's order whatever ends first
#        tests/run.sh --help        this text
#                                   arm_builds and code_order need devkitPro and say SKIP without it; the others only the host clang
# env:   CLANG   the compiler (environment or tools/local.env), else clang on PATH, else Visual Studio's LLVM clang
#                (named on a printed line), as tools/run_host.sh
#        SA_PYTHON  the Python 3 for the Python checks (else python)
# The programs and their output go to build/tests/. Exit code: the number of checks that failed (a check that does
# not build fails). Each check's own header says what it covers.
case "${1:-}" in -h|--help) sed -n '2,/^cd /p' "$0" | sed '$d'; exit 0 ;; esac
cd "$(dirname "$0")/.." || exit 1
JOBS=2 ONE=
while :; do
    case "${1:-}" in
    -j) JOBS=$2; shift 2 ;;
    -j*) JOBS=${1#-j}; shift ;;
    --one) ONE=$2; shift 2 ;;     # (this script's own: one check, its lines and the count of its failures into files)
    *) break ;;
    esac
done
case "$JOBS" in ''|*[!0-9]*|0) echo "run.sh: -j N: N processes at once" >&2; exit 64 ;; esac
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
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) LM= LT= ;; *) LM=-lm LT=-pthread ;; esac   # Windows' C runtime has the maths and the threads
B=build/tests
mkdir -p "$B" || exit 1
ALL="audio_limit ftrc ta_strips ta_stripjob ta_stripidx texpg tex16 yuv_tex warp mpeg_avg mpeg_idct settings padlatch lagpolicy sections njdraw texstrips njcw"
ALL="$ALL nearclip offscreen njlt ltclamp onepass onepass_draw onepass_arc routines native_lookup pieces longline sceneskip aica_quiet hudfit hudtop hud_once picflat froggy"
ALL="$ALL arm7_decode vmu_close vmu_copy vmu_open proven_wait state_hash place_names s3d s3d_cut s3d_look s3d_gpu ta_cull s3d_cutloop s3d_src"
ALL="$ALL s3d_plan topcmd badge_fit trifar matrix_leaf arm_builds update_verify update_check update_keys update_install update_download update_state"
ALL="$ALL bottom_bg bottom_dark boot_refusal disc_wording check_public_key hwlog keymix keymix_tool keymix_price keymix_log gd snapcopy fbvram"
ALL="$ALL hidden_table vsh_corner tnear early_pic objbuild code_order audio_dsp audio_quiet update_late"
FAILS=0

cc() { # NAME FLAGS...: build tests/NAME_check.c (and the files after it) into $B/NAME.exe
    n=$1; shift
    "$CL" -O2 "$@" -o "$B/$n.exe" > "$B/$n.build.txt" 2>&1
}
# the update check's C: the pure core, its Ed25519 check and Monocypher (source/platform/3ds/update_*.c), host side
UPD_SRC="source/platform/3ds/update_core.c source/platform/3ds/update_dl.c source/platform/3ds/update_sig.c source/platform/3ds/update_mono.c"
upd_check() { # NAME FLAGS...: tests/update_check.c, then the same under the address and undefined-behaviour
    # sanitisers when the compiler has them (on Windows their runtime's folder goes on PATH for the run)
    n=$1; shift
    cc $n -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -DUPD_NO_3DS "$@" -Isource tests/update_check.c $UPD_SRC ||
        { result $n 1 "does not build ($B/$n.build.txt)"; return; }
    run $n
    bad=$RC; detail=$LAST
    if "$CL" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=c11 -D_CRT_SECURE_NO_WARNINGS \
        -DUPD_NO_3DS "$@" -Isource tests/update_check.c $UPD_SRC -o "$B/${n}_san.exe" > "$B/${n}_san.build.txt" 2>&1
    then
        rt="$("$CL" -print-resource-dir 2>/dev/null | tr -d '\r' | tr '\\' '/')/lib/windows"
        command -v cygpath > /dev/null && rt=$(cygpath -u "$rt") # PATH splits at ':', so no drive letter
        PATH="$rt:$PATH" "$B/${n}_san.exe" 20000 > "$B/${n}_san.txt" 2>&1 ||
            { bad=1; echo "  $n: under the sanitisers: $(grep -m1 -E 'ERROR|runtime error|FAIL' "$B/${n}_san.txt")"; }
        detail="$detail; again under the address and undefined-behaviour sanitisers"
    else
        detail="$detail; the sanitisers are not available with this compiler ($B/${n}_san.build.txt)"
    fi
    result $n $bad "$detail"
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

sj() { # NAME PROGRAM ITERATIONS MODE SEED STREAM ARENA PLANT [THREADS [UNMADE]]: a run of tests/ta_strips_check.c, its lines
    # without the statistics to $B/sj_NAME.txt; for two threads (0: the reference on one) without the capture memory too
    # (a planted fault may crash it: that shows as a line too, and the shell's own notice goes nowhere)
    { "$B/$2.exe" $3 $4 $5 $6 $7 $8 ${9:-0} ${10:-0} 2> "$B/sj_$1.err" > "$B/sj_$1.out"; } 2> /dev/null ||
        echo "exit code $?" >> "$B/sj_$1.out"
    case $9 in "") e= ;; *) e='s/ bytes [0-9]*//' ;; esac
    grep -v '^ta_defer\|^stripjob\|^stripidx' "$B/sj_$1.out" | tr -d '\r' | sed "$e" > "$B/sj_$1.txt"
}
check() {
    case $1 in
    audio_limit)
        cc audio_limit -std=c11 -ffp-contract=off -Isource tests/audio_limit_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run audio_limit; result $1 $RC "$LAST" ;;
    audio_dsp)
        # the exit when libctru's sound thread or the DSP no longer answers, and the log's counts of the DSP's frames:
        # audio.c's own functions (tests/cut_functions.py) against a model of the library; then a copy that ends the
        # library without a sign of the DSP and one that sets the running count to 0 must fail
        dsp() { # SUFFIX [--replace OLD NEW]: cut the functions, build $B/audio_dspSUFFIX.exe
            x=$1; shift
            mkdir -p "$B/audio_dsp_frag$x"
            "${SA_PYTHON:-python}" -I tests/cut_functions.py source/platform/3ds/audio.c \
                "$B/audio_dsp_frag$x/audio_dsp_frag.inc" "$@" \
                "static void dsp_frame_cb(void *arg) { /* ndsp thread, once per DSP frame */" \
                "static void dsp_counts(u32 *seen, u32 *dropped, int reset) {" "static int dsp_alive(int ms) {" \
                "void audio_exit(void) {" > "$B/audio_dsp$x.cut.txt" 2>&1 &&
            cc audio_dsp$x -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource -I"$B/audio_dsp_frag$x" tests/audio_dsp_check.c
        }
        dsp "" || { result $1 1 "does not build ($B/audio_dsp.cut.txt, $B/audio_dsp.build.txt)"; return; }
        run audio_dsp
        bad=$RC; detail=$LAST
        for m in 'waits:!dsp_alive(200):0' 'zero:seen0 = s;:g_dsp_frames = 0;'; do
            new=${m##*:}; m=${m%:*}; old=${m#*:}; m=${m%%:*}
            if dsp _$m --replace "$old" "$new"; then
                run audio_dsp_$m
                [ $RC = 1 ] || { bad=1; echo "  audio_dsp: the copy with the fault '$m' passed or did not run"; }
            else bad=1; echo "  audio_dsp: the copy with the fault '$m' does not build"; fi
        done
        result $1 $bad "$detail; the two copies with a fault fail" ;;
    audio_quiet)
        # the sound's way out of the game and back into it (HOME, the lid, the Menu): audio.c's code of the real-time clock
        # and the sound worker's loop (tests/cut_functions.py) against models of the DSP, the console and the game: no crack,
        # nothing old, no music lost; then seven copies with a part of it taken out must fail
        aq() { # SUFFIX [--replace OLD NEW]: cut the code, build $B/audio_quietSUFFIX.exe
            x=$1; shift
            mkdir -p "$B/audio_quiet_frag$x"
            "${SA_PYTHON:-python}" -I tests/cut_functions.py source/platform/3ds/audio.c \
                "$B/audio_quiet_frag$x/audio_quiet_frag.inc" "$@" --lines "#define RT_CHUNK 512" \
                "static u32 rt_ticks(void) { return (u32)svcGetSystemTick(); } /* the pieces' clock (aica.h AicaRtOut ticks) */" \
                "void audio_rt_run(u32 hold_ms) {" "void audio_quiet(u32 why, int on) {" "int audio_quiet_done(void) {" \
                > "$B/audio_quiet$x.cut.txt" 2>&1 &&
            "${SA_PYTHON:-python}" -I tests/cut_functions.py source/core/sound/aica.c \
                "$B/audio_quiet_frag$x/aica_worker_frag.inc" \
                "void aica_rt_worker(const AicaRtOut *o, u32 target, u32 chunk, u32 hold_us) {" >> "$B/audio_quiet$x.cut.txt" 2>&1 &&
            cc audio_quiet$x -std=gnu11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource -I"$B/audio_quiet_frag$x" tests/audio_quiet_check.c $LM
        }
        aq "" || { result $1 1 "does not build ($B/audio_quiet.cut.txt, $B/audio_quiet.build.txt)"; return; }
        run audio_quiet
        bad=$RC; detail=$(echo "$LAST" | sed 's/^audio_quiet: //')
        aqp() { # NAME OLD NEW
            if aq "_$1" --replace "$2" "$3"; then
                "$B/audio_quiet_$1.exe" 25 > "$B/audio_quiet_$1.txt" 2>&1 && { bad=1; echo "  audio_quiet: the copy '$1' passed"; }
            else bad=1; echo "  audio_quiet: the copy '$1' does not build"; fi
        }
        aqp no-clearing "        rt_silence(1);
" ""
        aqp no-flush "            DSP_FlushDataCache(d, n * 4);
        }
        at += n;" "        }
        at += n;"
        aqp no-fade-in "        flags |= AICA_RT_PUT_RESUME;
" ""
        aqp no-fade-out "        rt_silence(0);
" ""
        aqp no-topping-up "    while (g_rt_nq < AC_CHUNKS && rt_left()" "    while (0 && rt_left()"
        aqp fade-too-near "pos + QUIET_FROM; /*" "pos; /*"
        aqp no-sign-of-life "!(left && aica_rt_beat() == g_quiet_beat)" "1"
        result $1 $bad "$detail; the seven copies fail" ;;
    ftrc)
        cc ftrc -std=c11 -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/ftrc_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run ftrc; result $1 $RC "$LAST" ;;
    ta_strips)
        # modes 0 and 1 (per vertex against whole strips), 0, 2 and 3 (the deferred DMA parse), 4 and 5 (the render
        # job's protocol): each group must print identical lines, but for the ta_defer statistics lines the deferred
        # modes add at the end; mode 3's own check line must count no difference
        cc ta_strips -std=gnu11 -w -ffp-contract=off -Isource tests/ta_strips_check.c $LT ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        bad=0
        rm -f "$B"/ta_strips_?.*
        for m in 0 1 2 3 4 5; do echo $m; done | xargs -P "$JOBS" -n 1 sh -c \
            '"$0/ta_strips.exe" 20000 $1 2> "$0/ta_strips_$1.err" > "$0/ta_strips_$1.out"' "$B" || bad=1
        for m in 0 1 2 3 4 5; do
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
    ta_stripjob)
        # stripjob (ta.h): the strips' triangles made when the frame is completed. The same test's modes 6 and 7 against
        # 0, 8 and 9 against 4, on both random streams, with an arena that is full in most pictures, with one that cannot
        # be allocated (never, or not for two contexts). Then modes 5, 8 and 9 with the job on a second thread, running
        # beside the next capture (1) and held inside the completion while that goes on (2): the same lines, but for the
        # capture memory. Then the same with frames given back unmade and captures drawn once more. Then each planted
        # fault, which mode 8 must show (12 and 13 on two threads, 14 with frames given back). Two at a time.
        cc ta_stripjob -std=gnu11 -w -ffp-contract=off -Isource tests/ta_strips_check.c $LT &&
            cc ta_stripjob_small -std=gnu11 -w -ffp-contract=off "-DTA_STRIP_WORDS=(8u*300u)" -DTA_STRIP_RECS=6u \
                -Isource tests/ta_strips_check.c $LT ||
            { result $1 1 "does not build ($B/ta_stripjob*.build.txt)"; return; }
        bad=0
        rm -f "$B"/sj_*
        for x in "ta_stripjob 1200 1 0 0" "ta_stripjob 1200 2 1 0" "ta_stripjob_small 600 3 1 0" \
                 "ta_stripjob 300 4 1 1" "ta_stripjob 600 5 1 2"; do
            set -- $x
            k=$3
            sj $k.0 $1 $2 0 $3 $4 $5 0 & sj $k.4 $1 $2 4 $3 $4 $5 0; wait
            sj $k.6 $1 $2 6 $3 $4 $5 0 & sj $k.7 $1 $2 7 $3 $4 $5 0; wait
            sj $k.8 $1 $2 8 $3 $4 $5 0 & sj $k.9 $1 $2 9 $3 $4 $5 0; wait
            for p in "0 6" "0 7" "4 8" "4 9"; do
                set -- $p
                cmp -s "$B/sj_$k.$1.txt" "$B/sj_$k.$2.txt" || { bad=1; echo "  ta_stripjob: run $k ($x): modes $1 and $2 differ"; }
            done
            set -- $x
            sed 's/ bytes [0-9]*//' "$B/sj_$k.4.txt" > "$B/sj_$k.4t.txt"
            for m in 5 8 9; do
                sj $k.$m.1 $1 $2 $m $3 $4 $5 0 1 & sj $k.$m.2 $1 $2 $m $3 $4 $5 0 2; wait
                for h in 1 2; do
                    cmp -s "$B/sj_$k.4t.txt" "$B/sj_$k.$m.$h.txt" ||
                        { bad=1; echo "  ta_stripjob: run $k ($x): mode $m on two threads ($h) and mode 4 differ"; }
                done
            done
            d=$(grep '^stripjob check:' "$B/sj_$k.7.out" | sed 's/.*differences://')
            case "$d" in
            "") bad=1; echo "  ta_stripjob: run $k: no check line in mode 7" ;;
            *[1-9]*) bad=1; echo "  ta_stripjob: run $k: mode 7:$d" ;;
            esac
        done
        made=$(sed -n 's/^stripjob: .* in \([0-9]*\) records of .*/\1/p' "$B/sj_2.8.out")
        full=$(sed -n 's/^stripjob: .*arena full \([0-9]*\),.*/\1/p' "$B/sj_3.8.out")
        nomem=$(sed -n 's/^stripjob: .*no memory \([0-9]*\);.*/\1/p' "$B/sj_4.8.out")
        [ "${made:-0}" -gt 1000 ] && [ "${full:-0}" -gt 1000 ] && [ "${nomem:-0}" -gt 1000 ] ||
            { bad=1; echo "  ta_stripjob: the runs do not reach what they are for (records $made, arena full $full, no memory $nomem)"; }
        movie=$(sed -n 's/^movie pictures: .* them \([0-9]*\) with .*/\1/p' "$B/sj_2.9.err")
        set -- $(sed -n 's/^two threads: .* jobs, \([0-9]*\) held inside, .* one, \([0-9]*\) captures drawn again .*/\1 \2/p' "$B/sj_2.9.2.err")
        held=$1 again=$2
        [ "${movie:-0}" -gt 10 ] && [ "${held:-0}" -gt 200 ] && [ "${again:-0}" -gt 20 ] ||
            { bad=1; echo "  ta_stripjob: the runs do not reach what they are for (movie pictures that wait $movie, jobs held $held, drawn again $again)"; }
        for x in "ta_stripjob 700 3" "ta_stripjob_small 400 4"; do
            for m in "4 0 8 0" "9 0 5 0" "8 1 8 2" "9 1 9 2"; do
                set -- $x $m
                sj u.$3.$4.$5 $1 $2 $4 $3 1 0 0 $5 1 & sj u.$3.$6.$7 $1 $2 $6 $3 1 0 0 $7 1; wait
            done
            for m in 8.0 9.0 5.0 8.1 8.2 9.1 9.2; do
                cmp -s "$B/sj_u.$3.4.0.txt" "$B/sj_u.$3.$m.txt" ||
                    { bad=1; echo "  ta_stripjob: frames given back unmade ($x): modes 4 and ${m%.*} differ (threads ${m#*.})"; }
            done
        done
        set -- $(sed -n 's/^given back unmade: \([0-9]*\) small passes, \([0-9]*\) .*/\1 \2/p' "$B/sj_u.3.8.0.err")
        [ "${1:-0}" -gt 50 ] && [ "${2:-0}" -gt 50 ] && back=$(($1 + $2)) ||
            { bad=1; echo "  ta_stripjob: the runs do not reach what they are for (small passes $1, overwritten $2)"; }
        sj p.4 ta_stripjob 400 4 1 0 0 0
        found=0
        for k in 0 1 2 3 4 5 6 7 8 9 10 11; do sj p.$k.8 ta_stripjob 400 8 1 0 0 $k & [ $((k % 2)) = 1 ] && wait; done
        wait
        cmp -s "$B/sj_p.4.txt" "$B/sj_p.0.8.txt" || { bad=1; echo "  ta_stripjob: no plant: modes 4 and 8 differ"; }
        for k in 1 2 3 4 5 6 7 8 9 10 11; do
            if cmp -s "$B/sj_p.4.txt" "$B/sj_p.$k.8.txt"; then bad=1; echo "  ta_stripjob: planted fault $k is not found"
            else found=$((found + 1)); fi
        done
        sj q.12 ta_stripjob 400 8 2 1 0 12 2 & sj q.13 ta_stripjob 400 8 2 1 0 13 2; wait
        sj q.0 ta_stripjob 400 8 2 1 0 0 2 & sj q.4 ta_stripjob 400 4 2 1 0 0 0; wait
        cmp -s "$B/sj_q.4.txt" "$B/sj_q.0.txt" || { bad=1; echo "  ta_stripjob: no plant: modes 4 and 8 on two threads differ"; }
        for k in 12 13; do
            if cmp -s "$B/sj_q.4.txt" "$B/sj_q.$k.txt"; then bad=1; echo "  ta_stripjob: planted fault $k is not found"
            else found=$((found + 1)); fi
        done
        sj u.14 ta_stripjob 700 8 3 1 0 14 0 1
        if cmp -s "$B/sj_u.3.4.0.txt" "$B/sj_u.14.txt"; then bad=1; echo "  ta_stripjob: planted fault 14 is not found"
        else found=$((found + 1)); fi
        nl=$(cat "$B"/sj_[1-5].0.txt | grep -c .)
        rm -f "$B"/sj_*
        result ta_stripjob $bad "modes 0=6=7, 4=8=9 on five streams ($nl lines; arena full $full, no memory $nomem), modes 5, 8 and 9 on two threads the same, also with $back frames given back unmade, mode 7's check: no difference; $found of 14 planted faults found" ;;
    ta_stripidx)
        # stripidx (ta.h): the opaque triangles drawn by index numbers from the arena. The same test's modes 10 and 11 against
        # 0 (nobody asks for a frame by index: its strips become triangles after all), 12 to 14 against 4 (three frames of
        # four are put together from the index numbers and the arena, as the GPU does), and 12 and 14 with the job on a second
        # thread, held inside the completion while the next capture goes on; on both random streams, with an arena that is
        # full in most pictures, with a spare one that is there one time in three, and with frames given back unmade. Then each
        # planted fault. Two at a time.
        cc ta_stripidx -std=gnu11 -w -ffp-contract=off -Isource tests/ta_strips_check.c $LT &&
            cc ta_stripidx_small -std=gnu11 -w -ffp-contract=off "-DTA_STRIP_WORDS=(8u*300u)" -DTA_STRIP_RECS=6u \
                -Isource tests/ta_strips_check.c $LT ||
            { result $1 1 "does not build ($B/ta_stripidx*.build.txt)"; return; }
        bad=0 pics=0 own=0 lent=0 none=0
        rm -f "$B"/sj_*
        for x in "ta_stripidx 700 1 0 0 0" "ta_stripidx 700 2 1 0 0" "ta_stripidx_small 500 3 1 0 0" \
                 "ta_stripidx 600 6 1 3 0" "ta_stripidx_small 500 12 1 3 1"; do
            set -- $x
            k=$3
            sj $k.0 $1 $2 0 $3 $4 $5 0 0 $6 & sj $k.4 $1 $2 4 $3 $4 $5 0 0 $6; wait
            sj $k.10 $1 $2 10 $3 $4 $5 0 0 $6 & sj $k.11 $1 $2 11 $3 $4 $5 0 0 $6; wait
            sj $k.12 $1 $2 12 $3 $4 $5 0 0 $6 & sj $k.13 $1 $2 13 $3 $4 $5 0 0 $6; wait
            sj $k.14 $1 $2 14 $3 $4 $5 0 0 $6 & sj $k.14.2 $1 $2 14 $3 $4 $5 0 2 $6; wait
            sj $k.12.2 $1 $2 12 $3 $4 $5 0 2 $6 & sj $k.12.1 $1 $2 12 $3 $4 $5 0 1 $6; wait
            for p in "0 10" "0 11" "4 12" "4 13" "4 14" "4 14.2" "4 12.2" "4 12.1"; do
                set -- $p
                cmp -s "$B/sj_$k.$1.txt" "$B/sj_$k.$2.txt" || { bad=1; echo "  ta_stripidx: run $k ($x): modes $1 and $2 differ"; }
            done
            d=$(grep '^stripidx check:' "$B/sj_$k.11.out" | sed 's/.*differences://')
            case "$d" in
            "") bad=1; echo "  ta_stripidx: run $k: no check line in mode 11" ;;
            *[1-9]*) bad=1; echo "  ta_stripidx: run $k: mode 11:$d" ;;
            esac
            set -- $(sed -n 's/^by index: \([0-9]*\) frames, \([0-9]*\) with .* own, \([0-9]*\) arenas .*/\1 \2 \3/p' "$B/sj_$k.13.err")
            pics=$((pics + ${1:-0})) own=$((own + ${2:-0})) lent=$((lent + ${3:-0}))
            none=$((none + $(sed -n 's/^stripidx: .* no spare arena \([0-9]*\),.*/\1/p' "$B/sj_$k.13.out" | head -1)))
        done
        [ $pics -gt 300 ] && [ $own -gt 200 ] && [ $lent -gt 50 ] && [ $none -gt 100 ] ||
            { bad=1; echo "  ta_stripidx: the runs do not reach what they are for (frames by index $pics, triangles of the emulation thread's own $own, arenas given back while read $lent, no spare arena $none)"; }
        # the planted faults: in mode 13, 17 (the z range) with the small arena, whose pictures are small too
        sj p.0 ta_stripidx 400 4 1 0 0 0 0 & sj p.0s ta_stripidx_small 400 4 3 1 0 0 0; wait
        found=0
        for k in 15 16 18 19 20 21; do sj p.$k ta_stripidx 400 13 1 0 0 $k 0 & [ $((k % 2)) = 1 ] || wait; done
        sj p.17 ta_stripidx_small 400 13 3 1 0 17 0
        wait
        for k in 15 16 17 18 19 20 21; do
            r=p.0; [ $k = 17 ] && r=p.0s
            if cmp -s "$B/sj_$r.txt" "$B/sj_p.$k.txt"; then bad=1; echo "  ta_stripidx: planted fault $k is not found"
            else found=$((found + 1)); fi
        done
        nl=$(cat "$B"/sj_[0-9]*.0.txt | grep -c .)
        rm -f "$B"/sj_*
        result ta_stripidx $bad "modes 0=10=11, 4=12=13=14 on five streams ($nl lines), 12 and 14 on two threads the same; $pics frames by index, $own with triangles of the emulation thread's own, $lent arenas given back while read, $none captures without one; mode 11's check: no difference; $found of 7 planted faults found" ;;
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
            source/core/game/warp_doors.c source/core/game/sceneskip.c source/core/game/sceneskip_table.c \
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
    padlatch)
        # the 3DS pad latch, the pad ring's samples and the holds' time (source/platform/3ds/padlatch.h)
        cc padlatch -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/padlatch_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run padlatch; result $1 $RC "$LAST" ;;
    s3d)
        # 3D's flat-layer rule and shifts (source/core/video/pvr_s3d.h), as the 3DS and the host use them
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
    s3d_plan)
        # the start's one decision "3D possible" (source/platform/3ds/s3d_plan.h): every input, the 2DS family,
        # supersampling (and ssaa3d), an unread model, the test keys, the guard asked last; what each picture is shown
        # as (target, scale, the screen's mode) in a model of the screen's two buffers played with slider sequences,
        # the hold at the slider's bottom end, the Supersampling row's 3D sentence against the decision, and the rule for
        # 800 dots or 400 (the model, a console or an emulator, the hardware test, the config's line)
        cc s3d_plan -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/s3d_plan_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run s3d_plan; result $1 $RC "$LAST" ;;
    badge_fit)
        # the bottom screen's status line (source/platform/3ds/badge_fit.h): every sentence it can show, from where it
        # is made (the update's notes called, the warp's and the Menu's lines read from the source), shown whole
        cc badge_fit -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -DUPD_NO_3DS -Isource tests/badge_fit_check.c $UPD_SRC ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run badge_fit; result $1 $RC "$LAST" ;;
    s3d_gpu)
        # 3D's second eye (the right eye's vectors, the shares of the command list), its two shader programs
        # (the 3D file without its marked blocks is main's) and the guard against a hang (source/platform/3ds/
        # s3d_pair.h, s3d_guard.c)
        cc s3d_gpu -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/s3d_gpu_check.c \
            source/platform/3ds/s3d_guard.c $LM || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run s3d_gpu source/platform/3ds/pvr_gpu.v.pica source/platform/3ds/pvr_gpu3d.v.pica; result $1 $RC "$LAST" ;;
    s3d_cutloop)
        # 3D's batch loop with the cut (source/platform/3ds/s3d_cutloop.h, the render job's) against the loop
        # without it: the one-eye view draws the same triangles, the pair's view the pieces where their parents were
        cc s3d_cutloop -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/s3d_cutloop_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run s3d_cutloop; result $1 $RC "$LAST" ;;
    s3d_src)
        # 3D's lines in the source text of pvr_c3d.c (which does not build on the PC): the post, the sample and the
        # present call the shared strength helpers (the PC picture models take the same effective pop-out), and the
        # target, its scale and the screen's mode go with each picture, inside its frame
        cc s3d_src -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS tests/s3d_src_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run s3d_src .; result $1 $RC "$LAST" ;;
    topcmd)
        # the hardware test's yardsticks for "3D not shown draws the normal game": the hash of the top screen's
        # command words (source/platform/3ds/topcmd_hash.h) leaves out exactly the addresses and the padding, and
        # every count of the "s3d: entries" line is counted and printed (pvr_c3d.c, which does not build on the PC)
        cc topcmd -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS tests/topcmd_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run topcmd .; result $1 $RC "$LAST" ;;
    ta_cull)
        # the draw order's off-screen cull with 3D's side margin (source/core/video/ta_cull.h): margin 0 is
        # the cull before the margin bit for bit, margins against a plain float reference
        cc ta_cull -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/ta_cull_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run ta_cull; result $1 $RC "$LAST" ;;
    trifar)
        # the sphere query's far triangles (source/core/natives/trifar.h): forged triangles, spheres and lists against
        # a model of the game's test, inputs it must not decide, the words a query leaves; the planted faults found.
        # The gate trifar (tools/gates.sh) does the same with the game's own code
        cc trifar -std=c11 -Wall -Wextra -ffp-contract=off -frounding-math -D_CRT_SECURE_NO_WARNINGS -Isource \
            tests/trifar_check.c $LM || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run trifar; result $1 $RC "$LAST" ;;
    matrix_leaf)
        # the matrix library's leaves (source/core/natives/matrix_leaf.c): forged calls of the fifteen routines, the
        # lean form and the called form (matrix_called.c) against the block of matrix_native.c, and the lookup for every
        # value of the key; then each planted fault must be found in both forms
        cc matrix_leaf -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DSA_FAST_UNTIMED \
            -DSA_FAST_SLICES -DSA_FAST_LINKS -DSA_FAST_CLINKS tests/matrix_leaf_check.c tests/matrix_called_part.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run matrix_leaf 1000000
        bad=$RC; detail=$LAST; p=1
        while [ $p -le 19 ]; do
            "$B/matrix_leaf.exe" 20000 7 $p > "$B/matrix_leaf_plant$p.txt" 2>&1 ||
                { bad=1; echo "  matrix_leaf: planted fault $p not found"; }
            p=$((p + 1))
        done
        result matrix_leaf $bad "$detail; planted faults 1-19 found" ;;
    arm_builds)
        # the 3DS builds that nobody makes every day must go on compiling: each hand-written file goes through the 3DS
        # compiler (-fsyntax-only, nothing linked or run) with the switches of the fallback without the fixed tables
        # (docs/design/fixed-tables.md; the app and the hardware test), of main RAM at its old place, of a set without links, without slices, of the
        # exact set and of no generated code (build.sh). And natives/matrix_leaf.c, whose assembly only the assembler checks, is
        # compiled in full in each of them and in the two normal builds, with the Makefile's flags for it, and
        # natives/matrix_called.c, the same assembly for whole functions, with those of any hand-written file. Needs
        # devkitPro (DEVKITPRO_WIN): without it SKIP (counted as passed, as update_keys' SKIP; not a pass of this check)
        dkp="${DEVKITPRO_WIN:-C:/devkitPro}"
        for d in "$dkp/msys2/opt/devkitpro" "$dkp" "${DEVKITPRO:-/opt/devkitpro}"; do
            gcc="$d/devkitARM/bin/arm-none-eabi-gcc"
            [ -x "$gcc" ] || [ -x "$gcc.exe" ] && break
            gcc=
        done
        [ -n "$gcc" ] || { result $1 0 "SKIP (no devkitARM: set DEVKITPRO_WIN)"; return; }
        A="$B/arm_builds"; mkdir -p "$A"; rm -f "$A"/*.txt
        for f in source/platform/3ds/*.v.pica; do   # the shaders' headers, which the Makefile makes (their names are enough here)
            f=$(basename "$f" .v.pica)
            printf 'extern const unsigned char %s_shbin[];\nstatic const unsigned %s_shbin_size = 4;\n' $f $f > "$A/${f}_shbin.h"
        done
        arm="-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -marm -Wall -O3 -mword-relocations -ffunction-sections"
        arm="$arm -fomit-frame-pointer -std=gnu11 -ffp-contract=off -Isource -D__3DS__ -DSA_FAST_BUILD"
        gen="-DSA_GEN_CALL_USED -ffixed-lr"; for r in 4 5 6 7 8 9 10; do gen="$gen -fcall-used-r$r"; done
        set515="-DSA_FAST_UNTIMED -DSA_FAST_SLICES"; links="-DSA_FAST_LINKS -DSA_FAST_CLINKS"
        bad=0; n=0; warned=0
        for v in "app:$set515 $links" "hwtest:$set515 $links -DSA_HWTEST" "fallback:$set515 $links -DSA_NO_FIXED_TABLES" \
            "fallback_hwtest:$set515 $links -DSA_NO_FIXED_TABLES -DSA_HWTEST" "old_ram:$set515 $links -DSA_NO_GUEST_RAM" "no_links:$set515" \
            "no_slices:-DSA_FAST_UNTIMED $links" "exact:" "no_generated:-DRECOMP_EMPTY"; do
            o="$A/${v%%:*}"; fl="$arm ${v#*:}"
            "$gcc" $fl $gen -c source/core/natives/matrix_leaf.c -o "$o.o" > "$o.txt" 2>&1 || bad=1
            "$gcc" $fl -c source/core/natives/matrix_called.c -o "${o}_called.o" >> "$o.txt" 2>&1 || bad=1
            case $v in app:*|hwtest:*) ;; *)    # (these two are ./build.sh's)
                ls source/core/*.c source/core/*/*.c source/platform/3ds/*.c | xargs -n 9 -P 2 "$gcc" $fl -I"$A" \
                    -I"$d/portlibs/3ds/include" -I"$d/libctru/include" -fsyntax-only >> "$o.txt" 2>&1 || bad=1 ;;
            esac
            grep -E 'error' "$o.txt" | head -3 | sed "s/^/  arm_builds, ${v%%:*}: /"
            n=$((n + 1)); warned=$((warned + $(grep -c 'warning:' "$o.txt")))
        done
        result $1 $bad "$(ls source/core/*.c source/core/*/*.c source/platform/3ds/*.c | wc -l | tr -d ' ') files in the $((n - 2)) builds that ./build.sh does not make by itself, matrix_leaf.c and matrix_called.c in full in all $n; $warned warnings" ;;
    code_order)
        # the order of the code inside the functions (tools/layout/coldsplit.py; docs/design/code-order.md) on a small program
        # built by the 3DS compiler: random orders of its blocks, each proven the same program by tools/layout/coldsplit_check.py
        # and run in the simulator with the same results, then planted faults that the proof must find
        # (tests/code_order_check.py, code_order_sample.c, code_order_run.c). Without devkitPro SKIP, as arm_builds
        dkp="${DEVKITPRO_WIN:-C:/devkitPro}"
        for d in "$dkp/msys2/opt/devkitpro" "$dkp" "${DEVKITPRO:-/opt/devkitpro}"; do
            [ -x "$d/devkitARM/bin/arm-none-eabi-gcc" ] || [ -x "$d/devkitARM/bin/arm-none-eabi-gcc.exe" ] && break
            d=
        done
        [ -n "$d" ] || { result $1 0 "SKIP (no devkitARM: set DEVKITPRO_WIN)"; return; }
        cc $1 -std=gnu11 -ffp-contract=off -msse2 -D_CRT_SECURE_NO_WARNINGS tests/code_order_run.c $LM || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        "${SA_PYTHON:-python}" -I tests/code_order_check.py "$d/devkitARM/bin" "$d/libctru" "$B/$1.exe" "$B/code_order" > "$B/$1.txt" 2>&1
        RC=$?; LAST=$(tail -1 "$B/$1.txt" | tr -d '\r')
        [ $RC = 0 ] || grep FAIL "$B/$1.txt" | head -5 | cut -c1-300 | sed 's/^/  /'
        result $1 $RC "$LAST" ;;
    hudfit)
        # the HUD's move to the bottom screen: a display moves whole or stays whole (core pvr_hud.c), and nothing moved
        # leaves the 320x240 screen (core pvr_hud.h), and the gauge and its label are clear of the time; then six copies
        # of pvr_hud.c with a part of the rules taken out (what is drawn on a staying display stays; only what is nearer; a
        # gauge's label and frame are one; a long gauge's label goes to its right end; the gauge hangs lower; Sky Chase's
        # score goes above the boss gauge) must fail
        set -- $1 -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/hudfit_check.c
        cc "$@" source/core/game/pvr_hud.c $LM || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run hudfit
        bad=$RC; detail=$LAST; shift
        for m in 'drawn-on:s/while (stays)/while (0)/' 'nearer:s/ && g_cand\[i\]\.z > g_cand\[j\]\.z//' \
                 'gauge:s/if (gauge_frame(f, &g_cand\[i\], &g_cand\[j\])) cand_join(i, j);/;/' \
                 'label:s/hi->label_dx = gx1 - GAUGE_LABEL_W - gx0;/;/' \
                 'drop:s/-8\.0f + GAUGE_DROP/-8.0f/' \
                 'score:s/info->tl_dx = PVR_HUD_SCORE_DX, info->tl_dy = PVR_HUD_SCORE_DY;/;/'; do
            n=hudfit_no-${m%%:*}
            sed "${m#*:}" source/core/game/pvr_hud.c > "$B/$n.c"
            if cc $n "$@" "$B/$n.c" $LM; then
                run $n
                [ $RC = 1 ] || { bad=1; echo "  hudfit: the copy without the rule ${m%%:*} passed or did not run"; }
            else bad=1; echo "  hudfit: the copy without the rule ${m%%:*} does not build ($B/$n.build.txt)"; fi
        done
        result hudfit $bad "$detail; the six copies without a part of the rules fail" ;;
    hudtop)
        # the larger HUD on the top screen: one rule per kind, inside the frame, no new overlap (core pvr_hud_top.h)
        cc hudtop -std=c11 -Wall -ffp-contract=off -Isource tests/hudtop_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run hudtop; result $1 $RC "$LAST" ;;
    hud_once)
        # the render job classifies a frame's HUD once, also at the title, where the bottom screen and the larger HUD on
        # top both want it: pvr_c3d.c's own functions (tests/cut_functions.py) with the real classifier against a model
        # that classifies for each; then a copy that classifies twice in the menus and one that takes the first answer
        # where there is none must fail
        once() { # SUFFIX [--replace OLD NEW]: cut the functions, build $B/hud_onceSUFFIX.exe
            x=$1; shift
            mkdir -p "$B/hud_once_frag$x"
            "${SA_PYTHON:-python}" -I tests/cut_functions.py source/platform/3ds/pvr_c3d.c \
                "$B/hud_once_frag$x/hud_once_frag.inc" "$@" "static int hud_wanted(const RjJob *j) {" \
                "static const u8 *hud_classify(const RjJob *j, RjResult *r) {" \
                "static void hud_top_scale(const RjJob *j, const RjResult *r) {" > "$B/hud_once$x.cut.txt" 2>&1 &&
            cc hud_once$x -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -I"$B/hud_once_frag$x" \
                tests/hud_once_check.c source/core/game/pvr_hud.c $LM
        }
        once "" || { result $1 1 "does not build ($B/hud_once.cut.txt, $B/hud_once.build.txt)"; return; }
        run hud_once
        bad=$RC; detail=$LAST
        for m in 'twice:0 ? r->hud_polys' 'none:1 ? r->hud_polys'; do
            if once _${m%%:*} --replace "hud_wanted(j) ? r->hud_polys" "${m#*:}"; then
                run hud_once_${m%%:*} 4000
                [ $RC = 1 ] || { bad=1; echo "  hud_once: the copy with the fault '${m%%:*}' passed or did not run"; }
            else bad=1; echo "  hud_once: the copy with the fault '${m%%:*}' does not build"; fi
        done
        result $1 $bad "$detail; the two copies with a fault fail" ;;
    tnear)
        # pictures on a surface (pvr_c3d.c cmd_tnear, which does not build on the PC: its source is read): every draw loop
        # writes the two numbers before its translucent batches, and a model of the chip loses no pixel with them
        cc tnear -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS tests/tnear_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run tnear .; result $1 $RC "$LAST" ;;
    picflat)
        # the flat pictures' rule (core pvr_picflat.h): one depth, a level setting a model left over, and the level the
        # chip then takes an item box's picture from on every target
        cc picflat -std=c11 -Wall -ffp-contract=off -Isource tests/picflat_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run picflat; result $1 $RC "$LAST" ;;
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
        # the same submit in one piece (core natives/texstrips.h, NJD_ONCE)
        "$B/njdraw.exe" 4000 20261117 0 1 > "$B/njdraw_once.txt" 2>&1 || { bad=1; tail -n 1 "$B/njdraw_once.txt"; }
        for p in "6 1000" "9 1000" "10 4000" "16 1000" "19 4000"; do
            set -- $p
            "$B/njdraw.exe" $2 7 $1 1 > "$B/njdraw_plant$1.txt" 2>&1 ||
                { bad=1; echo "  njdraw: planted fault $1 (in one piece) not found"; }
        done
        result njdraw $bad "$detail; the same in one piece; planted faults 1-4, 6, 9, 10, 16 and 19 found" ;;
    texstrips)
        # the strip submit in one piece on its way to the TA (core natives/texstrips.h), with the capture (video/ta.c)
        # itself, on forged states against the submit in parts; then each planted fault
        cc texstrips -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES \
            -DSA_FAST_LINKS -DSA_FAST_CLINKS tests/texstrips_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run texstrips 4000
        bad=$RC; detail=$LAST
        "$B/texstrips.exe" 4000 7 > "$B/texstrips_7.txt" 2>&1 ||        # the planted faults' cases without a fault
            { bad=1; echo "  texstrips: $(tail -1 "$B/texstrips_7.txt" | tr -d '\r')"; }
        for p in 5 6 7 8 9 16 17 18 19 20 122 123 124; do
            "$B/texstrips.exe" 4000 7 $p > "$B/texstrips_plant$p.txt" 2>&1 ||
                { bad=1; echo "  texstrips: planted fault $p not found"; }
        done
        result texstrips $bad "$detail; planted faults 5-9, 16-20 and 122-124 found" ;;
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
    nearclip)
        # the near clip as plain code (core natives/nearclip.h g_nj_clip) against the walk and the clipper, on the same
        # test's states made for it: all parts, each part alone, the TA model that changes state; then each planted fault
        cc nearclip -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES \
            -DSA_FAST_LINKS -DSA_FAST_CLINKS tests/njcw_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run nearclip 3000 20261223 0 0 7
        bad=$RC; detail=$LAST
        for m in "1 0" "2 0" "4 0" "6 1" "7 1"; do
            set -- $m
            "$B/nearclip.exe" 700 $1 0 $2 $1 > "$B/nearclip_$1$2.txt" 2>&1 ||
                { bad=1; echo "  nearclip: parts $1: $(tail -1 "$B/nearclip_$1$2.txt" | tr -d '\r')"; }
        done
        for p in 21 22 23 24 25 26 27 28 29 30 34; do
            "$B/nearclip.exe" 300 7 $p 0 7 > "$B/nearclip_plant$p.txt" 2>&1 ||
                { bad=1; echo "  nearclip: planted fault $p not found"; }
        done
        # then the test's aimed cases (its header: MODE), and the planted faults that only these find
        for m in "1 1" "2 1200" "3 4" "4 20" "5 60" "6 500" "7 500" "8 700" "9 700" "10 400" "11 500"; do
            set -- $m
            "$B/nearclip.exe" $2 20261223 0 0 7 $1 > "$B/nearclip_mode$1.txt" 2>&1 ||
                { bad=1; echo "  nearclip: aimed cases $1: $(tail -1 "$B/nearclip_mode$1.txt" | tr -d '\r')"; }
        done
        for p in "35 9 200" "36 8 1500" "37 9 100" "38 10 100" "39 8 200" "40 8 200" "41 5 200" "42 4 12" "43 11 300"; do
            set -- $p
            "$B/nearclip.exe" $3 7 $1 0 7 $2 > "$B/nearclip_plant$1.txt" 2>&1 ||
                { bad=1; echo "  nearclip: planted fault $1 not found"; }
        done
        # and what lies outside the picture not sent (natives/offscreen.h; the test's OUT): 4 the triangles that the near
        # plane cuts, 2 whole models, 6 both; the aimed cases with 4 and 2; the planted faults of those paths
        for o in 4 2 6; do
            "$B/nearclip.exe" 1500 20261223 0 0 7 0 $o > "$B/nearclip_out$o.txt" 2>&1 ||
                { bad=1; echo "  nearclip: outside the picture ($o): $(tail -1 "$B/nearclip_out$o.txt" | tr -d '\r')"; }
        done
        for m in "2 600" "3 4" "4 20" "5 60" "6 400" "7 400" "8 500" "9 500"; do
            set -- $m
            for o in 4 2; do
                "$B/nearclip.exe" $2 20261223 0 0 7 $1 $o > "$B/nearclip_out$o.mode$1.txt" 2>&1 ||
                    { bad=1; echo "  nearclip: outside the picture ($o), aimed cases $1: $(tail -1 "$B/nearclip_out$o.mode$1.txt" | tr -d '\r')"; }
            done
        done
        for p in "44 4" "44 2" "45 4" "45 2" "46 4" "46 2" "47 4" "47 2" "48 2" "49 4" "54 2"; do
            set -- $p
            "$B/nearclip.exe" 6000 7 $1 0 7 0 $2 > "$B/nearclip_plant$1.$2.txt" 2>&1 ||
                { bad=1; echo "  nearclip: planted fault $1 (outside the picture, $2) not found"; }
        done
        result nearclip $bad "$detail; each part alone and 11 kinds of aimed cases matched; the same with what lies outside the picture not sent; planted faults 21-30, 34-49 and 54 found" ;;
    offscreen)
        # what lies outside the picture (core natives/offscreen.h): the question on every edge's floats and on models of
        # points, against doubles; the strips of a model outside, not sent, against the strips sent; then each planted fault
        cc offscreen -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES \
            -DSA_FAST_LINKS -DSA_FAST_CLINKS tests/offscreen_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run offscreen 2000
        bad=$RC; detail=$LAST
        for p in 50 51 52 53 61 62 63 64; do
            "$B/offscreen.exe" 1000 7 $p > "$B/offscreen_plant$p.txt" 2>&1 ||
                { bad=1; echo "  offscreen: planted fault $p not found"; }
        done
        result offscreen $bad "$detail; planted faults 50-53 and 61-64 found" ;;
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
    onepass)
        # the routines answered in one go (source/core/natives/onepass.h): forged calls against models of the game's
        # code, every kind of case met; then each planted fault must be found
        cc onepass -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/onepass_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run onepass 20000
        bad=$RC; detail=$LAST
        for p in 1 2 3 4 5 6 7 8 9 10; do
            "$B/onepass.exe" 3000 7 $p > "$B/onepass_plant$p.txt" 2>&1 ||
                { bad=1; echo "  onepass: planted fault $p not found"; }
        done
        result onepass $bad "$detail; 10 planted faults found" ;;
    onepass_draw)
        # the model draw's own steps in one go (source/core/natives/onepass_draw.h) beside the forms that go step by step:
        # forged models, sets and stages, every way through them taken; then each planted fault must be found
        cc onepass_draw -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/onepass_draw_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run onepass_draw 20000
        bad=$RC; detail=$LAST; p=1
        while [ $p -le 31 ]; do     # (each run ends at the first case that finds it)
            "$B/onepass_draw.exe" 20000 1 $p > "$B/onepass_draw_plant$p.txt" 2>&1 ||
                { bad=1; echo "  onepass_draw: planted fault $p not found"; }
            p=$((p + 1))
        done
        result onepass_draw $bad "$detail; 31 planted faults found" ;;
    onepass_arc)
        # the maths library's asin and atan2 in one go (source/core/natives/onepass_arc.h) beside the forms before them:
        # forged calls, every way through them taken; then each planted fault must be found
        cc onepass_arc -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/onepass_arc_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run onepass_arc 40000
        bad=$RC; detail=$LAST; p=1
        while [ $p -le 18 ]; do
            "$B/onepass_arc.exe" 3000 7 $p > "$B/onepass_arc_plant$p.txt" 2>&1 ||
                { bad=1; echo "  onepass_arc: planted fault $p not found"; }
            p=$((p + 1))
        done
        result onepass_arc $bad "$detail; 18 planted faults found" ;;
    routines)
        # the small routines answered with less work (source/core/natives/routines.h): forged calls against models of the
        # game's code, every kind of case met; then each planted fault must be found
        cc routines -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/routines_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run routines 20000
        bad=$RC; detail=$LAST
        for p in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31 32 33 34 35 36 37 38 \
            39 40 41 42 43 44 45 46 47 48 49 50 51 52 53 54 55 56 57 58 59 60 61 62 63 64 65 66 67 68 69 70; do
            "$B/routines.exe" 3000 7 $p > "$B/routines_plant$p.txt" 2>&1 ||
                { bad=1; echo "  routines: planted fault $p not found"; }
        done
        result routines $bad "$detail; 70 planted faults found" ;;
    native_lookup)
        # which routine the lookup of source/core/natives/game_native.c gives out: every value of its switches, each byte of
        # the code behind them changed once, the doors of a mixed run; then each planted fault must be found
        cc native_lookup -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/native_lookup_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run native_lookup
        bad=$RC; detail=$LAST
        for p in 1 2 3 4 5 6 7 8; do
            "$B/native_lookup.exe" $p > "$B/native_lookup_plant$p.txt" 2>&1 ||
                { bad=1; echo "  native_lookup: planted fault $p not found"; }
        done
        result native_lookup $bad "$detail; planted faults 1-8 found" ;;
    pieces)
        # the level's moving pieces made into collision triangles in one go (source/core/natives/pieces.h): forged calls
        # against a model of the game's code, every cell met, then the planted faults (101 to 120)
        cc pieces -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/pieces_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run pieces 20000
        bad=$RC; detail=$LAST
        for p in 101 102 103 104 105 106 107 108 109 110 111 112 113 114 115 116 117 118 119 120; do
            "$B/pieces.exe" 4000 7 $p > "$B/pieces_plant$p.txt" 2>&1 ||
                { bad=1; echo "  pieces: planted fault $p not found"; }
        done
        result pieces $bad "$detail; 20 planted faults found" ;;
    longline)
        # the very long search along a line (source/core/natives/longline.c): forged lines against a model of the search's test,
        # every kind of case met; then each planted fault must be found
        cc longline -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/longline_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run longline 20000
        bad=$RC; detail=$LAST
        for p in 1 2 3 4 5; do
            "$B/longline.exe" 4000 7 $p > "$B/longline_plant$p.txt" 2>&1 || { bad=1; echo "  longline: planted fault $p not found"; }
        done
        result longline $bad "$detail; 5 planted faults found" ;;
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
    gd)
        # the disc layer's ways of serving a command (source/core/hw/hle.c) on a made-up disc: by parts, with long requests, from the
        # kept files, with and without the read-ahead worker, whole tracks and cut ones; the planted faults found
        cc gd -std=gnu11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/gd_check.c $LT ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        mkdir -p "$B/gd_disc"
        run gd "$B/gd_disc" 400
        bad=$RC; detail=$LAST
        for p in 1 2 3 4 5 6; do
            "$B/gd.exe" "$B/gd_disc" 250 7 $p > "$B/gd_plant$p.txt" 2>&1 || { bad=1; echo "  gd: planted fault $p not found"; }
        done
        rm -rf "$B/gd_disc"
        result gd $bad "$detail; 6 planted faults found" ;;
    snapcopy)
        # the packed copy of the start-up image (source/core/hw/snapcopy.c): made, read, cut, changed, of another .bin, of an
        # unknown image, a card that fails; then each planted fault, which must be reported
        cc snapcopy -std=gnu11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/snapcopy_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run snapcopy
        bad=$RC; detail=$LAST
        for p in 1 2 3 4 5 6 7 8; do
            "$B/snapcopy.exe" $p > "$B/snapcopy_$p.txt" 2>&1
            [ $? = 1 ] || { bad=1; echo "  snapcopy: planted fault $p not found"; }
        done
        result snapcopy $bad "$detail; 8 planted faults found" ;;
    boot_refusal)
        # the line a refused start ends with (source/core/hw/gameid.c on forged discs): another release's disc is not
        # told how to skip the check, a modified European disc is sent to docs/MODS.md
        cc boot_refusal -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/boot_refusal_check.c \
            source/core/hw/gameid.c || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run boot_refusal; result $1 $RC "$LAST" ;;
    state_hash)
        # the hash of the state lines (source/core/hw/statehash.h) beside the checkpoints': one byte, word or bit, two
        # words swapped, the top bits of two to eight words (which the old one cannot see), on short states and on 16 MB
        cc state_hash -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/state_hash_check.c ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run state_hash; result $1 $RC "$LAST" ;;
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
    vmu_open)
        # opening the card file at the start (vmu_store.c vmu_store_open): every outcome by what is on the card, and a
        # power cut after every step of a save, then the next start. Copies with a rule taken out have to fail: a lost
        # file beside a backup gives a new card; a wrong size counts as missing; a half temporary file is taken; no
        # backup; a failed rename leaves saving on; the save written over the file itself; the temporary file, then the
        # backup not read back; a file that another program changed is replaced; a failed backup does not stop the save
        vo="-std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/vmu_open_check.c"
        cc vmu_open $vo || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run vmu_open; bad=$RC; detail=$LAST; k=0
        while IFS= read -r x; do
            k=$((k + 1)); c=vmu_open_$k
            sed "$x" source/core/hw/vmu_store.c > "$B/$c.c"
            if cmp -s "$B/$c.c" source/core/hw/vmu_store.c; then bad=1; echo "  vmu_open: rule $k is not in vmu_store.c any more ($x)"
            elif ! cc $c "-DVMU_STORE_C=\"../$B/$c.c\"" $vo; then bad=1; echo "  vmu_open: the copy without rule $k does not build"
            elif run $c; [ $RC = 0 ]; then bad=1; echo "  vmu_open: the copy without rule $k passed ($x)"; fi
        done <<'RULES'
s/(b = io->read(VS_BAK, NULL)) != VS_MISSING/0/
s/res, r = io->read(VS_BIN, buf), t/res, r = io->read(VS_BIN, buf) == VS_OK ? VS_OK : VS_MISSING, t/
s/if (t == VS_OK && vmu_image_ok(buf, VMU_SIZE)) {/if (t == VS_OK || t == VS_BADSIZE) {/
s/if (!s.backup_done && r == VS_OK) err = backup(cur);//
s/^                rw = 0;$//
s/if (s.io->read(VS_TMP, buf) != VS_OK || vmu_hash_of(buf) != h) return/if (0) return/
s/else if (s.io->read(VS_BAK, chk) != VS_OK || vmu_hash_of(chk) != h) err/else if (0) err/
s/(!s.disk_exists || vmu_hash_of(cur) != s.disk_hash)/0/
s/if (!err) err = write_tmp(cur);/err = write_tmp(cur);/
s/if (!s.io->write(VS_TMP, vmu_image()))/s.io->write(VS_BIN, vmu_image()); if (!s.io->write(VS_TMP, vmu_image()))/
RULES
        result $1 $bad "$detail; $k copies without a rule fail" ;;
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
        # hashes, the counts, his place (in the middle, clear of the HUD) and pictures (the disc part says SKIP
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
    update_verify)
        # the PC tool that checks a manifest with the C the 3DS runs (build/host/update_verify.exe, used by
        # tools/packaging/update_manifest.py and the release routine): a fixture signed by OpenSSL with the test key
        # is OK, the same with one byte changed is refused
        mkdir -p build/host
        "$CL" -O2 -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -DUPD_NO_3DS -Isource tests/update/update_verify.c $UPD_SRC \
            -o build/host/update_verify.exe > "$B/update_verify.build.txt" 2>&1 ||
            { result $1 1 "does not build ($B/update_verify.build.txt)"; return; }
        f=tests/update/fixture-current.txt
        ok=$(build/host/update_verify.exe --test-key --channel test "$f" | tail -1 | tr -d '\r')
        sed 's/seq 10/seq 19/' "$f" > "$B/update_verify_tampered.txt"
        no=$(build/host/update_verify.exe --test-key --channel test "$B/update_verify_tampered.txt" | tail -1 | tr -d '\r')
        rel=$(build/host/update_verify.exe --test-key --channel release "$f" | tail -1 | tr -d '\r')
        [ "$ok" = "OK k1" ] && [ "$no" = "REFUSED: bad signature" ] && [ "$rel" = "REFUSED: wrong channel" ]
        result $1 $? "build/host/update_verify.exe: the fixture $ok, changed: $no, as a release: $rel" ;;
    update_check)
        # the update check's core: the manifest's grammar and signature, versions, the decisions, update.txt, the
        # texts, junk (source/platform/3ds/update_core.c, update_sig.c)
        upd_check update_check ;;
    update_keys)
        # the release keys of source/platform/3ds/update_source.h pair with their private halves: the committed
        # tests/update/keycheck-k1.txt and keycheck-k2.txt verify with them, and a key with one bit changed refuses
        # them. Prints SKIP (and counts as passed) while both keys are all zero ("not set")
        cc update_keys -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -DUPD_NO_3DS -Isource tests/update_keys_check.c $UPD_SRC ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run update_keys; result $1 $RC "$LAST" ;;
    update_install)
        # Update now's install step and its hold rule: update.c's seven functions cut out unchanged
        # (tests/update/install_extract.py) and run on two threads against models of AM, FS and APT; then six copies
        # with a repair taken out again (the second hash, B in the hold's wait, no commit after the exit, a card that
        # does not say how much is free, the reason in the log at the close, and that reason only once) must fail.
        # Its model uses the Windows thread calls: on another host it prints SKIP (counted as passed, as update_keys'
        # SKIP; a SKIP is not a pass of this check)
        case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) ;; *) result $1 0 "SKIP (needs a Windows host: the threads of its model)"; return ;; esac
        PY=${SA_PYTHON:-python}
        ib() { # MUTANT ('' for the unchanged code) SUFFIX: cut the functions, build $B/update_installSUFFIX.exe
            "$PY" -I tests/update/install_extract.py source/platform/3ds/update.c "$B/update_install_frag$2/update_install_frag.inc" $1 \
                > "$B/update_install$2.cut.txt" 2>&1 &&
            cc update_install$2 -std=gnu11 -Wall -DUPD_NO_3DS -Isource -Isource/platform/3ds -I"$B/update_install_frag$2" \
                tests/update_install_check.c $UPD_SRC
        }
        mkdir -p "$B/update_install_frag"
        ib "" "" || { result $1 1 "does not build ($B/update_install.cut.txt, $B/update_install.build.txt)"; return; }
        run update_install
        bad=$RC; detail=$LAST
        for m in no-second-hash hold-no-cancel commit-after-exit unknown-space-is-none close-no-reason close-reason-twice; do
            mkdir -p "$B/update_install_frag_$m"
            if ib $m _$m; then
                "$B/update_install_$m.exe" 200 > "$B/update_install_$m.txt" 2>&1 &&
                    { bad=1; echo "  update_install: the copy without the repair $m passed"; }
            else bad=1; echo "  update_install: the copy without the repair $m does not build"; fi
        done
        result $1 $bad "$detail; the six copies without a repair fail" ;;
    update_download)
        # Update now's download, as the game ships it (plain sockets, one try: hwsys.c's default) and with a larger
        # receive buffer (two tries, and what it keeps of them in update.txt): the whole of update.c's step 2 cut out
        # unchanged (tests/update/install_extract.py --download) and run on one thread and a clock of its own against
        # models of the network, a scripted GitHub, the SD card, AM and APT; then 17 copies with one rule taken out (no
        # second try, a next start that does not read update.txt, ...: --download --list) must fail
        PY=${SA_PYTHON:-python}
        db() { # MUTANT ('' for the unchanged code) SUFFIX: cut step 2, build $B/update_downloadSUFFIX.exe
            mkdir -p "$B/update_download_frag$2" &&
            "$PY" -I tests/update/install_extract.py --download source/platform/3ds/update.c \
                "$B/update_download_frag$2/update_download_frag.inc" $1 > "$B/update_download$2.cut.txt" 2>&1 &&
            cc update_download$2 -std=gnu11 -Wall -DUPD_NO_3DS -Isource -Isource/platform/3ds -I"$B/update_download_frag$2" \
                tests/update_download_check.c $UPD_SRC
        }
        db "" "" || { result $1 1 "does not build ($B/update_download.cut.txt, $B/update_download.build.txt)"; return; }
        run update_download
        bad=$RC; detail=$LAST; copies=0
        for m in $("$PY" -I tests/update/install_extract.py --download --list | tr -d '\r'); do
            copies=$((copies + 1))
            if db $m _$m; then
                "$B/update_download_$m.exe" 200 > "$B/update_download_$m.txt" 2>&1 &&
                    { bad=1; echo "  update_download: the copy without the rule $m passed"; }
            else bad=1; echo "  update_download: the copy without the rule $m does not build"; fi
        done
        [ $copies = 17 ] || { bad=1; echo "  update_download: $copies copies, not 17"; }
        result $1 $bad "$detail; the 17 copies without a rule fail" ;;
    update_state)
        # when update.txt is written: update.c's own functions (tests/cut_functions.py) against a model of the worker:
        # never in play or with the Menu open, once at the next pause; then a copy that writes Check now's answer at
        # once, as earlier versions did, must fail
        us() { # SUFFIX [--replace OLD NEW]: cut the functions, build $B/update_stateSUFFIX.exe
            x=$1; shift
            mkdir -p "$B/update_state_frag$x"
            "${SA_PYTHON:-python}" -I tests/cut_functions.py source/platform/3ds/update.c \
                "$B/update_state_frag$x/update_state_frag.inc" "$@" \
                "static const char *phase_name(int p) {" "static int read_file(const char *path, char *buf, size_t cap) {" \
                "static void load_state(void) {" "static void save_state(void) {" \
                "static const char *why_text(const UpdOut *o, char *buf, size_t n) {" \
                "static int announced_before(const UpdVersion *v) {" "static int take(char *line, size_t n) {" \
                "static void text_args(UpdTextArgs *a, const UpdVersion *newer) {" "static void fail_note(void) {" \
                "static void catch_up(int note) {" "void update_poll(u32 frame) {" "void update_pause(void) {" \
                > "$B/update_state$x.cut.txt" 2>&1 &&
            cc update_state$x -std=gnu11 -Wall -Wno-unused-function -D_CRT_SECURE_NO_WARNINGS -DUPD_NO_3DS -Isource \
                -I"$B/update_state_frag$x" tests/update_state_check.c $UPD_SRC
        }
        us "" || { result $1 1 "does not build ($B/update_state.cut.txt, $B/update_state.build.txt)"; return; }
        run update_state
        bad=$RC; detail=$LAST
        if us _planted --replace '(strncmp(line, "update: ", 8) ? 0 : 8));
        return;' '(strncmp(line, "update: ", 8) ? 0 : 8));
        save_state();
        return;'; then
            "$B/update_state_planted.exe" > "$B/update_state_planted.txt" 2>&1 &&
                { bad=1; echo "  update_state: the copy that writes at once passed"; }
        else bad=1; echo "  update_state: the copy that writes at once does not build"; fi
        result $1 $bad "$detail; the copy that writes at once fails" ;;
    update_late)
        # the update page that comes a moment after the start's slot: update.c's own functions (tests/cut_functions.py)
        # against models of the worker, the pages, the card and a game that goes from the logo to play; then copies with
        # one rule taken out must fail
        ul() { # SUFFIX [--replace OLD NEW]: cut the functions, build $B/update_lateSUFFIX.exe
            x=$1; shift
            mkdir -p "$B/update_late_frag$x"
            "${SA_PYTHON:-python}" -I tests/cut_functions.py source/platform/3ds/update.c \
                "$B/update_late_frag$x/update_late_frag.inc" "$@" \
                "static const char *phase_name(int p) {" "static int read_file(const char *path, char *buf, size_t cap) {" \
                "static void load_state(void) {" "static void save_state(void) {" \
                "static const char *why_text(const UpdOut *o, char *buf, size_t n) {" \
                "static int announced_before(const UpdVersion *v) {" "static int take(char *line, size_t n) {" \
                "static void text_args(UpdTextArgs *a, const UpdVersion *newer) {" \
                "static UpdDecideIn decide_in(int question_shown, int notice3d_shown) {" "static void fail_note(void) {" \
                "static int show_page(u32 frame, const UpdVersion *pv, int *ok) {" \
                "static int answered(u32 frame, const UpdVersion *pv, const char *line) {" \
                --lines "static int g_late;" \
                "static char g_late_line[200]; /* and the log's line of this start's answer, \"\" without one */" \
                "int update_late_due(UpdPlace at) {" "int update_late_page(u32 frame) {" \
                "int update_slot(int ui, int question_shown, int notice3d_shown, u32 frame) {" \
                "static void catch_up(int note) {" "void update_poll(u32 frame) {" "void update_pause(void) {" \
                "int update_menu_line(char *out, size_t cap) {" > "$B/update_late$x.cut.txt" 2>&1 &&
            cc update_late$x -std=gnu11 -Wall -D_CRT_SECURE_NO_WARNINGS -DUPD_NO_3DS -Isource \
                -I"$B/update_late_frag$x" tests/update_late_check.c $UPD_SRC
        }
        ul "" || { result $1 1 "does not build ($B/update_late.cut.txt, $B/update_late.build.txt)"; return; }
        run update_late
        bad=$RC; detail=$(echo "$LAST" | sed 's/^update_late: //'); copies=0
        ulp() { # NAME OLD NEW: a copy with one rule taken out
            copies=$((copies + 1))
            if ul "_$1" --replace "$2" "$3"; then
                "$B/update_late_$1.exe" 1500 > "$B/update_late_$1.txt" 2>&1 && { bad=1; echo "  update_late: the copy '$1' passed"; }
            else bad=1; echo "  update_late: the copy '$1' does not build"; fi
        }
        ulp in-play '    if (at == UPD_AT_PLAY) {
        g_late = 0;
        return 0;
    }' ''
        ulp in-a-movie 'if (!g_late || at == UPD_AT_MOVIE) return 0;' 'if (!g_late) return 0;'
        ulp after-the-question ' && !question_shown && !notice3d_shown;' ';'
        ulp no-switch 'g_late = ui && g_cfg.update_late && ' 'g_late = ui && '
        ulp line-first '(note && g_late) || ' ''
        ulp kept-at-once '        g_late = 2;
        page = 0;' '        g_late = 2;'
        ulp kept-never '        g_late = 2;
        page = 0;' '        page = 0;'
        ulp after-the-menu '!take(line, sizeof line)) return;
    g_late = 0;' '!take(line, sizeof line)) return;'
        ulp write-in-play 'if (fresh) answered(0, NULL, g_late_line);' 'if (fresh) answered(0, NULL, g_late_line), save_state();'
        ulp not-written '    int ret = answered(frame, &g_late_v, g_late_line[0] ? g_late_line : NULL);
    save_state();' '    int ret = answered(frame, &g_late_v, g_late_line[0] ? g_late_line : NULL);'
        ulp twice '    g_late = 0;
    UpdDecideIn in = decide_in(0, 0);' '    UpdDecideIn in = decide_in(0, 0);'
        [ $copies = 11 ] || { bad=1; echo "  update_late: $copies copies, not 11"; }
        result $1 $bad "$detail; the 11 copies without a rule fail" ;;
    bottom_bg)
        # the player's own bottom pictures when no block of 256 KB is free in play: bottom_c3d.c's own functions
        # (tests/cut_functions.py) against a model of the memory and the loader; and the new place's picture comes on the
        # screen however soon its load ends, together with its name; then a copy that makes no texture at the start, one
        # that compares only the slots' states from present to present, and one whose name does not wait must fail
        bg() { # SUFFIX [--replace OLD NEW]: cut the functions, build $B/bottom_bgSUFFIX.exe
            x=$1; shift
            mkdir -p "$B/bottom_bg_frag$x"
            "${SA_PYTHON:-python}" -I tests/cut_functions.py source/platform/3ds/bottom_c3d.c \
                "$B/bottom_bg_frag$x/bottom_bg_frag.inc" "$@" "static int bg_tex_make(BgSlot *b) {" \
                "static int bg_init(void) {" "static void bg_exit(void) {" "static int bg_news(void) {" \
                "static int bg_service(void) {" \
                > "$B/bottom_bg$x.cut.txt" 2>&1 &&
            cc bottom_bg$x -std=gnu11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource -I"$B/bottom_bg_frag$x" \
                tests/bottom_bg_check.c
        }
        bg "" || { result $1 1 "does not build ($B/bottom_bg.cut.txt, $B/bottom_bg.build.txt)"; return; }
        run bottom_bg
        bad=$RC; detail=$LAST
        if bg _planted --replace "    for (int s = 0; s < BG_SLOTS; s++)
        if (!bg_tex_make(&g_bgs[s]))" "    for (int s = 0; s < 0; s++)
        if (!bg_tex_make(&g_bgs[s]))"; then
            "$B/bottom_bg_planted.exe" > "$B/bottom_bg_planted.txt" 2>&1 &&
                { bad=1; echo "  bottom_bg: the copy without the start's textures passed"; }
        else bad=1; echo "  bottom_bg: the copy without the start's textures does not build"; fi
        if bg _stale --replace " && id == g_bg_seen_id[s]) continue;" " && (id || 1)) continue;"; then
            "$B/bottom_bg_stale.exe" > "$B/bottom_bg_stale.txt" 2>&1 &&
                { bad=1; echo "  bottom_bg: the copy that compares only the states passed"; }
        else bad=1; echo "  bottom_bg: the copy that compares only the states does not build"; fi
        if bg _name --replace "    g_bg_wait = 1;" "    ;"; then
            "$B/bottom_bg_name.exe" > "$B/bottom_bg_name.txt" 2>&1 &&
                { bad=1; echo "  bottom_bg: the copy whose name does not wait for the picture passed"; }
        else bad=1; echo "  bottom_bg: the copy whose name does not wait for the picture does not build"; fi
        result $1 $bad "$detail; the copies without the start's textures, with the states alone and with a name that does not wait fail" ;;
    bottom_dark)
        # the bottom screen goes dark with the top one: from the old place's fade-out to the new one's fade-in, also in
        # pictures without a HUD (core pvr_hud.c, pvr_hud_dark); then five copies must fail: one that is never dark
        # there, one that is bright over the load and the card, one that is bright in the one picture that the
        # story's first scene shows before its fade-in, one that is bright in the empty picture between the two
        # fades of a scene that begins in a field, and one that does not know the opaque polygon of a scene's fade at
        # full black
        set -- $1 -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/bottom_dark_check.c
        cc "$@" source/core/game/pvr_hud.c $LM || { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run bottom_dark
        bad=$RC; detail=$LAST; shift
        for m in 'rule:s/return \*st ? 255u : black;/return 0;/' \
                 'load:s/ls <= 3u || ls == 0x11u || ls == 0x15u || ls == 0x16u || //' \
                 'first-scene:s/else if (hud || black || ls != 4u) \*st = 0;/else *st = 0;/' \
                 'empty:s/black = \*st ? 255u : 0u;/black = 0u;/' \
                 'cover:s/info->black = 255u;/;/'; do
            n=bottom_dark_no-${m%%:*}
            sed "${m#*:}" source/core/game/pvr_hud.c > "$B/$n.c"
            if cmp -s "$B/$n.c" source/core/game/pvr_hud.c; then
                bad=1; echo "  bottom_dark: the rule ${m%%:*} is not where it was in pvr_hud.c"
            elif cc $n "$@" "$B/$n.c" $LM; then
                run $n
                [ $RC = 1 ] || { bad=1; echo "  bottom_dark: the copy without the rule ${m%%:*} passed or did not run"; }
            else bad=1; echo "  bottom_dark: the copy without the rule ${m%%:*} does not build ($B/$n.build.txt)"; fi
        done
        result bottom_dark $bad "$detail; the five copies without a part of the rule fail" ;;
    disc_wording|check_public_key|hwlog|hidden_table|vsh_corner|objbuild)
        # Python checks: no player-facing or public text names the disc's version number, and the app messages the
        # README and docs/MODS.md quote are the app's (tests/disc_wording_check.py); the guard's key rule refuses a
        # key in each of its dresses with LF and CR LF line ends, and git ignores and the guard refuses the start-up
        # image's files under every name (tests/check_public_key_check.py); the hardware
        # test's run comparison when the far triangles or the drawing work of a step that is not drawn were in
        # different states (tests/hwlog_check.py); the table of that work, a generated file: its form when it is there,
        # else SKIP (counted as passed), and with the player's disc image and snapshot folder it is made again from the
        # game's code and must be the same, about a minute (tests/hidden_table_check.py); corners without a finite
        # place through the text of both vertex programs (tests/vsh_corner_check.py); the store of
        # compiled objects: nothing built twice, nothing old used (tests/objbuild_check.py)
        "${SA_PYTHON:-python}" -I tests/${1}_check.py . > "$B/$1.txt" 2>&1
        RC=$?; LAST=$(tail -1 "$B/$1.txt" | tr -d '\r')
        [ $RC = 0 ] || grep FAIL "$B/$1.txt" | head -5 | sed 's/^/  /'
        result $1 $RC "$LAST" ;;
    fbvram)
        # only the chip writes video memory (source/platform/3ds/fbvram.c): the sources read for every statement that names
        # a top buffer's address or another piece of video memory, and the planted faults (tests/fbvram_check.py)
        "${SA_PYTHON:-python}" -I tests/fbvram_check.py . > "$B/$1.txt" 2>&1
        RC=$?; LAST=$(tail -1 "$B/$1.txt" | tr -d '\r')
        [ $RC = 0 ] || head -6 "$B/$1.txt"
        result $1 $RC "$LAST" ;;
    keymix)
        # the switch mixer (source/core/keymix.h, keymix.c) against stand-ins for the switches and the renderer, and the
        # extra work for the render job (extrawork.h, extrawork.c)
        cc keymix -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/keymix_check.c $LM ||
            { result $1 1 "does not build ($B/$1.build.txt)"; return; }
        run keymix; result $1 $RC "$LAST" ;;
    keymix_tool|keymix_price)
        # the tool that reads a mixed run (tools/reports/keymix.py) finds savings planted in an invented run, and the price
        # of work on another core (keymix_price); its patterns are the mixer's (the checks print the folds of the same words)
        # (the mixer's check once more under a name of its own: the check keymix may run at the same time)
        P='^pattern '; [ $1 = keymix_tool ] || P='^extra pattern '
        M=${1}_pattern
        cc $M -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/keymix_check.c $LM ||
            { result $1 1 "the mixer's check does not build ($B/$M.build.txt)"; return; }
        run $M
        "${SA_PYTHON:-python}" -I tests/${1}_check.py > "$B/$1.txt" 2>&1
        RC=$?; LAST=$(tail -1 "$B/$1.txt" | tr -d '\r' | sed "s/^$1: //")
        [ $RC = 0 ] || grep -E '\^|WRONG|!' "$B/$1.txt" | head -5 | sed 's/^/  /'
        [ -n "$(grep -m1 "$P" "$B/$M.txt")" ] &&
            [ "$(grep -m1 "$P" "$B/$M.txt" | tr -d '\r')" = "$(grep -m1 "$P" "$B/$1.txt" | tr -d '\r')" ] ||
            { RC=1; LAST="the tool's pattern is not the mixer's"; }
        result $1 $RC "$LAST" ;;
    early_pic)
        # a picture drawn before its turn (config present_early): the renderer's own functions, cut out of pvr_c3d.c,
        # bottom_c3d.c and early_pic.h, against a model of citro3d's queue, the chip, the two screens and the game's flips:
        # each script with the key at 0 to 3 shows the same pictures, and seventeen copies with one fault each must fail
        # (tests/early_pic_check.py, early_pic_check.c)
        "${SA_PYTHON:-python}" -I tests/early_pic_check.py "$CL" "$B" > "$B/$1.txt" 2>&1
        RC=$?; LAST=$(tail -1 "$B/$1.txt" | tr -d '\r')
        [ $RC = 0 ] || head -12 "$B/$1.txt"
        result $1 $RC "$LAST" ;;
    keymix_log)
        # the columns about the render jobs in a mixed run's frames.csv, which only the 3DS writes: its own lines (cut out of
        # pvr_c3d.c and main.c) write a run folder here, with and without the switches, and the report tool has to find
        # every job beside its picture; six copies with one fault each must fail
        kcut() { # SOURCE OUT PIECE...: with the planted fault, when it is in that source
            s=$1; o=$2; shift 2
            [ "$s" != "$BAD_IN" ] || set -- --replace "$OLD" "$NEW" "$@"
            "${SA_PYTHON:-python}" -I tests/cut_functions.py "source/platform/3ds/$s" "$B/keymix_log_frag/$o" "$@" >> "$B/keymix_log.cut.txt" 2>&1
        }
        klog() { # [SOURCE OLD NEW]: cut, build, write the folder and check it: 1 when the check says FAIL, 2 when it does not run
            BAD_IN=${1:-}; OLD=${2:-}; NEW=${3:-}
            cols='#define STAMP_COLS ",st_run,st_adv,st_fix,st_nrun,st_nadv,st_pf,st_ps,st_pk,st_po,st_rd,st_lvl,st_ev"'
            top='#define TOPCMD_COLS ",topcmd,topw"'
            mkdir -p "$B/keymix_log_frag" "$B/keymix_log_run"
            : > "$B/keymix_log.cut.txt"
            kcut pvr_c3d.c keymix_log_job.inc \
                --lines "static struct { u32 field, job_us, extra_us; } g_rj_notes[4];" "static u32 g_rj_note_w, g_rj_note_r;" \
                "static void rj_note(const RjJob *j) {" "void pvr_c3d_job_take(u32 *field, u32 *job_us, u32 *extra_us) {" \
                "static void rj_join(void) {" "static void rj_job_main(void *arg) {" &&
            kcut pvr_c3d.c keymix_log_post.inc --lines "    j->timed = async && g_cfg.keymix;" "    j->extra_ticks = j->job_ticks = 0;" &&
            kcut main.c keymix_log_csv.inc --lines "$cols" "$cols" --lines "$top" "$top" \
                --lines "static const char k_csv_cols[] =" "#define F_FPS60 (1u << 26)" \
                "static char *put_u(char *p, u64 v) {" "static char *put_xs(char *p, u32 v) {" &&
            kcut main.c keymix_log_head.inc \
                --lines "        if (g_cfg.keymix) { /* the switch mixer's columns, the last */" "        } else" &&
            kcut main.c keymix_log_fr.inc --lines "        u32 fr = (u32)dc_stats()->frames;" "        g_hw_frame = fr;" &&
            kcut main.c keymix_log_row.inc --lines "            if (g_cfg.keymix) {" "            }" &&
            cc keymix_log -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource -Itests -I"$B/keymix_log_frag" tests/keymix_log_check.c $LM || return 2
            for w in 2 3; do
                "$B/keymix_log.exe" "$B/keymix_log_run" $w > "$B/keymix_log.txt" 2>&1 || return 2
                "${SA_PYTHON:-python}" -I tests/keymix_log_check.py "$B/keymix_log_run" > "$B/keymix_log.txt" 2>&1 && continue
                grep -q '^keymix_log: FAIL' "$B/keymix_log.txt" && return 1
                return 2
            done
        }
        klog
        case $? in 0) bad=0 ;; 1) bad=1 ;; *) result $1 1 "does not build or run ($B/keymix_log.cut.txt, .build.txt, .txt)"; return ;; esac
        detail=$(tail -1 "$B/keymix_log.txt" | tr -d '\r' | sed 's/^keymix_log: //')
        fault() { # NAME SOURCE OLD NEW
            klog "$2" "$3" "$4"
            [ $? = 1 ] || { bad=1; echo "  keymix_log: the copy with the fault '$1' passed or does not run"; }
        }
        fault "a field too early" pvr_c3d.c "j->field = (u32)dc_stats()->frames + 1u;" "j->field = (u32)dc_stats()->frames;"
        fault "a job without a note" pvr_c3d.c "    if (g_rj.timed) rj_note(&g_rj);" "    if (g_rj.timed && g_rj.field % 64) rj_note(&g_rj);"
        fault "the next picture's kind" pvr_c3d.c "j->timed ? keymix_extra() : 0;" "j->timed ? extrawork_pattern(keymix_pictures()) : 0;"
        fault "the whole job as extra work" pvr_c3d.c "    *extra_us = g_rj_notes[g_rj_note_r++ % 4].extra_us;" \
            "    *extra_us = g_rj_notes[g_rj_note_r++ % 4].job_us;"
        fault "two columns the wrong way round" main.c "job_us, extra_us;
                pvr_c3d_job_take(&jobf, &job_us, &extra_us);" "job_us, extra_us;
                pvr_c3d_job_take(&job_us, &jobf, &extra_us);"
        fault "the switches read a picture late" main.c "p = put_xs(p, keymix_word());" "{ static u32 l; p = put_xs(p, l); l = keymix_word(); }"
        result $1 $bad "$detail; the six copies with a fault fail" ;;
    *)
        result "$1" 1 "no such check (checks: $ALL)" ;;
    esac
}

L=$B/lanes
if [ -n "$ONE" ]; then
    check "$ONE" > "$L/$ONE.part" 2>&1
    echo "$FAILS" > "$L/$ONE.fails"
    mv "$L/$ONE.part" "$L/$ONE.txt"
    exit 0
fi
rm -rf "$L"; mkdir -p "$L" || exit 1
export CLANG="$CL"
SPLIT= ; REST=
for c in ${*:-$ALL}; do
    case $c in
    ta_strips|ta_stripjob|ta_stripidx|arm_builds) SPLIT="$SPLIT $c" ;;    # they run their own parts side by side
    *) REST="$REST $c" ;;
    esac
done
lane() { [ -z "$2" ] || printf '%s\n' $2 | xargs -P "$1" -n 1 sh "tests/${0##*/}" -j "$JOBS" --one; }
{ lane 1 "$SPLIT"; lane "$JOBS" "$REST"; touch "$L/end"; } &
for c in ${*:-$ALL}; do
    while [ ! -f "$L/$c.txt" ] && [ ! -f "$L/end" ]; do sleep 0.3; done
    if [ -f "$L/$c.txt" ]; then cat "$L/$c.txt"; FAILS=$((FAILS + $(cat "$L/$c.fails")))
    else result "$c" 1 "ended without a result ($(tail -1 "$L/$c.part" 2>/dev/null))"; fi
done
wait
exit $FAILS
