"""The run comparison of tools/reports/hwlog.py: two runs of one recording whose far triangles were in different states
("fast: trifar on|off", config trifar; no line: off) have other CPU hashes and instruction counts by design, so their
main and sound RAM decide; for the drawing work of a step that is not drawn ("fast: hidden on|off", config hidden_draw)
sound RAM alone does; two runs in the same state are compared whole, as before. The run folders are made here.
usage: python -I tests/hwlog_check.py [ROOT]     exit code: 1 if a case failed."""
import contextlib
import importlib.util
import io
import os
import sys

ROOT = sys.argv[1] if len(sys.argv) > 1 else "."
spec = importlib.util.spec_from_file_location("hwlog", os.path.join(ROOT, "tools", "reports", "hwlog.py"))
hwlog = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hwlog)


def run(name, trifar, cpu, ram2, hidden=None, sound2="33333333", more=""):
    """a run of 6000 fields: its lines (None: a log from before the rule), its CPU hash, its second main and sound RAM hash"""
    d = os.path.join(ROOT, "build", "tests", "hwlog", name)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "log.txt"), "w", newline="\n") as f:
        f.write("sys: build x y\n")
        if trifar:
            f.write("fast: trifar %s\nsys: trifar 1 config 1 replay -\n%s" % (trifar, more))
        if hidden:
            f.write("fast: hidden %s\nsys: hidden_draw 1 config 1 replay -\n" % hidden)
        f.write("hash: frame 3000 %s 22222222 33333333\nhash: frame 6000 %s %s %s\n" % (cpu, cpu, ram2, sound2))
    with open(os.path.join(d, "frames.csv"), "w", newline="\n") as f:
        f.write("frame,chash,insns,pc\n3000,%s,%d,8C010000\n6000,%s,%d,8C010000\n" % (cpu, int(cpu, 16), cpu, int(cpu, 16)))
    return hwlog.Run(d, name)


OLD, OFF = run("old", None, "11111111", "22222222"), run("off", "off", "11111111", "22222222")
ON, BAD = run("on", "on", "99999999", "22222222"), run("bad", "on", "99999999", "44444444")
OTHER = run("other", "off", "99999999", "22222222")
MIXED = run("mixed", "on", "77777777", "22222222", more="keymix: other instruction counts: trifar\n")
MIXHID = run("mixhid", "on", "77777777", "55555555", "on", more="keymix: other instruction counts: trifar, hidden_draw\n")
HOFF, HON = run("hoff", "on", "99999999", "22222222", "off"), run("hon", "on", "88888888", "44444444", "on")
HBAD = run("hbad", "on", "88888888", "22222222", "on", "55555555")
cases = [  # (name, runs, texts it must print, texts it must not)
    ("a run with them on against an old log", (OLD, ON), ["same RAM", "trifar on and off",
     "main and sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE"]),
    ("a mixed run against one with them on", (ON, MIXED), ["same RAM", "trifar mixed and on",
     "main and sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE"]),
    ("both rules mixed against one with both on", (HON, MIXHID), ["same sound RAM", "trifar mixed and on, hidden mixed and on",
     "; sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE"]),
    ("other main RAM in the other state", (OFF, BAD), ["DIFFER first at checkpoint 6000"], ["DIVERGENCE"]),
    ("the same state, equal", (OLD, OFF), ["equal on all 2 common frames"], ["same RAM", "DIFFER", "DIVERGENCE"]),
    ("the same state, another CPU hash", (OFF, OTHER), ["DIFFER", "FIRST DIVERGENCE at frame 3000"], ["same RAM"]),
    ("the work of a step not drawn left out in one", (HOFF, HON), ["same sound RAM", "hidden on and off", "other CPU and main RAM",
     "; sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE", "trifar on and"]),
    ("both rules in the other state", (OFF, HON), ["same sound RAM", "trifar on and off, hidden on and off"], ["DIFFER"]),
    ("other sound RAM in the other state", (HOFF, HBAD), ["DIFFER first at checkpoint 6000"], ["DIVERGENCE"]),
    ("the same state of both", (HOFF, ON), ["equal on all 2 common frames"], ["same RAM", "same sound RAM", "DIFFER"]),
]
fails = 0
for name, runs, want, no in cases:
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        hwlog.hashes(runs)
    for ok, what in [(w in out.getvalue(), "no '%s'" % w) for w in want] + [(n not in out.getvalue(), "'%s'" % n) for n in no]:
        if not ok:
            fails += 1
            print("FAIL: %s: %s" % (name, what))
print("hwlog: %d comparisons, %d failed" % (len(cases), fails))
sys.exit(1 if fails else 0)
