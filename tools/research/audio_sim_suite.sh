#!/bin/sh
# The audio_sim cases of docs/design/sound.md ("Audio output (3DS)"), run with one build of the simulator
# and summed, so a change to audio_ctl.c can be compared with the previous one (or with itself, run by run).
#
# usage: audio_sim_suite.sh <audio_sim.exe> <play3_aica.wav> <play3_aica_index.txt> <play3_log.txt> [extra sim options]
#   (play3: the benchmark session's host replay WAV + index (SA_WAV, SA_WAV_INDEX) and its 3DS log; the extra
#    options, e.g. --recur 6, go to every run)
# Prints one line per case group: gaps / clicks (a click is a cut, not a fade) and the pitch figures.
[ $# -ge 4 ] || { sed -n '2,/^SIM=/p' "$0" | sed '$d'; exit 64; }
SIM=$1; WAV=$2; IDX=$3; LOG=$4; shift 4
X="$*"

sum() { # reads sim outputs on stdin: total gaps and clicks of the "gaps N (...), clicks M" lines
    awk '/^gaps /{g+=$2; c+=$NF} END{printf "%d gaps, %d clicks", g, c}'
}

echo "== play3, whole session (gaps/clicks; pitch; lag)"
"$SIM" "$WAV" "$IDX" "$LOG" $X | grep -E '^(gaps |pitch in full|full-speed exc|audio lag|ctl:)' | cut -c1-230

echo "== play3, seeds 1-3 with the AICA worker up to a field behind (--lag 735)"
for s in 1 2 3; do "$SIM" "$WAV" "$IDX" "$LOG" --seed $s --lag 735 $X; done | sum; echo

echo "== Emerald Coast (frames 18000-21000), constant speed: gaps+clicks at 99, 97, 95, 90%"
for c in 0.99 0.97 0.95 0.90; do
    printf "  %s: " $c
    "$SIM" "$WAV" "$IDX" "$LOG" --const $c --from 18000 --to 21000 $X | sum; echo
done

echo "== Emerald Coast, 16 random hitches of 30-60 ms in 50 s, 6 seeds x speed 99, 98, 100%"
for sp in 0.99 0.98 1.0; do
    printf "  %s: " $sp
    for seed in 1 2 3 4 5 6; do
        h=""
        i=0
        # a small LCG for the hitch placement (the same for every build of the simulator)
        r=$((seed * 7919 + 13))
        while [ $i -lt 16 ]; do
            r=$(( (r * 1103515245 + 12345) % 2147483648 ))
            f=$((18000 + 120 + r % 2760))
            r=$(( (r * 1103515245 + 12345) % 2147483648 ))
            ms=$((30 + r % 31))
            h="$h --hitch $f:$ms"
            i=$((i + 1))
        done
        "$SIM" "$WAV" "$IDX" "$LOG" --const $sp --from 18000 --to 21000 --seed $seed $h $X
    done | sum
    echo
done

echo "== Emerald Coast, a hitch every 2, 3, 5 or 10 s of 30-70 ms at 96-100% (100 cases)"
tot=""
for sp in 0.96 0.97 0.98 0.99 1.0; do
    for per in 2 3 5 10; do
        for ms in 30 40 50 60 70; do
            h=""
            f=$((18000 + 90))
            step=$((per * 60))
            while [ $f -lt 21000 ]; do h="$h --hitch $f:$ms"; f=$((f + step)); done
            # at most 16 hitches per run (the simulator's limit): the first 16
            h=$(echo $h | awk '{n=0; for(i=1;i<=NF;i+=2){ if(n++<16) printf "%s %s ", $i, $(i+1)}}')
            "$SIM" "$WAV" "$IDX" "$LOG" --const $sp --from 18000 --to 21000 $h $X
        done
    done
done | sum
echo
echo "== a 40 ms hitch every 2 s at 99%, a 60 ms hitch every 3 s at full speed (gaps+clicks)"
h=""; f=18090; while [ $f -lt 21000 ]; do h="$h --hitch $f:40"; f=$((f + 120)); done
h=$(echo $h | awk '{n=0; for(i=1;i<=NF;i+=2){ if(n++<16) printf "%s %s ", $i, $(i+1)}}')
printf "  40 ms / 2 s / 99%%: "; "$SIM" "$WAV" "$IDX" "$LOG" --const 0.99 --from 18000 --to 21000 $h $X | sum; echo
h=""; f=18090; while [ $f -lt 21000 ]; do h="$h --hitch $f:60"; f=$((f + 180)); done
h=$(echo $h | awk '{n=0; for(i=1;i<=NF;i+=2){ if(n++<16) printf "%s %s ", $i, $(i+1)}}')
printf "  60 ms / 3 s / 100%%: "; "$SIM" "$WAV" "$IDX" "$LOG" --const 1.0 --from 18000 --to 21000 $h $X | sum; echo
