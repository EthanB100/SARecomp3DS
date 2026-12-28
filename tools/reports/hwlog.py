#!/usr/bin/env python3
"""hwlog.py - compare runs of sarecomp3ds's hardware test.

Reads run folders written by the hardware test (sdmc:/3ds/sarecomp/logs/NNNN/: boot.txt, log.txt,
frames.csv, shots/, crash.txt, hang.txt), the same build in Azahar, and the PC host runner
(SA_FRAMELOG=dir). Emulation is deterministic, so runs of the same replay compare frame by frame.

usage: python -I tools/reports/hwlog.py RUN [RUN ...] [options]
  --labels a,b,c     names for the runs (default: model/env from boot.txt)
  --seg N            segment size in frames (default 1000)
  --worst N          worst frames listed per run (default 15)
  --elf PATH         ELF of the build (default: the one in build/elf that says the log's build id and flags). The names and
                     lines of a crash's addresses are printed only from the program that crashed: the game and the
                     hardware test of one release have the same build id, so the flags must be the same too
  --addr2line PATH   arm-none-eabi-addr2line (default: devkitARM's)
  --csv DIR          also write the segment tables as CSV files

The first run is the reference for ratios and hash comparisons. Times: work = wall - excl - sleep
(excl = logging, SD flushes, hashes, screenshots, console; sleep = frame limiter).
"""
import argparse, bisect, csv, filecmp, glob, math, os, re, struct, subprocess, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "packaging"))
import elfid  # noqa: E402

PHASES = ["boot", "input", "emu", "hash", "present", "audio", "log", "flush", "shot", "sleep", "console", "csv",
          "exit", "done"]
CATS = ["sh4", "rnd", "aica", "gd", "syncw", "qfull", "prs", "snd", "sleep", "excl"]   # disjoint parts of wall
SUBS = ["tex", "gpuw", "wrk"]                                                          # tex in rnd, gpuw in prs, wrk = worker
FLAG_NAMES = {1: "render", 2: "present", 4: "fbpath", 8: "hash", 16: "shot", 32: "flush", 64: "mix", 128: "play",
              256: "replay", 512: "apt", 1024: "mark", 2048: "qfull", 1 << 26: "fps60", 1 << 27: "gpu"}


def devkitarm_tool(name):
    """devkitARM's NAME: in $DEVKITARM/bin, else in devkitPro's default folder, else NAME (found on PATH)."""
    for d in (os.environ.get("DEVKITARM", ""), "C:/devkitPro/msys2/opt/devkitpro/devkitARM"):
        for ext in ("", ".exe"):
            p = os.path.join(d, "bin", name + ext) if d else ""
            if p and os.path.isfile(p):
                return p
    return name


DEF_A2L = devkitarm_tool("arm-none-eabi-addr2line")
DEF_NM = devkitarm_tool("arm-none-eabi-nm")


def kv(rest):
    """'frame 12 t 3.4 key value ...' -> dict (values as float when numeric, trailing K/% stripped)."""
    toks = rest.split()
    d = {}
    i = 0
    while i + 1 < len(toks):
        k, v = toks[i], toks[i + 1]
        vv = v.rstrip("K%")
        try:
            d[k] = float(vv) if re.match(r"^-?[0-9.]+$", vv) else v
        except ValueError:
            d[k] = v
        i += 2
    return d


class Run:
    def __init__(self, path, label=None):
        self.path = path
        self.lines = []          # (type, rest)
        for name in ("boot.txt", "log.txt"):
            p = os.path.join(path, name)
            if os.path.exists(p) and not (name == "boot.txt" and os.path.exists(os.path.join(path, "log.txt"))):
                self._read_log(p)
        if not self.lines and os.path.exists(os.path.join(path, "boot.txt")):
            self._read_log(os.path.join(path, "boot.txt"))
        self.sys = [r for t, r in self.lines if t == "sys"]
        self.build = self._find(r"^build (\S+ \S+)") or self._find(r"^build (\S+)") or "?"
        self.flags = self._find(r'^build .*? flags "([^"]*)"')
        self.model = self._find(r"^model (\S+)") or "?"
        self.env = self._find(r"^env (\S+)") or ("host" if self.model == "host" else "?")
        self.memtype = self._find(r"^memtype (\d+ \(\S+\))") or "-"
        self.replay_fnv = self._find(r"^replay bytes \d+ fnv (\S+)") or "-"
        # the sphere query's far triangles (config trifar): "fast: trifar on|off"; a log from before them has no line: off
        # and the drawing work of a step that is not drawn (config hidden_draw): "fast: hidden on|off", the same
        # and the placed objects that are too far away (config objfar): "fast: objfar on|off", the same
        # and a model outside the picture left at once (config unseen): "fast: unseen on|off", the same
        # and Tails drawn once (config tails_once): "fast: tails once on|off", the same
        # and a sheet of water as one thing (config water): "fast: water N", a number for its parts, 0 or no line: off
        # (keymix=1 changes them from picture to picture: a state of its own)
        self.trifar, self.hidden, self.objfar, self.unseen, self.tails_once = (
            next((r.split()[-1] for t, r in self.lines if t == "fast" and re.match(rule + " (on|off)$", r)), "off")
            for rule in ("trifar", "hidden", "objfar", "unseen", "tails once"))
        self.water = next((r.split()[1] for t, r in self.lines if t == "fast" and re.match(r"water \d+$", r)), "0")
        self.water = "off" if self.water == "0" else self.water
        for t, r in self.lines:
            if t == "keymix" and r.startswith("other instruction counts: "):
                self.trifar, self.hidden, self.objfar, self.unseen, self.tails_once, self.water = (
                    "mixed" if name in r else old for name, old in
                    (("trifar", self.trifar), ("hidden_draw", self.hidden), ("objfar", self.objfar), ("unseen", self.unseen),
                     ("tails_once", self.tails_once), ("water", self.water)))
        # the controller bus's list (config busword): "maple: busword on|off", no line: off
        self.busword = next((r.split()[1] for t, r in self.lines if t == "maple" and re.match("busword (on|off)$", r)), "off")
        self.config = self._find(r"^config (.*)$") or "-"
        self.label = label or ("%s/%s" % (self.model, self.env))
        self.tick_hz, self.frames = self._read_csv(os.path.join(path, "frames.csv"))
        self.hashes = {}
        self.checks = {}
        for t, r in self.lines:
            if t == "hash":
                m = re.match(r"frame (\d+) (\S+) (\S+) (\S+)", r)
                if m:
                    self.hashes[int(m.group(1))] = (m.group(2).upper(), m.group(3).upper(), m.group(4).upper())
            elif t == "check":
                m = re.match(r"frame (\d+) replay (\S+)", r)
                if m:
                    self.checks[int(m.group(1))] = m.group(2)
        # what the replay's checkpoints compared, in the log's own words: less than everything when the run leaves out work
        # that its recording did not (trifar, objfar, hidden_draw, unseen, tails_once, water), or mixes that (keymix)
        said = [r for t, r in self.lines if "the checkpoints compare " in r]
        self.compared = ("sound RAM alone" if any("compare sound RAM alone" in r for r in said) else
                         "main and sound RAM, not the CPU" if said else "the CPU, main RAM and sound RAM")
        self.typed = {}
        for t, r in self.lines:
            self.typed.setdefault(t, []).append(r)
        self.crash = self._read_text("crash.txt")
        self.hang = self._read_text("hang.txt")
        # a crash names its own build: the log beside it may be of a later start, after an update
        m = re.search(r"^crash: build (\S+ \S+) flags ([^\r\n]*)", self.crash or "", re.M)
        self.crashed = (m.group(1), m.group(2).strip()) if m else (self.build, self.flags)
        self.shots = sorted(glob.glob(os.path.join(path, "shots", "*.bmp")))

    def _read_log(self, p):
        with open(p, "r", errors="replace") as f:
            for line in f:
                line = line.rstrip("\r\n")
                m = re.match(r"^([A-Za-z_][A-Za-z_0-9]*): ?(.*)$", line)
                if m:
                    self.lines.append((m.group(1), m.group(2)))
                elif line.startswith("DONE"):
                    self.lines.append(("done", line))

    def _read_text(self, name):
        p = os.path.join(self.path, name)
        return open(p, "r", errors="replace").read() if os.path.exists(p) else None

    def _find(self, rx):
        for r in self.sys:
            m = re.search(rx, r)
            if m:
                return m.group(1)
        return None

    @staticmethod
    def _read_csv(p):
        hz, rows = 268111856, {}
        if not os.path.exists(p):
            return hz, rows
        with open(p, "r", errors="replace") as f:
            header = None
            for line in f:
                if line.startswith("#"):
                    m = re.search(r"tick_hz (\d+)", line)
                    if m:
                        hz = int(m.group(1))
                    continue
                parts = line.strip().split(",")
                if header is None:
                    header = parts
                    continue
                if len(parts) != len(header):
                    continue   # a row cut by a crash or power-off
                row = {}
                for k, v in zip(header, parts):
                    try:
                        row[k] = int(v, 16) if k in ("chash", "pc", "flags", "topcmd", "mix") else int(v)
                    except ValueError:
                        row[k] = 0
                rows[row["frame"]] = row
        return hz, rows

    def work(self, r):
        return max(0, r.get("wall", 0) - r.get("excl", 0) - r.get("sleep", 0))


def fmt_ms(ticks, hz):
    return ticks * 1000.0 / hz


def section(title):
    print()
    print("=" * len(title))
    print(title)
    print("=" * len(title))


def table(rows, header):
    w = [max(len(str(x)) for x in col) for col in zip(header, *rows)] if rows else [len(h) for h in header]
    print("  ".join(str(h).rjust(n) for h, n in zip(header, w)))
    for r in rows:
        print("  ".join(str(x).rjust(n) for x, n in zip(r, w)))


def overview(runs):
    section("Runs")
    rows = []
    for r in runs:
        end = (r.typed.get("end") or ["-"])[-1]
        e = kv(end) if end != "-" else {}
        snd = (r.typed.get("Sound") or ["-"])
        sndd = next((s for s in snd if "decision" in s), snd[0])
        fr = max(r.frames) if r.frames else 0
        work = sum(r.work(x) for x in r.frames.values()) / r.tick_hz if r.frames else 0
        rows.append([r.label, r.build, r.memtype, r.env, fr, "%.2f" % (fr / work) if work else "-",
                     e.get("reason", "-"), "%s/%s" % (len([c for c in r.checks.values() if c == "match"]), len(r.checks))])
    table(rows, ["run", "build", "memtype", "env", "frames", "avgfps(work)", "end", "checks ok"])
    for r in runs:
        print("\n[%s] %s" % (r.label, r.path))
        for s in r.sys:
            if re.match(r"(heap|memtype|main prio|sd |dspfirm|speedup|replay|run |pmu|watchdog)", s):
                print("  sys: " + s)
        for s in r.typed.get("Sound", []):
            print("  Sound: " + s)
        for s in r.typed.get("audio", []):
            print("  audio: " + s)
        for s in r.typed.get("probe", []):
            print("  probe: " + s)
        for s in r.typed.get("error", []):
            print("  ERROR: " + s)
    builds = {r.build for r in runs if r.model != "host"}
    if len(builds) > 1:
        print("\nWARNING: different builds: %s" % ", ".join(sorted(builds)))
    fnvs = {r.replay_fnv for r in runs if r.replay_fnv != "-"}
    if len(fnvs) > 1:
        print("WARNING: different replay.txt files (fnv %s)" % ", ".join(sorted(fnvs)))


def hashes(runs):
    """The checkpoints' CPU, main RAM and sound RAM hashes. The CPU's has the instruction count in it, which the far
    triangles change (config trifar), and the placed objects that are passed over too (config objfar): runs in different
    states of one of them are compared by their main and sound RAM. The
    drawing work of a step that is not drawn (config hidden_draw) changes some words of main RAM too that nothing
    reads, and so do leaving a model outside the picture at once (config unseen), drawing Tails once (config
    tails_once) and a sheet of water as one thing (config water): runs in different states of these are compared by their
    sound RAM."""
    section("State hashes (every 3000 frames) and replay checks")
    frames = sorted(set().union(*[set(r.hashes) for r in runs]))
    hid = len({(r.hidden, r.unseen, r.tails_once, r.water) for r in runs}) > 1
    mixed = hid or len({(r.trifar, r.objfar) for r in runs}) > 1
    rows = []
    for f in frames:
        vals = [r.hashes.get(f) for r in runs]
        present = [v[2:] if hid else v[1:] if mixed else v for v in vals if v]
        agree = ("same sound RAM" if hid else "same RAM" if mixed else "same") if len(set(present)) == 1 else "DIFFER"
        rows.append([f] + [("%s %s %s" % v if v else "-") for v in vals] + [agree] +
                    [" ".join(r.checks.get(f, "-") for r in runs)])
    table(rows, ["frame"] + [r.label for r in runs] + ["runs", "check (vs replay.txt)"])
    for r in runs:
        if r.checks:
            print("%s against its replay.txt: %d of %d checkpoints match; they compared %s%s" % (
                r.label, sum(v == "match" for v in r.checks.values()), len(r.checks), r.compared,
                "" if r.compared.startswith("the CPU") else " (the recording was not made as this run plays: docs/CONSOLE_TESTING.md)"))
    ref = runs[0]
    for r in runs[1:]:
        if r.busword != ref.busword:
            print("%s vs %s: busword %s and %s: the game gets the pad in fields in which the other run's got none, from the "
                  "first use of the memory card on: a difference from there on is expected" %
                  (r.label, ref.label, r.busword, ref.busword))
        if (r.trifar, r.objfar, r.hidden, r.unseen, r.tails_once, r.water) != (
                ref.trifar, ref.objfar, ref.hidden, ref.unseen, ref.tails_once, ref.water):
            hid = (r.hidden, r.unseen, r.tails_once, r.water) != (ref.hidden, ref.unseen, ref.tails_once, ref.water)
            common = sorted(set(ref.hashes) & set(r.hashes))
            bad = [f for f in common if ref.hashes[f][1 + hid:] != r.hashes[f][1 + hid:]]
            print("%s vs %s: %s: other CPU%s hashes and instruction counts are expected; %ssound RAM %s" %
                  (r.label, ref.label, ", ".join("%s %s and %s" % (k, getattr(r, k), getattr(ref, k)) for k in
                                                 ("trifar", "objfar", "hidden", "unseen", "tails_once", "water")
                                                 if getattr(r, k) != getattr(ref, k)),
                   " and main RAM" if hid else "", "" if hid else "main and ",
                   "DIFFER first at checkpoint %d" % bad[0] if bad else
                   "equal at all %d common checkpoints" % len(common) if common else "not compared: no common checkpoint"))
            continue
        common = sorted(set(ref.frames) & set(r.frames))
        first = None
        for f in common:
            a, b = ref.frames[f], r.frames[f]
            if a.get("chash") != b.get("chash") or a.get("insns") != b.get("insns"):
                first = f
                break
        if first is None:
            print("%s vs %s: CPU hash and instruction counts equal on all %d common frames" % (r.label, ref.label, len(common)))
        else:
            a, b = ref.frames[first], r.frames[first]
            print("%s vs %s: FIRST DIVERGENCE at frame %d (chash %08X/%08X insns %d/%d pc %08X/%08X)" %
                  (r.label, ref.label, first, a["chash"], b["chash"], a["insns"], b["insns"], a["pc"], b["pc"]))


def topcmds(runs):
    """The top screen's command words per field (frames.csv topcmd/topw, the hardware tests since
    0.5.0) and the s3d: entries / topcmd: end lines: two builds that draw the same pictures send the same words.
    A field drawn in one run and not in the other is a timing difference (a held render shown a field earlier
    or later), counted apart; the two runs of the same build on the same day give the spread.
    From the third run on also: how many pictures have the words of one of the runs before (a top_switch run after a
    flat one and one in 3D: each of its pictures should be one or the other's)."""
    if not any("topcmd" in row for r in runs for row in r.frames.values()):
        return
    section("Top screen command words per field (topcmd, addresses masked; vs %s)" % runs[0].label)
    for r in runs:
        for t, rest in r.lines:
            if (t == "s3d" and rest.startswith("entries")) or (t == "topcmd" and rest.startswith("end")):
                print("%s: %s: %s" % (r.label, t, rest))
    ref = runs[0]
    for r in runs[1:]:
        common = sorted(set(ref.frames) & set(r.frames))
        same = differ = only_ref = only_run = 0
        first = None
        for f in common:
            a, b = ref.frames[f].get("topw", 0), r.frames[f].get("topw", 0)
            if a and b:
                if ref.frames[f].get("topcmd") == r.frames[f].get("topcmd") and a == b:
                    same += 1
                else:
                    differ += 1
                    if first is None:
                        first = f
            elif a:
                only_ref += 1
            elif b:
                only_run += 1
        print("%s vs %s: fields drawn in both %d: same words %d, other words %d%s; drawn only in %s %d, only in %s %d"
              % (r.label, ref.label, same + differ, same, differ,
                 " (first at field %d)" % first if first is not None else "", ref.label, only_ref, r.label, only_run))
    drawn = [{f: (row["topcmd"], row["topw"]) for f, row in r.frames.items() if "topcmd" in row and row.get("topw")}
             for r in runs]
    for i, r in enumerate(runs[2:], 2):
        got, prev = drawn[i], list(zip(runs[:i], drawn[:i]))
        same = ["the words of %s %d" % (p.label, sum(w.get(f) == v for f, v in got.items())) for p, w in prev]
        none = [f for f, v in got.items() if all(w.get(f) != v for _, w in prev)]
        print("%s: %d pictures: %s, of none of them %d%s"
              % (r.label, len(got), ", ".join(same), len(none), " (first at field %d)" % min(none) if none else ""))


def segments(runs, seg, csvdir):
    section("Speed per %d-frame segment (fps on work time; ratio to %s)" % (seg, runs[0].label))
    last = max(max(r.frames) for r in runs if r.frames) if any(r.frames for r in runs) else 0
    rows, out = [], []
    for s0 in range(1, last + 1, seg):
        row = ["%d-%d" % (s0, s0 + seg - 1)]
        fps = []
        for r in runs:
            fr = [r.frames[f] for f in range(s0, s0 + seg) if f in r.frames]
            if len(fr) < seg // 2:
                fps.append(None)
                row.append("-")
                continue
            w = sum(r.work(x) for x in fr) / r.tick_hz
            wall = sum(x["wall"] for x in fr) / r.tick_hz
            v = len(fr) / w if w else 0
            fps.append(v)
            row.append("%.2f (%.2f)" % (v, len(fr) / wall if wall else 0))
        for v in fps[1:]:
            row.append("%.2f" % (v / fps[0]) if v and fps[0] else "-")
        rows.append(row)
        out.append(row)
    hdr = ["frames"] + ["%s work(wall)" % r.label for r in runs] + ["x%s" % r.label for r in runs[1:]]
    table(rows, hdr)
    if csvdir:
        with open(os.path.join(csvdir, "segments.csv"), "w", newline="") as f:
            csv.writer(f).writerows([hdr] + out)
    for r in runs:
        if not r.frames:
            continue
        section("[%s] ms per second of wall time, per segment" % r.label)
        rows, out = [], []
        for s0 in range(1, last + 1, seg):
            fr = [r.frames[f] for f in range(s0, s0 + seg) if f in r.frames]
            if not fr:
                continue
            wall = sum(x["wall"] for x in fr)
            if not wall:
                continue
            vals = {c: sum(x.get(c, 0) for x in fr) for c in CATS + SUBS}
            other = wall - sum(vals[c] for c in CATS)
            row = ["%d-%d" % (s0, s0 + seg - 1)] + ["%.0f" % (vals[c] * 1000.0 / wall) for c in CATS] + \
                  ["%.0f" % (other * 1000.0 / wall)] + ["%.0f" % (vals[c] * 1000.0 / wall) for c in SUBS]
            bad = [c for c in CATS + SUBS if vals[c] * 1000.0 / wall > 1000.5]
            if bad:
                row.append("over 1000: " + ",".join(bad))
            rows.append(row)
            out.append(row)
        hdr = ["frames"] + CATS + ["other"] + SUBS
        table([x[:len(hdr)] for x in rows], hdr)
        for x in rows:
            if len(x) > len(hdr):
                print("  WARNING %s: %s" % (x[0], x[-1]))
        if csvdir:
            with open(os.path.join(csvdir, "categories_%s.csv" % re.sub(r"\W", "_", r.label)), "w", newline="") as f:
                csv.writer(f).writerows([hdr] + out)


def elf_info(path, nm):
    """(text_lo, text_hi, sorted guest-block list) from the ELF; tolerant of a missing nm."""
    lo = hi = None
    try:
        with open(path, "rb") as f:
            e = f.read(52)
            shoff, = struct.unpack_from("<I", e, 32)
            shentsize, shnum, shstrndx = struct.unpack_from("<HHH", e, 46)
            f.seek(shoff)
            sh = f.read(shentsize * shnum)
            secs = [struct.unpack_from("<IIIIIIIIII", sh, i * shentsize) for i in range(shnum)]
            stro = secs[shstrndx][4]
            for s in secs:
                f.seek(stro + s[0])
                name = f.read(32).split(b"\0")[0]
                if name == b".text":
                    lo, hi = s[3], s[3] + s[5]
    except (OSError, struct.error, IndexError):
        pass
    blocks = []
    try:
        out = subprocess.run([nm, "--defined-only", path], capture_output=True, text=True, timeout=600).stdout
        for line in out.splitlines():
            m = re.match(r"^([0-9a-f]+) [tT] (B_([0-9A-F]{8})_\w+)$", line)
            if m:
                blocks.append((int(m.group(3), 16), m.group(2)))
        blocks.sort()
    except (OSError, subprocess.SubprocessError):
        pass
    return lo, hi, blocks


def kind(flags):
    return "the hardware test" if "-DSA_HWTEST" in flags.split() else "the game"


def find_elf(build, flags, given, elfdir):
    """(the ELF of the program that a log is of, or None; what to say about it, or None). Addresses mean something only in
    that very program: every candidate is asked which build it is (elfid.py), its file name is not enough."""
    if build == "?" and not given:
        return None, None
    who = build + (", flags '%s'" % flags if flags is not None else "")
    if given:
        if not os.path.isfile(given):
            return None, "no file %s (--elf)" % given
        said = elfid.build_of(given)
        if not said:
            return given, "%s does not say which build it is: its names are right only if it is the program of %s" % (given, who)
        if said == (build, flags if flags is not None else said[1]):
            return given, None
        if flags == said[1] and said[0].split()[0] == build.split()[0] and not re.search("-dirty|^nogit", build):
            return given, ("%s is the same commit built at another time (%s): its names are right only if it was made from the same "
                           "generated files" % (given, said[0]))
        return None, "%s is another program (%s, %s, flags '%s') than the log's (%s): no names from it" % (
            given, kind(said[1]), said[0], said[1], who)
    near, right = [], []
    for p in sorted(glob.glob(os.path.join(glob.escape(elfdir), "*.elf"))):
        said = elfid.build_of(p)
        if said and said[0] == build:
            (right if flags in (None, said[1]) else near).append((p, said[1]))
    if len(right) > 1 and not all(filecmp.cmp(right[0][0], p, shallow=False) for p, _ in right[1:]):
        return None, "several programs in %s say %s: choose one with --elf (%s)" % (elfdir, who, ", ".join(p for p, _ in right))
    if right:
        return right[0][0], None
    if near:
        return None, "%s has only another program of the build %s (%s): no names from it, pass --elf. The log's flags: '%s'" % (
            elfdir, build, "; ".join("%s: %s, flags '%s'" % (os.path.basename(p), kind(f), f) for p, f in near), flags)
    return None, None


def guest_name(pc, blocks):
    if not blocks:
        return ""
    i = bisect.bisect_right(blocks, (pc, "\x7f")) - 1
    if i >= 0 and pc - blocks[i][0] < 0x400:
        return "%s+%X" % (blocks[i][1], pc - blocks[i][0])
    return ""


def addr2line(a2l, elf, addrs):
    if not elf or not addrs:
        return {}
    try:
        out = subprocess.run([a2l, "-a", "-f", "-i", "-C", "-e", elf] + ["%08X" % a for a in addrs],
                             capture_output=True, text=True, timeout=600).stdout.splitlines()
    except (OSError, subprocess.SubprocessError):
        return {}
    # -a: each address line (0x...) is followed by (function, file:line) pairs, innermost inlined frame first
    res, cur, pairs = {}, None, []
    def done():
        if cur is not None and pairs:
            res[cur] = " <- ".join("%s (%s)" % (f, os.path.basename(l)) for f, l in pairs)
    i = 0
    while i < len(out):
        line = out[i]
        if line.startswith("0x"):
            done()
            cur, pairs = int(line, 16), []
            i += 1
        else:
            pairs.append((line, out[i + 1] if i + 1 < len(out) else "?"))
            i += 2
    done()
    return res


def worst(runs, n, elfs):
    for r in runs:
        if not r.frames:
            continue
        section("[%s] worst %d frames by work time" % (r.label, n))
        top = sorted(r.frames.values(), key=r.work, reverse=True)[:n]
        blocks = elfs[r.build, r.flags][1][2]
        rows = []
        for x in top:
            fl = ",".join(v for k, v in FLAG_NAMES.items() if x.get("flags", 0) & k)
            parts = " ".join("%s %.0f" % (c, fmt_ms(x.get(c, 0), r.tick_hz)) for c in CATS if x.get(c, 0) * 1000 > r.tick_hz)
            rows.append([x["frame"], "%.1f" % fmt_ms(r.work(x), r.tick_hz), parts, "%08X" % x.get("pc", 0),
                         guest_name(x.get("pc", 0), blocks), fl])
        table(rows, ["frame", "work ms", "categories >= 1 ms", "guest pc", "block", "flags"])
        ft = sorted(r.work(x) for x in r.frames.values())
        if ft:
            q = lambda p: fmt_ms(ft[min(len(ft) - 1, int(p * len(ft)))], r.tick_hz)
            print("frame time (work) p50 %.1f p90 %.1f p99 %.1f max %.1f ms" % (q(0.5), q(0.9), q(0.99), q(1.0)))


def summaries(runs):
    for r in runs:
        section("[%s] excluded time, flushes, events" % r.label)
        if r.frames:
            tot = lambda c: sum(x.get(c, 0) for x in r.frames.values()) / r.tick_hz
            print("wall %.1f s, work %.1f s, excl %.1f s, sleep %.1f s, gd %.1f s, syncw %.1f s, qfull %.1f s" %
                  (tot("wall"), sum(r.work(x) for x in r.frames.values()) / r.tick_hz, tot("excl"), tot("sleep"),
                   tot("gd"), tot("syncw"), tot("qfull")))
        fl = [kv(x) for x in r.typed.get("flush", []) if x.split()[2:3] == ["n"]]
        if fl:
            ms = [x.get("ms", 0) for x in fl]
            thr = [x for x in fl if x.get("thr") == 1]
            # thr 1: the log writer thread wrote them, the emulation thread only handed them over
            # and waited for it qwait times (a nearly full half, a flush_all)
            print("flushes %d, %.0f ms total, avg %.1f ms, max %.1f ms, dropped lines %s%s" %
                  (len(fl), sum(ms), sum(ms) / len(ms), max(ms), fl[-1].get("drop", 0),
                   "; %d of them by the log writer thread: the emulation thread waited for it %d times, %.0f ms"
                   " (and for the files' lock %d times, %.0f ms)" % (len(thr), fl[-1].get("qwait", 0),
                   fl[-1].get("qwaitms", 0), fl[-1].get("iowait", 0), fl[-1].get("iowaitms", 0)) if thr else ""))
        for x in r.typed.get("apt", []):
            print("apt: " + x)
        for x in r.typed.get("user", []):
            print("user: " + x)
        for x in r.typed.get("hang", []):
            print("hang (log): " + x)
        # the GPU wait's lines (pvr_c3d.c gpu_frame_begin: a frame the GPU had not finished after 1 s, its GX
        # queue, the recovery, the registers); the once-per-second 'gpu: frame N t T ...' lines are below
        for x in r.typed.get("gpu", []):
            if not x.startswith("frame "):
                print("gpu (wait): " + x)
        for t in ("snd", "disc", "mem", "gpu"):
            # the once-per-second lines only ('frame N t T ...'): boot lines share the tags
            # ('disc: sa.gdi ...', 'disc: IP.BIN ...', 'mem: stage ...')
            L = [kv(x) for x in r.typed.get(t, []) if x.startswith("frame ")]
            if not L:
                continue
            keys = [k for k, v in L[0].items() if isinstance(v, float) and k not in ("frame", "t")]
            avg = " ".join("%s %.4g/%.4g" % (k, sum(d.get(k, 0) for d in L if isinstance(d.get(k), float)) / len(L),
                                             max(d.get(k, 0) for d in L if isinstance(d.get(k), float))) for k in keys)
            print("%s (avg/max over %d s): %s" % (t, len(L), avg))
        bat = r.typed.get("bat", [])
        if bat:
            print("battery first: %s" % bat[0])
            print("battery last:  %s" % bat[-1])
        pmu = [kv(x) for x in r.typed.get("pmu", [])]
        if pmu:
            print("performance counters (%d samples):" % len(pmu))
            by = {}
            for d in pmu:
                by.setdefault(int(d.get("set", 0)), []).append(d)
            for s, L in sorted(by.items()):
                names = [k for k in L[0] if k not in ("frame", "t", "set", "ccnt", "mhz", "scu0", "scu1", "scu2", "scu3",
                                                       "scu4", "scu5", "scu6", "scu7", "clk", "l2")]
                cc = sum(d.get("ccnt", 0) for d in L)
                ev = ["%s %.3g per kcycle" % (k, 1000.0 * sum(d.get(k, 0) for d in L) / cc) for k in names if cc]
                mhz = sum(d.get("mhz", 0) for d in L) / len(L)
                print("  set %d: mhz %.1f, %s" % (s, mhz, ", ".join(ev)))
                if s == 0 and cc and "inst" in names:
                    inst = sum(d.get("inst", 0) for d in L)
                    if inst:
                        print("         CPI %.2f, icache misses per 1000 inst %.2f" %
                              (cc / inst, 1000.0 * sum(d.get("icmiss", 0) for d in L) / inst))
            scu = ["scu%d" % i for i in range(8) if any(("scu%d" % i) in d for d in pmu)]
            secs = sum(1 for d in pmu if "scu0" in d)
            if secs:
                print("  SCU counters, average a second: " + ", ".join(
                    "%s %.4g" % (k, sum(d.get(k, 0) for d in pmu if k in d) / max(1, sum(1 for d in pmu if k in d)))
                    for k in scu))
        # swait: frame F t T secs S kind K waits N ms M max_us X <lower edge us>:<count> ... (the hardware test)
        sw = {}
        for x in r.typed.get("swait", []):
            t = x.split()
            try:
                k = t[t.index("kind") + 1]
                e = sw.setdefault(k, {"waits": 0, "ms": 0.0, "max": 0, "secs": 0, "bins": {}})
                e["waits"] += int(t[t.index("waits") + 1])
                e["ms"] += float(t[t.index("ms") + 1])
                e["max"] = max(e["max"], int(t[t.index("max_us") + 1]))
                e["secs"] += int(t[t.index("secs") + 1])
                for tok in t:
                    if ":" in tok:
                        a, c = tok.split(":")
                        e["bins"][int(a)] = e["bins"].get(int(a), 0) + int(c)
            except (ValueError, IndexError):
                continue
        for k, e in sorted(sw.items()):
            n = e["waits"]
            print("sound waits %s: %d waits, %.1f ms in all, %.2f ms average, longest %d us, over about %d s;"
                  " by lower edge (us): %s" % (k, n, e["ms"], e["ms"] / n if n else 0.0, e["max"], e["secs"],
                                 " ".join("%d:%d" % (a, c) for a, c in sorted(e["bins"].items()))))


def threads_probes_stamps(runs):
    """Where the threads run, the boot CPU probes' lines and the stamps' per-second figures."""
    for r in runs:
        tc = [x for x in r.sys if x.startswith("thread cores:")]
        probes = [x for x in r.typed.get("probe", []) if x.split()[:1] and x.split()[0] in
                  ("kit", "core3", "core2", "sched", "flush", "cpu")]
        stamps = r.typed.get("stamp", [])
        if not (tc or probes or stamps):
            continue
        section("[%s] thread cores, probes, stamps" % r.label)
        for x in tc:
            print("sys: " + x)
        for x in r.sys:
            if x.startswith(("disc read-ahead core", "log writer core", "whereprof sampler on core", "stamps ",
                            "pad sampler", "pad ring", "pad fields")):
                print("sys: " + x)
        for x in probes:
            print("probe: " + x)
        if stamps:
            nums = {"run": [], "adv": [], "fix": [], "cost": [], "nrun": [], "nadv": []}
            for x in stamps:
                m = re.search(r"ms/s run ([0-9.]+) adv ([0-9.]+) fix ([0-9.]+)", x)
                if m:
                    for k, v in zip(("run", "adv", "fix"), m.groups()):
                        nums[k].append(float(v))
                m = re.search(r"calls run ([0-9.]+) adv ([0-9.]+)", x)
                if m:
                    nums["nrun"].append(float(m.group(1)))
                    nums["nadv"].append(float(m.group(2)))
                m = re.search(r"= ([0-9.]+)% of the emulation", x)
                if m:
                    nums["cost"].append(float(m.group(1)))
            av = lambda k: sum(nums[k]) / len(nums[k]) if nums[k] else 0.0
            print("stamps (%d seconds): ms/s run %.1f adv %.1f fix %.1f | calls a field run %.2f adv %.2f | clock reads cost %.3f%% of "
                  "the emulation (max %.3f%%)" % (len(stamps), av("run"), av("adv"), av("fix"), av("nrun"), av("nadv"), av("cost"),
                                                   max(nums["cost"]) if nums["cost"] else 0.0))
            print("   per-field detail: python -I tools/reports/benchreport.py %s --stamps" % os.path.join(r.path, "log.txt"))


def crashes(runs, elfs, a2l):
    for r in runs:
        if not r.crash and not r.hang:
            continue
        elf, (lo, hi, blocks) = elfs[r.crashed]
        if r.crash:
            section("[%s] CRASH" % r.label)
            head = [l for l in r.crash.splitlines() if l.startswith("crash:")][:8]
            print("\n".join(head))
            m = {k: int(v, 16) for k, v in re.findall(r"\b(pc|lr|far|fsr|sp) ([0-9A-F]{8})", " ".join(head))}
            ph = re.search(r"phase (\d+)", r.crash)
            if ph:
                p = int(ph.group(1))
                print("phase: %s" % (PHASES[p] if p < len(PHASES) else p))
            stack = [int(w, 16) for l in r.crash.splitlines() if l.startswith("stack ") for w in l.split(":")[1].split()]
            cand = [m[k] for k in ("pc", "lr") if k in m]
            if lo is not None:
                cand += [w for w in stack if lo <= w < hi][:24]
            sym = addr2line(a2l, elf, cand)
            for a in cand:
                print("  %08X %s" % (a, sym.get(a, "(no ELF: pass --elf)" if not elf else "?")))
            if "far" in m:
                print("fault address %08X; 0x07FFxxxx, just below the heap = main stack overflow; 0x0D001000 and up = past the end of the emulated RAM;"
                      " compare with sys: ptr" % m["far"])
        if r.hang:
            section("[%s] HANG" % r.label)
            of = re.search(r"^hang: build (\S+ \S+)", r.hang, re.M)      # it names its own build too, but not the flags
            blocks = elfs[r.build, r.flags][1][2] if not of or of.group(1) == r.build else []
            for l in r.hang.splitlines():
                if l.startswith("hang:"):
                    print(l)
                    ph = re.search(r"phase (\d+)", l)
                    if ph and int(ph.group(1)) < len(PHASES):
                        print("  phase = %s" % PHASES[int(ph.group(1))])
                    pcs = re.findall(r"\b(8C[0-9A-F]{6})\b", l)
                    for p in pcs[:8]:
                        n = guest_name(int(p, 16), blocks)
                        if n:
                            print("  guest %s %s" % (p, n))
        luma = glob.glob(os.path.join(r.path, "..", "..", "luma", "dumps", "arm11", "*.dmp"))
        if luma:
            print("Luma dumps next to the logs: %s" % ", ".join(luma))


def read_bmp(p):
    d = open(p, "rb").read()
    if d[:2] != b"BM":
        return None
    off, = struct.unpack_from("<I", d, 10)
    w, h = struct.unpack_from("<ii", d, 18)
    bpp, = struct.unpack_from("<H", d, 28)
    if bpp != 24:
        return None
    return w, abs(h), d[off:off + ((w * 3 + 3) & ~3) * abs(h)]


def shots(runs):
    names = {}
    for i, r in enumerate(runs):
        for p in r.shots:
            names.setdefault(os.path.basename(p), {})[i] = p
    if not any(len(v) > 1 for v in names.values()):
        return
    section("Screenshots compared with %s (pixels that differ, PSNR)" % runs[0].label)
    rows = []
    for n in sorted(names):
        v = names[n]
        if 0 not in v:
            continue
        a = read_bmp(v[0])
        row = [n]
        for i in range(1, len(runs)):
            b = read_bmp(v[i]) if i in v else None
            if not a or not b or a[:2] != b[:2]:
                row.append("-")
                continue
            diff = sum(1 for x, y in zip(a[2], b[2]) if x != y)
            se = sum((x - y) * (x - y) for x, y in zip(a[2], b[2]))
            psnr = 99.0 if not se else 10 * math.log10(255 * 255 * len(a[2]) / se)
            row.append("%d bytes, %.1f dB" % (diff, psnr))
        rows.append(row)
    table(rows, ["shot"] + [r.label for r in runs[1:]])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("runs", nargs="+")
    ap.add_argument("--labels")
    ap.add_argument("--seg", type=int, default=1000)
    ap.add_argument("--worst", type=int, default=15)
    ap.add_argument("--elf")
    ap.add_argument("--elfdir", default="build/elf")
    ap.add_argument("--addr2line", default=DEF_A2L if os.path.exists(DEF_A2L) else "arm-none-eabi-addr2line")
    ap.add_argument("--nm", default=DEF_NM if os.path.exists(DEF_NM) else "arm-none-eabi-nm")
    ap.add_argument("--csv")
    a = ap.parse_args()
    labels = a.labels.split(",") if a.labels else []
    runs = [Run(p, labels[i] if i < len(labels) else None) for i, p in enumerate(a.runs)]
    seen = {}
    for r in runs:
        if r.label in seen:
            seen[r.label] += 1
            r.label = "%s#%d" % (r.label, seen[r.label])
        else:
            seen[r.label] = 1
    if a.csv:
        os.makedirs(a.csv, exist_ok=True)
    elfs = {}       # (build id, flags): (the ELF or None, what elf_info read from it)
    for r in runs:
        for of in ((r.build, r.flags), r.crashed):
            if of not in elfs:
                elf, say = find_elf(*of, a.elf, a.elfdir) if r.model != "host" else (None, None)
                elfs[of] = elf, elf_info(elf, a.nm) if elf else (None, None, [])
                if say:
                    print("WARNING: [%s] %s" % (r.label, say))
    overview(runs)
    hashes(runs)
    topcmds(runs)
    segments(runs, a.seg, a.csv)
    worst(runs, a.worst, elfs)
    summaries(runs)
    threads_probes_stamps(runs)
    crashes(runs, elfs, a.addr2line)
    shots(runs)


if __name__ == "__main__":
    main()
