#!/usr/bin/env python3
"""Whole functions: routines of the game translated in one piece (source/core/whole.h).

usage: sh4recomp.py --whole LIST --out source/recomp_fast [--image postpal-main-ram.bin] [--natives FILE] [--check]

Adds files to a finished fast set and changes none of it:
  recomp_whole_NN.c        the functions and their rows
  recomp_whole.c           the tables of whole.h
  recomp_whole_marks.h     which direct links and return addresses go through them (recomp.h WHOLE_LINK, WHOLE_PUSH)
A file whose text stays the same is not written again. The block files that name a marked address are touched: make knows no
header that was not there before.
LIST: tools/recomp/whole_functions.txt; --natives: tools/recomp/whole_natives.txt. --image: the game's memory after the start
(default: the one in SA_CONTENT, tools/local.env). --check does all of it and writes nothing.

How a function is made. Its instructions are followed from the entry (Function.decode); the values that do not depend on the
run are worked out: constants with the literals of the code, and how far r15 is from its place at the entry (consts, stack).
The game's routines give r8 to r14 back as they got them, but nothing here rests on that: a constant that stood in one of them
over a call is a guess, and the call that needs it tests it first; when it is wrong the blocks go on there. A
register is a C local. It is loaded at the last place that every use lies behind and that is in no loop (place), written into
the CPU struct before a call and before every way out when the struct has not got it (flow: dirty), and loaded again after a
call when it is still used (flow: live). A call to a whole function that is known not to touch a register, or to a native that
keeps it (whole_natives.txt), leaves it in its local (whole.h, the one exception). What a function rests on is hashed: its
instructions, its literals, its jump tables, and those of the functions it calls directly.

A function is refused with a sentence, never translated with a guess: an instruction without a template (sh4gen_v2.py), a
sync point inside, FPSCR written or SZ = 1 at a call, a stack pointer that is not at one distance from the entry's."""
import collections
import glob
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
STAMP = {"SH4GEN_ABI": "515", "SH4GEN_LINKS": "1", "SH4GEN_CLINKS": "1", "SH4GEN_RLINKS": "1"}
FUNC_ABI = "514"                # recomp_func.h, for idle_back_fast
ROOM = 8192                     # whole.h WHOLE_ROOM
FILE_CHARS = 160000             # functions that call each other stay in one file, which ends about here

# the registers as bits: r0 to r15, T, fr0 to fr15
R15, T = 1 << 15, 1 << 16
ALL_R, ALL_F = (1 << 16) - 1, ((1 << 16) - 1) << 17
ALL = (ALL_R | T | ALL_F) & ~R15


def fr(k):
    return 1 << (17 + k)


def bits(m):
    while m:
        b = m & -m
        yield b.bit_length() - 1
        m ^= b


def mask(regs):
    return sum(1 << k for k in regs)


class Refused(Exception):
    pass


# ---- the lists -------------------------------------------------------------------------------------------------------

def pc_of(word, where):
    if not re.fullmatch(r"8C[0-9A-F]{6}", word) or int(word, 16) & 1:
        sys.exit("%s: %s is no address of an instruction" % (where, word))
    return int(word, 16)


def read_lines(path):
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            words = line.split("#")[0].split()
            if words:
                yield "%s:%d" % (os.path.basename(path), n), words


def read_list(path):
    """([entry], {where a native begins inside: [where it ends]}, {return address: [the other ones]})"""
    entries, inside, again = [], {}, {}
    for where, w in read_lines(path):
        if w[0] in ("inside", "again"):
            if len(w) < 3:
                sys.exit("%s: %s needs two addresses" % (where, w[0]))
            d = inside if w[0] == "inside" else again
            d.setdefault(pc_of(w[1], where), []).extend(pc_of(x, where) for x in w[2:])
            continue
        if w[0] != "fn" or len(w) != 2 or pc_of(w[1], where) in entries:
            sys.exit("%s: fn ADDRESS, each address once" % where)
        entries.append(pc_of(w[1], where))
    if not entries:
        sys.exit("%s: no function" % path)
    return entries, inside, again


def read_natives(path):
    """{address: (name, the registers of r8 to r14 that it neither reads nor changes)}"""
    natives = {}
    for where, w in read_lines(path):
        if w[0] != "native" or len(w) < 3 or (len(w) > 3 and w[3] != "keeps") or pc_of(w[1], where) in natives:
            sys.exit("%s: native ADDRESS NAME [keeps r8 .. r14], each address once" % where)
        regs = {int(x[1:]) for x in w[4:] if re.fullmatch(r"r(8|9|1[0-4])", x)}
        if len(regs) != len(w[4:]):
            sys.exit("%s: keeps takes r8 to r14, each once" % where)
        natives[pc_of(w[1], where)] = (w[2], regs)
    return natives


# ---- the set that the functions stand beside ---------------------------------------------------------------------------

def check_set(out):
    table = os.path.join(out, "recomp_table.c")
    if not os.path.isfile(table):
        sys.exit("--whole: no %s: make the fast set first (docs/BUILDING.md)" % table)
    with open(table, encoding="utf-8") as f:
        head = f.read(4096)
    for name, value in STAMP.items():
        if not re.search(r"#define %s %s\b" % (name, value), head):
            sys.exit("--whole: %s is not a set with %s %s: whole functions need the fast set with links" % (out, name, value))


def named_in_blocks(out):
    """({address: files that link to it}, {return address: files that push it}), the addresses as the block files spell them"""
    links, pushes = {}, {}
    for path in sorted(glob.glob(os.path.join(out, "recomp_blocks_*.c"))):
        with open(path, encoding="utf-8") as f:
            text = f.read()
        for d, pattern in ((links, r"RECOMP_LINK\(c, \w+, (0x[0-9A-F]{8})u,"), (pushes, r"RECOMP_RPUSH\(c, (0x[0-9A-F]{8})u,")):
            for x in set(re.findall(pattern, text)):
                d.setdefault(int(x, 16), []).append(path)
        for name in ("RECOMP_LINK", "RECOMP_RPUSH"):     # every one was read, or a mark would be missing without a word
            if text.count(name + "(") != len(re.findall(r"%s\(c, (?:\w+, )?0x[0-9A-F]{8}u," % name, text)):
                sys.exit("%s: a %s is spelt in a way that this tool does not read" % (path, name))
    return links, pushes


def marks_text(links, pushes, entries, backs):
    text = "/* Made by tools/recomp/sh4gen_whole.py. Do not edit. */\n"
    text += "".join("#define WHOLE_ENTRY_0x%08Xu 0, 1\n" % p for p in sorted(entries) if p in links)
    text += "".join("#define WHOLE_BACK_0x%08Xu 0, 1\n" % p for p in sorted(backs) if p in pushes)
    return text


def marks_files(links, pushes, text):
    """the block files whose code these marks change"""
    files = set()
    for kind, x in re.findall(r"WHOLE_(ENTRY|BACK)_0x([0-9A-F]{8})u", text):
        files.update((links if kind == "ENTRY" else pushes).get(int(x, 16), ()))
    return files


# ---- the game ------------------------------------------------------------------------------------------------------------

class Game:
    """The game's memory after the start, the recompiler's templates, and where no translation may go."""

    def __init__(self, image):
        import sh4gen_v2
        import sh4recomp
        with open(image, "rb") as f:
            self.ram = f.read()
        if len(self.ram) != 16 << 20:
            sys.exit("%s: not the game's 16 MiB of memory" % image)
        self.v2, self.rc = sh4gen_v2, sh4recomp
        self.table = sh4recomp.load_patterns()
        stops = set(sh4recomp.STEPHASH_ENTRIES)
        for lo, hi, _, _ in sh4gen_v2.parse_sync_def(os.path.join(ROOT, "source", "core", "fast", "fast_sync.def")):
            stops.update(range(lo, hi + 2, 2))
        self.stops = {a & 0xFFFFFF for a in stops}
        irq = sh4recomp.load_irq_handlers_ut()
        self.gen = sh4gen_v2.Gen(self.table, sh4recomp.load_irq_handlers(), sh4gen_v2.load_access(),
                                 untimed=sh4gen_v2.Untimed(self.stops, irq, slices=True))

    def u16(self, a):
        return struct.unpack_from("<H", self.ram, a & 0xFFFFFE)[0]

    def u32(self, a):
        return struct.unpack_from("<I", self.ram, a & 0xFFFFFC)[0]

    def hash(self, lo, n):
        return self.rc.fnv(self.ram[lo & 0xFFFFFF:(lo & 0xFFFFFF) + n])


def main_ram(a):
    return 0x8C000000 | (a & 0xFFFFFF)


def signed(x, n):
    return x - (1 << n) if x >> (n - 1) & 1 else x


def number(x):
    """a value of Function.consts as a number, certain or not; else None"""
    return x if isinstance(x, int) else x[1] if x and x[0] == "n" else None


# r15 as the base of an access: (address, value) forms the templates have. {name: (size, kind)}
STACK_ACCESS = {
    "op_movl_dec": (4, "push"), "op_movw_dec": (2, "push"), "op_movb_dec": (1, "push"), "op_fmov_dec": (4, "pushf"),
    "op_stsl_pr": (4, "pushs"),
    "op_movl_inc": (4, "pop"), "op_movw_inc": (2, "pop"), "op_movb_inc": (1, "pop"), "op_fmov_inc": (4, "popf"),
    "op_ldsl_pr": (4, "pops"),
    "op_movl_st": (4, "st"), "op_movw_st": (2, "st"), "op_movb_st": (1, "st"), "op_fmov_st": (4, "stf"),
    "op_movl_ld": (4, "ld"), "op_movw_ld": (2, "ld"), "op_movb_ld": (1, "ld"), "op_fmov_ld": (4, "ldf"),
    "op_movl_dispst": (4, "dispst"), "op_movl_displd": (4, "displd"),
    "op_movw_r0disp_st": (2, "r0st"), "op_movb_r0disp_st": (1, "r0st"),
    "op_movw_r0disp_ld": (2, "r0ld"), "op_movb_r0disp_ld": (1, "r0ld"),
}
STORES = ("push", "pushf", "pushs", "st", "stf", "dispst", "r0st")


class Part:
    """one instruction in C: code, what it reads (uses) and writes (defs) as register bits, whether it stores"""
    __slots__ = ("a", "op", "name", "code", "uses", "defs", "store", "stack", "check", "group", "setup")


class Node:
    """an instruction with its delay slot; kind: op, cond, bra, switch, call, tail, ret, inside (a native begins there)"""

    def __init__(self, a, op, name):
        self.a, self.op, self.name, self.kind = a, op, name, "op"
        self.slot, self.n, self.succ, self.to, self.guess = None, 1, [], None, None


class Function:
    def __init__(self, game, entry, listed, natives):
        self.g, self.entry, self.listed, self.natives = game, entry, listed, natives
        self.nodes = {}
        self.pieces = set()         # (address, bytes) of the literals and tables it rests on
        self.decode()
        self.stack()
        self.calls()
        self.parts()
        self.loops()

    # ---- the instructions
    def decode(self):
        """follows the code; the targets of a jump table are read from the table once its address is known (consts)"""
        self.tables = {}
        while True:
            self.nodes.clear()
            self.walk()
            self.modes()
            self.consts()
            if not self.new_tables():
                break
        if len(self.nodes) > 2500:
            raise Refused("longer than 2,500 instructions")

    def walk(self):
        g, rc = self.g, self.g.rc
        entries, inside, again = self.listed.entries, self.listed.inside, self.listed.again
        todo = [self.entry]
        while todo:
            a = todo.pop()
            while a not in self.nodes:
                op = g.u16(a)
                nd = self.nodes[a] = Node(a, op, g.table[op])
                if a in inside:
                    nd.kind, nd.n, nd.succ = "inside", 0, list(inside[a])
                    todo += nd.succ
                    break
                if (a & 0xFFFFFF) in g.stops:
                    raise Refused("a sync point at %08X" % a)
                if nd.name in rc.SPECIAL_END:
                    raise Refused("%s at %08X" % (nd.name, a))
                if nd.name in rc.DELAYED:
                    op2 = g.u16(a + 2)
                    nd.n, nd.slot = 2, (a + 2, op2, g.table[op2])
                    if nd.slot[2] in rc.DELAYED or nd.slot[2] in rc.COND or nd.slot[2] in rc.SPECIAL_END or ((a + 2) & 0xFFFFFF) in g.stops:
                        raise Refused("%s in the delay slot at %08X" % (nd.slot[2], a + 2))
                if nd.name in ("op_bt", "op_bf", "op_bts", "op_bfs"):
                    nd.kind, t = "cond", a + 4 + 2 * signed(op & 0xFF, 8)
                    nd.succ = [t, a + 2 * nd.n]
                    todo.append(t)
                    a = nd.succ[1]
                elif nd.name == "op_bra":
                    t = a + 4 + 2 * signed(op & 0xFFF, 12)
                    if t in entries and t != self.entry:
                        nd.kind, nd.to = "tail", t
                    else:
                        nd.kind, nd.succ = "bra", [t]
                        todo.append(t)
                    break
                elif nd.name in ("op_bsr", "op_jsr", "op_bsrf"):
                    nd.kind = "call"
                    if nd.name == "op_bsr":
                        nd.to = a + 4 + 2 * signed(op & 0xFFF, 12)
                    nd.succ = [a + 4] + again.get(a + 4, [])
                    todo += nd.succ[1:]
                    a += 4
                elif nd.name == "op_jmp":
                    nd.kind = "tail"
                    break
                elif nd.name == "op_braf":
                    nd.kind, nd.succ = "switch", self.tables.get(a, [])
                    todo += nd.succ
                    break
                elif nd.name == "op_rts":
                    nd.kind = "ret"
                    break
                else:
                    nd.succ = [a + 2]
                    a += 2

    # ---- FPSCR.SZ along the paths (PR = SZ = 0 at the entry, whole.h whole_may)
    def modes(self):
        at, todo = {self.entry: 0}, [self.entry]
        while todo:
            a = todo.pop()
            nd = self.nodes[a]
            nd.sz = at[a]
            out = nd.sz ^ (nd.name == "op_fschg") ^ (nd.slot is not None and nd.slot[2] == "op_fschg")
            if out and nd.kind in ("call", "ret", "tail", "inside"):
                raise Refused("SZ = 1 at the end of a stretch of code (%08X)" % a)
            for s in nd.succ:
                if s not in at:
                    at[s] = out
                    todo.append(s)
                elif at[s] != out:
                    raise Refused("SZ is 0 on one way to %08X and 1 on another" % s)

    # ---- the values that do not depend on the run. A register's value: a number, ("n", number): it was that before a call,
    #      ("s", distance from r15 at the entry, certain), or ("t", address, size): a word of the table there, sign-extended
    def step(self, nd, v):
        U = 0xFFFFFFFF

        def plus(x, k):
            if isinstance(x, int):
                return (x + k) & U
            return ("s", x[1] + k, x[2]) if x and x[0] == "s" else None
        v = dict(v)
        for a, op, name in ([(nd.a, nd.op, nd.name)] if nd.kind == "op" else []) + ([nd.slot] if nd.slot else []):
            n, m, d = (op >> 8) & 15, (op >> 4) & 15, op & 0xFF
            lit4, lit2 = ((a + 4) & ~3) + d * 4, a + 4 + d * 2
            to, r = n, None
            x, y = v.get(n), v.get(m)
            num = isinstance(y, int)
            access = self.g.v2.GROUP_ACC.get(name)
            if name == "op_mov_imm":
                r = signed(d, 8) & U
            elif name == "op_movl_pc":
                r = self.g.u32(lit4)
            elif name == "op_movw_pc":
                r = signed(self.g.u16(lit2), 16) & U
            elif name == "op_mova":
                to, r = 0, lit4 & U
            elif name == "op_mov":
                r = y
            elif name == "op_add_imm":
                r = plus(x, signed(d, 8))
            elif name == "op_add":
                r = plus(x, signed(y, 32)) if num else plus(y, signed(x, 32)) if isinstance(x, int) else None
            elif name == "op_sub":
                r = plus(x, -signed(y, 32)) if num else None
            elif name in ("op_shll", "op_shll2", "op_shll8", "op_shll16"):
                k = {"op_shll": 1, "op_shll2": 2, "op_shll8": 8, "op_shll16": 16}[name]
                r = (x << k) & U if isinstance(x, int) else None
            elif name in ("op_extub", "op_extuw", "op_extsb", "op_extsw", "op_neg", "op_not"):
                r = {"op_extub": lambda q: q & 0xFF, "op_extuw": lambda q: q & 0xFFFF, "op_extsb": lambda q: signed(q & 0xFF, 8) & U,
                     "op_extsw": lambda q: signed(q & 0xFFFF, 16) & U, "op_neg": lambda q: -q & U, "op_not": lambda q: ~q & U}[name](y) if num else None
            elif name == "op_movw_r0ld" and isinstance(v.get(0), int) != num:
                r = ("t", v[0] if isinstance(v.get(0), int) else y, 2)
            elif access and access[1] in ("pre", "post"):
                size = access[2] * (2 if nd.sz and name.startswith("op_fmov") else 1)
                to = n if access[0] == "n" else m
                r = plus(v.get(to), -size if access[1] == "pre" else size)
                for k in bits(self.effect(a, op, name, nd.sz)[1] & (ALL_R | R15)):
                    v.pop(k, None)
                if n == m and access[1] == "post" and not name.startswith("op_fmov"):
                    r = None        # mov.l @r1+,r1: the loaded value
            else:
                for k in bits(self.effect(a, op, name, nd.sz)[1] & (ALL_R | R15)):
                    v.pop(k, None)
                continue
            if r is None:
                v.pop(to, None)
            else:
                v[to] = r
        return v

    def consts(self):
        at, todo, left = {self.entry: {15: ("s", 0, 1)}}, [self.entry], 200000
        while todo:
            a = todo.pop()
            nd = self.nodes[a]
            nd.known, v = at[a], self.step(nd, at[a])
            if nd.kind in ("call", "inside"):
                v = self.behind(nd, v)
            nd.known_out = v
            for s in nd.succ:
                if s not in at:
                    at[s] = dict(v)
                    todo.append(s)
                    continue
                both = {}
                for k, q in at[s].items():
                    y = v.get(k)
                    if y == q:
                        both[k] = q
                    elif isinstance(y, tuple) and isinstance(q, tuple) and y[0] == q[0] == "s" and y[1] == q[1]:
                        both[k] = ("s", q[1], 0)
                    elif number(q) is not None and number(y) == number(q):
                        both[k] = ("n", number(q))
                if both != at[s]:
                    at[s] = both
                    todo.append(s)
            left -= 1
            if not left:
                raise Refused("its constants do not settle")

    def behind(self, nd, v):
        """The values behind a call: r8 to r14 are what they were, certainly so for the ones that a native keeps."""
        kept, out = self.kept(nd), {}
        for k, x in v.items():
            if k > 7 and isinstance(x, tuple) and x[0] == "s":
                out[k] = ("s", x[1], int(k == 15 or k in kept and x[2]))
            elif k > 7 and number(x) is not None:
                out[k] = x if k in kept else ("n", number(x))
        return out

    def target(self, nd):
        """(where a call or a jump at the end goes, the guess to test before it), a constant address, or None: only the run knows"""
        if nd.to is not None or nd.name == "op_bsrf":
            return nd.to, None
        q = nd.known.get((nd.op >> 8) & 15)
        x = number(q)
        if x is None or x >> 24 not in (0x8C, 0x0C):
            return None, None
        return main_ram(x), None if isinstance(q, int) else x

    def kept(self, nd):
        """the registers that stay in their locals over a call because it goes to a native that neither reads nor changes them"""
        if nd.kind != "call" or len(nd.succ) > 1:
            return ()
        to = self.target(nd)[0]
        return self.natives[to][1] if to in self.natives else ()

    def new_tables(self):
        """the targets of the jump tables, from the tables: a table ends where its first target begins"""
        new = 0
        for a, nd in self.nodes.items():
            if nd.kind != "switch" or a in self.tables:
                continue
            q = nd.known.get((nd.op >> 8) & 15)
            if not isinstance(q, tuple) or q[0] != "t":
                raise Refused("the jump at %08X goes through no table that this tool reads" % a)
            base, i, targets = q[1], 0, []
            while base + 2 * i < min(targets + [base + 1024]):
                targets.append(a + 4 + signed(self.g.u16(base + 2 * i), 16))
                i += 1
            if not all(self.entry - 0x4000 < t < self.entry + 0x4000 and not t & 1 for t in targets):
                raise Refused("the table at %08X has a strange target" % base)
            self.tables[a] = sorted(set(targets))
            self.pieces.add((base, 2 * i))
            new += 1
        return new

    # ---- r15: at one distance from the entry's at every instruction, back at the entry's at the end
    def stack(self):
        for a, nd in self.nodes.items():
            x, y = nd.known.get(15), nd.known_out.get(15)
            if not isinstance(x, tuple) or x[0] != "s" or not isinstance(y, tuple) or y[0] != "s":
                raise Refused("r15 is at no constant distance from the entry's at %08X" % a)
            nd.sp, nd.sp_out = x[1], y[1]
            if nd.sp > 0 or nd.sp_out > 0:
                raise Refused("takes its caller's words off the stack at %08X" % a)
            if nd.kind in ("ret", "tail") and nd.sp_out:
                raise Refused("r15 is not back at the end (%08X)" % a)

    def calls(self):
        """where the calls and the jumps at the end go"""
        for nd in self.nodes.values():
            if nd.kind in ("call", "tail"):
                nd.to, nd.guess = self.target(nd)

    # ---- the instructions in C
    def template(self, a, op, name, sz):
        """(code, uses, defs, store), r15 like any other register"""
        gen, n, m = self.g.gen, (op >> 8) & 15, (op >> 4) & 15
        if name == "op_fschg":
            return "c->fpscr ^= FPSCR_SZ;", 0, 0, False
        if sz and name.startswith("op_fmov"):
            return self.pair(op, name)
        if name in self.g.v2.FPU_STATE:
            q = gen.ftmpl(name, op)
            if q is not None:
                code, u, w, fu, fw, t_w, store = q
                return code, mask(u) | sum(fr(k) for k in fu), mask(w) | sum(fr(k) for k in fw) | (T if t_w else 0), store
        else:
            q = gen.tmpl(name, op, a)
            if q is not None:
                code, u, w, t_r, t_w, store = q
                if name == "op_movl_pc":
                    code = "r%d = 0x%08Xu;" % (n, self.g.u32(((a + 4) & ~3) + (op & 0xFF) * 4))
                elif name == "op_movw_pc":
                    code = "r%d = 0x%08Xu;" % (n, signed(self.g.u16(a + 4 + (op & 0xFF) * 2), 16) & 0xFFFFFFFF)
                return code, mask(u) | (T if t_r else 0), mask(w) | (T if t_w else 0), store
        raise Refused("no template for %s at %08X" % (name, a))

    @staticmethod
    def pair(op, name):
        """fmov with SZ = 1: two words, DRn or XDn"""
        n, m = (op >> 8) & 15, (op >> 4) & 15

        def words(r):
            return [("c->xf[%d]" if r & 1 else "f%d") % ((r & 14) + i) for i in (0, 1)]

        def get(w):
            return "f2u(%s)" % w if w[0] == "f" else w

        def put(w, v):
            return "%s = %s;" % (w, "u2f(%s)" % v if w[0] == "f" else v)

        def regs(ws):
            return sum(fr(int(w[1:])) for w in ws if w[0] == "f")
        d, s = words(n), words(m)
        form = name[8:]
        if form == "":
            return "{ const u32 v0 = %s, v1 = %s; %s %s }" % (get(s[0]), get(s[1]), put(d[0], "v0"), put(d[1], "v1")), regs(s), regs(d), False
        if form in ("ld", "inc", "r0ld"):
            code = "{ const u32 a = r%d%s, v0 = mem_read32(a), v1 = mem_read32(a + 4u); %s%s %s }" % (
                m, " + r0" if form == "r0ld" else "", "r%d += 8; " % m if form == "inc" else "", put(d[0], "v0"), put(d[1], "v1"))
            return code, (1 << m) | (form == "r0ld"), regs(d) | (1 << m if form == "inc" else 0), False
        a = {"st": "r%d" % n, "dec": "r%d - 8u" % n, "r0st": "r%d + r0" % n}[form]
        code = "{ const u32 a = %s; mem_write32(a, %s); mem_write32(a + 4u, %s);%s }" % (
            a, get(s[0]), get(s[1]), " r%d = a;" % n if form == "dec" else "")
        return code, (1 << n) | (form == "r0st") | regs(s), 1 << n if form == "dec" else 0, True

    def effect(self, a, op, name, sz):
        return self.template(a, op, name, sz)[1:3]

    @staticmethod
    def on_stack(op, name, sz, o):
        """an instruction that r15 is the address of, r15 at the distance o: through sph; else None"""
        n, m, d = (op >> 8) & 15, (op >> 4) & 15, op & 15
        size, kind = STACK_ACCESS.get(name, (0, ""))
        base = n if kind in ("push", "pushf", "pushs", "pops", "st", "stf", "dispst") else m
        if not size or base != 15 or (sz and name.startswith("op_fmov")):
            return None
        at = o + {"push": -size, "pushf": -size, "pushs": -size, "dispst": 4 * d, "displd": 4 * d, "r0st": size * d, "r0ld": size * d}.get(kind, 0)
        word = {4: "S32(%d)", 2: "S16(%d)", 1: "S8(%d)"}[size] % at
        if kind in STORES:
            reg = 0 if kind == "r0st" else m
            v = "c->pr" if kind == "pushs" else "f2u(f%d)" % m if kind in ("pushf", "stf") else "SP(%d)" % o if reg == 15 else "r%d" % reg
            return "%s = %s%s;" % (word, {4: "", 2: "(u16)", 1: "(u8)"}[size], v)
        if kind == "pops":
            return "c->pr = %s;" % word
        if kind in ("popf", "ldf"):
            return "f%d = u2f(%s);" % (n, word)
        return "r%d = %s%s;" % (0 if kind == "r0ld" else n, {4: "", 2: "(u32)(s32)(s16)", 1: "(u32)(s32)(s8)"}[size], word)

    def parts(self):
        """every node's instructions, in the order they run (a delay slot runs after its branch has read T, PR and the target)"""
        for nd in self.nodes.values():
            nd.parts = []
            uses = T if nd.kind == "cond" else 0
            defs = 0
            if nd.kind in ("call", "tail", "switch") and (nd.to is None or nd.guess is not None) and nd.name != "op_bra":
                uses |= 1 << ((nd.op >> 8) & 15)
            for a, op, name in ([(nd.a, nd.op, nd.name)] if nd.kind == "op" else []) + ([nd.slot] if nd.slot else []):
                p = Part()
                p.a, p.op, p.name, p.check = a, op, name, None
                code, p.uses, p.defs, p.store = self.template(a, op, name, nd.sz)
                n, m = (op >> 8) & 15, (op >> 4) & 15
                direct = self.on_stack(op, name, nd.sz, nd.sp)
                p.stack = direct is not None
                if direct is not None:
                    code = direct
                elif p.defs & R15:
                    if name in ("op_add_imm", "op_add", "op_sub"):
                        code = ""
                    elif name == "op_mov":      # back from a frame pointer: certain, or tested before the instruction
                        code = ""
                        if not nd.known.get(m, (0, 0, 0))[2]:
                            p.check = m
                    else:
                        raise Refused("%s changes r15 at %08X" % (name, a))
                    p.stack = True
                if p.stack and p.defs & R15 and name.startswith("op_mov") and n == 15 and not name.endswith(("dec", "op_mov")):
                    raise Refused("a load into r15 at %08X" % a)
                if nd.slot and a == nd.slot[0] and name in ("op_ldsl_pr", "op_lds_pr") and nd.kind in ("call", "ret"):
                    raise Refused("PR is written in the delay slot at %08X" % a)
                p.code = re.sub(r"\br15\b", "SP(%d)" % nd.sp, code)
                nd.parts.append(p)
                uses |= p.uses & ~defs
                defs |= p.defs
            nd.uses, nd.defs = uses & ALL, defs & ALL
            nd.store = any(p.store for p in nd.parts)
        for nd in self.nodes.values():        # what it rests on: the instructions and their literals
            self.pieces.add((nd.a, 2 * max(nd.n, 1)))
            for a, op, name in [(nd.a, nd.op, nd.name)] + ([nd.slot] if nd.slot else []):
                if name == "op_movl_pc":
                    self.pieces.add((((a + 4) & ~3) + (op & 0xFF) * 4, 4))
                elif name == "op_movw_pc":
                    self.pieces.add((a + 4 + (op & 0xFF) * 2, 2))

    # ---- loops: the ends of loops (jumps to a lower address: every way that goes round has one), and which are quiet
    def loops(self):
        N, e = self.nodes, self.entry
        done, post, stack = {e}, [], [(e, iter(N[e].succ))]
        while stack:
            a, it = stack[-1]
            for s in it:
                if s not in done:
                    done.add(s)
                    stack.append((s, iter(N[s].succ)))
                    break
            else:
                post.append(a)
                stack.pop()
        self.order = post[::-1]
        at = {a: i for i, a in enumerate(self.order)}
        self.pred = collections.defaultdict(list)
        for a in self.order:
            for s in N[a].succ:
                self.pred[s].append(a)
        dom, changed = {e: e}, True         # the nearest dominator (Cooper, Harvey, Kennedy)

        def meet(x, y):
            while x != y:
                while at[x] > at[y]:
                    x = dom[x]
                while at[y] > at[x]:
                    y = dom[y]
            return x
        while changed:
            changed = False
            for a in self.order[1:]:
                d = None
                for p in self.pred[a]:
                    if p in dom:
                        d = p if d is None else meet(p, d)
                if dom.get(a) != d:
                    dom[a], changed = d, True
        self.dom, self.meet = dom, meet
        # in a circle: what can be reached from itself
        self.round = set()
        for a in self.order:
            for t in N[a].succ:
                if at[t] <= at[a]:
                    self.round |= self.between(t, a)
        self.quiet = set()
        for a in self.order:
            for t in N[a].succ:
                if t <= a:
                    x = a
                    while x != t and x != e:
                        x = dom[x]
                    body = self.between(t, a, t) if x == t else None
                    if body and not any(N[b].store or N[b].kind in ("call", "inside") for b in body):
                        self.quiet.add((a, t))

    def between(self, t, a, stop=None):
        """the instructions on the ways from t to a; stop: only the ways that do not come through it again"""
        back, todo = set(), [a]
        while todo:
            x = todo.pop()
            if x not in back:
                back.add(x)
                if x != stop:
                    todo += self.pred[x]
        if stop is not None:
            return back
        ahead, todo = set(), [t]
        while todo:
            x = todo.pop()
            if x not in ahead:
                ahead.add(x)
                todo += self.nodes[x].succ
        return back & ahead

    # ---- which registers the struct has not got (dirty, forward), and which are still used (live, backward)
    def flow(self, known):
        """known: {function: (what it may read of the struct, what it may change)}, for the functions called directly"""
        N, order = self.nodes, self.order
        for nd in N.values():
            nd.dirty = nd.live = nd.live_out = 0
            if nd.kind in ("call", "tail"):
                nd.reads = nd.writes = ALL & ~mask(() if nd.direct else self.kept(nd))
                if nd.direct and not nd.circle and len(nd.succ) < 2:
                    nd.reads, nd.writes = known[nd.to]
        todo, seen = [self.entry], {self.entry}
        while todo:
            nd = N[todo.pop()]
            out = nd.at_end = nd.dirty | nd.defs
            if nd.kind == "call":
                out &= ~(nd.reads | nd.writes)
            elif nd.kind == "inside":
                out = 0
            for s in nd.succ:
                x = N[s].dirty | out
                if x != N[s].dirty or s not in seen:
                    N[s].dirty = x
                    seen.add(s)
                    todo.append(s)
        todo = list(order)
        while todo:
            a = todo.pop()
            nd = N[a]
            out = 0
            for s in nd.succ:
                out |= N[s].live
            nd.live_out = out
            nd.reload = 0
            if nd.kind == "call":
                nd.reload = out & nd.writes
                out = (out & ~nd.writes) | nd.at_end
            elif nd.kind == "inside":
                nd.reload, out = out, nd.at_end
            elif nd.kind in ("ret", "tail"):
                out = nd.at_end
            elif nd.kind == "switch":           # its way out to a target that is not in the table
                out |= nd.at_end
            x = nd.uses | (out & ~nd.defs)
            if x != nd.live:
                nd.live = x
                todo += self.pred[a]
        # of its caller's registers in the struct: what it may read, and what it may change
        reads, writes = N[self.entry].live, 0
        for nd in N.values():
            writes |= nd.defs
            if nd.kind in ("call", "tail"):
                if nd.kind == "tail" and not nd.direct:
                    reads = writes = ALL
                reads |= nd.reads
                writes |= nd.writes
            elif nd.kind == "inside":
                reads = writes = ALL
        return reads & ALL, writes & ALL

    def place(self):
        """{instruction: the registers loaded before it}: the nearest place that every instruction naming the register lies
        behind and that runs once"""
        out = collections.defaultdict(int)
        for k in bits(self.nodes[self.entry].live):
            at = None
            for a in self.order:
                nd = self.nodes[a]
                named = nd.uses | nd.defs
                if nd.kind in ("call", "inside", "ret", "tail", "switch"):
                    named |= nd.at_end | nd.reload
                if named >> k & 1:
                    at = a if at is None else self.meet(a, at)
            while at in self.round and at != self.entry:
                at = self.dom[at]
            out[at] |= 1 << k
        return out

    def ways(self, way):
        """the longest way in instructions from the entry to the first test, and the longest between two tests"""
        far = {}
        for a in sorted(self.nodes, reverse=True):
            nd = self.nodes[a]
            ahead = [far[s] for s in nd.succ if s > a] if nd.kind not in ("call", "inside") else []
            if nd.kind in ("call", "tail") and nd.direct and not nd.circle:
                ahead = [way(nd.to)]
            far[a] = nd.n + max(ahead + [0])
        return far[self.entry], max(far.values())

# ---- C text ----------------------------------------------------------------------------------------------------------------

def save(m):
    """locals into the struct"""
    return "".join("c->r[%d] = r%d; " % (k, k) for k in bits(m & ALL_R)) + ("c->sr = (c->sr & ~1u) | T; " if m & T else "") + \
        "".join("c->fr[%d] = f2u(f%d); " % (k - 17, k - 17) for k in bits(m & ALL_F))


def load(m):
    return "".join("r%d = c->r[%d]; " % (k, k) for k in bits(m & ALL_R)) + ("T = c->sr & 1u; " if m & T else "") + \
        "".join("f%d = u2f(c->fr[%d]); " % (k - 17, k - 17) for k in bits(m & ALL_F))


class Writer:
    """The C of one function. files: the whole set (rows, cells, sites, return addresses)."""

    def __init__(self, f, files):
        self.f, self.files = f, files
        self.lines, self.pending, self.groups = [], 0, []

    def put(self, text):
        if text.strip():
            self.lines.append("    " + text.strip())

    def leave(self, pc, regs, sp):
        return "{ %sreturn whole_leave(c, 0x%08Xu, SP(%d), left%s); }" % (save(regs), pc, sp, " - %d" % self.pending if self.pending else "")

    def test(self, pc, kind, quiet=False, dead=0):
        site = self.files.site(pc, self.f, kind, dead)
        return "WHOLE_STOP_QUIET(left, %du)" % site if quiet else "WHOLE_STOP(c, left, %du)" % site

    def text(self):
        f, N = self.f, self.f.nodes
        order = sorted(N)
        after = dict(zip(order, order[1:]))
        labels = set()
        for a in order:
            nd = N[a]
            here = after.get(a)
            for i, s in enumerate(nd.succ):
                falls = s == here and (nd.kind in ("op", "bra", "inside") or nd.kind == "cond" and i == 1 or nd.kind == "call" and i == 0)
                if not falls:
                    labels.add(s)
        # stretches: from a label or a call to the next one; conditional jumps may leave them
        stretches, prev = [], None
        for a in order:
            if prev is None or a in labels or prev.kind not in ("op", "cond", "bra") or a not in prev.succ:
                stretches.append([])
            stretches[-1].append(a)
            prev = N[a]
        loads = f.place()
        bump = self.bumps(stretches)
        self.put(load(loads.pop(f.entry, 0)))       # once, also when the entry is a loop's head
        if order[0] != f.entry:
            labels.add(f.entry)
            self.put("goto L_%08X;" % f.entry)
        for i, stretch in enumerate(stretches):
            self.group(i, stretch)
            for a in stretch:
                nd = N[a]
                if a in labels:
                    if self.pending:
                        self.put("left -= %d;" % self.pending)
                        self.pending = 0
                    self.lines.append("L_%08X: ;" % a)
                self.put(load(loads.get(a, 0)))
                if a == stretch[0] and i in bump:
                    self.put("c->mem_stores++;")
                self.node(nd, after.get(a))
        used = 0
        for nd in N.values():
            used |= nd.uses | nd.defs | nd.live | nd.live_out | nd.at_end
        head = "s32 W_%08X(Sh4 *restrict c, s32 left, u8 *sph) {\n" % f.entry
        names = ["r%d" % k for k in bits(used & ALL_R)] + (["T"] if used & T else [])
        if names:
            head += "    u32 %s;\n" % ", ".join(names)
        if used & ALL_F:
            head += "    f32 %s;\n" % ", ".join("f%d" % (k - 17) for k in bits(used & ALL_F))
        if self.groups:
            head += "    u8 %s;\n" % ", ".join("*" + g for g in self.groups)
        return head + "\n".join(self.lines) + "\n}\n"

    def bumps(self, stretches):
        """The stretches that count a store for the idle check (sh4_ops.h idle_check compares c->mem_stores): the first one
        when it stores, else every one that does; and those that store in a circle with a call of unknown code."""
        f, N = self.f, self.f.nodes
        stores = {i for i, s in enumerate(stretches) if any(N[a].store for a in s)}
        first = next(i for i, s in enumerate(stretches) if f.entry in s)
        if first not in stores:
            return stores
        unknown = any(nd.kind in ("call", "inside") and not (nd.kind == "call" and nd.direct and not nd.circle) and nd.a in f.round for nd in N.values())
        return {first} | ({i for i in stores if stretches[i][0] in f.round} if unknown else set())

    def group(self, i, stretch):
        """accesses of the stretch whose addresses are one value plus constants share one test (sh4gen_v2.py group_scan)"""
        v2, seq, writes, where = self.f.g.v2, [], [], []
        for a in stretch:
            nd = self.f.nodes[a]
            for p in nd.parts:
                skip = p.stack or (nd.sz and p.name.startswith("op_fmov"))
                seq.append((("t", "" if skip else p.code, False), p.a, 0, "op_nop" if skip else p.name, 0x0009 if skip else p.op))
                writes.append(frozenset(bits(p.defs & (ALL_R | R15))))
                where.append((p, nd.sp))
        member, setup = v2.group_scan(seq, writes, set())
        v2.group_selfcheck(seq, writes, member, setup)
        for k, (p, sp) in enumerate(where):
            p.group = p.setup = None
            if k in member:
                p.group = ("gp%d_%d" % (i, member[k][0]), member[k][0], member[k][1])
            if k in setup:
                gid, base, span, s0, s1 = setup[k]
                base = re.sub(r"\br15\b", "SP(%d)" % sp, base)
                call = "mem_grp(%s, %du)" % (base, span) if s0 is None else "whole_grp_st(%s, %du, %du, %du)" % (base, span, s0, s1)
                p.setup = "gp%d_%d = %s;" % (i, gid, call)
                self.groups.append("gp%d_%d" % (i, gid))

    def part(self, p):
        if p.setup:
            self.put(p.setup)
        code = p.code
        if p.group:
            name, gid, k = p.group
            code = self.f.g.v2.group_access(code, gid, k).replace("(gp%d," % gid, "(%s," % name)
        code = re.sub(r"\bmem_write(8|16|32)g\(", r"(void)mem_w\1g(", code)
        self.put(re.sub(r"\bmem_write(8|16|32)\(", r"whole_w\1(", code))

    def jump(self, nd, t):
        """to another instruction of the function; at a loop's end the test"""
        N, f = self.f.nodes, self.f
        out = "left -= %d; " % self.pending if self.pending else ""
        was, self.pending = self.pending, 0
        if t <= nd.a:
            regs = nd.at_end & N[t].live
            quiet = (nd.a, t) in f.quiet
            out += "if (%s) %s " % (self.test(t, "LOOP", quiet, nd.at_end & ~N[t].live), self.leave(t, regs, nd.sp_out))
            if quiet:
                out += "if (UNLIKELY(idle_back_fast(c, 0x%08Xu))) { %sif (whole_idle(c, 0x%08Xu, SP(%d), left)) return WHOLE_LEFT; } " % (
                    t, save(regs), t, nd.sp_out)
        self.pending = was
        return out + "goto L_%08X;" % t

    def node(self, nd, here):
        f, files = self.f, self.files
        for p in nd.parts:
            if p.check is not None:         # a frame pointer that is not where it should be: the blocks do it
                self.put("if (UNLIKELY(r%d != SP(%d))) %s" % (p.check, nd.sp_out, self.leave(nd.a, nd.dirty & nd.live, nd.sp)))
        if nd.guess is not None:                # an address from before a call that is another now: the same
            self.put("if (UNLIKELY(r%d != 0x%08Xu)) %s" % ((nd.op >> 8) & 15, nd.guess, self.leave(nd.a, nd.dirty & nd.live, nd.sp)))
        if nd.kind == "op":
            self.part(nd.parts[0])
            self.pending += 1
            return
        self.pending += nd.n
        if nd.kind == "cond":
            yes = "T" if nd.name in ("op_bt", "op_bts") else "!T"
            if nd.slot:
                self.put("{")
                self.put("const u32 t_ = %s;" % yes)
                self.part(nd.parts[0])
                self.put("if (t_) { %s }" % self.jump(nd, nd.succ[0]))
                self.put("}")
            else:
                self.put("if (%s) { %s }" % (yes, self.jump(nd, nd.succ[0])))
            if nd.succ[1] != here:
                self.put(self.jump(nd, nd.succ[1]))
                self.pending = 0
        elif nd.kind == "bra":
            self.part(nd.parts[0])
            if nd.succ[0] != here:
                self.put(self.jump(nd, nd.succ[0]))
                self.pending = 0
        elif nd.kind == "switch":
            self.put("{")
            self.put("const u32 t_ = 0x%08Xu + r%d;" % (nd.a + 4, (nd.op >> 8) & 15))
            self.part(nd.parts[0])
            self.put("switch (t_) {")
            for t in nd.succ:
                self.put("case 0x%08Xu: %s" % (t, self.jump(nd, t)))
            self.put("default: %sreturn whole_leave(c, t_, SP(%d), left - %d);" % (save(nd.at_end), nd.sp_out, self.pending))
            self.put("}")
            self.put("}")
            self.pending = 0
        elif nd.kind == "ret":
            self.part(nd.parts[0])
            self.put("%sreturn left - %d;" % (save(nd.at_end), self.pending))
            self.pending = 0
        elif nd.kind == "tail":
            self.tail(nd)
        elif nd.kind == "call":
            self.call(nd, here)
        else:
            self.inside(nd, here)

    def tail(self, nd):
        files, cost = self.files, self.pending
        self.put("{")
        if nd.to is None:
            self.put("const u32 t_ = r%d;" % ((nd.op >> 8) & 15))
        self.part(nd.parts[0])
        self.put(save(nd.at_end))
        if nd.direct and not nd.circle:
            self.put("return WHOLE_DIRECT(c, %du, W_%08X, left - %d, sph);" % (files.row[nd.to], nd.to, cost))
        elif nd.to in files.natives:
            self.put("return whole_called(c, %du, 0x%08Xu, SP(0), left - %d);" % (files.cell(nd.to), nd.to, cost))
        else:
            self.put("return whole_leave(c, %s, SP(0), left - %d);" % ("t_" if nd.to is None else "0x%08Xu" % nd.to, cost))
        self.put("}")
        self.pending = 0

    def call(self, nd, here):
        files, cost, back, sp = self.files, self.pending, nd.a + 4, nd.sp_out
        self.put("{")
        if nd.to is None:
            base = "0x%08Xu + " % (nd.a + 4) if nd.name == "op_bsrf" else ""
            self.put("const u32 t_ = %sr%d;" % (base, (nd.op >> 8) & 15))
        self.put("c->pr = 0x%08Xu;" % back)
        self.part(nd.parts[0])
        self.pending = 0
        first = nd.at_end & (nd.reads | nd.writes)
        kept = nd.at_end & ~first
        self.put(save(first))
        if nd.direct and not nd.circle:
            self.put("left = WHOLE_DIRECT(c, %du, W_%08X, left - %d, sph + (%d));" % (files.row[nd.to], nd.to, cost, sp))
            self.put("if (%s || UNLIKELY(c->pr != 0x%08Xu)) { %sreturn whole_end(c, SP(%d), left); }" % (
                self.test(back, "WHOLE"), back, save(kept), sp))
        elif len(nd.succ) > 1:               # nobody could wait for two places: the native's called form, or the blocks
            if nd.to not in files.natives:
                raise Refused("the call at %08X comes back at two places and is no native" % nd.a)
            self.put("left = whole_called(c, %du, 0x%08Xu, SP(%d), left - %d);" % (files.cell(nd.to), nd.to, sp, cost))
            for t in nd.succ[1:]:
                self.put("if (whole_at(c, 0x%08Xu, SP(%d), left)) { left = c->slice_left; %sgoto L_%08X; }" % (t, sp, load(self.f.nodes[t].live), t))
            self.put("if (%s) return left == WHOLE_LEFT ? left : whole_leave(c, 0x%08Xu, SP(%d), left);" % (self.test(back, "NATIVE"), back, sp))
        else:
            self.put("c->r[15] = SP(%d);" % sp)
            files.backs.add(back)
            out = "return left == WHOLE_LEFT ? left : whole_leave(c, 0x%08Xu, SP(%d), left);" % (back, sp)
            if nd.direct:                    # it closes a circle of calls: is there room for one more? Else the blocks run it
                self.put("left -= %d;" % cost)
                self.put("if (!WHOLE_DEEP() && LIKELY(left >= WHOLE_ROOM)) {")
                self.put("left = WHOLE_DIRECT(c, %du, W_%08X, left, sph + (%d));" % (files.row[nd.to], nd.to, sp))
                self.put("if (%s || UNLIKELY(c->pr != 0x%08Xu)) return whole_end(c, SP(%d), left);" % (self.test(back, "WHOLE"), back, sp))
                self.put("} else {")
                self.put("left = whole_out(c, %du, 0x%08Xu, left);" % (files.cell(nd.to), back))
                self.put("if (%s) %s" % (self.test(back, "OUT"), out))
                self.put("}")
            else:
                kind = "NATIVE" if nd.to in files.natives else "OUT"
                if nd.to is None:
                    self.put("left = whole_out_at(c, t_, 0x%08Xu, left - %d);" % (back, cost))
                else:
                    self.put("left = whole_call(c, %du, 0x%08Xu, left - %d);" % (files.cell(nd.to), back, cost))
                self.put("if (%s) { %s%s }" % (self.test(back, kind), save(kept), out))
        self.put(load(nd.reload))
        self.put("}")
        if nd.succ[0] != here:
            self.put("goto L_%08X;" % nd.succ[0])

    def inside(self, nd, here):
        """a native begins here and ends inside this function, at one place"""
        if len(nd.succ) != 1:
            raise Refused("the native at %08X ends at %d places" % (nd.a, len(nd.succ)))
        cost, self.pending, on = self.pending, 0, nd.succ[0]
        self.put(save(nd.at_end))
        self.put("left = whole_called(c, %du, 0x%08Xu, SP(%d), left - %d);" % (self.files.cell(nd.a), nd.a, nd.sp, cost))
        self.put("if (%s) return left == WHOLE_LEFT ? left : whole_leave(c, 0x%08Xu, SP(%d), left);" % (self.test(on, "NATIVE"), on, nd.sp))
        self.put(load(nd.reload))
        if on != here:
            self.put("goto L_%08X;" % on)


# ---- the set ---------------------------------------------------------------------------------------------------------------

class Listed:
    def __init__(self, entries, inside, again):
        self.entries, self.inside, self.again = entries, inside, again


class Files:
    def __init__(self, game, listed, natives):
        self.game, self.listed, self.natives = game, listed, natives
        self.cells, self.sites, self.backs = [], [], set()
        self.refused, self.made = {}, {}
        for e in listed.entries:
            try:
                self.made[e] = Function(game, e, listed, natives)
            except Refused as why:
                self.refused[e] = str(why)
        while True:
            self.link()
            try:
                self.write()
                break
            except Refused as why:
                self.refused[self.at] = str(why)
                del self.made[self.at]

    def cell(self, pc):
        if pc not in self.cells:
            self.cells.append(pc)
        return self.cells.index(pc)

    def site(self, pc, f, kind, dead):
        self.sites.append((pc, self.row[f.entry], kind, dead))
        return len(self.sites) - 1

    def link(self):
        """the direct calls, the circles of calls, and what each function may touch, all functions known"""
        made = self.made
        self.row = {e: i for i, e in enumerate(sorted(made))}
        ours = set(made) - set(self.natives)    # a native at a function's entry is called: the function runs when it is off
        calls = {e: {nd.to for nd in f.nodes.values() if nd.kind in ("call", "tail") and nd.to in ours} for e, f in made.items()}
        self.below = {}                      # all that it can reach by direct calls
        for e in made:
            seen, todo = set(), [e]
            while todo:
                for t in calls[todo.pop()]:
                    if t not in seen:
                        seen.add(t)
                        todo.append(t)
            self.below[e] = seen
        for e, f in made.items():
            for nd in f.nodes.values():
                nd.direct = nd.kind in ("call", "tail") and nd.to in ours
                nd.circle = nd.direct and e in self.below[nd.to] | {nd.to}
        known, settled = {e: (0, 0) for e in made}, False
        while not settled:
            settled = True
            for e, f in made.items():
                q = f.flow(known)
                q = (q[0] | known[e][0], q[1] | known[e][1])
                if q != known[e]:
                    known[e], settled = q, False
        self.known = known
        first = {}

        def way(e):
            if e not in first:
                first[e] = 0
                first[e] = made[e].ways(way)[0]
            return first[e]
        self.longest = max(made[e].ways(way)[1] for e in made) if made else 0
        if self.longest > ROOM:
            sys.exit("whole: %d instructions from one test to the next, %d are allowed (whole.h WHOLE_ROOM)" % (self.longest, ROOM))

    def write(self):
        self.cells.clear()
        self.sites.clear()
        self.backs.clear()
        self.text = {}
        for self.at in sorted(self.made):
            self.text[self.at] = Writer(self.made[self.at], self).text()

    # ---- the files
    def ranges(self, e):
        """[(address, bytes)] of all that the function rests on, close pieces joined"""
        out = []
        for lo, n in sorted(self.made[e].pieces):
            if out and lo <= out[-1][1] + 16:
                out[-1][1] = max(out[-1][1], lo + n)
            else:
                out.append([lo, lo + n])
        return [(lo, hi - lo) for lo, hi in out]

    def head(self, what):
        text = "/* %s Made by tools/recomp/sh4gen_whole.py. Do not edit. */\n" % what
        text += "".join("#define %s %s\n" % q for q in STAMP.items())
        return text + "#define SH4FUNC_ABI %s\n#include \"../core/whole_gen.h\"\n#if WHOLE_BUILT\n\n" % FUNC_ABI

    def outputs(self):
        """{file name: text}"""
        made, out = self.made, {}
        bunches, bunch_of = [], {}           # what calls each other directly stays together
        for e in sorted(made, key=lambda x: -len(self.below[x])):
            if e not in bunch_of:
                bunch = sorted(({e} | self.below[e]) - set(bunch_of))
                bunches.append(bunch)
                bunch_of.update((x, bunch) for x in bunch)
        files, size = [[]], 0
        for bunch in bunches:
            n = sum(len(self.text[x]) for x in bunch)
            if files[-1] and size + n > FILE_CHARS:
                files.append([])
                size = 0
            files[-1] += bunch
            size += n
        proto = "s32 W_%08X(Sh4 *restrict c, s32 left, u8 *sph);\n"
        for i, entries in enumerate(files):
            if not entries:
                continue
            text = self.head("Whole functions (core/whole.h).")
            text += "".join(proto % e for e in sorted(set(entries) | set().union(*(self.below[e] for e in entries)))) + "\n"
            for e in entries:
                text += "/* %d instructions */\n" % sum(nd.n for nd in made[e].nodes.values()) + self.text[e]
                text += "WHOLE_ROW(F_%08X, %d, W_%08X)\n\n" % (e, self.row[e], e)
            out["recomp_whole_%02d.c" % i] = text + "#endif\n"
        text = self.head("The whole functions' tables (core/whole.h).")
        text += "".join(proto % e + "void F_%08X(Sh4 *restrict c);\n" % e for e in sorted(made))
        rows, ranges = [], []
        for e in sorted(made):
            mine = [q for x in [e] + sorted(self.below[e] - {e}) for q in self.ranges(x)]
            rows.append("    {0x%08Xu, F_%08X, W_%08X, %d, %d}," % (e, e, e, len(ranges), len(mine)))
            ranges += mine
        if len(ranges) > 65535:
            sys.exit("whole: too many ranges for the table")

        def table(kind, name, lines, empty):
            return "%s %s[] = {\n%s\n};\n" % (kind, name, "\n".join(lines) if lines else "    " + empty)

        text += table("const WholeRow", "g_whole_rows", rows, "{0}")
        text += "const unsigned g_whole_row_count = %d;\n" % len(rows)
        text += table("const WholeRange", "g_whole_ranges", ["    {0x%08Xu, %d, 0x%08Xu}," % (lo, n, self.game.hash(lo, n)) for lo, n in ranges], "{0}")
        text += "RecompFn g_whole_behind[%d];\n" % max(len(rows), 1)
        text += table("const u32", "g_whole_backs", ["    0x%08Xu," % p for p in sorted(self.backs)], "0")
        text += "const unsigned g_whole_back_count = %d;\n" % len(self.backs)
        text += table("const u32", "g_whole_cell_pc", ["    0x%08Xu," % p for p in self.cells], "0")
        text += "const unsigned g_whole_cell_count = %d;\nWholeCell g_whole_cell[%d];\n" % (len(self.cells), max(len(self.cells), 1))
        text += "#ifndef __3DS__\n"
        text += table("const WholeSite", "g_whole_sites", ["    {0x%08Xu, %d, WHOLE_SITE_%s, 0x%Xull}," % q for q in self.sites], "{0}")
        text += "const unsigned g_whole_site_count = %d;\n#endif\n" % len(self.sites)
        out["recomp_whole.c"] = text + "#endif\n"
        return out


def write_changed(path, text):
    """1 when the file was not like this"""
    try:
        with open(path, encoding="utf-8", newline="") as f:
            if f.read() == text:
                return 0
    except FileNotFoundError:
        pass
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    return 1


def find_image():
    """postpal-main-ram.bin in SA_CONTENT (the environment, tools/local.env)"""
    folder = os.environ.get("SA_CONTENT")
    for path in (os.path.join(ROOT, "tools", "local.env"),):
        if not folder and os.path.isfile(path):
            with open(path, encoding="utf-8") as f:
                found = re.search(r"^SA_CONTENT=(.+)$", f.read(), re.M)
            folder = found.group(1).strip().strip("\"'") if found else None
    image = os.path.join(folder or "", "postpal-main-ram.bin")
    if not folder or not os.path.isfile(image):
        sys.exit("--whole: --image FILE: the game's memory after the start, postpal-main-ram.bin (docs/BUILDING.md)")
    return image


def main(args):
    opt = {"--whole": None, "--out": None, "--image": None, "--natives": os.path.join(HERE, "whole_natives.txt")}
    check, i = False, 0
    while i < len(args):
        if args[i] == "--check":
            check = True
            i += 1
        elif args[i] in opt and i + 1 < len(args):
            opt[args[i]] = args[i + 1]
            i += 2
        else:
            sys.exit("--whole: what is %s? (the head of tools/recomp/sh4gen_whole.py)" % args[i])
    if not opt["--whole"] or not opt["--out"]:
        sys.exit("--whole needs the list and --out, the folder of the finished fast set")
    entries, inside, again = read_list(opt["--whole"])
    natives, folder = read_natives(opt["--natives"]), opt["--out"]
    check_set(folder)
    links, pushes = named_in_blocks(folder)
    files = Files(Game(opt["--image"] or find_image()), Listed(entries, inside, again), natives)
    for e, why in sorted(files.refused.items()):
        print("whole: %08X stays with the blocks: %s" % (e, why))
    out = files.outputs()
    marks = marks_text(links, pushes, files.made, files.backs)
    print("whole: %d functions of %d, %d instructions, %d tests, %d call targets, %d return addresses; at most %d instructions from "
          "one test to the next; %d KB of C in %d files" % (
              len(files.made), len(entries), sum(nd.n for f in files.made.values() for nd in f.nodes.values()), len(files.sites),
              len(files.cells), len(files.backs), files.longest, sum(map(len, out.values())) // 1024, len(out)))
    if check:
        return
    name = os.path.join(folder, "recomp_whole_marks.h")
    old = open(name, encoding="utf-8").read() if os.path.isfile(name) else ""
    changed = sum(write_changed(os.path.join(folder, n), text) for n, text in out.items())
    for path in glob.glob(os.path.join(folder, "recomp_whole_[0-9]*.c")):
        if os.path.basename(path) not in out:
            os.remove(path)
    touched = set()
    if write_changed(name, marks):
        differ = "\n".join(set(old.split("\n")) ^ set(marks.split("\n")))
        touched = marks_files(links, pushes, differ)
    for path in touched:
        os.utime(path)
    print("whole: %d files written; %d block files name a mark and are compiled again" % (changed, len(touched)))
