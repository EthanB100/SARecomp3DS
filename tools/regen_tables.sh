#!/bin/bash
# Regenerate the recompiled SH-4 blocks (source/recomp's recomp_*.c) from every
# trace in build/trace, as the installed tables were made (docs/design/threaded-tier.md,
# "The whole game: every trace"; docs/BUILDING.md, "From the disc to a generated set").
#
# usage: tools/regen_tables.sh [--out DIR] [--install TREE] [--trace DIR] [--cov DIR]
#                              [--budget-kb N] [--hot-min N] [--fpu-spec-min N] [--holdout]
#                              [--funcs FILE | --no-funcs] [--untimed [--slices [--links [--tskip] [--nolink FILE]]]
#                              [--tier-rules FILE]]
#
#   inputs  base traces      TRACE/{boot_ss,start40_5600,start40_9000b,play1,play3,attract}.satb
#           warp-bot traces  the files TRACE/manifest.csv lists with a kind other than "static",
#                            plus the warp-bot prototype's rm_k.satb and ic_b.satb
#                            (Knuckles Red Mountain 2, Big Ice Cap 3)
#           static discovery TRACE/static_*.satb (count-0 records; groups and priorities
#                            from the manifest)
#   --out DIR   where the files go (default build/regen; never source/recomp: use --install)
#   --install TREE  then copy them into TREE/source/recomp (through TREE/source/recomp.new, one
#               rename per file, recomp_table.c last; without preserving times;
#               leftover recomp_*.c removed; README.md and arm7_static.inc kept)
#   --trace DIR the traces (default build/trace of this repository)
#   --cov DIR   a coverage work folder (tools/recomp/covrun.py's runs, DIR/traces/manifest.csv and
#               DIR/traces/*.satb): its manifest, warp-bot, prototype and static traces
#               instead of TRACE's (the base traces stay TRACE's)
#   --holdout   base + attract + static only (no warp-bot trace): measures what static
#               discovery alone gives for content nobody has played
#   --budget-kb estimated ARM size of the whole generated set (v2 + threaded + library +
#               table + directory); static groups are added in priority order while it
#               fits (tools/recomp/sh4recomp.py prints what was dropped). Default 45000: the
#               3DS commit-limit target of 66,000 KiB for program image + the 16 MiB
#               emulated RAM minus about 21,300 KiB that is not generated code
#               (docs/design/threaded-tier.md "Two limits on the 3DS"). The 3DS link fails if the
#               image passes the code region (0x04000000, source/platform/3ds/image_limit.ld).
#   --hot-min   trace count (with the counts of the chains that fall into it) from which a
#               block gets v2 code; below, threaded. Default 40000 (10000 and 20000 drop
#               the events and more).
#   --fpu-spec-min  v2 blocks run this often get FPU-mode copies (default 2000)
#   --funcs FILE    the function tier's list (tools/recomp/sh4gen_func.py; tools/recomp/funcprof.sh makes it
#               from host block profiles): its functions go into recomp_fblocks_NN.c and
#               recomp_funcs.c; every other file is the same as without it. Default: TRACE/funcs.txt
#               when it exists (the list is game-derived and lives next to the traces, never in
#               git). The new recomp_fblocks_NN.c are then checked by tools/recomp/fpfold_check.py (no
#               rounding-dependent FPU operation folded at compile time): a hit fails the run
#               before anything is installed.
#   --no-funcs  no function tier, even with TRACE/funcs.txt (no recomp_funcs.c:
#               source/core/recomp_func_none.c stands in)
#   --untimed   the untimed set F2, the fast set (docs/design/fast-generated-set.md): the same
#               manifest, traces and function list plus sh4recomp.py --untimed --sync-def
#               source/core/fast/fast_sync.def, without pieces (--pieces/--piece-min are not passed). Default --out
#               build/regen-untimed; --install TREE copies into TREE/source/recomp_fast (made if missing; never
#               committed), which ./build.sh then links (-DSA_FAST_UNTIMED) and the F2 host runner
#               (tools/run_host.sh with RECOMP_DIR=source/recomp_fast) compiles.
#   --slices    with --untimed: the untimed set that keeps the slice accounting (sh4recomp.py --slices; for the
#               fast runtime's budget yields; stamped 515, built with -DSA_FAST_SLICES too). Default --out
#               build/regen-untimed-slices; installs into source/recomp_fast as well (one untimed set at a time).
#   --links     with --untimed --slices: direct links between v2 blocks (sh4gen_v2.Links, docs/design/fast-generated-set.md
#               "Direct links"): a static exit whose target is a v2 block that no overlay replaces calls it directly
#               (RECOMP_LINK, recomp.h) instead of going through the front cache. The table carries SH4GEN_LINKS and
#               g_recomp_links; build.sh and tools/run_host.sh then build with -DSA_FAST_LINKS (SA_NO_LINKS=1: not)
#   --tskip     with --links: a link skips the T store when the target block writes T before anything reads it
#   --nolink FILE  PCs (hex, one per line) that no exit may link to: the targets the runtime reports as resolving to a
#               native, an idle-skip entry or a function-tier function (SA_LINKS_LIST on the host, recomp.c)
#   --tier-rules FILE  with --untimed: tier rules (sh4recomp.py --tier-rules, docs/design/threaded-tier.md
#               "Tier rules"): count rules "<group|*> <LO-HI|*> <min>" (the --hot-min arithmetic per manifest
#               group and physical address range) and pins "pin <PC> <HASH> <BYTES>" (one block by its table key,
#               traced or static) give v2 code to blocks below --hot-min; "cap <KB>" stops the run when what they
#               promote is estimated above that. Three guards keep a block threaded (a v2 block by count at its PC,
#               no v2 shape, a rounding barrier), and with rules only 1ST_READ and the libraries hold link targets.
#               The file is game-derived: keep it next to the traces, never in git. With --install the block
#               files go through tools/recomp/fpfold_check.py first (two at a time; several minutes a file), and a
#               folded rounding-dependent operation in a block the rules promoted stops the run; without
#               --install the command is printed. OUT.report gets recomp_rulecounts.txt and recomp_pins.txt.
#               After a set made with rules: the nolink pass again (--links) and per-field runs of the recordings
#               the promoted code comes from (docs/design/fast-generated-set.md "Tier rules")
#   --no-clinks with --links: no call links. By default --links also makes them (sh4gen_v2.CallLinks,
#               docs/design/fast-generated-set.md "Call links"): a jsr/jmp @Rn whose Rn is a literal word of the block's snapshot
#               leaves through a private front-cache entry (RECOMP_CLINK); the table carries SH4GEN_CLINKS and
#               g_recomp_clink_pc, and the builds add -DSA_FAST_CLINKS (with -DSA_FAST_LINKS)
#   --no-rlinks with --links: no return links. By default --links also makes them (sh4gen_v2.RLinks,
#               docs/design/fast-generated-set.md "Return links"): a v2 call whose return address starts a linkable
#               v2 block stores both in the return links' cache (RECOMP_RPUSH), and every rts of a v2 block or a
#               function-tier member tries it first (RECOMP_RPOP); the table carries SH4GEN_RLINKS
# env: PYTHON (default python)
#
# The generator is this repository's tools/recomp/sh4recomp.py. The command it runs is
# printed first, so it can be repeated by hand. After a regeneration, check the
# new tables (docs/design/threaded-tier.md): the gates (tools/gates.sh) and the rounding check.
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
OUT=""
TRACE="$REPO/build/trace"
UNTIMED=0
SLICES=0
LINKS=0
TSKIP=0
NOLINK=""
COV=""
BUDGET=45000
HOT=40000
FPU=2000
HOLDOUT=0
FUNCS=""
INSTALL=""
RULES=""
while [ $# -gt 0 ]; do
  case "$1" in
    --out) OUT="$2"; shift 2 ;;
    --install) INSTALL="$2"; shift 2 ;;
    --trace) TRACE="$2"; shift 2 ;;
    --cov) COV="$2"; shift 2 ;;
    --budget-kb) BUDGET="$2"; shift 2 ;;
    --hot-min) HOT="$2"; shift 2 ;;
    --fpu-spec-min) FPU="$2"; shift 2 ;;
    --holdout) HOLDOUT=1; shift ;;
    --funcs) FUNCS="$2"; shift 2 ;;
    --no-funcs) FUNCS="-"; shift ;;
    --untimed) UNTIMED=1; shift ;;
    --slices) SLICES=1; shift ;;
    --links) LINKS=1; shift ;;
    --tskip) TSKIP=1; shift ;;
    --nolink) NOLINK="$2"; shift 2 ;;
    --no-clinks) CLINKS=0; shift ;;
    --no-rlinks) RLINKS=0; shift ;;
    --tier-rules)
      # an empty value (an unset variable) must not make a set without rules in silence; one file only
      [ -n "$2" ] || { echo "regen_tables.sh: --tier-rules needs a file" >&2; exit 1; }
      [ -z "$RULES" ] || { echo "regen_tables.sh: --tier-rules given twice" >&2; exit 1; }
      RULES="$2"; shift 2 ;;
    -h|--help) sed -n '2,/^set -e/p' "$0" | sed '$d'; exit 0 ;;
    *) echo "regen_tables.sh: unknown argument $1" >&2; exit 1 ;;
  esac
done
[ "$SLICES" = 0 ] || [ "$UNTIMED" = 1 ] || { echo "regen_tables.sh: --slices needs --untimed" >&2; exit 1; }
[ "$LINKS" = 0 ] || [ "$SLICES" = 1 ] || { echo "regen_tables.sh: --links needs --untimed --slices" >&2; exit 1; }
[ "$TSKIP" = 0 ] || [ "$LINKS" = 1 ] || { echo "regen_tables.sh: --tskip needs --links" >&2; exit 1; }
[ -z "$RULES" ] || [ "$UNTIMED" = 1 ] ||
  { echo "regen_tables.sh: --tier-rules needs --untimed (the fast set only)" >&2; exit 1; }
if [ -n "$RULES" ]; then
  [ -f "$RULES" ] || { echo "regen_tables.sh: no --tier-rules file $RULES" >&2; exit 1; }
  RULES=$(cd "$(dirname "$RULES")" && pwd)/$(basename "$RULES")
fi
if [ -z "$OUT" ]; then
  if [ "$SLICES" = 1 ]; then OUT="$REPO/build/regen-untimed-slices"
  elif [ "$UNTIMED" = 1 ]; then OUT="$REPO/build/regen-untimed"; else OUT="$REPO/build/regen"; fi
fi
OUT_MADE=""    # this run made the --out folder: a generator stop removes it again when it is still empty
[ -d "$OUT" ] || OUT_MADE=1
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
# every path absolute: the generator runs in the repository
TRACE=$(cd "$TRACE" && pwd) || { echo "regen_tables.sh: no trace folder" >&2; exit 1; }
[ -z "$COV" ] || COV=$(cd "$COV" && pwd) || { echo "regen_tables.sh: no --cov folder" >&2; exit 1; }
[ -z "$INSTALL" ] || INSTALL=$(cd "$INSTALL" && pwd) || { echo "regen_tables.sh: no --install tree" >&2; exit 1; }
case "$OUT/" in
  "$REPO/source/recomp/"*|"$REPO/source/recomp_fast/"*) echo "regen_tables.sh: --out must not be source/recomp or source/recomp_fast (generate elsewhere, then --install)" >&2; exit 1 ;;
esac
T=$TRACE
X=${COV:+$COV/traces}
X=${X:-$TRACE}
TR=("$T/boot_ss.satb" "$T/start40_5600.satb" "$T/start40_9000b.satb" "$T/play1.satb" "$T/play3.satb" "$T/attract.satb")
for t in "${TR[@]}"; do [ -f "$t" ] || { echo "regen_tables.sh: no base trace $t" >&2; exit 1; }; done
MAN="$X/manifest.csv"
[ -f "$MAN" ] || echo "regen_tables.sh: WARNING: no $MAN: no warp-bot traces, static groups by name only" >&2
if [ "$HOLDOUT" = 0 ]; then
  NW=0
  if [ -f "$MAN" ]; then
    while IFS=, read -r file kind rest; do
      [ "$file" = file ] && continue
      [ "$kind" = static ] && continue
      if [ -f "$X/$file" ]; then TR+=("$X/$file"); NW=$((NW + 1));
      else echo "regen_tables.sh: WARNING: the manifest's $file is not in $X" >&2; fi
    done < "$MAN"
  fi
  # the warp-bot prototype's two traces (Knuckles Red Mountain 2, Big Ice Cap 3)
  for w in rm_k.satb ic_b.satb; do
    if [ -f "$X/$w" ]; then TR+=("$X/$w"); elif [ -f "$T/$w" ]; then TR+=("$T/$w");
    else echo "regen_tables.sh: WARNING: no $w (the warp-bot prototype's trace)" >&2; fi
  done
  echo "$NW warp-bot traces from the manifest"
fi
for s in "$X"/static_*.satb; do [ -f "$s" ] && TR+=("$s"); done
ARGS=(--min-count 1 --v2 --pieces 8 --piece-min 5000000 --hot-min "$HOT" --fpu-spec-min "$FPU" --budget-kb "$BUDGET" --out "$OUT" --report-dir "$OUT.report")
if [ "$UNTIMED" = 1 ]; then
  # the untimed set: no pieces (nothing needs a shorter variant), the sync table of this tree
  [ -f "$REPO/source/core/fast/fast_sync.def" ] || { echo "regen_tables.sh: no source/core/fast/fast_sync.def (the sync table)" >&2; exit 1; }
  ARGS=(--min-count 1 --v2 --hot-min "$HOT" --fpu-spec-min "$FPU" --budget-kb "$BUDGET" --out "$OUT" --report-dir "$OUT.report"
        --untimed --sync-def "$REPO/source/core/fast/fast_sync.def")
  if [ "$SLICES" = 1 ]; then ARGS+=(--slices); echo "untimed set with slices: --untimed --slices"; fi
  if [ "$LINKS" = 1 ]; then ARGS+=(--links); echo "direct links: --links"; fi
  if [ "$TSKIP" = 1 ]; then ARGS+=(--tskip); echo "links skip the T store where the target kills T: --tskip"; fi
  if [ "$LINKS" = 1 ] && [ "${CLINKS:-1}" = 1 ]; then ARGS+=(--clinks); echo "call links through literal words: --clinks"; fi
  if [ "$LINKS" = 1 ] && [ "${RLINKS:-1}" = 0 ]; then ARGS+=(--no-rlinks); echo "no return links: --no-rlinks"; fi
  if [ -n "$NOLINK" ]; then ARGS+=(--nolink "$NOLINK"); echo "no links to the PCs of $NOLINK"; fi
  if [ -n "$RULES" ]; then ARGS+=(--tier-rules "$RULES"); echo "tier rules: $RULES"; fi
  echo "untimed set (F2): --untimed, no pieces, sync table source/core/fast/fast_sync.def"
fi
[ -f "$MAN" ] && ARGS+=(--manifest "$MAN")
if [ -z "$FUNCS" ] && [ -f "$TRACE/funcs.txt" ]; then FUNCS="$TRACE/funcs.txt"; fi
if [ "$FUNCS" = "-" ]; then
  FUNCS=""
  echo "no function tier (--no-funcs)"
elif [ -n "$FUNCS" ]; then
  FUNCS=$(cd "$(dirname "$FUNCS")" && pwd)/$(basename "$FUNCS")
  [ -f "$FUNCS" ] || { echo "regen_tables.sh: no --funcs file $FUNCS" >&2; exit 1; }
  ARGS+=(--funcs "$FUNCS")
  echo "function tier list: $FUNCS"
else
  echo "no function tier (no $TRACE/funcs.txt)"
fi
PY=${PYTHON:-python}
echo "(in $REPO)"
printf '%q ' "$PY" tools/recomp/sh4recomp.py "${TR[@]}" "${ARGS[@]}"
echo
cd "$REPO"
"$PY" tools/recomp/sh4recomp.py "${TR[@]}" "${ARGS[@]}" || {
  rc=$?
  [ -z "$OUT_MADE" ] || rmdir "$OUT" 2>/dev/null || true
  exit $rc
}
if [ -n "$RULES" ]; then
  # A set made with tier rules: the build compiles its v2 block files without -frounding-math, and a promoted
  # block is code no count made v2 before, so before it is installed every block file goes through the fold
  # check; a folded rounding-dependent operation in a function the rules promoted (recomp_rulecounts.txt, tier
  # v2) stops the run. Hits in other functions are listed: they are the count-v2 blocks' own (the tool's doc
  # names the one known harmless pattern) and the same with or without rules. Without --install the command
  # is printed instead (several minutes a file).
  BF=("$OUT"/recomp_blocks_*.c)
  RC="$OUT.report/recomp_rulecounts.txt"
  FCF="-DSA_FAST_BUILD"   # the tool adds -DSA_FAST_UNTIMED/SLICES/LINKS from the files' stamps; call links from the table's
  if grep -q '^#define SH4GEN_CLINKS 1$' "$OUT/recomp_table.c"; then FCF="$FCF -DSA_FAST_CLINKS"; fi
  if [ -z "$INSTALL" ]; then
    echo "tier rules: not installed, so no fold check of the block files here; before the set counts:"
    echo "  FPFOLD_CFLAGS=\"$FCF\" $PY -I tools/recomp/fpfold_check.py --out \"$OUT.report/fpfold_blocks\" \"$OUT\"/recomp_blocks_*.c"
  elif [ -f "${BF[0]}" ]; then
    [ -f "$RC" ] || { echo "regen_tables.sh: no $RC: nothing installed" >&2; exit 1; }
    echo "tier rules: fold check of ${#BF[@]} block files (tools/recomp/fpfold_check.py, two at a time)"
    FL="$OUT.report/fpfold_blocks.txt"
    # two processes, each on every other file (two compiles at once, as the -j2 builds)
    H0=(); H1=()
    for k in "${!BF[@]}"; do if [ $((k % 2)) = 0 ]; then H0+=("${BF[$k]}"); else H1+=("${BF[$k]}"); fi; done
    FPFOLD_CFLAGS="$FCF" "$PY" -I tools/recomp/fpfold_check.py --out "$OUT.report/fpfold_blocks" "${H0[@]}" > "$FL.0" 2>&1 &
    p0=$!
    if [ ${#H1[@]} -gt 0 ]; then
      FPFOLD_CFLAGS="$FCF" "$PY" -I tools/recomp/fpfold_check.py --out "$OUT.report/fpfold_blocks" "${H1[@]}" > "$FL.1" 2>&1 &
      p1=$!
      wait $p1 || true
    else
      : > "$FL.1"
    fi
    wait $p0 || true
    cat "$FL.0" "$FL.1" > "$FL"
    rm -f "$FL.0" "$FL.1"
    cat "$FL"
    # every file must have its summary line, or a compile failed (the tool then stops at that file)
    nsum=$(grep -c '^recomp_blocks_[0-9]*\.c: [0-9]* functions, [0-9]* with a folded' "$FL" || true)
    [ "$nsum" = "${#BF[@]}" ] ||
      { echo "regen_tables.sh: tools/recomp/fpfold_check.py checked $nsum of ${#BF[@]} block files (a compile failed?):" \
             "nothing installed" >&2; exit 1; }
    PROM="$OUT.report/recomp_promoted.txt"
    awk '!/^#/ && $7 == "v2" { printf "B_%s_%s_%s\n", $1, $2, $3 }' "$RC" | sort > "$PROM"
    HITS=$(sed -n 's/^recomp_blocks_[0-9]*\.c \([A-Za-z0-9_]*\): FOLDED.*/\1/p' "$FL" | sort -u)
    BADP=$(printf '%s\n' "$HITS" | grep -x -F -f "$PROM" || true)
    echo "tier rules: fold check: $(printf '%s' "$HITS" | grep -c . || true) functions with a folded operation," \
         "$(printf '%s' "$BADP" | grep -c . || true) of them promoted by the rules ($(wc -l < "$PROM") promoted)"
    if [ -n "$BADP" ]; then
      echo "regen_tables.sh: a function the tier rules promoted has a folded rounding-dependent operation: nothing" \
           "installed. Take its block out of the rules file (pin or range) or look at the two disassemblies in" \
           "$OUT.report/fpfold_blocks:" >&2
      printf '  %s\n' $BADP >&2
      exit 1
    fi
  fi
fi
if [ -n "$FUNCS" ]; then
  # the function tier's files: no compile-time fold of a rounding-dependent FPU operation (the build
  # compiles them with -frounding-math too; this checks the generator, without that flag)
  FB=("$OUT"/recomp_fblocks_*.c)
  if [ -f "${FB[0]}" ]; then
    echo "fold check of ${#FB[@]} function-tier files (tools/recomp/fpfold_check.py)"
    if ! "$PY" -I tools/recomp/fpfold_check.py --out "$OUT.report/fpfold" "${FB[@]}"; then
      echo "regen_tables.sh: tools/recomp/fpfold_check.py found a folded rounding-dependent operation in the function" \
           "tier's files (or could not compile them): nothing installed. Look at the two disassemblies in" \
           "$OUT.report/fpfold (tools/recomp/fpfold_check.py's doc names the one known harmless pattern)." >&2
      exit 1
    fi
  fi
fi
if [ -n "$INSTALL" ]; then
  D="$INSTALL/source/recomp"
  if [ "$UNTIMED" = 1 ]; then
    D="$INSTALL/source/recomp_fast"
    [ -d "$INSTALL/source/core" ] || { echo "regen_tables.sh: $INSTALL is not a tree (no source/core)" >&2; exit 1; }
    mkdir -p "$D"
  fi
  [ -d "$D" ] || { echo "regen_tables.sh: no $D" >&2; exit 1; }
  [ -f "$OUT/recomp_table.c" ] || { echo "regen_tables.sh: no $OUT/recomp_table.c: $D is kept as it is" >&2; exit 1; }
  # As sh4recomp.py's install_set: copy next to the set first (cp without -p: new times, so make rebuilds
  # every object), then one rename per file with recomp_table.c last, then remove the old set's leftovers.
  # A copy that fails or is stopped leaves the old set whole; a stop among the renames leaves block files
  # the table does not match, which fails the link instead of building without tables (RECOMP_EMPTY).
  N="$D.new"
  rm -rf "$N"
  mkdir "$N"
  cp "$OUT"/recomp_*.c "$N/"
  for f in "$N"/recomp_*.c; do
    [ "$(basename "$f")" = recomp_table.c ] || mv -f "$f" "$D/"
  done
  mv -f "$N/recomp_table.c" "$D/"
  rmdir "$N"
  for f in "$D"/recomp_*.c "$D/recomp_whole_marks.h"; do
    [ -f "$OUT/$(basename "$f")" ] || rm -f "$f"
  done
  echo "installed $(ls "$OUT"/recomp_*.c | wc -l) files into $D"
  # the whole functions stand beside one set: the old set's are gone with it
  [ "$UNTIMED$LINKS" != 11 ] || echo "now its whole functions: python tools/recomp/sh4recomp.py --whole tools/recomp/whole_functions.txt --out $D"
fi
