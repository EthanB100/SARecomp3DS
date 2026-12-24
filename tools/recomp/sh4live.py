#!/usr/bin/env python3
"""Which scratch registers can be read after a routine returns, over a whole SH-4 program.

hiddentab.py asks it: a piece of drawing work that the fast engine leaves out (docs/design/natives.md) leaves r6, r7,
fr0-fr11 and FPUL as they were before, not as the piece would have left them. That is allowed only where nothing can
read one of them before it is set again: not in the routine itself, not in the routine that called it, nor further up.

The answer is a "may" analysis over the code that sh4static.py finds, so it errs towards "read":

  summary of a routine   gen   the registers it may read before it sets them
                         pas   the registers that may still hold the caller's value when it returns
  after a call           what the code behind the call may read, and if it may return first, what its callers may
                         read after their calls of this routine; a routine whose address is a word of the program
                         may also be called through any pointer

What the code around a call does not show is given by hand, each with its reason: JUDGED, UNREAD, and FLOAT_RESULT: a
call through a pointer behind which fr0 is read calls a function that returns a float, which no drawing routine is. The
runner's shadow (source/platform/host/hidcheck.c) looks at every judged call that a session makes; a judgement about a
call that no program makes is an error here.
Registers are bits: r0-r7 0-7, fr0-fr15 8-23, xf0-xf15 24-39, MACH 40, MACL 41, FPUL 42, T 43. Python 3, NumPy.
"""
import collections

import sh4static as S

NAMES, KIND, phys = S.NAMES, S.KIND, S.phys
MACH, MACL, FPUL, T = 1 << 40, 1 << 41, 1 << 42, 1 << 43
ALL = (1 << 44) - 1
FR = 0xFFFF << 8
XF = FR << 16
FR0 = 1 << 8

# Routines that copy registers without using them: their reads are not uses.
#   8C110894 setjmp; 8C5FBD70 the thread switch; 8C65E898 the interrupt's save; 8C652494 saves the float registers
#   around a call and puts them back
SAVES = {0x0C110894, 0x0C5FBD70, 0x0C65E898, 0x0C652494}
# Calls and jumps that cannot reach an object's drawing, or behind which it has left nothing (read by hand), by the
# address of the instruction, in an overlay with its name:
JUDGED = {
    0x0C0985B0: "the third routine of a task (task + 24), called when the task is deleted: a clean-up, not its drawing",
    0x0C0985C6: "deletes the task's children; the branch that would run their routines asks for task + 16, 0 by then",
    0x0C10CD28: "the compiler's block copy jumps into its own row of copies",
    0x0C60DDEE: "how a motion's pose is worked out: [8C88FD64], set by the motion draw to one of the library's routines",
    0x0C60DE5E: "the same for its rotation: [8C88FD68]",
    0x0C60DE50: "a motion draw's callback, installed by twelve routines around a draw of their own and 0 otherwise; the "
                "two programs that read a register after a motion draw (STG00, ADV0130: fr6) install none",
    0x0C63EF1E: "a sprite's draw calls one of two library routines, both constants",
    0x0C63EF32: "the same, one of two others",
    ("EV0047.PRS", 0x0CB80CE4): "the scene's thread waits (8C049A60), then calls a routine of its own without setting "
                                "fr4 and fr5, which stores them. fr4 by the code: where the main loop reads the "
                                "controllers (8C050BE4), right before it switches to the thread, every path sets it. fr5 "
                                "only as seen: that routine may leave it as it was, but at all 32,020 returns from such "
                                "a wait in the shadowed sessions it came from an instruction that lies in no piece. The "
                                "shadow looks behind every such wait",
}
# Reads that do not happen (read by hand): routine -> registers
#   8C07DFEE draws a sprite aligned in one of nine ways; fr7 is set in each, and read unset only for a tenth
UNREAD = {0x0C07DFEE: 1 << 15}


def name(i):
    return ("r%d" % i if i < 8 else "fr%d" % (i - 8) if i < 24 else "xf%d" % (i - 24) if i < 40
            else ["mach", "macl", "fpul", "T"][i - 40])


def names(s):
    return " ".join(name(i) for i in range(44) if s >> i & 1)


def usedef(op, sz):
    """(read, written) of one instruction in single precision; sz: fmov moves pairs"""
    nm = NAMES[op][3:]
    n, m = (op >> 8) & 15, (op >> 4) & 15
    rn = 1 << n if n < 8 else 0
    rm = 1 << m if m < 8 else 0
    fn, fm = 1 << (8 + n), 1 << (8 + m)

    def pair(i):
        return 3 << (8 + i) if not i & 1 else 3 << (24 + i - 1)

    v4 = 15 << (8 + (n & 12))
    dn = 3 << (8 + (n & 14))
    if nm in ("nop", "ldtlb", "sleep", "clrs", "sets", "bra", "bsr", "rts", "rte", "trapa", "fschg", "frchg",
              "illegal"):
        return 0, 0
    if nm in ("stc_sr", "stc_gbr", "stc_vbr", "stc_ssr", "stc_spc", "stc_bank", "stc_sgr", "stc_dbr", "sts_pr",
              "sts_fpscr", "movw_pc", "movl_pc", "mov_imm"):
        return 0, rn
    if nm in ("bsrf", "braf", "jsr", "jmp", "pref", "cacheop") or nm in ("lds_pr", "lds_fpscr") or nm[:4] == "ldc_":
        return rn, 0
    if nm in ("movca", "fmov_r0st"):
        return rn | 1 | (0 if nm == "movca" else pair(m) if sz else fm), 0
    if nm in ("movb_r0st", "movw_r0st", "movl_r0st"):
        return rn | rm | 1, 0
    if nm in ("mull", "muluw", "mulsw"):
        return rn | rm, MACL
    if nm in ("dmulu", "dmuls"):
        return rn | rm, MACL | MACH
    if nm in ("macl", "macw"):
        return rn | rm | MACH | MACL, rn | rm | MACH | MACL
    if nm == "clrmac":
        return 0, MACH | MACL
    if nm in ("clrt", "sett", "div0u"):
        return 0, T
    if nm == "movt":
        return T, rn
    if nm in ("movb_r0ld", "movw_r0ld", "movl_r0ld"):
        return rm | 1, rn
    if nm in ("movl_dispst", "movb_st", "movw_st", "movl_st"):
        return rn | rm, 0
    if nm in ("movb_dec", "movw_dec", "movl_dec", "and", "or", "xtrct", "add", "shad", "shld"):
        return rn | rm, rn
    if nm in ("div0s", "tst", "cmpstr", "cmpeq", "cmphs", "cmpge", "cmphi", "cmpgt"):
        return rn | rm, T
    if nm in ("xor", "sub"):
        return (rn | rm if n != m else 0), rn
    if nm in ("subc", "addc", "div1"):
        return rn | rm | T, rn | T
    if nm in ("subv", "addv"):
        return rn | rm, rn | T
    if nm in ("shll", "dt", "shal", "shlr", "shar", "rotl", "rotr"):
        return rn, rn | T
    if nm in ("rotcl", "rotcr"):
        return rn | T, rn | T
    if nm in ("cmppz", "cmppl", "tasb"):
        return rn, T
    if nm in ("shll2", "shll8", "shll16", "shlr2", "shlr8", "shlr16", "add_imm"):
        return rn, rn
    if nm in ("mov", "not", "swapb", "swapw", "neg", "extub", "extuw", "extsb", "extsw", "movl_displd", "movb_ld",
              "movw_ld", "movl_ld"):
        return rm, rn
    if nm in ("movb_inc", "movw_inc", "movl_inc"):
        return rm, rm | rn
    if nm == "negc":
        return rm | T, rn | T
    if nm in ("movb_r0disp_st", "movw_r0disp_st"):
        return rm | 1, 0
    if nm in ("movb_r0disp_ld", "movw_r0disp_ld"):
        return rm, 1
    if nm in ("cmpeq_imm", "tst_imm", "tstb"):
        return 1, T
    if nm in ("bt", "bf", "bts", "bfs"):
        return T, 0
    if nm in ("movb_gbrst", "movw_gbrst", "movl_gbrst", "andb", "orb", "xorb"):
        return 1, 0
    if nm in ("movb_gbrld", "movw_gbrld", "movl_gbrld", "mova"):
        return 0, 1
    if nm in ("and_imm", "or_imm", "xor_imm"):
        return 1, 1
    special = {"mach": MACH, "macl": MACL, "fpul": FPUL}
    if nm[:4] == "sts_":
        return special[nm[4:]], rn
    if nm[:5] in ("stsl_", "stcl_"):
        return rn | special.get(nm[5:], 0), rn
    if nm[:5] in ("ldsl_", "ldcl_"):
        return rn, rn | special.get(nm[5:], 0)
    if nm[:4] == "lds_":
        return rn, special[nm[4:]]
    if nm == "ftrv":
        return XF | v4, v4
    if nm in ("fsca", "fcnvsd"):
        return FPUL, dn
    if nm == "fcnvds":
        return dn, FPUL
    if nm in ("fsts", "float"):
        return FPUL, fn
    if nm in ("flds", "ftrc"):
        return fn, FPUL
    if nm in ("fneg", "fabs", "fsqrt", "fsrra"):
        return fn, fn
    if nm in ("fldi0", "fldi1"):
        return 0, fn
    if nm == "fipr":
        return v4 | 15 << (8 + ((n & 3) << 2)), 1 << (8 + (n & 12) + 3)
    if nm in ("fadd", "fsub", "fmul", "fdiv"):
        return fn | fm, fn
    if nm in ("fcmpeq", "fcmpgt"):
        return fn | fm, T
    if nm == "fmac":
        return FR0 | fn | fm, fn
    if nm in ("fmov_ld", "fmov_inc", "fmov_r0ld"):
        return rm | (1 if nm == "fmov_r0ld" else 0), (pair(n) if sz else fn) | (rm if nm == "fmov_inc" else 0)
    if nm in ("fmov_st", "fmov_dec"):
        return rn | (pair(m) if sz else fm), rn if nm == "fmov_dec" else 0
    if nm == "fmov":
        return (pair(m), pair(n)) if sz else (fm, fn)
    raise SystemExit("sh4live: no entry for " + nm)


def _swap(s):
    return s & ~(FR | XF) | (s & FR) << 16 | (s & XF) >> 16


def _tables():
    a = [usedef(op, 0) for op in range(65536)]
    b = [usedef(op, 1) for op in range(65536)]
    return [a, b, [(_swap(u), _swap(w)) for u, w in a], [(_swap(u), _swap(w)) for u, w in b]]


USEDEF = _tables()                                  # by mode: bit 0 = SZ, bit 1 = FR
_WR = [S.REGUSE[op][1] for op in range(65536)]      # integer registers written


class Routine:
    """The blocks of a routine: {(pc, mode): (items, successors, end)}. An item is (read, set) of straight code or
    (pc, target or None, mode) of a call; end is None, ("r",) a return, ("j", target, mode, pc) a tail jump or ("x",) no
    way on that is known."""
    __slots__ = ("a", "blocks", "live", "pas", "bad")


def explore(world, entry, cuts=()):
    """The blocks of the routine at entry. cuts: addresses where a block shall start."""
    f = Routine()
    f.a, f.bad = entry, None
    blocks = {}
    states = {(entry, 0): {}}       # known constants in the integer registers at a block's head
    work = [(entry, 0)]
    h = world.h

    def flow(t, mode, regs, succ):
        k = (t, mode)
        succ.append(k)
        old = states.get(k)
        if old is None:
            states[k] = dict(regs)
            work.append(k)
        else:
            drop = [r for r, v in old.items() if regs.get(r) != v]
            for r in drop:
                del old[r]
            if drop and k not in work:
                work.append(k)

    def set_consts(op, pc, regs):
        nm = NAMES[op]
        n, m = (op >> 8) & 15, (op >> 4) & 15
        if nm == "op_movl_pc":
            v = world.w((pc & ~3) + 4 + (op & 0xFF) * 4)
            if v is None:
                regs.pop(n, None)
            else:
                regs[n] = v
        elif nm == "op_mov_imm":
            regs[n] = S.s8(op & 0xFF) & 0xFFFFFFFF
        elif nm == "op_mov" and m in regs:
            regs[n] = regs[m]
        elif nm == "op_add_imm" and n in regs:
            regs[n] = (regs[n] + S.s8(op & 0xFF)) & 0xFFFFFFFF
        else:
            x = _WR[op]
            while x:
                b = x & -x
                regs.pop(b.bit_length() - 1, None)
                x ^= b

    while work:
        key = work.pop()
        regs = dict(states[key])
        pc, mode = key
        start = pc
        items, succ, end = [], [], None
        use = df = 0

        def take(op, md):
            nonlocal use, df
            u, d = USEDEF[md][op]
            use |= u & ~df
            df |= d

        while True:
            op = h(pc)
            k = S.K_BAD if op is None else KIND[op]
            if k in (S.K_BAD, S.K_RTE):
                f.bad = "no code at %08X" % pc
                end = ("x",)
                break
            take(op, mode)
            if k in (S.K_NORM, S.K_TRAPA):
                set_consts(op, pc, regs)
                mode ^= {"op_fschg": 1, "op_frchg": 2}.get(NAMES[op], 0)
                pc += 2
                if (pc, mode) in states or pc in cuts:
                    flow(pc, mode, regs, succ)
                    break
                continue
            if k in (S.K_BT, S.K_BF):
                flow(pc + 4 + S.s8(op & 0xFF) * 2, mode, regs, succ)
                flow(pc + 2, mode, regs, succ)
                break
            # a transfer with a delay slot: the target is read before the slot runs
            n = (op >> 8) & 15
            tgt = regs.get(n) if k in (S.K_JSR, S.K_JMP, S.K_BSRF, S.K_BRAF) else None
            slot = h(pc + 2)
            if slot is None or KIND[slot] != S.K_NORM:
                f.bad = "no delay slot at %08X" % pc
                end = ("x",)
                break
            take(slot, mode)
            set_consts(slot, pc + 2, regs)
            mode ^= {"op_fschg": 1, "op_frchg": 2}.get(NAMES[slot], 0)
            if k in (S.K_BTS, S.K_BFS):
                flow(pc + 4 + S.s8(op & 0xFF) * 2, mode, regs, succ)
                flow(pc + 4, mode, regs, succ)
                break
            if k == S.K_BRA:
                flow(pc + 4 + S.s12(op & 0xFFF) * 2, mode, regs, succ)
                break
            if k == S.K_RTS:
                end = ("r",)
                break
            if k in (S.K_BSR, S.K_JSR, S.K_BSRF):
                if k == S.K_BSR:
                    tgt = pc + 4 + S.s12(op & 0xFFF) * 2
                elif k == S.K_BSRF and tgt is not None:
                    tgt += pc + 4
                items.append((use, df))
                use = df = 0
                items.append((pc, None if tgt is None else phys(tgt), mode))
                for r in range(8):
                    regs.pop(r, None)
                pc += 4
                if (pc, mode) in states or pc in cuts:
                    flow(pc, mode, regs, succ)
                    break
                continue
            if k == S.K_JMP:
                end = ("j", None if tgt is None else phys(tgt), mode, pc)
                break
            # braf: the compiler's switch (mova table; mov.w @(r0,rm),rn; braf rn) or a constant
            p1, p2 = h(pc - 2), h(pc - 4)
            if tgt is not None:
                flow(pc + 4 + tgt, mode, regs, succ)
            elif (op & 0xF0FF) == 0x0023 and (p1 & 0xF00F) == 0x000D and (p2 & 0xFF00) == 0xC700:
                tab = (pc & ~3) + (p2 & 0xFF) * 4
                e, lo = tab, 1 << 40
                while e < lo and e < tab + 2048:
                    v = h(e)
                    if v is None:
                        break
                    t = pc + 4 + (v - 65536 if v & 0x8000 else v)
                    if t & 1 or h(t) is None or t <= pc:
                        break
                    flow(t, mode, regs, succ)
                    lo = min(lo, t)
                    e += 2
                if e == tab:
                    f.bad = "no switch table at %08X" % pc
            else:
                f.bad = "a computed jump at %08X" % pc
            break
        items.append((use, df))
        blocks[key] = (items, succ, end)
        if len(blocks) > 4000:
            f.bad = "too many blocks"
            break
    f.blocks = blocks
    return f


def code_of(world, entry):
    """The half-words of the routine at entry: its instructions, and the constants that they load from beside them"""
    heads = {pc for pc, _ in explore(world, entry).blocks}
    out = set()
    for pc in heads:
        while True:
            op = world.h(pc)
            k = KIND[op]
            two = k not in (S.K_NORM, S.K_TRAPA, S.K_BT, S.K_BF)        # with a delay slot
            for a in (pc, pc + 2)[:1 + two]:
                out.add(a)
                o = world.h(a)
                if NAMES[o] == "op_movl_pc":
                    out |= {(a & ~3) + 4 + (o & 0xFF) * 4, (a & ~3) + 6 + (o & 0xFF) * 4}
                elif NAMES[o] == "op_movw_pc":
                    out.add(a + 4 + (o & 0xFF) * 2)
            pc += 2 + 2 * two
            if pc in heads or k in (S.K_BT, S.K_BF, S.K_BTS, S.K_BFS, S.K_BRA, S.K_BRAF, S.K_JMP, S.K_RTS, S.K_RTE):
                break
    return out


class Program:
    """The routines of one image with their summaries. base: the Program whose routines it calls (the main program,
    or an overlay loaded beside it)."""

    def __init__(self, world, entries, base=None, cuts=()):
        self.base = base
        self.f = {a: explore(world, a, cuts) for a in entries}
        self.sum = dict.fromkeys(self.f, (0, 0))
        self._solve()

    def get(self, t):
        p = self
        while p is not None and t is not None:
            if t in p.sum:
                return p.sum[t]
            p = p.base
        return 0, ALL                               # an unknown routine: what it needs it is given (JUDGED holds the rest)

    def behind(self, it, live, pas):
        """live and pas in front of the call `it`, from those behind it"""
        g, q = self.get(it[1])
        if it[1] is None and live & FR0:
            q &= ~FR0                               # FLOAT_RESULT: fr0 read behind such a call is the call's own result
        return g | live & q, pas & q

    def _one(self, a):
        f = self.f[a]
        live = dict.fromkeys(f.blocks, 0)
        pas = dict.fromkeys(f.blocks, 0)
        pred = collections.defaultdict(list)
        for k, (_, succ, _) in f.blocks.items():
            for s in succ:
                pred[s].append(k)
        work = list(f.blocks)
        queued = set(work)
        while work:
            k = work.pop()
            queued.discard(k)
            items, _, _ = f.blocks[k]
            m, p = self.at_end(f, live, pas, k)
            for it in reversed(items):
                if len(it) == 2:
                    m, p = it[0] | m & ~it[1], p & ~it[1]
                else:
                    m, p = self.behind(it, m, p)
            if (m, p) != (live[k], pas[k]):
                live[k], pas[k] = m, p
                for x in pred[k]:
                    if x not in queued:
                        queued.add(x)
                        work.append(x)
        f.live, f.pas = live, pas
        g = 0 if a in SAVES else live[(a, 0)] & ~UNREAD.get(a, 0)
        return g, pas[(a, 0)]

    def at_end(self, f, live, pas, k):
        """live and pas at the end of block k"""
        _, succ, end = f.blocks[k]
        m = p = 0
        for s in succ:
            m |= live[s]
            p |= pas[s]
        if end and end[0] == "r":
            p |= ALL
        elif end and end[0] == "j":
            g, q = self.get(end[1])
            m |= g
            p |= q
        return m, p

    def _solve(self):
        users = collections.defaultdict(set)
        for a, f in self.f.items():
            for items, _, end in f.blocks.values():
                for it in items:
                    if len(it) == 3:
                        users[it[1]].add(a)
                if end and end[0] == "j":
                    users[end[1]].add(a)
        work = collections.deque(sorted(self.f))
        queued = set(work)
        while work:
            a = work.popleft()
            queued.discard(a)
            r = self._one(a)
            if r != self.sum[a]:
                self.sum[a] = r
                for x in users[a]:
                    if x not in queued:
                        queued.add(x)
                        work.append(x)

    def calls(self):
        """Every call and tail jump: (caller, target or None, live behind it, pas behind it, pc)"""
        for a, f in self.f.items():
            for k, (items, _, end) in f.blocks.items():
                if end and end[0] == "j":
                    yield a, end[1], 0, ALL, end[3]
                m, p = self.at_end(f, f.live, f.pas, k)
                for it in reversed(items):
                    if len(it) == 2:
                        m, p = it[0] | m & ~it[1], p & ~it[1]
                    else:
                        yield a, it[1], m, p, it[0]
                        m, p = self.behind(it, m, p)


def after_return(calls, taken, known=None, ptr=0):
    """{routine: registers that may be read after it returns}, and those after a call through a pointer.
    taken: routines whose address is a word of a program; known, ptr: what calls in other images already gave."""
    rl = collections.defaultdict(int, known or {})
    by = collections.defaultdict(list)
    for caller, t, m, p, pc in calls:
        by[caller].append((t, m, p))
    changed = True
    while changed:
        changed = False
        for caller, lst in by.items():
            up = rl[caller] | (ptr if caller in taken else 0)
            for t, m, p in lst:
                v = m | p & up
                if t is None:
                    if v & ~ptr:
                        ptr |= v
                        changed = True
                elif v & ~rl[t]:
                    rl[t] |= v
                    changed = True
    return rl, ptr


def read_after(progs, words, beside):
    """What may be read after the return of every routine, over all images together.
    progs: {name: Program}; words: every address that a data word of any image holds; beside: {name: the names of the
    images it calls into}. Returns {name: (registers by routine, registers after a call through a pointer, the routines
    whose address is a word)}."""
    calls, met = {}, set()
    for n, p in progs.items():
        c = calls[n] = []
        for a, t, m, q, pc in p.calls():
            k = pc if pc in JUDGED else (n, pc)
            if k in JUDGED:
                met.add(k)
            else:
                c.append((a, t, m & ~FR0 if t is None else m, q, pc))   # FLOAT_RESULT: no drawing returns a float
    for k in JUDGED:
        if k not in met:
            raise SystemExit("sh4live: judged, but no program that was read makes this call: %s" %
                             ("%08X" % k if isinstance(k, int) else "%s:%08X" % k))
    taken = {n: {a for a in p.f if a in words} for n, p in progs.items()}
    owner = {n: [x for x in progs if x != n and (x in beside[n] or n in beside[x])] for n in progs}
    known = {n: {} for n in progs}
    ptr = dict.fromkeys(progs, 0)
    while True:
        res = {n: after_return(calls[n], taken[n], known[n], ptr[n]) for n in progs}
        changed = False
        for n, p in progs.items():
            rl, pt = res[n]
            for x in owner[n]:
                if pt & ~ptr[x]:
                    ptr[x] |= pt
                    changed = True
                f = progs[x].f
                k = known[x]
                for t, v in rl.items():
                    if t in f and t not in p.f and v & ~k.get(t, 0):
                        k[t] = k.get(t, 0) | v
                        changed = True
        if not changed:
            return {n: (res[n][0], res[n][1], taken[n]) for n in progs}
