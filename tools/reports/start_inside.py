"""start_inside.py DIR NAME=PLACES...: the gate start-inside's check (tools/gates.sh, docs/TESTING.md).

DIR/NAME/out.txt is a session of the host runner (SA_TEST_GO=PLACES, SA_GO_LOG=2): warps to the rows of the Menu that begin
at a place inside an act (core/game/warp_targets.h WarpPlace), by a script's warp (w) or the Menu's own (m), and what a
player does there: a death (k), the pause menu's
Restart (t), his last life and Continue (o), Quit (q), on foot (r), the game's own gates (a). Asked of every session:
 - every entry of the list was reached, in its order;
 - after a warp to such a row, and after a death, Restart or Continue in its first act, the player has his first control at the
   place (PLACES below, written here apart from the table), with the restart point there, the clock at its start and no
   rings, and reads the last section's number; after a warp to the act's own row he stands at the game's own start;
 - the progress bar begins at its start there, and is full where Amy's balloon hangs; in the tunnel to Ice Cap 3 it has none
   of the cave's two save points, which lie behind him, and in Ice Cap 2 both;
 - on foot to Ice Cap's wood he passes the gate, runs in the last act on his own feet, loses the controls only at the
   wood, and is on the board after that, never before;
 - the game's start table: every value written was put back, but for the last place's in a session that ends there.
Prints one line, starting OK or FAIL."""
import math
import os
import re
import sys

GO = re.compile(r'go: frame (\d+) char (\d+) (.)(\d+),(\d+) section (\d+) of (\d+) "(.*)"')
AT = re.compile(r'at: frame (\d+) lv (\d+) act (\d+) state (\w+) xyz (\S+) (\S+) (\S+) ang (\w+) mode (-?\d+) time (\d+):(\d+)\.(\d+) '
                r'\w+ rings (-?\d+) lives -?\d+ ctrl (\d\d) ev (-?\d+) .* restart (\w+) (\d) (\S+) (\S+) (\S+)')
BAR = re.compile(r'(\d+) vis 1 lv (\d+) act (\d+) ch (\d+) frac (\S+) .* ncp (\d+)')
# (character, level, the row's act): the game's act, the place, the direction
PLACES = {(0, 8, 2): (1, (700, 335, -203), 0x96C0), (5, 3, 17): (1, (350, 100, 550), 0xC000)}
OWN = {(0, 8, 1): (1060, 336, 280), (5, 3, 1): (723, 70, -358)}  # the game's own start of that act
MARKS = {(0, 8, 2): 0, (0, 8, 1): 2}  # save points on the bar there
WOOD = (145, 390, -38)
BALLOON = (495, 300, -370)
BOARD = (62, 65)  # the player's modes on the snowboard


def near(a, b, d):
    return math.dist(a, b) < d


def stands(a, b):
    """at b, or on the ground under it (the game's own starts lie above it)"""
    return math.hypot(a[0] - b[0], a[2] - b[2]) < 8 and -40 < a[1] - b[1] < 2


def session(name, places, out, bars):
    bad, want, starts, woods = [], [], 0, 0
    for p in places.split(';'):
        m = re.match(r'([wmsarktoq]?)(\d+),(\d+)', p.strip())
        want.append((m[1] or ' ', int(m[2]), int(m[3])))
    go = [m for m in map(GO.match, out) if m]
    if [(m[3], int(m[4]), int(m[5])) for m in go] != want:
        return ['%s: %d of %d entries reached' % (name, len(go), len(want))], 0, 0
    at = [dict(f=int(m[1]), lv=int(m[2]), act=int(m[3]), ls=m[4], x=tuple(float(m[i]) for i in (5, 6, 7)), ang=int(m[8], 16),
               mode=int(m[9]), t=int(m[10]) * 60 + int(m[11]), rings=int(m[13]), free=m[14] == '11' and m[15] == '-1' and m[4] == 'F',
               ctrl=m[14], rec=int(m[16], 16) if m[17] == '1' else -1, rx=tuple(float(m[i]) for i in (18, 19, 20)))
          for m in map(AT.match, out) if m]
    last, row = 0, None
    for m in go:
        f, ch, how, lv, act = int(m[1]), int(m[2]), m[3], int(m[4]), int(m[5])
        here = [a for a in at if last < a['f'] <= f]
        what = '%s: %s%d,%d' % (name, how, lv, act)
        if how in 'wm':
            row = (ch, lv, act)
        elif how in ' aq':
            row = None
        begins = how in 'wm' or (how in 'kto' and row and (row in PLACES and act == PLACES[row][0]))
        if begins and row and (row in PLACES or row in OWN):
            game, place, ang = PLACES.get(row) or (act, OWN[row], None)
            k = len(here)  # his first control since the level's start
            while k and here[k - 1]['ls'] != '4':
                k -= 1
            a = next((a for a in here[k:] if a['free']), None)
            starts += 1
            if not a:
                bad.append(what + ': no first control')
            elif (a['lv'], a['act']) != (lv, game) or not stands(a['x'], place):
                bad.append('%s: begins in %d,%d at %.0f %.0f %.0f' % ((what, a['lv'], a['act']) + a['x']))
            elif a['rec'] != (lv << 8 | game) or not near(a['rx'], place, 2):
                bad.append(what + ': the restart point is elsewhere')
            elif a['t'] > 1 or a['rings'] or (ang is not None and a['ang'] != ang):
                bad.append('%s: clock %d s, %d rings, direction %04X' % (what, a['t'], a['rings'], a['ang']))
            if row in PLACES and (int(m[6]) != int(m[7]) or m[6] == '0'):
                bad.append('%s reads "%s", section %s of %s' % (what, m[8], m[6], m[7]))
            if row in OWN and m[6] == m[7]:
                bad.append('%s reads "%s", section %s of %s' % (what, m[8], m[6], m[7]))
            v, n = next(((v, n) for g, c, l, b, v, n in reversed(bars) if g <= f), (None, None))  # (he has not moved since)
            if v is None or v > 0.05:
                bad.append('%s: the bar begins at %s' % (what, v))
            if n != MARKS.get(row, n):
                bad.append('%s: %d save points on the bar' % (what, n))
        to = [float(v) for v in re.findall(r'-?[\d.]+', places.split(';')[go.index(m)])[2:5]]
        if how == 'a' and to == list(BALLOON):
            v = next((v for g, c, l, b, v, n in reversed(bars) if g <= f), 0)
            if v < 0.95:
                bad.append('%s: at the balloon the bar stands at %s' % (what, v))
        if how == 'r' and to == list(WOOD):
            b = max((i for i, a in enumerate(at) if a['f'] <= f and a['ls'] == '4'), default=0)
            way = [a for a in at[b + 1:] if a['f'] <= f and a['act'] == 2 and a['ls'] == 'F']
            i = next((i for i, a in enumerate(way) if a['ctrl'] == '10'), len(way))
            j = next((i for i, a in enumerate(way) if a['mode'] in BOARD), len(way))
            woods += 1
            if i < 20 or i == len(way) or not near(way[i]['x'], WOOD, 45):
                bad.append('%s: no run to the wood (%d fields on foot%s)' % (what, 2 * i, ', then at %.0f %.0f %.0f' % way[i]['x'] if i < len(way) else ''))
            elif not i < j < len(way):
                bad.append(what + ': no board after the wood')
        last = f
    wrote = sum(1 for s in out if s.startswith('poke:') and ' start_' in s)
    back = sum(1 for s in out if s.startswith('poke:') and ' back:start_' in s)
    ends_there = 1 <= int(go[-1][4]) <= 12
    if not 0 <= wrote - back <= (4 if ends_there else 0):
        bad.append('%s: %d values of the start table written, %d put back' % (name, wrote, back))
    if not wrote:
        bad.append(name + ': no place written')
    return bad, starts, woods


def main():
    d, bad, starts, woods = sys.argv[1], [], 0, 0
    for arg in sys.argv[2:]:
        name, places = arg.split('=', 1)
        text = {}
        for n in ('out.txt', 'log.txt', 'progress.txt'):
            p = os.path.join(d, name, n)
            text[n] = open(p, errors='replace').read().splitlines() if os.path.exists(p) else []
        bars = [(int(m[1]), int(m[4]), int(m[2]), int(m[3]), float(m[5]), int(m[6])) for m in map(BAR.match, text['progress.txt']) if m]
        lines = text['out.txt'] + ([] if any(s.startswith('poke:') for s in text['out.txt']) else
                                   [s for s in text['log.txt'] if s.startswith('poke:')])
        b, s, w = session(name, places, lines, bars)
        bad += b
        starts += s
        woods += w
    if bad or not starts or not woods:
        print('FAIL start-inside: ' + '; '.join(bad[:4] or ['nothing walked']))
        return 1
    print("OK   start-inside: %d starts at the end of Ice Cap's cave, after Twinkle Park's hall of mirrors and at the acts' own "
          'starts: the place, the direction, the clock, the restart point, the section and the bar; %d runs to the wood, then '
          'the board; the start table put back' % (starts, woods))
    return 0


sys.exit(main())
