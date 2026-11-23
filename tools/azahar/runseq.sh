#!/bin/sh
# runseq.sh - Azahar benchmark runs of the play app one after another (one azrun.ps1 per build), all on the same
# replay. Each build is a benchmark build (EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh), its sarecomp3ds.3dsx copied to a
# folder of its own.
usage() {
    cat <<'EOF'
usage: tools/azahar/runseq.sh [--config] <replay log | -> <app.3dsx> <tag> [<config lines>] [<app.3dsx> <tag> ...]
  <replay log>  the session log every run replays (sdmc:/3ds/sarecomp/replay.txt for the run);
                "-" or "" none (an unattended SA_AUTOSTART boot)
  --config      every run takes a third argument: its config.txt lines, semicolon-separated ("ssaa=0;hud=top";
                the keys are in docs/CONFIG.md), "-" for no lines of your own
  e.g. tools/azahar/runseq.sh rec_log.txt base/sarecomp3ds.3dsx run73 new/sarecomp3ds.3dsx run74
       tools/azahar/runseq.sh --config rec_log.txt b/sarecomp3ds.3dsx ssaa_on - b/sarecomp3ds.3dsx ssaa_off "ssaa=0"
       AZ_MIN=40 tools/azahar/runseq.sh long_log.txt b/sarecomp3ds.3dsx run75   (a recording of 78,000 fields)
  (rec_log.txt, long_log.txt: logs the app wrote with record=1 and audio_clock=emulated in config.txt;
   tools/azahar/README.md)
env: AZAHAR   the Azahar folder (default SA_AZAHAR from tools/local.env)
     AZ_OUT   azrun.ps1's -OutDir (default %TEMP%\sa-azahar-runs); results in AZ_OUT/<tag>/
     AZ_MIN   minutes per run (default 15: a recording of about 32,000 fields ends in 12-14 min of wall time)
Each run takes LOCK.txt itself (azrun.ps1); the replay, config.txt and test_config.txt (the lines given, plus card=0
and log=1) go to the emulated SD card only while the lock is held, the Menu's settings (settings.txt) and your
log files (log.txt, log_prev.txt, ...) are moved aside, and what was there before is put back; no run opens your
memory card; your files are checked after each run (azrun.ps1 exits with 4 if one changed, and this script says
so). Before a chained run check that each build really was rebuilt.
EOF
}
H="$(cd "$(dirname "$0")" && pwd)"
N=2
if [ "$1" = "--config" ]; then N=3; shift; fi
if [ $# -lt $((N + 1)) ]; then usage; exit 64; fi
. "$H/../localenv.sh"
AZ="${AZAHAR:-${SA_AZAHAR:-}}"
[ -n "$AZ" ] || sa_require SA_AZAHAR "the portable Azahar folder"
OUT="${AZ_OUT:-$(cygpath -w "${TEMP:-/tmp}")\\sa-azahar-runs}"
REPLAY="$1"; shift
[ "$REPLAY" = "-" ] && REPLAY=""
RP="-"
[ -n "$REPLAY" ] && RP="$(cygpath -w "$REPLAY")"
while [ $# -ge $N ]; do
    APP="$(cygpath -w "$1")"; TAG="$2"; CFG="-"
    [ $N = 3 ] && CFG="$3"
    shift $N
    echo "$TAG start $(date +%H:%M) app $APP config [$CFG]"
    powershell -NoProfile -ExecutionPolicy Bypass -File "$(cygpath -w "$H/azrun.ps1")" -App "$APP" -Tag "$TAG" \
        -Minutes "${AZ_MIN:-15}" -Every 3 -GpuTimings 1 -Azahar "$(cygpath -w "$AZ")" -OutDir "$OUT" \
        -Replay "$RP" -ConfigLines "$CFG"
    RC=$?
    if [ $RC -eq 4 ]; then echo "$TAG: YOUR FILES CHANGED (see its USER_FILES_CHANGED.txt): stopping" >&2; exit 4; fi
    [ $RC -eq 0 ] || echo "$TAG: azrun.ps1 exit code $RC" >&2
    echo "$TAG done $(date +%H:%M)"
done
[ $# -eq 0 ] || { echo "runseq.sh: $# argument(s) left over (each run takes $N)" >&2; exit 64; }
