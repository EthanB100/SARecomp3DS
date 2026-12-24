#!/usr/bin/env python3
"""What of the whole functions the shadow run has compared with the interpreter.

usage: python tools/test/whole_cover.py [--image postpal-main-ram.bin] [--list LIST] [--natives FILE] [--missing] COVER...
  COVER     files of SA_WHOLE_COVER (source/platform/host/wholecheck.c), of any number of runs of the same set
  --missing every instruction and every side of a branch that no compared call took, by function
Counted are the ways out (every test at which a function may leave: how many were taken) and the instructions that the
generator translates (tools/recomp/sh4gen_whole.py decodes the list again), for a conditional branch both its sides, and how
many instructions loaded a word that a bent call had changed (constants of the code are never changed). One line a function,
the total at the end. Exit 1 while an instruction, a side or a way out is missing.
docs/TESTING.md "Whole functions"."""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(os.path.dirname(HERE), 'recomp')
sys.path.insert(0, TOOLS)
import sh4gen_whole as gw  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--image')
    ap.add_argument('--list', default=os.path.join(TOOLS, 'whole_functions.txt'))
    ap.add_argument('--natives', default=os.path.join(TOOLS, 'whole_natives.txt'))
    ap.add_argument('--missing', action='store_true')
    ap.add_argument('cover', nargs='+')
    a = ap.parse_args()
    ran, taken, passed, bent, ways = set(), set(), set(), set(), {}
    for path in a.cover:
        with open(path, encoding='ascii') as f:
            for line in f:
                w = line.split()
                if w[0] == 'way':       # number, where the code goes on, kind, function, how often it was taken
                    k = tuple(w[1:5])
                    ways[k] = ways.get(k, 0) + int(w[5])
                    continue
                pc = int(w[0], 16)
                ran.add(pc)
                if 'taken' in w:
                    taken.add(pc)
                if 'passed' in w:
                    passed.add(pc)
                if 'bent' in w:
                    bent.add(pc)
    listed = gw.Listed(*gw.read_list(a.list))
    files = gw.Files(gw.Game(a.image or gw.find_image()), listed, gw.read_natives(a.natives))
    total, have, tsides, hsides = 0, 0, 0, 0
    never = {}
    for k, n in ways.items():
        if not n:
            never.setdefault(int(k[3], 16), []).append('%s/%s' % (k[1], k[2]))
    for e in sorted(files.made):
        nodes = {pc: nd for pc, nd in files.made[e].nodes.items() if nd.kind != 'inside'}
        cond = [pc for pc, nd in nodes.items() if nd.kind == 'cond']
        gone = sorted(set(nodes) - ran)
        no_t, no_p = sorted(pc for pc in cond if pc not in taken), sorted(pc for pc in cond if pc not in passed)
        n, sides = len(nodes), 2 * len(cond)
        got = sides - len(no_t) - len(no_p)
        total, have, tsides, hsides = total + n, have + n - len(gone), tsides + sides, hsides + got
        print('%08X  instructions %4d of %4d, sides of branches %3d of %3d, loads bent %3d%s' % (
            e, n - len(gone), n, got, sides, len(bent & set(nodes)), '' if gone or got < sides else '  all'))
        if a.missing and (gone or got < sides):
            runs = []
            for pc in gone:             # stretches
                if runs and pc <= runs[-1][1] + 4:
                    runs[-1][1] = pc
                else:
                    runs.append([pc, pc])
            for lo, hi in runs:
                print('    never: %08X%s' % (lo, '' if lo == hi else ' to %08X' % hi))
            for pc in cond:
                if pc in ran and (pc in no_t or pc in no_p):
                    print('    %08X: never %s' % (pc, 'taken' if pc in no_t else 'passed'))
        if a.missing and e in never:
            print('    ways out never taken (where, kind): %s' % ' '.join(never[e]))
    print('whole-cover: functions %d, instructions %d of %d (%.1f%%), sides of branches %d of %d (%.1f%%), loads bent %d' % (
        len(files.made), have, total, 100.0 * have / max(total, 1), hsides, tsides, 100.0 * hsides / max(tsides, 1), len(bent)))
    if ways:
        print('whole-cover: ways out %d, taken %d' % (len(ways), sum(n > 0 for n in ways.values())))
    return 0 if have == total and hsides == tsides and not never else 1


if __name__ == '__main__':
    sys.exit(main())
