#!/usr/bin/env python3
"""The proof of the stereo cut over a census's kept frames (research; the data is game-derived: keep it out of git).

usage (python -I):
  s3d_cutproof.py run --data DIR --out OUT.tsv [--jobs 2] [--only run,run] [--tmp DIR] [--s 6,12,18,24] [--w 320]
      builds tools/research/s3d_cutproof.c into build/s3d/ and runs it over every kept frame of every run under
      DIR/runs (frames unpacked into --tmp in batches and deleted after): one line per frame, look and strength.
      --s: the full strengths in px per eye (default 6,12, the stored proof's).
      --w: the picture's width on the 400-pixel screen: 400 stretched (the default), 320 with Shape = 4:3. Run each
      shape into its own OUT.
  s3d_cutproof.py summary OUT.tsv
      the tables: per look and strength, the largest error before and after the cut, frames above the tolerance,
      the counts against the budget, the frames whose threshold was raised or whose cut was given up, the seams
      (T-junctions on the frame), fog, the cutter's time.
"""
import gzip
import os
import struct
import subprocess
import sys
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import s3d_census as S  # noqa: E402

COLS = ("run field cat look S P Zc crossing selected cut pieces verts batches over err_before err_after fog_max "
        "fog_gt4 cut_us ntris kind late seams seam_max eps_px").split()


def tool():
    exe = os.path.join(REPO, "build", "s3d", "s3d_cutproof.exe")
    srcs = [os.path.join(REPO, p) for p in ("tools/research/s3d_cutproof.c", "source/core/video/pvr_s3d_cut.h",
                                             "source/core/video/pvr_s3d.h", "source/core/video/pvr_s3d_look.h",
                                             "tests/s3d_brute.h")]
    if not os.path.exists(exe) or any(os.path.getmtime(s) > os.path.getmtime(exe) for s in srcs):
        cl = os.environ.get("CLANG") or "C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang.exe"
        os.makedirs(os.path.dirname(exe), exist_ok=True)
        subprocess.check_call([cl, "-O2", "-std=c11", "-I" + os.path.join(REPO, "source"), "-Wall", "-ffp-contract=off",
                               "-D_CRT_SECURE_NO_WARNINGS", srcs[0], "-o", exe])
    return exe


def one_run(d, name, out, tmp, exe, strengths, width=None):
    r = S.Run(d)
    ks = r.kept()
    part = out + "." + name
    if os.path.exists(part + ".done"):
        return
    if os.path.exists(part):
        os.remove(part)
    for i in range(0, len(ks), 150):
        b = os.path.join(tmp, "%s_%d.bin" % (name, i))
        with open(b, "wb") as f:
            for k in ks[i:i + 150]:
                with S._open(os.path.join(d, k["file"])) as g:
                    raw = g.read()
                f.write(struct.pack("<I", len(raw)))
                f.write(raw)
        extra = [strengths or "6,12"] + ([width] if width else []) if (strengths or width) else []
        subprocess.check_call([exe, b, part, name] + extra, creationflags=getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0))
        os.remove(b)
    open(part + ".done", "w").close()


def cmd_run(data, out, jobs, only, tmp, strengths=None, width=None):
    exe = tool()
    os.makedirs(tmp, exist_ok=True)
    runs = sorted(os.listdir(os.path.join(data, "runs")))
    if only:
        runs = [r for r in runs if r in only]
    lock = threading.Lock()
    todo = list(runs)

    def worker():
        while True:
            with lock:
                if not todo:
                    return
                n = todo.pop(0)
            one_run(os.path.join(data, "runs", n), n, out, tmp, exe, strengths, width)
            with lock:
                print("done", n, flush=True)

    th = [threading.Thread(target=worker) for _ in range(jobs)]
    for t in th:
        t.start()
    for t in th:
        t.join()
    with open(out, "w") as f:
        f.write("\t".join(COLS) + "\n")
        for n in runs:
            p = out + "." + n
            if os.path.exists(p):
                f.write(open(p).read())


def cmd_summary(out):
    import numpy as np
    rows = [l.rstrip("\n").split("\t") for l in open(out) if not l.startswith("run\t")]
    looks = sorted(set((r[3], float(r[4])) for r in rows), key=lambda x: (x[1], x[0][0], float(x[0][1:] or 0)))
    print("look S frames | err before: max p99 >1px%% | err after: max frames>0.12 frames>1 | cut mean/p99/max | verts max | "
          "batches max | over frames | raised frames (largest eps) | no-cut frames | seam frames, max px | "
          "fog max, frames>4/255 | cutter us mean/p99/max")
    for lk, s in looks:
        sel = [r for r in rows if r[3] == lk and float(r[4]) == s]
        a = lambda c: np.array([float(r[COLS.index(c)]) for r in sel])
        eb, ea, cut, ver, bat, ov, fm, f4, us = (a("err_before"), a("err_after"), a("cut"), a("verts"), a("batches"),
                                                  a("over"), a("fog_max"), a("fog_gt4"), a("cut_us"))
        sm, sx, ep = a("seams"), a("seam_max"), a("eps_px")
        raised = ep > 0.12 + 1e-6
        print("%-4s %2g %6d | %6.2f %6.2f %5.1f%% | %.5f %d %d | %.1f/%d/%d | %d | %d | %d | %d (%g) | %d | %d %.3f | %.1f %d | "
              "%.0f/%.0f/%.0f" % (
                  lk, s, len(sel), eb.max(), np.percentile(eb, 99), 100 * (eb > 1).mean(), ea.max(), (ea > 0.12 + 1e-4).sum(),
                  (ea > 1 + 1e-4).sum(), cut.mean(), np.percentile(cut, 99), cut.max(), ver.max(), bat.max(), (ov > 0).sum(),
                  raised.sum(), ep[raised].max() if raised.any() else 0, (ep < 0).sum(), (sm > 0).sum(), sx.max(), fm.max(),
                  (f4 > 0).sum(), us.mean(), np.percentile(us, 99), us.max()))


def main(argv):
    def opt(name, default=None):
        return argv[argv.index(name) + 1] if name in argv else default
    if argv[:1] == ["run"]:
        only = opt("--only")
        cmd_run(opt("--data"), opt("--out"), int(opt("--jobs", "2")), only.split(",") if only else None,
                opt("--tmp", os.path.join(REPO, "build", "s3d", "tmp")), opt("--s"), opt("--w"))
    elif argv[:1] == ["summary"]:
        cmd_summary(argv[1])
    else:
        print(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
