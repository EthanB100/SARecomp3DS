#!/usr/bin/env python3
"""Explain where interpreted SH-4 instructions come from.

usage: interp_report.py DUMP [DUMP ...] [--min-count N] [--table source/recomp/recomp_table.c]
                        [--top N] [--windows] [--compare HOSTDUMP] trace.satb [...]

DUMP is one of:
  - a host dump, from the host runner with SA_INTERP_DUMP=<dump.txt>;
  - an interpreted-PC profile in windows (WWW_lvLLaA.txt, one per level window, WWW_exit.txt at
    the end, partial.txt): the host's SA_IPROF_DIR folder, or the interp/ folder older 3DS
    builds wrote;
  - a folder: every *.txt in it (or in its interp/ subfolder) as 3DS windows. partial.txt is
    the open window's snapshot (written every 10 minutes); it is used only when no other file
    has its window number (a session cut short by closing the emulator).
Arguments ending in .satb are the traces the blocks were generated from; the others are dumps.
Several dumps are added up (the windows of a session make the whole session).

Every interpreted entry (the first instruction of an interpreted run, or a jump target inside
one) is put in one class:

  hle            the HLE page at 0x8C001000 (system calls handled natively)
  not-ram        outside main RAM
  budget         a verified block exists but did not fit the rest of the slice
  variant-*      blocks exist for the PC but none matches the code there now
  slice-start    a time slice began where no block starts: the previous slice
                 ended inside a block that did not fit (the other half of
                 budget)
  filtered       the exact (PC, code) was traced, below --min-count
  static-dropped a static-discovery record (count 0) without a block: left
                 out by --budget-kb (in-static-dropped: inside such a record)
  other-variant  the PC was traced only with different code
  mid-*          inside a generated block (no block starts there); the suffix
                 says how the interpreter got there (block: a block or native
                 block left there; irqexit: a block stopped early because a
                 store or SR write set irq_dirty; rte: an interrupt handler
                 returned; jump/hle)
  never          not traced at all

The 3DS profile does not know how the interpreter was reached or what the block lookup
found (ctx 0, cls 255 in its E lines), so its entries get the classes the table and the
traces alone can give: block-exists (a block starts at the PC: a variant mismatch, the
slice budget or a slice start), filtered, traced-not-generated, other-variant, mid-block,
in-filtered-block, never, hle, not-ram.

Rejects (code checks that failed, the 3DS status line's "bad") are listed by PC with how
many lookups then found no matching variant at all (host dumps only).

--windows      one row per 3DS window (frames, level, act, character, interpreted share)
--compare H    compare the dumps (added up) with H from the host replay of the same session
               (recompiled with the 3DS build's tables): totals, 256-byte buckets (B lines when
               both have them, else each entry's PC) and the entries by (PC, code hash). H is
               either a folder of the host's own profile windows (a runner built with
               -DSA_INTERP_PROFILE, SA_IPROF_DIR; the same counters as the 3DS): then also
               window by window, and every difference is a bug; or a host dump
               (SA_INTERP_DUMP), which counts a little differently (the HLE page, entries split
               by how the interpreter was reached, no table limit), so expect small differences.
               Exit code 1 on a difference.
"""
import collections
import glob
import os
import re
import struct
import sys

CTX = ["slice", "block", "irqexit", "irq", "rte", "interp", "jump", "hle"]
LEVELS = {0: "Hedgehog Hammer", 1: "Emerald Coast", 2: "Windy Valley", 3: "Twinkle Park", 4: "Speed Highway",
          5: "Red Mountain", 6: "Sky Deck", 7: "Lost World", 8: "Ice Cap", 9: "Casinopolis", 10: "Final Egg",
          12: "Hot Shelter", 15: "Chaos 0", 16: "Chaos 2", 17: "Chaos 4", 18: "Chaos 6", 19: "Perfect Chaos",
          20: "Egg Hornet", 21: "Egg Walker", 22: "Egg Viper", 23: "ZERO", 24: "E-101 Beta", 25: "E-101 mkII",
          26: "Station Square", 29: "Egg Carrier outside", 32: "Egg Carrier inside", 33: "Mystic Ruins",
          34: "The Past", 35: "Twinkle Circuit", 36: "Sky Chase 1", 37: "Sky Chase 2", 38: "Sand Hill",
          39: "SS Chao Garden", 40: "EC Chao Garden", 41: "MR Chao Garden", 42: "Chao Race"}
CHARS = {0: "Sonic", 2: "Tails", 3: "Knuckles", 5: "Amy", 6: "Gamma", 7: "Big"}


def load_trace(path):
    data = open(path, "rb").read()
    assert data[:4] == b"SATB", path
    n = struct.unpack_from("<I", data, 4)[0]
    rec = 12 + 256
    for i in range(n):
        pc, h, count = struct.unpack_from("<III", data, 8 + i * rec)
        yield pc, h, count


def num(s):
    """'5400', '5.81e9', '1.9e8' -> int"""
    try:
        return int(s)
    except ValueError:
        return int(round(float(s)))


class Dump:
    """One dump file. kind 'host' (SA_INTERP_DUMP) or '3ds' (a profile in windows, the 3DS's format)."""

    def __init__(self, path):
        self.path = path
        self.kind = "host"
        self.meta = {}
        self.total = self.interp = 0
        self.recomp = self.native = None
        self.ents = []          # (pc, hash, ctx, cls, entries, insns)
        self.buckets = {}       # 256-byte bucket (0C000000-based) -> interpreted instructions
        self.rej = []           # (pc, rejects, unresolved)
        self.dropped = 0
        self.total_approx = False   # the 3DS header rounds its figures (%.3e)
        self.interp_hdr = None
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("#"):
                    self._header(line[1:].split())
                    continue
                p = line.split()
                if not p:
                    continue
                try:
                    if p[0] == "E" and len(p) >= 7:
                        self.ents.append((int(p[1], 16), int(p[2], 16), int(p[3]), int(p[4]), num(p[5]), num(p[6])))
                    elif p[0] == "B" and len(p) >= 3:
                        b = bucket(int(p[1], 16))
                        self.buckets[b] = self.buckets.get(b, 0) + num(p[2])
                    elif p[0] == "R" and len(p) >= 4:
                        self.rej.append((int(p[1], 16), int(p[2]), int(p[3])))
                except ValueError:
                    continue            # a line cut short (the session's log was closed mid-write)
        if self.kind == "3ds" and self.ents:
            # the header's figures are rounded (%.3e); the E lines (with the spill entry
            # 'E 00000000 00000000' of the dropped ones) hold every interpreted instruction
            self.interp_hdr = self.interp
            self.interp = sum(e[5] for e in self.ents)

    def _header(self, f):
        if f[:1] == ["total_insns"] and len(f) >= 4:          # host: '# total_insns N interpreted M'
            self.total, self.interp = num(f[1]), num(f[3])
            return
        if f[:3] == ["sarecomp", "interp", "profile"]:          # 3DS: '# sarecomp interp profile v1 build ...'
            self.kind = "3ds"
            f = f[4:]

        def find(k):
            try:
                i = f.index(k)
            except ValueError:
                return None
            return f[i + 1] if i + 1 < len(f) else None

        def val(*keys):
            for k in keys:
                v = find(k)
                if v is not None:
                    try:
                        return num(v)
                    except ValueError:
                        pass
            return None

        for k in ("insns", "interp", "recomp", "native", "entries", "dropped"):
            if find(k) is not None:
                self.kind = "3ds"
        v = val("insns", "total_insns")
        if v is not None:
            self.total = v
            if "e" in (find("insns") or "").lower():
                self.total_approx = True
        v = val("interp", "interpreted")
        if v is not None:
            self.interp = v
        self.recomp = val("recomp") if find("recomp") is not None else self.recomp
        self.native = val("native") if find("native") is not None else self.native
        if find("dropped") is not None:
            self.dropped = val("dropped") or 0
        for k in ("session", "window", "frames", "level", "act", "char", "mode"):
            v = find(k)
            if v is not None:
                self.meta[k] = v
        b = find("build")
        if b is not None:
            i = f.index("build")
            if i + 2 < len(f) and re.match(r"\d{4}-\d\d-\d\dT", f[i + 2]):
                b += " " + f[i + 2]                             # the build id is two words (commit, time)
            self.meta["build"] = b

    def window(self):
        try:
            return int(self.meta.get("window", "-1"))
        except ValueError:
            return -1

    def place(self):
        m = self.meta
        try:
            lv, act = int(m.get("level")), int(m.get("act"))
            mode = int(m.get("mode", "4"), 16)
            name = place_name(mode, lv, act)
        except (TypeError, ValueError):
            name = "?"
        try:
            ch = CHARS.get(int(m.get("char")), "char " + m.get("char"))
        except (TypeError, ValueError):
            ch = "?"
        return name, ch


MODES = {1: "SEGA logo", 8: "boot movies", 0xA: "title and menus", 0xB: "title and menus", 0x10: "story start"}


def place_name(mode, lv, act):
    """A window's place: a level only in game modes 4/5 (the level variables keep their old
    values, often 0, through the menus, the boot and a story's opening movie)."""
    if mode not in (4, 5):
        return MODES.get(mode, "game mode %X" % mode)
    if lv == 0 and mode == 5:
        return "story opening"          # level 0 in a field: the opening movie before the first level
    return "%s %d" % (LEVELS.get(lv, "level %d" % lv), act + 1)


def bucket(a):
    """A 256-byte bucket of main RAM, mirror bits dropped (0C000000-0CFFFF00)."""
    return 0x0C000000 | (a & 0x00FFFF00)


def expand(args):
    """Dumps from the arguments: files, and folders of 3DS windows."""
    out = []
    for a in args:
        if not os.path.isdir(a):
            out.append(a)
            continue
        d = os.path.join(a, "interp") if os.path.isdir(os.path.join(a, "interp")) else a
        files = sorted(glob.glob(os.path.join(d, "*.txt")))
        full = [p for p in files if os.path.basename(p) != "partial.txt"]
        part = [p for p in files if os.path.basename(p) == "partial.txt"]
        if part:
            w = Dump(part[0]).window()
            if w < 0 or all(Dump(p).window() != w for p in full):
                full.append(part[0])
            else:
                print("note: %s skipped: window %d has its own file" % (part[0], w))
        if not full:
            sys.exit("interp_report: no dumps in %s" % a)
        out.extend(full)
    return out


def per_key(dumps):
    """(pc, hash) -> [entries, insns] over all dumps (any ctx/cls)."""
    k = collections.defaultdict(lambda: [0, 0])
    for d in dumps:
        for pc, h, ctx, cls, e, n in d.ents:
            k[(pc, h)][0] += e
            k[(pc, h)][1] += n
    return k


def per_bucket(dumps, from_b):
    b = collections.Counter()
    for d in dumps:
        if from_b:
            for a, n in d.buckets.items():
                b[a] += n
        else:
            for pc, h, ctx, cls, e, n in d.ents:
                if pc or h:                 # not the 3DS spill entry
                    b[bucket(pc)] += n
    return b


def compare(dumps, host_path, top):
    """The dumps (added up) against host_path: one host dump, or a folder of the host's own profile
    windows (the host runner's SA_IPROF_DIR, same format as the 3DS's). Windows against windows
    are compared window by window too, and then exactly (B lines, entries, the spill entry)."""
    hosts = [Dump(p) for p in expand([host_path])]
    ok = True
    if all(d.kind == "3ds" for d in dumps + hosts) and dumps and \
            not any(os.path.basename(d.path).endswith("_exit.txt") for d in dumps):
        # A session cut short (the emulator closed) never wrote the window open at the
        # end (only, every 10 minutes, a partial.txt of it): compare the windows it closed.
        closed = [d for d in dumps if os.path.basename(d.path) != "partial.txt"]
        if closed:
            keep = {d.window() for d in closed}
            dropped = [h for h in hosts if h.window() not in keep]
            print("\nnote: the session has no exit window (cut, e.g. Azahar closed): comparing its %d closed"
                  " windows; left out: %d here (partial), %d there" % (len(closed), len(dumps) - len(closed),
                                                                       len(dropped)))
            dumps = closed
            hosts = [h for h in hosts if h.window() in keep]
    tot = sum(d.total for d in dumps)
    itp = sum(d.interp for d in dumps)
    htot = sum(h.total for h in hosts)
    hitp = sum(h.interp for h in hosts)
    w2w = all(d.kind == "3ds" for d in dumps + hosts)
    print("\ncompare with %s (%s)" % (host_path, "%d profile windows" % len(hosts) if w2w else
                                       "%s dump" % hosts[0].kind if len(hosts) == 1 else "%d dumps" % len(hosts)))
    if w2w:
        mine = {d.window(): d for d in dumps}
        theirs = {h.window(): h for h in hosts}
        bad_w = 0
        for w in sorted(set(mine) | set(theirs)):
            x, y = mine.get(w), theirs.get(w)
            if not x or not y:
                print("    window %3d only %s" % (w, "here" if x else "there"))
                bad_w += 1
                continue
            same = (x.interp == y.interp and x.buckets == y.buckets and x.meta.get("frames") == y.meta.get("frames"))
            if not same:
                bad_w += 1
                if bad_w <= top:
                    print("    window %3d frames %s / %s: interpreted %d / %d, %d buckets differ" % (
                        w, x.meta.get("frames"), y.meta.get("frames"), x.interp, y.interp,
                        sum(1 for k in set(x.buckets) | set(y.buckets) if x.buckets.get(k) != y.buckets.get(k))))
        print("  windows: %d here, %d there, %d differ" % (len(mine), len(theirs), bad_w))
        ok = ok and not bad_w
    approx = any(d.total_approx for d in dumps + hosts)
    if approx:     # rounded to 4 digits per window in the 3DS header: a sum is good to ~0.05% per window
        tol = 0.0005 * max(len(dumps), len(hosts), 1) * max(tot, htot, 1)
        same = abs(tot - htot) <= tol
        print("  instructions   %14d here, %14d there%s (the 3DS header rounds them)" % (
            tot, htot, "" if same else "  DIFFER"))
    else:
        print("  instructions   %14d here, %14d there%s" % (tot, htot, "" if tot == htot else "  DIFFER"))
    print("  interpreted    %14d here, %14d there%s" % (itp, hitp, "" if itp == hitp else "  DIFFER"))
    ok = ok and itp == hitp
    from_b = all(d.buckets for d in dumps) and all(h.buckets for h in hosts)
    a, b = per_bucket(dumps, from_b), per_bucket(hosts, from_b)
    diff = sorted(set(a) | set(b), key=lambda k: -abs(a.get(k, 0) - b.get(k, 0)))
    diff = [k for k in diff if a.get(k, 0) != b.get(k, 0)]
    print("  256-byte buckets (%s): %d here, %d there, %d differ" % (
        "B lines" if from_b else "by entry PC", len(a), len(b), len(diff)))
    for k in diff[:top]:
        print("    %08X %12d here %12d there" % (k, a.get(k, 0), b.get(k, 0)))
    ok = ok and not diff
    ka, kb = per_key(dumps), per_key(hosts)
    partial = False
    if not w2w:                             # a host dump keeps every entry, the 3DS table may not
        spill = ka.pop((0, 0), None)
        kb.pop((0, 0), None)
        if spill:
            partial = True
            print("  (%d entries, %d instructions did not fit the 3DS table: the entry comparison is partial)" % (
                spill[0], spill[1]))
    kd = [k for k in set(ka) | set(kb) if ka.get(k) != kb.get(k)]
    if partial:
        kd = [k for k in kd if k in ka]     # entries the 3DS table kept must still match
    kd.sort(key=lambda k: -abs(ka.get(k, [0, 0])[1] - kb.get(k, [0, 0])[1]))
    print("  entries by (PC, code hash): %d here, %d there, %d differ" % (len(ka), len(kb), len(kd)))
    for k in kd[:top]:
        x, y = ka.get(k, [0, 0]), kb.get(k, [0, 0])
        print("    %08X %08X  entries %d / %d  insns %d / %d" % (k[0], k[1], x[0], y[0], x[1], y[1]))
    ok = ok and not kd
    print("  verdict: %s" % ("identical" if ok else "DIFFERENT"))
    return ok


def main():
    args = sys.argv[1:]
    min_count = 20
    table = "source/recomp/recomp_table.c"
    traces, dump_args = [], []
    top = 40
    windows = False
    cmp_with = None
    while args:
        a = args.pop(0)
        if a == "--min-count":
            min_count = int(args.pop(0))
        elif a == "--table":
            table = args.pop(0)
        elif a == "--top":
            top = int(args.pop(0))
        elif a == "--windows":
            windows = True
        elif a == "--compare":
            cmp_with = args.pop(0)
        elif a in ("-h", "--help"):
            print(__doc__)
            return 0
        elif a.lower().endswith(".satb"):
            traces.append(a)
        else:
            dump_args.append(a)
    if not dump_args:
        print(__doc__)
        return 2
    dumps = [Dump(p) for p in expand(dump_args)]
    any3ds = any(d.kind == "3ds" for d in dumps)

    if windows or len(dumps) > 1:
        print("%-28s %4s %-15s %-22s %-9s %4s %14s %12s %7s %7s" % ("dump", "win", "frames", "place", "char", "mode",
                                                                   "insns", "interp", "interp%", "dropped"))
        for d in sorted(dumps, key=lambda d: (d.window(), d.path)):
            name, ch = d.place()
            print("%-28s %4s %-15s %-22s %-9s %4s %14d %12d %6.3f%% %7d" % (
                os.path.basename(d.path)[:28], d.meta.get("window", "-"), d.meta.get("frames", "-"), name[:22], ch,
                d.meta.get("mode", "-"), d.total, d.interp, 100.0 * d.interp / max(d.total, 1), d.dropped))
        if any(d.dropped for d in dumps):
            print("note: 'dropped' entries did not fit the 3DS table; their instructions are in the B lines only")
        print()

    tcount = collections.Counter()
    tpcs = collections.defaultdict(set)
    for t in traces:
        for pc, h, count in load_trace(t):
            tcount[(pc, h)] += count
            tpcs[pc].add(h)

    # generated blocks: start -> covered bytes (max over variants)
    starts = {}
    if os.path.exists(table):
        for m in re.finditer(r"\{0x([0-9A-F]{8})u, (\d+), (\d+), 0x([0-9A-F]{8})u, (\w+)\}", open(table).read()):
            pc, cov = int(m.group(1), 16), int(m.group(3))
            starts[pc] = max(starts.get(pc, 0), cov)
    else:
        print("note: no block table %s: classes from the traces only" % table)
    # any address inside a generated block (not its start)
    inside = set()
    for pc, cov in starts.items():
        for a in range(pc + 2, pc + cov - 2, 2):
            inside.add(a)
    traced_inside = set()
    static_inside = set()   # count-0 records (static discovery) that got no block
    for (pc, h), cnt in tcount.items():
        if cnt == 0:
            if pc not in starts:
                for a in range(pc + 2, pc + 64, 2):
                    static_inside.add(a)
        elif cnt < min_count:
            for a in range(pc + 2, pc + 64, 2):
                traced_inside.add(a)

    total = sum(d.total for d in dumps)
    interp = sum(d.interp for d in dumps)
    ents = [e for d in dumps for e in d.ents]
    rej = [r for d in dumps for r in d.rej]

    def classify(pc, h, ctx, cls):
        if cls == 255 and pc == 0 and h == 0:
            return "dropped"            # the 3DS table's spill entry (more entries than it holds)
        if (pc & 0xFFFFF000) == 0x8C001000:
            return "hle"
        if (pc & 0x1C000000) != 0x0C000000:
            return "not-ram"
        key = (pc, h)
        if cls == 255:                  # the 3DS profile: no lookup result, no context
            if pc in starts:
                return "block-exists"
            if key in tcount:
                return "filtered" if tcount[key] < min_count else "traced-not-generated"
            if pc in tpcs:
                return "other-variant"
            if pc in inside:
                return "mid-block"
            if pc in traced_inside:
                return "in-filtered-block"
            return "never"
        if cls == 2:
            return "budget"
        if cls == 1:
            if key in tcount:
                return "variant-filtered" if tcount[key] < min_count else "variant-hashdiff"
            return "variant-untraced"
        if ctx == 0 and (pc in inside or pc in tpcs):
            # the previous slice ended inside a block (it did not fit)
            return "slice-start"
        if key in tcount:
            if tcount[key] == 0:   # a static record (count 0): left out by the budget, or no block at its PC
                return "static-dropped"
            return "filtered" if tcount[key] < min_count else "traced-not-generated"
        if pc in tpcs:
            return "other-variant"
        if pc in inside:
            return "mid-" + CTX[ctx]
        if pc in traced_inside:
            return "in-filtered-block"
        if pc in static_inside:
            return "in-static-dropped"
        return "never"

    def ctxname(ctx, cls):
        if cls == 255:
            return "3ds"
        return CTX[ctx] if 0 <= ctx < len(CTX) else str(ctx)

    by_cls = collections.Counter()
    by_cls_e = collections.Counter()
    by_ctx = collections.Counter()
    by_key = collections.Counter()
    by_bucket = collections.defaultdict(collections.Counter)
    filt_counts = collections.Counter()
    for pc, h, ctx, cls, entries, insns in ents:
        c = classify(pc, h, ctx, cls)
        by_cls[c] += insns
        by_cls_e[c] += entries
        by_ctx[ctxname(ctx, cls)] += insns
        by_key[(pc, h, c, ctxname(ctx, cls))] += insns
        by_bucket[pc & ~0xFF][c] += insns
        if c == "filtered":
            k = tcount[(pc, h)]
            b = "1" if k < 2 else "2-4" if k < 5 else "5-9" if k < 10 else "10-19"
            filt_counts[b] += insns

    print("instructions %d, interpreted %d (%.3f%%), translated %.3f%%" % (
        total, interp, 100.0 * interp / max(total, 1), 100.0 - 100.0 * interp / max(total, 1)))
    if any3ds:
        rc = [d.recomp for d in dumps if d.recomp is not None]
        nt = [d.native for d in dumps if d.native is not None]
        if rc:
            print("3DS profile: recompiled %d (%.3f%%), native %d" % (sum(rc), 100.0 * sum(rc) / max(total, 1), sum(nt)))
        spilled = sum(e[5] for e in ents if e[0] == 0 and e[1] == 0 and e[3] == 255)
        if spilled:
            print("note: %d interpreted instructions are under no entry (the 3DS table was full: 'dropped')" % spilled)
    print("\nby cause (instructions, %% of interpreted, entries, insns/entry):")
    for c, v in by_cls.most_common():
        print("  %-22s %12d  %5.1f%%  %10d  %5.1f" % (c, v, 100.0 * v / max(interp, 1), by_cls_e[c], v / max(by_cls_e[c], 1)))
    print("\nby how the interpreter was reached:")
    for c, v in by_ctx.most_common():
        print("  %-10s %12d  %5.1f%%" % (c, v, 100.0 * v / max(interp, 1)))
    print("\ncause x how reached (instructions):")
    for c, _ in by_cls.most_common():
        row = collections.Counter()
        for (pc, h, cc, ctx), v in by_key.items():
            if cc == c:
                row[ctx] += v
        print("  %-22s %s" % (c, ", ".join("%s %d" % kv for kv in row.most_common())))
    if filt_counts:
        print("\nfiltered entries by their trace count:")
        for b, v in sorted(filt_counts.items()):
            print("  count %-6s %12d" % (b, v))
    print("\ntop entries:")
    for (pc, h, c, ctx), v in by_key.most_common(top):
        print("  %08X %08X %-20s %-8s %10d" % (pc, h, c, ctx, v))
    print("\ntop 256-byte buckets:")
    for b, cnt in sorted(by_bucket.items(), key=lambda kv: -sum(kv[1].values()))[:top]:
        s = sum(cnt.values())
        print("  %08X %10d  %s" % (b, s, ", ".join("%s %d" % kv for kv in cnt.most_common(3))))
    if any3ds and any(d.buckets for d in dumps):
        bb = per_bucket(dumps, True)
        print("\ntop 256-byte buckets by the 3DS B lines (every interpreted instruction):")
        for b, v in bb.most_common(top):
            print("  %08X %10d" % (b, v))
    if rej:
        tr = sum(r for _, r, _ in rej)
        tm = sum(m for _, _, m in rej)
        print("\nrejects: %d at %d PCs; %d lookups found no matching variant" % (tr, len(rej), tm))
        for pc, r, m in sorted(rej, key=lambda x: -x[1])[:top]:
            print("  %08X rejects %6d  unresolved %6d  variants traced %d" % (pc, r, m, len(tpcs.get(pc, ()))))
    if cmp_with:
        return 0 if compare(dumps, cmp_with, top) else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
