#!/usr/bin/env python3
"""benchreport.py - frame-rate report of 3DS benchmark runs, by scene category.

usage: python -I tools/reports/benchreport.py RUN [RUN ...] [options]

RUN is a run log, or a folder holding log.txt. Its per-field file is found next to it:
  <tag>_log.txt  ->  <tag>_bench_frames.csv, then <tag>_frames.csv
  .../log.txt    ->  bench_frames.csv, then frames.csv (hardware-test build, host SA_FRAMELOG)
or given with --frames (one per run, in order; '-' = look as above). Without one, the run is
reported from its once-a-second perf: lines (see "Per second" below).

options:
  --scenes MAP    scene map: lines 'start_frame end_frame category name' (inclusive; category one of
                  movie, cutscene, gameplay, menu, loading, saving; menu and loading are reported
                  together as menu/loading; '#' starts a comment). Frames outside it: 'unmapped'.
                  MAP may also be a session log with 'scene: frame N category name' lines (written by
                  older builds at each change of the scene classifier's result: frame N, the N-th
                  field, is the first of that scene, which lasts until the next line's frame - 1;
                  the last one to the log's last frame). Without --scenes, a first RUN whose log has
                  scene: lines is its own map; '--scenes none' turns that off.
  --scene-min N   with scene: lines: runs shorter than N fields go into a neighbour (one of the same
                  category if there is one, else the previous one), as the host's SA_SCENELOG map
                  does (default 8; 1 keeps every change). The host replay's map stays the
                  authoritative one: the 3DS lines come from the same rules on the same state.
  --start N       first frame (default 1)
  --end N         last frame. Default: the replay's length, from the log's 'sys: replay ...
                  session_end N', else from a replay the tool knows by
                  its fnv (play3: 31,835), else --replay, else the scene map's last frame, else all.
  --replay LOG    the replayed session log (its last perf:/end: frame is the end)
  --labels a,b    names for the runs (default: the file name without _log.txt)
  --per-second    use the per-second figures for every run (to compare with runs that have no
                  per-field file on equal terms; automatic when compared runs differ)
  --per-scene     also one row per scene of the map
  --csv FILE      also write every table row to FILE
  --stamps        also the logic/draw stamps of a hardware-test run (frames.csv columns st_*,
                  docs/CONSOLE_TESTING.md "Stamps"): per category the time of a game frame split into the guest/native
                  run (sh4_run), the device clock (dc_fast_advance), the runtime's field work and the platform's, the
                  calls and spin passes, and a table of the intervals between the stamped events (^ the field's start,
                  r sh4_run called, F/S/K/W/P/B/I/A/Q/Y/O the stop that ended it, e/g the game's frame/step wait
                  entry, R/T STARTRENDER and its handler's end, $ the field's end) with their time per game frame

Frame numbers: frame N is the N-th emulated field (1-based), the numbering of the hash:, perf:,
bench: and check: lines and of the host runner's frame dumps.

Definitions (per-field file, the default)
  field      one emulated video field: 1/59.945 s of game time in the game's 60 Hz mode (1/50 s in
             its 50 Hz mode, the first ~206 fields of a boot). Its time is its 'work': 3DS time
             without logging, SD flushes, hashes, screenshots, saves and sleep (the time bench:
             lines add up as work).
  avg fps    fields / total work time: emulated fields per 3DS second (full speed 59.945).
  game frame two consecutive fields, non-overlapping, paired from the first frame of each scene
             (or of each stretch of unmapped frames; a scene's odd last field is in the averages
             but in no game frame). The game draws a new picture every 2 fields in most scenes, so
             each game frame holds one render field and one cheap field however the pairs fall,
             and the alternating fields do not dominate the lows.
  1% low     with W game frames in the category, the k = ceil(W / 100) slowest of them (largest
             work time): 1% low = 2k / (their total work time), in emulated fields per 3DS second.
             So it is the average fps over the slowest 1% of game frames (by count), not the fps
             of the single game frame at the 99th percentile.
  0.1% low   the same with k = ceil(W / 1000). Fewer than 100 (1000) game frames: the slowest one.
  full%      share of the category's game frames whose two fields took at most 2/59.9 s
             (= 33.39 ms) of 3DS work time, i.e. >= 59.9 emulated fps (50 Hz-mode fields: the same
             speed, >= 49.96 fps). Every game frame is the same game time, so this is also the
             share of game time that ran at full speed.
  game fps   the game's own frame rate equivalent of avg / 1% / 0.1%: half the emulated fps,
             capped at 30 (29.97 at full speed in the 60 Hz mode).
  max ms     the slowest single field (work, ms).
  fps60      fields the 60 fps option (config fps60, core fps60.h) ran in its converted cadence draw
             a picture each: there every field is a game frame of its own (a unit of 1 field; the
             1% low, full% and game fps count them so: game fps = the emulated fps there, capped at
             60). Known from the per-field file's flags (bit 26), else from the log's 'fps60: field F
             ... cadence' switch lines. A category mixing both counts game fps as game frames per
             second (cap 30 x 2 x game frames / fields).

Per second (runs without a per-field file, e.g. Azahar runs up to run58)
  Each perf: line covers the fields since the previous one (about one second of 3DS time); its
  ftavg is their mean work time and ftmax the slowest of them. A second's work = ftavg x fields.
  avg fps      fields / total work, every field counted at its second's ftavg: the same quantity
               as above (ftavg is rounded to 0.1 ms: under 0.5% at 30 fps). The header compares
               the total with the bench: lines.
  1%low(1s)    the k = ceil(S / 100) slowest of the category's S seconds (by their own fps):
               their fields / their work. Each second goes to the category holding most of its
               fields. NOT the same as the game-frame 1% low: a second averages 30-100 game frames
               and hides single slow ones; with fewer than 100 seconds it is the slowest second.
  0.1%low(1s)  k = ceil(S / 1000).
  full%(1s)    share of the category's fields in seconds that averaged >= 59.9 fps.
  game fps, max ms: as above (max ms = the largest ftmax).

Several runs: the first is the reference; each other run gets the % change per category
(full%: the difference in percentage points).

After an Azahar run of the benchmark build, copy bench_frames.csv (it sits next to the log: sdmc:/3ds/sarecomp/,
or the hardware test's run folder) next to the copied log as <tag>_bench_frames.csv.
"""
import argparse, csv, math, os, re, sys

FULL_FPS = 59.9            # threshold of a full-speed game frame in the 60 Hz mode
NTSC_FIELD_HZ = 59.945     # fields per emulated second in the game's 60 Hz mode
CPU_HZ = 200000000         # SH-4 clock: field cycles -> emulated seconds
FCYC60, FCYC50 = 3336375, 4000000
CATS = ["movie", "cutscene", "gameplay", "menu/loading", "saving"]
CAT_ALIAS = {"movie": "movie", "cutscene": "cutscene", "gameplay": "gameplay", "menu": "menu/loading",
             "loading": "menu/loading", "menu/loading": "menu/loading", "saving": "saving"}
UNMAPPED = "unmapped"
# Replays known by the fnv of their bytes (sys: replay ... fnv X) for logs without session_end.
KNOWN_REPLAYS = {"2A80E98C": ("play3", 31835)}


def die(msg):
    sys.exit("benchreport: " + msg)


# ---------------------------------------------------------------- inputs

class Scene:
    def __init__(self, a, b, cat, name, line):
        self.a, self.b, self.cat, self.name, self.line = a, b, cat, name, line


MIN_RUN = 8                # scene: lines: runs shorter than this are merged (host scenelog.c's MIN_RUN)
FRAME_LINE = re.compile(r"[a-z0-9_]+: frame (\d+)")


def has_scene_lines(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return any(line.startswith("scene: frame ") for line in f)


def merge_short_runs(runs, min_run):
    """runs: [[a, b, cat, name, line]] in order, contiguous. The rules of the host's scenelog_close():
    the shortest run under min_run fields (the first of equal ones) goes into a neighbour, one of the
    same category if there is one (the previous first), else the previous one, else the next one; the
    neighbour keeps its category and name. Then neighbours left with the same category and name merge."""
    while len(runs) > 1:
        best, bl = None, min_run
        for i, r in enumerate(runs):
            if r[1] - r[0] + 1 < bl:
                best, bl = i, r[1] - r[0] + 1
        if best is None:
            break
        i = best
        same_prev = i > 0 and runs[i - 1][2] == runs[i][2]
        same_next = i + 1 < len(runs) and runs[i + 1][2] == runs[i][2]
        j = i - 1 if same_prev else i + 1 if same_next else i - 1 if i > 0 else i + 1
        runs[j][0] = min(runs[j][0], runs[i][0])
        runs[j][1] = max(runs[j][1], runs[i][1])
        del runs[i]
    i = 1
    while i < len(runs):
        if runs[i][2] == runs[i - 1][2] and runs[i][3] == runs[i - 1][3]:
            runs[i - 1][1] = max(runs[i - 1][1], runs[i][1])
            del runs[i]
        else:
            i += 1
    return runs


def scenes_from_log(path, min_run=MIN_RUN):
    """Scenes from a session log's 'scene: frame N category name' change lines."""
    changes, last = [], 0
    with open(path, encoding="utf-8", errors="replace") as f:
        for no, line in enumerate(f, 1):
            m = FRAME_LINE.match(line)
            if not m:
                continue
            fr = int(m.group(1))
            last = max(last, fr)
            if not line.startswith("scene: frame "):
                continue
            p = line.rstrip("\n").split(None, 4)
            if len(p) < 4:
                continue                        # cut short by the end of the log
            cat = p[3].lower()                  # merged on the raw category, as the host does
            if cat not in CAT_ALIAS or "/" in cat:
                print("warning: %s:%d: unknown scene category %r, line ignored" % (path, no, p[3]), file=sys.stderr)
                continue
            changes.append((fr, cat, p[4].strip() if len(p) > 4 else p[3], no))
    if not changes:
        die("%s: no scene: lines" % path)
    runs = []
    for k, (fr, cat, name, no) in enumerate(changes):
        b = changes[k + 1][0] - 1 if k + 1 < len(changes) else max(last, fr)
        if b < fr:
            continue                            # replaced at the same frame
        if runs and runs[-1][2] == cat and runs[-1][3] == name and runs[-1][1] + 1 == fr:
            runs[-1][1] = b
        else:
            runs.append([fr, b, cat, name, no])
    if min_run > 1:
        runs = merge_short_runs(runs, min_run)
    return [Scene(a, b, CAT_ALIAS[cat], name, no) for a, b, cat, name, no in runs]


def read_scenes(path, min_run=MIN_RUN):
    if has_scene_lines(path):
        return scenes_from_log(path, min_run)
    scenes = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for no, raw in enumerate(f, 1):
            s = raw.split("#", 1)[0].strip()
            if not s:
                continue
            p = s.split(None, 3)
            if len(p) < 3:
                die("%s:%d: expected 'start end category name'" % (path, no))
            try:
                a, b = int(p[0]), int(p[1])
            except ValueError:
                die("%s:%d: frames must be integers" % (path, no))
            cat = CAT_ALIAS.get(p[2].lower())
            if cat is None:
                die("%s:%d: unknown category %r (movie, cutscene, gameplay, menu, loading, saving)" % (path, no, p[2]))
            if b < a:
                die("%s:%d: end %d before start %d" % (path, no, b, a))
            scenes.append(Scene(a, b, cat, p[3] if len(p) > 3 else p[2], no))
    scenes.sort(key=lambda s: (s.a, s.b))
    for x, y in zip(scenes, scenes[1:]):
        if y.a <= x.b:
            print("warning: scenes overlap: line %d (%d-%d) and line %d (%d-%d); the overlap goes to the first"
                  % (x.line, x.a, x.b, y.line, y.a, y.b), file=sys.stderr)
    return scenes


def segments(scenes, start, end):
    """[(a, b, cat, scene or None)]: the scenes clipped to [start, end] and the unmapped stretches, in order."""
    out = []
    pos = start
    for s in scenes:
        a, b = max(s.a, pos), min(s.b, end)
        if a > b:
            continue
        if a > pos:
            out.append((pos, a - 1, UNMAPPED, None))
        out.append((a, b, s.cat, s))
        pos = b + 1
    if pos <= end:
        out.append((pos, end, UNMAPPED, None))
    return out


class Run:
    def __init__(self, path, frames_path, label):
        if os.path.isdir(path):
            path = os.path.join(path, "log.txt")
        if not os.path.exists(path):
            die("no such log: %s" % path)
        self.log = path
        base = os.path.basename(path)
        self.label = label or (base[:-8] if base.endswith("_log.txt") else
                               os.path.basename(os.path.dirname(os.path.abspath(path))) if base == "log.txt" else
                               os.path.splitext(base)[0])
        self.perf = []          # (frame, ftavg ms, ftmax ms)
        self.bench = []         # (frame, work s)
        self.video = []         # (frame, cycles per field) from 'video: frame N ... cycles_per_field C'
        self.session_end = None
        self.replay_fnv = None
        self.bf_lines = []      # benchframes: lines (cost)
        self.perf_synth = False # perf records made from the per-field file (a log without perf: lines)
        self.build = "?"
        self.mode60 = True
        self.f60_sw = []        # (1-based field, on) from the 60 fps option's switch lines
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("fps60: field "):
                    # 'fps60: field F line L cadence 1,1 from 2,2 ...' (inside field F, 0-based: the F+1-th);
                    # 'fps60: field F cadence 2,1 set by the game (was ours: 1,1)'
                    m = re.match(r"fps60: field (\d+) (?:line \d+ )?cadence (\d),(\d)", line)
                    if m:
                        self.f60_sw.append((int(m.group(1)) + 1, m.group(2) == "1" and m.group(3) == "1"
                                            and " from " in line))
                    continue
                if line.startswith("perf: frame "):
                    m = re.match(r"perf: frame (\d+) .*? ftavg ([0-9.]+) ftmax ([0-9.]+)", line)
                    if m:
                        self.perf.append((int(m.group(1)), float(m.group(2)), float(m.group(3))))
                elif line.startswith("bench: frame "):
                    m = re.match(r"bench: frame (\d+) at [0-9.]+ s work ([0-9.]+) s", line)
                    if m:
                        self.bench.append((int(m.group(1)), float(m.group(2))))
                elif line.startswith("video: "):
                    m = re.search(r"frame (\d+) .*cycles_per_field (\d+)", line)
                    if m:
                        self.video.append((int(m.group(1)), int(m.group(2))))
                    m = re.match(r"video: mode (\d+)", line)
                    if m:
                        self.mode60 = m.group(1) == "60"
                elif line.startswith("sys: replay bytes"):
                    m = re.search(r"fnv (\S+)", line)
                    if m:
                        self.replay_fnv = m.group(1).upper()
                    m = re.search(r"session_end (\d+)", line)
                    if m and int(m.group(1)) > 0:
                        self.session_end = int(m.group(1))
                elif line.startswith("sys: build "):
                    self.build = line[len("sys: build "):].split(" flags")[0].strip()
                elif line.startswith("benchframes: "):
                    self.bf_lines.append(line.strip())
        explicit = bool(frames_path and frames_path != "-")
        self.frames_path = frames_path if explicit else self._find_frames()
        self.work = {}          # frame -> work seconds
        self.fcyc = {}          # frame -> emulated cycles
        self.f60 = set()        # frames in the 60 fps option's converted cadence (one field per game frame)
        self.f60_flags = False  # the per-field file has the flag (bit 26) set somewhere
        self.tick_hz = None
        self.frames_build = None
        self.stamps = {}        # frame -> (emu, run, adv, fix, nrun, nadv, pf, ps, pk, po, reads, events) in us (st_* columns)
        if self.frames_path:
            self._read_frames(self.frames_path)
        if not self.f60_flags and self.f60_sw and self.work:   # from the switch lines
            on, k, sw = False, 0, sorted(self.f60_sw)
            for fr in sorted(self.work):
                while k < len(sw) and sw[k][0] < fr:
                    on = sw[k][1]
                    k += 1
                if on:
                    self.f60.add(fr)
        # a per-field file left on the SD card by an earlier build: not this run's
        fb = self.frames_build
        if (self.frames_path and fb and not fb.startswith("host") and self.build != "?" and fb != self.build):
            msg = "%s: %s is from build %s, the log from build %s" % (self.label, self.frames_path, fb, self.build)
            if explicit:
                print("warning: " + msg, file=sys.stderr)
            else:
                print("warning: %s: not used" % msg, file=sys.stderr)
                self.frames_path, self.work, self.fcyc = None, {}, {}
                if self.perf_synth:
                    self.perf, self.perf_synth = [], False

    def _find_frames(self):
        d, base = os.path.split(self.log)
        if base.endswith("_log.txt"):
            cands = [base[:-8] + "_bench_frames.csv", base[:-8] + "_frames.csv"]
        else:
            cands = ["bench_frames.csv", "frames.csv"]
        for c in cands:
            p = os.path.join(d, c)
            if os.path.exists(p):
                return p
        return None

    def _fcyc_at(self, fr):
        c = None
        for f, cyc in self.video:      # few entries
            if f < fr:
                c = cyc
        if c is None:
            c = FCYC60 if self.mode60 else FCYC50
        return c

    def _read_frames(self, path):
        cols = None
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("#"):
                    m = re.search(r"tick_hz (\d+)", line)
                    if m:
                        self.tick_hz = int(m.group(1))
                    m = re.search(r" build (.*?) tick_hz", line)
                    if m:
                        self.frames_build = m.group(1).strip()
                    continue
                if cols is None:
                    cols = line.strip().split(",")
                    need = ("frame", "work") if "work" in cols else ("frame", "wall", "excl", "sleep")
                    missing = [c for c in need if c not in cols]
                    if missing:
                        die("%s: no column(s) %s" % (path, ",".join(missing)))
                    ix = {c: cols.index(c) for c in cols}
                    continue
                p = line.rstrip("\n").split(",")
                if len(p) < len(cols):
                    continue                # a line cut short by the end of the run
                try:
                    fr = int(p[ix["frame"]])
                    if "work" in ix:
                        w = int(p[ix["work"]])
                    else:
                        w = int(p[ix["wall"]]) - int(p[ix["excl"]]) - int(p[ix["sleep"]])
                        w = max(w, 0)
                    c = int(p[ix["fcyc"]]) if "fcyc" in ix else 0
                    fl = int(p[ix["flags"]], 16) if "flags" in ix else 0
                except ValueError:
                    continue
                self.work[fr] = w
                if "st_ev" in ix:
                    try:
                        g = lambda n: int(p[ix[n]])
                        self.stamps[fr] = (g("emu"), g("st_run"), g("st_adv"), g("st_fix"), g("st_nrun"), g("st_nadv"),
                                           g("st_pf"), g("st_ps"), g("st_pk"), g("st_po"), g("st_rd"), p[ix["st_ev"]])
                    except (ValueError, KeyError):
                        pass
                if fl & (1 << 26):      # F_FPS60: the field ran in the 60 fps option's converted cadence
                    self.f60.add(fr)
                    self.f60_flags = True
                if c:
                    self.fcyc[fr] = c
        if not self.tick_hz:
            die("%s: no tick_hz in the header" % path)
        for fr in self.work:
            self.work[fr] /= self.tick_hz
        if not self.fcyc:   # frames.csv: from the log's video: lines
            for fr in self.work:
                self.fcyc[fr] = self._fcyc_at(fr)
        if not self.work:
            print("warning: %s has no frame lines; using the perf: lines" % path, file=sys.stderr)
            self.frames_path = None
        elif not self.perf:     # (host logs) per-second records from the fields: chunks of >= 1 s of work
            n, t, mx = 0, 0.0, 0.0
            for fr in sorted(self.work):
                w = self.work[fr]
                n, t, mx = n + 1, t + w, max(mx, w)
                if t >= 1.0:
                    self.perf.append((fr, t * 1000.0 / n, mx * 1000.0))
                    n, t, mx = 0, 0.0, 0.0
            if n:
                self.perf.append((fr, t * 1000.0 / n, mx * 1000.0))
            self.perf_synth = True


# ---------------------------------------------------------------- statistics

def low(units, frac, game=False):
    """units: [(fields, work s)]; the slowest ceil(n * frac) by fields/work: their fields / their work
    (game: the slowest by work per game frame, so one-field and two-field game frames rank right:
    their count / their work, game frames per second)."""
    if not units:
        return None
    k = max(1, math.ceil(len(units) * frac))
    if game:
        worst = sorted(units, key=lambda u: -u[1])[:k]
    else:
        worst = sorted(units, key=lambda u: u[0] / u[1] if u[1] > 0 else float("inf"))[:k]
    w = sum(u[1] for u in worst)
    if game:
        return min(30.0 * 2 * k / sum(u[0] for u in worst), k / w) if w > 0 else None
    return sum(u[0] for u in worst) / w if w > 0 else None


class Stat:
    def __init__(self):
        self.frames = 0
        self.time = 0.0
        self.emu = 0.0
        self.units = []         # game frames (2, work) or seconds (fields, work)
        self.full = 0           # per frame: full-speed game frames; per second: fields in full-speed seconds
        self.maxms = 0.0
        self.singles = 0        # game frames of one field (the 60 fps option's cadence)

    def row(self, per_second):
        avg = self.frames / self.time if self.time > 0 else None
        l1, l01 = low(self.units, 0.01), low(self.units, 0.001)
        if per_second:
            full = 100.0 * self.full / self.frames if self.frames else None
        else:
            full = 100.0 * self.full / len(self.units) if self.units else None
        g = lambda v: None if v is None else min(30.0, v / 2)
        ga, gl1, gl01 = g(avg), g(l1), g(l01)
        if not per_second and self.singles:     # the 60 fps option: game frames of one field among them
            uf = sum(u[0] for u in self.units)
            ga = min(30.0 * 2 * len(self.units) / uf, len(self.units) / sum(u[1] for u in self.units)) if uf else None
            gl1, gl01 = low(self.units, 0.01, True), low(self.units, 0.001, True)
        return {"frames": self.frames, "time_s": self.time, "units": len(self.units), "avg_fps": avg, "low1": l1,
                "low01": l01, "full_pct": full, "game_avg": ga, "game_low1": gl1, "game_low01": gl01,
                "max_ms": self.maxms, "speed": self.emu / self.time if self.time > 0 else None,
                "fps60_fields": self.singles}


def stats_per_frame(run, segs):
    st = {}
    hz_full = FULL_FPS / NTSC_FIELD_HZ           # speed (emulated s / 3DS s) of a 59.9 fps game frame
    for a, b, cat, sc in segs:
        keys = [cat, "all"] + ([("scene", sc)] if sc else [])
        ss = [st.setdefault(k, Stat()) for k in keys]
        prev = None                             # first field of an open game frame
        for fr in range(a, b + 1):
            w = run.work.get(fr)
            if w is None:
                prev = None                     # a gap restarts the pairing
                continue
            e = run.fcyc.get(fr, FCYC60) / CPU_HZ
            for s in ss:
                s.frames += 1
                s.time += w
                s.emu += e
                s.maxms = max(s.maxms, w * 1000)
            if fr in run.f60:                   # a picture every field: a game frame of its own
                prev = None                     # an open pair before it: its field is in no game frame
                for s in ss:
                    s.units.append((1, w))
                    s.singles += 1
                    if w > 0 and e / w >= hz_full - 1e-12:
                        s.full += 1
                continue
            if prev is None:
                prev = (w, e)
                continue
            tw, te = prev[0] + w, prev[1] + e
            prev = None
            for s in ss:
                s.units.append((2, tw))
                if tw > 0 and te / tw >= hz_full - 1e-12:
                    s.full += 1
    return st


def stats_per_second(run, segs, start, end):
    """The perf: lines: each covers (previous frame, frame]; every field at its second's ftavg."""
    st = {}
    prev = 0
    for fr, ftavg, ftmax in run.perf:
        a, b = max(prev + 1, start), min(fr, end)
        lo = prev
        prev = fr
        if a > b:
            if lo >= end:
                break
            continue
        w = ftavg / 1000.0
        fps = 1000.0 / ftavg if ftavg > 0 else float("inf")
        count = {}                               # key -> fields of this second in it
        for sa, sb, cat, sc in segs:
            n = min(b, sb) - max(a, sa) + 1
            if n <= 0:
                continue
            for k in [cat, "all"] + ([("scene", sc)] if sc else []):
                count[k] = count.get(k, 0) + n
        if not count:
            continue
        for k, n in count.items():
            s = st.setdefault(k, Stat())
            s.frames += n
            s.time += n * w
            s.emu += n * FCYC60 / CPU_HZ
            s.maxms = max(s.maxms, ftmax)
            if fps >= FULL_FPS:
                s.full += n
        # the second's fps unit goes to the category (and scene) holding most of its fields
        nf = b - a + 1
        cats = {k: n for k, n in count.items() if isinstance(k, str) and k != "all"}
        if cats:
            best = max(cats.items(), key=lambda kv: kv[1])[0]
            st[best].units.append((nf, nf * w))
        st["all"].units.append((nf, nf * w))
        scs = {k: n for k, n in count.items() if not isinstance(k, str)}
        if scs:
            best = max(scs.items(), key=lambda kv: kv[1])[0]
            st[best].units.append((nf, nf * w))
    return st


# ---------------------------------------------------------------- stamps

STOPS = "FSKWPBIAQYO"       # the codes that end a sh4_run (fast.c); the interval after one is the device clock's
EV_RE = re.compile(r"([A-Za-z])(\d+)(?::(\d+))?(?:\+(\d+))?$")


def parse_events(text, emu):
    """'r12/F34:5678/R40' -> [(code, us, instructions)] with ^ (the field's start) at 0 and $ (its end) at emu added;
    dropped = events not kept"""
    ev, dropped = [("^", 0, 0)], 0
    if text and text != "-":
        for tok in text.split("/"):
            m = EV_RE.match(tok)
            if not m:
                continue
            ev.append((m.group(1), int(m.group(2)), int(m.group(3) or 0)))
            dropped += int(m.group(4) or 0)
    ev.append(("$", max(emu, ev[-1][1]), 0))
    return ev, dropped


def stamp_tables(run, segs, top=14):
    """Per category: where the time of a game frame goes (the stamps), and the intervals between the stamped events."""
    if not run.stamps:
        print("\n   no st_* columns in %s (not a hardware-test run, or whereprof=0)" % (run.frames_path or "frames.csv"))
        return
    cats = {}
    for a, b, cat, sc in segs:
        for fr in range(a, b + 1):
            st = run.stamps.get(fr)
            if st is None or fr not in run.work:
                continue
            emu, rn, ad, fx, nr, na, pf, ps, pk, po, rd, evs = st
            d = cats.setdefault(cat, {"f": 0, "work": 0.0, "emu": 0, "run": 0, "adv": 0, "fix": 0, "nr": 0, "na": 0,
                                      "pf": 0, "ps": 0, "pk": 0, "po": 0, "rd": 0, "drop": 0, "pairs": {}, "sr": [0, 0]})
            d["f"] += 1
            d["work"] += run.work[fr] * 1e6
            for k, v in (("emu", emu), ("run", rn), ("adv", ad), ("fix", fx), ("nr", nr), ("na", na), ("pf", pf), ("ps", ps),
                         ("pk", pk), ("po", po), ("rd", rd)):
                d[k] += v
            ev, dr = parse_events(evs, emu)
            d["drop"] += dr
            for (c1, t1, n1), (c2, t2, n2) in zip(ev, ev[1:]):
                kind = "wait" if c1 in STOPS else "fix" if c1 == "^" else "run"
                if c1 == "^" and c2 != "r":
                    kind = "run"
                if not (c1 == "r" and c2 in STOPS):
                    n2 = 0          # the instruction count of a stop covers its whole run: only r>stop pairs use it
                e = d["pairs"].setdefault((c1 + ">" + c2, kind), [0, 0, 0])
                e[0] += 1
                e[1] += t2 - t1
                e[2] += n2
                if c1 == "R" and c2 == "T":
                    d["sr"][0] += 1
                    d["sr"][1] += t2 - t1
    order_ = [c for c in CATS if c in cats] + [c for c in cats if c not in CATS]
    print("\n   stamps (hardware test; ms per game frame = two fields; run = inside sh4_run, adv = inside dc_fast_advance,"
          " fix = the runtime's field begin and end, rest = emu minus those, plat = work minus emu)")
    print("   %-13s %6s %7s %7s %7s %7s %7s %7s %7s | %6s %6s %6s %6s %6s %6s" % (
        "category", "gframes", "work", "emu", "run", "adv", "fix", "rest", "plat", "runs", "advs", "p.frm", "p.stp", "p.rnd",
        "reads"))
    for c in order_:
        d = cats[c]
        gf = d["f"] / 2.0
        ms = lambda us: us / 1000.0 / gf
        rest = d["emu"] - d["run"] - d["adv"] - d["fix"]
        print("   %-13s %6.0f %7.2f %7.2f %7.2f %7.2f %7.2f %7.2f %7.2f | %6.2f %6.2f %6.2f %6.2f %6.2f %6.1f" % (
            c, gf, ms(d["work"]), ms(d["emu"]), ms(d["run"]), ms(d["adv"]), ms(d["fix"]), ms(rest), ms(d["work"] - d["emu"]),
            d["nr"] / gf, d["na"] / gf, d["pf"] / gf, d["ps"] / gf, d["pk"] / gf, d["rd"] / gf))
    for c in order_:
        d = cats[c]
        gf = d["f"] / 2.0
        tot = d["work"] / gf if gf else 0.0
        print("\n   intervals between stamped events, %s (%d fields; per game frame; wait = after a stop: the device clock, an"
              " interrupt taken, the field's end; run = guest, native and host work inside sh4_run; fix = field begin;"
              " %d events dropped)" % (c, d["f"], d["drop"]))
        print("   %-8s %-5s %8s %9s %10s %6s %9s" % ("pair", "kind", "n/gf", "mean us", "ms/gf", "%work", "ns/insn"))
        for (pair, kind), (n, us, ins) in sorted(d["pairs"].items(), key=lambda kv: -kv[1][1])[:top]:
            print("   %-8s %-5s %8.2f %9.1f %10.3f %6.1f %9s" % (pair, kind, n / gf, us / n, us / 1000.0 / gf,
                                                                100.0 * us / gf / tot if tot else 0.0,
                                                                "%.1f" % (1000.0 * us / ins) if ins and kind == "run" else "-"))
        if d["sr"][0]:
            print("   STARTRENDER handler (R>T, the TA parse, sort, render build and a present inside the hook): %.2f ms each,"
                  " %.2f a game frame" % (d["sr"][1] / d["sr"][0] / 1000.0, d["sr"][0] / gf))
        # the logic/draw view (S3-22): the game's step wait entry (g) ends a logic step, the frame wait entry (e) ends the last one
        # and the frame's passes; the draw is in step 0 (the game draws at i == 0), so step 0 + draw minus step 1 is the draw if
        # both steps cost the same logic. Only where the game steps through GameFrame (gameplay; cutscenes have no g).
        into_g = sum(v[1] for (pr, k), v in d["pairs"].items() if pr.endswith(">g") and k == "run")
        g_to_e = d["pairs"].get(("g>e", "run"), [0, 0, 0])[1]
        if into_g and g_to_e:
            hook = d["sr"][1] if d["sr"][0] else 0
            print("   logic/draw (per game frame, wall time inside sh4_run with the host work nested in it): step 0 with the draw %.2f ms (run start to the"
                  " step wait entry), step 1 with the frame's passes %.2f ms (step wait entry to frame wait entry), so the draw is about"
                  " %.2f ms if both steps do the same logic; the render hook %.2f ms (inside the run)" % (
                      into_g / 1000.0 / gf, g_to_e / 1000.0 / gf, (into_g - g_to_e) / 1000.0 / gf, hook / 1000.0 / gf))


# ---------------------------------------------------------------- output

def fmt(v, spec="%.1f", none="-"):
    return none if v is None else spec % v


def pct(a, b):
    if a is None or b is None or a == 0:
        return "-"
    return "%+.1f%%" % (100.0 * (b - a) / a)


HEAD_F = ("%-13s %7s %8s %7s %7s %8s %6s  %5s %5s %5s %7s"
          % ("category", "frames", "time_s", "avg", "1%low", "0.1%low", "full%", "g.avg", "g.1%", "g.0.1%", "max_ms"))
HEAD_S = ("%-13s %7s %8s %7s %9s %11s %8s  %5s %7s %9s %7s"
          % ("category", "frames", "time_s", "avg", "1%low(1s)", "0.1%low(1s)", "full%(1s)", "g.avg", "g.1%(1s)",
             "g.0.1%(1s)", "max_ms"))


def line_row(name, r, per_second):
    if per_second:
        return ("%-13s %7d %8.1f %7s %9s %11s %8s  %5s %7s %9s %7s"
                % (name, r["frames"], r["time_s"], fmt(r["avg_fps"]), fmt(r["low1"]), fmt(r["low01"]), fmt(r["full_pct"]),
                   fmt(r["game_avg"]), fmt(r["game_low1"]), fmt(r["game_low01"]), fmt(r["max_ms"])))
    return ("%-13s %7d %8.1f %7s %7s %8s %6s  %5s %5s %5s %7s"
            % (name, r["frames"], r["time_s"], fmt(r["avg_fps"]), fmt(r["low1"]), fmt(r["low01"]), fmt(r["full_pct"]),
               fmt(r["game_avg"]), fmt(r["game_low1"]), fmt(r["game_low01"]), fmt(r["max_ms"])))


def order(st, mapped):
    keys = [c for c in CATS if c in st]
    if UNMAPPED in st and mapped:
        keys.append(UNMAPPED)
    keys.append("all")
    return keys


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                 usage=argparse.SUPPRESS)
    ap.add_argument("runs", nargs="+", help=argparse.SUPPRESS)
    ap.add_argument("--frames", action="append", default=[], help=argparse.SUPPRESS)
    ap.add_argument("--scenes", help=argparse.SUPPRESS)
    ap.add_argument("--scene-min", type=int, default=MIN_RUN, help=argparse.SUPPRESS)
    ap.add_argument("--start", type=int, default=1, help=argparse.SUPPRESS)
    ap.add_argument("--end", type=int, help=argparse.SUPPRESS)
    ap.add_argument("--replay", help=argparse.SUPPRESS)
    ap.add_argument("--labels", help=argparse.SUPPRESS)
    ap.add_argument("--per-second", action="store_true", help=argparse.SUPPRESS)
    ap.add_argument("--per-scene", action="store_true", help=argparse.SUPPRESS)
    ap.add_argument("--csv", help=argparse.SUPPRESS)
    ap.add_argument("--stamps", action="store_true", help=argparse.SUPPRESS)
    a = ap.parse_args()
    if a.frames and len(a.frames) != len(a.runs):
        die("--frames given %d times for %d runs ('-' = automatic)" % (len(a.frames), len(a.runs)))
    labels = a.labels.split(",") if a.labels else []
    runs = [Run(p, a.frames[i] if a.frames else None, labels[i] if i < len(labels) else None)
            for i, p in enumerate(a.runs)]
    scenes = []
    if a.scenes and a.scenes != "none":
        scenes = read_scenes(a.scenes, a.scene_min)
    elif not a.scenes and has_scene_lines(runs[0].log):
        scenes = scenes_from_log(runs[0].log, a.scene_min)
        print("note: scene map from the scene: lines of %s (%d scenes; --scenes none: no map)"
              % (runs[0].log, len(scenes)))

    replay_end = None
    if a.replay:
        with open(a.replay, encoding="utf-8", errors="replace") as f:
            for line in f:
                m = re.match(r"(?:perf|end): frame (\d+)", line)
                if m:
                    replay_end = max(replay_end or 0, int(m.group(1)))
    per_second = a.per_second or any(not r.frames_path for r in runs)
    if per_second and not a.per_second and any(r.frames_path for r in runs):
        print("note: %s without a per-field file: every run is reported per second for a fair comparison"
              % ", ".join(r.label for r in runs if not r.frames_path))
    tables = []
    for r in runs:
        how = "?"
        if a.end:
            end, how = a.end, "--end"
        elif r.session_end:
            end, how = r.session_end, "replay session_end"
        elif r.replay_fnv in KNOWN_REPLAYS:
            end, how = KNOWN_REPLAYS[r.replay_fnv][1], "known replay %s (fnv %s)" % (KNOWN_REPLAYS[r.replay_fnv][0], r.replay_fnv)
        elif replay_end:
            end, how = replay_end, "--replay"
        elif scenes:
            end, how = scenes[-1].b, "scene map"
        else:
            end, how = None, "all data"
        have = max(r.work) if (r.frames_path and not per_second) else (r.perf[-1][0] if r.perf else 0)
        if end is None:
            end = have
        if have < end:
            print("warning: %s: data ends at frame %d, before the end %d (%s)" % (r.label, have, end, how), file=sys.stderr)
        segs = segments(scenes, a.start, min(end, have))
        st = stats_per_second(r, segs, a.start, end) if per_second else stats_per_frame(r, segs)
        if "all" not in st:
            die("%s: no frames in %d-%d" % (r.label, a.start, end))
        src = os.path.basename(r.log) + (" + " + os.path.basename(r.frames_path) if r.frames_path and not per_second else "")
        print("\n== %s  (%s; build %s)" % (r.label, src, r.build))
        print("   frames %d-%d (end: %s); %s" % (a.start, min(end, have), how,
              "per second: perf: lines (no per-field file)" if not r.frames_path else
              "per second: 1-s chunks of the per-field file (no perf: lines)" if per_second and r.perf_synth else
              "per second: perf: lines (forced)" if per_second else
              "per field, %d game frames" % len(st["all"].units) +
              ("" if per_second or not st["all"].singles else
               ", %d of them one-field (fps60 cadence, from the %s)" % (st["all"].singles,
                                                                       "per-field flags" if r.f60_flags else "switch lines"))))
        marks = [(f, w) for f, w in r.bench if f <= min(end, have)]
        if marks and marks[-1][1] > 0:          # the total work against the last bench: line inside the range
            bf, bw = marks[-1]
            if per_second:
                tot, pv = 0.0, 0
                for fr, ftavg, _ in r.perf:
                    if pv >= bf:
                        break
                    tot += (min(fr, bf) - pv) * ftavg / 1000.0
                    pv = fr
                what = "perf: ftavg x fields"
            else:
                tot = sum(w for f, w in r.work.items() if f <= bf)
                what = "per-field work"
            print("   check: %s to frame %d = %.2f s, bench: line %.2f s (%+.2f%%)"
                  % (what, bf, tot, bw, 100.0 * (tot - bw) / bw))
        if r.bf_lines:
            print("   cost: " + r.bf_lines[-1])
        print("   " + (HEAD_S if per_second else HEAD_F))
        rows = {}
        for k in order(st, bool(scenes)):
            rows[k] = st[k].row(per_second)
            print("   " + line_row(k, rows[k], per_second))
        if a.per_scene and scenes:
            print("   per scene:")
            for sc in scenes:
                if ("scene", sc) in st:
                    rows[("scene", sc)] = st[("scene", sc)].row(per_second)
                    print("   " + line_row(("%d-%d" % (sc.a, sc.b))[:13], rows[("scene", sc)], per_second)
                          + "  " + sc.cat + " " + sc.name)
        if a.stamps:
            stamp_tables(r, segs)
        tables.append((r, rows))

    print("\n" + ("1%low(1s): per-second lows (no per-field data); see --help" if per_second else
                  "1% low = emulated fps over the slowest ceil(1%) of game frames (field pairs); see --help")
          + "; g.* = game fps (half, capped at 30; fps60 one-field game frames: the fps, capped at 60)")
    if len(tables) > 1:
        r0, rows0 = tables[0]
        for r, rows in tables[1:]:
            print("\n== change %s vs %s%s" % (r.label, r0.label, " (per-second lows)" if per_second else ""))
            sfx = "(1s)" if per_second else ""
            print("   %-13s %22s %22s %22s %22s" % ("category", "avg fps", "1% low" + sfx, "0.1% low" + sfx,
                                                   "full%" + sfx + " (pp)"))
            keys = [k for k in rows0 if k in rows]
            for k in keys:
                x, y = rows0[k], rows[k]
                name = k if isinstance(k, str) else ("%d-%d" % (k[1].a, k[1].b))[:13]
                cell = lambda m: "%6s ->%6s %7s" % (fmt(x[m]), fmt(y[m]), pct(x[m], y[m]))
                fp = "%6s ->%6s %7s" % (fmt(x["full_pct"]), fmt(y["full_pct"]), "-" if x["full_pct"] is None or
                                        y["full_pct"] is None else "%+.1f" % (y["full_pct"] - x["full_pct"]))
                print("   %-13s %22s %22s %22s %22s%s" % (name, cell("avg_fps"), cell("low1"), cell("low01"), fp,
                                                         "" if isinstance(k, str) else "  " + k[1].name))
    if a.csv:
        with open(a.csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["run", "category", "scene", "mode", "frames", "time_s", "units", "avg_fps", "low1", "low01",
                        "full_pct", "game_avg", "game_low1", "game_low01", "max_ms"])
            for r, rows in tables:
                for k, v in rows.items():
                    cat, scn = (k, "") if isinstance(k, str) else (k[1].cat, "%d-%d %s" % (k[1].a, k[1].b, k[1].name))
                    w.writerow([r.label, cat, scn, "per-second" if per_second else "per-field"] +
                               ["" if v[c] is None else ("%.4f" % v[c] if isinstance(v[c], float) else v[c])
                                for c in ("frames", "time_s", "units", "avg_fps", "low1", "low01", "full_pct", "game_avg",
                                          "game_low1", "game_low01", "max_ms")])


if __name__ == "__main__":
    main()
