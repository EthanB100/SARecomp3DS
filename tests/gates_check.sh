#!/usr/bin/env bash
# The scripts that judge the runner (tools/gates.sh, tools/yardstick.sh) see a game that is lost: the PC runner goes on after
# it, prints a line and ends with exit code 0, both engines alike. Until 0.5.1 no gate read those lines, and "0 of 3 targets
# run, 0 failed (the run ended first)" counted as a bot that ran.
#
#   tests/gates_check.sh WORK          (tests/run.sh gates_crash)
#
# The scripts themselves on a made-up runner that prints in no time what the real one prints: right, they say OK; with each
# FAULT below they must fail, also when it is in one engine's run only. Copies of the scripts with a part of the check taken
# out must be noticed by the same runs. And three things are read in the source: the runner still prints the lines that the
# scripts look for, a gate's OK and the start of the runner stand in one place each, and every gate that sends the warp bot
# asks bot_done. Needs bash and cygpath, no game file. Last line: "gates_crash: ..."; exit 0 when all is right.
cd "$(dirname "$0")/.." || exit 2
R=$PWD
W=${1:?a work folder}
rm -rf "$W" && mkdir -p "$W/content" && W=$(cd "$W" && pwd) || exit 2
: > "$W/disc.gdi"
for v in $(compgen -e); do case $v in SA_*|GATE*|G5600*|WARP_SCRIPT*|FAST_REF_EXE) unset "$v" ;; esac; done
export CONTENT=$W/content GDI=$W/disc.gdi G5600_LAST="state 5599 made up"
bad=0
say() { echo "  gates_crash: $*"; bad=$((bad + 1)); }

cat > "$W/runner" <<'RUNNER'
#!/usr/bin/env bash
# FAULT: lost, lost-interp (the interpreter's run only), late (illegal instructions, but no whole field), pad, total (the line
#        of the totals has another wording), ended, less (a target short), silent (no summary), count (no warp), exit
n=$3 blocks=4321 t=0
echo "statelog: hash 3"
[ -z "$SA_NO_RECOMP" ] || blocks=0
[ -z "$SA_WARP" ] || { t=${SA_WARP//[!;]/}; t=$((${#t} + 1)); }
[ "$t" = 0 ] || n=40
[ -z "$SA_STATELOG" ] || awk -v n="$n" 'BEGIN { for (i = 0; i < n; i++) print "state " i " made up" }'
card="vmu: end a1 hash 0000AAAA" ck=21 pk=18 ar=4
[ "$FAULT" != count ] || { ck=11 pk=3 ar=0; }
[ -z "$SA_FAST" ] || { ck=12 pk=9 ar=6; }
if [ -n "$SA_FRAMELOG" ]; then
    { echo "engine: fast made up"; echo "video: mode 60"; echo "vmu: a1 fresh"; echo "ck $ck $pk $ar"
      for ((i = 1; i <= ck; i++)); do echo "hash: ${i}00 0000BBBB"; done
      for ((i = 1; i <= pk; i++)); do echo "poke: frame ${i}00 made:up"; done
      for ((i = 1; i <= ar; i++)); do echo "warp: frame ${i}00 req $i arrived level 1"; done; } > log.txt
fi
if [ -n "$SA_REPLAY" ]; then
    while read -r x a b c; do [ "$x" != ck ] || { ck=$a pk=$b ar=$c; break; }; done < "$SA_REPLAY"
    echo "replay: a fast build's recording"
    echo "video: mode 60"
    echo "replay: OK, $ck of $ck checkpoints match, $pk pokes (0 bad), $ar arrivals (0 bad) [$ck hash lines]"
    [ -z "$SA_WARP_SHADOW" ] || echo "shadow: OK, 42 lines identical (0 after the end not reached)"
fi
if [ -n "$SA_PAIRS_FORGE" ]; then
    echo "pairs forge: 27 passes at 18 places of the game, 0 wrong, 1 no measure; 8379 pairs"
    echo "pairs forge: planted faults, found in case: 28: 2"
    echo "pairs forge: OK"
fi
if [ "$t" != 0 ]; then
    case $FAULT in
    ended) echo "warpbot: summary: 0 of $t targets run, 0 failed (the run ended first)" ;;
    less) echo "warpbot: summary: $((t - 1)) of $t targets run, 0 failed" ;;
    silent) ;;
    *) echo "warpbot: summary: $t of $t targets run, 0 failed" ;;
    esac
fi
echo "$card"
lost=0 ill=0 what="lost fields"
[ "$FAULT" != lost-interp ] || [ -z "$SA_NO_RECOMP" ] || FAULT=lost
case $FAULT in
lost) lost=352 ill=409715; echo "cpu: frame 4418: lost: 523 illegal instructions outside main RAM in this field (pc 000005D4 pr 8C0986FA)" ;;
late) ill=7 ;;
pad) echo "mem: frame 3000: a guest store reached the pad after RAM (byte 4); the 3DS would end its run (end reason guard)" ;;
total) what="fields that were lost" ;;
esac
echo "cpu: $what $lost, illegal instructions outside main RAM $ill"
echo "run: 0.01 s, recomp blocks $blocks, 0.0% of insns, block runs 0, verifies 0, rejects 0"
[ "$FAULT" != exit ] || exit 1
RUNNER
chmod +x "$W/runner"

# judge SCRIPT GATE FAULT OK|FAIL: does the script (gates.sh, yardstick.sh or a copy) say that? If not, why, to $W/wrongN.txt.
# Two at a time; `judged` waits for them
n=0
judge() {
    n=$((n + 1))
    while [ "$(jobs -rp | wc -l)" -ge 2 ]; do wait -n; done
    judge1 $n "$@" &
}
judge1() {
    local out=$W/run$1 s=$2 g=$3 want=$5 got line
    if [ "$g" = yardstick ]; then FAULT=$4 bash "$s" --exe "$W/runner" --out "$out" > "$out.txt" 2>&1
    else FAULT=$4 bash "$s" --exe "$W/runner" --out "$out" --si "$W/none" "$g" > "$out.txt" 2>&1; fi
    got=$?
    [ "$g $got" != "g5600 2" ] || got=0 # (without the maintainer's reference lines its OK ends with 2)
    line=$(grep -m1 "^OK   $g: \|^FAIL $g:\|^$g: OK: \|^$g: FAIL:" "$out.txt")
    rm -rf "$out"
    case $want-$got-$line in OK-0-"OK "*|OK-0-"$g: OK"*) return ;; FAIL-0-*) ;; FAIL-*-"FAIL "*|FAIL-*-"$g: FAIL"*) return ;; esac
    echo "$g with the fault '$4': wanted $want, exit $got: $(echo "${line:-$(tail -1 "$out.txt")}" | cut -c1-200)" > "$W/wrong$1.txt"
}
judged() { # WHAT: the wrong ones, told
    local f
    wait
    for f in "$W"/wrong*.txt; do [ -f "$f" ] && { say "$1$(cat "$f")"; rm -f "$f"; }; done
}

c=0
while read -r g faults; do
    s=tools/gates.sh
    [ $g != yardstick ] || s=tools/yardstick.sh
    judge $s $g none OK
    for f in $faults; do c=$((c + 1)); judge $s $g $f FAIL; done
done <<'CASES'
pairs-forge lost late pad total less silent
g5600 lost-interp
bot ended exit
warp-script count
yardstick lost-interp late pad total ended
CASES
judged

# copies with a part of the check taken out say OK to the fault that it is for: SCRIPT|sed|GATE FAULT
k=0
while IFS='|' read -r s x g; do
    k=$((k + 1))
    sed -e "$x" "tools/$s.sh" > "$W/x.sh"
    if cmp -s "$W/x.sh" "tools/$s.sh"; then say "part $k is not in $s.sh any more ($x)"; continue; fi
    # (the copy stands elsewhere: its folder is this one's)
    sed -e "s|^REPO=.*|REPO='$R'|" -e "s|^cd \"\$(dirname .*|cd '$R'|" "$W/x.sh" > "$W/copy$k.sh"
    judge "$W/copy$k.sh" $g OK
done <<'PARTS'
gates|s/\^cpu: frame \[0-9\]\*: lost: ..^cpu: lost fields \[1-9\]..//; s/gone="no line 'cpu: lost fields' at its end"/:/|pairs-forge lost
gates|s/..^cpu: lost fields 0, \.\* RAM \[1-9\]//|pairs-forge late
gates|s/..^mem: frame \[0-9\]\*: a guest store reached the pad//|pairs-forge pad
gates|s/gone="no line 'cpu: lost fields' at its end"/:/|pairs-forge total
gates|s/if \[ -n "$GONE" \]; then fail/if false; then fail/|pairs-forge lost
gates|s/ targets run, 0 failed$'; }/ targets run, 0 failed'; }/; s/summary: \\(\[1-9\]\[0-9\]\*\\) of \\1 targets/summary: .* of .* targets/|pairs-forge ended
gates|s/summary: \\(\[1-9\]\[0-9\]\*\\) of \\1 targets/summary: .* of .* targets/|pairs-forge less
gates|s/case $l in "$WARP_SCRIPT_REPLAY \["\*) ;;/case $l in "replay: OK"*) ;;/|warp-script count
yardstick|s/^    \[ -z "$gone" \]/    true/|yardstick lost
yardstick|s/..^mem: frame \[0-9\]\*: a guest store reached the pad//|yardstick pad
yardstick|s/ targets run, 0 failed$'/ targets run, 0 failed'/; s/summary: \\(\[1-9\]\[0-9\]\*\\) of \\1 targets/summary: .* of .* targets/|yardstick ended
PARTS
judged "a copy without a part of the check: "

# what the scripts look for is what the runner prints
M=source/platform/host/main.c
for x in '"cpu: frame %d: lost: %u illegal' '"cpu: lost fields %u, illegal instructions outside main RAM %u\n", cpu_lost_fields(), g_illegal_out);' \
    '"mem: frame %d: a guest store reached the pad' '"run: %.2f s, recomp blocks %u'; do
    grep -qF "$x" $M || say "$M does not print $x any more: change GONE_LINES in tools/gates.sh and tools/yardstick.sh with it"
done
grep -qF '"warpbot: summary: %d of %d targets run, %d failed%s\n"' source/platform/host/warpbot.c || say "warpbot.c: another summary: change bot_done"
[ "$(grep '^GONE_LINES=' tools/gates.sh)" = "$(grep '^GONE_LINES=' tools/yardstick.sh)" ] || say "gates.sh and yardstick.sh look for other lines"
b=$(grep '"\$GDI_W"' tools/gates.sh | grep -vc 'hiddentab\.py') # (that tool reads the disc)
[ "$b" = 1 ] || say "gates.sh starts the runner in $b places, not in run1 alone"
[ "$(grep -c 'echo "OK ' tools/gates.sh)" = 1 ] || say "gates.sh says OK in $(grep -c 'echo "OK ' tools/gates.sh) places, not in ok() alone"
b=$(awk '/^gate_[a-z0-9_]*\(\)/ { g = $1; bot = 0 } g && /SA_WARP=/ { w[g] = 1 } /bot_done / { d[g] = 1 }
    END { for (g in w) { c++; if (!(g in d)) m = m " " g } print c + 0 m }' tools/gates.sh)
case $b in *" "*|0) say "gates that send the warp bot and do not ask bot_done: $b" ;; esac
[ $bad != 0 ] || rm -rf "$W"
echo "gates_crash: $c lost games of a made-up runner in five gates, $k copies without a part of the check, $b gates with the warp bot; $bad wrong"
[ $bad = 0 ]
