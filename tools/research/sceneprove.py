#!/usr/bin/env python3
"""sceneprove: prove a cutscene skip on the PC and write its row (docs/design/scene-skip.md, "The player's own save").

A research tool for the maintainer. Every output (run folders, logs, cards, verdicts) goes to the scratch folder
given with --out; nothing it writes belongs in the repository.

usage:
  sceneprove.py run   --exe RUNNER --out DIR NAME FIELDS SCRIPT [VAR=value ...]
        one session: a blank card written to NAME/card.bin, the skip module live with the script's presses, the
        proving log (SA_PROVE=1, the runner's sceneprove.c) and trace (SA_SKIP_TRACE=2), fast mode (SA_FAST=1)
        unless --exact
  sceneprove.py scene --exe RUNNER --out DIR EVxxxx CHAR SCRIPT [--fields N] [--sweep K] [--exact] [--card FILE]
                      [--watched DIR] [--tag T] [--env VAR=value ...] [--no-replay]
        the whole proof of one scene: a watched run, the moments, a skip run at each, the verdicts, the row.
        --sweep K: K evenly spread extra presses (default -1: one per 600 parked fields, at least 4)
  sceneprove.py rescore --out DIR TAG EVxxxx CHAR [WATCHED] [--sweep K] [--path TEXT]
        the verdict again from the run folders TAG_* (no new runs; K must be the one the runs were made with);
        rewrites DIR/TAG.verdict.txt (the first one is kept as TAG.verdict.orig.txt)
  sceneprove.py bound --exe RUNNER --out DIR EVxxxx CHAR SCRIPT --watched DIR [--fields N] [--env VAR=value ...]
        the start-up rule's negative control: the deferral off, a press in the first field and a landing right
        before the start task goes, each compared with the watched run (DIR/TAG.bound.txt; not part of a verdict)
  sceneprove.py natural RUN_A RUN_B EVxxxx ...      is a scene the same in two sessions (a recording of natural
        play against the tool's own start): its stores and context until control comes back
  sceneprove.py cmp   WATCHED_DIR SKIP_DIR EVxxxx      the verdict of one skip run against the watched one
  sceneprove.py ctx   RUN_DIR EVxxxx                   the scene's context (saved bytes read before written)
  sceneprove.py diff  DIR/TAG.verdict.txt [...] [--allow-path] [--keep DIR/TAG.verdict.txt::REASON ...]
        the PROVEN lines as sceneskip_table.c's g_skip_proven block with its context arrays (DIR/TAG.ctx.txt),
        each window checked against the 207 scripts on the disc (read in memory); a row from another path than a
        plain story start (or a non-Sonic start without the title's write set) is refused unless --allow-path,
        which emits it marked; --keep carries a table row that did not prove but is kept open by a decision, with
        its context and the reason in its comment

The verdict (judgement 3.2, with the review's corrections of 2026-12-03): every skip run against the watched run:
the events after the scene in order; the saved regions at full value at the successor, where control comes back,
at the first free control and at the end point (the first save after the scene, else control, else the run's end);
the saves after the skip in the same number and order among the events, the regions equal at every pair of them,
the card after the last save; every store into the saved regions (writers excused only in the cut part: the
scene's thread and the threads first seen after the scene's start); the store sequence; changes no store made; the
live task lists where control comes back in the same place with no level change (not compared when the place is
torn down within as many fields as watching gives, else equal at the control field, with what differs and whether
it settles later shown; where watching gives control for a few fields and then tears the place down, a skip that
gives it for longer fails). The context leaves out the save packer's reads (an explicit pc list, only at a pack); any
other pc that reads 64 or more saved bytes fails the scene.

The runner must be interpreter-only (tools/run_host.sh without generated tables, or SA_NO_RECOMP=1): the store log
is made by the interpreter's per-instruction hook. Standard library only. Run with python -I.
"""
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import localenv  # noqa: E402

# the eight bytes of a card that may differ after a skip (docs/design/scene-skip.md 2.5): the record's checksum and
# step total, the VMS file header's CRC, the directory entry's time stamp (minute and second)
CARD_OK8 = {0x18A80, 0x18A81, 0x18A84, 0x18A85, 0x18E46, 0x18E47, 0x1FA15, 0x1FA16}
MAIN_THR = 0x8C7A094C  # the game's main thread (the current-thread word while the story code runs)
FRAMEWAIT_LAT = 3  # fields from a script press to the skip at a parked field (measured in kit 6)


def ev32(e):
    return e - (1 << 32) if e >= 0x80000000 else e


# ---------------------------------------------------------------------------------------------------- running

def run(exe, out, name, fields, script, extra=(), exact=False, card0=None):
    localenv.load()
    d = os.path.join(out, name)
    if os.path.isdir(d):
        for f in os.listdir(d):
            p = os.path.join(d, f)
            if os.path.isfile(p):
                os.remove(p)
    os.makedirs(os.path.join(d, 'build', 'host'), exist_ok=True)
    card = os.path.join(d, 'card.bin')
    if card0:
        with open(card0, 'rb') as a, open(card, 'wb') as b:
            b.write(a.read())
    env = {k: v for k, v in os.environ.items() if not k.startswith('SA_')}
    env.update(SA_RTC_BASE='2400000000', SA_PRESS_START40='1', SA_WARP_LIVES='0', SA_WARP_UPGRADES='0',
               SA_STATELOG='1', SA_NO_RENDER='1', SA_VMU=card.replace('\\', '/'), SA_VMU_RW='1', SA_FRAMELOG='.',
               SA_WARP_SCRIPT=script, SA_SKIP='1', SA_SKIP_TRACE='2', SA_PROVE='1', SA_NO_RECOMP='1')
    if not exact:
        env['SA_FAST'] = '1'
    for kv in extra:
        k, v = kv.split('=', 1)
        env[k] = v
    content = localenv.content_dir(None)
    gdi = os.environ.get('SA_GDI')
    t0 = time.time()
    with open(os.path.join(d, 'out.txt'), 'wb') as f:
        rc = subprocess.call([exe, content, gdi, str(fields)], cwd=d, env=env, stdout=f, stderr=subprocess.STDOUT)
    dt = time.time() - t0
    for f in os.listdir(os.path.join(d, 'build', 'host')):  # the state log's 16 MiB RAM image: not needed here
        if f.endswith('.bin'):
            os.remove(os.path.join(d, 'build', 'host', f))
    with open(os.path.join(d, 'rc'), 'w') as f:
        f.write('%d %.0f\n' % (rc, dt))
    print('%s: exit %d, %.0f s' % (name, rc, dt), flush=True)
    return d


# ---------------------------------------------------------------------------------------------------- reading

class Run:
    """the lines of one run's out.txt"""

    def __init__(self, d):
        self.d = d
        self.ev = []      # (field, mode, event, handle, movie, state, w256)
        self.b = []       # skipb: (field, ev, st, park, run, gbr)
        self.c = []       # skipc: (field, ctrl, mode, lv, act)
        self.pst = []     # (field, ev, thr, pc, addr, old, new)
        self.prd = []     # (field, ev, thr, pc, addr, val)
        self.pch = []     # (field, addr, old, new)
        self.ptk = []     # (field, ctrl, lv, act, n, h)
        self.order = []   # ('s'|'r', index) in log order (stores and reads interleaved)
        self.skips = []   # the module's "skip: frame ..." lines
        self.pokes = []
        self.poked = set()  # (field, byte, value) the skip module's own writes (its repair)
        self.summary = None
        self.vmu = None
        self.last = 0
        self.saves = []   # fields of card writes ("vmu:" lines that name a write)
        self.pevp = []    # pev: (field, lv, act)
        self.pss = []     # pss: (field, 1 on | 0 off): the scene's start task in the task lists
        self.psl = []     # psl: (field, level state 0x8C7492F4) at each change
        self.ptl = {}     # ptl: field -> [(list, main routine)] (runners since the review)
        self.xr = []      # pxr:/pxw: (field, ev, thr, pc, addr, value, 'r'|'w'): the story index and last-story word
        self.pk_all = False  # the runner logs every read of the save packer (it does not hide a later first read)
        self.title_set = False  # the story start got the title's write set (a story_index poke: the warp machine's
        #                         own since the title's write set, or the runner's prove:story_index)
        self.lines_bad = 0
        for ln in open(os.path.join(d, 'out.txt'), errors='replace'):
            p = ln.split()
            if not p:
                continue
            k = p[0]
            try:
                if k == 'pst:':
                    self.order.append(('s', len(self.pst)))
                    self.pst.append((int(p[1]), ev32(int(p[3], 16)), int(p[5], 16), int(p[7], 16), int(p[8], 16),
                                     int(p[9], 16), int(p[10], 16)))
                elif k == 'prd:':
                    self.order.append(('r', len(self.prd)))
                    self.prd.append((int(p[1]), ev32(int(p[3], 16)), int(p[5], 16), int(p[7], 16), int(p[8], 16),
                                     int(p[9], 16)))
                elif k == 'pch:':
                    self.pch.append((int(p[1]), int(p[2], 16), int(p[3], 16), int(p[4], 16)))
                elif k == 'ptk:':
                    self.ptk.append((int(p[1]), int(p[3]), int(p[5]), int(p[7]), int(p[9]), p[11]))
                elif k == 'skiptrace:':
                    self.ev.append((int(p[2]), int(p[4], 16), ev32(int(p[6], 16)), int(p[8], 16), int(p[10]),
                                    int(p[12]), p[20] if len(p) > 20 else '0'))
                elif k == 'skipb:':
                    self.b.append((int(p[1]), ev32(int(p[3], 16)), int(p[5]), int(p[7]), int(p[9]), int(p[11])))
                elif k == 'skipc:':
                    self.c.append((int(p[1]), int(p[3]), int(p[5], 16), int(p[7]), int(p[9])))
                elif k == 'skip:' and len(p) > 2 and p[1] == 'frame':
                    self.skips.append(ln.strip())
                elif k == 'skip:' and len(p) > 1 and p[1].isdigit():
                    self.summary = ln.strip()
                elif k == 'ptl:':
                    cur, lst = 0, []
                    for x in p[2:]:
                        if x.startswith('|'):
                            cur = int(x[1:])
                        else:
                            lst.append((cur, int(x, 16)))
                    self.ptl[int(p[1])] = lst
                elif k == 'pss:':
                    self.pss.append((int(p[1]), 1 if p[3] == 'on' else 0))
                elif k == 'psl:':
                    self.psl.append((int(p[1]), int(p[3], 16)))
                elif k == 'pev:':
                    self.pevp.append((int(p[1]), int(p[7]), int(p[9])))
                elif k in ('pxr:', 'pxw:'):
                    self.xr.append((int(p[1]), ev32(int(p[3], 16)), int(p[5], 16), int(p[7], 16), int(p[8], 16),
                                    int(p[9], 16), 'r' if k == 'pxr:' else 'w'))
                elif k == 'prove:' and 'packer reads all logged' in ln:
                    self.pk_all = True
                elif k == 'poke:':
                    self.pokes.append(ln.strip())
                    if ln.rstrip().endswith('story_index'):  # the runner's prove: poke or the warp machine's own
                        self.title_set = True
                    if len(p) > 5 and p[1] == 'frame' and p[3][0] == 'w' and 'scene_skip' in ln:
                        nb, a0, v = int(p[3][1:]) // 8, int(p[4], 16), int(p[5], 16)
                        for j in range(nb):
                            self.poked.add((int(p[2]), (a0 + j) | 0x80000000, (v >> (8 * j)) & 0xFF))
                elif k == 'vmu:' and len(p) > 1 and p[1] == 'end,':
                    self.vmu = ln.strip()
                elif k == 'vmu:' and len(p) > 3 and p[1] == 'frame' and p[3] == 'saved':
                    self.saves.append(int(p[2].rstrip(':')))
                elif k == 'state' and len(p) > 1 and p[1].isdigit():
                    self.last = int(p[1])
            except (ValueError, IndexError):
                self.lines_bad += 1
        self.places_log = sorted([(f, lv, act) for f, c, mode, lv, act in self.c] +
                                 [(f, lv, act) for f, c, lv, act, n, h in self.ptk if f > 1] + self.pevp)

    def events(self):
        """[(first field, event)] of each running event (no -1), in order"""
        out = []
        for f, mode, e, h, mv, st, w in self.ev:
            if not out or out[-1][1] != e:
                out.append((f, e))
        return [x for x in out if x[1] >= 0]

    def span(self, e0):
        """(first field, successor field) of the first stretch of event e0, or None"""
        first = None
        for f, mode, e, h, mv, st, w in self.ev:
            if e == e0 and first is None:
                first = f
            elif first is not None and e != e0:
                return first, f
        return (first, None) if first is not None else None

    def w256(self, e0):
        """the code window's hash at the scene's registration (the skiptrace line with its handle set)"""
        vals = [w for f, mode, e, h, mv, st, w in self.ev if e == e0 and h]
        return vals

    def free_ctrl(self, after):
        """the first field after `after` where the control byte goes on with no event running"""
        evs = [(f, e) for f, mode, e, h, mv, st, w in self.ev]

        def ev_at(F):
            r = -1
            for f, e in evs:
                if f > F:
                    break
                r = e
            return r
        for f, c, mode, lv, act in self.c:
            if f > after and c == 1 and ev_at(f) < 0:
                return f
        return None

    def start_off(self, s0):
        """the start-up rule's boundary (sceneskip.h): the first field from s0 on where the scene's start task is
        gone ("pss: F start on|off") and the level is out of its start state 4 ("psl: F lstate V"), or None"""
        def state_at(lines, F):
            v = 0
            for f, x in lines:
                if f > F:
                    break
                v = x
            return v
        cand = sorted(set([s0] + [f for f, v in self.pss if f > s0] + [f for f, v in self.psl if f > s0]))
        for F in cand:
            if not state_at(self.pss, F) and state_at(self.psl, F) != 4:
                return F
        return None

    def card(self):
        p = os.path.join(self.d, 'card.bin')
        return open(p, 'rb').read() if os.path.exists(p) else None

    def values_at(self, F, init):
        """the saved regions at full value at boundary F (after field F ran), from the start values and the logs"""
        m = dict(init)
        for f, ev, thr, pc, a, o, n in self.pst:
            if f > F:
                break
            m[a] = n
        for f, a, o, n in self.pch:
            if f <= F:
                m[a] = n
        return m

    def tasks_at(self, F):
        r = None
        for t in self.ptk:
            if t[0] <= F:
                r = t
        return r

    def ev_at(self, F):
        r = -1
        for f, mode, e, h, mv, st, w in self.ev:
            if f > F:
                break
            r = e
        return r

    def ctrl_at(self, F):
        r = None
        for f, c, mode, lv, act in self.c:
            if f > F:
                break
            r = c
        return r

    def control_back(self, succ):
        """the first field from the successor on where the control byte is on with no event running (its state
        carried from the last change: control may come back in the scene's last field), before the next event
        starts; None if the next event comes first or the run ends"""
        nxt = min([f for f, e in self.events() if f > succ], default=None)
        cand = sorted(set([succ] + [f for f, c, mode, lv, act in self.c if f > succ] +
                          [f for f, mode, e, h, mv, st, w in self.ev if f > succ]))
        for F in cand:
            if nxt is not None and F >= nxt:
                return None
            if self.ctrl_at(F) == 1 and self.ev_at(F) < 0:
                return F
        return None

    def reset_after(self, cb, hz):
        """the first field after control came back (cb) where the task lists are torn down (a "ptk:" line with at
        most one task: the game's load task alone, as at every level or field load) or the level or act changes,
        before the next event and up to field hz; None if the place goes on"""
        nxt = min([f for f, e in self.events() if f > cb], default=None)
        lim = min(hz, nxt) if nxt is not None else hz
        lv = lvact_at(self, cb)
        for f, c, l, a, n, h in self.ptk:
            if cb < f <= lim and (n <= 1 or (l, a) != lv):
                return f
        return None

    def places(self, lo, hi):
        """the (level, act) pairs the run shows from field lo to field hi (the control lines and the task lines)"""
        s = set()
        p = lvact_at(self, lo)
        if p:
            s.add(p)
        s.update((lv, act) for f, lv, act in self.places_log if lo <= f <= hi)
        return s


def start_values(*runs):
    """the regions' values before the first logged change, taken from the first OLD of each address (all runs share
    the start)"""
    init = {}
    for R in runs:
        for f, ev, thr, pc, a, o, n in R.pst:
            init.setdefault(a, o)
        for f, a, o, n in R.pch:
            init.setdefault(a, o)
    return init


# ---------------------------------------------------------------------------------------------------- moments

def moments(W, e0, sweep=8):
    """the press fields for scene e0 from the watched run W (judgement 3.2): the first skippable field, one parked
    field inside each window between two stores into the saved regions (any writer) while the scene runs, the last
    parked field before the end function, a press at the start of the longest stretch out of the frame wait (a voice
    load: it must wait), and an even sweep of `sweep` parked fields. Returns [(name, press field, lo, hi)]: the skip
    must land on a parked field in [lo, hi]."""
    rows = [(f, st, pk) for f, e, st, pk, rn, g in W.b if e == e0]
    if not rows:
        return [], None
    st2 = min([f for f, st, pk in rows if st == 2], default=rows[-1][0] + 1)
    park = [f for f, st, pk in rows if st == 1 and pk == 1 and f < st2]
    if not park:
        return [], None
    sp = W.span(e0)
    stores = sorted(set(f for f, ev, thr, pc, a, o, n in W.pst if ev == e0 and park[0] <= f < st2))
    res = [('first', park[0], park[0], park[0])]
    edges = [park[0]] + [s for s in stores if s > park[0]] + [st2]
    for i in range(len(edges) - 1):
        lo, hi = edges[i], edges[i + 1] - 1
        c = [f for f in park if lo <= f <= hi]
        if c:
            res.append(('w%d' % lo, c[len(c) // 2], lo, hi))
    res.append(('last', park[-1], park[-1], park[-1]))
    # a press right at the boundary of a press in the start-up (the start task gone, the level out of its start):
    # it lands right after it
    off = W.start_off(sp[0]) if W.pss else None
    if off is not None and off > sp[0]:
        res.append(('after', off + FRAMEWAIT_LAT, off, st2))
    np_ = [f for f, st, pk in rows if st == 1 and pk == 0 and f < st2]
    runs_ = []
    for f in np_:
        if runs_ and f == runs_[-1][1] + 1:
            runs_[-1][1] = f
        else:
            runs_.append([f, f])
    if runs_:
        a, b = max(runs_, key=lambda x: x[1] - x[0])
        nxt = min([f for f in park if f > b], default=None)
        if nxt is not None and b - a >= 3:
            res.append(('voice', a + FRAMEWAIT_LAT, nxt, nxt))  # pressed at a: acted on out of the wait
    if sweep < 0:  # auto: one sweep point every 600 parked fields, at least 4
        sweep = max(4, len(park) // 600)
    if sweep and len(park) > 2:
        for k in range(1, sweep + 1):
            t = park[k * (len(park) - 1) // (sweep + 1)]
            res.append(('s%d' % k, t, t, t))
    out, seen = [], set()
    s0 = sp[0]  # a press is taken only while the scene runs: never before its first field
    for name, t, lo, hi in res:
        press = max(t - FRAMEWAIT_LAT, s0)
        if name == 'first':
            press, hi = s0, (edges[1] - 1 if len(edges) > 1 else hi)  # lands at the first field it can
        if press in seen:
            continue
        seen.add(press)
        out.append((name, press, lo, hi))
    return out, (sp, st2, len(park), stores)


# ---------------------------------------------------------------------------------------------------- verdict

def skip_fields(S, e0):
    out = []
    for l in S.skips:
        p = l.split()
        if len(p) > 4 and p[3] == 'scene' and p[4] == 'EV%04X' % e0:
            out.append(int(p[2]))
    return out


def end_point(R, after):
    """where a comparison ends: the first save after `after` if the run has one, else the first free control"""
    sv = [f for f in R.saves if f > after]
    fc = R.free_ctrl(after)  # none (control came back in the scene's last field): the run's end, idle in both
    return (sv[0], 'save') if sv else (fc, 'control') if fc else (R.last, 'run end')


def lvact_at(R, F):
    """the level and act at field F: the latest of the control lines, the task lines and the event lines (a level
    loaded with control off shows first in a task or event line)"""
    best = (-1, None)
    for f, lv, act in R.places_log:
        if f <= F and f >= best[0]:
            best = (f, (lv, act))
    return best[1]


def compare(W, S, e0, scene_thr=None, settle=None):
    """the verdict of the skipped run S against the watched run W for scene e0 (judgement 3.2). Returns (ok, lines,
    facts)"""
    L, bad = [], []
    fs = skip_fields(S, e0)
    if not fs:
        return False, ['no skip of EV%04X made: %s' % (e0, S.summary)], {'reason': 'press not taken'}
    f0 = fs[0]
    spW, spS = W.span(e0), S.span(e0)
    if not spW or not spS or spW[0] != spS[0]:
        return False, ['the scene starts differently: watched %s skipped %s' % (spW, spS)], {'reason': 'start differs'}
    succW, succS = spW[1], spS[1]
    if succW is None or succS is None:
        return False, ['the scene does not end inside the run (watched %s, skipped %s)' % (succW, succS)], \
            {'reason': 'no end in the run'}
    # 5: the events after the scene, in order
    after = lambda R, s: [e for f, e in R.events() if f >= s]
    oW, oS = after(W, succW), after(S, succS)
    n = min(len(oW), len(oS))
    if oW[:n] != oS[:n]:
        bad.append('event order')
    L.append('events after: watched %s skipped %s%s' % (
        ' '.join('%04X' % e for e in oW[:8]), ' '.join('%04X' % e for e in oS[:8]),
        '' if n else ' (no event after the scene in both runs: the order check is not exercised)'))
    endW, kW = end_point(W, succW - 1)
    endS, kS = end_point(S, succS - 1)
    if kW != kS:
        bad.append('end point kind (%s / %s)' % (kW, kS))
    init = start_values(W, S)
    fcW, fcS = W.free_ctrl(succW - 1), S.free_ctrl(succS - 1)
    cbW, cbS = W.control_back(succW), S.control_back(succS)
    points = [('successor', succW, succS)]
    if cbW and cbS:
        points.append(('control back', cbW, cbS))
    if fcW and fcS:
        points.append(('first free control', fcW, fcS))
    points.append(('end (%s)' % kW, endW, endS))
    for name, FW, FS in points:
        mW, mS = W.values_at(FW, init), S.values_at(FS, init)
        d = sorted(a for a in set(mW) | set(mS) if mW.get(a, init.get(a)) != mS.get(a, init.get(a)))
        L.append('saved regions at %s (watched %d, skipped %d): %s' % (
            name, FW, FS, 'EQUAL' if not d else '%d bytes differ: ' % len(d) + ' '.join(
                '%08X:%02X/%02X' % (a, mW.get(a, init.get(a)), mS.get(a, init.get(a))) for a in d[:12])))
        if d:
            bad.append('values at ' + name)
    # 4: the store log (every store instruction into the saved regions, any writer)
    stW = [(pc, a, nv, thr, f) for f, ev, thr, pc, a, o, nv in W.pst if f0 <= f <= endW]
    stS = [(pc, a, nv, thr, f) for f, ev, thr, pc, a, o, nv in S.pst if f0 <= f <= endS]
    kWs, kSs = set(x[:3] for x in stW), set(x[:3] for x in stS)
    extra = sorted(kSs - kWs)
    st2W = min([f for f, e, st, pk, rn, g in W.b if e == e0 and st == 2], default=succW)
    # the cut part's writers: the scene's script thread (named by the skip's own line) and the threads that first
    # run after the scene's first field in the watched run (the threads it started); never the main thread or 0
    if scene_thr is None:
        m = [l.split() for l in S.skips if ' scene EV%04X ' % e0 in l and ' thread ' in l]
        scene_thr = int(m[0][m[0].index('thread') + 1], 16) if m else None
    seen_before = set(thr for f, ev, thr, pc, a, o, nv in W.pst if f < spW[0]) | \
        set(thr for f, ev, thr, pc, a, v in W.prd if f < spW[0])
    late = set(thr for f, ev, thr, pc, a, o, nv in W.pst if f >= spW[0]) - seen_before - {MAIN_THR, 0}
    cut_thr = ({scene_thr} if scene_thr else set()) | late
    cut, outside = [], []
    for pc, a, nv, thr, f in stW:
        if (pc, a, nv) in kSs:
            continue
        in_cut = f < st2W and thr in cut_thr
        (cut if in_cut else outside).append((pc, a, nv, thr, f))
    L.append('stores from the skip: watched %d, skipped %d; skipped-only %d%s; watched-only %d in the cut part%s, %d '
             'outside it%s' % (len(stW), len(stS), len(extra), (' ' + ' '.join('%08X@%08X=%02X' % (a, pc, v) for pc, a, v in extra[:8])) if extra else '',
                               len(cut), (' ' + ' '.join('%08X=%02X@%d' % (a, v, f) for pc, a, v, t, f in cut[:8])) if cut else '',
                               len(outside), (' ' + ' '.join('%08X=%02X@%d(pc %08X thr %08X)' % (a, v, f, pc, t) for pc, a, v, t, f in outside[:6])) if outside else ''))
    if extra:
        bad.append('skipped-only stores')
    if outside:
        bad.append('watched-only stores outside the cut')
    # how often each (instruction, byte, value) store came (informational: a skip shortens loops legitimately)
    from collections import Counter
    cW_, cS_ = Counter(x[:3] for x in stW if x[4] >= succW), Counter(x[:3] for x in stS if x[4] >= succS)
    nrep = sum(1 for k in set(cW_) | set(cS_) if cW_.get(k, 0) != cS_.get(k, 0))
    L.append('repeat counts from the successor: %d of %d (instruction, byte, value) differ (informational)' % (
        nrep, len(set(cW_) | set(cS_))))
    # the order of the stores from the successor on; a store that repeats the last store into the same byte (same
    # instruction, same value) is not counted again: the story tick rewrites the place word every field it runs
    def seq(R, lo, hi):
        last, out = {}, []
        for f, ev, thr, pc, a, o, nv in R.pst:
            if lo <= f <= hi:
                if last.get(a) == (pc, nv):
                    continue
                last[a] = (pc, nv)
                out.append((pc, a, nv))
        return out
    seqW, seqS = seq(W, succW, endW), seq(S, succS, endS)
    if seqW != seqS:
        k = next((i for i in range(min(len(seqW), len(seqS))) if seqW[i] != seqS[i]), min(len(seqW), len(seqS)))
        hx = lambda t: '%08X@%08X=%02X' % (t[1], t[0], t[2]) if t else '-'
        L.append('store sequence from the successor: DIFFERENT at #%d of %d/%d (%s / %s)' % (
            k, len(seqW), len(seqS), hx(seqW[k] if k < len(seqW) else None), hx(seqS[k] if k < len(seqS) else None)))
        bad.append('store sequence')
    else:
        L.append('store sequence from the successor: equal (%d stores)' % len(seqW))
    # blind spots: changes no store instruction made
    chW = [(a, nv) for f, a, o, nv in W.pch if f0 <= f <= endW and (f, a, nv) not in W.poked]
    chS = [(a, nv) for f, a, o, nv in S.pch if f0 <= f <= endS and (f, a, nv) not in S.poked]
    own = [(f, a, nv) for f, a, o, nv in S.pch if f0 <= f <= endS and (f, a, nv) in S.poked]
    if own:
        L.append("the skip module's own writes into the saved regions: " + ' '.join('%08X=%02X@%d' % (a, v, f) for f, a, v in own))
    if chW or chS:
        L.append('unattributed changes: watched %d, skipped %d' % (len(chW), len(chS)))
        if sorted(set(chW)) != sorted(set(chS)):
            bad.append('unattributed changes differ')
    # 3: the saves after the skip, in their order among the following events, over the stretch both runs cover (the
    # skipped run is ahead by succW - succS fields): the same sequence, and the saved regions at full value at every
    # pair of corresponding saves. A save in one run only, or in another place among the events, fails.
    shift = succW - succS
    hzW, hzS = min(W.last, S.last + shift), min(S.last, W.last - shift)

    def toks(R, succ, hz):
        t = [(f, 'save') for f in R.saves if f0 < f <= hz] + [(f, 'EV%04X' % e) for f, e in R.events() if succ <= f <= hz]
        return sorted(t)
    tW, tS = toks(W, succW, hzW), toks(S, succS, hzS)
    nW, nS = [x[1] for x in tW], [x[1] for x in tS]
    pairs = list(zip([f for f, k in tW if k == 'save'], [f for f, k in tS if k == 'save']))
    if nW != nS:
        bad.append('saves (count or order)')
        L.append('saves and events after the skip, up to watched %d / skipped %d: DIFFERENT: watched %s / skipped %s' % (
            hzW, hzS, ' '.join('%s@%d' % (k, f) for f, k in tW[:8]), ' '.join('%s@%d' % (k, f) for f, k in tS[:8])))
    else:
        L.append('saves and events after the skip, up to watched %d / skipped %d: same sequence (%s)' % (
            hzW, hzS, ' '.join(nW[:8]) or 'none'))
    for k, (FW, FS) in enumerate(pairs[1:], 2):  # the first is the end point, compared above
        mW, mS = W.values_at(FW, init), S.values_at(FS, init)
        d = sorted(a for a in set(mW) | set(mS) if mW.get(a, init.get(a)) != mS.get(a, init.get(a)))
        L.append('saved regions at save %d (watched %d, skipped %d): %s' % (k, FW, FS, 'EQUAL' if not d else
                                                                          '%d bytes differ' % len(d)))
        if d:
            bad.append('values at save %d' % k)
    # the card after the last save of each run (the files hold the last write only): compared when both runs saved
    # as often after the skip
    svW, svS = [f for f in W.saves if f > f0], [f for f in S.saves if f > f0]
    cW, cS = W.card(), S.card()
    card_note = 'no save after the skip in either run: the record compared at full value instead'
    if svW or svS:
        if len(svW) != len(svS):
            card_note = 'saves after the skip in the whole runs: watched %d, skipped %d (the card files hold other ' \
                        'saves: not compared; the regions at every corresponding save compared at full value)' % (
                            len(svW), len(svS))
            if not svW or not svS:
                bad.append('a save in one run only')
        elif cW is None or cS is None or len(cW) != len(cS):
            bad.append('card files')
            card_note = 'card files missing or of other sizes'
        else:
            d = [i for i in range(len(cW)) if cW[i] != cS[i]]
            other = [i for i in d if i not in CARD_OK8]
            card_note = 'card after %d save(s): %d bytes differ%s, outside the accepted 8: %d' % (
                len(svW), len(d), (' at ' + ' '.join('%X' % i for i in d[:10])) if d else '', len(other))
            if other:
                bad.append('card')
    L.append(card_note)
    # the live task lists where control comes back (judgement 3.2): in the same place with no level change in between
    # (from the skip on, in both runs) they must be equal; the list is the one logged at that field (a "ptk:" line
    # comes at every change of the control byte and of the event, so there is one at the control field)
    task, facts_settle = 'not applicable', []
    if cbW is None and cbS is None:
        L.append('task lists: control does not come back before the next scene in either run (not applicable)')
    elif cbW is None or cbS is None:
        bad.append('control back in one run only')
        L.append('task lists: control comes back in one run only (watched %s, skipped %s)' % (cbW, cbS))
        task = 'FAIL'
    else:
        pW, pS = W.places(f0, cbW), S.places(f0, cbS)
        sameW, sameS = len(pW) == 1, len(pS) == 1 and pS == pW
        tW, tS = W.tasks_at(cbW), S.tasks_at(cbS)
        have = tW is not None and tS is not None and tW[0] == cbW and tS[0] == cbS
        desc = 'watched %d n %s %s, skipped %d n %s %s' % (cbW, tW[4] if tW else '-', tW[5] if tW else '-', cbS,
                                                            tS[4] if tS else '-', tS[5] if tS else '-')
        # control that comes back for a few fields before the place is torn down (a load follows the scene): the
        # player never walks on among the scene's leftovers, so the lists at control are not compared
        rW, rS = W.reset_after(cbW, hzW), S.reset_after(cbS, hzS)
        if rW is not None and rS is None and rW - shift > hzS:
            rS = rW - shift  # beyond the skipped run's end: not seen there
        if rS is not None and rW is None and rS + shift > hzW:
            rW = rS + shift
        if sameW and sameS and (rW is None) != (rS is None):
            bad.append('task lists (the place is torn down in one run only)')
            task = 'FAIL'
            L.append('task lists at control back: the place is torn down in one run only (watched %s, skipped %s): %s'
                     % (rW, rS, desc))
        elif sameW and sameS and rW is not None and rS - cbS <= rW - cbW + 2:
            L.append('task lists at control back: control for %d / %d fields, then the place is torn down (watched %d, '
                     'skipped %d): not compared (informational): %s' % (rW - cbW, rS - cbS, rW, rS, desc))
        elif not sameW and not sameS:
            L.append('task lists at control back (after a level change: informational): ' + desc)
        elif sameW != sameS:
            bad.append('task lists (place)')
            task = 'FAIL'
            L.append('task lists at control back: the place differs (watched %s, skipped %s): %s' % (
                sorted(pW), sorted(pS), desc))
        elif not have:
            bad.append('task lists (not logged)')
            task = 'FAIL'
            L.append('task lists at control back (same place): no list logged at the control field: ' + desc)
        else:
            eq = tW[4:] == tS[4:]
            task = 'EQUAL' if eq else 'FAIL'
            longer = '' if rW is None else ' (the skipped run keeps control %d fields before the place is torn down, ' \
                'the watched run %d: the rule applies)' % (rS - cbS, rW - cbW)
            L.append('task lists at control back (same place %d,%d, no level change): %s: %s%s' % (
                pW.copy().pop() + ('EQUAL' if eq else 'DIFFERENT', desc, longer)))
            # watching gives control for a few fields, then the place is torn down: a skip that gives it for longer
            # (the stage's exit put off: a cut in the level's start, skip-c D2) fails even with equal lists
            if rW is not None and rS is not None and rS - cbS > rW - cbW + 2:
                bad.append('control longer than watching')
                task = 'FAIL'
            if not eq:
                bad.append('task lists')
                # what differs (the main routines, list by list), and whether the lists settle later: the samples
                # 30 .. 1920 fields after control came back, while nothing else changed (runners since the review)
                from collections import Counter
                if cbW in W.ptl and cbS in S.ptl:
                    a, b = Counter(W.ptl[cbW]), Counter(S.ptl[cbS])
                    L.append('     at control: only watched %s; only skipped %s' % (
                        ' '.join('%d:%08X*%d' % (k[0], k[1], v) for k, v in sorted((a - b).items())[:10]) or '-',
                        ' '.join('%d:%08X*%d' % (k[0], k[1], v) for k, v in sorted((b - a).items())[:10]) or '-'))
                samp = []
                for dd in (30, 60, 120, 240, 480, 960, 1920):
                    xW, xS = W.ptl.get(cbW + dd), S.ptl.get(cbS + dd)
                    if xW is None or xS is None:
                        break
                    samp.append((dd, Counter(xW) == Counter(xS), W.tasks_at(cbW + dd)[4:] == S.tasks_at(cbS + dd)[4:]))
                # settled: the lists identical (the same tasks in the same order) at a sample and at every later one,
                # with at least one later sample to show it stays
                st = next((dd for dd, m, h in samp if h and all(h2 for d2, m2, h2 in samp if d2 >= dd) and
                           any(d2 > dd for d2, m2, h2 in samp)), None)
                stm = next((dd for dd, m, h in samp if m and all(m2 for d2, m2, h2 in samp if d2 >= dd)), None)
                L.append('     later samples (fields after control: same routines / same lists): %s; %s' % (
                    ' '.join('+%d %s/%s' % (dd, 'Y' if m else 'n', 'Y' if h else 'n') for dd, m, h in samp) or 'none logged',
                    ('lists identical from +%d on' % st) if st is not None else
                    ('the same routines from +%d on, in another order' % stm) if stm is not None else
                    'not settled' if samp else 'settling not measured'))
                facts_settle.append(st if samp else -1)
                if settle is not None and st is not None and st <= settle:
                    bad.remove('task lists')
                    task = 'SETTLED'
                    L.append('     passed under --settle %d (identical from +%d on)' % (settle, st))
    ok = not bad
    return ok, L, {'f0': f0, 'succ': (succW, succS), 'end': (endW, endS, kW), 'fails': bad, 'task': task,
                   'saves': len(pairs), 'events': n, 'settle': facts_settle[0] if facts_settle else None}


def is_packer(pc):
    """the save's packing code (sceneprove.c is_packer): it copies every flag into the save buffer at a save"""
    pc |= 0x80000000
    return 0x8C088470 <= pc < 0x8C088C74 or 0x8C10CD74 <= pc < 0x8C10CDDA or 0x8C10D180 <= pc < 0x8C10D258


BULK = 64  # a pc outside the packer that reads this many distinct saved bytes is a bulk reader nobody listed: FAIL


def context(runs, e0, ends):
    """the scene's context: the saved bytes some run read before any store wrote them, between the scene's first field
    and that run's end point, with their values at the scene's start. The save packer's reads (is_packer) are left
    out, but only where the runner logs every packer read (Run.pk_all: then a later read by the game's own code is
    logged too) and only at a pack (a field where the packer also stores); in an older run, whose log shows only a
    byte's first read, a packer read that comes first stays in the context (strict). Returns (context, notes, bad):
    bad names an unlisted bulk reader or a packer read outside a pack."""
    ctx, notes, bad = {}, [], []
    for R, end in zip(runs, ends):
        sp = R.span(e0)
        if not sp:
            continue
        s0 = sp[0]
        packs = set(f for f, ev, thr, pc, a, o, n in R.pst if is_packer(pc))
        first = {}
        perpc = {}
        for kind, i in R.order:
            if kind == 's':
                f, ev, thr, pc, a, o, n = R.pst[i]
                if s0 <= f <= end:
                    first.setdefault(a, ('s', pc, o))
            else:
                f, ev, thr, pc, a, v = R.prd[i]
                if not (s0 <= f <= end):
                    continue
                if is_packer(pc):
                    if f not in packs:
                        bad.append('packer read outside a pack (%s field %d pc %08X)' % (os.path.basename(R.d), f, pc))
                    if R.pk_all:
                        continue
                else:
                    perpc.setdefault(pc, set()).add(a)
                first.setdefault(a, ('r', pc, v))
        for pc, s in perpc.items():
            if len(s) >= BULK:
                bad.append('unlisted bulk reader pc %08X (%d bytes, %s)' % (pc, len(s), os.path.basename(R.d)))
        if not R.pk_all:
            notes.append('%s: an older log (only first reads): packer reads that came first stay in' % os.path.basename(R.d))
        for a, (k, pc, v) in first.items():
            if k == 'r':
                ctx.setdefault(a, (v, pc))
    return dict(sorted(ctx.items())), notes, sorted(set(bad))


def natural(A, B, e0):
    """one scene in two sessions that start it (a recording of natural play and the tool's own start): the stores
    into the saved regions from its first field to the end of the stretch without an event after it (the story code
    after it included), as (pc, byte, old, new) sequences; and the bytes read before written in that stretch"""
    out = []
    for R in (A, B):
        sp = R.span(e0)
        if not sp or sp[1] is None:
            return 'EV%04X: not run to its end in %s' % (e0, R.d)
        nxt = [f for f, e in R.events() if f >= sp[1]]
        end = (nxt[0] - 1) if nxt else R.last
        fc = next((f for f, c, mode, lv, act in R.c if c == 1 and f >= sp[1] - 1), None)  # control back
        if fc and fc < end:
            end = fc
        last, st = {}, []
        for f, ev, thr, pc, a, o, n in R.pst:  # a store repeating the last one into that byte is not counted again
            if sp[0] <= f <= end and last.get(a) != (pc, n):
                last[a] = (pc, n)
                st.append((pc, a, o, n))
        ctx, notes, cbad = context([R], e0, [end])
        out.append((sp, end, st, ctx))
    (spA, eA, sA, cA), (spB, eB, sB, cB) = out
    same_st = sA == sB
    keys = sorted(set(cA) | set(cB))
    dctx = [k for k in keys if (cA.get(k) or (None,))[0] != (cB.get(k) or (None,))[0]]
    r = 'EV%04X: fields %d-%d (to %d) / %d-%d (to %d); stores %d / %d %s; context %d / %d bytes, %s' % (
        e0, spA[0], spA[1], eA, spB[0], spB[1], eB, len(sA), len(sB), 'EQUAL' if same_st else 'DIFFERENT', len(cA), len(cB),
        'EQUAL' if not dctx else '%d differ: ' % len(dctx) + ' '.join(
            '%08X:%s/%s' % (k, '%02X' % cA[k][0] if k in cA else '-', '%02X' % cB[k][0] if k in cB else '-') for k in dctx[:16]))
    if not same_st:
        k = next((i for i in range(min(len(sA), len(sB))) if sA[i] != sB[i]), min(len(sA), len(sB)))
        f = lambda t: '%08X@%08X %02X>%02X' % (t[1], t[0], t[2], t[3]) if t else '-'
        r += '\n   first store difference #%d: %s / %s' % (k, f(sA[k] if k < len(sA) else None), f(sB[k] if k < len(sB) else None))
    return r


def fnv(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def ctx_hash(ctx):
    return fnv(b''.join(a.to_bytes(4, 'little') + bytes([v]) for a, (v, pc) in sorted(ctx.items())))


# ---------------------------------------------------------------------------------------------------- one scene

def scene(exe, out, e0, ch, script, fields=13000, sweep=4, exact=False, card0=None, watched=None, tag=None,
          replay=True, extra=()):
    t0 = time.time()
    tag = tag or 'EV%04X' % e0
    log = open(os.path.join(out, tag + '.verdict.txt'), 'a')

    def say(s):
        print(s, flush=True)
        log.write(s + '\n')
        log.flush()
    say('== %s char %d script "%s" %s, %s' % (tag, ch, script, 'exact' if exact else 'fast', time.strftime('%H:%M:%S')))
    wd = watched or run(exe, out, tag + '_w', fields, script, extra, exact=exact, card0=card0)
    W = Run(wd)
    sp = W.span(e0)
    if not sp:
        say('FAILED EV%04X char %d: the scene never ran in the watched run' % (e0, ch))
        return None
    ws = sorted(set(W.w256(e0)))
    mom, info = moments(W, e0, sweep)
    say('watched: EV%04X fields %d-%s, state 2 at %s, %d parked fields, stores in it at %s; w256 %s' % (
        e0, sp[0], sp[1], info[1] if info else '-', info[2] if info else 0, info[3] if info else '-', ' '.join(ws)))
    if not mom:
        say('FAILED EV%04X char %d: no parked field (the skip can never act)' % (e0, ch))
        return None
    endW, kW = end_point(W, (sp[1] or W.last) - 1)
    need = min(fields, (endW or fields) + 600)
    for name, press, lo, hi in mom:
        run(exe, out, '%s_%s' % (tag, name), need, script + ';%d:skip' % press, extra, exact=exact, card0=card0)
    if replay:  # the recording of the first moment's session, replayed (a determinism check of the session)
        name = mom[0][0]
        rr = run_replay(exe, out, '%s_rp' % tag, need, os.path.join(out, '%s_%s' % (tag, name), 'log.txt'), exact,
                        card0)
        say('replay of %s on the interpreter: %s' % (name, rr))
    line = verdict(out, tag, e0, ch, W, sweep, ('story start char %d' % ch) if script == '1100:char %d' % ch
                   else script, say, 'exact' if exact else 'fast')
    say('pc minutes %.1f' % ((time.time() - t0) / 60))
    log.close()
    return line


def bound(exe, out, e0, ch, script, watched, fields, extra=(), tag=None):
    """the negative control of the start-up rule (sceneskip.h, "A press in a scene's start-up"): with the deferral off
    (SA_SKIP_NODEFER=1), a press in the scene's first field and one that lands on the last parked field before the
    start task goes; each compared with the watched run. They may fail: a FAIL shows the boundary is needed there, a
    PASS that it is conservative. Writes DIR/TAG.bound.txt; the verdict does not use them."""
    tag = tag or 'EV%04X' % e0
    W = Run(watched)
    sp = W.span(e0)
    rows = [(f, st, pk) for f, e, st, pk, rn, g in W.b if e == e0]
    park = [f for f, st, pk in rows if st == 1 and pk == 1]
    off = W.start_off(sp[0]) if sp else None
    lines = ['== %s bound: scene %s, start task gone at %s' % (tag, sp, off)]
    if not sp or not park or off is None:
        lines.append('not run: no scene, no parked field or no start-task line')
    else:
        before = [f for f in park if f < off]
        mom = [('nd_first', sp[0])]
        if before and before[-1] - FRAMEWAIT_LAT > sp[0]:
            mom.append(('nd_before', before[-1] - FRAMEWAIT_LAT))
        endW, kW = end_point(W, (sp[1] or W.last) - 1)
        need = min(fields, (endW or fields) + 600)
        for name, press in mom:
            d = run(exe, out, '%s_%s' % (tag, name), need, script + ';%d:skip' % press,
                    list(extra) + ['SA_SKIP_NODEFER=1'])
            S = Run(d)
            ok, ls, facts = compare(W, S, e0)
            fs = skip_fields(S, e0)
            lines.append('-- %s pressed %d landed %s (start task gone at %d): %s' % (
                name, press, fs[0] if fs else None, off, 'PASS' if ok else 'FAIL ' + ', '.join(
                    facts.get('fails') or [facts.get('reason', '?')])))
            lines += ['     ' + x for x in ls]
    with open(os.path.join(out, tag + '.bound.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines), flush=True)


def verdict(out, tag, e0, ch, W, sweep, path, say, mode='fast', settle=None):
    """the scene's verdict from its run folders out/TAG_<moment> against the watched run W (no new runs): every
    skip run compared (compare), the context (context), the reads of the story index and the last-story word, the
    replay, and the PROVEN or FAILED line"""
    mom = moments(W, e0, sweep)[0]
    ws = sorted(set(W.w256(e0)))
    runs, ends, fails, n, ntask, nsave = [W], [end_point(W, W.span(e0)[1] - 1)[0]], set(), 0, 0, 0
    nsettled = 0
    for name, press, lo, hi in mom:
        d = '%s_%s' % (tag, name)
        if not os.path.isdir(os.path.join(out, d)):
            fails.add('run missing: ' + d)
            continue
        S = Run(os.path.join(out, d))
        ok, lines, facts = compare(W, S, e0, settle=settle)
        fs = skip_fields(S, e0)
        land = fs[0] if fs else None
        if land is not None and not (lo <= land <= hi) and not (name.startswith('s') or name in ('first', 'after')):
            ok = False
            facts.setdefault('fails', []).append('landed outside its window')
            lines.append('landed at %d, outside its window %d-%d' % (land, lo, hi))
        n += 1
        ntask += facts.get('task') == 'EQUAL'
        nsettled += facts.get('task') == 'SETTLED'
        nsave += facts.get('saves', 0) > 1
        if not ok:
            fails.update(facts.get('fails') or [facts.get('reason', '?')])
        runs.append(S)
        ends.append(facts['end'][1] if 'end' in facts else S.last)
        say('-- %s pressed %d landed %s: %s' % (d, press, land, 'PASS' if ok else 'FAIL ' + ', '.join(
            facts.get('fails') or [facts.get('reason', '?')])))
        for l in lines:
            say('     ' + l)
    ctx, notes, cbad = context(runs, e0, ends)
    fails.update(cbad)
    with open(os.path.join(out, tag + '.ctx.txt'), 'w') as f:
        for k, (v, pc) in ctx.items():
            f.write('%08X %02X read first at pc %08X\n' % (k, v, pc))
    say('context: %d bytes read before written, hash %08X%s%s' % (len(ctx), ctx_hash(ctx), ''.join(
        '; ' + x for x in notes[:3]), ''.join('; ' + x for x in cbad)))
    # the story start (judgement 3.2 (a), review C3): the title's write set, and who reads the story index or the
    # last-story word from the scene's first field to each run's end point
    start = 'sonic' if ch == 0 else 'title-set' if all(R.title_set for R in runs) else 'char-only'
    xr = set()
    watched = all(R.pk_all for R in runs)  # the same runner change brought the read watch
    for R, end in zip(runs, ends):
        s0 = R.span(e0)[0]
        xr.update(('%08X' % a, '%08X' % pc, v) for f, ev, thr, pc, a, v, k in R.xr if k == 'r' and s0 <= f <= end)
    say('story start: %s; reads of the story index / last-story word from the scene to the end point: %s' % (
        start, ('none' if not xr else ' '.join('%s@%s=%X' % x for x in sorted(xr))) if watched else
        'not watched (older log)'))
    rp = os.path.join(out, tag + '_rp', 'out.txt')
    rep = next((l.strip() for l in open(rp, errors='replace') if l.startswith('replay: OK') or 'MISMATCH' in l),
               'replay: none') if os.path.exists(rp) else 'replay: not run'
    say('replay: %s' % rep)
    if len(ws) != 1:
        fails.add('code window not constant (%s)' % ' '.join(ws))
    if not rep.startswith('replay: OK'):
        fails.add(rep)
    if not fails:
        line = 'PROVEN EV%04X char %d win 256 hash %s ctx %d:%08X runs %d path "%s" mode %s start %s tasks %d/%d ' \
               'multisave %d' % (e0, ch, ws[0], len(ctx), ctx_hash(ctx), n, path, mode, start, ntask, n, nsave)
        if nsettled:
            line += ' settled %d under --settle %d' % (nsettled, settle)
    else:
        line = 'FAILED EV%04X char %d: %s' % (e0, ch, '; '.join(sorted(fails)))
    say(line)
    return line


def run_replay(exe, out, name, fields, logp, exact, card0=None):
    """replay a skip session's recording (its log.txt) on this runner: the verdict line. card0: the card the session
    started from (a copy goes into the replay's folder; without it the replay starts from a blank card)"""
    localenv.load()
    d = os.path.join(out, name)
    os.makedirs(os.path.join(d, 'build', 'host'), exist_ok=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith('SA_')}
    env.update(SA_REPLAY=logp.replace('\\', '/'), SA_WARP_SHADOW='1', SA_NO_RENDER='1', SA_NO_RECOMP='1',
               SA_STATELOG='1')
    if card0:
        card = os.path.join(d, 'card.bin')
        with open(card0, 'rb') as a, open(card, 'wb') as b:
            b.write(a.read())
        env.update(SA_VMU=card.replace('\\', '/'), SA_VMU_RW='1')
    content = localenv.content_dir(None)
    with open(os.path.join(d, 'out.txt'), 'wb') as f:
        subprocess.call([exe, content, os.environ.get('SA_GDI'), str(fields)], cwd=d, env=env, stdout=f,
                        stderr=subprocess.STDOUT)
    for f in os.listdir(os.path.join(d, 'build', 'host')):  # the state log's 16 MiB RAM image: not needed here
        if f.endswith('.bin'):
            os.remove(os.path.join(d, 'build', 'host', f))
    lines = [l.strip() for l in open(os.path.join(d, 'out.txt'), errors='replace')
             if l.startswith('replay: OK') or l.startswith('replay: MISMATCH') or 'MISMATCH' in l]
    return lines[0] if lines else 'replay: no verdict line'


# ---------------------------------------------------------------------------------------------------- the table diff

def disc_windows():
    """the 256-byte code window's FNV-1a for every scene script on the disc (EVxxxx.PRS: word 0 its entry, the
    overlay at 0x0CB80000), read in memory: {event: hash}"""
    import struct
    localenv.load()
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'disc'))
    import gdls
    import prs
    t = gdls.open_data_track(os.environ['SA_GDI'])
    out = {}
    for lba, size, path in gdls.root_files(t):
        n = path.split('/')[-1].upper()
        if not (n.startswith('EV') and n.endswith('.PRS') and len(n) == 10):
            continue
        ov = prs.decompress(t.read(lba, size))
        if len(ov) < 4:
            continue
        off = (struct.unpack_from('<I', ov, 0)[0] & 0x1FFFFFFF) - 0x0CB80000
        if 8 <= off and off + 256 <= len(ov):
            out[int(n[2:6], 16)] = fnv(ov[off:off + 256])
    return out


def table_diff(paths, table, allow=False, keep=()):
    """paths: per-scene verdict files (DIR/TAG.verdict.txt; the context is DIR/TAG.ctx.txt). A row whose path is not
    a plain story start, or whose non-Sonic start lacked the title's write set, is refused unless allow (then it is
    marked). keep: (verdict file, reason) of rows already in the table that are kept open by a decision although
    they did not prove (their window and hash from the table, their context from the file's ctx). Returns the C
    text of g_skip_proven with its context arrays (sceneskip.h SkipProven, SkipCtx), to replace the table's block
    from "/* sceneprove: rows" to the list's end, and a report."""
    rows, refused, failed = [], [], []

    def ctx_of(p):
        tag = os.path.basename(p).replace('.verdict.txt', '')
        cf = os.path.join(os.path.dirname(p), tag + '.ctx.txt')
        return cf, ([l.split()[:2] for l in open(cf)] if os.path.exists(cf) else None)
    for p in paths:
        cf, ctxs = ctx_of(p)
        for l in open(p):
            f = re.match(r'FAILED EV([0-9A-F]{4}) char (\d): (.*)', l)
            if f:
                failed.append((int(f.group(1), 16), int(f.group(2)), f.group(3).strip()))
            m = re.match(r'PROVEN EV([0-9A-F]{4}) char (\d) win (\d+) hash ([0-9A-F]{8}) ctx (\d+):([0-9A-F]{8}) '
                         r'runs (\d+) path "([^"]*)" mode \w+ start ([\w-]+)', l)
            if not m:
                continue
            e, pth, start = int(m.group(1), 16), m.group(8), m.group(9)
            plain = pth.startswith('story start') and start != 'char-only' and ' settled ' not in l
            if ctxs is None or len(ctxs) != int(m.group(5)):
                refused.append('EV%04X: context file %s missing or not the verdict\'s' % (e, cf))
                continue
            if not plain and not allow:
                refused.append('EV%04X: path "%s", start %s: not a plain story start (--allow-path to emit it marked)'
                               % (e, pth, start))
                continue
            why = '%sproven on the PC: %s runs, path "%s", start %s' % (
                '' if plain else 'NOT A PLAIN STORY START; ', m.group(7), pth, start)
            rows.append((e, int(m.group(2)), int(m.group(3)), m.group(4), ctxs, why))
    src = open(table).read().split('\n')
    i0 = next(i for i, l in enumerate(src) if 'g_skip_proven[]' in l)
    i1 = next(i for i in range(i0, len(src)) if '{0xFFFF, 0' in src[i])
    have = {}
    for i in range(i0, i1):
        m = re.search(r'\{0x([0-9A-F]{4}), (\d), (\d+), 0x([0-9A-F]{8})u[,}]', src[i])
        if m:
            have[(int(m.group(1), 16), int(m.group(2)))] = (int(m.group(3)), m.group(4), i)
    for p, reason in keep:
        cf, ctxs = ctx_of(p)
        ev = re.search(r'EV([0-9A-F]{4})', os.path.basename(p))
        e = int(ev.group(1), 16) if ev else -1
        hit = [(k, v) for k, v in have.items() if k[0] == e]
        if not hit or ctxs is None:
            refused.append('kept EV%04X: no table row or no context file %s' % (e, cf))
            continue
        (e_, c), (w, h, i) = hit[0]
        rows.append((e, c, w, h, ctxs, 'KEPT although it did not prove (%s)' % reason))
    win = disc_windows()

    def uniq(e, h):
        hv = int(h, 16)
        same = sorted(x for x, v in win.items() if v == hv and x != e)
        if win.get(e) != hv:
            return 'WINDOW NOT THE DISC SCRIPT\'S'
        if same:
            return 'WINDOW SHARED with ' + ' '.join('EV%04X' % x for x in same)
        return 'window unique among the %d scene scripts with 256 bytes at their entry' % len(win)
    rep = ['# refused: ' + ('; '.join(refused) if refused else 'none'),
           '# rows in the table that did NOT re-prove: ' + ('; '.join(
               'EV%04X char %d (%s)' % x for x in failed if (x[0], x[1]) in have) or 'none')]
    arrs, lst, n = [], [], {}
    for e, c, w, h, ctxs, why in sorted(rows, key=lambda r: (r[0], r[1])):
        k = n[(e, c)] = n.get((e, c), 0) + 1
        nm = 'k_ctx_%04X_%d%s' % (e, c, '' if k == 1 else '_%d' % k)
        body = ', '.join('{0x%su, 0x%s}' % (a, v) for a, v in ctxs)
        arrs.append('static const SkipCtx %s[] = {%s};' % (nm, body))
        lst.append('    {0x%04X, %d, %d, 0x%su, %d, %s}, /* %s; %s */' % (e, c, w, h, len(ctxs), nm, why, uniq(e, h)))
    import textwrap
    out = ['/* sceneprove: rows (made by tools/research/sceneprove.py diff; do not edit by hand) */']
    for a in arrs:
        head, rest = a.split('{', 1)
        out += textwrap.wrap(a, 120, subsequent_indent='    ', break_long_words=False, break_on_hyphens=False)
    out.append('const SkipProven g_skip_proven[] = {')
    for l in lst:
        out += textwrap.wrap(l, 120, subsequent_indent='     * ', break_long_words=False, break_on_hyphens=False)
    out += ['    {0xFFFF, 0, 0, 0, 0, 0},', '};']
    return '\n'.join(out), '\n'.join(rep)


def main():
    a = sys.argv[1:]
    if not a:
        print(__doc__)
        return 2

    def opt(k, d=None):
        if k in a:
            i = a.index(k)
            v = a[i + 1]
            del a[i:i + 2]
            return v
        return d

    def flag(k):
        if k in a:
            a.remove(k)
            return True
        return False
    cmd = a.pop(0)
    exe, out = opt('--exe'), opt('--out')
    exact = flag('--exact')
    if cmd == 'run':
        run(exe, out, a[0], int(a[1]), a[2], a[3:], exact)
    elif cmd == 'scene':
        fields, sweep, card = int(opt('--fields', 13000)), int(opt('--sweep', -1)), opt('--card')
        watched, tag = opt('--watched'), opt('--tag')
        extra = []
        while '--env' in a:
            extra.append(opt('--env'))
        r = scene(exe, out, int(a[0][2:], 16), int(a[1]), a[2], fields, sweep, exact, card, watched, tag,
                  not flag('--no-replay'), extra)
        return 0 if r and r.startswith('PROVEN') else 1
    elif cmd == 'bound':  # bound --exe X --out DIR EVxxxx CHAR SCRIPT --watched W [--fields N] [--env ...]
        fields, watched, tag = int(opt('--fields', 13000)), opt('--watched'), opt('--tag')
        extra = []
        while '--env' in a:
            extra.append(opt('--env'))
        bound(exe, out, int(a[0][2:], 16), int(a[1]), a[2], watched, fields, extra, tag)
    elif cmd == 'rescore':  # the verdict again from existing run folders: rescore TAG EVxxxx CHAR [WATCHED]
        tag, e0, ch = a[0], int(a[1][2:], 16), int(a[2])
        sweep, path = int(opt('--sweep', -1)), opt('--path', 'story start char %d' % ch)
        settle = opt('--settle')
        settle = int(settle) if settle is not None else None
        W = Run(os.path.join(out, a[3] if len(a) > 3 else tag + '_w'))
        vf = os.path.join(out, tag + '.verdict.txt')  # rewritten; the first one is kept as TAG.verdict.orig.txt
        if os.path.exists(vf) and not os.path.exists(os.path.join(out, tag + '.verdict.orig.txt')):
            os.rename(vf, os.path.join(out, tag + '.verdict.orig.txt'))
        with open(vf, 'w') as log:
            def say(s):
                print(s, flush=True)
                log.write(s + '\n')
            say('== %s rescored %s (run folders unchanged; the original verdict file: %s.verdict.orig.txt)' % (
                tag, time.strftime('%Y-%m-%d %H:%M'), tag))
            verdict(out, tag, e0, ch, W, sweep, path, say, settle=settle)
    elif cmd == 'natural':  # E1: natural RUN_A RUN_B EVxxxx...: is a scene the same in two sessions (store log, context)?
        A, B = Run(a[0]), Run(a[1])
        for x in a[2:]:
            print(natural(A, B, int(x[2:], 16)))
    elif cmd == 'cmp':
        ok, lines, facts = compare(Run(a[0]), Run(a[1]), int(a[2][2:], 16))
        print('\n'.join(lines))
        print('VERDICT:', 'PASS' if ok else 'FAIL ' + ', '.join(facts.get('fails', [facts.get('reason', '')])))
    elif cmd == 'ctx':
        R = Run(a[0])
        e0 = int(a[1][2:], 16)
        ctx, notes, cbad = context([R], e0, [end_point(R, (R.span(e0) or (0, R.last))[1] - 1)[0]])
        for k, (v, pc) in ctx.items():
            print('%08X %02X pc %08X' % (k, v, pc))
        print('notes:', notes, 'problems:', cbad)
    elif cmd == 'diff':
        allow = flag('--allow-path')
        keep = []
        while '--keep' in a:
            v = opt('--keep')
            keep.append(tuple(v.split('::', 1)) if '::' in v else (v, 'kept by decision'))
        c, rep = table_diff(a, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'source', 'core',
                                            'game', 'sceneskip_table.c'), allow, keep)
        print(rep)
        print(c)
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
