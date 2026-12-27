"""The table of the drawing work that a step which is not drawn leaves out (source/recomp/hidden_table.inc).

Without the game: the operations have the numbers that hidden_table.h and tools/recomp/hiddentab.py give them, and the
calls that the runner's shadow watches (hidcheck.c) are the judged ones of tools/recomp/sh4live.py. The table's form has
the number that both name, and the compiler (SA_CC, from tests/run.sh) refuses a table of another form. When the table
cannot be made tools/make_set.sh says so and goes on, and tries again the next time; it makes the table again when the
tool, a module that the tool reads or hidden_table.h has changed. ./build.sh --release stops when the table, or another
generated file that a release needs, is missing.
The table is made from the game (tools/make_set.sh) and never committed; when this checkout has none the last line says
so, and nothing more is checked. Its form: the rows lie in the order of their places, and the ones of a place follow each
other; every operation is a known one with its numbers in range, uses a temporary value only after it was made, and
refuses only before the first one that writes; what it loads is still what was there at the matrix push; the stack words
lie in the row's range; the ranges of code are in main memory and in order, and the code that hidden.c describes by its
address is in one of them.
With the disc (SA_GDI) and the snapshot folder (SA_CONTENT, tools/local.env) hiddentab.py then makes the table again: it
must be the one that is there, with its registers followed through every program of the disc. Without them the last line
says that this was not done.
usage: python -I tests/hidden_table_check.py [ROOT]     exit code: 1 if anything failed. About a minute with the disc."""
import hashlib
import os
import re
import shutil
import subprocess
import sys

ROOT = sys.argv[1] if len(sys.argv) > 1 else "."
TOOL = os.path.join(ROOT, "tools", "recomp", "hiddentab.py")
TABLE = os.path.join(ROOT, "source", "recomp", "hidden_table.inc")
fails = []


def rd(*p):
    with open(os.path.join(ROOT, *p), encoding="utf-8") as f:
        return f.read()


def bad(s):
    if len(fails) < 10:
        print("  FAIL " + s)
    fails.append(s)


HEADER, PY = rd("source", "core", "natives", "hidden_table.h"), rd("tools", "recomp", "hiddentab.py")
RULE = rd("source", "core", "natives", "hidden.h") + rd("source", "core", "natives", "hidden.c")


# ---- the numbers of the header and of the tool
def enum(first):
    """the names and values of the header's enum that starts with first"""
    body = re.sub(r"/\*.*?\*/", "", re.search(r"enum \{(\s*%s\b.*?)\}" % first, HEADER, re.S)[1], flags=re.S)
    v, out = 0, {}
    for x in body.split(","):
        n, _, k = x.partition("=")
        if n.strip():
            v = int(k) if k.strip() else v
            out[n.strip()] = v
            v += 1
    return out


def names(line):
    return [x.strip() for x in re.sub(r"[()\s]+", " ", line).split(",") if x.strip()]


SRC, DST, OP, COND, ALU = (enum(x) for x in ("HID_K", "HID_STACK", "HID_END", "HID_EQ", "HID_ADD"))
tool = {n: i for i, n in enumerate(names(re.search(r"^(SRC_K.*?) = range", PY, re.M)[1]))}
tool.update({n: i for i, n in enumerate(names(re.search(r"^(DST_STACK.*?) = range", PY, re.M)[1]))})
tool.update({n: 48 + i for i, n in enumerate(names(re.search(r"^\((OP_END.*?)\) = range\(48", PY, re.M | re.S)[1]))})
for n, v in tool.items():
    k, _, x = n.partition("_")
    x = {"TREE": "WALK", "TREEREGS": "WALKREGS"}.get(x, x) if k == "OP" else x
    if {"SRC": SRC, "DST": DST, "OP": OP}[k].get("HID_" + x) != v:
        bad("the tool's %s is not the header's HID_%s" % (n, x))
if len(tool) != len(SRC) + len(DST) + len(OP):
    bad("the header and the tool have not the same operations")
alu = re.findall(r'"(\w+)"', re.search(r"^ALU = \[(.*?)\]", PY, re.M | re.S)[1])
if ["HID_" + x.upper() for x in alu] != list(ALU):
    bad("the header and the tool have not the same functions")
if len(re.findall(r'"', re.search(r"^CONDS = \[(.*?)\]", PY, re.M)[1])) != 2 * len(COND):
    bad("the header and the tool have not the same conditions")
NTEMP = int(re.search(r"#define HID_NTEMP (\d+)", HEADER)[1])
if NTEMP != int(re.search(r"^NTEMP = (\d+)", PY, re.M)[1]):
    bad("the header and the tool have not the same number of temporary values")
JUDGED = sorted(set(re.findall(r"^    (?:\(\"\w+\.PRS\", )?0x(0C[0-9A-F]{6})\)?: \"", re.search(
    r"^JUDGED = \{(.*?)^\}", rd("tools", "recomp", "sh4live.py"), re.M | re.S)[1], re.M)))
WATCHED = sorted(re.findall(r"0x(0C[0-9A-F]{6})u", re.search(
    r"k_judged\[\] = \{(.*?)\};", rd("source", "platform", "host", "hidcheck.c"), re.S)[1]))
if JUDGED != WATCHED or not JUDGED:
    bad("the shadow does not watch the judged calls: %s" % " ".join(sorted(set(JUDGED) ^ set(WATCHED))))

# ---- the number of the table's form
# What each number stands for: a hash of the header's words from the first record on, and of how the tool packs an
# operation. A new number gets a new line here; a change that leaves the form as it was (a word in a comment) puts the new
# hash into the last line.
FORMS = {1: "a383a2e0e63b1ead"}
ABI = int(re.search(r"^#define HID_TABLE_ABI (\d+)$", HEADER, re.M)[1])
if ABI != int(re.search(r"^TABLE_ABI = (\d+)", PY, re.M)[1]):
    bad("the header and the tool give the table's form different numbers")
form = " ".join((HEADER[HEADER.index("typedef struct HidRow"):] + re.search(r"self\.ops\.append\((.*)\)", PY)[1]).split())
form = hashlib.sha256(form.encode()).hexdigest()[:16]
if FORMS.get(ABI) != form or ABI != max(FORMS):
    bad("the table's form is not the one that number %d stands for (now %s): when what a table means has changed, raise "
        "HID_TABLE_ABI in hidden_table.h and TABLE_ABI in hiddentab.py; then FORMS in tests/hidden_table_check.py" % (ABI, form))


def refused(number, table):
    """does the compiler refuse this table with this number in the header?"""
    d = os.path.join(ROOT, "build", "tests", "hidden_form")
    shutil.rmtree(d, ignore_errors=True)
    for p, text in (("core/natives/hidden_table.h", re.sub(r"(?m)^(#define HID_TABLE_ABI )\d+$", r"\g<1>%d" % number, HEADER)),
                    ("core/natives/hidden_table.c", rd("source", "core", "natives", "hidden_table.c")),
                    ("recomp/hidden_table.inc", table)):
        os.makedirs(os.path.dirname(os.path.join(d, p)), exist_ok=True)
        with open(os.path.join(d, p), "w") as f:
            f.write(text)
    p = subprocess.run([CC, "-E", "-I", d, "-I", os.path.join(ROOT, "source"), os.path.join(d, "core/natives/hidden_table.c")],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    shutil.rmtree(d, ignore_errors=True)
    if p.returncode and "has another form" not in p.stderr:
        bad("the compiler does not get to the table's number: " + (p.stderr.strip().splitlines() or ["no words"])[0])
    return p.returncode != 0


CC = os.environ.get("SA_CC") or shutil.which("clang")
if CC:
    for number, table, want in ((ABI, "#define HID_MADE_ABI %d\n" % ABI, False), (ABI, "#define HID_MADE_ABI %d\n" % (ABI + 1), True),
                                (ABI + 1, "#define HID_MADE_ABI %d\n" % ABI, True), (1, "", False), (2, "", True)):
        if refused(number, table) != want:
            bad("the compiler %s a table %s with a header of form %d" % (
                "takes" if want else "refuses", "of form " + table.split()[-1] if table else "without a number", number))

# ---- what the scripts do without the table
def modules(first):
    """the tool and the modules of tools/ that it reads, but for the one that only reads the settings"""
    seen, todo = [], [first]
    while todo:
        f = todo.pop()
        if f in seen:
            continue
        seen.append(f)
        for m in re.findall(r"(?m)^ *import (\w+)|^ *from (\w+) import", rd(*f.split("/"))):
            todo += [p for p in ("tools/%s/%s.py" % (x, m[0] or m[1]) for x in ("recomp", "disc")) if os.path.exists(os.path.join(ROOT, p))]
    if len(seen) < 6:
        bad("the modules that %s reads are not found: only %s" % (first, " ".join(seen)))
    return seen


def scripts():
    sh, bash = shutil.which("sh"), shutil.which("bash")
    if not sh or not bash:
        return "the scripts not tried (no shell)"
    d = os.path.join(ROOT, "build", "tests", "hidden_scripts")
    shutil.rmtree(d, ignore_errors=True)

    def put(p, text=""):
        os.makedirs(os.path.dirname(os.path.join(d, p)), exist_ok=True)
        with open(os.path.join(d, p), "w", newline="\n") as f:
            f.write(text)

    def run(shell, *a, **env):
        e = {k: v for k, v in os.environ.items() if not k.startswith(("SA_", "EXTRA_CFLAGS"))}
        p = subprocess.run([shell, *a], cwd=d, env=dict(e, SA_LOCAL_ENV="none.env", **env), stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, text=True)
        return p.returncode, p.stdout

    # build.sh as far as its build slot, in a folder that has nothing else (SA_BUILD_SLOT_ONLY: it takes one and ends)
    need = ["source/recomp_fast/recomp_table.c", "source/recomp_fast/recomp_whole.c", "build/nolink_fast.txt",
            "build/linkorder_fast.ld", "source/recomp/arm7_static.inc", "source/recomp/hidden_table.inc", "build/blockorder"]
    put("build.sh", rd("build.sh"))
    put("tools/localenv.sh", rd("tools", "localenv.sh"))

    def release():
        rc, said = run(sh, "build.sh", "--release", SA_BUILD_SLOT_ONLY="1", SA_BUILD_SLOTS="1", SA_BUILD_SLOTS_DIR="slots")
        shutil.rmtree(os.path.join(d, "slots"), ignore_errors=True)
        m = re.search(r"without generated files that a release needs:(.*) \(docs/BUILDING\.md\)", said)
        return rc, [x for x in m[1].split() if "/" in x] if m else [], said.strip().splitlines()[-1:] or ["no words"]

    rc, missing, said = release()
    if not rc or not set(need) <= set(missing):
        bad("build.sh --release without any generated file: exit %d, %s" % (rc, said[0]))
    for f in dict.fromkeys(missing + need):  # (a name without a dot is a folder)
        if "." in os.path.basename(f):
            put(f, "#define SH4GEN_ABI 515\n#define SH4GEN_LINKS 1\n#define SH4GEN_CLINKS 1\n")
        else:
            os.makedirs(os.path.join(d, f), exist_ok=True)
    rc, missing, said = release()
    if rc or missing or not said[0].startswith("build slot: "):
        bad("build.sh --release with every generated file does not build: exit %d, %s" % (rc, said[0]))
    for f in need:
        os.rename(os.path.join(d, f), os.path.join(d, "away"))
        rc, missing, said = release()
        if not rc or missing != [f]:
            bad("build.sh --release without %s: exit %d, %s" % (f, rc, said[0]))
        os.rename(os.path.join(d, "away"), os.path.join(d, f))

    # make_set.sh's step alone, with a tool that fails and then one that does not
    step = re.search(r"^step_hidden\(\) \{\n.*?^\}\n", rd("tools", "make_set.sh"), re.M | re.S)
    scan = re.search(r"^SCAN=\(.*?\)\n", rd("tools", "make_set.sh"), re.M | re.S)
    if not step or not scan:
        bad("tools/make_set.sh has no step_hidden or no SCAN")
        return "the scripts not all tried"
    put("step.sh", '''set -u
say() { echo "$*"; }; die() { echo "$*"; exit 1; }; mins() { echo 0; }; redo() { return 1; }; sig() { printf '%s\\n' "$@"; }
made() { printf '%s\\n' "$@"; }
''' + scan[0] + '''fresh() { [ -f "$W/$1.sig" ] && [ "$(cat "$W/$1.sig")" = "$2" ]; }
SA_GDI=disc CONTENT=content G=disc C=content W=work PY=./tool
''' + step[0] + "step_hidden\necho goes on\n")
    put("work/none")
    table, sig = (os.path.join(d, *x) for x in (("source", "recomp", "hidden_table.inc"), ("work", "hidden.sig")))
    os.remove(table)
    put("tool", "#!/bin/sh\necho 'no such disc'\nexit 1\n")
    os.chmod(os.path.join(d, "tool"), 0o755)
    rc, said = run(bash, "step.sh")
    if rc or "WARNING" not in said or "no such disc" not in said or not said.endswith("goes on\n") or os.path.exists(sig):
        bad("make_set.sh with a table that cannot be made: exit %d, %s" % (rc, " / ".join(said.strip().splitlines()[-2:])))
    put("tool", "#!/bin/sh\necho made > source/recomp/hidden_table.inc\n")
    for want in ("done in", "up to date"):
        rc, said = run(bash, "step.sh")
        if rc or want not in said or not os.path.exists(table):
            bad("make_set.sh's table: exit %d, not '%s': %s" % (rc, want, " / ".join(said.strip().splitlines()[-2:])))
    if os.path.exists(sig):
        with open(sig) as f:
            asked = f.read().split()
        for f in ["source/core/natives/hidden_table.h", "source/core/sh4_optable.h"] + modules("tools/recomp/hiddentab.py"):
            if f not in asked:
                bad("make_set.sh does not make the table again when %s has changed" % f)
    shutil.rmtree(d, ignore_errors=True)
    return "the scripts without the table"


tried = scripts()

# ---- the table
if not os.path.exists(TABLE):
    print("%s hidden_table: the tool's %d numbers and %d judged calls, %s; SKIP (no source/recomp/hidden_table.inc: "
          "tools/make_set.sh makes it from your disc)" % ("FAIL" if fails else "OK", len(tool), len(JUDGED), tried))
    sys.exit(1 if fails else 0)
C = rd("source", "recomp", "hidden_table.inc")
made = re.search(r"(?m)^#define HID_MADE_ABI (\d+)$", C)
if (int(made[1]) if made else 1) != ABI:
    bad("the table has another form (%s) than the header (%d): tools/recomp/hiddentab.py make" % (made[1] if made else 1, ABI))


def array(name):
    m = re.search(r"\b%s\[\] = \{(.*?)\n\};" % name, C, re.S)
    if not m:
        raise SystemExit("FAIL hidden_table: no array " + name)
    return m[1]


def ints(s):
    return [int(x, 0) for x in re.findall(r"-?0x[0-9A-F]+|-?\d+", s)]


def tuples(name):
    return [tuple(ints(x)) for x in re.findall(r"\{([^{}]*)\}", array(name).replace("u", ""))]


K, OPS = ints(array("g_hid_k").replace("u", "")), ints(array("g_hid_ops").replace("u", ""))
ROWS, GROUPS, MEMBERS = tuples("g_hid_rows"), tuples("g_hid_groups"), ints(array("g_hid_members"))
CODE, MAIN = tuples("g_hid_code"), tuples("g_hid_main")
MORE = int(re.search(r"#define HID_MORE (\d+)", HEADER)[1])
S = {v: k[4:] for k, v in SRC.items()}
D = {v: k[4:] for k, v in DST.items()}
O = {v: k[4:] for k, v in OP.items()}
# what a piece writes beside the stack: hidden.c's k_area, with the addresses that it and the header give
NUM = {n: int(v, 16) for n, v in re.findall(r"#define (\w+) (0x[0-9A-F]+)u", HEADER + RULE)}
AREA = re.search(r"k_area\[\] = \{(.*?)\};", RULE, re.S)[1]
WRITTEN = [(NUM[n], NUM[n] + (NUM[k] if k in NUM else int(k))) for n, k in re.findall(r"\{OFF\((\w+)\), (\w+)\}", AREA)]


def row_ok(row):
    """walks one row's operations; returns what is wrong, or None"""
    ret, go, at, group, pop, levels, lo, hi = row
    have, wrote, regs, words = set(), False, set(), set()      # temporary values; registers and stack words written
    while True:
        if at >= len(OPS):
            return "has no end"
        w = OPS[at]
        at += 1
        what, a, d, k = w & 63, w >> 6 & 31, (w >> 11 & 127) - ((w >> 10) & 128), (w >> 18) - ((w >> 17) & 0x4000)
        need, makes, writes, refuses, name = [], None, False, False, O.get(what)
        if name == "END":
            return "goes on at a stack word that it wrote" if go < 256 and go // 4 in words else None
        if name is None:
            if what & 7 not in S or what >> 3 not in D:
                return "has an unknown operation %d" % what
            s, t = S[what & 7], D[what >> 3]
            if s in ("K", "LK") and not 0 <= k < len(K):
                return "names a constant that is not there"
            if s in ("T", "LT"):
                need.append(a)
            if s == "LR" and a > 15:
                return "loads from an address in a float register"
            if s in ("R", "LR") and a in regs or s == "LR" and a == 15 and k // 4 in words:
                return "loads a register or a stack word that it wrote"
            if s == "LK" and any(lo_ <= K[k] < hi_ for lo_, hi_ in WRITTEN):
                return "loads a word that a piece writes"
            if t == "TEMP":
                makes = d
            else:
                writes = True
            if t == "STACK" and not lo <= d <= hi:
                return "writes the stack word %d outside of its range" % d
            if t == "TREE" and not 0 <= d < 8 or t == "WORD" and d not in (0, 1) or t == "REG" and not (
                    6 <= d < 15 or 28 <= d < 32 or d in (33, 34)):
                return "writes to a register or word that it may not"
            (regs if t == "REG" else words if t == "STACK" else set()).add(d)
        elif name in ("CHECK_R", "CHECK_T"):
            refuses = True
            need += [a] if name == "CHECK_T" else []
            if k not in (0, 1, 3) or name == "CHECK_R" and a > 15:
                return "has a check that means nothing"
        elif name == "IF":
            refuses, need = True, [a, d]
            if not 0 <= k >> 1 < len(COND):
                return "has an unknown condition"
        elif name == "IFEQ":
            refuses, need = True, [a]
            if d not in (0, 1) or not 0 <= k < len(K):
                return "has a condition that means nothing"
        elif name in ("LDB_R", "LDW_R", "LDB_T", "LDW_T"):
            makes = d
            need += [a] if name[-1] == "T" else []
            if name[-1] == "R" and a > 15:
                return "loads from an address in a float register"
        elif name == "ALU":
            makes, need = d, [a, k >> 6]
            if not 0 <= k & 63 < len(ALU):
                return "has an unknown function"
            if k & 63 >= ALU["HID_NEG"]:
                need = [a]
        elif name == "WALK":
            writes, need = True, [a]
            if not lo <= d <= hi:
                return "walks a tree from outside of its stack range"
            if not 0 <= k <= levels & (MORE - 1):
                return "walks a tree with more matrices than it has"
        elif name == "WALKREGS":
            writes = True
            if regs & set(range(8, 15)):
                return "loads a register or a stack word that it wrote"
        elif name == "CTX":
            writes, makes = True, d
        elif name == "GUARD":
            refuses = True
            if a > 15 or not 0 <= k < len(K):
                return "has a guard that means nothing"
        if refuses and wrote:
            return "can refuse after it wrote something"
        wrote |= writes
        if any(x not in have for x in need):
            return "uses a temporary value before it was made"
        if makes is not None:
            if not 0 <= makes < NTEMP:
                return "makes a temporary value too many"
            have.add(makes)


for a, end in WRITTEN:  # the check itself: a row that loads such a word is refused
    K.append(end - 4)
    OPS += [SRC["HID_LK"] | DST["HID_TEMP"] << 3 | len(K) - 1 << 18, OP["HID_END"]]
    if row_ok((0, 0x0C010000, len(OPS) - 2, 0, 0, 0, 0, 0)) != "loads a word that a piece writes":
        bad("a row that loads %08X would pass" % (end - 4))
    del K[-1], OPS[-2:]
if len(WRITTEN) != 6:
    bad("hidden.c names %d areas that a piece writes, not 6" % len(WRITTEN))
for i, r in enumerate(ROWS):
    why = row_ok(r) if len(r) == 8 else "does not have eight numbers"
    if why:
        bad("row %d (%08X) %s" % (i, r[0], why))
        continue
    prev, more = ROWS[i - 1] if i else None, r[5] & MORE
    if prev and prev[0] > r[0]:
        bad("row %d (%08X) is not in order" % (i, r[0]))
    if more and (i + 1 == len(ROWS) or ROWS[i + 1][0] != r[0] or ROWS[i + 1][3] != r[3]):
        bad("row %d (%08X): the next one is not of its place" % (i, r[0]))
    if r[3] >= len(GROUPS) or not r[6] <= 0 <= r[7] or not (r[1] < 256 or 0x0C010000 <= r[1] & 0x1FFFFFFF < 0x0D000000):
        bad("row %d (%08X): its group, stack range or end is not possible" % (i, r[0]))
    if 0x0C900000 <= r[0] & 0x1FFFFFFF and not GROUPS[r[3]][1]:
        bad("row %d (%08X) is of a stage and has no code to check" % (i, r[0]))
for f, n in GROUPS:
    if f + n > len(MEMBERS):
        bad("a group ends behind the members")
if any(m >= len(CODE) for m in MEMBERS):
    bad("a member that is no range of code")
for what, rs in (("stage", CODE), ("main", MAIN)):
    for lo, n, _ in rs:
        if lo & 1 or n & 1 or not n or not 0x0C000000 <= lo & 0x1FFFFFFF or (lo & 0x1FFFFFFF) + n > 0x0D000000:
            bad("a %s range of code that is not possible: %08X" % (what, lo))
if any(a[0] + a[1] > b[0] for a, b in zip(MAIN, MAIN[1:])):
    bad("the main program's ranges are not in order")
for x in sorted(set(re.findall(r"0x8C[0-9A-F]{6}", re.sub(r"/\*.*?\*/", "", RULE, flags=re.S)))):
    a = int(x, 16) & 0x1FFFFFFF         # the program's code ends in front of 8C660000; the library's words lie behind it
    if a < 0x0C660000 and not any(lo & 0x1FFFFFFF <= a < (lo & 0x1FFFFFFF) + n for lo, n, _ in MAIN):
        bad("%s, which hidden.c describes, is in no range of code" % x)
said = "%s; %d places, %d rows, %d operations, %d ranges of code" % (
    tried, len({(r[0], r[3]) for r in ROWS}), len(ROWS), len(OPS), len(CODE) + len(MAIN))

# ---- made again from the game
sys.path[0:0] = [os.path.join(ROOT, "tools")]
import localenv  # noqa: E402

localenv.load()
gdi = os.environ.get("SA_GDI")
if not gdi or not os.path.exists(gdi):
    again = "not made again (no disc image: SA_GDI)"
else:
    p = subprocess.run([sys.executable, "-I", TOOL, "check", "--work", os.path.join(ROOT, "build", "tests", "hidden")],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    last = (p.stdout.strip().splitlines() or ["no output"])[-1]
    if p.returncode:
        bad("made again from the game: " + last)
    else:
        found, read = (re.search(x, p.stdout) for x in (r"all (\d+) programs found", r"followed through (\d+) programs"))
        if not found or not read or found[1] != read[1]:
            bad("the registers were not followed through every program of the disc")
    again = "made again from the game: " + ("the same" if not p.returncode else "ANOTHER")
print("%s hidden_table: %s; %s" % ("FAIL" if fails else "OK", said, again))
sys.exit(1 if fails else 0)
