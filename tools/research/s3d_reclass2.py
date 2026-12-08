#!/usr/bin/env python3
"""The extended rule's class changes recounted over every candidate of a census (research; game-derived output
stays out of git).

usage: python -I s3d_reclass2.py DATA_DIR [run,run,...]
For every candidate record of every run: the class by the base rule and by the extended one (pvr_s3d_class_ex: the Sky
Chase cursor, the Game Instruction pages as menus, stereo_glow=2 outside events), computed twice: by this file's own numpy port and
by the compiled header (tools/research/s3d_reclass2.c). Prints, per run and in all: records, Python against C
differences (must be 0 in each of the four columns), the base rule against the stored class (must be 0), and what each
change moves (from which class to which, in which levels and game modes, by exact 1/w)."""
import collections
import os
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import s3d_census as S  # noqa: E402

F32 = np.float32
REC = np.dtype([("x", "<f4", (3,)), ("y", "<f4", (3,)), ("z", "<f4"), ("isp", "<u4"), ("tsp", "<u4"), ("mode", "<u4"),
                ("lv", "<u4"), ("menus", "<u4"), ("fw", "<f4"), ("ev", "<i4")])
CURSOR = 0x3BDA740D
SUN = (0x3F06BCA1, 0x3F800000, 0x3EAAAAAA)
SUN_LEVELS = (1, 2, 36)


def tool():
    exe = os.path.join(REPO, "build", "s3d", "s3d_reclass2.exe")
    srcs = [os.path.join(REPO, p) for p in ("tools/research/s3d_reclass2.c", "source/core/video/pvr_s3d.h")]
    if not os.path.exists(exe) or any(os.path.getmtime(s) > os.path.getmtime(exe) for s in srcs):
        cl = os.environ.get("CLANG") or "C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang.exe"
        os.makedirs(os.path.dirname(exe), exist_ok=True)
        subprocess.check_call([cl, "-O2", "-std=c11", "-I" + os.path.join(REPO, "source"), "-Wall", "-ffp-contract=off",
                               "-D_CRT_SECURE_NO_WARNINGS", srcs[0], "-o", exe])
    return exe


def whole(v):
    inr = (v > F32(-8388608.0)) & (v < F32(8388608.0))
    with np.errstate(invalid="ignore"):
        t = np.where(inr, np.trunc(np.where(inr, v, 0)).astype(np.float32), v)
    return np.where(inr, t == v, v == v)


def port(r, zn, glow, ex_rule):
    """my own numpy port of pvr_s3d_class_ex; ex_rule=0 gives the base rule, pvr_s3d_class (glow as 0 or 1)"""
    x, y, z = r["x"], r["y"], r["z"]
    isp, tsp = r["isp"].astype(np.int64), r["tsp"].astype(np.int64)
    x0 = x[:, 0].copy()
    x1 = x[:, 0].copy()
    for k in (1, 2):  # as C's loop: a NaN never replaces
        x0 = np.where(x[:, k] < x0, x[:, k], x0)
        x1 = np.where(x[:, k] > x1, x[:, k], x1)
    wide = (x0 <= F32(1.0)) & (x1 >= r["fw"] - F32(1.0))
    menus = r["menus"].astype(bool)
    if ex_rule:
        menus = menus | (r["mode"] == 0x12) | (r["mode"] == 0x13)
    additive = ((tsp >> 29) == 4) & (((tsp >> 26) & 7) == 1)
    zb = z.view("<u4")
    light = additive & ((zb == SUN[0]) | (((zb == SUN[1]) | (zb == SUN[2])) & (((isp >> 25) & 1) == 1) &
                                         ((tsp & 0x3F) == 0x1B)))
    sunlv = np.isin(r["lv"], SUN_LEVELS) & (r["ev"] == -1)  # pvr_s3d_sun_at: outside events
    allwhole = np.ones(len(r), bool)
    for k in range(3):
        allwhole &= whole(x[:, k]) & whole(y[:, k])
    out = np.full(len(r), 255, np.uint8)
    rest = np.ones(len(r), bool)

    def put(mask, val):
        m = rest & mask
        out[m] = val
        rest[m] = False

    # the polygon is a candidate: its first triangle has one 1/w (the census holds no others)
    put(z <= F32(1e-4), 0)
    near = z >= F32(0.3)
    if ex_rule and glow == 2:
        put(near & sunlv & light, 3)
    put(near & wide, 0)
    put(near & additive, 3 if glow == 1 else 0)
    put(near, 2)
    put(menus, 0)
    put((z >= zn) & wide, 0)
    put(z >= zn, 1)
    if ex_rule:
        put(zb == CURSOR, 1)
    put(~allwhole, 1)
    put(np.ones(len(r), bool), 0)
    return out


def one(d, exe, tmp):
    r = S.Run(d)
    c = r.cands()
    if not len(c):
        return None
    p = r.pics()
    w = r.words()
    pi = np.repeat(np.arange(len(p)), p["ncand"].astype(np.int64))
    assert len(pi) == len(c) and (p["field"][pi] == c["field"]).all()
    rec = np.zeros(len(c), REC)
    rec["x"], rec["y"], rec["z"] = c["x"], c["y"], c["z"]
    ws = np.array(sorted(w))
    isp = np.zeros(ws.max() + 1, np.uint32)
    tsp = np.zeros(ws.max() + 1, np.uint32)
    for k, v in w.items():
        isp[k], tsp[k] = v["isp"], v["tsp"]
    rec["isp"], rec["tsp"] = isp[c["wordset"]], tsp[c["wordset"]]
    rec["mode"] = p["mode"][pi]
    rec["lv"] = p["lv"][pi]
    rec["ev"] = p["ev"][pi]
    rec["menus"] = p["flags"][pi] & 1
    rec["fw"] = np.minimum(p["frame_w"][pi], 640).astype(np.float32)
    rec.tofile(tmp + ".in")
    subprocess.check_call([exe, tmp + ".in", tmp + ".out"])
    cc = np.fromfile(tmp + ".out", np.uint8).reshape(-1, 4)
    os.remove(tmp + ".in")
    os.remove(tmp + ".out")
    zn0, zn5 = S.zn_of(0.0, 50.0), S.zn_of(0.5, 50.0)
    py = np.stack([port(rec, zn0, 0, 0), port(rec, zn0, 0, 1), port(rec, zn0, 2, 1), port(rec, zn5, 2, 1)], 1)
    res = dict(n=len(c), pyc=[int((py[:, k] != cc[:, k]).sum()) for k in range(4)],
               stored=int((cc[:, 0] != c["cls0"]).sum()))
    moves = collections.Counter()
    zb = c["z"].view("<u4")
    for a, b, tag in ((0, 1, "cursor+pages"), (1, 2, "glow2")):
        m = np.nonzero(cc[:, a] != cc[:, b])[0]
        for i in m:
            moves[(tag, int(cc[i, a]), int(cc[i, b]), int(rec["lv"][i]), int(rec["mode"][i]), "%08X" % int(zb[i]))] += 1
    # the light's elements in sun levels during events: glow 2 must leave them (pvr_s3d_sun_at)
    light_ev = (np.isin(rec["lv"], SUN_LEVELS) & (rec["ev"] != -1) & np.isin(zb, SUN) & (cc[:, 1] == cc[:, 2]))
    res["light_in_events_kept"] = int(light_ev.sum())
    res["moves"] = moves
    # the cursor's and the light's records seen at all (for the "nothing else" check)
    res["cursor_all"] = int((zb == CURSOR).sum())
    return res


def main(argv):
    data = argv[0]
    only = argv[1].split(",") if len(argv) > 1 else None
    exe = tool()
    tmp = os.path.join(REPO, "build", "s3d", "reclass2_tmp")
    tot = dict(n=0, pyc=[0, 0, 0, 0], stored=0, cursor_all=0, light_in_events_kept=0)
    moves = collections.Counter()
    for name in sorted(os.listdir(os.path.join(data, "runs"))):
        if only and name not in only:
            continue
        res = one(os.path.join(data, "runs", name), exe, tmp)
        if not res:
            continue
        tot["n"] += res["n"]
        tot["stored"] += res["stored"]
        tot["cursor_all"] += res["cursor_all"]
        tot["light_in_events_kept"] += res["light_in_events_kept"]
        for k in range(4):
            tot["pyc"][k] += res["pyc"][k]
        moves.update(res["moves"])
        print("%-16s %10d records; Python vs C %s; base rule vs stored %d; moved %d" % (
            name, res["n"], res["pyc"], res["stored"], sum(res["moves"].values())), flush=True)
    print("ALL %d records; Python vs C %s; base rule vs stored %d; records at the cursor's 1/w %d; the light's 1/w in sun "
          "levels during events, left as they were %d" % (tot["n"], tot["pyc"], tot["stored"], tot["cursor_all"],
                                                         tot["light_in_events_kept"]))
    agg = collections.Counter()
    for (tag, a, b, lv, mode, zb), n in moves.items():
        agg[(tag, a, b, zb if tag == "glow2" or zb == "%08X" % CURSOR else "other 1/w", "mode %X" % mode if mode in (0x12, 0x13) else "lv %d" % lv)] += n
    for k, n in sorted(agg.items()):
        print("  %-12s %d -> %d  %-10s %-8s %8d" % (k[0], k[1], k[2], k[3], k[4], n))


if __name__ == "__main__":
    main(sys.argv[1:])
