#!/usr/bin/env python3
"""keymix.py - what each speed switch saves, from one run of the hardware test with keymix=1 (or 3), and what a millisecond of
work on the second core costs the main core, with keymix=2 (or 3).

usage: python -I tools/reports/keymix.py RUN [options]

RUN is a run folder of the hardware test (frames.csv and log.txt) or its frames.csv. With keymix=1 every switch of the
mixer's table (source/core/keymix.h) was on or off anew for each picture, by a fixed pattern; both ways give the same
game, so the pictures differ in nothing but their time.

options:
  --scenes FILE   where the acts are, for a log without "scene:" lines: a scene map of the PC runner ("start end
                  category name" lines) or a log with such lines
  --act-min N     an act counts from N pictures of play on (default 300)
  --col NAME      another column of frames.csv instead of the main core's time, summed over a picture's fields (us):
                  prs (the present), wrk (the sound worker), gpu_us (the GPU's time; it is logged a picture later) ...
  --next          one more table: what a switch does to the picture after, by act
  --plain RUN     a run of the same recording without keymix (also of an older build; may be given several times): its
                  times say how long each picture takes anyway. With one such run the ranges are about a tenth smaller,
                  with three a fifth (trifar's: a quarter and a third)
  --wait MS       a picture is one without the test's sound wait when that was shorter than this (default 0.5)

The time of a picture: the fields from its STARTRENDER (R in the column st_ev) to the next one's, each field's wall
less the sound wait (syncw), the limiter's sleep, disc reads (gd) and the log, hash and screenshot time (excl).

The estimate, act by act: a straight regression of the picture times on the switches of the picture and of the picture
before, on what the log knows of a picture anyway (guest instructions, and the vertices and batches of this picture and
of the next), and on two marks for "every switch on" and "every switch off". Neighbours are alike, so each picture is
compared with what the four before it say (an autoregression of order 4, fitted with the rest). The ranges are 95% ranges
and do not assume that all pictures are equally noisy.

Pictures more than six standard deviations off are held down: a hiccup of the console is no switch's work and would only
make the ranges wider. But a switch that saves much in few pictures looks the same, and holding it down makes its saving
too small. So when any picture was held down, everything is fitted once more with none held down and both are printed. The
second range holds in either case. A switch that was on (or off) in far more of the held-down pictures than chance allows
is named: read its second figure.

The row "whole" (whole functions of the game in one piece) answers for others: a native that such a function calls answers
whatever its own row says. So with "whole" on those rows switch the calls from blocks only, and the line "whole" holds a
part of what they save. Under the table stands what each row saves in the pictures with "whole" off. What "whole" saves in
the game as it ships is not read from a mixed run: for one on a console four ways to fit it gave 2.8 to 4.0 ms, and plain
runs 2.3.

The second table is about work that the render job on the second core does beside the next picture: a switch that moves
work there (stripjob), and with keymix=2 or 3 the kinds of extra work (source/core/extrawork.h). Its columns are these, its
lines
  - how much longer the job became by it (fitted like the times), and how many KB the extra work reads and writes
  - what the main core gained or lost in the picture itself, in the next one (beside the job), in the one after that, and
    in the first two together. For the extra work the first is 0 by the way the run is made: it says what chance does
  - the same only over pictures without the test's sound wait. The hardware test makes its sound step by step with the
    game, so the main core waits for it in most pictures, and while it waits the second core disturbs nobody. A player's game
    has no such wait: these are the figures that count for it. Which pictures have none is taken from the plain runs, and an
    act counts with a hundred of them or more, by their number. The run's own waits cannot say it: the work makes a wait
    shorter, so pictures with work beside them would be sorted in that had one. Without --plain an act counts whole, when
    hardly one of its pictures waits, or not at all. If one act has more than half of these pictures, a line under the
    table names it: the figures are its own then, not the mean of the acts. A run without a replay and with audio_clock=real
    has the game's own sound clock and no such wait: every picture counts, and these lines are left out
  - the price: the milliseconds lost in the next picture for each millisecond the job became longer, together and by act,
    and the microseconds for each KB that the extra work reads or writes
Under it: whether what "copy" costs is what "far" and "clean" cost for as many KB, that is, whether a job's price can be
added up from its parts.

tests/keymix_tool_check.py and tests/keymix_price_check.py plant known savings and known prices and test all of this.
"""
import argparse
import math
import os
import re
import sys
import textwrap
import types
from operator import mul

PATTERN = 1                 # source/core/keymix.h KEYMIX_PATTERN
EXTRA_PATTERN = 1           # source/core/extrawork.h EXTRAWORK_PATTERN
LAGS = 4                    # the order of the autoregression
CLIP = 6.0                  # robust standard deviations from where a picture is held down
MOVES = 4.5                 # standard errors from where a switch is taken to change what the log counts in a picture
Z95 = 1.96
F_RENDER, F_HASH, F_SHOT, F_APT, F_MARK = 1, 8, 16, 512, 1024
MAX_US, DISC_US, EXCL_US = 150000, 2000, 20000
AFTER = "after"             # why a picture is not used: the one before it was not
NO_R = "no R stamp"         # or: the field was full of stamps, so where it began is not known
COVARIATES = (("ins", 0), ("vt", 0), ("bt", 0), ("vt", 1), ("bt", 1))
START_PHI = (0.35, 0.2, 0.15, 0.1)
NO_WAIT = 0.5               # ms: a picture's sound wait is none below this (--wait)
STILL_MIN = 100             # pictures without the wait that an act must have to count there
CHIP_WAIT = 0.1             # ms: from here on the main core waited for the graphics chip in a picture (else a few microseconds)
CALM = 0.95                 # or, without a plain run, the part of its pictures that must have none for it to count whole
NO_JOB = "no render job beside it"
OTHER_CORE = ("stripjob",)  # the rows whose work another core does, for a log that does not name them (before 2026-12-23)

dot = getattr(math, "sumprod", None) or (lambda a, b: sum(map(mul, a, b)))


def die(msg):
    sys.exit("keymix: " + msg)


# ---------------------------------------------------------------- the pattern (source/core/keymix.h)

M32 = 0xFFFFFFFF


def keymix_hash(x):
    x = (x + 1) * 0x9E3779B9 & M32
    x = (x ^ x >> 15) * 0xBB67AE85 & M32
    x = (x ^ x >> 13) * 0x9E3779B9 & M32
    return x ^ x >> 16


def keymix_pattern(n):
    b = keymix_hash(n >> 4 | 0x80000000)
    on = b & 15
    off = (on + 1 + (b >> 4 & 0xFFFF) % 15) & 15
    return M32 if n & 15 == on else 0 if n & 15 == off else keymix_hash(n)


def extra_pattern(n):
    """The kind of extra work of picture n's job (source/core/extrawork.h extrawork_pattern)."""
    k = [0, 0, 1, 2, 3, 4, 5, 6]
    h = keymix_hash(n >> 3 | 0x40000000)
    for i in range(7, 0, -1):
        h, j = divmod(h, i + 1)
        k[i], k[j] = k[j], k[i]
    return k[n & 7]


# ---------------------------------------------------------------- the log

class Run:
    """The pictures of a run, one entry a picture in every list."""

    def __init__(self):
        self.build = self.model = self.run = "?"
        self.fields = 0
        self.first, self.last = [], []                      # the picture's first and last field
        self.y, self.ins, self.vt, self.bt = [], [], [], []  # ms (or --col), instructions, vertices, batches
        self.word, self.why, self.act = [], [], []          # the switches, why it is not used (None), its act (None)
        self.rows, self.mask, self.left = [], 0, []         # [(bit, name)], the bits mixed, the log's "left out" lines
        self.counts = set()                                 # the names of the rows that change the instruction count
        self.known, self.plain = None, 0                    # --plain: each picture's time in plain runs, how many runs
        self.wait, self.known_wait = [], None               # the test's sound wait in the picture, ms; the longest of the plain runs'
        self.real = False                                   # audio_clock real, no replay: the sound by the wall time, as in the game
        self.moves = set(OTHER_CORE)                        # the names of the rows whose work another core does
        self.job_lines = []                                 # the log's lines about the render jobs: (field, jobs, waited for)
        self.jobs, self.jobs_waited = 0, 0                  # the render jobs of the acts, and those the main core had to wait for
        self.chip = []                                      # the main core's wait for the graphics chip in the picture, ms
        self.kinds, self.kb = [], {}                        # the extra work: [(kind, name)], {name: (KB read, KB written)}
        self.extra = []                                     # the kind of the picture's own job, which runs beside the next one
        self.job, self.job_extra = [], []                   # the job beside the picture: ms (None: none), the extra work's part
        self.stop_at, self.end = 0, None                    # the field to stop at (0: the recording's end), how it ended
        self.names = []                                     # the acts in their order


def read_log(folder, run):
    """The mixer's lines; also the log that has scene lines, or None."""
    scenes = None
    for name in ("log.txt", "boot.txt"):
        path = os.path.join(folder, name)
        if not os.path.isfile(path):
            continue
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("scene: frame ") and scenes is None:
                    scenes = path
                elif line.startswith("rjob: frame ") and name == "log.txt":
                    m = re.match(r"rjob: frame (\d+) .* jobs (\d+) .* waited (\d+)", line)
                    if m:
                        run.job_lines.append(tuple(map(int, m.groups())))
                elif line.startswith("sys: audio_clock ") and name == "log.txt":
                    run.real = line.startswith("sys: audio_clock real:")    # ("emulated after all" takes it back)
                elif line.startswith("sys: run replay ") or line.startswith("end: frame "):
                    m = re.search(r" stop_at (\d+)", line)
                    if m:
                        run.stop_at = int(m.group(1))
                    m = re.search(r" reason (.+)", line)
                    if m:
                        run.end = m.group(1).strip()
                elif line.startswith("keymix: ") and name == "log.txt" or line.startswith("keymix: ") and not run.rows:
                    m = re.match(r"keymix: pattern (\d+) mask ([0-9A-F]+) rows (.*)", line)
                    if m:
                        if int(m.group(1)) != PATTERN:
                            die("the log's pattern %s is not this tool's (%d): use the tool of the same build"
                                % (m.group(1), PATTERN))
                        t = m.group(3).split()
                        run.mask = int(m.group(2), 16)
                        run.rows = [(int(t[i], 16), t[i + 1]) for i in range(0, len(t) - 1, 2)]
                    elif line.startswith("keymix: left out: ") and line.strip() not in run.left:
                        run.left.append(line.strip())
                    elif line.startswith("keymix: other instruction counts: "):
                        run.counts = set(line.split(": ", 2)[2].strip().split(", "))
                    elif line.startswith("keymix: done by another core beside the next picture: "):
                        run.moves = set(line.split(": ", 2)[2].strip().split(", "))
                    m = re.match(r"keymix: extra work pattern (\d+) kinds (.*)", line)
                    if m:
                        if int(m.group(1)) != EXTRA_PATTERN:
                            die("the log's pattern of extra work %s is not this tool's (%d): use the tool of the same build"
                                % (m.group(1), EXTRA_PATTERN))
                        t = m.group(2).split()
                        run.kinds = [(int(t[i]), t[i + 1]) for i in range(0, len(t) - 1, 2)]
                    m = re.match(r"keymix: extra work KB read\+written: ([^;]*)", line)
                    if m:
                        t = m.group(1).split()
                        run.kb = {t[i]: tuple(map(int, t[i + 1].split("+"))) for i in range(0, len(t) - 1, 2)}
    return scenes


def read_frames(path, run, col):
    need = ["frame", "wall", "gd", "syncw", "sleep", "excl", "insns", "verts", "batches", "flags", "st_ev"]
    first = re.compile(r"(?:^|/)R(\d+)")
    with open(path, encoding="utf-8", errors="replace") as f:
        head = f.readline()
        m = re.search(r"build (\S+(?: \S+Z)?).* model (\S+) run (\d+)", head)
        if m:
            run.build, run.model, run.run = m.groups()
        cols = f.readline().strip().split(",")
        ix = {k: i for i, k in enumerate(cols)}
        for k in need + ([col] if col else []):
            if k not in ix:
                die("%s: no column %s" % (path, k))
        at = [ix[k] for k in need]
        mix, other, chip = ix.get("mix"), ix.get(col), ix.get("gpuw")
        more = [ix[k] for k in ("extra", "jobf", "job_us", "extra_us")] if "extra" in ix else None
        jobs = {}
        cur = None
        for line in f:
            w = line.rstrip("\n").split(",")
            if len(w) != len(cols):
                continue                                    # the last line of a run that was cut off
            fr, wall, gd, syncw, sleep, excl, ins, vt, bt = (int(w[i]) for i in at[:9])
            fl, ev = int(w[at[9]], 16), w[at[10]]
            net = (wall - gd - syncw - sleep - excl) / 1000.0
            run.fields += 1
            if fl & F_RENDER:
                marks = first.findall(ev)
                before = min(int(marks[-1]) / 1000.0, max(net, 0.0)) if marks else 0.0
                if cur is not None:
                    if not col:
                        run.y[cur] += before
                    run.last[cur] = fr - 1
                    if not marks:
                        run.why[cur] = NO_R
                cur = len(run.y)
                run.first.append(fr)
                run.last.append(fr)
                run.y.append(0.0 if col else net - before)
                run.ins.append(0)
                run.vt.append(0)
                run.bt.append(0)
                run.word.append(int(w[mix], 16) if mix is not None else None)
                run.extra.append(int(w[more[0]]) if more else 0)
                run.wait.append(0.0)
                run.chip.append(0.0)
                run.why.append("two renders in a field" if (fl >> 16 & 255) > 1 else None if marks else NO_R)
                run.act.append(None)
            elif cur is not None:
                if not col:
                    run.y[cur] += net
                run.last[cur] = fr
                if mix is not None and (int(w[mix], 16) != run.word[cur] or more and int(w[more[0]]) != run.extra[cur]):
                    run.why[cur] = "the switches changed inside it"
            if more and w[more[1]] != "0":
                jobs[int(w[more[1]])] = int(w[more[2]]) / 1000.0, int(w[more[3]]) / 1000.0
            if cur is None:
                continue
            if col:
                run.y[cur] += int(w[other]) / 1000.0
            run.wait[cur] += syncw / 1000.0
            if chip is not None:
                run.chip[cur] += int(w[chip]) / 1000.0
            run.ins[cur] += ins
            run.vt[cur] += vt
            run.bt[cur] += bt
            if fl & F_HASH:
                run.why[cur] = "a hash"
            elif fl & (F_SHOT | F_APT | F_MARK):
                run.why[cur] = "a screenshot or the HOME Menu"
            elif gd >= DISC_US:
                run.why[cur] = "a disc read"
            elif excl >= EXCL_US:
                run.why[cur] = "a long log write"
    run.job = [jobs[f][0] if f in jobs else None for f in run.first]
    run.job_extra = [jobs[f][1] if f in jobs else 0.0 for f in run.first]
    if jobs:
        for i in range(1, len(run.y)):                      # the job beside picture i is that of picture i - 1
            if run.job[i] is None:
                run.why[i] = run.why[i] or NO_JOB
            elif (run.extra[i - 1] != 0) != (run.job_extra[i] > 0):
                run.why[i] = run.why[i] or "extra work that its job did not do"
    if run.y:
        run.why[-1] = "the end of the run"
    for i, y in enumerate(run.y):
        if y * 1000.0 >= MAX_US and not run.why[i] and not col:
            run.why[i] = "longer than %d ms" % (MAX_US // 1000)
    mark_after(run)


def mark_after(run):
    """The picture after one that is not used is not used either."""
    why = run.why[:]
    for i in range(1, len(why)):
        if why[i - 1] not in (None, AFTER) and not why[i]:
            run.why[i] = AFTER


def add_plain(run, plains):
    """run.known: what each picture took in the plain runs, their mean. A picture is the same one when it begins and ends
    at the same fields; one that is not fit for use there is not used here."""
    run.known, run.plain = [0.0] * len(run.y), len(plains)
    run.known_wait = [0.0] * len(run.y)
    for p in plains:
        if p.rows or p.kinds:
            die("--plain: run %s was made with keymix=1 itself" % p.run)
        at = {f: i for i, f in enumerate(p.first)}
        lost = 0
        for i, f in enumerate(run.first):
            j = at.get(f)
            if j is None or p.last[j] != run.last[i] and not run.why[i]:
                lost += 1
                run.why[i] = run.why[i] or "none like it in the plain run"
            else:
                run.known[i] += p.y[j] / len(plains)
                run.known_wait[i] = max(run.known_wait[i], p.wait[j])   # without the wait: in none of them
                if p.why[j] not in (None, AFTER):
                    run.why[i] = run.why[i] or p.why[j]
        if lost > len(run.y) // 50:
            die("--plain: %d of %d pictures are not in run %s: another recording" % (lost, len(run.y), p.run))
    mark_after(run)


def find_acts(run, scenes, act_min):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from benchreport import read_scenes
    todo = [s for s in read_scenes(scenes) if s.cat == "gameplay"]
    count, k = {}, 0
    for i in range(len(run.y)):
        while k < len(todo) and todo[k].b < run.first[i]:
            k += 1
        if k < len(todo) and todo[k].a <= run.first[i] and run.last[i] <= todo[k].b:
            run.act[i] = re.split(r": | \(", todo[k].name)[0]
            count[run.act[i]] = count.get(run.act[i], 0) + 1
    run.names = [a for a in count if count[a] >= act_min]


def count_jobs(run):
    """The render jobs of the acts: the log has a line a second, and one that touches an act counts whole. In the menus the
    pictures are so short that the main core waits for one job in four; that is in no figure here."""
    at = {f for a, b, act in zip(run.first, run.last, run.act) if act in run.names for f in range(a, b + 1)}
    before = 0
    for field, jobs, waited in run.job_lines:
        if any(f in at for f in range(before + 1, field + 1)):
            run.jobs += jobs
            run.jobs_waited += waited
        before = field


def check_pattern(run):
    """Every picture's columns against the patterns: how many differ. The pictures' numbers go up by one from an unknown
    start (a render before the first list has none), found on 64 pictures from the middle of the run."""
    n = len(run.word)
    if run.word[0] is None or not run.mask and not run.kinds:
        return None

    def right(i, number):
        return run.word[i] == keymix_pattern(number) & run.mask and (not run.kinds or run.extra[i] == extra_pattern(number))
    mid = max(0, n // 2 - 32)
    for start in range(-16, 4096):
        if all(right(i, start + i) for i in range(mid, min(n, mid + 64)) if start + i >= 0):
            return sum(not right(i, start + i) for i in range(max(0, -start), n))
    return n


# ---------------------------------------------------------------- the regression

def solve(G):
    """The inverse of a symmetric positive definite matrix (Cholesky)."""
    n = len(G)
    L = [[0.0] * n for _ in range(n)]
    for i in range(n):
        Li = L[i]
        for j in range(i + 1):
            s = G[i][j] - dot(Li[:j], L[j][:j])
            if i == j:
                Li[i] = math.sqrt(s) if s > 1e-12 * G[i][i] else math.inf    # a column that says nothing new: left out
            else:
                Li[j] = s / L[j][j]
    I = []                                                  # the inverse of L, row by row
    for i in range(n):
        r = [0.0] * n
        r[i] = 1.0 / L[i][i]
        for j in range(i):
            r[j] = -sum(L[i][k] * I[k][j] for k in range(j, i)) / L[i][i]
        I.append(r)
    T = [[I[i][j] for i in range(j, n)] for j in range(n)]  # column j of the inverse of L from its diagonal on
    return [[dot(T[i][max(i, j) - i:], T[j][max(i, j) - j:]) for j in range(n)] for i in range(n)]


def gram(cols, other=None):
    n = len(cols)
    G = [[0.0] * n for _ in range(n)]
    for i in range(n):
        for j in range(i + 1):
            G[i][j] = G[j][i] = dot(cols[i], cols[j])
    return G


class Fit:
    """y on the columns, by generalised least squares; the columns and y are functions of the picture's number. phi: the
    autoregression (None: fitted). hold: far outliers are held down (not for a count, which is mostly 0 with peaks). like:
    another fit of the same y and pictures, whose autoregression and held-down pictures are taken; its columns may have few
    pictures behind them, so each residual's own pull on the fit is taken out one by one (HC3)."""

    def __init__(self, take, y, cols, phi=None, hold=True, like=None):
        self.take, p, n = take, LAGS, len(take)
        phi = like.phi if like else phi
        fixed = phi is not None
        phi = list(phi or START_PHI)
        lagged = [[[c[t - j] for t in take] for j in range(p + 1)] for c in cols]
        ylag = [[y[t - j] for t in take] for j in range(p + 1)]
        w = like.w if like else None
        for step in range(1 if fixed else 3):
            a, b, c, d = phi
            filt = lambda v: [x - a * q - b * r - c * s - d * u for x, q, r, s, u in zip(*v)]
            Y = filt(ylag)
            X = [filt(v) for v in lagged]
            if w:
                r = [math.sqrt(q) for q in w]
                Xw, Yw = [list(map(mul, v, r)) for v in X], list(map(mul, Y, r))
            else:
                Xw, Yw = X, Y
            A = solve(gram(Xw))
            g = [dot(v, Yw) for v in Xw]
            beta = [dot(row, g) for row in A]
            e = Y[:]
            for k, bk in enumerate(beta):
                if bk:
                    e = [q - bk * v for q, v in zip(e, X[k])]
            if like:
                break
            mid = sorted(map(abs, e))
            self.sd = 1.4826 * mid[n // 2]
            lim = max(CLIP * self.sd, mid[int(0.98 * n)]) if hold else math.inf
            w = [1.0 if abs(q) <= lim else lim / abs(q) for q in e]
            if not fixed and step < 2:                      # the autoregression of what is left
                u = []
                for j in range(p + 1):
                    v = ylag[j][:]
                    for k, bk in enumerate(beta):
                        if bk:
                            v = [q - bk * x for q, x in zip(v, lagged[k][j])]
                    u.append(list(map(mul, v, map(math.sqrt, w))))
                H = solve(gram(u[1:]))
                g = [dot(v, u[0]) for v in u[1:]]
                phi = [dot(row, g) for row in H]
        self.phi, self.beta, self.A, self.X, self.w = phi, beta, A, X, w
        self.held = sum(q < 1.0 for q in w)
        # those that were off by themselves: the picture after one that is far off looks so too, as neighbours are alike
        self.off = [(t, q < 0) for i, (t, q) in enumerate(zip(take, e)) if w[i] < 1.0 and not (i and w[i - 1] < 1.0)]
        self.e = list(map(mul, e, w))                       # the residuals, held down
        if like:
            some = [k for k in range(len(cols)) if A[k][k] > 0.0]
            rows = [[A[k][j] for j in some] for k in some]
            for i, (q, x) in enumerate(zip(w, zip(*[X[k] for k in some]))):
                self.e[i] /= max(1.0 - q * dot([dot(r, x) for r in rows], x), 0.1)
        s = [list(map(mul, v, self.e)) for v in X]
        self.S = gram(s)                                    # the middle of the sandwich
        # a residual is small by its own pull on the fit (the jackknife)
        self.k = 1.0 if like else (n / float(max(n - len(cols), 1))) ** 2

    def combine(self, c):
        """The estimate and the variance of sum(c[k] * beta[k]); c = {column: weight}."""
        est = sum(v * self.beta[k] for k, v in c.items())
        h = [sum(v * self.A[k][i] for k, v in c.items()) for i in range(len(self.beta))]
        var = sum(h[i] * dot(self.S[i], h) for i in range(len(h)) if h[i])
        return est, var * self.k


class Act:
    """One act's figures; with a row "whole" also alone, what each of the other rows saves while that one is off.
    saved[k] = (own picture, its variance), next[k] the picture after, both as ms saved. free: the same
    figures with no picture held down. off: the pictures that were held down, [(it was too fast, its switches, the picture
    before's)]. The rows that work on another core and the kinds of extra work, in the order of there(run): here[j] this
    picture, beside[j] the next one, later[j] the one after that, both[j] the first two together (ms saved); longer[j] how
    much longer the job was (ms), None without the job's columns; still: how many of the pictures had no sound wait, and
    still_here, still_beside, still_both, still_longer the figures over those (None: too few)."""


def fit_act(run, name, bits):
    idx = [i for i, a in enumerate(run.act) if a == name]
    ok = [w is None and a == name for w, a in zip(run.why, run.act)]
    take = [i for i in idx if i > LAGS and all(ok[i - LAGS:i + 1]) and i + 1 < len(run.y)]
    A = Act()
    A.name, A.n, A.used = name, len(idx), len(take)
    A.why = {}
    for i in idx:
        if run.why[i]:
            A.why[run.why[i]] = A.why.get(run.why[i], 0) + 1
    if len(take) < 8 * (len(bits) + len(run.kinds) + 4):
        return None
    lo, hi = take[0] - LAGS - 1, take[-1] + 2               # only this stretch of the run is looked at
    word = run.word[lo:hi]
    y, take = run.y[lo:hi], [t - lo for t in take]
    K = len(bits)
    A.mean = sum(y[t] for t in take) / len(take)

    def scaled(v):
        z = [v[t] for t in take]
        m = sum(z) / len(z)
        s = math.sqrt(sum((q - m) ** 2 for q in z) / len(z)) or 1.0
        return [(q - m) / s for q in v]
    cov = [scaled(getattr(run, k)[lo + d:hi + d] + [0] * max(0, hi + d - len(run.y))) for k, d in COVARIATES]
    on = [[0.5 if w & b else -0.5 for w in word] for b in bits]
    before = [[0.0] + v[:-1] for v in on]
    full = sum(bits)
    every = [1.0 if w & full == full else 0.0 for w in word]
    none = [0.0 if w & full else 1.0 for w in word]
    marks = [every, none] if K > 2 else []
    one = [1.0] * len(word)
    known = [scaled(run.known[lo:hi])] if run.known else []
    cols = [one] + on + before + marks + cov + known
    c0 = 1 + 2 * K + len(marks)
    # the extra work: its kind is the picture's as the switches are, and its job runs beside the next picture
    gone = [i for i, (_, name) in enumerate(run.rows) if name in run.moves]     # the switches that work on another core
    kon = [[0.5 if q == k else -0.5 for q in run.extra[lo:hi]] for k, _ in run.kinds]
    J, KX = len(gone) + len(kon), len(kon)
    mine = [on[i] for i in gone] + kon
    c1 = len(cols)
    cols += kon + [[0.0] + v[:-1] for v in kon]
    f = Fit(take, y, cols)
    A.held, A.sd, A.phi = f.held, f.sd, f.phi
    # A switch that changes one of the known figures itself (fewer instructions): the regression gives its effect at equal
    # figures. What goes through the figures (z, their part of the time) is measured by itself and added.
    A.moved, does = {}, []                                  # does[j][k]: what column k does to figure j
    for j, (k, d) in enumerate(COVARIATES):
        g = Fit(take, cov[j], [one] + on + before + marks, f.phi, False)
        does.append(g.beta)
        for i in range(2 * K):
            est, var = g.combine({1 + i: 1.0})
            if est * est > MOVES * MOVES * var:
                A.moved.setdefault(i % K, set()).add(k)
    mv = sorted(set(A.moved) | {i for i, (b, name) in enumerate(run.rows) if name in run.counts})
    at = {}
    if mv:
        at = {1 + i: 1 + q for q, i in enumerate(mv)}
        at.update({1 + K + i: 1 + len(mv) + q for q, i in enumerate(mv)})
        at.update({1 + 2 * K + q: 1 + 2 * len(mv) + q for q in range(len(marks))})

    def figures(R, f):
        via = None
        if mv:                                              # a count is never a hiccup: nothing of it is held down
            z = [sum(f.beta[c0 + j] * cov[j][t] for j in range(len(cov))) for t in range(len(word))]
            via = Fit(take, z, [one] + [on[i] for i in mv] + [before[i] for i in mv] + marks, None, False)

        def get(c):
            est, var = f.combine(c)
            thru = {at[k]: v for k, v in c.items() if k in at}
            if thru:
                # the part through the figures leans on their coefficients, which are uncertain together with the rest
                _, var = f.combine({**c, **{c0 + j: sum(v * does[j][k] for k, v in c.items() if k in at) for j in range(len(cov))}})
                e2, v2 = via.combine(thru)
                est, var = est + e2, var + v2
            return -est, var                                # saved: faster with the switch on
        R.saved = [get({1 + i: 1.0}) for i in range(K)]
        R.next = [get({1 + K + i: 1.0}) for i in range(K)]
        first = [(1 + i, 1 + K + i) for i in gone] + [(c1 + k, c1 + KX + k) for k in range(KX)]
        R.here, R.beside = ([get({q[a]: 1.0}) for q in first] for a in (0, 1))
        R.both = [get({a: 1.0, b: 1.0}) for a, b in first]
        parts = {1 + i: 1.0 for i in range(K)}
        R.parts = get(parts)
        if marks:
            a, o = 1 + 2 * K, 2 + 2 * K
            R.whole = get({**parts, a: 1.0, o: -1.0})
            R.gap = get({a: 1.0, o: -1.0})
            R.pairs = get({a: 2.0, o: 2.0})
        return R
    figures(A, f)
    A.free = figures(Act(), Fit(take, y, cols, f.phi, False)) if f.held else A
    parts = parts_of_copy(run)
    A.copy = f.combine({c1 + KX + k: -v for k, v in parts}) if parts else None      # ms saved more than its parts save
    A.longer = A.still_here = A.still_beside = A.still_both = A.still_longer = None
    neg = lambda q: (-q[0], q[1])
    if J:                                                   # the picture after the next one, in a fit of its own
        g = Fit(take, y, cols + [[0.0, 0.0] + v[:-2] for v in mine], like=f)
        A.later = [neg(g.combine({len(cols) + j: 1.0})) for j in range(J)]
    wait = (run.known_wait or run.wait)[lo:hi] if J else []
    still = [1.0 if q < NO_WAIT else 0.0 for q in wait]
    A.still = int(sum(still[t] for t in take)) if J else 0
    if run.known_wait is None:
        A.still = len(take) if A.still >= CALM * len(take) else 0
    if A.still == len(take):
        A.still_here, A.still_beside, A.still_both = A.here, A.beside, A.both
        A.free.still_beside = A.free.beside
    elif A.still >= STILL_MIN:                              # the same in two halves: pictures without the wait, and the others
        half = [still, [1.0 - q for q in still]]
        pair = [[list(map(mul, v, q)) for v in w for q in half] for w in (mine, [[0.0] + v[:-1] for v in mine])]
        drop = {1 + i for i in gone} | {1 + K + i for i in gone} | set(range(c1, c1 + 2 * KX))
        rest = [c for k, c in enumerate(cols) if k not in drop]
        halves = pair[0] + pair[1] + rest + [still]
        g = Fit(take, y, halves, like=f)
        A.still_here = [neg(g.combine({2 * j: 1.0})) for j in range(J)]
        A.still_beside = [neg(g.combine({2 * J + 2 * j: 1.0})) for j in range(J)]
        A.still_both = [neg(g.combine({2 * j: 1.0, 2 * J + 2 * j: 1.0})) for j in range(J)]
        if f.held:
            g = Fit(take, y, halves, like=types.SimpleNamespace(phi=f.phi, w=[1.0] * len(take)))
            A.free.still_beside = [neg(g.combine({2 * J + 2 * j: 1.0})) for j in range(J)]
    job = run.job[lo:hi]
    if J and job and any(job[t] for t in take):
        full = [t for t in take if all(job[t - j] is not None for j in range(LAGS + 1))]
        g = Fit(full, [q or 0.0 for q in job], cols)
        A.longer = A.still_longer = [g.combine({k: 1.0}) for k in [1 + K + i for i in gone] + [c1 + KX + k for k in range(KX)]]
        if STILL_MIN <= A.still < len(take):                # work that grows with the picture: these pictures are not the act's mean
            g = Fit(full, [q or 0.0 for q in job], halves)
            A.still_longer = [g.combine({2 * J + 2 * j: 1.0}) for j in range(J)]
    A.off = [(fast, word[t], word[t - 1]) for t, fast in f.off]
    if marks:
        # each pair by itself, on what is left over (which has given a share of the product, columns / pictures of it, away
        # to the other columns: hence f.k); the special pictures say nothing here
        ph = f.phi
        plain = [0.0 if a1 or o1 else 1.0 for a1, o1 in zip(every, none)]
        A.pair = {}
        for i in range(K):
            for j in range(i):
                q = [p * u * v for p, u, v in zip(plain, on[i], on[j])]
                q = [q[t] - ph[0] * q[t - 1] - ph[1] * q[t - 2] - ph[2] * q[t - 3] - ph[3] * q[t - 4] for t in take]
                s = dot(q, q)
                r = list(map(mul, q, f.e))
                A.pair[j, i] = (-math.sqrt(f.k) * sum(r) / s, f.k * dot(r, r) / (s * s))
    names = [name for _, name in run.rows]
    if "whole" in names:                                    # its product with each other row, all in one fit
        w = names.index("whole")
        rest = [i for i in range(K) if i != w]
        g = Fit(take, y, cols + [list(map(mul, on[w], on[i])) for i in rest], like=f)
        half = [g.combine({len(cols) + j: 0.5}) for j in range(len(rest))]
        A.alone = [(A.saved[i][0] + m, A.saved[i][1] + v) for i, (m, v) in zip(rest, half)]
    return A


def mean(values):
    """Equal weights for the acts."""
    n = float(len(values))
    return sum(v[0] for v in values) / n, sum(v[1] for v in values) / (n * n)


def by_number(values, number):
    """The acts weighed by how many pictures they have."""
    n = float(sum(number))
    return sum(v[0] * k for v, k in zip(values, number)) / n, sum(v[1] * k * k for v, k in zip(values, number)) / (n * n)


def price(gain, longer):
    """The ms lost for each ms the job is longer, and the variance. Both are (value, variance)."""
    if longer[0] < 0.2:
        return None
    r = -gain[0] / longer[0]
    return r, (gain[1] + r * r * longer[1]) / longer[0] ** 2


def own_work(run, acts):
    """The held-down pictures that are a switch's own work, [(row, 0 its own picture or 1 the one after, fast, on, of)]. A
    hiccup meets every switch on as often as off; if of the pictures that were too fast (or too slow) a switch was on in so
    many or so few that chance does it in less than 10 of 100 runs, they are its doing. Beside such a one a second may be
    named that had a small part in them; its figure with none held down is right too."""
    found, off = [], [q for a in acts for q in a.off]
    for after in (0, 1):
        for i, (b, _) in enumerate(run.rows):
            for fast in (True, False):
                words = [q[1 + after] for q in off if q[0] == fast]
                n, on = len(words), sum(bool(w & b) for w in words)
                if 2 * sum(math.comb(n, k) for k in range(max(on, n - on), n + 1)) / 2.0 ** n < 0.05 / (2 * len(run.rows)):
                    found.append((i, after, fast, on, n))
    return found


def parts_of_copy(run):
    """copy less as much of far and of clean as it reads and writes: [(kind, weight)], or None without the kinds or the KB."""
    at = {name: k for k, (_, name) in enumerate(run.kinds)}
    if not all(name in at and sum(run.kb.get(name, (0, 0))) for name in ("copy", "far", "clean")):
        return None
    r, w = run.kb["copy"]
    return [(at["copy"], 1.0), (at["far"], -r / float(run.kb["far"][0])), (at["clean"], -w / float(run.kb["clean"][1]))]


def analyse(run):
    bits = [b for b, _ in run.rows]
    acts = [a for a in (fit_act(run, name, bits) for name in run.names) if a]
    return acts


# ---------------------------------------------------------------- the report

def wrap(text):
    return textwrap.wrap(text, 118)


def pm(var):
    return Z95 * math.sqrt(var)


def three(name):
    """An act's name in three rows of at most 11 characters, the act last."""
    m = re.match(r"(.*) (act \d+)$", name)
    a, b = m.groups() if m else (name, "")
    rows = [""]
    for w in a.split():
        if len(rows[-1]) + 1 + len(w) > 11 and rows[-1]:
            rows.append("")
        rows[-1] = (rows[-1] + " " + w).strip()
    return (["", ""] + [r[:11] for r in rows])[-2:] + [b]


def report(run, acts, bad, args):
    K, n = len(run.rows), len(acts)
    out = []
    out.append("run %s, build %s, %s: %d fields, %d pictures" % (run.run, run.build, run.model, run.fields, len(run.y)))
    out.append("%s; %s %s" % ("%d switches mixed" % K if K else "no switches mixed, extra work only",
                              "the columns mix and extra" if run.kinds else "the column mix",
                              ("are" if run.kinds else "is") + " the pattern's" if bad == 0 else
                              ("ARE" if run.kinds else "IS") + " NOT THE PATTERN'S in %d pictures" % (bad or 0)))
    out += ["  " + x for x in run.left]
    if run.end != "done":
        cut = run.act[-1] if run.act[-1] in [a.name for a in acts] else None
        out += wrap("THIS RUN DID NOT REACH ITS END (%s): its last field is %d%s.%s"
                    % ("reason %s" % run.end if run.end else "its log has no end line", run.last[-1],
                       " of %d" % run.stop_at if run.stop_at else "",
                       " %s was cut short and counts like a whole act." % cut if cut else ""))
    if run.known:
        out.append("  with the times of %s of the same recording without keymix" % ("a run" if run.plain == 1 else "%d runs" % run.plain))
    if K:
        out += switches(run, acts, args)
    else:
        out.append("a picture takes %s ms" % ", ".join("%.2f in %s" % (a.mean, a.name) for a in acts))
    out += other_core(run, acts, args)
    out.append("")
    out += pictures(run, acts, args)
    return "\n".join(out)


def switches(run, acts, args):
    """The first table: what each switch saves."""
    K, n = len(run.rows), len(acts)
    out = []
    what = "column %s" % args.col if args.col else "the main core's time"
    out.append("ms a picture that a switch saves when it is on (%s; - means slower), +- the 95%% range" % what)
    out.append("")
    head = [three(a.name) for a in acts]
    w1 = max([14] + [len(name) + 1 for _, name in run.rows])
    right = ["", "   mean of %-14s in the" % ("%d act%s" % (n, "s" if n > 1 else "")), "     saved    +-   picture after"]
    held = sum(a.held for a in acts)

    def loose(m, v):
        """The last column, when pictures were held down: the same without."""
        return "%12.3f %5.3f" % (m, pm(v)) if held else ""
    if held:
        right[1] += "    none held"
        right[2] += "   down     +-"
    for j in range(3):
        if right[j] or any(h[j] for h in head):
            out.append((" " * w1 + "".join("%12s" % h[j] for h in head) + right[j]).rstrip())
    out.append("%-*s" % (w1, "a picture, ms") + "".join("%12.2f" % a.mean for a in acts)
               + "%10.2f" % (sum(a.mean for a in acts) / n))
    for i, (b, name) in enumerate(run.rows):
        m, v = mean([a.saved[i] for a in acts])
        m2, v2 = mean([a.next[i] for a in acts])
        out.append("%-*s" % (w1, name) + "".join("%12.2f" % a.saved[i][0] for a in acts)
                   + "%10.3f %5.3f %9.3f %5.3f%s" % (m, pm(v), m2, pm(v2), " *" if m2 * m2 > 9 * v2 else "  " if held else "")
                   + loose(*mean([a.free.saved[i] for a in acts])))
    out.append("%-*s" % (w1, "  +- of one") + "".join("%12.2f" % (sum(pm(s[1]) for s in a.saved) / K) for a in acts))
    parts = mean([a.parts for a in acts])
    out.append("%-*s" % (w1, "sum of these") + "".join("%12.2f" % a.parts[0] for a in acts)
               + "%10.3f %5.3f" % (parts[0], pm(parts[1])) + (" " * 17 + loose(*mean([a.free.parts for a in acts]))).rstrip())
    if hasattr(acts[0], "whole"):
        whole, gap, pairs = (mean([getattr(a, k) for a in acts]) for k in ("whole", "gap", "pairs"))
        out.append("%-*s" % (w1, "all on - off") + "".join("%12.2f" % a.whole[0] for a in acts)
                   + "%10.3f %5.3f" % (whole[0], pm(whole[1])) + (" " * 17 + loose(*mean([a.free.whole for a in acts]))).rstrip())
        out.append("")
        off = abs(gap[0]) / math.sqrt(gap[1])
        out += wrap("%s: all on against all off is %+.2f +- %.2f more than their sum, and what the switches gain (-: lose)"
                    " by being on together is %+.2f +- %.2f."
                    % ("The parts add up" if off < Z95 else "The parts may not add up" if off < 2.58 else
                       "THE PARTS DO NOT ADD UP", gap[0], pm(gap[1]), pairs[0], pm(pairs[1])))
        crit = critical(len(acts[0].pair))
        worst, sees = [], 0.0
        for key in acts[0].pair:
            m, v = mean([a.pair[key] for a in acts])
            sees += crit * math.sqrt(v) / len(acts[0].pair)
            if m * m > crit * crit * v:
                worst.append((-abs(m), "%s with %s %+.2f +- %.2f" % (run.rows[key[0]][1], run.rows[key[1]][1], m, pm(v))))
        out += wrap("Pairs that do not add up: " + ("; ".join(t for _, t in sorted(worst)[:4]) + "." if worst else
                                                         "none found; one of about %.2f ms or more would show." % sees))
    if hasattr(acts[0], "alone"):
        alone = zip([name for _, name in run.rows if name != "whole"], map(mean, zip(*[a.alone for a in acts])))
        out.append("")
        out += wrap("With \"whole\" off the others save (for a native that whole functions call too this counts, not the table): %s."
                    % ", ".join("%s %.2f +- %.2f" % (name, m, pm(v)) for name, (m, v) in alone))
    if args.next:
        out.append("")
        out.append("the picture after, by act:")
        for i, (b, name) in enumerate(run.rows):
            out.append("%-*s" % (w1, name) + "".join("%12.2f" % a.next[i][0] for a in acts))
    return out


def pictures(run, acts, args):
    """What the pictures were, what was left out, and what this run cannot say."""
    K = len(run.rows)
    out, held = [], sum(a.held for a in acts)
    why = {}
    for a in acts:
        for k, v in a.why.items():
            why[k] = why.get(k, 0) + v
    used, total = sum(a.used for a in acts), sum(a.n for a in acts)
    after = why.pop(AFTER, 0)
    out += wrap("Pictures of play in these acts: %d, used %d. Not used: %s, %d right after such a one, %d for want of the four"
                " pictures before them. Held down as outliers: %d."
                % (total, used, ", ".join("%d with %s" % (v, k) for k, v in sorted(why.items(), key=lambda q: -q[1])) or "none",
                   after, total - used - after - sum(why.values()), held))
    if held:
        own = own_work(run, acts)
        for i, after, fast, on, of in own:
            v = [(a.free.next if after else a.free.saved)[i] for a in acts]
            out += wrap("%s: HELD-DOWN PICTURES ARE ITS WORK: it was on in %d of the %d that were too %s%s. Read, instead of the"
                        " first: %s%.3f +- %.3f (by act: %s)."
                        % (run.rows[i][1], on, of, "fast" if fast else "slow", ", in the picture before" if after else "",
                           "picture after " if after else "saved ", mean(v)[0], pm(mean(v)[1]), ", ".join("%.2f" % q[0] for q in v)))
        out += wrap("%s held-down pictures can be told to belong to a switch. If they are the console's hiccups, the first range is the"
                    " sharper one; the last column's holds in either case." % ("None of the other" if own else "None of the"))
    chip = [q for q, a in zip(run.chip, run.act) if a in run.names and q >= CHIP_WAIT]
    if chip:
        out += wrap("THE MAIN CORE WAITED FOR THE GRAPHICS CHIP in %d pictures, %.1f ms in all: that wait is in these figures. At 400"
                    " dots with the 3D slider down there is none." % (len(chip), sum(chip)))
    moved = {}
    for a in acts:
        for i, k in a.moved.items():
            moved.setdefault(run.rows[i][1], set()).update(k)
    label = {"ins": "instructions", "vt": "vertices", "bt": "batches"}
    for name, k in moved.items():
        out += wrap("%s changes a picture's %s%s: that part is measured without their help, so its range is wider."
                    % (name, " and ".join(label[q] for q in sorted(k)),
                       " (IT SHOULD NOT)" if "ins" in k and name not in run.counts else ""))
    if K:
        out += wrap("A switch's figure is what it is worth with half of the others on. Two that do the same work read half of it"
                    " each: look at the pairs before one is dropped.")
    if any(name == "whole" for _, name in run.rows):
        out += wrap("whole: a native that a whole function calls answers whatever its own row says. So whole reads too much here, and the"
                    " rows of such natives (a sprite's header, its state and itself, the matrix leaves, onepass) too little; their sum is right.")
    out += wrap("Not known from this run: switches that are read only at the start; what the code of the two ways costs each"
                " other in the caches; effects later than the next picture; the time of the second core and of the GPU, unless"
                " the main core waits for them (--col). The hardware test's own work (stamps, samples) is in every picture.")
    if any(m * m > 9 * v for m, v in (mean([a.next[i] for a in acts]) for i in range(K))):
        out += wrap("* the picture after is changed too (3 standard errors): the whole saving is both columns together.")
    return out


def one_act(acts, calm, lines):
    """The figures without the sound wait are weighed by the number of pictures, so an act that has most of them is what they
    say. They look like the mean of the acts: name it, and say what is known of the others (lines: the table has their own)."""
    most = max(calm, key=lambda a: a.still, default=None)
    if not most or len(acts) < 2 or 2 * most.still <= sum(a.still for a in calm):
        return []
    own = [a.name for a in calm if a is not most]
    none = [a.name for a in acts if a not in calm]
    return wrap("THE FIGURES WITHOUT SOUND WAIT ARE MOSTLY ONE ACT'S: %d of 100 of their pictures are of %s. A price that is another"
                " one elsewhere does not show in them.%s%s To compare acts, let the title's demos run with audio_clock=real (docs/CONSOLE_TESTING.md)."
                % (round(100.0 * most.still / sum(a.still for a in calm)), most.name,
                   " Lines of their own, with wider ranges: %s." % ", ".join(own) if own and lines else "",
                   " Nothing without the wait is known of %s." % ", ".join(none) if none else ""))


def other_core(run, acts, args):
    """The second table: the work of the second core and what the main core loses by it."""
    names = [name for _, name in run.rows if name in run.moves] + [name for _, name in run.kinds]
    if not names:
        return []
    J, w1 = range(len(names)), 34

    def line(text, values):
        return ("%-*s" % (w1, text) + "".join("%7.2f %4.2f" % (v[0], pm(v[1])) if v else "%12s" % "-" for v in values)).rstrip()

    def figures(text, here, beside, both):
        return [text, line("  this picture", here), line("  the next one", beside), line("  this and the next one", both)]
    out = ["", "work that the second core does beside the next picture, and what the main core saves by it: ms a picture"
           " (- it loses), +-", ""]
    out.append(" " * w1 + "".join("%12s" % name for name in names))
    if run.kb:
        out.append(("%-*s" % (w1, "KB read+written")
                    + "".join("%12s" % ("%d+%d" % run.kb[name] if name in run.kb else "-") for name in names)).rstrip())
    few = []
    longer = [mean([a.longer[j] for a in acts]) for j in J] if all(a.longer for a in acts) and not args.col else None
    if longer:
        out.append(line("the job is longer by, ms", longer))
    every = [mean([a.beside[j] for a in acts]) for j in J]
    out += figures("all pictures (%d, the mean of %d acts)" % (sum(a.used for a in acts), len(acts)),
                   [mean([a.here[j] for a in acts]) for j in J], every, [mean([a.both[j] for a in acts]) for j in J])
    later = [mean([a.later[j] for a in acts]) for j in J]
    out.append(line("  (the one after that)", later))
    calm = [a for a in acts if a.still_beside and not run.real]
    number = [a.still for a in calm]
    where = "acts with hardly a sound wait" if run.known_wait is None else "pictures without sound wait"
    if calm:
        calm_beside = [by_number([a.still_beside[j] for a in calm], number) for j in J]
        out += figures("%s (%s)" % (where, ", ".join("%d in %s" % (a.still, a.name) for a in calm)),
                       [by_number([a.still_here[j] for a in calm], number) for j in J], calm_beside,
                       [by_number([a.still_both[j] for a in calm], number) for j in J])
    if longer:
        out += ["the price: ms lost in the next picture for each ms the job is longer",
                line("  all pictures", [price(every[j], longer[j]) for j in J])]
        if calm:
            calm_longer = [by_number([a.still_longer[j] for a in calm], number) for j in J]
            out.append(line("  " + where, [price(calm_beside[j], calm_longer[j]) for j in J]))
        if any(a.held for a in acts):
            free = [mean([a.free.beside[j] for a in acts]) for j in J]
            out.append(line("  all pictures, none held down", [price(free[j], longer[j]) for j in J]))
            few = [name for j, name in enumerate(names) if abs(free[j][0] - every[j][0]) > pm(every[j][1])]
            if calm:
                free = [by_number([a.free.still_beside[j] for a in calm], number) for j in J]
                out.append(line("  no sound wait, none held down", [price(free[j], calm_longer[j]) for j in J]))
        for a in acts:
            out.append(line("  " + a.name, [price(a.beside[j], a.longer[j]) for j in J]))
        for a in calm:
            if a.still < 0.9 * a.used:
                out.append(line("  %s, no wait" % a.name[:w1 - 12], [price(a.still_beside[j], a.still_longer[j]) for j in J]))
    kb = [sum(run.kb.get(name, (0, 0))) for name in names]
    if any(kb):
        out.append("the same in us for each KB read or written")
        for text, v in (("  all pictures", every),) + ((("  " + where, calm_beside),) if calm else ()):
            out.append(line(text, [(-1000.0 * q[0] / k, q[1] * (1000.0 / k) ** 2) if k else None for q, k in zip(v, kb)]))
    out.append("")
    if acts[0].copy:
        m, v = mean([a.copy for a in acts])
        out += wrap("Copy loses %.2f +- %.2f ms %s than far and clean do for as many KB: %s" % (abs(m), pm(v), "less" if m > 0 else "more",
                    "the price of a job can be added up from its parts." if m * m <= Z95 ** 2 * v else
                    "a job's price is not the sum of its parts', so take the kind that is most like it."))
    if few:
        out += wrap("%s: A PART OF THE LOSS SITS IN FEW PICTURES, which are held down as outliers in the lines above: read \"none held"
                    " down\"." % ", ".join(few))
    if not longer and not args.col:
        out += wrap("No price: this log does not say how long each job took (columns jobf and job_us).")
    if run.real:
        wait = [w for w, act, why in zip(run.wait, run.act, run.why) if act in run.names and not why]
        out += wrap("The sound ran by the wall time (audio_clock real), as in a player's game: the main core waited for it %.2f ms a picture,"
                    " and every figure counts as it is." % (sum(wait) / len(wait)))
    elif not calm:
        out += wrap("No act %s without the test's sound wait (%g ms or more)." % (
                    "is" if run.known_wait is None else "has %d pictures" % STILL_MIN, NO_WAIT))
    out += one_act(acts, calm, bool(longer))
    first = len(names) - len(run.kinds)
    for j in J:
        m, v = mean([a.here[j] for a in acts])
        if j >= first and m * m > 3.5 ** 2 * v:
            out += wrap("%s: %.2f IN THE PICTURE ITSELF, WHERE IT HAS DONE NOTHING YET: do not trust this run's figures." % (names[j], m))
        m, v = later[j]
        if m * m > 3 ** 2 * v:
            out += wrap("%s: the picture after the next one is changed too (%+.2f): its price is not all in the table." % (names[j], m))
    if run.kinds:
        out += wrap("The kinds are useless work at the start of a picture's job: math needs no memory, near reads the shared cache, far"
                    " reads the main memory, write writes to it, clean also cleans what it wrote for the GPU, copy does what the"
                    " strips' work did (stripjob). A job beside a main core that waits costs it less.")
    if run.known_wait is None and not run.real:
        out += wrap("The figures without sound wait are the ones that count for a player. Without --plain they are only of acts in which %d of"
                    " 100 pictures have no wait: the work makes a wait shorter, so the run cannot tell such pictures by itself."
                    % round(100 * CALM))
    if run.jobs_waited:
        out += wrap("The main core had to wait for %d of %d jobs in these acts: that wait is in these figures." % (run.jobs_waited, run.jobs))
    return out


def critical(m):
    """The |t| that one of m looks passes by chance in 5 of 100 runs."""
    lo, hi = 1.0, 8.0
    for _ in range(60):
        t = (lo + hi) / 2
        lo, hi = (t, hi) if math.erfc(t / math.sqrt(2)) > 0.05 / max(m, 1) else (lo, t)
    return hi


def read_run(path, col=None):
    """The run, and its log if that has scene lines."""
    run = Run()
    frames = os.path.join(path, "frames.csv") if os.path.isdir(path) else path
    if not os.path.isfile(frames):
        die("no %s" % frames)
    own = read_log(os.path.dirname(os.path.abspath(frames)), run)
    read_frames(frames, run, col)
    if not run.y:
        die("%s: no picture in it" % frames)
    return run, own


def load(path, scenes=None, act_min=300, col=None):
    run, own = read_run(path, col)
    if not (scenes or own):
        die("the log has no scene: lines: give a scene map with --scenes")
    find_acts(run, scenes or own, act_min)
    count_jobs(run)
    if not run.names:
        die("no act with %d pictures of play" % act_min)
    return run


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("run")
    ap.add_argument("--scenes")
    ap.add_argument("--act-min", type=int, default=300)
    ap.add_argument("--col")
    ap.add_argument("--next", action="store_true")
    ap.add_argument("--plain", action="append", default=[])
    ap.add_argument("--wait", type=float, default=NO_WAIT)
    args = ap.parse_args()
    globals()["NO_WAIT"] = args.wait
    run = load(args.run, args.scenes, args.act_min, args.col)
    if run.word[0] is None or not run.rows and not run.kinds:
        die("this run was not made with keymix (no column mix, or no \"keymix: pattern\" or \"keymix: extra work\" line in its log)")
    bad = check_pattern(run)
    if args.plain:
        add_plain(run, [read_run(p, args.col)[0] for p in args.plain])
    acts = analyse(run)
    if not acts:
        die("too few pictures for %d switches and %d kinds of extra work" % (len(run.rows), len(run.kinds)))
    print(report(run, acts, bad, args))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
