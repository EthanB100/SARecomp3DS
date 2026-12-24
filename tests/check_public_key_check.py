"""The guard's key rule (tools/check_public.py, check_file): a signing key in any of its dresses is refused, whatever
the line ends, and an ordinary file is not. The texts are put together here from pieces, so that this file does not
match the rule itself. And the names of files that hold the game's memory or are made from its code, the start-up image's
and the generated ones: git ignores them and the guard refuses them, the start-up image's also under a name of one's
own, the table of tools/recomp/hiddentab.py also by its first line.
usage: python -I tests/check_public_key_check.py [ROOT]     exit code: 1 if a case failed."""
import importlib.util
import os
import re
import subprocess
import sys

ROOT = sys.argv[1] if len(sys.argv) > 1 else "."
spec = importlib.util.spec_from_file_location("check_public", os.path.join(ROOT, "tools", "check_public.py"))
cp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cp)

PRIV = "pri" + "v:"
HEX = "    " + ":".join(["3a"] * 15) + ":\n"
BEGIN = "-----BEGIN " + "PRIVATE " + "KEY-----\n"
B64 = "MC4CAQAwBQYDK2Vw" + "BCIEIAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\n"
DERHEX = "302e0201003005" + "06032b657004220420" + "00" * 32 + "\n"
cases = [  # (name, text, refused)
    ("an OpenSSL text dump", "ED25519 Private-Key:\n" + PRIV + "\n" + HEX + "pub:\n" + HEX, 1),
    ("the dump with blanks after the label", PRIV + "  \t\n" + HEX, 1),
    ("a PEM file", BEGIN + B64 + "-----END " + "PRIVATE " + "KEY-----\n", 1),
    ("the bare PKCS#8 base64", "key = " + B64, 1),
    ("the bare PKCS#8 hex", DERHEX, 1),
    ("a public key", "-----BEGIN PUBLIC KEY-----\nMCowBQYDK2VwAyEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\n"
                     "-----END PUBLIC KEY-----\n", 0),
    ("the word in a sentence", "the " + PRIV + " line of a dump is refused\n", 0),
    ("a C label", "    " + PRIV + "if (x) goto out;\n", 0),
]
fails = n = 0
for name, text, refused in cases:
    for eol in ("\n", "\r\n"):
        data = text.replace("\n", eol).encode()
        errors = []
        cp.check_file("tests/x.txt", data, {}, {}, errors)
        got = int(any(c == "key" for c, _, _ in errors))
        n += 1
        if got != refused:
            fails += 1
            print("FAIL: %s with %s line ends: %s" % (name, "CR LF" if eol == "\r\n" else "LF",
                                                      "refused" if got else "passed"))
for g in ("k1.pem", "reserve/k2.pem", "a.key", "x.p12"):
    errors = []
    cp.check_file(g, b"text\n", {}, {}, errors)
    n += 1
    if not any(c == "key" for c, _, _ in errors):
        fails += 1
        print("FAIL: the file name %s passed" % g)
# the packed copy's name as the app gives it (platform/3ds/main.c), and a name of one's own (SA_SNAPCOPY)
main_c = open(os.path.join(ROOT, "source", "platform", "3ds", "main.c"), encoding="utf-8").read()
copy = re.search(r'g_snapcopy_path = DATA_DIR "/([^"]+)"', main_c)
names = ["postpal-main-ram.bin", "mine" + os.path.splitext(copy.group(1))[1] if copy else "", copy.group(1) if copy else ""]
in_git = subprocess.run(["git", "-C", ROOT, "rev-parse", "--git-dir"], capture_output=True).returncode == 0
made = ["source/recomp/" + f for f in ("recomp_blocks_00.c", "arm7_static.inc", "hidden_table.inc", "hidden_table.inc.new")]
for g in [d + f + t for f in names for t in ("", ".tmp") for d in ("", "some/folder/")] + made + ["source/recomp_fast/recomp_table.c"]:
    errors = []
    cp.check_file(g, b"text\n", {}, {}, errors)
    n += 1
    if not any(c == "path" for c, _, _ in errors):
        fails += 1
        print("FAIL: the guard passes a file named %s" % g)
    if in_git:  # by the repository's own .gitignore, not by a rule of this machine
        rule = subprocess.run(["git", "-C", ROOT, "check-ignore", "--no-index", "-v", g], capture_output=True, text=True).stdout
        n += 1
        if not rule.startswith(".gitignore:"):
            fails += 1
            print("FAIL: git does not ignore a file named %s" % g)
# the table's own first lines, as the tool writes them, in a file with any name
tool = open(os.path.join(ROOT, "tools", "recomp", "hiddentab.py"), encoding="utf-8").read()
errors = []
cp.check_file("source/core/natives/x.c", re.search(r"^HEAD = '''(.*?)'''", tool, re.M | re.S)[1].encode(), {}, {}, errors)
n += 1
if not any(c == "gen" for c, _, _ in errors):
    fails += 1
    print("FAIL: the guard passes hiddentab.py's table under another name (%s)" % errors)
print("check_public_key: %d cases, %d failed" % (n, fails))
sys.exit(1 if fails else 0)
