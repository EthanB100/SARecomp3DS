#!/usr/bin/env python3
"""How well a cold split's choices agree with a host profile (the check behind the Makefile's empty HAND_SPLIT).

usage: python -I tools/layout/blockprof.py STEM G1.s DUMP COV.json [COV.json ...]

STEM   the source file without .c (ninja_native, ta ...)
G1.s   that file compiled for the 3DS with the Makefile's flags plus `-g1 -dA -S`: the .loc lines (file, line, column)
       give each GCC block the source positions of its instructions; its @ BLOCK numbers are those of the -g0 -dA
       compile the Makefile's split works on (checked equal for six hand-written files)
DUMP   the decisions of tools/layout/coldsplit.py on that -g0 -dA assembly: run it with COLDSPLIT_DUMP=DUMP (and the
       --freq / --edge-freq / --edge you want to judge)
COV    `llvm-cov export --format=text` of a host run with clang's source-based coverage (tools/layout/handorder_regen.sh builds
       the runner and makes these); several files are summed

A block's profile ratio is the largest count of the clang regions around its .loc positions (innermost region by
line and column, so a rare statement on the line of a hot condition has its own count) divided by the entries of its
function. Printed: how much of the file the pass moves, how much of that has a profile, the shares of the moved,
profiled instructions whose ratio is above 50% / 5% / 0.5%, the share of the file's executed instructions that
would run in the cold section, and how many of the profile-cold blocks (ratio <= 5%) the pass finds. Blocks without
a position of STEM.c (code inlined from headers) have no ratio and are left out of the shares.

play3b, default split of the Makefile (freq 0.005, edge-freq 0.15): ninja_native moved 49% / 93% of the
profiled part above 5% / 42% of the executed instructions in the cold section; matrix_native 31% / 97% / 51%;
game_native 32% / 86% / 17%; game_native2 54% / 89% / 27%; ta 30% / 82% / 8%; hle 23% / 60% / 5%.
"""
import collections, json, os, re, sys
stem, g1, dump = sys.argv[1], sys.argv[2], sys.argv[3]
covs = sys.argv[4:]
prof = {}  # function -> [calls, list of regions [(ls,cs,le,ce,count)] summed over recordings by identical key]
for c in covs:
    d = json.load(open(c))
    for fn in d["data"][0]["functions"]:
        f = os.path.basename(fn["filenames"][0].replace("\\", "/"))
        if f != stem + ".c":
            continue
        name = fn["name"].split(":", 1)[-1]
        regs = [tuple(r[:5]) for r in fn["regions"] if r[5] == 0 and r[7] == 0]
        p = prof.setdefault(name, [0, collections.OrderedDict()])
        p[0] += fn["count"]
        for r in regs:
            key = r[:4]
            p[1][key] = p[1].get(key, 0) + r[4]
def region_count(p, line, col):
    best = None
    bsz = None
    for (ls, cs, le, ce), cnt in p[1].items():
        if (ls, cs) <= (line, col) < (le, ce):
            sz = (le - ls) * 1000 + (ce - cs)
            if bsz is None or sz < bsz:
                best, bsz = cnt, sz
    return best
blocks = collections.defaultdict(dict)
fileidx = None
cur = blk = None
for l in open(g1, encoding="utf-8", errors="replace"):
    m = re.match(r'^\t\.file\s+(\d+)\s+"([^"]+)"', l)
    if m and m.group(2).replace("\\", "/").endswith("/" + stem + ".c") and fileidx is None:
        fileidx = m.group(1)
    m = re.match(r'^\t\.section\t\.text\.(\S+),"ax"', l)
    if m:
        cur = m.group(1); blk = None; continue
    m = re.match(r"^@ BLOCK (\d+)", l)
    if m and cur:
        blk = int(m.group(1)); blocks[cur].setdefault(blk, set()); continue
    m = re.match(r"^\t\.loc\s+(\d+)\s+(\d+)\s+(\d+)", l)
    if m and cur and blk is not None and m.group(1) == fileidx:
        blocks[cur][blk].add((int(m.group(2)), int(m.group(3))))
base = lambda n: re.sub(r"(\.(part|constprop|isra|cold)\.\d+)+$", "", n)
rows = []
for l in open(dump):
    q = l.split()
    fn, b, mv, rel, ins, pin = q[0], int(q[1]), int(q[2]), float(q[3]), int(q[4]), int(q[5])
    p = prof.get(base(fn))
    ln = blocks.get(fn, {}).get(b)
    ratio = None
    if p and p[0] > 0 and ln:
        cs = [region_count(p, L, C) for (L, C) in ln]
        cs = [c for c in cs if c is not None]
        if cs:
            ratio = max(cs) / p[0]
    rows.append((fn, b, mv, rel, ins, ratio, p[0] if p else 0))
tot_ins = sum(r[4] for r in rows)
known = [r for r in rows if r[5] is not None]
kins = sum(r[4] for r in known)
dyn_all = sum(r[4] * r[5] * r[6] for r in known)
mvk = [r for r in known if r[2]]
mi = sum(r[4] for r in mvk)
allmv = sum(r[4] for r in rows if r[2])
out = "%-13s moved %4.1f%% (known %4.1f%% of file); " % (stem, 100.0 * allmv / tot_ins, 100.0 * kins / tot_ins)
if mi:
    out += "of the known moved: >50%% %2.0f%% >5%% %2.0f%% >0.5%% %2.0f%%; cold-section dynamic share %.2f%%" % (
        100.0 * sum(r[4] for r in mvk if r[5] > 0.5) / mi, 100.0 * sum(r[4] for r in mvk if r[5] > 0.05) / mi,
        100.0 * sum(r[4] for r in mvk if r[5] > 0.005) / mi, 100.0 * sum(r[4] * r[5] * r[6] for r in mvk) / max(1, dyn_all))
else:
    out += "no known moved block"
t5 = sum(r[4] for r in known if r[5] <= 0.05)
out += "; profile-cold(<=5%%) %4.1f%% of known, moved %2.0f%% of it" % (100.0 * t5 / max(1, kins), 100.0 * sum(r[4] for r in known if r[5] <= 0.05 and r[2]) / max(1, t5))
print(out)
