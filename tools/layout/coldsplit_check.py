#!/usr/bin/env python3
"""Prove that a build with moved code (tools/layout/coldsplit.py: the cold split and the order by counts) runs the same
program as a plain build of the same sources.

usage: python -I tools/layout/coldsplit_check.py PLAIN.elf MOVED.elf [--only REGEX] [--report N] [--plant N[,SEED]]
                                                 [--book FILE] [--where ADDRESS...]
       python -I tools/layout/coldsplit_check.py --proven PROGRAM.elf [--book FILE]

Both programs are read with their relocations (ld --emit-relocs, which the 3DS link uses). Functions are paired by the
object file and the name (by the name alone when it is global), a function and its F.cold being one.

1. A function whose words are all the same, but for addresses that name the same thing in both, is the same.
2. Every other one is walked in lockstep from its entry over both flow graphs. Instructions must be the same word but
   for the offsets of branches and of loads from literal pools:
   - unconditional branches inside the function are transparent (the move adds and drops them);
   - a conditional branch inside the function has the same condition and the same two ways on, or the opposite condition
     and the two ways swapped;
   - calls and tail calls reach the same function; literal words are the same number, or addresses of the same thing;
     the address of a place inside the function stands for the same place;
   - a switch (`add pc, pc, rX, lsl #2` behind a load from a table) is followed through every entry of its table;
   - the pairing of plain and moved addresses is one to one, and neither program runs into a literal pool.
3. The read-only and the initialised data are the same byte for byte, but for addresses of the same thing, the entries
   of the tables followed and the build label (the commit and the minute, g_build_id): another label is named, not a fault.
   The compiler may write the label's first letter into the code (`mov rX, #'1'`): in a function that has the label's
   address, and only there, the one letter stands for the other.
   One harmless thing looks like a fault: the table of a switch stays when the linker leaves its function out of the app,
   and nothing reads it. If the function had been moved, the table differs. The message then has the line for
   build/blockorder that leaves the function as it is.
Anything not understood is a mismatch, never a note. Nothing is said about what no path reaches.

--plant then puts N faults of each of 13 kinds into MOVED's code (in memory), one at a time, and requires that the check
finds every one: a branch the wrong way round, to another place, a lost jump, another constant, another entry of a
switch's table and so on.

--book: a proof with nothing wrong and every planted fault found notes the SHA-256 of MOVED there (build/proven.txt), if PLAIN is
the compiler's own output (RAWTWIN=1), which has no F.cold: coldsplit.py makes those. --proven asks only whether that very
file was proven (exit 0) or not (1), as tools/packaging/build_cia.sh --release does: every build makes another file.

--where gives for addresses of MOVED the addresses in PLAIN of the same instructions (a crash dump's, for
arm-none-eabi-addr2line -e PLAIN.elf: the files split by counts are compiled without line numbers).

Exit 1 on any mismatch. Standard library only."""
import array
import bisect
import hashlib
import os
import random
import re
import struct
import sys
import time

BOOK = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "build", "proven.txt")


class Elf:
    def __init__(self, path):
        self.path = path
        d = self.data = bytearray(open(path, "rb").read())
        self.sha = hashlib.sha256(d).hexdigest()  # (now: the check and its planted faults write into self.data)
        if d[:7] != b"\x7fELF\x01\x01\x01":
            sys.exit("%s: no 32-bit little-endian ELF file" % path)
        so, = struct.unpack_from("<I", d, 32)
        es, n, si = struct.unpack_from("<3H", d, 46)
        sh = [struct.unpack_from("<10I", d, so + es * i) for i in range(n)]
        strs = sh[si][4]
        self.sections = {}
        for i, s in enumerate(sh):
            name = d[strs + s[0]:d.index(b"\0", strs + s[0])].decode()
            self.sections.setdefault(name, (i, s))
        i, t = self.sections[".text"]
        self.lo, self.hi = t[3], t[3] + t[5]
        self.text = array.array("I", d[t[4]:t[4] + (t[5] & ~3)])
        # the loaded sections behind the text, by their place in the image
        self.parts = [(name, s[3], s[5], s[4] if s[1] != 8 else None) for name, (i, s) in self.sections.items()
                      if s[2] & 2 and name != ".text" and s[5] and not (s[2] & 0x400 and s[1] == 8)]  # (.tbss takes no room)
        self.parts.sort(key=lambda p: p[1])
        self.part_lo = [p[1] for p in self.parts]
        self.label = None  # the build label: its place in the file, its length, its address
        self._symbols(sh, t)
        self.rel = {}
        for name, (i, s) in self.sections.items():
            if s[1] == 9 and sh[s[7]][2] & 2:
                raw = array.array("I", d[s[4]:s[4] + s[5]])
                self.rel[name[4:]] = sorted(zip(raw[0::2], raw[1::2]))
        self.textrel = self.rel.get(".text", [])
        self.textrel_at = [r[0] for r in self.textrel]
        self.absolute = set(a for a, inf in self.textrel if inf & 0xFF == 2)
        # the addresses made from a variable: the variable's section and where that begins
        data = dict((i, (name, s[3])) for name, (i, s) in self.sections.items() if s[2] & 2 and name != ".text")
        st = self.sections[".symtab"][1][4]
        self.of_data = {}
        for r in self.rel.values():
            for a, inf in r:
                if inf & 0xFF == 2:
                    k = struct.unpack_from("<H", d, st + 16 * (inf >> 8) + 14)[0]
                    if k in data:
                        self.of_data[a] = data[k]

    def _symbols(self, sh, t):
        d = self.data
        _, s = self.sections[".symtab"]
        st = sh[s[6]][4]
        fname, marks, funcs = "", [], []
        ti = self.sections[".text"][0]
        for nm, val, size, info, other, idx in struct.iter_unpack("<IIIBBH", d[s[4]:s[4] + s[5]]):
            typ = info & 15
            if typ == 4:
                fname = d[st + nm:d.index(b"\0", st + nm)].decode("utf-8", "replace")
                continue
            if typ == 1 and d[st + nm:st + nm + 11] == b"g_build_id\0":
                self.label = next(((o + val - lo, size, val) for _, lo, z, o in self.parts if o is not None and lo <= val < lo + z), None)
            if idx != ti:
                continue
            if typ == 0 and not info >> 4:
                if d[st + nm] == 0x24 and d[st + nm + 1:st + nm + 2] in b"adt":  # $a $d $t
                    marks.append((val, d[st + nm + 1]))
                continue
            if typ == 2 or typ == 0:
                funcs.append((val & ~1, size, d[st + nm:d.index(b"\0", st + nm)].decode("utf-8", "replace"), "" if info >> 4 else fname))
        # which words are data (literal pools)
        self.isdata = bytearray(len(self.text) + 1)
        marks.sort()
        for (a, k), z in zip(marks, marks[1:] + [(self.hi, 0)]):
            if k == 0x64:
                x, y = (a - self.lo) >> 2, (z[0] - self.lo) >> 2
                self.isdata[x:y] = b"\1" * (y - x)
        # functions: one entry for each start address; a function and its cold part have one key
        local = set((f, n) for a, z, n, f in funcs if f)
        at = {}
        for a, z, n, f in funcs:
            cold = n.endswith(".cold")
            if cold:
                n = n[:-5]
                if (f, n) not in local:
                    f = ""
            e = at.setdefault(a, [a, 0, set(), cold])
            e[1] = max(e[1], z)
            e[2].add((f, n))
        self.starts = sorted(at)
        self.funcs = [at[a] for a in self.starts]
        for i, e in enumerate(self.funcs):  # a function without a size reaches to the next one
            z = self.starts[i + 1] if i + 1 < len(self.starts) else self.hi
            e[1] = a_end = e[0] + e[1] if e[1] else z
            if a_end > z:
                e[1] = z

    def index(self, va):
        return bisect.bisect_right(self.starts, va) - 1

    def word(self, va):
        return self.text[(va - self.lo) >> 2]

    def data_at(self, va):
        """(section, offset, file offset or None) of an address behind the text, or None"""
        i = bisect.bisect_right(self.part_lo, va) - 1
        if i < 0 or va > self.parts[i][1] + self.parts[i][2]:
            return None
        name, lo, size, off = self.parts[i]
        return name, va - lo, None if off is None else off + va - lo


def btarget(w, a):
    imm = w & 0xFFFFFF
    return (a + 8 + ((imm - 0x1000000 if imm & 0x800000 else imm) << 2)) & 0xFFFFFFFF


def lit(w, a):
    """(address, size, mask of the bits that may differ) of a load from a literal pool, or None."""
    if (w >> 16) & 15 != 15:
        return None
    if w & 0x0F200000 == 0x05000000 and w & 0x00100000:  # LDR, LDRB: immediate offset, no write-back
        off = w & 0xFFF
        return a + 8 + (off if w & 0x00800000 else -off), 1 if w & 0x00400000 else 4, 0x00800FFF
    if w & 0x0F600090 == 0x01400090 and w & 0x60:  # LDRD, LDRH, LDRSH, LDRSB: immediate
        sh, l = (w >> 5) & 3, (w >> 20) & 1
        if not l and sh != 2:
            return None  # a store
        off = (w >> 4) & 0xF0 | w & 0xF
        return a + 8 + (off if w & 0x00800000 else -off), 8 if not l else 1 if sh == 2 else 2, 0x00800F0F
    if w & 0x0F300E00 == 0x0D100A00:  # VLDR
        off = (w & 0xFF) * 4
        return a + 8 + (off if w & 0x00800000 else -off), 8 if w & 0x100 else 4, 0x008000FF
    return None


def writes_pc(w):
    if w >> 28 == 0xF:
        return False
    if w & 0x0FFFFFD0 == 0x012FFF10:  # bx, blx register
        return True
    if w & 0x0E108000 == 0x08108000:  # ldm with pc
        return True
    if w & 0x0C10F000 == 0x0410F000 and w & 0x02000010 != 0x02000010:  # ldr pc
        return True
    if w & 0x0C00F000 == 0x0000F000 and w & 0x02000090 != 0x90 and (w >> 21) & 15 not in (8, 9, 10, 11):
        return True  # an operation with pc as its result (tst, teq, cmp, cmn, msr have none)
    return False


def imm12(w):
    r = (w >> 7) & 30
    v = w & 0xFF
    return (v >> r | v << (32 - r)) & 0xFFFFFFFF if r else v


ADR = (0x028F0000, 0x024F0000)  # add, sub: a register, pc, a number


def adr(w, a):
    return (a + 8 + (imm12(w) if w & 0x00800000 else -imm12(w))) & 0xFFFFFFFF


class Mismatch(Exception):
    pass


class Pair:
    """PLAIN and MOVED"""

    def __init__(self, A, B):
        self.A, self.B = A, B
        self.key_of = [self._keys(A), self._keys(B)]
        self.tables = {}  # offset in .rodata -> bytes of a table followed
        self.inner = []  # places inside functions that something points to: (function, in PLAIN, in MOVED)
        self.loose = 0  # words of code that belong to no function
        self.labels = None  # the two build labels when they differ (as long as each other)
        if A.label and B.label and A.label[1] == B.label[1]:
            x, y = (bytes(E.data[E.label[0]:E.label[0] + E.label[1]]) for E in (A, B))
            if x != y:
                self.labels = x, y
        self.labelled = set()  # the functions that hold the label's address
        self.lettered = set()  # the ones with its first letter in their code
        if self.labels and x[0] != y[0]:
            at, z = A.label[2], A.label[1]
            self.labelled = set(self.key_of[0][A.funcs[A.index(p)][0]] for p in A.absolute if at <= A.word(p) < at + z and A.index(p) >= 0)
        self.maps, self.info = {}, {}  # of the functions walked

    @staticmethod
    def _keys(E):
        """start address -> the function's key: the smallest of its names"""
        return dict((a, min(e[2])) for a, e in zip(E.starts, E.funcs))

    def veneer(self, E, va):
        """through the linker's long branches (ldr pc, [pc, #-4]; the address)"""
        for _ in range(3):
            if E.lo <= va < E.hi and E.word(va) == 0xE51FF004:
                va = E.word(va + 4)
        return va

    def thing(self, s, va):
        """what an address names"""
        E = (self.A, self.B)[s]
        if E.lo <= va < E.hi:
            va = self.veneer(E, va)
            i = E.index(va & ~1)
            if i < 0:
                return "text", va - E.lo
            e = E.funcs[i]
            return self.key_of[s][e[0]], e[3], va - e[0]
        p = E.data_at(va)
        return p[:2] if p else ("number", va)

    def alike(self, x, y):
        """whether the address x in PLAIN and y in MOVED name the same thing"""
        t, u = self.thing(0, x), self.thing(1, y)
        if len(t) == 3 and len(u) == 3 and t[0] == u[0] and (t[1] or u[1] or t[2] or u[2]):
            self.inner.append((t[0], self.veneer(self.A, x), self.veneer(self.B, y)))  # inside a function: inner_ok()
            return True
        return t == u

    def variable(self, pa, pb, x, y):
        """whether the addresses x at pa in PLAIN and y at pb in MOVED are made from the same place in the data. With a large offset
        (`table - 0x95198`, for an index that begins there) the number itself may point anywhere, into the code too"""
        u, v = self.A.of_data.get(pa), self.B.of_data.get(pb)
        return bool(u and v) and u[0] == v[0] and x - u[1] == y - v[1]

    def letter(self, key, x, y):
        """whether x in PLAIN and y in MOVED are one `mov rX, #letter`, each with the first letter of its build label"""
        if key not in self.labelled or x & 0x0FFF0F00 != 0x03A00000 or x >> 8 != y >> 8 or (x & 0xFF, y & 0xFF) != (self.labels[0][0], self.labels[1][0]):
            return False
        self.lettered.add(key)
        return True

    def inner_ok(self):
        """The places inside functions that something points to (a table of labels): in a function that is the same word for
        word the same offset; one that was walked is walked again from there too."""
        bad, done = [], {}
        while self.inner:
            new = {}
            for key, x, y in self.inner:
                if (x, y) not in done.setdefault(key, set()):
                    done[key].add((x, y))
                    new.setdefault(key, []).append((x, y))
            self.inner = []
            for key, places in new.items():
                if key in self.maps:
                    try:
                        self.maps[key] = self.walk(key, sorted(done[key]))
                    except Mismatch as e:
                        bad.append((key, "from a place that something points to: %s" % e))
                else:
                    bad += [(key, "a place inside it, %08X, is pointed to as %08X" % p) for p in places if self.thing(0, p[0]) != self.thing(1, p[1])]
        self.pointed = done
        return bad

    # 1.
    def same(self, ea, eb):
        A, B = self.A, self.B
        a0, a1, b0, b1 = ea[0], ea[1], eb[0], eb[1]
        if a1 - a0 != b1 - b0:
            return False
        wa = A.text[(a0 - A.lo) >> 2:(a1 - A.lo) >> 2]
        wb = B.text[(b0 - B.lo) >> 2:(b1 - B.lo) >> 2]
        ra = A.textrel[bisect.bisect_left(A.textrel_at, a0):bisect.bisect_left(A.textrel_at, a1)]
        rb = B.textrel[bisect.bisect_left(B.textrel_at, b0):bisect.bisect_left(B.textrel_at, b1)]
        if len(ra) != len(rb):
            return False
        for (pa, ia), (pb, ib) in zip(ra, rb):
            k = pa - a0
            if pb - b0 != k or ia & 0xFF != ib & 0xFF or k & 3:
                return False
            x, y, t = wa[k >> 2], wb[k >> 2], ia & 0xFF
            if t in (28, 29) or t == 1:  # calls and jumps
                if x >> 24 != y >> 24:
                    return False
                h = (x >> 23 & 2, y >> 23 & 2) if x >> 28 == 0xF else (0, 0)
                if not self.alike(btarget(x, pa) + h[0], btarget(y, pb) + h[1]):
                    return False
            elif t == 2:
                if not self.variable(pa, pb, x, y) and not self.alike(x, y):
                    return False
            elif t in (3, 107):  # from here to a place (R_ARM_REL32, R_ARM_TLS_IE32: the variable's word in .got)
                if not self.alike(x + pa & 0xFFFFFFFF, y + pb & 0xFFFFFFFF):
                    return False
            else:
                return False
            wa[k >> 2] = wb[k >> 2] = 0
        if wa != wb and not all(x == y or self.letter(self.key_of[0][a0], x, y) for x, y in zip(wa, wb)):
            return False
        # a branch the assembler resolved stays inside the function's own section: the same word, the same place
        return True

    # 2.
    def walk(self, key, places=()):
        """plain address -> moved address of every instruction reached from the entry (and from the pairs in places)"""
        parts_a, parts_b = self.fa[key], self.fb[key]
        A, B = self.A, self.B
        TA, TB, LA, LB, DA, DB = A.text, B.text, A.lo, B.lo, A.isdata, B.isdata
        ra = [(e[0], e[1]) for e in parts_a]
        rb = [(e[0], e[1]) for e in parts_b]

        def inside(r, va):
            for x, y in r:
                if x <= va < y:
                    return True
            return False

        def canon(T, lo, r, a):
            for _ in range(1000):
                w = T[(a - lo) >> 2]
                if w >> 24 != 0xEA:
                    return a
                t = btarget(w, a)
                if t == a or not inside(r, t):
                    return a
                a = t
            raise Mismatch("a ring of branches at %08X" % a)

        amap, bmap, back = {}, {}, {}
        work = []
        n = self.info[key] = dict(turned=0, tables=[], inner=len(places), dead_ends=0)

        def go(a, b, frm):
            work.append((canon(TA, LA, ra, a), canon(TB, LB, rb, b), frm))

        for x, y in places:
            go(x, y, None)
        go(parts_a[0][0], parts_b[0][0], None)

        def on(a, b, after_call=False):
            """the instructions behind a and b"""
            x, y = a + 4, b + 4
            if not inside(ra, x) or DA[(x - LA) >> 2]:
                if after_call or TA[(a - LA) >> 2] & 0xFFF000F0 == 0xE7F000F0:  # a call that does not come back, or udf: GCC wrote nothing behind it
                    n["dead_ends"] += 1
                    return
                raise Mismatch("the plain program runs out of the function at %08X" % a)
            if not inside(rb, y) or DB[(y - LB) >> 2]:
                raise Mismatch("runs into a pool or out of the function at %08X (plain %08X)" % (b, a))
            go(x, y, a)

        while work:
            a, b, frm = work.pop()
            if a in amap:
                if amap[a] != b:
                    raise Mismatch("plain %08X is met at %08X and at %08X" % (a, amap[a], b))
                continue
            if b in bmap:
                raise Mismatch("%08X stands for plain %08X and %08X" % (b, bmap[b], a))
            if DB[(b - LB) >> 2] or DA[(a - LA) >> 2]:
                raise Mismatch("a jump into a pool at %08X (plain %08X)" % (b, a))
            amap[a] = b
            bmap[b] = a
            back[a] = frm
            wa, wb = TA[(a - LA) >> 2], TB[(b - LB) >> 2]
            top = wa >> 24
            if top & 0x0E == 0x0A:  # b, bl, blx to an address
                cond, link = top >> 4, top & 1
                tb_ = wb >> 24
                if tb_ & 0x0E != 0x0A:
                    raise Mismatch("a branch %08X against %08X at %08X (plain %08X)" % (wa, wb, b, a))
                if cond == 15:
                    if top != tb_ or not self.alike(btarget(wa, a) + (wa >> 23 & 2), btarget(wb, b) + (wb >> 23 & 2)):
                        raise Mismatch("another blx at %08X (plain %08X)" % (b, a))
                    on(a, b, True)
                    continue
                ta, tb = btarget(wa, a), btarget(wb, b)
                if link or not inside(ra, ta):
                    if top != tb_ or not self.alike(ta, tb):
                        raise Mismatch("a call or a jump to %s against %s at %08X (plain %08X)" % (self.thing(0, ta), self.thing(1, tb), b, a))
                    if link or cond != 14:
                        on(a, b, bool(link))
                    continue
                if tb_ & 1 or not inside(rb, tb):
                    raise Mismatch("a branch inside the function leaves it at %08X (plain %08X)" % (b, a))
                if cond == 14:  # a jump to itself: canon() went through all others
                    if tb_ != top:
                        raise Mismatch("an endless loop against %08X at %08X (plain %08X)" % (wb, b, a))
                    continue
                if tb_ == top:
                    go(ta, tb, a)
                    on(a, b)
                elif tb_ >> 4 == cond ^ 1:  # turned round
                    n["turned"] += 1
                    if not inside(ra, a + 4) or DA[(a + 4 - LA) >> 2] or not inside(rb, b + 4) or DB[(b + 4 - LB) >> 2]:
                        raise Mismatch("runs into a pool or out of the function at %08X (plain %08X)" % (b, a))
                    go(ta, b + 4, a)
                    go(a + 4, tb, a)
                else:
                    raise Mismatch("another condition at %08X (plain %08X)" % (b, a))
                continue
            l = lit(wa, a)
            if l:
                m = lit(wb, b)
                if not m or wa & ~l[2] != wb & ~m[2]:
                    raise Mismatch("a load from a pool %08X against %08X at %08X (plain %08X)" % (wa, wb, b, a))
                self.literal(l, m, a, b, ra, rb, go, n)
                if wa & 0x0C10F000 == 0x0410F000 and wa & 0x0E000000 != 0x0C000000:
                    raise Mismatch("a load of the program counter from a pool at %08X (plain %08X)" % (b, a))
                on(a, b)
                continue
            if (wa ^ wb) & 0xF000F000 == 0 and wa & 0x0FFF0000 in ADR and wb & 0x0FFF0000 in ADR \
                    and TA[(a + 4 - LA) >> 2] & 0x0FFF0FFF == 0x01C000D0 | (wa & 0xF000) << 4:
                va, vb = adr(wa, a), adr(wb, b)  # the address of a two-word constant for the ldrd behind it
                if (va ^ vb) & 7:
                    raise Mismatch("a two-word constant with another alignment at %08X (plain %08X)" % (b, a))
                self.literal((va, 8, 0), (vb, 8, 0), a, b, ra, rb, go, n)
                on(a, b)
                continue
            if wa != wb and not self.letter(key, wa, wb):
                raise Mismatch("%08X against %08X at %08X (plain %08X)" % (wa, wb, b, a))
            if writes_pc(wa):
                if wa & 0x0FFFFFF0 == 0x008FF100:
                    n["tables"].append(self.switch(a, b, wa, back, go, ra, rb))
                elif wa & 0x0FFFFFD0 != 0x012FFF10 and self.uses_pc(wa):
                    raise Mismatch("a computed jump this check does not know at %08X (plain %08X)" % (b, a))
                if wa >> 28 != 14 or wa & 0x0FFFFFF0 == 0x012FFF30:  # a condition, or blx register
                    on(a, b, wa & 0x0FFFFFF0 == 0x012FFF30)
                continue
            if wa >> 28 != 15 and self.uses_pc(wa):
                raise Mismatch("the program counter as an operand at %08X (plain %08X)" % (b, a))
            on(a, b)
        return amap

    @staticmethod
    def uses_pc(w):
        """whether the instruction may read the program counter (a branch, a literal and a jump are looked at elsewhere)"""
        rn, rd, rm, c = (w >> 16) & 15 == 15, (w >> 12) & 15 == 15, w & 15 == 15, w >> 25 & 7
        if c == 0 and w & 0x90 == 0x90:  # multiplies (bits 16-19: the result), extra loads and stores
            return w & 0x60 != 0 and (rn or rd and not w & 0x00100000 and w >> 5 & 3 != 2 or rm and not w & 0x00400000)
        if c < 2:
            if w & 0x01900000 == 0x01000000:  # msr, mrs, clz, bx, nop, the short multiplies: none reads it
                return False
            return rn and (w >> 21) & 15 not in (13, 15) or rm and c == 0
        if c < 4:
            if c == 3 and w & 0x10:  # media instructions: bits 16-19 are often fixed
                return False
            return rn or rd and not w & 0x00100000 or rm and c == 3
        if c == 4:
            return rn or bool(w & 0x8000) and not w & 0x00100000
        return False

    def literal(self, l, m, a, b, ra, rb, go, n):
        A, B = self.A, self.B
        (va, size, _), (vb, _, _) = l, m
        if size >= 4 and (va | vb) & 3:
            raise Mismatch("a load from between two constants at %08X (plain %08X)" % (b, a))
        for k in range(0, max(size, 4), 4):
            pa, pb = (va & ~3) + k, (vb & ~3) + k
            if not (A.lo <= pa < A.hi and B.lo <= pb < B.hi) or not B.isdata[(pb - B.lo) >> 2]:
                raise Mismatch("a load from outside a pool at %08X (plain %08X)" % (b, a))
            x, y = A.word(pa), B.word(pb)
            if size < 4:
                s, z = (1 << 8 * size) - 1, 8 * (va & 3)
                if va & 3 != vb & 3 and x >> z & s != y >> 8 * (vb & 3) & s or va & 3 == vb & 3 and x >> z & s != y >> z & s:
                    raise Mismatch("another literal at %08X (plain %08X)" % (b, a))
                continue
            if (pa in A.absolute) != (pb in B.absolute):
                raise Mismatch("an address against a number in a pool: %08X, %08X at %08X (plain %08X)" % (x, y, b, a))
            if pa not in A.absolute:
                if x != y:
                    raise Mismatch("literal %08X against %08X at %08X (plain %08X)" % (x, y, b, a))
                continue
            if self.variable(pa, pb, x, y):
                continue
            ia = any(p <= x < q for p, q in ra) and x != ra[0][0]
            ib = any(p <= y < q for p, q in rb) and y != rb[0][0]
            if ia or ib:  # the address of a label of this function
                if not (ia and ib):
                    raise Mismatch("the address of a label against another at %08X (plain %08X)" % (b, a))
                n["inner"] += 1
                go(x, y, a)
            elif not self.alike(x, y):
                raise Mismatch("literal %s against %s at %08X (plain %08X)" % (self.thing(0, x), self.thing(1, y), b, a))

    def switch(self, a, b, w, back, go, ra, rb):
        """Both programs load the same entry of the same table (every instruction before was the same): follow all. Returns
        the table's place in .rodata"""
        A, B = self.A, self.B
        rx = w & 15
        kind = base = count = index = None
        want = rx
        p = back[a]
        for _ in range(400):
            if p is None:
                break
            v = A.word(p)
            if kind is None:
                if v & 0x0FF00FF0 == 0x07D00000 and (v >> 12) & 15 == rx:  # ldrb rx, [table, index]
                    kind, want, index = 1, (v >> 16) & 15, v & 15
                elif v & 0x0FF00F90 == 0x01900090 and (v >> 5) & 3 and (v >> 12) & 15 == rx:  # ldrh, ldrsb, ldrsh
                    kind, want, index = (0, 2, -1, -2)[(v >> 5) & 3], (v >> 16) & 15, v & 15
                elif self.sets(v, rx):
                    raise Mismatch("a switch this check does not know at %08X (plain %08X)" % (b, a))
            elif base is None:
                l = lit(v, p)
                if l and l[1] == 4 and v & 0x0E000000 == 0x04000000 and (v >> 12) & 15 == want:
                    base = A.word(l[0]) if l[0] in A.absolute else None
                    if base is None:
                        break
                elif v & 0x0FFF0FF0 == 0x01A00000 and (v >> 12) & 15 == want:  # mov: the table's address came from another register
                    want = v & 15
                elif v & 0x0FF00FF0 == 0x00800000 and (v >> 12) & 15 == want and index in (v & 15, (v >> 16) & 15):
                    want = (v & 15) + ((v >> 16) & 15) - index  # add: table + index + index
                elif self.sets(v, want):
                    break
                if index is not None and self.sets(v, index):  # another index further up
                    index = None
            if count is None and v & 0x0FF0F000 == 0x03500000 and A.word(p + 4) >> 24 == 0x8A:  # cmp index, #n; bhi default
                count = imm12(v) + 1
            if kind is not None and base is not None and count is not None:
                break
            p = back[p]
        t = A.data_at(base) if base is not None else None
        if kind is None or count is None or not t or t[2] is None or t[0] != ".rodata" or not self.table_ok(t, count, kind):
            raise Mismatch("a switch whose table is not found at %08X (plain %08X)" % (b, a))
        size = abs(kind)
        ob = B.parts[[q[0] for q in B.parts].index(".rodata")][3] + t[1]
        self.tables[t[1]] = max(self.tables.get(t[1], 0), size * count)
        f = {1: "<%dB", -1: "<%db", 2: "<%dH", -2: "<%dh"}[kind] % count
        for x, y in set(zip(struct.unpack_from(f, A.data, t[2]), struct.unpack_from(f, B.data, ob))):
            x, y = a + 8 + 4 * x, b + 8 + 4 * y
            if not any(p <= x < q for p, q in ra) or not any(p <= y < q for p, q in rb):
                raise Mismatch("a switch leaves the function at %08X (plain %08X)" % (b, a))
            go(x, y, a)
        return t[1]

    def table_ok(self, t, count, kind):
        name, lo, size, off = next(q for q in self.A.parts if q[0] == t[0])
        return t[1] + count * abs(kind) <= size

    @staticmethod
    def sets(w, r):
        """whether the instruction may write register r (when in doubt: yes)"""
        c = w >> 25 & 7
        if w >> 28 == 0xF:
            return False
        if c in (0, 1):
            if c == 0 and w & 0x90 == 0x90:  # multiplies, extra loads and stores
                if w & 0x60 == 0:
                    return r in ((w >> 16) & 15, (w >> 12) & 15)
                return (w >> 12) & 15 == r or (w >> 12 & 15) + 1 == r and not w & 0x00100000 or (w >> 16) & 15 == r and (not w & 0x01000000 or bool(w & 0x00200000))
            if (w >> 21) & 15 in (8, 9, 10, 11) and w & 0x00100000:
                return False
            return (w >> 12) & 15 == r
        if c in (2, 3):
            if c == 3 and w & 0x10:
                return r in ((w >> 16) & 15, (w >> 12) & 15)
            return (w >> 12) & 15 == r and bool(w & 0x00100000) or (w >> 16) & 15 == r and (not w & 0x01000000 or bool(w & 0x00200000))
        if c == 4:
            return bool(w & 0x00100000 and w >> r & 1) or (w >> 16) & 15 == r and bool(w & 0x00200000)
        if c == 5:
            return bool(w & 0x01000000) and r in (0, 1, 2, 3, 12, 14)
        return w & 0x0E000E00 == 0x0C000A00 and (w >> 16) & 15 == r and bool(w & 0x00200000) or \
            w & 0x0F100010 == 0x0E100010 and (w >> 12) & 15 == r or w & 0x0FF00000 == 0x0C500000 and r in ((w >> 12) & 15, (w >> 16) & 15)

    def one(self, k):
        """the function k in both programs: None, or what is wrong"""
        if k not in self.fb:
            return "missing in " + self.B.path
        ea, eb = self.fa[k], self.fb[k]
        if len(ea) == len(eb) and all(self.same(x, y) for x, y in zip(ea, eb)):
            return None
        try:
            self.maps[k] = self.walk(k)
        except Mismatch as e:
            return str(e)
        except (IndexError, struct.error, KeyError) as e:
            return "outside the image: %r" % e
        return None

    def run(self, only=None):
        A, B = self.A, self.B
        bad = []
        fa, fb = self.fa, self.fb = {}, {}
        for s, (E, out) in enumerate(((A, fa), (B, fb))):
            for e in E.funcs:
                out.setdefault(self.key_of[s][e[0]], []).append(e)
            for k, v in out.items():
                v.sort(key=lambda e: e[3])
                if len(v) > 2 or v[0][3] or len(v) == 2 and not v[1][3]:  # two functions of one name, or a cold part alone
                    bad.append((k, "%d parts of this name in %s" % (len(v), E.path)))
        for k in fa:
            if not only or only.search(k[1]):
                why = self.one(k)
                if why:
                    bad.append((k, why))
        bad += [(k, "not in " + A.path) for k in fb if k not in fa and (not only or only.search(k[1]))]
        if not only:
            bad += self.image()
            bad += self.rest()
        bad += self.inner_ok()
        return bad

    def rest(self):
        """the code that belongs to no function, and the entry"""
        out = []
        for E in (self.A, self.B):
            w, at = [], E.lo
            for e in E.funcs + [[E.hi, E.hi]]:
                w += [x for x in E.text[(at - E.lo) >> 2:(e[0] - E.lo) >> 2] if x and x != 0xE1A00000 and x != 0xE320F000]
                at = max(at, e[1] + 3 & ~3)
            out.append(w)
        self.loose = len(out[0])
        bad = [] if out[0] == out[1] else [(("", ".text"), "the code outside functions differs (%d and %d words)" % (len(out[0]), len(out[1])))]
        if not self.alike(*(struct.unpack_from("<I", E.data, 24)[0] for E in (self.A, self.B))):
            bad.append((("", "entry"), "another entry"))
        return bad

    # 3.
    def image(self):
        A, B = self.A, self.B
        bad = []
        pa, pb = [(p[0], p[2]) for p in A.parts], [(p[0], p[2]) for p in B.parts]
        if pa != pb:
            return [(("", "data"), "the sections differ: %s against %s: not builds of one source" % (pa, pb))]
        if self.labels:
            print("coldsplit_check: the build labels are %s and %s%s" % (tuple(x.rstrip(b"\0").decode() for x in self.labels) + (
                "; the first letter stands in the code of " + ", ".join(sorted(k[1] for k in self.lettered)) if self.lettered else "",)))
            B.data[B.label[0]:B.label[0] + B.label[1]] = self.labels[0]
        for (name, la, size, oa), (_, lb, _, ob) in zip(A.parts, B.parts):
            if oa is None:
                continue
            x, y = bytearray(A.data[oa:oa + size]), bytearray(B.data[ob:ob + size])
            ra, rb = A.rel.get(name, []), B.rel.get(name, [])
            if [(p - la, i & 0xFF) for p, i in ra] != [(p - lb, i & 0xFF) for p, i in rb]:
                bad.append((("", name), "other relocations"))
                continue
            if any(not 0 <= p - la <= size - 4 for p, i in ra):  # (the unwind tables of newlib's functions leave such places)
                bad.append((("", name), "a relocation outside the section, which this check cannot follow"))
                continue
            for p, i in ra:
                k = p - la
                va, vb = struct.unpack_from("<I", x, k)[0], struct.unpack_from("<I", y, k)[0]
                if i & 0xFF == 2:
                    if not self.variable(p, p - la + lb, va, vb) and not self.alike(va, vb):
                        bad.append((("", name), "+%X: %s against %s" % (k, self.thing(0, va), self.thing(1, vb))))
                elif va != vb:
                    bad.append((("", name), "+%X: %08X against %08X" % (k, va, vb)))
                x[k:k + 4] = y[k:k + 4] = b"\0\0\0\0"
            if name == ".rodata":
                for k, z in self.tables.items():
                    x[k:k + z] = y[k:k + z] = bytes(z)
            if x != y:
                k = next(k for k in range(size) if x[k] != y[k])
                bad.append((("", name), "+%X: %02X against %02X%s" % (k, x[k], y[k], self.left_out() if name == ".rodata" else "")))
        return bad

    def left_out(self):
        """for a difference in .rodata: the functions of MOVED that the linker left out (their marks have no address) and whose blocks
        coldsplit.py had moved, by an order or by GCC's guess: for each the line of an order that leaves it as it is"""
        B, r, obj = self.B, [], None
        if ".debug_sablk" not in B.sections:
            return ""
        s = B.sections[".debug_sablk"][1]
        k, end = s[4], s[4] + s[5]
        while k + 4 <= end:
            w, n = struct.unpack_from("<2I", B.data, k)
            if w == 0x4B424153:
                obj = B.data[k + 8:k + 8 + 4 * n].rstrip(b"\0").decode()
                k += 8 + 4 * n
                continue
            f, c, h0, h1, n = struct.unpack_from("<5I", B.data, k)
            at = struct.unpack_from("<%dH" % n, B.data, k + 20)
            k += 20 + 2 * (n + n % 2)
            if not B.lo <= f < B.hi and list(at) != sorted(at):  # (a cold block's place has the top bit)
                r.append("\n    %s.txt: %08x%08x %d 0-%d" % (obj, h0, h1, n, n - 1))
        return "; it may be the table of a switch in a function that the linker left out (nothing reads it then): with such a line at the end of its " \
               "file in build/blockorder the function stays as it is" + "".join(r[:20]) + ("\n    and %d more" % (len(r) - 20) if len(r) > 20 else "") if r else ""

    def where(self, vb):
        """the plain address of the instruction at vb of MOVED: (address, function) or None"""
        B = self.B
        if not B.lo <= vb < B.hi:
            return None
        e = B.funcs[B.index(vb)]
        k = self.key_of[1][e[0]]
        if k in self.maps:
            for a, b in self.maps[k].items():
                if b == vb:
                    return a, k
            return None, k
        for a, x in zip(self.A.starts, self.A.funcs):
            if self.key_of[0][a] == k and x[3] == e[3]:
                return a + vb - e[0], k
        return None


def plant(P, count, seed):
    """faults of every kind in MOVED's words, one at a time: a list of those the check does not find"""
    B, rnd = P.B, random.Random(seed)
    T, LO, D = B.text, B.lo, B.isdata
    walked, pointed = sorted(P.maps), P.pointed
    if not walked:
        return 0, ["no function was moved"]
    word = lambda b: T[(b - LO) >> 2]
    offset = lambda b, t: (t - b - 8 >> 2) & 0xFFFFFF
    is_cond = lambda w: w >> 24 & 15 == 10 and w >> 28 < 14

    def leads_to(k, a):
        """a, or where the jumps that stand there lead"""
        for _ in range(50):
            w = word(a)
            if w >> 24 != 0xEA or not any(p[0] <= btarget(w, a) < p[1] for p in P.fb[k]):
                break
            a = btarget(w, a)
        return a

    def elsewhere(k, back, b):
        t = [x for x in back if leads_to(k, x) != leads_to(k, btarget(word(b), b))]
        return word(b) & 0xFF000000 | offset(b, rnd.choice(t)) if t else None

    def pick(back, want):
        c = [b for b in back if want(word(b))]
        return rnd.choice(c) if c else None

    def jumps(k, back):
        """the jumps that the move added or that lead on inside the function"""
        return [b for p in P.fb[k] for b in range(p[0], p[1] - 3, 4) if word(b) >> 24 == 0xEA and not D[(b - LO) >> 2] and b in seen_jumps(k, back)]

    def seen_jumps(k, back):
        r = set()
        for b in back:
            for n in ([btarget(word(b), b), b + 4] if is_cond(word(b)) else [b + 4]):
                for _ in range(50):
                    if not any(p[0] <= n < p[1] for p in P.fb[k]) or word(n) >> 24 != 0xEA or n in back:
                        break
                    r.add(n)
                    n = btarget(word(n), n)
        return r

    def loads(k, back):
        r = []
        for b in back:
            l = lit(word(b), b)
            if l and l[1] >= 4:
                r.append((b, l[0]))
        return r

    def f_turned(k, back):
        b = pick(back, is_cond)
        return b and (b, word(b) ^ 1 << 28)

    def f_condition(k, back):
        b = pick(back, is_cond)
        return b and (b, word(b) & 0x0FFFFFFF | rnd.choice([c for c in range(14) if c != word(b) >> 28]) << 28)

    def f_branch(k, back):
        b = pick(back, is_cond)
        w = b and elsewhere(k, back, b)
        return w and (b, w)

    def f_jump(k, back):
        c = jumps(k, back)
        b = c and rnd.choice(c)
        w = b and elsewhere(k, back, b)
        return w and (b, w)

    def f_jump_lost(k, back):
        c = [b for b in jumps(k, back) if leads_to(k, b + 4) != leads_to(k, b)]
        return c and (rnd.choice(c), 0xE1A00000)

    def f_bit(k, back):
        b = rnd.choice(list(back))
        l = lit(word(b), b)  # (another offset may well lead to a copy of the same constant: f_other_constant)
        c = [i for i in range(28 if is_cond(word(b)) else 32) if not l or not l[2] >> i & 1]
        return b, word(b) ^ 1 << rnd.choice(c)

    def f_lost(k, back):
        b = pick(back, lambda w: w != 0xE1A00000)
        return b and (b, 0xE1A00000)

    def f_swapped(k, back):
        c = [b for b in back if b + 4 in back and word(b) != word(b + 4)]
        b = c and rnd.choice(c)
        return b and (b, word(b + 4), b + 4, word(b))

    def f_constant(k, back):
        c = loads(k, back)
        a = c and rnd.choice(c)[1]
        return a and (a, word(a) ^ 1 << rnd.randrange(32))

    def f_other_constant(k, back):
        c = loads(k, back)
        if not c:
            return None
        b, a = rnd.choice(c)
        x = a + rnd.choice((-4, 4))
        if not LO <= x < B.hi or not D[(x - LO) >> 2] or word(x) == word(a):
            return None
        unit = 1 if word(b) & 0x0E000000 == 0x0C000000 else 4
        return b, word(b) + (x - a) // 4 * unit * (1 if word(b) & 0x00800000 else -1)

    def f_call(k, back):
        b = pick(back, lambda w: w >> 24 == 0xEB)
        t = rnd.choice(B.starts)
        return b and P.thing(1, t) != P.thing(1, btarget(word(b), b)) and (b, word(b) & 0xFF000000 | offset(b, t))

    def f_table(k, back):  # an entry of a switch's table: (place in the file, other bytes)
        if not P.info[k]["tables"]:
            return None
        t = rnd.choice(P.info[k]["tables"])
        at, z = next(p[3] for p in B.parts if p[0] == ".rodata") + t, P.tables[t]
        i, j = rnd.randrange(z // 2) * 2, rnd.randrange(z // 2) * 2
        return B.data[at + i:at + i + 2] != B.data[at + j:at + j + 2] and (at + i, bytes(B.data[at + j:at + j + 2]))

    def again(k):
        """what the check says of the function now"""
        keep = P.maps.pop(k, None), P.info.pop(k, None)
        P.inner = [(k, x, y) for x, y in pointed.get(k, ())]
        why = P.one(k)
        bad = [] if why else P.inner_ok()
        P.maps.pop(k, None)
        P.info.pop(k, None)
        if keep[0] is not None:
            P.maps[k], P.info[k] = keep
        return why or bad and bad[0][1]

    kinds = [f for n, f in sorted(locals().items()) if n.startswith("f_")]
    done, missed = 0, []
    for f in kinds:
        n = tries = 0
        while n < count and tries < 100 * count:
            tries += 1
            k = rnd.choice(walked)
            x = f(k, dict((b, a) for a, b in P.maps[k].items()))
            if not x:
                continue
            n += 1
            if f is f_table:
                at, new = x
                old = bytes(B.data[at:at + 2])
                B.data[at:at + 2] = new
                why = again(k)
                B.data[at:at + 2] = old
            else:
                old = [(x[i], word(x[i])) for i in range(0, len(x), 2)]
                for i in range(0, len(x), 2):
                    T[(x[i] - LO) >> 2] = x[i + 1] & 0xFFFFFFFF
                why = again(k)
                for a, w in old:
                    T[(a - LO) >> 2] = w
            if not why:
                missed.append("%s in %s at %08X" % (f.__name__[2:], k[1], x[0]))
        done += n
        if not n:
            missed.append("%s could not be planted" % f.__name__[2:])
    # and a word of a function that did not move
    still = [k for k in P.fa if k not in P.maps and k in P.fb]
    for _ in range(count if still else 0):
        k = rnd.choice(still)
        e = rnd.choice(P.fb[k])
        c = [i for i in range((e[0] - LO) >> 2, (e[1] - LO) >> 2) if not D[i]]
        if c:
            i, b = rnd.choice(c), 1 << rnd.randrange(32)
            T[i] ^= b
            why = again(k)
            T[i] ^= b
            done += 1
            if not why:
                missed.append("a bit in %s at %08X" % (k[1], LO + 4 * i))
    return done, missed


def proven(book, sha):
    """the line of the program with this SHA-256 among the proven ones, or None"""
    if os.path.exists(book):
        with open(book, encoding="utf-8") as f:
            for l in f:
                if l.split(" ", 1)[0] == sha:
                    return l.strip()
    return None


def main():
    args = sys.argv[1:]
    only, report, pos, places, faults, book, ask = None, 30, [], [], None, BOOK, False
    while args:
        x = args.pop(0)
        if x == "--only":
            only = re.compile(args.pop(0))
        elif x == "--report":
            report = int(args.pop(0))
        elif x == "--plant":
            faults = [int(v) for v in args.pop(0).split(",")]
        elif x == "--where":
            places = [int(v, 16) for v in args]
            args = []
        elif x == "--book":
            book = args.pop(0)
        elif x == "--proven":
            ask = True
        else:
            pos.append(x)
    if len(pos) != (1 if ask else 2):
        sys.exit(__doc__.split("\n\n")[1])
    if ask:
        with open(pos[0], "rb") as f:
            sha = hashlib.sha256(f.read()).hexdigest()
        line = proven(book, sha)
        print("coldsplit_check: %s: %s" % (pos[0], "proven: " + line if line else "not proven: no %s in %s" % (sha, book)))
        sys.exit(0 if line else 1)
    P = Pair(Elf(pos[0]), Elf(pos[1]))
    bad = P.run(only)
    n = dict((k, sum(i[k] for i in P.info.values())) for k in ("turned", "inner", "dead_ends"))
    n["tables"] = sum(len(i["tables"]) for i in P.info.values())
    print("coldsplit_check: %d functions, %d walked in lockstep (%d instructions paired, %d conditions turned, %d switches "
          "followed, %d places in them pointed to, %d calls that do not come back), the others the same word for word, %s; %d mismatches"
          % (len([k for k in P.fa if not only or only.search(k[1])]), len(P.maps), sum(map(len, P.maps.values())), n["turned"], n["tables"], n["inner"], n["dead_ends"],
             "data not compared (--only)" if only else "data and %d loose words compared" % P.loose, len(bad)))
    for (f, name), why in bad[:report]:
        print("  MISMATCH %s%s: %s" % (f + ":" if f else "", name, why))
    for v in places:
        w = P.where(v)
        print("%08X: %s" % (v, "no function" if w is None else "%s in %s" % ("no plain address (a jump added by the move)" if w[0] is None else "plain %08X" % w[0], w[1][1])))
    missed = []
    if faults and not bad:
        done, missed = plant(P, faults[0], faults[1] if len(faults) > 1 else 1)
        print("coldsplit_check: %d faults planted in the moved code, %d not found" % (done, len(missed)))
        for m in missed[:report]:
            print("  NOT FOUND " + m)
        if not missed and not only and any(e[3] for e in P.A.funcs):
            print("coldsplit_check: not noted as proven: %s has gone through coldsplit.py too, it is not the compiler's own output" % pos[0])
        elif not missed and not only:
            if not proven(book, P.B.sha):
                os.makedirs(os.path.dirname(os.path.abspath(book)), exist_ok=True)
                with open(book, "a", encoding="utf-8") as f:
                    f.write("%s %s, %d planted faults found, against %s\n" % (P.B.sha, time.strftime("%Y-%m-%d %H:%M"), done, P.A.sha))
            print("coldsplit_check: proven: %s %s (noted in %s)" % (P.B.sha, pos[1], book))
    sys.exit(1 if bad or missed else 0)


if __name__ == "__main__":
    main()
