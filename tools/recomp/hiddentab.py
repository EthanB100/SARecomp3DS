#!/usr/bin/env python3
"""Makes source/recomp/hidden_table.inc: the pieces of drawing work that the fast engine leaves out in a step of the
game that is not drawn (docs/design/natives.md, "The work of the step that is not drawn"). tools/make_set.sh runs it.
Like everything made from the game the table is never committed; a build without it leaves nothing out.

usage:
  python -I tools/recomp/hiddentab.py make    [--gdi FILE] [--content DIR] [--work DIR] [--out FILE]
  python -I tools/recomp/hiddentab.py check   [the same]          is the table that is there the one this makes?
  python -I tools/recomp/hiddentab.py explain IMAGE:ADDRESS ...    one place in words, or why it is refused
  python -I tools/recomp/hiddentab.py images  --out DIR            the programs, for the runner's forged test

It reads the game's programs from the disc (SA_GDI) and the snapshot folder (SA_CONTENT; tools/local.env), finds every
call of the matrix push, follows the code from there to the pop that matches it (hiddenread.py) and writes one row for
every way through it that it can describe completely: the return address of the push, where the game goes on, the stack
words the piece leaves with the source of each, the registers a routine keeps for its caller, the trees it would draw,
what must hold for the row to be used, and the code it was read from as address, length and FNV-1a hash. A place where
anything is not certain has no row: there the game's own code runs. A place has no row either when a scratch register
that the piece would have changed can be read afterwards, by any program of the disc (sh4live.py), or when its own
program is a cutscene's or a menu's.

The table holds addresses, offsets, hashes and small constants. --work keeps the decompressed programs (default
build/hidden). About a minute. Python 3, NumPy.
"""
import argparse
import collections
import math
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path[0:0] = [HERE, os.path.join(ROOT, "tools", "disc"), os.path.join(ROOT, "tools")]
import numpy as np  # noqa: E402

import hiddenread as R  # noqa: E402
import localenv  # noqa: E402
import sh4live as L  # noqa: E402
import sh4static as S  # noqa: E402

phys = S.phys
TABLE = os.path.join(ROOT, "source", "recomp", "hidden_table.inc")
NO_ROWS = ("events", "menus")       # programs that get none; their code is read for the registers all the same
# places that five of the slowest acts come to thirty times in all, for some of the longest rows: nothing to gain
RARE = {0x0C90043A, 0x0C901680, 0x0C90186C, 0x0C901DFA, 0x0C9042F2, 0x0C909A8E, 0x0C90BAE6, 0x0C90BD3E}


# ---------------------------------------------------------------- the programs
class Game:
    def __init__(self, gdi, content, work):
        fdir, names = S.extract(gdi, work)
        with open(os.path.join(content, "boot.bin"), "rb") as f:
            boot = f.read()
        with open(os.path.join(content, "postpal-main-ram.bin"), "rb") as f:
            low = f.read(0x10000)
        self.main = S.Image("1ST_READ", 0x8C010000, boot, "main", "main", [0x8C010000, 0x8C053CA2], S.M8C)
        self.low = S.Image("vectors", 0x8C00F000, low[0xF000:], "main", "vectors", [], S.M8C)
        self.ovl = {im.name: im for im in S.build_images(fdir, names)}

    def programs(self):
        return [self.main] + [self.ovl[k] for k in sorted(self.ovl)]

    def beside(self, im):
        """the images in memory with im, im included"""
        if im is self.main:
            return [im]
        c = S.COMPANION.get(im.name)
        return [self.main, im] + ([self.ovl[c]] if c else [])


# ---------------------------------------------------------------- the code of every program (sh4static's discovery)
def opcode_model(main):
    """log-odds of an opcode in the main program's code against its data, from the program itself"""
    hw = np.frombuffer(main.data[:len(main.data) & ~1], dtype=np.uint16)

    def count(lo, hi):
        c = collections.Counter()
        v, n = np.unique(hw[(lo - main.base) // 2:(hi - main.base) // 2], return_counts=True)
        for o, k in zip(v, n):
            c[S.NAMES[int(o)]] += int(k)
        return c
    code = sum((count(*r) for r in S.MAIN_TEXT), collections.Counter())
    data = count(*S.DATA_REGION)
    tc, td, names = sum(code.values()), sum(data.values()), set(S.NAMES)
    return {n: math.log(((code.get(n, 0) + 0.5) / (tc + 0.5 * len(names))) /
                        ((data.get(n, 0) + 0.5) / (td + 0.5 * len(names)))) for n in names}


def discover(game):
    """marks the instructions and the routines' entries of every program in its .flag"""
    main, low = game.main, game.low
    model = opcode_model(main)
    an = S.Analyzer(S.World([main, low]), [main, low], model)
    an.run([(S.VBR + o, True, S.M8C, None) for o in (0x100, 0x400, 0x600)], 1)
    S.discover(an, main, main.seeds, [], S.MAIN_TEXT)
    words = [v for v in S.data_words(main) if 0x0C900000 <= phys(v) < 0x0CF00000]
    ext = {}
    for im in game.programs()[1:]:
        a2 = S.Analyzer(S.World(game.beside(im) + [low]), [im], model)
        S.discover(a2, im, im.seeds, [v for v in words if im.has(phys(v))], [(im.base, im.end)])
        for (t, m), _ in a2.ext_calls.items():
            if main.has(t):
                ext[t] = m
        for v in S.data_words(im):
            if main.has(phys(v)) and not v & 1:
                ext.setdefault(phys(v), 0)

    def new(t):
        return not main.flag[(t - main.base) >> 1] & 3
    an.run([(t, True, m, None) for t, m in ext.items() if m and new(t)], 5)
    an.run([(t, True, S.M8C, None) for t in sorted(ext) if S.in_ranges(t, S.MAIN_TEXT) and new(t) and
            an.accept(main, t)], 5)
    S.gap_scan(an, main, S.MAIN_TEXT, 5)
    S.next_func_sweep(an, main, S.MAIN_TEXT, 5)


# ---------------------------------------------------------------- the places
class Place:
    """One call of the push: its image, the address it returns to, its cases [(assumptions, Reader, state, go)]"""

    def __init__(self, im, ret, cases):
        self.im, self.ret, self.cases = im, ret, cases

    def __str__(self):
        return "%s:%08X" % (self.im.name, self.ret)


def lost_bits(st):
    """the scratch registers that the piece leaves with another value and that a row does not set: fr0-fr11 and FPUL. (A
    row sets r6 and r7, and hidden.c what every pop leaves in r0-r5.)"""
    m = 0
    for i in range(12):
        if st.r[16 + i] != ("r", 16 + i):
            m |= 1 << (8 + i)
    if st.r[R.FPUL] != ("r", R.FPUL):
        m |= L.FPUL
    return m


def read_places(game, why):
    """every place that can be described; why counts the reasons of the others"""
    out = []
    for im in game.programs():
        if im.group in NO_ROWS:
            continue
        w = R.Images(game.beside(im))
        for a in sorted(R.pushes(im)):
            ret = a | (0x80000000 if im is game.main else 0)
            try:
                if a in R.TREE_PUSHES:
                    raise R.Refuse("in the tree walk itself")
                if a in RARE:
                    raise R.Refuse("rare")
                p = Place(im, ret, R.read_cases(w, ret))
                for _, _, st, _ in p.cases:
                    if any(o < 0 for v in values(st) for o in slots(v)):
                        raise R.Refuse("reads a stack word below the stack pointer")
                    if st.r[R.GBR] != ("r", R.GBR):
                        raise R.Refuse("changes GBR")
                    if None in st.r[6:15] + st.r[28:32] + st.r[33:35]:
                        raise R.Refuse("leaves a register whose value is not known")
                out.append(p)
            except R.Refuse as x:
                why[str(x).split(" at ")[0].split(": ")[0]] += 1
    return out


def drop_read_registers(game, places, why):
    """the places whose lost registers nothing can read before they are set again, in any program of the disc: a scene's
    runs beside the stage's; and how many programs were read"""
    cuts = {phys(p.ret) for p in places} | {phys(g[1]) for p in places for *_, g in p.cases if g[0] == "c"}
    progs, beside = {}, {}
    words = set()
    for im in game.programs():
        words |= {phys(v) for v in S.data_words(im)}
    todo = sorted(game.programs(), key=lambda im: (im is not game.main, im.name in S.COMPANION))    # called ones first
    for im in todo:
        base = None
        if im is not game.main:
            base = progs[S.COMPANION.get(im.name, game.main.name)]
        entries = [im.base + 2 * i for i in range(im.n) if im.flag[i] & 8]
        progs[im.name] = L.Program(S.World(game.beside(im)), entries, base, cuts)
        beside[im.name] = [x.name for x in game.beside(im)]
    after = L.read_after(progs, words, beside)
    where = {}
    for n, p in progs.items():
        d = where[n] = collections.defaultdict(set)
        for a, f in p.f.items():
            for pc, _ in f.blocks:
                if pc in cuts:
                    d[pc].add(a)
    keep = []
    for p in places:
        prog, (rl, ptr, taken) = progs[p.im.name], after[p.im.name]
        routines = where[p.im.name].get(phys(p.ret), ())
        bad = None if routines else "its routine was not found"
        for _, _, st, g in p.cases:
            lost = lost_bits(st)
            if any(v == ("ctx7",) for v in parts_of_all(st)):
                bad = "uses what the context leaves in r7"
            for a in routines:
                f = prog.f[a]
                if g[0] == "c":
                    k = (phys(g[1]), 0)
                    if (phys(p.ret), 0) not in f.blocks or k not in f.blocks:
                        bad = "goes on where its routine was not followed"
                        continue
                    live, pas = f.live[k], f.pas[k]
                else:
                    live, pas = 0, L.ALL
                up = rl[a] | (ptr if a in taken else 0)
                if (live | pas & up) & lost:
                    bad = "leaves a scratch register that is read"
                    p.read = L.names((live | pas & up) & lost)
        if bad:
            why[bad] += 1
            p.refused = bad
        else:
            keep.append(p)
    return keep, len(progs)


# ---------------------------------------------------------------- values of a case
def parts_of(v):
    if v is not None:
        yield v
        for x in v[1:]:
            if isinstance(x, tuple):
                yield from parts_of(x)


def parts_of_all(st):
    """the parts of every value but those of r6 and r7 themselves"""
    for v in list(st.stk.values()) + list(st.gm.values()) + st.r[8:15] + st.r[28:32]:
        yield from parts_of(v)


def slots(v):
    """the stack words that v reads"""
    for x in parts_of(v):
        if x[0] == "slot":
            yield x[1]
        elif x[0] == "ld" and x[2][0] == "sp":
            yield x[2][1] & ~3


def regs_read(v):
    return {x[1] for x in parts_of(v) if x[0] == "r"}


def words_read(v):
    return {phys(x[2][1]) for x in parts_of(v) if x[0] == "ld" and x[2][0] == "c"}


def kept_regs(st, pre):
    """(register, value) of what the case leaves in the registers that a routine keeps for its caller, and in r6 and
    r7: the library's helpers save those on the stack, where the game may read them"""
    for i in list(range(6, 15)) + list(range(28, 32)) + [R.MACH, R.MACL]:
        v = st.r[i]
        if v != ("r", i) and v is not None and v != (R.C(pre[i]) if i in pre else None):
            yield i, v


def values(st):
    """every value that a row works out"""
    yield from (v for o, v in st.stk.items() if v != ("slot", o))
    yield from st.gm.values()
    yield from (v for _, v in kept_regs(st, {}))
    for _, root, regs, below, _, _ in st.trees:
        yield root
        yield from regs
        yield from (v for _, v in below)


# ---------------------------------------------------------------- the encoding (hidden_table.h has the same numbers)
SRC_K, SRC_R, SRC_LR, SRC_T, SRC_LT, SRC_LK = range(6)
DST_STACK, DST_REG, DST_TREE, DST_TEMP, DST_WORD = range(5)
(OP_END, OP_CHECK_R, OP_CHECK_T, OP_IF, OP_IFEQ, OP_LDB_R, OP_LDB_T, OP_LDW_R, OP_LDW_T, OP_ALU, OP_TREE, OP_TREEREGS,
 OP_CTX, OP_GUARD) = range(48, 62)
CONDS = ["==", ">=", ">", "u>=", "u>", "f==", "f>"]
ALU = ["add", "sub", "and", "or", "xor", "mul", "muluw", "mulsw", "fadd", "fsub", "fmul", "fdiv", "neg", "not", "extub",
       "extuw", "extsb", "extsw", "shl1", "shl2", "shl8", "shl16", "shr1", "shr2", "shr8", "shr16", "sar1", "fneg", "fabs",
       "float", "ftrc"]
WORDS = list(R.GLOBALS)
KMAX = 0x1FFF
NTEMP = 24
TABLE_ABI = 1   # the number of the table's form, HID_TABLE_ABI of hidden_table.h: raise both when the form changes


class Pool:
    def __init__(self):
        self.at = {}

    def __call__(self, v):
        i = self.at.setdefault(v & 0xFFFFFFFF, len(self.at))
        if i > KMAX:
            raise SystemExit("hiddentab: too many constants")
        return i


class Case:
    """Encodes one case. The order: guards and conditions, whatever is loaded or worked out and the checks of its
    addresses; from there on nothing can refuse but a tree's walk. Then the trees with the words written below them
    before, the stack words, the two words of the main program, the registers. A value that would read something
    already written by then is worked out in the first part."""

    CTX7 = ("ctx7",)

    def __init__(self, place, pool, assume, rd, st, go):
        self.pool, self.st, self.go = pool, st, go
        self.ops, self.temp, self.checked = [], {}, set()
        self.lo, self.hi = 0, 0
        for i, v in rd.pre.items():
            self.op(OP_GUARD, i, 0, pool(v))
        for (kind, a, b), truth in assume.items():
            self.condition(kind, a, b, truth)
        stk = {o: v for o, v in st.stk.items() if v != ("slot", o)}
        regs = list(kept_regs(st, rd.pre))
        wrote = set(stk)
        wregs = {i for i, _ in regs}
        for _, root, tr, below, _, _ in st.trees:
            for v in (root,) + tr + tuple(v for _, v in below):
                self.prepare(v)
            self.to_temp(root)
        for o, v in stk.items():
            self.prepare(v, wrote & set(slots(v)))
        for v in st.gm.values():
            self.prepare(v, wrote & set(slots(v)) or words_read(v) & set(st.gm))
        for i, v in regs:
            if v != self.CTX7:
                self.prepare(v, wrote & set(slots(v)) or words_read(v) & set(st.gm) or regs_read(v) & (wregs - {i}))
        if go[0] == "slot" and go[1] in wrote:
            raise R.Refuse("goes on by a stack word that it writes")
        if st.saves:
            self.temp[self.CTX7] = self.new()
            self.op(OP_CTX, 0, self.temp[self.CTX7])
        cur = None
        for sp, root, tr, below, depth, _ in st.trees:
            for o, v in below:
                self.put(DST_STACK, self.word(o), v)
            if cur is None:
                self.op(OP_TREEREGS)
                cur = [("r", 8 + i) for i in range(7)] + [None]
            for i, v in enumerate(tr):
                if v != cur[i]:
                    self.put(DST_TREE, i, v)
                    cur[i] = v
            self.op(OP_TREE, self.temp[root], self.word(sp), depth)
        for o, v in sorted(stk.items()):
            self.put(DST_STACK, self.word(o), v)
        for a, v in sorted(st.gm.items()):
            self.put(DST_WORD, WORDS.index(a), v)
        for i, v in regs:
            self.put(DST_REG, i, v)
        self.op(OP_END)
        self.levels = rd.levels
        self.pop = st.r[15][1]
        if self.pop < 0 or self.pop & 3 or self.pop > 1020 or self.levels > 63:
            raise R.Refuse("does not fit a row")

    def op(self, op, a=0, dst=0, k=0):
        assert 0 <= a < 32 and -64 <= dst < 64 and -KMAX - 1 <= k <= KMAX, (op, a, dst, k)
        self.ops.append(op | a << 6 | (dst & 127) << 11 | (k & 0x3FFF) << 18)

    def word(self, o):
        if o & 3 or not -256 <= o < 256:
            raise R.Refuse("a stack word too far away")
        self.lo, self.hi = min(self.lo, o // 4), max(self.hi, o // 4)
        return o // 4

    # a value that one operation can move: (source, a, k), or None
    def direct(self, v):
        def base(x):                    # (register or temp, offset)
            k = 0
            if x[0] == "+" and x not in self.temp:
                x, k = x[1], x[2]
            if not -KMAX - 1 <= k <= KMAX:
                return None
            if x[0] == "r" and x[1] < 32:
                return SRC_R, x[1], k
            if x in self.temp:
                return SRC_T, self.temp[x], k
            return None
        if v in self.temp:
            return SRC_T, self.temp[v], 0
        if v[0] == "c":
            return SRC_K, 0, self.pool(v[1])
        if v[0] == "slot":
            return SRC_LR, 15, v[1]
        if v[0] == "ld" and v[1] == 4:
            a = v[2]
            if a[0] == "c":
                if a[1] & 3:
                    raise R.Refuse("loads a word that is not aligned")
                return SRC_LK, 0, self.pool(a[1])
            b = base(a)
            if b is None or not self.is_checked(a, 3) or b[0] == SRC_R and b[1] > 15:
                return None
            return (SRC_LR if b[0] == SRC_R else SRC_LT), b[1], b[2]
        return base(v)

    @staticmethod
    def split(a):
        """an address as (base, offset) for the check: a far offset belongs to the base"""
        if a[0] == "+" and -1024 <= a[2] < 1024:
            return a[1], a[2]
        return a, 0

    def is_checked(self, a, align):
        b, k = self.split(a)
        return any((b, m) in self.checked for m in (3, 1, 0) if m & align == align) and not k & align

    def check(self, a, align):
        """before anything is loaded from address a: is it in main memory, aligned, and not where a piece writes?"""
        if self.is_checked(a, align):
            return
        b, k = self.split(a)
        if k & align:
            raise R.Refuse("loads a word that is not aligned")
        if b[0] == "r" and b[1] < 16:
            self.op(OP_CHECK_R, b[1], 0, align)
        else:
            self.op(OP_CHECK_T, self.to_temp(b), 0, align)
        self.checked.add((b, align))

    def prepare(self, v, early=False):
        """whatever v needs before direct() can move it; early: v itself is worked out now"""
        if early:
            self.to_temp(v)
            return
        if v in self.temp or self.direct(v) is not None:
            return
        if v[0] == "+":
            self.to_temp(v[1])
            if not -KMAX - 1 <= v[2] <= KMAX:
                self.to_temp(v)
        elif v[0] == "ld" and v[1] == 4:
            self.address(v[2], 3)
        else:
            self.to_temp(v)

    def address(self, a, align):
        if a[0] == "sp" or a[0] == "c":
            return
        self.check(a, align)
        x = a[1] if a[0] == "+" and -KMAX - 1 <= a[2] <= KMAX else a
        if not (x[0] == "r" and x[1] < 16):
            self.to_temp(x)

    def to_temp(self, v):
        if v in self.temp:
            return self.temp[v]
        if v[0] == "ld" and v[1] != 4:
            t = self.load_small(v)
        elif v[0] == "op":
            t = self.alu(v[1], [self.to_temp(x) for x in v[2:]])
        elif v[0] == "+" and not -KMAX - 1 <= v[2] <= KMAX:
            t = self.alu("add", [self.to_temp(v[1]), self.to_temp(R.C(v[2]))])
        else:
            self.prepare(v)
            d = self.direct(v)
            if d is None:
                raise R.Refuse("a value that does not fit a row: " + R.show(v))
            t = self.new()
            self.op(d[0] | DST_TEMP << 3, d[1], t, d[2])
        self.temp[v] = t
        return t

    def new(self):
        self.ntemp = getattr(self, "ntemp", 0) + 1
        if self.ntemp > NTEMP:
            raise R.Refuse("too many values for a row")
        return self.ntemp - 1

    def load_small(self, v):
        size, a = v[1], v[2]
        ops = (OP_LDB_R, OP_LDB_T) if size == -1 else (OP_LDW_R, OP_LDW_T)
        if a[0] == "sp":
            t = self.new()
            self.op(ops[0], 15, t, a[1])
            return t
        if a[0] == "c":
            x = self.to_temp(a)
            t = self.new()
            self.op(ops[1], x, t, 0)
            return t
        self.address(a, -size - 1)
        x, k = (a[1], a[2]) if a[0] == "+" and -KMAX - 1 <= a[2] <= KMAX else (a, 0)
        if x[0] == "r" and x[1] < 16:
            t = self.new()
            self.op(ops[0], x[1], t, k)
        else:
            y = self.to_temp(x)
            t = self.new()
            self.op(ops[1], y, t, k)
        return t

    def alu(self, name, args):
        t = self.new()
        self.op(OP_ALU, args[0], t, ALU.index(name) | (args[1] if len(args) > 1 else 0) << 6)
        return t

    def condition(self, kind, a, b, truth):
        x = self.to_temp(a)
        if kind == "==" and b[0] == "c":
            self.op(OP_IFEQ, x, int(truth), self.pool(b[1]))
        else:
            y = self.to_temp(b)
            self.op(OP_IF, x, y, CONDS.index(kind) << 1 | int(truth))

    def put(self, dst, i, v):
        d = self.direct(v)
        if d is None:
            raise R.Refuse("a value that does not fit a row: " + R.show(v))
        self.op(d[0] | dst << 3, d[1], i, d[2])


# ---------------------------------------------------------------- the code that a row was read from
def fnv(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def merge(code, gap):
    """half-word addresses as ranges [lo, end), neighbours up to gap bytes apart joined"""
    out = []
    for a in sorted(code):
        if out and a - out[-1][1] <= gap:
            out[-1][1] = a + 2
        else:
            out.append([a, a + 2])
    return out


class Guards:
    """The ranges of code to check: the main program's as one list, an overlay's by place"""

    def __init__(self, game, places):
        main = game.main
        self.main = [(lo, hi - lo, self.hash(game, main, lo, hi)) for lo, hi in
                     merge({a for p in places for _, rd, *_ in p.cases for a in rd.code if main.has(a)} |
                           self.modelled(main), 64)]
        self.ranges, self.groups = [], [()]
        at, group = {}, {(): 0}
        by = collections.defaultdict(list)
        for p in places:
            code = {a for _, rd, *_ in p.cases for a in rd.code if not main.has(a)}
            for im in game.beside(p.im)[1:]:
                rs = [(lo, hi) for lo, hi in merge({a for a in code if im.has(a)}, 256)]
                by[im.name].append((p, rs))
            p.group = ()
        for name in sorted(by):
            joined = []
            for lo, hi in sorted({r for _, rs in by[name] for r in rs}):
                if joined and lo < joined[-1][1]:
                    joined[-1][1] = max(joined[-1][1], hi)
                else:
                    joined.append([lo, hi])
            for p, rs in by[name]:
                for lo, hi in rs:
                    a, b = next(j for j in joined if j[0] <= lo and hi <= j[1])
                    r = (a, b - a, self.hash(game, game.ovl[name], a, b))
                    if r not in at:
                        at[r] = len(self.ranges)
                        self.ranges.append(r)
                    if at[r] not in p.group:
                        p.group += (at[r],)
        for p in places:
            if p.group not in group:
                group[p.group] = len(self.groups)
                self.groups.append(p.group)
            p.grp = group[p.group]

    @staticmethod
    def modelled(main):
        """the code that hiddenread.py and hidden.c describe without reading it; the last four ranges: the weld loop, the
        matrix of a bone, the inverse and its determinant"""
        out = set()
        for lo, n in ((R.PUSH, 0x80), (R.POP, 0x40), (R.TREE, 0x352), (R.CTX_SAVE, 0xBC), (0x0C07A49C, 0x99C),
                      (0x0C058374, 0x60), (0x0C638FF0, 0x804), (0x0C64F32C, 0x158)):
            out |= set(range(lo, lo + n, 2))
        # what the walk of a tree calls: turns, moves and scales, which touch the matrix alone, and the model draw, which
        # returns at once in a step that is not drawn; and the words that all these load from beside their code
        world = S.World([main])
        called = {it[1] for items, _, _ in L.explore(world, R.TREE).blocks.values() for it in items if len(it) == 3}
        out |= set(range(R.MODEL, R.MODEL + 16, 2))
        for a in {R.TREE, R.CTX_SAVE, R.CTX_REST} | called - {R.MODEL}:
            out |= L.code_of(world, a)
        return out

    @staticmethod
    def hash(game, im, lo, hi):
        return fnv(im.data[lo - im.base:hi - im.base])


# ---------------------------------------------------------------- the file
HEAD = '''/* Generated by tools/recomp/hiddentab.py from the game's code: do not edit, never commit. The pieces of drawing work
 * that a step which is not drawn leaves out (source/core/natives/hidden.h; hidden_table.c there takes this file in).
 * Addresses, offsets, small constants and FNV-1a hashes of the code each row was read from. */
'''
ABI_LINE = "#define HID_MADE_ABI %d\n" % TABLE_ABI


def lines(items, per):
    return "".join("    " + " ".join(items[i:i + per]) + "\n" for i in range(0, len(items), per))


def build(game, places):
    """the table as text, and numbers about it"""
    pool = Pool()
    rows, ops, why = [], [], collections.Counter()
    at = {}
    kept = []
    for p in places:
        try:
            p.enc = [Case(p, pool, *c) for c in p.cases]
            kept.append(p)
        except R.Refuse as x:
            why[str(x).split(": ")[0]] += 1
            p.refused = str(x)
    guards = Guards(game, kept)
    # two programs loaded at the same address may hold the same code: one row serves both
    seen = {}
    for p in sorted(kept, key=lambda p: (p.ret, p.im.name)):
        key = (p.ret, guards.groups[p.grp], tuple(tuple(c.ops) for c in p.enc))
        if key in seen:
            seen[key].append(p.im.name)
            continue
        seen[key] = [p.im.name]
        for n, c in enumerate(p.enc):
            t = tuple(c.ops)
            if t not in at:
                at[t] = len(ops)
                ops += c.ops
            go = c.go[1] if c.go[0] == "c" else c.go[1]
            assert c.go[0] == "c" and go >= 0x10000 or c.go[0] == "slot" and 0 <= go < 256, (str(p), c.go)
            rows.append("{0x%08Xu, 0x%08Xu, %d, %d, %d, %d, %d, %d}," % (
                p.ret, go, at[t], p.grp, c.pop // 4, c.levels | (64 if n + 1 < len(p.enc) else 0), c.lo, c.hi))
    if len(ops) > 0xFFFF:
        raise SystemExit("hiddentab: too many operations")
    groups, first = [], []
    for g in guards.groups:
        first.append((len(groups), len(g)))
        groups += g
    text = HEAD + ABI_LINE
    text += "\nconst u32 g_hid_k[] = {\n%s};\n" % lines(["0x%08Xu," % v for v in pool.at], 10)
    text += "\nconst u32 g_hid_ops[] = {\n%s};\n" % lines(["0x%08Xu," % v for v in ops], 10)
    text += "\nconst HidRow g_hid_rows[] = {\n%s};\n" % lines(rows, 2)
    text += "const u32 g_hid_nrows = sizeof g_hid_rows / sizeof g_hid_rows[0];\n"
    text += "\nconst HidGroup g_hid_groups[] = {\n%s};\n" % lines(["{%d, %d}," % x for x in first], 12)
    text += "\nconst u16 g_hid_members[] = {\n%s};\n" % lines(["%d," % x for x in groups], 20)
    text += "\nconst HidCode g_hid_code[] = {\n%s};\n" % lines(["{0x%08Xu, 0x%X, 0x%08Xu}," % x for x in guards.ranges], 3)
    text += "\nconst HidCode g_hid_main[] = {\n%s};\n" % lines(["{0x%08Xu, 0x%X, 0x%08Xu}," % x for x in guards.main], 3)
    text += "const u32 g_hid_nmain = sizeof g_hid_main / sizeof g_hid_main[0];\n"
    text += "\nu32 g_hid_epoch[sizeof g_hid_code / sizeof g_hid_code[0]], g_hid_main_epoch[sizeof g_hid_main / sizeof g_hid_main[0]];\n"
    text += "u8 g_hid_ok[sizeof g_hid_code / sizeof g_hid_code[0]], g_hid_main_ok[sizeof g_hid_main / sizeof g_hid_main[0]];\n"
    info = dict(rows=len(rows), ops=len(ops), constants=len(pool.at), groups=len(first), ranges=len(guards.ranges),
                main=len(guards.main), main_bytes=sum(n for _, n, _ in guards.main),
                bytes=16 * len(rows) + 4 * len(ops) + 4 * len(pool.at) + 4 * len(first) + 2 * len(groups) +
                12 * (len(guards.ranges) + len(guards.main)))
    return text, info, why, kept


def make(game, quiet=False):
    t0 = time.time()
    why = collections.Counter()

    def say(s):
        if not quiet:
            print("%5.1f s  %s" % (time.time() - t0, s), flush=True)
    places = read_places(game, why)
    say("%d places of %d can be described" % (len(places), len(places) + sum(why.values())))
    discover(game)
    say("the code of all %d programs found" % len(game.programs()))
    places, read = drop_read_registers(game, places, why)
    say("%d of them lose no register that is read, followed through %d programs" % (len(places), read))
    text, info, w2, kept = build(game, places)
    why += w2
    say("%d places, %s" % (len(kept), ", ".join("%s %d" % x for x in info.items())))
    if not quiet:
        for k, n in why.most_common():
            print("%6d not: %s" % (n, k))
    return text, kept


# ---------------------------------------------------------------- one place in words
def explain(game, spec):
    name, _, a = spec.partition(":")
    im = next((x for x in game.programs() if x.name.split(".")[0] == name.split(".")[0]), None)
    if im is None or not a:
        raise SystemExit("hiddentab: no such place: " + spec)
    ret = phys(int(a, 16)) | (0x80000000 if im is game.main else 0)
    try:
        cases = R.read_cases(R.Images(game.beside(im)), ret)
    except R.Refuse as x:
        print("%s:%08X is refused: %s" % (im.name, ret, x))
        return
    for i, (assume, rd, st, go) in enumerate(cases):
        print("%s:%08X case %d of %d%s" % (im.name, ret, i + 1, len(cases), "".join(
            "; %s %s %s is %s" % (R.show(a), k, R.show(b), "true" if t else "false")
            for (k, a, b), t in assume.items())))
        print("  goes on at %s, the stack pointer %+d, %d matrix levels" % (R.show(go), st.r[15][1], rd.levels))
        for sp, root, regs, below, depth, _ in st.trees:
            print("  a tree at sp%+d, root %s; r8-r14, pr: %s%s" % (sp, R.show(root), " ".join(map(R.show, regs)), "".join(
                "; before it [sp%+d] = %s" % (o, R.show(v)) for o, v in below)))
        for o, v in sorted(st.stk.items()):
            if v != ("slot", o):
                print("  [sp%+d] = %s" % (o, R.show(v)))
        for g, v in st.gm.items():
            print("  [%08X] = %s" % (g | 0x80000000, R.show(v)))
        for r, v in kept_regs(st, rd.pre):
            print("  %s = %s" % (R.REGN[r], R.show(v)))
        print("  lost: %s; %s" % (L.names(lost_bits(st)) or "nothing", "the context is saved and put back" if st.saves
                                  else "no context"))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0], add_help=True)
    ap.add_argument("what", choices=("make", "check", "explain", "images"))
    ap.add_argument("place", nargs="*")
    ap.add_argument("--gdi")
    ap.add_argument("--content")
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "hidden"))
    ap.add_argument("--out")
    a = ap.parse_args()
    localenv.load()
    gdi = a.gdi or os.environ.get("SA_GDI")
    if not gdi:
        raise SystemExit("hiddentab: no disc image: set SA_GDI (tools/local.env) or pass --gdi FILE")
    game = Game(gdi, localenv.content_dir(a.content), a.work)
    if a.what == "explain":
        for p in a.place:
            explain(game, p)
    elif a.what == "images":
        out = a.out or os.path.join(a.work, "images")
        os.makedirs(out, exist_ok=True)
        with open(os.path.join(out, "list.txt"), "w", newline="\n") as f:
            for im in game.programs():
                if im.group in NO_ROWS:
                    continue
                with open(os.path.join(out, im.name), "wb") as g:
                    g.write(im.data)
                f.write("%s %08X %s\n" % (im.name, im.base, " ".join(x.name for x in game.beside(im) if x is not im)))
    else:
        text, _ = make(game)
        out = a.out or TABLE
        if a.what == "make":
            os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
            with open(out + ".new", "w", newline="\n") as f:
                f.write(text)
            os.replace(out + ".new", out)
            print("written: %s, %d bytes" % (out, len(text)))
        else:
            if not os.path.exists(out):
                raise SystemExit("hidden table: FAIL, there is no %s (hiddentab.py make)" % out)
            with open(out, newline="") as f:
                have = f.read().replace("\r\n", "\n")
            # a table from before the number was written into it is as good as one with the number 1
            old = TABLE_ABI == 1 and have == text.replace(ABI_LINE, "")
            print("hidden table: %s" % ("OK, the same" if have == text else "OK, the same, but without its form's number" if old
                                        else "FAIL, %s is another one" % out))
            sys.exit(0 if have == text or old else 1)


if __name__ == "__main__":
    main()
