#!/bin/sh
# Build the 3DS homebrew (.3dsx) with devkitPro's msys2 + devkitARM (Windows: Git Bash or msys2).
#
# GNU make cannot cope with spaces in paths. When the checkout's path has a space, the build maps the project to
# a free drive letter with `subst` for the duration of the build (and removes the mapping at the end); a path
# without spaces is built where it is.
#
# usage: ./build.sh [--hwtest] [make args...]            e.g. ./build.sh -j2, ./build.sh clean
#        ./build.sh                              (the app: sarecomp3ds.3dsx, .elf and .smdh, objects in build/3ds-fast)
#        ./build.sh --hwtest                     (the hardware test: sarecomp3ds-hwtest.3dsx, .elf and .smdh, objects in
#                                                 build/3ds-fast-hwtest; docs/CONSOLE_TESTING.md)
#        ./build.sh --release                    (a play app to publish: adds -DSA_UPDATE_OFFICIAL, which turns on Update
#                                                 now, the update's download and install; no EXTRA_CFLAGS, never with
#                                                 --hwtest; tools/packaging/build_cia.sh --release requires it)
#        EXTRA_CFLAGS="-DSA_AUTOSTART -DPVR_NO_FOG" ./build.sh   (test switches)
#        ./build.sh EXTRA_CFLAGS=-DSA_AUTOSTART  (the same as the environment form: recorded in build_id.h)
#        ./build.sh --help                       (this text)
# Both apps run the fast engine (-DSA_FAST_BUILD; docs/design/fast-apps.md); --hwtest adds -DSA_HWTEST. build.sh
# sets those two itself: EXTRA_CFLAGS may not contain them. The 3D picture is part of every app (it follows the
# console's 3D slider; docs/design/stereo-3d.md): there is no 3D build. When source/recomp_fast/ (the fast set) exists it also
# adds -DSA_FAST_UNTIMED and the set's -DSA_FAST_SLICES, -DSA_FAST_LINKS and -DSA_FAST_CLINKS; without it the apps
# link the exact set source/recomp, or no generated code at all (interpreter only). SA_FAST_TABLES=exact keeps the
# exact set, SA_NO_LINKS=1 leaves out the direct links, SA_FAST_NOSLICE=1 builds a set without slices (a test only).
# Jobs: make runs with -j2 unless a job count is given (-jN, --jobs=N). One compile of a generated recomp file or of
# arm7.c needs up to about 3.5 GB of RAM: more jobs only on a PC with the memory for them.
# The arguments reach make as they are (each one a single argument); EXTRA_CFLAGS may not contain " or \ (it is
# written into build_id.h as a C string). EXTRA_CFLAGS and make's arguments are trusted input: make and the compile
# commands interpret them (a flags variable is code by nature), so never build with flags or arguments copied from an
# untrusted source.
# Settings (environment, else tools/local.env): DEVKITPRO_WIN (devkitPro's folder, default C:/devkitPro),
# SA_PYTHON, SA_BUILD_SLOTS, SA_BUILD_SLOTS_DIR (below), SA_OBJCACHE=0 (no store of compiled objects), SA_OBJCACHE_DIR
# and SA_OBJCACHE_MB (its folder and size: tools/objbuild.py).
# With the folder build/blockorder (tools/layout/order_regen.sh; docs/design/code-order.md) the code inside the functions
# is put in the order counted in the game; SA_BLOCKORDER=0 builds as without the folder.
# make does not track EXTRA_CFLAGS. Each build directory therefore keeps the
# flags it was built with (cflags.txt in build/3ds-fast, the app's, and in
# build/3ds-fast-hwtest, the hardware test's; a benchmark or other test build
# shares its app's directory): when
# they change, this script deletes that directory's objects before make runs,
# except the generated recomp_*.o, which no test switch reaches (kept unless
# a changed -D/-U macro appears in their sources or headers, or another kind of
# flag changed). No touching when switching between the apps; the boot still refuses
# objects of mixed builds (main.c flavour_mix) as a second line.
HERE="$(cd "$(dirname "$0")" && pwd -W 2>/dev/null || pwd)"
. "$HERE/tools/localenv.sh"
DKP="${DEVKITPRO_WIN:-C:/devkitPro}"

# Arguments: --hwtest anywhere; EXTRA_CFLAGS=... as a make argument goes into the variable (so
# build_id.h and the flags stamp record it, as for the environment form); the rest goes to make, unchanged.
HW=
REL=
JOBS=
n=$#
for a in "$@"; do
    case "$a" in
        -h|--help) sed -n '2,/^HERE=/p' "$0" | sed '$d'; exit 0 ;;
        --hwtest) HW=1 ;;
        --3d) echo "build.sh: --3d is gone: the one app shows 3D by the console's 3D slider; build it with ./build.sh" >&2
            exit 1 ;;
        --release) REL=1 ;;
        --fast|--fast-hwtest)
            echo "build.sh: $a is gone: ./build.sh builds the app, ./build.sh --hwtest the hardware test" >&2
            exit 1 ;;
        EXTRA_CFLAGS=*) EXTRA_CFLAGS="${a#EXTRA_CFLAGS=}" ;;
        -j*|--jobs|--jobs=*) JOBS=1; set -- "$@" "$a" ;;
        *) set -- "$@" "$a" ;;
    esac
done
shift $n
[ -n "$JOBS" ] || set -- -j2 "$@"
# This app's build directory (the Makefile's choice of BUILD), and in it the mark of a build that has not come to its end:
# build_cia.sh packages no program while it is there. It stands from here on, before anything can stop this build, and
# names the build: only that one's own end takes it away, as another build of this checkout may end while this one waits.
if [ -n "$HW" ]; then BDIR=build/3ds-fast-hwtest; else BDIR=build/3ds-fast; fi
MARK="$HERE/$BDIR/unfinished"
ME="$$ $(date +%s)"
mark() {
    mkdir -p "$HERE/$BDIR" && echo "$ME" > "$MARK" || { echo "build.sh: $MARK cannot be written" >&2; exit 1; }
}
[ -n "$SA_BUILD_SLOT_ONLY" ] || mark
case "$EXTRA_CFLAGS" in
    *[\"\\]*|*"
"*) echo "build.sh: EXTRA_CFLAGS may not contain \", \\ or a line break (it is written into build_id.h as a C string)" >&2
        exit 1 ;;
esac
case "$EXTRA_CFLAGS" in
    *SA_HWTEST*|*SA_FAST_BUILD*|*SA_3D*|*SA_UPDATE_OFFICIAL*)
        echo "build.sh: EXTRA_CFLAGS may not contain -DSA_HWTEST, -DSA_FAST_BUILD, -DSA_3D or -DSA_UPDATE_OFFICIAL (build.sh sets the others; there is no 3D build): ./build.sh builds the app, ./build.sh --hwtest the hardware test, --release the release (Update now)" >&2
        exit 1 ;;
esac
# The fast set (F2, tools/regen_tables.sh --untimed) is linked when it exists; -DSA_FAST_UNTIMED is in
# the flags stamp, so switching sets rebuilds the generated objects. SA_FAST_TABLES=exact keeps F1 (the exact set).
FASTTAB=
if [ "${SA_FAST_TABLES:-}" != exact ] && [ -f "$HERE/source/recomp_fast/recomp_table.c" ]; then
    FASTTAB=" -DSA_FAST_UNTIMED"
    # the set made with --untimed --slices (docs/design/fast-generated-set.md) is stamped 515: it needs -DSA_FAST_SLICES too
    if grep -q '^#define SH4GEN_ABI 515$' "$HERE/source/recomp_fast/recomp_table.c"; then
        FASTTAB=" -DSA_FAST_UNTIMED -DSA_FAST_SLICES"
    elif [ "${SA_FAST_NOSLICE:-}" != 1 ]; then
        # the set without slices (tools/regen_tables.sh --untimed alone, stamp 259) cannot end the fast runtime's
        # budget yields on the interpreter's instruction, and its compiled loops never yield (a wait outside the
        # sync table would hang): not for a console build (docs/design/fast-generated-set.md "Two variants"). SA_FAST_NOSLICE=1: a test build.
        echo "source/recomp_fast is the untimed set without slices (--untimed): the apps use the set with"
        echo "slices (tools/regen_tables.sh --untimed --slices --install .), or SA_FAST_TABLES=exact (F1)."
        echo "SA_FAST_NOSLICE=1 builds it anyway (a test build only)."
        exit 1
    fi
fi
# a set made with --links (SH4GEN_LINKS, docs/design/fast-generated-set.md "Direct links") gets its direct links; SA_NO_LINKS=1
# builds the same set with the plain chain in every RECOMP_LINK (the A/B build)
if [ -n "$FASTTAB" ] && [ "${SA_NO_LINKS:-}" != 1 ] && grep -q '^#define SH4GEN_LINKS 1$' "$HERE/source/recomp_fast/recomp_table.c"; then
    FASTTAB="$FASTTAB -DSA_FAST_LINKS"
    # call links (SH4GEN_CLINKS, docs/design/fast-generated-set.md "Call links"), only with the direct links
    if grep -q '^#define SH4GEN_CLINKS 1$' "$HERE/source/recomp_fast/recomp_table.c"; then FASTTAB="$FASTTAB -DSA_FAST_CLINKS"; fi
    # whole functions stand beside the set (docs/design/whole-functions.md); the app works without them
    [ -f "$HERE/source/recomp_fast/recomp_whole.c" ] || echo "no whole functions in source/recomp_fast: the app runs the blocks alone (docs/BUILDING.md, the step \`whole\`)"
fi
# The switches in this order (keep it: the objects then compare equal to earlier builds): -DSA_FAST_BUILD, the set's,
# -DSA_HWTEST, the caller's.
if [ -n "$REL" ]; then
    [ -z "$HW" ] || { echo "build.sh: --release is for the play app: a hardware test is never published" >&2; exit 1; }
    case "$EXTRA_CFLAGS" in
        ?*) echo "build.sh: --release with EXTRA_CFLAGS ('$EXTRA_CFLAGS'): a release has no test switch" >&2; exit 1 ;;
    esac
    # Without one of the generated files an app still builds, only slower, and nobody would notice: a release has them all.
    MISSING=
    for f in source/recomp_fast/recomp_table.c source/recomp_fast/recomp_whole.c build/nolink_fast.txt build/linkorder_fast.ld \
        source/recomp/arm7_static.inc source/recomp/hidden_table.inc; do
        [ -s "$HERE/$f" ] || MISSING="$MISSING $f"
    done
    case "$FASTTAB" in *SA_FAST_CLINKS*) ;; *) MISSING="$MISSING (the fast set with its direct links)" ;; esac
    if [ "${SA_BLOCKORDER:-1}" != 0 ] && [ ! -d "$HERE/build/blockorder" ]; then MISSING="$MISSING build/blockorder"; fi
    if [ -n "$MISSING" ]; then
        echo "build.sh: --release without generated files that a release needs:$MISSING (docs/BUILDING.md)" >&2; exit 1
    fi
    EXTRA_CFLAGS="-DSA_UPDATE_OFFICIAL"
fi
if [ -n "$HW" ]; then EXTRA_CFLAGS="-DSA_HWTEST${EXTRA_CFLAGS:+ $EXTRA_CFLAGS}"; fi
EXTRA_CFLAGS="-DSA_FAST_BUILD${FASTTAB}${EXTRA_CFLAGS:+ $EXTRA_CFLAGS}"

# Build slots: at most SA_BUILD_SLOTS (default 2) 3DS builds compile at once on this PC, across every checkout and
# worktree. One compile of a generated recomp file or of arm7.c needs up to about 3.5 GB of RAM, so several builds
# at once can run the PC out of memory. A slot is a directory holding its owner's Windows pid, start time and
# checkout. A slot whose owner process is gone, or that is older than 4 hours, is taken over. SA_BUILD_SLOTS=0
# turns the limit off; SA_BUILD_SLOTS_DIR moves the slots (default %LOCALAPPDATA%/sarecomp3ds/build-slots; every
# checkout that shares the limit must use the same folder); SA_BUILD_SLOT_ONLY=1 takes a slot, prints it and
# exits (a test).
SLOT=""
release_slot() { if [ -n "$SLOT" ]; then rm -rf "$SLOT"; SLOT=""; fi; }
SLOTS_N="${SA_BUILD_SLOTS:-2}"
if [ "$SLOTS_N" -gt 0 ] 2>/dev/null; then
    SLOTS_DIR="${SA_BUILD_SLOTS_DIR:-$(cygpath -u "${LOCALAPPDATA:-$TEMP}" 2>/dev/null || echo /tmp)/sarecomp3ds/build-slots}"
    mkdir -p "$SLOTS_DIR" || exit 1
    MYPID=$(cat /proc/$$/winpid 2>/dev/null || echo $$)
    trap 'release_slot' EXIT
    trap 'exit 130' INT TERM
    waited=0
    waited_same=0
    while [ -z "$SLOT" ]; do
        # One build per checkout at a time: the app and the hardware test share source/platform/3ds/build_id.h.
        # Two at once gave one build's ELF the other's id and flags.
        # Wait while a live slot belongs to this checkout.
        same=""
        for o in "$SLOTS_DIR"/slot*/owner; do
            [ -f "$o" ] || continue
            oc=$(sed -n 3p "$o" 2>/dev/null)
            op=$(sed -n 1p "$o" 2>/dev/null)
            if [ "$oc" = "$HERE" ] && [ -n "$op" ] && tasklist //FI "PID eq $op" //NH 2>/dev/null | grep -q " $op "; then
                same="$op"
            fi
        done
        if [ -n "$same" ]; then
            if [ $waited_same = 0 ]; then
                echo "waiting: another 3DS build of this checkout is running (pid $same); the app and the hardware test share build_id.h"
                waited_same=1
            fi
            sleep 20
            continue
        fi
        i=1
        while [ $i -le "$SLOTS_N" ]; do
            s="$SLOTS_DIR/slot$i"
            if mkdir "$s" 2>/dev/null; then
                printf '%s\n%s\n%s\n' "$MYPID" "$(date +%s)" "$HERE" > "$s/owner"
                SLOT="$s"
                break
            fi
            op=$(sed -n 1p "$s/owner" 2>/dev/null)
            ot=$(sed -n 2p "$s/owner" 2>/dev/null)
            now=$(date +%s)
            if [ -n "$op" ] && ! tasklist //FI "PID eq $op" //NH 2>/dev/null | grep -q " $op "; then
                echo "build slot $i: its owner (pid $op) is gone: taking it over"
                rm -rf "$s"; continue
            fi
            if [ -n "$ot" ] && [ $((now - ot)) -gt 14400 ]; then
                echo "build slot $i: older than 4 hours: taking it over"
                rm -rf "$s"; continue
            fi
            if [ -z "$op" ] && [ $((now - $(stat -c %Y "$s" 2>/dev/null || echo "$now"))) -gt 60 ]; then
                rm -rf "$s"; continue   # no owner file a minute after its mkdir: its builder died in between
            fi
            i=$((i + 1))
        done
        if [ -z "$SLOT" ]; then
            if [ $waited = 0 ]; then
                echo "waiting for a 3DS build slot (all $SLOTS_N in use:$(for o in "$SLOTS_DIR"/slot*/owner; do printf ' %s;' "$(sed -n 3p "$o" 2>/dev/null)"; done))"
                waited=1
            fi
            sleep 20
        fi
    done
    echo "build slot: ${SLOT##*/} of $SLOTS_N ($SLOTS_DIR)"
    if [ -n "$SA_BUILD_SLOT_ONLY" ]; then exit 0; fi
fi

# Build id (git describe + UTC time) and flags, logged in every log file and
# crash report (source/platform/3ds/build_id.h, not in git). SOURCE_DATE_EPOCH (seconds) gives two builds that are to be
# compared one time.
BID="$(git -C "$HERE" describe --always --dirty 2>/dev/null || echo nogit) $(date -u ${SOURCE_DATE_EPOCH:+-d "@$SOURCE_DATE_EPOCH"} +%Y-%m-%dT%H:%MZ)"
printf '#define SA_BUILD_ID "%s"\n#define SA_BUILD_FLAGS "%s"\n' "$BID" "$EXTRA_CFLAGS" > "$HERE/source/platform/3ds/build_id.h"
echo "build id: $BID"

# The flags stamp of this app's build directory.
stamp_flags() {
    B="$HERE/$BDIR"
    S="$B/cflags.txt"
    # A later build of this app may have been given its slot first, and ended with the mark that was its own by then.
    [ -e "$MARK" ] || mark
    if [ -f "$S" ]; then
        OLD=$(cat "$S")
        [ "$OLD" = "$EXTRA_CFLAGS" ] && return 0
        CHANGED=$( (for f in $OLD; do echo "$f"; done; for f in $EXTRA_CFLAGS; do echo "$f"; done) | sort | uniq -u)
        WHY="flags changed ('$OLD' -> '$EXTRA_CFLAGS')"
    else
        # no stamp (a directory from before the stamp): the old flags are unknown
        CHANGED=$(for f in $EXTRA_CFLAGS; do echo "$f"; done)
        WHY="no flags stamp in $BDIR (flags now '$EXTRA_CFLAGS')"
    fi
    # The generated recomp objects (minutes each to compile) are kept unless a changed flag reaches them:
    # one that is not a -D/-U macro, NDEBUG or a reserved _NAME (system headers test those), or a macro
    # that appears in the generated file or a header its .d lists.
    MACROS=
    KEEP=1
    for f in $CHANGED; do
        case "$f" in
            -D*|-U*)
                m=${f#-?}; m=${m%%=*}
                case "$m" in NDEBUG|_*|SA_FAST_UNTIMED|SA_FAST_SLICES) KEEP=0 ;; *) MACROS="$MACROS $m" ;; esac ;;
            *) KEEP=0 ;;
        esac
    done
    # X.o, and the assembly X.cs1.s (kept with the order of the code, below) of a file that has no X.o: a build that was
    # stopped between the two steps leaves it, and make would take it for one of the new flags. (One that has its X.o goes or
    # stays with it.)
    ndel=0 nkeep=0
    for o in "$B"/*.o "$B"/*.cs1.s; do
        [ -f "$o" ] || continue
        x=${o%.o}; x=${x%.cs1.s}
        case "$o" in *.cs1.s) [ ! -f "$x.o" ] || continue ;; esac
        case "${x##*/}" in
            *.shbin) continue ;; # shader binaries (picasso): no C flags
            recomp_*)
                d="$x.d"
                hit=$KEEP
                if [ "$hit" = 1 ] && [ -f "$d" ]; then
                    for p in $(sed 's/\\$//; s/^[^ ]*://' "$d"); do
                        case "$p" in *:) continue ;; esac
                        rel=$(echo "$p" | sed 's#^[A-Za-z]:/##; s#^/[a-z]/##')
                        [ -f "$HERE/$rel" ] || continue
                        for m in $MACROS; do
                            if grep -qw -- "$m" "$HERE/$rel"; then hit=0; break; fi
                        done
                        [ "$hit" = 1 ] || break
                    done
                elif [ "$hit" = 1 ]; then hit=0 # no dependency list: unknown
                fi
                if [ "$hit" = 1 ]; then nkeep=$((nkeep + 1)); continue; fi ;;
        esac
        rm -f "$x.o" "$x.d" "$x.cs1.s"
        ndel=$((ndel + 1))
    done
    printf '%s\n' "$EXTRA_CFLAGS" > "$S"
    echo "$WHY: $ndel objects deleted in $BDIR, $nkeep generated recomp objects kept"
}
stamp_flags

# The order of the code by counts (BLOCKORDER, Makefile): every object is made in another way with it, so switching it
# on or off deletes this build directory's objects (order.txt there says how they were made; no file: without).
ORD=0
if [ -d "$HERE/build/blockorder" ] && [ "${SA_BLOCKORDER:-1}" != 0 ]; then
    ORD=1
    set -- "$@" BLOCKORDER=1
fi
if [ "$ORD" != "$(cat "$HERE/$BDIR/order.txt" 2>/dev/null || echo 0)" ]; then
    for o in "$HERE/$BDIR"/*.o "$HERE/$BDIR"/*.cs1.s; do
        case "$o" in *.shbin.o) ;; *) rm -f "$o" "${o%.o}.d" ;; esac
    done
    rm -f "$HERE/$BDIR/textorder_eff.ld"
    echo $ORD > "$HERE/$BDIR/order.txt"
    echo "the order of the code by counts is $([ $ORD = 1 ] && echo on || echo off) now: the objects in $BDIR are made again"
fi

case "$HERE" in
*" "*)
    # A path with a space: build on a drive letter mapped to the project with subst.
    DRIVE=""
    # Letters `subst` still lists are taken even when their target is gone (a build killed before its trap ran
    # leaves one mapped to a removed worktree).
    SUBSTED=$(cmd //c subst 2>/dev/null | cut -c1 | tr -d '\r')
    for L in Z Y X W V U T S R Q P; do  # from the end of the alphabet
        case "$SUBSTED" in *"$L"*) continue ;; esac
        if [ ! -e "/$(echo $L | tr A-Z a-z)/" ] && ! cmd //c "if exist $L:\\ (exit 0) else (exit 1)" 2>/dev/null; then
            DRIVE=$L; break
        fi
    done
    [ -n "$DRIVE" ] || { echo "no free drive letter for subst"; exit 1; }

    WINHERE=$(echo "$HERE" | sed 's#/#\\#g')
    cmd //c subst "$DRIVE:" "$WINHERE" || exit 1
    trap 'cmd //c subst "$DRIVE:" //d >/dev/null 2>&1; release_slot' EXIT

    # The dependency files hold absolute paths on the drive of the previous build.
    # With another letter this time (the old one may now map another checkout),
    # point them at this build's drive (every build directory).
    DL=$(echo $DRIVE | tr A-Z a-z)
    for d in "$HERE"/build/3ds*/*.d; do
        [ -f "$d" ] && sed -i "s#[A-Z]:/source/#$DRIVE:/source/#g; s#/[a-z]/source/#/$DL/source/#g" "$d"
    done
    MKDIR=/$DL/
    ;;
*)
    # No space: make runs in the checkout itself, by the name devkitPro's msys2 gives it (/c/... for C:/...). Not
    # cygpath -u: that gives Git Bash's own mount names, such as /tmp for a checkout under %TEMP%, which devkitPro's
    # msys2 maps to a folder of its own.
    case "$HERE" in
    [A-Za-z]:/*) MKDIR="/$(printf '%s' "${HERE%%:*}" | tr A-Z a-z)/${HERE#?:/}" ;;
    *) MKDIR=$(cygpath -u "$HERE" 2>/dev/null || echo "$HERE") ;;
    esac
    ;;
esac

# The Makefile's hot/cold split of the generated code runs tools/layout/coldsplit.py: hand make this shell's python.
SA_PY="$SA_PYTHON"
if [ -z "$SA_PY" ]; then
    for p in python python3 py; do  # the first that runs (Windows has a python3 stub that only opens the Store)
        q=$(command -v $p 2>/dev/null) && "$q" -c "import sys" >/dev/null 2>&1 && { SA_PY="$q"; break; }
    done
fi
[ -n "$SA_PY" ] || { echo "build.sh: no python found (the hot/cold split of the generated code needs it; SA_PYTHON=...)"; exit 1; }
# The store of compiled objects (tools/objbuild.py; docs/BUILDING.md "Kept objects"), used for the generated code and
# arm7.c: its folder, or 0 with SA_OBJCACHE=0.
STORE=$("$SA_PY" -I "$HERE/tools/objbuild.py" where) || exit 1
# devkitPro's msys2 shell runs make. Its environment does not come from this shell (only a few variables cross
# from Git Bash's msys runtime to devkitPro's), so the values travel as the script's arguments: $1 EXTRA_CFLAGS,
# $2 the python, $3 the folder, $4 the store of objects, then make's own arguments. The script text itself is fixed:
# no value is pasted into it.
MSYSTEM=MSYS "$DKP/msys2/usr/bin/bash.exe" -lc '
export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM
export EXTRA_CFLAGS="$1" SA_PYTHON="$2" OBJ_STORE="$4"
export PATH=/opt/devkitpro/devkitARM/bin:/opt/devkitpro/tools/bin:$PATH
cd "$3" || exit 1
shift 4
exec make "$@"' build.sh "$EXTRA_CFLAGS" "$SA_PY" "$MKDIR" "$STORE" "$@"
RC=$?
[ $RC != 0 ] || [ "$(cat "$MARK" 2>/dev/null)" != "$ME" ] || rm -f "$MARK"
[ "$STORE" = 0 ] || "$SA_PY" -I "$HERE/tools/objbuild.py" prune
exit $RC
