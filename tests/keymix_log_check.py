#!/usr/bin/env python3
"""keymix_log_check.py - are the columns that the hardware test writes about its render jobs the ones tools/reports/keymix.py
reads? A run folder written by the console's own lines (tests/keymix_log_check.c) is read by the tool: every picture's
switches and kind of extra work have to be the pattern's, every job has to stand beside the picture it ran beside, with its
time and its part of extra work, and only the pictures without a job (and the ones right after them) may be left out. The
prices worked out from it have to be the planted ones. One field off in the job's number, and nearly every picture is lost.

usage: python -I tests/keymix_log_check.py FOLDER     (tests/run.sh writes the folders and plants the faults)"""
import os
import sys
import types

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "reports"))
import keymix  # noqa: E402

LOSS = {"math": 0.0, "near": 0.2, "far": 0.8, "write": 0.5, "clean": 1.0, "copy": 1.0}     # tests/keymix_log_check.c k_loss_ms ...
TAKES = {"math": 2.0, "near": 1.6, "far": 1.3, "write": 1.1, "clean": 1.7, "copy": 2.4}     # ... and k_extra_ms


def main():
    folder = sys.argv[1]
    bad = []

    def same(what, wrong, of):
        if wrong:
            bad.append("%s in %d of %d pictures" % (what, wrong, of))
    with open(os.path.join(folder, "truth.csv")) as f:
        truth = [(int(a), int(b), float(c), float(d)) for a, b, c, d in (line.split(",") for line in f)]
    run = keymix.load(folder)
    n = len(run.y)
    if n != len(truth) or [f for f, _, _, _ in truth] != run.first:
        sys.exit("keymix_log: FAIL: the pictures are not the ones written")
    same("the switches or the kind are not the pattern's", keymix.check_pattern(run) or 0, n)
    same("the kind is not the one its job did", sum(run.extra[i - 1] != q[1] for i, q in enumerate(truth) if i and q[2]), n)
    near = [i for i, q in enumerate(truth) if q[2] and i < n - 3]       # (the last jobs were not joined before the end)
    same("no job", sum(run.job[i] is None for i in near), n)
    same("another job's time", sum(run.job[i] is not None and abs(run.job[i] - truth[i][2]) > 0.0021 for i in near), n)
    same("another job's extra work", sum(run.job[i] is not None and abs(run.job_extra[i] - truth[i][3]) > 0.0021 for i in near), n)
    none = {i for i, q in enumerate(truth) if not q[2] and i}
    lost = [i for i in range(1, n - 3) if run.why[i] and i not in none and i - 1 not in none]
    same("left out without a reason (%s)" % (run.why[lost[0]] if lost else ""), len(lost), n)
    same("used without a job", sum(not run.why[i] for i in none), n)
    if not none or not run.kinds or len(run.names) != 1:
        bad.append("the run has no picture without a job, no extra work or no act")
    if not bad:
        acts = keymix.analyse(run)
        text = keymix.report(run, acts, 0, types.SimpleNamespace(col=None, next=False))
        for k, (_, name) in enumerate(run.kinds, len(acts[0].beside) - len(run.kinds)):
            m, v = keymix.price(acts[0].beside[k], acts[0].longer[k])
            if (m - LOSS[name] / TAKES[name]) ** 2 > 16 * v or v > 0.1 ** 2:
                bad.append("the price of %s is %.2f +- %.2f, planted %.2f" % (name, m, keymix.pm(v), LOSS[name] / TAKES[name]))
        if "the columns mix and extra are the pattern's" not in text or "the price: ms lost in the next picture" not in text:
            bad.append("the report does not say what it should")
    print("keymix_log: %s" % ("FAIL: " + "; ".join(bad) if bad else "%d pictures in the console's own columns, %s: each job beside its picture,"
          " %d without one left out, the planted prices read" % (n, "%d switches mixed" % len(run.rows) if run.rows else "no switches", len(none))))
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
