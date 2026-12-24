#!/usr/bin/env python3
"""gpuab.py - the per-knob GPU time table of a gpu_ab run (docs/design/gpu-ab.md).

The hardware test with config gpu_ab=1 flips one render-only switch (a "knob") on in windows of 40
renders, in the order A B B A B B A ... (A = no knob), inside two scenes of the play3b replay, and logs every finished
window as one line of log.txt:

  gpu: ab win 4003 scene ec1 w 2 role B knob fog_off n 40 gpu_ms 1821.30 mean 45.533 med 44.901 p90 58.100 max 61.200 idx 779104 bat 25760 field 17021-17233

(gpu_ms: the sum of the GPU time of the n frames drawn in that window, C3D_GetDrawingTime; idx: the sum of their index
counts; bat: of their batch counts; field: the first and last field they were drawn in.)

For each knob this script takes its two B windows and the A window on each side (A B B A: a drift of the scene's cost
cancels), and prints the mean GPU time per frame with the knob on and off, the difference, the ratio, the same
normalised by the frames' index counts (so a scene that gets busier between the windows does not look like an effect),
the area the knob sizes, and the drift between the two A windows (the noise of that
comparison).

usage:
  python -I tools/reports/gpuab.py RUNDIR_OR_LOG [--frames frames.csv] [--csv out.csv] [--scene ec1] [--min-n 20]
  python -I tools/reports/gpuab.py --selftest

RUNDIR_OR_LOG: a run folder (its log.txt, and frames.csv beside it) or a log.txt. --frames adds, per window, the mean GPU
time from frames.csv (the gpu_us of the rows flagged with bit 27, by the window's field range: a cross-check that
blurs the window edges by a frame or two). Times are the console's; a run on Azahar proves only that the windows
switch and log (its GPU timings are not the console's)."""
import argparse
import csv
import os
import re
import sys

# knob -> (the area it sizes, what it sizes, what it changes on screen)
KNOBS = {
    "nomip": ("mips", "the game's mip levels (B binds every texture with maxLevel 0: the top level only)",
              "distant textures sparkle again"),
    "ssaa_off": ("ssaa", "SSAA: 240x400 (at 800 dots 240x800) target instead of 480x800",
                 "softer picture (no 2x2 averaging)"),
    "fog_off": ("fog", "TexEnv stage 2 (fog) and its ramp lookup", "no distance fog"),
    "ofs_off": ("offset", "TexEnv stage 1 (offset colour) and its ramp lookup", "no specular highlights"),
    "ramp_off": ("ramps", "both ramp stages and texture unit 1 itself", "no fog, no highlights"),
    "bottom_off": ("bottom", "the bottom-screen pass inside the top frame", "bottom screen frozen; HUD missing there"),
    "clear_all": ("clear", "the colour+depth clear (the default is colour only)", "none (same picture)"),
    "clear_none": ("clear", "the whole top clear (the background quad still rewrites colour and depth)", "none expected"),
    "opaque_only": ("batches", "the share of translucent batches", "translucent layers missing"),
    "trans_only": ("batches", "the share of opaque batches", "opaque and cut-out layers missing"),
    "tex8": ("textures", "texture fetch and cache cost (upper bound of VRAM textures and mip levels)", "flat grey textures"),
    "nearest": ("filter", "bilinear filtering", "blocky textures"),
    "nth2": ("batches", "cost per draw against cost per fragment (every second batch dropped)", "half the batches missing"),
    "empty": ("frame", "the fixed cost of a frame: only the background quad", "black picture"),
    "restate": ("state", "state-change commands: all state written again before every batch", "none (same picture)"),
    "retex": ("binds", "texture binds and cache clears: written again before every batch", "none (same picture)"),
    "nocacheclr": ("binds", "the texture cache clear at a bind (never done)", "stale texels may show"),
}

WIN_RE = re.compile(
    r"gpu: ab win (\d+) scene (\S+) w (\d+) role ([AB]) knob (\S+) n (\d+) gpu_ms ([\d.]+) mean ([\d.]+) med ([\d.]+)"
    r" p90 ([\d.]+) max ([\d.]+) idx (\d+) bat (\d+) field (\d+)-(\d+)")


class Win:
    def __init__(self, m):
        (self.win, self.scene, self.w, self.role, self.knob, self.n, self.sum, self.mean, self.med, self.p90, self.max,
         self.idx, self.bat, self.f0, self.f1) = (int(m[1]), m[2], int(m[3]), m[4], m[5], int(m[6]), float(m[7]),
                                                  float(m[8]), float(m[9]), float(m[10]), float(m[11]), int(m[12]),
                                                  int(m[13]), int(m[14]), int(m[15]))
        self.csv_ms = None  # mean per row from frames.csv


def parse_log(path):
    wins = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if "gpu: ab win" not in line:
                continue
            m = WIN_RE.search(line)
            if m:
                wins.append(Win(m))
    return wins


def load_frames(path):
    """[(frame, gpu_us)] of the rows that carry a GPU sample (flags bit 27)."""
    rows = []
    with open(path, encoding="utf-8", errors="replace", newline="") as f:
        r = csv.reader(l for l in f if not l.startswith("#"))
        head = next(r)
        ix = {k: i for i, k in enumerate(head)}
        for row in r:
            try:
                fl = int(row[ix["flags"]], 16)
                if fl & (1 << 27):
                    rows.append((int(row[ix["frame"]]), int(row[ix["gpu_us"]])))
            except (KeyError, ValueError, IndexError):
                continue
    return rows


def add_csv(wins, rows):
    import bisect
    fr = [r[0] for r in rows]
    for w in wins:
        a = bisect.bisect_left(fr, w.f0)
        b = bisect.bisect_right(fr, w.f1 + 2)
        sel = rows[a:b]
        if sel:
            w.csv_ms = sum(x[1] for x in sel) / len(sel) / 1000.0


def pool(ws, attr="sum"):
    n = sum(w.n for w in ws)
    s = sum(w.sum for w in ws)
    idx = sum(w.idx for w in ws)
    return n, s, idx


def table(wins, scene_filter=None, min_n=20):
    """One row per (scene, knob): B windows w = 1 + 3k, 2 + 3k and the A windows 3k and 3 + 3k around them."""
    out = []
    by_scene = {}
    for w in wins:
        if scene_filter and w.scene != scene_filter:
            continue
        by_scene.setdefault(w.scene, {})[w.w] = w
    for scene, d in by_scene.items():
        for k in range(max(d) // 3 + 1):
            b1, b2 = d.get(1 + 3 * k), d.get(2 + 3 * k)
            a0, a1 = d.get(3 * k), d.get(3 + 3 * k)
            if not b1 or not b2:
                continue
            if b1.knob != b2.knob:
                continue
            a_list = [a for a in (a0, a1) if a and a.n >= min_n]
            b_list = [b for b in (b1, b2) if b.n >= min_n]
            if not a_list or not b_list:
                continue
            na, sa, ia = pool(a_list)
            nb, sb, ib = pool(b_list)
            am, bm = sa / na, sb / nb
            drift = None
            if len(a_list) == 2:
                drift = (a_list[1].mean - a_list[0].mean) / ((a_list[0].mean + a_list[1].mean) / 2)
            norm = None
            if ia and ib and sa > 0:
                norm = (sb / ib) / (sa / ia)
            row = dict(scene=scene, knob=b1.knob, a_mean=am, b_mean=bm, delta=bm - am, ratio=bm / am if am else None,
                       norm=norm, drift=drift, na=na, nb=nb, fields="%d-%d" % (min(w.f0 for w in a_list + b_list),
                                                                              max(w.f1 for w in a_list + b_list)),
                       a_csv=None, b_csv=None)
            ac = [a.csv_ms for a in a_list if a.csv_ms is not None]
            bc = [b.csv_ms for b in b_list if b.csv_ms is not None]
            if ac and bc:
                row["a_csv"], row["b_csv"] = sum(ac) / len(ac), sum(bc) / len(bc)
            out.append(row)
    return out


def fmt(rows, with_csv):
    lines = []
    hdr = "%-4s %-11s %-8s %8s %8s %8s %6s %6s %7s" % ("scn", "knob", "area", "A ms", "B ms", "B-A ms", "B/A", "norm",
                                                         "A drift")
    if with_csv:
        hdr += " %8s %8s" % ("A csv", "B csv")
    lines.append(hdr)
    lines.append("-" * len(hdr))
    for r in rows:
        lev = KNOBS.get(r["knob"], ("?",))[0]
        s = "%-4s %-11s %-8s %8.2f %8.2f %+8.2f %6.3f %6s %7s" % (
            r["scene"], r["knob"], lev, r["a_mean"], r["b_mean"], r["delta"], r["ratio"] or 0.0,
            "%.3f" % r["norm"] if r["norm"] else "-", "%+.1f%%" % (100 * r["drift"]) if r["drift"] is not None else "-")
        if with_csv:
            s += " %8s %8s" % ("%.2f" % r["a_csv"] if r["a_csv"] else "-", "%.2f" % r["b_csv"] if r["b_csv"] else "-")
        lines.append(s)
    lines.append("")
    lines.append("A ms / B ms: mean GPU time of a frame without / with the knob (the A windows on both sides pooled with the")
    lines.append("two B windows). norm: the same ratio per 1000 indices drawn (content drift removed). A drift: the second A")
    lines.append("window against the first, the noise of the row; a row whose B-A is not clearly above it says nothing.")
    return "\n".join(lines)


def notes(rows):
    seen = []
    for r in rows:
        if r["knob"] in seen or r["knob"] not in KNOBS:
            continue
        seen.append(r["knob"])
    out = ["", "knob            what it changes / sizes                                                  on screen"]
    for k in seen:
        lev, what, scr = KNOBS[k]
        out.append("%-15s %-6s %-70s %s" % (k, lev, what, scr))
    return "\n".join(out)


def selftest():
    """A made-up run: fog_off saves 10% of 40 ms, ssaa_off 70%, tex8 5%, the rest 0; drift +2% per window."""
    effect = {"base": 0.0, "ssaa_off": 0.70, "fog_off": 0.10, "tex8": 0.05, "bottom_off": 0.02}
    knobs = ["ssaa_off", "fog_off", "bottom_off", "tex8"]
    lines = []
    seq = [(0, "A", "base")]
    for k, kn in enumerate(knobs):
        seq += [(1 + 3 * k, "B", kn), (2 + 3 * k, "B", kn), (3 + 3 * k, "A", "base")]
    t = 40.0
    f = 17000
    for w, role, kn in seq:
        t *= 1.02
        mean = t * (1 - effect[kn])
        lines.append("gpu: ab win %d scene ec1 w %d role %s knob %s n 40 gpu_ms %.2f mean %.3f med %.3f p90 %.3f max %.3f"
                     " idx 780000 bat 25000 field %d-%d" % (2000 + w + 1, w, role, kn, mean * 40, mean, mean, mean * 1.3,
                                                         mean * 1.5, f, f + 80))
        f += 80
    path = os.path.join(os.environ.get("TEMP", "."), "gpuab_selftest.log")
    with open(path, "w") as fh:
        fh.write("\n".join(lines) + "\n")
    rows = table(parse_log(path))
    assert len(rows) == 4, rows
    got = {r["knob"]: 1 - r["b_mean"] / r["a_mean"] for r in rows}
    for kn in knobs:
        assert abs(got[kn] - effect[kn]) < 0.03, (kn, got[kn], effect[kn])
    print(fmt(rows, False))
    print("selftest OK")
    os.remove(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("run", nargs="?", help="a run folder or a log.txt")
    ap.add_argument("--frames", help="frames.csv of the run (default: next to the log)")
    ap.add_argument("--csv", help="write the table as CSV")
    ap.add_argument("--scene", help="only this scene (ssn, ec1)")
    ap.add_argument("--min-n", type=int, default=20, help="windows with fewer frames are left out (default 20)")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        selftest()
        return 0
    if not a.run:
        ap.error("a run folder or log.txt is needed")
    log = os.path.join(a.run, "log.txt") if os.path.isdir(a.run) else a.run
    wins = parse_log(log)
    if not wins:
        print("no 'gpu: ab win' lines in %s (config gpu_ab=1 in the hardware test, a replay that reaches the scenes)" % log)
        return 1
    fr = a.frames or os.path.join(os.path.dirname(log), "frames.csv")
    with_csv = False
    if os.path.exists(fr):
        add_csv(wins, load_frames(fr))
        with_csv = True
    rows = table(wins, a.scene, a.min_n)
    scenes = sorted(set(w.scene for w in wins))
    print("%s: %d windows in %s" % (log, len(wins), ", ".join("%s %d" % (s, sum(1 for w in wins if w.scene == s)) for s in scenes)))
    print(fmt(rows, with_csv))
    print(notes(rows))
    if a.csv:
        with open(a.csv, "w", newline="") as fh:
            wr = csv.DictWriter(fh, fieldnames=list(rows[0].keys()) if rows else ["scene"])
            wr.writeheader()
            wr.writerows(rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())
