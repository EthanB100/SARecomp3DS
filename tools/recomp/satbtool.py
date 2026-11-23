#!/usr/bin/env python3
"""Block-trace (.satb) utilities.

usage:
  satbtool.py merge OUT IN...             merge traces by (pc, hash), summing counts
                                          (count-0 static records stay 0 unless a
                                          dynamic record adds to them)
  satbtool.py diff NEW --base B... [--min N]
                                          what NEW has that the base traces lack:
                                          records and instructions, by memory region
  satbtool.py stats FILE...               records, distinct PCs, instructions, counts
  satbtool.py manifest MANIFEST FILE... [--base B...] [--group G] [--priority P]
                                          (re)write the kind=dyn rows of a coverage
                                          manifest (file,kind,group,priority,records,
                                          insns,notes) for these traces

Format (host runner SA_TRACE_BLOCKS): 'SATB', u32 n, then n records of
{u32 pc, u32 hash = FNV-1a of the first 64 code bytes, u32 count, u8 code[256]}.
Instructions of a record: from pc to its first unconditional transfer (bra, jmp,
braf, rts, rte) and the delay slot, at most 256 bytes (what the recompiler
translates for it); "own" instructions stop at the next record's PC as well
(the distinct instructions a trace covers; the manifest's insns column).
Outputs are written as .tmp and renamed.
"""
import collections
import os
import struct
import sys

REC = 268


def load(path):
    d = open(path, "rb").read()
    if d[:4] != b"SATB":
        sys.exit("%s: not a block trace" % path)
    n = struct.unpack_from("<I", d, 4)[0]
    if len(d) != 8 + n * REC:
        sys.exit("%s: %d records announced, %d bytes" % (path, n, len(d)))
    for i in range(n):
        o = 8 + i * REC
        pc, h, c = struct.unpack_from("<III", d, o)
        yield pc, h, c, d[o + 12:o + REC]


def write(path, recs):
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(b"SATB" + struct.pack("<I", len(recs)))
        for (pc, h), (c, code) in recs:
            f.write(struct.pack("<III", pc, h, min(c, 0xFFFFFFFF)) + code)
    os.replace(tmp, path)


def is_uncond(op):
    return (op & 0xF000) == 0xA000 or op in (0x000B, 0x002B) or (op & 0xF0FF) in (0x402B, 0x0023)


def insns(code):
    """Instructions from the record's start to its first unconditional transfer + slot."""
    n = 0
    for i in range(0, 256, 2):
        op = code[i] | (code[i + 1] << 8)
        n += 1
        if is_uncond(op):
            return min(n + 1, 128)
    return n


def own_insns(recs):
    """Per record: instructions to the next record PC of the same trace or an unconditional
    transfer (+ slot), at most 128."""
    pcs = {pc for pc, _, _, _ in recs}
    out = []
    for pc, h, c, code in recs:
        n = 0
        for i in range(0, 256, 2):
            if n and pc + i in pcs:
                break
            op = code[i] | (code[i + 1] << 8)
            n += 1
            if is_uncond(op):
                n += 1
                break
        out.append(min(n, 128))
    return out


def region(pc):
    a = pc & 0x1FFFFFFF
    if a < 0x0C010000: return "low RAM"
    if a < 0x0C200000: return "1ST_READ code 8C01-8C1F"
    if a < 0x0C5F0000: return "heap 8C20-8C5E"
    if a < 0x0C700000: return "Katana libs 8C5F-8C6F"
    if a < 0x0C900000: return "data 8C70-8C8F"
    if a < 0x0C920000: return "overlay 0C90 (stage/field/menu)"
    if a < 0x0CB00000: return "overlay 0C92-0CAF"
    if a < 0x0CB80000: return "overlay 0CB0 (Tikal)"
    if a < 0x0CC00000: return "overlay 0CB8 (event/garden)"
    if a < 0x0CEB0000: return "8CC0-8CEA"
    if a < 0x0CEE0000: return "MOVIE.BIN"
    return "8CEE-8CFF"


def merged(paths):
    out = collections.OrderedDict()
    for p in paths:
        for pc, h, c, code in load(p):
            k = (pc, h)
            if k in out:
                out[k][0] += c
            else:
                out[k] = [c, code]
    return out


def cmd_merge(args):
    out, ins = args[0], args[1:]
    m = merged(ins)
    write(out, list(m.items()))
    print("%s: %d records from %d traces (%d input records)" % (out, len(m), len(ins),
                                                              sum(sum(1 for _ in load(p)) for p in ins)))


def cmd_diff(args):
    new, base, mn, mode = None, [], 1, None
    for a in args:
        if a == "--base": mode = "base"; continue
        if a == "--min": mode = "min"; continue
        if mode == "min": mn = int(a); mode = None; continue
        if mode == "base": base.append(a); continue
        new = a
    b = merged(base)
    n = merged([new])
    newk = [k for k in n if k not in b]
    gen = [k for k in newk if n[k][0] >= mn]
    ins_all = sum(insns(n[k][1]) for k in n)
    ins_new = sum(insns(n[k][1]) for k in newk)
    print("%s: %d records (%d insns); %d not in the base (%d insns, %.1f%%); %d of them with count >= %d" % (
        new, len(n), ins_all, len(newk), ins_new, 100.0 * ins_new / max(1, ins_all), len(gen), mn))
    rc = collections.Counter()
    ri = collections.Counter()
    for k in newk:
        rc[region(k[0])] += 1
        ri[region(k[0])] += insns(n[k][1])
    for r in sorted(rc):
        print("  %-34s %7d records %8d insns" % (r, rc[r], ri[r]))


def cmd_stats(args):
    for p in args:
        recs = list(load(p))
        pcs = {pc for pc, _, _, _ in recs}
        zero = sum(1 for _, _, c, _ in recs if c == 0)
        tot = sum(c for _, _, c, _ in recs)
        ni = sum(insns(code) for _, _, _, code in recs)
        print("%s: %d records, %d distinct PCs, %d insns (%d own), %d count-0 records, %d block entries" % (
            p, len(recs), len(pcs), ni, sum(own_insns(recs)), zero, tot))


def cmd_manifest(args):
    man, files, base, group, pri, mode = args[0], [], [], "dyn", "", None
    for a in args[1:]:
        if a in ("--base", "--group", "--priority"): mode = a; continue
        if mode == "--base": base.append(a); continue
        if mode == "--group": group = a; mode = None; continue
        if mode == "--priority": pri = a; mode = None; continue
        files.append(a)
    bk = set(merged(base)) if base else set()
    rows = []
    for p in files:
        recs = list(load(p))
        own = own_insns(recs)
        new = sum(1 for pc, h, _, _ in recs if (pc, h) not in bk)
        nb = os.path.basename(p)
        g = group if group != "dyn" else nb[5:-5] if nb.startswith("warp_") else "dyn"
        rows.append((nb, "dyn", g, pri, len(recs), sum(own), "%d records not in the base traces; %d block entries"
                     % (new, sum(c for _, _, c, _ in recs))))
    keep = []
    if os.path.exists(man):
        names = {r[0] for r in rows}
        for line in open(man).read().splitlines()[1:]:
            f = line.split(",")
            if f[1:2] == ["dyn"] and f[0] in names:
                continue
            keep.append(line)
    tmp = man + ".tmp"
    with open(tmp, "w", newline="\n") as f:
        f.write("file,kind,group,priority,records,insns,notes\n")
        for line in keep:
            f.write(line + "\n")
        for r in rows:
            f.write(",".join(str(x) for x in r) + "\n")
    os.replace(tmp, man)
    for r in rows:
        print(",".join(str(x) for x in r))


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    cmd, args = sys.argv[1], sys.argv[2:]
    {"merge": cmd_merge, "diff": cmd_diff, "stats": cmd_stats, "manifest": cmd_manifest}.get(cmd, lambda a: sys.exit(__doc__))(args)


if __name__ == "__main__":
    main()
