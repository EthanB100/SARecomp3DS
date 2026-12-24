#!/usr/bin/env python3
"""Cuts whole functions out of a C source, unchanged, into a file that a check includes: so the 3DS's own code runs on the
PC against models of the system calls (tests/run.sh: bottom_bg, update_state).

A function is named by its first line, given whole, and ends at the first "}" in column 0. --lines cuts a piece of a longer
one instead, from its first line to the next one that is LAST, both given whole with their spaces (keymix_log: the game
loop's). --replace changes one exact piece of the source first (it must occur once): run.sh plants the fault a check is
there for, and the check must then fail.
usage: python -I tests/cut_functions.py SRC.c OUT.inc [--replace OLD NEW]... {FIRST_LINE | --lines FIRST LAST}..."""
import sys

args = sys.argv[1:]
if len(args) < 3:
    sys.exit(__doc__)
path, out, args = args[0], args[1], args[2:]
src = open(path, encoding="utf-8", newline="").read().replace("\r\n", "\n")
while args and args[0] == "--replace":
    old, new, args = args[1], args[2], args[3:]
    if src.count(old) != 1:
        sys.exit("cut_functions: found %d times in %s: %r" % (src.count(old), path, old[:80]))
    src = src.replace(old, new)
cut = []
while args:
    lines = args[0] == "--lines"
    head, last, args = (args[1], args[2], args[3:]) if lines else (args[0], "}", args[1:])
    a = src.find("\n" + head + "\n")
    b = src.find("\n" + last + "\n", a)
    if a < 0 or b < 0 or src.count("\n" + head + "\n") != 1:
        sys.exit("cut_functions: %s has no %s (or more than one) that begins %r" % (path, "piece" if lines else "function", head))
    cut.append(src[a + 1:b + len(last) + 2])
if not cut:
    sys.exit("cut_functions: no function named")
open(out, "w", encoding="utf-8", newline="\n").write("\n".join(cut))
print("cut_functions: %d pieces from %s" % (len(cut), path))
