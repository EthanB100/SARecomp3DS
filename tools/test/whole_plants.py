#!/usr/bin/env python3
"""Planted faults for the whole functions: does the check find what a wrong generator or a wrong runtime would make?

usage: python -I tools/test/whole_plants.py --run "CMD" --exe EXE [--build "CMD" [--make "CMD"]] [--only r1,3,l1] [--set DIR] [--tries N] [--list]
  --run     runs {exe} over a session with the check (SA_WHOLE_SHADOW=1 and its settings, SA_WHOLE_END=1: it ends at the first
            fault) and must end with 0 when nothing was wrong, with another number else. What it prints is kept
  --deep    a second run for a fault of the generator or of a list that the first one didn't find: {pc} is the function that it
            stands in, for a list all that came out different (PC,...). The same check with many more tries, on them alone
            (SA_WHOLE_ONLY={pc})
  --exe     the fast PC runner. The faults of the runtime (source/core/whole.c, whole.h: WHOLE_PLANT, r1 to r13) are in it, and
            SA_WHOLE_PLANT in the environment of --run turns one on
  --build   the faults of the generator too (1 and up): makes the runner from the generated set. It runs in a copy of the
            checkout's source and tools (WORK/planted-tree, about 100 MB, removed at the end), in which alone the faults are
            planted, and must write --exe there (a path as seen from the checkout), for example --exe
            build/host-fast/sarecomp-host.exe --build "RECOMP_DIR=source/recomp_fast tools/run_host.sh --build-only". Every run
            is then one of the copy's runner. Nothing in the checkout changes, also when this tool is killed
  --make    the faults of the lists too (l1 and up; needs --build): makes the generated set anew, in the copy, from the lists of
            --lists (default tools/recomp), which are changed there for each fault: the step "whole" of docs/BUILDING.md
  --set     the generated set (default source/recomp_fast): recomp_whole_NN.c in the copy of it is changed for each fault
  --tries   how many places a fault is planted in, one after the other, until the run meets one (default 3): a place that the
            session never reaches says nothing
  --timeout seconds a run may take (default 1800): a fault that hangs the game is found too
Each row of PLANTS is one kind of mistake in what tools/recomp/sh4gen_whole.py writes: a pattern in the C of a whole function,
and what stands there with the fault. First the unchanged runner runs and must find nothing. One line a fault: found, or MISSED.
Exit 1 when one was missed or could not be planted.

docs/TESTING.md "Whole functions". No game data goes in or out: the changed files stay in the ignored set."""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import time

STATE = r'c->(?:r|fr)\[\d+\] = [^;]*; '
CALL = r'(?:WHOLE_DIRECT|whole_call|whole_out|whole_out_at)\('

# number, what the generator got wrong, pattern, replacement (a string or a function of the match), where it counts
PLANTS = [
    (1, 'an argument register is not handed over at a call', r'c->r\[(4|5)\] = r\1; (?=[^\n]*\n\s*left = %s)' % CALL, '', ''),
    (2, 'a stack word goes one word too low', r'S32\((-\d+)\) = c->pr;', lambda m: 'S32(%d) = c->pr;' % (int(m.group(1)) - 4), ''),
    (3, 'a saved register is not stored (its stack word stays as it was)', r'(    S32\(-\d+\) = r1[0-4];\n)', '', ''),
    (4, 'PR is not taken back from the stack', r'    c->pr = S32\(-\d+\);\n', '', ''),
    (5, 'a way costs one instruction too few', r'left -= (\d+); goto', lambda m: 'left -= %d; goto' % (int(m.group(1)) - 1), ''),
    (6, 'a branch is taken the other way', r'if \(!T\) \{ left', 'if (T) { left', ''),
    (7, 'a signed comparison is unsigned', r'T = \(s32\)(r\d+) (>=?) \(s32\)(r\d+);', r'T = \1 \2 \3;', ''),
    (8, 'a 16-bit load is not sign-extended', r'\(u32\)\(s32\)\(s16\)(mem_read16[^\n]*\n)(?!    r\d+ = r\d+ & 0xFFFF;)', r'(u32)\1', ''),
    (9, 'a delay slot runs after the branch', r'(    const u32 t_ = !?T;\n)(    [^\n]*;\n)(    if \(t_\) \{[^\n]*\}\n)', r'\1\3\2', ''),
    (10, 'a literal has one wrong bit', r'(r\d+ = 0x[0-9A-F]{7})([0-9A-F])u;', lambda m: '%s%Xu;' % (m.group(1), int(m.group(2), 16) ^ 4), ''),
    (11, 'a multiply-add is rounded once', r'= FCANON\((f\d+) \* (f\d+) \+ (f\d+)\)', r'= FCANON((f32)((double)\1 * (double)\2 + (double)\3))', ''),
    (12, 'an address group reads the neighbour', r'mem_read32g\((gp\d+_\d+), (\d+)u, ', lambda m: 'mem_read32g(%s, %du, ' % (m.group(1), int(m.group(2)) ^ 4), ''),
    (13, 'a leave goes on one instruction late', r'whole_leave\(c, 0x([0-9A-F]{8})u, ', lambda m: 'whole_leave(c, 0x%08Xu, ' % (int(m.group(1), 16) + 2), 'leave'),
    (14, 'a leave hands over a wrong r15', r'(whole_leave\(c, 0x[0-9A-F]{8}u, SP\()(-?\d+)\)', lambda m: '%s%d)' % (m.group(1), int(m.group(2)) - 4), 'leave'),
    (15, 'a register is missing at a leave', r'(if \(WHOLE_STOP(?:_QUIET)?\([^{]*\{ (?:c->f?r\[\d+\] = [^;]*; )*?)c->r\[(1[2-4]|[89])\] = r\2; ', r'\1', 'leave'),
    (16, 'the function goes on behind a call that left', r'(    )(if \(WHOLE_STOP\([^\n]*(?:whole_end|whole_leave)\([^\n]*)', r'\1if (left == WHOLE_LEFT) left = c->slice_left; if (0) \2', 'leave'),
    (17, 'a saved register is not given back at the end', r'    (r1[0-4]|r[89]) = S32\(-\d+\);\n', '', ''),
    (18, 'the result is not written at the end', r'c->r\[0\] = r0; (?=[^\n]*return left)', '', ''),
    (19, 'a vector comes back in the wrong order', r'(c->fr\[)(0|1)(\] = f2u\()f(0|1)(\);[^\n]*return left)', lambda m: '%s%s%sf%d%s' % (m.group(1), m.group(2), m.group(3), 1 - int(m.group(4)), m.group(5)), ''),
    (20, 'a result of a call is not read back', r'(\n\s*if \(WHOLE_STOP\([^\n]*\n[^\n]*?)(?:r0 = c->r\[0\]; ?|f0 = u2f\(c->fr\[0\]\); ?|r14 = c->r\[14\];)', r'\1', ''),
    (21, 'a shift by two shifts by one', r'(r\d+) <<= 2;', r'\1 <<= 1;', ''),
    (22, 'the stores are not counted', r'(?m)^    c->mem_stores\+\+;\n', '', 'all'),
    (23, 'a store is left out', r'    whole_w32\([^\n]*\);\n', '', ''),
    (24, 'a float comparison is turned round', r'T = (f\d+) > (f\d+);', r'T = \2 > \1;', ''),
    (25, 'a guessed call target is not tested', r'if \(UNLIKELY\((r1?\d) != 0x[0-9A-F]{8}u\)\) \{', 'if (0) {', ''),
    (26, 'a direct call may come back to another address unseen', r' \|\| UNLIKELY\(c->pr != 0x[0-9A-F]{8}u\)\)', ')', ''),
]
# number, what the runtime got wrong (WHOLE_PLANT in source/core/whole.c and whole.h)
RUNTIME = [
    (1, 'a call is taken as come back with another r15'),
    (2, 'a call is taken as come back a few instructions further on'),
    (3, 'a function goes on with the FPU in another mode'),
    (4, 'a call out goes on although an interrupt waits or code has changed'),
    (5, 'a call goes to what stood there before the code changed'),
    (6, 'a function is given out although its code is another one'),
    (7, 'a store into the code of a function that runs is not noticed'),
    (8, 'a computed call to a function may come back to another address unseen'),
    (9, 'a computed call goes to what stood there before the code changed'),
    (10, 'a leave does not hand over the instructions that ran'),
    (11, 'a function is given out with the FPU in another mode'),
    (12, 'r15 is not put back at the end of a function'),
    (13, "a native's called form is taken for another address of the same native"),
]
# number, what a list said wrongly, the file, pattern, replacement
LISTS = [
    (1, 'the matrix push is said to keep registers that it changes in a step that is not drawn', 'whole_natives.txt',
     r'(?m)^(native 8C639BB0 ml_push_far)$', r'\1 keeps r8 r9 r10 r11 r12 r13 r14'),
    (2, 'a native is said to keep registers that it reads', 'whole_natives.txt',
     r'(?m)^(native 8C10D038 g2_atan2w keeps r8 r9 r10 r11 r12)$', r'\1 r13 r14'),
]


def functions(text):
    """[(pc, start, end)] of the whole functions in one generated file"""
    out = []
    for m in re.finditer(r'(?m)^s32 W_([0-9A-F]{8})\([^;{]*\{\n', text):
        end = text.index('\n}\n', m.end()) + 3
        out.append((m.group(1), m.end(), end))
    return out


def copy_tree(a):
    """the copy that the faults are planted in: the checkout's source and tools, without a generated set that --set is not"""
    tree = a.work + '/planted-tree'

    def here(p):
        try:
            return os.path.relpath(p).replace('\\', '/')
        except ValueError:      # on another drive
            return p
    a.exe, a.set, a.lists = map(here, (a.exe, a.set, a.lists))
    for what, p, top in (('--exe', a.exe, ''), ('--set', a.set, 'source/'), ('--lists', a.lists, 'tools/')):
        if ':' in p or p.startswith('../') or not p.startswith(top):
            sys.exit('whole_plants: %s %s: with --build it must lie in this checkout%s' % (what, p, top and ', under ' + top))
    if here(a.work).startswith(('source/', 'tools/')):
        sys.exit('whole_plants: --work %s: not under source or tools, which are copied into it' % a.work)
    shutil.rmtree(tree, ignore_errors=True)

    def leave_out(folder, names):
        other = here(folder).startswith('source/recomp') and here(folder) != a.set
        return [n for n in names if n == '__pycache__' or other and re.match(r'recomp_\w+\.c$', n)]
    for top in ('source', 'tools'):
        shutil.copytree(top, tree + '/' + top, ignore=leave_out)
    a.set, a.lists = tree + '/' + a.set, tree + '/' + a.lists
    return tree


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build')
    ap.add_argument('--make')
    ap.add_argument('--deep')
    ap.add_argument('--lists', default='tools/recomp')
    ap.add_argument('--run')
    ap.add_argument('--exe')
    ap.add_argument('--work', default='build/whole-plants')
    ap.add_argument('--set', default='source/recomp_fast')
    ap.add_argument('--only', default='')
    ap.add_argument('--tries', type=int, default=3)
    ap.add_argument('--timeout', type=float, default=1800)
    ap.add_argument('--first', default='', help='functions to plant in first (PC,...): the ones that the session runs most')
    ap.add_argument('--list', action='store_true')
    a = ap.parse_args()
    if a.list:
        for k, what in RUNTIME:
            print('r%-3d %s' % (k, what))
        for p in PLANTS:
            print('%-4d %s' % (p[0], p[1]))
        for p in LISTS:
            print('l%-3d %s' % (p[0], p[1]))
        return 0
    if not a.run or not a.exe:
        ap.error('--run and --exe')
    os.makedirs(a.work, exist_ok=True)
    try:
        return plant(a)
    finally:
        shutil.rmtree(a.work + '/planted-tree', ignore_errors=True)


def plant(a):
    tree = copy_tree(a) if a.build else None
    program = tree + '/' + a.exe if tree else a.exe
    first = [x for x in a.first.split(',') if x]
    only = {x for x in a.only.split(',') if x}

    def shell(cmd, out, plant=0, limit=None):
        """the command's exit code; 'hangs' after limit seconds. --build and --make run in the copy"""
        inside = cmd in (a.build, a.make)
        env = dict(os.environ, SA_WHOLE_PLANT=str(plant))
        with open(out, 'wb') as f:
            p = subprocess.Popen([shutil.which('bash') or 'bash', '-c', cmd.replace('{exe}', a.exe if inside else program)], stdout=f,
                                 stderr=subprocess.STDOUT, env=env, cwd=tree if inside else None)
            try:
                return p.wait(limit)
            except subprocess.TimeoutExpired:
                if os.name == 'nt':
                    subprocess.run(['taskkill', '/F', '/T', '/PID', str(p.pid)], capture_output=True)
                else:
                    p.kill()
                p.wait()
                return 'hangs'

    def judge(tag, plant=0, run=a.run):
        """(did the check say something?, what it said first)"""
        out = '%s/run-%s.txt' % (a.work, tag)
        t0 = time.time()
        rc = shell(run, out, plant, a.timeout)
        t = open(out, encoding='utf-8', errors='replace').read()
        m = re.search(r'WRONG ([0-9A-F]{8}) call \d+ of it \(\d+ in all\)(?:, ([^\n]*?))? from pr', t)
        kind = (m.group(2) or 'as it is') if m else ''
        if m and re.search(r'a forged callee: it ([^,\n]*)', t):
            kind = 'a callee that ' + re.search(r'a forged callee: it ([^,\n]*)', t).group(1)
        said = '%s (%s)' % (m.group(1), kind) if m else 'it hangs' if rc == 'hangs' else 'exit %s' % rc
        return rc != 0, '%s, %d s' % (said, time.time() - t0), t

    if tree and (shell(a.build, a.work + '/build-0.txt') or not os.path.isfile(program)):
        print('whole_plants: FAIL: --build made no %s without a fault (%s/build-0.txt)' % (program, a.work))
        return 1
    bad, said, t = judge('0')
    if bad or not re.search(r'whole-shadow: functions .* failed 0\b', t):
        print('whole_plants: FAIL: the unchanged runner is not clean: %s (%s/run-0.txt)' % (said, a.work))
        return 1
    ran = set(re.findall(r'(?m)^  ([0-9A-F]{8}) +\d+ +\d+ +[1-9]\d* ', t))
    print('unchanged: clean, %d functions compared, %s' % (len(ran), said.split(', ')[-1]), flush=True)
    missed = 0
    for k, what in RUNTIME:
        if only and 'r%d' % k not in only:
            continue
        bad, said, t = judge('r%d' % k, k)
        missed += not bad
        print('r%-3d %-6s  %s%s' % (k, 'found' if bad else 'MISSED', what, ': ' + said if bad else ' (nothing said)'), flush=True)
    if a.build:
        missed += generator(a, only, first, ran, shell, judge)
    if a.build and a.make:
        missed += lists(a, only, shell, judge)
    print('whole_plants: %s' % ('OK: every planted fault was found' if not missed else 'FAIL: %d not found' % missed))
    return 1 if missed else 0


def generator(a, only, first, ran, shell, judge):
    """the faults of the generated C, each with a build of its own; how many were missed"""
    files = sorted(glob.glob(a.set + '/recomp_whole_[0-9]*.c'))
    if not files:
        sys.exit('whole_plants: no %s/recomp_whole_NN.c: this set has no whole functions' % a.set)
    good = {f: open(f, encoding='utf-8', newline='').read() for f in files}
    missed = 0
    try:
        for num, what, pat, new, need in PLANTS:
            if only and str(num) not in only:
                continue
            spots = []
            for f in files:
                for pc, s, e in functions(good[f]):
                    if pc not in ran:
                        continue
                    for m in re.finditer(pat, good[f][s:e]):
                        spots.append((first.index(pc) if pc in first else 99, pc, f, s + m.start(), s + m.end(), m, s, e))
            if not spots:
                print('%-4d NO PLACE  %s' % (num, what), flush=True)
                missed += 1
                continue
            spots.sort(key=lambda x: (x[0], x[1], x[3]))
            by = {}
            for x in spots:     # one place a function first, then the next ones of each
                by.setdefault(x[1], []).append(x)
            turn = [v[k] for k in range(max(map(len, by.values()))) for v in by.values() if k < len(v)]
            line = None
            for i, (_, pc, f, s, e, m, fs, fe) in enumerate(turn[:a.tries]):
                text = good[f]
                if need == 'all':
                    bad = text[:fs] + re.sub(pat, new, text[fs:fe]) + text[fe:]
                else:       # by the match itself: a pattern may look at what stands around it
                    bad = text[:s] + (new(m) if callable(new) else m.expand(new)) + text[e:]
                if bad == text:
                    continue
                tag = '%d-%d' % (num, i)
                try:
                    with open(f, 'w', encoding='utf-8', newline='') as g:
                        g.write(bad)
                    if shell(a.build, '%s/build-%s.txt' % (a.work, tag)):
                        line = 'NOT BUILT (%s/build-%s.txt)' % (a.work, tag)
                        continue
                    found, said, _t = judge(tag)
                    if not found and a.deep:
                        found, said, _t = judge(tag + '-deep', 0, a.deep.replace('{pc}', pc))
                        said = 'by the closer look, ' + said
                finally:
                    with open(f, 'w', encoding='utf-8', newline='') as g:
                        g.write(text)
                if found:
                    line = 'found   %s: in %s, line %d%s: %s' % (what, pc, text[:s].count('\n') + 1, ', place %d' % (i + 1) if i else '', said)
                    break
                line = None
            ok = line and line.startswith('found')
            missed += not ok
            print('%-4d %s' % (num, line if ok else 'MISSED  %s (%s, %d places tried of %d)' % (what, line or 'nothing said', min(a.tries, len(turn)), len(turn))), flush=True)
    finally:
        for f, t in good.items():
            with open(f, 'w', encoding='utf-8', newline='') as g:
                g.write(t)
    return missed


def lists(a, only, shell, judge):
    """the faults of the lists, each with a set and a build of its own; how many were missed"""
    def bodies():
        out = {}
        for f in glob.glob(a.set + '/recomp_whole_[0-9]*.c'):
            t = open(f, encoding='utf-8', newline='').read()
            out.update((pc, t[s:e]) for pc, s, e in functions(t))
        return out
    missed = 0
    right = bodies()
    for num, what, name, pat, new in LISTS:
        if only and 'l%d' % num not in only:
            continue
        p = a.lists + '/' + name
        good = open(p, encoding='utf-8', newline='').read()
        bad, n = re.subn(pat, new, good)
        tag = 'l%d' % num
        line = 'MISSED  %s' % what
        if n != 1:
            line = 'NO PLACE  %s' % what
        else:
            try:
                with open(p, 'w', encoding='utf-8', newline='') as g:
                    g.write(bad)
                if shell(a.make, '%s/make-%s.txt' % (a.work, tag)):
                    line = 'found   %s: the generator refuses it' % what
                elif shell(a.build, '%s/build-%s.txt' % (a.work, tag)):
                    line = 'NOT BUILT  %s (%s/build-%s.txt)' % (what, a.work, tag)
                else:
                    now = bodies()
                    other = sorted(pc for pc in now if now[pc] != right.get(pc))
                    line += ' (%d functions came out different)' % len(other)
                    found, said, _t = judge(tag)
                    if not found and a.deep and other:
                        found, said, _t = judge(tag + '-deep', 0, a.deep.replace('{pc}', ','.join(other)))
                        said = 'by the closer look, ' + said
                    if found:
                        line = 'found   %s: %s' % (what, said)
            finally:
                with open(p, 'w', encoding='utf-8', newline='') as g:
                    g.write(good)
                shell(a.make, '%s/make-back.txt' % a.work)
        missed += not line.startswith('found')
        print('l%-3d %s' % (num, line), flush=True)
    return missed


if __name__ == '__main__':
    sys.exit(main())
