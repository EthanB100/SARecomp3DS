#!/usr/bin/env python3
"""Static check for compile-time folding of rounding-dependent floating-point operations.

usage: python -I tools/recomp/fpfold_check.py [--out DIR] FILE.c [FILE.c ...]

Compiles each generated file (source/recomp/*.c) for the 3DS with the Makefile's flags, once as is and
once with -frounding-math, and compares, per function, the floating-point operations whose result
depends on the rounding mode (vadd, vsub, vmul, vnmul, vdiv, vsqrt, vmla/vmls (two roundings each),
vcvt from integers or between precisions). -frounding-math forbids the compiler to evaluate such an
operation at compile time; a function with fewer roundings in the normal build had one folded, in the
compiler's round-to-nearest, where the guest runs round-to-zero (sh4gen_v2.py's module doc: constant
FPU operations). Code motion that -frounding-math also restricts (FP operations across calls) changes no
count. Prints the functions that differ; the exit code is their number (capped at 255). A hit needs a
look at the two disassemblies: identical arithmetic in a v2 block's two FPU-mode copies may be computed
once in the normal build (hoisted above the FPSCR test) and twice with -frounding-math, which lowers the
count without folding anything (B_8C02D278, 1/sqrt of a dot product, is such a case).

Found once: v2 block B_8C10FB7E (ftrc, then float of FPUL) folded float(0x7FFFFFFF) on the
saturated path of ftrc_val; sh4_ops.h now hides those constants. Run it on the function tier's files
(recomp_fblocks_*.c) after every regeneration with --funcs, and on block files when templates change.
Needs devkitARM (DEVKITARM, default C:/devkitPro/msys2/opt/devkitpro/devkitARM).
"""
import collections
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
BIN = None
for d in (os.environ.get("DEVKITARM", ""), "C:/devkitPro/msys2/opt/devkitpro/devkitARM", "/opt/devkitpro/devkitARM"):
    if d and os.path.isdir(os.path.join(d, "bin")):
        BIN = os.path.join(d, "bin")
        break
FLAGS = ["-g0", "-w", "-O3", "-mword-relocations", "-ffunction-sections", "-fomit-frame-pointer", "-std=gnu11",
         "-ffp-contract=off", "-march=armv6k", "-mtune=mpcore", "-mfloat-abi=hard", "-mtp=soft", "-marm",
         "-I" + os.path.join(ROOT, "source"), "-D__3DS__",
         # the generated files include "../core/sh4_ops.h": found from here when they are not in source/recomp
         "-I" + os.path.join(ROOT, "source", "recomp")]
# FPFOLD_CFLAGS="-DSA_FAST_BUILD -DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS": more compiler flags (the fast set's files
# are compiled with them; with the links the block files contain RECOMP_LINK)
FLAGS += os.environ.get("FPFOLD_CFLAGS", "").split()
FPOP = re.compile(r"^(vadd|vsub|vmul|vnmul|vdiv|vsqrt|vmla|vmls|vnmla|vnmls)\.f(32|64)\b|^vcvt\.f(32|64)\.(s32|u32|f32|f64)\b")


def tool(name):
    for ext in (".exe", ""):
        p = os.path.join(BIN or "", "arm-none-eabi-" + name + ext)
        if BIN and os.path.isfile(p):
            return p
    return "arm-none-eabi-" + name


def roundings(obj):
    d = subprocess.run([tool("objdump"), "-d", "--no-show-raw-insn", obj], capture_output=True, text=True).stdout
    out, cur = collections.defaultdict(collections.Counter), None
    for line in d.splitlines():
        m = re.match(r"^[0-9a-f]+ <(\w+)>:", line)
        if m:
            cur = m.group(1)
            continue
        if cur and "\t" in line:
            ins = line.split("\t", 1)[1].strip()
            if FPOP.match(ins):
                out[cur][ins.split()[0]] += 1
    return out


def total(c):
    return sum(v * (2 if k.startswith(("vmla", "vmls", "vnmla", "vnmls")) else 1) for k, v in c.items())


def main():
    args = sys.argv[1:]
    out = os.path.join(ROOT, "build", "fpfold")
    if args[:1] == ["--out"]:
        out, args = args[1], args[2:]
    if not args or args[0] in ("-h", "--help"):
        print(__doc__)
        return 0
    os.makedirs(out, exist_ok=True)
    bad = 0
    for src in args:
        res = []
        # a file of the untimed set (sh4recomp.py --untimed: SH4GEN_ABI with bit 0x100; --slices: bit 0x200) builds
        # only with -DSA_FAST_UNTIMED (and -DSA_FAST_SLICES)
        with open(src, encoding="utf-8") as fh:
            head = fh.read(512)
        m = re.search(r"#define SH4GEN_ABI (\d+)", head)
        abi = int(m.group(1)) if m else 0
        build = (["-DSA_FAST_UNTIMED", "-DSA_FAST_SLICES"] if abi & 0x200 else ["-DSA_FAST_UNTIMED"] if abi & 0x100
                 else [])
        if "#define SH4GEN_LINKS 1" in head:   # a set made with --links builds with its direct links (build.sh, run_host.sh)
            build = build + ["-DSA_FAST_LINKS"]
        for extra in ([], ["-frounding-math"]):
            obj = os.path.join(out, os.path.basename(src) + ("_rm" if extra else "") + ".o")
            r = subprocess.run([tool("gcc")] + FLAGS + build + extra + ["-c", src, "-o", obj], capture_output=True, text=True)
            if r.returncode:
                print(r.stderr[-2000:])
                return 255
            res.append(roundings(obj))
        a, b = res
        nf = 0
        for f in sorted(set(a) | set(b)):
            if total(a[f]) < total(b[f]):
                diff = {k: (a[f][k], b[f][k]) for k in set(a[f]) | set(b[f]) if a[f][k] != b[f][k]}
                print("%s %s: FOLDED (normal / -frounding-math: %s)" % (os.path.basename(src), f, diff))
                nf += 1
        print("%s: %d functions, %d with a folded rounding-dependent operation" % (os.path.basename(src), len(set(a) | set(b)), nf))
        bad += nf
    return min(bad, 255)


if __name__ == "__main__":
    sys.exit(main())
