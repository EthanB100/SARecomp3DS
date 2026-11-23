#!/bin/bash
# Run the native-port census (docs/design/native-sets.md) over a recording: the census runner
# (tools/research/census_build.sh) replays a 3DS or host session log with SA_CENSUS=<outdir>.
# usage: tools/research/census_run.sh LOG OUTDIR [FIELDS]
#   LOG     a recording: build/trace/movie1_log.txt, play3b_log.txt, attract1_log.txt, or any 3DS log recorded
#           with record=1 and audio_clock=emulated (read in place; copy it to a scratch folder first if it is
#           someone else's)
#   OUTDIR  the census folder (tab-separated tables, meta.txt, codepages.bin); game-derived: never commit it
#   FIELDS  how many fields to run (default: the log's own "end: frame N" line)
# env:    EXE      the census runner (default build/host/census-host.exe)
#         CONTENT  the folder with the RAM snapshot, GDI  the disc image (as tools/run_host.sh)
#         SA_CENSUS_SCENES=map  scene categories from a scene map (build/trace/*_scenes.txt) instead of the live
#                          classifier (core/game/scene.c)
#         SA_CENSUS_REGIONS="name=addr:size;..."  more watched RAM regions (hex)
# The run folder (the runner writes build/host/* next to its working folder) is OUTDIR/run. Run it at below-normal
# priority when the PC is shared. The replay checks its own hash lines: "replay: OK, N of N checkpoints match" in
# OUTDIR/out.txt proves the census changed nothing.
REPO=$(cd "$(dirname "$0")/../.." && pwd)
. "$REPO/tools/localenv.sh"
LOG=$1
OUT=$2
[ -n "$LOG" ] && [ -n "$OUT" ] || { sed -n '2,/^REPO=/p' "$0" | sed '$d'; exit 64; }
EXE=${EXE:-$REPO/build/host/census-host.exe}
[ -f "$EXE" ] || { echo "census_run.sh: no runner $EXE (tools/research/census_build.sh)" >&2; exit 1; }
N=$3
if [ -z "$N" ]; then
    N=$(grep -m1 '^end: frame ' "$LOG" | sed 's/^end: frame \([0-9]*\).*/\1/')
    [ -n "$N" ] || { echo "census_run.sh: no 'end: frame N' line in $LOG: give FIELDS" >&2; exit 1; }
fi
sa_content
GDI=${GDI:-${SA_GDI:-}}
[ -n "$GDI" ] || sa_require SA_GDI "the Dreamcast disc image, the .gdi file"
mkdir -p "$OUT/run/build/host" || exit 1
OUT=$(cd "$OUT" && pwd)
LOGW=$(cygpath -m "$LOG")
CW=$(cygpath -m "$CONTENT")
GW=$(cygpath -m "$GDI")
OW=$(cygpath -m "$OUT")
clean=
for v in $(compgen -e); do case $v in SA_CENSUS_SCENES|SA_CENSUS_REGIONS) ;; SA_*) clean="$clean -u $v" ;; esac; done
cd "$OUT/run" || exit 1
echo "census_run.sh: $N fields of $LOG -> $OUT"
env $clean SA_REPLAY="$LOGW" SA_NO_RENDER=1 SA_CENSUS="$OW" "$EXE" "$CW" "$GW" "$N" > "$OUT/out.txt" 2>&1
RC=$?
grep -E '^(replay: (OK|FAILED)|census:|emulated:|run:)' "$OUT/out.txt"
exit $RC
