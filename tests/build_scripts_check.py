"""The scripts that build, package and lay out the app, in small forged checkouts under build/tests/build_scripts: the real
build.sh, tools/packaging/build_cia.sh, the steps app, cia and sdcard of tools/setup.sh and the whole of tools/make_set.sh,
with stand-ins for make, makerom, the packaging checks and the generators. Nothing is compiled and no 3DS build slot is taken.
  leftovers  a build that stopped half-way leaves nothing behind that the next one, with other switches, takes in; the
             caller's own shell variables do not move the flags stamp
  release    build_cia.sh packages as a release only the program of a commit, and of the one that is checked out, and only when
             that very program was proven the compiler's own
  program    it packages only the program that the last build was to make: not one of before a build that failed, not one of
             other switches
  ended      nor one of before a build that ended before its work began: no slots, stopped while it waited, a set or a release
             that is refused; another build of the same checkout that comes to its end meanwhile changes nothing in that
  kept       the copies for crash reports: the game's, the hardware test's and a test build's, though all have one build id
  refused    a CIA that a check refused or that was cut off is never taken for a finished one, by setup.sh neither
  set        make_set.sh makes each piece again when a generator, a module of it or a source file that it reads changed, and
             nothing when only their times did; the lists are held against what the real generators import and open; a boot
             trace of a game that was lost is not taken
  unpacker   sh4static.py unpacks the disc's programs again when the unpacker was corrected, and only then
Then each cure is taken out of a copy of its script, and the case must fail.
usage: python -I tests/build_scripts_check.py [ROOT [CASE...]]     exit code: 1 if a case failed or a fault was not found"""
import glob
import hashlib
import importlib.util
import os
import re
import shutil
import stat
import subprocess
import sys
import time

ROOT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".").replace("\\", "/")
OUT = ROOT + "/build/tests/build_scripts"
PY = sys.executable.replace("\\", "/")
BASH = shutil.which("bash")
KEYS = ["5" * 64, "6" * 64]

MAKE = r'''#!/bin/sh
# stands in for devkitPro's shell and the Makefile: -lc SCRIPT build.sh FLAGS PYTHON FOLDER STORE, then make's arguments
flags=$4 py=$5; cd "$6" || exit 1; shift 7
case " $* " in *" BLOCKORDER=1 "*) ORD=1 ;; *) ORD= ;; esac
case "$flags" in *SA_HWTEST*) B=build/3ds-fast-hwtest T=sarecomp3ds-hwtest ;; *) B=build/3ds-fast T=sarecomp3ds ;; esac
new() { [ ! -f "$2" ] || [ "$1" -nt "$2" ]; }
cc() { # SOURCE NAME OUT
    ! grep -q '#error' "$1" || { echo "$1: #error"; exit 2; }
    echo "$2 is compiled with $flags" > "$3"; echo "$2.o: $1" > "$B/$2.d"
}
if [ -n "$ORD" ]; then
    for c in source/*.c source/recomp_fast/*.c; do n=$(basename "$c" .c); ! new "$c" "$B/$n.cs1.s" || cc "$c" "$n" "$B/$n.cs1.s"; done
    for s in "$B"/*.cs1.s; do o=${s%.cs1.s}.o; ! new "$s" "$o" || cp "$s" "$o"; done
else
    for c in source/*.c source/recomp_fast/*.c; do n=$(basename "$c" .c); ! new "$c" "$B/$n.o" || cc "$c" "$n" "$B/$n.o"; done
fi
[ -z "$MEANWHILE" ] || sh -c "$MEANWHILE"
[ -z "$MAKE_STOPS" ] || { echo "stopped before the link"; exit 2; }
say() { sed -n "s/^#define $1 \"\(.*\)\"\$/\1/p" source/platform/3ds/build_id.h; }
case "$flags" in *SA_UPDATE_OFFICIAL*) i=release ;; *) i=none ;; esac
printf 'sarecomp3ds update install: %s\0sarecomp3ds version 1.2.3\0%s %s' $i $KEYS > "$B/marks"
"$py" -I "$FORGE" $T.elf "$(say SA_BUILD_ID)" "$(say SA_BUILD_FLAGS)" "$B/marks" "$B"/*.o || exit 1
echo icon > $T.smdh; echo 3dsx > $T.3dsx
'''
# a build that has to wait; %s: what happens to it as soon as it does
WAITS = '''unset MEANWHILE; set -m; ./build.sh > waits.txt 2>&1 & p=$!
while ! grep -q ^waiting waits.txt && kill -0 $p 2> /dev/null; do sleep .2; done
%s; wait $p; rc=$?; cat waits.txt; exit $rc'''
MAKEROM = r'''#!/bin/sh
# stands in for makerom: the CIA is "CIA" and the program. MAKEROM_DOES: wrong (one byte), cut (half of it, then the run is killed)
while [ $# -gt 0 ]; do case "$1" in -o) o=$2 ;; -elf) e=$2 ;; esac; shift; done
{ printf CIA; cat "$e"; } > "$o"
case "$MAKEROM_DOES" in
wrong) printf X | dd of="$o" bs=1 seek=40 conv=notrunc 2> /dev/null ;;
cut) head -c 300 "$e" > "$o"; kill -9 $PPID ;;
esac
'''
CIACHECK = '''import sys
same = open(sys.argv[1], "rb").read() == b"CIA" + open(sys.argv[2], "rb").read()
print("ciacheck: OK: the CIA's code is the ELF" if same else "ciacheck: FAILED")
sys.exit(not same)
'''
# stands in for the generators of make_set.sh: its name into build/calls.txt, and the files that the step looks for
GENERATOR = '''import os, sys
a = sys.argv[1:]
me = os.path.basename(sys.argv[0])
opt = lambda n: a[a.index(n) + 1]
def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, "a" if text.startswith("+") else "w").write(text)
if me != "covrun.py":
    open("build/calls.txt", "a").write(me + (" --whole" if "--whole" in a else "") + "\\n")
if me == "satbtool.py": put(a[1], "a,dyn,\\n")
if me == "sh4static.py": put(opt("--out") + "/static_main.satb", "SATB"); put(opt("--manifest"), "+,static,\\n")
if me == "sh4recomp.py" and "--whole" in a: put(opt("--out") + "/recomp_whole.c", ""); print("whole: made")
elif me == "sh4recomp.py": put(opt("--out") + "/recomp_table.c", "")
if me == "arm7gen.py": put(opt("--out"), "")
if me == "hiddentab.py": put("source/recomp/hidden_table.inc", "")
'''
RUNNER = '''#!/bin/sh
# stands in for tools/run_host.sh --build-only: a runner that says that the links are right and writes the boot's traces; with
# a file build/lost its game is lost, which the real one says too, and ends with 0
case "${RECOMP_DIR:-}" in *fast) d=build/host-fast ;; *) d=build/host ;; esac
mkdir -p $d; sleep 1; cp runner.sh $d/sarecomp-host.exe
'''
RUNS = '''#!/bin/sh
echo "links: 1 targets verified and watched"
for f in "$SA_TRACE_BLOCKS" "$SA_ARM7_PCS" ${SA_RAM_DUMP:+build/host/aram.bin}; do [ -z "$f" ] || echo x > "$f"; done
[ ! -f ../../lost ] || echo "cpu: frame 12: lost: 7 illegal instructions outside main RAM in this field; the 3DS would end the game here"
echo "cpu: lost fields 0, illegal instructions outside main RAM 0"
'''
UNPACK = '''import sys
sys.path.insert(0, "tools/recomp")
import sh4static as S
class Track:
    def read(self, lba, size): return bytes([5, 65, 0, 0])      # one letter A, packed
S.gdls.open_data_track = lambda gdi: Track()
S.gdls.root_files = lambda track: [(100, 4, "STG01.PRS")]
print("unpacked:", open(S.extract("sa.gdi", "work")[0] + "/STG01.PRS", "rb").read())
'''


def text_of(path):
    with open(path, encoding="utf-8", newline="") as f:
        return f.read()


def bytes_of(path):
    with open(path, "rb") as f:
        return f.read()


def remove(folder):
    def again(func, path, _):      # git's own files are read-only
        os.chmod(path, stat.S_IWRITE)
        func(path)
    if os.path.isdir(folder):
        shutil.rmtree(folder, onerror=again)


class Checkout:
    """a forged checkout with the real scripts, one of them changed by plant (file, old text, new text)"""

    def __init__(self, name, plant):
        self.dir = OUT + "/" + name
        remove(self.dir)
        for f in ("build.sh", ".gitignore", "tools/localenv.sh", "tools/objbuild.py", "tools/setup.sh", "tools/make_set.sh",
                  "tools/packaging/build_cia.sh", "tools/packaging/elfid.py", "cia/sarecomp3ds.rsf", "tools/localenv.py",
                  "tools/layout/coldsplit_check.py", "tools/recomp/sh4static.py", "tools/disc/gdls.py", "tools/disc/prs.py", "source/core/sh4_optable.h"):
            t = text_of(ROOT + "/" + f)
            if plant and plant[0] == f:
                if t.count(plant[1]) != 1:
                    raise SystemExit("build_scripts: FAIL: the line of the planted fault is not (once) in %s: %s" % (f, plant[1]))
                t = t.replace(plant[1], plant[2])
            if f == "build.sh":
                t = t.replace("sleep 20\n", "sleep 1\n")     # how often a build that waits looks again
            self.write(f, t)
        self.write("dkp/msys2/usr/bin/bash.exe", MAKE)
        self.write("makerom", MAKEROM)
        self.write("Makefile", "")
        for t in ("nm", "size"):
            self.write("dkp/arm/bin/arm-none-eabi-" + t, "#!/bin/sh\necho '00100000 T main'\n")
        for f in ("mkbanner", "bnrcheck", "vramcheck", "ciainfo", "update_manifest"):
            self.write("tools/packaging/%s.py" % f, "")
        self.write("tools/packaging/ciacheck.py", CIACHECK)
        self.write("source/fog.c", "fog\n")
        self.write("source/main.c", "main\n")
        self.write("source/recomp_fast/recomp_table.c", "#define SH4GEN_ABI 515\n#define SH4GEN_LINKS 1\n#define SH4GEN_CLINKS 1\n")
        for f in ("source/recomp_fast/recomp_whole.c", "build/nolink_fast.txt", "build/linkorder_fast.ld", "source/recomp/arm7_static.inc",
                  "source/recomp/hidden_table.inc", "build/blockorder/main.txt", "assets/banner.png", "assets/banner_sound.wav", "assets/icon.png",
                  "manifest-v1.txt"):
            self.write(f, "x\n")
        # what a release is held against
        self.write("source/platform/3ds/version.h", "".join("#define SA_VERSION_%s %d\n" % x for x in (("MAJOR", 1), ("MINOR", 2), ("PATCH", 3))))
        self.write("source/platform/3ds/update_source.h", "".join('#define UPD_KEY_K%d "%s"\n' % x for x in zip((1, 2), KEYS)))
        self.write("CHANGELOG.md", "## 1.2.3 - 2026-01-02\n")
        self.write("THIRD_PARTY_NOTICES.md", "### curl 1.0 (x)\n### Mbed TLS 2.0 (x)\n### zlib 3.0 (x)\n")
        lib = "dkp/msys2/opt/devkitpro/portlibs/3ds/include/"
        self.write(lib + "curl/curlver.h", '#define LIBCURL_VERSION "1.0"\n')
        self.write(lib + "mbedtls/version.h", '#define MBEDTLS_VERSION_STRING "2.0"\n')
        self.write(lib + "zlib.h", '#define ZLIB_VERSION "3.0"\n')
        self.log = ""

    def write(self, name, text):
        p = self.dir + "/" + name
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        os.chmod(p, 0o755)

    def path(self, name):
        return self.dir + "/" + name

    def run(self, *cmd, **env):
        """the exit code of a command in the checkout; what it printed goes to self.log and self.said"""
        e = {k: v for k, v in os.environ.items() if not re.match(r"SA_|S3D$|EXTRA_CFLAGS$|MAKE|DEVKIT|PYTHON$|CLANG$|GIT_|CONTENT$|GDI$", k)}
        e.update(SA_LOCAL_ENV=self.dir + "/no.env", DEVKITPRO_WIN=self.dir + "/dkp", DEVKITARM=self.dir + "/dkp/arm",
                 SA_BUILD_SLOTS_DIR=self.dir + "/slots", SA_OBJCACHE="0", SA_PYTHON=PY, PYTHON=PY, MAKEROM=self.dir + "/makerom",
                 SA_UPDATE_MANIFEST=self.dir + "/manifest-v1.txt", FORGE=ROOT + "/tests/forged_elf.py", KEYS=" ".join(KEYS),
                 SOURCE_DATE_EPOCH="1767312000",     # one build id: with the clock's, a minute that turns between two builds hides a fault
                 GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_NOSYSTEM="1", GIT_CEILING_DIRECTORIES=OUT)
        for who in ("AUTHOR", "COMMITTER"):
            e.update({"GIT_%s_NAME" % who: "check", "GIT_%s_EMAIL" % who: "check@localhost"})
        e.update(env)
        r = subprocess.run([BASH] + list(cmd), cwd=self.dir, env=e, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.said = r.stdout.decode("utf-8", "replace")
        self.log += "$ %s %s\n%s(exit %d)\n" % (" ".join(cmd)[:200], env or "", self.said, r.returncode)
        return r.returncode

    def build(self, *args, **env):
        return self.run("build.sh", *args, **env)

    def package(self, *args, **env):
        return self.run("tools/packaging/build_cia.sh", *args, **env)

    def prove(self):
        """notes the program as proven, as tools/layout/coldsplit_check.py does after its comparison"""
        with open(self.path("build/proven.txt"), "a") as f:
            f.write(hashlib.sha256(bytes_of(self.path("sarecomp3ds.elf"))).hexdigest() + " 2026-01-02 00:00\n")
        return True

    def commit(self):
        self.run("-c", "[ -d .git ] || git init -q; git add -A && git commit -qm x")


def leftovers(c, want):
    c.write("source/main.c", "#error\n")
    want(c.build(EXTRA_CFLAGS="-DPVR_NO_FOG") != 0 and os.path.isfile(c.path("build/3ds-fast/fog.cs1.s")), "the stopped build did not stop as planned")
    c.write("source/main.c", "main\n")
    want(c.build() == 0, "the build after the stopped one failed")
    want(b"-DPVR_NO_FOG" not in bytes_of(c.path("sarecomp3ds.elf")), "the program holds code that the stopped build compiled with other switches")
    # the generated code that no changed switch reaches is kept, and its assembly with it
    kept = c.path("build/3ds-fast/recomp_table.cs1.s")
    before = os.path.getmtime(kept)
    want(c.build(EXTRA_CFLAGS="-DPVR_NO_FOG") == 0 and b"fog is compiled with -DSA_FAST_BUILD -DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS -DSA_FAST_CLINKS -DPVR_NO_FOG"
         in bytes_of(c.path("sarecomp3ds.elf")), "a changed switch did not reach the code")
    want(os.path.isfile(kept) and os.path.getmtime(kept) == before, "the generated code was compiled again without a need")


def shell_variable(c, want):
    want(c.build() == 0 and c.build(EXTRA_CFLAGS="-DPVR_NO_FOG", S3D="1") == 0, "a build failed")
    want(b"fog is compiled with -DSA_FAST_BUILD -DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS -DSA_FAST_CLINKS -DPVR_NO_FOG"
         in bytes_of(c.path("sarecomp3ds.elf")), "with a variable S3D in the shell a changed switch does not reach the code")


def refusing(c, *how):
    """does the packaging refuse, and leave no CIA?"""
    return c.package(*how) != 0 and "refused" in c.said and not os.path.isfile(c.path("dist/sarecomp3ds.cia"))


def release(c, want):
    c.commit()
    want(c.build("--release") == 0 and refusing(c, "--release") and "was proven" in c.said, "a release was packaged that nobody proved")
    want(c.prove() and c.package("--release") == 0 and "manifest line: game sarecomp3ds 1.2.3" in c.said, "a right release is not packaged")
    os.remove(c.path("dist/sarecomp3ds.cia"))
    c.write("source/fog.c", "fog, the last cure\n")
    c.commit()
    want(c.build("--hwtest") == 0 and refusing(c, "--release"), "a program of an older commit was packaged as the release")
    want(c.build("--release", MAKE_STOPS="1") != 0 and refusing(c, "--release"), "after a build that failed the program of before was packaged under the new build id")
    c.write("source/fog.c", "fog, not committed\n")
    want(c.build("--release") == 0 and "-dirty" in c.said and c.prove() and refusing(c, "--release") and "in no commit" in c.said,
         "a release was packaged from a tree with changes that are in no commit")
    c.commit()
    c.write("source/extra.c", "a new file, not committed\n")
    want(c.build("--release") == 0 and "-dirty" not in c.said and c.prove() and refusing(c, "--release") and "source/extra.c" in c.said,
         "a release was packaged with a source file that is in no commit")
    remove(c.path(".git"))      # git gives no answer: the program says "nogit", and nothing shows what it was built from
    want(c.build("--release") == 0 and "nogit" in c.said and c.prove() and refusing(c, "--release"), "a release was packaged where git knows no commit")
    want(c.build() == 0 and c.package() == 0, "without git an ordinary build is not packaged")


def program(c, want):
    day, later = dict(SOURCE_DATE_EPOCH="1767312000"), dict(SOURCE_DATE_EPOCH="1767398400")     # builds within a minute have one build id
    c.commit()
    want(c.build(EXTRA_CFLAGS="-DSA_AUTOSTART", **day) == 0 and c.build(MAKE_STOPS="1", **day) != 0 and refusing(c),
         "the benchmark program was packaged as the app after a plain build that failed")
    mark = c.path("build/3ds-fast/unfinished")      # a program that came here in another way than by the last build has no mark
    if os.path.exists(mark):
        os.remove(mark)
    want(refusing(c), "a program with other flags than the last build's was packaged")
    want(c.build("--hwtest", **day) == 0 and refusing(c), "the same with a hardware test built afterwards")
    c.write("source/fog.c", "fog, not committed\n")
    want(c.build(**day) == 0 and c.package() == 0, "an ordinary build with changes that are in no commit is not packaged")
    os.remove(c.path("dist/sarecomp3ds.cia"))
    want(c.build(MAKE_STOPS="1", **day) != 0 and refusing(c), "after a build that failed within a minute the program of before was packaged")
    want(c.build(**day) == 0, "the build after the stopped one failed")
    c.write("source/fog.c", "fog, the last cure\n")
    c.commit()
    want(c.build(SA_PYTHON=c.path("none"), **later) != 0 and "none" in c.said and c.build("--hwtest", **later) == 0 and refusing(c),
         "after a build that stopped before make, and a hardware test, the program of before was packaged")
    want(c.build(MAKE_STOPS="1", **later) != 0, "the stopped build did not stop as planned")
    if os.path.exists(mark):
        os.remove(mark)
    want(refusing(c), "a program with another build id than the last build's was packaged")


def ended(c, want):
    table = text_of(c.path("source/recomp_fast/recomp_table.c"))

    def no_slices():
        c.write("source/recomp_fast/recomp_table.c", "#define SH4GEN_ABI 259\n")
        rc = c.build()
        c.write("source/recomp_fast/recomp_table.c", table)
        return rc

    def without(name):
        os.rename(c.path(name), c.path("away"))
        rc = c.build("--release")
        os.rename(c.path("away"), c.path(name))
        return rc

    def wait_for_slot(then, **env):
        c.write("slots/slot1/owner", "%d\n%d\nanother checkout\n" % (os.getpid(), time.time()))
        rc = c.run("-c", WAITS % then, SA_BUILD_SLOTS="1", **env)
        remove(c.path("slots/slot1"))
        return rc

    for what, end, says in (("no folder for the slots", lambda: c.build(SA_BUILD_SLOTS_DIR=c.path("makerom/slots")), "makerom"),
                            ("stopped while it waited for a slot", lambda: wait_for_slot("kill -- -$p"), "waiting for a 3DS build slot"),
                            ("a set without slices", no_slices, "without slices"),
                            ("a release without a generated file", lambda: without("build/nolink_fast.txt"), "needs: build/nolink_fast.txt"),
                            ("a switch that is refused", lambda: c.build(EXTRA_CFLAGS="-DSA_3D"), "may not contain")):
        want(c.build() == 0, "a build failed")
        want(end() != 0 and says in c.said, "the build did not end as planned (%s)" % what)
        want(refusing(c), "after a build that ended early the program of before was packaged (%s)" % what)
    want(c.build(MEANWHILE=WAITS % "kill -- -$p") == 0 and "waiting: another 3DS build of this checkout" in c.said and refusing(c),
         "after a build that was stopped while it waited for another one of this checkout, that one's program was packaged")
    want(c.build() == 0 and wait_for_slot("rm -r build/3ds-fast/unfinished slots/slot1", MAKE_STOPS="1") == 2 and refusing(c),
         "a build waited, another one's end took its mark away, it failed, and the program of before was packaged")
    want(c.build() == 0 and c.build(SA_BUILD_SLOT_ONLY="1") == 0 and "build slot: slot1" in c.said and c.package() == 0,
         "after a look at the slots alone the program is not packaged")


def kept(c, want):
    c.commit()
    day = dict(SOURCE_DATE_EPOCH="1767312000")      # the pair of a release has one build id
    want(c.build(**day) == 0 and c.build("--hwtest", **day) == 0 and c.package() == 0 and c.package("--hwtest") == 0, "the pair is not packaged")
    programs = [bytes_of(c.path(n + ".elf")) for n in ("sarecomp3ds", "sarecomp3ds-hwtest")]
    want(c.build(EXTRA_CFLAGS="-DSA_AUTOSTART", **day) == 0 and c.package("--test-build") == 0, "a test build is not packaged")
    programs.append(bytes_of(c.path("sarecomp3ds.elf")))
    copies = [bytes_of(p) for p in glob.glob(c.path("build/elf/*.elf"))]
    for what, p in zip(("the game", "the hardware test", "the test build"), programs):
        want(p in copies, "no copy of %s was kept for crash reports" % what)
    want(len(copies) == 3, "%d copies kept, not 3" % len(copies))


def refused(c, want):
    setup = text_of(c.path("tools/setup.sh"))
    steps = setup[setup.index("app_fresh() {"):setup.index("T0=$(date +%s)")]
    c.write("steps.sh", 'say() { echo "$*"; }\nagain() { echo "stopped at $1"; exit 1; }\nJOBS=-j2\nmkdir -p build/setup card\n' + steps +
            "\nstep_app\nstep_cia\nput dist/sarecomp3ds.cia card/sarecomp3ds.cia\n")
    card = c.path("card/sarecomp3ds.cia")
    for does in ("wrong", "cut"):
        for run in ("the first run", "the same command again"):
            c.run("steps.sh", MAKEROM_DOES=does)
            want(not os.path.exists(card), "a CIA that is not whole went on the card (%s, %s)" % (does, run))
            want(not os.path.exists(c.path("dist/sarecomp3ds.cia")), "a CIA that is not whole lies there as if finished (%s, %s)" % (does, run))
    want(c.run("steps.sh") == 0 and bytes_of(card) == b"CIA" + bytes_of(c.path("sarecomp3ds.elf")), "the right CIA is not on the card in the end")
    want(c.run("steps.sh") == 0 and "up to date" in c.said, "finished work is done again")
    c.write("source/fog.c", "fog, changed\n")
    want(c.build() == 0 and c.package(MAKEROM_DOES="wrong") != 0 and not os.path.exists(c.path("dist/sarecomp3ds.cia")),
         "after a refused CIA the one of before still lies there")


def generator_files(tool):
    """the files of the repository that a generator is made of or reads: its modules, and the headers and C files it names"""
    todo, seen = ["tools/recomp/" + tool], []
    while todo:
        p = todo.pop()
        if p in seen:
            continue
        seen.append(p)
        if not p.endswith(".py"):
            continue
        t = text_of(ROOT + "/" + p)
        for m in re.findall(r"(?m)^\s*(?:import|from) (\w+)", t):
            todo += [f for f in ("%s/%s.py" % (d, m) for d in ("tools/recomp", "tools/disc")) if os.path.isfile(ROOT + "/" + f)]
        for h in re.findall(r'"(\w+\.(?:h|c|def))"', t):
            todo += [f for f in ("source/core/" + h, "source/core/fast/" + h) if os.path.isfile(ROOT + "/" + f)]
    return sorted(seen)


def generated_set(c, want):
    # step: its generator, and what that one imports for another step only
    steps = {"warp": ("satbtool.py", ()), "static": ("sh4static.py", ()), "generate": ("sh4recomp.py", ("tools/recomp/sh4gen_whole.py",)),
             "arm7": ("arm7gen.py", ()), "hidden": ("hiddentab.py", ()), "whole": ("sh4recomp.py", ())}
    older = "source/core/sh4.c"     # they read it only in a checkout from before sh4_optable.h
    needs = {s: [f for f in generator_files(tool) if f not in no and f != older] for s, (tool, no) in steps.items()}
    for f in {f for n in needs.values() for f in n}:
        c.write(f, GENERATOR if os.path.basename(f) in [t for t, _ in steps.values()] else "x\n")
    c.write("tools/recomp/covrun.py", GENERATOR)
    c.write("tools/run_host.sh", RUNNER)
    c.write("runner.sh", RUNS)
    c.write("tools/recomp/chains.txt", "one|0|1,0|1\n")
    for f in ("content/postpal-main-ram.bin", "content/boot.bin", "sa.gdi", "build/trace/start40.satb", "build/trace/attract.satb", "build/trace/arm7_pcs.txt",
              "build/make_set/aram.bin", "build/cov/one_trace/trace.satb", "tools/recomp/whole_functions.txt", "tools/recomp/whole_natives.txt"):
        c.write(f, "x\n")
    c.write("build/cov/one_trace/done.txt", "exit 0, 1 s\n")
    remove(c.path("source/recomp_fast"))
    remove(c.path("source/recomp"))
    order = ["satbtool.py", "sh4static.py", "sh4recomp.py", "arm7gen.py", "hiddentab.py", "sh4recomp.py --whole"]

    def calls():
        c.write("build/calls.txt", "")
        rc = c.run("tools/make_set.sh", SA_CONTENT=c.path("content"), SA_GDI=c.path("sa.gdi"))
        return text_of(c.path("build/calls.txt")).splitlines() if rc == 0 else ["exit %d" % rc]

    first = calls()
    want(first == order, "the first run made %s" % first)
    again = calls()
    want(again == [], "a run without a change made %s" % again)
    for s, files in needs.items():
        sig = text_of(c.path("build/make_set/%s.sig" % s))
        for f in files:
            want(f + " " in sig, "a change in %s does not make the step %s again" % (f, s))
    for f, redo in (("tools/recomp/sh4gen_v2.py", ["sh4recomp.py", "sh4recomp.py --whole"]), ("tools/recomp/arm7gen.py", ["arm7gen.py"])):
        with open(c.path(f), "a") as o:
            o.write("# corrected\n")
        got = calls()
        want(got == redo, "after a correction of %s: %s made, not %s" % (f, got, redo))
    for f in {f for n in needs.values() for f in n}:    # a look at another git branch and back
        os.utime(c.path(f), (1, 1))
    again = calls()
    want(again == [], "tools with other times and the same contents made %s" % again)
    os.remove(c.path("build/trace/start40.satb"))
    for lost in (1, 0):
        c.write("build/lost", "") if lost else os.remove(c.path("build/lost"))
        got = calls()
        want((got[0].startswith("exit ") and "lost: 7 illegal" in c.said if lost else got[0] == order[0]) and
             os.path.exists(c.path("build/trace/start40.satb")) != bool(lost), "a boot with the game %s: %s" % (("alive", "lost")[lost], got))


def unpacker(c, want):
    c.write("unpack.py", UNPACK)
    kept = c.path("work/files/STG01.PRS")
    for change, says in (("", "b'A'"), ("", "b'A'"), ("_was = decompress\n\n\ndef decompress(src):\n    return _was(src).lower()\n", "b'a'"), ("", "b'a'")):
        with open(c.path("tools/disc/prs.py"), "a", newline="\n") as o:
            o.write(change)
        before = os.path.getmtime(kept) if os.path.exists(kept) else 0
        want(c.run("-c", '"$PYTHON" -I unpack.py') == 0 and "unpacked: " + says in c.said, "the unpacked file is not what %s unpacker makes" %
             ("a corrected" if "a" in says else "the"))
        want(change or not before or os.path.getmtime(kept) == before, "a file was unpacked again without a need")


B, P, M = "build.sh", "tools/packaging/build_cia.sh", "tools/make_set.sh"
CASES = {     # case: (what is run, [(the fault, file, the cure's text, what stands there without it)])
    "leftovers": (leftovers, [("the assembly without an object stays", B, 'for o in "$B"/*.o "$B"/*.cs1.s; do', 'for o in "$B"/*.o; do')]),
    "shell_variable": (shell_variable, [("S3D is read", B, "\nstamp_flags() {\n", '\nif [ -n "$S3D" ]; then BDIR=build/3ds-3d; fi\nstamp_flags() {\n')]),
    "release": (release, [("the commit is not asked", P, '[ "$HAVE" = "$(git rev-parse HEAD)" ]', "true"),
                          ("no commit is one too", P, '[ -n "$HAVE" ]', "true"), ("-dirty goes out", P, '*-dirty\\ *)', "*-never\\ *)"),
                          ("a new file goes out", P, '[ -z "$NEW" ]', "true"),
                          ("the proof is not asked", P, '"$PY" -I tools/layout/coldsplit_check.py --proven $NAME.elf ||', "true ||")]),
    "program": (program, [
        ("the flags are not asked", P, '[ "$EFLAGS" != "$FLAGS" ]', "false"), ("the mark is not asked", P, "[ ! -e $FDIR/unfinished ]", "true"),
        ("the build id is not asked", P, '[ "$EID" != "$BID" ]', "false"),
        ("the mark is set late", B, "\nmark() {", '\nmark() {\n    [ -x "$SA_PYTHON" ] || return 0')]),
    "ended": (ended, [
        ("the mark comes after the slots", B, '[ -n "$SA_BUILD_SLOT_ONLY" ] || mark', ":"), ("a look at the slots marks", B, '[ -n "$SA_BUILD_SLOT_ONLY" ] || mark', "mark"),
        ("a build's end takes any mark", B, '[ "$(cat "$MARK" 2>/dev/null)" != "$ME" ] || ', ""), ("a mark that went is not set again", B, '[ -e "$MARK" ] || mark', ":")]),
    "kept": (kept, [("one name for all", P, "-$KIND${TEST:+-test}-$(sha256sum < $NAME.elf | cut -c1-8).elf", ".elf")]),
    "refused": (refused, [("makerom writes to the CIA's own name", P, 'PART="$OUT.part"', 'PART="$OUT"'), ("the CIA of before stays", P, 'rm -f "$OUT" "$PART"', ":")]),
    "set": (generated_set, [("the recompiler is not asked", M, 'made "${SETGEN[@]}"; sig "${traces[@]}"', 'sig "${traces[@]}"'),
                            ("the scanner is not asked", M, 'made "${SCAN[@]}"; sig "$TR/start40.satb"', 'sig "$TR/start40.satb"'),
                            ("the tools' times count", M, 'echo "$f $(sha256sum < "$f")"', "stat -c '%n %s %Y' \"$f\""),
                            ("a lost game's trace is taken", M, 'grep -am1 "$GONE_LINES" log.txt', "false")]),
    "unpacker": (unpacker, [("the unpacker is not asked", "tools/recomp/sh4static.py", "h = unpacker.copy()", "h = hashlib.sha1()")]),
}


class Found(Exception):
    """one wrong answer is enough for a planted fault"""


def main():
    if os.name != "nt" or not BASH:
        print("build_scripts: SKIP (the scripts need Windows and Git Bash)")
        return 0
    names = sys.argv[2:] or list(CASES)
    if "unpacker" in names and not importlib.util.find_spec("numpy"):
        print("unpacker: not run, as sh4static.py needs NumPy")
        names.remove("unpacker")
    fails = asked = found = 0
    for name in names:
        case, plants = CASES[name]
        for plant in [None] + plants:
            wrong = []

            def want(ok, what):
                nonlocal asked
                asked += plant is None
                if not ok:
                    wrong.append(what)
                    if plant:
                        raise Found
            t0 = time.time()
            c = Checkout("%s%s" % (name, "-%d" % (plants.index(plant) + 1) if plant else ""), plant and plant[1:])
            try:
                case(c, want)
            except Found:
                pass
            except (OSError, ValueError) as e:
                wrong.append("%s: %s" % (type(e).__name__, e))
            c.write("log.txt", c.log)
            print("%-14s %-45s %s, %.0f s" % (name, plant[0] if plant else "as it is", "; ".join(wrong) if wrong else "right", time.time() - t0), flush=True)
            if plant and wrong:
                found += 1
            elif plant or wrong:
                fails += 1
                print("FAIL %s: %s (%s/log.txt)" % (name, "the planted fault was not found: " + plant[0] if plant else wrong[0], c.dir))
            if not (plant is None and wrong):
                remove(c.dir)
    print("build_scripts: %d cases, %d answers asked, %d planted faults found, %d failed" % (len(names), asked, found, fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
