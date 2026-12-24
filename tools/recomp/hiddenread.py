#!/usr/bin/env python3
"""Reads the drawing work between a matrix push and its pop in the game's code (for hiddentab.py).

The game makes two steps for one picture and draws only the first. In the other (the step word 8C754E08 is not 0) every
model draw returns at once, but the objects still push the matrix, move, turn and scale it, and pop it. Such a piece
leaves nothing behind that the game uses, except on the stack: the words it wrote below the stack pointer and in the
routine's own frame stay there, and the game does read stack words that it never set. So a piece may be left out only
if whoever leaves it out can write those words itself.

Reader follows a piece from the push to the pop that matches it, over every path, with symbolic values, and says what
the piece leaves: each stack word, each register that a routine keeps for its caller, where it goes on. A value is

    ("c", n)              a constant from the code
    ("r", i)              what register i held at the push (0-15 r, 16-31 fr, then PR MACH MACL FPUL GBR)
    ("sp", k)             the stack pointer at the push, plus k
    ("slot", k)           what the stack word at that address held at the push
    ("+", v, k)           v + k
    ("ld", size, a)       the word (4), the signed byte (-1) or half (-2) at address a, read at the push: the piece
                          stores only to the places named here, so it finds the same
    ("op", name, ...)     an operation
    ("mx", k)             the matrix stack's pointer at the push, plus k (its matrices change in the piece)
    ("ctx7",)             what putting the drawing's context back leaves in r7: its sixth word
    None                  not known, or not the same on every path

Where two paths meet, a value stays only if both have the same. Whatever does not fit is refused with its reason:
a store to any other place, a call of an address that is not known, a loop that draws, a device. Python 3.
"""
import struct

import sh4static as S

KIND, NAMES, phys = S.KIND, S.NAMES, S.phys

# the library's routines that are modelled, not read
PUSH, POP = 0x0C639BB0, 0x0C639AD8          # the matrix stack; both use only r0-r6, XMTRX and T
CTX_SAVE, CTX_REST = 0x0C605CEC, 0x0C605D4A  # nine words of the drawing's context, saved to CTX_WORDS and put back
TREE = 0x0C036BC0                           # draws a tree of models: hidden.c writes the words of its walk
MODEL = 0x0C037098                          # draws a model: returns at once in a step that is not drawn
TREE_PUSHES = {0x0C036C3C, 0x0C036CBE, 0x0C036D64, 0x0C036DB4, 0x0C036DEC, 0x0C036E52, 0x0C036EC4}
MOTION = 0x0C040942                         # draws a tree in a pose of a motion: not modelled

STEP = 0x0C754E08                           # the step word: not 0 in a piece that is left out
MX_SP, MX_DEPTH = 0x0C88F538, 0x0C88F5DC    # the matrix stack's pointer and depth: a piece puts both back
CTX_WORDS = (0x0C890044, 0x0C890068)
CTX_PTR = 0x0C88FC14                        # one of its pointers, left in r6
GLOBALS = (0x0C6733C0, 0x0C7AC048)          # words a piece may set: the current texture list; the C library's error
# constant addresses whose words a piece changes for a while, the matrix stack with its 128 levels among them: nothing
# may be read there
CHANGING = ((MX_SP, MX_SP + 4), (MX_DEPTH, MX_DEPTH + 4), CTX_WORDS, (0x0C7EC820, 0x0C7EE820))

PR, MACH, MACL, FPUL, GBR = 32, 33, 34, 35, 36
NREG = 37
MAXSIZE = 14                                # a value with more parts than this counts as not known
MAXSTEP = 60000
MAXLEVEL = 12


class Refuse(Exception):
    """This piece cannot be described; the text says why."""


class NeedReg(Exception):
    """The piece calls through a register that the routine set before the push: args (register,)."""


def s32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v & 0x80000000 else v


def C(v):
    return ("c", v & 0xFFFFFFFF)


# ---------------------------------------------------------------- values
def parts(v):
    return 99 if v is None else 1 + sum(parts(x) for x in v[1:] if isinstance(x, tuple))


def lim(v):
    return v if parts(v) <= MAXSIZE else None


def special(*vs):
    """an address of the stack or the matrix stack among them: only sums and differences of those are followed"""
    return any(v[0] in ("sp", "mx") for v in vs)


def add(a, b):
    if a is None or b is None:
        return None
    if a[0] == "c":
        a, b = b, a
    if b[0] == "c":
        k = s32(b[1])
        if a[0] == "c":
            return C(a[1] + k)
        if a[0] in ("sp", "mx"):
            return (a[0], a[1] + k)
        if a[0] == "+":
            a, k = a[1], s32(a[2] + k)
        return a if k == 0 else ("+", a, k)
    return None if special(a, b) else lim(("op", "add", a, b))


def sub(a, b):
    if a is None or b is None:
        return None
    if b[0] == "c":
        return add(a, C(-b[1]))
    if a[0] == b[0] and special(a):
        return C(a[1] - b[1])
    if a == b:
        return C(0)
    return None if special(a, b) else lim(("op", "sub", a, b))


UN = {
    "extub": lambda v: v & 0xFF, "extuw": lambda v: v & 0xFFFF,
    "extsb": lambda v: (v & 0xFF) - 256 if v & 0x80 else v & 0xFF,
    "extsw": lambda v: (v & 0xFFFF) - 65536 if v & 0x8000 else v & 0xFFFF,
    "not": lambda v: ~v, "neg": lambda v: -v,
    "shl1": lambda v: v << 1, "shl2": lambda v: v << 2, "shl8": lambda v: v << 8, "shl16": lambda v: v << 16,
    "shr1": lambda v: (v & 0xFFFFFFFF) >> 1, "shr2": lambda v: (v & 0xFFFFFFFF) >> 2,
    "shr8": lambda v: (v & 0xFFFFFFFF) >> 8, "shr16": lambda v: (v & 0xFFFFFFFF) >> 16,
    "sar1": lambda v: s32(v) >> 1, "fneg": lambda v: v ^ 0x80000000, "fabs": lambda v: v & 0x7FFFFFFF,
}
BI = {
    "and": lambda a, b: a & b, "or": lambda a, b: a | b, "xor": lambda a, b: a ^ b, "mul": lambda a, b: a * b,
    "muluw": lambda a, b: (a & 0xFFFF) * (b & 0xFFFF), "mulsw": lambda a, b: UN["extsw"](a) * UN["extsw"](b),
}


def un(name, a):
    if a is None or special(a):
        return None
    if a[0] == "c":
        return C(UN[name](a[1]))
    if a[0] == "ld" and (name, a[1]) in (("extsb", -1), ("extsw", -1), ("extsw", -2)):
        return a
    return lim(("op", name, a))


def bi(name, a, b):
    if a is None or b is None or special(a, b):
        return None
    if a[0] == "c" and b[0] == "c":
        return C(BI[name](a[1], b[1]))
    if name == "and" and C(0) in (a, b):
        return C(0)
    return lim(("op", name, a, b))


def fun(name, *a):
    """a float operation: hidden.c works it out with the interpreter's own expression"""
    return None if any(x is None or special(x) for x in a) else lim(("op", name) + a)


FULL = (0, 0xFFFFFFFF)


def span(v):
    """the least and the greatest value that v can have, as an unsigned number"""
    k = v[0]
    if k == "c":
        return v[1], v[1]
    if k == "+":
        lo, hi = span(v[1])
        lo, hi = lo + (v[2] & 0xFFFFFFFF), hi + (v[2] & 0xFFFFFFFF)
        return (lo, hi) if hi <= FULL[1] else FULL
    if k != "op":
        return FULL
    a = [span(x) for x in v[2:]]
    name = v[1]
    if name in ("extub", "extuw"):
        m = 0xFF if name == "extub" else 0xFFFF
        return a[0] if a[0][1] <= m else (0, m)
    if name == "and":
        return 0, min(a[0][1], a[1][1])
    if name in ("shr1", "shr2", "shr8", "shr16"):
        return tuple(x >> int(name[3:]) for x in a[0])
    if name in ("shl1", "shl2", "shl8", "shl16"):
        r = tuple(x << int(name[3:]) for x in a[0])
        return r if r[1] <= FULL[1] else FULL
    if name == "add":
        r = a[0][0] + a[1][0], a[0][1] + a[1][1]
        return r if r[1] <= FULL[1] else FULL
    return FULL


def decided(T):
    """a comparison that the possible values of its two sides decide, as a bool; else None"""
    kind, a, b = T
    if kind[0] == "f" or any(x[0] in ("sp", "mx", "ctx7", "slot") for x in (a, b)):
        return None
    (al, ah), (bl, bh) = span(a), span(b)
    if kind == "==":
        return False if ah < bl or bh < al else None
    if kind in (">=", ">") and max(ah, bh) > 0x7FFFFFFF:
        return None                                 # signed: only where both are known to be positive
    strict = kind in (">", "u>")
    if al > bh or (al == bh and not strict):
        return True
    if ah < bl or (ah == bl and strict):
        return False
    return None


REGN = ["r%d" % i for i in range(16)] + ["fr%d" % i for i in range(16)] + ["pr", "mach", "macl", "fpul", "gbr"]


def show(v):
    if v is None:
        return "?"
    k = v[0]
    if k == "c":
        return "%X" % v[1]
    if k in ("sp", "mx"):
        return "%s%+d" % (k, v[1])
    if k == "ctx7":
        return "the context's sixth word"
    if k == "slot":
        return "[sp%+d]" % v[1]
    if k == "r":
        return REGN[v[1]]
    if k == "+":
        return "%s%+d" % (show(v[1]), v[2])
    if k == "ld":
        return "%s[%s]" % ({4: "", -1: "b", -2: "w"}[v[1]], show(v[2]))
    return "%s(%s)" % (v[1], ", ".join(show(x) for x in v[2:]))


# ---------------------------------------------------------------- the state on one path
class State:
    """r: registers; T: bool, None or a condition (kind, a, b); sz: fmov moves pairs; stk: stack words written {offset:
    value}; trees: the trees drawn so far, each (stack pointer, root, (r8-r14, PR), words written below it before, matrix
    levels in use, context saves before it); floor: below this offset a tree's walk has written; depth: matrix levels
    the piece uses; ctx: contexts saved and not yet put back; gm: GLOBALS written"""
    __slots__ = ("r", "T", "sz", "stk", "trees", "floor", "depth", "ctx", "gm", "saves")

    def copy(self):
        n = State.__new__(State)
        for a in ("T", "sz", "trees", "floor", "depth", "ctx", "saves"):
            setattr(n, a, getattr(self, a))
        n.r, n.stk, n.gm = self.r[:], dict(self.stk), dict(self.gm)
        return n


def slot_of(st, off):
    """the value of the stack word at offset off now"""
    if off in st.stk:
        return st.stk[off]
    return None if st.floor is not None and off < st.floor else ("slot", off)


def join(a, b, pc):
    """a := what holds on both paths; True when a changed"""
    if a.r[15] != b.r[15]:
        raise Refuse("two paths with other stack pointers meet at %08X" % pc)
    if (a.depth, a.ctx, a.sz, a.saves) != (b.depth, b.ctx, b.sz, b.saves):
        raise Refuse("two paths with other matrix depths or modes meet at %08X" % pc)
    if a.trees != b.trees:
        raise Refuse("two paths that draw different trees meet at %08X" % pc)
    changed = False
    for i in range(NREG):
        if a.r[i] != b.r[i] and a.r[i] is not None:
            a.r[i] = None
            changed = True
    if a.T != b.T and a.T is not None:
        a.T = None
        changed = True
    for o in set(a.stk) | set(b.stk):
        if slot_of(a, o) != slot_of(b, o) and (o not in a.stk or a.stk[o] is not None):
            a.stk[o] = None
            changed = True
    for o in set(a.gm) | set(b.gm):
        was = ("ld", 4, C(o | 0x80000000))
        if a.gm.get(o, was) != b.gm.get(o, was) and (o not in a.gm or a.gm[o] is not None):
            a.gm[o] = None
            changed = True
    return changed


class Images:
    """The programs in memory at the same time: the main program and an overlay (with its companion)."""

    def __init__(self, images):
        self.images = images

    def h(self, a):
        a = phys(a)
        for im in self.images:
            if im.base <= a and a + 2 <= im.base + len(im.data):
                return im.h(a)
        return None

    def w(self, a):
        a = phys(a)
        for im in self.images:
            if im.base <= a and a + 4 <= im.base + len(im.data):
                return im.w(a)
        return None


# ---------------------------------------------------------------- the reader
class Reader:
    """assume: {condition: bool} for conditions that the piece tests: hidden.c tests them first, one row per case.
    pre: {register: address} for routine addresses that the routine loaded before the push: hidden.c checks them."""

    def __init__(self, images, assume=None, pre=None):
        self.w = images
        self.assume = assume or {}
        self.pre = pre or {}

    def piece(self, ret):
        """The piece behind the push that returns to ret: (state at its end, where it goes on). Or Refuse."""
        self.code = set()               # code and literals read, by half word
        self.ends = []
        self.steps = 0
        self.conds = {}                 # conditions met that nothing decides, in order
        self.levels = 1                 # matrix levels in use at most
        st = State.__new__(State)
        st.r = [("r", i) for i in range(NREG)]
        st.r[15] = ("sp", 0)
        for i, v in self.pre.items():
            st.r[i] = C(v)
        st.T, st.sz, st.stk, st.trees, st.floor, st.depth, st.ctx, st.gm = None, 0, {}, (), None, 1, 0, {}
        st.saves = 0
        self.after_push(st)
        st.r[4] = None
        st.r[PR] = C(ret)
        self.run(ret, st, 0)
        if not self.ends:
            raise Refuse("no end")
        end, go = self.ends[0]
        for x, g in self.ends[1:]:
            if g != go:
                raise Refuse("two ends")
            join(end, x, ret)
        return end, go

    # ------------------------------------------------------------ routines that are modelled
    @staticmethod
    def after_push(st):
        st.r[0], st.r[6] = C(1), C(MX_DEPTH | 0x80000000)
        st.r[1] = st.r[2] = st.r[3] = st.r[5] = None

    def call(self, st, tgt, level):
        """st at the first instruction of tgt, PR set: the state after its return, None after the piece's last pop"""
        t = phys(tgt)
        r = st.r
        if t == PUSH:
            st.depth += 1
            self.levels = max(self.levels, st.depth)
            if st.depth > 24:
                raise Refuse("a loop that pushes")
            st.T = True if r[4] == C(0) else None
            if r[4] != C(0):
                r[4] = None
            self.after_push(st)
            return st
        if t == POP:
            if r[4] is None or r[4][0] != "c":
                raise Refuse("pops an unknown number of matrices")
            st.depth -= r[4][1]
            if st.depth < 0:
                raise Refuse("pops more than it pushed")
            if st.depth == 0:
                if level:
                    raise Refuse("the pop is in a routine of its own")
                if st.ctx or st.sz:
                    raise Refuse("a context or a mode is not put back")
                if r[4] != C(1):
                    raise Refuse("pops more than one matrix at the end")
                self.ends.append((st, r[PR]))
                return None
            r[0] = r[2] = C(1)
            r[1] = r[3] = None
            r[4], r[5] = C(r[4][1] << 6), C(MX_SP | 0x80000000)
            st.T = True
            return st
        if t in (CTX_SAVE, CTX_REST):
            st.ctx += 1 if t == CTX_SAVE else -1
            st.saves += t == CTX_SAVE
            if st.ctx not in (0, 1):
                raise Refuse("saves a context twice, or puts back one it did not save")
            r[0:6] = [None] * 6
            r[6] = ("ld", 4, C(CTX_PTR | 0x80000000))
            if t == CTX_REST:
                r[7] = ("ctx7",)
            st.T = None
            return st
        if t == TREE:
            sp = r[15][1]
            below = tuple(sorted((o, v) for o, v in st.stk.items() if o < sp))
            regs = tuple(r[8:15]) + (r[PR],)
            if r[4] is None:
                raise Refuse("draws a tree that is not known")
            if any(v is None for v in regs) or any(v is None for _, v in below):
                raise Refuse("an unknown word below a tree")
            if sp > 0:
                raise Refuse("draws a tree above the piece's stack pointer")
            st.trees += ((sp, r[4], regs, below, st.depth, st.saves),)
            for o, _ in below:
                del st.stk[o]
            st.floor = sp if st.floor is None else max(st.floor, sp)
            r[0:8] = [None] * 8
            r[16:28] = [None] * 12
            r[FPUL] = None
            st.T = None
            return st
        if t == MOTION:
            raise Refuse("draws with a motion")
        if self.w.h(tgt) is None:
            raise Refuse("calls outside the program: %08X" % tgt)
        if level >= MAXLEVEL:
            raise Refuse("calls too deep")
        return self.run(tgt, st, level + 1)

    # ------------------------------------------------------------ the code of one routine
    def run(self, pc0, st0, level):
        """Follows a routine from pc0 to its returns: the joined state there, None if it only ends the piece"""
        home = st0.r[PR]                # where it must return to
        states = {pc0: st0}
        work = [pc0]
        out = None

        def flow(t, s):
            if t not in states:
                states[t] = s
                work.append(t)
            elif join(states[t], s, t) and t not in work:
                work.append(t)

        def leave(s, pc):
            nonlocal out
            if level == 0:
                raise Refuse("the routine returns inside the piece at %08X" % pc)
            if out is None:
                out = s
            else:
                join(out, s, pc)

        while work:
            work.sort(reverse=True)
            pc = work.pop()
            st = states[pc].copy()
            head = True
            while True:
                if not head and pc in states:
                    flow(pc, st)
                    break
                head = False
                self.steps += 1
                if self.steps > MAXSTEP:
                    raise Refuse("too long")
                op = self.w.h(pc)
                if op is None:
                    raise Refuse("runs outside the program at %08X" % pc)
                self.code.add(phys(pc))
                k = KIND[op]
                if k == S.K_NORM:
                    self.step(st, op, pc)
                    pc += 2
                    continue
                if k in (S.K_BT, S.K_BF, S.K_BTS, S.K_BFS):
                    t = pc + 4 + S.s8(op & 0xFF) * 2
                    known = self.truth(st.T)
                    nx = pc + 2
                    if k in (S.K_BTS, S.K_BFS):
                        self.slot(st, pc)
                        nx = pc + 4
                    if known is None:
                        flow(t, st.copy())
                        flow(nx, st)
                    else:
                        flow(t if known == (k in (S.K_BT, S.K_BTS)) else nx, st)
                    break
                if k == S.K_BRA:
                    self.slot(st, pc)
                    flow(pc + 4 + S.s12(op & 0xFFF) * 2, st)
                    break
                if k == S.K_RTS:
                    if st.r[PR] != home:
                        raise Refuse("a routine returns elsewhere at %08X" % pc)
                    self.slot(st, pc)
                    leave(st, pc)
                    break
                if k not in (S.K_JSR, S.K_BSR, S.K_JMP):
                    raise Refuse("%s at %08X" % (NAMES[op][3:], pc))
                if k == S.K_BSR:
                    tgt = pc + 4 + S.s12(op & 0xFFF) * 2
                else:
                    v = st.r[(op >> 8) & 15]
                    if v is not None and v[0] == "r" and 8 <= v[1] < 15:
                        raise NeedReg(v[1])
                    if v is None or v[0] != "c":
                        raise Refuse("calls an address that is not known at %08X" % pc)
                    tgt = v[1]
                if k != S.K_JMP:
                    st.r[PR] = C(pc + 4)
                self.slot(st, pc)
                if k == S.K_JMP and phys(tgt) != POP and st.r[PR] != home:
                    raise Refuse("a routine returns elsewhere at %08X" % pc)
                st = self.call(st, tgt, level)
                if st is None:
                    break
                if k == S.K_JMP:
                    if phys(tgt) == POP and st.r[PR] != home:
                        raise Refuse("a routine returns elsewhere at %08X" % pc)
                    leave(st, pc)
                    break
                pc += 4
        return out

    def truth(self, T):
        """T as a bool where it is known or assumed; else None, and the condition is noted"""
        if not isinstance(T, tuple):
            return T
        if T in self.assume:
            return self.assume[T]
        if T[0] == "==" and any(v and k[0] == "==" and k[1] == T[1] and k[2] != T[2] and k[2][0] == T[2][0] == "c"
                                for k, v in self.assume.items()):
            return False
        known = decided(T)
        if known is not None:
            return known
        self.conds.setdefault(T, len(self.conds))
        return None

    def slot(self, st, pc):
        op = self.w.h(pc + 2)
        if op is None or KIND[op] != S.K_NORM:
            raise Refuse("no delay slot at %08X" % pc)
        self.code.add(phys(pc + 2))
        self.step(st, op, pc + 2)

    # ------------------------------------------------------------ memory
    def ld(self, st, size, a):
        """size 4, -1, -2 (sign extended)"""
        if a is None:
            return None
        if a[0] == "sp":
            o = a[1]
            if size == 4 and o & 3:
                raise Refuse("a stack word that is not aligned")
            w = slot_of(st, o & ~3)
            if size == 4 or w is None:
                return w
            if w[0] == "c":
                return C(UN["extsb" if size == -1 else "extsw"](w[1] >> 8 * (o & 3)))
            return ("ld", size, a) if w == ("slot", o & ~3) else None
        if a[0] == "mx":
            return None
        if a[0] == "c":
            p = phys(a[1])
            if p == MX_SP and size == 4:
                return ("mx", 64 * st.depth)
            if p == STEP and size == 4:
                return ("ld", 4, a)
            if p & ~3 in st.gm:
                return st.gm[p & ~3] if size == 4 else None
            if not 0x0C000000 <= p < 0x0D000000 or any(lo <= p < hi for lo, hi in CHANGING):
                raise Refuse("reads a device or a word that changes, at %08X" % a[1])
        return lim(("ld", size, a))

    def store(self, st, size, a, v, pc):
        if a is None:
            raise Refuse("stores to an address that is not known")
        if a[0] == "sp":
            o = a[1]
            if size == 4:
                if o & 3:
                    raise Refuse("a stack word that is not aligned")
                st.stk[o] = v
                return
            w = slot_of(st, o & ~3)
            if w is not None and w[0] == "c" and v is not None and v[0] == "c":
                m = (0xFF if size == 1 else 0xFFFF) << 8 * (o & 3)
                st.stk[o & ~3] = C(w[1] & ~m | v[1] << 8 * (o & 3) & m)
            else:
                st.stk[o & ~3] = None
            return
        if a[0] == "c" and phys(a[1]) in GLOBALS and size == 4:
            st.gm[phys(a[1])] = v
            return
        raise Refuse("stores to an object or to the drawing's state")

    # ------------------------------------------------------------ one instruction
    def step(self, st, op, pc):
        f = getattr(self, "i_" + NAMES[op][3:], None)
        if f is None:
            raise Refuse("%s at %08X" % (NAMES[op][3:], pc))
        f(st, st.r, (op >> 8) & 15, (op >> 4) & 15, op & 15, op, pc)

    def literal(self, a, size, pc):
        v = self.w.w(a) if size == 4 else self.w.h(a)
        if v is None:
            raise Refuse("a literal outside the program at %08X" % pc)
        self.code.update((phys(a), phys(a) + size - 2))
        return v

    def i_nop(self, st, r, n, m, d, op, pc):
        pass

    i_cacheop = i_nop

    def i_mov(self, st, r, n, m, d, op, pc):
        self.set(r, n, r[m], pc)

    def i_mov_imm(self, st, r, n, m, d, op, pc):
        self.set(r, n, C(S.s8(op & 0xFF)), pc)

    def i_add_imm(self, st, r, n, m, d, op, pc):
        self.set(r, n, add(r[n], C(S.s8(op & 0xFF))), pc)

    def i_mova(self, st, r, n, m, d, op, pc):
        r[0] = C((pc & ~3) + 4 + (op & 0xFF) * 4)

    def i_movl_pc(self, st, r, n, m, d, op, pc):
        self.set(r, n, C(self.literal((pc & ~3) + 4 + (op & 0xFF) * 4, 4, pc)), pc)

    def i_movw_pc(self, st, r, n, m, d, op, pc):
        self.set(r, n, C(UN["extsw"](self.literal(pc + 4 + (op & 0xFF) * 2, 2, pc))), pc)

    @staticmethod
    def set(r, n, v, pc):
        if n == 15 and (v is None or v[0] != "sp"):
            raise Refuse("the stack pointer is lost at %08X" % pc)
        r[n] = v

    # loads
    def i_movl_ld(self, st, r, n, m, d, op, pc):
        self.set(r, n, self.ld(st, 4, r[m]), pc)

    def i_movw_ld(self, st, r, n, m, d, op, pc):
        self.set(r, n, self.ld(st, -2, r[m]), pc)

    def i_movb_ld(self, st, r, n, m, d, op, pc):
        self.set(r, n, self.ld(st, -1, r[m]), pc)

    def i_movl_displd(self, st, r, n, m, d, op, pc):
        self.set(r, n, self.ld(st, 4, add(r[m], C(d * 4))), pc)

    def i_movl_r0ld(self, st, r, n, m, d, op, pc):
        self.set(r, n, self.ld(st, 4, add(r[m], r[0])), pc)

    def i_movw_r0ld(self, st, r, n, m, d, op, pc):
        self.set(r, n, self.ld(st, -2, add(r[m], r[0])), pc)

    def i_movb_r0ld(self, st, r, n, m, d, op, pc):
        self.set(r, n, self.ld(st, -1, add(r[m], r[0])), pc)

    def i_movw_r0disp_ld(self, st, r, n, m, d, op, pc):
        r[0] = self.ld(st, -2, add(r[m], C(d * 2)))

    def i_movb_r0disp_ld(self, st, r, n, m, d, op, pc):
        r[0] = self.ld(st, -1, add(r[m], C(d)))

    def load_inc(self, st, r, n, m, size, pc):
        v = self.ld(st, size, r[m])
        if n != m:
            self.set(r, m, add(r[m], C(abs(size))), pc)
        self.set(r, n, v, pc)

    def i_movl_inc(self, st, r, n, m, d, op, pc):
        self.load_inc(st, r, n, m, 4, pc)

    def i_movw_inc(self, st, r, n, m, d, op, pc):
        self.load_inc(st, r, n, m, -2, pc)

    def i_movb_inc(self, st, r, n, m, d, op, pc):
        self.load_inc(st, r, n, m, -1, pc)

    def i_movl_gbrld(self, st, r, n, m, d, op, pc):
        r[0] = self.ld(st, 4, add(r[GBR], C((op & 0xFF) * 4)))

    def i_movw_gbrld(self, st, r, n, m, d, op, pc):
        r[0] = self.ld(st, -2, add(r[GBR], C((op & 0xFF) * 2)))

    def i_movb_gbrld(self, st, r, n, m, d, op, pc):
        r[0] = self.ld(st, -1, add(r[GBR], C(op & 0xFF)))

    # stores
    def i_movl_st(self, st, r, n, m, d, op, pc):
        self.store(st, 4, r[n], r[m], pc)

    def i_movw_st(self, st, r, n, m, d, op, pc):
        self.store(st, 2, r[n], r[m], pc)

    def i_movb_st(self, st, r, n, m, d, op, pc):
        self.store(st, 1, r[n], r[m], pc)

    def i_movl_dispst(self, st, r, n, m, d, op, pc):
        self.store(st, 4, add(r[n], C(d * 4)), r[m], pc)

    def i_movl_r0st(self, st, r, n, m, d, op, pc):
        self.store(st, 4, add(r[n], r[0]), r[m], pc)

    def i_movw_r0st(self, st, r, n, m, d, op, pc):
        self.store(st, 2, add(r[n], r[0]), r[m], pc)

    def i_movb_r0st(self, st, r, n, m, d, op, pc):
        self.store(st, 1, add(r[n], r[0]), r[m], pc)

    def i_movw_r0disp_st(self, st, r, n, m, d, op, pc):
        self.store(st, 2, add(r[m], C(d * 2)), r[0], pc)

    def i_movb_r0disp_st(self, st, r, n, m, d, op, pc):
        self.store(st, 1, add(r[m], C(d)), r[0], pc)

    def store_dec(self, st, r, n, v, size, pc):
        a = add(r[n], C(-size))
        self.store(st, size, a, v, pc)
        self.set(r, n, a, pc)

    def i_movl_dec(self, st, r, n, m, d, op, pc):
        self.store_dec(st, r, n, r[m], 4, pc)

    def i_movw_dec(self, st, r, n, m, d, op, pc):
        self.store_dec(st, r, n, r[m], 2, pc)

    def i_movb_dec(self, st, r, n, m, d, op, pc):
        self.store_dec(st, r, n, r[m], 1, pc)

    def i_movl_gbrst(self, st, r, n, m, d, op, pc):
        self.store(st, 4, add(r[GBR], C((op & 0xFF) * 4)), r[0], pc)

    def i_movw_gbrst(self, st, r, n, m, d, op, pc):
        self.store(st, 2, add(r[GBR], C((op & 0xFF) * 2)), r[0], pc)

    def i_movb_gbrst(self, st, r, n, m, d, op, pc):
        self.store(st, 1, add(r[GBR], C(op & 0xFF)), r[0], pc)

    def i_movca(self, st, r, n, m, d, op, pc):
        self.store(st, 4, r[n], r[0], pc)

    # arithmetic
    def i_add(self, st, r, n, m, d, op, pc):
        self.set(r, n, add(r[n], r[m]), pc)

    def i_sub(self, st, r, n, m, d, op, pc):
        self.set(r, n, sub(r[n], r[m]), pc)

    def i_xor(self, st, r, n, m, d, op, pc):
        self.set(r, n, C(0) if n == m else bi("xor", r[n], r[m]), pc)

    def i_and_imm(self, st, r, n, m, d, op, pc):
        r[0] = bi("and", r[0], C(op & 0xFF))

    def i_or_imm(self, st, r, n, m, d, op, pc):
        r[0] = bi("or", r[0], C(op & 0xFF))

    def i_xor_imm(self, st, r, n, m, d, op, pc):
        r[0] = bi("xor", r[0], C(op & 0xFF))

    def _two(name):  # noqa: N805
        return lambda self, st, r, n, m, d, op, pc: self.set(r, n, bi(name, r[n], r[m]), pc)

    def _one(name):  # noqa: N805
        return lambda self, st, r, n, m, d, op, pc: self.set(r, n, un(name, r[m]), pc)

    def _own(name):  # noqa: N805
        return lambda self, st, r, n, m, d, op, pc: self.set(r, n, un(name, r[n]), pc)

    i_and, i_or = _two("and"), _two("or")
    i_neg, i_not, i_extub, i_extuw = _one("neg"), _one("not"), _one("extub"), _one("extuw")
    i_extsb, i_extsw = _one("extsb"), _one("extsw")
    i_shll2, i_shll8, i_shll16 = _own("shl2"), _own("shl8"), _own("shl16")
    i_shlr2, i_shlr8, i_shlr16 = _own("shr2"), _own("shr8"), _own("shr16")

    def shift1(self, st, r, n, name, out, pc):
        v = r[n]
        st.T = bool(v[1] >> out & 1) if v is not None and v[0] == "c" else None
        self.set(r, n, un(name, v), pc)

    def i_shll(self, st, r, n, m, d, op, pc):
        self.shift1(st, r, n, "shl1", 31, pc)

    i_shal = i_shll

    def i_shlr(self, st, r, n, m, d, op, pc):
        self.shift1(st, r, n, "shr1", 0, pc)

    def i_shar(self, st, r, n, m, d, op, pc):
        self.shift1(st, r, n, "sar1", 0, pc)

    def lose(self, st, r, n, m, d, op, pc):
        """an instruction that is not followed: it changes r[n], and T"""
        self.set(r, n, None, pc)
        st.T = None

    i_rotl = i_rotr = i_rotcl = i_rotcr = i_div1 = i_addc = i_subc = i_addv = i_subv = i_negc = lose

    def lose_rn(self, st, r, n, m, d, op, pc):
        self.set(r, n, None, pc)

    i_swapb = i_swapw = i_xtrct = i_shad = i_shld = lose_rn

    def i_movt(self, st, r, n, m, d, op, pc):
        T = self.truth(st.T)
        self.set(r, n, None if T is None else C(int(T)), pc)

    def i_dt(self, st, r, n, m, d, op, pc):
        self.set(r, n, add(r[n], C(-1)), pc)
        st.T = r[n][1] == 0 if r[n] is not None and r[n][0] == "c" else None

    def lose_T(self, st, r, n, m, d, op, pc):
        st.T = None

    i_div0u = i_div0s = i_cmpstr = lose_T

    def i_clrt(self, st, r, n, m, d, op, pc):
        st.T = False

    def i_sett(self, st, r, n, m, d, op, pc):
        st.T = True

    def i_mull(self, st, r, n, m, d, op, pc):
        r[MACL] = bi("mul", r[n], r[m])

    def i_muluw(self, st, r, n, m, d, op, pc):
        r[MACL] = bi("muluw", r[n], r[m])

    def i_mulsw(self, st, r, n, m, d, op, pc):
        r[MACL] = bi("mulsw", r[n], r[m])

    def i_dmulu(self, st, r, n, m, d, op, pc):
        r[MACL] = r[MACH] = None

    i_dmuls = i_dmulu

    def i_clrmac(self, st, r, n, m, d, op, pc):
        r[MACL] = r[MACH] = C(0)

    # compares: T becomes a condition when a value decides it
    @staticmethod
    def compare(st, kind, a, b, f):
        if a is None or b is None:
            st.T = None
        elif a[0] == b[0] and a[0] in ("c", "sp", "mx"):
            st.T = f(a[1], b[1])
        elif special(a, b):
            st.T = None
        else:
            st.T = (kind, a, b)

    def i_cmpeq(self, st, r, n, m, d, op, pc):
        a, b = r[n], r[m]
        if a is not None and a == b:
            st.T = True
            return
        if a is not None and a[0] == "c":
            a, b = b, a
        self.compare(st, "==", a, b, lambda x, y: x == y)

    def i_cmpeq_imm(self, st, r, n, m, d, op, pc):
        self.compare(st, "==", r[0], C(S.s8(op & 0xFF)), lambda x, y: x == y)

    def i_cmphs(self, st, r, n, m, d, op, pc):
        self.compare(st, "u>=", r[n], r[m], lambda a, b: a >= b)

    def i_cmpge(self, st, r, n, m, d, op, pc):
        self.compare(st, ">=", r[n], r[m], lambda a, b: s32(a) >= s32(b))

    def i_cmphi(self, st, r, n, m, d, op, pc):
        self.compare(st, "u>", r[n], r[m], lambda a, b: a > b)

    def i_cmpgt(self, st, r, n, m, d, op, pc):
        self.compare(st, ">", r[n], r[m], lambda a, b: s32(a) > s32(b))

    def i_cmppz(self, st, r, n, m, d, op, pc):
        self.compare(st, ">=", r[n], C(0), lambda a, b: s32(a) >= s32(b))

    def i_cmppl(self, st, r, n, m, d, op, pc):
        self.compare(st, ">", r[n], C(0), lambda a, b: s32(a) > s32(b))

    def test(self, st, a, b):
        if a is not None and a == b:
            v = a if not special(a) else C(1)       # neither stack pointer is ever 0
        else:
            v = bi("and", a, b)
        if v is None:
            st.T = None
        elif v[0] == "c":
            st.T = v[1] == 0
        elif v[0] == "ld" and v[1] == 4 and v[2][0] == "c" and phys(v[2][1]) == STEP:
            st.T = False                            # the piece runs only while the step word is not 0
        else:
            st.T = ("==", v, C(0))

    def i_tst(self, st, r, n, m, d, op, pc):
        self.test(st, r[n], r[m])

    def i_tst_imm(self, st, r, n, m, d, op, pc):
        self.test(st, r[0], C(op & 0xFF))

    # system registers
    def _from(i):  # noqa: N805
        return lambda self, st, r, n, m, d, op, pc: self.set(r, n, r[i], pc)

    def _to(i):  # noqa: N805
        def g(self, st, r, n, m, d, op, pc):
            r[i] = r[n]
        return g

    def _push(i):  # noqa: N805
        return lambda self, st, r, n, m, d, op, pc: self.store_dec(st, r, n, r[i], 4, pc)

    def _pop(i):  # noqa: N805
        def g(self, st, r, n, m, d, op, pc):
            r[i] = self.ld(st, 4, r[n])
            self.set(r, n, add(r[n], C(4)), pc)
        return g

    i_sts_pr, i_sts_macl, i_sts_mach, i_sts_fpul, i_stc_gbr = _from(PR), _from(MACL), _from(MACH), _from(FPUL), _from(GBR)
    i_lds_pr, i_lds_macl, i_lds_mach, i_lds_fpul = _to(PR), _to(MACL), _to(MACH), _to(FPUL)
    i_stsl_pr, i_stsl_macl, i_stsl_mach, i_stsl_fpul = _push(PR), _push(MACL), _push(MACH), _push(FPUL)
    i_ldsl_pr, i_ldsl_macl, i_ldsl_mach, i_ldsl_fpul = _pop(PR), _pop(MACL), _pop(MACH), _pop(FPUL)

    # floating point, single precision (hidden.c leaves a piece out only in the mode PR = SZ = 0)
    def i_fschg(self, st, r, n, m, d, op, pc):
        st.sz ^= 1

    def i_fldi0(self, st, r, n, m, d, op, pc):
        r[16 + n] = C(0)

    def i_fldi1(self, st, r, n, m, d, op, pc):
        r[16 + n] = C(0x3F800000)

    def i_flds(self, st, r, n, m, d, op, pc):
        r[FPUL] = r[16 + n]

    def i_fsts(self, st, r, n, m, d, op, pc):
        r[16 + n] = r[FPUL]

    def _fop(name):  # noqa: N805
        def g(self, st, r, n, m, d, op, pc):
            r[16 + n] = fun(name, r[16 + n], r[16 + m])
        return g

    i_fadd, i_fsub, i_fmul, i_fdiv = _fop("fadd"), _fop("fsub"), _fop("fmul"), _fop("fdiv")

    def i_fneg(self, st, r, n, m, d, op, pc):
        r[16 + n] = un("fneg", r[16 + n])

    def i_fabs(self, st, r, n, m, d, op, pc):
        r[16 + n] = un("fabs", r[16 + n])

    def i_float(self, st, r, n, m, d, op, pc):
        r[16 + n] = fun("float", r[FPUL])

    def i_ftrc(self, st, r, n, m, d, op, pc):
        r[FPUL] = fun("ftrc", r[16 + n])

    def lose_fr(self, st, r, n, m, d, op, pc):
        r[16 + n] = None

    i_fsqrt = i_fsrra = i_fmac = lose_fr

    @staticmethod
    def fcompare(st, kind, a, b):
        st.T = None if a is None or b is None or special(a, b) else (kind, a, b)

    def i_fcmpeq(self, st, r, n, m, d, op, pc):
        self.fcompare(st, "f==", r[16 + n], r[16 + m])

    def i_fcmpgt(self, st, r, n, m, d, op, pc):
        self.fcompare(st, "f>", r[16 + n], r[16 + m])

    def i_fipr(self, st, r, n, m, d, op, pc):
        r[16 + (n & 12) + 3] = None

    def i_ftrv(self, st, r, n, m, d, op, pc):
        i = 16 + (n & 12)
        r[i:i + 4] = [None] * 4

    def i_fsca(self, st, r, n, m, d, op, pc):
        i = 16 + (n & 14)
        r[i:i + 2] = [None] * 2

    def i_fmov(self, st, r, n, m, d, op, pc):
        if not st.sz:
            r[16 + n] = r[16 + m]
        elif not n & 1:                             # to a pair of this bank (an odd number: of the other, XMTRX's)
            r[16 + n:18 + n] = [None] * 2 if m & 1 else r[16 + m:18 + m]

    def fload(self, st, r, n, a):
        v = self.ld(st, 4, a)
        if not st.sz:
            r[16 + n] = v
        elif not n & 1:
            r[16 + n:18 + n] = [None] * 2

    def fstore(self, st, r, m, a, pc):
        if not st.sz:
            self.store(st, 4, a, r[16 + m], pc)
        else:
            self.store(st, 4, a, None, pc)
            self.store(st, 4, add(a, C(4)), None, pc)

    def i_fmov_ld(self, st, r, n, m, d, op, pc):
        self.fload(st, r, n, r[m])

    def i_fmov_inc(self, st, r, n, m, d, op, pc):
        self.fload(st, r, n, r[m])
        self.set(r, m, add(r[m], C(8 if st.sz else 4)), pc)

    def i_fmov_r0ld(self, st, r, n, m, d, op, pc):
        self.fload(st, r, n, add(r[0], r[m]))

    def i_fmov_st(self, st, r, n, m, d, op, pc):
        self.fstore(st, r, m, r[n], pc)

    def i_fmov_dec(self, st, r, n, m, d, op, pc):
        a = add(r[n], C(-8 if st.sz else -4))
        self.fstore(st, r, m, a, pc)
        self.set(r, n, a, pc)

    def i_fmov_r0st(self, st, r, n, m, d, op, pc):
        self.fstore(st, r, m, add(r[0], r[n]), pc)


# ---------------------------------------------------------------- a place: its registers and its cases
def literals_before(images, ret, reg, reach=0x1000):
    """the routine address that the code before ret loaded last into reg, by its place in the code; None"""
    for a in range(ret - 4, ret - reach, -2):
        op = images.h(a)
        if op is None:
            return None
        if op >> 12 == 0xD and (op >> 8) & 15 == reg:
            v = images.w((a & ~3) + 4 + (op & 0xFF) * 4)
            if v is not None and not v & 1 and images.h(v) is not None:
                return v
    return None


def read_place(images, ret, assume):
    """(Reader, state, go) of the piece at ret under the assumptions. A Refuse carries its Reader in .reader."""
    pre = {}
    while True:
        rd = Reader(images, assume, pre)
        try:
            end, go = rd.piece(ret)
        except Refuse as x:
            x.reader = rd
            raise
        except NeedReg as x:
            v = literals_before(images, ret, x.args[0])
            if v is None:
                raise Refuse("calls through a register that is not known")
            pre = dict(pre)
            pre[x.args[0]] = v                      # only a guess: hidden.c compares the register before it uses the row
            continue
        for v in end.stk.values():
            if v is None:
                x = Refuse("an unknown stack word")
                x.reader = rd
                raise x
        if any(end.r[i] is None for i in list(range(8, 15)) + list(range(28, 32)) + [PR, MACH, MACL, GBR]) or \
                any(v is None for v in end.gm.values()):
            x = Refuse("an unknown register")
            x.reader = rd
            raise x
        return rd, end, go


# reasons that go away when a condition is known
_SPLIT = ("two paths", "draws a tree that is not known", "an unknown word", "an unknown stack", "an unknown register",
          "calls an address")


def read_cases(images, ret, depth=4, budget=250):
    """The piece at ret as a list of cases [(assumptions in the order they are tested, Reader, state, go)]: one when
    every path agrees, else split by the conditions that its code tests, by as few as possible. Or Refuse."""
    left = [budget]
    known = {}

    def read(assume):
        k = tuple(assume.items())
        if k not in known:
            left[0] -= 1
            if left[0] < 0:
                raise Refuse("too many cases")
            try:
                known[k] = read_place(images, ret, assume)
            except Refuse as x:
                known[k] = x
        if isinstance(known[k], Refuse):
            raise known[k]
        return known[k]

    def solve(assume, depth):
        try:
            return [(assume,) + read(assume)]
        except Refuse as x:
            if depth == 0 or not str(x).startswith(_SPLIT) or getattr(x, "reader", None) is None:
                raise
            first, conds = x, x.reader.conds
        for c in sorted(conds, key=conds.get)[:8]:
            try:
                return [y for v in (True, False) for y in solve({**assume, c: v}, depth - 1)]
            except Refuse as x:
                if left[0] < 0:
                    raise x
        raise first

    for d in range(depth + 1):
        try:
            return solve({}, d)
        except Refuse as x:
            if d == depth or left[0] < 0:
                raise known.get((), x) if isinstance(known.get(()), Refuse) else x


def pushes(im):
    """The return addresses of every call of the push in an image, found from the literals that hold its address:
    each is followed forward as far as a register holds it."""
    H = struct.unpack("<%dH" % im.n, im.data[:im.n * 2])
    out = set()

    def step(op, regs):
        n, m = (op >> 8) & 15, (op >> 4) & 15
        if NAMES[op] == "op_mov":
            return regs | {n} if m in regs else regs - {n}
        wr = S.REGUSE[op][1]
        return frozenset(q for q in regs if not wr >> q & 1)

    for i, op in enumerate(H):
        if op >> 12 != 0xD:
            continue
        v = im.w(((im.base + 2 * i) & ~3) + 4 + (op & 0xFF) * 4)
        if v is None or phys(v) != PUSH or v >> 24 not in (0x8C, 0x0C, 0xAC):
            continue
        seen = set()
        work = [(i + 1, frozenset([(op >> 8) & 15]))]
        while work:
            j, regs = work.pop()
            while regs and 0 <= j < im.n - 1 and (j, regs) not in seen:
                seen.add((j, regs))
                o = H[j]
                k = KIND[o]
                if k == S.K_BAD:
                    break
                if k == S.K_NORM:
                    regs = step(o, regs)
                    j += 1
                    continue
                if k in (S.K_BT, S.K_BF):
                    work.append((j + 2 + S.s8(o & 0xFF), regs))
                    j += 1
                    continue
                if k not in (S.K_BTS, S.K_BFS, S.K_BRA, S.K_JSR, S.K_BSR, S.K_BSRF):
                    break
                call = k == S.K_JSR and (o >> 8) & 15 in regs
                regs = step(H[j + 1], regs)
                if k == S.K_BRA:
                    j += 2 + S.s12(o & 0xFFF)
                    continue
                if k in (S.K_BTS, S.K_BFS):
                    work.append((j + 2 + S.s8(o & 0xFF), regs))
                else:
                    regs = frozenset(q for q in regs if q >= 8)
                    if call:
                        out.add(im.base + 2 * (j + 2))
                j += 2
    return out
