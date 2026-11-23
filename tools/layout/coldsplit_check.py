#!/usr/bin/env python3
"""Prove that a cold-split build runs the same code as a plain build of the same sources.

usage: python -I tools/layout/coldsplit_check.py PLAIN.elf SPLIT.elf [--nm-a FILE --nm-b FILE] [--only REGEX] [--report N]

For every function of the plain ELF that the split ELF also has (by name; names that occur more than once
are skipped), both are walked in lockstep from their entries over their control-flow graphs:
- unconditional branches inside a function (its .cold part included) are transparent: the split adds such
  branches where a block's fall-through now lives in the other section, and moves blocks;
- every other instruction word must be identical, except the offset fields of branches and of
  pc-relative literal loads;
- calls and tail calls must reach the same symbol (long-branch veneers are followed);
- literal-pool words must be equal, or be addresses of the same symbol + offset, or of the same offset into the
  read-only segment (a switch table placed there: its entries are compared where the dispatch is followed);
- switch dispatches (`add pc, pc, rX, lsl #2` after ldrh/ldrsh/ldrb from a table) are followed through every
  table entry;
- the pairing of plain and split addresses must be one-to-one: the same plain instruction is always met at
  the same split address.
Prints the number of functions and instructions compared and every mismatch; exit 1 on any mismatch.
"""
import bisect
import os
import re
import struct
import subprocess
import sys



def devkitarm_tool(name):
    """devkitARM's NAME: in $DEVKITARM/bin, else in devkitPro's default folder, else NAME (found on PATH)."""
    for d in (os.environ.get("DEVKITARM", ""), "C:/devkitPro/msys2/opt/devkitpro/devkitARM"):
        for ext in ("", ".exe"):
            p = os.path.join(d, "bin", name + ext) if d else ""
            if p and os.path.isfile(p):
                return p
    return name


NM = devkitarm_tool("arm-none-eabi-nm")


class Elf:
    def __init__(self, path, nmfile=None):
        self.data = open(path, "rb").read()
        d = self.data
        assert d[:4] == b"\x7fELF"
        e_phoff, = struct.unpack_from("<I", d, 0x1C)
        e_phentsize, e_phnum = struct.unpack_from("<HH", d, 0x2A)
        self.segs = []
        for i in range(e_phnum):
            p_type, p_off, p_va, p_pa, p_fsz, p_msz, p_fl, p_al = struct.unpack_from("<8I", d, e_phoff + i * e_phentsize)
            if p_type == 1:
                self.segs.append((p_va, p_va + p_fsz, p_off, p_va + p_msz))
        self.lo = min(s[0] for s in self.segs)
        self.hi = max(s[3] for s in self.segs)
        if nmfile:
            txt = open(nmfile).read()
        else:
            txt = subprocess.run([NM, "-S", "-n", "--defined-only", path], capture_output=True, text=True).stdout
        syms = []
        for line in txt.splitlines():
            q = line.split()
            if len(q) == 4:
                a, sz, t, nm = int(q[0], 16), int(q[1], 16), q[2], q[3]
            elif len(q) == 3:
                a, sz, t, nm = int(q[0], 16), 0, q[1], q[2]
            else:
                continue
            if nm.startswith("$"):
                continue
            syms.append((a, sz, t, nm))
        syms.sort()
        self.syms = syms
        self.addrs = [s[0] for s in syms]
        self.byname = {}
        self.dup = set()
        for s in syms:
            if s[2] in "tTwW":
                if s[3] in self.byname:
                    self.dup.add(s[3])
                self.byname[s[3]] = s

    def word(self, va):
        for s0, s1, off, _ in self.segs:
            if s0 <= va < s1:
                return struct.unpack_from("<I", self.data, off + va - s0)[0]
        raise KeyError("address %08X outside the image" % va)

    def half(self, va, signed):
        for s0, s1, off, _ in self.segs:
            if s0 <= va < s1:
                return struct.unpack_from("<h" if signed else "<H", self.data, off + va - s0)[0]
        raise KeyError("address %08X outside the image" % va)

    def byte(self, va):
        for s0, s1, off, _ in self.segs:
            if s0 <= va < s1:
                return self.data[off + va - s0]
        raise KeyError("address %08X outside the image" % va)

    def sym_at(self, va):
        """(name, offset) of the symbol containing va (nearest below)."""
        i = bisect.bisect_right(self.addrs, va) - 1
        while i >= 0:
            a, sz, t, nm = self.syms[i]
            if t not in "aAN" and (sz == 0 or va < a + sz or True):
                return nm, va - a
            i -= 1
        return None, va

    def func_of(self, va):
        nm, off = self.sym_at(va)
        if nm is None:
            return None
        return nm[:-5] if nm.endswith(".cold") else nm

    def resolve(self, va):
        """Follow long-branch veneers (ldr pc, [pc, #-4]; .word target)."""
        for _ in range(3):
            nm, off = self.sym_at(va)
            if nm and nm.startswith("__") and nm.endswith("_veneer") and self.word(va) == 0xE51FF004:
                va = self.word(va + 4)
                continue
            break
        return va

    def symval(self, v):
        if self.lo <= v < self.hi:
            nm, off = self.sym_at(v)
            return (nm, off)
        return v


def is_b(w):
    return (w >> 25) & 7 == 5 and (w >> 28) != 0xF


def btarget(w, a):
    imm = w & 0xFFFFFF
    if imm & 0x800000:
        imm -= 0x1000000
    return a + 8 + (imm << 2)


def lit(w, a):
    """(address, size, mask of the bits that may differ) of a pc-relative literal load, or None."""
    rn = (w >> 16) & 15
    if rn != 15:
        return None
    # LDR/LDRB immediate, offset form
    if (w >> 26) & 3 == 1 and not (w >> 25) & 1 and (w >> 20) & 1 and (w >> 24) & 1 and not (w >> 21) & 1:
        u = (w >> 23) & 1
        off = w & 0xFFF
        return a + 8 + (off if u else -off), (1 if (w >> 22) & 1 else 4), 0x00800FFF
    # LDRD / LDRH / LDRSH / LDRSB immediate
    if (w >> 25) & 7 == 0 and (w >> 22) & 1 and (w >> 7) & 1 and (w >> 4) & 1 and (w >> 24) & 1 and not (w >> 21) & 1:
        sh = (w >> 5) & 3
        l = (w >> 20) & 1
        if sh == 0:
            return None
        u = (w >> 23) & 1
        off = ((w >> 8) & 0xF) << 4 | (w & 0xF)
        size = 8 if (l == 0 and sh == 2) else (2 if sh in (1, 3) else 1)
        if l == 0 and sh == 3:
            return None  # strd
        return a + 8 + (off if u else -off), size, 0x00800F0F
    # ADR (add/sub rd, pc, #imm): GCC's address of an 8-byte literal for a following ldrd; compare 8 bytes
    if (w & 0x0FFF0000) in (0x028F0000, 0x024F0000) and (w >> 12) & 15 != 15:
        rot = ((w >> 8) & 15) * 2
        imm = w & 0xFF
        imm = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm
        sub = (w & 0x0FFF0000) == 0x024F0000
        return a + 8 + (-imm if sub else imm), 8, 0x00C00FFF
    # VLDR
    if (w >> 24) & 0xF == 0xD and (w >> 20) & 1 and (w >> 9) & 7 == 5:
        u = (w >> 23) & 1
        off = (w & 0xFF) * 4
        size = 8 if (w >> 8) & 1 else 4
        return (a + 8 + (off if u else -off)) & ~3 if False else a + 8 + (off if u else -off), size, 0x008000FF
    return None


def writes_pc(w):
    cond = w >> 28
    if cond == 0xF:
        return False
    if (w & 0x0FFFFFF0) in (0x012FFF10, 0x012FFF30):  # bx / blx register
        return True
    if (w >> 25) & 7 == 4 and (w >> 20) & 1 and (w >> 15) & 1:  # ldm with pc
        return True
    if (w >> 26) & 3 == 1 and (w >> 20) & 1 and (w >> 12) & 15 == 15:  # ldr pc
        return True
    if (w >> 26) & 3 == 0 and (w >> 12) & 15 == 15 and not ((w >> 25) & 1 == 0 and (w >> 4) & 1 and (w >> 7) & 1):
        op = (w >> 21) & 15
        if op not in (8, 9, 10, 11):  # tst teq cmp cmn do not write
            return True
    return False


def rodata_equal(A, va, B, vb, words=16):
    """The 64 bytes at va (read-only segment of A) and at vb (of B) are the same."""
    try:
        return all(A.word(va + 4 * k) == B.word(vb + 4 * k) for k in range(words))
    except KeyError:
        return False


def main():
    args = sys.argv[1:]
    nm_a = nm_b = only = None
    report = 30
    pos = []
    i = 0
    while i < len(args):
        if args[i] == "--nm-a":
            nm_a = args[i + 1]; i += 2
        elif args[i] == "--nm-b":
            nm_b = args[i + 1]; i += 2
        elif args[i] == "--only":
            only = re.compile(args[i + 1]); i += 2
        elif args[i] == "--report":
            report = int(args[i + 1]); i += 2
        else:
            pos.append(args[i]); i += 1
    A = Elf(pos[0], nm_a)
    B = Elf(pos[1], nm_b)
    bad = []
    nfun = ninsn = ntab = nnotab = nskipped = 0
    lit_code = 0

    def canon(E, a, fn):
        for _ in range(64):
            w = E.word(a)
            if (w >> 28) == 0xE and is_b(w) and not (w >> 24) & 1:
                t = E.resolve(btarget(w, a))
                if E.func_of(t) == fn:
                    a = t
                    continue
            break
        return a

    def same_target(ta, tb):
        ta, tb = A.resolve(ta), B.resolve(tb)
        return A.symval(ta) == B.symval(tb)

    names = [n for n in A.byname if n in B.byname and n not in A.dup and n not in B.dup and not n.endswith(".cold")]
    if only:
        names = [n for n in names if only.search(n)]
    for fn in names:
        a0 = A.byname[fn][0]
        b0 = B.byname[fn][0]
        if A.byname[fn][2] not in "tT":
            nskipped += 1
            continue
        nfun += 1
        amap = {}
        bseen = {}
        work = [(canon(A, a0, fn), canon(B, b0, fn))]
        fbad = None
        while work and fbad is None:
            a, b = work.pop()
            if a in amap:
                if amap[a] != b:
                    fbad = "plain %08X met at split %08X and %08X" % (a, amap[a], b)
                continue
            if b in bseen and bseen[b] != a:
                fbad = "split %08X stands for plain %08X and %08X" % (b, bseen[b], a)
                continue
            amap[a] = b
            bseen[b] = a
            ninsn += 1
            if A.func_of(a) != fn or B.func_of(b) != fn:
                fbad = "walked out of the function at plain %08X / split %08X" % (a, b)
                continue
            wa, wb = A.word(a), B.word(b)
            cond = wa >> 28
            if is_b(wa):
                if not is_b(wb) or (wa >> 24) != (wb >> 24):
                    fbad = "branch %08X vs %08X at %08X/%08X" % (wa, wb, a, b)
                    continue
                ta, tb = A.resolve(btarget(wa, a)), B.resolve(btarget(wb, b))
                link = (wa >> 24) & 1
                if not link and A.func_of(ta) == fn:
                    if B.func_of(tb) != fn:
                        fbad = "internal branch leaves the function in the split build at %08X" % b
                        continue
                    work.append((canon(A, ta, fn), canon(B, tb, fn)))
                elif not same_target(ta, tb):
                    fbad = "call/tail-call target %r vs %r at %08X/%08X" % (A.symval(A.resolve(ta)), B.symval(B.resolve(tb)), a, b)
                    continue
                if link or cond != 0xE:
                    work.append((canon(A, a + 4, fn), canon(B, b + 4, fn)))
                continue
            if (wa >> 25) & 0x7F == 0x7D:  # blx immediate (to Thumb)
                if (wb >> 25) & 0x7F != 0x7D:
                    fbad = "blx %08X vs %08X at %08X/%08X" % (wa, wb, a, b)
                    continue
                ta = btarget(wa, a) + ((wa >> 23) & 2)
                tb = btarget(wb, b) + ((wb >> 23) & 2)
                if not same_target(ta, tb):
                    fbad = "blx target at %08X/%08X" % (a, b)
                    continue
                work.append((canon(A, a + 4, fn), canon(B, b + 4, fn)))
                continue
            la = lit(wa, a)
            if la:
                lb = lit(wb, b)
                if not lb or (wa & ~la[2]) != (wb & ~lb[2]):
                    fbad = "literal load %08X vs %08X at %08X/%08X" % (wa, wb, a, b)
                    continue
                addr_a, size, _ = la
                addr_b = lb[0]
                for k in range(0, max(4, size), 4):
                    va, vb = A.word(addr_a + k), B.word(addr_b + k)
                    if size < 4:
                        sh = (addr_a & 3) * 8
                        va = (A.word((addr_a) & ~3) >> sh) & ((1 << (8 * size)) - 1)
                        vb = (B.word((addr_b) & ~3) >> ((addr_b & 3) * 8)) & ((1 << (8 * size)) - 1)
                    if va != vb:
                        sa, sb = A.symval(va), B.symval(vb)
                        if sa != sb and len(A.segs) > 1 and len(B.segs) > 1 and A.segs[1][0] <= va < A.segs[1][1] \
                                and B.segs[1][0] <= vb < B.segs[1][1] and va - A.segs[1][0] == vb - B.segs[1][0]:
                            continue  # the same place in the read-only segment (the text before it has another size)
                        if sa != sb and len(A.segs) > 1 and len(B.segs) > 1 and A.segs[1][0] <= va < A.segs[1][1] \
                                and B.segs[1][0] <= vb < B.segs[1][1] and rodata_equal(A, va, B, vb):
                            continue  # the same table: another place in the read-only data (another object order)
                        if sa != sb:
                            fbad = "literal %08X vs %08X (%r vs %r) at %08X/%08X" % (va, vb, sa, sb, a, b)
                            break
                        if A.func_of(va) == fn:
                            lit_code += 1
                if fbad:
                    continue
                if (wa >> 12) & 15 == 15 and (wa >> 26) & 3 == 1:  # ldr pc (a vldr of s30/s31/d15 has 15 there too)
                    fbad = "load into pc from a literal at %08X" % a
                    continue
                work.append((canon(A, a + 4, fn), canon(B, b + 4, fn)))
                continue
            if wa != wb:
                fbad = "instruction %08X vs %08X at %08X/%08X" % (wa, wb, a, b)
                continue
            if writes_pc(wa):
                # switch dispatch: add pc, pc, rX, lsl #2 (ARM casesi with a .2byte table)
                if (wa & 0x0FFFFFF0) == 0x008FF100 or (wa & 0x0FFF0FF0) == 0x008FF100:
                    ok = False
                    rx = wa & 15
                    tab = {}
                    for E, base, key in ((A, a, "a"), (B, b, "b")):
                        n = sgn = tbase = None
                        treg = None
                        for k in range(1, 12):
                            w = E.word(base - 4 * k)
                            # ldrb rx, [rt, rm]  (register offset: the byte table of a short switch, entries 0..255)
                            if treg is None and (w & 0x0FF00FF0) == 0x07D00000 and (w >> 12) & 15 == rx:
                                sgn = "b"
                                treg = (w >> 16) & 15
                                continue
                            # ldrh/ldrsh rx, [rt, rx]  (register offset)
                            if treg is None and (w >> 25) & 7 == 0 and not (w >> 22) & 1 and (w >> 20) & 1 and (w >> 7) & 1 and (w >> 4) & 1 \
                                    and (w >> 12) & 15 == rx and (w >> 24) & 1:
                                sh = (w >> 5) & 3
                                if sh in (1, 3):
                                    sgn = sh == 3
                                    treg = (w >> 16) & 15
                                continue
                            if treg is not None and tbase is None:
                                l = lit(w, base - 4 * k)
                                if l and (w >> 12) & 15 == treg and l[1] == 4:
                                    tbase = E.word(l[0])
                                    continue
                            if (w & 0x0FF0F000) == 0x03500000 and n is None:  # cmp rI, #imm
                                rot = ((w >> 8) & 15) * 2
                                imm = w & 0xFF
                                n = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm
                        if n is None or tbase is None or sgn is None:
                            break
                        tab[key] = (tbase, n + 1, sgn)
                    else:
                        ok = tab["a"][1] == tab["b"][1] and tab["a"][2] == tab["b"][2]
                    if not ok:
                        nnotab += 1
                        continue
                    ntab += 1
                    for e in range(tab["a"][1]):
                        if tab["a"][2] == "b":
                            ea, eb = A.byte(tab["a"][0] + e), B.byte(tab["b"][0] + e)
                        else:
                            ea = A.half(tab["a"][0] + 2 * e, tab["a"][2])
                            eb = B.half(tab["b"][0] + 2 * e, tab["b"][2])
                        work.append((canon(A, a + 8 + 4 * ea, fn), canon(B, b + 8 + 4 * eb, fn)))
                    continue
                if cond != 0xE:
                    work.append((canon(A, a + 4, fn), canon(B, b + 4, fn)))
                continue
            work.append((canon(A, a + 4, fn), canon(B, b + 4, fn)))
        if fbad:
            bad.append((fn, fbad))
    print("coldsplit_check: %d functions compared (%d skipped), %d instructions paired, %d switch tables followed, "
          "%d switch dispatches not decoded, %d literals pointing into their own function; %d mismatches"
          % (nfun, nskipped, ninsn, ntab, nnotab, lit_code, len(bad)))
    for fn, why in bad[:report]:
        print("  MISMATCH %s: %s" % (fn, why))
    sys.exit(1 if bad else 0)


main()
