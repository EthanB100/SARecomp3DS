#!/bin/sh
# novram.sh: a test title in which the processor finds no video memory at all, for one look before a release.
#
# The top screen's pictures lie in video memory, which the installed game may read but not write (source/platform/3ds/
# fbvram.c, "THE RULE"; cia/sarecomp3ds.rsf maps it read-only). A write by the processor ends the game on a console, and
# Azahar lets it pass. In this title nothing is mapped there, so Azahar's log names each access ("unmapped Write32 ...").
# Everything else is the same program. Play it as a player would (start, a movie, the title, Menu and Settings, a stage,
# the 3D slider, a stop page), close Azahar and count.
#
# usage: tools/azahar/novram.sh [--hwtest] [out.cxi]   packs sarecomp3ds.elf (./build.sh) or sarecomp3ds-hwtest.elf
#                                                      (./build.sh --hwtest); default out: build/novram/<name>.cxi.
#                                                      Azahar starts it without installing (File, Load File). It holds the
#                                                      game's code: never publish it, delete it afterwards
#        tools/azahar/novram.sh --count LOG            Azahar's log (user/log/azahar_log.txt): the accesses to video
#                                                      memory in it. Reads are allowed (screenshots); exit code 1 when one
#                                                      of them is a write, 2 when the log is not of this test title
# env: MAKEROM (tools/local.env), as tools/packaging/build_cia.sh; PYTHON (default python)
cd "$(dirname "$0")/../.." || exit 2
if [ "$1" = --count ]; then
  [ -f "$2" ] || { echo "novram: no log '$2'"; exit 2; }
  # any other title would show nothing, whatever it wrote
  grep -q 'Program ID: 000400000FF35[CD]00' "$2" || { echo "novram: $2 is not Azahar's log of the test title"; exit 2; }
  W=$(grep -c 'unmapped Write[0-9]* .*@ 0x1F[0-5]' "$2")
  R=$(grep -c 'unmapped Read[0-9]* @ 0x1F[0-5]' "$2")
  echo "novram: video memory: $W writes and $R reads by the processor"
  [ "$W" = 0 ] && exit 0
  grep 'unmapped Write[0-9]* .*@ 0x1F[0-5]' "$2" | sed 's/^.*unmapped/  unmapped/' | sort | uniq -c | sort -rn | head -10
  echo "novram: each of these ends the game on a console (the function: arm-none-eabi-addr2line -f -e PROGRAM.elf PC)"
  exit 1
fi
. "$PWD/tools/localenv.sh"
NAME=sarecomp3ds; ID=0xFF35D; T=SA3DSnv
case "$1" in
  --hwtest) NAME=sarecomp3ds-hwtest; ID=0xFF35C; T=SA3DSnh; shift ;;
  -h|--help) sed -n '2,/^cd /p' "$0" | sed '$d'; exit 0 ;;
  -*) echo "novram: unknown option $1"; exit 2 ;;
esac
OUT=${1:-build/novram/$NAME.cxi}
[ -f $NAME.elf ] && [ -f $NAME.smdh ] || { echo "novram: $NAME.elf or .smdh missing: run ./build.sh first"; exit 2; }
[ -n "$MAKEROM" ] || MAKEROM=$(command -v makerom || command -v makerom.exe)
[ -n "$MAKEROM" ] || { echo "novram: makerom not found (MAKEROM in tools/local.env)"; exit 2; }
mkdir -p build/novram "$(dirname "$OUT")" || exit 2
RSF=build/novram/$NAME.rsf
# the app's settings without the two lines of the mapping, under a name and a title ID of its own
sed -e '/^  MemoryMapping:$/d' -e '/^    - 1f000000-1f5fffff:r /d' \
    -e "s/^\(  Title  *: \)\"SA3DS\" /\1\"$T\" /" -e "s/^\(  UniqueId  *: \)0xFF35E /\1$ID /" cia/sarecomp3ds.rsf > "$RSF"
grep -q -i '1f000000\|MemoryMapping' "$RSF" && { echo "novram: video memory is still mapped in $RSF"; exit 2; }
grep -q "^  UniqueId  *: $ID " "$RSF" && grep -q "\"$T\"" "$RSF" || { echo "novram: could not name the test title in $RSF"; exit 2; }
"${PYTHON:-python}" -I tools/packaging/mkbanner.py build/novram/$NAME.bnr --text "SONIC|ADVENTURE|TEST BUILD" --theme play || exit 2
"$MAKEROM" -f cxi -o "$OUT" -target t -exefslogo -rsf "$RSF" -elf $NAME.elf -icon $NAME.smdh -banner build/novram/$NAME.bnr || exit 2
ls -l "$OUT"
