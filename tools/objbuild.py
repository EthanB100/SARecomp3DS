#!/usr/bin/env python3
"""Compiled objects kept by content, for the PC runner and for the 3DS apps' generated code.

usage: python -I tools/objbuild.py runner [--tree DIR] [--recomp-dir DIR] [--out EXE] [-j N] [--no-store] [--verify]
                                          [-- FLAG...]
           builds the PC test runner of a checkout, as tools/run_host.sh does (which calls this). --tree: the checkout
           (default: this one; it need not have this file). --recomp-dir: the generated set in it (default
           source/recomp). --out: default build/host/sarecomp-host.exe, build/host-fast/... for the untimed set.
           -j: compilers at once (default 2). FLAG...: more compiler flags (run_host.sh's EXTRA_CFLAGS).
           --verify: compiles every object again and compares it with the store's (exit 1 on a difference; the
           store's is removed, so the next build makes it again).
       python -I tools/objbuild.py arm --top DIR --src X.c --out X.o --dep X.d [--store DIR] [--split "ARGS" --stats FILE] -- CC FLAG...
           one object of the 3DS apps (the Makefile's recipe). --store 0: without the store. --split: through tools/layout/coldsplit.py with ARGS.
           --asm 1: only the compiler's assembly (X.cs1.s of a build with build/blockorder: docs/design/code-order.md).
       python -I tools/objbuild.py same A.exe B.exe
           are two runners one program? Every byte, but for the time stamps and the record that names the .pdb file
           (give both the same file name, in two folders: a name of another length moves the data)
       python -I tools/objbuild.py stats | prune | where
env:   SA_OBJCACHE=0        build without the store (nothing read from it, nothing written to it)
       SA_OBJCACHE_DIR      the store's folder (default %LOCALAPPDATA%/sa3ds/objcache; elsewhere ~/.cache/sa3ds/objcache)
       SA_OBJCACHE_MB       its size limit (default 6000): the objects used longest ago go first, none of the last two hours
       CLANG                the runner's compiler; CLANG, SA_OBJCACHE* are read from tools/local.env too
       SA_NO_LINKS=1        the runner without the set's direct links

An object's name in the store is the hash of what the compiler makes it from: the preprocessed source, the flags that
reach the code (-D and -I only through the text they change), the compiler. File times are never asked: generated files
are copied and touched here. To save the preprocessor's run, a note keeps for each source and command line the content
of every file that was read; a note counts only while all of them, and the names of all headers of the tree, are the
same. An object is kept only when no file it was made from was written to meanwhile, not even one that was changed and
put back. An entry whose bytes are not the ones that were stored (a cut file, one under a wrong name) is named and built
again. docs/BUILDING.md "Kept objects".
"""
import collections
import concurrent.futures as cf
import ctypes
import glob
import hashlib
import json
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import time

FORMAT = 'sa-objcache 1'
HERE = os.path.dirname(os.path.abspath(__file__)).replace('\\', '/')
NT = os.name == 'nt'
# an object must not name the folder it was made in, or its time: then the same source gives the same bytes everywhere
CLANG_SAME = ['-gno-codeview-command-line', '-ffile-compilation-dir=.', '-mno-incremental-linker-compatible',
              '-Xclang', '-gsrc-hash=none', '-Xclang', '-object-file-name=x.o'] if NT else []
ENV_READ = ('INCLUDE', 'CPATH', 'C_INCLUDE_PATH', 'GCC_EXEC_PREFIX', 'CCC_OVERRIDE_OPTIONS', 'SOURCE_DATE_EPOCH')
if NT:
    import msvcrt
CLOCK = re.compile(rb'__(DATE|TIME|TIMESTAMP)__')


def sha(*parts):
    h = hashlib.sha256()
    for p in parts:
        p = p if isinstance(p, bytes) else str(p).encode('utf-8', 'surrogateescape')
        h.update(b'%d:' % len(p))
        h.update(p)
    return h.hexdigest()


def slash(p):
    return p.replace('\\', '/')


def read(p):
    with open(p, 'rb') as f:
        return f.read()


def stamp(f):
    """what a write to the open file f leaves behind, also when its old content and its old time are put back: its size,
    its times and which file it is. The last one is the time of its last change of any kind (ns since 1970), which copies
    and touches cannot set"""
    s = os.fstat(f.fileno())
    changed = s.st_ctime_ns
    if NT:    # (there st_ctime is the time the file was made)
        b = (ctypes.c_int64 * 5)()    # FILE_BASIC_INFO
        if ctypes.windll.kernel32.GetFileInformationByHandleEx(ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno())), 0, b, 40):
            changed = b[3] * 100 - 11644473600 * 10 ** 9
    return s.st_size, s.st_ino, s.st_mtime_ns, changed


def say(s):
    print('objbuild: ' + s, flush=True)


def put(path, data):
    """write a file so that nobody ever sees half of it; False when another process holds the old one"""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    t = '%s.%d.%s.tmp' % (path, os.getpid(), os.urandom(4).hex())
    with open(t, 'wb') as f:
        f.write(data)
    for i in range(6):
        try:
            os.replace(t, path)
            return True
        except PermissionError:    # open in another process (a linker, a virus scanner)
            time.sleep(0.05 * (1 << i))
    os.remove(t)
    return False


def local_env(tree):
    """tools/local.env's keys that this tool reads (tools/localenv.sh has the same rules)"""
    tools = tree + '/tools'
    f = os.environ.get('SA_LOCAL_ENV') or tools + '/local.env'
    if not os.path.isfile(f) and os.path.isdir(tools):
        r = subprocess.run(['git', '-C', tools, 'rev-parse', '--path-format=absolute', '--git-common-dir'],
                           capture_output=True, text=True)
        f = r.stdout.strip() + '/../tools/local.env'
    if os.path.isfile(f):
        for line in open(f, encoding='utf-8'):
            k, eq, v = line.strip().partition('=')
            if eq and v and k in ('CLANG', 'SA_OBJCACHE', 'SA_OBJCACHE_DIR', 'SA_OBJCACHE_MB'):
                os.environ.setdefault(k, v.strip('"'))


# ------------------------------------------------------------------------------------------------ the store
class Store:
    def __init__(self):
        d = os.environ.get('SA_OBJCACHE_DIR')
        if not d:
            la = os.environ.get('LOCALAPPDATA')
            d = la + '/sa3ds/objcache' if la else os.path.expanduser('~/.cache/sa3ds/objcache')
        self.dir = slash(d)
        self.limit = int(os.environ.get('SA_OBJCACHE_MB') or 6000) << 20
        self.wrote = False

    def path(self, key):
        return '%s/o/%s/%s' % (self.dir, key[:2], key)

    @staticmethod
    def seal(m):
        return sha(FORMAT, *(json.dumps(m[k], sort_keys=True) for k in sorted(m) if k != 'seal'))

    def get(self, key):
        """(object's path, its bytes, what the compiler said) or None"""
        p = self.path(key)
        try:
            m = json.loads(read(p + '.json'))
        except FileNotFoundError:
            return None
        except (ValueError, OSError):
            say('a damaged entry is not used: %s.json' % p)
            return None
        try:
            if m['seal'] != self.seal(m) or m['key'] != key:
                raise ValueError
            data = read(p + '.o')
            if hashlib.sha256(data).hexdigest() != m['object']:
                raise ValueError
        except (KeyError, TypeError, ValueError, OSError):
            say('a damaged entry is not used: %s.o' % p)
            return None
        try:
            os.utime(p + '.json')    # used now: the last to go (this time only orders the clean-up)
        except OSError:
            pass
        return p + '.o', data, m['said'], m['stats']

    def drop(self, key):
        """an entry that is not what the compiler gives: gone, so that the next build makes it again"""
        for x in ('.json', '.o'):
            try:
                os.remove(self.path(key) + x)
            except OSError:
                pass

    def add(self, key, data, said, stats, name):
        m = dict(key=key, object=hashlib.sha256(data).hexdigest(), said=said, stats=stats, name=name)
        m['seal'] = self.seal(m)
        p = self.path(key)
        if not put(p + '.o', data):
            return False
        self.wrote = True
        return put(p + '.json', json.dumps(m).encode())

    # the notes: which object a source and a command line gave, with the content of all that was read
    def notes(self, nkey):
        try:
            m = json.loads(read('%s/n/%s/%s.json' % (self.dir, nkey[:2], nkey)))
            if m['seal'] == self.seal(m) and m['nkey'] == nkey:
                return m['notes']
        except FileNotFoundError:
            return []
        except (KeyError, TypeError, ValueError, OSError):
            pass
        say('a damaged note is not used: %s' % nkey)
        return []

    def add_note(self, nkey, key, deps):
        n = [x for x in self.notes(nkey) if x['deps'] != deps][:11]
        m = dict(nkey=nkey, notes=[dict(key=key, deps=deps)] + n)
        m['seal'] = self.seal(m)
        put('%s/n/%s/%s.json' % (self.dir, nkey[:2], nkey), json.dumps(m).encode())
        self.wrote = True

    def entries(self):
        """[time of last use, bytes, files] of every entry and note"""
        by = {}
        for top in ('o', 'n'):
            for sub in glob.glob('%s/%s/*' % (self.dir, top)):
                for e in os.scandir(sub):
                    base = slash(e.path)
                    base = base[:-2] if base.endswith('.o') else base[:-5] if base.endswith('.json') else base
                    try:
                        s = e.stat()
                    except OSError:
                        continue
                    x = by.setdefault(base, [0, 0, []])
                    x[0] = max(x[0], s.st_mtime)
                    x[1] += s.st_size
                    x[2].append(slash(e.path))
        return sorted(by.values(), key=lambda x: x[0])

    def prune(self, always=False):
        """the entries used longest ago go when the store is over its limit; looked at once in ten minutes"""
        stamp = self.dir + '/looked'
        if not always:
            if not self.wrote:
                return
            try:
                if time.time() - os.path.getmtime(stamp) < 600:
                    return
            except OSError:
                pass
        put(stamp, b'')
        es = self.entries()
        size = was = sum(e[1] for e in es)
        gone = 0
        for t, n, files in es:
            if size <= self.limit * (0.9 if was > self.limit else 1) or time.time() - t < 7200:
                break
            for f in sorted(files):    # .json before .o: an object without its .json is no entry
                try:
                    os.remove(f)
                except OSError:
                    pass
            size -= n
            gone += 1
        if gone:
            say('the store was over %d MB: %d entries removed, %d MB left' % (self.limit >> 20, gone, size >> 20))


# ------------------------------------------------------------------------------------------------ one object
class Tree:
    """the content of a checkout's sources, read when the build starts and compared again after each compile. Contents
    alone would miss a file that was changed and put back in between (a planted fault): each goes with its stamp"""

    def __init__(self, top, more=()):
        self.top = top
        self.memo = {}
        names = []
        for r, _, fs in os.walk(top + '/source'):
            for f in fs:
                n = './' + slash(os.path.join(r, f))[len(top) + 1:]
                if not f.endswith('.c'):
                    names.append(n)
                if not (f.startswith('recomp_') and f.endswith('.c')):    # (the generated files: each by its own job)
                    self.content(n)
        # a header that comes or goes can change what an #include or a __has_include finds: all their names count
        self.headers = sha(*sorted(names), *more)
        for f in more:
            self.content(self.norm(f))

    def norm(self, p):
        """a path as the notes keep it: the checkout's own files relative to it"""
        full = slash(os.path.abspath(p))
        if full.lower().startswith(self.top.lower() + '/'):
            return './' + full[len(self.top) + 1:]
        return full

    def real(self, n):
        return self.top + n[1:] if n.startswith('./') else n

    def now(self, n):
        """(stamp, hash) of a file as it is; the stamp first, so that a write in between shows later"""
        try:
            with open(self.real(n), 'rb') as f:
                return stamp(f), hashlib.sha256(f.read()).hexdigest()
        except OSError:
            return None, 'missing'

    def content(self, n):
        if n not in self.memo:
            self.memo[n] = self.now(n)
        return self.memo[n][1]


def parse_deps(text):
    """the files of a compiler's -MD output (blanks in a name are written '\\ ')"""
    text = text.replace('\r', '').replace('\\\n', ' ')
    text = text.split(': ', 1)[1].split('\n', 1)[0]
    return [w.replace('\0', ' ').replace('$$', '$').replace('\\#', '#')
            for w in text.replace('\\ ', '\0').split()]


def reach(flags):
    """the flags that reach the code by themselves: -D, -U and the include folders do so only through the text"""
    out, i = [], 0
    while i < len(flags):
        f = flags[i]
        if f in ('-D', '-U', '-I', '-isystem', '-iquote', '-idirafter', '-include'):
            i += 1
        elif not f.startswith(('-D', '-U', '-I', '-isystem', '-iquote', '-idirafter', '-fdebug-prefix-map=')):
            out.append(f)
        i += 1
    return out


class Job:
    def __init__(self, tree, src, cc, ident, flags, split=None, lines=True, name=None):
        self.tree, self.src, self.cc, self.flags, self.split = tree, src, cc, flags, split
        self.lines = lines    # the object holds line numbers (-g): then the text's line marks count
        self.name = name or os.path.basename(src)
        self.kind = [FORMAT, ident, self.name] + reach(flags) + (['asm'] if split == 'asm' else ['split'] + (split['key'] if split else []))
        if 'CCC_OVERRIDE_OPTIONS' in os.environ:    # flags that clang takes from there
            self.kind.append('CCC_OVERRIDE_OPTIONS=' + os.environ['CCC_OVERRIDE_OPTIONS'])
        self.nsrc = tree.norm(src)
        env = ['%s=%s' % (k, os.environ[k]) for k in ENV_READ if k in os.environ]
        top = tree.top
        self.nkey = sha(*self.kind, *(f.replace(top, '.') for f in flags), *env, tree.headers, self.nsrc,
                        tree.content(self.nsrc))
        self.deps = None
        self.stamps = {}
        self.key = None

    def from_notes(self, store):
        for n in store.notes(self.nkey):
            if all(self.tree.content(d) == h for d, h in n['deps'].items()):
                e = store.get(n['key'])
                if e:
                    self.key, self.deps = n['key'], n['deps']
                    return e
        return None

    def preprocess(self, tmp):
        """the key; an error text when the source does not even preprocess"""
        before, start = dict(self.tree.memo), time.time_ns()
        r = subprocess.run([self.cc] + self.flags + ['-E', '-MD', '-MF', tmp + '.pd', '-MT', 'x', self.src],
                           capture_output=True)
        if r.returncode:
            return r.stderr.decode('utf-8', 'replace')
        text = r.stdout.replace(b'\r\n', b'\n')
        if self.lines:
            # as the debug information names them; the mark of the working folder is spelt with doubled backslashes
            for d in (slash(os.getcwd()), os.getcwd().replace('\\', '\\\\'), self.tree.top):
                text = re.sub(rb'(?mi)^(# \d+ ")' + re.escape(d.encode()), rb'\1.', text)
        else:
            text = re.sub(rb'(?m)^# \d+ .*\n|^\n', b'', text)
        with open(tmp + '.pd', encoding='utf-8', errors='surrogateescape') as f:
            names = parse_deps(f.read())
        os.remove(tmp + '.pd')
        self.deps = {n: self.tree.content(n) for n in map(self.tree.norm, names)}
        # the stamps from before the preprocessor ran: a file first looked at now must not have changed since then
        self.stamps = {}
        for n in self.deps:
            st = before[n][0] if n in before else self.tree.memo[n][0]
            self.stamps[n] = st if n in before or st and st[3] < start - 10 ** 9 else 'new'
        self.key = sha(*self.kind, text)
        return None

    def unchanged(self):
        """no file that was read was written to since it was looked at, before the preprocessor ran"""
        return all(self.tree.now(n) == (self.stamps[n], h) for n, h in self.deps.items())

    def clocked(self):
        return any(CLOCK.search(read(self.tree.real(n))) for n in self.deps
                   if n.startswith('./') and os.path.isfile(self.tree.real(n)))

    def compile(self, tmp):
        """(return code, bytes, what the compiler said, the split's line)"""
        o = tmp + '.o'
        stats = ''
        if not self.split:
            cmds = [[self.cc] + self.flags + ['-c', self.src, '-o', o]]
        elif self.split == 'asm':
            cmds = [[self.cc] + self.flags + ['-dA', '-S', self.src, '-o', o]]
        else:
            s1, s2 = tmp + '.cs1.s', tmp + '.cs2.s'
            cmds = [[self.cc] + self.flags + ['-dA', '-S', self.src, '-o', s1],
                    [sys.executable, '-I', self.split['tool'], s1, s2] + self.split['args'] + ['--stats', tmp + '.st'],
                    [self.cc] + self.flags + ['-Wa,--fatal-warnings', '-c', s2, '-o', o]]
        said = ''
        try:
            for i, c in enumerate(cmds):
                r = subprocess.run(c, capture_output=True)
                said += r.stderr.decode('utf-8', 'replace').replace('\r\n', '\n')
                if r.returncode:
                    return r.returncode, None, said, ''
            if self.split and self.split != 'asm':
                stats = read(tmp + '.st').decode().replace('\r\n', '\n')
                base = os.path.basename(self.src)[:-2]
                stats = stats.replace(os.path.basename(s1), base + '.cs1.s').replace(os.path.basename(s2), base + '.cs2.s')
            return 0, read(o), said, stats
        finally:
            for x in ('.o', '.cs1.s', '.cs2.s', '.st'):
                if os.path.exists(tmp + x):
                    os.remove(tmp + x)

    def make(self, store, tmp):
        """(how, path in the store or None, bytes, said, stats); bytes None: it does not build"""
        if store:
            err = self.preprocess(tmp)
            if err is None:
                e = store.get(self.key)
                if e:
                    if self.unchanged() and not self.clocked():
                        store.add_note(self.nkey, self.key, self.deps)
                    return ('text',) + e
        for again in range(3):
            rc, data, said, stats = self.compile(tmp)
            if rc:
                return 'failed', None, None, said, ''
            if not store or self.key is None:
                return 'built', None, data, said, stats
            if self.unchanged():
                kept = store.add(self.key, data, said, stats, self.name)
                if kept and self.nkey and not self.clocked():
                    store.add_note(self.nkey, self.key, self.deps)
                return 'built', store.path(self.key) + '.o' if kept else None, data, said, stats
            # a file changed under the compiler: take the tree as it is now
            for n in self.deps:
                self.tree.memo[n] = self.tree.now(n)
            say('%s changed while it was compiled: once more' % self.name)
            self.nkey = None
            if self.preprocess(tmp) is not None:
                self.key = None
        sys.exit('objbuild: %s keeps changing while it is compiled' % self.name)


# ------------------------------------------------------------------------------------------------ the PC runner
def find_clang():
    c = os.environ.get('CLANG') or shutil.which('clang')
    if not c:
        c = 'C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang.exe'
        if not os.path.isfile(c):
            sys.exit('objbuild: no clang found (set CLANG in tools/local.env or the environment)')
        say('CLANG is not set and no clang is on PATH: using ' + c)
    if re.match(r'^/[a-z]/', c):    # Git Bash's spelling
        c = c[1].upper() + ':' + c[2:]
    return shutil.which(c) or c


def set_flags(table):
    """the switches a generated set needs, by the stamps at the head of its table"""
    if not os.path.isfile(table):
        return None
    with open(table, encoding='latin-1') as f:
        head = f.read(4000)
    fl = {'259': ['-DSA_FAST_UNTIMED'], '515': ['-DSA_FAST_UNTIMED', '-DSA_FAST_SLICES']}.get(
        ''.join(re.findall(r'(?m)^#define SH4GEN_ABI (\d+)$', head)[:1]), [])
    if re.search(r'(?m)^#define SH4GEN_LINKS 1$', head) and os.environ.get('SA_NO_LINKS') != '1':
        fl = fl + ['-DSA_FAST_LINKS']
        if re.search(r'(?m)^#define SH4GEN_CLINKS 1$', head):    # call links, only with the direct links
            fl.append('-DSA_FAST_CLINKS')
    return fl


def runner(a):
    tree, rd, out, extra, jobs, verify, use = HERE[:-6], 'source/recomp', None, [], 2, False, True
    i = 0
    while i < len(a):
        if a[i] == '--':
            extra = a[i + 1:]
            break
        elif a[i] == '--tree':
            i += 1; tree = slash(os.path.abspath(a[i]))
        elif a[i] == '--recomp-dir':
            i += 1; rd = slash(a[i]).rstrip('/')
        elif a[i] == '--out':
            i += 1; out = slash(os.path.abspath(a[i]))
        elif a[i] == '-j':
            i += 1; jobs = int(a[i])
        elif a[i] == '--no-store':
            use = False
        elif a[i] == '--verify':
            verify = True
        else:
            sys.exit('objbuild: what is %s? (--help)' % a[i])
        i += 1
    local_env(tree)
    use = use and os.environ.get('SA_OBJCACHE') != '0'
    cc = find_clang()
    t0 = time.time()
    os.chdir(tree)
    rf = set_flags(rd + '/recomp_table.c')
    if rf is None:
        rf = ['-DRECOMP_EMPTY']
        say('WARNING: no %s/recomp_table.c: this runner has no recompiled blocks (RECOMP_EMPTY), so a '
            '"recompiled" run is the interpreter' % rd)
    out = out or tree + '/build/%s/sarecomp-host.exe' % ('host-fast' if '-DSA_FAST_UNTIMED' in rf else 'host')
    os.makedirs(os.path.dirname(out), exist_ok=True)
    # -ffp-contract=off: no fused multiply-add, or the PC stops matching the 3DS (docs/design/sh4-fpu.md)
    flags = ['-O2', '-g', '-std=c11', '-Isource'] + rf + ['-Wall', '-ffp-contract=off', '-D_CRT_SECURE_NO_WARNINGS']
    # the core's files in basename order across its folders (the link order of the one folder it was before)
    base = lambda pats: sorted((slash(p) for q in pats for p in glob.glob(q)), key=lambda p: (os.path.basename(p), p))
    core = base(['source/core/*.c', 'source/core/*/*.c'])
    gen = base([rd + '/*.c'])
    host = base(['source/platform/host/*.c'])
    # The function tier's files and the whole functions (recomp_fblocks_NN.c, recomp_whole_NN.c) also get -frounding-math, as in the
    # Makefile: no rounding-dependent FPU operation is evaluated at compile time (in round-to-nearest) where the guest
    # may round to zero (docs/design/function-tier.md "Function tier").
    fb = [f for f in gen if re.match(r'recomp_(fblocks_|whole_\d)', os.path.basename(f))]
    order = core + [f for f in gen if f not in fb] + host + fb
    vt = subprocess.run([cc, '--version'], capture_output=True, text=True).stdout
    ident = 'clang %s %d' % (vt.strip(), os.path.getsize(cc))
    store = Store() if use else None
    tr = Tree(tree)
    # two sources may have one file name (core/hw/coldboot.c, platform/host/coldboot.c): then the path is the name, and
    # every file this build writes has the source's number in its name
    several = collections.Counter(map(os.path.basename, order))
    js = {f: Job(tr, f, cc, ident, flags + (['-frounding-math'] if f in fb else []) + CLANG_SAME + extra,
                 name=f if several[os.path.basename(f)] > 1 else None) for f in order}
    number = {f: i for i, f in enumerate(order)}
    # the objects of this build that are not in the store
    tmpd = slash(tempfile.mkdtemp(prefix='obj.', dir=os.path.dirname(out)))
    temp = lambda f, kind: '%s/%s%d_%s' % (tmpd, kind, number[f], os.path.basename(f)[:-2])
    where, made, count, bad = {}, [], dict(note=0, text=0, built=0, said=0), 0

    def one(f):
        e = js[f].from_notes(store) if store else None
        return ('note',) + e if e else js[f].make(store, temp(f, 'm'))

    def check(f):
        rc, data, _, _ = js[f].compile(temp(f, 'v'))
        same = rc == 0 and data == read(where[f])
        if rc == 0 and not same and store and js[f].key:
            store.drop(js[f].key)
        return same

    try:
        with cf.ThreadPoolExecutor(jobs) as ex:
            for f, (how, p, data, said, _) in zip(order, ex.map(one, order)):
                if said and (how == 'built' or f not in gen):
                    print(said, end='', file=sys.stderr, flush=True)
                elif said:                      # (a generated file's warnings: told when it was compiled)
                    count['said'] += 1
                if data is None:
                    bad += 1
                    continue
                count[how] += 1
                if how == 'built':
                    made.append(js[f].name)
                if not p or not os.path.isfile(p):
                    p = temp(f, 'o') + '.o'
                    with open(p, 'wb') as g:
                        g.write(data)
                where[f] = p
            if bad:
                sys.exit(1)
            t1 = time.time()
            if verify:
                diff = [f for f, ok in zip(order, ex.map(check, order)) if not ok]
                say('verify: %d objects compiled again, %d differ%s' % (len(order), len(diff), ': ' + ' '.join(diff) if diff else ''))
                if diff:
                    sys.exit(1)
                t1 = time.time()
        rsp = tmpd + '/link.rsp'
        with open(rsp, 'w') as g:
            g.write('\n'.join('"%s"' % where[f] for f in order))
        # -Brepro: no time of day in the program, and of its .pdb only the file name, whatever the folder (a path of another
        # length moves the data behind it): so equal objects give equal runners
        r = subprocess.run([cc, '-g', '@' + rsp] + (['-Wl,-Brepro', '-Wl,-pdbaltpath:%_PDB%'] if NT else []) + reach(extra) + ['-o', out])
        if r.returncode:
            sys.exit(1)
    finally:
        shutil.rmtree(tmpd, ignore_errors=True)
    say('%s: %d objects, %d compiled%s%s in %d s; linked in %d s' % (
        rd, len(order), len(made), ' (%s)' % ' '.join(made) if 0 < len(made) < 9 and store else '', ', %d from the store' % (count['note'] + count['text']) if store else ' (no store)',
        t1 - t0, time.time() - t1))
    if count['said']:
        say('%d generated files from the store had warnings when they were compiled (all again: SA_OBJCACHE=0)' % count['said'])
    if store:
        store.prune()


def program(exe):
    """a Windows program's bytes without the link's time and the debug directory with what it points to (the .pdb's name
    and signature, which follow the folder of the objects)"""
    b = bytearray(read(exe))
    pe = struct.unpack_from('<I', b, 60)[0]
    opt = pe + 24
    nsec, size = struct.unpack_from('<H', b, pe + 6)[0], struct.unpack_from('<H', b, pe + 20)[0]
    rva, n = struct.unpack_from('<II', b, opt + 112 + 6 * 8)    # PE32+: data directory 6
    struct.pack_into('<I', b, pe + 8, 0)
    struct.pack_into('<I', b, opt + 64, 0)
    for i in range(nsec):
        vs, va, rs, ro = struct.unpack_from('<IIII', b, opt + size + 40 * i + 8)
        if va <= rva < va + max(vs, rs):
            for d in range(ro + rva - va, ro + rva - va + n, 28):
                ln, _, raw = struct.unpack_from('<III', b, d + 16)
                b[raw:raw + ln] = bytes(ln)
                b[d:d + 28] = bytes(28)
    b[64:pe] = b''    # the linker's own mark (Rich): which tools made how many objects
    return bytes(b)


# ------------------------------------------------------------------------------------------------ one 3DS object
def gcc_ident(cc, store):
    """devkitARM's version and the sizes of its compiler and assembler; asked once per compiler file"""
    s = os.stat(cc)
    memo = store and '%s/i/%s' % (store.dir, sha(cc, s.st_size, s.st_mtime_ns))
    if memo and os.path.isfile(memo):
        return read(memo).decode()
    q = lambda *x: subprocess.run([cc, *x], capture_output=True, text=True).stdout.strip()
    sizes = []
    for t in ('cc1', 'as'):
        p = q('-print-prog-name=' + t)
        p = p if os.path.isfile(p) else p + '.exe' if os.path.isfile(p + '.exe') else shutil.which(p)
        sizes.append('%s %d' % (t, os.path.getsize(p)))
    t = 'gcc %s %d %s' % (q('--version'), s.st_size, ' '.join(sizes))
    if memo:
        put(memo, t.encode())
    return t


def arm(a):
    k = a.index('--')
    o = dict(zip(a[0:k:2], a[1:k:2]))
    cc, flags = a[k + 1], a[k + 2:]
    top = slash(os.path.abspath(o['--top'])).rstrip('/')
    src, out = slash(o['--src']), o['--out']
    path = shutil.which(cc)
    if not path:
        sys.exit('objbuild: no compiler ' + cc)
    use = os.environ.get('SA_OBJCACHE') != '0' and o.get('--store') != '0'
    if use and o.get('--store'):
        os.environ['SA_OBJCACHE_DIR'] = o['--store']
    store = Store() if use else None
    # the debug information names the sources from the checkout's root, whatever drive letter the build ran on
    flags = flags + ['-fdebug-prefix-map=%s=.' % x for x in (slash(os.getcwd()), os.getcwd(), top)]
    split = None
    if '--asm' in o:
        flags.append('-g0')
        split = 'asm'
    if '--split' in o:
        flags.append('-g0')
        tool = top + '/tools/layout/coldsplit.py'
        args = shlex.split(o['--split'])
        split = dict(tool=tool, args=args, key=[hashlib.sha256(read(tool)).hexdigest()] + args)
    tr = Tree(top, [f for f in os.listdir('.') if f.endswith('.h')])
    j = Job(tr, src, cc, gcc_ident(path, store), flags, split, lines=not split)
    tmp = '%s.%d' % (out[:-2], os.getpid())
    e = j.from_notes(store) if store else None
    how, _, data, said, stats = ('note',) + e if e else j.make(store, tmp)
    if said:
        print(said, end='', file=sys.stderr, flush=True)
    if data is None:
        sys.exit(1)
    if j.deps is None:    # without the store nothing was preprocessed yet
        err = j.preprocess(tmp)
        if err is not None:
            sys.exit(err)
    # make's dependency file, as -MMD -MP writes it (the compiler's own headers left out)
    sysd = slash(os.path.dirname(os.path.dirname(path))).lower() + '/'
    deps = [tr.real(n) for n in j.deps if not tr.real(n).lower().startswith(sysd)]
    esc = [d.replace(' ', '\\ ') for d in deps]
    put(os.path.abspath(o['--dep']), ('%s: %s\n%s' % (out, ' \\\n '.join(esc), ''.join('%s:\n' % d for d in esc[1:]))).encode())
    if stats:
        if how == 'built':
            print(stats, end='')
        with open(o['--stats'], 'a', newline='\n') as f:
            f.write(stats)
    if not put(os.path.abspath(out), data):
        sys.exit('objbuild: cannot write ' + out)
    if how != 'built':
        print('  (%s: from the store)' % os.path.basename(out), flush=True)


def main():
    a = sys.argv[1:]
    if not a or a[0] in ('-h', '--help'):
        print(__doc__.strip())
    elif a[0] == 'runner':
        runner(a[1:])
    elif a[0] == 'arm':
        arm(a[1:])
    elif a[0] == 'same':
        x, y = program(a[1]), program(a[2])
        if x != y:
            n = sum(p != q for p, q in zip(x, y)) if len(x) == len(y) else -1
            sys.exit('objbuild: two programs: ' + ('%d bytes differ' % n if n >= 0 else 'their sizes differ'))
        say('one program (%d bytes, sha256 %s)' % (len(x), hashlib.sha256(x).hexdigest()[:16]))
    elif a[0] == 'where':
        local_env(HERE[:-6])
        print('0' if os.environ.get('SA_OBJCACHE') == '0' else Store().dir, end='')
    elif a[0] in ('stats', 'prune'):
        local_env(HERE[:-6])
        s = Store()
        if a[0] == 'prune':
            s.prune(True)
            return
        es = s.entries()
        say('%s: %d objects and notes, %d MB of %d' % (s.dir, len(es), sum(e[1] for e in es) >> 20, s.limit >> 20))
    else:
        sys.exit('objbuild: what is %s? (--help)' % a[0])


if __name__ == '__main__':
    main()
