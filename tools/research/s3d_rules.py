#!/usr/bin/env python3
"""Flat-layer rules for stereo 3D, scored on SA_S3D_TABLE polygon tables (source/platform/host/stereo_soft.c).

usage: python -I tools/research/s3d_rules.py TABLE [TABLE ...]
       python -I tools/research/s3d_rules.py --diff TABLE [TABLE ...]   also list where the 3D build's rule and REF
                                                                       place a polygon differently, by group

Every drawn polygon of every table render is labelled by the reference rule (REF below, checked by eye on the
shots: the HUD tags, and constant-1/w polygons that are near (>= 0.3: HUD, subtitles, titles, results, fades, lens
flare), far (<= 1e-4: menu pictures, movies), on whole pixels (title cards, logos, full-screen tints) or in the
game's menus) and each candidate rule is counted against it: world polygons it would flatten (W->F) and flat ones
it would give depth (F->W), per scene category.

The row "3ds" is the 3D build's rule (core/video/pvr_s3d.h, the class column stereo_soft.c writes at the end of
each row of newer tables): flat = SCREEN, FRONT or FAR (FAR, at infinity, only in a table made with
SA_S3D_GLOW=1; class letters S, W, F, I). Where it puts a polygon is then compared with REF's places (REF
flat: on the front plane when 1/w >= 0.3, else at screen depth; REF world: WORLD, which from 1/w (1 + P) / Zc on is
the front plane too) in the placement table below the scores.

The places assume the pop-out P 0.5 (stereo_pop=50, the Pop-out row's High) and Zc 50: make the tables with
SA_S3D_POP=0.5 (the host's default is now 0, as the 3D build's). At P 0 the 3D build has no front plane: its FRONT
polygons and the near world sit at screen depth, which these places do not model.
"""
import sys
import collections

FIELDS = None


def rows(path):
    hdr = None
    for line in open(path):
        if line.startswith("R "):
            t = line.split()
            hdr = dict(field=int(t[2]), cat=t[t.index("cat") + 1], scene=line.split(" scene ", 1)[1].strip())
            hdr["w"] = int(t[t.index("area") + 1].split("x")[0])
            if "menus" in t[:t.index("cat")]:  # pvr_hud_menus() at the render (newer tables)
                hdr["menus"] = t[t.index("menus") + 1] == "1"
            else:  # older tables: from the scene name
                hdr["menus"] = "title and menus" in hdr["scene"] or "(menus)" in hdr["scene"]
        elif line.startswith("P ") and hdr:
            t = line.split()
            p = dict(list=int(t[2]), type=t[3], ndrawn=int(t[6]), zmin=float(t[7]), zmax=float(t[8]), const=int(t[9]),
                     x0=float(t[10]), x1=float(t[12]), y0=float(t[11]), y1=float(t[13]),
                     intxy=int(t[14]), hud=int(t[15]), tsp=int(t[19], 16), c1=int(t[22]) if len(t) > 23 else None,
                     z1=float(t[23]) if len(t) > 23 else None, cls=int(t[27]) if len(t) > 27 else None,
                     tx0=float(t[24]) if len(t) > 27 else None, tx1=float(t[25]) if len(t) > 27 else None,
                     tw=int(t[26]) if len(t) > 27 else None)
            if p["ndrawn"]:
                yield hdr, p


def hud(h, p):
    return bool(p["hud"] & (1 | 64 | 128))


def ref(h, p):
    if hud(h, p):
        return True
    if not p["const"]:
        return False
    z = p["zmin"]
    return z >= 0.3 or z <= 1e-4 or p["intxy"] or h["menus"]


def first_tri(h, p):
    """the same with the cheap test: only the first triangle's three 1/w compared (a render-build check)"""
    if hud(h, p):
        return True
    if p["c1"] is None or not p["c1"]:
        return False
    z = p["z1"]
    return z >= 0.3 or z <= 1e-4 or p["intxy"] or h["menus"]


RULES = [
    ("none (everything has depth)", lambda h, p: False),
    ("HUD tags only", hud),
    ("per vertex z >= 0.3 (shader test)", lambda h, p: p["zmax"] >= 0.3),
    ("whole polygon z >= 0.3", lambda h, p: p["zmin"] >= 0.3),
    ("sprite type", lambda h, p: p["type"] == "s"),
    ("constant 1/w", lambda h, p: bool(p["const"])),
    ("HUD + const z>=0.3", lambda h, p: hud(h, p) or (p["const"] and p["zmin"] >= 0.3)),
    ("HUD + const (z>=0.3 or z<=1e-4)", lambda h, p: hud(h, p) or (p["const"] and (p["zmin"] >= 0.3 or p["zmin"] <= 1e-4))),
    ("HUD + const (z>=0.3 or z<=1e-4 or whole pixels)",
     lambda h, p: hud(h, p) or (p["const"] and (p["zmin"] >= 0.3 or p["zmin"] <= 1e-4 or p["intxy"]))),
    ("REF: + const in the menus", ref),
    ("REF with the first-triangle test", first_tri),
    ("3ds (pvr_s3d.h: SCREEN or FRONT)", lambda h, p: p["cls"] is not None and p["cls"] != 1),
]

ZN = 0.03  # (1 + P) / Zc at P 0.5, Zc 50: tables made with SA_S3D_POP=0.5


def place_ref(h, p):
    """REF's place: 'front' (flat, 1/w >= 0.3, or world from zn on: the clamp), 'screen' (other flat), 'depth'"""
    z = p["z1"] if p["z1"] is not None else p["zmin"]
    if ref(h, p):
        return "front" if p["const"] and z >= 0.3 else "screen" if p["const"] else "front?"  # HUD-tagged, varying
    return "front" if p["const"] and z >= ZN and not h["menus"] else "depth"


def place_3ds(h, p):
    z = p["z1"]
    if p["cls"] == 0:
        return "screen"
    if p["cls"] == 2:
        return "front"
    if p["cls"] == 3:
        return "far"
    return "front" if p["c1"] and z >= ZN and not h["menus"] else "depth"


def band(z):
    for lo, name in ((1.0, ">=1"), (0.3, "0.3-1"), (ZN, "zn-0.3"), (1e-4, "1e-4-zn"), (-1e30, "<=1e-4")):
        if z >= lo:
            return name
    return "nan"


def why(h, p):
    """the reason a constant polygon's class differs, by the 3D build's own tests"""
    out = []
    if p["tx0"] is not None and p["tx0"] <= 1 and p["tx1"] >= h.get("w", 640) - 1:
        out.append("wide")
    if p["tsp"] >> 29 == 4 and (p["tsp"] >> 26) & 7 == 1:
        out.append("additive")
    if p["tw"]:
        out.append("whole")
    if h["menus"]:
        out.append("menus")
    if p["hud"] & (1 | 64 | 128):
        out.append("hudtag")
    return "+".join(out) or "-"


def diff(paths):
    groups = collections.Counter()
    examples = {}
    for path in paths:
        for h, p in rows(path):
            if p["cls"] is None:
                continue
            a, b = place_ref(h, p), place_3ds(h, p)
            if a == b:
                continue
            z = p["z1"] if p["c1"] else float("nan")
            key = (h["cat"], a, b, band(z) if p["c1"] else "varying", why(h, p))
            groups[key] += 1
            examples.setdefault(key, (h["field"], h["scene"], z, p["x0"], p["y0"], p["x1"], p["y1"]))
    print()
    print("where the 3D build's rule places a drawn polygon record otherwise than REF (cat, REF -> 3ds, 1/w band, tests):")
    for key, n in sorted(groups.items(), key=lambda kv: -kv[1]):
        e = examples[key]
        print("  %-9s %-7s -> %-7s %-8s %-24s %7d   e.g. field %d (%s) 1/w %.4g box %.0f,%.0f-%.0f,%.0f" % (
            key + (n,) + e))


def main(paths):
    cnt = {name: collections.Counter() for name, _ in RULES}
    tot = collections.Counter()
    renders = set()
    for path in paths:
        for h, p in rows(path):
            renders.add((path, h["field"]))
            if p["cls"] is not None:
                tot[("3ds class " + "SWFI"[p["cls"]], ref(h, p))] += 1
            r = ref(h, p)
            tot[(h["cat"], r)] += 1
            for name, fn in RULES:
                v = fn(h, p)
                if v and not r:
                    cnt[name][(h["cat"], "W->F")] += 1
                elif r and not v:
                    cnt[name][(h["cat"], "F->W")] += 1
    cats = sorted({c for c, _ in tot if not c.startswith("3ds")})
    cls_rows = sorted({c for c, _ in tot if c.startswith("3ds")})
    print("%d renders; drawn polygons by category (flat / world under REF):" % len(renders))
    for c in cats:
        print("  %-9s flat %7d world %8d" % (c, tot[(c, True)], tot[(c, False)]))
    for c in cls_rows:
        print("  %-11s REF flat %7d REF world %8d" % (c, tot[(c, True)], tot[(c, False)]))
    print()
    print("%-50s %10s %10s   per category (W->F/F->W)" % ("rule", "W->F", "F->W"))
    for name, _ in RULES:
        c = cnt[name]
        wf = sum(v for (cat, k), v in c.items() if k == "W->F")
        fw = sum(v for (cat, k), v in c.items() if k == "F->W")
        per = " ".join("%s %d/%d" % (cat, c[(cat, "W->F")], c[(cat, "F->W")]) for cat in cats
                       if c[(cat, "W->F")] or c[(cat, "F->W")])
        print("%-50s %10d %10d   %s" % (name, wf, fw, per))


if __name__ == "__main__":
    a = sys.argv[1:]
    if not a:
        print(__doc__)
        sys.exit(2)
    if a[0] == "--diff":
        main(a[1:])
        diff(a[1:])
    else:
        main(a)
