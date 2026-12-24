#!/usr/bin/env python3
"""keymix_price_check.py - does the second table of tools/reports/keymix.py tell the truth? It is about work on the second
core and what the main core loses by it. Known prices are planted in the picture times of a run, and the tool has to find
them, again and again with other patterns.

usage: python -I tests/keymix_price_check.py [RUN ...] [--times N] [--from N] [--scenes FILE]

Without RUN (tests/run.sh): an invented run, 8 times. With RUN: folders of hardware-test runs whose own times and sound
waits are then the noise, 200 times; a mixed run (keymix=1) keeps its switches, and only the extra work is planted on it.

Planted: the six kinds of extra work, each 2 ms of the job and with a price of its own for each ms (PRICE), and with a plain
or an invented run also a switch that moves work to the job ("idle 1": 0.88 ms saved, 3.1 ms of job, 1 ms lost beside it).
The loss is in the picture beside the job. One that waits for the test's sound loses less (HIDDEN), as a part of the job runs
beside a core that waits, and its wait becomes shorter by what it loses: that is what the lines "without sound wait" are
for. In every second time those pictures are told from the run without the planted work ("no wait, told", as --plain does),
else the tool has to do with the acts that are almost without waits ("calm acts").

Printed for each figure: what was planted, the mean error over all times (it has to be 0 within its own uncertainty), how
much the errors spread against the range the tool gives, and how often the 95% range held the truth. The last line is about
"copy" against its parts: far for as many KB read, clean for as many KB written.

After that: work whose effect lasts one picture longer, and one that is seen too early, have to be named; so has a loss that
sits in few pictures, and an act that has most of the pictures without a sound wait. Before it, an invented run is written
as a run folder with the columns of keymix=3 and read back, and one of keymix=2 (no switches), each also as a run on the
game's own sound clock, where no picture has the test's wait.
"""
import argparse
import math
import os
import random
import sys
import tempfile
import types

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "reports"))
import keymix  # noqa: E402
import keymix_tool_check as T  # noqa: E402

KINDS = ["math", "near", "far", "write", "clean", "copy"]
PRICE = {"math": 0.0, "near": 0.15, "far": 0.5, "write": 0.35, "clean": 0.6, "copy": 0.4}   # ms lost for each ms of job
GROW = 2.0                          # ms of job for each kind
MOVED, M_SAVES, M_JOB, M_LOSS = "idle 1", 0.88, 3.1, 1.0
HIDDEN = 0.4                        # the part of a loss that a picture with a sound wait does not have
KB = "math 0+0 near 1792+0 far 400+0 write 0+400 clean 0+400 copy 229+416"
NO_ARGS = types.SimpleNamespace(col=None, next=False)


def with_waits(run, seed):
    """Sound waits for an invented run: the last act has almost none, the others mostly long ones."""
    rnd = random.Random(seed)
    run.wait = [0.0 if rnd.random() < (0.97 if a == run.names[-1] else 0.2) else rnd.uniform(0.3, 15.0) for a in run.act]
    return run


def plant(plain, start, seed, switches):
    """The run with the extra work from picture number start on; and what each act's figures should be, in the order of the
    second table: [(this, next, longer, next without wait)] for each act."""
    rnd = random.Random(seed)
    run = T.plant(plain, start)[0] if switches else T.copy_of(plain)
    n = len(run.y)
    run.moves = {MOVED} if switches else set()
    run.kinds = list(enumerate(KINDS, 1))
    run.kb = {"near": (1792, 0), "far": (400, 0), "write": (0, 400), "clean": (0, 400), "copy": (229, 416)}
    run.extra = [keymix.extra_pattern(start + i) for i in range(n)]
    bit = 1 << T.NAMES.index(MOVED) if switches else 0
    loss = [0.0] + [PRICE[k] * GROW for k in KINDS]
    verts = sum(run.vt) / float(n)
    run.job, run.job_extra, run.wait = [None] * n, [0.0] * n, plain.wait[:]
    wander = 0.0
    for i in range(n):
        if run.word[i] & bit:
            run.y[i] -= M_SAVES
        if not i:
            continue
        q, moved = run.extra[i - 1], bool(run.word[i - 1] & bit)
        lost = loss[q] + M_LOSS * moved
        lost -= min(HIDDEN * lost, run.wait[i])
        run.y[i] += lost
        run.wait[i] = max(0.0, run.wait[i] - lost)
        wander = 0.5 * wander + rnd.gauss(0, 0.3)
        run.job_extra[i] = max(0.05, GROW + rnd.gauss(0, 0.05)) if q else 0.0
        run.job[i] = 3.0 + 5.0 * run.vt[i - 1] / verts + wander + run.job_extra[i] + M_JOB * moved
    truth = {}
    for a in run.names:
        w = [plain.wait[i] for i in range(n) if run.act[i] == a and not run.why[i]]
        row = [(M_SAVES, M_LOSS, M_JOB)] if switches else []
        row += [(0.0, PRICE[k] * GROW, GROW) for k in KINDS]
        truth[a] = [(s, -sum(v - min(HIDDEN * v, x) for x in w) / len(w), job, -v) for s, v, job in row]
    return run, truth


def calm_share(run, name):
    """The part of an act's pictures that have no sound wait."""
    w = [run.wait[i] < keymix.NO_WAIT for i in range(len(run.y)) if run.act[i] == name and not run.why[i]]
    return sum(w) / float(len(w))


def folder_check(switches):
    """The reading: a run folder of keymix=3 (or 2) against the run it was written from. True if something is read wrong."""
    base = with_waits(T.invented(8), 8)
    run, truth = plant(base, 0, 8, True)
    if not switches:
        run.rows, run.mask, run.word = [], 0, [0] * len(run.y)
    n = len(run.y)
    run.why = [None] * (n - 1) + ["the end of the run"]
    lost, idle, false = 1200, 1500, 1801                    # a picture without a render job beside it; extra work that was not done; a false kind
    with tempfile.TemporaryDirectory() as folder:
        with open(os.path.join(folder, "log.txt"), "w") as f:
            f.write("sarecomp log\n")
            if switches:
                f.write("keymix: pattern %d mask %X rows%s\n" % (keymix.PATTERN, run.mask, "".join(" %X %s" % (b, k.replace(" ", ".")) for b, k in run.rows)))
                f.write("keymix: done by another core beside the next picture: %s\n" % MOVED.replace(" ", "."))
            f.write("keymix: extra work pattern %d kinds%s\n" % (keymix.EXTRA_PATTERN, "".join(" %d %s" % q for q in run.kinds)))
            f.write("keymix: extra work KB read+written: %s; math 53000 rounds, buffers 2479 KB\n" % KB)
            for i in range(0, n, 900):
                f.write("scene: frame %d gameplay %s\n" % (2 * i + 1, run.act[i]))
                f.write("rjob: frame %d %d.0-%d.0 frames 900 jobs 899 ms/job 8.1 max 12.0 waited 3 ms/frame 0.0 max 1.0\n" % (2 * i + 1700, i, i + 30))
            for k, waited in enumerate((0, 400)):           # after the acts: the menus' jobs, waited for, are none of theirs
                f.write("rjob: frame %d %d.0-%d.0 frames 900 jobs %d ms/job 0.8 max 1.0 waited %d ms/frame 0.0 max 1.0\n" % (2 * n + 900 * k, n, n + 30, waited, waited))
            f.write("sys: run replay 1 stop_at %d limiter 0\nend: frame %d t 90.0 hashes 1/1 bad 0 reason done\n" % (2 * n, 2 * n))
        with open(os.path.join(folder, "frames.csv"), "w") as f:
            f.write("# sarecomp frames v2 build 1234567 2026-01-01T00:00Z tick_hz 268111856 model New3DS run 0007\n")
            f.write("frame,wall,gd,gpuw,syncw,sleep,excl,insns,verts,batches,flags,st_ev,mix,extra,jobf,job_us,extra_us\n")
            for i in range(n):
                total, wait = int(round(run.y[i] * 1000)), int(round(run.wait[i] * 1000))
                kind = run.extra[i] ^ (1 if i == false else 0)
                job = "0,0,0" if i in (0, lost) else "%d,%d,%d" % (2 * i + 1, round(run.job[i] * 1000), 0 if i == idle else round(run.job_extra[i] * 1000))
                # a job that ends late is seen a field later: every seventh here
                here, there = (job, "0,0,0") if i % 7 else ("0,0,0", job)
                f.write("%d,%d,0,%d,%d,0,0,%d,%d,%d,1,^5/r9/R0,%X,%d,%s\n" % (2 * i + 1, total // 2 + wait - wait // 3, 300 if i == 1000 else 4, wait - wait // 3, run.ins[i] // 3,
                                                                          run.vt[i], run.bt[i], run.word[i], kind, here))
                f.write("%d,%d,0,0,%d,0,0,%d,0,0,0,^4/r8,%X,%d,%s\n" % (2 * i + 2, total - total // 2 + wait // 3, wait // 3, run.ins[i] - run.ins[i] // 3,
                                                                     run.word[i], kind, there))
        back = keymix.load(folder)
        clock = []                                          # the same run on the game's own sound clock, and one that fell back
        for line in ("real: the sound side runs by wall time on the worker", "emulated after all: no sound worker thread"):
            with open(os.path.join(folder, "log.txt"), "a") as f:
                f.write("sys: audio_clock %s\n" % line)
            own = keymix.load(folder)
            clock.append(" ".join(keymix.report(own, keymix.analyse(own), 1, NO_ARGS).split()))
    bad = []

    def same(what, ok):
        if not ok:
            bad.append(what)
    same("the times", all(abs(back.y[i] - run.y[i]) < 0.0031 for i in range(n - 1)))
    same("the waits", all(abs(back.wait[i] - run.wait[i]) < 0.0031 for i in range(n)))
    same("the kinds", [q for i, q in enumerate(back.extra) if i != false] == [q for i, q in enumerate(run.extra) if i != false] and back.kinds == run.kinds)
    same("the jobs", all((back.job[i] is None) if i in (0, lost) else abs(back.job[i] - run.job[i]) < 0.001 for i in range(n)))
    why = {n - 1: "the end of the run", lost: keymix.NO_JOB, idle: "extra work that its job did not do"}
    why.update({i + 1: keymix.AFTER for i in (lost, idle)})
    same("the use", run.extra[idle - 1] and run.extra[false] > 1 and [back.why[i] for i in range(1, n)] == [why.get(i) for i in range(1, n)])
    same("the lines", back.kb.get("copy") == (229, 416) and len(back.kb) == 6 and back.jobs == 899 * 3 and back.jobs_waited == 9
         and (not switches or back.moves == {MOVED.replace(" ", ".")}))
    same("the pattern", keymix.check_pattern(back) == 1 and keymix.check_pattern(run) == 0)
    acts = keymix.analyse(back)
    figures = [(keymix.mean([a.beside[k] for a in acts]), sum(truth[a.name][k][1] for a in acts) / len(acts)) for k in range(-len(KINDS), 0)]
    same("the figures", len(acts) == 3 and all((m - t) ** 2 < 16 * v for (m, v), t in figures))
    text = keymix.report(back, acts, 1, NO_ARGS)
    same("the report", "ARE NOT THE PATTERN'S in 1 pictures" in text and "the price: " in text and "1792+0" in text and "wait for 9 of 2697 jobs in these acts" in text
         and "GRAPHICS CHIP in 1 pictures, 0.3 ms" in text
         and max(map(len, text.split("\n"))) <= 140 and ("no switches mixed" in text) == (not switches) and ("sum of these" in text) == switches)
    w = [q for q, r in zip(back.wait, back.why) if not r]
    said = "as in a player's game: the main core waited for it %.2f ms a picture, and every figure counts" % (sum(w) / len(w))
    told = ("Without --plain they are", "No act is without the test's sound wait")
    same("the sound's clock", said in clock[0] and not any(q in clock[0] for q in told) and "as in a player's game" not in clock[1]
         and "as in a player's game" not in text and clock[1] == " ".join(text.split()) and told[0] in clock[1])
    print("a run folder of keymix=%d written and read back: %s" % (3 if switches else 2, "; ".join("WRONG: " + b for b in bad) if bad else "every picture as written"))
    return bool(bad)


def named_check(base, first):
    """Work whose effect lasts a picture longer, or is there before the job ran. True if the report does not say so."""
    bad = []
    for lag, where in ((2, "copy: the picture after the next one is changed too"), (0, "IN THE PICTURE ITSELF, WHERE")):
        run, _ = plant(base or with_waits(T.invented(5000 + first), first), 16 * 4096 * (first + 9), first, True)
        clean = keymix.report(run, keymix.analyse(run), 0, NO_ARGS)
        run.y = [y + 0.6 * (i >= lag and run.extra[i - lag] == 6) for i, y in enumerate(run.y)]
        text = keymix.report(run, keymix.analyse(run), 0, NO_ARGS)
        if where not in text or where in clean:
            bad.append("not named: " + where)
    print("an effect two pictures later, and one in the picture itself: %s" % ("; ".join(bad) or "both named, and nothing without them"))
    return bool(bad)


def few_check(base, first):
    """A loss that sits in few pictures, which are held down, and work that grows with the picture, as the strips' does (the
    pictures without a wait are not the act's mean). True if the tool is wrong about one of them."""
    bad = []
    plain = base or with_waits(T.invented(7000 + first), first)
    run, _ = plant(plain, 16 * 4096 * (first + 11), first, True)
    rnd, n, q = random.Random(first), len(run.y), PRICE["clean"] * GROW
    clean = keymix.report(run, keymix.analyse(run), 0, NO_ARGS)
    run.known_wait = plain.wait[:]
    add = [20 * q * (rnd.random() < 0.05) if i and run.extra[i - 1] == 5 else 0.0 for i in range(n)]
    run.y = [y + a for y, a in zip(run.y, add)]
    acts = keymix.analyse(run)
    text = keymix.report(run, acts, 0, NO_ARGS)
    j = 1 + KINDS.index("clean")
    free, first_fit = keymix.mean([a.free.beside[j] for a in acts]), keymix.mean([a.beside[j] for a in acts])
    more = 0.0                                              # what was put on, the mean of the acts
    for a in acts:
        v = [add[i] for i in range(1, n) if run.act[i] == a.name and not run.why[i] and run.extra[i - 1] == 5]
        more += sum(v) / len(v) / len(acts)
    # (what plant() lost already lies between the two prices of the kind)
    if not (more + q * 0.5 - 4 * math.sqrt(free[1]) < -free[0] < more + q + 4 * math.sqrt(free[1])) or -first_fit[0] > -free[0] - 0.2:
        bad.append("none held down reads %.2f, put on %.2f and up to %.2f before" % (-free[0], more, q))
    if "clean: A PART OF THE LOSS" not in text or "A PART OF THE LOSS" in clean:
        bad.append("a loss in few pictures is not named")
    # the job of MOVED by the picture's vertices, and more of them where nothing waits
    run, _ = plant(plain, 16 * 4096 * (first + 13), first, True)
    run.known_wait = plain.wait[:]
    bit, verts = 1 << T.NAMES.index(MOVED), sum(run.vt) / float(n)
    for i in range(1, n):
        if run.word[i - 1] & bit:
            g = M_JOB * (run.vt[i - 1] / verts * (1.6 if plain.wait[i] < keymix.NO_WAIT else 0.7))
            run.y[i] += 0.35 * g - M_LOSS + min(HIDDEN * M_LOSS, plain.wait[i])     # instead of what plant() took
            run.job[i] += g - M_JOB
    for a in keymix.analyse(run):
        if a.still_beside and a.still < 0.9 * a.used:
            m, v = keymix.price(a.still_beside[0], a.still_longer[0])
            if (m - 0.35) ** 2 > 16 * v:
                bad.append("%s without a wait: %.2f +- %.2f, put in 0.35" % (a.name, m, keymix.pm(v)))
    print("a loss that sits in few pictures, and work that grows with the picture: %s" % ("; ".join(bad) or "both read right"))
    return bool(bad)


def one_act_check(first):
    """The pictures without a sound wait are mostly one act's, and work costs twice as much in the others: the figures over
    these pictures are that act's, and the report has to say whose they are. True if it does not, or does without a reason."""
    bad = []
    clean, twice = KINDS.index("clean"), PRICE["clean"] * GROW
    for how in ("told", "by itself", "alike", "few", "no job"):
        plain = with_waits(T.invented(8000 + first), first)     # nearly all of the last act's pictures, a fifth of the others'
        rnd = random.Random(first)
        if how == "alike":
            plain.wait = [0.0 if rnd.random() < 0.4 else 5.0 for _ in plain.y]
        if how == "few":                                        # as Sky Deck and Speed Highway: a handful of pictures
            plain.wait = [5.0 if a == plain.names[0] and rnd.random() < 0.97 else w for a, w in zip(plain.act, plain.wait)]
        run, _ = plant(plain, 16 * 4096 * (first + 17), first, False)
        if how != "by itself":
            run.known_wait = plain.wait[:]
        if how != "alike":
            run.y = [y + (twice if i and run.extra[i - 1] == clean + 1 and run.act[i] != run.names[-1] else 0.0) for i, y in enumerate(run.y)]
        if how == "no job":                                     # a log without the job's columns: the table has no line by act
            run.job = []
        acts = keymix.analyse(run)
        text = " ".join(keymix.report(run, acts, 0, NO_ARGS).split())
        said = "MOSTLY ONE ACT'S" in text
        calm = [a for a in acts if a.still_beside]
        most = 100.0 * acts[-1].still / sum(a.still for a in calm)
        want = {"told": ["%d of 100 of their pictures are of Beach act 1" % round(most), "wider ranges: Hill act 1, Hill act 2."],
                "by itself": ["100 of 100 of their pictures are of Beach act 1", "Nothing without the wait is known of Hill act 1, Hill act 2."],
                "alike": [],
                "few": ["wider ranges: Hill act 2. Nothing without the wait is known of Hill act 1."],
                "no job": ["does not show in them. To compare acts, let the title's demos run with audio_clock=real"]}[how]
        if said != (how != "alike") or not all(q in text for q in want):
            bad.append("%s: %s" % (how, "not said, or wrong" if want else "said without a reason"))
        if how == "told":                                       # what the reader would be misled by
            m, v = keymix.price(keymix.by_number([a.still_beside[clean] for a in calm], [a.still for a in calm]),
                                keymix.by_number([a.still_longer[clean] for a in calm], [a.still for a in calm]))
            here, there = PRICE["clean"], 2 * PRICE["clean"]
            at = here * most / 100 + there * (1 - most / 100)
            if (m - at) ** 2 > 16 * v or not m < (here + 2 * there) / 3 - 0.1:
                bad.append("the figure of %.2f +- %.2f, planted %.2f in one act and %.2f in the others" % (m, keymix.pm(v), here, there))
            print("a price twice as high in two of three acts: %.2f in the first line, planted %.2f and %.2f, %d of 100 pictures are one act's"
                  % (m, here, there, round(most)))
    print("figures that are mostly one act's: %s" % ("; ".join("WRONG " + b for b in bad) or "the report says whose, and only then"))
    return bool(bad)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("runs", nargs="*")
    ap.add_argument("--times", type=int, default=0)
    ap.add_argument("--from", dest="first", type=int, default=0)
    ap.add_argument("--scenes")
    args = ap.parse_args()
    T.NAMES.extend("idle %d" % (i + 1) for i in range(12 - len(T.NAMES)))
    # the pattern is the one the C side has: the first pictures' kinds, folded (tests/keymix_check.c prints the same)
    h = 2166136261
    for n in range(4096):
        h = (h ^ keymix.extra_pattern(n)) * 16777619 & 0xFFFFFFFF
    print("extra pattern %d fold %08X" % (keymix.EXTRA_PATTERN, h))
    times = args.times or (200 if args.runs else 8)
    failed = 0 if args.runs else folder_check(True) | folder_check(False)
    for path in args.runs or [None]:
        base = keymix.load(path, args.scenes) if path else None
        switches = not (base and base.rows)
        err, held, claimed, count = {}, {}, {}, {}

        def note(key, est, truth):
            if est is None:
                return
            err.setdefault(key, []).append(est[0] - truth)
            held[key] = held.get(key, 0) + ((est[0] - truth) ** 2 <= keymix.Z95 ** 2 * est[1])
            claimed[key] = claimed.get(key, 0.0) + est[1]
        names = [MOVED] * switches + KINDS
        planted, odd = {}, 0
        for t in range(args.first, args.first + times):
            plain = base or with_waits(T.invented(6000 + t), t)
            run, truth = plant(plain, 16 * 4096 * (t + 1) + 37 * t, t, switches)
            told = t & 1
            if told:
                run.known_wait = plain.wait[:]
            acts = keymix.analyse(run)
            calm = [a for a in acts if a.still_beside]
            number = [a.still for a in calm]
            share = [calm_share(plain, a.name) for a in acts]
            if not told:                                    # whole acts, and just those that are almost without waits
                odd += any((s > keymix.CALM) != (a in calm) for a, s in zip(acts, share) if s < 0.9 or s > keymix.CALM)
            f, c, k = (names.index(q) for q in ("far", "clean", "copy"))
            note(("copy", "its parts"), keymix.mean([a.copy for a in acts]), sum(truth[a.name][k][1] - truth[a.name][f][1] * 229 / 400.0
                                                                                 - truth[a.name][c][1] * 416 / 400.0 for a in acts) / len(acts))
            for j, name in enumerate(names):
                want = [truth[a.name][j] for a in acts]
                every = keymix.mean([a.beside[j] for a in acts])
                longer = keymix.mean([a.longer[j] for a in acts])
                lost = sum(q[1] for q in want) / len(acts)
                note((name, "this"), keymix.mean([a.here[j] for a in acts]), want[0][0])
                note((name, "next"), every, lost)
                note((name, "both"), keymix.mean([a.both[j] for a in acts]), want[0][0] + lost)
                note((name, "after that"), keymix.mean([a.later[j] for a in acts]), 0.0)
                note((name, "longer"), longer, want[0][2])
                note((name, "price"), keymix.price(every, longer), -lost / want[0][2])
                planted[name] = -lost / want[0][2], -want[0][3] / want[0][2]
                for a, q in zip(acts, want):
                    note((name, "price, one act"), keymix.price(a.beside[j], a.longer[j]), -q[1] / q[2])
                if calm:
                    count["no wait"] = sum(number)
                    quiet = keymix.by_number([a.still_beside[j] for a in calm], number)
                    here = [-truth[a.name][j][1] / truth[a.name][j][2] * n for a, n in zip(calm, number)]
                    note((name, "no wait, told" if told else "calm acts"), keymix.price(quiet, keymix.by_number([a.longer[j] for a in calm], number)),
                         planted[name][1] if told else sum(here) / sum(number))
                    note((name, "no wait, this"), keymix.by_number([a.still_here[j] for a in calm], number), want[0][0])
        print("%s: %d times, %d acts, %d pictures without the wait; %s" % (path and os.path.basename(os.path.normpath(path)) or "an invented run",
              times, len(acts), count.get("no wait", 0), "with 12 switches" if switches else "on its own switches"))
        looks = ("this", "next", "both", "after that", "longer", "price", "price, one act", "no wait, this", "no wait, told", "calm acts", "its parts")
        print("%-18s" % "" + "".join("%22s" % ("%s %.2f/%.2f" % (n, planted[n][0], planted[n][1])) for n in names))
        for k in looks:
            row, all_looks, all_held = "", 0, 0
            for name in names:
                e = err.get((name, k))
                if not e:
                    row += "%22s" % "-"
                    continue
                m = sum(e) / len(e)
                s = math.sqrt(sum((q - m) ** 2 for q in e) / max(len(e) - 1, 1))
                c = math.sqrt(claimed[name, k] / len(e))
                row += "%22s" % ("%+.4f %.3f %.3f" % (m, s, c))
                all_looks += len(e)
                all_held += held[name, k]
                if abs(m) > 3.5 * max(s, c) / math.sqrt(len(e)):    # (the spread of a few errors is a poor guess)
                    failed = 1
                    row += "!"
            if not all_looks:
                continue
            p = 100.0 * all_held / all_looks
            lo, hi = (92.0, 98.0) if all_looks >= 500 else (92.0 - 330.0 * math.sqrt(0.0475 / all_looks), 100.0)     # few looks say little
            failed |= not lo <= p <= hi
            print("%-18s%s | held %.1f of 100 (%d)%s" % (k, row, p, all_looks, "" if lo <= p <= hi else "  WRONG"))
        if odd:
            failed = 1
            print("the acts taken for calm are WRONG in %d of the times without a plain run" % odd)
        failed |= named_check(base if switches else None, args.first)
        failed |= few_check(base if switches else None, args.first)
    if not args.runs:
        failed |= one_act_check(args.first)
    print("each cell: the mean error, the errors' spread, the spread the tool claims; ! a mean error that is not 0")
    print("keymix_price: %s" % ("FAIL" if failed else "the planted prices are found, with and without the sound wait, and the ranges hold the truth as they say"))
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
