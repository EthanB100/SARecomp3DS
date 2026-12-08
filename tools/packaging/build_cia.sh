#!/bin/sh
# Package sarecomp3ds.elf (the app) or sarecomp3ds-hwtest.elf (--hwtest, the hardware test) as a .cia for FBI
# (New 3DS: 124 MB + 804 MHz + L2 + core 2), each with its own title ID. The Old 3DS is not supported: its 80 MB mode
# only lets the CIA install there and say that it needs a New 3DS.
#
# usage: ./build.sh -j2                              (or ./build.sh --hwtest -j2)
#        tools/packaging/build_cia.sh [--3d] [--hwtest] [--o3ds-mode 80|96] [--test-build] [out.cia]   (--help: this text)
#            default out: dist/sarecomp3ds[-3d][-hwtest][-test][-96mb].cia
#            no option: the app (./build.sh): sarecomp3ds.elf/.smdh, "Sonic Adventure", title ID
#            000400000FF35E00, dist/sarecomp3ds.cia. --hwtest: the hardware test (./build.sh --hwtest):
#            sarecomp3ds-hwtest.elf/.smdh, "SA 3DS hardware test", title ID 000400000FF35F00, dist/sarecomp3ds-hwtest.cia.
#            Their banners say SONIC ADVENTURE / SONIC ADVENTURE 3DS TEST on crimson / purple
#            (tools/packaging/mkbanner.py --theme play / hwtest) and their icons are cia/icon.png /
#            cia/icon-hwtest.png (tools/packaging/mkicon.py),
#            so the HOME Menu tells them apart. The app's banner shows your own picture instead when there is one
#            (SA_BANNER_IMAGE or assets/banner.png, below).
#            --3d: the 3D builds (./build.sh --3d [--hwtest]; docs/design/stereo-3d.md): sarecomp3ds-3d.elf/.smdh,
#            "Sonic Adventure 3D", title ID 000400000FF35D00, dist/sarecomp3ds-3d.cia, the banner and icon as the
#            app's (the drawn fallback is teal, "SONIC ADVENTURE 3D"); with --hwtest sarecomp3ds-3d-hwtest.elf/.smdh,
#            "SA 3DS hardware test (3D)", title ID 000400000FF36000, dist/sarecomp3ds-3d-hwtest.cia, a teal text
#            banner. They install beside the two apps above, never over them.
#            --o3ds-mode 96: Old 3DS 96 MB mode (Dev1) instead of the RSF's 80 MB (Dev2), for a manual Old 3DS
#            table build only. On a real Old 3DS the 96 MB mode crashed HOME Menu while switching modes (only
#            12 MiB SYSTEM memory).
#            --test-build: package a build with test switches (SA_AUTOSTART, SA_STATELOG, SA_FULLBRIGHT, ...:
#            any EXTRA_CFLAGS besides the switches build.sh sets), refused otherwise; its CIA name ends in -test
#            and its banner says TEST BUILD or TEST DEBUG (the title ID stays the app's: it installs over that
#            app's CIA).
# Title IDs (UniqueId; keep this list complete, a new one must differ from all): the app FF35E, the hardware test
# FF35F, the 3D game FF35D, the 3D hardware test FF360; FF35A-FF35C and FF36100-FF36900 are reserved: do not use them.
# env:   MAKEROM=path/to/makerom.exe (environment or tools/local.env; Project_CTR makerom v0.19.0 tested), else
#        makerom on PATH; only then, with a printed line, devkitPro's tools/bin or %LOCALAPPDATA%/SARecomp/tools.
#        The SHA-256 of the makerom that runs is printed.
#        PYTHON=python
#
# cia/sarecomp3ds.rsf is the one RSF, with the app's identity: the hardware test's RSF is made from it here
# (dist/sarecomp3ds-hwtest.rsf), with its own Title (process name), ProductCode and UniqueId (title ID), so a
# permission change cannot be missed in a copy.
#
# A manual Old 3DS table build (not supported; docs/ROADMAP.md) needs the smaller recompiler tables
# (`tools/recomp/sh4recomp.py --min-count 1000`): in the 80 MB mode the program image must stay under about 40 MiB
# (tools/packaging/ciainfo.py says when it does not). Also writes dist/<name>.bnr (HOME Menu banner,
# tools/packaging/mkbanner.py; sound: SA_BANNER_SOUND or assets/banner_sound.wav; the app's picture: SA_BANNER_IMAGE
# or assets/banner.png, or two layers SA_BANNER_BACK and SA_BANNER_FRONT; its plate, texture and depth:
# SA_BANNER_PLATE, SA_BANNER_TEXTURE, SA_BANNER_DEPTH, SA_BANNER_CAMERA; see docs/BUILDING.md) and keeps a copy of
# the ELF as build/elf/<build id>.elf for tools/reports/hwlog.py.
cd "$(dirname "$0")/../.." || exit 1
. "$PWD/tools/localenv.sh"
PY="${PYTHON:-python}"
MODE=80
OUT=
HW=
S3D=
TEST=
while [ $# -gt 0 ]; do
  case "$1" in
    --o3ds-mode) MODE="$2"; shift 2 ;;
    --hwtest) HW=1; shift ;;
    --3d) S3D=1; shift ;;
    --fast|--fast-hwtest) echo "$1 is gone: build_cia.sh packages the app, build_cia.sh --hwtest the hardware test"; exit 1 ;;
    --test-build) TEST=1; shift ;;
    -h|--help) sed -n '2,/^cd /p' tools/packaging/build_cia.sh | sed '$d'; exit 0 ;;
    -*) echo "unknown option $1"; exit 1 ;;
    *) OUT="$1"; shift ;;
  esac
done
case "$MODE" in 80|96) ;; *) echo "--o3ds-mode must be 80 or 96"; exit 1 ;; esac

# makerom: MAKEROM (environment or tools/local.env), else makerom on PATH; else a copy in devkitPro's tools/bin or
# in %LOCALAPPDATA%\SARecomp\tools, named on a printed line.
if [ -z "$MAKEROM" ]; then
  MAKEROM=$(command -v makerom 2>/dev/null || command -v makerom.exe 2>/dev/null)
fi
if [ -z "$MAKEROM" ]; then
  DKPU=$(cygpath -u "${DEVKITPRO_WIN:-C:/devkitPro}" 2>/dev/null || echo /c/devkitPro)
  LAD=$(cygpath -u "${LOCALAPPDATA:-$USERPROFILE/AppData/Local}" 2>/dev/null || echo "${LOCALAPPDATA}")
  for c in "$DKPU/tools/bin/makerom.exe" "$DKPU/msys2/opt/devkitpro/tools/bin/makerom.exe" \
           "$LAD/SARecomp/tools/makerom.exe"; do
    if [ -f "$c" ]; then
      MAKEROM="$c"
      echo "makerom: MAKEROM is not set and none is on PATH: using $c (set MAKEROM in tools/local.env to choose)"
      break
    fi
  done
fi
if [ -z "$MAKEROM" ] || { [ ! -f "$MAKEROM" ] && ! command -v "$MAKEROM" >/dev/null 2>&1; }; then
  echo "makerom not found: set MAKEROM=path/to/makerom.exe (tools/local.env or the environment), or put makerom on"
  echo "  PATH. It is Project_CTR's makerom v0.19.0 (https://github.com/3DSGuy/Project_CTR/releases): compare the"
  echo "  zip's SHA-256 with the one the release page shows before you unpack it."
  exit 1
fi
# The SHA-256 of the makerom that runs, so a build log says which program made the CIA (compare it with the release's).
MKF="$MAKEROM"
[ -f "$MKF" ] || MKF=$(command -v "$MAKEROM" 2>/dev/null)
echo "makerom: $MKF sha256 $(sha256sum "$MKF" 2>/dev/null | cut -d' ' -f1)"

BID=$(sed -n 's/^#define SA_BUILD_ID "\(.*\)"$/\1/p' source/platform/3ds/build_id.h 2>/dev/null)
FLAGS=$(sed -n 's/^#define SA_BUILD_FLAGS "\(.*\)"$/\1/p' source/platform/3ds/build_id.h 2>/dev/null)
# The two apps: each has its own ELF (the Makefile's TARGET), build directory and title ID, so the hardware test
# (000400000FF35F00) installs next to the app (000400000FF35E00), never over it.
if [ -n "$HW" ]; then
  KIND=hwtest; WHAT="the hardware test"; FHINT=" --hwtest"; FDIR=build/3ds-fast-hwtest; NAME=sarecomp3ds-hwtest
  TEXT="SONIC|ADVENTURE|3DS TEST"; THEME=hwtest
else
  KIND=play; WHAT="the app"; FHINT=; FDIR=build/3ds-fast; NAME=sarecomp3ds
  TEXT="SONIC|ADVENTURE"; THEME=play
fi
# The 3D builds: their own ELF, build directory, title ID (R_TITLE, R_PRODUCT and R_UID go into the RSF: process
# name, at most 8 characters, product code, at most 16, UniqueId) and HOME Menu title (APPT, checked in the .smdh).
R_UID=
if [ -n "$S3D" ]; then
  FHINT=" --3d$FHINT"; FDIR=build/3ds-3d${HW:+-hwtest}; NAME=sarecomp3ds-3d${HW:+-hwtest}; THEME=stereo
  if [ -n "$HW" ]; then
    WHAT="the 3D hardware test"; TEXT="SONIC|ADVENTURE|3D TEST"
    R_TITLE=SA3D3Dhw; R_PRODUCT=CTR-H-SA3D3DHW; R_UID=0xFF360; APPT="SA 3DS hardware test (3D)"
  else
    WHAT="the 3D game"; TEXT="SONIC|ADVENTURE|3D"
    R_TITLE=SA3D3D; R_PRODUCT=CTR-H-SA3D3D; R_UID=0xFF35D; APPT="Sonic Adventure 3D"
  fi
elif [ -n "$HW" ]; then
  R_TITLE=SA3DShw; R_PRODUCT=CTR-H-SA3DSHW; R_UID=0xFF35F
fi
# Their build directories keep their own flags (build.sh); build_id.h is shared by the two and describes whichever
# was built last: it describes this app only if it is a build of the fast engine with (hwtest) or without (play)
# SA_HWTEST.
OWN=0
case "$FLAGS" in
  *SA_FAST_BUILD*) case "$FLAGS" in *SA_HWTEST*) [ "$KIND" = hwtest ] && OWN=1 ;; *) [ "$KIND" = play ] && OWN=1 ;; esac ;;
esac
case "$FLAGS" in *-DSA_3D*) [ -n "$S3D" ] || OWN=0 ;; *) [ -z "$S3D" ] || OWN=0 ;; esac
if [ "$OWN" = 0 ]; then
  echo "note: build_id.h is from another build ('$FLAGS'); the ELF's own id is in its boot log"
  BID=
  FLAGS=$(cat $FDIR/cflags.txt 2>/dev/null)
fi
case "$FLAGS" in
  *SA_FAST_BUILD*) ;;
  *) echo "no build of $WHAT found ($FDIR/cflags.txt): run ./build.sh$FHINT first"; exit 1 ;;
esac
case "$FLAGS" in
  *SA_HWTEST*) [ "$KIND" = hwtest ] || { echo "the app's flags have SA_HWTEST ('$FLAGS'): rebuild with ./build.sh$FHINT"; exit 1; } ;;
  *) [ "$KIND" = play ] || { echo "the hardware test's flags lack SA_HWTEST ('$FLAGS'): rebuild with ./build.sh$FHINT"; exit 1; } ;;
esac
case "$FLAGS" in
  *-DSA_3D*) [ -n "$S3D" ] || { echo "the flags have SA_3D ('$FLAGS'): this is a 3D build (build_cia.sh --3d)"; exit 1; } ;;
  *) [ -z "$S3D" ] || { echo "the flags lack SA_3D ('$FLAGS'): rebuild with ./build.sh$FHINT"; exit 1; } ;;
esac
# Test switches: everything in the flags but the switches build.sh sets. A benchmark or debug build packaged
# under the app's name would replace that CIA, so it needs --test-build.
SWITCHES=
for f in $FLAGS; do
  # -DSA_NO_FIXED_TABLES: the fallback layout of the fixed tables (mem.h), the same build and title: name its CIA by hand
  # (tools/packaging/build_cia.sh --hwtest dist/sarecomp3ds-hwtest-nofixed.cia)
  case "$f" in -DSA_HWTEST|-DSA_3D|-DSA_FAST_BUILD|-DSA_FAST_UNTIMED|-DSA_FAST_SLICES|-DSA_FAST_LINKS|-DSA_FAST_CLINKS|-DSA_NO_FIXED_TABLES) ;; *) SWITCHES="$SWITCHES $f" ;; esac
done
if [ -n "$SWITCHES" ] && [ -z "$TEST" ]; then
  echo "the build's flags have test switches:$SWITCHES (SA_AUTOSTART, SA_STATELOG, SA_FULLBRIGHT and the like are"
  echo "benchmark and debug builds, not a CIA of $WHAT). Rebuild without them, or pass --test-build."
  exit 1
fi
SUFFIX=
if [ -n "$TEST" ]; then
  SUFFIX=-test
  case "$KIND" in
    hwtest) TEXT="SONIC|ADVENTURE|3DS TEST DEBUG" ;;
    *) TEXT="SONIC|ADVENTURE|TEST BUILD" ;;
  esac
fi
[ -f $NAME.elf ] || { echo "$NAME.elf missing: run ./build.sh$FHINT first"; exit 1; }
[ -f $NAME.smdh ] || { echo "$NAME.smdh missing: run ./build.sh$FHINT first"; exit 1; }
# a 3D CIA's HOME Menu name comes from its .smdh: it must be the 3D app's (English short title, UTF-16LE at 0x208)
if [ -n "$S3D" ]; then
  SMDH_T=$("$PY" -I -c "import sys; d = open(sys.argv[1], 'rb').read(); sys.stdout.write(d[0x208:0x288].decode('utf-16-le', 'replace').split(chr(0))[0])" $NAME.smdh)
  [ "$SMDH_T" = "$APPT" ] || { echo "refused: $NAME.smdh has the title '$SMDH_T', not '$APPT': run ./build.sh$FHINT"; exit 1; }
fi
if [ -z "$OUT" ]; then
  OUT="dist/$NAME$SUFFIX"
  [ "$MODE" = 96 ] && OUT="$OUT-96mb"
  OUT="$OUT.cia"
fi
mkdir -p dist build/elf "$(dirname "$OUT")"
echo "build id: ${BID:-unknown} (${KIND}${TEST:+, test build}, flags '${FLAGS}'), Old 3DS mode ${MODE} MB, makerom $MAKEROM"

RSF=cia/sarecomp3ds.rsf
if [ -n "$R_UID" ]; then
  # The hardware test's and the 3D builds' RSF: cia/sarecomp3ds.rsf with its own process name, product code and
  # title ID (each field padded to the app's column, so the inline comments stay where they are; a 15-character
  # value moves its comment one column right).
  RSF=dist/$NAME.rsf
  TID=000400000$(echo "$R_UID" | sed 's/^0x//')00
  { echo "# GENERATED by tools/packaging/build_cia.sh$FHINT from cia/sarecomp3ds.rsf for $WHAT: title ID $TID. Do not edit."
    sed -e "s/^\(  Title  *: \)\"SA3DS\"        /\1$(printf '%-14s ' "\"$R_TITLE\"")/" \
        -e "s/^\(  ProductCode  *: \)\"CTR-H-SA3DS\"  /\1$(printf '%-14s ' "\"$R_PRODUCT\"")/" \
        -e "s/^\(  UniqueId  *: \)0xFF35E        /\1$(printf '%-14s ' "$R_UID")/" \
        -e "s/000400000FF35E00/$TID/g" cia/sarecomp3ds.rsf; } > "$RSF"
  grep -q "^  Title  *: \"$R_TITLE\" " "$RSF" || { echo "could not set Title in $RSF"; exit 1; }
  grep -q "^  ProductCode  *: \"$R_PRODUCT\" " "$RSF" || { echo "could not set ProductCode in $RSF"; exit 1; }
  grep -q "^  UniqueId  *: $R_UID " "$RSF" || { echo "could not set UniqueId in $RSF"; exit 1; }
fi
if [ "$MODE" = 96 ]; then
  RSF96=dist/$NAME-96mb.rsf
  sed 's/^\(  SystemMode  *: \)80MB/\196MB/' "$RSF" > "$RSF96"
  grep -q "SystemMode  *: 96MB" "$RSF96" || { echo "could not switch SystemMode in $RSF96"; exit 1; }
  RSF=$RSF96
fi

if [ -n "$BID" ]; then
  SAFE=$(echo "$BID" | tr ' :' '_-')
  cp $NAME.elf "build/elf/$SAFE.elf" && echo "elf copy: build/elf/$SAFE.elf"
fi
SIZE=$("${DEVKITARM:-/c/devkitPro/msys2/opt/devkitpro/devkitARM}/bin/arm-none-eabi-size" $NAME.elf 2>/dev/null | tail -1)
[ -n "$SIZE" ] && echo "image (text data bss dec hex): $SIZE"

# Banner sound (HOME Menu): $SA_BANNER_SOUND, else assets/banner_sound.wav if present (git-ignored, never committed),
# else 0.25 s of silence. 16-bit PCM, 32728 Hz, stereo, at most 3 s (tools/packaging/mkbanner.py checks).
SND=
if [ -n "$SA_BANNER_SOUND" ]; then SND="$SA_BANNER_SOUND"
elif [ -f assets/banner_sound.wav ]; then SND=assets/banner_sound.wav; fi
[ -n "$SND" ] && { [ -f "$SND" ] || { echo "banner sound not found: $SND"; exit 1; }; echo "banner sound: $SND"; }
# Banner picture (HOME Menu top screen), the app only: $SA_BANNER_IMAGE, else assets/banner.png if present (git-ignored,
# never committed), else the drawn text banner. The hardware test keeps its purple text banner (so the HOME Menu tells
# the two apart) and a --test-build CIA its TEST BUILD text. A PNG or JPEG, fitted in the texture (mkbanner.py --image).
# The picture is drawn on a larger plate than the text banners (mkbanner.py --plate, model units): 36 x 18 units, about
# 351 x 175 pixels of the top screen instead of 253 x 127. $SA_BANNER_PLATE overrides it (-13,13,-7.5,5.5: the old
# plate). Its texture is 512x256 (about 1.46 texels a screen pixel on that plate, so the picture is not magnified);
# $SA_BANNER_TEXTURE=256x128 gives the banner of before, byte for byte. With $SA_BANNER_BACK and $SA_BANNER_FRONT
# (two pictures of the same size, the character and the logo laid out as in the flat picture) the app's banner is
# drawn in two layers instead, the front one $SA_BANNER_DEPTH model units nearer (default 6), so that it stands out
# with the 3D slider up, and made smaller by $SA_BANNER_CAMERA (default 46; 0: not) so that a perspective camera that
# far away shows it at the flat picture's size (mkbanner.py --layers, --depth-camera; they win over
# assets/banner.png, and set with $SA_BANNER_IMAGE they stop the CIA, so that a leftover variable cannot pick the
# banner silently).
PLATE="${SA_BANNER_PLATE:--18,18,-8.5,9.5}"
TEXSIZE="${SA_BANNER_TEXTURE:-512x256}"
DEPTH="${SA_BANNER_DEPTH:-6}"
CAMERA="${SA_BANNER_CAMERA:-46}"
IMG=
LAYERS=
if [ "$KIND" = play ] && [ -z "$TEST" ]; then
  if [ -n "$SA_BANNER_BACK$SA_BANNER_FRONT" ] && [ -n "$SA_BANNER_IMAGE" ]; then
    echo "SA_BANNER_IMAGE and SA_BANNER_BACK/SA_BANNER_FRONT are both set: unset the one you do not mean"; exit 1
  elif [ -n "$SA_BANNER_BACK$SA_BANNER_FRONT" ]; then LAYERS=1
  elif [ -n "$SA_BANNER_IMAGE" ]; then IMG="$SA_BANNER_IMAGE"
  elif [ -f assets/banner.png ]; then IMG=assets/banner.png; fi
fi
if [ -n "$LAYERS" ]; then
  for f in "$SA_BANNER_BACK" "$SA_BANNER_FRONT"; do
    [ -n "$f" ] && [ -f "$f" ] || { echo "banner layer not found: '$f' (SA_BANNER_BACK and SA_BANNER_FRONT)"; exit 1; }
  done
  echo "banner layers: $SA_BANNER_BACK, $SA_BANNER_FRONT (plate $PLATE, texture $TEXSIZE, depth $DEPTH, camera $CAMERA)"
  "$PY" -I tools/packaging/mkbanner.py dist/$NAME$SUFFIX.bnr --layers "$SA_BANNER_BACK" "$SA_BANNER_FRONT" \
    --plate "$PLATE" --texture "$TEXSIZE" --depth "$DEPTH" --depth-camera "$CAMERA" \
    ${SND:+--sound "$SND"} || exit 1
elif [ -n "$IMG" ]; then
  [ -f "$IMG" ] || { echo "banner picture not found: $IMG"; exit 1; }
  echo "banner picture: $IMG (plate $PLATE, texture $TEXSIZE)"
  "$PY" -I tools/packaging/mkbanner.py dist/$NAME$SUFFIX.bnr --image "$IMG" --plate "$PLATE" --texture "$TEXSIZE" \
    ${SND:+--sound "$SND"} || exit 1
else
  echo "banner picture: drawn text ($(echo "$TEXT" | tr '|' ' '), theme $THEME)"
  "$PY" -I tools/packaging/mkbanner.py dist/$NAME$SUFFIX.bnr --text "$TEXT" ${THEME:+--theme $THEME} ${SND:+--sound "$SND"} || exit 1
fi
"$PY" -I tools/packaging/bnrcheck.py dist/$NAME$SUFFIX.bnr || exit 1     # the banner read back: its structure
grep -q "^  EnableCompress  *: false" "$RSF" || { echo "$RSF: EnableCompress must be false (the code is too big for the BLZ length field)"; exit 1; }
echo "makerom..."
"$MAKEROM" -f cia -o "$OUT" -target t -exefslogo -rsf "$RSF" -elf $NAME.elf \
    -icon $NAME.smdh -banner dist/$NAME$SUFFIX.bnr || exit 1
ls -l "$OUT"
"$PY" -I tools/packaging/ciainfo.py "$OUT" || exit 1
# The CIA's code must be the ELF's, byte for byte, as the console's loader will see it (compressed
# code past 16 MiB wrapped the BLZ length and every CIA crashed at its first instruction).
"$PY" -I tools/packaging/ciacheck.py "$OUT" $NAME.elf || { echo "CIA CHECK FAILED: $OUT must not go to a console"; exit 1; }
