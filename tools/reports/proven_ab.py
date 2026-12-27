"""proven_ab.py OFF ON UNSAFE: the gate proven-waits' comparison (tools/gates.sh, docs/TESTING.md).

Each argument is a run folder of the host runner (out.txt with SA_STATELOG=1 SA_STATELOG_REGS=1, log.txt from
SA_FRAMELOG): the same session with the fast runtime's proven waits off (SA_FAST_PROVEN=0), on, and the negative
control (SA_FAST_PROVEN=unsafe). The rule may change only the instruction count and, inside the waits it parks,
where in its identical passes the CPU stands. So, against OFF, ON must have: sound RAM, the TA stream and the warp
machine's warp: and poke: lines equal on every field; main RAM, the registers without the instruction count (regs),
pc and ex equal on every field outside the parked waits (from one field before each "fast: a proven wait at" line to
its stretch's end); at least one park. UNSAFE must differ from ON (any column but the instruction count). And with
SA_FAST_YIELDS=1 (all three runs) every yield that a run's closing line counts must have its own "yield at" line, OFF's
long stretch in the card's wait too: comparisons by fields look there for the place of a cut. Prints one line, starting
OK or FAIL."""
import os
import re
import sys


def states(d):
    st, rg = {}, {}
    with open(os.path.join(d, 'out.txt'), errors='replace') as f:
        for l in f:
            if l.startswith('state '):
                v = l.split()
                st[int(v[1])] = dict(cpu=v[2], ram=v[3], aram=v[4], pc=v[6], ta=v[8], ex=v[10])
            elif l.startswith('regs '):
                v = l.split()
                rg[int(v[1])] = v[2]
    return st, rg


def out_lines(d, pat):
    with open(os.path.join(d, 'out.txt'), errors='replace') as f:
        return [l.rstrip() for l in f if re.match(pat, l)]


def log_lines(d, prefixes):
    p = os.path.join(d, 'log.txt')
    if not os.path.exists(p):
        return None
    with open(p, errors='replace') as f:
        return [l.rstrip() for l in f if l.startswith(prefixes)]


def parks(d):
    m = None
    for l in out_lines(d, r'fast: proven waits: '):
        m = re.match(r'fast: proven waits: (\d+) parks', l)
    return int(m.group(1)) if m else -1


def yields(d):
    """how many the closing line counts, and the fields of the lines that name one"""
    n = -1
    for l in out_lines(d, r'fast: \d+ fields; '):
        m = re.search(r'; (\d+) yields \(', l)
        n = int(m.group(1)) if m else -1
    return n, [int(m.group(1)) for l in out_lines(d, r'fast: (YIELD IN GAMEPLAY: )?yield at ')
               for m in [re.search(r'\(field (\d+),', l)] if m]


def span(fields):
    return ('%d-%d' % (fields[0], fields[-1])) if fields else '-'


def main():
    off, on, uns = sys.argv[1:4]
    why = []
    so, ro = states(off)
    sn, rn = states(on)
    su, _ = states(uns)
    common = sorted(set(so) & set(sn))
    if not common or len(so) != len(sn):
        why.append('state lines: off %d, on %d' % (len(so), len(sn)))
    if not rn or len(rn) != len(sn):
        why.append('no regs lines (SA_STATELOG_REGS)')
    p_on, p_off = parks(on), parks(off)
    starts = []
    for l in out_lines(on, r'fast: a proven wait at '):
        m = re.search(r'\(field (\d+),', l)
        if m:
            starts.append(int(m.group(1)))
    if p_on <= 0 or not starts:
        why.append('no proven wait parked (parks %d)' % p_on)
    if p_off > 0:
        why.append('%d parks with the rule off' % p_off)
    # each stretch of parks lasts at most the whole count: the window from the first stretch's field before to the
    # last stretch's start plus every park
    lo = min(starts) - 1 if starts else 0
    hi = max(starts) + max(p_on, 0) + 1 if starts else -1
    inside = lambda n: lo <= n <= hi
    diff = {}
    for col in ('cpu', 'ram', 'aram', 'pc', 'ta', 'ex'):
        diff[col] = [n for n in common if so[n][col] != sn[n][col]]
    diff['regs'] = [n for n in common if ro.get(n) != rn.get(n)]
    for col in ('aram', 'ta'):
        if diff[col]:
            why.append('%s differs on %d fields (%s)' % (col, len(diff[col]), span(diff[col])))
    for col in ('ram', 'regs', 'pc', 'ex'):
        out = [n for n in diff[col] if not inside(n)]
        if out:
            why.append('%s differs outside the wait on %d fields (%s)' % (col, len(out), span(out)))
    wo, wn = log_lines(off, ('warp:', 'poke:')), log_lines(on, ('warp:', 'poke:'))
    if wo is None or wn is None:
        why.append('no log.txt (SA_FRAMELOG)')
    elif wo != wn:
        why.append('warp:/poke: lines differ')
    elif not any(l.startswith('warp:') and ' arrived ' in l for l in wn):
        why.append('no warp arrived')
    named = {}
    for name, d in (('off', off), ('on', on), ('unsafe', uns)):
        n, named[name] = yields(d)
        if n != len(named[name]):
            why.append('%s: %d yields, %d of them named (SA_FAST_YIELDS)' % (name, n, len(named[name])))
    if not any(b - a <= 4 for a, b in zip(named['off'], named['off'][1:])):
        why.append('no stretch of yields with the rule off: whether each is named was not tried')
    cu = sorted(set(su) & set(sn))
    ud = [n for n in cu if any(su[n][c] != sn[n][c] for c in ('ram', 'aram', 'ta', 'pc'))]
    if not cu:
        why.append('the unsafe control has no state lines')
    elif not ud:
        why.append('the unsafe control (SA_FAST_PROVEN=unsafe) equals the rule on %d fields: the comparison sees'
                   ' nothing' % len(cu))
    if why:
        print('FAIL proven-waits: ' + '; '.join(why))
        return 1
    print('OK   proven-waits: %d parks from field %s; ram differs on %d fields (%s), regs on %d (%s), cpu on %d'
          ' (the instruction count), all inside the wait; sound RAM, ta, warp and poke lines equal on %d fields;'
          ' unsafe differs from field %d; every yield named (%d off, %d on)'
          % (p_on, ','.join(str(s) for s in starts), len(diff['ram']), span(diff['ram']), len(diff['regs']),
             span(diff['regs']), len(diff['cpu']), len(common), ud[0], len(named['off']), len(named['on'])))
    return 0


if __name__ == '__main__':
    sys.exit(main())
