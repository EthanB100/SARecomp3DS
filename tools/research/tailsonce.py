#!/usr/bin/env python3
"""tailsonce.py - the pictures of a run with Tails drawn once (config tails_once) against those of the game's own way.

usage: python -I tools/research/tailsonce.py ALL.bin ONCE.bin [--show N]
Both files are the PC runner's (SA_TAILS_LISTS=path; source/platform/host/tailscheck.c): every picture's triangles in the
order the game gave them, ALL.bin of the run that draws everything, ONCE.bin of the same run with SA_TAILS_ONCE=1.

Every picture of ONCE must be the one of ALL without some see-through triangles, the others in the same order; and each of
those taken out must lie, corner for corner, on a triangle of ONCE that hides what is behind it and comes before it, with the
same texture and the same colour but for its alpha: a solid one, or one of the see-through list with a full alpha. Prints the number of pictures, how many differ, the triangles taken out, and every fault.
Exit code: 0 when all of that holds, 1 when not, 2 when a file cannot be read."""
import struct
import sys
from array import array

HEAD = struct.Struct("<8I")


def pictures(path):
    with open(path, "rb") as f:
        while True:
            h = f.read(HEAD.size)
            if not h:
                return
            if len(h) < HEAD.size or h[:4] != b"TOT1":
                sys.exit("tailsonce.py: %s: not a file of SA_TAILS_LISTS, or cut short" % path)
            _, frame, field, solid, punch, trans, rest, _ = HEAD.unpack(h)
            n = solid + punch + trans
            a = array("I")
            b = f.read(n * 8)
            if len(b) < n * 8:
                sys.exit("tailsonce.py: %s: cut short" % path)
            a.frombytes(b)
            yield frame, field, solid, punch, trans, rest, a


def main():
    av = sys.argv[1:]
    show = 5
    if "--show" in av:
        i = av.index("--show")
        show = int(av[i + 1])
        del av[i:i + 2]
    if len(av) != 2 or av[0] in ("-h", "--help"):
        print(__doc__)
        return 2
    n = differ = out = tris = bare = 0
    faults = []
    b_it = pictures(av[1])
    most = 0
    for a in pictures(av[0]):
        b = next(b_it, None)
        if b is None:
            faults.append("picture %d: the second file has no more" % n)
            break
        n += 1
        where = "picture %d (field %d)" % (n - 1, a[1])
        if (a[1], a[2], a[3], a[5]) != (b[1], b[2], b[3], b[5]):
            faults.append("%s: another field, number of solid triangles or registers" % where)
            continue
        tris += len(a[6]) // 2
        if a[6] == b[6]:
            continue
        differ += 1
        first = 2 * (a[2] + a[3])
        if a[6][:first] != b[6][:first]:
            faults.append("%s: the solid triangles differ" % where)
            continue
        af, ap, bf = a[6][first::2], a[6][first + 1::2], b[6][first::2]
        hides = set(a[6][1:2 * a[2]:2])
        j, gone, lost = 0, 0, 0
        for i in range(len(af)):
            if j < len(bf) and af[i] == bf[j]:
                j += 1
                if ap[i] & 1:
                    hides.add(ap[i])
                continue
            gone += 1
            if ap[i] | 1 not in hides:
                lost += 1
        if j != len(bf):
            faults.append("%s: a see-through triangle that the game's own way has not, or another order" % where)
            continue
        out += gone
        most = max(most, gone)
        if lost:
            bare += lost
            faults.append("%s: %d of %d triangles taken out lie on none that hides them and shows the same" % (where, lost, gone))
    if next(b_it, None) is not None:
        faults.append("the first file has no more after picture %d" % n)
    if not tris:
        faults.append("no pictures")
    for x in faults[:show]:
        print("  " + x)
    print("tails once: %s: %d pictures, %d of them with fewer triangles, %d of %d triangles taken out (most in one: %d), %d faults%s" %
          ("OK" if not faults else "FAILED", n, differ, out, tris, most, len(faults),
           ", %d triangles bare" % bare if bare else ""))
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())
