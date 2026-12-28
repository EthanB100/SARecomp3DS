#!/usr/bin/env python3
"""fastcheck.py - the fast engine's gameplay check (docs/FASTCHECK.md).

Does a build that relaxes timing (the fast runtime, or the U1 research stand-in) play every gameplay step of
a recording the way the exact engine does? Runs the host runner (at most --slots at a time, below-normal priority),
compares the step logs, traces each first difference to bytes, a variable, a writer and a cause, classes it with the
rubric and writes a report with side-by-side pictures. Every output is game-derived: keep it outside the repository.

usage: python tools/research/fastcheck.py <command> [options]
  segments REC                    the gameplay segments of a recording (needs its R1 run, else the scene map only)
  run REC --runs r1,r2,r3,r5      run the host runner (r1 the exact reference, r2 per segment, r3 from boot, r5 demos)
  compare REC                     compare every test run with r1: divergences, presentation, audio, field ends
  triage REC                      steps 2-4 for each first divergence: RAM dumps, words, SA_WATCH writers (reruns)
  pictures REC                    side-by-side pictures (exact | test | pixels that differ) and contact sheets
  report REC                      report.md from the above
  passes REC                      two-pass r2: --line-engine (sound per line) against --engine (per field), per segment
  check REC                       run + compare + triage + pictures + report
  selftest                        exact against exact must be silent; planted divergences must be found and classed
REC: play3b, attract1, movie1, session (SA_SESSION's folder), or --log/--scenes/--frames for another recording.
options:
  --out DIR        the campaign folder (default: $FASTCHECK_OUT or ./fastcheck_out); runs in DIR/REC/<run>
  --exe EXE        the host runner (default: build/host/sarecomp-host.exe of the main checkout)
  --engine NAME    the test side: exact, exact-interp, u1, fast, fast-line (default u1, the stand-in)
  --engine-env "K=V,K=V"   added to the engine's r2 environment ({E}: the segment's first E point, {F}: its field)
  --free-env "K=V,K=V"     added to the engine's r3/r5 environment
  --segs i,j       only these segments (index from 0, as `segments` prints them)
  --post N         E points compared after a segment's end in r2 (default 300)
  --slots N        emulator processes at once (default 2)
  --audio          also capture and compare the audio (SA_WAV; about 180 KB per emulated second and run)
  --funcs PATH     the census function map (funcs.tsv) to name writer functions
  --trace DIR      the replay logs and scene maps (default: the main checkout's build/trace)
  --max-triage N   triage at most N divergences per run (default 3)
Exit code: 0 when the report has no class-3 item, 1 otherwise, 2 on a usage or run error.
"""
import json
import os
import re
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

try:
    import numpy as np
except ImportError:  # the page and audio comparisons need numpy
    np = None

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))  # localenv (tools/)
import localenv  # noqa: E402 (tools/localenv.py: tools/local.env and the snapshot folder)

localenv.load()
REPO = os.path.dirname(os.path.dirname(HERE))


def main_checkout():
    """The main checkout (worktrees share its build/trace and build/host)."""
    try:
        out = subprocess.run(["git", "-C", REPO, "rev-parse", "--git-common-dir"], capture_output=True, text=True).stdout.strip()
        if out:
            p = os.path.abspath(os.path.join(REPO, out))
            if os.path.basename(p) == ".git":
                return os.path.dirname(p)
    except OSError:
        pass
    return REPO


MAIN = main_checkout()
# an extra recorded session folder (log.txt, host/scenes.txt); tools/local.env
SESSION = os.environ.get("SA_SESSION", "")


def scene_map_end(path):
    """A session's length: the last field of its scene map (made by replaying the whole session); 0 if none."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            last = [ln for ln in f.read().splitlines() if ln.strip()][-1]
        return int(last.split()[1])
    except (OSError, IndexError, ValueError):
        return 0


RECS = {
    "play3b": {"log": "{trace}/play3b_log.txt", "scenes": "{trace}/play3_scenes.txt", "frames": 31835, "lock": True},
    "attract1": {"log": "{trace}/attract1_log.txt", "scenes": "{trace}/attract1_scenes.txt", "frames": 78000, "lock": False},
    "movie1": {"log": "{trace}/movie1_log.txt", "scenes": "{trace}/movie1_scenes.txt", "frames": 15000, "lock": False},
    "session": {"log": SESSION + "/log.txt", "scenes": SESSION + "/host/scenes.txt",
                "frames": scene_map_end(SESSION + "/host/scenes.txt") if SESSION else 0, "lock": True},
}
# The test side. r2: from the segment's first E point on ({E}, {F}: its field), the exact engine before it.
# free: r3 and r5 (from boot). exact-interp: the exact interpreter from the segment on (must be silent against r1).
# u1: the U1 research mode from the segment on (stepx SA_STEPX_U1_AT). fieldends: field ends are meaningful (a fast runtime ends a field only where the game waits).
# The fast runtime's switch names are the fast runtime's; --engine-env/--free-env override them.
ENGINES = {
    "exact": {"r2": {}, "free": {}, "fieldends": False},
    "exact-interp": {"r2": {"SA_STEPX_INTERP_AT": "{E}"}, "free": {"SA_NO_RECOMP": "1"}, "fieldends": False},
    "selftest": {"r2": {"SA_STEPX_INTERP_AT": "{E}"}, "free": {"SA_NO_RECOMP": "1"}, "fieldends": False},  # its report
    "u1": {"r2": {"SA_STEPX_U1_AT": "{E}"}, "free": {"SA_IRQ_SYNC": "1"}, "fieldends": False},
    "fast": {"r2": {"SA_FAST": "1", "SA_FAST_FROM_E": "{E}"}, "free": {"SA_FAST": "1"}, "fieldends": True},
    "fast-line": {"r2": {"SA_FAST": "1", "SA_FAST_FROM_E": "{E}", "SA_FAST_AICA": "line"},
                  "free": {"SA_FAST": "1", "SA_FAST_AICA": "line"}, "fieldends": True},
}
GDI = os.environ.get("SA_GDI", "")
BELOW_NORMAL = 0x00004000
# FASTCHECK_PRIORITY=normal: the runs at normal priority (on a PC whose other work runs at normal priority the
# below-normal runs can get almost no CPU: 1.4% was measured)
if os.environ.get("FASTCHECK_PRIORITY") == "normal":
    BELOW_NORMAL = 0

# The waits a field may end in during gameplay: the frame and step waits (0x8C051790-0x8C05180F) and the render wait
# the frame wait calls (Kamui's present). Any other field end inside a gameplay segment is reported.
OK_FIELD_ENDS = [(0x8C051790, 0x8C051810, "frame/step wait"), (0x8C641E40, 0x8C641FC0, "render wait")]
OTHER_WAITS = [(0x8C650F40, 0x8C650F50, "Kamui table wait"), (0x8C001100, 0x8C001200, "BIOS call"),
               (0x8C6044D0, 0x8C6044E0, "SPG_STATUS poll"), (0x8C658400, 0x8C658410, "ADX SPG poll"),
               (0x8CECF900, 0x8CECFA00, "CRI movie loop"), (0x8C010B00, 0x8C053B00, "card wait or game code")]

# ---- variables: names for the triage (sa_vars.h, scene.h, fps60.h, docs/design/step-hash.md) -------
# (lo, hi, name, kind): kind "state" (an outcome: class 3), "clock" (a clock copy: class 0), "counter" (field
# counters, debug meters: class 0), "cosmetic" (class 1), "anim" (animation values: class 2 if the outcome agrees)
VARS = [
    (0x8C7608B0, 0x8C7608B4, "game mode", "state"),
    (0x8C7492F4, 0x8C7492F6, "level state", "state"),
    (0x8C7492FA, 0x8C7492FC, "level", "state"), (0x8C7492FC, 0x8C7492FE, "act", "state"),
    (0x8C749302, 0x8C749306, "next level/act", "state"), (0x8C749308, 0x8C74930A, "character", "state"),
    (0x8C19DD64, 0x8C19DD66, "level exit request", "state"), (0x8C19C030, 0x8C19C034, "event (cutscene)", "state"),
    (0x8C19E2E8, 0x8C19E2EA, "control on / player 1 control on", "state"),
    (0x8C752B20, 0x8C752B21, "lives", "state"), (0x8C752B28, 0x8C752B2C, "step total", "state"),
    (0x8C754B44, 0x8C754B48, "video flag", "state"),
    (0x8C754DFC, 0x8C754E00, "frame-rate P (fields per frame)", "state"),
    (0x8C754E00, 0x8C754E04, "frame-rate countdown C (field counter)", "counter"),
    (0x8C754E04, 0x8C754E08, "frame-rate N (steps per frame)", "state"),
    (0x8C754E08, 0x8C754E0C, "step index i", "state"), (0x8C754E0C, 0x8C754E10, "fps60 parity", "counter"),
    (0x8C78C548, 0x8C78C5A8, "player objects", "state"), (0x8C78C5A8, 0x8C78C5B8, "player work pointers", "state"),
    (0x8C78C5B8, 0x8C799000, "player work (positions, speeds, matrices)", "state"),
    (0x8C78C4D0, 0x8C78C4E0, "restart point", "state"), (0x8C78C540, 0x8C78C548, "TMU1 samples (lag check)", "clock"),
    (0x8C799860, 0x8C799A60, "story event flags", "state"), (0x8C79A30C, 0x8C79A310, "object list", "state"),
    (0x8C79A318, 0x8C79A320, "SET entries (first, count)", "state"), (0x8C799000, 0x8C79F000, "objects (bss_obj)", "state"),
    (0x8C7A0C58, 0x8C7A0C68, "task lists", "state"), (0x8C7A0800, 0x8C7A7C00, "game globals (bss_d)", "state"),
    (0x8C7A7F30, 0x8C7A7F34, "RTC copy (periodic Maple callback 0x8C10B9C0)", "clock"),
    (0x8C6B67A0, 0x8C6B67A8, "RTC copy (the save's time stamp)", "clock"),
    (0x8C5FBA48, 0x8C5FBA4C, "rand() state", "state"), (0x8C1BFD60, 0x8C1BFD64, "attract demo flag", "state"),
    (0x8C760CF0, 0x8C760CF1, "menu pool counter", "state"), (0x8C8A1150, 0x8C8A1154, "VMS saving", "state"),
    (0x8C1DC3C0, 0x8C1DF088, "character animation values (EV0006 in U1)", "anim"),
    (0x8C02D400, 0x8C02DC00, "game data words in the code area", "state"),
    (0x8C7ED000, 0x8C88F000, "game heap (tasks, objects)", "state"),
    (0x8C900000, 0x8CCA8000, "overlay slots and heap (ovl_*)", "state"),
    (0x8CCE4000, 0x8CEB0000, "high heap (heap_hi*)", "state"),
]
# writers whose function reads a clock: a difference they write is "clock"
CLOCK_FUNCS = {0x8C10B9C0: "RTC copy", 0x8C10BCD6: "RTC read", 0x8C06C0C2: "TMU1 sample", 0x8C06C118: "TMU1 callback",
               0x8C06C0F2: "lag check (TMU1)", 0x8C65D690: "ADX server (sound status)", 0x8C668404: "ADX TMU0 stamp",
               0x8C09DEA4: "task-runner meters (TMU1)"}
SPREAD_REGIONS = {"bss_p", "bss_p_b", "bss_obj", "bss_d", "bss_c2", "bss_lvl", "heap", "heap_b", "data_0", "bss_mode", "rand"}
# r3 only (from boot in the test mode): the overlay slots and the heap between them hold other leftovers of menus and
# movies (docs/design/step-hash.md "Known limits"); r2 compares them (they hold the live heap, TIKAL_PROG and the Chao overlay)
R3_EXCLUDE = {"ovl_0", "ovl_1", "ovl_2", "ovl_3", "ovl_4", "ovl_5"}


def var_name(a):
    best = None
    for lo, hi, name, kind in VARS:
        if lo <= a < hi and (best is None or hi - lo < best[1] - best[0]):
            best = (lo, hi, name, kind)
    return (best[2], best[3], a - best[0]) if best else (None, None, 0)


# ---- logs ---------------------------------------------------------------------------------------------------------
def load_sh(path):
    """stephash 2 log: (regions [(name, lo, hi, mask)], {n: point})."""
    regions, pts = [], {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if line.startswith("E ") and line.endswith("\n"):
                t = line.split()
                fld, ln = t[2].split(".")
                pts[int(t[1])] = {"n": int(t[1]), "field": int(fld), "line": int(ln), "pc": t[3], "steps": int(t[4]),
                                  "mode": t[5], "masked": t[6], "cpu": t[7], "pad": t[8], "r": t[9:]}
            elif line.startswith("# region "):
                t = line.split()
                regions.append((t[3], int(t[4], 16), int(t[5], 16), t[6]))
    return regions, pts


def load_sx(path):
    """stepx 1 log: X per E point, M polls, F fields."""
    X, M, F = {}, [], []
    if not os.path.exists(path):
        return X, M, F
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            c = line[:2]
            if not line.endswith("\n"):
                break  # a run still writing (or killed): its last line is cut
            if c == "X ":
                t = line.split()
                X[int(t[1])] = {"field": int(t[2].split(".")[0]), "pc": t[3], "st": tuple(t[4:11]), "demo": t[11],
                                "C": t[12], "ta": t[13], "rend": int(t[14]), "W": t[15], "SK": t[16], "acc": t[17],
                                "bw": t[18], "d": int(t[19])}
            elif c == "M ":
                t = line.split()
                M.append((int(t[1]), int(t[2]), t[3], t[4] if len(t) > 4 else ""))
            elif c == "F ":
                t = line.split()
                F.append((int(t[1]), int(t[2], 16), int(t[3], 16), t[4], int(t[5]), int(t[6])))
    return X, M, F


class Pages:
    """Reader of stepx's page records (path.pages): advance(n) gives the page hashes at E point n (or None)."""

    def __init__(self, path):
        self.ok = np is not None and os.path.exists(path)
        if not self.ok:
            return
        self.buf = open(path, "rb").read()
        magic, ver, npg, base, size = struct.unpack_from("<5I", self.buf, 0)
        self.ok = magic == 0x47505853 and ver == 1
        self.npg, self.pos, self.n = npg, 20, -1
        self.cur = np.zeros(npg, dtype=np.uint32)
        self.valid = False

    def advance(self, n):
        """Apply records up to E point n; True when the state at n is known (a record for n was read)."""
        if not self.ok:
            return False
        have = False
        while self.pos + 8 <= len(self.buf):
            rn, cnt = struct.unpack_from("<2I", self.buf, self.pos)
            if rn > n:
                break
            full, cnt = cnt >> 31, cnt & 0x7FFFFFFF
            if self.pos + 8 + 8 * cnt > len(self.buf):
                break  # cut (a run still writing)
            rec = np.frombuffer(self.buf, dtype=np.uint32, count=2 * cnt, offset=self.pos + 8).reshape(-1, 2)
            if full:
                self.cur[:] = 0
                self.valid = True
            self.cur[rec[:, 0]] = rec[:, 1]
            self.pos += 8 + 8 * cnt
            have = rn == n
        return have and self.valid


def load_scenes(path):
    out = []
    if not path or not os.path.exists(path):
        return out
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            t = line.split(None, 3)
            if len(t) >= 3 and t[0].isdigit():
                out.append((int(t[0]), int(t[1]), t[2], t[3].strip() if len(t) > 3 else ""))
    return out


def region_of(regions, a):
    for name, lo, hi, m in regions:
        if lo <= a < hi:
            return name, m
    return "?", "out"


def page_regions(regions, page):
    lo = 0x8C000000 + (page << 10)
    names = []
    for name, rlo, rhi, m in regions:
        if rlo < lo + 1024 and rhi > lo and m != "out":
            names.append(name)
    return names or ["?"]


# ---- configuration ------------------------------------------------------------------------------------------------
class Cfg:
    pass


def parse_args(argv):
    c = Cfg()
    c.cmd = argv[0] if argv else "help"
    c.rec = None
    c.out = os.environ.get("FASTCHECK_OUT", os.path.abspath("fastcheck_out"))
    c.exe = os.path.join(MAIN, "build", "host", "sarecomp-host.exe")
    c.engine, c.engine_env, c.free_env = "u1", {}, {}
    c.segs, c.post, c.slots, c.audio, c.funcs = None, 300, 2, False, None
    c.trace = os.path.join(MAIN, "build", "trace")
    c.log = c.scenes = None
    c.frames = None
    c.max_triage = 3
    c.runs = "r1,r2"
    c.shots_every = 150
    c.line_engine = "fast-line"
    i = 1
    if c.cmd not in ("selftest", "help") and len(argv) > 1 and not argv[1].startswith("--"):
        c.rec = argv[1]
        i = 2

    def kv(s):
        d = {}
        for p in s.split(","):
            if "=" in p:
                k, v = p.split("=", 1)
                d[k.strip()] = v.strip()
        return d

    while i < len(argv):
        a = argv[i]
        v = argv[i + 1] if i + 1 < len(argv) else ""
        if a == "--out": c.out = os.path.abspath(v)
        elif a == "--exe": c.exe = os.path.abspath(v)
        elif a == "--engine": c.engine = v
        elif a == "--engine-env": c.engine_env = kv(v)
        elif a == "--free-env": c.free_env = kv(v)
        elif a == "--segs": c.segs = [int(x) for x in v.split(",") if x]
        elif a == "--post": c.post = int(v)
        elif a == "--slots": c.slots = max(1, min(2, int(v)))
        elif a == "--audio": c.audio = True; i -= 1
        elif a == "--funcs": c.funcs = v
        elif a == "--trace": c.trace = v
        elif a == "--log": c.log = v
        elif a == "--scenes": c.scenes = v
        elif a == "--frames": c.frames = int(v)
        elif a == "--max-triage": c.max_triage = int(v)
        elif a == "--runs": c.runs = v
        elif a == "--shots-every": c.shots_every = int(v)
        elif a == "--line-engine": c.line_engine = v
        else:
            print("fastcheck: unknown option %s" % a)
            sys.exit(2)
        i += 2
    if c.engine not in ENGINES:
        print("fastcheck: unknown engine %s (%s)" % (c.engine, ", ".join(ENGINES)))
        sys.exit(2)
    if c.rec:
        r = RECS.get(c.rec, {})
        c.log = c.log or r.get("log", "").format(trace=c.trace)
        c.scenes = c.scenes or r.get("scenes", "").format(trace=c.trace)
        c.frames = c.frames or r.get("frames")
        c.lock = r.get("lock", True)
        c.dir = os.path.join(c.out, c.rec)
    return c


def content_dir():
    if not GDI:
        raise SystemExit("fastcheck: SA_GDI is not set (tools/local.env)")
    return localenv.content_dir()


# ---- running the host runner --------------------------------------------------------------------------------------
def run_one(c, name, frames, env, keep_wav=False):
    """One host-runner run in DIR/name (its own folder: the runner writes build/host/* there). Skipped when a
    previous run with the same environment finished. Returns the folder."""
    d = os.path.join(c.dir, name)
    os.makedirs(os.path.join(d, "build", "host"), exist_ok=True)
    spec = {"frames": frames, "env": env, "exe": c.exe}
    sp = os.path.join(d, "run.json")
    if os.path.exists(sp):
        try:
            old = json.load(open(sp))
            o = old.get("spec", {})
            # the same run, or one that logged more (an r1 with the audio serves a request without it)
            need = [env["SA_STEPHASH"] + ".ram_%s.bin" % n for n in env.get("SA_STEPHASH_DUMP", "").split(",") if n]
            if old.get("rc") in (0, 3) and o.get("frames") == frames and o.get("exe") == c.exe and \
                    all(o.get("env", {}).get(k) == v for k, v in env.items()) and all(os.path.exists(f) for f in need):
                return d
        except (ValueError, OSError):
            pass
    e = {k: v for k, v in os.environ.items() if not k.startswith("SA_")}
    e.update({k: str(v) for k, v in env.items()})
    t0 = time.time()
    print("fastcheck: run %s (%d fields)%s" % (name, frames, "".join(" %s=%s" % kv for kv in sorted(env.items())
                                                                     if kv[0] not in ("SA_REPLAY",))), flush=True)
    with open(os.path.join(d, "out.txt"), "w") as out:
        p = subprocess.run([c.exe, content_dir(), GDI, str(frames)], cwd=d, env=e, stdout=out, stderr=subprocess.STDOUT,
                           creationflags=BELOW_NORMAL if os.name == "nt" else 0)
    rc = p.returncode
    json.dump({"spec": spec, "rc": rc, "secs": round(time.time() - t0, 1)}, open(sp, "w"), indent=1)
    print("fastcheck: run %s rc %d in %.0f s" % (name, rc, time.time() - t0), flush=True)
    if rc == 3:  # the replay's checkpoints differ: expected of a test mode, not of r1
        print("fastcheck: %s: the replay's checkpoints differ (rc 3)%s" % (name, ": r1 MUST match" if name == "r1" else ""))
    elif rc != 0:
        print("fastcheck: %s failed, see %s" % (name, os.path.join(d, "out.txt")))
    return d


def p(d, f):
    return os.path.join(d, f).replace("\\", "/")


def r1_env(c, d, extra=None):
    env = {"SA_REPLAY": c.log, "SA_NO_RENDER": "1", "SA_STEPHASH": p(d, "sh.log"), "SA_STEPX": p(d, "sx.log"),
           "SA_SCENELOG": p(d, "scenes.txt")}
    if c.audio:
        env.update({"SA_WAV": p(d, "a.wav"), "SA_WAV_INDEX": p(d, "a.idx")})
    if extra:
        env.update(extra)
    return env


def subst(env, E, F):
    return {k: v.replace("{E}", str(E)).replace("{F}", str(F)) for k, v in env.items()}


def test_env_r2(c, d, ref, seg):
    eng = dict(ENGINES[c.engine]["r2"])
    eng.update(c.engine_env)
    env = {"SA_REPLAY": c.log, "SA_NO_RENDER": "1", "SA_STEPHASH": p(d, "sh.log"), "SA_STEPX": p(d, "sx.log"),
           "SA_STEPX_PAGES": "%d-%d" % (max(0, seg["a"] - 1), seg["b"] + c.post)}
    if c.lock:
        env.update({"SA_STEPLOCK": p(ref, "sh.log"), "SA_STEPLOCK_POLLS": p(ref, "sx.log")})
    if c.audio:
        env.update({"SA_WAV": p(d, "a.wav"), "SA_WAV_INDEX": p(d, "a.idx")})
    env.update(subst(eng, seg["a"], seg["fa"]))
    return env


def anchors_of(segs, X_ref):
    """SA_STEPLOCK_ANCHORS for a run from boot: per segment, the reference's last entry into the segment's start state
    (an E point with it after one without it) at or before the segment start, and which entry it is since the
    previous anchor (play3b has a one-step blip of the Chaos 0 fight's state in its intro)"""
    out, prev_e, keys = [], None, sorted(X_ref)
    for s in segs:
        st = tuple(s["state"] or ())
        prev = prev_e is not None and X_ref[prev_e]["st"] == st
        entries = []
        for n in keys:
            if prev_e is not None and n <= prev_e:
                continue
            if n > s["a"]:
                break
            eq = X_ref[n]["st"] == st
            if eq and not prev:
                entries.append(n)
            prev = eq
        if not entries:
            continue
        out.append("%d:%s:%d" % (entries[-1], ":".join(st), len(entries)))
        prev_e = entries[-1]
    return ";".join(out)


def test_env_free(c, d, ref, segs):
    eng = dict(ENGINES[c.engine]["free"])
    eng.update(c.free_env)
    env = {"SA_REPLAY": c.log, "SA_NO_RENDER": "1", "SA_STEPHASH": p(d, "sh.log"), "SA_STEPX": p(d, "sx.log"),
           "SA_STEPLOCK_ANCHORS": anchors_of(segs, load_sx(p(ref, "sx.log"))[0])}
    if c.lock:
        env.update({"SA_STEPLOCK": p(ref, "sh.log"), "SA_STEPLOCK_POLLS": p(ref, "sx.log")})
    if c.audio:
        env.update({"SA_WAV": p(d, "a.wav"), "SA_WAV_INDEX": p(d, "a.idx")})
    env.update(eng)
    return env


# ---- segments -----------------------------------------------------------------------------------------------------
def segments(c, ref):
    """Maximal runs of gameplay E points: an E point is gameplay when the field it falls in (its
    field count + 1, the scene map's numbering) lies in a gameplay range of the recording's scene map."""
    scenes = load_scenes(c.scenes) or load_scenes(p(ref, "scenes.txt"))
    regions, pts = load_sh(p(ref, "sh.log"))
    X, _, _ = load_sx(p(ref, "sx.log"))
    gp = [(a, b, nm) for a, b, cat, nm in scenes if cat == "gameplay"]

    def scene_at(fld):
        for a, b, nm in gp:
            if a <= fld <= b:
                return nm
        return None

    segs, cur = [], None
    for n in sorted(pts):
        nm = scene_at(pts[n]["field"] + 1)
        if nm is not None and cur is not None and n == cur["b"] + 1:
            cur["b"], cur["fb"] = n, pts[n]["field"]
            if nm not in cur["names"]:
                cur["names"].append(nm)
        elif nm is not None:
            cur = {"a": n, "b": n, "fa": pts[n]["field"], "fb": pts[n]["field"], "names": [nm]}
            segs.append(cur)
        else:
            cur = None
    for i, s in enumerate(segs):
        s["i"] = i
        s["state"] = list(X[s["a"]]["st"]) if s["a"] in X else None
    return segs


def pick(c, segs):
    return [s for s in segs if c.segs is None or s["i"] in c.segs]


# ---- compare ------------------------------------------------------------------------------------------------------
def anchor(seg, X_ref, X_t, pts_t, start, mode):
    """The test run's E point paired with the segment's first one: by the lock's offset d (r2, r3), else the first
    E point after `start` with the reference's state after one without it (r5)."""
    a = seg["a"]
    for n in sorted(X_t):  # the runner's anchor (SA_STEPLOCK_ANCHORS) or the same index (r2)
        if n >= start and n + X_t[n]["d"] == a and (mode == "r2" or X_t[n]["d"] != 0 or n == a):
            if mode == "r2" or X_ref.get(a, {}).get("st") == X_t[n]["st"]:
                return n
    if mode == "r2":
        return a if a in pts_t else None
    st = X_ref[a]["st"] if a in X_ref else None
    armed = False
    for n in sorted(X_t):
        if n < start:
            continue
        eq = X_t[n]["st"] == st
        if not eq:
            armed = True
        elif armed or n == start:
            return n
    return None


def intervals(F):
    """per E point n: (fields that ended between E n and E n+1, flips among them); flips = FB_R_SOF1 changes"""
    out, prev = {}, None
    for fld, pc, pr, sof1, rend, e in F:
        n = e - 1
        f, fl = out.get(n, (0, 0))
        out[n] = (f + 1, fl + (1 if prev is not None and sof1 != prev else 0))
        prev = sof1
    return out


def durations(F, f0, f1):
    """fields each displayed picture stayed (runs of equal FB_R_SOF1) over fields f0..f1"""
    runs, last, k = {}, None, 0
    for fld, pc, pr, sof1, rend, e in F:
        if fld < f0 or fld > f1:
            continue
        if sof1 == last:
            k += 1
        else:
            if last is not None:
                runs[k] = runs.get(k, 0) + 1
            last, k = sof1, 1
    return runs


def display_seq(F, f0, f1):
    """the fields each picture stayed on screen, in order, over fields f0..f1 (first and last pictures left out: they
    are cut by the window)"""
    seq, last, k = [], None, 0
    for fld, pc, pr, sof1, rend, e in F:
        if fld < f0 or fld > f1:
            continue
        if sof1 == last:
            k += 1
        else:
            if last is not None:
                seq.append(k)
            last, k = sof1, 1
    return seq[1:]


def kind_of_pc(pc):
    for lo, hi, nm in OK_FIELD_ENDS:
        if lo <= pc < hi:
            return nm, True
    for lo, hi, nm in OTHER_WAITS:
        if lo <= pc < hi:
            return nm, False
    return "game code", False


def wav_load(d):
    if np is None or not os.path.exists(p(d, "a.wav")) or not os.path.exists(p(d, "a.idx")):
        return None
    raw = np.memmap(p(d, "a.wav"), dtype=np.int16, mode="r", offset=44)
    idx = [0] + [int(x) for x in open(p(d, "a.idx")).read().split()]
    return raw, idx


def audio_cmp(ref_w, t_w, pairs_f, f0, f1):
    """Audio gate: for windows of 4 fields every 2 fields, the best normalised cross-correlation of the
    test against the exact output within +-2 fields of shift. Flags windows below 0.99 (or sound against silence)."""
    raw_r, idx_r = ref_w
    raw_t, idx_t = t_w
    flags, worst, n = [], 1.0, 0
    offs = sorted(pairs_f)
    for f in range(f0, f1 - 3, 2):
        if f + 4 >= len(idx_r):
            break
        o = 0
        for fr, ft in offs:  # test field of reference field f (the last paired E point at or before it)
            if fr <= f:
                o = ft - fr
            else:
                break
        ft = f + o
        if ft < 2 or ft + 6 >= len(idx_t):
            continue
        a0, a1 = idx_r[f], idx_r[f + 4]
        L = idx_t[ft] - idx_t[ft - 2]
        b0, b1 = idx_t[ft] - L, idx_t[ft + 4] + (idx_t[ft + 6] - idx_t[ft + 4])
        x = raw_r[2 * a0:2 * a1].astype(np.float64).reshape(-1, 2).mean(axis=1)
        y = raw_t[2 * b0:2 * b1].astype(np.float64).reshape(-1, 2).mean(axis=1)
        if len(x) < 64 or len(y) < len(x):
            continue
        n += 1
        ex, ey = float(np.sqrt((x * x).mean())), float(np.sqrt((y * y).mean()))
        if ex < 30 and ey < 30:
            continue  # both silent
        if ex < 30 or ey < 30:
            flags.append((f, 0.0, 0, "sound against silence"))
            worst = 0.0
            continue
        N, M = len(x), len(y)
        sz = 1 << int(np.ceil(np.log2(N + M)))
        cor = np.fft.irfft(np.fft.rfft(y, sz) * np.conj(np.fft.rfft(x, sz)), sz)[:M - N + 1]
        cs = np.concatenate(([0.0], np.cumsum(y * y)))
        ey2 = cs[N:] - cs[:-N]
        ncc = cor / (np.sqrt(np.maximum(ey2, 1e-9)) * np.sqrt((x * x).sum()))
        k = int(np.argmax(ncc))
        v = float(ncc[k])
        worst = min(worst, v)
        if v < 0.99:
            flags.append((f, round(v, 4), k - (idx_t[ft] - b0), "low correlation"))
    return {"windows": n, "flagged": len(flags), "worst": round(worst, 4), "flags": flags[:40]}


def compare_run(c, ref, tdir, segs, mode):
    regions, pts_r = load_sh(p(ref, "sh.log"))
    _, pts_t = load_sh(p(tdir, "sh.log"))
    X_r, _, F_r = load_sx(p(ref, "sx.log"))
    X_t, M_t, F_t = load_sx(p(tdir, "sx.log"))
    if not pts_t:
        return {"error": "no E points in %s" % tdir}
    pg_r, pg_t = Pages(p(ref, "sx.log.pages")), Pages(p(tdir, "sx.log.pages"))
    iv_r, iv_t = intervals(F_r), intervals(F_t)
    w_r, w_t = (wav_load(ref), wav_load(tdir)) if c.audio else (None, None)
    pfields_t = {}
    for fld, pc, pr, sof1, rend, e in F_t:
        pfields_t.setdefault(e, []).append((fld, pc, pr))
    res = []
    start = 0
    fast = ENGINES[c.engine]["fieldends"]
    names = [r[0] for r in regions]
    masked_idx = [i for i, r in enumerate(regions) if r[3] != "out"]
    for s in segs:
        a, b = s["a"], s["b"]
        post = c.post if mode == "r2" else 0
        m = anchor(s, X_r, X_t, pts_t, start, mode)
        out = {"seg": s["i"], "a": a, "b": b, "fa": s["fa"], "fb": s["fb"], "names": s["names"], "anchor": m,
               "paired": 0, "divs": [], "flow": None, "pres": None, "audio": None, "fieldends": None}
        res.append(out)
        if m is None:
            out["flow"] = "segment start not reached in the test run"
            continue
        diffs = []  # per pair index: None (equal) or a dict
        pairs_f = []
        s0_r, s0_t = pts_r[a]["steps"], pts_t[m]["steps"]
        last_i = -1
        for i in range(0, b - a + 1 + post):
            r, t = a + i, m + i
            if r not in pts_r or t not in pts_t:
                break
            er, et = pts_r[r], pts_t[t]
            if er["pc"] != et["pc"] or er["steps"] - s0_r != et["steps"] - s0_t:
                if r <= b:
                    out["flow"] = ("control flow differs at E%d (test E%d, field %d): wait %s/%s, steps %+d/%+d"
                                   % (r, t, er["field"], er["pc"], et["pc"], er["steps"] - s0_r, et["steps"] - s0_t))
                break
            last_i = i
            pairs_f.append((er["field"], et["field"]))
            xr, xt = X_r.get(r), X_t.get(t)
            dd = {}
            if xr and xt:
                if xr["W"] != xt["W"]:
                    dd["W"] = 1
                if xr["SK"] != xt["SK"]:
                    dd["stack"] = 1
                if xr["acc"] != xt["acc"]:
                    dd["acc"] = (xr["acc"], xt["acc"])
                if xr["bw"] != xt["bw"]:
                    dd["bw"] = (xr["bw"], xt["bw"])
                if xr["ta"] != xt["ta"]:
                    dd["ta"] = 1
                pr_ = X_r.get(r - 1)
                pt_ = X_t.get(t - 1)
                if pr_ and pt_ and xr["rend"] - pr_["rend"] != xt["rend"] - pt_["rend"]:
                    dd["renders"] = (xr["rend"] - pr_["rend"], xt["rend"] - pt_["rend"])
                if xr["C"] != xt["C"]:
                    dd["C"] = (xr["C"], xt["C"])
            elif er["masked"] != et["masked"]:
                dd["W"] = 1
            if er["pad"] != et["pad"]:
                dd["pad"] = (er["pad"], et["pad"])
            if er["cpu"] != et["cpu"]:
                dd["cpu"] = 1
            if fast and iv_r.get(r) != iv_t.get(t) and r < b:  # fields per E point (a fast field ends at a wait)
                dd["fields"] = (iv_r.get(r), iv_t.get(t))
            if "W" in dd or "stack" in dd:
                okr, okt = pg_r.advance(r), pg_t.advance(t)
                if okr and okt:
                    pages = np.nonzero(pg_r.cur != pg_t.cur)[0].tolist()
                    if mode == "r3":  # free memory holds other leftovers after fast menus and movies
                        pages = [pg for pg in pages if not set(page_regions(regions, pg)) <= R3_EXCLUDE]
                        if not pages and "stack" not in dd:
                            dd.pop("W", None)
                            out["ovl_only"] = out.get("ovl_only", 0) + 1
                    dd["pages"] = pages
                    rg = set()
                    for pg in pages:
                        rg.update(page_regions(regions, pg))
                    if "stack" in dd:
                        rg.add("stack")
                    dd["regions"] = sorted(rg)
                else:
                    rg = set(names[k] for k in masked_idx if k < len(er["r"]) and k < len(et["r"]) and er["r"][k] != et["r"][k])
                    dd["regions"] = sorted(rg)
            diffs.append(dd or None)
        out["paired"] = last_i + 1
        # stretches of differing E points (any check) inside the segment, with their spread
        inside = b - a + 1
        k = 0
        while k < min(len(diffs), inside):
            if not diffs[k]:
                k += 1
                continue
            j = k
            regs, kinds = set(), set()
            first_regs = set(diffs[k].get("regions", []))
            while j < len(diffs) and diffs[j]:
                regs.update(diffs[j].get("regions", []))
                kinds.update(kk for kk in diffs[j] if kk not in ("pages", "regions"))
                j += 1
            persistent = j >= len(diffs)
            again = None if persistent else j - k
            new = sorted(regs - first_regs)
            spread = ("transient (equal again after %d E points)" % again if not persistent else
                      "spreading into %s" % ",".join(new) if set(new) & SPREAD_REGIONS else
                      "confined" + (" (+%s)" % ",".join(new) if new else ""))
            d0 = diffs[k]
            out["divs"].append({"e": a + k, "te": m + k, "field": pts_r[a + k]["field"], "len": j - k,
                                "persistent": persistent, "kinds": sorted(kinds), "regions": sorted(first_regs),
                                "all_regions": sorted(regs), "spread": spread, "first": {kk: v for kk, v in d0.items()
                                                                                       if kk != "pages"},
                                "pages": d0.get("pages", [])[:64]})
            k = j
        # presentation: fields per E point and display durations over the segment
        if F_r and F_t:
            te_end = m + min(inside, out["paired"]) - 1
            ft0, ft1 = pts_t[m]["field"] + 1, pts_t[te_end]["field"] + 1 if te_end in pts_t else pts_t[m]["field"]
            dr, dt = durations(F_r, s["fa"] + 1, s["fb"] + 1), durations(F_t, ft0, ft1)
            bad = sum(1 for dv in diffs[:inside] if dv and "fields" in dv)
            qr, qt = display_seq(F_r, s["fa"] + 1, s["fb"] + 1), display_seq(F_t, ft0, ft1)
            k0 = next((k for k in range(min(len(qr), len(qt))) if qr[k] != qt[k]), None)
            if k0 is None and len(qr) != len(qt):
                k0 = min(len(qr), len(qt))
            out["pres"] = {"ref": dr, "test": dt, "intervals_differing": bad, "pictures": len(qr),
                           "display_differs": None if k0 is None else {"at": k0, "ref": qr[max(0, k0 - 3):k0 + 4],
                                                                       "test": qt[max(0, k0 - 3):k0 + 4]}}
        # field ends inside the segment
        ends, odd = 0, []
        for t in range(m + 1, m + min(inside, out["paired"])):
            for fld, pc, pr in pfields_t.get(t, []):
                ends += 1
                nm, ok = kind_of_pc(pc)
                if not ok:
                    odd.append({"field": fld, "pc": "%08X" % pc, "pr": "%08X" % pr, "kind": nm, "e": t})
        out["fieldends"] = {"meaningful": ENGINES[c.engine]["fieldends"], "ends": ends, "non_wait": len(odd), "list": odd[:50]}
        if w_r and w_t:
            out["audio"] = audio_cmp(w_r, w_t, pairs_f, s["fa"] + 1, min(s["fb"] + 1, len(w_r[1]) - 6))
        start = m + max(1, out["paired"])
    return {"segments": res}


# ---- the rubric ------------------------------------------------------------------------
def classify(div, triage):
    """(class, why). Without triage data the class is the conservative one. The display itself (judder) is judged per
    segment (pres.display_differs), not here."""
    kinds = set(div["kinds"]) - {"renders"}  # STARTRENDERs per E point: information (the display check judges)
    if not kinds:
        return 0, "only the STARTRENDER count per E point moved (the display sequence is checked per segment)"
    if "fields" in kinds:
        return 3, ("fields per E point differ inside gameplay (a fast field ended outside a wait, or the game's "
                   "lag-compensation step fired: GameFrame's extra step when TMU1 says the frame overran)")
    if "pad" in kinds:
        return 3, "input applied to a different state (the pad differs)"
    state = kinds & {"W", "stack", "cpu"}
    if "acc" in kinds:
        return 3, "GameFrame's accumulator (the press bits) differs: class 3 until shown otherwise"
    if not state and kinds <= {"bw", "C"}:
        return 0, "benign words only (clock copies, the frame-rate countdown: class 0)"
    if not state and "ta" in kinds:
        pic = (triage or {}).get("pictures")
        if pic is not None and pic == 0:
            return 0, "TA stream differs, the pictures are the same pixels"
        return 3, "TA stream differs with the game state equal (draw path: compare the pictures)"
    words = (triage or {}).get("words")
    if words:
        ks = set((triage or {}).get("kinds") or [w.get("kind") or "unknown" for w in words])
        if ks and ks <= {"clock", "counter"}:
            return 0, "only clock copies and field counters differ (%s)" % ", ".join(sorted(set(w["name"] for w in words if w.get("name"))))
        if ks and ks <= {"cosmetic"} and not div["persistent"]:
            return 1, "a cosmetic phase, confined"
        if ks and ks <= {"anim", "cosmetic", "clock", "counter"} and not div["persistent"] and div["len"] <= 2:
            return 2, "animation values off for %d step(s), then equal (class 2: pictures to a person)" % div["len"]
    if not div["persistent"] and div["len"] <= 2 and not (set(div["all_regions"]) & SPREAD_REGIONS - {"heap", "heap_b"}):
        return 2, "transient (%d step(s)) and the outcome agrees afterwards: class 2 candidate, needs pictures" % div["len"]
    return 3, "an outcome differs (%s; %s)" % (",".join(div["all_regions"]) or ",".join(sorted(state)), div["spread"])


# ---- triage steps 2-4 ---------------------------------------------------------------------------------------------
def load_funcs(path):
    out = []
    if not path or not os.path.exists(path):
        return out
    for line in open(path, encoding="utf-8", errors="replace"):
        if line.startswith("#"):
            continue
        t = line.split("\t")
        try:
            out.append((int(t[0], 16), int(t[0], 16) + int(t[5]), t[2]))
        except (ValueError, IndexError):
            pass
    out.sort()
    return out


def func_of(funcs, pc):
    import bisect
    k = bisect.bisect_right(funcs, (pc, 0xFFFFFFFF, "")) - 1
    if k >= 0 and funcs[k][0] <= pc < funcs[k][1]:
        return "%08X (%s)" % (funcs[k][0], funcs[k][2])
    return None


def ram_words(regions, ra, rb, wmask):
    """differing u32 words of the mask between two RAM dumps"""
    a = np.frombuffer(ra, dtype=np.uint32)
    b = np.frombuffer(rb, dtype=np.uint32)
    keep = np.zeros(len(a), dtype=bool)
    for name, lo, hi, m in regions:
        if m == "mask":
            keep[(lo - 0x8C000000) >> 2:(hi - 0x8C000000) >> 2] = True
    for lo, sz in wmask:
        keep[(lo - 0x8C000000) >> 2:(lo - 0x8C000000 + sz) >> 2] = False
    idx = np.nonzero((a != b) & keep)[0]
    return [(0x8C000000 + 4 * int(i), int(a[i]), int(b[i])) for i in idx]


def watch_spec(a, x, y):
    """SA_WATCH's ADDR:size for the bytes that differ in the word at a (little-endian guest bytes): a neighbour in the
    same word (a timer next to the lives counter) must not hide the write that matters"""
    d = x ^ y
    lb = ((d & -d).bit_length() - 1) // 8
    hb = (d.bit_length() - 1) // 8
    if lb == hb:
        return "%08X:1" % (a + lb)
    if lb // 2 == hb // 2:
        return "%08X:2" % (a + (lb & ~1))
    return "%08X:4" % a


def first_write_diff(a_, b_):
    """the first write that differs between two runs' watched writes [(E, addr, old, new, pc, pr)], the two lists
    aligned as sequences of (E, addr, new, pc): (exact's, test's), None for the side that has no such write"""
    import difflib
    ka = [(w[0], w[1], w[3], w[4]) for w in a_]
    kb = [(w[0], w[1], w[3], w[4]) for w in b_]
    for op, i1, i2, j1, j2 in difflib.SequenceMatcher(None, ka, kb, autojunk=False).get_opcodes():
        if op != "equal":
            return (a_[i1] if i1 < i2 else None, b_[j1] if j1 < j2 else None)
    return None


def parse_watch(path):
    """the stdout of a SA_WATCH + SA_STEPX_MARK run: [(E interval, addr, old, new, pc, pr)]"""
    out, e = [], -1
    rx_m = re.compile(r"^mark: E (\d+) field (\d+) d (-?\d+)")
    # (the host runner prints the scanline: "watch: frame F line L addr ...")
    rx_w = re.compile(r"^watch: frame (\d+) (?:line \d+ )?([0-9A-F]{8}) ([0-9A-F]+) -> ([0-9A-F]+) at pc ([0-9A-F]{8}) pr ([0-9A-F]{8})")
    for line in open(path, encoding="utf-8", errors="replace"):
        mm = rx_m.match(line)
        if mm:
            e = int(mm.group(1)) + int(mm.group(3))
            continue
        mw = rx_w.match(line)
        if mw and e >= 0:
            out.append((e, int(mw.group(2), 16), int(mw.group(3), 16), int(mw.group(4), 16), int(mw.group(5), 16),
                        int(mw.group(6), 16)))
    return out


def read_wmask(sx):
    wm = []
    for line in open(sx, encoding="utf-8", errors="replace"):
        if line.startswith("# wmask "):
            t = line.split()
            wm.append((int(t[2], 16), int(t[3])))
        elif line.startswith("X "):
            break
    return wm


def strip_env(env):
    e = dict(env)
    for k in ("SA_WAV", "SA_WAV_INDEX", "SA_SCENELOG", "SA_STEPHASH_DUMP", "SA_STEPSHOT", "SA_STEPSHOT_DIR", "SA_WATCH",
              "SA_STEPX_MARK", "SA_STEPX_INTERP_AT"):
        e.pop(k, None)
    e["SA_STEPX_PAGES"] = "0"
    return e


def rerun_env(base, d, extra):
    e = strip_env(base)
    e.update({"SA_STEPHASH": p(d, "sh.log"), "SA_STEPX": p(d, "sx.log")})
    e.update(extra)
    return e


def triage_runs(c, res, segs_by_i, want_shots=True, tag=None):
    """Triage steps 2-4 (docs/FASTCHECK.md section 3) for up to --max-triage divergences per r2 run, and the
    pictures' shots, with as few reruns as possible: pass 1 reruns r1 and every r2 run once with RAM dumps at the
    divergences (and the shots), pass 2 once with SA_WATCH on the first differing words (the interpreter from the
    segment's start)."""
    ref = ref_dir(c)
    regions, pts_r = load_sh(p(ref, "sh.log"))
    wm = read_wmask(p(ref, "sx.log"))
    funcs = load_funcs(c.funcs)
    renv = json.load(open(p(ref, "run.json")))["spec"]["env"]
    todo, shots = {}, {}
    for nm, rr in res["runs"].items():
        if rr["mode"] != "r2":
            continue
        for s in rr["result"].get("segments", []):
            k = 0
            for dv in s["divs"]:
                if k < c.max_triage and ({"W", "stack"} & set(dv["kinds"])) and "words" not in (dv.get("tri") or {}):
                    todo.setdefault(nm, []).append((s, dv))
                    k += 1
            if want_shots and s["seg"] in segs_by_i:
                shots[(nm, s["seg"])] = shot_list(c, segs_by_i[s["seg"]], s["divs"])
    if not todo and not shots:
        return res
    # pass 1: dumps and shots
    ref_dumps = sorted(set(dv["e"] for lst in todo.values() for s, dv in lst))
    ref_shots = sorted(set(e for v in shots.values() for e in v))
    jobs = []
    last = max(ref_dumps + ref_shots)
    xr1, xr2 = "x1_ref_" + (tag or c.engine), "x2_ref_" + (tag or c.engine)  # one reference rerun per campaign
    d1 = os.path.join(c.dir, xr1)
    ex = {"SA_STEPHASH_DUMP": ",".join(map(str, ref_dumps))} if ref_dumps else {}
    if ref_shots:
        os.makedirs(os.path.join(d1, "shots"), exist_ok=True)
        ex.update({"SA_STEPSHOT": ",".join(map(str, ref_shots)), "SA_STEPSHOT_DIR": p(d1, "shots")})
    jobs.append((xr1, pts_r[last]["field"] + 4, rerun_env(renv, d1, ex)))
    tenvs = {}
    for nm in sorted(set(list(todo) + [k[0] for k in shots])):
        tenvs[nm] = json.load(open(os.path.join(c.dir, nm, "run.json")))["spec"]["env"]
        _, pts_t = load_sh(p(os.path.join(c.dir, nm), "sh.log"))
        dmp = sorted(set(dv["te"] for s, dv in todo.get(nm, [])))
        sh = sorted(set(e for k, v in shots.items() if k[0] == nm for e in v))
        d = os.path.join(c.dir, "x1_" + nm)
        ex = {"SA_STEPHASH_DUMP": ",".join(map(str, dmp))} if dmp else {}
        if sh:
            os.makedirs(os.path.join(d, "shots"), exist_ok=True)
            ex.update({"SA_STEPSHOT": ",".join(map(str, sh)), "SA_STEPSHOT_DIR": p(d, "shots")})
        tl = max(dmp + [e for e in sh if e in pts_t] + [min(pts_t)])
        jobs.append(("x1_" + nm, pts_t[tl]["field"] + 4 + (60 if sh else 0), rerun_env(tenvs[nm], d, ex)))
    with ThreadPoolExecutor(max_workers=c.slots) as exr:
        list(exr.map(lambda j: run_one(c, *j), jobs))
    # step 2 and 3: the words
    watch = {}
    for nm, lst in todo.items():
        for s, dv in lst:
            tri = dv.setdefault("tri", {})
            fa, fb = p(d1, "sh.log.ram_%d.bin" % dv["e"]), p(os.path.join(c.dir, "x1_" + nm), "sh.log.ram_%d.bin" % dv["te"])
            if not (os.path.exists(fa) and os.path.exists(fb)):
                tri["error"] = "no RAM dumps"
                continue
            words = ram_words(regions, open(fa, "rb").read(), open(fb, "rb").read(), wm)
            lst_ = []
            for a, x, y in words[:400]:
                vn, kind, off = var_name(a)
                lst_.append({"addr": "%08X" % a, "ref": "%08X" % x, "test": "%08X" % y, "region": region_of(regions, a)[0],
                             "name": vn and (vn + ("+%X" % off if off else "")), "kind": kind})
            tri["nwords"] = len(words)
            tri["words"] = lst_[:60]
            tri["kinds"] = sorted(set((var_name(a)[1] or "unknown") for a, x, y in words))
            tri["watched"] = [watch_spec(a, x, y) for a, x, y in words[:4]]
            if not words:
                tri["note"] = "no masked word differs (the live stack or a benign word)"
            for w in tri["watched"]:
                watch.setdefault(nm, set()).add(w)
    for f_ in os.listdir(d1):  # RAM dumps: 16 MiB each, game data: not kept
        if ".ram_" in f_:
            os.remove(os.path.join(d1, f_))
    for nm in todo:
        dd = os.path.join(c.dir, "x1_" + nm)
        for f_ in os.listdir(dd):
            if ".ram_" in f_:
                os.remove(os.path.join(dd, f_))
    # step 4: the writers (SA_WATCH sees interpreted stores only: the interpreter from just before the segment)
    if watch:
        allw = sorted(set(a for v in watch.values() for a in v))[:64]  # "ADDR:size" (SA_WATCH's form)
        lo = min(s["a"] for lst in todo.values() for s, dv in lst)
        hi_r = max(dv["e"] for lst in todo.values() for s, dv in lst)
        ia = str(max(0, lo - 2))
        jobs = [(xr2, pts_r[hi_r]["field"] + 4,
                 rerun_env(renv, os.path.join(c.dir, xr2), {"SA_STEPX_INTERP_AT": ia, "SA_WATCH": ",".join(allw),
                                                                 "SA_STEPX_MARK": "%s-%d" % (ia, hi_r + 1)}))]
        for nm in watch:
            _, pts_t = load_sh(p(os.path.join(c.dir, nm), "sh.log"))
            hi_t = max(dv["te"] for s, dv in todo[nm])
            jobs.append(("x2_" + nm, pts_t[hi_t]["field"] + 4,
                         rerun_env(tenvs[nm], os.path.join(c.dir, "x2_" + nm),
                                   {"SA_STEPX_INTERP_AT": ia, "SA_WATCH": ",".join(sorted(watch[nm])),
                                    "SA_STEPX_MARK": "%s-%d" % (ia, hi_t + 1)})))
        with ThreadPoolExecutor(max_workers=c.slots) as exr:
            list(exr.map(lambda j: run_one(c, *j), jobs))
        wr_ref = parse_watch(p(os.path.join(c.dir, xr2), "out.txt"))
        for nm, lst in todo.items():
            wr_t = parse_watch(p(os.path.join(c.dir, "x2_" + nm), "out.txt"))
            for s, dv in lst:
                tri = dv["tri"]
                ws = set(int(x.split(":")[0], 16) for x in tri.get("watched", []))
                if not ws:
                    continue
                a_ = [w for w in wr_ref if w[1] in ws and s["a"] <= w[0] <= dv["e"]]
                b_ = [w for w in wr_t if w[1] in ws and s["a"] <= w[0] <= dv["e"]]
                first = first_write_diff(a_, b_)
                if not first:
                    tri["cause"] = ("the watched words are written the same way in both runs (the difference is not a CPU "
                                    "write inside the segment)")
                    continue
                x, y = first

                def fmt(w):
                    if not w:
                        return None
                    return {"e": w[0], "addr": "%08X" % w[1], "old": "%X" % w[2], "new": "%X" % w[3], "pc": "%08X" % w[4],
                            "pr": "%08X" % w[5], "func": func_of(funcs, w[4]) if funcs else None}
                tri["write_ref"], tri["write_test"] = fmt(x), fmt(y)
                pcs = [w[4] for w in (x, y) if w] + [w[5] for w in (x, y) if w]
                clk = [CLOCK_FUNCS[f] for f in CLOCK_FUNCS for q in pcs if f <= q < f + 0x200]
                if "pad" in dv["kinds"]:
                    cause = "input (the pad differs at this E point)"
                elif clk:
                    cause = "a clock read (%s)" % clk[0]
                elif x and y and x[4] == y[4] and x[0] == y[0]:
                    cause = ("the same write computed from other inputs (a read of a clock, the sound status or a field "
                             "counter)")
                elif x and y and x[0] != y[0]:
                    cause = "the write comes at another step (E%d against E%d): an event's order or timing" % (x[0], y[0])
                elif not x or not y:
                    cause = "a write in the %s run only: an event at another step (or a planted write)" % ("test" if y else "exact")
                else:
                    cause = "another writer (pc %08X against %08X): the order of events" % (x[4], y[4])
                tri["cause"] = cause
    return res


# ---- pictures ----------------------------------------------------------------------------------------------------
def shot_list(c, seg, divs):
    a, b = seg["a"], seg["b"]
    s = set(range(a, b + 1, max(1, c.shots_every)))
    for k, dv in enumerate(divs):
        rng = range(-10, 11) if k == 0 else range(0, 1)
        for o in rng:
            if a <= dv["e"] + o <= b:
                s.add(dv["e"] + o)
    return sorted(s)


def side_by_side(fa, fb, out, label):
    from PIL import Image, ImageChops, ImageDraw
    A = Image.open(fa).convert("RGB")
    B = Image.open(fb).convert("RGB") if fb and os.path.exists(fb) else Image.new("RGB", A.size)
    if B.size != A.size:
        B = B.resize(A.size)
    diff = ImageChops.difference(A, B).convert("L").point(lambda v: 255 if v else 0)
    ndiff = A.size[0] * A.size[1] - diff.histogram()[0]
    red = Image.new("RGB", A.size, (255, 0, 0))
    D = Image.composite(red, Image.eval(A, lambda v: v // 3), diff)
    W, H = A.size
    S = Image.new("RGB", (3 * W, H + 18), (24, 24, 24))
    S.paste(A, (0, 18))
    S.paste(B, (W, 18))
    S.paste(D, (2 * W, 18))
    dr = ImageDraw.Draw(S)
    dr.text((4, 3), "exact  " + label, fill=(230, 230, 230))
    dr.text((W + 4, 3), "test", fill=(230, 230, 230))
    dr.text((2 * W + 4, 3), "differing pixels: %d" % ndiff, fill=(255, 120, 120) if ndiff else (140, 220, 140))
    S.save(out)
    return ndiff


def contact_sheet(items, out, title, cols=2):
    from PIL import Image, ImageDraw
    if not items:
        return
    thumbs = []
    for path, label in items:
        im = Image.open(path)
        im = im.resize((im.width // 2, im.height // 2))
        thumbs.append((im, label))
    w, h = thumbs[0][0].size
    rows = (len(thumbs) + cols - 1) // cols
    S = Image.new("RGB", (cols * w, rows * (h + 16) + 24), (16, 16, 16))
    dr = ImageDraw.Draw(S)
    dr.text((6, 6), title, fill=(240, 240, 240))
    for k, (im, label) in enumerate(thumbs):
        x, y = (k % cols) * w, 24 + (k // cols) * (h + 16)
        S.paste(im, (x, y + 16))
        dr.text((x + 4, y + 2), label, fill=(220, 220, 160))
    S.save(out)


# ---- commands -----------------------------------------------------------------------------------------------------
def ref_dir(c):
    return os.path.join(c.dir, "r1")


def ensure_r1(c):
    d = ref_dir(c)
    run_one(c, "r1", c.frames, r1_env(c, d))
    return d


def cmd_run(c, which=None):
    which = which or c.runs.split(",")
    ref = ensure_r1(c)
    segs = pick(c, segments(c, ref))
    jobs = []
    if "r2" in which:
        _, pts = load_sh(p(ref, "sh.log"))
        last = max(pts)
        for s in segs:
            nm = "r2_%s_s%d" % (c.engine, s["i"])
            end = min(last, s["b"] + c.post)
            frames = min(c.frames + 600, pts[end]["field"] + 120)
            jobs.append((nm, frames, test_env_r2(c, os.path.join(c.dir, nm), ref, s)))
    if "r3" in which:
        nm = "r3_" + c.engine
        jobs.append((nm, int(c.frames * 1.05) + 600, test_env_free(c, os.path.join(c.dir, nm), ref, segments(c, ref))))
    if "r5" in which:
        nm = "r5_" + c.engine
        env = test_env_free(c, os.path.join(c.dir, nm), ref, segments(c, ref))
        for k in ("SA_STEPLOCK", "SA_STEPLOCK_POLLS"):
            env.pop(k, None)
        jobs.append((nm, int(c.frames * 1.05) + 600, env))
    with ThreadPoolExecutor(max_workers=c.slots) as ex:
        list(ex.map(lambda j: run_one(c, *j), jobs))
    return segs


def test_runs(c):
    out = []
    if not os.path.isdir(c.dir):
        return out
    for nm in sorted(os.listdir(c.dir)):
        m = re.match(r"^(r2|r3|r5)_(.+?)(?:_s(\d+))?$", nm)
        if m and m.group(2) == c.engine and os.path.exists(p(os.path.join(c.dir, nm), "sh.log")):
            out.append((nm, m.group(1), int(m.group(3)) if m.group(3) else None))
    return out


def cmd_compare(c):
    ref = ref_dir(c)
    allsegs = segments(c, ref)
    res = {"rec": c.rec, "engine": c.engine, "segments": allsegs, "runs": {}}
    for nm, mode, si in test_runs(c):
        segs = [s for s in pick(c, allsegs) if si is None or s["i"] == si]
        r = compare_run(c, ref, os.path.join(c.dir, nm), segs, mode)
        res["runs"][nm] = {"mode": mode, "result": r}
    json.dump(res, open(os.path.join(c.dir, "compare_%s.json" % c.engine), "w"), indent=1)
    summarize(res)
    return res


def summarize(res):
    for nm, rr in res["runs"].items():
        for s in rr["result"].get("segments", []):
            print("%s seg %d (E%d-%d, fields %d-%d, %s): paired %d, %d divergence(s)%s" % (
                nm, s["seg"], s["a"], s["b"], s["fa"], s["fb"], "; ".join(s["names"])[:60], s["paired"], len(s["divs"]),
                ("; " + s["flow"]) if s["flow"] else ""))
            for dv in s["divs"][:6]:
                print("   E%d field %d: %d E point(s), %s, regions %s, %s" % (dv["e"], dv["field"], dv["len"],
                      ",".join(dv["kinds"]), ",".join(dv["regions"]) or "-", dv["spread"]))


def load_compare(c):
    pth = os.path.join(c.dir, "compare_%s.json" % c.engine)
    if not os.path.exists(pth):
        return cmd_compare(c)
    return json.load(open(pth))


def cmd_triage(c):
    res = load_compare(c)
    triage_runs(c, res, {s["i"]: s for s in res["segments"]})
    make_pictures(c, res)
    json.dump(res, open(os.path.join(c.dir, "compare_%s.json" % c.engine), "w"), indent=1)
    return res


def make_pictures(c, res, tag=None):
    """side-by-side PNGs and contact sheets from the shots of the pass-1 reruns (triage_runs)"""
    ref = ref_dir(c)
    _, pts = load_sh(p(ref, "sh.log"))
    segs = {s["i"]: s for s in res["segments"]}
    pics = os.path.join(c.dir, "pics_" + (tag or c.engine))
    sr = os.path.join(c.dir, "x1_ref_" + (tag or c.engine), "shots")
    for nm, rr in res["runs"].items():
        st = os.path.join(c.dir, "x1_" + nm, "shots")
        if rr["mode"] != "r2" or not os.path.isdir(st):
            continue
        for s in rr["result"].get("segments", []):
            seg = segs.get(s["seg"])
            if not seg:
                continue
            items, per = [], {}
            sd = os.path.join(pics, "%s_s%d" % (nm, seg["i"]))
            os.makedirs(sd, exist_ok=True)
            for e in shot_list(c, seg, s["divs"]):
                fa, fb = os.path.join(sr, "shot_%d.ppm" % e), os.path.join(st, "shot_%d.ppm" % e)
                if not os.path.exists(fa):
                    continue
                o = os.path.join(sd, "E%06d.png" % e)
                nd = side_by_side(fa, fb if os.path.exists(fb) else None, o, "E%d field %d" % (e, pts[e]["field"]))
                per[e] = nd
                items.append((o, "E%d f%d: %d px differ" % (e, pts[e]["field"], nd)))
            if not items:
                continue
            contact_sheet(items, os.path.join(pics, "sheet_%s_s%d.png" % (nm, seg["i"])),
                          "%s %s segment %d: %s (exact | test | differing pixels)" % (c.rec, nm, seg["i"],
                                                                                    "; ".join(seg["names"])[:60]))
            s["pictures"] = {"shots": len(items), "differing": sum(1 for v in per.values() if v), "per_e": per}
            for dv in s["divs"]:
                if dv["e"] in per:
                    dv.setdefault("tri", {})["pictures"] = per[dv["e"]]
    return res


def cmd_pictures(c):
    res = load_compare(c)  # the shots come with triage's pass 1 (run triage first)
    make_pictures(c, res)
    json.dump(res, open(os.path.join(c.dir, "compare_%s.json" % c.engine), "w"), indent=1)
    return res


def cmd_report(c):
    res = load_compare(c)
    L = ["# Gameplay check: %s, engine %s" % (c.rec, c.engine), "",
         "fastcheck.py (docs/FASTCHECK.md). Reference r1: the exact recompiled runner. Classes: docs/FASTCHECK.md section 1 "
         "(0 not visible, 1 cosmetic confined, 2 a start or end shifted by up to 2 steps, 3 visible: must be fixed).", ""]
    n3 = 0
    rows = []
    for nm, rr in res["runs"].items():
        for s in rr["result"].get("segments", []):
            if s.get("flow"):
                rows.append((nm, s["seg"], "E%d" % s["a"], "-", "control flow", "-", "-", s["flow"], "-", 3,
                             "the step sequence differs inside gameplay"))
                n3 += 1
            for dv in s["divs"]:
                cl, why = classify(dv, dv.get("tri"))
                if rr["mode"] == "r3" and dv["e"] == s["a"]:
                    why = "entry difference (r3: what carries into gameplay; its spread decides): " + why
                n3 += cl == 3
                tri = dv.get("tri") or {}
                var = ", ".join(sorted(set(w["name"] for w in tri.get("words", []) if w.get("name"))))[:80] or "-"
                wr = tri.get("write_test") or tri.get("write_ref") or {}
                writer = ("%s pr %s%s" % (wr.get("pc"), wr.get("pr"), " " + wr["func"] if wr.get("func") else "")) if wr else "-"
                other = [k for k in dv["kinds"] if k not in ("W", "stack")]
                rows.append((nm, s["seg"], "E%d" % dv["e"], dv["field"],
                             (",".join(dv["regions"]) + (" (+%s)" % ",".join(other) if other and dv["regions"] else "")) or
                             ",".join(dv["kinds"]),
                             var, writer, tri.get("cause", "-"), dv["spread"], cl, why))
            dd_ = (s.get("pres") or {}).get("display_differs")
            if dd_:
                n3 += 1
                rows.append((nm, s["seg"], "-", "-", "display", "-", "-", "pictures shown for other field counts at "
                             "picture %d: exact %s, test %s" % (dd_["at"], dd_["ref"], dd_["test"]), "-", 3,
                             "judder (presentation)"))
            fe = s.get("fieldends") or {}
            if fe.get("meaningful") and fe.get("non_wait"):
                n3 += 1
                rows.append((nm, s["seg"], "-", fe["list"][0]["field"], "field end", "-", fe["list"][0]["pc"],
                             "%d field end(s) outside the waits (%s)" % (fe["non_wait"], fe["list"][0]["kind"]), "-", 3,
                             "a field ends inside a step"))
            au = s.get("audio")
            if au and au["flagged"]:
                n3 += 1
                f0 = au["flags"][0]
                rows.append((nm, s["seg"], "-", f0[0], "audio", "-", "-", "%d window(s) below 0.99, worst %.3f" %
                             (au["flagged"], au["worst"]), "-", 3, "audible: a click, repeat or gap"))
    L.append("## Verdict: %s" % ("no class-3 item" if n3 == 0 else "%d class-3 item(s)" % n3))
    L.append("")
    L.append("## Segments")
    L.append("")
    L.append("| run | seg | E points | fields | scene | paired | divergences | presentation (fields shown: count) | field ends | audio |")
    L.append("|---|---|---|---|---|---|---|---|---|---|")
    for nm, rr in res["runs"].items():
        for s in rr["result"].get("segments", []):
            pr = s.get("pres") or {}
            pres = "-"
            if pr:
                pres = "%s; exact %s / test %s%s" % ("SAME" if not pr.get("display_differs") else "DIFFERS",
                                                    dict(sorted((int(k), v) for k, v in pr["ref"].items())),
                                                    dict(sorted((int(k), v) for k, v in pr["test"].items())),
                                                    (", %d E interval(s) with other field counts" % pr["intervals_differing"])
                                                    if pr["intervals_differing"] else "")
            fe = s.get("fieldends") or {}
            fes = ("%d, %d outside the waits" % (fe["ends"], fe["non_wait"])) if fe.get("meaningful") else (
                "n/a (exact field timing)" if fe else "-")
            au = s.get("audio")
            aus = ("%d windows, %d flagged, worst %.3f" % (au["windows"], au["flagged"], au["worst"])) if au else "-"
            L.append("| %s | %d | %d-%d | %d-%d | %s | %d | %d | %s | %s | %s |" % (
                nm, s["seg"], s["a"], s["b"], s["fa"], s["fb"], "; ".join(s["names"])[:60], s["paired"], len(s["divs"]),
                pres, fes, aus))
    L.append("")
    L.append("## Divergences (one row per stretch of differing E points)")
    L.append("")
    if rows:
        L.append("| run | seg | E point | field | regions | variable | writer (pc, pr) | cause | spread | class | why |")
        L.append("|---|---|---|---|---|---|---|---|---|---|---|")
        for r in rows:
            L.append("| " + " | ".join(str(x) for x in r) + " |")
    else:
        L.append("None: every paired E point equal (state with the benign words out, live stack, TA stream, renders, "
                 "fields per E point, pads, CPU).")
    pics = os.path.join(c.dir, "pics_" + c.engine)
    if os.path.isdir(pics):
        L.append("")
        L.append("## Pictures")
        L.append("")
        for f in sorted(os.listdir(pics)):
            if f.startswith("sheet_"):
                L.append("- %s" % os.path.join(pics, f).replace("\\", "/"))
    open(os.path.join(c.dir, "report_%s.md" % c.engine), "w", encoding="utf-8").write("\n".join(L) + "\n")
    print("\n".join(L[:8]))
    print("report: %s" % os.path.join(c.dir, "report_%s.md" % c.engine))
    return n3


def cmd_passes(c):
    """Two-pass r2: r2 twice, pass A with the sound posted per line (only interrupts and devices relaxed, --line-engine)
    and pass B with the per-field sound (--engine): a divergence of B that A does not have comes from the sound clock;
    one both have comes from the rest (the interrupt timing)."""
    a_eng, b_eng = c.line_engine, c.engine
    res = {}
    for eng in (a_eng, b_eng):
        c.engine = eng
        res[eng] = load_compare(c)
    c.engine = b_eng

    def divs(r):
        out = {}
        for nm, rr in r["runs"].items():
            if rr["mode"] == "r2":
                for s in rr["result"].get("segments", []):
                    out.setdefault(s["seg"], {})
                    for dv in s["divs"]:
                        out[s["seg"]][dv["e"]] = dv
        return out
    A, Bd = divs(res[a_eng]), divs(res[b_eng])
    L = ["# Two-pass r2 (the two sound passes): %s (sound per line) against %s (sound per field), %s"
         % (a_eng, b_eng, c.rec), "",
         "| seg | divergences in A | in B | in B only (the sound clock) | in both (the interrupt timing) |",
         "|---|---|---|---|---|"]
    for si in sorted(set(A) | set(Bd)):
        a_, b_ = A.get(si, {}), Bd.get(si, {})
        only = sorted(e for e in b_ if not any(abs(e - x) <= 2 for x in a_))
        both = sorted(e for e in b_ if any(abs(e - x) <= 2 for x in a_))
        L.append("| %d | %d | %d | %s | %s |" % (si, len(a_), len(b_), ", ".join("E%d" % e for e in only[:12]) or "-",
                                                ", ".join("E%d" % e for e in both[:12]) or "-"))
    open(os.path.join(c.dir, "passes_%s_%s.md" % (a_eng, b_eng)), "w", encoding="utf-8").write("\n".join(L) + "\n")
    print("\n".join(L))
    return 0


def cmd_segments(c):
    ref = ref_dir(c)
    if not os.path.exists(p(ref, "sh.log")):
        print("no r1 run yet: the scene map's gameplay ranges")
        for a, b, cat, nm in load_scenes(c.scenes):
            if cat == "gameplay":
                print("  fields %d-%d %s" % (a, b, nm))
        return 0
    for s in segments(c, ref):
        print("seg %d: E%d-%d (%d E points), fields %d-%d, %s, state %s" % (s["i"], s["a"], s["b"], s["b"] - s["a"] + 1,
              s["fa"], s["fb"], "; ".join(s["names"]), s["state"]))
    return 0


def cmd_selftest(c):
    """One r2 run of a long gameplay segment (play3b's Chaos 0 fight unless --segs) with the exact interpreter from the
    segment's start (against the recompiled r1 and the lock by poll index) and two planted divergences in its second
    part. Split into two segments for the check:
      - the first 700 E points must be silent (exact against exact: every check equal);
      - a poke of the save's RTC stamp (a benign word) for 10 E points must be found one E point after it, as a benign
        word only (class 0), and gone after the restore;
      - a poke of the lives counter must be found one E point after it, persistent, named "lives" by the triage, class 3,
        with its writer (a write in the test run only)."""
    c.rec = c.rec or "play3b"
    r = RECS[c.rec]
    c.log = c.log or r["log"].format(trace=c.trace)
    c.scenes = c.scenes or r["scenes"].format(trace=c.trace)
    c.frames = c.frames or r["frames"]
    c.lock = r["lock"]
    c.dir = os.path.join(c.out, c.rec)
    c.engine = "exact-interp"
    ref = ensure_r1(c)
    segs = segments(c, ref)
    seg = segs[c.segs[0]] if c.segs else next(s for s in segs if s["b"] - s["a"] >= 900)
    a, b = seg["a"], seg["b"]
    X_r, _, _ = load_sx(p(ref, "sx.log"))
    stamp = X_r[a + 750]["bw"].split(",")[0].split(".")[0]
    orig = int(stamp, 16)
    pokes = "%d:8C6B67A0:4:%X,%d:8C6B67A0:4:%X,%d:8C752B20:1:63" % (a + 750, orig ^ 0x00010000, a + 760, orig, a + 800)
    c.engine_env = {"SA_STEPX_POKE": pokes}
    nm = "r2_selftest_s%d" % seg["i"]
    _, pts = load_sh(p(ref, "sh.log"))
    end = min(max(pts), b + c.post)
    env = test_env_r2(c, os.path.join(c.dir, nm), ref, seg)
    run_one(c, nm, pts[end]["field"] + 120, env)
    s1 = dict(seg, i=100, b=a + 699, fb=pts[a + 699]["field"], names=["selftest: silent part"])
    s2 = dict(seg, i=101, a=a + 700, fa=pts[a + 700]["field"], names=["selftest: planted part"])
    s2["state"] = list(X_r[a + 700]["st"])
    r_ = compare_run(c, ref, os.path.join(c.dir, nm), [s1, s2], "r2")
    res = {"rec": c.rec, "engine": "selftest", "segments": [s1, s2], "runs": {nm: {"mode": "r2", "result": r_}}}
    c.max_triage = 3
    triage_runs(c, res, {100: s1, 101: s2}, tag="selftest")
    c.engine = "selftest"
    make_pictures(c, res, "selftest")
    json.dump(res, open(os.path.join(c.dir, "compare_selftest.json"), "w"), indent=1)
    cmd_report(c)
    q1, q2 = r_["segments"]
    ok = True
    good = not q1["divs"] and not q1["flow"] and q1["paired"] >= 700
    print("selftest: exact interpreter against exact recompiled, 700 E points of gameplay, lock by poll index: %s "
          "(paired %d, %d divergences%s)" % ("SILENT, OK" if good else "NOT SILENT", q1["paired"], len(q1["divs"]),
                                              ", " + q1["flow"] if q1["flow"] else ""))
    ok &= good
    d1 = q2["divs"][0] if q2["divs"] else None
    cl1 = classify(d1, d1.get("tri")) if d1 else (None, "")
    good = bool(d1) and d1["e"] == a + 751 and d1["len"] == 10 and set(d1["kinds"]) == {"bw"} and cl1[0] == 0
    print("selftest: planted RTC-stamp poke E%d-E%d: %s (found at %s, %s E points, kinds %s, class %s: %s)" % (
        a + 750, a + 760, "FOUND AS BENIGN, OK" if good else "WRONG", d1 and "E%d" % d1["e"], d1 and d1["len"],
        d1 and d1["kinds"], cl1[0], cl1[1]))
    ok &= good
    d2 = q2["divs"][1] if len(q2["divs"]) > 1 else None
    tri = (d2 or {}).get("tri") or {}
    cl2 = classify(d2, tri) if d2 else (None, "")
    named = any((w.get("name") or "").startswith("lives") for w in tri.get("words", []))
    good = bool(d2) and d2["e"] == a + 801 and d2["persistent"] and cl2[0] == 3 and named and "test run only" in tri.get("cause", "")
    print("selftest: planted lives poke at E%d: %s (found at %s, %s, class %s; words %s; cause: %s; writer %s)" % (
        a + 800, "FOUND, OK" if good else "WRONG", d2 and "E%d" % d2["e"], d2 and d2["spread"], cl2[0],
        [(w["addr"], w["name"], w["ref"], w["test"]) for w in tri.get("words", [])[:3]], tri.get("cause"),
        tri.get("write_test")))
    ok &= good
    if len(q2["divs"]) > 2:
        print("selftest: %d more divergences in the planted part (expected 2): %s" % (
            len(q2["divs"]) - 2, [(dv["e"], dv["kinds"]) for dv in q2["divs"][2:6]]))
        ok = False
    print("selftest: %s" % ("OK" if ok else "FAILED"))
    return 0 if ok else 1


def main():
    if len(sys.argv) < 2 or sys.argv[1] in ("-h", "--help", "help"):
        print(__doc__)
        return 2
    c = parse_args(sys.argv[1:])
    if c.cmd == "selftest":
        return cmd_selftest(c)
    if not c.rec or not c.log:
        print("fastcheck: which recording? (%s, or --log/--scenes/--frames)" % ", ".join(RECS))
        return 2
    os.makedirs(c.dir, exist_ok=True)
    if c.cmd == "segments":
        return cmd_segments(c)
    if c.cmd == "run":
        cmd_run(c)
        return 0
    if c.cmd == "compare":
        cmd_compare(c)
        return 0
    if c.cmd == "triage":
        cmd_triage(c)
        return 0
    if c.cmd == "pictures":
        cmd_pictures(c)
        return 0
    if c.cmd == "report":
        return 1 if cmd_report(c) else 0
    if c.cmd == "passes":
        return cmd_passes(c)
    if c.cmd == "check":
        cmd_run(c)
        cmd_compare(c)
        cmd_triage(c)
        return 1 if cmd_report(c) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
