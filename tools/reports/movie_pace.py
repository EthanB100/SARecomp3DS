#!/usr/bin/env python3
"""Compare the movie pacing of a fast-mode run with an exact run (tools/gates.sh movie-pace; docs/design/fast-runtime.md
"Movies"). Both runs write SA_MOVIELOG (source/platform/host/movielog.c): one line per field,
  f <field> c <scene category> i <instructions> ... r <renders> [<texture hash>@<offset>/<polys> ...] e ... y <yields> ...
Movie fields are category 0. The targets:
  movie length within 0.2% (and 4 fields) of exact's; every movie field at most one field of instructions + 1%;
  renders every 2 fields only, their count within 0.2% (and 2) of exact's; distinct pictures within 0.5% of exact's;
  at least 95% of exact's sequence of distinct pictures in the same order; no yield in a movie field.
usage: movie_pace.py EXACT_LOG FAST_LOG [NAME]     exit 0 when every target holds (prints one line per check)
"""
import difflib
import sys

FIELD = 3336375  # one NTSC field of SH-4 cycles (dc_fast_field_cycles)


def load(path):
    fields = []
    with open(path) as fh:
        for ln in fh:
            t = ln.split()
            if len(t) < 12 or t[0] != 'f' or t[3] != '0':
                continue
            rec = {'f': int(t[1]), 'i': int(t[5]), 'r': int(t[11]), 'h': [], 'y': 0}
            k = 12
            while k < len(t) and '@' in t[k]:
                rec['h'].append(t[k].split('@')[0])
                k += 1
            if 'y' in t[k:]:
                rec['y'] = int(t[t.index('y', k) + 1])
            fields.append(rec)
    return fields


def stats(fields):
    renders = [(x['f'], h) for x in fields for h in x['h']]
    seq = []
    for _, h in renders:
        if not seq or seq[-1] != h:
            seq.append(h)
    gaps = {}
    movie = {x['f'] for x in fields}
    for a, b in zip(renders, renders[1:]):
        if all(g in movie for g in range(a[0], b[0] + 1)):  # within one movie (attract1 plays the boot movies 3 times)
            gaps[b[0] - a[0]] = gaps.get(b[0] - a[0], 0) + 1
    return {'n': len(fields), 'max': max((x['i'] for x in fields), default=0),
            'mean': sum(x['i'] for x in fields) / max(len(fields), 1), 'renders': len(renders), 'seq': seq,
            'gaps': gaps, 'yields': sum(x['y'] for x in fields)}


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 64
    e, f = stats(load(sys.argv[1])), stats(load(sys.argv[2]))
    name = sys.argv[3] if len(sys.argv) > 3 else 'movie'
    bad = []

    def check(ok, what):
        print('  %s %s: %s' % (name, 'ok  ' if ok else 'FAIL', what))
        if not ok:
            bad.append(what)

    if not e['n'] or not f['n']:
        check(False, 'movie fields: exact %d, fast %d' % (e['n'], f['n']))
        return 1
    check(abs(f['n'] - e['n']) <= max(4, e['n'] * 0.002), 'movie fields %d (exact %d)' % (f['n'], e['n']))
    check(f['max'] <= FIELD * 1.01, 'instructions per movie field: max %d, mean %.0f (exact max %d, mean %.0f)'
          % (f['max'], f['mean'], e['max'], e['mean']))
    other = {g: n for g, n in f['gaps'].items() if g != 2}
    check(not other, 'renders every 2 fields (other gaps: %s)' % (other or 'none'))
    check(abs(f['renders'] - e['renders']) <= max(2, e['renders'] * 0.002),
          'renders %d (exact %d)' % (f['renders'], e['renders']))
    check(abs(len(f['seq']) - len(e['seq'])) <= len(e['seq']) * 0.005,
          'distinct pictures %d (exact %d)' % (len(f['seq']), len(e['seq'])))
    sm = difflib.SequenceMatcher(None, e['seq'], f['seq'], autojunk=False)
    same = sum(b.size for b in sm.get_matching_blocks())
    check(same >= 0.95 * len(e['seq']), "exact's pictures in the same order: %d of %d (%.1f%%)"
          % (same, len(e['seq']), 100.0 * same / len(e['seq'])))
    check(f['yields'] == 0, 'yields in movie fields: %d' % f['yields'])
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
