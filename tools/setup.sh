#!/bin/bash
# From your disc to the files for the SD card, in one command (docs/BUILDING.md, part 1).
#
# usage: tools/setup.sh "<path to your .gdi>" [--quick] [--snapshot DIR] [--sd DIR] [--check]
#        tools/setup.sh                        again later: the disc comes from tools/local.env
#
#   --quick          a first playable set sooner: three short warp-bot chains instead of all (tools/make_set.sh
#                    --quick). Run setup.sh again later without it to add the rest
#   --snapshot DIR   the folder with postpal-main-ram.bin and boot.bin (default: SA_CONTENT, else the newest folder
#                    the Sonic Adventure Recompiled installer wrote, else the one this script makes from your disc in
#                    build/snapshot)
#   --sd DIR         put the SD card's files into DIR instead of dist/sdcard (for example the card itself, E:/).
#                    Only adds or replaces this app's files; never deletes anything there
#   --check          check the programs, the disc and the snapshot, then stop (when no snapshot is given or found,
#                    this makes it from the disc first, as a full run does)
#
# The steps, in order; each one is skipped or resumes when its work is done, so after a stop or Ctrl+C run the same
# command again:
#   programs   every program this needs; for a missing one it prints how to install it and stops
#   disc       the .gdi, its tracks and the release (the European one; tools/disc/checkdisc.py)
#   snapshot   the RAM snapshot (step_snapshot below)
#   settings   writes tools/local.env when there is none (never changes an existing one)
#   set        tools/make_set.sh: the generated code from your disc (the long step)
#   app        ./build.sh, skipped while dist/sarecomp3ds.cia is newer than every source file
#   cia        tools/packaging/build_cia.sh: dist/sarecomp3ds.cia
#   sdcard     dist/sdcard laid out like the SD card: cias/sarecomp3ds.cia and 3ds/sarecomp/ with sa.gdi, its
#              tracks and postpal-main-ram.bin (tracks are hard links when they are on the same drive, else copies)
# Nothing here opens a network connection or downloads anything. Logs of the long steps: build/make_set/.
set -u
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD

QUICK=
CHECK=
SD=
DISC=
SNAP=
while [ $# -gt 0 ]; do
  case "$1" in
    --quick) QUICK=--quick; shift ;;
    --check) CHECK=1; shift ;;
    --sd) SD="${2:?--sd needs a folder}"; shift 2 ;;
    --snapshot) SNAP="${2:?--snapshot needs a folder}"; shift 2 ;;
    -h|--help) sed -n '2,/^set -u/p' "$0" | sed '$d'; exit 0 ;;
    -*) echo "setup.sh: unknown option $1 (--help lists the options)" >&2; exit 1 ;;
    *) [ -z "$DISC" ] || { echo "setup.sh: two disc paths: '$DISC' and '$1' (put a path with spaces in quotes)" >&2; exit 1; }
       DISC=$1; shift ;;
  esac
done

say() { echo "[$(date +%H:%M)] $*"; }
stop() { echo; echo "setup.sh: $*" >&2; exit 1; }
again() { echo "setup.sh: stopped at the $1 step. Fix what it says, then run the same command again: finished work is kept." >&2; exit 1; }

# A disc or snapshot given here wins over tools/local.env (a variable already set wins over the file).
if [ -n "$DISC" ]; then
  case "$DISC" in
    *.[cC][hH][dD]) stop "a .chd must be turned into a .gdi first: chdman extractcd -i \"$DISC\" -o sa.gdi" ;;
    *.[cC][dD][iI]|*.[cC][uU][eE]|*.[iI][sS][oO]) stop "only a .gdi with its track files works (docs/MODS.md, \"Accepted disc images\")" ;;
  esac
  if [ ! -f "$DISC" ]; then
    case "$DISC" in
      *[/\\]*) ;;
      ?:*) stop "no file $DISC. Put a Windows path in quotes: tools/setup.sh \"C:\\games\\sa\\sa.gdi\"" ;;
    esac
    stop "no file $DISC"
  fi
  SA_GDI=$(cygpath -m "$(cd "$(dirname "$DISC")" && pwd)/$(basename "$DISC")"); export SA_GDI
fi
if [ -n "$SNAP" ]; then
  [ -d "$SNAP" ] || stop "no folder $SNAP (--snapshot)"
  SA_CONTENT=$(cygpath -m "$(cd "$SNAP" && pwd)"); export SA_CONTENT
fi
HAD_ENV=0
[ -f tools/local.env ] && HAD_ENV=1
. "$REPO/tools/localenv.sh"

# ---------------------------------------------------------------- programs
MISSING=0
need() { MISSING=1; echo; echo "MISSING: $1"; shift; for l in "$@"; do echo "  $l"; done; }
step_programs() {
  say "programs: checking"
  case "$(uname -s)" in
    MINGW*|MSYS*) ;;
    *) stop "run this in Git Bash (Git for Windows): the tools need Windows and its bash" ;;
  esac

  # Python 3.8 or later with numpy (tools/recomp/sh4static.py); Pillow only for your own banner pictures
  PY=
  local p q
  for p in "${PYTHON:-}" "${SA_PYTHON:-}" python python3 py; do
    [ -n "$p" ] || continue
    q=$(command -v "$p" 2>/dev/null) || continue
    "$q" -c 'import sys; sys.exit(sys.version_info < (3, 8))' > /dev/null 2>&1 && { PY=$q; break; }
  done
  if [ -z "$PY" ]; then
    need "Python 3 (3.12 is tested)" "winget install --id Python.Python.3.12 -e" \
         "or the installer from python.org, with \"Add python.exe to PATH\" ticked. Then open a new Git Bash."
  elif ! "$PY" -c 'import numpy' > /dev/null 2>&1; then
    need "the Python package numpy" "\"$PY\" -m pip install -r tools/requirements.txt"
  else
    export PYTHON="$PY" SA_PYTHON="$PY"
    echo "  python: $PY ($("$PY" -c 'import sys, numpy; print(sys.version.split()[0], "numpy", numpy.__version__)'))"
  fi

  # devkitPro: its MSYS2 runs make; devkitARM, libctru, citro3d and picasso inside it
  local dkp=${DEVKITPRO_WIN:-C:/devkitPro}
  local dkpu; dkpu=$(cygpath -u "$dkp")
  if [ ! -x "$dkpu/msys2/usr/bin/bash.exe" ]; then
    need "devkitPro with the 3DS tools" \
         "Run the devkitPro installer (https://github.com/devkitPro/installer/releases), install into C:\\devkitPro" \
         "and tick the 3DS development components. Elsewhere: set DEVKITPRO_WIN in tools/local.env."
  else
    local miss
    miss=$(MSYSTEM=MSYS "$dkpu/msys2/usr/bin/bash.exe" -lc '
      for f in /opt/devkitpro/devkitARM/bin/arm-none-eabi-gcc.exe /opt/devkitpro/libctru/lib/libctru.a \
               /opt/devkitpro/libctru/lib/libcitro3d.a /opt/devkitpro/tools/bin/picasso.exe /usr/bin/make.exe; do
        [ -f "$f" ] || echo "$f"
      done' 2>&1)
    if [ -n "$miss" ]; then
      need "devkitPro's 3DS packages (missing: $(echo $miss))" \
           "\"$dkp/msys2/usr/bin/bash.exe\" -lc \"pacman -S --needed 3ds-dev\""
    else
      echo "  devkitPro: $dkp (devkitARM, libctru, citro3d, picasso)"
    fi
    # the update check's libraries (the play apps link them; the hardware tests do not): 3ds-curl brings 3ds-mbedtls
    # and 3ds-zlib with it
    miss=$(MSYSTEM=MSYS "$dkpu/msys2/usr/bin/bash.exe" -lc '
      for f in /opt/devkitpro/portlibs/3ds/lib/libcurl.a /opt/devkitpro/portlibs/3ds/lib/libmbedtls.a \
               /opt/devkitpro/portlibs/3ds/lib/libmbedx509.a /opt/devkitpro/portlibs/3ds/lib/libmbedcrypto.a \
               /opt/devkitpro/portlibs/3ds/lib/libz.a; do
        [ -f "$f" ] || echo "$f"
      done' 2>&1)
    if [ -n "$miss" ]; then
      need "devkitPro's 3DS curl, Mbed TLS and zlib, for the update check (missing: $(echo $miss))" \
           "\"$dkp/msys2/usr/bin/bash.exe\" -lc \"pacman -S --needed 3ds-curl\""
    else
      echo "  devkitPro libraries: 3ds-curl, 3ds-mbedtls, 3ds-zlib"
    fi
  fi

  # clang for the PC runner: CLANG, else clang on PATH, else Visual Studio's (vswhere), else LLVM's own folder
  local cl= vsw="/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" vsinst=
  if [ -n "${CLANG:-}" ]; then
    cl=$CLANG
    [ -f "$cl" ] || command -v "$cl" > /dev/null 2>&1 || { need "clang: CLANG names $CLANG, which is not there" \
      "Fix or empty CLANG in tools/local.env."; cl=; }
  else
    cl=$(command -v clang 2>/dev/null) ||
    { [ -x "$vsw" ] && cl=$("$vsw" -latest -products '*' -find 'VC/Tools/Llvm/x64/bin/clang.exe' 2>/dev/null | head -1 | tr -d '\r') && [ -n "$cl" ]; } ||
    { [ -f "/c/Program Files/LLVM/bin/clang.exe" ] && cl="/c/Program Files/LLVM/bin/clang.exe"; } || cl=
    [ -n "$cl" ] && cl=$(cygpath -u "$cl")
  fi
  local vsline='winget install --id Microsoft.VisualStudio.2022.BuildTools -e --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.Llvm.Clang --includeRecommended"'
  if [ -z "$cl" ]; then
    [ -n "${CLANG:-}" ] || need "clang with Visual Studio's C++ build tools (for the PC runner)" "$vsline" \
      "or, in the Visual Studio Installer, the \"Desktop development with C++\" workload with \"C++ Clang tools for Windows\"."
  else
    mkdir -p build/setup
    printf '#include <stdio.h>\nint main(void) { printf("ok\\n"); return 0; }\n' > build/setup/cc_test.c
    if "$cl" -O2 -std=c11 build/setup/cc_test.c -o build/setup/cc_test.exe > build/setup/cc_test.log 2>&1 &&
       [ "$(build/setup/cc_test.exe | tr -d '\r')" = ok ]; then
      CLANG=$(cygpath -m "$cl"); export CLANG
      echo "  clang: $CLANG"
    else
      need "a clang that can build a Windows program ($cl failed: build/setup/cc_test.log)" \
           "It needs Visual Studio's C++ build tools and the Windows SDK:" "$vsline"
    fi
  fi

  # makerom: MAKEROM, else on PATH, else makerom.exe in this folder, devkitPro's tools or %LOCALAPPDATA%/SARecomp/tools
  local mk= c la
  if [ -n "${MAKEROM:-}" ]; then
    mk=$MAKEROM
    [ -f "$mk" ] || command -v "$mk" > /dev/null 2>&1 || { need "makerom: MAKEROM names $MAKEROM, which is not there" \
      "Fix or empty MAKEROM in tools/local.env."; mk=; MAKEROM_BAD=1; }
  else
    mk=$(command -v makerom 2>/dev/null) || mk=
    la=$(cygpath -u "${LOCALAPPDATA:-$USERPROFILE/AppData/Local}" 2>/dev/null)
    for c in "$REPO/makerom.exe" "$dkpu/tools/bin/makerom.exe" "$dkpu/msys2/opt/devkitpro/tools/bin/makerom.exe" \
             "$la/SARecomp/tools/makerom.exe"; do
      [ -n "$mk" ] && break
      [ -f "$c" ] && mk=$c
    done
  fi
  if [ -n "$mk" ]; then
    MAKEROM=$(cygpath -m "$mk"); export MAKEROM
    echo "  makerom: $MAKEROM"
  elif [ -z "${MAKEROM_BAD:-}" ]; then
    need "makerom v0.19.0 (makes the CIA)" \
         "Download the Windows zip of makerom v0.19.0 from https://github.com/3DSGuy/Project_CTR/releases" \
         "and put makerom.exe into this folder: $(cygpath -w "$REPO")"
  fi

  # space and memory: warnings only
  local free; free=$(df -Pm . 2>/dev/null | awk 'NR == 2 { print $4 }')
  [ -n "$free" ] && [ "$free" -lt 4000 ] &&
    echo "  WARNING: $free MB free on this drive; the generated code and the build need about 2 GB, a copy of the disc 1.2 GB more"
  local memk; memk=$(awk '/^MemTotal:/ { print $2 }' /proc/meminfo 2>/dev/null)
  JOBS=-j2
  if [ -n "$memk" ] && [ "$memk" -lt 7500000 ]; then
    JOBS=-j1
    echo "  note: $((memk / 1024)) MB of memory: the app builds one file at a time (-j1)"
  fi

  [ "$MISSING" = 0 ] || { echo; stop "install what is MISSING above, open a new Git Bash, then run the same command again."; }
}

# ---------------------------------------------------------------- disc
step_disc() {
  [ -n "${SA_GDI:-}" ] || stop "give your disc: tools/setup.sh \"C:/path/to/sa.gdi\" (the .gdi with its track files next to it)"
  say "disc: checking $SA_GDI"
  "$PYTHON" -I tools/disc/checkdisc.py --gdi "$SA_GDI" | sed 's/^/  /'
  [ "${PIPESTATUS[0]}" = 0 ] || again disc
}

# ---------------------------------------------------------------- snapshot
# The RAM snapshot (postpal-main-ram.bin, plus boot.bin for the PC steps). A folder that holds one wins: --snapshot,
# SA_CONTENT, or the newest one the installer of the PC project Sonic Adventure Recompiled wrote on this PC (the
# maintainer's references were made on that one). With none, the PC runner makes it from the disc (SA_COLDBOOT,
# source/core/hw/coldboot.c) into build/snapshot, with an interpreter-only runner (an empty table folder: no
# generated code needed), about a minute with the runner build; the 3DS apps' first start makes the same file.
step_snapshot() {
  say "snapshot: looking for the RAM snapshot"
  sa_content   # CONTENT: SA_CONTENT (--snapshot, tools/local.env), else the installer's newest content-* folder,
               # else build/snapshot (checked below like a folder this run makes)
  [ -n "$CONTENT" ] && [ "$(cd "$CONTENT" 2>/dev/null && pwd)" = "$REPO/build/snapshot" ] && CONTENT=
  if [ -z "$CONTENT" ]; then
    CONTENT=$REPO/build/snapshot
    # one made here by an earlier run counts only when it is whole and the expected image (an interrupted run can
    # leave a short or a different one); what a failed run leaves (the image, its diagnosis dump) goes
    local made="postpal-main-ram.bin postpal-main-ram.bin.tmp boot.bin ip.bin coldboot-ram-at-end.bin
                coldboot-ram-different.bin coldboot-cpu.txt coldboot-io.txt"
    if [ -f "$CONTENT/postpal-main-ram.bin" ] && [ -f "$CONTENT/boot.bin" ] &&
       ! "$PYTHON" -I tools/disc/checkdisc.py --snapshot "$(cygpath -m "$CONTENT")" --prepared > /dev/null 2>&1; then
      say "snapshot: the one an earlier run left in build/snapshot is not whole; making it again"
      (cd "$CONTENT" && rm -f $made)
    fi
    if [ ! -f "$CONTENT/postpal-main-ram.bin" ] || [ ! -f "$CONTENT/boot.bin" ]; then
      say "snapshot: none given or found; making it from your disc (about a minute, most of it building the PC runner)"
      mkdir -p build/snapshot-runner "$CONTENT" || again snapshot
      (cd "$CONTENT" && rm -f $made)
      RECOMP_DIR=build/snapshot-runner/none OUT=build/snapshot-runner/sarecomp-host.exe \
        tools/run_host.sh --build-only > build/snapshot-runner/build.log 2>&1 ||
        { tail -5 build/snapshot-runner/build.log; echo "  (the whole log: build/snapshot-runner/build.log)"; again snapshot; }
      SA_COLDBOOT="$(cygpath -m "$CONTENT")" build/snapshot-runner/sarecomp-host.exe x "$SA_GDI" \
        > build/snapshot-runner/coldboot.log 2>&1 ||
        { tail -5 build/snapshot-runner/coldboot.log; echo "  (the whole log: build/snapshot-runner/coldboot.log)"
          (cd "$CONTENT" && rm -f $made); again snapshot; }
      grep -q 'expected [0-9A-F]*: equal' build/snapshot-runner/coldboot.log ||
        { grep 'coldboot: stop' build/snapshot-runner/coldboot.log; echo "  the snapshot made from this disc is not the expected one";
          (cd "$CONTENT" && rm -f $made); again snapshot; }
      echo "  made $CONTENT/postpal-main-ram.bin"
    fi
  fi
  CONTENT=$(cygpath -m "$CONTENT")
  "$PYTHON" -I tools/disc/checkdisc.py --snapshot "$CONTENT" | sed 's/^/  /'
  [ "${PIPESTATUS[0]}" = 0 ] || again snapshot
  SA_CONTENT=$CONTENT; export SA_CONTENT
}

# ---------------------------------------------------------------- settings
step_settings() {
  if [ "$HAD_ENV" = 1 ]; then
    say "settings: tools/local.env is there (kept as it is)"
    return
  fi
  local common
  common=$(git rev-parse --path-format=absolute --git-common-dir 2>/dev/null)
  if [ -n "$common" ] && [ -f "$common/../tools/local.env" ] && ! [ "$common/../tools/local.env" -ef tools/local.env ]; then
    say "settings: this worktree uses the main checkout's tools/local.env (none written here)"
    return
  fi
  esc() { printf '%s' "$1" | sed 's/[&|\\]/\\&/g'; }
  { echo "# Written by tools/setup.sh on $(date +%Y-%m-%d). Yours to edit: setup.sh never changes this file again."
    sed -e "s|^SA_GDI=.*|SA_GDI=$(esc "$SA_GDI")|" -e "s|^SA_CONTENT=.*|SA_CONTENT=$(esc "$SA_CONTENT")|" \
        -e "s|^CLANG=.*|CLANG=$(esc "$CLANG")|" -e "s|^MAKEROM=.*|MAKEROM=$(esc "$MAKEROM")|" tools/local.env.example
  } > tools/local.env.part && mv tools/local.env.part tools/local.env || stop "could not write tools/local.env"
  say "settings: wrote tools/local.env (your disc, snapshot, clang and makerom)"
}

# ---------------------------------------------------------------- how long
chain_names() { sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$1" | cut -d'|' -f1 | tr -d ' \r'; }
app_fresh() {
  [ -f dist/sarecomp3ds.cia ] && [ -f sarecomp3ds.elf ] || return 1
  [ -z "$(find source Makefile cia -type f -newer dist/sarecomp3ds.cia ! -name build_id.h -print -quit 2>/dev/null)" ]
}
estimate() {
  local chains=tools/recomp/chains.txt n=0 left=0 name
  [ -n "$QUICK" ] && chains=tools/recomp/chains-quick.txt
  for name in $(chain_names "$chains"); do
    n=$((n + 1))
    grep -q '^exit 0,' "build/cov/${name}_trace/done.txt" 2>/dev/null || left=$((left + 1))
  done
  if [ ! -f build/trace/start40.satb ]; then
    if [ -n "$QUICK" ]; then echo "about 45 minutes"; else echo "one and a half to three hours"; fi
  elif [ "$left" -gt 0 ]; then
    echo "about $((left * 7 / 2 + 25)) minutes ($left of $n warp-bot chains left to play)"
  elif [ ! -f source/recomp_fast/recomp_table.c ] || [ ! -f build/make_set/links.sig ] || [ ! -f source/recomp/hidden_table.inc ] ||
       [ ! -f source/recomp_fast/recomp_whole.c ] || [ -n "$(find tools/recomp -name 'sh4*.py' -newer build/make_set/generate.sig 2>/dev/null)" ]; then
    echo "about 20 to 30 minutes"
  elif app_fresh; then
    echo "a minute"
  else
    echo "5 to 10 minutes"
  fi
}

# ---------------------------------------------------------------- set, app, cia
step_set() {
  say "set: tools/make_set.sh${QUICK:+ $QUICK} (the PC plays the game and turns its code into C)"
  SA_SETUP=1 tools/make_set.sh $QUICK || again set
}
BUILT=0
step_app() {
  if app_fresh; then say "app: dist/sarecomp3ds.cia is newer than every source file (delete it to build again)"; return; fi
  say "app: ./build.sh $JOBS (up to 10 minutes)"
  ./build.sh "$JOBS" > build/setup/build.log 2>&1 || { tail -20 build/setup/build.log; echo "(log: build/setup/build.log)"; again app; }
  grep -m1 '^build id:' build/setup/build.log | sed 's/^/  /'
  BUILT=1
}
step_cia() {
  if [ "$BUILT" = 0 ] && [ -f dist/sarecomp3ds.cia ]; then say "cia: dist/sarecomp3ds.cia is up to date"; return; fi
  say "cia: tools/packaging/build_cia.sh"
  tools/packaging/build_cia.sh > build/setup/cia.log 2>&1 || { tail -20 build/setup/cia.log; echo "(log: build/setup/cia.log)"; again cia; }
  grep -m1 '^ciacheck:' build/setup/cia.log | sed 's/^/  /'
}

# ---------------------------------------------------------------- sdcard
# put SRC DST [track]: DST becomes a copy of SRC, through DST.part, so a cut-off copy is never taken for a finished
# one. A track (the disc's tracks never change) is kept when DST has its size already, and is a hard link instead of
# a copy when SRC and DST are on the same drive (no second 1.2 GB). Nothing is ever written into SRC.
put() {
  local src=$1 dst=$2 track=${3:-}
  rm -f "$dst.part"
  if [ -n "$track" ]; then
    [ -f "$dst" ] && [ "$(stat -c %s "$src")" = "$(stat -c %s "$dst")" ] && return 0
    echo "  $(basename "$dst") ($(( $(stat -c %s "$src") >> 20 )) MB)"
    ln "$src" "$dst.part" 2> /dev/null || cp "$src" "$dst.part" || return 1
  else
    cp "$src" "$dst.part" || return 1
  fi
  mv -f "$dst.part" "$dst"
}
step_sdcard() {
  local out=dist/sdcard
  if [ -n "$SD" ]; then
    out=$(cygpath -u "$SD"); out=${out%/}
    [ -d "$out/" ] || stop "no folder $SD (--sd)"
  fi
  say "sdcard: the files for the SD card go into $(cygpath -m "$out")"
  mkdir -p "$out/3ds/sarecomp" "$out/cias" || stop "cannot write into $out"
  put dist/sarecomp3ds.cia "$out/cias/sarecomp3ds.cia" || again sdcard
  put "$SA_CONTENT/postpal-main-ram.bin" "$out/3ds/sarecomp/postpal-main-ram.bin" || again sdcard
  put "$SA_GDI" "$out/3ds/sarecomp/sa.gdi" || again sdcard
  local t tracks
  tracks=$("$PYTHON" -I tools/disc/checkdisc.py --gdi "$SA_GDI" --tracks | tr -d '\r') || again sdcard
  while IFS= read -r t; do
    [ -n "$t" ] || continue
    put "$t" "$out/3ds/sarecomp/$(basename "$t")" track || again sdcard
  done <<< "$tracks"
  SDSIZE=$(du -sm "$out" 2>/dev/null | cut -f1)
  SDOUT=$(cygpath -w "$(cd "$out" && pwd)")
}

T0=$(date +%s)
step_programs
step_disc
step_snapshot
say "setup: $(estimate) from here$( [ -z "$QUICK" ] || echo ' (--quick)')"
[ -z "$CHECK" ] || { say "setup: the checks passed (--check: stopping here)"; exit 0; }
step_settings
step_set
step_app
step_cia
step_sdcard
cat << EOF

[$(date +%H:%M)] setup: done in $(( ($(date +%s) - T0 + 30) / 60 )) min. What is left, on the 3DS:

  1. Copy everything inside
       $SDOUT
     to the root of your SD card ($SDSIZE MB; its 3ds and cias folders merge with the ones there).
  2. Sound needs sdmc:/3ds/dspfirm.cdc. If your card does not have it, run DSP1 once from the
     Homebrew Launcher (https://github.com/zoogie/DSP1).
  3. In FBI, open SD, then cias, choose sarecomp3ds.cia and "Install CIA".
  4. Start "Sonic Adventure" from the HOME Menu.

Never share these files: they are made from your disc.
EOF
