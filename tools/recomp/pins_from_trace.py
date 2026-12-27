#!/usr/bin/env python3
"""Pins for the tier rules, from the block trace of a recording.

A block gets the ordinary form (v2) when the trace counts say that it is hot; a place no trace reached runs in the slow
form (threaded), however hot it is there. This tool takes a trace of such a place and the installed fast set's table, and
writes a pin line for every block of the trace that the set holds in the slow form and that ran often enough
(docs/design/threaded-tier.md, "Tier rules"). Its output is made from the game: never commit it.

An address counts as it ran, all 32 bits of it: the table has the main program at 8C......, the stages mostly at 0C......,
some blocks at both, and a row serves only its own address. A pin with the other one names no block.

usage: python -I tools/recomp/pins_from_trace.py TRACE.satb... [--table recomp_table.c] [--rules FILE...] [--min N]
         [--range LO-HI] [--note TEXT] [--out FILE]

  --table  the set's table (default source/recomp_fast/recomp_table.c)
  --rules  rule files whose pins are left out (they are in the set's rules already)
  --min    instructions a block must have run over the whole trace (default 20000)
  --range  physical addresses of the blocks, hex (default all: 0C000000-0CFFFFFF)
  --note   a word for the comments
  --out    the file with the pins (default: only the summary)
  --selftest  a forged trace and table

Trace: SA_NO_RECOMP=1 SA_TRACE_BLOCKS=<file>.satb with SA_REPLAY=<log> (docs/BUILDING.md, "Recordings of your own play").
"""
import argparse
import os
import re
import struct
import sys
import tempfile

REC = 268
ROW = re.compile(r"\s+\{0x([0-9A-F]{8})u, (\d+), (\d+), 0x([0-9A-F]{8})u, (\w+)\}")
PIN = re.compile(r"\s*pin\s+([0-9A-Fa-f]{8})\s+([0-9A-Fa-f]{8})\s+(\d+)")


def fnv(b):
    h = 2166136261
    for x in b:
        h = ((h ^ x) * 16777619) & 0xFFFFFFFF
    return h


def table(path):
    """PC -> [(instructions, bytes, hash, function)] in the table's order (the first match runs)"""
    rows = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = ROW.match(line)
            if m:
                rows.setdefault(int(m[1], 16), []).append((int(m[2]), int(m[3]), int(m[4], 16), m[5]))
    if not rows:
        sys.exit("%s: no rows of a generated table" % path)
    return rows


def trace(path):
    d = open(path, "rb").read()
    if d[:4] != b"SATB":
        sys.exit("%s: not a block trace" % path)
    n = struct.unpack_from("<I", d, 4)[0]
    if len(d) != 8 + n * REC:
        sys.exit("%s: %d records announced, %d bytes" % (path, n, len(d)))
    for i in range(n):
        o = 8 + i * REC
        pc, _, count = struct.unpack_from("<3I", d, o)
        yield pc, count, d[o + 12:o + REC]


def known(paths):
    s = set()
    for p in paths:
        for line in open(p, encoding="utf-8", errors="replace"):
            m = PIN.match(line)
            if m:
                s.add((int(m[1], 16), int(m[2], 16), int(m[3])))
    return s


def pins(rows, paths, have, least, lo, hi):
    """[(instructions run, runs, pc, row)] of the slow form's blocks, the dearest first; and how the trace divides"""
    runs, tot = {}, {"v2": 0, "slow": 0, "none": 0}
    for p in paths:
        for pc, count, code in trace(p):
            hit = next((r for r in rows.get(pc, ()) if r[1] <= 256 and fnv(code[:r[1]]) == r[2]), None)
            kind = "none" if hit is None else "slow" if hit[3].startswith("T_") else "v2"
            tot[kind] += count * (hit[0] if hit else 1)
            if kind == "slow" and count:
                k = (pc, hit)
                runs[k] = runs.get(k, 0) + count
    out = [(n * r[0], n, pc, r) for (pc, r), n in runs.items()
           if n * r[0] >= least and lo <= pc & 0x1FFFFFFF <= hi and (pc, r[2], r[1]) not in have]
    return sorted(out, key=lambda t: (-t[0], t[2])), tot


def lines(found, note):
    return ["pin %08X %08X %d    # %s%d runs\n" % (pc, r[2], r[1], note + ": " if note else "", n) for _, n, pc, r in found]


def selftest():
    code = [bytes((i * 7 + j) & 255 for j in range(256)) for i in range(4)]
    with tempfile.TemporaryDirectory() as d:
        t, s, r = (os.path.join(d, x) for x in ("t.c", "t.satb", "r.txt"))
        with open(t, "w") as f:
            f.write("  {0x8C010000u, 8, 16, 0x%08Xu, T_a},\n" % fnv(code[0][:16]))
            f.write("  {0x8C010000u, 4, 8, 0x%08Xu, B_a},\n" % fnv(code[1][:8]))
            f.write("  {0x0C900000u, 10, 20, 0x%08Xu, T_b},\n" % fnv(code[2][:20]))
            f.write("  {0x0C900100u, 10, 20, 0x%08Xu, T_c},\n" % fnv(code[3][:20]))
            f.write("  {0x0C900200u, 10, 20, 0x%08Xu, T_d},\n" % fnv(code[3][:20]))  # one block at both addresses, run at 8C
            f.write("  {0x8C900200u, 10, 20, 0x%08Xu, T_d},\n" % fnv(code[3][:20]))
        rec = [(0x8C010000, 5000, code[0]), (0x8C010000, 9000, code[1]), (0x0C900000, 1000, code[2]), (0x0C900100, 999, code[3]),
               (0x8C900200, 1001, code[3]), (0x8C900000, 7, code[2])]  # the last one has a row at the other address only
        with open(s, "wb") as f:
            f.write(b"SATB" + struct.pack("<I", len(rec)))
            for pc, n, c in rec:
                f.write(struct.pack("<3I", pc, 0, n) + c)
        rows = table(t)
        a, tot = pins(rows, [s], set(), 10000, 0, 0x1FFFFFFF)
        want = [0x8C010000, 0x8C900200, 0x0C900000]
        ok = [x[2] for x in a] == want and tot == {"v2": 36000, "slow": 70000, "none": 7}
        ok = ok and [x.split()[1] for x in lines(a, "")] == ["%08X" % x for x in want]  # each as the table has it
        with open(r, "w") as f:
            f.writelines(lines(a[:1], "x"))
        b, _ = pins(rows, [s], known([r]), 0, 0x0C900000, 0x0CFFFFFF)
        ok = ok and [x[2] for x in b] == [0x8C900200, 0x0C900000, 0x0C900100] and known([r]) == {(0x8C010000, fnv(code[0][:16]), 16)}
        with open(r, "w") as f:
            f.write("pin 0C010000 %08X 16\n" % fnv(code[0][:16]))  # names no block, so it doesn't stand in the way
        c, _ = pins(rows, [s], known([r]), 10000, 0, 0x1FFFFFFF)
        ok = ok and [x[2] for x in c] == want
    print("pins_from_trace: %s" % ("OK" if ok else "FAIL"))
    return 0 if ok else 1


def main():
    if "--selftest" in sys.argv[1:]:
        return selftest()
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("trace", nargs="+")
    ap.add_argument("--table", default="source/recomp_fast/recomp_table.c")
    ap.add_argument("--rules", nargs="*", default=[])
    ap.add_argument("--min", type=int, default=20000)
    ap.add_argument("--range", default="0C000000-0CFFFFFF")
    ap.add_argument("--note", default="")
    ap.add_argument("--out")
    a = ap.parse_args()
    lo, hi = (int(x, 16) & 0x1FFFFFFF for x in a.range.split("-"))
    found, tot = pins(table(a.table), a.trace, known(a.rules), a.min, lo, hi)
    all_ = sum(tot.values()) or 1
    print("instructions run: %d in the ordinary form or whole functions, %d in the slow form (%.1f%%), %d records without a row"
          % (tot["v2"], tot["slow"], 100.0 * tot["slow"] / all_, tot["none"]))
    print("%d pins, %d instructions long, %d run: %.1f%% of the slow form's"
          % (len(found), sum(f[3][0] for f in found), sum(f[0] for f in found), 100.0 * sum(f[0] for f in found) / (tot["slow"] or 1)))
    if a.out:
        with open(a.out, "w", newline="\n") as f:
            f.writelines(lines(found, a.note))
    return 0


if __name__ == "__main__":
    sys.exit(main())
