#!/usr/bin/env python3
"""The hot block for the hand-written code in source/platform/3ds/textorder.ld (B02).

usage: python -I tools/layout/handorder.py --cov FILE.json WEIGHT FIELDS [--cov ...] --objs DIR [--objs DIR ...]
           [--share 0.995] [--touch 0.25] [--split ta.o,hle.o,...] [--libs memcpy,sinf,...]
           [--write source/platform/3ds/textorder.ld] [--report]

--cov     `llvm-cov export` output (text format, with functions) of a host run of the fast engine built with
          clang's source-based coverage (-fprofile-instr-generate -fcoverage-mapping on source/core and
          source/platform/host); one per recording, with its weight and its number of fields (the counts are
          divided by the fields: per field of the game).
--objs    a 3DS build directory (build/3ds-fast-hwtest, build/3ds-fast): its hand-written objects give the
          section names GCC chose (`.text.F`, with the `.part.N`, `.constprop.N`, `.isra.N` clones) and their sizes
--share   the hot set is the functions that make this share of the weighted line executions (descending) ...
--touch   ... plus every function that runs at least this many times per field (small, always executed code is
          what fills the instruction cache even when it is few instructions)
--floor   ... but not code that runs less often than this per field however many line executions it makes
          (a table fill at boot makes millions)
--split   the objects that tools/layout/coldsplit.py splits (the Makefile's HAND_SPLIT): their `.coldtext.*` sections are
          placed right after the hot block (a conditional branch reaches +-32 MiB; the generic tail of .text is
          farther than that)
--libs    names of library functions called from the hot code (sections `.text.NAME` of libc and libm)
--skip-obj, --keep  the host runs the sound chip and the movie decoder on the emulation thread; on the console they run
          on other cores (the AICA worker, the movie decoder), whose instruction caches are not the emulation
          thread's: those objects' functions stay out of the block (--keep names the ones of them that do run on
          core 0, e.g. the AICA posts)
--write   replace the lines between HANDHOT-BEGIN and HANDHOT-END in that ordering file
--report  print the table

Every file pattern of the block starts with `*`: ld takes a file name without a wildcard for a file it has to find (a
build may not link every object), and the generated lists spell their patterns that way too.

A host profile cannot see the 3DS-only files (source/platform/3ds: hwsys.c, fastapp.c, main.c ...); they keep
file order, in the rest of the non-generated code behind this block.

How a function's weight is made: llvm-cov's regions give each source line the execution count of the innermost region
that covers it; the sum over the function's lines is its line executions (a loop body counts per iteration), which
tracks instructions run well enough to rank functions. Calls per field are the function's entry count. The hot
block lists the sections most-executed first: the footprint that matters is which functions are in it, not their
order inside it.
"""
import argparse
import collections
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = None
for d in (os.environ.get("DEVKITARM", ""), "C:/devkitPro/msys2/opt/devkitpro/devkitARM", "/opt/devkitpro/devkitARM"):
    if d and os.path.isdir(os.path.join(d, "bin")):
        BIN = os.path.join(d, "bin")
        break


def tool(name):
    for ext in (".exe", ""):
        p = os.path.join(BIN or "", "arm-none-eabi-" + name + ext)
        if BIN and os.path.isfile(p):
            return p
    return "arm-none-eabi-" + name


def load_cov(path):
    """-> {(file basename, function name): [calls, line executions, covered lines, lines]}"""
    d = json.load(open(path, encoding="utf-8"))
    out = {}
    for fn in d["data"][0]["functions"]:
        files = fn.get("filenames") or []
        if not files:
            continue
        fname = os.path.basename(files[0].replace("\\", "/"))
        name = fn["name"]
        if ":" in name:
            name = name.split(":", 1)[1]
        regs = [r for r in fn["regions"] if r[5] == 0 and r[7] == 0]
        if not regs:
            continue
        lo = min(r[0] for r in regs)
        hi = max(r[2] for r in regs)
        cnt = [None] * (hi - lo + 1)
        for r in sorted(regs, key=lambda r: -(r[2] - r[0])):  # the smallest region covering a line wins
            for L in range(r[0], r[2] + 1):
                cnt[L - lo] = r[4]
        lines = [c for c in cnt if c is not None]
        key = (fname, name)
        v = [fn["count"], sum(lines), sum(1 for c in lines if c > 0), len(lines)]
        if key in out:
            out[key] = [a + b for a, b in zip(out[key], v)]
        else:
            out[key] = v
    return out


def sections(objdir):
    """{object name: {section name: size}} of the objects in a build directory (not the generated ones)"""
    res = {}
    for f in sorted(os.listdir(objdir)):
        if not f.endswith(".o") or f.startswith("recomp_") or f.endswith(".shbin.o"):
            continue
        o = subprocess.run([tool("size"), "-A", os.path.join(objdir, f)], capture_output=True, text=True).stdout
        d = {}
        for line in o.splitlines():
            p = line.split()
            if len(p) >= 2 and (p[0].startswith(".text.") or p[0].startswith(".coldtext.")) and p[1].isdigit():
                d[p[0]] = int(p[1])
        res[f] = d
    return res


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cov", action="append", nargs=3, metavar=("JSON", "WEIGHT", "FIELDS"), required=True)
    ap.add_argument("--objs", action="append", required=True)
    ap.add_argument("--share", type=float, default=0.995)
    ap.add_argument("--touch", type=float, default=0.25)
    ap.add_argument("--floor", type=float, default=0.05)
    ap.add_argument("--split", default="ninja_native.o,matrix_native.o,game_native.o,game_native2.o,ta.o,hle.o")
    ap.add_argument("--libs", default="")
    ap.add_argument("--skip-obj", default="", help="objects whose functions never run on the emulation thread (core 0)")
    ap.add_argument("--keep", default="", help="functions of those objects that do run there")
    ap.add_argument("--write")
    ap.add_argument("--report", action="store_true")
    a = ap.parse_args()

    total = collections.defaultdict(lambda: [0.0, 0.0, 0, 0])  # (file, name) -> calls/field, line execs/field, covered, lines
    for path, weight, fields in a.cov:
        w, nf = float(weight), float(fields)
        for key, v in load_cov(path).items():
            t = total[key]
            t[0] += w * v[0] / nf
            t[1] += w * v[1] / nf
            t[2] = max(t[2], v[2])
            t[3] = max(t[3], v[3])

    secs = {}
    for d in a.objs:
        for o, s in sections(d).items():
            secs.setdefault(o, {}).update(s)
    # function -> its sections
    def find(fname, name):
        stem = os.path.splitext(fname)[0] + ".o"
        cands = [stem] if stem in secs else sorted(secs)  # a header's function: any object
        rx = re.compile(r"^\.text\." + re.escape(name) + r"(\.[A-Za-z_]+\.\d+)*$")
        res = []
        for o in cands:
            for s, sz in secs[o].items():
                if rx.match(s):
                    res.append((o, s, sz))
        return res

    rows = []
    unresolved = []
    skip_obj = set(x for x in a.skip_obj.split(",") if x)
    keep = set(x for x in a.keep.split(",") if x)
    skipped = []
    for (fname, name), v in total.items():
        if v[1] <= 0:
            continue
        r = [t for t in find(fname, name) if t[0] not in skip_obj or name in keep]
        if not r and find(fname, name):
            skipped.append((fname, name, v))
            continue
        if not r:
            unresolved.append((fname, name, v))
            continue
        rows.append((v[1], v[0], fname, name, v, r))
    rows.sort(key=lambda x: -x[0])
    tot = sum(x[0] for x in rows) or 1.0
    hot, cum = [], 0.0
    for x in rows:
        if (cum / tot < a.share and x[1] >= a.floor) or x[1] >= a.touch:
            hot.append(x)
        cum += x[0]
    hot_bytes = sum(sz for x in hot for (_, _, sz) in x[5])
    all_bytes = sum(sz for o in secs.values() for s, sz in o.items() if s.startswith(".text."))

    if a.report:
        cum = 0.0
        print("%-34s %-14s %9s %11s %6s %7s" % ("function", "object", "calls/fld", "lineex/fld", "bytes", "cum%"))
        for x in hot:
            cum += x[0]
            print("%-34s %-14s %9.2f %11.1f %6d %6.1f%%" % (x[3], ",".join(sorted(set(o for o, _, _ in x[5]))),
                                                          x[1], x[0], sum(sz for _, _, sz in x[5]), 100 * cum / tot))
        print("hot: %d functions, %d bytes of %d bytes of hand-written .text.* in %s" % (len(hot), hot_bytes, all_bytes, ", ".join(a.objs)))
        print("profiled functions without a section in the 3DS objects: %d (inlined, host-only or header functions)" % len(unresolved))

    lines = []
    for x in hot:
        for o, s, sz in sorted(x[5], key=lambda t: t[1]):
            lines.append("  *%s(%s)" % (o, s))
    for n in [n for n in a.libs.split(",") if n]:
        lines.append("  *(.text.%s)" % n)
    for o in [o for o in a.split.split(",") if o]:
        lines.append("  *%s(.coldtext .coldtext.*)" % o)
    if a.write:
        txt = open(a.write, encoding="utf-8", newline="").read()
        m = re.search(r"(  /\* HANDHOT-BEGIN)[^\n]*\*/\n.*?(  /\* HANDHOT-END \*/)", txt, re.S)
        if not m:
            sys.exit("no HANDHOT-BEGIN/HANDHOT-END block in " + a.write)
        head = ("  /* HANDHOT-BEGIN: tools/layout/handorder.py, %d functions (%d bytes); profile weights %s */\n"
                % (len(hot), hot_bytes, ",".join(os.path.basename(os.path.dirname(c[0])) for c in a.cov)))
        txt = txt[:m.start()] + head + "\n".join(lines) + "\n" + m.group(2) + txt[m.end():]
        open(a.write, "w", encoding="utf-8", newline="").write(txt)
        print("wrote %d lines to %s" % (len(lines), a.write))


if __name__ == "__main__":
    main()
