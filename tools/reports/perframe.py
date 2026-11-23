"""perframe.py - per-component ms per frame from the perf: lines of 3DS logs (sh4, sound worker, render,
present, GPU wait), averaged over frame ranges.

usage: python -I tools/reports/perframe.py LOG [LOG ...] [--range LO-HI ...]
  LOG     a 3DS log.txt (Azahar run, hardware test, play app) with "perf: frame N fps F sh4 ... aica ...
          rnd ... prs ... gpuwait ... sndsync ... wait ..." lines (one per second)
  --range frame ranges to average (inclusive); default: the whole log
Each perf: line covers about one second; "ms/frame" = the line's ms/s summed over the range / frames in it.
"snd" is the sound worker's busy time on core 2 (in parallel, not on the critical path while core 2 is granted).
For per-category fps and 1% lows use tools/reports/benchreport.py instead (it needs the per-field frames file).
The per-second sh4 figure is exact (the builds time the line loop).
"""
import os
import re
import sys

PERF = re.compile(r'perf: frame (\d+) fps ([\d.]+) sh4 (\d+) aica (\d+) rnd (\d+) prs (\d+)'
                  r'.*?gpuwait (\d+) sndsync (\d+) wait (\d+)')


def main(argv):
    logs, ranges = [], []
    i = 0
    while i < len(argv):
        if argv[i] == '--range':
            lo, hi = argv[i + 1].split('-')
            ranges.append((int(lo), int(hi)))
            i += 2
        else:
            logs.append(argv[i])
            i += 1
    if not logs:
        print(__doc__)
        return 1
    for p in logs:
        rows = []
        for line in open(p, errors='replace'):
            m = PERF.match(line)
            if m:
                rows.append([float(x) for x in m.groups()])
        rr = ranges or ([(int(rows[0][0]), int(rows[-1][0]))] if rows else [])
        for lo, hi in rr:
            w = [r for r in rows if lo <= r[0] <= hi]
            fr = sum(r[1] for r in w)  # frames: each perf line ~1 s at its fps
            if not fr:
                print("%-10s %6d-%6d  no perf: lines" % (os.path.basename(p)[:10], lo, hi))
                continue
            tot = [sum(r[k] for r in w) for k in range(2, 9)]
            print("%-10s %6d-%6d  ms/frame: sh4 %.2f snd %.2f rnd %.2f prs %.2f gpuw %.2f | sum %.2f | "
                  "syncs/frame %.2f waits/frame %.2f" % (os.path.basename(p)[:10], lo, hi,
                                                        *(t / fr for t in tot[:5]), sum(tot[:4]) / fr,
                                                        tot[5] / fr, tot[6] / fr))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
