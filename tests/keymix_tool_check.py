#!/usr/bin/env python3
"""keymix_tool_check.py - does tools/reports/keymix.py tell the truth? Known savings are planted in the picture times of
a run and the tool has to find them, again and again with other patterns.

usage: python -I tests/keymix_tool_check.py [RUN ...] [--times N] [--from N] [--scenes FILE] [--switches N]

Without RUN (tests/run.sh): an invented run, with noise that wanders from picture to picture as a real one's does, 12
times. With RUN: folders of plain hardware-test runs (keymix=0), whose own times are then the noise, 200 times; --scenes
says where their acts are (a scene map, as for keymix.py); --from takes other patterns, those of the N-th time and later.
The planted switches, and idle ones up to N (default 12):

  steady      saves the same in every picture                    small    a tenth of that
  slower      costs time                                         nothing  does nothing
  scenery     saves by the picture's instructions                after    saves here, costs in the picture after
  pair a, b   each saves, both together less than the two        counts   fewer instructions, and time with them

Printed for each: the planted value, the mean error over all times (it has to be 0 within its own uncertainty), how much
the errors spread against the range the tool gives, and how often the 95% range held the truth. Exit code 1 when a mean
error is not 0 or a range is wrong; with an invented run the limits are wide, because 12 times say little.

After that, the pictures the tool holds down as outliers. A switch saves 12 ms in 2 of 100 pictures (in every second run it
takes a peak away, in the others it makes a picture shorter), beside a few hiccups of the console. The first figure misses
such a saving, so the switch has to be named and the figure with none held down has to be right; no other switch may be
named, and none in the same run with hiccups alone. Then a switch saves a quarter of the instructions in few pictures. With
an invented run also: another run's times (--plain) have to make the ranges smaller and leave them true; and with a row
"whole", whose functions call the natives of other rows whatever those say, the report has to say what each of the others
saves by itself.

Before that, an invented run is written as a run folder (frames.csv and log.txt as the hardware test writes them) and
read back: every picture's time, switches, act and use have to be the ones written, one false word has to be found, and
where a STARTRENDER's stamp was lost the pictures on both sides of it are not used.
"""
import argparse
import math
import os
import random
import sys
import tempfile
import types

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "reports"))
import keymix  # noqa: E402

NAMES = ["steady", "small", "slower", "nothing", "scenery", "after", "pair a", "pair b", "counts"]
OWN = {"steady": 0.30, "small": 0.03, "slower": -0.12, "scenery": 0.25, "after": 0.15, "pair a": 0.20, "pair b": 0.20,
       "counts": 1.20}
AFTER = {"after": -0.10}
TOGETHER = -0.15                    # what "pair a" and "pair b" lose when both are on
FEWER = 0.08                        # the share of instructions "counts" takes away
RARE, SHARE = 12.0, 0.02            # ms, and in how many of the pictures


def plant(plain, start):
    """The plain run with the pattern from picture number start on, and what the tool should say."""
    run = keymix.Run()
    run.__dict__.update({k: v[:] if isinstance(v, list) else v for k, v in plain.__dict__.items()})
    n = len(run.y)
    run.rows = [(1 << i, name) for i, name in enumerate(NAMES)]
    run.mask = (1 << len(NAMES)) - 1
    run.counts = {"counts"}
    run.word = [keymix.keymix_pattern(start + i) & run.mask for i in range(n)]
    level = {}
    for name in run.names:
        v = [run.ins[i] for i in range(n) if run.act[i] == name]
        level[name] = sum(v) / len(v)
    bit = {name: 1 << i for i, name in enumerate(NAMES)}

    def scene(i):
        return run.ins[i] / level[run.act[i]] if run.act[i] in level else 1.0
    size = [scene(i) for i in range(n)]
    for i in range(n):
        w, before = run.word[i], run.word[i - 1] if i else 0
        save = sum(v * (size[i] if name in ("scenery", "counts") else 1.0) for name, v in OWN.items() if w & bit[name])
        save += sum(v for name, v in AFTER.items() if before & bit[name])
        if w & bit["pair a"] and w & bit["pair b"]:
            save += TOGETHER
        run.y[i] -= save
        if w & bit["counts"]:
            run.ins[i] = int(run.ins[i] * (1.0 - FEWER))
    truth = {}
    for name in run.names:
        ok = [i for i in range(n) if run.act[i] == name and not run.why[i] and run.word[i] not in (0, run.mask)]
        m = sum(size[i] for i in ok) / len(ok)
        truth[name] = [OWN.get(k, 0.0) * (m if k in ("scenery", "counts") else 1.0)
                       + (TOGETHER / 2 if k.startswith("pair") else 0.0) for k in NAMES]
    return run, truth


def invented(seed):
    """A run of three acts whose times wander, with a few loads in it."""
    rnd = random.Random(seed)
    run = keymix.Run()
    run.build = run.model = "invented"
    run.names = ["Hill act 1", "Hill act 2", "Beach act 1"]
    slow = [0.0] * 3
    for a, name in enumerate(run.names):
        load, wander = 7.0e6 + 1.5e6 * a, 0.0
        for i in range(900):
            load += rnd.gauss(0, 6e4) + (rnd.gauss(0, 1.5e6) if rnd.random() < 0.01 else 0.0)
            load = min(max(load, 3e6), 1.2e7)
            wander = 0.6 * wander + rnd.gauss(0, 0.45)
            slow = [wander] + slow[:2]
            hitch = rnd.random() < 0.006
            verts = 2.4 * load / 1e3 + rnd.gauss(0, 200)
            k = len(run.y)
            run.first.append(2 * k + 1)
            run.last.append(2 * k + 2)
            run.y.append(load / 2e5 + verts / 6e3 + wander + 0.3 * slow[1] + rnd.gauss(0, 0.3) * load / 7e6
                         + (rnd.uniform(5, 40) if hitch else 0.0))
            run.ins.append(int(load))
            run.vt.append(int(verts))
            run.bt.append(int(verts / 110))
            run.word.append(0)
            run.wait.append(0.0)
            run.act.append(name)
            run.why.append("a disc read" if hitch else keymix.AFTER if run.why and run.why[-1] == "a disc read" else None)
    run.why[-1] = "the end of the run"
    run.fields = 2 * len(run.y)
    return run


def copy_of(run):
    new = keymix.Run()
    new.__dict__.update({k: v[:] if isinstance(v, list) else v for k, v in run.__dict__.items()})
    return new


def rare_check(base, times, first):
    """Pictures held down as outliers: a switch's own, and hiccups. True if the tool is wrong about them."""
    odd = NAMES.index("nothing")
    named = blamed = looks = text = 0
    est = {"held down": [], "none held": []}
    for t in range(first, first + times):
        rnd = random.Random(50 + t)
        plain = copy_of(base or invented(2000 + t))
        use = [i for i in range(len(plain.y)) if plain.act[i] in plain.names and not plain.why[i]]
        for i in rnd.sample(use, 6 + len(use) // 1000):
            plain.y[i] += rnd.uniform(20, 90)
        run, _ = plant(plain, 16 * 4096 * (t + 3) + 41 * t)
        blamed += len(keymix.own_work(run, keymix.analyse(run)))
        rare = [rnd.random() < SHARE for _ in run.y]
        for i, w in enumerate(run.word):                    # without the switch a peak, or with it a short picture
            if rare[i]:
                run.y[i] += RARE * ((t & 1) - bool(w & 1 << odd))
        acts = keymix.analyse(run)
        own = keymix.own_work(run, acts)
        named += any(q[:2] == (odd, 0) for q in own)
        blamed += len([q for q in own if q[:2] != (odd, 0)])
        looks += 4 * len(NAMES) - 1
        share = [[rare[i] for i in use if run.act[i] == a.name] for a in acts]
        truth = RARE * sum(sum(v) / len(v) for v in share) / len(acts)
        for k, v in (("held down", [a.saved[odd] for a in acts]), ("none held", [a.free.saved[odd] for a in acts])):
            m, var = keymix.mean(v)
            est[k].append((m - truth, (m - truth) ** 2 <= keymix.Z95 ** 2 * var))
        if own and not text:
            text = keymix.report(run, acts, 0, types.SimpleNamespace(col=None, next=False))
    err = {k: sum(q[0] for q in v) / times for k, v in est.items()}
    true = {k: 100.0 * sum(q[1] for q in v) / times for k, v in est.items()}
    print("%g ms in %g of 100 pictures, and hiccups: held down it reads %+.3f and the range held in %.0f of 100, with none held"
          " %+.3f and %.0f; named in %.0f of 100; %d of %d other looks named" % (RARE, 100 * SHARE, err["held down"], true["held down"],
                                                                                err["none held"], true["none held"], 100.0 * named / times, blamed, looks))
    spread = math.sqrt(sum((q[0] - err["none held"]) ** 2 for q in est["none held"]) / max(times - 1, 1))
    bad = []
    if err["held down"] > -0.03:
        bad.append("the first figure should miss it: this check does not reach what it is for")
    if abs(err["none held"]) > 3.3 * spread / math.sqrt(times) or not (90 if times >= 100 else 75) <= true["none held"]:
        bad.append("the figure with none held is wrong")
    if named < 0.9 * times or blamed > 3 + 0.01 * looks:
        bad.append("the wrong switch is named, or none")
    if not text or "none held" not in text or "nothing: HELD-DOWN PICTURES ARE ITS WORK" not in text or max(map(len, text.split("\n"))) > 140:
        bad.append("the report does not say so")
    for b in bad:
        print("  ^ " + b)
    return bool(bad)


def count_check(base, times, first):
    """Instructions that are saved in few pictures, and time with them: a count is no hiccup. True if it reads wrong."""
    k = NAMES.index("counts")
    err = []
    for t in range(first, first + times):
        rnd = random.Random(70 + t)
        plain = base or invented(4000 + t)
        run, truth = plant(plain, 16 * 4096 * (t + 7) + 47 * t)
        more = {a: [0.0, 0] for a in run.names}
        for i, a in enumerate(run.act):
            if a not in more:
                continue
            less = plain.ins[i] // 4 if rnd.random() < SHARE else 0
            if not run.why[i]:
                more[a][0] += less / 2e5
                more[a][1] += 1
            if run.word[i] & 1 << k:
                run.ins[i] -= less
                run.y[i] -= less / 2e5
        acts = keymix.analyse(run)
        m, var = keymix.mean([a.saved[k] for a in acts])
        m -= sum(truth[a.name][k] + more[a.name][0] / more[a.name][1] for a in acts) / len(acts)
        err.append((m, m * m <= keymix.Z95 ** 2 * var))
    e = sum(q[0] for q in err) / times
    s = math.sqrt(sum((q[0] - e) ** 2 for q in err) / max(times - 1, 1))
    true = 100.0 * sum(q[1] for q in err) / times
    print("a quarter of the instructions in %g of 100 pictures: error %+.3f, the range held in %.0f of 100" % (100 * SHARE, e, true))
    return abs(e) > 3.3 * s / math.sqrt(times) or true < (90 if times >= 100 else 75)


def plain_check(times):
    """--plain: another run of the same pictures, with a noise of its own. True if it does not help or makes a range false."""
    held = looks = 0
    var = [0.0, 0.0]
    for t in range(times):
        rnd = random.Random(90 + t)
        src = invented(3000 + t)
        other = copy_of(src)
        other.y = [y + rnd.gauss(0, 0.35) for y in src.y]
        run, truth = plant(src, 16 * 4096 * (t + 5) + 43 * t)
        for j in (0, 1):
            if j:
                keymix.add_plain(run, [other])
            acts = keymix.analyse(run)
            for i in range(len(NAMES)):
                m, v = keymix.mean([a.saved[i] for a in acts])
                var[j] += v
                if j:
                    looks += 1
                    held += (m - sum(truth[a.name][i] for a in acts) / len(acts)) ** 2 <= keymix.Z95 ** 2 * v
    print("--plain: ranges %.2f of what they are without; they held the truth in %.1f of 100 (%d looks)"
          % (math.sqrt(var[1] / var[0]), 100.0 * held / looks, looks))
    bad = var[1] > 0.8 * var[0] or not 88.0 <= 100.0 * held / looks <= 99.9
    try:
        other.first = [f + 1 for f in other.first]
        keymix.add_plain(run, [other])
        bad = print("  ^ a run with other pictures was taken") or True
    except SystemExit:
        pass
    return bad


def whole_check(times):
    """A row "whole" that answers for others: half of what they save is saved when they are off and it is on. True if the report
    does not say what each saves by itself."""
    names = ["whole", "onepass.2", "routines.256", "routines.512", "njclip.2", "njdraw.1"]
    own, called = {"onepass.2": 2.0, "routines.256": 0.8, "routines.512": 0.8, "njclip.2": 0.5, "njdraw.1": 0.0}, names[1:4]
    truth = {"the line whole": 1.9, **own}                  # "whole" itself saves 1.0
    err, held = {k: [] for k in truth}, 0
    bad = False
    for t in range(times):
        run = copy_of(invented(5000 + t))
        run.rows = [(1 << i, name) for i, name in enumerate(names)]
        run.mask = (1 << len(names)) - 1
        run.word = [keymix.keymix_pattern(16 * 4096 * (t + 9) + 53 * t + i) & run.mask for i in range(len(run.y))]
        for i, w in enumerate(run.word):
            on = {name for b, name in run.rows if w & b}
            run.y[i] -= ("whole" in on) + sum(v if k in on else v / 2 if "whole" in on and k in called else 0 for k, v in own.items())
        acts = keymix.analyse(run)
        for k, (m, v) in zip(truth, [keymix.mean([a.saved[0] for a in acts])] + list(map(keymix.mean, zip(*[a.alone for a in acts])))):
            err[k].append(m - truth[k])
            held += (m - truth[k]) ** 2 <= keymix.Z95 ** 2 * v
    text = keymix.report(run, acts, 0, types.SimpleNamespace(col=None, next=False))
    looks = sum(map(len, err.values()))
    print("whole functions that call other rows' natives: %s; the ranges held the truth in %d of %d looks" % (
          ", ".join("%s %.2f (planted %g)" % (k, truth[k] + sum(v) / times, truth[k]) for k, v in err.items()), held, looks))
    for k, v in err.items():
        m = sum(v) / times
        if abs(m) > 3.3 * math.sqrt(sum((q - m) ** 2 for q in v) / max(times - 1, 1) / times):
            bad = print("  ^ %s is wrong" % k) or True
    said = '\nWith "whole" off the others save ' in text and "\nwhole: a native that a whole function calls " in text
    if held < 0.85 * looks or not said or max(map(len, text.split("\n"))) > 140:
        bad = print("  ^ the ranges are wrong, or the report does not say it") or True
    return bad


def folder_check():
    """The reading: a run folder against the run it was written from."""
    run, _ = plant(invented(7), 0)
    n = len(run.y)
    flags = {None: 0, keymix.AFTER: 0, "a disc read": 0, "the end of the run": 0}
    acts, lost = [None] * n, 1700                           # picture 1700 has no R stamp
    with tempfile.TemporaryDirectory() as folder:
        with open(os.path.join(folder, "log.txt"), "w") as f:
            f.write("sarecomp log\nkeymix: pattern %d mask %X rows%s\n"
                    % (keymix.PATTERN, run.mask, "".join(" %X %s" % (b, k.replace(" ", ".")) for b, k in run.rows)))
            f.write("keymix: left out: other.1 (off at the start)\nkeymix: other instruction counts: counts\n")
            f.write("scene: frame 1 loading Hill act 1: level load\n")
            for i in range(n):              # the first 20 pictures of an act load, the last 20 are its end
                k = i % 900
                acts[i] = run.act[i] if 20 <= k < 880 else None
                if k == 20:
                    f.write("scene: frame %d gameplay %s\n" % (2 * i + 1, run.act[i]))
                if k == 880:
                    f.write("scene: frame %d menu %s: results\n" % (2 * i + 1, run.act[i]))
            f.write("sys: run replay 1 stop_at %d limiter 0\nperf: frame %d\n" % (2 * n, 2 * n))
            f.write("end: frame %d t 90.0 hashes 1/1 bad 0 reason done\n" % (2 * n))
        ahead = [40 + 13 * (i % 5) for i in range(n + 1)]   # us of a field before its STARTRENDER
        with open(os.path.join(folder, "frames.csv"), "w") as f:
            f.write("# sarecomp frames v2 build 1234567 2026-01-01T00:00Z tick_hz 268111856 model New3DS run 0007\n")
            f.write("frame,wall,gd,syncw,sleep,excl,insns,verts,batches,flags,st_ev,mix\n")
            for i in range(n):
                disc = 30000 if run.why[i] == "a disc read" else 0
                total = int(round(run.y[i] * 1000))
                second = total // 5
                first = total - second - (ahead[i + 1] if i + 1 < n else 0) + ahead[i]
                f.write("%d,%d,%d,900,%d,250,%d,%d,%d,%X,^5/r9%s/T%d/$%d,%X\n"
                        % (2 * i + 1, first + disc + 900 + 70 + 250, disc, 70, run.ins[i] // 3, run.vt[i], run.bt[i], 1 | 1 << 16,
                           "/R%d" % ahead[i] if i != lost else "", ahead[i] + 300, first, run.word[i] ^ (0x10 if i == 1500 else 0)))
                f.write("%d,%d,0,0,0,0,%d,0,0,0,^4/r8/$%d,%X\n"
                        % (2 * i + 2, second, run.ins[i] - run.ins[i] // 3, second, run.word[i] ^ (0x10 if i == 1500 else 0)))
        back = keymix.load(folder)
    bad = []

    def same(what, ok):
        if not ok:
            bad.append(what)
    same("the pictures", len(back.y) == n and back.first == run.first and back.fields == 2 * n)
    same("the times", all(abs(back.y[i] - run.y[i]) < 0.0031 for i in range(n - 1) if i not in (lost - 1, lost)))
    same("the counts", back.ins == run.ins and back.vt == run.vt and back.bt == run.bt)
    same("the acts", back.act == acts and back.names == run.names)
    same("the use", [w is None for w in back.why] == [w is None and i not in (lost - 1, lost, lost + 1)
                                                      for i, w in enumerate(run.why)])
    same("the lines", back.rows == [(b, k.replace(" ", ".")) for b, k in run.rows] and back.mask == run.mask
         and back.counts == {"counts"} and len(back.left) == 1 and (back.build, back.run) == ("1234567 2026-01-01T00:00Z", "0007"))
    same("the pattern", keymix.check_pattern(back) == 1 and keymix.check_pattern(run) == 0)
    text = keymix.report(back, keymix.analyse(back), 1, types.SimpleNamespace(col=None, next=True))
    same("the report", "IS NOT THE PATTERN'S in 1 pictures" in text and "mean of 3 acts" in text and "other.1" in text
         and all(k.replace(" ", ".") in text for k in NAMES) and max(map(len, text.split("\n"))) <= 140 and "whole function" not in text)
    same("a whole run's end", back.end == "done" and back.stop_at == 2 * n and "DID NOT REACH" not in text)
    back.end, back.stop_at = None, 9999                     # its log stops in the middle of an act
    back.act[-1] = back.names[-1]
    text = keymix.report(back, keymix.analyse(back), 0, types.SimpleNamespace(col=None, next=False)).replace("\n", " ")
    same("a run cut short", "its last field is %d of 9999. %s was cut short" % (2 * n, back.names[-1]) in text)
    print("a run folder written and read back: %s" % ("; ".join("WRONG: " + b for b in bad) if bad else "every picture as written"))
    return bool(bad)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("runs", nargs="*")
    ap.add_argument("--times", type=int, default=0)
    ap.add_argument("--from", dest="first", type=int, default=0)
    ap.add_argument("--scenes")
    ap.add_argument("--switches", type=int, default=12)
    args = ap.parse_args()
    NAMES.extend("idle %d" % (i + 1) for i in range(args.switches - len(NAMES)))
    # the pattern is the one the C side has: the first pictures' words, folded (tests/keymix_check.c prints the same)
    h = 2166136261
    for n in range(4096):
        h = (h ^ keymix.keymix_pattern(n)) * 16777619 & 0xFFFFFFFF
    print("pattern %d fold %08X" % (keymix.PATTERN, h))
    times = args.times or (200 if args.runs else 12)
    failed = 0 if args.runs else folder_check() | plain_check(times) | whole_check(times)
    for path in args.runs or [None]:
        base = keymix.load(path, args.scenes) if path else None
        if base and base.rows:
            sys.exit("%s is a mixed run already: plant in a plain one" % path)
        err, held, spread, claimed = {}, {}, {}, {}

        def note(key, est, var, truth):
            err.setdefault(key, []).append(est - truth)
            held[key] = held.get(key, 0) + ((est - truth) ** 2 <= keymix.Z95 ** 2 * var)
            claimed[key] = claimed.get(key, 0.0) + var
        for t in range(args.first, args.first + times):
            run, truth = plant(base or invented(1000 + t), 16 * 4096 * (t + 1) + 37 * t)
            acts = keymix.analyse(run)
            for i, name in enumerate(NAMES):
                for a in acts:
                    note((name, "act"), a.saved[i][0], a.saved[i][1], truth[a.name][i])
                note((name, "mean"), *keymix.mean([a.saved[i] for a in acts]),
                     sum(truth[a.name][i] for a in acts) / len(acts))
                note((name, "after"), *keymix.mean([a.next[i] for a in acts]), AFTER.get(name, 0.0))
            total = sum(sum(truth[a.name]) for a in acts) / len(acts)
            note(("sum", "mean"), *keymix.mean([a.parts for a in acts]), total)
            note(("all", "mean"), *keymix.mean([a.whole for a in acts]), total)
            note(("pairs", "mean"), *keymix.mean([a.pairs for a in acts]), TOGETHER)
            key = NAMES.index("pair a"), NAMES.index("pair b")
            note(("pair a+b", "mean"), *keymix.mean([a.pair[key] for a in acts]), TOGETHER)
        n_acts = len(base.names if base else invented(0).names)
        print("%s: %d times, %d acts" % (path and os.path.basename(os.path.normpath(path)) or "an invented run", times, n_acts))
        print("%-10s %8s | %-30s | %-30s | %-30s" % ("", "", "own picture, mean of the acts", "own picture, one act", "the picture after, mean"))
        print("%-10s %8s |%s" % ("", "planted", "|".join(" %9s %6s %6s %6s " % ("error", "spread", "claims", "held") for _ in range(3))))

        def cell(key):
            e = err[key]
            m = sum(e) / len(e)
            s = math.sqrt(sum((q - m) ** 2 for q in e) / max(len(e) - 1, 1))
            c = math.sqrt(claimed[key] / len(e))
            return m, s, c, 100.0 * held[key] / len(e), len(e)

        def text(key):
            return " %+9.4f %6.4f %6.4f %5.1f%% " % cell(key)[:4] if key in err else " " * 32
        for name in NAMES + ["sum", "all", "pairs", "pair a+b"]:
            planted = OWN.get(name, 0.0) + (TOGETHER / 2 if name in ("pair a", "pair b") else 0.0) if name in NAMES else 0.0
            print("%-10s %8s |%s" % (name, "%.3f" % planted if name in NAMES else "", "|".join(text((name, k)) for k in ("mean", "act", "after"))))
            for k in ("mean", "after"):
                if (name, k) not in err:
                    continue
                m, s, c, p, cnt = cell((name, k))
                if abs(m) > 3.3 * s / math.sqrt(cnt):       # one of about 30 looks passes 3.3 by chance in 3 of 100 runs
                    failed = 1
                    print("  ^ %s, %s: the mean error is not 0" % (name, k))
        for k, lab in (("mean", "own picture, mean of the acts"), ("act", "own picture, one act"), ("after", "the picture after")):
            keys = [(q, k) for q in NAMES]
            total = sum(len(err[q]) for q in keys)
            p = 100.0 * sum(held[q] for q in keys) / total
            lo, hi = (92.0, 98.0) if times >= 100 else (88.0, 99.9)
            good = lo <= p <= hi
            failed |= not good
            print("%s: the 95%% range held the truth in %.1f of 100 (%d looks)%s" % (lab, p, total, "" if good else "  WRONG"))
        failed |= rare_check(base, times, args.first) | count_check(base, times, args.first)
    print("keymix_tool: %s" % ("FAIL" if failed else "the planted savings are found, also a rare large one, and the ranges hold the truth as they say"))
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
