"""boss_rings_ab.py DIR NAME=PLACES...: the gate boss-rings' comparison (tools/gates.sh, docs/TESTING.md).

DIR/NAME/on, /zero and /keep are run folders of the host runner (out.txt with SA_STATELOG=1, log.txt from SA_FRAMELOG):
one session (SA_TEST_GO=PLACES, "L,A" a level change as the story makes it, "sL,A" the story's own, "wL,A" a warp) with
the player brought to every boss with 48 rings and "Reset rings at bosses" on, with 0 rings and the setting off,
and with 48 rings and the setting off. Asked of each session:
 - every boss of the list was reached in its order, with the control, in all three runs;
 - on: at each boss start (levels 15 to 25) one option:boss_rings poke, old value 48, and no other; the player is made
   with 0 rings and has as many at his first control as in the game entered with 0 (0; a scene before the fight that is
   watched can give him some; Super Sonic's 50 against Perfect Chaos, level 19, have come by the end of the visit);
 - keep: he is made with 48 at the same places (the Dreamcast's rule: the test sees the difference), no such poke;
 - on and zero: every state line equal but those between the 48 and the setting's 0 in a boss's load. So a boss
   entered with rings and the setting on is, field for field, the Dreamcast game entered with none.
Prints one line, starting OK or FAIL."""
import os
import re
import sys

BOSS = range(15, 26)
RINGS = 48


def read(d, name):
    p = os.path.join(d, name)
    if not os.path.exists(p):
        return []
    with open(p, errors='replace') as f:
        return [l.rstrip() for l in f]


def session(d):
    """state lines by field, the rings: lines, the ring pokes, the last line of the machine"""
    state, rings, pokes = {}, [], []
    for l in read(d, 'out.txt'):
        if l.startswith('state '):
            n, rest = l[6:].split(' ', 1)
            state[int(n)] = rest
        m = re.match(r'rings: frame (\d+) level (\d+) act (\d+) (made|control|left) with (\d+)$', l)
        if m:
            rings.append((m.group(4), int(m.group(2)), int(m.group(3)), int(m.group(5)), int(m.group(1))))
    for l in read(d, 'log.txt'):
        m = re.match(r'poke: frame (\d+) w16 8C752B24 ([0-9A-F]+) old ([0-9A-F]+) req 0 (test:rings|option:boss_rings)$', l)
        if m:
            pokes.append((m.group(4), int(m.group(1)), int(m.group(2), 16), int(m.group(3), 16)))
    return state, rings, pokes


def visits(rings):
    """[[level, act, made, control or None]] of the boss levels, a restart after a death being a visit of its own"""
    v = []
    for what, lv, act, n, _ in rings:
        if lv not in BOSS:
            continue
        if what == 'made':
            v.append([lv, act, n, None])
        elif what == 'control' and v:
            v[-1][3] = n
    return v


def check(root, name, places, why):
    on, zero, keep = (session(os.path.join(root, name, k)) for k in ('on', 'zero', 'keep'))
    if not on[0] or sorted(on[0]) != sorted(zero[0]):
        why.append('%s: the runs have %d and %d state lines' % (name, len(on[0]), len(zero[0])))
        return 0, 0, 0, 0
    want = [tuple(int(x) for x in p.strip().lstrip('sw').split(',')) for p in places.split(';') if p.strip()]
    want = [w for w in want if w[0] in BOSS]  # (not a field on the way)
    for k, (_, rings, pokes) in (('on', on), ('zero', zero), ('keep', keep)):
        v = visits(rings)
        i = 0
        for lv, act, made, ctl in v:  # the first visit of each place in turn; what lies between is a restart
            if i < len(want) and (lv, act) == want[i] and ctl is not None:
                i += 1
        if i < len(want):
            why.append('%s/%s: %d,%d not reached with the control' % ((name, k) + want[i]))
        opts = [p for p in pokes if p[0] == 'option:boss_rings']
        if k == 'on':
            if len(opts) != len(want) or any(p[2] != 0 or p[3] != RINGS for p in opts):
                why.append('%s/on: %d writes of the setting (%s)' % (name, len(opts), opts[:3]))
        elif opts:
            why.append('%s/%s: %d writes of the setting while off' % (name, k, len(opts)))
        if k != 'keep':
            for lv, act, made, ctl in v:
                if made != 0:
                    why.append('%s/%s: %d,%d made with %d, control with %s' % (name, k, lv, act, made, ctl))
            if k == 'on' and v != visits(zero[1]):
                why.append('%s: other rings at the bosses than in the game entered with none' % name)
            for what, lv, act, n, frame in rings:
                if what == 'left' and lv == 19 and not 0 < n <= 50:
                    why.append('%s/%s: Perfect Chaos left with %d rings in field %d' % (name, k, n, frame))
        else:
            n = sum(1 for lv, act, made, ctl in v if made == RINGS)
            if n != len(want):
                why.append('%s/keep: %d boss starts with 48 rings, %d wanted' % (name, n, len(want)))
    # the fields between the 48 (the test's, written at boundary N, seen from state line N - 1, or the ones he had when he
    # left the last place) and the setting's 0
    window, start = set(), None
    for what, frame, _, _ in on[2]:
        if what == 'test:rings':
            start = frame
            continue
        if start is None:
            start = max([r[4] for r in on[1] if r[0] == 'left' and r[4] < frame] or [frame])
        window.update(range(start - 1, frame - 1))
        start = None
    diff = [f for f in sorted(on[0]) if on[0][f] != zero[0][f]]
    out = [f for f in diff if f not in window]
    if out:
        why.append('%s: %d state lines differ outside the loads, first %d: %s != %s' %
                   (name, len(out), out[0], on[0][out[0]], zero[0][out[0]]))
    if not diff:
        why.append('%s: no state line differs in the loads (the rings were not brought)' % name)
    return len(want), len(on[0]), len(diff), len(visits(on[1])) - len(want)


def main():
    root, why, n, fields, diff, again = sys.argv[1], [], 0, 0, 0, 0
    for a in sys.argv[2:]:
        name, places = a.split('=', 1)
        r = check(root, name, places, why)
        n, fields, diff, again = n + r[0], fields + r[1], diff + r[2], again + r[3]
    if not again:
        why.append('no start after a death in any session')
    if why:
        print('FAIL boss-rings: ' + '; '.join(why))
        return 1
    print('OK   boss-rings: %d boss starts with 48 rings brought (and %d after a death): 0 with the setting on, 48 with it'
          ' off; on == the game entered with 0 rings on %d fields but %d inside the loads' % (n, again, fields, diff))
    return 0


sys.exit(main())
