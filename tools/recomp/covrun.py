#!/usr/bin/env python3
"""Coverage matrix driver: warp-bot runs of the host runner (docs/COVERAGE.md).

usage:
  covrun.py matrix --exe EXE --runs DIR --chains FILE --kind trace|today [--jobs 2] [--locks DIR]
                   [--only NAME,...]
      run every chain of FILE (lines "name|char|targets|seed", targets as SA_WARP
      after "char:"), skipping runs already finished (done.txt says exit 0; a run
      that was cut off, crashed or lost its game is played again). Ctrl+C stops it
      at once. Exit 0: every chain is finished; 3: every chain was played, but some
      ended badly; 1: some chains could not be played; 130: Ctrl+C.
      kind trace = interpreter
      with SA_TRACE_BLOCKS (the trace and the per-frame reference); kind today =
      recompiled with the tables the exe was built with, SA_INTERP_DUMP over the
      bot windows and SA_BOT_SHOTS frame dumps; kind probe = recompiled without
      the state log (a quick look at which targets work).
  covrun.py report --runs DIR --chains FILE --base T.satb... [--csv-runs F] [--csv-targets F]
                   [--statelogs DIR]
      per run and per target: reached, bot frames, on-target share (the bot's own
      count and the scene log's), new blocks against the base traces, today's
      interpreted share, interpreter == recompiled per frame.

Every run: SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_STATELOG=1 SA_SCENELOG(_RAW)
SA_WARP SA_BOT_FRAMES SA_BOT_SEED SA_BOT_LIVES=1, in DIR/<name>_<kind>/ (the
runner writes build/host/ there). With --locks, a run holds one of the slots
emu1/emu2 (mkdir locks) for as long as its emulator runs.
"""
import argparse
import collections
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import threading
import time

COMMON = {"SA_RTC_BASE": "2400000000", "SA_NO_RENDER": "1", "SA_STATELOG": "1", "SA_BOT_LIVES": "1"}
FRAMES = 1000000  # cap; the warp bot ends the run after its last target
YIELD = 25  # seconds between giving a slot back and taking one again
SHORT = 100  # a window shorter than this many bot frames (the game left the level at once) is "short"
# The runner's lines for a game that went where the 3DS would end it (as GONE_LINES in tools/gates.sh, which says more). The
# PC runner goes on after that and ends with exit code 0, but the trace holds nothing more of the chain.
GONE = re.compile(r"cpu: frame \d+: lost: |cpu: lost fields [1-9]|cpu: lost fields 0, .* RAM [1-9]|mem: frame \d+: a guest store reached the pad")
CTRL_C = (0xC000013A, -signal.SIGINT)  # how a runner ends that hears the Ctrl+C itself (Windows, elsewhere)


def chains(path):
    out = []
    for line in open(path):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        f = line.split("|")
        # the name becomes a folder under --runs that a rerun deletes: plain names only
        if not re.match(r"^[A-Za-z0-9_.-]{1,64}$", f[0]) or ".." in f[0]:
            raise SystemExit("covrun: %s: chain name %r: letters, digits, '_', '.' and '-' only (at most 64), no '..'"
                             % (path, f[0]))
        out.append({"name": f[0], "char": int(f[1]), "targets": f[2], "seed": f[3] if len(f) > 3 and f[3] else "1",
                    "bot": f[4] if len(f) > 4 and f[4] else "3000"})
    return out


def env_for(c, kind, d):
    e = dict(COMMON)
    e.update({"SA_WARP": "%d:%s" % (c["char"], c["targets"]), "SA_BOT_SEED": c["seed"], "SA_BOT_FRAMES": c["bot"],
              "SA_SCENELOG": "scenes.txt", "SA_SCENELOG_RAW": "scenes_raw.txt"})
    if kind == "trace":
        e.update({"SA_NO_RECOMP": "1", "SA_TRACE_BLOCKS": "trace.satb"})
    elif kind == "probe":  # recompiled, no state log: which targets work, fast
        del e["SA_STATELOG"]
    else:
        e.update({"SA_INTERP_DUMP": "idump.txt", "SA_INTERP_BOT_ONLY": "1", "SA_BOT_SHOTS": "3"})
    return e


class Slots:
    def __init__(self, d):
        self.d = d

    def take(self, who, stop):
        while self.d and not stop.is_set():
            for s in ("emu1", "emu2"):
                p = os.path.join(self.d, s)
                try:
                    os.mkdir(p)
                except FileExistsError:
                    continue
                with open(os.path.join(p, "owner"), "w") as f:
                    f.write("find %s %d %s\n" % (who, os.getpid(), time.strftime("%H:%M:%S")))
                return p
            stop.wait(15)

    def give(self, p):
        if p:
            try:
                os.remove(os.path.join(p, "owner"))
            except OSError:
                pass
            os.rmdir(p)
            self.yielded = time.time()

    def pause(self, stop):
        """After giving a slot back: wait YIELD seconds before the next take, so other users of
        the slots (polling every 5-15 s) get their turn instead of losing every race."""
        if self.d and getattr(self, "yielded", None):
            stop.wait(max(0.0, YIELD - (time.time() - self.yielded)))


def finished(done):
    """does this done.txt say that the chain was played to its end?"""
    try:
        with open(done) as f:
            return f.read().startswith("exit 0,")
    except FileNotFoundError:
        return False


def run_one(a, c, kind, slots, stop, running):
    """plays a chain; "" when it came to its end, else how it ended, or None when Ctrl+C came (then it has no done.txt)"""
    d = os.path.join(a.runs, "%s_%s" % (c["name"], kind))
    if finished(os.path.join(d, "done.txt")):
        return ""
    if os.path.exists(d):
        runs = os.path.realpath(a.runs)
        if os.path.dirname(os.path.realpath(d)) != runs:
            raise SystemExit("covrun: %s is not a folder directly under %s: not deleted" % (d, runs))
        shutil.rmtree(d)
    os.makedirs(os.path.join(d, "build", "host"))
    e = dict(os.environ)
    e.update(env_for(c, kind, d))
    slots.pause(stop)
    slot = slots.take(c["name"] + "_" + kind, stop)
    t0 = time.time()
    try:
        with open(os.path.join(d, "log.txt"), "w") as lo, open(os.path.join(d, "err.txt"), "w") as er:
            with running["lock"]:
                if stop.is_set():
                    return None
                p = subprocess.Popen([a.exe, a.content, a.gdi, str(FRAMES)], cwd=d, env=e, stdout=lo, stderr=er)
                running["now"].append(p)
            rc = p.wait()
            running["now"].remove(p)
    finally:
        slots.give(slot)
    if rc in CTRL_C:  # it heard of it before we did
        stop.set()
    if stop.is_set():
        return None
    for f in ("ram_f0.bin", "ram.bin", "aram.bin"):
        p = os.path.join(d, "build", "host", f)
        if os.path.exists(p):
            os.remove(p)
    gone = ""
    with open(os.path.join(d, "log.txt")) as f, open(os.path.join(d, "state.txt"), "w") as s:
        for line in f:
            if line.startswith("state "):
                s.write(line)
            elif not gone and GONE.match(line):
                gone = line.strip()
    how = "exit %d" % rc + (" with the game lost (%s)" % gone if gone else "")
    with open(os.path.join(d, "done.txt"), "w") as f:
        f.write("%s, %.0f s\n%s\n" % (how, time.time() - t0,
                                     " ".join("%s=%s" % kv for kv in sorted(env_for(c, kind, d).items()))))
    print("%s %s: %s, %.0f s" % (c["name"], kind, how, time.time() - t0), flush=True)
    return how if rc or gone else ""


def cmd_matrix(a):
    cs = chains(a.chains)
    if a.only:
        cs = [c for c in cs if c["name"] in a.only.split(",")]
    slots = Slots(a.locks)
    todo = list(cs)
    lock = threading.Lock()
    stop = threading.Event()  # Ctrl+C: no worker starts another chain, and the runners are ended
    running = {"lock": threading.Lock(), "now": []}
    ended, unplayed = {}, {}  # name: how it ended ("": well), why it could not be played

    def worker():
        while not stop.is_set():
            with lock:
                if not todo:
                    return
                c = todo.pop(0)
            try:
                ended[c["name"]] = run_one(a, c, a.kind, slots, stop, running)
            except BaseException as e:  # a folder in use, a full disk: this chain alone
                unplayed[c["name"]] = "%s: %s" % (type(e).__name__, e)

    th = [threading.Thread(target=worker) for _ in range(a.jobs)]
    for t in th:
        t.start()
    while any(t.is_alive() for t in th):
        try:
            for t in th:
                t.join(0.2)  # Python on Windows hears no Ctrl+C in a join without a time
            if not stop.is_set():
                continue
        except KeyboardInterrupt:
            stop.set()
        with running["lock"]:
            for p in list(running["now"]):
                p.kill()
    left = [c["name"] for c in cs if ended.get(c["name"]) is None and c["name"] not in unplayed]
    if stop.is_set():
        print("covrun: stopped, %d of %d chains are not finished: the same command plays them" % (len(left), len(cs)), flush=True)
        return 130
    for what, those, rc in (("could not be played", unplayed, 1), ("ended badly", ended, 3)):
        bad = ["%s (%s)" % (n, x) for n, x in those.items() if x]
        if bad:
            print("covrun: %d of %d chains %s: %s" % (len(bad), len(cs), what, ", ".join(bad)), flush=True)
            return rc
    return 0


# ------------------------------------------------------------------ report
RE_REACH = re.compile(r"warpbot: target (\d+) reached level (\d+) act (\d+) char (\d+) mode (\w+) at frame (\d+)")
RE_END = re.compile(r"warpbot: target (\d+) end frame (\d+): (\d+) bot frames, (\d+) in gameplay, (\d+) on target; "
                    r"(\d+) insns, recompiled ([\d.]+)% \(native ([\d.]+)%\), interpreted ([\d.]+)%")
RE_DONE = re.compile(r"warpbot: target (\d+) done: (\d+) bot frames, (\d+) in gameplay, (\d+) on target")
RE_FAIL = re.compile(r"warpbot: target (\d+) FAILED \(level (-?\d+) act (-?\d+)\): (.*)")
RE_STUCK = re.compile(r"warpbot: frame (\d+): no free play .*targets (\d+)-(\d+) not run")


def parse_log(path):
    t = collections.defaultdict(dict)
    stuck = None
    if not os.path.exists(path):
        return t, None
    for line in open(path):
        if not line.startswith("warpbot:"):
            continue
        m = RE_REACH.match(line)
        if m:
            i = int(m.group(1))
            t[i].update(lv=int(m.group(2)), act=int(m.group(3)), ch=int(m.group(4)), mode=m.group(5),
                        reached=int(m.group(6)))
            continue
        m = RE_END.match(line)
        if m:
            t[int(m.group(1))].update(end=int(m.group(2)), insns=int(m.group(6)), recomp=float(m.group(7)),
                                      native=float(m.group(8)), interp=float(m.group(9)))
            continue
        m = RE_DONE.match(line)
        if m:
            t[int(m.group(1))].update(bot=int(m.group(2)), play=int(m.group(3)), on=int(m.group(4)),
                                      done_line=line.strip().split(": ", 1)[1])
            continue
        m = RE_FAIL.match(line)
        if m:
            t[int(m.group(1))].update(failed=m.group(4).strip())
            continue
        m = RE_STUCK.match(line)
        if m:
            stuck = (int(m.group(1)), int(m.group(2)), int(m.group(3)))
    return t, stuck


def scene_where(raw, a, b):
    """Frames a..b (inclusive) per (level, act) in game mode 4/5, from SA_SCENELOG_RAW (changes only)."""
    if not os.path.exists(raw):
        return None
    rows = []
    for line in open(raw):
        if line.startswith("#"):
            continue
        f = line.split()
        rows.append((int(f[0]), int(f[1], 16), int(f[3]), int(f[4])))
    where = collections.Counter()
    for k, (fr, mode, l, ac) in enumerate(rows):
        nxt = rows[k + 1][0] if k + 1 < len(rows) else 1 << 30
        lo, hi = max(fr, a), min(nxt - 1, b)
        if lo <= hi and mode in (4, 5):
            where[(l, ac)] += hi - lo + 1
    return where


def scene_share(raw, a, b, lv, act):
    """Share of frames a..b in game mode 4/5 at level lv act act (any level for lv < 0)."""
    where = scene_where(raw, a, b)
    if where is None:
        return None
    ok = sum(n for (l, ac), n in where.items() if lv < 0 or (l == lv and ac == act))
    return ok / max(1, b - a + 1)


def load_keys(paths):
    keys = set()
    for p in paths:
        d = open(p, "rb").read()
        n = struct.unpack_from("<I", d, 4)[0]
        for i in range(n):
            keys.add(struct.unpack_from("<II", d, 8 + i * 268))
    return keys


def parse_target_spec(spec):
    out = []
    for t in spec.split(";"):
        t = t.strip()
        if not t:
            continue
        t = t.split("@")[0]
        if t in ("s", "S"):
            out.append((-1, -1))
        else:
            lv, act = t.split(",")
            out.append((int(lv), int(act)))
    return out


def cmd_report(a):
    base = load_keys(a.base)
    cs = chains(a.chains)
    rr, tr = [], []
    for c in cs:
        dt = os.path.join(a.runs, c["name"] + "_trace")
        dd = os.path.join(a.runs, c["name"] + "_today")
        tt, stuck = parse_log(os.path.join(dt, "log.txt"))
        td, _ = parse_log(os.path.join(dd, "log.txt"))
        spec = parse_target_spec(c["targets"])
        n_ok = 0
        new_rec = new_bot = 0
        side = os.path.join(dt, "trace.satb.first.txt")
        if os.path.exists(side):
            for line in open(side):
                pc, h, cnt, first, bot = line.split()
                k = (int(pc, 16), int(h, 16))
                if k not in base:
                    new_rec += 1
                    if int(bot) > 0:
                        new_bot += 1
        same = None
        st, sd = os.path.join(dt, "state.txt"), os.path.join(dd, "state.txt")
        if os.path.exists(st) and os.path.exists(sd) and os.path.exists(os.path.join(dd, "done.txt")):
            same = open(st, "rb").read() == open(sd, "rb").read()
        if os.path.exists(st) and a.statelogs:  # the interpreter run's state lines: the per-frame reference
            out = os.path.join(a.statelogs, c["name"] + ".state.txt")
            shutil.copyfile(st, out + ".tmp")
            os.replace(out + ".tmp", out)
        nframes = sum(1 for _ in open(st)) if os.path.exists(st) else 0
        shares = []
        for i, (lv, act) in enumerate(spec):
            x = tt.get(i, {})
            y = td.get(i, {})
            status, reason = "failed", ""
            sc = None
            if "failed" in x:
                reason = x["failed"]
            elif "bot" not in x:
                reason = "not run (chain ended at frame %d)" % stuck[0] if stuck else "not run (run ended)"
            else:
                sc = scene_share(os.path.join(dt, "scenes_raw.txt"), x["reached"] + 1, x.get("end", x["reached"] + x["bot"]),
                                 lv, act)
                onp = x["on"] / max(1, x["bot"])
                if x["bot"] < SHORT:
                    status = "short"
                    reason = "the game left the level after %d bot frames" % x["bot"]
                elif onp >= 0.9 and (sc is None or sc >= 0.9) and x.get("play", 1) == 0:
                    status = "no control"
                    reason = "on target, but no frame with control on in the window (an event or control off)"
                elif onp >= 0.9 and (sc is None or sc >= 0.9):
                    status = "ok"
                    n_ok += 1
                else:
                    status = "partial" if onp > 0 else "failed"
                    reason = "on target %.0f%% (bot) %s (scene log)" % (100 * onp, "%.0f%%" % (100 * sc) if sc is not None else "-")
                    if x["lv"] != lv or (lv >= 0 and x["act"] != act):
                        reason += "; the game loaded level %d act %d" % (x["lv"], x["act"])
                    where = scene_where(os.path.join(dt, "scenes_raw.txt"), x["reached"] + 1,
                                        x.get("end", x["reached"] + x["bot"]))
                    other = [(n, la) for la, n in (where or {}).items() if la != (lv, act)]
                    if other:
                        n, (ol, oa) = max(other)
                        reason += "; then level %d act %d for %d frames" % (ol, oa, n)
            if "interp" in y:
                shares.append("%d:%.2f" % (i, y["interp"]))
            tr.append([c["name"], i, c["char"], lv, act, status, reason, x.get("reached", ""), x.get("bot", ""),
                       x.get("play", ""), "%.1f" % (100.0 * x["on"] / max(1, x["bot"])) if "on" in x else "",
                       "%.1f" % (100 * sc) if sc is not None else "", "%.2f" % y["interp"] if "interp" in y else "",
                       "%.2f" % y["recomp"] if "recomp" in y else ""])
        env = " ".join("%s=%s" % kv for kv in sorted(env_for(c, "trace", dt).items()))
        rr.append([c["name"], env, nframes, c["targets"], " ".join("%d:%s" % (i, tt[i].get("reached", "-")) for i in
                                                                  range(len(spec)) if i in tt),
                   " ".join("%d:%s" % (i, tt[i].get("bot", "-")) for i in range(len(spec)) if i in tt),
                   "%d/%d" % (n_ok, len(spec)), new_rec, new_bot, " ".join(shares),
                   "" if same is None else ("identical" if same else "DIFFERENT")])

    def w(path, head, rows):
        def line(r):
            return ",".join('"%s"' % str(x).replace('"', "'") if "," in str(x) else str(x) for x in r) + "\n"
        tmp = path + ".tmp"
        with open(tmp, "w", newline="\n") as f:
            f.write(line(head))
            for r in rows:
                f.write(line(r))
        os.replace(tmp, path)

    if a.csv_runs:
        w(a.csv_runs, ["run", "env (trace run; the today rerun drops SA_NO_RECOMP/SA_TRACE_BLOCKS, adds SA_INTERP_DUMP"
                       " SA_INTERP_BOT_ONLY=1 SA_BOT_SHOTS=3)", "frames", "targets", "reached_frame",
                       "bot_frames", "verified", "new_blocks_vs_base", "new_blocks_in_bot_windows",
                       "today_interpreted_pct_by_target", "interp_vs_recomp_per_frame"], rr)
    if a.csv_targets:
        w(a.csv_targets, ["run", "target", "char", "level", "act", "status", "reason", "reached_frame", "bot_frames",
                          "gameplay_frames", "on_target_pct_bot", "on_target_pct_scenelog", "today_interpreted_pct",
                          "today_recompiled_pct"], tr)
    st = collections.Counter(r[5] for r in tr)
    print("%d runs, %d targets: %s" % (len(rr), len(tr), ", ".join("%d %s" % (n, s) for s, n in st.most_common())))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    m = sub.add_parser("matrix")
    m.add_argument("--exe", required=True)
    m.add_argument("--runs", required=True)
    m.add_argument("--chains", required=True)
    m.add_argument("--kind", choices=("trace", "today", "probe"), required=True)
    m.add_argument("--jobs", type=int, default=2)
    m.add_argument("--locks")
    m.add_argument("--only")
    m.add_argument("--content", required=True)
    m.add_argument("--gdi", required=True)
    r = sub.add_parser("report")
    r.add_argument("--runs", required=True)
    r.add_argument("--chains", required=True)
    r.add_argument("--base", nargs="+", required=True)
    r.add_argument("--csv-runs")
    r.add_argument("--csv-targets")
    r.add_argument("--statelogs")
    a = ap.parse_args()
    if a.cmd == "matrix":
        if a.jobs > 2:
            sys.exit("at most two emulators at once")
        sys.exit(cmd_matrix(a))
    else:
        cmd_report(a)


if __name__ == "__main__":
    main()
