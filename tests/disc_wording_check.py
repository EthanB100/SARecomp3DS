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
  3. finds the cure in the message about a cut-off postpal-main-ram.bin, and the same cure in README.md's row;
  4. finds the page about a copy of the disc that is cut off or damaged on both ways to it (main.c: the first start and
     the later ones), its cure on the page and in README.md's row, and no line that is too long for the console;
     docs/MODS.md quotes the log's line; and every red text of the app is written in the bright red;
  5. finds no key that docs/CONFIG.md marks as one for tests in what players read: README.md and each version's part of
     CHANGELOG.md before "For contributors:". A key named there is a key they try, and such a key may show a wrong
     picture, or in config.txt stop the console at every start. Marked is a key by the first words of its row, or by the
     words above its table: the section "Test keys", and a sentence "But for `x`, ... these keys are test keys".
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

# 4. a copy of the disc that is cut off or damaged: the page (main.c disc_copy_page) and its two callers
COPY = "The copy of your disc on the SD card"
CURE = "Copy the .gdi and all of its tracks to the SD card again."
main = rd("source/platform/3ds/main.c")
body = main[main.find("static void disc_copy_page("):]
body = body[:body.find("\n}\n")]
page = [s for s in c_literals(body)]
quote("the page has its two reasons and one cure (%d texts)" % len(page), len(page) == 3 and
      [s.startswith(COPY) for s in page] == [True, True, False] and "is\nnot complete." in page[0] and
      page[2].replace("\n", " ").strip() == CURE)
for s in page + [s for s in c_literals(main) if s.startswith("A modified disc cannot be prepared:")]:
    for line in s.split("\n"):
        quote("39 characters a line at most: " + line, len(line) <= 39)
calls = re.sub(r"\s+", " ", re.sub(r"/\*.*?\*/", "", main, flags=re.S))
quote("the first start looks at the copy and shows the page", re.search(
    r"const int copy = st == COLD_FAILED \? gameid_copy\(gdi\) : GAMEID_COPY_UNKNOWN; "
    r"if \(copy != GAMEID_COPY_UNKNOWN\) \{ disc_copy_page\(copy\);", calls))
quote("a later start shows the page", "if (!ok) { if (gameid_copy_cut()) disc_copy_page(GAMEID_COPY_CUT); else {" in calls)
row = [l for l in rows if COPY + " is not complete" in l.split("|")[1]]
quote("README.md's row about it says the same cure", len(row) == 1 and
      CURE[:-1] in row[0].split("|")[2].replace("`", ""))
# the page of the first start whose disc's boot files passed: the disc may be a modified one, which nothing there can tell. It
# asks (a statement would be wrong for a damaged copy, or for a console that computed something differently), once: with
# disc_check=0 the sentence for modified discs follows on every page of this kind
MOD = "Is your disc modified? Then start once\\nwith the unmodified disc.\\n"
branch = calls[calls.find('shout(31, "The game could not be prepared on\\nthis console - %s\\n", see_log());'):]
branch = branch[:branch.find("}")]
quote("the page about this console asks for a modified disc", calls.count(MOD) == 1 and
      'shout(0, "The disc\'s boot files passed their\\nchecks.\\n"); if (g_cfg.disc_check) shout(0, "' + MOD + '");' in branch)
for line in MOD.split("\\n"):
    quote("39 characters a line at most: " + line, len(line) <= 39)
row = [l for l in rows if "The game could not be prepared on this console" in l.split("|")[1]]
quote("README.md's row about it says the same", len(row) == 1 and
      "If your disc is modified, start once with the unmodified disc ([docs/MODS.md](docs/MODS.md)); otherwise" in row[0])
# every red text goes through ui_msg, which asks for the library's bright red (its plain one is hard to read on black)
quote("ui_msg writes red with the bold flag, the other colours plain", main.count(
    'if (colour) printf("\\x1b[%d%sm%s\\x1b[0m", colour, colour == 31 ? ";1" : "", buf);') == 1)
quote("nothing in the app writes red by itself", not any(re.search(r"\\x1b\[(?:[0-9;]*;)?31[;m]", s) for s in lits))
log = [s for s in lits if s.startswith("the copy of the disc is not complete")]
quote("docs/MODS.md: the copy that is not complete", len(log) == 1 and
      "\n    the copy of the disc is not complete: <file> (lba N, N bytes) is not whole in the track files (N sectors in "
      "the data track)" + re.sub(r"%s\n$", "", log[0].split("%s", 1)[1]) + "\n" in mods and
      any("(lba %u, %u bytes) is not whole in the track files (%u sectors in the data track)" in s for s in lits))

# 5. the keys for tests: those whose row in docs/CONFIG.md begins with one of these words, and all of a table that says so
#    above its rows, but for the keys that the sentence takes out and those that have a row of their own in another table
MARK = re.compile(r"\b[Tt]est only\b|\bbuild only\b|\ba test\b|\bfor tests\b")
# named to players on purpose: `stereo=0` keeps the top screen flat, no wrong picture and no stop
ON_PURPOSE = {("README.md", "stereo")}
WORDS = {"card", "stereo"}  # a word of plain English too: only `card` or card= names the key
keys, plain = set(), set()
for sec in re.split(r"(?m)^(?=## )", rd("docs/CONFIG.md")):
    said = re.search(r"(?:But for ([^,]*),(?:(?!\n\n).)*?)?\bthese\s+keys\s+are\s+test\s+keys\b", sec, re.S)
    whole = said is not None or sec.startswith("## Test keys\n")
    out = set(re.findall(r"`([a-z0-9_]+)`", said[1] or "")) if said else set()
    for line in sec.split("\n"):
        cell = line.split("|")
        if len(cell) >= 5 and cell[1].strip().startswith("`"):
            names = set(re.findall(r"`([a-z0-9_]+)(?:<[a-z]+>)?`", cell[1]))  # (`stereo_k_<kind>`: the words before <)
            marked = MARK.search("|".join(cell[3:])[:70]) or whole
            keys |= names - out if marked else set()
            plain |= set() if marked else names
keys -= plain


def names_key(text, k):
    """does the text name the key k?"""
    if k in WORDS:
        return re.search(r"`%s`|(?<![a-z0-9_])%s=" % (k, k), text)
    return re.search(r"(?<![a-z0-9_])%s%s" % (k, "" if k.endswith("_") else r"(?![a-z0-9_])"), text)


quote("docs/CONFIG.md has its keys for tests (%d)" % len(keys), len(keys) >= 30 and keys >= {
    "stripidx", "keymix", "card", "replay_any", "update_test_version", "stereo_force", "stereo_strong_px", "stereo_k_", "stereo"})
quote("a key of the Menu or of another table is none for tests: %s" % (keys & {"stereo_strong", "tails_follows", "top800", "log"}),
      not keys & {"stereo_strong", "tails_follows", "top800", "log"})
for k in keys:  # the rule itself: such a line would be found, and a plain sentence about the SD card is no key
    quote("a line that names `%s` would pass" % k, names_key("Set `%s%s=1` for more." % (k, "stage" if k[-1] == "_" else ""), k))
quote("the words card and stereo alone are no keys", not any(names_key("The SD card, in stereo sound.", k) for k in WORDS))
changes = rd("CHANGELOG.md")
players = [("README.md", readme)] + [("CHANGELOG.md, " + v.split("\n", 1)[0].lstrip("# "), v.split("\nFor contributors:\n")[0])
                                     for v in re.split(r"(?m)^(?=## )", changes)[1:]]
quote("CHANGELOG.md has its parts for contributors", "\nFor contributors:\n" in changes)
for name, text in players:
    checks += 1
    for k in sorted(keys):
        if names_key(text, k) and (name, k) not in ON_PURPOSE:
            fails.append("%s: players read of `%s`, a key for tests (docs/CONFIG.md)" % (name, k))

for f in fails:
    print("FAIL: " + f)
print("disc_wording: %d files and quotes checked, %d failed" % (checks, len(fails)))
sys.exit(1 if fails else 0)
