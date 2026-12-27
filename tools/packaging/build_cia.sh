#!/bin/sh
# Package sarecomp3ds.elf (the app) or sarecomp3ds-hwtest.elf (--hwtest, the hardware test) as a .cia for FBI
# (New 3DS: 124 MB + 804 MHz + L2 + core 2), each with its own title ID. The Old 3DS is not supported: its 80 MB mode
# only lets the CIA install there and say that it needs a New 3DS.
#
# usage: ./build.sh -j2                              (or ./build.sh --hwtest -j2)
#        tools/packaging/build_cia.sh [--hwtest] [--o3ds-mode 80|96] [--test-build | --release] [out.cia]
#            (--help: this text)
#            default out: dist/sarecomp3ds[-hwtest][-test][-96mb].cia
#            no option: the app (./build.sh): sarecomp3ds.elf/.smdh, "Sonic Adventure", title ID
#            000400000FF35E00, dist/sarecomp3ds.cia. --hwtest: the hardware test (./build.sh --hwtest):
#            sarecomp3ds-hwtest.elf/.smdh, "SA 3DS hardware test", title ID 000400000FF35F00, dist/sarecomp3ds-hwtest.cia.
#            Their banners say SONIC ADVENTURE / SONIC ADVENTURE 3DS TEST on crimson / purple
#            (tools/packaging/mkbanner.py --theme play / hwtest) and their icons are cia/icon.png /
#            cia/icon-hwtest.png (tools/packaging/mkicon.py),
#            so the HOME Menu tells them apart. The app's banner shows your own picture instead when there is one
#            (SA_BANNER_IMAGE or assets/banner.png, below).
#            --3d is gone: the 3D picture is part of the app (it follows the console's 3D slider;
#            docs/design/stereo-3d.md), so there is no 3D CIA.
#            --o3ds-mode 96: Old 3DS 96 MB mode (Dev1) instead of the RSF's 80 MB (Dev2), for a manual Old 3DS
#            table build only. On a real Old 3DS the 96 MB mode crashed HOME Menu while switching modes (only
#            12 MiB SYSTEM memory).
#            --test-build: package a build with test switches (SA_AUTOSTART, SA_STATELOG, SA_FULLBRIGHT, ...:
#            any EXTRA_CFLAGS besides the switches build.sh sets), refused otherwise; its CIA name ends in -test
#            and its banner says TEST BUILD or TEST DEBUG (the title ID stays the app's: it installs over that
#            app's CIA). The update check's test address and test key (SA_UPDATE_TEST_HOST, SA_UPDATE_TEST_PORT) are
#            such switches: only a --test-build CIA carries them, and so is SA_UPDATE_TEST_INSTALL (Update now against
#            the test server).
#            --release: a CIA to publish (CONTRIBUTING.md, "Releases"; refused with --test-build and --hwtest), of a
#            build made with ./build.sh --release (SA_UPDATE_OFFICIAL: Update now in; an official build is refused
#            without --release). Before makerom it checks that the ELF says "sarecomp3ds update install: release" and
#            not the test build's marker, that source/platform/3ds/update_source.h has the two public keys (not zeros) and the ELF
#            was built with them and with version.h's version (its text "sarecomp3ds version X.Y.Z"), that the
#            installed curl, Mbed TLS and zlib are the versions THIRD_PARTY_NOTICES.md names, that the banner picture,
#            banner sound and icon are the maintainer's (assets/, never the drawn fallbacks), that the version is the
#            CHANGELOG heading with a date (the first "## X.Y.Z - YYYY-MM-DD") and that it is greater than the game's line in the
#            signed manifest SA_UPDATE_MANIFEST (tools/local.env; read through tools/packaging/update_manifest.py and
#            the C of build/host/update_verify.exe), and that this very ELF was proven the compiler's own program
#            (tools/layout/coldsplit_check.py --proven; tools/layout/order_regen.sh proves the app it leaves). At the
#            end it prints the manifest line the release will get: game <name> <version> <size> <sha256> <tag>/<file>.
# Access list: the play app asks for the 15 services of cia/sarecomp3ds.rsf; the hardware test's RSF is made without
# the update's ac:u, am:net, soc:U and ssl:C (11), its ELF must hold no network or install code (arm-none-eabi-nm: no
# curl_easy_init, mbedtls_ssl_setup, socInit, amInit or AM_StartCiaInstall), and ciainfo.py --services checks each
# CIA's list.
# Title IDs (UniqueId; keep this list complete, a new one must differ from all): the app FF35E, the hardware test
# FF35F. Retired, never to be used again: FF35D (the separate 3D game "Sonic Adventure 3D", 0.2.0-3d) and FF360
# (its hardware test; once more for the one hand-packaged baseline of it, for the same console comparison). Used once: FF361 (a hand-packaged baseline of the two-app hardware test, "SA hw test BASELINE
# (2 apps)", for one console comparison). FF35A-FF35C and FF362-FF369 are reserved: do not use them.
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
# the ELF as build/elf/<build id>-play|hwtest[-test]-<its SHA-256's first 8 digits>.elf for tools/reports/hwlog.py: the
# game and the hardware test of one release have the same build id.
#
# The ELF itself says which build it is (tools/packaging/elfid.py). It must be the one that build_id.h or its build
# directory's cflags.txt name: a build that stopped before the link leaves the program of before under the new names. The
# CIA is written as <out>.part and gets its name after the last check: a refused or cut-off one never has it.
cd "$(dirname "$0")/../.." || exit 1
. "$PWD/tools/localenv.sh"
PY="${PYTHON:-python}"
MODE=80
OUT=
HW=
TEST=
REL=
while [ $# -gt 0 ]; do
  case "$1" in
    --o3ds-mode) MODE="$2"; shift 2 ;;
    --hwtest) HW=1; shift ;;
    --3d) echo "--3d is gone: the app shows 3D by the console's 3D slider; package it with build_cia.sh"; exit 1 ;;
    --fast|--fast-hwtest) echo "$1 is gone: build_cia.sh packages the app, build_cia.sh --hwtest the hardware test"; exit 1 ;;
    --test-build) TEST=1; shift ;;
    --release) REL=1; shift ;;
    -h|--help) sed -n '2,/^cd /p' tools/packaging/build_cia.sh | sed '$d'; exit 0 ;;
    -*) echo "unknown option $1"; exit 1 ;;
    *) OUT="$1"; shift ;;
  esac
done
case "$MODE" in 80|96) ;; *) echo "--o3ds-mode must be 80 or 96"; exit 1 ;; esac
[ -n "$REL" ] && [ -n "$TEST" ] && { echo "--release and --test-build together: a test build is never published"; exit 1; }
[ -n "$REL" ] && [ -n "$HW" ] && { echo "--release is for the play app: a hardware test is never published"; exit 1; }
[ -n "$REL" ] && [ "$MODE" != 80 ] && { echo "--release with --o3ds-mode 96: the release is the 80 MB mode's CIA"; exit 1; }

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
# The hardware test's RSF fields (R_TITLE, R_PRODUCT and R_UID go into the RSF: process name, at most 8 characters,
# product code, at most 16, UniqueId).
R_UID=
if [ -n "$HW" ]; then
  R_TITLE=SA3DShw; R_PRODUCT=CTR-H-SA3DSHW; R_UID=0xFF35F
fi
# Their build directories keep their own flags (build.sh); build_id.h is shared by the two and describes whichever
# was built last: it describes this app only if it is a build of the fast engine with (hwtest) or without (play)
# SA_HWTEST.
OWN=0
case "$FLAGS" in
  *SA_FAST_BUILD*) case "$FLAGS" in *SA_HWTEST*) [ "$KIND" = hwtest ] && OWN=1 ;; *) [ "$KIND" = play ] && OWN=1 ;; esac ;;
esac
if [ "$OWN" = 0 ]; then
  echo "note: build_id.h is from another build ('$FLAGS')"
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
  *-DSA_3D*) echo "the flags have SA_3D ('$FLAGS'): a build of the retired separate 3D game; rebuild with ./build.sh$FHINT"; exit 1 ;;
esac
# Test switches: everything in the flags but the switches build.sh sets. A benchmark or debug build packaged
# under the app's name would replace that CIA, so it needs --test-build.
SWITCHES=
for f in $FLAGS; do
  # -DSA_NO_FIXED_TABLES, -DSA_NO_GUEST_RAM: another layout of the memory (mem.h), the same build and title: name its CIA by hand
  # (tools/packaging/build_cia.sh --hwtest dist/sarecomp3ds-hwtest-nofixed.cia)
  case "$f" in -DSA_HWTEST|-DSA_UPDATE_OFFICIAL|-DSA_FAST_BUILD|-DSA_FAST_UNTIMED|-DSA_FAST_SLICES|-DSA_FAST_LINKS|-DSA_FAST_CLINKS|-DSA_NO_FIXED_TABLES|-DSA_NO_GUEST_RAM) ;; *) SWITCHES="$SWITCHES $f" ;; esac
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
[ ! -e $FDIR/unfinished ] || { echo "refused: the last ./build.sh$FHINT has not come to its end, $NAME.elf is the program of before: if it is not still at work, run it again and read what it says"; exit 1; }
SAYS=$("$PY" -I tools/packaging/elfid.py $NAME.elf) || { echo "refused: $NAME.elf does not say which build it is: run ./build.sh$FHINT again"; exit 1; }
EID=$(echo "$SAYS" | sed -n 1p)
EFLAGS=$(echo "$SAYS" | sed -n 2p)
if [ "$EFLAGS" != "$FLAGS" ] || { [ -n "$BID" ] && [ "$EID" != "$BID" ]; }; then
  echo "refused: $NAME.elf is not the program of the last build. It says    '$EID', flags '$EFLAGS'"
  echo "  the last build was to make '${BID:-(another app was built since)}', flags '$FLAGS'"
  echo "  That build did not get to its end: run ./build.sh$FHINT again and read what it says."
  exit 1
fi
BID=$EID
# devkitARM's binutils: $DEVKITARM is devkitPro's MSYS2 name (/opt/devkitpro/devkitARM), which Git Bash does not
# know, so the Windows install's own folder and PATH are tried too.
ARMBIN=
for c in "${DEVKITARM:+$DEVKITARM/bin}" "$(cygpath -u "${DEVKITPRO_WIN:-C:/devkitPro}" 2>/dev/null)/msys2/opt/devkitpro/devkitARM/bin" \
         /c/devkitPro/msys2/opt/devkitpro/devkitARM/bin "$(dirname "$(command -v arm-none-eabi-nm 2>/dev/null)" 2>/dev/null)"; do
  if [ -n "$c" ] && { [ -x "$c/arm-none-eabi-nm" ] || [ -x "$c/arm-none-eabi-nm.exe" ]; }; then ARMBIN="$c"; break; fi
done
NMB="${ARMBIN:-/nonexistent}/arm-none-eabi-nm"
# A hardware test has no update check (the Makefile links no network library into it): its ELF must not hold one.
if [ "$KIND" = hwtest ]; then
  NETSYM=$("$NMB" $NAME.elf 2>/dev/null | awk '$3 == "curl_easy_init" || $3 == "mbedtls_ssl_setup" || $3 == "socInit" || $3 == "AM_StartCiaInstall" || $3 == "amInit" { print $3 }')
  NMN=$("$NMB" $NAME.elf 2>/dev/null | wc -l)
  [ "$NMN" -gt 0 ] || { echo "refused: arm-none-eabi-nm read no symbol from $NAME.elf ($NMB)"; exit 1; }
  [ -z "$NETSYM" ] || { echo "refused: $NAME.elf is a hardware test with network code ($(echo $NETSYM)): rebuild with ./build.sh$FHINT"; exit 1; }
  echo "network code: none in $NAME.elf (no curl_easy_init, mbedtls_ssl_setup, socInit, amInit or AM_StartCiaInstall)"
fi
# Update now (update.c, step 2) is in a build only with SA_UPDATE_OFFICIAL (./build.sh --release) or, in a test build of
# the update check, SA_UPDATE_TEST_INSTALL; the ELF says which ("sarecomp3ds update install: ..."). A release needs the
# first and refuses the second; an official build is packaged only with --release (its checks are the release's).
case " $FLAGS " in
  *" -DSA_UPDATE_OFFICIAL "*) OFFICIAL=1 ;;
  *) OFFICIAL= ;;
esac
if [ -n "$REL" ]; then
  [ -n "$OFFICIAL" ] || { echo "refused: the build's flags lack SA_UPDATE_OFFICIAL ('$FLAGS'): build the release with ./build.sh --release${FHINT}"; exit 1; }
  IM=$("$PY" -I -c "import sys; d = open(sys.argv[1], 'rb').read(); print(d.count(b'sarecomp3ds update install: release\0'), d.count(b'sarecomp3ds update install: TEST BUILD\0'))" $NAME.elf)
  case "$IM" in
    "0 "*) echo "refused: $NAME.elf does not carry 'sarecomp3ds update install: release': rebuild with ./build.sh --release${FHINT}"; exit 1 ;;
  esac
  case "$IM" in
    *" 0") ;;
    *) echo "refused: $NAME.elf is a test build of Update now (SA_UPDATE_TEST_INSTALL): a test build is never published"; exit 1 ;;
  esac
  # a release is the program of a commit, and of the one that is checked out here
  case "$BID" in *-dirty\ *) echo "refused: $NAME.elf was built from files that are in no commit ('$BID'): commit them and run ./build.sh --release"; exit 1 ;; esac
  HAVE=$(git rev-parse -q --verify "${BID%% *}^{commit}" 2>/dev/null)
  [ -n "$HAVE" ] || { echo "refused: git knows no commit '${BID%% *}', which $NAME.elf says it was built from: a release is the program of a commit; see what git status says here, then run ./build.sh --release"; exit 1; }
  [ "$HAVE" = "$(git rev-parse HEAD)" ] || { echo "refused: $NAME.elf is the program of the commit '${BID%% *}', and another one is checked out here: run ./build.sh --release"; exit 1; }
  # a source file that git does not know is compiled like any other, and makes no "-dirty"
  NEW=$(git ls-files --others --exclude-standard -- source)
  [ -z "$NEW" ] || { echo "refused: these source files are in no commit: $(echo $NEW): commit them or take them away and run ./build.sh --release"; exit 1; }
  echo "update install: release (SA_UPDATE_OFFICIAL)"
elif [ -n "$OFFICIAL" ]; then
  echo "refused: this is a release build (SA_UPDATE_OFFICIAL, ./build.sh --release): package it with --release, or rebuild without --release"
  exit 1
elif [ "$KIND" = play ]; then
  # Without --release the program's own marker must agree with the flags too: a release build followed by a build
  # that failed before linking leaves the release program under plain flags, and a test build of Update now is
  # packaged only with --test-build.
  IM=$("$PY" -I -c "import sys; d = open(sys.argv[1], 'rb').read(); print(d.count(b'sarecomp3ds update install: release\0'), d.count(b'sarecomp3ds update install: TEST BUILD\0'))" $NAME.elf)
  case "$IM" in
    "0 "*) ;;
    *) echo "refused: $NAME.elf carries 'sarecomp3ds update install: release', but the flags are not a release build's ('$FLAGS'): it is not the program of these flags; rebuild with ./build.sh$FHINT"; exit 1 ;;
  esac
  case "$IM" in
    *" 0") ;;
    *) [ -n "$TEST" ] || { echo "refused: $NAME.elf is a test build of Update now (SA_UPDATE_TEST_INSTALL): package it with --test-build"; exit 1; } ;;
  esac
fi
if [ -n "$REL" ]; then
  # version.h's three numbers (its text SA_VERSION is made from them), and the ELF must carry that version's marker
  # (update.c's k_version_marker: "sarecomp3ds version X.Y.Z"), so a header raised after the build is caught
  VER=
  for p in MAJOR MINOR PATCH; do
    N=$(sed -n "s/^#define SA_VERSION_$p \([0-9][0-9]*\)$/\1/p" source/platform/3ds/version.h)
    [ -n "$N" ] || { echo "refused: no SA_VERSION_$p number in source/platform/3ds/version.h"; exit 1; }
    VER="$VER${VER:+.}$N"
  done
  MK=$("$PY" -I -c "import sys; print(open(sys.argv[1], 'rb').read().count(b'sarecomp3ds version ' + sys.argv[2].encode() + b'\0'))" $NAME.elf "$VER")
  [ "${MK:-0}" -gt 0 ] || { echo "refused: $NAME.elf does not carry 'sarecomp3ds version $VER': it was built before version.h said $VER; run ./build.sh$FHINT --release"; exit 1; }
  # the versions of the linked libraries must be the ones THIRD_PARTY_NOTICES.md names
  PL="$(cygpath -u "${DEVKITPRO_WIN:-C:/devkitPro}" 2>/dev/null || echo /c/devkitPro)/msys2/opt/devkitpro/portlibs/3ds/include"
  for lv in "curl:$(sed -n 's/^#define LIBCURL_VERSION "\(.*\)"$/\1/p' "$PL/curl/curlver.h" 2>/dev/null)" \
            "Mbed TLS:$(sed -n 's/^#define MBEDTLS_VERSION_STRING  *"\(.*\)"$/\1/p' "$PL/mbedtls/version.h" 2>/dev/null)" \
            "zlib:$(sed -n 's/^#define ZLIB_VERSION "\(.*\)"$/\1/p' "$PL/zlib.h" 2>/dev/null)"; do
    L=${lv%%:*}; V=${lv#*:}
    [ -n "$V" ] || { echo "refused: the installed $L headers' version could not be read under $PL"; exit 1; }
    grep -q "^### $L $V " THIRD_PARTY_NOTICES.md || { echo "refused: the installed $L is $V, THIRD_PARTY_NOTICES.md names another version: update its section"; exit 1; }
  done
  for k in UPD_KEY_K1 UPD_KEY_K2; do
    KV=$(sed -n "s/^#define $k \"\([0-9a-fA-F]*\)\"$/\1/p" source/platform/3ds/update_source.h)
    [ ${#KV} = 64 ] || { echo "refused: $k in source/platform/3ds/update_source.h is not 64 hex digits"; exit 1; }
    case "$KV" in *[1-9a-fA-F]*) ;; *) echo "refused: $k in source/platform/3ds/update_source.h is zeros: the keys are not set, this build has no update check"; exit 1 ;; esac
    # the ELF must have been built with these keys (update.c keeps their text), not with the header of before
    IN=$("$PY" -I -c "import sys; print(open(sys.argv[1], 'rb').read().count(sys.argv[2].encode()))" $NAME.elf "$KV")
    [ "${IN:-0}" -gt 0 ] || { echo "refused: $NAME.elf was not built with update_source.h's $k: run ./build.sh$FHINT --release"; exit 1; }
  done
  # one game, one update name; the notice's sarecomp3ds-3d line (the retired 3D game's) stays at 0.2.0 for good
  MNAME=sarecomp3ds; TAG="v$VER"
  HLINE=$(grep -m1 '^## [0-9]*\.[0-9]*\.[0-9]* - ' CHANGELOG.md)
  HEAD=$(echo "$HLINE" | sed -n 's/^## \([0-9]*\.[0-9]*\.[0-9]*\) - .*$/\1/p')
  [ "$HEAD" = "$VER" ] || { echo "refused: version.h says $VER, CHANGELOG.md's first $MNAME heading says '${HEAD:-none}'"; exit 1; }
  echo "$HLINE" | grep -q ' - [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]$' || { echo "refused: the CHANGELOG heading '$HLINE' has no release date (YYYY-MM-DD)"; exit 1; }
  # a release carries the maintainer's banner picture (or its layers) and banner sound, never the drawn fallback
  if [ -z "$SA_BANNER_IMAGE$SA_BANNER_BACK$SA_BANNER_FRONT" ] && [ ! -f assets/banner.png ]; then
    echo "refused: no banner picture (assets/banner.png, SA_BANNER_IMAGE or SA_BANNER_BACK/FRONT): a release never has the drawn text banner"; exit 1
  fi
  if [ -z "$SA_BANNER_SOUND" ] && [ ! -f assets/banner_sound.wav ]; then
    echo "refused: no banner sound (assets/banner_sound.wav or SA_BANNER_SOUND): a release never has the silent one"; exit 1
  fi
  [ -f assets/icon.png ] || { echo "refused: no assets/icon.png: the build took the drawn icon (the Makefile's fallback)"; exit 1; }
  [ -n "$SA_UPDATE_MANIFEST" ] || { echo "refused: SA_UPDATE_MANIFEST is not set (tools/local.env: manifest-v1.txt of the update-manifest branch)"; exit 1; }
  [ -f "$SA_UPDATE_MANIFEST" ] || { echo "refused: no manifest at $SA_UPDATE_MANIFEST"; exit 1; }
  CUR=$("$PY" -I tools/packaging/update_manifest.py current "$MNAME") || { echo "refused: the manifest could not be read"; exit 1; }
  if [ -n "$CUR" ]; then
    NEWER=$("$PY" -I -c "import sys; k = lambda v: tuple(int(x) for x in v.split('.')); print(1 if k(sys.argv[1]) > k(sys.argv[2]) else 0)" "$VER" "$CUR")
    [ "$NEWER" = 1 ] || { echo "refused: version $VER is not greater than the manifest's $MNAME $CUR"; exit 1; }
  fi
  # last, because it takes the longest: tools/layout/coldsplit.py moves the blocks of the functions about, and this very file must
  # have been proven the compiler's own program. Every build makes another file, also one of the same commit
  "$PY" -I tools/layout/coldsplit_check.py --proven $NAME.elf || {
    echo "refused: $NAME.elf is not a program that was proven (docs/design/code-order.md, \"The proof\"). Build it with ./build.sh --release -j2 RAWTWIN=1, run"
    echo "  python -I tools/layout/coldsplit_check.py $NAME-raw.elf $NAME.elf --plant 50, and build nothing between that and this"; exit 1; }
  echo "release: $MNAME version $VER (CHANGELOG heading equal; manifest has ${CUR:-no line for it}), tag $TAG"
fi
if [ -z "$OUT" ]; then
  OUT="dist/$NAME$SUFFIX"
  [ "$MODE" = 96 ] && OUT="$OUT-96mb"
  OUT="$OUT.cia"
fi
mkdir -p dist build/elf "$(dirname "$OUT")"
echo "build id: $BID (${KIND}${TEST:+, test build}, flags '${FLAGS}'), Old 3DS mode ${MODE} MB, makerom $MAKEROM"

RSF=cia/sarecomp3ds.rsf
if [ -n "$R_UID" ]; then
  # The hardware test's RSF: cia/sarecomp3ds.rsf with its own process name, product code and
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
  # The hardware test has no update check: its access list loses those services (by the kind, never by the
  # title ID).
  if [ "$KIND" = hwtest ]; then
    sed -i -e '/^    - ac:u$/d' -e '/^    - am:net$/d' -e '/^    - soc:U$/d' -e '/^    - ssl:C$/d' "$RSF"
    ! grep -q -E '^    - (ac:u|am:net|soc:U|ssl:C)$' "$RSF" || { echo "could not remove the update check's services from $RSF"; exit 1; }
  fi
fi
[ "$KIND" = hwtest ] && [ "$RSF" = cia/sarecomp3ds.rsf ] && { echo "a hardware test needs its own RSF"; exit 1; }
if [ "$MODE" = 96 ]; then
  RSF96=dist/$NAME-96mb.rsf
  sed 's/^\(  SystemMode  *: \)80MB/\196MB/' "$RSF" > "$RSF96"
  grep -q "SystemMode  *: 96MB" "$RSF96" || { echo "could not switch SystemMode in $RSF96"; exit 1; }
  RSF=$RSF96
fi

KEEP=build/elf/$(echo "$BID" | tr ' :' '_-')-$KIND${TEST:+-test}-$(sha256sum < $NAME.elf | cut -c1-8).elf
cp $NAME.elf "$KEEP.part" && mv -f "$KEEP.part" "$KEEP" && echo "elf copy: $KEEP"
SIZE=$("${ARMBIN:-/nonexistent}/arm-none-eabi-size" $NAME.elf 2>/dev/null | tail -1)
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
# Only the chip may write video memory, where the top screen's pictures lie (source/platform/3ds/fbvram.c): a write by the
# processor ends the game on a console and shows in no run on the PC. Every way to it in this program must be a known one.
"$PY" -I tools/packaging/vramcheck.py $NAME.elf || { echo "refused: read what vramcheck.py names; if nothing of it writes, add it to the script's lists"; exit 1; }
grep -q "^  EnableCompress  *: false" "$RSF" || { echo "$RSF: EnableCompress must be false (the code is too big for the BLZ length field)"; exit 1; }
echo "makerom..."
PART="$OUT.part"
rm -f "$OUT" "$PART"
"$MAKEROM" -f cia -o "$PART" -target t -exefslogo -rsf "$RSF" -elf $NAME.elf \
    -icon $NAME.smdh -banner dist/$NAME$SUFFIX.bnr || exit 1
echo "$OUT: $(wc -c < "$PART" | tr -d ' ') bytes; it gets this name when the two checks have passed"
bad() { echo "CIA CHECK FAILED: $PART must not go to a console"; exit 1; }
"$PY" -I tools/packaging/ciainfo.py "$PART" --services $KIND || bad
# The CIA's code must be the ELF's, byte for byte, as the console's loader will see it (compressed
# code past 16 MiB wrapped the BLZ length and every CIA crashed at its first instruction).
"$PY" -I tools/packaging/ciacheck.py "$PART" $NAME.elf || bad
mv -f "$PART" "$OUT" || exit 1
if [ -n "$REL" ]; then
  CSZ=$(wc -c < "$OUT" | tr -d ' ')
  CSHA=$(sha256sum "$OUT" | cut -d' ' -f1)
  echo "version $VER"
  echo "manifest line: game $MNAME $VER $CSZ $CSHA $TAG/$(basename "$OUT")"
fi
