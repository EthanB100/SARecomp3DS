#!/usr/bin/env python3
"""wfield.py - where the emulation thread's time goes, by kind of field and phase of the field.

usage: python -I tools/reports/wfield.py RUN [--from N] [--to N] [--top N] [--funcs FILE]

RUN is a run folder of the hardware test (or its log.txt). Reads the log's `wfield:` and `wpcf:` lines
(source/platform/3ds/whereprof.c, docs/CONSOLE_TESTING.md "Where, by kind of field"): the sampler's samples
(about one a millisecond of the emulation thread's time) counted per kind of field and per phase of the
field, and the guest PC histogram of each kind of field. A field is `empty` while its stamp record has no
STARTRENDER, `render` after it; the phase is the number of stamp events the field has so far (the pair
table's intervals of tools/reports/benchreport.py --stamps: phase 1 is the first run, the time after a field's last
event up to the next field's start stays with its last phase).

--from/--to  frames (the log line's frame is the end of its 10 s window; default all)
--top N      hottest 64-byte buckets of guest code per kind of field (default 12)
--funcs F    a function list (lines "HEXADDR name", as tools/reports/whereprof.py --funcs): buckets joined to functions
With frames.csv beside the log the samples are also given as ms per field: the window's wall time divided
by its samples (what one sample stands for), times the samples of the kind, per field of that kind (a field
with a render has the flag bit 1 set in frames.csv)."""
import bisect
import collections
import csv
import os
import re
import sys


def main():
    a = sys.argv[1:]
    if not a or a[0] in ("-h", "--help"):
        print(__doc__)
        return 0
    run = a.pop(0)
    lo, hi, top, funcs_path = 0, 1 << 30, 12, None
    while a:
        o = a.pop(0)
        if o == "--from": lo = int(a.pop(0))
        elif o == "--to": hi = int(a.pop(0))
        elif o == "--top": top = int(a.pop(0))
        elif o == "--funcs": funcs_path = a.pop(0)
        else:
            print("unknown option", o)
            return 2
    log = os.path.join(run, "log.txt") if os.path.isdir(run) else run
    csvp = os.path.join(os.path.dirname(log), "frames.csv")
    kinds = collections.defaultdict(lambda: collections.defaultdict(collections.Counter))  # kind -> phase -> {name: n}
    pcs = collections.defaultdict(collections.Counter)
    for line in open(log, errors="replace"):
        if line.startswith("wfield: "):
            m = re.match(r"wfield: frame (\d+) kind (\w+) phase (\d+) samples (\d+)(.*)", line)
            if not m or not lo <= int(m.group(1)) <= hi: continue
            t = m.group(5).split()
            for i in range(0, len(t) - 1, 2):
                kinds[m.group(2)][int(m.group(3))][t[i]] += int(t[i + 1])
        elif line.startswith("wpcf: "):
            m = re.match(r"wpcf: frame (\d+) kind (\w+)(.*)", line)
            if not m or not lo <= int(m.group(1)) <= hi: continue
            for tok in m.group(3).split():
                ad, n = tok.split(":")
                pcs[m.group(2)][int(ad, 16)] += int(n)
    if not kinds:
        print("no wfield: lines in", log, "(the hardware test, whereprof=1)")
        return 1
    total = sum(sum(c.values()) for ph in kinds.values() for c in ph.values())
    fields = collections.Counter()
    wall_ms = 0.0
    if os.path.exists(csvp):
        with open(csvp) as f:
            f.readline()
            for r in csv.DictReader(f):
                fr = int(r["frame"])
                if not lo <= fr <= hi: continue
                fields["render" if int(r["flags"], 16) & 1 else "empty"] += 1
                wall_ms += int(r["wall"]) / 1000.0
    msps = wall_ms / total if total and wall_ms else 0.0
    funcs = []
    if funcs_path:
        for ln in open(funcs_path, errors="replace"):
            p = ln.split(None, 1)
            if len(p) == 2:
                try: funcs.append((int(p[0], 16), p[1].strip()))
                except ValueError: pass
        funcs.sort()
    starts = [f[0] for f in funcs]
    print("%d samples in frames %d-%d%s" % (total, lo, min(hi, 1 << 30),
          ("; %.3f ms of wall time per sample" % msps) if msps else ""))
    for kind in ("empty", "render"):
        ph = kinds.get(kind)
        if not ph: continue
        ks = sum(sum(c.values()) for c in ph.values())
        nf = fields[kind]
        per = (" = %.2f ms a field (%d fields)" % (ks * msps / nf, nf)) if msps and nf else ""
        print("\n== %s fields: %d samples (%.1f%%)%s" % (kind, ks, 100.0 * ks / total, per))
        allk = collections.Counter()
        for p in sorted(ph):
            c = ph[p]
            allk.update(c)
            s = sum(c.values())
            ms = (" %.2f ms" % (s * msps / nf)) if msps and nf else ""
            print("  phase %2d: %6d%s  %s" % (p, s, ms, " ".join("%s %d" % (k, v) for k, v in c.most_common(6))))
        print("  by kind: " + " ".join("%s %d (%.0f%%)" % (k, v, 100.0 * v / ks) for k, v in allk.most_common(8)))
        h = pcs.get(kind)
        if h:
            print("  hottest guest code (64-byte buckets, samples%s):" % (", ms a field" if msps and nf else ""))
            for ad, n in h.most_common(top):
                nm = ""
                if funcs:
                    i = bisect.bisect_right(starts, ad + 63) - 1
                    if i >= 0: nm = "  " + funcs[i][1]
                ms = ("  %.2f ms" % (n * msps / nf)) if msps and nf else ""
                print("    %08X %6d%s%s" % (ad, n, ms, nm))
    return 0


if __name__ == "__main__":
    sys.exit(main())
