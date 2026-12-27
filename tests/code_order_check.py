"""The order of the code inside the functions (tools/layout/coldsplit.py --order; docs/design/code-order.md) on a program that
needs no game data: tests/code_order_sample.c is compiled by the 3DS compiler, its blocks are put in many random orders, and
every time tools/layout/coldsplit_check.py must prove that it is the same program and a run in the simulator
(tests/code_order_run.c) must give the same results. Another build label must pass, with its first letter in the code, and
another letter must not. Then faults are planted in the moved code, one of each kind, and in the tool itself, in what it does
with constants of two words and with asm statements: the check, or the assembler, must find every one. Of all these proofs only
a whole one against the compiler's own output may be noted as one (coldsplit_check.py --book, --proven), and for that very
file. When the tool moves a function that the linker leaves out of the program, only the table of its switch differs, which
nobody reads: the check must give the line that leaves the function alone.
usage: python -I tests/code_order_check.py DEVKITARM_BIN LIBCTRU RUNNER OUT [ORDERS]    exit code: 1 if anything failed."""
import os
import random
import re
import struct
import subprocess
import sys

BIN, CTRU, RUNNER, OUT = (os.path.abspath(a).replace("\\", "/") for a in sys.argv[1:5])
ORDERS = int(sys.argv[5]) if len(sys.argv) > 5 else 12
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GCC = BIN + "/arm-none-eabi-gcc"
ARCH = "-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -marm".split()
FLAGS = "-Wall -O3 -mword-relocations -ffunction-sections -fomit-frame-pointer -std=gnu11 -ffp-contract=off".split() + ARCH
TOOL, CHECK = ROOT + "/tools/layout/coldsplit.py", ROOT + "/tools/layout/coldsplit_check.py"
BOOK = OUT + "/proven.txt"  # (not the tree's own list)
fails = []


def sh(cmd, ok=True):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if ok and r.returncode:
        print("FAIL: %s\n%s" % (" ".join(cmd)[:300], (r.stdout + r.stderr)[-1500:]))
        sys.exit(1)
    return r


def split(name, *args, source="sample", tool=TOOL):
    return sh([sys.executable, "-I", tool, "%s/%s.cs1.s" % (OUT, source), "%s/%s.s" % (OUT, name)] + list(args)).stdout


def program(name, ok=True):
    """NAME.s assembled and linked as the app is; the ELF's path (without ok: None if the assembler refuses it)"""
    r = sh([GCC] + ARCH + ["-Wa,--fatal-warnings", "-c", "%s/%s.s" % (OUT, name), "-o", "%s/%s.o" % (OUT, name)], ok)
    if r.returncode:
        return None
    sh([GCC, "-specs=3dsx.specs"] + ARCH + ["-Wl,--section-ordering-file=" + ROOT + "/source/platform/3ds/textorder.ld",
        "%s/%s.o" % (OUT, name), "-L" + CTRU + "/lib", "-lctru", "-lm", "-o", "%s/%s.elf" % (OUT, name)])
    return "%s/%s.elf" % (OUT, name)


def section(d, name):
    """(the header of the section NAME, all headers) of the ELF file d"""
    so, = struct.unpack_from("<I", d, 32)
    es, n, si = struct.unpack_from("<3H", d, 46)
    sh_ = [struct.unpack_from("<10I", d, so + es * i) for i in range(n)]
    return next(s for s in sh_ if d[sh_[si][4] + s[0]:].split(b"\0", 1)[0] == name), sh_


def marks(path):
    """[(hash, number of blocks, address: 0 when the linker left the function out)] of .debug_sablk"""
    d = open(path, "rb").read()
    s, _ = section(d, b".debug_sablk")
    k, end, r = s[4], s[4] + s[5], []
    while k + 4 <= end:
        w, m = struct.unpack_from("<2I", d, k)
        if w == 0x4B424153:
            k += 8 + 4 * m
            continue
        h0, h1, c = struct.unpack_from("<3I", d, k + 8)
        r.append(("%08x%08x" % (h0, h1), c, w))
        k += 20 + 2 * (c + c % 2)
    return r


def check(name, plain="plain"):
    r = sh([sys.executable, "-I", CHECK, "%s/%s.elf" % (OUT, plain), program(name)], ok=False)
    return r.returncode, r.stdout + r.stderr


def proof(plain, name, *args):
    r = sh([sys.executable, "-I", CHECK, "%s/%s.elf" % (OUT, plain), "%s/%s.elf" % (OUT, name), "--book", BOOK] + list(args), ok=False)
    return r.returncode, r.stdout


def is_proven(name):
    return not sh([sys.executable, "-I", CHECK, "--proven", "%s/%s.elf" % (OUT, name), "--book", BOOK], ok=False).returncode


def run(name):
    r = subprocess.run([RUNNER, "%s/%s.elf" % (OUT, name), "300"], capture_output=True, text=True)
    return r.stdout.strip() if not r.returncode else "stopped: " + r.stderr[:200]


os.makedirs(OUT, exist_ok=True)
if os.path.exists(BOOK):
    os.remove(BOOK)
sh([GCC] + FLAGS + ["-g0", "-dA", "-S", ROOT + "/tests/code_order_sample.c", "-o", OUT + "/sample.cs1.s"])
open(OUT + "/plain.s", "w", newline="\n").write(open(OUT + "/sample.cs1.s").read())
program("plain")
if not re.search(r"\ns_back:(\n(?!\t\.size).*)*\tldrsb\t", open(OUT + "/plain.s").read()):
    fails.append("s_back has no switch table with signed bytes: the sample no longer asks for one")
if len(re.findall(r"\n\tadr\t", open(OUT + "/plain.s").read())) < 5:
    fails.append("s_dbl and s_two have fewer than five constants of two words: the sample no longer asks for them")
want = run("plain")
if not re.match(r"[0-9A-F]{8} ", want):
    print("FAIL: the plain program does not run in the simulator: %s" % want)
    sys.exit(1)
split("marked", "--marks", "--no-guess")
fns = marks(program("marked"))
nobody = [(h, n) for h, n, at in fns if n and not at]
fns = [(h, n) for h, n, at in fns if at]
if len(nobody) != 1:
    fails.append("the linker leaves %d functions out of the program, not s_nobody alone" % len(nobody))
rc, said = check("marked")
if rc or " 0 walked" not in said:
    fails.append("the marks alone change the code: " + said[-300:])

rnd = random.Random(1)
turned = switches = places = 0
for k in range(ORDERS + 1):
    name = "order%d" % k
    if k == ORDERS:  # GCC's guess, as the generated files without counts; the function that the linker leaves out stays as it is
        open(OUT + "/alone.txt", "w", newline="\n").write("".join("%s %d 0-%d\n" % (h, n, n - 1) for h, n in nobody))
        if not re.search(r", [3-9] labels behind a pool given to the next block", split(name, "--marks", "--freq", "0.005", "--order", OUT + "/alone.txt")):
            fails.append("%s: no pool between a jump and a rare block: s_pool0 to s_pool5 no longer ask for one" % name)
    else:
        lines = []
        for h, n in fns:
            if not n:
                continue
            p = [0, 1, 0.5, 0.1, 0.9, rnd.random()][k % 6]
            hot = [i for i in range(1, n) if rnd.random() < p]
            if k % 3 == 2:  # any order
                rnd.shuffle(hot)
            lines.append("%s %d %s" % (h, n, ",".join(map(str, [0] + hot))))
        open("%s/%s.txt" % (OUT, name), "w", newline="\n").write("\n".join(lines) + "\n")
        if "a switch table with signed bytes 1" not in split(name, "--marks", "--no-guess", "--order", "%s/%s.txt" % (OUT, name)):
            fails.append("%s: s_back is not left alone" % name)
    rc, said = check(name)
    if rc:
        fails.append("%s: %s" % (name, said[-400:]))
    got = run(name)
    if got.split()[0] != want.split()[0]:
        fails.append("%s: other results: %s against %s" % (name, got, want))
    m = re.search(r"(\d+) conditions turned, (\d+) switches followed, (\d+) places", said)
    turned, switches, places = turned + int(m.group(1)), switches + int(m.group(2)), places + int(m.group(3))
if turned < ORDERS or switches < ORDERS or places < ORDERS:
    fails.append("the orders do not reach what they are for: %d conditions turned, %d switches, %d places" % (turned, switches, places))

rc, said = proof("plain", "order%d" % ORDERS, "--plant", "50")
if rc or not re.search(r"\b[5-9]\d\d faults planted in the moved code, 0 not found", said):
    fails.append("the faults the check plants itself: " + said[-300:])

# ---- the tool with a fault of its own: an order must show it. These orders bring all blocks of a function together in any way
mix = random.Random(2)


def wild(i):
    name = "wild%d" % i
    if i == len(wilds):
        with open("%s/%s.txt" % (OUT, name), "w", newline="\n") as f:
            for h, n in fns:
                f.write("%s %d %s\n" % (h, n, ",".join(map(str, [0] + mix.sample(range(1, n), n - 1)))) if n else "")
        split(name, "--marks", "--no-guess", "--order", "%s/%s.txt" % (OUT, name))
        wilds.append(open("%s/%s.s" % (OUT, name)).read())
    return "%s/%s.txt" % (OUT, name), wilds[i]


wilds = []
text = open(TOOL, encoding="utf-8").read()
TWO = 'return "adr", m.group(1), m.group(2), int(m.group(3) or 0), 2'
tools = [("a constant of two words copied as one", TWO, TWO[:-1] + "1"),
         ("a constant of two words taken from the head of its pool", TWO, TWO.replace("int(m.group(3) or 0)", "0")),
         ("a constant of two words loaded with a condition, copied as one", 'reg.startswith("d") or op.startswith("ldrd") else 1', 'reg.startswith("d") or op == "ldrd" else 1'),
         ("an asm statement at a block's end left open", "            out.extend(close_asm(body))\n", "            pass\n"),
         ("a jump to an asm statement's own label taken for the end of the way", 'return not re.match(r"\\s*\\d+[bf]\\b", ops)', "return True")]
for k, (what, right, wrong) in enumerate(tools):
    if text.count(right) != 1:
        fails.append("%s: coldsplit.py has other lines now where this check changes it" % what)
    open("%s/tool%d.py" % (OUT, k), "w", encoding="utf-8", newline="\n").write(text.replace(right, wrong))
    for i in range(ORDERS):
        order, right = wild(i)
        split("tool%d" % k, "--marks", "--no-guess", "--order", order, tool="%s/tool%d.py" % (OUT, k))
        if open("%s/tool%d.s" % (OUT, k)).read() != right:
            if not program("tool%d" % k, ok=False):  # (the assembler refuses it)
                break
            rc, said = check("tool%d" % k)
            if rc == 1 and "MISMATCH" in said:
                break
    else:
        fails.append("%s: no order shows it" % what)
rc, said = check("wild0")
if rc or run("wild0").split()[0] != want.split()[0]:
    fails.append("wild0: " + said[-400:])

# ---- the function that the linker left out, moved by an order and by GCC's guess
for h, n in nobody:
    open(OUT + "/nobody.txt", "w", newline="\n").write("%s %d %s\n" % (h, n, ",".join(map(str, [0] + list(range(n - 1, 0, -1))))))
    for what, args in ("an order", ("--no-guess", "--order", OUT + "/nobody.txt")), ("GCC's guess", ("--freq", "0.005")):
        split("nobody", "--marks", *args)
        rc, said = check("nobody")
        if rc != 1 or not re.search(r"; 1 mismatches\n  MISMATCH \.rodata: .*\n    code_order_sample\.txt: %s %d 0-%d\n" % (h, n, n - 1), said):
            fails.append("a function that the linker leaves out, moved by %s: the check does not say what to do: %s" % (what, said[-500:]))

# ---- which proof is noted: order3 has parts of coldsplit.py's (.cold), order2 any order, tool0 a fault
for plain, name, args, right, what in (("plain", "order2", (), 0, "without planted faults"), ("plain", "order2", ("--plant", "2", "--only", "^s_"), 0, "of some functions"),
                                       ("order3", "order2", ("--plant", "2"), 0, "against a program that went through coldsplit.py too"),
                                       ("plain", "tool0", ("--plant", "2"), 1, "that finds a fault")):
    rc, said = proof(plain, name, *args)
    if rc != right:
        fails.append("a proof %s ends with %d: %s" % (what, rc, said[-300:]))
    if is_proven(name):
        fails.append("a proof %s is noted as a whole one" % what)
if proof("plain", "order2", "--plant", "2")[0] or not is_proven("order2") or not is_proven("order%d" % ORDERS):
    fails.append("a whole proof is not noted")
other = bytearray(open(OUT + "/order2.elf", "rb").read())
other[-1] ^= 1
open(OUT + "/other.elf", "wb").write(other)
if is_proven("other"):
    fails.append("a program that differs in one byte from a proven one counts as proven")

# ---- a place of the linker's that is in no section (in the same way in both programs): nothing may be read there and called equal
for what in "in front of", "behind":
    for name in "plain", "order2":
        d = bytearray(open("%s/%s.elf" % (OUT, name), "rb").read())
        s, sh_ = section(d, b".rel.rodata")
        at, size = sh_[s[7]][3], sh_[s[7]][5]
        struct.pack_into("<I", d, s[4], at - 8 if what == "in front of" else at + size)
        open("%s/%s-out.elf" % (OUT, name), "wb").write(d)
    rc, said = proof("plain-out", "order2-out")
    if rc != 1 or "\n  MISMATCH .rodata: a relocation outside the section" not in said:
        fails.append("a relocation %s its section: %s" % (what, said[-300:] or "the check stops without a word"))

# ---- a program with another build label: the compiler writes the label's first letter into the code (s_label)
sh([GCC] + FLAGS + ["-DLABEL=\"f9e8d7c6 2026-02-02T11:11Z\"", "-g0", "-dA", "-S", ROOT + "/tests/code_order_sample.c", "-o", OUT + "/label.cs1.s"])
split("label0", "--marks", "--no-guess", source="label")
back = ["%s %d %s" % (h, n, ",".join(map(str, [0] + list(range(n - 1, 0, -1))))) for h, n, at in marks(program("label0")) if n and at]
open(OUT + "/label1.txt", "w", newline="\n").write("\n".join(back) + "\n")
split("label1", "--marks", "--no-guess", "--order", OUT + "/label1.txt", source="label")
for name in "label0", "label1":
    rc, said = check(name)
    if rc or "stands in the code of s_label\n" not in said:
        fails.append("%s: another build label: %s" % (name, said[-400:]))
text = open(OUT + "/label1.s").read()
at = text.index("\ns_label:")
i = re.compile(r"\tmov\tr\d+, #102\n").search(text, at)
if not i or "\t.size\ts_label" in text[at:i.start()]:
    fails.append("s_label has no first letter in its code: the sample no longer asks for it")
else:
    open(OUT + "/label2.s", "w", newline="\n").write(text[:i.end() - 2] + "3\n" + text[i.end():])  # #103: the letter of neither label
    # the two letters in a function that does not have the label's address
    a, b = (open("%s/%s.cs1.s" % (OUT, n)).read().split("\n") for n in ("sample", "label"))
    j = next(j for j in range(a.index("s_wide:"), len(a)) if re.match(r"\tmov\tr\d+, #\d+$", a[j]) and a[j] == b[j])
    for t, n, name in (a, 49, "label3p"), (b, 102, "label3"):
        t[j] = "%s#%d" % (t[j].split("#")[0], n)
        open("%s/%s.s" % (OUT, name), "w", newline="\n").write("\n".join(t))
    program("label3p")
    for name, plain, what in ("label2", "plain", "a third letter in the label's place"), ("label3", "label3p", "the label's letters in a function without the label"):
        rc, said = check(name, plain)
        if rc != 1 or "MISMATCH" not in said:
            fails.append("%s is not found (%s.s)" % (what, name))

# ---- planted faults, in the text of order2 (any order, half of the blocks gone)
base = open(OUT + "/order2.s").read().split("\n")
where, fn = [], None  # which function a line belongs to
for l in base:
    m = re.match(r'\t\.section\t\.(?:cold)?text\.(\w+)', l)
    fn = m.group(1) if m else fn
    where.append(fn)
IN = lambda i: where[i] is not None and where[i].startswith("s_") and where[i] not in ("s_goto", "s_nobody")  # (s_nobody is not in the program)
INV = dict(zip("eq ne cs cc mi pl vs vc hi ls ge lt gt le".split(), "ne eq cc cs pl mi vc vs ls hi lt ge le gt".split()))


def pick(rx, more=lambda i: True):
    c = [i for i, l in enumerate(base) if IN(i) and re.match(rx, l) and more(i)]
    return rnd.choice(c) if c else None


def is_code(l):
    return l.startswith("\t") and not l.startswith(("\t.", "\t@"))


COND = r"\tb(eq|ne|cs|cc|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)\t(\.L\w+)$"


def f_condition_not_turned(t):
    i = pick(COND)
    m = re.match(COND, t[i])
    t[i] = "\tb%s\t%s" % (INV[m.group(1)], m.group(2))


def f_other_condition(t):
    i = pick(COND)
    m = re.match(COND, t[i])
    t[i] = "\tb%s\t%s" % (rnd.choice([c for c in INV if c not in (m.group(1), INV[m.group(1)])]), m.group(2))


def other_place(t, i):
    """a label of a block of the same function that this line does not name"""
    c = [j for j in range(len(t)) if where[j] == where[i] and re.match(r"\.L\w+:$", t[j]) and t[j][:-1] not in t[i] and is_code(t[j + 1])]
    return t[rnd.choice(c)][:-1]


def f_branch_elsewhere(t):
    i = pick(COND)
    t[i] = re.sub(r"\.L\w+$", other_place(t, i), t[i])


def f_jump_elsewhere(t):
    i = pick(r"\tb\t\.L\w+$")
    t[i] = "\tb\t" + other_place(t, i)


def f_jump_lost(t):
    i = pick(r"\tb\t\.L\w+$", lambda i: is_code(base[i - 1]) and not re.match(r"\tb(\w\w)?\t|\tbx|\tpop", base[i - 1]))
    t[i] = "\tnop"


def f_constant_changed(t):
    i = pick(r"\t\.word\t-?\d+$")
    t[i] = "\t.word\t%d" % (int(t[i].split()[1]) ^ 1 << rnd.randrange(31))


def f_constant_lost(t):
    i = pick(r"\t\.word\t-?\d+$", lambda i: base[i + 1].startswith("\t.word\t") and base[i + 1] != base[i])
    t[i] = t[i + 1]


def f_other_constant(t):
    rx = r"\tldr\t(\w+), (\.L\w+)(?:\+(\d+))?$"
    i = pick(rx)
    m = re.match(rx, t[i])
    t[i] = "\tldr\t%s, %s+%d" % (m.group(1), m.group(2), int(m.group(3) or 0) + 4)


ENTRY = r"\t\.(byte|2byte|short|hword)\t\((\.L\w+)-(\.L\w+)-4\)/4$"


def f_switch_entry_elsewhere(t):
    c = [i for i in range(len(t)) if re.match(ENTRY, t[i])]
    i = rnd.choice(c)
    j = rnd.choice([j for j in c if t[j].split("-")[1] == t[i].split("-")[1] and t[j] != t[i]])
    t[i] = t[j]


def f_two_switch_entries_swapped(t):
    c = [i for i in range(len(t) - 1) if re.match(ENTRY, t[i]) and re.match(ENTRY, t[i + 1]) and t[i] != t[i + 1]]
    i = rnd.choice(c)
    t[i], t[i + 1] = t[i + 1], t[i]


def f_instruction_lost(t):
    i = pick(r"\t(add|sub|eor|orr|and|str|mul)\t")
    t[i] = "\tnop"


def f_two_instructions_swapped(t):
    i = pick(r"\t(add|sub|eor|mov|ldr|str)\t", lambda i: is_code(base[i + 1]) and base[i + 1] != base[i] and not re.match(r"\tb", base[i + 1]))
    t[i], t[i + 1] = t[i + 1], t[i]


def f_other_register(t):
    i = pick(r"\tadd\tr(\d), ")
    m = re.match(r"\tadd\tr(\d), ", t[i])
    t[i] = "\tadd\tr%d, " % ((int(m.group(1)) + 1) % 8) + t[i][m.end():]


def f_call_of_another_function(t):
    i = pick(r"\tbl\tslow$")
    t[i] = "\tbl\tnote"


def f_address_of_another_function(t):
    c = [i for i in range(len(t)) if t[i] == "\t.word\tslow"]
    t[rnd.choice(c)] = "\t.word\tnote"


def f_address_with_another_offset(t):
    i = pick(r"\t\.word\t\S+-65\d\d\d$")
    v, off = t[i].rsplit("-", 1)
    t[i] = "%s-%d" % (v, int(off) - 4)


def f_block_lost(t):
    c = [i for i in range(len(t) - 3) if IN(i) and re.match(r"\.L\w+:$", t[i]) and all(is_code(x) and not x.startswith("\tb") for x in t[i + 1:i + 4])]
    i = rnd.choice(c)
    t[i + 1:i + 4] = ["\tnop"] * 3


def f_runs_into_constants(t):
    c = [i for i in range(1, len(t) - 2) if IN(i) and re.match(r"\tb\t\.L\w+$|\tpop\t.*pc}$|\tbx\tlr$", t[i])
         and any(x.startswith("\t.word\t") for x in t[i + 1:i + 5]) and is_code(t[i - 1])]
    t[rnd.choice(c)] = "\tnop"


kinds = [(n[2:].replace("_", " "), f) for n, f in sorted(globals().items()) if n.startswith("f_") and callable(f)]
found = seen = 0
for k, (what, f) in enumerate(kinds):
    t = list(base)
    try:
        f(t)
    except (IndexError, TypeError, StopIteration):
        t = base
    if t == base:
        fails.append("the fault \"%s\" could not be planted" % what)
        continue
    open("%s/fault%d.s" % (OUT, k), "w", newline="\n").write("\n".join(t))
    rc, said = check("fault%d" % k)
    if rc == 1 and "MISMATCH" in said:
        found += 1
    else:
        fails.append("the planted fault \"%s\" is not found (fault%d.s)" % (what, k))
    seen += run("fault%d" % k).split()[0] != want.split()[0]
for f in fails:
    print("FAIL: " + f)
print("code_order: %d orders of the blocks proven the same program and run with the same results (%d conditions turned, %d switches); another build label passes; %d of %d planted faults found (a run of the program shows %d), and %d in the tool"
      % (ORDERS + 1, turned, switches, found, len(kinds), seen, len(tools)))
sys.exit(1 if fails else 0)
