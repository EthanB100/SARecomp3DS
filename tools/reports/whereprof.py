#!/usr/bin/env python3
"""whereprof.py - where the emulation time goes, by scene category, from a hardware-test run's log.

usage: python -I tools/reports/whereprof.py RUN [RUN ...] [--scenes MAP|none] [--csv FILE] [--funcs FILE] [--top N]
         [--table recomp_table.c] [--ram DUMP[,DUMP...]] [--pins FILE]

RUN is a run folder (sdmc:/3ds/sarecomp/logs/NNNN, copied) or its log.txt. The hardware-test build
(docs/CONSOLE_TESTING.md "Where the time goes") writes once per second:

  where: frame N t T samples S v2 x thr x fn x int x nj x mx x lm x mv x nat x ta x prs x snd x gd x log x idle x oth x
      the shares (percent) of the sampler thread's 1 ms samples of that second by the kind of code the
      emulation thread was running: v2/thr/fn generated blocks (v2, threaded, function tier), int the
      interpreter, nj/mx/lm/mv/nat the native families (Ninja draw, matrix, libm, the SHC division helpers and
      game_native2, the movie native, others), ta the TA/render hook, prs present and GPU wait, snd sound sync waits, gd disc waits,
      log log writes, idle idle skip and the frame limiter's sleep, oth the rest (HLE, timers, AICA post,
      input, hashing ...). Chained generated blocks keep the kind of the block entered last.
  wherefine: frame N t T samples S nj_tr x mx_push x g2_mesh x ...
      the natives' own shares, in percent of the same samples, only the kinds that had
      samples: nj_tex nj_tr nj_lt nj_cw nj_cl (Ninja draw, ninja_native.c), mx_* (matrix_native.c, one per
      native), g2_* (game_native2.c: mesh, walk, model, kctx, atan, scalbn, asin, atan2, atan2w, normals). They are
      part of the nj / mx / lm shares of the where: line, which does not change.
  wpc: frame N <addr>:<n> <addr>:<n> ...   and   wpc: frame N t T samples S shown K rest R bucket 64
      every 10 seconds: the guest PC histogram. A sample taken while the emulation thread runs
      guest or native code (kinds v2 to nat) counts the guest PC (the entry of the running block, native or
      function-tier function) in a 64-byte bucket of main RAM (<addr> is the bucket's first byte, hex); buckets
      with 3+ samples are listed, the others are "rest". The summary line closes the window (it covers the fields
      since the previous summary).
  wpk: frame N <addr>:<n>:<kind>[:<hash>] ...   and   wpk: frame N buckets B v V t T n M st ST sn SN written W
      dropped D over O us U pcs P rows R bytes Y
      after every wpc: dump (both apps): the kind of the code in the dump's listed buckets, from the generated
      set's table and the code in RAM at the dump. Written are the t buckets (rows match, none of them a v2 row
      the console can name: threaded code, or a v2 row only the table tells) and n buckets (no row matches: the
      interpreter or a native block), at most 30, the most samples first; <hash> is the FNV-1a of the bucket's
      64 bytes, for buckets at 0x8C900000 and above (which stage's overlay). The summary counts the listed
      buckets by kind (v t n), the samples of the t and n buckets, those not written (dropped), the buckets past
      the 512 the line looks at (over), the line's own time in microseconds and the query's work.
  pmuph: frame N set S emu c p0 p1 ren c p0 p1 prs c p0 p1
      the CPU counters summed over the second's phases: emu = dc_run_frame without the render hook, ren =
      the render hook (pvr_c3d_render), prs = the present; c = cycles, p0 and p1 the event pair of
      that second's set (the same rotation as the pmu: lines): 0 inst/icmiss, 1 dcrmiss/dcwmiss,
      2 tlbmiss/brmiss, 3 stall_inst/stall_data; the hardware test also 4 itlbmiss/dtlbmiss,
      5 br/brnp, 6 pcchg/folded, 7 lsufull/sbdrain, 8 dcevict/sbmerge, 9 dcread/dcwrite (ten sets in turn). Absent
      when the counters are off (Azahar).
  where: ... strip x p_pres x p_bot x p_fbeg x p_gpuw x p_draw x p_fend x p_flip x p_main x
      the hardware test: sub-shares after the kinds, in percent of the same samples. strip: inside
      the strips' copy into the capture (ta_strips, ta_strip_vertex), a part of the kind around it (normally nj);
      the p_ fields split prs: the present outside the steps below (bottom screen's picture, its reads of the game),
      the bottom pass, frame begin (C3D_FrameBegin, without its GPU wait), the GPU wait, the top frame's draw, frame
      end (C3D_FrameEnd), a present made by the render hook (flip), and main.c's own marker around the present.

and the perf: lines (fps). The scene map is a benchreport.py one (--scenes MAP: lines 'start end
category name'); default build/trace/play3_scenes.txt, which fits a replay of the play3
recording; with other replays use a map for that session or --scenes none (one 'all' row). A
second is split over the scenes by the fields it covers. Output, per category:

  where shares: percent of samples (a second weighs its sample count)
  counters per phase, from the seconds of the set that gives each number:
    cpi        cycles per instruction (set 0)
    ic/1k      instruction-cache misses per 1000 instructions (set 0)
    dcr/kc     data-cache read misses per 1000 cycles (set 1), dcw/kc the write misses
    tlb/kc     main TLB misses per 1000 cycles (set 2), br/kc mispredicted branches
    stI%, stD% share of cycles stalled for lack of instructions / by a data hazard (set 3)
    cyc%       the phase's share of the three phases' cycles
  sub-shares (where: lines with strip and the p_ fields): per category, percent of samples
  more counters per phase (sets 4-9, when the log has them): each event per 1000 cycles of its own seconds
  native kinds (wherefine:): per category, each native's share of all samples
  guest PC histogram (wpc:): per category the hottest buckets, or with --funcs FILE (lines "HEXADDR name", any
    function list; '#' comments) the hottest functions: the function whose start is the last at or before the
    bucket's first byte gets the bucket's samples. --top N rows (default 25). The shares are of the samples
    taken in guest or native code.
  code without a v2 row (wpk:): per category the t and n buckets by samples and their share of the wpc:
    samples, and the wpk: lines' own cost (time, work, log bytes a dump). With --table FILE (the recomp_table.c
    of the set the log's build ran: the generated set is not in git, keep the one of each build) every t bucket is
    joined to its rows: pin candidates, the threaded rows the console ran there, as tier-rules lines
    ("pin PC HASH BYTES"), weighted by the console's samples; --pins FILE writes them. Overlay
    buckets (0x8C900000 and above) hold another stage's code at the same address: their variant is found only
    with --ram FILE[,FILE...] (16 MB main-RAM dumps of PC runs in those stages, SA_RAM_DUMPS; game data, never
    in git), whose bucket hash must equal the console's; without one the bucket is listed as "variant unknown".

usage of the pin options: python -I tools/reports/whereprof.py RUN --table source/recomp_fast/recomp_table.c
  [--ram dump1.bin,dump2.bin] [--pins pins.txt] [--scenes none]

The row-kind map (source/core/recomp.h): python -I tools/reports/whereprof.py --rowkind-c TABLE OUT writes OUT
(source/recomp_fast/recomp_rowkind.c beside the table, generated and git-ignored like it) from the set's
recomp_table.c; a 3DS build of that set then names every v2 row in its wpk: lines ("map 1"). Write it again after
every regeneration (a map of another table is refused at run time: its row count and check differ).
"""
import importlib.util
import os
import re
import subprocess
import sys

KINDS = ["v2", "thr", "fn", "int", "nj", "mx", "lm", "mv", "nat", "ta", "prs", "snd", "gd", "log", "idle", "oth"]
PHASES = ["emu", "ren", "prs"]
CATS = ["movie", "cutscene", "gameplay", "menu/loading", "saving"]
SETS = [("inst", "icmiss"), ("dcrmiss", "dcwmiss"), ("tlbmiss", "brmiss"), ("stall_inst", "stall_data"),
        ("itlbmiss", "dtlbmiss"), ("br", "brnp"), ("pcchg", "folded"), ("lsufull", "sbdrain"), ("dcevict", "sbmerge"),
        ("dcread", "dcwrite")]
NSETS = len(SETS)
SUBKINDS = ["strip", "p_pres", "p_bot", "p_fbeg", "p_gpuw", "p_draw", "p_fend", "p_flip", "p_main"]
REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def die(msg):
    sys.exit("whereprof: " + msg)


def load_benchreport():
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "benchreport.py")
    spec = importlib.util.spec_from_file_location("benchreport", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def find_log(arg):
    p = os.path.join(arg, "log.txt") if os.path.isdir(arg) else arg
    if not os.path.isfile(p):
        die("%s: no log.txt" % arg)
    return p


def parse_run(path, wpk=None):
    """-> where [(frame, t, samples, {kind: pct})], pmuph [(frame, set, {phase: (c, p0, p1)})], perf {frame: fps},
    fine [(frame, samples, {name: pct})], wpc [(frame, samples, {bucket address: samples})];
    wpk (a dict, filled when given): 'dumps' [(frame, {addr: (samples, kind, hash or None)}, summary dict, bytes)]"""
    where, pmuph, perf, fine = [], [], {}, []
    wpc_buckets, wpc = {}, []
    wpk_entries, wpk_bytes = {}, {}
    if wpk is not None:
        wpk["dumps"] = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if line.startswith("wpk: "):
                if wpk is None or not line.endswith("\n"):
                    continue                        # cut short by the end of the log
                t = line.split()
                try:
                    fr = int(t[2])
                    wpk_bytes[fr] = wpk_bytes.get(fr, 0) + len(line)
                    if len(t) > 3 and t[3] == "buckets":
                        summ = {t[i]: int(t[i + 1]) for i in range(3, len(t) - 1, 2)}
                        wpk["dumps"].append((fr, wpk_entries.pop(fr, {}), summ, wpk_bytes.pop(fr, 0)))
                    else:
                        d = wpk_entries.setdefault(fr, {})
                        for tok in t[3:]:
                            p = tok.split(":")
                            d[int(p[0], 16)] = (int(p[1]), p[2], int(p[3], 16) if len(p) > 3 else None)
                except (ValueError, IndexError):
                    continue
                continue
            if line.startswith("where: "):
                t = line.split()
                try:
                    fr, tm, n = int(t[2]), float(t[4]), int(t[6])
                    kv = {t[i]: float(t[i + 1]) for i in range(7, len(t) - 1, 2)}
                except (ValueError, IndexError):
                    continue                        # cut short by the end of the log
                where.append((fr, tm, n, kv))
            elif line.startswith("wherefine: "):
                t = line.split()
                try:
                    fr, n = int(t[2]), int(t[6])
                    kv = {t[i]: float(t[i + 1]) for i in range(7, len(t) - 1, 2)}
                except (ValueError, IndexError):
                    continue
                fine.append((fr, n, kv))
            elif line.startswith("wpc: "):
                t = line.split()
                try:
                    fr = int(t[2])
                    if len(t) > 4 and t[3] == "t":      # the summary: wpc: frame N t T samples S shown K rest R bucket B
                        wpc.append((fr, int(t[6]), wpc_buckets.pop(fr, {})))
                    else:
                        d = wpc_buckets.setdefault(fr, {})
                        for tok in t[3:]:
                            a, c = tok.split(":")
                            d[int(a, 16)] = d.get(int(a, 16), 0) + int(c)
                except (ValueError, IndexError):
                    continue
            elif line.startswith("pmuph: "):
                t = line.split()
                try:
                    fr, st = int(t[2]), int(t[4])
                    ph = {t[i]: (int(t[i + 1]), int(t[i + 2]), int(t[i + 3])) for i in range(5, len(t) - 3, 4)}
                except (ValueError, IndexError):
                    continue
                if all(k in ph for k in PHASES) and 0 <= st < NSETS:
                    pmuph.append((fr, st, ph))
            elif line.startswith("perf: frame "):
                m = re.match(r"perf: frame (\d+) fps ([0-9.]+)", line)
                if m:
                    perf[int(m.group(1))] = float(m.group(2))
    return where, pmuph, perf, fine, wpc


def weights(prev, fr, segs):
    """[(category, share of the fields prev+1..fr)]"""
    n = fr - prev
    out = {}
    if n <= 0:
        return []
    for a, b, cat, _ in segs:
        lo, hi = max(a, prev + 1), min(b, fr)
        if lo <= hi:
            out[cat] = out.get(cat, 0.0) + (hi - lo + 1) / n
    rest = 1.0 - sum(out.values())
    if rest > 1e-9:
        out["unmapped"] = out.get("unmapped", 0.0) + rest
    return list(out.items())


def load_funcs(path):
    """-> [(address, name)] sorted: lines 'HEXADDR name' (8 hex digits, an optional 0x); other lines are skipped"""
    out = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"^\s*(?:0x)?([0-9A-Fa-f]{8})\b\s*(.*)$", line.split("#", 1)[0])
            if m:
                out.append((int(m.group(1), 16), m.group(2).strip() or m.group(1).upper()))
    out.sort()
    return out


def load_table(path):
    """recomp_table.c -> {bucket offset (main-RAM offset >> 6): [(pc, bytes, hash, is_v2)] in table order}"""
    rows = {}
    pat = re.compile(r"\{0x([0-9A-Fa-f]{8})u, (\d+), (\d+), 0x([0-9A-Fa-f]{8})u, ([BT])_\w+\}")
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = pat.search(line)
            if m:
                pc = int(m.group(1), 16)
                rows.setdefault((pc & 0xFFFFFF) >> 6, []).append((pc, int(m.group(3)), int(m.group(4), 16),
                                                                  m.group(5) == "B"))
    if not rows:
        die("%s: no table rows (a recomp_table.c of a generated set?)" % path)
    return rows


def write_rowkind(table_path, out):
    """the set's row-kind map (source/core/recomp.h g_recomp_row_v2): bit i = row i of the table is a v2 block"""
    pat = re.compile(r"\{0x([0-9A-Fa-f]{8})u, (\d+), (\d+), 0x([0-9A-Fa-f]{8})u, ([BT])_\w+\}")
    rows = []
    with open(table_path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = pat.search(line)
            if m:
                rows.append((int(m.group(1), 16), int(m.group(4), 16), m.group(5) == "B"))
    if not rows:
        die("%s: no table rows" % table_path)
    bits = bytearray((len(rows) + 7) // 8)
    for i, (_, _, v2) in enumerate(rows):
        if v2:
            bits[i >> 3] |= 1 << (i & 7)
    h = 2166136261
    for i in range(0, len(rows), 1024):
        for v in rows[i][:2]:
            for sh in (0, 8, 16, 24):
                h = ((h ^ ((v >> sh) & 0xFF)) * 16777619) & 0xFFFFFFFF
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("/* Generated by tools/reports/whereprof.py --rowkind-c from %s - do not edit; game-derived like the\n"
                " * table, never in git. The row-kind map of source/core/recomp.h: bit i = row i is a v2 block. */\n"
                % os.path.basename(table_path))
        f.write('#include "../core/types.h"\n\nconst unsigned g_recomp_row_v2_count = %d;\n' % len(rows))
        f.write("const u32 g_recomp_row_v2_check = 0x%08Xu;\nconst u8 g_recomp_row_v2[%d] = {\n" % (h, len(bits)))
        for i in range(0, len(bits), 24):
            f.write("    " + ", ".join("0x%02X" % x for x in bits[i:i + 24]) + ",\n")
        f.write("};\n")
    print("wrote %s: %d rows, %d v2, check %08X" % (out, len(rows), sum(1 for r in rows if r[2]), h))


def fnv1a(b):
    h = 2166136261
    for x in b:
        h = ((h ^ x) * 16777619) & 0xFFFFFFFF
    return h


def load_rams(arg):
    out = []
    for p in arg.split(","):
        with open(p, "rb") as f:
            d = f.read()
        if len(d) < 16 << 20:
            die("%s: not a 16 MB main-RAM dump" % p)
        out.append((os.path.basename(p), d))
    return out


def bucket_rows(table, rams, addr, h):
    """The rows the console's lookup could have taken in the bucket at addr (bucket hash h or None):
    -> (status, candidates [(pc, bytes, hash)] = threaded rows, v2 PCs, variant source)"""
    off = addr & 0xFFFFFF
    rows = table.get(off >> 6, [])
    if not rows:
        return "no row", [], 0, None
    ram = None
    if rams:
        for name, d in rams:
            if h is None or fnv1a(d[off:off + 64]) == h:
                ram = (name, d)
                break
    if h is not None and ram is None:
        nt = len({(pc, b, hh) for pc, b, hh, v in rows if not v})
        return "variant unknown (%d threaded rows of all stages)" % nt, [], 0, None
    bypc = {}
    for r in rows:
        bypc.setdefault(r[0], []).append(r)
    cands, nv2 = [], 0
    for pc, rs in bypc.items():
        if ram:
            o = pc & 0xFFFFFF
            first = next((r for r in rs if fnv1a(ram[1][o:o + r[1]]) == r[2]), None)   # the lookup's choice
            if first is None:
                continue
            if first[3]:
                nv2 += 1
            else:
                cands.append(first[:3])
        elif any(r[3] for r in rs):
            nv2 += 1
        else:
            cands.extend(r[:3] for r in rs)
    if nv2:
        # v2 code in the bucket: the samples (block entries) most likely belong to it, and the threaded rows beside it
        # are other entries into the same code (static units): no candidate
        return "v2 at %d PCs (named on the PC side), threaded at %d: no candidate" % (nv2, len(cands)), [], nv2, \
            ram[0] if ram else None
    st = "threaded" if cands else "rows, none matches the dump"
    return st, cands, nv2, ram[0] if ram else None


def wpk_section(path, wpk, wpc, segs, rows, table, rams, pins_path, top):
    dumps = wpk.get("dumps") or []
    if not dumps:
        print("\nno wpk: lines (a build before the line, the log off, or no wpc: dump yet)")
        if table:
            pin_lines({}, wpc, table, rams, pins_path, top)
        return
    # cost, as the console counted it
    us = [s.get("us", 0) for _, _, s, _ in dumps]
    nb = [s.get("buckets", 0) for _, _, s, _ in dumps]
    lb = [b for _, _, _, b in dumps]
    print("\ncode without a v2 row (wpk:): %d dumps; the line's cost: %.0f us a dump on average, %d at most; %.0f bytes"
          " of log a dump on average, %d at most; %.0f listed buckets a dump, %.1f PCs, %.1f rows and %.0f bytes"
          " hashed a dump" % (len(dumps), sum(us) / len(us), max(us), sum(lb) / len(lb), max(lb), sum(nb) / len(nb),
                              sum(s.get("pcs", 0) for _, _, s, _ in dumps) / len(dumps),
                              sum(s.get("rows", 0) for _, _, s, _ in dumps) / len(dumps),
                              sum(s.get("bytes", 0) for _, _, s, _ in dumps) / len(dumps)))
    wtot = {fr: n for fr, n, _ in wpc}
    cats, prev = {}, 0
    for fr, ent, summ, _ in dumps:
        for c, w in weights(prev, fr, segs):
            d = cats.setdefault(c, {"n": 0.0, "b": {}, "kn": {"v": 0.0, "t": 0.0, "n": 0.0}, "dropped": 0.0})
            d["n"] += w * wtot.get(fr, 0)
            for k, key in (("v", "v"), ("t", "t"), ("n", "n")):
                d["kn"][k] += w * summ.get(key, 0)
            d["dropped"] += w * summ.get("dropped", 0)
            for a, (cnt, kind, h) in ent.items():
                e = d["b"].setdefault((a, h, kind), 0.0)
                d["b"][(a, h, kind)] = e + w * cnt
        prev = fr
    known = CATS + ["all", "unmapped"]
    order = [c for c in known if c in cats] + [c for c in cats if c not in known]
    pins = {}
    for c in order:
        d = cats[c]
        tot = d["n"]
        print("\ncode without a v2 row, %s: %.0f listed buckets v %.0f t %.0f n %.0f; written t/n %.0f samples of %.0f "
              "(%.2f%%), %.0f t/n buckets dropped" % (
                  c, sum(d["kn"].values()), d["kn"]["v"], d["kn"]["t"], d["kn"]["n"], sum(d["b"].values()), tot,
                  100.0 * sum(d["b"].values()) / tot if tot else 0.0, d["dropped"]))
        print("%4s %8s %6s %4s %-8s %-8s  %s" % ("rank", "samples", "share%", "kind", "bucket", "hash",
                                                 "rows (--table)" if table else ""))
        for r, ((a, h, kind), v) in enumerate(sorted(d["b"].items(), key=lambda kv: -kv[1])[:top], 1):
            info = ""
            if table:
                st, cands, _, src = bucket_rows(table, rams, a, h)
                info = "%s; %d pin candidates%s" % (st, len(cands), " (code of %s)" % src if src else "")
            print("%4d %8.0f %6.2f %4s %08X %-8s  %s" % (r, v, 100.0 * v / tot if tot else 0.0, kind, a,
                                                          "%08X" % h if h is not None else "-", info))
            rows.append([path, "wpk", c, r, "%.0f" % v, kind, "%08X" % a, "%08X" % h if h is not None else "", info])
    if not table:
        return
    for fr, ent, _, _ in dumps:
        for a, (cnt, kind, h) in ent.items():
            if kind != "t":
                continue
            _, cands, _, _ = bucket_rows(table, rams, a, h)
            for k in cands:
                p = pins.setdefault(k, [0, a, "wpk"])
                p[0] += cnt
    pin_lines(pins, wpc, table, rams, pins_path, top, {fr: ent for fr, ent, _, _ in dumps})


def pin_lines(pins, wpc, table, rams, pins_path, top, wpk_ents=None):
    """the pin candidates: from the wpk: t buckets (pins, filled by the caller), and from the wpc: buckets below
    0x8C900000 that no wpk: line wrote (one variant a PC there: the table alone says what runs)"""
    for fr, n, buckets in wpc:
        done = (wpk_ents or {}).get(fr, {})
        for a, cnt in buckets.items():
            if (a & 0xFFFFFF) >= 0x900000 or a in done:
                continue
            _, cands, _, _ = bucket_rows(table, rams[:1], a, None)
            for key in cands:
                p = pins.setdefault(key, [0, a, "wpc"])
                p[0] += cnt
    print("\npin candidates (the matching threaded rows of the wpk: t buckets, and the rows of wpc: buckets below"
          " 0x8C900000 that hold threaded rows only; samples = the bucket's, shared by all its candidates): %d"
          % len(pins))
    ranked = sorted(pins.items(), key=lambda kv: (-kv[1][0], kv[0]))
    for (pc, b, h), (s, a, src) in ranked[:top]:
        print("  pin %08X %08X %d   # samples %d, bucket %08X, %s" % (pc, h, b, s, a, src))
    if pins_path:
        with open(pins_path, "w", encoding="utf-8") as f:
            f.write("# pin candidates from the console's wpk: lines (tools/reports/whereprof.py); game-derived keys: "
                    "never in git\n")
            for (pc, b, h), (s, a, src) in ranked:
                f.write("pin %08X %08X %d   # samples %d, bucket %08X, %s\n" % (pc, h, b, s, a, src))
        print("wrote %d pin lines to %s" % (len(ranked), pins_path))


def native_and_pc_sections(path, fine, wpc, segs, last, rows, funcs, top):
    """The wherefine: table (native kinds by category) and the wpc: histogram (hottest buckets or functions by category)."""
    if fine:
        cats, prev = {}, 0
        for fr, n, kv in fine:
            for c, w in weights(prev, fr, segs):
                d = cats.setdefault(c, {"n": 0.0, "k": {}})
                d["n"] += w * n
                for k, v in kv.items():
                    d["k"][k] = d["k"].get(k, 0.0) + w * n * v / 100.0
            prev = fr
        order = [c for c in CATS + ["all", "unmapped"] if c in cats] + [c for c in cats if c not in CATS + ["all", "unmapped"]]
        names = sorted({k for d in cats.values() for k in d["k"]}, key=lambda k: -sum(d["k"].get(k, 0.0) for d in cats.values()))
        print("\nnative kinds (wherefine:, percent of the sampler's samples; the nj, mx and lm shares above hold them)")
        print("%-11s" % "kind" + "".join(" %13s" % c for c in order))
        for k in names:
            vals = [100.0 * cats[c]["k"].get(k, 0.0) / cats[c]["n"] if cats[c]["n"] else 0.0 for c in order]
            if max(vals) < 0.05:
                continue
            print("%-11s" % k + "".join(" %13.2f" % v for v in vals))
            rows.append([path, "fine", k] + ["%s=%.3f" % (c, v) for c, v in zip(order, vals)])
    if wpc:
        cats, prev = {}, 0
        for fr, n, buckets in wpc:
            for c, w in weights(prev, fr, segs):
                d = cats.setdefault(c, {"n": 0.0, "b": {}})
                d["n"] += w * sum(buckets.values())
                for a, cnt in buckets.items():
                    d["b"][a] = d["b"].get(a, 0.0) + w * cnt
            prev = fr
        order = [c for c in CATS + ["all", "unmapped"] if c in cats] + [c for c in cats if c not in CATS + ["all", "unmapped"]]
        import bisect
        starts = [a for a, _ in funcs]
        for c in order:
            d = cats[c]
            tot = d["n"]
            if not tot:
                continue
            agg = {}
            for a, cnt in d["b"].items():
                if funcs:
                    i = bisect.bisect_right(starts, a) - 1
                    key = ("%08X %s" % (funcs[i][0], funcs[i][1])) if i >= 0 else "%08X (no function)" % a
                else:
                    key = "%08X" % a
                agg[key] = agg.get(key, 0.0) + cnt
            print("\nguest PC histogram, %s: %.0f samples in %d buckets of 64 bytes with 3+ samples; %s" % (
                c, tot, len(d["b"]), "by function" if funcs else "by bucket (--funcs FILE joins them to functions)"))
            print("%4s %8s %6s %6s  %s" % ("rank", "samples", "share%", "cum%", "function" if funcs else "bucket"))
            cum = 0.0
            for r, (k, v) in enumerate(sorted(agg.items(), key=lambda kv: -kv[1])[:top], 1):
                cum += v
                print("%4d %8.0f %6.2f %6.2f  %s" % (r, v, 100.0 * v / tot, 100.0 * cum / tot, k))
                rows.append([path, "pc", c, r, "%.0f" % v, "%.3f" % (100.0 * v / tot), k])


def report(path, br, scenes_arg, csvrows, funcs=None, top=25, table=None, rams=None, pins=None):
    wpk = {}
    where, pmuph, perf, fine, wpc = parse_run(path, wpk)
    print("== %s" % path)
    if not where:
        print("no where: lines (a build without the profiling, whereprof=0, or too short)")
        return
    last = max(w[0] for w in where)
    segs = []
    if scenes_arg != "none":
        try:
            scenes = br.read_scenes(scenes_arg)
            segs = br.segments(scenes, 1, last)
        except SystemExit as e:
            print("scene map unusable (%s): one row for the whole run" % e)
    if not segs:
        segs = [(1, last, "all", None)]
    cats = {}

    def cat(c):
        return cats.setdefault(c, {"secs": 0.0, "n": 0.0, "kind": {k: 0.0 for k in KINDS + SUBKINDS}, "fps": 0.0,
                                   "fpsw": 0.0, "ph": {s: {p: [0, 0, 0] for p in PHASES} for s in range(NSETS)},
                                   "fr0": last, "fr1": 0})
    prev = 0
    for fr, tm, n, kv in where:
        for c, w in weights(prev, fr, segs):
            d = cat(c)
            d["secs"] += w
            d["n"] += w * n
            for k in KINDS + SUBKINDS:
                d["kind"][k] += w * n * kv.get(k, 0.0) / 100.0
            if fr in perf:
                d["fps"] += w * perf[fr]
                d["fpsw"] += w
            d["fr0"] = min(d["fr0"], prev + 1)
            d["fr1"] = max(d["fr1"], fr)
        prev = fr
    prev = 0
    for fr, st, ph in pmuph:
        for c, w in weights(prev, fr, segs):
            for p in PHASES:
                for i in range(3):
                    cat(c)["ph"][st][p][i] += w * ph[p][i]
        prev = fr

    order = [c for c in CATS + ["all", "unmapped"] if c in cats] + [c for c in cats if c not in CATS + ["all", "unmapped"]]
    tot = {"secs": 0.0, "n": 0.0, "kind": {k: 0.0 for k in KINDS + SUBKINDS}, "fps": 0.0, "fpsw": 0.0,
           "ph": {s: {p: [0, 0, 0] for p in PHASES} for s in range(NSETS)}}
    for c in order:
        d = cats[c]
        tot["secs"] += d["secs"]
        tot["n"] += d["n"]
        tot["fps"] += d["fps"]
        tot["fpsw"] += d["fpsw"]
        for k in KINDS + SUBKINDS:
            tot["kind"][k] += d["kind"][k]
        for s in range(NSETS):
            for p in PHASES:
                for i in range(3):
                    tot["ph"][s][p][i] += d["ph"][s][p][i]
    rows = [(c, cats[c]) for c in order]
    if len(order) > 1:
        rows.append(("ALL", tot))

    print("where shares (percent of the sampler's samples; %d where: lines, frames 1-%d)" % (len(where), last))
    head = "%-13s %5s %5s" % ("category", "secs", "fps") + "".join(" %5s" % k for k in KINDS)
    print(head)
    for c, d in rows:
        pc = lambda k: 100.0 * d["kind"][k] / d["n"] if d["n"] else 0.0
        fps = d["fps"] / d["fpsw"] if d["fpsw"] else 0.0
        print("%-13s %5.0f %5.1f" % (c, d["secs"], fps) + "".join(" %5.1f" % pc(k) for k in KINDS))
        csvrows.append([path, c, "%.1f" % d["secs"], "%.2f" % fps] + ["%.2f" % pc(k) for k in KINDS])

    if any("strip" in kv for _, _, _, kv in where):
        print("\nsub-shares (percent of samples; strip is inside the kinds above, the p_ fields add up to prs)")
        print("%-13s %5s" % ("category", "secs") + "".join(" %6s" % k for k in SUBKINDS))
        for c, d in rows:
            pc = lambda k: 100.0 * d["kind"][k] / d["n"] if d["n"] else 0.0
            print("%-13s %5.0f" % (c, d["secs"]) + "".join(" %6.2f" % pc(k) for k in SUBKINDS))
            csvrows.append([path, c, "sub"] + ["%s=%.3f" % (k, pc(k)) for k in SUBKINDS])

    native_and_pc_sections(path, fine, wpc, segs, last, csvrows, funcs or [], top)
    wpk_section(path, wpk, wpc, segs, csvrows, table, rams or [], pins, top)
    if not pmuph:
        print("\nno pmuph: lines (the counters were off: an emulator, pmu=0, or whereprof=0)")
        return
    print("\ncounters per phase (cpi, ic/1k from set 0 seconds; dcr/kc, dcw/kc set 1; tlb/kc, br/kc set 2; stI%, stD% set 3)")
    print("%-13s %-4s %5s %6s %6s %7s %7s %7s %6s %5s %5s %5s" % (
        "category", "ph", "cyc%", "cpi", "ic/1k", "dcr/kc", "dcw/kc", "tlb/kc", "br/kc", "stI%", "stD%", "secs"))
    for c, d in rows:
        cyc = {p: sum(d["ph"][s][p][0] for s in range(NSETS)) for p in PHASES}
        tc = sum(cyc.values())
        for p in PHASES:
            ph = [d["ph"][s][p] for s in range(4)]
            f = lambda num, den, scale: scale * num / den if den else float("nan")
            cpi = f(ph[0][0], ph[0][1], 1.0)
            ic = f(ph[0][2], ph[0][1], 1000.0)
            dcr, dcw = f(ph[1][1], ph[1][0], 1000.0), f(ph[1][2], ph[1][0], 1000.0)
            tlb, br = f(ph[2][1], ph[2][0], 1000.0), f(ph[2][2], ph[2][0], 1000.0)
            si, sd = f(ph[3][1], ph[3][0], 100.0), f(ph[3][2], ph[3][0], 100.0)
            share = 100.0 * cyc[p] / tc if tc else float("nan")
            print("%-13s %-4s %5.1f %6.2f %6.2f %7.2f %7.2f %7.2f %6.2f %5.1f %5.1f %5.0f" % (
                c, p, share, cpi, ic, dcr, dcw, tlb, br, si, sd, d["secs"]))
            csvrows.append([path, c, p, "cyc%", "%.2f" % share, "cpi", "%.3f" % cpi, "ic/1k", "%.3f" % ic, "dcr/kc", "%.3f" % dcr,
                            "dcw/kc", "%.3f" % dcw, "tlb/kc", "%.3f" % tlb, "br/kc", "%.3f" % br, "stI%", "%.2f" % si,
                            "stD%", "%.2f" % sd])
    n_by_set = [sum(1 for _, s, _ in pmuph if s == k) for k in range(NSETS)]
    if any(n_by_set[4:]):
        print("\nmore counters per phase (sets 4-9: each event per 1000 cycles of the seconds of its set)")
        names = [n for s in range(4, NSETS) for n in SETS[s]]
        print("%-13s %-4s" % ("category", "ph") + "".join(" %10s" % n for n in names))
        for c, d in rows:
            for p in PHASES:
                vals = []
                for s in range(4, NSETS):
                    cy, a, b = d["ph"][s][p]
                    vals += [1000.0 * a / cy if cy else float("nan"), 1000.0 * b / cy if cy else float("nan")]
                print("%-13s %-4s" % (c, p) + "".join(" %10.3f" % v for v in vals))
                csvrows.append([path, c, p, "sets4-9"] + ["%s=%.4f" % (n, v) for n, v in zip(names, vals)])
    print("pmuph seconds per set: " + " ".join("%d:%s=%d" % (k, "/".join(SETS[k]), n_by_set[k]) for k in range(NSETS)
                                               if k < 4 or n_by_set[k]))


def main():
    args = sys.argv[1:]
    scenes = os.path.join(REPO, "build", "trace", "play3_scenes.txt")
    if not os.path.isfile(scenes):
        # a worktree: the main checkout's build/trace (git's common folder is the main checkout's .git)
        try:
            g = subprocess.run(["git", "-C", REPO, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                               capture_output=True, text=True).stdout.strip()
        except OSError:
            g = ""
        main_repo = os.path.join(os.path.dirname(g), "build", "trace", "play3_scenes.txt") if g else ""
        scenes = main_repo if main_repo and os.path.isfile(main_repo) else "none"
    csvf, runs, funcs, top = None, [], [], 25
    table, rams, pins = None, [], None
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--scenes" and i + 1 < len(args):
            scenes = args[i + 1]
            i += 2
        elif a == "--csv" and i + 1 < len(args):
            csvf = args[i + 1]
            i += 2
        elif a == "--funcs" and i + 1 < len(args):
            funcs = load_funcs(args[i + 1])
            if not funcs:
                die("%s: no 'HEXADDR name' lines" % args[i + 1])
            i += 2
        elif a == "--table" and i + 1 < len(args):
            table = load_table(args[i + 1])
            i += 2
        elif a == "--ram" and i + 1 < len(args):
            rams = load_rams(args[i + 1])
            i += 2
        elif a == "--rowkind-c" and i + 2 < len(args):
            write_rowkind(args[i + 1], args[i + 2])
            return
        elif a == "--pins" and i + 1 < len(args):
            pins = args[i + 1]
            i += 2
        elif a == "--top" and i + 1 < len(args):
            top = int(args[i + 1])
            i += 2
        elif a in ("-h", "--help"):
            print(__doc__)
            return
        elif a.startswith("-"):
            die("unknown option %s" % a)
        else:
            runs.append(a)
            i += 1
    if not runs:
        print(__doc__)
        sys.exit(64)
    br = load_benchreport()
    rows = []
    for r in runs:
        report(find_log(r), br, scenes, rows, funcs, top, table, rams, pins)
        print()
    if csvf:
        with open(csvf, "w", encoding="utf-8") as f:
            for row in rows:
                f.write(",".join(str(x) for x in row) + "\n")


if __name__ == "__main__":
    main()
