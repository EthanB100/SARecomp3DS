#!/usr/bin/env python3
"""tools/layout/blockorder.py - from counts of the real game to the order of the code (docs/design/code-order.md).

usage: python -I tools/layout/blockorder.py count --elf APP.elf --caps DIR... --out DIR [--jobs 2] [--sim EXE] [--places N]
                                                  [--set NAME=VALUE]...
       python -I tools/layout/blockorder.py order --elf APP.elf --counts DIR... [--hwtest HW.elf DIR...] --out build/blockorder
                                                  [--older DIR] [--map FILE] [--rare F] [--test EVERY] [--without REGEX]
                                                  [--no-straight]
       python -I tools/layout/blockorder.py compare --before DIR --after DIR

APP.elf is a build with the folder build/blockorder (then every object carries marks: coldsplit.py --marks), whatever order
it was built with; count takes any other build too, and counts only its functions then. The three steps
(tools/layout/order_regen.sh runs them):

count    tools/layout/armsim runs the program over every capture (tools/layout/captures.py) and writes how often each block
         of code ran, which way its branches went and which function calls which. DIR/run.txt: one line a picture. The
         simulator is compiled when it is not there (CLANG, tools/local.env). --places N: only N pictures of each place,
         for a quick run. --set: variables of the program (switches of the core) that get another value than the program
         gives them.
order    writes OUT/X.txt for every object X.o with functions that ran: which blocks stay in the function's hot part, and
         in which order (the way taken most goes straight on; --no-straight keeps the old order); every other block goes to
         the cold part. A block stays when it runs in more than F (--rare, .05) of the function's calls. OUT/functions.ld:
         the functions that ran, each behind the one that calls it most (first the picture's, then those that only run
         beside it), then their cold parts. A file is written only
         when its content changes (make then rebuilds only what changed).
         --hwtest: the hardware test's program and its counts. Its hand-written functions are other code (they take the
         time), so X.txt gets a line for those too, and functions-hwtest.ld is its functions.ld.
         Each place of the game (level, act, character) weighs the same, however many pictures there are of it, and each
         folder of counts the same as the others (code that runs only with a switch on has counts of its own).
         --older DIR: a function that did not run in these counts, but has a line in DIR (an earlier order, from more
         pictures) with the hash it has now, keeps that line and lies behind those that ran.
         --test N leaves every Nth picture out of the counts; --map writes the layout for a trial (armsim -map) without a
         build; --without leaves out the captures whose name or place ("NAME mode4 level6 act2 char0.") matches.
compare  two counts of the same pictures: the misses of the instruction cache, group by group; exit 1 when a picture did
         not end in the same state (main RAM, registers, floats) in both.

Captures, counts and orders are made from the game: they stay in build/ or a scratch folder and are never committed.
Standard library only."""
import argparse
import array
import bisect
import glob
import math
import os
import re
import struct
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import localenv  # noqa: E402

TEXT_LO, TEXT_HI = 0x00100000, 0x02800000
MARK_FILE = 0x4B424153
PARTS = (".cnt", ".edg", ".jmp", ".end")  # what armsim writes for a picture


class Fn:
    """a function with marks: its two parts, its hash, where each block begins"""
    __slots__ = ("obj", "name", "at", "cold", "hash", "blocks", "ends")


class Program:
    def __init__(self, path, need_marks=True):
        d = self.data = open(path, "rb").read()
        if d[:7] != b"\x7fELF\x01\x01\x01":
            sys.exit("blockorder: %s: no 32-bit little-endian ELF file" % path)
        so, = struct.unpack_from("<I", d, 32)
        es, n, si = struct.unpack_from("<3H", d, 46)
        sh = [struct.unpack_from("<10I", d, so + es * i) for i in range(n)]
        name = lambda s: d[sh[si][4] + s[0]:d.index(b"\0", sh[si][4] + s[0])].decode()
        sec = dict((name(s), s) for s in sh)
        t = sec[".text"]
        self.lo, self.hi = t[3], t[3] + t[5]
        self.text = array.array("I", d[t[4]:t[4] + (t[5] & ~3)])
        s = sec[".symtab"]
        st = sh[s[6]][4]
        self.syms = {}  # address -> (name, size) of a function
        kinds = {}  # address -> whether constants begin there (the compiler's own symbols $d and $a)
        for nm, val, size, info, other, idx in struct.iter_unpack("<IIIBBH", d[s[4]:s[4] + s[5]]):
            if info == 0 and d[st + nm] == 36 and self.lo <= val < self.hi:
                kinds[val] = d[st + nm + 1] == 100
            if info & 15 == 2 and size and self.lo <= val < self.hi:
                a = val & ~1
                x = d[st + nm:d.index(b"\0", st + nm)].decode("utf-8", "replace")
                if a not in self.syms or size > self.syms[a][1]:
                    self.syms[a] = (x, size)
        self.isdata = bytearray((self.hi - self.lo) >> 2)
        k = sorted(kinds) + [self.hi]
        for i in range(len(k) - 1):
            if kinds[k[i]]:
                b, e = (k[i] - self.lo + 3) >> 2, (k[i + 1] - self.lo) >> 2
                self.isdata[b:e] = b"\1" * (e - b)
        self.fns = []
        if ".debug_sablk" not in sec:
            if not need_marks:
                return
            sys.exit("blockorder: %s has no marks: build it with the folder build/blockorder (docs/design/code-order.md)" % path)
        self._marks(sec[".debug_sablk"])

    def _marks(self, s):
        d, k, end = self.data, s[4], s[4] + s[5]
        starts = set(self.syms)
        obj = None
        while k + 4 <= end:
            w, = struct.unpack_from("<I", d, k)
            if w == MARK_FILE:
                n, = struct.unpack_from("<I", d, k + 4)
                obj = d[k + 8:k + 8 + 4 * n].rstrip(b"\0").decode()
                k += 8 + 4 * n
                continue
            f, c, h0, h1, n = struct.unpack_from("<5I", d, k)
            b = struct.unpack_from("<%dH" % n, d, k + 20)
            k += 20 + 2 * (n + n % 2)
            if not self.lo <= f < self.hi or not n:  # dropped by the linker, or not to be marked
                continue
            x = Fn()
            x.obj, x.at, x.cold, x.hash = obj, f, c, "%08x%08x" % (h0, h1)
            x.name = self.syms[f][0] if f in self.syms else None
            x.blocks = [c + 4 * (v & 0x7FFF) if v & 0x8000 else f + 4 * v for v in b]
            if x.name is None:
                sys.exit("blockorder: a marked function without a symbol at %08X (%s)" % (f, obj))
            self.fns.append(x)
            starts.update(x.blocks)
            if c:
                starts.add(c)
        # where a block ends: at the next block or function
        starts = sorted(starts) + [self.hi]
        for x in self.fns:
            x.ends = [starts[bisect.bisect_right(starts, a)] for a in x.blocks]

    def code(self, b, e):
        """the number of instructions from b to e: the constants between them follow whoever loads them"""
        return self.isdata.count(0, (b - self.lo) >> 2, (e - self.lo) >> 2)

    def all_starts(self):
        r = set(self.syms)
        for x in self.fns:
            r.update(x.blocks)
        return sorted(a for a in r if TEXT_LO <= a < TEXT_HI)


# ------------------------------------------------------------------------------------------------------------- count
def simulator(path):
    src = HERE + "/armsim/armsim.c"
    exe = path or os.path.join(os.path.dirname(os.path.dirname(HERE)), "build", "host", "armsim.exe" if os.name == "nt" else "armsim")
    if path or os.path.exists(exe) and os.path.getmtime(exe) > max(os.path.getmtime(f) for f in glob.glob(HERE + "/armsim/*")):
        return exe
    os.makedirs(os.path.dirname(exe), exist_ok=True)
    cc = os.environ.get("CLANG", "clang")
    subprocess.check_call([cc, "-O2", "-ffp-contract=off", "-msse2", "-D_CRT_SECURE_NO_WARNINGS", src, "-o", exe] + ([] if os.name == "nt" else ["-lm"]))
    return exe


def count(a):
    caps = []
    for d in a.caps:
        caps += sorted(glob.glob(glob.escape(d) + "/*.cap")) if os.path.isdir(d) else [d]
    if not caps:
        sys.exit("blockorder: no captures (tools/layout/captures.py makes them)")
    if a.places:
        at = {}
        beside = []
        for c in caps:  # the header's last two words: level, act, character; which of the two picture functions
            with open(c, "rb") as f:
                h = f.read(32)
            if int.from_bytes(h[28:], "little") >= BESIDE:
                beside.append(c)
            else:
                at.setdefault(h[24:], []).append(c)
        caps = sorted(beside + [ks[(2 * i + 1) * len(ks) // (2 * m)] for ks in at.values() for m in [min(a.places, len(ks))] for i in range(m)])
    names = [os.path.splitext(os.path.basename(c))[0] for c in caps]
    if len(set(names)) != len(names):
        sys.exit("blockorder: two captures have one name")
    exe = simulator(a.sim)
    os.makedirs(a.out, exist_ok=True)
    for e in PARTS:
        for f in glob.glob(glob.escape(a.out) + "/*" + e):
            os.remove(f)
    more = []
    if not a.words:
        with open(a.out + "/at.bin", "wb") as o:
            array.array("I", Program(a.elf, False).all_starts()).tofile(o)
        more = ["-at", a.out + "/at.bin"]
    for m in a.map or []:
        more += ["-map", m]
    if a.ends:
        more += ["-ends"]
    for v in a.set or []:
        more += ["-set", v]
    todo = [caps[i:i + 40] for i in range(0, len(caps), 40)]
    out, bad, stuck, lock, t0 = [], [], [], threading.Lock(), time.time()

    def work():
        while True:
            with lock:
                if not todo or bad:
                    return
                part = todo.pop(0)
            r = subprocess.run([exe, a.elf, a.out] + more + part, capture_output=True, text=True, creationflags=0x4000 if os.name == "nt" and not a.hurry else 0)
            m = re.search(r"armsim: STUCK (\S+): (.*)", r.stderr)
            with lock:
                out.append(r.stdout)
                if r.returncode == 4 and m:  # a picture that waits for the hardware: left out; the others in a new process
                    stuck.append("%s (%s)" % m.groups())
                    k = [os.path.splitext(os.path.basename(c))[0] for c in part].index(m.group(1))
                    for e in PARTS:
                        if os.path.exists(a.out + "/" + m.group(1) + e):
                            os.remove(a.out + "/" + m.group(1) + e)
                    if part[k + 1:]:
                        todo.insert(0, part[k + 1:])
                elif r.returncode:
                    bad.append(r.stderr[-800:])
                elif len(out) == 1:
                    sys.stderr.write(r.stderr[:2000])

    ts = [threading.Thread(target=work) for _ in range(max(1, a.jobs))]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    if bad:
        sys.exit("blockorder: the simulator stopped:\n" + "\n".join(bad))
    lines = sorted(l for x in out for l in x.split("\n") if l) + ["STUCK " + x for x in sorted(stuck)]
    n = sum(l.startswith("PIC ") for l in lines)
    if n + len(stuck) != len(caps):
        sys.exit("blockorder: only %d of %d pictures were counted" % (n + len(stuck), len(caps)))
    with open(a.out + "/run.txt", "w", encoding="utf-8", newline="\n") as o:
        o.write("\n".join(lines) + "\n")
    print("blockorder: %d pictures counted in %.0f s%s" % (n, time.time() - t0,
          "; %d left out, they wait for the hardware: %s" % (len(stuck), ", ".join(sorted(stuck))) if stuck else ""))


def pictures(d):
    """name -> dict of the numbers of its line PIC in d/run.txt"""
    r = {}
    for l in open(d + "/run.txt", encoding="utf-8"):
        w = l.split()
        if w[0] == "PIC":
            r[w[1]] = dict((w[i], int(w[i + 1])) for i in range(2, len(w), 2))
    return r


# ------------------------------------------------------------------------------------------------------------- order
def ranges(s):
    r, i = [], 0
    while i < len(s):
        j = i
        while j + 1 < len(s) and s[j + 1] == s[j] + 1:
            j += 1
        r.append("%d" % s[i] if i == j else "%d-%d" % (s[i], s[j]))
        i = j + 1
    return ",".join(r)


def put(path, text):
    try:
        if open(path, encoding="utf-8", newline="").read() == text:
            return 0
    except OSError:
        pass
    with open(path, "w", encoding="utf-8", newline="") as o:
        o.write(text)
    return 1


BESIDE = 0x8C000000  # a capture whose mode is an address: what runs beside the picture (captures.py, "outside")


def place(p):
    return p["mode"], p["level"], p["act"], p["char"]


def weights(pics, by_place=True):
    """how much each picture counts: every place the same (mode, level, act, character), and in it every picture by
    its share of the place's instructions, so that a heavy picture does not outweigh a light one. What runs beside the
    picture counts as if it came with one picture of every place, the mean of the places where it was taken"""
    if not by_place:
        return dict((n, 1.0) for n in pics)
    n_of = {}
    for p in pics.values():
        n_of[place(p)] = n_of.get(place(p), 0) + 1
    w = dict((n, 1e7 / p["arm"] / n_of[place(p)]) for n, p in pics.items() if p["mode"] < BESIDE)
    beside = [n for n, p in pics.items() if p["mode"] >= BESIDE]
    each = (sum(w.values()) or 1.0) / len(set(place(pics[n])[1:] for n in beside) or [0])
    w.update((n, each) for n in beside)
    return w


def load_counts(d, pics, w):
    """(address -> weighted count, (caller, callee) -> weighted calls, (branch, target) -> how often it was taken, weighted)"""
    cnt, edg, jmp = {}, {}, {}
    for n in pics:
        x, a = w[n], array.array("I")
        with open("%s/%s.cnt" % (d, n), "rb") as f:
            a.frombytes(f.read())
        for at, c in zip(a[0::2], a[1::2]):
            cnt[at] = cnt.get(at, 0.0) + c * x
        for l in open("%s/%s.edg" % (d, n)):
            p, q, c = l.split()
            k = (int(p, 16), int(q, 16))
            edg[k] = edg.get(k, 0.0) + int(c) * x
        a = array.array("I")
        with open("%s/%s.jmp" % (d, n), "rb") as f:
            a.frombytes(f.read())
        for p, q, c in zip(a[0::3], a[1::3], a[2::3]):
            jmp[p, q] = jmp.get((p, q), 0.0) + c * x
    return cnt, edg, jmp


def is_pool_load(w):
    return (w & 0x0F7F0000) == 0x051F0000 or (w & 0x0F3F0E00) == 0x0D1F0A00


def arrange(size, heat, calls):
    """the functions in the order they are to lie in memory: the heaviest calls first, a callee right behind its caller; the
    chains by their heat for each word (other ways, tried on 95 pictures: 1 to 6% more misses)"""
    chain = dict((v, [v]) for v in size)
    head = dict((v, v) for v in size)
    for (p, q), n in sorted(calls.items(), key=lambda t: (-t[1], t[0])):
        if p not in head or q not in head:
            continue
        u, v = head[p], head[q]
        if u == v or chain[u][-1] != p or v != q:
            continue
        for z in chain[v]:
            head[z] = u
        chain[u] += chain.pop(v)
    return [z for g in sorted(chain.values(), key=lambda g: (-sum(heat[z] for z in g) / max(1, sum(size[z] for z in g)), g[0])) for z in g]


def straight(x, c, keep, ways):
    """the busy blocks of the function x in the order they are to lie in: the way the game takes most from a block goes
    straight on, without a jump (the heaviest ways first); the chains that come of it with the entry's first, then the
    busiest first. c: how often each block ran; ways: (block, block) -> how often a branch led from one to the other"""
    ks = set(keep)
    w = dict((k, n) for k, n in ways.items() if k[0] in ks and k[1] in ks and k[0] != k[1] and k[1])
    jumped = {}
    for (i, j), n in ways.items():
        jumped[j] = jumped.get(j, 0.0) + n
    at = dict((b, i) for i, (b, e) in enumerate(zip(x.blocks, x.ends)) if e > b)
    for i in keep:  # who did not jump to the block that lies behind the block i came from i
        j = at.get(x.ends[i]) if x.ends[i] != x.cold else None
        if j in ks and j and j != i and c[j] - jumped.get(j, 0.0) > 1e-6 * c[j]:
            w[i, j] = w.get((i, j), 0.0) + c[j] - jumped.get(j, 0.0)
    chain = dict((i, [i]) for i in keep)
    head = dict((i, i) for i in keep)
    for (i, j), n in sorted(w.items(), key=lambda t: (-t[1], t[0])):
        u, v = head[i], head[j]
        if u != v and chain[u][-1] == i and v == j:
            for z in chain[v]:
                head[z] = u
            chain[u] += chain.pop(v)
    return chain.pop(0) + [i for g in sorted(chain.values(), key=lambda g: (-max(c[i] for i in g), g[0])) for i in g]


OLDER = {}


def older(d, obj):
    """hash -> blocks to keep, from the earlier order's file of an object"""
    if obj not in OLDER:
        r = OLDER[obj] = {}
        try:
            for l in open("%s/%s.txt" % (d, obj), encoding="utf-8"):
                w = l.split()
                if w and w[0] != "#":
                    b = [v.split("-") for v in w[2].split(",")]
                    r[w[0]] = [i for v in b for i in range(int(v[0]), int(v[-1]) + 1)]
        except OSError:
            pass
    return OLDER[obj]


def one_order(a, elf, counts):
    """the order of one program from its counts: (the program, object -> [(function, blocks to keep)], the functions'
    order, address -> function, function -> blocks to keep, a line for the log)"""
    P = Program(elf)
    cnt, edg, jmp, inside, calls_in = {}, {}, {}, {}, {}  # (inside, calls_in: of the pictures alone, without what runs beside them)
    npics = ntest = 0
    for d in counts:
        pics = pictures(d)
        allp = sorted(pics)
        test = set(allp[i] for i in range(0, len(allp), a.test)) if a.test else set()
        if a.without:
            test |= set(n for n in allp if re.search(a.without, "%s mode%d level%d act%d char%d." % ((n,) + place(pics[n]))))
        pics = dict((n, pics[n]) for n in allp if n not in test)
        npics, ntest = npics + len(pics), ntest + len(test)
        w = weights(pics, not a.raw)
        for beside in (False, True):
            one = load_counts(d, [n for n in pics if (pics[n]["mode"] >= BESIDE) == beside], w)
            for total, more in zip((cnt, edg, jmp, inside, calls_in), one if beside else one + one[:2]):
                for k, n in more.items():
                    total[k] = total.get(k, 0.0) + n

    owner = {}  # start of a function (or of its cold part) -> its Fn, or its address when it has no marks
    for x in P.fns:
        owner[x.at] = x
        if x.cold:
            owner[x.cold] = x
    ways = {}  # function -> (block, block) -> how often a branch led from one to the other
    bs = sorted(((b, e, x, i) for x in P.fns for i, (b, e) in enumerate(zip(x.blocks, x.ends)) if e > b), key=lambda t: t[0])
    b0 = [t[0] for t in bs]
    for (p, q), n in jmp.items():
        u, v = bs[bisect.bisect_right(b0, p) - 1], bs[bisect.bisect_right(b0, q) - 1]
        if u[2] is v[2] and u[0] <= p < u[1] and q == v[0]:
            m = ways.setdefault(u[2].at, {})
            m[u[3], v[3]] = m.get((u[3], v[3]), 0.0) + n
    files, hot, size, heat = {}, {}, {}, {}
    nblk = ncold = whot = wall = 0
    for x in P.fns:
        c = [cnt.get(b, 0.0) if e > b else None for b, e in zip(x.blocks, x.ends)]
        # a block without code goes with the one behind it
        for i in range(len(c) - 1, -1, -1):
            if c[i] is None:
                c[i] = c[i + 1] if i + 1 < len(c) else 0.0
        if not any(c):
            continue
        calls = max(c[0], 1e-9)
        keep = [i for i in range(len(c)) if i == 0 or c[i] > a.rare * calls]
        if not a.no_straight:
            keep = straight(x, c, keep, ways.get(x.at, {}))
        hot[x.at] = keep
        files.setdefault(x.obj, []).append((x, keep))
        length = [P.code(b, e) for b, e in zip(x.blocks, x.ends)]
        words = sum(length[i] for i in keep)
        whot += words
        wall += sum(length)
        nblk += len(c)
        ncold += len(c) - len(keep)
        size[x.at] = words
        heat[x.at] = sum(c[i] * length[i] for i in keep)
    nold = 0
    for x in P.fns if a.older else ():
        keep = older(a.older, x.obj).get(x.hash) if x.at not in hot else None
        if keep and max(keep) < len(x.blocks):
            hot[x.at] = keep
            files.setdefault(x.obj, []).append((x, keep))
            size[x.at] = sum(P.code(x.blocks[i], x.ends[i]) for i in keep)
            heat[x.at] = 0.0
            nold += 1

    # the functions: each behind the one that calls it most
    fold, fold_in = {}, {}
    for calls, f in ((edg, fold), (calls_in, fold_in)):
        for (p, q), n in calls.items():
            p, q = (owner[v].at if v in owner else v for v in (p, q))
            if p != q:
                f[p, q] = f.get((p, q), 0.0) + n
    for v in set(v for k in fold for v in k):  # library functions: whole
        if v not in size and v in P.syms and v not in owner:
            size[v] = (P.syms[v][1] + 3) >> 2
            heat[v] = cnt.get(v, 0.0) * size[v]
    # the picture's functions among themselves, then those that only run beside it: mixed, the pictures miss up to 5% more
    mine = {}
    for v in size:
        x = owner.get(v)
        n = sum(inside.get(x.blocks[i], 0.0) * P.code(x.blocks[i], x.ends[i]) for i in hot[v]) if x is not None else inside.get(v, 0.0) * size[v]
        if n:
            mine[v] = n
    seq = arrange(dict((v, size[v]) for v in size if v in mine), mine, fold_in)
    seq += arrange(dict((v, size[v]) for v in size if v not in mine), heat, fold)
    return P, files, seq, owner, hot, ("%d pictures counted%s; %d functions ran (%d of them of libraries): %d of their %d blocks stay, %d of %d KB of code%s"
           % (npics, ", %d left out" % ntest if ntest else "", len(seq) - nold, len(seq) - len(hot), nblk - ncold, nblk, whot * 4 >> 10, wall * 4 >> 10,
              "; %d more as in the earlier order" % nold if nold else ""))


def order(a):
    os.makedirs(a.out, exist_ok=True)
    changed, lines = 0, {}
    programs = [("functions.ld", a.elf, a.counts)] + ([("functions-hwtest.ld", a.hwtest[0], a.hwtest[1:])] if a.hwtest else [])
    for name, elf, counts in programs:
        P, files, seq, owner, hot, said = one_order(a, elf, counts)
        print("blockorder: %s: %s" % (name, said))
        for obj, fs in files.items():  # the first program's order holds for a function that both have
            m = lines.setdefault(obj, {})
            for x, k in fs:
                m.setdefault((x.name, x.hash), "%s %d %s  # %s\n" % (x.hash, len(x.blocks), ranges(k), x.name))
        L = ["  /* CODE-ORDER-BEGIN: tools/layout/blockorder.py, %d functions; made from the game, never commit */" % len(seq)]
        L += ["  *%s.o(.text.%s)" % (owner[v].obj, owner[v].name) if v in owner else "  *(.text.%s)" % P.syms[v][0] for v in seq]
        L += ["  *%s.o(.coldtext.%s)" % (owner[v].obj, owner[v].name) for v in seq if v in owner]
        L += ["  /* CODE-ORDER-END */"]
        changed += put(a.out + "/" + name, "\n".join(L) + "\n")
        if a.map and name == "functions.ld":
            trial(P, a, seq, owner, hot)
    head_line = "# tools/layout/blockorder.py: made from the game, never commit. hash blocks kept # function\n"
    for f in glob.glob(glob.escape(a.out) + "/*.txt"):  # an object without counts keeps an empty order
        if os.path.splitext(os.path.basename(f))[0] not in lines:
            changed += put(f, head_line)
    for obj, m in lines.items():
        changed += put("%s/%s.txt" % (a.out, obj), head_line + "".join(m[k] for k in sorted(m)))
    print("blockorder: %d files changed in %s" % (changed, a.out))


def trial(P, a, seq, owner, hot):
    """where every code word would stand: the hot parts one behind the other with room for their constants, all else far away"""
    m = array.array("I", range(TEXT_LO, TEXT_HI, 4))
    far = 0x40000000
    for i in range(len(m)):
        m[i] += far
    cur = TEXT_LO
    for v in seq:
        x = owner.get(v)
        parts = [(x.blocks[i], x.ends[i]) for i in hot[v]] if x is not None else [(v, v + P.syms[v][1] + 3 & ~3)]
        lits = set()
        for b, e in parts:
            for p in range(b, e, 4):
                if x is not None and P.isdata[(p - P.lo) >> 2]:
                    continue
                m[(p - TEXT_LO) >> 2] = cur
                cur += 4
                w = P.text[(p - P.lo) >> 2]
                if x is not None and is_pool_load(w):
                    o = (w & 0xFF) * 4 if w & 0x08000000 else w & 0xFFF
                    lits.add(P.text[(p + 8 + (o if w & 0x00800000 else -o) - P.lo) >> 2])
        cur += 4 * len(lits)
        cur = cur + 3 & ~3
    with open(a.map, "wb") as o:
        m.tofile(o)
    print("blockorder: the trial layout has %d KB in its busy part" % ((cur - TEXT_LO) >> 10))


# ------------------------------------------------------------------------------------------------------------- compare
def ends(d):
    """name -> the hashes of the state in which the picture ended"""
    return dict(l.rstrip("\n").split(" ", 2)[1:] for l in open(d + "/run.txt", encoding="utf-8") if l.startswith("END "))


def compare(a):
    A, B = pictures(a.before), pictures(a.after)
    both = sorted(set(A) & set(B))
    x, y = ends(a.before), ends(a.after)
    other = [n for n in both if x[n] != y[n]]
    groups = {}
    for n in both:
        groups.setdefault(group(n, A[n]), []).append(n)
    print("%-26s %5s %9s %9s %7s %9s" % ("", "pics", "misses", "misses", "", "branches"))
    for g in sorted(groups) + ["all"]:
        ns = groups.get(g, both)
        q = [sum(X[n][k] for n in ns) / len(ns) for k in ("im2", "taken") for X in (A, B)]
        print("%-26s %5d %9.0f %9.0f %6.1f%% %+8.1f%%" % (g, len(ns), q[0], q[1], 100 * (q[1] / q[0] - 1), 100 * (q[3] / q[2] - 1)))
    print("blockorder: %d of %d pictures end in the same state (main RAM, registers, floats)%s"
          % (len(both) - len(other), len(both), "; NOT: " + ", ".join(other[:10]) if other else ""))
    if other or not both or len(A) != len(B):
        sys.exit("blockorder: the two programs did not compute the same pictures")


def group(name, p):
    return re.sub(r"_\d+$", "", name)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="what", required=True)
    s = sub.add_parser("count")
    s.add_argument("--elf", required=True)
    s.add_argument("--caps", nargs="+", required=True)
    s.add_argument("--out", required=True)
    s.add_argument("--jobs", type=int, default=2)
    s.add_argument("--hurry", action="store_true", help="the simulators at normal priority, not below it")
    s.add_argument("--sim")
    s.add_argument("--map", action="append")
    s.add_argument("--words", action="store_true", help="count every code word, not only the blocks' first (a program without marks)")
    s.add_argument("--ends", action="store_true", help="write the end states instead of the counts")
    s.add_argument("--places", type=int, default=0)
    s.add_argument("--set", action="append", metavar="NAME=VALUE")
    s = sub.add_parser("order")
    s.add_argument("--elf", required=True)
    s.add_argument("--counts", nargs="+", required=True)
    s.add_argument("--hwtest", nargs="+", metavar="ELF_THEN_COUNTS")
    s.add_argument("--out", required=True)
    s.add_argument("--older")
    s.add_argument("--map")
    s.add_argument("--rare", type=float, default=0.05)
    s.add_argument("--test", type=int, default=0)
    s.add_argument("--without")
    s.add_argument("--raw", action="store_true")
    s.add_argument("--no-straight", action="store_true")
    s = sub.add_parser("compare")
    s.add_argument("--before", required=True)
    s.add_argument("--after", required=True)
    a = ap.parse_args()
    localenv.load()
    {"count": count, "order": order, "compare": compare}[a.what](a)


if __name__ == "__main__":
    main()
