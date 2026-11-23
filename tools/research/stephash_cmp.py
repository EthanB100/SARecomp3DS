#!/usr/bin/env python3
"""stephash_cmp.py - compare two step-hash logs (host SA_STEPHASH; docs/design/step-hash.md).

usage: python tools/research/stephash_cmp.py A.log B.log [--show N] [--by index|step] [--exclude region,region]
       python tools/research/stephash_cmp.py A.log            (one log: E points and how often each region changes)
--exclude compares the masked regions one by one, without the named ones (what if they were left out).

The logs' E points are paired in order (--by index, the default), or by the game's step total and the
wait (--by step: the first E point of each (steps, pc) pair; for runs whose lag differs). Reported:
  - E points in each log, and where the pairing stops matching (a different wait or step total: the
    control flow differs from there on);
  - the first E point whose MASKED hash differs, with the regions that differ there and the fields;
  - every stretch of differing E points (start, length, regions, whether MASKED was equal again after it:
    "transient", or stayed different to the end: "persistent");
  - the field offset between the paired E points (how far one run lags the other);
  - the CPU hash (r8-r15, pr) separately.
Exit code: 0 when every paired MASKED hash is equal and the pairing covers both logs, else 1.
"""
import sys


def load(path):
    regions, pts, ver = [], [], 1
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if line.startswith("# stephash "):
                ver = int(line.split()[2].rstrip(":"))
            elif line.startswith("# region "):
                t = line.split()
                regions.append((t[3], t[6] in ("mask", "mask-live", "mask-heap")))
            elif line.startswith("E "):
                t = line.split()
                fld, ln = t[2].split(".")
                r0 = 9 if ver >= 2 else 8
                pts.append({"n": int(t[1]), "field": int(fld), "line": int(ln), "pc": t[3], "steps": int(t[4]),
                            "mode": t[5], "masked": t[6], "cpu": t[7], "pad": t[8] if ver >= 2 else "",
                            "r": t[r0:]})
    return regions, pts


def pair(a, b, by):
    if by == "index":
        return list(zip(a, b))
    seen = {}
    for p in b:
        seen.setdefault((p["steps"], p["pc"]), p)
    out, used = [], set()
    for p in a:
        k = (p["steps"], p["pc"])
        if k in seen and k not in used:
            used.add(k)
            out.append((p, seen[k]))
    return out


def one(path):
    regions, pts = load(path)
    print("%s: %d E points, fields %d-%d" % (path, len(pts), pts[0]["field"] if pts else 0, pts[-1]["field"] if pts else 0))
    for i, (name, m) in enumerate(regions):
        ch = sum(1 for k in range(1, len(pts)) if pts[k]["r"][i] != pts[k - 1]["r"][i])
        print("  %-10s %-4s changed at %d of %d E points" % (name, "mask" if m else "out", ch, max(0, len(pts) - 1)))
    return 0


def main():
    args = [x for x in sys.argv[1:]]
    show, by = 12, "index"
    if "--show" in args:
        i = args.index("--show"); show = int(args[i + 1]); del args[i:i + 2]
    if "--by" in args:
        i = args.index("--by"); by = args[i + 1]; del args[i:i + 2]
    exclude = set()
    if "--exclude" in args:
        i = args.index("--exclude"); exclude = set(args[i + 1].split(",")); del args[i:i + 2]
    if len(args) == 1:
        return one(args[0])
    if len(args) != 2:
        print(__doc__)
        return 2
    ra, a = load(args[0])
    rb, b = load(args[1])
    if [r[0] for r in ra] != [r[0] for r in rb]:
        print("the logs have different region tables: compare the MASKED hashes only")
    names = [r[0] for r in ra]
    print("A %s: %d E points (fields %d-%d)" % (args[0], len(a), a[0]["field"] if a else 0, a[-1]["field"] if a else 0))
    print("B %s: %d E points (fields %d-%d)" % (args[1], len(b), b[0]["field"] if b else 0, b[-1]["field"] if b else 0))
    pr = pair(a, b, by)
    flow = None
    for k, (p, q) in enumerate(pr):
        if p["pc"] != q["pc"] or p["steps"] != q["steps"]:
            flow = k
            break
    if flow is not None:
        p, q = pr[flow]
        print("pairing: control flow differs at pair %d: A E%d %s steps %d field %d, B E%d %s steps %d field %d"
              % (flow, p["n"], p["pc"], p["steps"], p["field"], q["n"], q["pc"], q["steps"], q["field"]))
        pr = pr[:flow]
    print("paired %d E points by %s" % (len(pr), by))
    # stretches of differing MASKED hashes (with --exclude: of the masked regions not excluded, region by region)
    if exclude:
        keep = [i for i, (nm, m) in enumerate(ra) if m and nm not in exclude]
        print("excluded from MASKED: %s" % ",".join(sorted(exclude)))
        diff = [any(p["r"][i] != q["r"][i] for i in keep if i < len(p["r"]) and i < len(q["r"])) for p, q in pr]
        ra = [(nm, m and nm not in exclude) for nm, m in ra]
    else:
        diff = [p["masked"] != q["masked"] for p, q in pr]
    stretches, k = [], 0
    while k < len(diff):
        if diff[k]:
            j = k
            regs = set()
            while j < len(diff) and diff[j]:
                p, q = pr[j]
                for i in range(min(len(p["r"]), len(q["r"]))):
                    if p["r"][i] != q["r"][i] and i < len(ra) and ra[i][1]:
                        regs.add(names[i])
                j += 1
            stretches.append((k, j - k, sorted(regs), j == len(diff)))
            k = j
        else:
            k += 1
    ndiff = sum(diff)
    cpu = sum(1 for p, q in pr if p["cpu"] != q["cpu"])
    pads = sum(1 for p, q in pr if p["pad"] != q["pad"])
    offs = {}
    for p, q in pr:
        d = q["field"] - p["field"]
        offs[d] = offs.get(d, 0) + 1
    print("MASKED differs at %d of %d paired E points, in %d stretch(es); CPU hash differs at %d; pad differs at %d"
          % (ndiff, len(pr), len(stretches), cpu, pads))
    print("field offset B-A: " + ", ".join("%+d: %d" % (d, n) for d, n in sorted(offs.items())))
    if stretches:
        k0 = stretches[0][0]
        p, q = pr[k0]
        regs = [names[i] for i in range(min(len(p["r"]), len(q["r"]))) if p["r"][i] != q["r"][i]]
        print("first difference: pair %d: A E%d field %d.%d %s steps %d mode %s | B E%d field %d.%d; regions differing "
              "(all, masked or not): %s" % (k0, p["n"], p["field"], p["line"], p["pc"], p["steps"], p["mode"], q["n"],
                                           q["field"], q["line"], " ".join(regs)))
        for s, n, regs, pers in stretches[:show]:
            p = pr[s][0]
            print("  stretch at pair %d (A field %d, steps %d, mode %s): %d E point(s), masked regions %s, %s"
                  % (s, p["field"], p["steps"], p["mode"], n, ",".join(regs) or "-",
                     "persistent (to the end)" if pers else "transient"))
        if len(stretches) > show:
            print("  ... %d more" % (len(stretches) - show))
    # per region: E points differing and the first one (masked regions first)
    for want, title in ((True, "masked regions"), (False, "regions outside the mask")):
        parts = []
        for i, (name, m) in enumerate(ra):
            if bool(m) != want:
                continue
            ks = [k for k, (p, q) in enumerate(pr) if i < len(p["r"]) and i < len(q["r"]) and p["r"][i] != q["r"][i]]
            parts.append("%s %d%s" % (name, len(ks), (" (first pair %d)" % ks[0]) if ks and want else ""))
        print("%s, E points differing: %s" % (title, ", ".join(parts)))
    ok = ndiff == 0 and flow is None and len(pr) == len(a) == len(b)
    print("verdict: %s" % ("EQUAL" if ok else "DIFFERENT"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
