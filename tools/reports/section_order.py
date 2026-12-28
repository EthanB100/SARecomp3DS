"""section_order.py DIR NAME=PLACES...: the gate section-order's check (tools/gates.sh, docs/TESTING.md).

DIR/NAME/out.txt is a session of the host runner (SA_TEST_GO=PLACES): "aL,A:X,Y,Z" puts the player at a gate or a door of
the game's own, and the game takes him on by itself; "wL,A" warps there, "L,A" is a level change as the story makes it.
At each place the runner prints the section number a player reads ("go: ..."). Asked of every session:
 - every place of the list was reached, in its order;
 - a door of a town leads into the character's section 1;
 - a gate to an act he has not seen since he entered the stage leads to a higher number than every one he has seen there:
   the numbers follow the order the game leads him in. Back in an act he knows, he reads its number again, or, where
   its second stretch is a section of its own (AGAIN), a higher number than every one he has seen too.
 - the progress bar (SA_PROGRESS_LOG, progress.txt), where the place has one, first shows at most a tenth of the way.
   Sonic's Casinopolis is left out: his bar there counts rings.
Prints one line, starting OK or FAIL. The names, session by session, stand in DIR/names.txt."""
import os
import re
import sys

AGAIN = {(5, 3, 1)}  # character, level, act: Amy's castle after the hall of mirrors (warp_targets.h WT_AGAIN)
GO = re.compile(r'go: frame (\d+) char (\d+) (.)(\d+),(\d+) section (\d+) of (\d+) "(.*)"')


BAR = re.compile(r'(\d+) vis 1 lv (\d+) act (\d+) ch (\d+) frac (\S+)')


def first_bar(bars, after, upto, ch, lv, act):
    """the bar's first value in this place between two fields, None without a bar"""
    for f, c, l, a, v in bars:
        if after < f <= upto and (c, l, a) == (ch, lv, act):
            return v
    return None


def session(name, places, lines, bars):
    """(faults, gates walked {(char, level, from, to)}, doors walked {(char, level, act)}, names, bars seen)"""
    want = []
    for p in places.split(';'):
        m = re.match(r'([aws]?)(\d+),(\d+)', p.strip())
        want.append((m[1] or ' ', int(m[2]), int(m[3])))
    got = [m for m in map(GO.match, lines) if m]
    bad, gates, doors, names = [], set(), set(), []
    if [(m[3], int(m[4]), int(m[5])) for m in got] != want:
        bad.append('%s: %d of %d places reached' % (name, len(got), len(want)))
    level = act = None
    seen = {}
    last, nbars = 0, 0
    for m in got:
        ch, how, lv, a, k, n = int(m[2]), m[3], int(m[4]), int(m[5]), int(m[6]), int(m[7])
        stage = 1 <= lv <= 12
        if stage:
            names.append(m[8])
            if not 1 <= k <= n:
                bad.append('%s: %d,%d has no section number' % (name, lv, a))
            v = first_bar(bars, last, int(m[1]), ch, lv, a) if (ch, lv) != (0, 9) else None
            if v is not None:
                nbars += 1
                if v > 0.1:
                    bad.append('%s: on arrival in "%s" the bar stands at %.2f' % (name, m[8], v))
        last = int(m[1])
        if lv != level or how != 'a':
            if stage and how == 'a':
                doors.add((ch, lv, a))
                if k != 1:
                    bad.append('%s: the door leads to "%s" (%d,%d), section %d' % (name, m[8], lv, a, k))
            seen = {a: k}
        else:
            gates.add((ch, lv, act, a))
            if a in seen and (ch, lv, a) not in AGAIN:
                if seen[a] != k:
                    bad.append('%s: %d,%d changed its number' % (name, lv, a))
            elif k <= max(seen.values()):
                bad.append('%s: from section %d the game goes on to "%s" (%d,%d)' % (name, seen[act], m[8], lv, a))
            seen[a] = k
        level, act = lv, a
    return bad, gates, doors, names, nbars


def main():
    d, bad, gates, doors, out, nbars = sys.argv[1], [], set(), set(), [], 0
    for arg in sys.argv[2:]:
        name, places = arg.split('=', 1)
        p = os.path.join(d, name, 'out.txt')
        lines = open(p, errors='replace').read().splitlines() if os.path.exists(p) else []
        p = os.path.join(d, name, 'progress.txt')
        text = open(p, errors='replace').read().splitlines() if os.path.exists(p) else []
        bars = [(int(m[1]), int(m[4]), int(m[2]), int(m[3]), float(m[5])) for m in map(BAR.match, text) if m]
        b, g, o, names, k = session(name, places, lines, bars)
        nbars += k
        bad += b
        gates |= g
        doors |= o
        out.append('%s: %s' % (name, ', '.join(names)))
    with open(os.path.join(d, 'names.txt'), 'w') as f:
        f.write('\n'.join(out) + '\n')
    if bad:
        print('FAIL section-order: ' + '; '.join(bad[:4]))
        return 1
    print('OK   section-order: %d gates and %d doors of the game walked in %d sessions: the numbers follow them; '
          'the progress bar at its start on %d arrivals' % (len(gates), len(doors), len(out), nbars))
    return 0


sys.exit(main())
