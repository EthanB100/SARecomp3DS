#!/usr/bin/env python3
"""vsh_corner_check.py - corners without a finite place, through every vertex program that draws the game's corners.

usage: python -I tests/vsh_corner_check.py CHECKOUT|PROGRAM.v.pica...     (a checkout: source/platform/3ds/pvr_*.v.pica)

The chip of a console never finishes a picture with a corner whose place is not a number or infinite (the freeze in Emerald
Coast; pvr_gpu.v.pica's head), and the game sends such corners: a few in Emerald Coast, up to 16 triangles at every hit on
Perfect Chaos. The vertex programs are the only guard, for pictures drawn from triangles and by index alike. This check
runs the programs' own text, instruction by instruction, in the chip's number format (1 sign, 7 exponent and 16 mantissa
bits), on corners with mixtures of broken and extreme x, y and z, and asks:

  1. the place that comes out is finite, w > 0, and x, y and z are inside what the format holds with room to spare;
  2. a corner whose x or y is not a number lands at the middle, behind the far plane (z / w = 1e6): of its triangles nothing
     is seen;
  3. the fog coordinate is finite too.

Two readings of the chip's 0 * infinity (0, as measured by others, and not a number) and both ways of rounding the vertex
array's float32 are tried: the guard must not lean on either. Then every instruction of the guard is made one that lets its
value through, one at a time: the check must find each of these faults. Texture coordinates are passed on as they are, as
they always were.
"""
import glob
import itertools
import math
import os
import re
import struct
import sys

NAN, INF = float("nan"), float("inf")
MAX = (2.0 - 2.0 ** -16) * 2.0 ** 63
near = True      # round to the nearest value of the format; False: cut off
zero_inf = 0.0   # what 0 * infinity gives


def f24(v):
    """v in the chip's format: nothing smaller than 2^-62, nothing larger than MAX."""
    if v != v or v in (INF, -INF) or v == 0.0:
        return v
    m, e = math.frexp(abs(v))  # m in [.5, 1)
    if e - 1 < -62:
        return math.copysign(0.0, v)
    n = m * 2.0 ** 17
    n = float(round(n)) if near else math.floor(n)
    r = math.ldexp(n, e - 17)
    return math.copysign(r if r <= MAX else INF, v)


def mul(a, b):
    if (a in (INF, -INF) and b == 0.0) or (b in (INF, -INF) and a == 0.0):
        return zero_inf
    return f24(a * b)


def add(a, b):
    return f24(a + b)


class Program:
    """The text of one program: constants, uniforms and the instructions between .proc main and end."""

    def __init__(self, text):
        self.const, self.arrays, self.alias, self.outs, self.code = {}, {}, {}, {}, []
        inside, regs = False, []
        for no, line in enumerate(text.split("\n"), 1):
            s = line.split(";")[0].strip()
            if not s:
                continue
            if m := re.fullmatch(r"\.constf (\w+)\((.*)\)", s):
                self.const[m[1]] = [f24(float(x)) for x in m[2].split(",")]
            elif m := re.fullmatch(r"\.fvec (\w+)(?:\[(\d+)\])?", s):
                self.arrays[m[1]] = int(m[2] or 1)
            elif m := re.fullmatch(r"\.out +(\w+|-) +(\w+)(?: +o(\d)\.([xyzw]+))?", s):  # oN.mask: a part of the Nth register
                if m[1] != "-":
                    regs.append(m[1])
                name = m[1] if m[3] is None else regs[int(m[3])]
                assert m[1] in ("-", name), "line %d: %s is not register %s" % (no, m[1], m[3])
                self.outs[m[2]] = name, ["xyzw".index(c) for c in (m[4] or "xyzw")]
            elif m := re.fullmatch(r"\.alias (\w+)\s+(\w+)", s):
                self.alias[m[1]] = m[2]
            elif s == ".proc main":
                inside = True
            elif s == "end":
                inside = False
            elif inside:
                op, rest = s.split(None, 1)
                a = [x.strip() for x in rest.split(",")]
                self.code.append((no, op, self.dest(a[0]), [self.source(x) for x in a[1:]]))
            elif s != ".end":
                raise SystemExit("line %d is not understood: %s" % (no, s))
        assert self.code and set(self.outs) >= {"position", "texcoord1"}, "no program found"

    def dest(self, s):
        name, _, mask = s.partition(".")
        return name, ["xyzw".index(c) for c in (mask or "xyzw")]

    def source(self, s):
        m = re.fullmatch(r"(-?)(\w+)(?:\[(a0\.x)\])?(?:\.([xyzw]+))?", s)
        assert m, "operand not understood: " + s
        swz = m[4] or "xyzw"
        swz += swz[-1] * (4 - len(swz))  # the assembler repeats the last component
        return m[1] == "-", self.alias.get(m[2], m[2]), bool(m[3]), ["xyzw".index(c) for c in swz]

    def run(self, uni, attr):
        reg = {"v%d" % i: list(a) for i, a in enumerate(attr)}
        a0 = 0

        def get(src):
            neg, name, indexed, swz = src
            if name in self.arrays:
                row = uni[name][a0 if indexed else 0] if (not indexed or 0 <= a0 < self.arrays[name]) else None
                assert row is not None, "%s[%d] does not exist" % (name, a0)
            else:
                row = self.const.get(name) or reg[name]
            v = [row[k] for k in swz]
            return [-x for x in v] if neg else v

        for no, op, (name, mask), srcs in self.code:
            s = [get(x) for x in srcs]
            if op == "mov":
                r = s[0]
            elif op == "add":
                r = [add(a, b) for a, b in zip(*s)]
            elif op == "mul":
                r = [mul(a, b) for a, b in zip(*s)]
            elif op == "mad":
                r = [add(mul(a, b), c) for a, b, c in zip(*s)]
            elif op == "max":  # not a number: the second source
                r = [a if a > b else b for a, b in zip(*s)]
            elif op == "min":
                r = [a if a < b else b for a, b in zip(*s)]
            elif op == "sge":
                r = [1.0 if a >= b else 0.0 for a, b in zip(*s)]
            elif op == "slt":
                r = [1.0 if a < b else 0.0 for a, b in zip(*s)]
            elif op == "rcp":
                x = s[0][0]
                r = [NAN if x != x else math.copysign(INF, x) if x == 0.0 else f24(1.0 / x)] * 4
            elif op in ("dp3", "dp4"):
                t = 0.0
                for a, b in list(zip(*s))[: int(op[2])]:
                    t = add(t, mul(a, b))
                r = [t] * 4
            elif op == "flr":
                r = [x if x != x or x in (INF, -INF) else float(math.floor(x)) for x in s[0]]
            elif op == "mova":
                x = s[0][0]
                assert x == x and abs(x) < 128, "line %d: an address that is no small number: %r" % (no, x)
                a0 = int(x)
                continue
            else:
                raise SystemExit("line %d: the instruction %s is not known here" % (no, op))
            d = reg.setdefault(name, [NAN] * 4)
            for k in mask:
                d[k] = r[k]
        return {sem: [reg[name][k] for k in part] for sem, (name, part) in self.outs.items()}


def to32(v):
    try:
        return struct.unpack("<f", struct.pack("<f", v))[0]
    except OverflowError:
        return math.copysign(INF, v)


def uniforms(p, zlo, zhi, wide, dens, eye, stereo):
    """As pvr_c3d.c sets them: the depth range from the finite z of the picture's corners, the picture's place on the screen."""
    zmin = zlo if zlo > 0.0 else 0.0
    span = to32(zhi - zmin)
    zscale = to32(0.98 / span) if span > 0.0 else 0.0
    w, x0 = (400.0, 0.0) if wide else (320.0, 40.0)
    u = {
        "xform": [[-(w / 200) / 640, -2.0 / 480, zscale, -zmin]],
        "kpos": [[1.0, 1 - x0 / 200, 1e-6, 1 / 765.0]],
        "fogp": [[dens, 1.0, 255.9999, 0.0]],
        "octv": [[16.0 / 2 ** e, 16.0 * e, 0.0, 0.0] for e in range(8)],
        "fogt": [[(r % 7) / 7.0, 0.01, (r % 5) / 5.0, -0.01] for r in range(65)],
        "stereo": [stereo],
        "eye": [[eye, 0.0, 0.0, 0.0]],
    }
    return {k: [[f24(to32(x)) for x in row] for row in u[k]] for k in p.arrays}


PLACES = [NAN, INF, -INF, 0.0, -0.0, 1e-45, -1e-39, 0.25, 320.0, -62400.0, 1e6, -2.5e8, 1e12, 3.4e38, -3.4e38]
DEPTHS = [NAN, INF, -INF, 0.0, -0.0, -1.0, -3e38, 1e-45, 1e-20, 1e-7, 1e-6, 0.02, 1.0, 9.9e5, 1e6, 3e7, 1e19, 3.4e38]
FEW = [NAN, INF, -INF, 320.0, -62400.0, 3.4e38]  # the places for all but the first depth range
RANGES = [(0.001, 0.9), (0.0, 1.0), (1e-7, 1e30), (0.5, 0.5), (0.02, 1e6)]
# the picture's class vectors of a 3D pair (core/video/pvr_s3d.h): none, the world, at infinity
STEREO = [(0.0, [0.0] * 4), (1.0, [-0.03, -2.0, -1.5, 0.0]), (-1.0, [-0.03, -2.0, -1.5, 0.0]), (1.0, [-0.05, 0.0, 0.0, 0.0])]


def check(text, first_only=False):
    """(corners tried, faults, the first one as text)."""
    global near, zero_inf
    p = Program(text)
    n, bad, first = 0, 0, ""
    eyes = STEREO if "stereo" in p.arrays else STEREO[:1]
    for near, zero_inf, (zlo, zhi), (eye, st) in itertools.product((True, False), (0.0, NAN), RANGES, eyes):
        u = uniforms(p, zlo, zhi, n % 2 == 0, (1.0, 0.0, 40.0)[n % 3], eye, st)
        at = PLACES if zlo == RANGES[0][0] else FEW
        for x, y, z in itertools.product(at, at, DEPTHS):
            n += 1
            attr = [[f24(to32(v)) for v in (x, y, z, 1.0)], [0.5, 0.5, 0.0, 1.0], [255.0] * 4, [0.0] * 4]
            why = ""
            try:
                out = p.run(u, attr)
                q, t = out["position"], out["texcoord1"]
                if any(v != v or abs(v) > 1e13 for v in q):
                    why = "the place is not finite or too large"
                elif not q[3] > 0.0:
                    why = "w is not above 0"
                elif (x != x or y != y) and not (q[0] == 0.0 and q[1] == 0.0 and q[2] >= 0.99e6 * q[3]):
                    why = "a corner without a place is not behind the far plane"
                elif any(v != v or abs(v) > 1e6 for v in t[:2]):
                    why = "the fog coordinate is not finite"
            except AssertionError as e:
                q, why = None, str(e)
            if why:
                bad += 1
                first = first or "x %r y %r z %r: %s (%r)" % (x, y, z, why, q)
                if first_only:
                    return n, bad, first
    return n, bad, first


# the guard's own instructions, as they stand in the programs, and what lets the value through instead
GUARD = [
    ("max r0, inpos.zzzz, r7.zzzz", "mov r0, inpos.zzzz"), ("min r0, r0, r15.zzzz", ""),
    ("sge r9.xy, r4.xyyy, r4.xyyy", "mov r9.xy, kc.wwww"), ("min r9.x, r9.xxxx, r9.yyyy", ""),
    ("max r4.xy, r4.xyyy, r15.yyyy", ""), ("min r4.xy, r4.xyyy, r15.xxxx", ""), ("mul r4.xyz, r4.xyzz, r9.xxxx", ""),
    ("mad r4.z, r9.yyyy, r15.zzzz, r4.zzzz", ""), ("max r6, r6, r8.yyyy", ""), ("min r6, r6, r8.zzzz", ""),
]


def main():
    files = [f for a in sys.argv[1:] for f in (sorted(glob.glob(a + "/source/platform/3ds/pvr_*.v.pica")) if os.path.isdir(a) else [a])]
    if not files:
        raise SystemExit(__doc__)
    fails, tried, found = 0, 0, 0
    for f in files:
        text = open(f, encoding="utf-8").read()
        n, bad, first = check(text)
        tried += n
        if bad:
            fails += 1
            print("FAIL %s: %d of %d corners are not safe; the first: %s" % (f, bad, n, first))
        for g, instead in GUARD:
            hurt, k = re.subn(r"(?m)^\s*" + re.escape(g) + r"\b.*$", instead, text)
            if k != 1:
                fails += 1
                print("FAIL %s: the guard's instruction '%s' is there %d times" % (f, g, k))
            elif not check(hurt, True)[1]:
                fails += 1
                print("FAIL %s: without the instruction '%s' the check finds nothing" % (f, g))
            else:
                found += 1
    print("vsh_corner: %d programs, %d corners through them, all finite, those without a place behind the far plane; %d of %d planted"
          " faults found, %d failed" % (len(files), tried, found, len(GUARD) * len(files), fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
