#!/bin/bash
# Make the generated set the apps need, from your disc and RAM snapshot. tools/setup.sh runs it; docs/BUILDING.md,
# part 2, "What make_set.sh runs", says what each step does.
#
# usage: tools/make_set.sh [--quick | --chains FILE] [--force | --redo STEP] [--stop-after STEP]
#
#   --chains FILE     the warp bot's chains (default tools/recomp/chains.txt: every stage, boss, field and
#                     sub-game of the six stories; 1 to 2 hours of tracing)
#   --quick           tools/recomp/chains-quick.txt instead: three short chains, a first playable set in about an
#                     hour in all. Run again later without --quick: the finished steps are kept and the new
#                     traces are added
#   --force           redo every step
#   --redo STEP       redo STEP and every step after it
#   --stop-after STEP stop after STEP
#
# The steps, each skipped when its output is there and its inputs have not changed (for a step that makes something from the
# traces: the generator itself too, with the modules and the source files that it reads):
#   runner    the PC runner without generated code (build/host/sarecomp-host.exe)
#   boot      two traces of the interpreter: the boot with START pressed now and then (build/trace/start40.satb,
#             plus the sound driver's words and a sound-RAM dump) and the attract demos (build/trace/attract.satb)
#   warp      the warp bot plays every chain (tools/recomp/covrun.py, two at a time, in build/cov); each chain's
#             trace becomes build/trace/warp_<name>.satb with a row in build/trace/manifest.csv
#   static    static discovery of every program file on the disc (build/trace/static_*.satb)
#   generate  the fast set: source/recomp_fast/recomp_*.c
#   arm7      the sound driver compiled: source/recomp/arm7_static.inc
#   hidden    the table of the drawing work that a step nobody sees leaves out: source/recomp/hidden_table.inc
#   links     the fast set's runner (build/host-fast/sarecomp-host.exe) checks the direct links; targets that do
#             not verify go into build/nolink_fast.txt and the set is generated again without them
#   whole     the routines that run in one piece, beside the set: source/recomp_fast/recomp_whole*
#
# Settings come from tools/local.env (SA_GDI, SA_CONTENT, CLANG; tools/localenv.sh). PYTHON names the python
# (default python). At most two emulators run at once. Everything this writes is made from the game: it stays
# out of git (build/ and source/recomp_fast/ are ignored). Logs: build/make_set/<step>/.
set -u
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
. "$REPO/tools/localenv.sh"
PY=${PYTHON:-python}
STEPS="runner boot warp static generate arm7 hidden links whole"
CHAINS=tools/recomp/chains.txt
FORCE=0
REDO=""
STOP=""
while [ $# -gt 0 ]; do
  case "$1" in
    --chains) CHAINS="${2:?--chains needs a file}"; shift 2 ;;
    --quick) CHAINS=tools/recomp/chains-quick.txt; shift ;;
    --force) FORCE=1; shift ;;
    --redo) REDO="${2:?--redo needs a step}"; shift 2 ;;
    --stop-after) STOP="${2:?--stop-after needs a step}"; shift 2 ;;
    -h|--help) sed -n '2,/^set -u/p' "$0" | sed '$d'; exit 0 ;;
    *) echo "make_set.sh: unknown argument $1 (--help lists the options)" >&2; exit 1 ;;
  esac
done
for s in $REDO $STOP; do
  case " $STEPS " in *" $s "*) ;; *) echo "make_set.sh: no step '$s' (steps: $STEPS)" >&2; exit 1 ;; esac
done
[ -f "$CHAINS" ] || { echo "make_set.sh: no chains file $CHAINS" >&2; exit 1; }
CHAINS=$(cd "$(dirname "$CHAINS")" && pwd)/$(basename "$CHAINS")

sa_content
[ -n "$CONTENT" ] || sa_require SA_CONTENT "the folder with the RAM snapshot postpal-main-ram.bin"
[ -n "${SA_GDI:-}" ] || sa_require SA_GDI "your disc image, the .gdi file"
[ -f "$CONTENT/postpal-main-ram.bin" ] || { echo "make_set.sh: no postpal-main-ram.bin in $CONTENT (SA_CONTENT)" >&2; exit 2; }
[ -f "$CONTENT/boot.bin" ] || { echo "make_set.sh: no boot.bin in $CONTENT (SA_CONTENT): static discovery needs it" >&2; exit 2; }
[ -f "$SA_GDI" ] || { echo "make_set.sh: no disc image $SA_GDI (SA_GDI)" >&2; exit 2; }
C=$(cygpath -m "$CONTENT")
G=$(cygpath -m "$SA_GDI")
"$PY" -c 'import sys; sys.exit(sys.version_info < (3, 8))' 2>/dev/null ||
  { echo "make_set.sh: '$PY' is not a working Python 3 (set PYTHON)" >&2; exit 2; }

W=build/make_set
TR=build/trace
EXE=build/host/sarecomp-host.exe
FEXE=build/host-fast/sarecomp-host.exe
mkdir -p "$W" "$TR"
T0=$(date +%s)

say() { echo "[$(date +%H:%M)] $*"; }
die() { echo "make_set.sh: $*" >&2; echo "make_set.sh: stopped; run it again to resume from this step." >&2; exit 1; }
mins() { echo "$(( ($(date +%s) - $1 + 30) / 60 )) min"; }
# redo STEP: true when STEP must run again whatever its outputs say
redo() {
  [ "$FORCE" = 1 ] && return 0
  [ -n "$REDO" ] || return 1
  local s
  for s in $STEPS; do
    [ "$s" = "$REDO" ] && return 0   # REDO comes first: every later step redoes
    [ "$s" = "$1" ] && return 1
  done
  return 1
}
# sig FILE...: the names, sizes and times of the inputs; a step whose saved sig differs runs again
sig() { local f; for f in "$@"; do [ -e "$f" ] && stat -c '%n %s %Y' "$f"; done; }
# made FILE...: the names and the contents of the tools: a look at another git branch and back changes their times alone
made() { local f; for f in "$@"; do [ -e "$f" ] && echo "$f $(sha256sum < "$f")"; done; }
# What the generators are made of: the scanner that finds the code, and the recompiler. A new module or a new source file that
# one of them reads belongs here (tests/build_scripts_check.py follows the imports and the file names, and compares).
SCAN=(tools/recomp/sh4static.py tools/disc/{gdls,prs}.py source/core/sh4_optable.h)
SETGEN=(tools/recomp/{sh4recomp,sh4gen_v2,sh4gen_thr,sh4gen_func}.py source/core/{sh4_ops,sh4_optable}.h source/core/idle_skip.c
        source/core/fast/fast_sync.def)
fresh() { [ -f "$W/$1.sig" ] && [ "$(cat "$W/$1.sig")" = "$2" ]; }   # fresh STEP SIG
stopping() { [ "$STOP" = "$1" ] && { say "stopped after $1, as asked ($(mins "$T0") in all)"; exit 0; }; }
# the runner's lines for a game that went where the 3DS would end it (as in tools/gates.sh, which says more): the PC runner
# goes on after that and ends with 0, but its trace holds nothing more of the game
GONE_LINES='^cpu: frame [0-9]*: lost: \|^cpu: lost fields [1-9]\|^cpu: lost fields 0, .* RAM [1-9]\|^mem: frame [0-9]*: a guest store reached the pad'
# run_emu DIR FIELDS VAR=VALUE...: the runner in its own folder DIR (it writes build/host/ there); rc.txt: its exit code, or
# more than that when the game was lost
run_emu() {
  local d=$1 n=$2; shift 2
  rm -rf "$d"; mkdir -p "$d/build/host"
  (cd "$d" && env "$@" "$REPO/$RUN_EXE" "$C" "$G" "$n" > log.txt 2>&1; rc=$?; gone=$(grep -am1 "$GONE_LINES" log.txt | tr -d '\r')
   echo "$rc${gone:+, but the game was lost ($gone)}" > rc.txt)
}
abs() { cygpath -m "$REPO/$1"; }

# ---------------------------------------------------------------- runner
step_runner() {
  if [ -f "$EXE" ] && ! redo runner; then say "runner: $EXE is there"; return; fi
  say "runner: building the PC runner (a minute or two)"
  local t=$(date +%s)
  tools/run_host.sh --build-only > "$W/runner.log" 2>&1 || { tail -20 "$W/runner.log"; die "runner: the build failed (log $W/runner.log)"; }
  [ -f "$EXE" ] || die "runner: no $EXE after the build (log $W/runner.log)"
  say "runner: done in $(mins $t)"
}

# ---------------------------------------------------------------- boot
step_boot() {
  if [ -f "$TR/start40.satb" ] && [ -f "$TR/attract.satb" ] && [ -f "$W/aram.bin" ] && [ -f "$TR/arm7_pcs.txt" ] &&
     ! redo boot; then say "boot: the boot traces are there"; return; fi
  say "boot: tracing the boot (9,000 fields) and the attract demos (78,000 fields) side by side (15 to 30 minutes)"
  local t=$(date +%s)
  rm -f "$TR/start40.satb" "$TR/attract.satb" "$TR/arm7_pcs.txt" "$W/aram.bin"
  RUN_EXE=$EXE run_emu "$W/boot_start40" 9000 SA_NO_RENDER=1 SA_NO_RECOMP=1 SA_PRESS_START40=1 \
    SA_TRACE_BLOCKS="$(abs "$W/start40.satb.part")" SA_ARM7_READS=1 SA_ARM7_PCS="$(abs "$W/arm7_pcs.part")" \
    SA_RAM_DUMP=9000 &
  local p1=$!
  RUN_EXE=$EXE run_emu "$W/boot_attract" 78000 SA_NO_RENDER=1 SA_NO_RECOMP=1 \
    SA_TRACE_BLOCKS="$(abs "$W/attract.satb.part")" &
  local p2=$!
  trap "kill $p1 $p2 2>/dev/null" EXIT
  wait $p1; wait $p2
  trap - EXIT
  local d
  for d in boot_start40 boot_attract; do
    [ "$(cat "$W/$d/rc.txt" 2>/dev/null)" = 0 ] ||
      { tail -5 "$W/$d/log.txt"; die "boot: the runner of $d stopped with exit $(cat "$W/$d/rc.txt" 2>/dev/null) (log $W/$d/log.txt)"; }
  done
  [ -s "$W/start40.satb.part" ] && [ -s "$W/attract.satb.part" ] && [ -s "$W/arm7_pcs.part" ] &&
    [ -s "$W/boot_start40/build/host/aram.bin" ] || die "boot: a trace or the sound-RAM dump is missing (logs $W/boot_*)"
  mv "$W/boot_start40/build/host/aram.bin" "$W/aram.bin"
  mv "$W/arm7_pcs.part" "$TR/arm7_pcs.txt"
  mv "$W/start40.satb.part" "$TR/start40.satb"
  mv "$W/attract.satb.part" "$TR/attract.satb"
  say "boot: done in $(mins $t)"
}

# ---------------------------------------------------------------- warp
chain_names() { sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$CHAINS" | cut -d'|' -f1 | tr -d ' \r'; }
step_warp() {
  local names n=0 fr=0 name d
  names=$(chain_names)
  [ -n "$names" ] || die "warp: no chain in $CHAINS"
  for name in $names; do
    d=build/cov/${name}_trace
    # --redo warp runs every chain again; otherwise only a chain that ended badly runs again
    # (covrun.py itself runs again a chain that was stopped)
    if redo warp || { [ -f "$d/done.txt" ] && ! { grep -q '^exit 0,' "$d/done.txt" && [ -s "$d/trace.satb" ]; }; }; then
      rm -rf "$d"
    fi
  done
  for name in $names; do [ -f "build/cov/${name}_trace/done.txt" ] && fr=$((fr + 1)); n=$((n + 1)); done
  if [ $fr -lt $n ]; then
    case "$(basename "$CHAINS")" in
      chains-quick.txt) say "warp: the warp bot plays $((n - fr)) of $n chains, two at a time (5 to 15 minutes)" ;;
      chains.txt) say "warp: the warp bot plays $((n - fr)) of $n chains, two at a time (1 to 2 hours for all $n;" \
                      "stop it any time, a rerun goes on with the chains not finished)" ;;
      *) say "warp: the warp bot plays $((n - fr)) of $n chains, two at a time (2 to 5 minutes per 10,000 bot frames of a chain)" ;;
    esac
    local t=$(date +%s)
    "$PY" -I tools/recomp/covrun.py matrix --exe "$(abs "$EXE")" --runs build/cov --chains "$(cygpath -m "$CHAINS")" \
      --kind trace --jobs 2 --content "$C" --gdi "$G"
    case $? in 0|3) ;; *) die "warp: tools/recomp/covrun.py stopped" ;; esac    # 3: some chains ended badly, named below
    say "warp: the chains ran in $(mins $t)"
  else
    say "warp: all $n chains of $(basename "$CHAINS") are finished"
  fi
  local ok=0 bad=""
  for name in $names; do
    d=build/cov/${name}_trace
    if grep -q '^exit 0,' "$d/done.txt" 2>/dev/null && [ -s "$d/trace.satb" ]; then
      if ! cmp -s "$d/trace.satb" "$TR/warp_$name.satb"; then
        cp "$d/trace.satb" "$TR/warp_$name.part" && mv "$TR/warp_$name.part" "$TR/warp_$name.satb"
      fi
      ok=$((ok + 1))
    else
      bad="$bad $name"
    fi
  done
  [ -z "$bad" ] || echo "warp: WARNING: these chains left no trace, or the game was lost in them (see build/cov/<name>_trace/done.txt, err.txt and log.txt;" \
                        "a rerun of make_set.sh tries them again):$bad" >&2
  [ $ok -gt 0 ] || die "warp: no chain finished"
  local s; s=$(made tools/recomp/satbtool.py; sig "$TR"/warp_*.satb "$TR/start40.satb" "$TR/attract.satb")
  if ! fresh warp "$s" || [ ! -f "$TR/manifest.csv" ]; then
    "$PY" -I tools/recomp/satbtool.py manifest "$TR/manifest.csv" "$TR"/warp_*.satb \
      --base "$TR/start40.satb" "$TR/attract.satb" > "$W/manifest.log" || die "warp: satbtool.py manifest failed"
    echo "$s" > "$W/warp.sig"
  fi
  "$PY" -I tools/recomp/covrun.py report --runs build/cov --chains "$(cygpath -m "$CHAINS")" \
    --base "$TR/start40.satb" "$TR/attract.satb" --csv-targets "$W/targets.csv" 2>/dev/null |
    sed 's/^/warp: /' || true
  say "warp: $ok warp-bot traces in $TR (per target: $W/targets.csv)"
}

# ---------------------------------------------------------------- static
step_static() {
  local s; s=$(made "${SCAN[@]}"; sig "$TR/start40.satb" "$TR/attract.satb" "$TR"/warp_*.satb)
  if ls "$TR"/static_*.satb > /dev/null 2>&1 && grep -q ',static,' "$TR/manifest.csv" 2>/dev/null &&
     fresh static "$s" && ! redo static; then say "static: the static traces are there"; return; fi
  say "static: static discovery of the disc's program files (a minute or two)"
  local t=$(date +%s)
  "$PY" -I tools/recomp/sh4static.py run --gdi "$G" --content "$C" --work build/static-work --out "$TR" \
    --traces "$TR/start40.satb" "$TR/attract.satb" "$TR"/warp_*.satb --manifest "$TR/manifest.csv" \
    > "$W/static.log" 2>&1 || { tail -20 "$W/static.log"; die "static: tools/recomp/sh4static.py failed (log $W/static.log)"; }
  ls "$TR"/static_*.satb > /dev/null 2>&1 || die "static: no static_*.satb written (log $W/static.log)"
  echo "$s" > "$W/static.sig"
  say "static: done in $(mins $t)"
}

# ---------------------------------------------------------------- generate
GEN_ARGS=(--min-count 1 --v2 --hot-min 40000 --fpu-spec-min 2000 --budget-kb 45000
          --untimed --sync-def source/core/fast/fast_sync.def --slices --links --tskip --clinks)
step_generate() {
  local traces=("$TR/start40.satb" "$TR/attract.satb" "$TR"/warp_*.satb "$TR"/static_*.satb) extra=()
  [ -s build/nolink_fast.txt ] && extra=(--nolink build/nolink_fast.txt)
  local s; s=$(made "${SETGEN[@]}"; sig "${traces[@]}" "$TR/manifest.csv" build/nolink_fast.txt; echo "${GEN_ARGS[*]} ${extra[*]}")
  if [ -f source/recomp_fast/recomp_table.c ] && fresh generate "$s" && ! redo generate; then
    say "generate: source/recomp_fast is up to date"; return
  fi
  say "generate: the recompiler writes the fast set into source/recomp_fast (a few minutes)"
  local t=$(date +%s)
  rm -f "$W/generate.sig" "$W/links.sig"
  # plain python: the recompiler imports its sibling modules, which python -I does not allow
  "$PY" tools/recomp/sh4recomp.py "${traces[@]}" "${GEN_ARGS[@]}" "${extra[@]}" --manifest "$TR/manifest.csv" \
    --report-dir build/regen-fast.report --out source/recomp_fast > "$W/generate.log" 2>&1 ||
    { tail -20 "$W/generate.log"; die "generate: tools/recomp/sh4recomp.py failed (log $W/generate.log)"; }
  [ -f source/recomp_fast/recomp_table.c ] || die "generate: no source/recomp_fast/recomp_table.c (log $W/generate.log)"
  echo "$s" > "$W/generate.sig"
  grep -m1 '^estimate:' "$W/generate.log" | sed 's/^/generate: /'
  say "generate: $(ls source/recomp_fast/recomp_*.c | wc -l) files in $(mins $t)"
}

# ---------------------------------------------------------------- arm7
step_arm7() {
  local s; s=$(made tools/recomp/arm7gen.py; sig "$W/aram.bin" "$TR/arm7_pcs.txt")
  if [ -f source/recomp/arm7_static.inc ] && fresh arm7 "$s" && ! redo arm7; then
    say "arm7: source/recomp/arm7_static.inc is up to date"; return
  fi
  say "arm7: compiling the sound driver's code (seconds)"
  "$PY" -I tools/recomp/arm7gen.py "$W/aram.bin" "$TR/arm7_pcs.txt" --out source/recomp/arm7_static.inc ||
    die "arm7: tools/recomp/arm7gen.py failed"
  echo "$s" > "$W/arm7.sig"
}

# ---------------------------------------------------------------- hidden
step_hidden() {
  local t=$(date +%s) s
  s=$(sig "$SA_GDI" "$CONTENT/postpal-main-ram.bin" "$CONTENT/boot.bin"; made tools/recomp/{hiddentab,hiddenread,sh4live}.py "${SCAN[@]}" \
      source/core/natives/hidden_table.h)
  if [ -f source/recomp/hidden_table.inc ] && fresh hidden "$s" && ! redo hidden; then
    say "hidden: source/recomp/hidden_table.inc is up to date"; return
  fi
  say "hidden: reading the drawing work of every program on the disc (a minute or two)"
  if ! "$PY" -I tools/recomp/hiddentab.py make --gdi "$G" --content "$C" --work build/hidden > "$W/hidden.log" 2>&1; then
    # the apps build and run without it, a little slower (a release needs it: build.sh --release)
    tail -20 "$W/hidden.log"
    say "hidden: WARNING: tools/recomp/hiddentab.py failed (log $W/hidden.log): going on without the table; hidden_draw stays off"
    return 0
  fi
  echo "$s" > "$W/hidden.sig"
  say "hidden: done in $(mins $t)"
}

# ---------------------------------------------------------------- links
build_fast_runner() {
  say "links: building the runner of the fast set (3 to 10 minutes)"
  local t=$(date +%s)
  RECOMP_DIR=source/recomp_fast tools/run_host.sh --build-only > "$W/runner-fast.log" 2>&1 ||
    { tail -20 "$W/runner-fast.log"; die "links: the build of the fast set's runner failed (log $W/runner-fast.log)"; }
  say "links: runner built in $(mins $t)"
}
step_links() {
  local s; s=$(sig source/recomp_fast/recomp_table.c source/recomp/arm7_static.inc)
  if fresh links "$s" && [ -f "$FEXE" ] && ! redo links; then say "links: checked already"; return; fi
  local round
  for round in 1 2 3; do
    [ -f "$FEXE" ] && [ "$FEXE" -nt source/recomp_fast/recomp_table.c ] &&
      [ "$FEXE" -nt source/recomp/arm7_static.inc ] || build_fast_runner
    say "links: a 600-field run checks the direct links (a minute or two)"
    local list; list=$(abs "$W/links/nolink.txt")
    RUN_EXE=$FEXE run_emu "$W/links" 600 SA_NO_RENDER=1 SA_PRESS_START40=1 SA_LINKS_LIST="$list"
    [ "$(cat "$W/links/rc.txt")" = 0 ] || { tail -5 "$W/links/log.txt"; die "links: the run stopped with exit $(cat "$W/links/rc.txt") (log $W/links/log.txt)"; }
    if grep -q 'targets verified and watched' "$W/links/log.txt"; then
      grep -m1 'targets verified and watched' "$W/links/log.txt" | sed 's/^\(links: \)*/links: /'
      s=$(sig source/recomp_fast/recomp_table.c source/recomp/arm7_static.inc)
      echo "$s" > "$W/links.sig"
      return
    fi
    grep -q 'do not verify' "$W/links/log.txt" || die "links: the run printed no links line (log $W/links/log.txt)"
    grep -m1 'do not verify' "$W/links/log.txt" | sed 's/^\(links: \)*/links: /'
    [ -s "$W/links/nolink.txt" ] || die "links: targets do not verify but none was listed (log $W/links/log.txt)"
    # the runner lists a target at every failed check (thousands of times in 600 fields): one line per PC
    local before=0
    [ -f build/nolink_fast.txt ] && before=$(wc -l < build/nolink_fast.txt)
    cat build/nolink_fast.txt "$W/links/nolink.txt" 2>/dev/null | awk '!seen[$1]++' > "$W/nolink.new"
    mv "$W/nolink.new" build/nolink_fast.txt
    [ "$(wc -l < build/nolink_fast.txt)" -gt "$before" ] ||
      die "links: the targets that do not verify are all in build/nolink_fast.txt already (log $W/links/log.txt)"
    say "links: $(( $(wc -l < build/nolink_fast.txt) - before )) targets go into build/nolink_fast.txt; generating the set again"
    step_generate
  done
  die "links: the links still do not verify after three rounds (the set works, with links off: you may build the app)"
}

# ---------------------------------------------------------------- whole
step_whole() {
  local s
  s=$(sig source/recomp_fast/recomp_table.c "$CONTENT/postpal-main-ram.bin"
      made tools/recomp/sh4gen_whole.py "${SETGEN[@]}" tools/recomp/whole_{functions,natives}.txt)
  if [ -f source/recomp_fast/recomp_whole.c ] && fresh whole "$s" && ! redo whole; then
    say "whole: source/recomp_fast/recomp_whole.c is up to date"; return
  fi
  say "whole: the routines that run in one piece (under a minute)"
  # plain python: it imports its sibling modules
  "$PY" tools/recomp/sh4recomp.py --whole tools/recomp/whole_functions.txt --out source/recomp_fast \
    --image "$C/postpal-main-ram.bin" > "$W/whole.log" 2>&1 ||
    { tail -20 "$W/whole.log"; die "whole: tools/recomp/sh4gen_whole.py failed (log $W/whole.log)"; }
  echo "$s" > "$W/whole.sig"
  grep '^whole: ' "$W/whole.log"
}

say "make_set: chains $(basename "$CHAINS"), snapshot $C, disc $G"
for st in $STEPS; do
  "step_$st"
  stopping "$st"
done
NEXT=" Next: ./build.sh -j2 and tools/packaging/build_cia.sh (docs/BUILDING.md, part 2)"
[ -z "${SA_SETUP:-}" ] || NEXT=   # tools/setup.sh runs this and goes on by itself
say "make_set: the generated set is ready ($(mins "$T0") in all).$NEXT"
