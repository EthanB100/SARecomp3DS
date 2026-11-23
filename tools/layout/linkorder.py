#!/usr/bin/env python3
"""Hot-first link order of the generated code for the 3DS image (docs/design/link-order.md "Link order").

The 3DS link places the generated functions in file order, so the code a field runs is scattered over
tens of MB. This tool writes a section ordering file for ld (--section-ordering-file; the Makefile uses
build/linkorder_fast.ld when it exists) that puts the executed generated functions together at the front of
.text, grouped so that code that runs in the same fields sits together. Link order changes no behaviour:
every function keeps its code; only addresses (and the long-branch stubs ld adds) change.

Inputs:
  --map MAP      a link map of a 3DS build (build/3ds-fast-hwtest/sarecomp3ds-hwtest.map): input section names,
                 sizes and objects. Either app: the generated sections are the same in both.
  --table DIR    the generated sources (source/recomp): recomp_table.c (table index -> function),
                 recomp_funcs.c (function tier members), recomp_tblocks_*.c (klib calls of threaded blocks).
  PROFILE ...    SA_BLKPROF outputs of a -DRECOMP_NO_CHAIN host runner with the function tier on (as on the
                 3DS), with per-level gameplay categories (gp_<Level>_<act>): "b CAT PC FI N RUNS INSNS FIELDS"
                 lines (FIELDS: the fields in which the block ran; profiles without it fall back to runs).

Order written (.text):
  1. .crt0 and .init (the 3DS and the Homebrew Launcher start at the first byte of .text), the plain .text
     sections (libgcc, newlib's assembly), then every non-generated .text.* section in the usual file order
     (core, natives, platform, libraries): the same relative order as before, now in front.
  2. The executed generated functions (v2 B_, threaded T_, function tier R_) and the klib routines (k_) their
     threaded blocks call, by touch probability t = the share of a category's fields in which a function
     runs (categories merged across profiles by name, see --alias):
       common: functions run in at least 30% of the gameplay fields (--common; time-weighted over the levels;
               the game runs at 30 fps, so per-frame code runs in about half of the fields), most common first;
       then one band per category (levels first, by playing time; then cutscenes, menus, loading, ...): the
               functions whose highest t is there (at least --rare), most often run first;
       rare:   the rest of the executed code, by weight per byte (instructions run per byte of code).
     With the hot/cold split (tools/layout/coldsplit.py, the 3DS default) these are the hot parts (.text.F): the map's
     sizes are theirs.
  3. The cold parts (.coldtext.F) of the functions of part 2, in the same order: out of the hot span, and
     within branch range of it (ld adds no long-branch stubs between a function's two parts).
  4. Everything else in file order: the other generated functions (never run in the profiles), then the
     other cold parts (source/platform/3ds/textorder.ld, the file used without this one, ends the same way).
  --c3 orders part 2 by call-chain clustering instead (Ottoni and Maher, CGO 2017; weight only), for comparison.

Outputs are game-derived (they name the game's code blocks): keep them in build/, never commit them.

usage:
  python -I tools/layout/linkorder.py --map build/3ds-fast-hwtest/sarecomp3ds-hwtest.map --table source/recomp_fast \
      --out build/linkorder_fast.ld PROF.txt [PROF.txt ...]
  python -I tools/layout/linkorder.py --map MAP --table source/recomp [--fields PF.txt ...] PROF.txt ...
      (no --out: only the measurements of MAP's layout: the span and the 4 KiB pages holding 90% / 99% of
      the executed generated-code weight; the bytes, lines, pages and span of the --top N functions; with
      --fields, profiles whose categories are single sampled fields, the distinct 4 KiB pages, 64 KiB pages
      and 32-byte lines of generated code touched per field. With the split only hot parts are counted: the
      profiles do not tell which cold blocks ran)
  tools/layout/linkorder_regen.sh does all of it (profiles, scene maps, the list) after a regeneration of the tables.
"""
import argparse
import collections
import glob
import os
import re
import sys

PAGE = 4096
BIG = 65536
LINE = 32
GEN_OBJ = re.compile(r'(?:^|[\\/])(recomp_blocks_\d+|recomp_tblocks_\d+|recomp_fblocks_\d+|recomp_klib|recomp_funcs|recomp_table)\.o$')
# play3_scenes / the fn60 per-stage map named the levels by hand; the game state's names (scene.c) are the keys
ALIASES = {'gp_Chaos0': 'gp_Chaos0_0', 'gp_EC1': 'gp_EmeraldCoast_0', 'gp_EC2': 'gp_EmeraldCoast_1',
           'gp_SSfield': 'gp_StationSquare_4'}


def parse_map(path):
    """The .text input sections of a GNU ld map: list of (section, addr, size, object)."""
    res = []
    cur = None
    pend = None
    rx_out = re.compile(r'^(\.\S+)(?:\s+0x[0-9a-f]+\s+0x[0-9a-f]+)?\s*$')
    rx_in1 = re.compile(r'^ (\.\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+) (.+)$')
    rx_in0 = re.compile(r'^ (\.\S+)$')
    rx_cont = re.compile(r'^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+) (.+)$')
    started = False
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            if not started:
                started = line.startswith('Linker script and memory map')
                continue
            line = line.rstrip('\n')
            if line and not line.startswith(' '):
                m = rx_out.match(line)
                cur = m.group(1) if m else None
                pend = None
                continue
            if cur != '.text':
                continue
            m = rx_in1.match(line)
            if m:
                res.append((m.group(1), int(m.group(2), 16), int(m.group(3), 16), m.group(4).strip()))
                pend = None
                continue
            m = rx_in0.match(line)
            if m:
                pend = m.group(1)
                continue
            if pend:
                m = rx_cont.match(line)
                if m:
                    res.append((pend, int(m.group(1), 16), int(m.group(2), 16), m.group(3).strip()))
                pend = None
    return res


def gen_functions(secs, prefix='.text.'):
    """name -> (addr, size, object basename) of the generated functions (.text.NAME in a generated object;
    with the hot/cold split that is the hot part). prefix='.coldtext.': their cold parts (tools/layout/coldsplit.py),
    which the section ordering file places in .text too."""
    fns = {}
    for sec, addr, size, obj in secs:
        m = GEN_OBJ.search(obj)
        if not m or not sec.startswith(prefix) or size == 0:
            continue
        name = sec[len(prefix):]
        if name in fns:
            sys.exit('linkorder: %s is in two generated objects (%s, %s)' % (name, fns[name][2], m.group(1)))
        fns[name] = (addr, size, m.group(1) + '.o')
    return fns


def load_table(d):
    rx = re.compile(r'^\s*\{0x([0-9A-F]+)u, (\d+), (\d+), 0x([0-9A-F]+)u, (\w+)\},')
    names = []
    with open(os.path.join(d, 'recomp_table.c')) as f:
        on = False
        for line in f:
            if line.startswith('const RecompBlock g_recomp_blocks[]'):
                on = True
                continue
            if on:
                m = rx.match(line)
                if m:
                    names.append((int(m.group(1), 16), m.group(5)))
                elif line.startswith('};'):
                    break
    return names


def load_tier(d):
    """pc -> tier function (R_) for every member pc (the head first when a pc is in several)."""
    p = os.path.join(d, 'recomp_funcs.c')
    pcs = {}
    if not os.path.exists(p):
        return pcs
    members, funcs = [], []
    rx_m = re.compile(r'^\s*\{0x([0-9A-F]+)u, (\d+)u, 0x([0-9A-F]+)u\},')
    rx_f = re.compile(r'^\s*\{(R_\w+), (\d+)u, (\d+)u, (\d+)u\},')
    with open(p) as f:
        for line in f:
            m = rx_m.match(line)
            if m:
                members.append(int(m.group(1), 16))
                continue
            m = rx_f.match(line)
            if m:
                funcs.append((m.group(1), int(m.group(2)), int(m.group(3))))
    for name, start, n in funcs:
        pcs[int(name.split('_')[1], 16)] = name
    for name, start, n in funcs:
        for pc in members[start:start + n]:
            pcs.setdefault(pc, name)
    return pcs


def load_klib_calls(d):
    """T_ function -> list of the k_ routines it calls (in order, with repeats)."""
    calls = {}
    rx_fn = re.compile(r'^void (T_[0-9A-F]+)\(Sh4 \*c\) \{')
    rx_k = re.compile(r'\b(k_[0-9A-F]+)\(c\)')
    for p in sorted(glob.glob(os.path.join(d, 'recomp_tblocks_*.c'))):
        cur = None
        with open(p) as f:
            for line in f:
                if cur is None:
                    m = rx_fn.match(line)
                    if m:
                        cur = m.group(1)
                        calls[cur] = []
                    continue
                if line.startswith('}'):
                    cur = None
                    continue
                calls[cur].extend(rx_k.findall(line))
    return calls


def is_gameplay(cat):
    return cat.startswith('gp_') or cat == 'gameplay'


class Profiles:
    """Weights (share of each profile's generated-code instructions, summed over profiles), edges, and the
    fields in which every function ran per category (merged across profiles by name)."""

    def __init__(self, table, tier, kcalls, aliases):
        self.table, self.tier, self.kcalls, self.aliases = table, tier, kcalls, aliases
        self.w = collections.Counter()      # function -> weight
        self.edges = collections.Counter()  # (pred, succ) -> share of transitions
        self.nf = collections.Counter()     # (cat, function) -> fields (summed over profiles)
        self.F = collections.Counter()      # cat -> fields (summed over profiles)

    def fn(self, pc, fi):
        if fi >= 0:
            return self.table[fi][1]
        return self.tier.get(pc)            # a tier function, else a native or idle-skip block (core: None)

    def add(self, path, scale=1.0):
        ins = collections.Counter()
        runs = collections.Counter()
        nf = collections.Counter()          # (cat, function) -> max fields over its entries (pcs)
        F = collections.Counter()
        at_pc = collections.defaultdict(collections.Counter)   # pc -> function -> runs (for edge targets)
        elines = []
        with open(path) as f:
            for line in f:
                p = line.split()
                if not p:
                    continue
                if p[0] == 'b':
                    cat = self.aliases.get(p[1], p[1])
                    k = int(p[7]) if len(p) > 7 else int(p[5])
                    if cat != '-':
                        F[cat] = max(F[cat], k)
                    pc, fi = int(p[2], 16), int(p[3])
                    name = self.fn(pc, fi)
                    if name is None:
                        continue
                    ins[name] += int(p[6])
                    runs[name] += int(p[5])
                    at_pc[pc][name] += int(p[5])
                    if cat != '-':
                        nf[(cat, name)] = max(nf[(cat, name)], k)
                elif p[0] == 'e':
                    elines.append((int(p[2], 16), int(p[3]), int(p[4], 16), int(p[5])))
        # klib routines: one guest instruction per call of every executed threaded block; they run in every
        # field their callers run in (at least)
        for name, r in list(runs.items()):
            for k in self.kcalls.get(name, ()):
                ins[k] += r
        for (cat, name), v in list(nf.items()):
            for k in set(self.kcalls.get(name, ())):
                nf[(cat, k)] = max(nf[(cat, k)], v)
        for key, v in nf.items():
            self.nf[key] += min(v, F[key[0]])
        for cat, v in F.items():
            self.F[cat] += v
        tot = sum(v for k, v in ins.items() if not k.startswith('k_')) or 1
        for k, v in ins.items():
            self.w[k] += scale * v / tot
        best = {pc: c.most_common(1)[0][0] for pc, c in at_pc.items()}
        etot = 0
        ecount = collections.Counter()
        for pc, fi, nxt, cnt in elines:
            a = self.fn(pc, fi)
            b = best.get(nxt)
            if a is None or b is None or a == b:
                continue
            ecount[(a, b)] += cnt
            etot += cnt
        for name, r in runs.items():
            for k in set(self.kcalls.get(name, ())):
                ecount[(name, k)] += r
                etot += r
        etot = etot or 1
        for k, v in ecount.items():
            self.edges[k] += scale * v / etot
        return tot


def c3_order(weights, sizes, edges):
    """Call-chain clustering: list of function names, densest clusters first."""
    pred = {}
    for (a, b), c in edges.items():
        if a in sizes and b in sizes and (b not in pred or c > pred[b][1]):
            pred[b] = (a, c)
    hot = sorted((f for f in weights if f in sizes and weights[f] > 0), key=lambda f: (-weights[f], f))
    cluster = {f: [f] for f in hot}
    csize = {f: sizes[f] for f in hot}
    cw = {f: weights[f] for f in hot}
    owner = {f: f for f in hot}
    for f in hot:
        if f not in pred:
            continue
        p = pred[f][0]
        if p not in owner:
            continue
        a, b = owner[p], owner[f]
        if a == b or csize[a] + csize[b] > PAGE:
            continue
        # a hot function does not join a much colder cluster (hfsort's rule: it would sink with it)
        if cw[a] / csize[a] * 8 < cw[b] / csize[b]:
            continue
        for g in cluster[b]:
            owner[g] = a
        cluster[a].extend(cluster[b])
        csize[a] += csize[b]
        cw[a] += cw[b]
        del cluster[b], csize[b], cw[b]
    heads = sorted(cluster, key=lambda h: (-cw[h] / csize[h], h))
    return [g for h in heads for g in cluster[h]]


def touch_order(prof, sizes, rare, common, gp_boost, log):
    """Bands by touch probability (see the module doc). Returns the function list."""
    cats = [c for c, v in prof.F.items() if v > 0]
    totf = sum(prof.F[c] * (gp_boost if is_gameplay(c) else 1) for c in cats) or 1
    pi = {c: prof.F[c] * (gp_boost if is_gameplay(c) else 1) / totf for c in cats}
    gp = [c for c in cats if is_gameplay(c)]
    gpi = sum(pi[c] for c in gp) or 1
    t = collections.defaultdict(dict)
    for (c, f), v in prof.nf.items():
        if f in sizes and prof.F[c]:
            t[f][c] = v / prof.F[c]
    dens = {f: prof.w[f] / sizes[f] for f in t}
    bands = collections.defaultdict(list)
    for f, tc in t.items():
        e = sum(pi[c] * tc.get(c, 0.0) for c in gp) / gpi
        if e >= common:
            bands['common'].append((-e, -dens[f], f))
            continue
        home = max(tc, key=lambda c: (tc[c], pi[c]))
        if tc[home] < rare:
            bands['rare'].append((-dens[f], f))
        else:
            bands[home].append((-tc[home], -dens[f], f))
    order_cats = sorted((c for c in bands if c not in ('common', 'rare')),
                        key=lambda c: (not is_gameplay(c), -pi[c], c))
    out = []
    for b in ['common'] + order_cats + ['rare']:
        items = sorted(bands.get(b, ()))
        n = sum(sizes[i[-1]] for i in items)
        log.append('  band %-28s %6d functions %7d KiB%s' % (b, len(items), n // 1024,
                   '' if b in ('common', 'rare') else '  (%d fields, share %.3f)' % (prof.F[b], pi[b])))
        out.extend(i[-1] for i in items)
    # executed functions without field counts (none when every profile has them): by weight per byte
    seen = set(out)
    left = sorted((f for f in prof.w if f in sizes and prof.w[f] > 0 and f not in seen),
                  key=lambda f: (-prof.w[f] / sizes[f], f))
    if left:
        log.append('  band %-28s %6d functions %7d KiB' % ('(no field counts)', len(left),
                   sum(sizes[f] for f in left) // 1024))
    return out + left


def measure(fns, weights, label, pf=None, kcalls=None, table=None, tier=None, top=(), cold=None):
    """The span and 4 KiB pages holding 90% / 99% of the executed weight; the bytes, 32-byte lines, pages and
    span of the top N functions by weight; pages and lines per sampled field. fns holds whole functions, or
    with the hot/cold split their hot parts (cold: the cold parts, reported apart: which cold blocks run is
    not known)."""
    tot = sum(w for f, w in weights.items() if f in fns)
    order = sorted((f for f in weights if f in fns and weights[f] > 0), key=lambda f: (-weights[f], f))
    out = []
    for n in top:
        sel = order[:n]
        lines, pages, nbytes, lo, hi = set(), set(), 0, None, 0
        for f in sel:
            a, s, _ = fns[f]
            lines.update(range(a // LINE, (a + s - 1) // LINE + 1))
            pages.update(range(a // PAGE, (a + s - 1) // PAGE + 1))
            nbytes += s
            lo = a if lo is None else min(lo, a)
            hi = max(hi, a + s)
        cb = sum(cold[f][1] for f in sel if f in cold) if cold else 0
        out.append('%s: top %d functions (%.1f%% of the weight): %d KiB of code, %d lines of 32 bytes, %d pages of '
                   '4 KiB, span %d KiB%s'
                   % (label, len(sel), 100.0 * sum(weights[f] for f in sel) / (tot or 1), nbytes // 1024, len(lines),
                      len(pages), (hi - lo) // 1024 if sel else 0,
                      '; their cold parts %d KiB elsewhere' % (cb // 1024) if cold else ''))
    for q in (0.90, 0.99):
        acc, lo, hi, pages, nbytes, n = 0.0, None, 0, set(), 0, 0
        for f in order:
            a, s, _ = fns[f]
            lo = a if lo is None else min(lo, a)
            hi = max(hi, a + s)
            pages.update(range(a // PAGE, (a + s - 1) // PAGE + 1))
            nbytes += s
            n += 1
            acc += weights[f]
            if acc >= q * tot:
                break
        out.append('%s: %d%% of the weight: %d functions, %d KiB of code, span %d KiB (0x%08X-0x%08X), %d pages of 4 KiB'
                   % (label, round(q * 100), n, nbytes // 1024, (hi - lo) // 1024, lo, hi, len(pages)))
    allx = [fns[f] for f in order]
    out.append('%s: all executed: %d functions, %d KiB of code, %d pages of 4 KiB'
               % (label, len(allx), sum(s for a, s, o in allx) // 1024,
                  len({p for a, s, o in allx for p in range(a // PAGE, (a + s - 1) // PAGE + 1)})))
    if cold:
        cx = [cold[f] for f in order if f in cold]
        hx = [fns[f] for f in order]
        if cx:
            out.append('%s: cold parts of the executed functions: %d (%d KiB) at 0x%08X-0x%08X; their hot parts end at 0x%08X'
                       % (label, len(cx), sum(s for a, s, o in cx) // 1024, min(a for a, s, o in cx),
                          max(a + s for a, s, o in cx), max(a + s for a, s, o in hx)))
    for path in pf or ():
        fields = collections.defaultdict(set)
        with open(path) as f:
            for line in f:
                p = line.split()
                if not p or p[0] != 'b' or p[1] == '-':
                    continue
                pc, fi = int(p[2], 16), int(p[3])
                name = table[fi][1] if fi >= 0 else tier.get(pc)
                if name is None:
                    continue
                fields[p[1]].add(name)
                for k in kcalls.get(name, ()):
                    fields[p[1]].add(k)
        pg, bg, ln, nf, nb = [], [], [], [], []
        for cat, names in sorted(fields.items()):
            pages, bigs, lines, nbytes = set(), set(), set(), 0
            for nm in names:
                if nm not in fns:
                    continue
                a, s, _ = fns[nm]
                pages.update(range(a // PAGE, (a + s - 1) // PAGE + 1))
                bigs.update(range(a // BIG, (a + s - 1) // BIG + 1))
                lines.update(range(a // LINE, (a + s - 1) // LINE + 1))
                nbytes += s
            pg.append(len(pages))
            bg.append(len(bigs))
            ln.append(len(lines))
            nf.append(len(names))
            nb.append(nbytes)
        if pg:
            k = len(pg)
            out.append('%s: %s: %d sampled fields: per field %.0f functions (%.0f KiB), %.0f pages of 4 KiB '
                       '(min %d, max %d), %.0f of 64 KiB, %.0f lines of 32 bytes (%.0f KiB)'
                       % (label, os.path.basename(os.path.dirname(path)) or path, k, sum(nf) / k, sum(nb) / k / 1024,
                          sum(pg) / k, min(pg), max(pg), sum(bg) / k, sum(ln) / k, sum(ln) / k * LINE / 1024))
    return out


def main():
    ap = argparse.ArgumentParser(description='hot-first link order of the generated code (see the module doc)')
    ap.add_argument('--map', required=True, help='link map of a 3DS build (build/3ds-fast/<target>.map)')
    ap.add_argument('--table', required=True, help='the generated sources (source/recomp)')
    ap.add_argument('--out', help='the section ordering file to write (build/linkorder_fast.ld)')
    ap.add_argument('--report', action='store_true', help="also print the measurements of the map's layout")
    ap.add_argument('--fields', action='append', default=[], help='per-field sample profile (repeatable)')
    ap.add_argument('--top', default='2000', help='also measure the top N functions by weight (comma list; 2000)')
    ap.add_argument('--alias', action='append', default=[], metavar='CAT=NAME',
                    help='merge a profile category into another name (defaults: %s)'
                         % ', '.join('%s=%s' % kv for kv in sorted(ALIASES.items())))
    ap.add_argument('--rare', type=float, default=0.02, help='touch probability below which code is rare (0.02)')
    ap.add_argument('--common', type=float, default=0.3,
                    help='gameplay touch probability of common code (0.3: at 30 fps per-frame code runs in about '
                         'half of the fields)')
    ap.add_argument('--gp-boost', type=float, default=2.0, help='weight of gameplay fields in category shares (2)')
    ap.add_argument('--c3', action='store_true', help='order by call-chain clustering instead (comparison)')
    ap.add_argument('profiles', nargs='+', help='SA_BLKPROF profiles (function tier on)')
    a = ap.parse_args()

    aliases = dict(ALIASES)
    for kv in a.alias:
        k, _, v = kv.partition('=')
        aliases[k] = v
    secs = parse_map(a.map)
    if not secs or secs[0][0] != '.crt0' or secs[0][1] != 0x100000:
        sys.exit('linkorder: %s does not start .text with .crt0 at 0x00100000' % a.map)
    fns = gen_functions(secs)
    cold = gen_functions(secs, '.coldtext.')   # the hot/cold split's cold parts (none in a plain build's map)
    top = [int(x) for x in a.top.split(',') if x]
    table = load_table(a.table)
    tier = load_tier(a.table)
    kcalls = load_klib_calls(a.table)
    prof = Profiles(table, tier, kcalls, aliases)
    for p in a.profiles:
        prof.add(p)
    missing = [f for f in prof.w if f not in fns]
    if missing:
        print('linkorder: %d profiled functions are not in the map (other tables?), e.g. %s'
              % (len(missing), ', '.join(sorted(missing)[:5])), file=sys.stderr)
    sizes = {f: v[1] for f, v in fns.items()}
    if a.report or not a.out:
        for line in measure(fns, prof.w, 'map ' + os.path.basename(a.map), a.fields, kcalls, table, tier, top, cold):
            print(line)
    if not a.out:
        return
    log = []
    if a.c3:
        order = c3_order(prof.w, sizes, prof.edges)
    else:
        order = touch_order(prof, sizes, a.rare, a.common, a.gp_boost, log)
    for line in log:
        print(line)
    # the predicted layout: the ordered functions packed in order (alignment 4) after the non-generated
    # .text (written first below), then the rest
    nongen = sum(s for sec, a0, s, obj in secs if not GEN_OBJ.search(obj))
    at = 0x100000 + nongen
    pred = {}
    for f in order:
        at = (at + 3) & ~3
        pred[f] = (at, sizes[f], fns[f][2])
        at += sizes[f]
    for f, v in fns.items():
        if f not in pred:
            pred[f] = (at, v[1], v[2])
            at += v[1]
    if a.report:
        for line in measure(pred, prof.w, 'predicted', a.fields, kcalls, table, tier, top):
            print(line)
    gen_objs = ' '.join('*' + o for o in ('recomp_blocks_*.o', 'recomp_tblocks_*.o', 'recomp_fblocks_*.o',
                                          'recomp_klib.o', 'recomp_funcs.o', 'recomp_table.o'))
    tmp = a.out + '.tmp'
    with open(tmp, 'w', newline='\n') as f:
        f.write('/* Written by tools/layout/linkorder.py from %s and %d block profiles: game-derived, never commit.\n'
                '   %d generated functions (%d KiB) first, %s; ld --section-ordering-file. */\n'
                % (os.path.basename(a.map), len(a.profiles), len(order), sum(sizes[g] for g in order) // 1024,
                   'by call-chain clustering' if a.c3 else 'by touch probability'))
        f.write('.text : {\n')
        f.write('  KEEP(*(.crt0))\n  KEEP(*(.init))\n  *(.text)\n')
        f.write('  *(EXCLUDE_FILE(%s) .text.*)\n' % gen_objs)
        for g in order:
            f.write('  *%s(.text.%s)\n' % (fns[g][2], g))
        # the cold parts of the hot/cold split (.coldtext.F, tools/layout/coldsplit.py) of the ordered functions, in the
        # same order, right after them (out of the hot span, within branch range of it). Every ordered function is
        # listed, whether MAP shows a cold part for it or not (a statement that matches nothing costs nothing): a
        # build whose split differs from MAP's (the other app, a changed tools/layout/coldsplit.py, a plain build's map)
        # would otherwise leave such a cold part in the tail, out of conditional-branch range of its hot part
        # (ld: "relocation truncated to fit: R_ARM_JUMP24", seen in a full build)
        for g in order:
            f.write('  *%s(.coldtext.%s)\n' % (fns[g][2], g))
        # then the other hot code and the other cold parts, in file order: without a statement for them ld would
        # make every .coldtext.F an output section of its own (as in source/platform/3ds/textorder.ld)
        f.write('  *(.text.*)\n  *(.coldtext .coldtext.*)\n')
        f.write('}\n')
    os.replace(tmp, a.out)
    print('linkorder: wrote %s: %d functions, %d KiB, %.4f of the weight (%d KiB of non-generated code first)'
          % (a.out, len(order), sum(sizes[g] for g in order) // 1024,
             sum(prof.w[g] for g in order) / (sum(prof.w[g] for g in prof.w if g in fns) or 1), nongen // 1024))


if __name__ == '__main__':
    main()
