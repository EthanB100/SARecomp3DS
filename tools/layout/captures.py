#!/usr/bin/env python3
"""tools/layout/captures.py - pictures of the game for the counts of the code layout (docs/design/code-order.md).

usage: python -I tools/layout/captures.py --exe RUNNER --out DIR [--jobs 2] [--only NAME,...] [--chains FILE | --no-chains]
                                          [--no-outside] [--replay NAME=LOG[,FIELDS]]... [--replays FILE] [--every N]

A capture is the state of the machine (16.8 MB) where the game begins to compute one picture (SA_CAPTURE,
source/platform/host/capture.c); tools/layout/armsim runs the finished 3DS program from there and counts. Three sources:

  chains    the warp bot's (tools/recomp/chains.txt): every stage, fight, town and sub-game of all six characters; no
            recording needed. After each capture the bot goes on beside another object of the level
  outside   the bot in a few places, by the interpreter: after one picture each also what runs beside it, a file for every
            interrupt and for every call of the main loop (the music server, the pads, the chip's start) until the next picture
  replays   replay logs of your own play (docs/LOGS.md), one picture every N fields (1500); FILE: one NAME=LOG[,FIELDS] a line

RUNNER is the fast PC runner (tools/run_host.sh --exe). A source whose DIR/NAME.done is there is not run again. The
captures are the game's memory: they stay in build/ or a scratch folder and are never committed. They do not depend on the
3DS build: one set serves until the game's own state would look different (a new set needs a few minutes).
Standard library only."""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import localenv  # noqa: E402

BASE = {"SA_RTC_BASE": "2400000000", "SA_NO_RENDER": "1", "SA_FAST": "1", "SA_TA_DEFER": "1"}
# fields between two captures, by the chain's window: stages and fights 3000, sub-games 1500, towns 800
EVERY = ((2500, 700), (1200, 600), (0, 380))


# a stage with a light and one with a heavy step, a fight, two towns, a sub-game; one picture each
OUTSIDE = ("outside", 1000000, {"SA_WARP": "0:6,2;4,2;15,0;26,1;33,0;35,0", "SA_BOT_SEED": "1", "SA_BOT_FRAMES": "700", "SA_BOT_LIVES": "1",
                                "SA_VMU": "fresh", "SA_CAPTURE_EVERY": "600", "SA_CAPTURE_TOUR": "1", "SA_CAPTURE_OUTSIDE": "1", "SA_NO_RECOMP": "1"})


def chains(path):
    for line in open(path, encoding="utf-8"):
        line = line.strip()
        if line and not line.startswith("#"):
            name, char, targets, seed, frames = line.split("|")
            every = next(e for w, e in EVERY if int(frames) >= w)
            yield name, 1000000, {"SA_WARP": "%s:%s" % (char, targets), "SA_BOT_SEED": seed, "SA_BOT_FRAMES": frames,
                                  "SA_BOT_LIVES": "1", "SA_VMU": "fresh", "SA_CAPTURE_EVERY": str(every), "SA_CAPTURE_TOUR": "1"}


def replay(spec, every):
    name, log = spec.split("=", 1)
    fields = 0
    if "," in log:
        log, fields = log.rsplit(",", 1)
    head = open(log, encoding="latin-1").read(4000)
    if not int(fields):
        ends = [x for x in open(log, encoding="latin-1") if x.startswith("end: frame ")]
        if not ends:
            sys.exit("captures: %s: no \"end: frame\" line: give the fields (NAME=LOG,FIELDS)" % log)
        fields = ends[-1].split()[2]
    e = {"SA_REPLAY": os.path.abspath(log), "SA_SKIP": "1", "SA_TRIFAR": "1", "SA_CAPTURE_EVERY": str(every)}
    if "\nvmu: a1 none" not in head:
        e["SA_VMU"] = "fresh"
    return name, int(fields), e


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0], formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--content")
    ap.add_argument("--gdi")
    ap.add_argument("--chains", default=os.path.join(os.path.dirname(HERE), "recomp", "chains.txt"))
    ap.add_argument("--no-chains", action="store_true")
    ap.add_argument("--no-outside", action="store_true")
    ap.add_argument("--replay", action="append", default=[])
    ap.add_argument("--replays")
    ap.add_argument("--every", type=int, default=1500)
    ap.add_argument("--only")
    ap.add_argument("--jobs", type=int, default=2)
    a = ap.parse_args()
    localenv.load()
    content, gdi = localenv.content_dir(a.content), a.gdi or os.environ.get("SA_GDI")
    if not gdi:
        sys.exit("captures: no disc: set SA_GDI (tools/local.env or the environment) or pass --gdi")
    jobs = ([] if a.no_chains else list(chains(a.chains))) + ([] if a.no_outside else [OUTSIDE])
    if a.replays:
        a.replay += [x.strip() for x in open(a.replays, encoding="utf-8") if x.strip() and x[0] != "#"]
    jobs += [replay(r, a.every) for r in a.replay]
    if a.only:
        jobs = [j for j in jobs if j[0] in a.only.split(",")]
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    todo, lock, bad = [j for j in jobs if not os.path.exists("%s/%s.done" % (out, j[0]))], threading.Lock(), []

    def work():
        while True:
            with lock:
                if not todo:
                    return
                name, fields, e = todo.pop(0)
            d = "%s/run_%s" % (out, name)
            os.makedirs(d + "/build/host", exist_ok=True)
            for f in glob.glob("%s/%s_*.cap" % (glob.escape(out), name)):
                os.remove(f)
            env = {k: v for k, v in os.environ.items() if not k.startswith("SA_")}
            env.update(BASE, **e)
            env["SA_CAPTURE"] = "%s/%s_" % (out, name)
            t = time.time()
            with open(d + "/log.txt", "wb") as lo:
                rc = subprocess.call([os.path.abspath(a.exe), content, gdi, str(fields)], cwd=d, env=env, stdout=lo, stderr=lo)
            log = open(d + "/log.txt", encoding="latin-1").read()
            n = len(glob.glob("%s/%s_*.cap" % (glob.escape(out), name)))
            ok = rc == 0 and n > 0 and ("SA_REPLAY" not in e or "replay: OK" in log)
            with lock:
                print("%-24s %3d captures, %4.0f s%s" % (name, n, time.time() - t, "" if ok else "  FAILED (exit %d): %s/log.txt" % (rc, d)), flush=True)
                if not ok:
                    bad.append(name)
            if ok:
                keep = [x for x in log.split("\n") if x.startswith(("capture:", "warpbot: summary", "replay: OK"))]
                open("%s/%s.done" % (out, name), "w", encoding="latin-1", newline="\n").write("\n".join(keep) + "\n")
                shutil.rmtree(d, ignore_errors=True)

    ts = [threading.Thread(target=work) for _ in range(max(1, a.jobs))]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    n = glob.glob(glob.escape(out) + "/*.cap")
    print("%d captures in %s, %.1f GB%s" % (len(n), a.out, sum(os.path.getsize(f) for f in n) / 1e9, "; FAILED: " + " ".join(bad) if bad else ""))
    sys.exit(1 if bad else 0)


main()
