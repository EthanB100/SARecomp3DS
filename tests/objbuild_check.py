#!/usr/bin/env python3
"""tools/objbuild.py, the store of compiled objects: what is built again and what is not.

usage: python -I tests/objbuild_check.py [REPO]    (default .)

A small checkout of its own (in build/tests/objbuild, a folder with a blank in its name) is built as the PC runner is:
nothing twice, whatever the file times say; after a change exactly what the change reaches (a header, a header that a
__has_include or an earlier folder now finds, a switch, a flag); the same bytes with the store and without it; a damaged
store named and not used; a wrong object found by --verify and made again; a source that changes under the compiler, also
one that is changed and put back; two sources with one file name; two builds at once; the clean-up; a 3DS object taken
by a second checkout (needs devkitARM).
"""
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import time

repo = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else '.')
TOOL = repo + '/tools/objbuild.py'
spec = importlib.util.spec_from_file_location('objbuild', TOOL)
ob = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ob)
ob.local_env(repo.replace('\\', '/'))    # CLANG
TOP = repo + '/build/tests/objbuild'
T = TOP + '/a tree'
STORE = TOP + '/the store'
shutil.rmtree(TOP, ignore_errors=True)
for k in [k for k in os.environ if k.startswith('SA_OBJCACHE')]:
    del os.environ[k]
os.environ['SA_OBJCACHE_DIR'] = STORE
n = bad = 0


def ok(what, cond, more=''):
    global n, bad
    n += 1
    if not cond:
        bad += 1
        print('FAIL %s %s' % (what, more))


def w(name, text):
    p = T + '/' + name
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', newline='\n') as f:
        f.write(text)


def build(*flags, out='r', args=(), env=None):
    """(return code, the names compiled or None, the program's bytes, its output, what the tool said)"""
    exe = '%s/%s/r.exe' % (TOP, out)
    r = subprocess.run([sys.executable, '-I', TOOL, 'runner', '--tree', T, '--out', exe, *args, '--', *flags],
                       capture_output=True, text=True, env=dict(os.environ, **(env or {})))
    m = re.search(r'(\d+) compiled(?: \(([^)]*)\))?, (\d+) from the store', r.stdout)
    names = None if not m else sorted((m[2] or '').split()) if int(m[1]) < 9 else int(m[1])
    if r.returncode:
        return r.returncode, names, None, None, r.stdout + r.stderr
    return 0, names, ob.program(exe) if ob.NT else open(exe, 'rb').read(), subprocess.run([exe], capture_output=True, text=True).stdout.strip(), r.stdout + r.stderr


w('source/far.h', '#define FAR 7\n')
w('source/core/a.h', '#define A 1\n')
w('source/core/hw/b h.h', '#define B 2\n')
w('source/core/a.c', '#include "core/a.h"\n#include "far.h"\nint a(void) { return A + FAR; }\n')
w('source/core/hw/b.c', '#include "b h.h"\nint unused;\n#ifdef TWICE\nint b(void) { return 2 * B; }\n#else\nint b(void) { return B; }\n#endif\n')
w('source/core/c.c', '#if __has_include("maybe.inc")\n#include "maybe.inc"\n#else\n#define C 3\n#endif\nint c(void) { return C; }\n')
w('source/platform/host/main.c', '#include <stdio.h>\nint a(void), b(void), c(void);\nstatic int never(void) { return 1; }\n'
  'int main(void) { printf("%d %d %d\\n", a(), b(), c()); return 0; }\n')
ALL = ['a.c', 'b.c', 'c.c', 'main.c']

rc, made, first, out, said = build()
ok('the first build compiles all', rc == 0 and made == ALL and out == '8 2 3', said)
ok("the compiler's warning is shown", 'never' in said, said)
for r_, _, fs in os.walk(T):
    for f in fs:
        os.utime(os.path.join(r_, f))
rc, made, data, out, said = build()
ok('again, with new file times: nothing', made == [] and data == first, said)
ok('the warning is said again', 'never' in said, said)
w('source/core/hw/b h.h', '#define B 5\n')
os.utime(T + '/source/core/hw/b h.h', (1, 1))
rc, made, data, out, said = build()
ok('a header with an old file time: only what includes it', made == ['b.c'] and out == '8 5 3', said)
w('source/core/hw/b h.h', '#define B 2\n')
rc, made, data, out, said = build()
ok('the header as it was: nothing, the same program', made == [] and data == first, said)
w('source/core/maybe.inc', '#define C 9\n')
rc, made, data, out, said = build()
ok('a file that __has_include now finds', made == ['c.c'] and out == '8 2 9', said)
os.remove(T + '/source/core/maybe.inc')
w('source/core/far.h', '#define FAR 70\n')
rc, made, data, out, said = build()
ok('a header that now lies nearer', made == ['a.c'] and out == '71 2 3', said)
os.remove(T + '/source/core/far.h')
w('source/core/a.c', '#include "core/a.h"\n#include "far.h" // seven\nint a(void) { return A + FAR; }\n')
ok('a comment changes no object', build()[1:3] == ([], first))
rc, made, data, out, said = build('-DTWICE')
ok('a switch: only the file that asks for it', made == ['b.c'] and out == '8 4 3', said)
ok('a switch that nobody asks for: nothing', build('-DNOBODY')[1:3] == ([], first))
rc, made, data, out, said = build('-O1')
ok('another kind of flag: all', made == ALL and out == '8 2 3', said)
ok('without the store the same program', build(args=['--no-store'])[2] == first)
ok('in a folder with a longer name: the same', build(out='r in a folder with a much longer name')[2] == first)
ok('SA_OBJCACHE=0: the same', build(env={'SA_OBJCACHE': '0'})[2] == first)
if ob.NT:
    ok("flags in clang's own variable: all", build(env={'CCC_OVERRIDE_OPTIONS': '# O1'})[1] == ALL)
rc, made, data, out, said = build(args=['--verify'])
ok('--verify: no object differs', rc == 0 and '4 objects compiled again, 0 differ' in said, said)
w('source/core/c.c', 'int c(void) { return 3\n')
rc, made, data, out, said = build()
ok('a source that does not build fails', rc != 0 and 'error' in said, said)
w('source/core/c.c', 'int c(void) { return 3; }\n')
rc, _, plain, out, said = build()
ok('and builds when it is cured', rc == 0 and out == '8 2 3', said)


# a damaged store
def entry(name):
    for r_, _, fs in os.walk(STORE + '/o'):
        for f in fs:
            if f.endswith('.json'):
                m = json.load(open(os.path.join(r_, f)))
                if m['name'] == name:
                    e = os.path.join(r_, f)[:-5]
                    yield e


# the entries that build used: of each source the one used last
CUR = {x: max(entry(x), key=lambda e: os.path.getmtime(e + '.json')) for x in ALL}


def damage(what, name, do):
    do(CUR[name])
    rc, made, data, out, said = build()
    ok(what, made == [name] and data == plain and 'damaged' in said, said)


def cut(e):
    with open(e + '.o', 'r+b') as f:
        f.truncate(os.path.getsize(e + '.o') // 2)


def flip(e):
    with open(e + '.o', 'r+b') as f:
        f.seek(200)
        x = f.read(1)[0]
        f.seek(200)
        f.write(bytes([x ^ 1]))


def other(e):
    o = CUR['b.c']
    shutil.copy(o + '.o', e + '.o')
    shutil.copy(o + '.json', e + '.json')


def seal(e):
    m = json.load(open(e + '.json'))
    m['said'] = 'x'
    json.dump(m, open(e + '.json', 'w'))


damage('a cut object', 'a.c', cut)
damage('one bit of an object', 'a.c', flip)
damage("another object under this one's name", 'a.c', other)
damage('a changed line beside the object', 'a.c', seal)
damage('half a line beside the object', 'a.c', lambda e: open(e + '.json', 'w').write('{"key"'))
for r_, _, fs in os.walk(STORE + '/n'):
    for f in fs:    # every note names another source's object
        m = json.load(open(os.path.join(r_, f)))
        for x in m['notes']:
            x['key'] = os.path.basename(CUR['b.c'])
        json.dump(m, open(os.path.join(r_, f), 'w'))
rc, made, data, out, said = build()
ok('changed notes are named and not used', data == plain and made == [] and 'damaged note' in said, said)

# a wrong object under a good seal: --verify finds it and takes it out
e, m = CUR['a.c'], json.load(open(CUR['a.c'] + '.json'))
right = open(e + '.o', 'rb').read()
ob.Store().add(m['key'], open(CUR['c.c'] + '.o', 'rb').read(), m['said'], m['stats'], m['name'])
rc, made, data, out, said = build(args=['--verify'])
ok('--verify names a wrong object', rc == 1 and '1 differ: source/core/a.c' in said, said)
rc, made, data, out, said = build()
ok('and the next build makes it again', made == ['a.c'] and data == plain and open(e + '.o', 'rb').read() == right, said)

# a source that changes while the compiler reads it: the object kept is that of the text it is kept under
tr = ob.Tree(T.replace('\\', '/'))
os.chdir(T)
cc = ob.find_clang()
store = ob.Store()
AH = T + '/source/core/a.h'
old_time = 1600000000


def job():
    return ob.Job(ob.Tree(T.replace('\\', '/')), 'source/core/a.c', cc, 'x', ['-O2', '-std=c11', '-Isource'] + ob.CLANG_SAME)


def header(x, name=AH):
    with open(name, 'w', newline='\n') as f:
        f.write('#define A %d\n' % x)
    os.utime(name, (old_time, old_time))


def race(before_pp, before_cc):
    """one object made while the header changes before the preprocessor runs and before the compiler runs (the first time):
    (compiler runs, is the object kept under its key the one that a quiet build of the header as it is now gives?)"""
    j, runs = job(), []
    pp, cc_ = j.preprocess, j.compile

    def preprocess(tmp):
        if not runs:
            before_pp()
        return pp(tmp)

    def compile_(tmp):
        if not runs:
            before_cc()
        runs.append(1)
        return cc_(tmp)

    j.preprocess, j.compile = preprocess, compile_
    j.make(store, TOP + '/race')
    # every header that took part, each built in peace without the store
    wrong = 0
    for x in (100, 200):
        header(x)
        q = job()
        q.preprocess(TOP + '/race')
        e = store.get(q.key)
        wrong += bool(e) and e[1] != q.compile(TOP + '/race')[1]
    return len(runs), wrong


def moved(x):    # the file moved away and another one put in its place, as an editor or a script with a kept copy does
    os.replace(AH, AH + '.keep')
    header(x)


def nothing():
    pass


header(100)
ok('a header that changes under the compiler: compiled again, kept under its own text',
   race(nothing, lambda: header(200)) == (2, 0))
for what, there, back in (
        ('changed and changed back', lambda: header(200), lambda: header(100)),
        ('moved away and moved back', lambda: moved(200), lambda: os.replace(AH + '.keep', AH))):
    shutil.rmtree(STORE)
    header(100)    # (the same size and the same time each time: only the file system knows)
    ok('a header %s, the change before the preprocessor' % what, race(there, back) == (2, 0))
    shutil.rmtree(STORE)
    header(100)
    j = job()
    real = j.compile
    n_runs = []

    def compile_(tmp):    # the change only while the compiler reads
        if n_runs:
            return real(tmp)
        n_runs.append(1)
        there()
        e = real(tmp)
        back()
        return e

    j.compile = compile_
    j.make(store, TOP + '/race')
    q = job()
    q.preprocess(TOP + '/race')
    e = store.get(q.key)
    ok('a header %s, both while the compiler runs' % what, e is not None and e[1] == q.compile(TOP + '/race')[1])
w('source/core/a.h', '#define A 1\n')
os.chdir(repo)

# two sources with one file name, next to each other in the build: each gets its own object and its own list of headers
MAIN = open(T + '/source/platform/host/main.c').read()
BODY = '\n'.join('int NAME_%d(int x) { int s = N; for (int i = 0; i < x; i++) s ^= i * %d + (s << 3); return s; }' % (i, i)
                 for i in range(60))
w('source/core/hw/same.c', '#include "core/hw/same.h"\n' + BODY.replace('NAME', 'core') + '\nint b2(void) { return 1000 + N; }\n')
w('source/platform/host/same.c', '#include "core/hw/same.h"\n#include "only.h"\n' + BODY.replace('NAME', 'host') +
  '\nint c2(void) { return 2000 + N + ONLY; }\n')
w('source/platform/host/main.c', '#include <stdio.h>\nint b2(void), c2(void);\nint main(void) { printf("%d %d\\n", b2(), c2()); return 0; }\n')
SAME = ['source/core/hw/same.c', 'source/platform/host/same.c']
wrong = []
for i in range(6):
    w('source/core/hw/same.h', '#define N %d\n' % i)
    w('source/platform/host/only.h', '#define ONLY 0\n')
    rc, made, data, out, said = build()
    if rc or out != '%d %d' % (1000 + i, 2000 + i) or not set(SAME) <= set(made):
        wrong.append((i, 'both', rc, made, out))
    w('source/platform/host/only.h', '#define ONLY 500\n')
    rc, made, data, out, said = build()
    if rc or out != '%d %d' % (1000 + i, 2500 + i) or made != SAME[1:]:
        wrong.append((i, 'one', rc, made, out))
ok('two sources with one name, twelve changes of their headers', not wrong, str(wrong))
rc, made, twin, out, said = build(args=['--verify'])
ok('--verify with two equal names', rc == 0 and ' 0 differ' in said, said)
ok('without the store the same program, with two equal names', build(args=['--no-store'])[2] == twin and twin is not None)
for x in SAME + ['source/core/hw/same.h', 'source/platform/host/only.h']:
    os.remove(T + '/' + x)
w('source/platform/host/main.c', MAIN)

# two builds at once into an empty store
shutil.rmtree(STORE)
ps = [subprocess.Popen([sys.executable, '-I', TOOL, 'runner', '--tree', T, '--out', '%s/p%d/r.exe' % (TOP, i)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) for i in range(2)]
ok('two builds at once', [p.wait() for p in ps] == [0, 0])
ok('both the same program', all(subprocess.run(['%s/p%d/r.exe' % (TOP, i)], capture_output=True, text=True).stdout.strip()
                                == '8 2 3' for i in range(2)))
rc, made, data, out, said = build()
ok('and a whole store', made == [] and 'damaged' not in said and data == plain, said)
ok('no half-written file left', not [f for _, _, fs in os.walk(STORE) for f in fs if f.endswith('.tmp')])

# the clean-up: over the limit the entries used longest ago go, those of the last two hours stay
s = ob.Store()
es = s.entries()
old = time.time() - 9000
for i, (_, _, files) in enumerate(es[:-2]):
    for f in files:
        os.utime(f, (old + i, old + i))
s.limit = sum(e[1] for e in es) - 1
s.prune(True)
left = s.entries()
gone = len(es) - len(left)
ok('over the limit: the oldest goes', gone > 0 and [e[2] for e in left] == [e[2] for e in s.entries()][-len(left):], str(gone))
s.limit = 0
s.prune(True)
ok('the entries of the last two hours stay', len(s.entries()) == 2, str(len(s.entries())))
ok('and the next build is right', build()[2] == plain)

# a 3DS object with line numbers: another checkout, elsewhere on the disk, takes it, and it is what the compiler gives there
dkp = os.environ.get('DEVKITPRO_WIN') or 'C:/devkitPro'
gcc = next(filter(None, (shutil.which(d + '/devkitARM/bin/arm-none-eabi-gcc' + x) for x in ('', '.exe') for d in
                         (dkp + '/msys2/opt/devkitpro', dkp, os.environ.get('DEVKITPRO') or '/opt/devkitpro'))), None)
if gcc:
    def arm(tree, store, out='a.o', *more):
        """(return code, taken from the store, the object's bytes)"""
        tree = tree.replace('\\', '/')    # as the Makefile names it
        b = tree + '/build/x'
        os.makedirs(b, exist_ok=True)
        r = subprocess.run([sys.executable, '-I', TOOL, 'arm', '--top', tree, '--src', tree + '/source/core/a.c', '--out', out,
                            '--dep', b + '/a.d', '--store', store, *more, '--', gcc, '-g', '-O2', '-I' + tree + '/source', '-I' + b],
                           capture_output=True, text=True, cwd=b)
        return r.returncode, 'from the store' in r.stdout, open(b + '/' + out, 'rb').read() if not r.returncode else r.stderr

    far = TOP + '/one more folder/another tree'
    shutil.copytree(T + '/source', far + '/source')
    one, two, none = arm(T, STORE), arm(far, STORE), arm(far, '0')
    ok('a 3DS object: built, then taken by a checkout at another place', one[:2] == (0, False) and two[:2] == (0, True), str((one, two))[:300])
    ok('and it is what the compiler gives there', none[:2] == (0, False) and one[2] == two[2] == none[2])
    one, two, none = arm(T, STORE, 'a.cs1.s', '--asm', '1'), arm(far, STORE, 'a.cs1.s', '--asm', '1'), arm(far, '0', 'a.cs1.s', '--asm', '1')
    ok('the assembly of an ordered build: another entry than the object, then taken too', one[:2] == (0, False) and two[:2] == (0, True), str((one, two))[:300])
    ok('and it is assembly, what the compiler gives there', one[2] == two[2] == none[2] and b'.eabi_attribute' in one[2], str(one[2])[:200])
    w('source/core/a.h', '\n#define A 1\n')    # the same code, a header's lines moved: the first tree's text is another
    w('source/core/a.c', '\n' + open(T + '/source/core/a.c').read())
    ok('a moved line is another object with -g', arm(T, STORE)[:2] == (0, False))
shutil.rmtree(TOP, ignore_errors=True)
print('objbuild: %d checks, %d failed%s' % (n, bad, '' if gcc else ' (the 3DS part: SKIP, no devkitARM)'))
sys.exit(1 if bad else 0)
