"""The scripts round the order of the code (docs/design/code-order.md), without devkitPro and without game data: their parts are
cut out as they are and run on small stand-ins. Each part must also find its own planted fault: the same text with the rule
taken out.
  stopped builds   build.sh's stamp_flags: after a change of the flags no file of the old flags is left, also when the build
                   before was stopped between the two steps of a file (compiled to X.cs1.s, no X.o yet). make would take such a
                   file for one of the new flags, and the proof against the compiler's own program would not see it: both
                   programs are made of it. What no changed flag reaches stays. And the Makefile gives an X.cs1.s its name only
                   when it is whole: a compile that is stopped hard leaves half a file.
  a release        order_regen.sh's build gives build.sh the flags it was called with, --release for the app wherever it stands
                   among them, and never for the hardware test.
  switches         the simulator that counts for the order (tools/layout/armsim) runs the program with the switches of the core
                   as the app sets them for a player without a config.txt: every variable of the core that source/platform/3ds
                   sets from its configuration, read from the sources. The code behind a switch that is forgotten there looks as
                   if it never ran and is laid with the cold code; nothing else would tell.
  the packing      build_cia.sh --release packs only the very file that coldsplit_check.py has proven: its question is run on a
                   program that nobody proved, on a proven one and on another build of it.
usage: python -I tests/order_tools_check.py [ROOT]    (default .)    exit code: 1 if anything failed."""
import hashlib
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".").replace("\\", "/")
OUT = ROOT + "/build/tests/order_tools"
SH = shutil.which("sh")
BASH = SH and os.path.join(os.path.dirname(SH), "bash" + os.path.splitext(SH)[1])  # (Windows has another bash of its own)
fails, said = [], []


def rd(name):
    with open(ROOT + "/" + name, encoding="utf-8") as f:
        return f.read()


def ok(what, cond, more=""):
    if not cond:
        fails.append("%s%s" % (what, ": " + more if more else ""))


def cut(name, first, last="}"):
    """the lines of a script from the line FIRST to the next line LAST"""
    t = rd(name).split("\n")
    i = t.index(first)
    return "\n".join(t[i:t.index(last, i) + 1]) + "\n"


def without(text, what, by=""):
    """the text with a rule taken out: it must be there"""
    ok("a rule that a planted fault takes out is no longer there", what in text, what)
    return text.replace(what, by)


def shell(script, *args, by=None):
    p = OUT + "/script.sh"
    with open(p, "w", encoding="utf-8", newline="\n") as f:
        f.write(script)
    r = subprocess.run([by or SH, p] + list(args), capture_output=True, text=True, encoding="utf-8")
    return r.returncode, r.stdout + r.stderr


def folder(name, files):
    d = OUT + "/" + name
    shutil.rmtree(d, ignore_errors=True)
    for n, text in files.items():
        os.makedirs(os.path.dirname(d + "/" + n), exist_ok=True)
        with open(d + "/" + n, "w", newline="\n") as f:
            f.write(text)
    return d


# ------------------------------------------------------------------------------------------------ stopped builds
LISTS = "x: Z:/source/%s.c \\\n Z:/source/core.h \\\n Z:/source/%s.h\nZ:/source/core.h:\n"  # as gcc -MMD -MP writes a X.d
BUILD = {
    # hand-written: finished; stopped between its two steps; stopped before the list of its headers was written
    "ta.o": "", "ta.d": LISTS % ("ta", "other"), "ta.cs1.s": "", "ta.raw.o": "",
    "main.d": LISTS % ("main", "other"), "main.cs1.s": "",
    "half.cs1.s": "",
    # generated, minutes each: nothing they read names the changed switch (finished, and stopped between the steps) ...
    "recomp_a.o": "", "recomp_a.d": LISTS % ("recomp_a", "other"), "recomp_a.cs1.s": "",
    "recomp_b.d": LISTS % ("recomp_b", "other"), "recomp_b.cs1.s": "",
    # ... a header names it; no list
    "recomp_c.d": LISTS % ("recomp_c", "trial"), "recomp_c.cs1.s": "",
    "recomp_d.o": "", "recomp_d.d": LISTS % ("recomp_d", "trial"), "recomp_d.cs1.s": "",
    "recomp_e.cs1.s": "",
    "stereo.shbin.o": "",
}
OLD, NEW = "-DSA_FAST_BUILD -DTRIAL=1", "-DSA_FAST_BUILD"
STAY = {"recomp_a.o", "recomp_a.d", "recomp_a.cs1.s", "recomp_b.d", "recomp_b.cs1.s", "stereo.shbin.o"}
FLAGS = [  # (the flags of the build before, those of this one, what may stay)
    ("another switch", OLD, NEW, STAY),
    ("another kind of flag", OLD, OLD + " -O1", {"stereo.shbin.o"}),
    ("the same flags", OLD, OLD, set(BUILD)),
]


def left(text, flags=FLAGS):
    """for each change of the flags: what stamp_flags (its text) leaves behind that must go, and takes that may stay"""
    out = []
    for what, old, new, stay in flags:
        files = dict(("build/x/" + n, t) for n, t in BUILD.items())
        files.update({"source/%s.c" % n: "" for n in ("ta", "main", "recomp_a", "recomp_b", "recomp_c", "recomp_d")})
        files.update({"source/core.h": "", "source/other.h": "int trial, TRIALS;\n", "source/trial.h": "#ifdef TRIAL\n#endif\n"})
        files["build/x/cflags.txt"] = old + "\n"
        d = folder("a build", files)
        rc, s = shell('HERE=$1 BDIR=build/x EXTRA_CFLAGS=$2\n' + text + 'stamp_flags\n', d, new)
        ok("stamp_flags runs (%s)" % what, rc == 0, s)
        there = set(os.listdir(d + "/build/x"))
        ok("the flags are written down (%s)" % what, "cflags.txt" in there and open(d + "/build/x/cflags.txt").read() == new + "\n")
        there.discard("cflags.txt")
        out.append((what, sorted(there - stay), sorted(stay - there)))
    return out


def stopped():
    text = cut("build.sh", "stamp_flags() {")
    for what, old, lost in left(text):
        ok("build.sh, %s: files of the old flags stay, and make would use them" % what, not old, " ".join(old))
        ok("build.sh, %s: files that no changed flag reaches are gone" % what, not lost, " ".join(lost))
    planted = left(without(text, ' "$B"/*.cs1.s'), FLAGS[:1])[0][1]
    ok("the planted fault: a stopped build's assembly that nobody removes", "main.cs1.s" in planted and "recomp_c.cs1.s" in planted, " ".join(planted))
    half = lambda t: [r[0] for r in re.findall(r"(?m)^(\S*\.cs1\.s: .*)\n((?:\t.*\n)+)", t)
                      if "$(call kept_cc," not in r[1] and not re.search(r" -S \$< -o \$@\.part .*\n\t@mv -f \$@\.part \$@\n$", r[1])]
    mk = rd("Makefile")
    ok("the Makefile: a compile that is stopped hard leaves half a file under its last name", mk.count("\n%.cs1.s: ") == 1 and not half(mk), " | ".join(half(mk)))
    ok("the planted fault: the assembly written under its last name at once", half(without(mk, "$@.part", "$@")))
    said.append("a stopped build leaves nothing of the old flags behind, nor a stopped compile half a file")


# ------------------------------------------------------------------------------------------------ a release
ASKED = (("order", "play", "-j2 --release"), ("order", "hwtest", "-j2 --release"), ("plain", "play", "--release -j3"))


def built(text, calls):
    """what order_regen.sh's build (its text) gives build.sh, for each call: (what it was asked, what it gave)"""
    d = folder("a tree", {"build.sh": '#!/bin/sh\necho "$*" >> said.txt\nfor e in "" -raw -hwtest -hwtest-raw; do echo "$*" > sarecomp3ds$e.elf; done\n'})
    os.chmod(d + "/build.sh", 0o755)
    rc, s = shell('cd "$1" || exit 1\nWORK=.\nsay() { :; }\nfail() { echo "$*"; exit 1; }\n' + text +
                  "".join("build %s %s %s\n" % c for c in calls), d, by=BASH)
    ok("order_regen.sh's build runs", rc == 0, s)
    return list(zip(calls, open(d + "/said.txt").read().split("\n")))


def release():
    text = cut("tools/layout/order_regen.sh", "build() { # build WHEN APP FLAG...: the app, kept as WORK/WHEN-APP.elf")

    def wrong(text, calls=ASKED):
        r = []
        for (when, app, flags), gave in built(text, calls):
            want = ["--hwtest"] * (app == "hwtest") + [f for f in flags.split() if app == "play" or f != "--release"] + ["RAWTWIN=1"] * (when == "order")
            if gave.split() != want:
                r.append("asked for %s %s, %s: ./build.sh %s" % (when, app, flags, gave))
        return r
    w = wrong(text)
    ok("order_regen.sh builds something else than it was asked for", not w, "; ".join(w))
    rule = '[ "$x $app" = "--release hwtest" ]'
    ok("the planted fault: --release goes by the number of the flags before it", len(wrong(without(text, rule, '[ "$x" = --release ] && [ ${#f[@]} != 0 ]'), ASKED[:1])) == 1)
    said.append("order_regen.sh hands --release on wherever it stands")


# ------------------------------------------------------------------------------------------------ switches
AS_IN = {"HWTEST": "0", "SETTINGS_ON": "1", "PVR_RAW_CMDS": "1", "g_hid_nmain": "1"}  # the game's build, with its generated files
OTHER = {"g_ta_index_ok": "the renderer decides it for each picture", "g_gd_log_max": "how many lines the log gets"}


def sources(*folders):
    out = {}
    for top in folders:
        for d, _, fs in os.walk(ROOT + "/" + top):
            for f in fs:
                if f.endswith((".c", ".h")):
                    p = (d + "/" + f).replace("\\", "/")[len(ROOT) + 1:]
                    out[p] = rd(p)
    return out


def switches():
    core, app = sources("source/core"), sources("source/platform/3ds")
    macros, first = {}, {}
    for text in list(core.values()) + list(app.values()):
        for n, v in re.findall(r"(?m)^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]+(.*)$", text.replace("\\\n", " ")):
            macros.setdefault(n, v)
    for text in core.values():
        for l in re.findall(r"(?m)^(?:volatile )?(?:int|unsigned|float|[us](?:8|16|32|64)) ([^;(){}]+);", text):
            for d in l.split(","):
                m = re.match(r"\s*(g_\w+)(?:\s*=\s*(.+?))?\s*$", d)
                if m:
                    first.setdefault(m.group(1), m.group(2) or "0")

    def number(e, deep=0):
        """the value of a C expression of numbers and macros, or None"""
        e = re.sub(r"/\*.*?\*/|//.*", "", e)
        e = re.sub(r"\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", e)
        for n in set(re.findall(r"\b[A-Za-z_]\w*", e)):
            v = AS_IN.get(n) or (macros.get(n) if deep < 9 else None)
            v = number(v, deep + 1) if v is not None else None
            if v is None:
                return None
            e = re.sub(r"\b%s\b" % n, "(%d)" % v, e)
        e = re.sub(r"!(?!=)", " not ", e.replace("&&", " and ").replace("||", " or "))
        try:
            return int(eval(e, {"__builtins__": {}})) if re.fullmatch(r"(?:[\d\sxXa-fA-F()|&<>=+*~-]|and|or|not)+", e) else None
        except (SyntaxError, TypeError, ValueError):
            return None
    cfg = {}
    text = app["source/platform/3ds/hwsys.c"]
    body = text[text.index("\nvoid hw_config_defaults(void) {\n"):]
    for l in body[:body.index("\n}\n")].split("\n"):
        m = re.match(r"\s*((?:g_cfg\.\w+ = )+)(.+?);", l)
        for k in re.findall(r"g_cfg\.(\w+) = ", m.group(1)) if m else ():
            cfg[k] = m.group(2)
    if len(cfg) < 50:
        fails.append("hw_config_defaults is not read right: %d keys" % len(cfg))
    want, unread = {}, []
    for p, text in app.items():
        for g, e in re.findall(r"(?m)^\s*(g_\w+) = ([^;]*g_cfg\.\w+[^;]*);", text):
            if g not in first or g in OTHER:
                continue
            e = re.sub(r"^replaying \? .* : (?=g_cfg\.\w+$)", "", e)  # (no replay)
            e = re.sub(r"replog_(?:trifar|water)_state\((g_cfg\.\w+), replaying, \w+, (\w+)\)", r"(\1 < 0 and \2 or \1)", e)  # -1: not named
            e = re.sub(r"g_cfg\.(\w+)", lambda m: "(%s)" % cfg.get(m.group(1), "0"), e)
            v = number(e.replace(" and ", " && ").replace(" or ", " || "))
            if v is None:
                unread.append("%s in %s" % (g, p))
            else:
                want[g] = v
    ok("a switch is set in a form that this check cannot read (or is none: OTHER)", not unread, ", ".join(unread))

    def forgotten(sim):
        i = sim.index(" on[] = {")
        on = dict((n, number(v)) for n, v in re.findall(r'\{"(g_\w+)", ([^}]+)\}', sim[i:sim.index("};", i)]))
        return dict((g, v) for g, v in want.items() if on.get(g, number(first[g])) != v)
    sim = rd("tools/layout/armsim/armsim.c")
    lost = forgotten(sim)
    ok("the app runs with other switches than the simulator that counts for the order (armsim.c, the list on[])", not lost,
       ", ".join("%s %d" % x for x in sorted(lost.items())))
    for g in want:
        if want[g] != number(first[g]):  # (its value in the app is not the core's own)
            ok("the planted fault: %s is not in the simulator's list" % g, list(forgotten(re.sub(r'\{"%s", [^}]+\},?\s*' % g, "", sim, count=1))) == [g])
    said.append("the simulator runs with the app's %d switches" % len(want))


# ------------------------------------------------------------------------------------------------ the packing
def asked(text):
    """what is wrong with the question of build_cia.sh (its text) whether the program was proven"""
    i = text.find('if [ -n "$REL" ]; then\n  # version.h')
    block = text[i:text.find("\nfi\n", i) + 1] if 0 <= i < text.find('"$MAKEROM" -f cia') else ""
    m = re.search(r'\n  "\$PY" -I tools/layout/coldsplit_check\.py --proven (?:.*\n)*?.*exit 1; }\n', block)
    if not m:
        return ["a release is packed without the question"]
    r, a, b = [], b"a program", b"a program of the next minute"
    line = "%s 2026-01-01 00:00, 605 planted faults found\n"
    for what, program, book, right in (("no proof at all", a, None, False), ("another program's proof", a, line % hashlib.sha256(b).hexdigest(), False),
                                       ("its proof", a, line % hashlib.sha256(b).hexdigest() + line % hashlib.sha256(a).hexdigest(), True),
                                       ("the proof of the build before", b, line % hashlib.sha256(a).hexdigest(), False)):
        d = folder("a release", {"tools/layout/coldsplit_check.py": rd("tools/layout/coldsplit_check.py"), "sarecomp3ds.elf": program.decode()})
        if book:
            os.makedirs(d + "/build")
            open(d + "/build/proven.txt", "w").write(book)
        rc, s = shell('PY=$1 NAME=sarecomp3ds\ncd "$2" || exit 2\n' + m.group(0) + "echo packed\n", sys.executable.replace("\\", "/"), d)
        if (rc == 0 and s.endswith("packed\n")) != right or not right and "refused: " not in s:
            r.append("with %s: %s" % (what, s.strip()[-200:]))
    return r


def packing():
    text = rd("tools/packaging/build_cia.sh")
    w = asked(text)
    ok("build_cia.sh --release and the proof", not w, "; ".join(w))
    ok("the planted fault: a release that does not wait for the answer", asked(without(text, "-raw.elf $NAME.elf --plant 50, and build nothing between that and this\"; exit 1; }",
                                                                                      "-raw.elf $NAME.elf --plant 50\"; }  # exit 1; }")) != [])
    said.append("a release is packed only if it was proven")


if not SH:
    print("FAIL: no sh on PATH (run it through tests/run.sh)")
    sys.exit(1)
os.makedirs(OUT, exist_ok=True)
stopped()
release()
switches()
packing()
for f in fails:
    print("FAIL " + f)
print("order_tools: " + "; ".join(said))
sys.exit(1 if fails else 0)
