#!/usr/bin/env python3
"""Scene maps for the block profiles of tools/layout/linkorder.py (SA_BLKPROF_SCENES; docs/design/link-order.md "Link order").

usage: python -I tools/layout/linkorder_scenes.py MAP --levels OUT [--fields OUT2 [--n 30]]

MAP is a scene map from the game's state (the host runner's SA_SCENELOG, or one made from it: "start end
category name" lines, inclusive, frame N = the N-th field). Its gameplay lines name the level ("Emerald Coast
act 0", "Speed Highway act 0 (demo: Sonic)").
  --levels OUT   the same map with one category per level: gameplay becomes gp_<Level>_<act> (the level's
                 name without spaces, e.g. gp_EmeraldCoast_0; cut to the runner's 23 characters); the other
                 categories (movie, cutscene, menu, loading, saving) stay. tools/layout/linkorder.py bands by them.
  --fields OUT2  a map of --n single gameplay fields spread evenly over the gameplay frames, each its own
                 category f<frame> (the runner keeps at most 31 categories): the per-field samples of
                 tools/layout/linkorder.py --fields. Prints the last sampled field (the run can stop after it).
Both are game-derived (they come from a recording): keep them with the profiles, never commit them.
"""
import argparse
import re
import sys

ap = argparse.ArgumentParser(description='scene maps for tools/layout/linkorder.py (see the module doc)')
ap.add_argument('map')
ap.add_argument('--levels')
ap.add_argument('--fields')
ap.add_argument('--n', type=int, default=30)
a = ap.parse_args()
if a.n > 31:
    sys.exit('linkorder_scenes: at most 31 sampled fields (the runner keeps 32 categories, one is "-")')

rows = []
with open(a.map, encoding='utf-8', errors='replace') as f:
    for line in f:
        if line.startswith('#') or not line.strip():
            continue
        p = line.rstrip('\n').split(None, 3)
        if len(p) < 3:
            continue
        rows.append((int(p[0]), int(p[1]), p[2], p[3] if len(p) > 3 else ''))


def level_cat(name):
    m = re.match(r'^(.*?) act (\d+)', name)
    if not m:
        return None
    return ('gp_' + re.sub(r'[^A-Za-z0-9]', '', m.group(1)))[:21] + '_' + m.group(2)


if a.levels:
    cats = set()
    with open(a.levels, 'w', newline='\n') as f:
        f.write('# per-level scene map for tools/layout/linkorder.py, made by tools/layout/linkorder_scenes.py from %s\n' % a.map)
        for s, e, cat, name in rows:
            if cat == 'gameplay':
                cat = level_cat(name) or 'gameplay'
            cats.add(cat)
            f.write('%d %d %s %s\n' % (s, e, cat, name))
    if len(cats) > 31:
        sys.exit('linkorder_scenes: %d categories (the runner keeps 31 besides "-")' % len(cats))
    print('linkorder_scenes: %s: %d categories: %s' % (a.levels, len(cats), ' '.join(sorted(cats))))

if a.fields:
    gp = [fr for s, e, cat, name in rows if cat == 'gameplay' for fr in range(s, e + 1)]
    if not gp:
        sys.exit('linkorder_scenes: no gameplay frames in %s' % a.map)
    n = min(a.n, len(gp))
    pick = [gp[(2 * k + 1) * len(gp) // (2 * n)] for k in range(n)]
    with open(a.fields, 'w', newline='\n') as f:
        f.write('# per-field samples for tools/layout/linkorder.py --fields, made by tools/layout/linkorder_scenes.py from %s\n'
                % a.map)
        for fr in pick:
            f.write('%d %d f%d sampled gameplay field\n' % (fr, fr, fr))
    print('linkorder_scenes: %s: %d fields from %d gameplay frames, last %d' % (a.fields, n, len(gp), pick[-1]))
    print('last %d' % pick[-1])
