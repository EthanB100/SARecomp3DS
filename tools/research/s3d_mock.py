#!/usr/bin/env python3
"""Stereo 3D mockups from the host runner's SA_S3D_SHOTS output (source/platform/host/stereo_soft.c).

usage:
  python -I tools/research/s3d_mock.py mock IN_DIR FIELD SCENE STRENGTHS OUT_DIR [LABELS]
      s3d_<FIELD>_S<s>_L.ppm / _R.ppm (640x480) -> OUT_DIR/mock-<SCENE>-<label>-L.png, -R.png (400x240),
      -sbs.png (left | right at 2x, for parallel viewing), -anaglyph.png (red left, cyan right),
      -wiggle.gif (left and right alternating every 250 ms, at 2x). STRENGTHS "3,6", LABELS "s3,s6" (default s<S>).
  python -I tools/research/s3d_mock.py classview IN_DIR FIELD TABLE RULE OUT.png
      the normal picture with the polygons the rule calls flat tinted magenta and the world ones left as they are,
      from the owner map (_owner.u32) and the shot's table rows.
  python -I tools/research/s3d_mock.py depth IN_DIR FIELD X,Y[;X,Y...]
      the 1/w of the depth buffer and the owner polygon at frame pixels (median of a 5x5 box).
  python -I tools/research/s3d_mock.py compare DS_L DS_R HOST_L HOST_R "NAME=X0,Y0,X1,Y1[@WANT][;...]"
      the 3D build's check against the host: DS_L / DS_R a pair of the hardware test's shots
      (fNNNNNN.bmp and fNNNNNN_r.bmp), HOST_L / HOST_R the host's eyes of the same field (any size: scaled to the
      shots' size, 400x240 stretched). For each named crop (shot coordinates) the offset R - L, the best horizontal
      match to a quarter pixel, in the 3DS pair and in the host pair; WANT: a number (the offset wanted within 0.5 px
      in the 3DS pair, 0.75 px in the host's), "+" (positive in both) or "host" (the 3DS pair within 1 px of the host's). Then whether the
      host's left eye fits the 3DS left shot better than its right one. Exit code 1 if a check failed.
The pictures are game-derived: keep them out of the repository.
"""
import sys
import os
import struct

import numpy as np
from PIL import Image


def load_ppm(path):
    return Image.open(path).convert("RGB")


def to_screen(im):
    # the 640x480 frame stretched over the 400x240 top screen
    return im.resize((400, 240), Image.LANCZOS)


def mock(in_dir, field, scene, strengths, out_dir, labels=None):
    ss = [s for s in strengths.split(",") if s]
    ls = labels.split(",") if labels else ["s" + s for s in ss]
    os.makedirs(out_dir, exist_ok=True)
    for s, lab in zip(ss, ls):
        base = os.path.join(in_dir, "s3d_%05d_S%s" % (int(field), s))
        L = to_screen(load_ppm(base + "_L.ppm"))
        R = to_screen(load_ppm(base + "_R.ppm"))
        o = os.path.join(out_dir, "mock-%s-%s" % (scene, lab))
        L.save(o + "-L.png")
        R.save(o + "-R.png")
        L2 = L.resize((800, 480), Image.NEAREST)
        R2 = R.resize((800, 480), Image.NEAREST)
        sbs = Image.new("RGB", (1600, 480))
        sbs.paste(L2, (0, 0))
        sbs.paste(R2, (800, 0))
        sbs.save(o + "-sbs.png")
        la, ra = np.asarray(L), np.asarray(R)
        an = np.stack([la[:, :, 0], ra[:, :, 1], ra[:, :, 2]], axis=2)
        Image.fromarray(an).save(o + "-anaglyph.png")
        L2.save(o + "-wiggle.gif", save_all=True, append_images=[R2], duration=250, loop=0)
        print("wrote", o + "-*")


def read_table(table, field):
    """rows of the render of that field marked shot 1 (the shot's table)"""
    rows, hdr, take = {}, None, False
    with open(table) as fp:
        for line in fp:
            if line.startswith("R "):
                t = line.split()
                take = int(t[2]) == int(field) and " shot 1 " in line
                if take:
                    hdr = line.strip()
                    rows = {}
            elif take and line.startswith("P "):
                t = line.split()
                rows[int(t[1])] = t
    return hdr, rows


def poly(t):
    return dict(i=int(t[1]), list=int(t[2]), type=t[3], tex=int(t[4]), ntri=int(t[5]), ndrawn=int(t[6]),
                zmin=float(t[7]), zmax=float(t[8]), const=int(t[9]), x0=float(t[10]), y0=float(t[11]),
                x1=float(t[12]), y1=float(t[13]), intxy=int(t[14]), hud=int(t[15]), bad=int(t[16]),
                pcw=int(t[17], 16), isp=int(t[18], 16), tsp=int(t[19], 16), tcw=int(t[20], 16),
                c1=int(t[22]) if len(t) > 23 else 0, z1=float(t[23]) if len(t) > 23 else 0.0)


def rule_flat(p, rule):
    for tok in rule.split("+"):
        if not tok:
            continue
        if tok == "hud" and p["hud"] & (1 | 64 | 128):
            return True
        if tok == "sprite" and p["type"] == "s":
            return True
        if tok == "const" and p["const"]:
            return True
        if tok.startswith("zge") and p["zmin"] >= float(tok[3:]):
            return True
        if tok.startswith("zle") and p["zmax"] <= float(tok[3:]):
            return True
        if tok.startswith("cz") and p["const"] and p["zmin"] >= float(tok[2:]):
            return True
        if tok.startswith("cle") and p["const"] and p["zmax"] <= float(tok[3:]):
            return True
        if tok.startswith("fz") and p.get("c1") and p["z1"] >= float(tok[2:]):
            return True
        if tok.startswith("fle") and p.get("c1") and p["z1"] <= float(tok[3:]):
            return True
    return False


def classview(in_dir, field, table, rule, out):
    base = os.path.join(in_dir, "s3d_%05d" % int(field))
    im = load_ppm(base + "_mono.ppm")
    w, h = im.size
    own = np.fromfile(base + "_owner.u32", dtype=np.uint32)[: w * h].reshape(h, w)
    _, rows = read_table(table, field)
    flat = np.zeros(int(own.max()) + 2, dtype=bool)
    for i, t in rows.items():
        if i + 1 < len(flat):
            flat[i + 1] = rule_flat(poly(t), rule)
    a = np.asarray(im).astype(np.float32)
    m = flat[own]
    tint = np.array([255, 0, 255], dtype=np.float32)
    a[m] = a[m] * 0.45 + tint * 0.55
    Image.fromarray(a.astype(np.uint8)).save(out)
    print("wrote", out, "flat pixels %.1f%%" % (100.0 * m.mean()))


def depth(in_dir, field, pts):
    base = os.path.join(in_dir, "s3d_%05d" % int(field))
    im = load_ppm(base + "_mono.ppm")
    w, h = im.size
    d = np.fromfile(base + "_depth.f32", dtype=np.float32)[: w * h].reshape(h, w)
    own = np.fromfile(base + "_owner.u32", dtype=np.uint32)[: w * h].reshape(h, w)
    for p in pts.split(";"):
        x, y = (int(v) for v in p.split(","))
        box = d[max(0, y - 2): y + 3, max(0, x - 2): x + 3]
        print("%d,%d z %.6g (median %.6g) owner %d" % (x, y, d[y, x], float(np.median(box)), int(own[y, x]) - 1))


def offset(L, R, box, up=4, rng=16):
    """R - L of a crop: the horizontal shift (to 1 / up px) that best matches the left crop in the right picture"""
    x0, y0, x1, y1 = box
    h, w = L.shape[:2]
    Lu = np.asarray(Image.fromarray(L).resize((w * up, h), Image.BICUBIC)).astype(np.float32)
    Ru = np.asarray(Image.fromarray(R).resize((w * up, h), Image.BICUBIC)).astype(np.float32)
    a = Lu[y0:y1, x0 * up:x1 * up]
    best = None
    for d in range(-rng * up, rng * up + 1):
        xa, xb = x0 * up + d, x1 * up + d
        if xa < 0 or xb > Ru.shape[1]:
            continue
        e = float(np.abs(a - Ru[y0:y1, xa:xb]).mean())
        if best is None or e < best[0]:
            best = (e, d / up)
    return best[1], best[0]


def compare(ds_l, ds_r, host_l, host_r, crops):
    L3, R3 = (np.asarray(Image.open(p).convert("RGB")) for p in (ds_l, ds_r))
    size = (L3.shape[1], L3.shape[0])
    LH, RH = (np.asarray(Image.open(p).convert("RGB").resize(size, Image.LANCZOS)) for p in (host_l, host_r))
    bad = 0
    for spec in crops.split(";"):
        if not spec.strip():
            continue
        name, rest = spec.split("=", 1)
        want = None
        if "@" in rest:
            rest, want = rest.split("@", 1)
        box = [int(v) for v in rest.split(",")]
        d3, e3 = offset(L3, R3, box)
        dh, eh = offset(LH, RH, box)
        ok = True
        if want == "+":
            ok = d3 > 0 and dh > 0
        elif want == "host":
            ok = abs(d3 - dh) <= 1.0
        elif want is not None:
            # the host's 640-wide raster draws whole-pixel sprites 5 frame pixels off instead of 4.8 (-6.25 on the
            # screen for -6.0): its pair gets a quarter pixel more
            ok = abs(d3 - float(want)) <= 0.5 and abs(dh - float(want)) <= 0.75
        bad += not ok
        print("%-12s %-20s 3ds %+6.2f (err %5.1f)  host %+6.2f (err %5.1f)  want %-5s %s" % (
            name, rest, d3, e3, dh, eh, want or "-", "ok" if ok else "FAIL"))
    fl = float(np.abs(LH.astype(np.float32) - L3).mean())
    fr = float(np.abs(LH.astype(np.float32) - R3).mean())
    print("host L against the 3DS left shot %.2f, against the right one %.2f: %s" % (fl, fr, "ok" if fl < fr else "FAIL"))
    bad += not fl < fr
    return bad


if __name__ == "__main__":
    a = sys.argv[1:]
    if not a:
        print(__doc__)
        sys.exit(2)
    if a[0] == "mock":
        mock(*a[1:])
    elif a[0] == "classview":
        classview(*a[1:])
    elif a[0] == "depth":
        depth(*a[1:])
    elif a[0] == "compare":
        sys.exit(1 if compare(*a[1:]) else 0)
    else:
        print(__doc__)
        sys.exit(2)
