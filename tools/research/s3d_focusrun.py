#!/usr/bin/env python3
"""The cutscene focus over a dense census window (research; game-derived output stays out of git).

usage (python -I):
  s3d_focusrun.py run RUNDIR OUT.tsv        every kept frame of RUNDIR in field order through s3d_focusrun.exe
  s3d_focusrun.py plot OUT.tsv OUT.png [TITLE]
      Zc over the pictures (log scale 2..64): the frame's own target (grey), the controller's Zc (blue), Z_near
      (orange dots), event changes (red lines); and the numbers: pictures, pulled, moves of Zc above 10% between
      neighbouring pictures, the largest move, snaps.
  s3d_focusrun.py stats OUT.tsv             the numbers only
A dense window is a census rerun with SA_S3D_CENSUS_AT = consecutive picture fields."""
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import s3d_census as S  # noqa: E402


def tool():
    exe = os.path.join(REPO, "build", "s3d", "s3d_focusrun.exe")
    srcs = [os.path.join(REPO, p) for p in ("tools/research/s3d_focusrun.c", "source/core/video/pvr_s3d_focus.h",
                                             "source/core/video/pvr_s3d.h", "source/core/video/pvr_s3d_cut.h")]
    if not os.path.exists(exe) or any(os.path.getmtime(s) > os.path.getmtime(exe) for s in srcs):
        cl = os.environ.get("CLANG") or "C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang.exe"
        os.makedirs(os.path.dirname(exe), exist_ok=True)
        subprocess.check_call([cl, "-O2", "-std=c11", "-I" + os.path.join(REPO, "source"), "-Wall", "-ffp-contract=off",
                               "-D_CRT_SECURE_NO_WARNINGS", srcs[0], "-o", exe])
    return exe


def cmd_run(rundir, out):
    r = S.Run(rundir)
    ks = sorted(r.kept(), key=lambda k: k["field"])
    b = out + ".bin"
    with open(b, "wb") as f:
        for k in ks:
            with S._open(os.path.join(rundir, k["file"])) as g:
                raw = g.read()
            f.write(struct.pack("<I", len(raw)))
            f.write(raw)
    subprocess.check_call([tool(), b, out])
    os.remove(b)


def load(path):
    rows = [l.rstrip("\n").split("\t") for l in open(path)]
    h = rows[0]
    return [{h[i]: float(x) for i, x in enumerate(r)} for r in rows[1:]]


def stats(rows):
    zc = [r["zc"] for r in rows]
    moves = [max(a, b) / min(a, b) for a, b in zip(zc, zc[1:])]
    big = [m for m in moves if m > 1.1]
    tg = [r["target"] for r in rows]
    tmoves = [max(a, b) / min(a, b) for a, b in zip(tg, tg[1:])]
    pulled = sum(1 for r in rows if r["zc"] < 49.9 and r["dynamic"])
    return dict(n=len(rows), pulled=pulled, zc_min=min(zc), zc_max=max(zc), moves_gt10=len(big),
                moves_gt2pct=sum(1 for m in moves if m > 1.02), largest=max(moves) if moves else 1.0,
                target_moves_gt10=sum(1 for m in tmoves if m > 1.1), cut_max=max(r["cut_tris"] for r in rows),
                cut_mean=sum(r["cut_tris"] for r in rows) / len(rows))


def cmd_plot(path, png, title=""):
    import math
    from PIL import Image, ImageDraw
    rows = load(path)
    W, H, L, T = 1000, 300, 50, 20
    im = Image.new("RGB", (W, H + 60), (255, 255, 255))
    d = ImageDraw.Draw(im)
    n = len(rows)

    def X(i):
        return L + (W - L - 10) * i / max(1, n - 1)

    def Y(z):
        z = min(max(z, 2.0), 64.0)
        return T + (H - T - 20) * (1 - (math.log2(z) - 1) / 5)
    for z in (2, 4, 8, 16, 32, 50, 64):
        d.line([(L, Y(z)), (W - 10, Y(z))], fill=(225, 225, 225))
        d.text((5, Y(z) - 6), "%g" % z, fill=(0, 0, 0))
    for i in range(1, n):
        if rows[i]["ev"] != rows[i - 1]["ev"]:
            d.line([(X(i), T), (X(i), H - 20)], fill=(220, 0, 0))
    for i, r in enumerate(rows):
        if r["znear"] > 0:
            d.ellipse([X(i) - 1, Y(r["znear"]) - 1, X(i) + 1, Y(r["znear"]) + 1], fill=(240, 150, 0))
    d.line([(X(i), Y(r["target"])) for i, r in enumerate(rows)], fill=(150, 150, 150), width=1)
    d.line([(X(i), Y(r["zc"])) for i, r in enumerate(rows)], fill=(0, 70, 200), width=2)
    s = stats(rows)
    d.text((L, H - 15), "pictures (2 fields apart) ->  fields %d..%d" % (rows[0]["field"], rows[-1]["field"]), fill=(0, 0, 0))
    d.text((L, H + 5), "%s  blue: Zc the controller gives; grey: the frame's own target; orange: Z_near; red: event change" % title,
           fill=(0, 0, 0))
    d.text((L, H + 22), "pictures %d, pulled %d, Zc %.1f..%.1f; moves above 10%% between pictures %d, above 2%% %d, largest x%.2f; "
           "the raw target moves above 10%%: %d" % (s["n"], s["pulled"], s["zc_min"], s["zc_max"], s["moves_gt10"],
                                                    s["moves_gt2pct"], s["largest"], s["target_moves_gt10"]), fill=(0, 0, 0))
    d.text((L, H + 39), "cut triangles at that Zc (Pop-out Off, S 6): mean %.1f, max %d" % (s["cut_mean"], s["cut_max"]),
           fill=(0, 0, 0))
    im.save(png)


def main(argv):
    if argv[:1] == ["run"]:
        cmd_run(argv[1], argv[2])
    elif argv[:1] == ["plot"]:
        cmd_plot(argv[1], argv[2], argv[3] if len(argv) > 3 else "")
    elif argv[:1] == ["stats"]:
        print(stats(load(argv[1])))
    else:
        print(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
