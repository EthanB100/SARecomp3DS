#!/usr/bin/env python3
"""The start of the native port's function map (docs/design/native-sets.md): function entries with sizes and callers,
per program image (1ST_READ and the overlay images on the disc), merged with the call targets the census saw.

usage: census_funcs.py --gdi FILE --work DIR --out DIR [--content DIR] [--trace-dir DIR] [--census DIR ...]
  --gdi        the European release's disc image
  --work       a scratch folder: the disc's code files, PRS-decompressed (tools/recomp/sh4static.py's cache)
  --out        where the map goes (funcs.tsv, funcs_dynamic_only.tsv, funcs_modules.tsv): game-derived, never in git
  --content    the folder with the RAM snapshot (default SA_CONTENT, tools/local.env; tools/localenv.py)
  --trace-dir  folder with the block traces *.satb the static discovery's opcode model uses (default build/trace)
  --census     census folders (SA_CENSUS runs): their calls.tsv adds the dynamic call counts per scene category

How: the static discovery of tools/recomp/sh4static.py (recursive descent from the entry points, literal pools, data
pointers, prologue scans; 99.98% of the instructions that ran in a hold-out test) runs over every image and records
which function entry first reached each instruction. A function is an entry with the instructions it owns; its size is
the span from the entry to its last instruction. Static callers are the call edges of the descent (function level; a
call site's exact PC comes from the census). The census adds, for every address that was called, the number of calls
per scene category, the number of call sites and how many of them are indirect (jsr @Rn / bsrf: function pointers).
A called address whose first 64 bytes match no static function is listed as dynamic-only: a hole in the map.

Entries are keyed by (physical entry address, FNV-1a of the first 64 bytes), so identical library code in many
overlays is one function with a list of the images that hold it.
"""
import argparse
import collections
import glob
import os
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path[0:0] = [os.path.join(TOOLS, "recomp"), TOOLS]  # sh4static; localenv
import sh4static as S  # noqa: E402
import localenv  # noqa: E402

import numpy as np  # noqa: E402

CATS = ["movie", "cutscene", "gameplay", "menu", "loading", "saving"]
NC = len(CATS)


def discover_all(gdi, work, content, trace_dir):
    """tools/recomp/sh4static.py's cmd_run up to the end of the discovery: the images with their flags and owners."""
    t0 = time.time()
    boot = open(os.path.join(content, "boot.bin"), "rb").read()
    ram = open(os.path.join(content, "postpal-main-ram.bin"), "rb").read()
    traces = sorted(t for t in glob.glob(os.path.join(trace_dir, "*.satb")) if not os.path.basename(t).startswith("static_"))
    if not traces:
        sys.exit("no block traces (*.satb) in %s: give --trace-dir" % trace_dir)
    blocks = S.load_traces(traces)
    os.makedirs(work, exist_ok=True)
    fdir, names = S.extract(gdi, work)
    print("disc: %d candidate code files in %s (%.0f s)" % (len(names), fdir, time.time() - t0))
    main = S.Image("1ST_READ", 0x8C010000, boot, "main", "main", [0x8C010000, 0x8C053CA2], S.M8C)
    low = S.Image("vectors", 0x8C00F000, ram[0xF000:0x10000], "main", "vectors", [], S.M8C)
    model = S.build_model(main, blocks)
    ovl = S.build_images(fdir, names)
    byname = {im.name: im for im in ovl}
    an = S.Analyzer(S.World([main, low]), [main, low], model)
    an.run([(S.VBR + o, True, S.M8C, None) for o in (0x100, 0x400, 0x600)], 1)
    S.discover(an, main, main.seeds, [], S.MAIN_TEXT)
    print("1ST_READ: %d insns (%.0f s)" % (sum(1 for x in main.flag if x & 1), time.time() - t0))
    analyzers = {"1ST_READ": an}
    main_words = [v for v in S.data_words(main) if 0x0C900000 <= S.phys(v) < 0x0CF00000]
    ext_main = collections.Counter()
    ext_ptr = {}
    for im in ovl:
        world = [main, low, im]
        if im.name in S.COMPANION and S.COMPANION[im.name] in byname:
            world.append(byname[S.COMPANION[im.name]])
        a2 = S.Analyzer(S.World(world), [im], model)
        ws = [v for v in main_words if im.has(S.phys(v))]
        S.discover(a2, im, im.seeds, ws, [(im.base, im.end)])
        for (t, m), c in a2.ext_calls.items():
            if main.has(t):
                ext_main[(t, m)] += c
        for v in S.data_words(im):
            if main.has(S.phys(v)) and not v & 1:
                ext_ptr[S.phys(v)] = S.M8C
        analyzers[im.name] = a2
    an.run([(t, True, m, None) for (t, m) in ext_main if not main.flag[(t - main.base) >> 1] & 1], 5)
    acc = [(t, True, S.M8C, None) for t in sorted(ext_ptr) if S.in_ranges(t, S.MAIN_TEXT) and
           not main.flag[(t - main.base) >> 1] & 3 and an.accept(main, t)]
    an.run(acc, 5)
    S.gap_scan(an, main, S.MAIN_TEXT, 5)
    S.next_func_sweep(an, main, S.MAIN_TEXT, 5)
    print("discovery done: %d images (%.0f s)" % (len(ovl) + 2, time.time() - t0))
    return [main, low] + ovl, analyzers


def fnv64(b):
    h = 2166136261
    for c in b[:64]:
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


def image_functions(im, an):
    """{entry: dict} for one image: instructions owned by the entry, span, and what the code contains."""
    f = np.frombuffer(bytes(im.flag), dtype=np.uint8)
    ins = np.nonzero(f & 1)[0]
    own = im.own_of[ins].astype(np.int64)
    keep = own != 0
    ins, own = ins[keep], own[keep]
    if len(ins) == 0:
        return {}
    addr = im.base + 2 * ins.astype(np.int64)
    ops = np.frombuffer(im.data[:len(im.data) & ~1], dtype="<u2")[ins]
    kind = np.frombuffer(S.KIND, dtype=np.uint8)[ops]
    uniq, inv = np.unique(own, return_inverse=True)
    n = np.bincount(inv, minlength=len(uniq))
    last = np.zeros(len(uniq), dtype=np.int64)
    np.maximum.at(last, inv, addr)
    first = np.full(len(uniq), 1 << 40, dtype=np.int64)
    np.minimum.at(first, inv, addr)

    def cnt(*ks):
        w = np.isin(kind, ks).astype(np.int64)
        return np.bincount(inv, weights=w, minlength=len(uniq)).astype(np.int64)

    n_bsr, n_ind, n_jmp, n_rts = cnt(S.K_BSR), cnt(S.K_JSR, S.K_BSRF), cnt(S.K_JMP, S.K_BRAF), cnt(S.K_RTS)
    callers = collections.defaultdict(set)
    callees = collections.defaultdict(set)
    for a, b in an.edges:
        if a and b:
            callers[b].add(a)
            callees[a].add(b)
    out = {}
    for i, e in enumerate(uniq):
        e = int(e)
        lo = min(int(first[i]), e)
        out[e] = dict(entry=e, lo=lo, size=int(last[i]) - lo + 2, n=int(n[i]), bsr=int(n_bsr[i]), ind=int(n_ind[i]),
                      jmp=int(n_jmp[i]), rts=int(n_rts[i]), callers=len(callers.get(e, ())), callees=len(callees.get(e, ())))
    # called entries that own no instruction of their own (reached by a tail jump into a function)
    return out


def read_census_calls(dirs):
    """{(target pc, h64): {'n': [6], 'sites': set, 'ind': set}} over census folders"""
    out = {}
    for d in dirs:
        p = os.path.join(d, "calls.tsv")
        if not os.path.exists(p):
            print("no calls.tsv in %s" % d)
            continue
        for line in open(p, encoding="utf-8"):
            if line.startswith("#"):
                continue
            x = line.rstrip("\n").split("\t")
            site, kind, target, h64 = int(x[0], 16), int(x[1]), int(x[2], 16), int(x[3], 16)
            cnt = [int(v) for v in x[4:4 + NC]]
            e = out.setdefault((target, h64), {"n": [0] * NC, "sites": set(), "ind": set(), "first": 1 << 30})
            e["n"] = [a + b for a, b in zip(e["n"], cnt)]
            e["sites"].add(site)
            if kind in (1, 2):
                e["ind"].add(site)
            e["first"] = min(e["first"], int(x[10]))
    return out


def read_snapshots(dirs):
    """The code page versions of census folders (codepages.bin): [(page offset, data, executed-halfword mask)]"""
    out = []
    for d in dirs:
        p = os.path.join(d, "codepages.bin")
        if not os.path.exists(p):
            continue
        b = open(p, "rb").read()
        if b[:4] != b"SACP":
            continue
        n = struct.unpack_from("<I", b, 4)[0]
        o = 8
        for _ in range(n):
            ident, off, first, last = struct.unpack_from("<4I", b, o)
            out.append((off, b[o + 16:o + 16 + 4096], b[o + 16 + 4096:o + 16 + 4096 + 256]))
            o += 16 + 4096 + 256
    return out


def coverage(snaps, images):
    """Executed halfwords against the static code: each page version is matched to the images that hold the same bytes at
    its executed halfwords; the share of those halfwords that static discovery marked as instructions."""
    arr = {im.name: np.frombuffer(im.data[:len(im.data) & ~1], dtype="<u2") for im in images}
    off0 = {im.name: im.base & 0xFFFFFF for im in images}
    tot = hit = matched_halfwords = 0
    seen = {im.name: np.zeros(im.n, dtype=bool) for im in images}   # distinct executed halfwords per image (runs overlap)
    unmatched = []
    per = collections.Counter()
    miss = collections.Counter()
    for off, data, mask in snaps:
        bits = np.unpackbits(np.frombuffer(mask, dtype=np.uint8), bitorder="little")
        idx = np.nonzero(bits)[0]
        if len(idx) == 0:
            continue
        tot += len(idx)
        sd = np.frombuffer(data, dtype="<u2")[idx]
        best, bscore = None, 0.0
        for im in images:
            o0 = off0[im.name]
            if not (o0 <= off + 4095 and off < o0 + len(im.data)):
                continue
            j = ((off - o0) >> 1) + idx
            ok = (j >= 0) & (j < im.n)
            if not ok.all():
                continue
            sc = float(np.count_nonzero(arr[im.name][j] == sd)) / len(idx)
            if sc > bscore:
                best, bscore = im, sc
                if sc == 1.0:
                    break
        if best is None or bscore < 0.9:
            unmatched.append((off, len(idx)))
            continue
        j = ((off - off0[best.name]) >> 1) + idx
        fl = np.frombuffer(bytes(best.flag), dtype=np.uint8)[j] & 1
        new = ~seen[best.name][j]
        seen[best.name][j] = True
        matched_halfwords += int(np.count_nonzero(new))
        hit += int(np.count_nonzero(new & (fl == 1)))
        per[best.group] += int(np.count_nonzero(new))
        for a in idx[new & (fl == 0)]:
            miss[(best.name, off + 2 * int(a))] += 1
    return tot, matched_halfwords, hit, unmatched, per, miss


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--gdi", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--content")
    ap.add_argument("--trace-dir", default=os.path.join(os.path.dirname(TOOLS), "build", "trace"))
    ap.add_argument("--census", nargs="*", default=[])
    a = ap.parse_args()
    content = localenv.content_dir(a.content)  # --content, else SA_CONTENT, else the PC installer's
    images, analyzers = discover_all(a.gdi, a.work, content, a.trace_dir)
    os.makedirs(a.out, exist_ok=True)

    # ---- static functions, merged across images by (entry, first 64 bytes)
    funcs = {}
    img_bytes = {im.name: im for im in images}
    for im in images:
        an = analyzers.get(im.name)
        if an is None:
            an = analyzers["1ST_READ"] if im.name == "vectors" else None
        if an is None:
            continue
        for e, d in image_functions(im, an).items():
            if not im.has(e):
                continue
            h = fnv64(im.code_at(e, b""))
            key = (e, h)
            f = funcs.get(key)
            if f is None:
                d["h64"] = h
                d["images"] = [im.name]
                d["group"] = im.group
                mir = im.mir[(e - im.base) >> 1] if im.has(e) else 0
                d["mirror"] = ("8C" if mir & S.M8C else "") + ("0C" if mir & S.M0C else "")
                funcs[key] = d
            else:
                if im.name not in f["images"]:
                    f["images"].append(im.name)
                f["size"] = max(f["size"], d["size"])
    print("static functions: %d distinct (entry, bytes) in %d images" % (len(funcs), len(images)))

    # ---- the census's call targets
    dyn = read_census_calls(a.census)
    by_phys = collections.defaultdict(list)
    for (e, h), f in funcs.items():
        by_phys[e].append(h)
    matched, shifted, dyn_only = 0, 0, []
    for (target, h64), dv in dyn.items():
        p = S.phys(target)
        key = (p, h64) if (p, h64) in funcs else None
        if key is None:   # the static entry may sit 2-4 bytes before a 4-aligned function (a nop or padding in front)
            for back in (2, 4):
                for hh in by_phys.get(p - back, ()):
                    fb = funcs[(p - back, hh)]
                    if fb["size"] > back and fb["n"] > 0:
                        key = (p - back, hh)
                        break
                if key:
                    shifted += 1
                    break
        if key is not None:
            f = funcs[key]
            f.setdefault("dyn", {"n": [0] * NC, "sites": set(), "ind": set(), "first": 1 << 30})
            g = f["dyn"]
            g["n"] = [x + y for x, y in zip(g["n"], dv["n"])]
            g["sites"] |= dv["sites"]
            g["ind"] |= dv["ind"]
            g["first"] = min(g["first"], dv["first"])
            matched += 1
        else:
            dyn_only.append((target, h64, dv))
    def module_of_image(names):
        return names[0] if len(names) == 1 else "%s +%d" % (names[0], len(names) - 1)

    # ---- write
    cols = ["entry", "mirror", "images", "n_images", "group", "size_bytes", "insns", "bsr_calls", "indirect_calls", "computed_jumps",
            "returns", "static_callers", "static_callees", "h64", "dyn_calls"] + ["dyn_" + c for c in CATS] + ["dyn_sites", "dyn_indirect_sites", "dyn_first_field"]
    with open(os.path.join(a.out, "funcs.tsv"), "w") as f:
        f.write("# " + "\t".join(cols) + "\n")
        for (e, h), d in sorted(funcs.items()):
            dv = d.get("dyn")
            imgs = d["images"]
            f.write("%08X\t%s\t%s\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%08X\t%d\t%s\t%d\t%d\t%d\n" % (
                (e | 0x8C000000) if d["mirror"].startswith("8C") else (e | 0x0C000000), d["mirror"], module_of_image(imgs), len(imgs), d["group"], d["size"], d["n"], d["bsr"], d["ind"], d["jmp"], d["rts"],
                d["callers"], d["callees"], h, sum(dv["n"]) if dv else 0, "\t".join(map(str, dv["n"])) if dv else "\t".join(["0"] * NC),
                len(dv["sites"]) if dv else 0, len(dv["ind"]) if dv else 0, dv["first"] if dv and dv["first"] < 1 << 30 else 0))
    import bisect
    spans = sorted((d["lo"], d["lo"] + d["size"], d["entry"]) for d in funcs.values())
    span_lo = [x[0] for x in spans]
    with open(os.path.join(a.out, "funcs_dynamic_only.tsv"), "w") as f:
        f.write("# target\th64\tcalls\t" + "\t".join(CATS) + "\tsites\tindirect_sites\tfirst_field\tnote\n")
        for target, h64, dv in sorted(dyn_only):
            p = S.phys(target)
            i = bisect.bisect_right(span_lo, p) - 1
            note = "inside the static function at %08X (or another image's code)" % spans[i][2] if i >= 0 and p < spans[i][1] else "in no static function"
            f.write("%08X\t%08X\t%d\t%s\t%d\t%d\t%d\t%s\n" % (target, h64, sum(dv["n"]), "\t".join(map(str, dv["n"])), len(dv["sites"]),
                                                          len(dv["ind"]), dv["first"], note))
    mods = collections.defaultdict(lambda: [0, 0, 0, 0])
    for (e, h), d in funcs.items():
        for nme in d["images"]:
            m = mods[nme]
            m[0] += 1
            m[1] += d["size"]
            m[2] += d["n"]
            if d.get("dyn"):
                m[3] += 1
    with open(os.path.join(a.out, "funcs_modules.tsv"), "w") as f:
        f.write("# image\tgroup\tfunctions\tbytes\tinsns\tcalled_in_census\n")
        for nme, m in sorted(mods.items()):
            f.write("%s\t%s\t%d\t%d\t%d\t%d\n" % (nme, img_bytes[nme].group, *m))

    tot = len(funcs)
    sizes = sorted(d["size"] for d in funcs.values())
    print("== function map")
    print("static functions: %d (distinct entry + first 64 bytes), %d images, %.1f MB of function bytes, median %d bytes, largest %d" % (
        tot, len(mods), sum(sizes) / 1e6, sizes[len(sizes) // 2] if sizes else 0, sizes[-1] if sizes else 0))
    grp = collections.Counter(d["group"] for d in funcs.values())
    print("by group: " + ", ".join("%s %d" % kv for kv in sorted(grp.items())))
    m1 = [d for (e, h), d in funcs.items() if "1ST_READ" in d["images"]]
    print("1ST_READ: %d functions, %.0f KB" % (len(m1), sum(d["size"] for d in m1) / 1024))
    print("with indirect calls inside: %d; with computed jumps inside: %d" % (sum(1 for d in funcs.values() if d["ind"]), sum(1 for d in funcs.values() if d["jmp"])))
    if dyn:
        called = sum(1 for d in funcs.values() if d.get("dyn"))
        print("census: %d distinct called addresses; %d match a static function (%d of them an entry 2-4 bytes earlier), %d functions were called, %d dynamic-only" % (
            len(dyn), matched, shifted, called, len(dyn_only)))
        ind = sum(1 for d in funcs.values() if d.get("dyn") and d["dyn"]["ind"])
        print("called through function pointers (jsr @Rn / bsrf): %d functions" % ind)
        print("never called in the census: %d of %d static functions (%.1f%%)" % (tot - called, tot, 100.0 * (tot - called) / max(1, tot)))
    snaps = read_snapshots(a.census)
    if snaps:
        t, m, h, um, per, miss = coverage(snaps, images)
        print("executed code: %d page versions (%d executed halfwords counted per version); %d distinct executed halfwords (instructions and delay "
              "slots) match a disc image, of which %d (%.3f%%) are inside static code; %d halfwords in %d page versions match no image" % (
                  len(snaps), t, m, h, 100.0 * h / max(1, m), sum(n for _, n in um), len(um)))
        print("executed halfwords by group: " + ", ".join("%s %d" % kv for kv in sorted(per.items())))
        with open(os.path.join(a.out, "executed_not_static.tsv"), "w") as f:
            f.write("# image\tphys_addr\thalfwords\n")
            for (nm, ad), c in sorted(miss.items()):
                f.write("%s\t%08X\t%d\n" % (nm, ad | 0x0C000000, c))
            for off, n in um:
                f.write("(no image)\t%08X\t%d\n" % (off | 0x0C000000, n))
        print("executed but not static: %d halfwords (executed_not_static.tsv)" % len(miss))


if __name__ == "__main__":
    main()
