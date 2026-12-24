"""Check of the disc wording and of the app messages the documents quote (host only, no game data).

The owner's rule: no public or player-facing text names the disc's version number ("v1.003"); they say "the European
release" (and "PAL, MK-5100050" where a code helps). Code comments may keep the number, and so may the few check values
that compare the disc's header with it. This check:
  1. finds no "1.003" in any tracked document (*.md, *.txt outside tests/update), in any string literal of the C
     sources (source/core, source/platform: what the app shows or logs), in any string of the Python tools (their
     help, their messages) or in any line of the shell tools that is not a comment, but for the listed check values;
  2. finds each app message that README.md and docs/MODS.md quote in the C sources as they quote it (the boot checks'
     two refusals of docs/MODS.md, word for word with their placeholders; the quoted fragments of README.md's
     troubleshooting rows);
  3. finds the cure in the message about a cut-off postpal-main-ram.bin, and the same cure in README.md's row.
usage: python -I tests/disc_wording_check.py [ROOT]     exit code: 1 if anything failed."""
import io
import os
import re
import subprocess
import sys
import tokenize

ROOT = sys.argv[1] if len(sys.argv) > 1 else "."
NUM = re.compile(r"1\.003")
# check values: the files that compare the disc's header with the number (and the generated table's literal)
ALLOW = {"tools/disc/mkgameid.py", "source/core/hw/gameid_tab.h", "tests/disc_wording_check.py"}
fails = []
checks = 0


def rd(rel):
    return io.open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace").read()


def c_literals(src):
    """the C string literals outside comments, adjacent ones joined, the common escapes resolved"""
    out, cur, i, n = [], None, 0, len(src)
    while i < n:
        c = src[i]
        if src.startswith("//", i):
            i = src.find("\n", i)
            i = n if i < 0 else i
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2)
            i = n if j < 0 else j + 2
        elif c == "'":
            j = i + 1
            while j < n and src[j] != "'":
                j += 2 if src[j] == "\\" else 1
            i = j + 1
        elif c == '"':
            j, s = i + 1, []
            while j < n and src[j] != '"':
                if src[j] == "\\" and j + 1 < n:
                    s.append({"n": "\n", "t": "\t", '"': '"', "\\": "\\"}.get(src[j + 1], "\\" + src[j + 1]))
                    j += 2
                else:
                    s.append(src[j])
                    j += 1
            cur = (cur or "") + "".join(s)
            i = j + 1
            continue  # a literal right after this one joins it (only blanks between)
        elif c in " \t\r\n":
            i += 1
            continue
        else:
            i += 1
        if cur is not None:
            out.append(cur)
            cur = None
    if cur is not None:
        out.append(cur)
    return out


def tracked():
    r = subprocess.run(["git", "-C", ROOT, "ls-files"], capture_output=True, text=True)
    if r.returncode:
        sys.exit("disc_wording: git ls-files failed")
    return [p for p in r.stdout.splitlines() if not p.startswith("source/recomp")]


# 1. the number
for rel in tracked():
    if rel in ALLOW:
        continue
    ext = os.path.splitext(rel)[1].lower()
    try:
        if ext in (".md", ".txt"):
            checks += 1
            for k, line in enumerate(rd(rel).split("\n"), 1):
                if NUM.search(line):
                    fails.append("%s:%d: a document names the version number: %s" % (rel, k, line.strip()[:100]))
        elif ext in (".c", ".h") and rel.startswith(("source/core/", "source/platform/")):
            checks += 1
            for s in c_literals(rd(rel)):
                if NUM.search(s):
                    fails.append("%s: a string the app shows or logs names the version number: %r" % (rel, s[:100]))
        elif ext == ".py":
            checks += 1
            toks = tokenize.generate_tokens(io.StringIO(rd(rel)).readline)
            for t in toks:
                if t.type == tokenize.STRING and NUM.search(t.string):
                    fails.append("%s:%d: a string of the tool names the version number: %s" % (rel, t.start[0], t.string[:100]))
        elif ext == ".sh":
            checks += 1
            for k, line in enumerate(rd(rel).split("\n"), 1):
                if NUM.search(line) and not line.lstrip().startswith("#"):
                    fails.append("%s:%d: the tool names the version number: %s" % (rel, k, line.strip()[:100]))
    except (OSError, tokenize.TokenError, SyntaxError) as e:
        fails.append("%s: cannot read it: %s" % (rel, e))

# 2. the quotes
lits = []
for rel in tracked():
    if rel.endswith((".c", ".h")) and rel.startswith(("source/core/", "source/platform/3ds/")):
        lits += c_literals(rd(rel))
flat = [s.replace("\n", " ") for s in lits]
mods, readme = rd("docs/MODS.md"), rd("README.md")


def quote(desc, ok):
    global checks
    checks += 1
    if not ok:
        fails.append("the quoted message is not the app's: " + desc)


def in_app(q):
    """a quoted message is in the app's strings: each piece between "..." is part of one string, or reads as one
    format string whose printf fields (%s, %d, ...) are filled by other strings of the app (a leading "N " stands for a
    number field)"""
    for piece in [x.strip() for x in q.split("...") if x.strip()]:
        if piece.startswith("N "):
            piece = piece[2:]
        if any(piece in s for s in flat):
            continue
        ok = False
        for pat in PATS:
            m = pat.match(piece) if pat else None
            if m and all(g.strip() == "" or any(g in s for s in flat) for g in m.groups()):
                ok = True
                break
        if not ok:
            return False
    return True


def fmt_pat(s):
    """a format string as a pattern, its fields as groups; None when it has no field or under five letters of its own"""
    parts = re.split(r"%[-+ #0-9.]*[a-zA-Z]", s.strip())
    if len(parts) < 2 or len("".join(parts).strip()) < 5:
        return None
    return re.compile("(.*?)".join(re.escape(x) for x in parts) + "$")


PATS = [fmt_pat(s) for s in flat]


# docs/MODS.md, "The boot checks": the two refusals as indented lines, placeholders for the printf fields
snap = [s for s in lits if "postpal-main-ram.bin is not" in s]
disc = [s for s in lits if "this app runs only" in s]
quote("the app has one snapshot refusal (has %d)" % len(snap), len(snap) == 1)
quote("the app has one disc refusal (has %d)" % len(disc), len(disc) == 1)
if len(snap) == 1:
    w = re.sub(r"%0?8?X, want %0?8?X\)%s\n$", "X, want Y)", snap[0])
    quote("docs/MODS.md: " + w, ("\n    " + w + "\n") in mods)
if len(disc) == 1:
    w = disc[0].replace('"%s" "%s" area "%s"', '"<product>" "<version>" area "<area>"')
    w = re.sub(r"%s\n$", "", w)
    quote("docs/MODS.md: " + w, ("\n    " + w + "\n") in mods)
# README.md's troubleshooting table: every quoted message of its first column
sec = readme[readme.find("## Troubleshooting"):]
sec = sec[:sec.find("\n## ", 3)]
rows = [l for l in sec.split("\n") if l.startswith("| `")]
quote("README.md has its troubleshooting rows (%d)" % len(rows), len(rows) >= 5)
for l in rows:
    for q in re.findall(r"`([^`]*)`", l.split("|")[1]):
        quote("README.md: " + q, in_app(q))

# 3. the cure of a cut-off start-up image, on the line the 3DS shows under "Boot failed" (dc_hw.c) and in README.md's row
CUT = "postpal-main-ram.bin is cut short"
cut = [s for s in lits if CUT in s]
quote("the app has one message for a cut-off start-up image (has %d)" % len(cut), len(cut) == 1)
for s in cut:
    quote("it says the cure: " + s.strip(), "delete it" in s and "makes it again from your disc" in s)
    quote("it fits the 255 characters the 3DS keeps of a line", len(re.sub(r"%u", "16777216", s)) <= 255)
row = [l for l in rows if CUT in l.split("|")[1]]
quote("README.md's row about it says the same cure", len(row) == 1 and
      "Delete `postpal-main-ram.bin`: the next start makes it again from your disc." in row[0].split("|")[2])

for f in fails:
    print("FAIL: " + f)
print("disc_wording: %d files and quotes checked, %d failed" % (checks, len(fails)))
sys.exit(1 if fails else 0)
