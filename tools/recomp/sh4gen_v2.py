"""SH-4 block code generator, v2: guest registers in C locals.

Each block loads the general registers it touches (and the T bit) into
locals, so the C compiler can keep them in host registers. The most frequent
instructions are emitted as inline C templates written to match the
interpreter's handlers exactly; everything else calls the handler, with the
locals written back before and reloaded after when the handler can see them.
Every exit writes the locals back first. Used by tools/recomp/sh4recomp.py.

Constant FPU operations. Guest registers live in locals and c is restrict,
so the C compiler sees through mov #imm -> lds fpul -> float, fldi0/fldi1
and copies, and folds FPU operations whose operands are all constants, in
round-to-nearest (the compiler's mode), while the guest runs them in
round-to-zero nearly all the time (FPSCR.RM = 1). Each block's instructions
are evaluated on known constants (fold_scan below, both FPU copies); an
operation whose round-to-nearest and round-to-zero results differ (or that
meets a denormal, an infinity, a NaN or an overflow) gets an opaque barrier
on one input (__asm__("" : "+r"(bits))), so it runs at run time in the
guest's mode, and is recorded in Gen.fold_sites.

Address groups (group_scan, group_selfcheck; source/core/hw/mem.h "Address groups";
docs/design/address-groups.md "Address groups"). Accesses of one block whose addresses are one
value plus constants share one RAM test (mem_grp / mem_grp_st at the group's
first access) and then use its host pointer; a failed test gives every access
of the group its plain path. group_selfcheck checks every group on random
register values whenever a block is built (an AssertionError stops the run).
The size estimate in sh4recomp.py counts a block's C without its groups, so the
static records the budget admits (and the table) do not change with them.
"""
import math
import os
import re
import struct
from fractions import Fraction

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
NL = chr(10)


def s8(x):
    return x - 256 if x & 0x80 else x


# ---- exact single-precision rounding (constant FPU operations) -------------

def f32_value(b):
    """float bits -> exact Fraction; None for infinities, NaNs and denormals
    (which the host's FTZ/DAZ and the 3DS's flush-to-zero treat otherwise
    than a compiler folding with IEEE semantics)."""
    e = (b >> 23) & 0xFF
    if e == 0xFF or (e == 0 and b & 0x7FFFFF):
        return None
    if e == 0:
        return Fraction(0)
    v = Fraction((b & 0x7FFFFF) | 0x800000) * Fraction(2) ** (e - 150)
    return -v if b >> 31 else v


def f32_round(x, rz):
    """Fraction -> float bits rounded to nearest (ties to even) or toward
    zero; None when the result is not a normal float or zero (overflow,
    underflow into the denormals)."""
    if x == 0:
        return 0
    s = 0x80000000 if x < 0 else 0
    a = abs(x)
    e = a.numerator.bit_length() - a.denominator.bit_length()
    while Fraction(2) ** e > a:
        e -= 1
    while Fraction(2) ** (e + 1) <= a:
        e += 1
    m = a / Fraction(2) ** (e - 23)          # in [2^23, 2^24)
    q = m.numerator // m.denominator
    r = m - q
    if not rz and (r > Fraction(1, 2) or (r == Fraction(1, 2) and q & 1)):
        q += 1
        if q == 1 << 24:
            q >>= 1
            e += 1
    if e > 127 or e < -126:
        return None
    return s | ((e + 127) << 23) | (q & 0x7FFFFF)


def f32_sqrt_round(x, rz):
    """sqrt of a non-negative Fraction, rounded exactly (math.isqrt)."""
    if x < 0:
        return None
    if x == 0:
        return 0
    e = (x.numerator.bit_length() - x.denominator.bit_length()) // 2
    while Fraction(2) ** (2 * e) > x:
        e -= 1
    while Fraction(2) ** (2 * e + 2) <= x:
        e += 1
    # sqrt(x) in [2^e, 2^(e+1)): q = floor(sqrt(x) * 2^(23 - e)) = isqrt(floor(M))
    M = x * Fraction(4) ** (23 - e)
    q = math.isqrt(M.numerator // M.denominator)
    if not rz:
        h = Fraction(q) * q + q + Fraction(1, 4)     # (q + 1/2)^2
        if M > h or (M == h and q & 1):
            q += 1
            if q == 1 << 24:
                q >>= 1
                e += 1
    if e > 127 or e < -126:
        return None
    return ((e + 127) << 23) | (q & 0x7FFFFF)


def f32_op(kind, args, rz):
    """One FPU operation as the generated C does it (each product and sum
    rounded), in one rounding mode: bits, or None (not a normal result)."""
    v = [f32_value(a) for a in args]
    if any(x is None for x in v):
        return None

    def rnd(x):
        return f32_round(x, rz)

    def val(b):
        return None if b is None else f32_value(b)

    if kind in ("+", "-", "*", "/"):
        a, b = v
        if kind == "/" and b == 0:
            return None
        return rnd(a + b if kind == "+" else a - b if kind == "-" else a * b if kind == "*" else a / b)
    if kind == "mac":          # f0 * fm + fn
        p = val(rnd(v[0] * v[1]))
        return None if p is None else rnd(p + v[2])
    if kind == "sqrt":
        return f32_sqrt_round(v[0], rz)
    if kind == "rsqrt":        # 1.0f / sqrtf(x)
        s = val(f32_sqrt_round(v[0], rz))
        return None if not s else rnd(1 / s)
    if kind == "ipr":          # ((a0 b0 + a1 b1) + a2 b2) + a3 b3
        acc = None
        for i in range(4):
            p = val(rnd(v[i] * v[4 + i]))
            if p is None:
                return None
            acc = p if acc is None else val(rnd(acc + p))
            if acc is None:
                return None
        return f32_round(acc, rz)
    return None


def int_to_f32(v, rz):
    v = v - (1 << 32) if v & 0x80000000 else v
    return f32_round(Fraction(v), rz)


BARRIER_LOCAL = '{ u32 b_ = f2u(f%d); __asm__("" : "+r"(b_)); f%d = u2f(b_); }'
BARRIER_FR = '{ u32 b_ = c->fr[%d]; __asm__("" : "+r"(b_)); c->fr[%d] = b_; }'
BARRIER_FPUL = '{ u32 b_ = c->fpul; __asm__("" : "+r"(b_)); c->fpul = b_; }'

# integer templates whose result the compiler computes from known operands
_INT2 = {"op_add": lambda a, b: a + b, "op_sub": lambda a, b: a - b, "op_and": lambda a, b: a & b,
         "op_or": lambda a, b: a | b, "op_xor": lambda a, b: a ^ b,
         "op_xtrct": lambda a, b: (a >> 16) | (b << 16)}
_INT1 = {"op_not": lambda b: ~b, "op_neg": lambda b: -b, "op_extsb": lambda b: (b & 0xFF) - ((b & 0x80) << 1),
         "op_extsw": lambda b: (b & 0xFFFF) - ((b & 0x8000) << 1), "op_extub": lambda b: b & 0xFF,
         "op_extuw": lambda b: b & 0xFFFF, "op_swapw": lambda b: ((b << 16) | (b >> 16))}
_SELF = {"op_shll": lambda a: a << 1, "op_shal": lambda a: a << 1, "op_shlr": lambda a: a >> 1,
         "op_shar": lambda a: (a >> 1) | (a & 0x80000000), "op_shll2": lambda a: a << 2,
         "op_shll8": lambda a: a << 8, "op_shll16": lambda a: a << 16, "op_shlr2": lambda a: a >> 2,
         "op_shlr8": lambda a: a >> 8, "op_shlr16": lambda a: a >> 16, "op_dt": lambda a: a - 1,
         "op_rotl": lambda a: (a << 1) | (a >> 31), "op_rotr": lambda a: (a >> 1) | (a << 31)}
# FPU handlers whose effect on FR / FPUL the scan models (any other FPU handler forgets everything)
_FPU_MODELLED = {"op_fldi0", "op_fldi1", "op_fmov", "op_flds", "op_fsts", "op_lds_fpul", "op_sts_fpul", "op_float",
                 "op_fabs", "op_fneg", "op_fadd", "op_fsub", "op_fmul", "op_fdiv", "op_fmac", "op_fsqrt", "op_fsrra",
                 "op_fipr", "op_ftrc", "op_fcmpeq", "op_fcmpgt", "op_fmov_ld", "op_fmov_inc", "op_fmov_r0ld",
                 "op_fmov_st", "op_fmov_dec", "op_fmov_r0st", "op_fschg", "op_ftrv", "op_fsca"}


def disp12(op):
    d = op & 0xFFF
    return d - 0x1000 if d & 0x800 else d


FPU_STATE = set()   # handlers that read or write FR/XF registers or FPSCR (filled by load_access)


def strip_census(body):
    """A handler body without its census hooks. CS(...) (source/core/census.h) is ((void)0) in every
    build that runs generated code (the census runner is interpreter-only), so it must not change what
    the generators read from a body (calls, registers, T, FPU state). Without this the hooks' calls
    (CS, cs_fpscr, cs_misc), added with the census, made fschg, ldtlb and the cache ops
    look like handlers that may set c->irq_dirty, and a regeneration no longer gave the installed set:
    an interrupt check after every fschg (3,033 functions)."""
    out, i = [], 0
    while True:
        j = body.find("CS(", i)
        if j < 0:
            out.append(body[i:])
            return "".join(out)
        if j > 0 and (body[j - 1].isalnum() or body[j - 1] == "_"):
            out.append(body[i:j + 3])
            i = j + 3
            continue
        out.append(body[i:j])
        k, depth = j + 3, 1
        while depth and k < len(body):
            if body[k] == "(":
                depth += 1
            elif body[k] == ")":
                depth -= 1
            k += 1
        if body[k:k + 1] == ";":
            k += 1
        i = k


def handler_regs(body):
    """General registers a handler body touches: a frozenset of "RN", "RM" and
    register numbers, or "all" when it cannot tell (bank switches, computed
    indices)."""
    if re.search(r"swap_gpr_bank|sh4_set_sr|bank_reg|exec_slot|idle_", body):
        return "all"
    alias = {"RN": "RN", "RM": "RM"}
    for v, f in re.findall(r"\b([a-z]\w*)\s*=\s*(RN|RM)\b", body):
        alias[v] = f
    toks = set(re.findall(r"\bR\[([^\]]+)\]", body))
    toks |= {t for _, t in re.findall(r"\b(push32|pop32)\(c,\s*([^,)]+)", body)}
    out = set()
    for t in toks:
        t = t.strip()
        if t in alias:
            out.add(alias[t])
        elif t.isdigit():
            out.add(int(t))
        else:
            return "all"
    return frozenset(out)


def load_access():
    """Per handler: does it read/write general registers, T/SR, or call unknown code."""
    src = open(os.path.join(ROOT, "source", "core", "sh4_ops.h"), encoding="utf-8").read()
    acc = {}
    for m in re.finditer(r"static inline (?:__attribute__\(\(always_inline\)\) )?\w+ (op_\w+)\(Sh4 \*c, u16 op\) \{", src):
        name = m.group(1)
        i = m.end()
        depth = 1
        j = i
        while depth and j < len(src):
            if src[j] == "{":
                depth += 1
            elif src[j] == "}":
                depth -= 1
            j += 1
        body = strip_census(src[i:j])
        tbit = bool(re.search(r"T_SET|T_GET|c->sr|sh4_set_sr", body))
        acc[name] = (handler_regs(body), tbit)
        if re.search(r"c->fr\b|c->xf\b|\bFR\(|FR_SET|\bDR\(|DR_SET|fpair|sh4_set_fpscr|c->fpscr|FPU_SZ|FPU_PR", body):
            FPU_STATE.add(name)
    return acc


# ---- address groups ----------------------------------------------------------------------------------
# Memory accesses the group analysis knows (templates only, fixed size): name -> (base register field,
# form, size, store). Forms: "at" @Rx, "post" @Rm+, "pre" @-Rn, "disp" @(disp,Rx) (disp = d4 * size),
# "r0" @(R0,Rx).
GROUP_ACC = {
    "op_movl_ld": ("m", "at", 4, False), "op_movw_ld": ("m", "at", 2, False), "op_movb_ld": ("m", "at", 1, False),
    "op_movl_inc": ("m", "post", 4, False), "op_movw_inc": ("m", "post", 2, False), "op_movb_inc": ("m", "post", 1, False),
    "op_movl_displd": ("m", "disp", 4, False), "op_movw_r0disp_ld": ("m", "disp", 2, False),
    "op_movb_r0disp_ld": ("m", "disp", 1, False),
    "op_movl_r0ld": ("m", "r0", 4, False), "op_movw_r0ld": ("m", "r0", 2, False), "op_movb_r0ld": ("m", "r0", 1, False),
    "op_fmov_ld": ("m", "at", 4, False), "op_fmov_inc": ("m", "post", 4, False), "op_fmov_r0ld": ("m", "r0", 4, False),
    "op_ldsl_pr": ("n", "post", 4, False),
    "op_movl_st": ("n", "at", 4, True), "op_movw_st": ("n", "at", 2, True), "op_movb_st": ("n", "at", 1, True),
    "op_movl_dec": ("n", "pre", 4, True), "op_movw_dec": ("n", "pre", 2, True), "op_movb_dec": ("n", "pre", 1, True),
    "op_movl_dispst": ("n", "disp", 4, True), "op_movw_r0disp_st": ("m", "disp", 2, True),
    "op_movb_r0disp_st": ("m", "disp", 1, True),
    "op_movl_r0st": ("n", "r0", 4, True), "op_movw_r0st": ("n", "r0", 2, True), "op_movb_r0st": ("n", "r0", 1, True),
    "op_fmov_st": ("n", "at", 4, True), "op_fmov_dec": ("n", "pre", 4, True), "op_fmov_r0st": ("n", "r0", 4, True),
    "op_stsl_pr": ("n", "pre", 4, True),
}
GROUP_SPAN = 4095        # highest access start - lowest in one group
GROUP_STORE_SPAN = 96    # highest store start - lowest (mem_grp_st tests at most four lines)
_GRP_CALL = re.compile(r"\bmem_(read|write)(8|16|32)\(")


def group_scan(seq, wsets, skip):
    """Address groups of a block (mem.h "Address groups"). seq: the block's items in order (item, addr,
    n_after, name, op) without the delay slot; wsets: per item, the general registers it may write;
    skip: indices that must not join a group. Every register holds a value tracked as (root, offset):
    a root is a sorted tuple of atoms (a register at entry, or an unknown value made by an
    instruction; () is the constant 0), the offset a constant, so the value is the sum of the atoms plus
    the offset. Only mov, add #imm, mov #imm, mova, add and the accesses' own post-increments and
    pre-decrements keep a relation; every other write makes a new atom. Accesses with the same root form
    a group when their starts lie within GROUP_SPAN (stores within GROUP_STORE_SPAN); a group needs two.
    Returns ({index: (gid, k)}, {index of the first access: (gid, base expression, span, s0, s1 or None)})
    with k = the access start minus the group's lowest start."""
    val = {k: ((("in", k),), 0) for k in range(16)}
    uid = [0]

    def fresh():
        uid[0] += 1
        return ((("v", uid[0]),), 0)

    accs = []      # (index, root, start, store, address expression)
    for i, (item, addr, n_after, name, op) in enumerate(seq):
        n, m = (op >> 8) & 15, (op >> 4) & 15
        upd = {}
        a = GROUP_ACC.get(name)
        if a is not None and item[0] == "t" and "FPSCR_SZ" not in item[1] and len(_GRP_CALL.findall(item[1])) == 1:
            field, form, size, store = a
            b = n if field == "n" else m
            root, off = val[b]
            if form == "post":
                ea, ex = off, "r%d" % b
                if not (not store and b == n and not name.startswith("op_fmov") and name != "op_ldsl_pr"):
                    upd[b] = (root, off + size)     # (mov.x @Rm+,Rm: the loaded value wins)
            elif form == "pre":
                ea, ex = off - size, "(r%d - %du)" % (b, size)
                upd[b] = (root, off - size)
            elif form == "disp":
                d = (op & 15) * size
                ea, ex = off + d, "(r%d + %du)" % (b, d)
            elif form == "r0":
                root0, off0 = val[0]
                root = tuple(sorted(root + root0))
                ea, ex = off + off0, "(r%d + r0)" % b
            else:
                ea, ex = off, "r%d" % b
            if i not in skip:
                accs.append((i, root, ea, store, ex))
        elif item[0] == "t":
            if name == "op_mov":
                upd[n] = val[m]
            elif name == "op_add_imm":
                root, off = val[n]
                upd[n] = (root, off + s8(op & 0xFF))
            elif name == "op_mov_imm":
                upd[n] = ((), s8(op & 0xFF) & 0xFFFFFFFF)
            elif name == "op_mova":
                upd[0] = ((), (((addr + 4) & ~3) + (op & 0xFF) * 4) & 0xFFFFFFFF)
            elif name == "op_add":
                (rn_, on_), (rm_, om_) = val[n], val[m]
                upd[n] = (tuple(sorted(rn_ + rm_)), on_ + om_)
        for r in wsets[i]:
            val[r] = upd[r] if r in upd else fresh()
    # groups, in program order: an access joins the first open group of its root it fits
    groups = []    # [root, [accesses]]
    for acc in accs:
        _, root, ea, store, _ = acc
        for g in groups:
            if g[0] != root:
                continue
            starts = [x[2] for x in g[1]] + [ea]
            sts = [x[2] for x in g[1] if x[3]] + ([ea] if store else [])
            if max(starts) - min(starts) <= GROUP_SPAN and (not sts or max(sts) - min(sts) <= GROUP_STORE_SPAN):
                g[1].append(acc)
                break
        else:
            groups.append([root, [acc]])
    member, setup = {}, {}
    gid = 0
    for root, lst in groups:
        if len(lst) < 2:
            continue
        kmin = min(x[2] for x in lst)
        span = max(x[2] for x in lst) - kmin
        sts = [x[2] - kmin for x in lst if x[3]]
        i0, _, ea0, _, ex0 = lst[0]
        base = "%s + 0x%08Xu" % (ex0, (kmin - ea0) & 0xFFFFFFFF) if kmin != ea0 else ex0
        setup[i0] = (gid, base, span, min(sts) if sts else None, max(sts) if sts else None)
        for i, _, ea, _, _ in lst:
            member[i] = (gid, ea - kmin)
        gid += 1
    return member, setup


def group_selfcheck(seq, wsets, member, setup, rounds=6, seed=1):
    """An independent check of group_scan on one block: run the block's register effects on random
    values (the real semantics of mov, add, add #imm, mov #imm, mova and the accesses' own address
    updates; every other write a new random value) and check that every grouped access's address is its
    group's base, evaluated where the generated code evaluates it, plus k. Raises AssertionError."""
    import random
    rnd = random.Random(seed ^ (seq[0][1] if seq else 0))
    M = 0xFFFFFFFF
    for _ in range(rounds):
        R = [rnd.getrandbits(32) for _ in range(16)]
        if rnd.random() < 0.3:      # also small values (offset arithmetic near 0)
            R = [rnd.getrandbits(8) for _ in range(16)]
        base = {}
        for i, (item, addr, n_after, name, op) in enumerate(seq):
            n, m = (op >> 8) & 15, (op >> 4) & 15
            if i in setup:
                gid, bexpr = setup[i][0], setup[i][1]
                env = {"r%d" % k: R[k] for k in range(16)}
                base[gid] = eval(re.sub(r"\b(0x[0-9A-F]+|\d+)u\b", r"\1", bexpr), {"__builtins__": {}}, env) & M
            new = {}
            a = GROUP_ACC.get(name)
            if a is not None and item[0] == "t" and "FPSCR_SZ" not in item[1]:
                field, form, size, store = a
                b = n if field == "n" else m
                if form == "post":
                    ad = R[b]
                    new[b] = (R[b] + size) & M
                elif form == "pre":
                    ad = (R[b] - size) & M
                    new[b] = ad
                elif form == "disp":
                    ad = (R[b] + (op & 15) * size) & M
                elif form == "r0":
                    ad = (R[b] + R[0]) & M
                else:
                    ad = R[b]
                if i in member:
                    gid, k = member[i]
                    assert gid in base, "access %08X of group %d before its check" % (addr, gid)
                    assert (base[gid] + k) & M == ad, "group %d: access %08X at %08X, base %08X + %d" % (
                        gid, addr, ad, base[gid], k)
                if not store and form == "post" and b == n and not name.startswith("op_fmov") and name != "op_ldsl_pr":
                    new.pop(b)      # mov.x @Rm+,Rm: the loaded value
            elif item[0] == "t":
                if name == "op_mov":
                    new[n] = R[m]
                elif name == "op_add_imm":
                    new[n] = (R[n] + s8(op & 0xFF)) & M
                elif name == "op_mov_imm":
                    new[n] = s8(op & 0xFF) & M
                elif name == "op_mova":
                    new[0] = (((addr + 4) & ~3) + (op & 0xFF) * 4) & M
                elif name == "op_add":
                    new[n] = (R[n] + R[m]) & M
            for r in wsets[i]:
                R[r] = new[r] if r in new else rnd.getrandbits(32)
            for r, v in new.items():
                if r not in wsets[i]:
                    raise AssertionError("%s at %08X changes r%d outside its write set" % (name, addr, r))


def group_access(code, gid, k):
    """The access in a template's code through group gid's pointer (mem.h mem_read32g, mem_w32g...)."""
    def sub(mo):
        return "mem_%s%sg(gp%d, %du, " % (mo.group(1), mo.group(2), gid, k)
    return _GRP_CALL.sub(sub, code, count=1)


class Untimed:
    """What the untimed generated set (sh4recomp.py --untimed; the contract
    in docs/design/fast-generated-set.md) needs to know, shared by the v2, threaded and function generators.

    nocode: main-RAM offsets (pc & 0xFFFFFF, every halfword) that no generated block may cover: every PC of
    every range of source/core/fast/fast_sync.def (the sync table) and the step hash's two E points. A block is cut
    just before such a PC (it leaves for it, so the runtime's lookup, which refuses those PCs in fast mode,
    hands it to the interpreter), and no block starts on one.
    irq: the handlers after which an untimed block tests c->irq_dirty: those that may set it in fast mode (an SR
    write that unmasks: sh4_set_sr; sh4_stop; a direct write; exec_slot; a call the generator does not know).
    Stores, store-queue flushes and FPSCR writes are not tested: in fast mode a store never sets c->irq_dirty
    (the device models only record pending bits; the runtime delivers them at sync points)."""

    def __init__(self, nocode, irq, slices=False):
        self.nocode = frozenset(nocode)
        self.irq = frozenset(irq)
        # slices (sh4recomp.py --untimed --slices; ABI bit UT_SLICES): the exact slice accounting stays (block
        # exits charge c->slice_left, chains and gotos test the fit), so the fast runtime's budget ends (the
        # yield points) fall on the same instruction as in the interpreter; everything else as without it.
        self.slices = slices

    def blocked(self, addr):
        return (addr & 0x1C000000) == 0x0C000000 and (addr & 0xFFFFFF) in self.nocode

    def clamp(self, pc, covered):
        """A block's hashed bytes [pc, pc + covered) end before the first sync PC (a block covers the bytes after
        its last instruction too; none of them is ever executed by it): the runtime's fast-mode lookup refuses any
        block whose bytes touch a sync range (fast_sync.def's rule), and an untimed block must never be refused."""
        for o in range(0, covered, 2):
            if self.blocked((pc + o) & 0xFFFFFFFF):
                return o
        return covered


UT_BIT = 0x100   # the untimed set's ABI stamps: SH4GEN_ABI, SH4THR_ABI and SH4FUNC_ABI with this bit (sh4_ops.h)
UT_SLICES = 0x200   # with --slices: this bit instead (-DSA_FAST_UNTIMED -DSA_FAST_SLICES)


def parse_sync_def(path):
    """source/core/fast/fast_sync.def: [(start, end, kind, name)] from its FS(start_pc, end_pc, kind, "name") lines
    (end inclusive: the address of the range's last instruction)."""
    out = []
    src = open(path, encoding="utf-8").read()
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    src = re.sub(r"//[^\n]*", "", src)
    for m in re.finditer(r"\bFS\(\s*(0x[0-9A-Fa-f]+)u?\s*,\s*(0x[0-9A-Fa-f]+)u?\s*,\s*(\w+)\s*,\s*\"([^\"]*)\"\s*\)", src):
        a, b = int(m.group(1), 16), int(m.group(2), 16)
        if b < a or (a | b) & 1:
            raise SystemExit("%s: bad range %08X-%08X (%s)" % (path, a, b, m.group(4)))
        out.append((a, b, m.group(3), m.group(4)))
    return out


def kind_slot_store(term):
    """True if the terminator's delay slot is a templated store (always executed when taken)."""
    if term and term[0] == "delayed":
        item = term[4]
        return item[0] == "t" and item[2] and "mem_write" in item[1]
    return False


UT_LINKS = 0x400   # SH4GEN_LINKS: the untimed set's v2 blocks call each other directly (class Links)


class Links:
    """Direct links between v2 blocks of the untimed set with slices (docs/design/fast-generated-set.md "Direct links"). targets: {pc: (function name, n, tkill)} for the PCs whose v2 block a
    static exit may call directly instead of going through the front cache (sh4recomp.py decides which: one row at
    the PC, no function-tier entry, no native or idle-skip head, code that no overlay replaces). tkill: the block at
    pc writes T before anything reads it or leaves (every copy of it), so a predecessor's exit may skip the T store
    on the linked path (tskip). The exit becomes RECOMP_LINK (recomp.h): the registers the block changed are
    written back, the slice is charged, and if the target fits the slice and nothing set c->irq_dirty the target is
    called; c->pc is stored (and T, when skipped) on the other path only."""

    def __init__(self, targets, tskip=True):
        self.targets = targets
        self.tskip = tskip
        self.used = set()                       # the targets some exit links to
        self.stats = {"linked": 0, "tskip": 0}  # exits made as links / of them with the T store skipped


CLINK_MAX = 4096   # recomp.h RECOMP_CLINK_MAX (mem.h MEM_CLINK_ENTRIES): the table's size


class CallLinks:
    """Call links (docs/design/fast-generated-set.md "Call links"): a `jsr @Rn` or `jmp @Rn` of a v2 block whose Rn was
    loaded from a literal-pool word inside the block's own snapshot (the SHC call sequence `mov.l @(disp,PC),Rn ...
    jsr @Rn`) leaves through RECOMP_CLINK(c, i) instead of RECOMP_NEXT: entry i of g_recomp_clink_fe is a private
    front-cache entry for the word's value K (g_recomp_clink_pc[i]): recomp.c copies the front cache's slot for K into it
    when the lookup fills that slot (a native, a function-tier function, a v2 or threaded block) and empties it at every
    invalidation of the front cache.
    The exit compares the PC it computed (the word as it is at run time) with the entry's, so a changed literal only
    misses. (A first version's jsr also named an entry for its return address, the natives' one-slot return link; the
    return links of class RLinks replace it, so the table holds call targets only.) idx: {PC: i}, in the order the exits are
    made; the last entry of the table is never assigned (always empty)."""

    def __init__(self):
        self.idx = {}
        self.stats = {"sites": 0, "full": 0}

    def index(self, k):
        i = self.idx.get(k)
        if i is None:
            if len(self.idx) >= CLINK_MAX - 1:   # (the last entry stays empty)
                self.stats["full"] += 1
                return None
            i = self.idx[k] = len(self.idx)
        return i


RL_NEED = 64   # recomp.h RL_NEED: a return link is taken when the slice has this much left, so no pushed block may cost more


class RLinks:
    """Return links (recomp.h RECOMP_RPUSH / RECOMP_RPOP, docs/design/fast-generated-set.md "Return links"),
    with the direct links: a v2 block's jsr, bsr or bsrf whose return address R starts a v2 block the links may target
    (Links.targets) stores R and that block in the return links' cache (RECOMP_RPUSH; R becomes a link target, verified
    at fast-mode start like every other); every rts of a v2 block (RECOMP_RPOP) or of a function-tier member
    (RECOMP_RPOPF) tries the slot of its PC before the front cache. stats: push sites, v2 rts sites, member rts sites."""

    def __init__(self):
        self.stats = {"push": 0, "pop": 0, "pop_fn": 0}


class Gen:
    def __init__(self, table, irq_handlers, access, barriers=True, groups=True, untimed=None):
        self.table = table
        self.irq = irq_handlers
        self.access = access
        self.barriers = barriers   # False: only record the constant FPU operations (--check-fold)
        self.groups = groups       # address groups (group_scan); False: every access tests on its own
        self.group_stats = [0, 0]  # groups made, accesses in them (every block and member built)
        # (block pc, instruction address, handler, what, RN bits, RZ bits) of every
        # constant FPU operation that would be folded wrongly (see the module doc)
        self.fold_sites = set()
        # The untimed set (sh4recomp.py --untimed): an Untimed (below), or None for the
        # exact set. Every difference from the exact code is behind `self.ut`.
        self.ut = untimed
        # direct links (class Links), or None; last_tkill: every copy of the block last built writes T before
        # anything reads it or leaves (Links)
        self.links = None
        self.last_tkill = False
        # call links (class CallLinks), or None: only with links, in v2 blocks
        self.clinks = None
        # return links (class RLinks), or None: with links; pushes in v2 blocks (while self.links is set), pops in v2
        # blocks and function-tier members
        self.rlinks = None

    # ---- constant FPU operations --------------------------------------------------
    def fold_scan(self, pc, insns, spec):
        """insns: [(item, name, op, addr)] in execution order (the delay slot
        last). Evaluates them on known constants as the C compiler can (c is
        restrict, the handlers are inlined) and returns {index: barrier C}
        for every FPU operation on constants whose round-to-nearest and
        round-to-zero results differ (recorded in fold_sites). spec: the
        FPU-specialised copy (FPSCR.PR = SZ = 0 at entry; FR in locals)."""
        R, F = {}, {}
        fpul = None
        sz0 = True if spec else None  # FPSCR.SZ = 0 (True), 1 (False) or unknown (None): known in the specialised copy
        pr0 = spec            # FPSCR.PR known to be 0 (the specialised copy until an FPSCR write)
        out = {}
        M32 = 0xFFFFFFFF

        def known(*regs):
            return all(F.get(k) is not None for k in regs)

        for i, (item, name, op, addr) in enumerate(insns):
            n, m = (op >> 8) & 15, (op >> 4) & 15
            local = item[0] == "t"   # a template on the locals (else a handler call on c)
            fin = None                # (kind, args, barrier input register or "fpul", result register, what)
            # ---- general registers
            if name == "op_mov_imm":
                R[n] = s8(op & 0xFF) & M32
            elif name == "op_mov":
                R[n] = R.get(m)
            elif name in _INT2:
                a, b = R.get(n), R.get(m)
                R[n] = None if a is None or b is None else _INT2[name](a, b) & M32
            elif name in _INT1:
                b = R.get(m)
                R[n] = None if b is None else _INT1[name](b) & M32
            elif name in _SELF:
                a = R.get(n)
                R[n] = None if a is None else _SELF[name](a) & M32
            elif name == "op_add_imm":
                a = R.get(n)
                R[n] = None if a is None else (a + s8(op & 0xFF)) & M32
            elif name in ("op_and_imm", "op_or_imm", "op_xor_imm"):
                a = R.get(0)
                f = {"op_and_imm": lambda x: x & (op & 0xFF), "op_or_imm": lambda x: x | (op & 0xFF),
                     "op_xor_imm": lambda x: x ^ (op & 0xFF)}[name]
                R[0] = None if a is None else f(a)
            elif name == "op_mova":
                R[0] = (((addr + 4) & ~3) + (op & 0xFF) * 4) & M32
            elif name == "op_sts_fpul":
                R[n] = fpul
            elif name == "op_lds_fpul":
                fpul = R.get(n)
            elif name in ("op_movl_inc", "op_movw_inc", "op_movb_inc"):
                sz = {"op_movl_inc": 4, "op_movw_inc": 2, "op_movb_inc": 1}[name]
                if n != m:
                    R[m] = None if R.get(m) is None else (R[m] + sz) & M32
                R[n] = None
            elif name in ("op_movl_dec", "op_movw_dec", "op_movb_dec", "op_stsl_pr"):
                sz = {"op_movl_dec": 4, "op_movw_dec": 2, "op_movb_dec": 1, "op_stsl_pr": 4}[name]
                R[n] = None if R.get(n) is None else (R[n] - sz) & M32
            elif name == "op_ldsl_pr":
                R[n] = None if R.get(n) is None else (R[n] + 4) & M32
            # ---- FPU
            elif name == "op_fldi0":
                F[n] = 0
            elif name == "op_fldi1":
                F[n] = 0x3F800000
            elif name == "op_fmov":
                if sz0 or not spec:
                    F[n] = F.get(m)
                else:
                    F.pop(n & 14, None); F.pop((n & 14) + 1, None)
            elif name in ("op_fmov_ld", "op_fmov_inc", "op_fmov_r0ld"):
                F.pop(n, None)
                if not sz0:
                    F.pop(n & 14, None); F.pop((n & 14) + 1, None)
                if name == "op_fmov_inc":
                    R[m] = None if (R.get(m) is None or not sz0) else (R[m] + 4) & M32
            elif name == "op_fmov_dec":
                R[n] = None if (R.get(n) is None or not sz0) else (R[n] - 4) & M32
            elif name in ("op_fmov_st", "op_fmov_r0st", "op_fcmpeq", "op_fcmpgt"):
                pass
            elif name == "op_flds":
                fpul = F.get(n)
            elif name == "op_fsts":
                F[n] = fpul
            elif name == "op_ftrc":
                fpul = None
            elif name in ("op_fabs", "op_fneg"):
                v = F.get(n)
                if pr0:
                    F[n] = None if v is None else (v & 0x7FFFFFFF if name == "op_fabs" else v ^ 0x80000000)
                else:      # FPSCR.PR unknown: n or n & 14
                    F.pop(n, None); F.pop(n & 14, None)
            elif name == "op_float":
                if fpul is not None:
                    fin = ("float", [fpul], "fpul", n, "float %08X" % fpul)
                else:
                    F.pop(n, None)
            elif name in ("op_fadd", "op_fsub", "op_fmul", "op_fdiv"):
                k = {"op_fadd": "+", "op_fsub": "-", "op_fmul": "*", "op_fdiv": "/"}[name]
                if known(n, m):
                    fin = (k, [F[n], F[m]], m, n, "fr%d %s fr%d" % (n, k, m))
                else:
                    F.pop(n, None)
            elif name == "op_fmac":
                if known(0, m, n):
                    fin = ("mac", [F[0], F[m], F[n]], 0, n, "fr0 * fr%d + fr%d" % (m, n))
                else:
                    F.pop(n, None)
            elif name in ("op_fsqrt", "op_fsrra"):
                if known(n):
                    fin = ("sqrt" if name == "op_fsqrt" else "rsqrt", [F[n]], n, n, name[3:] + " fr%d" % n)
                else:
                    F.pop(n, None)
            elif name == "op_fipr":
                a, b = (op >> 8) & 0xC, (op >> 6) & 0xC
                if known(*range(a, a + 4), *range(b, b + 4)):
                    fin = ("ipr", [F[a + j] for j in range(4)] + [F[b + j] for j in range(4)], a, a + 3,
                           "fipr fv%d, fv%d" % (a, b))
                else:
                    F.pop(a + 3, None)
            elif name == "op_ftrv":
                for j in range(4):
                    F.pop(((op >> 8) & 0xC) + j, None)
            elif name == "op_fsca":
                F.pop(n & 14, None); F.pop((n & 14) + 1, None)
            elif name == "op_fschg":
                if sz0 is not None:
                    sz0 = not sz0     # the values stay where they are
            elif name in FPU_STATE or name in ("op_frchg", "op_lds_fpscr", "op_ldsl_fpscr"):
                F = {}
                fpul = None
                sz0, pr0 = None, False
            else:
                # any other instruction: forget the general registers it may write
                if item[0] == "t":
                    t = self.tmpl(name, op, addr)
                    for k in (t[2] if t else range(16)):
                        R.pop(k, None)
                else:
                    gpr = item[3]
                    for k in gpr:
                        R.pop(k, None)
                    if "fpul" in name:
                        fpul = None
            if fin is None:
                continue
            kind, args, inp, res, what = fin
            if kind == "float":
                rn, rz = int_to_f32(args[0], False), int_to_f32(args[0], True)
            else:
                rn, rz = f32_op(kind, args, False), f32_op(kind, args, True)
            if rn is not None and rn == rz:
                F[res] = rn                 # exact: folding it is right in either mode
                continue
            self.fold_sites.add((pc, addr, name, what, rn if rn is not None else 0xFFFFFFFF,
                                 rz if rz is not None else 0xFFFFFFFF))
            if inp == "fpul":
                out[i] = BARRIER_FPUL
                fpul = None
            elif local:
                out[i] = BARRIER_LOCAL % (inp, inp)
                F.pop(inp, None)
            else:
                out[i] = BARRIER_FR % (inp, inp)
                F.pop(inp, None)
            F.pop(res, None)
        # the constants known after the block (the general registers, FR, FPUL): a function's member
        # passes them to the members it branches to (tools/recomp/sh4gen_func.py puts barriers there)
        self.fold_end = ({k: v for k, v in R.items() if v is not None}, {k: v for k, v in F.items() if v is not None},
                         fpul)
        return out

    @staticmethod
    def sq_store_of(entry):
        """(base reg, value expr) if the block item entry (item, addr, n_after, name, op) is a 32-bit
        pre-decrement store (mov.l Rm,@-Rn, or fmov.s FRm,@-Rn in the SZ=0 specialised copy)."""
        item, _, _, name, op = entry
        if item[0] != "t":
            return None
        rn, rm = (op >> 8) & 15, (op >> 4) & 15
        if rn == 15:  # stack pushes: never the store queue
            return None
        if name == "op_movl_dec":
            return rn, "r%d" % rm
        if name == "op_fmov_dec" and "f2u(f" in item[1]:
            return rn, "f2u(f%d)" % rm
        return None

    def with_barrier(self, item, barrier):
        """item with barrier C run just before it (a template: before its code; a
        handler call: after the write-backs, just before the call)."""
        if item[0] == "t":
            return ("t", barrier + " " + item[1], item[2])
        _, name, op, gpr, tb, pre, fpr = item
        return ("h", name, op, gpr, tb, barrier + " " + pre, fpr)

    # ---- templates: return C code using locals rN / T, or None -------------
    def tmpl(self, name, op, addr):
        n = (op >> 8) & 15
        m = (op >> 4) & 15
        imm = op & 0xFF
        simm = s8(imm) & 0xFFFFFFFF
        d4 = op & 15
        rn, rm = "r%d" % n, "r%d" % m
        U = set()   # registers read
        W = set()   # registers written
        t_r = t_w = False
        store = False
        code = None

        def use(*regs):
            U.update(regs)

        if name == "op_nop":
            code = ""
        elif name == "op_mov_imm":
            code = "%s = 0x%08Xu;" % (rn, simm); W.add(n)
        elif name == "op_mov":
            code = "%s = %s;" % (rn, rm); use(m); W.add(n)
        elif name in ("op_add", "op_sub", "op_and", "op_or", "op_xor"):
            o = {"op_add": "+", "op_sub": "-", "op_and": "&", "op_or": "|", "op_xor": "^"}[name]
            code = "%s %s= %s;" % (rn, o, rm); use(n, m); W.add(n)
        elif name == "op_add_imm":
            code = "%s += 0x%08Xu;" % (rn, simm); use(n); W.add(n)
        elif name in ("op_and_imm", "op_or_imm", "op_xor_imm"):
            o = {"op_and_imm": "&", "op_or_imm": "|", "op_xor_imm": "^"}[name]
            code = "r0 %s= 0x%02Xu;" % (o, imm); use(0); W.add(0)
        elif name == "op_not":
            code = "%s = ~%s;" % (rn, rm); use(m); W.add(n)
        elif name == "op_neg":
            code = "%s = 0u - %s;" % (rn, rm); use(m); W.add(n)
        elif name == "op_tst":
            code = "T = (%s & %s) == 0;" % (rn, rm); use(n, m); t_w = True
        elif name == "op_tst_imm":
            code = "T = (r0 & 0x%02Xu) == 0;" % imm; use(0); t_w = True
        elif name in ("op_cmpeq", "op_cmphs", "op_cmpge", "op_cmphi", "op_cmpgt"):
            e = {"op_cmpeq": "%s == %s", "op_cmphs": "%s >= %s", "op_cmpge": "(s32)%s >= (s32)%s",
                 "op_cmphi": "%s > %s", "op_cmpgt": "(s32)%s > (s32)%s"}[name] % (rn, rm)
            code = "T = %s;" % e; use(n, m); t_w = True
        elif name == "op_cmppz":
            code = "T = (s32)%s >= 0;" % rn; use(n); t_w = True
        elif name == "op_cmppl":
            code = "T = (s32)%s > 0;" % rn; use(n); t_w = True
        elif name == "op_cmpeq_imm":
            code = "T = r0 == 0x%08Xu;" % simm; use(0); t_w = True
        elif name == "op_dt":
            code = "%s--; T = %s == 0;" % (rn, rn); use(n); W.add(n); t_w = True
        elif name == "op_extsb":
            code = "%s = (u32)(s32)(s8)%s;" % (rn, rm); use(m); W.add(n)
        elif name == "op_extsw":
            code = "%s = (u32)(s32)(s16)%s;" % (rn, rm); use(m); W.add(n)
        elif name == "op_extub":
            code = "%s = %s & 0xFF;" % (rn, rm); use(m); W.add(n)
        elif name == "op_extuw":
            code = "%s = %s & 0xFFFF;" % (rn, rm); use(m); W.add(n)
        elif name in ("op_shll", "op_shal"):
            code = "T = %s >> 31; %s <<= 1;" % (rn, rn); use(n); W.add(n); t_w = True
        elif name == "op_shlr":
            code = "T = %s & 1; %s >>= 1;" % (rn, rn); use(n); W.add(n); t_w = True
        elif name == "op_shar":
            code = "T = %s & 1; %s = (u32)((s32)%s >> 1);" % (rn, rn, rn); use(n); W.add(n); t_w = True
        elif name in ("op_shll2", "op_shll8", "op_shll16", "op_shlr2", "op_shlr8", "op_shlr16"):
            k = int(re.search(r"(\d+)$", name).group(1))
            code = "%s %s= %d;" % (rn, "<<" if "shll" in name else ">>", k); use(n); W.add(n)
        elif name == "op_movt":
            code = "%s = T;" % rn; W.add(n); t_r = True
        elif name == "op_swapw":
            code = "%s = (%s << 16) | (%s >> 16);" % (rn, rm, rm); use(m); W.add(n)
        elif name == "op_mull":
            code = "c->macl = %s * %s;" % (rn, rm); use(n, m)
        elif name == "op_sts_macl":
            code = "%s = c->macl;" % rn; W.add(n)
        elif name == "op_sts_pr":
            code = "%s = c->pr;" % rn; W.add(n)
        elif name == "op_lds_pr":
            code = "c->pr = %s;" % rn; use(n)
        elif name == "op_sts_fpul":
            code = "%s = c->fpul;" % rn; W.add(n)
        elif name == "op_lds_fpul":
            code = "c->fpul = %s;" % rn; use(n)
        elif name == "op_stc_gbr":
            code = "%s = c->gbr;" % rn; W.add(n)
        elif name == "op_mova":
            code = "r0 = 0x%08Xu;" % ((((addr + 4) & ~3) + imm * 4) & 0xFFFFFFFF); W.add(0)
        elif name == "op_sett":
            code = "T = 1;"; t_w = True
        elif name == "op_clrt":
            code = "T = 0;"; t_w = True
        elif name == "op_muluw":
            code = "c->macl = (u32)(u16)%s * (u32)(u16)%s;" % (rn, rm); use(n, m)
        elif name == "op_mulsw":
            code = "c->macl = (u32)((s32)(s16)%s * (s32)(s16)%s);" % (rn, rm); use(n, m)
        elif name == "op_dmuls":
            code = "{ s64 v = (s64)(s32)%s * (s64)(s32)%s; c->mach = (u32)((u64)v >> 32); c->macl = (u32)v; }" % (rn, rm); use(n, m)
        elif name == "op_dmulu":
            code = "{ u64 v = (u64)%s * (u64)%s; c->mach = (u32)(v >> 32); c->macl = (u32)v; }" % (rn, rm); use(n, m)
        elif name == "op_sts_mach":
            code = "%s = c->mach;" % rn; W.add(n)
        elif name == "op_xtrct":
            code = "%s = (%s >> 16) | (%s << 16);" % (rn, rn, rm); use(n, m); W.add(n)
        elif name == "op_addc":
            code = "{ u32 a = %s, b = %s; u32 t1 = a + b; u32 res = t1 + T; T = (a > t1) || (t1 > res); %s = res; }" % (rn, rm, rn)
            use(n, m); W.add(n); t_r = t_w = True
        elif name == "op_subc":
            code = "{ u32 a = %s, b = %s; u32 t1 = a - b; u32 res = t1 - T; T = (a < t1) || (t1 < res); %s = res; }" % (rn, rm, rn)
            use(n, m); W.add(n); t_r = t_w = True
        elif name == "op_rotl":
            code = "T = %s >> 31; %s = (%s << 1) | (%s >> 31);" % (rn, rn, rn, rn); use(n); W.add(n); t_w = True
        elif name == "op_rotr":
            code = "T = %s & 1; %s = (%s >> 1) | (%s << 31);" % (rn, rn, rn, rn); use(n); W.add(n); t_w = True
        elif name == "op_rotcl":
            code = "{ u32 v = %s; u32 t = T; T = v >> 31; %s = (v << 1) | t; }" % (rn, rn); use(n); W.add(n); t_r = t_w = True
        elif name == "op_rotcr":
            code = "{ u32 v = %s; u32 t = T; T = v & 1; %s = (v >> 1) | (t << 31); }" % (rn, rn); use(n); W.add(n); t_r = t_w = True
        elif name == "op_shld":
            code = ("{ s32 s = (s32)%s; u32 v = %s; if (s >= 0) %s = v << (s & 31); else if ((s & 31) == 0) %s = 0;"
                    " else %s = v >> ((~s & 31) + 1); }" % (rm, rn, rn, rn, rn)); use(n, m); W.add(n)
        elif name == "op_shad":
            code = ("{ s32 s = (s32)%s; s32 v = (s32)%s; if (s >= 0) %s = (u32)v << (s & 31);"
                    " else if ((s & 31) == 0) %s = v < 0 ? 0xFFFFFFFFu : 0; else %s = (u32)(v >> ((~s & 31) + 1)); }"
                    % (rm, rn, rn, rn, rn)); use(n, m); W.add(n)
        elif name == "op_cacheop":
            code = ""
        # store queue flush: may complete a TA list and raise an interrupt
        elif name == "op_pref":
            code = "if ((%s & 0xFC000000u) == 0xE0000000u) mem_sq_flush(%s);" % (rn, rn); use(n); store = True
        elif name == "op_movca":
            code = "mem_write32(%s, r0);" % rn; use(n, 0); store = True
        # ---- loads ----
        elif name == "op_movl_pc":
            code = "%s = mem_read32(0x%08Xu);" % (rn, (((addr + 4) & ~3) + imm * 4) & 0xFFFFFFFF); W.add(n)
        elif name == "op_movw_pc":
            code = "%s = (u32)(s32)(s16)mem_read16(0x%08Xu);" % (rn, (addr + 4 + imm * 2) & 0xFFFFFFFF); W.add(n)
        elif name in ("op_movl_ld", "op_movw_ld", "op_movb_ld"):
            rd = {"op_movl_ld": "mem_read32(%s)", "op_movw_ld": "(u32)(s32)(s16)mem_read16(%s)",
                  "op_movb_ld": "(u32)(s32)(s8)mem_read8(%s)"}[name] % rm
            code = "%s = %s;" % (rn, rd); use(m); W.add(n)
        elif name in ("op_movl_inc", "op_movw_inc", "op_movb_inc"):
            sz = {"op_movl_inc": 4, "op_movw_inc": 2, "op_movb_inc": 1}[name]
            rd = {4: "mem_read32(%s)", 2: "(u32)(s32)(s16)mem_read16(%s)", 1: "(u32)(s32)(s8)mem_read8(%s)"}[sz] % rm
            if n != m:
                code = "{ u32 v = %s; %s += %d; %s = v; }" % (rd, rm, sz, rn); W.update((n, m))
            else:
                code = "%s = %s;" % (rn, rd); W.add(n)
            use(m)
        elif name == "op_movl_displd":
            code = "%s = mem_read32(%s + %du);" % (rn, rm, d4 * 4); use(m); W.add(n)
        elif name == "op_movw_r0disp_ld":
            code = "r0 = (u32)(s32)(s16)mem_read16(%s + %du);" % (rm, d4 * 2); use(m); W.add(0)
        elif name == "op_movb_r0disp_ld":
            code = "r0 = (u32)(s32)(s8)mem_read8(%s + %du);" % (rm, d4); use(m); W.add(0)
        elif name in ("op_movl_r0ld", "op_movw_r0ld", "op_movb_r0ld"):
            rd = {"op_movl_r0ld": "mem_read32(%s + r0)", "op_movw_r0ld": "(u32)(s32)(s16)mem_read16(%s + r0)",
                  "op_movb_r0ld": "(u32)(s32)(s8)mem_read8(%s + r0)"}[name] % rm
            code = "%s = %s;" % (rn, rd); use(m, 0); W.add(n)
        elif name in ("op_movl_gbrld", "op_movw_gbrld", "op_movb_gbrld"):
            rd = {"op_movl_gbrld": "mem_read32(c->gbr + %du)" % (imm * 4),
                  "op_movw_gbrld": "(u32)(s32)(s16)mem_read16(c->gbr + %du)" % (imm * 2),
                  "op_movb_gbrld": "(u32)(s32)(s8)mem_read8(c->gbr + %du)" % imm}[name]
            code = "r0 = %s;" % rd; W.add(0)
        elif name == "op_ldsl_pr":
            code = "{ u32 v = mem_read32(%s); %s += 4; c->pr = v; }" % (rn, rn); use(n); W.add(n)
        # ---- stores ----
        elif name in ("op_movl_st", "op_movw_st", "op_movb_st"):
            wr = {"op_movl_st": "mem_write32(%s, %s)", "op_movw_st": "mem_write16(%s, (u16)%s)",
                  "op_movb_st": "mem_write8(%s, (u8)%s)"}[name] % (rn, rm)
            code = wr + ";"; use(n, m); store = True
        elif name in ("op_movl_dec", "op_movw_dec", "op_movb_dec"):
            sz = {"op_movl_dec": 4, "op_movw_dec": 2, "op_movb_dec": 1}[name]
            wr = {4: "mem_write32(a, %s)", 2: "mem_write16(a, (u16)%s)", 1: "mem_write8(a, (u8)%s)"}[sz] % rm
            code = "{ u32 a = %s - %d; %s; %s = a; }" % (rn, sz, wr, rn); use(n, m); W.add(n); store = True
        elif name == "op_movl_dispst":
            code = "mem_write32(%s + %du, %s);" % (rn, d4 * 4, rm); use(n, m); store = True
        elif name == "op_movw_r0disp_st":
            code = "mem_write16(%s + %du, (u16)r0);" % (rm, d4 * 2); use(m, 0); store = True
        elif name == "op_movb_r0disp_st":
            code = "mem_write8(%s + %du, (u8)r0);" % (rm, d4); use(m, 0); store = True
        elif name in ("op_movl_r0st", "op_movw_r0st", "op_movb_r0st"):
            wr = {"op_movl_r0st": "mem_write32(%s + r0, %s)", "op_movw_r0st": "mem_write16(%s + r0, (u16)%s)",
                  "op_movb_r0st": "mem_write8(%s + r0, (u8)%s)"}[name] % (rn, rm)
            code = wr + ";"; use(n, m, 0); store = True
        elif name in ("op_movl_gbrst", "op_movw_gbrst", "op_movb_gbrst"):
            wr = {"op_movl_gbrst": "mem_write32(c->gbr + %du, r0)" % (imm * 4),
                  "op_movw_gbrst": "mem_write16(c->gbr + %du, (u16)r0)" % (imm * 2),
                  "op_movb_gbrst": "mem_write8(c->gbr + %du, (u8)r0)" % imm}[name]
            code = wr + ";"; use(0); store = True
        elif name == "op_stsl_pr":
            code = "{ u32 a = %s - 4; mem_write32(a, c->pr); %s = a; }" % (rn, rn); use(n); W.add(n); store = True
        # ---- FPU memory moves (GPR addressing) ----
        elif name == "op_fmov_inc":
            code = ("{ u32 a = %s; if (!(c->fpscr & FPSCR_SZ)) { c->fr[%d] = mem_read32(a); %s += 4; }"
                    " else { u32 *d = fpair(c, %d); d[0] = mem_read32(a); d[1] = mem_read32(a + 4); %s += 8; } }"
                    % (rm, n, rm, n, rm)); use(m); W.add(m)
        elif name == "op_fmov_ld":
            code = ("{ u32 a = %s; if (!(c->fpscr & FPSCR_SZ)) c->fr[%d] = mem_read32(a);"
                    " else { u32 *d = fpair(c, %d); d[0] = mem_read32(a); d[1] = mem_read32(a + 4); } }" % (rm, n, n)); use(m)
        elif name == "op_fmov_r0ld":
            code = ("{ u32 a = %s + r0; if (!(c->fpscr & FPSCR_SZ)) c->fr[%d] = mem_read32(a);"
                    " else { u32 *d = fpair(c, %d); d[0] = mem_read32(a); d[1] = mem_read32(a + 4); } }" % (rm, n, n)); use(m, 0)
        elif name == "op_fmov_dec":
            code = ("{ if (!(c->fpscr & FPSCR_SZ)) { u32 a = %s - 4; mem_write32(a, c->fr[%d]); %s = a; }"
                    " else { u32 a = %s - 8; u32 *s = fpair(c, %d); mem_write32(a, s[0]); mem_write32(a + 4, s[1]); %s = a; } }"
                    % (rn, m, rn, rn, m, rn)); use(n); W.add(n); store = True
        elif name == "op_fmov_st":
            code = ("{ u32 a = %s; if (!(c->fpscr & FPSCR_SZ)) mem_write32(a, c->fr[%d]);"
                    " else { u32 *s = fpair(c, %d); mem_write32(a, s[0]); mem_write32(a + 4, s[1]); } }" % (rn, m, m)); use(n); store = True
        elif name == "op_fmov_r0st":
            code = ("{ u32 a = %s + r0; if (!(c->fpscr & FPSCR_SZ)) mem_write32(a, c->fr[%d]);"
                    " else { u32 *s = fpair(c, %d); mem_write32(a, s[0]); mem_write32(a + 4, s[1]); } }" % (rn, m, m)); use(n, 0); store = True
        if code is None:
            return None
        return code, U, W, t_r, t_w, store

    # ---- FPU templates, valid only while FPSCR.PR = 0 and FPSCR.SZ = 0 --------------
    def ftmpl(self, name, op):
        """Returns (code, gpr_used, gpr_written, fr_used, fr_written, t_w, store) or None.
        FR registers live in float locals fN; expressions match the handlers."""
        n = (op >> 8) & 15
        m = (op >> 4) & 15
        rn, rm = "r%d" % n, "r%d" % m
        fn, fm = "f%d" % n, "f%d" % m
        U, W, FU, FW = set(), set(), set(), set()
        t_w = store = False
        code = None
        if name == "op_fmov":
            code = "%s = %s;" % (fn, fm); FU.add(m); FW.add(n)
        elif name == "op_fmov_ld":
            code = "%s = u2f(mem_read32(%s));" % (fn, rm); U.add(m); FW.add(n)
        elif name == "op_fmov_inc":
            code = "{ u32 v = mem_read32(%s); %s += 4; %s = u2f(v); }" % (rm, rm, fn); U.add(m); W.add(m); FW.add(n)
        elif name == "op_fmov_r0ld":
            code = "%s = u2f(mem_read32(%s + r0));" % (fn, rm); U.update((m, 0)); FW.add(n)
        elif name == "op_fmov_st":
            code = "mem_write32(%s, f2u(%s));" % (rn, fm); U.add(n); FU.add(m); store = True
        elif name == "op_fmov_dec":
            code = "{ u32 a = %s - 4; mem_write32(a, f2u(%s)); %s = a; }" % (rn, fm, rn); U.add(n); W.add(n); FU.add(m); store = True
        elif name == "op_fmov_r0st":
            code = "mem_write32(%s + r0, f2u(%s));" % (rn, fm); U.update((n, 0)); FU.add(m); store = True
        elif name == "op_fldi0":
            code = "%s = u2f(0u);" % fn; FW.add(n)
        elif name == "op_fldi1":
            code = "%s = u2f(0x3F800000u);" % fn; FW.add(n)
        elif name == "op_flds":
            code = "c->fpul = f2u(%s);" % fn; FU.add(n)
        elif name == "op_fsts":
            code = "%s = u2f(c->fpul);" % fn; FW.add(n)
        elif name == "op_fabs":
            code = "%s = u2f(f2u(%s) & 0x7FFFFFFFu);" % (fn, fn); FU.add(n); FW.add(n)
        elif name == "op_fneg":
            code = "%s = u2f(f2u(%s) ^ 0x80000000u);" % (fn, fn); FU.add(n); FW.add(n)
        elif name in ("op_fadd", "op_fsub", "op_fmul", "op_fdiv"):
            o = {"op_fadd": "+", "op_fsub": "-", "op_fmul": "*", "op_fdiv": "/"}[name]
            code = "%s = FCANON(%s %s %s);" % (fn, fn, o, fm); FU.update((n, m)); FW.add(n)
        elif name == "op_fcmpeq":
            code = "T = %s == %s;" % (fn, fm); FU.update((n, m)); t_w = True
        elif name == "op_fcmpgt":
            code = "T = %s > %s;" % (fn, fm); FU.update((n, m)); t_w = True
        elif name == "op_fmac":
            code = "%s = FCANON(f0 * %s + %s);" % (fn, fm, fn); FU.update((0, n, m)); FW.add(n)
        elif name == "op_fsqrt":
            code = "%s = FCANON(sqrtf(%s));" % (fn, fn); FU.add(n); FW.add(n)
        elif name == "op_fsrra":
            code = "%s = FCANON(1.0f / sqrtf(%s));" % (fn, fn); FU.add(n); FW.add(n)
        elif name == "op_float":
            code = "%s = (f32)(s32)c->fpul;" % fn; FW.add(n)
        elif name == "op_ftrc":
            # the float entry of ftrc_val (sh4_ops.h N18): one vcvt.s32.f32 and the NaN fix, no widening to
            # double first; equal to the double entry for all 2^32 floats (tests/ftrc_check.c, host and Azahar)
            code = "c->fpul = ftrc_val(%s);" % fn; FU.add(n)
        elif name == "op_fipr":
            a, b = (op >> 8) & 0xC, (op >> 6) & 0xC
            code = "f%d = FCANON(f%d * f%d + f%d * f%d + f%d * f%d + f%d * f%d);" % (
                a + 3, a, b, a + 1, b + 1, a + 2, b + 2, a + 3, b + 3)
            FU.update(range(a, a + 4)); FU.update(range(b, b + 4)); FW.add(a + 3)
        elif name == "op_ftrv":
            a = (op >> 8) & 0xC
            code = ("{ f32 v0 = f%d, v1 = f%d, v2 = f%d, v3 = f%d; " % (a, a + 1, a + 2, a + 3) +
                    " ".join("f%d = FCANON(u2f(c->xf[%d]) * v0 + u2f(c->xf[%d]) * v1 + u2f(c->xf[%d]) * v2 + u2f(c->xf[%d]) * v3);"
                             % (a + i, i, 4 + i, 8 + i, 12 + i) for i in range(4)) + " }")
            FU.update(range(a, a + 4)); FW.update(range(a, a + 4))
        elif name == "op_fsca":
            a = n & 14
            code = ("{ u32 a_ = c->fpul; f%d = u2f(fsca(a_)); f%d = u2f(fsca(a_ + 0x4000u)); }"
                    % (a, a + 1)); FW.update((a, a + 1))
        if code is None:
            return None
        return code, U, W, FU, FW, t_w, store

    # ---- block ------------------------------------------------------------------
    def block(self, pc, code, max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, hot=False, stop=None):
        """stop: an offset into code where the block must end (a cut that
        continues into another block starting there)."""
        g = self._build(pc, code, max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, False, stop=stop)
        if g is None:
            return None
        text, n, covered, fall, has_fpu = g
        tkill = self.last_tkill
        if has_fpu and hot:
            # FPSCR.PR = SZ = 0 (single precision, 32-bit moves) is the game's
            # normal mode: a second copy keeps FR in float locals and inlines
            # the FPU ops; any other mode at entry runs the generic copy.
            sp = self._build(pc, code, max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, True, stop=stop)
            if sp is not None:
                text = ("if (LIKELY(!(c->fpscr & (FPSCR_PR | FPSCR_SZ)))) {\n    " + sp[0] +
                        "\n    }\n    {\n    " + text + "\n    }")
                tkill = tkill and self.last_tkill   # either copy may run
        self.last_tkill = tkill
        return text, n, covered, fall

    def member(self, pc, code, max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, spec, stop, rctx):
        """A block as a member of a function (tools/recomp/sh4gen_func.py): the body without
        declarations, on the function's locals, with the function's write-back sets, the slice
        in the local sl, and branches to other members as checked gotos (rctx, see there).
        Returns (text, n, covered, fall, has_fpu, info) or None."""
        return self._build(pc, code, max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, spec, stop=stop, rctx=rctx)

    def _build(self, pc, code, max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, spec, stop=None, rctx=None):
        if (pc & 0xFFFFF000) == 0x8C001000:
            return None
        ut = self.ut is not None   # the untimed set (Untimed): no store exits, sync PCs never covered
        nosl = ut and not self.ut.slices   # ... and no slice accounting (Untimed.slices: kept for budget yields)
        items = []   # ("t", code, n_after, store) | ("h", name, op, addr, n_after) | ("end", text)
        U, W = set(), set()
        uses_t = False
        t_written = False   # some template assigns T (handlers sync T through c->sr)
        n = 0
        off = 0
        fall = None
        loop = False
        L = []
        has_fpu = False
        FU, FW = set(), set()   # FR locals used / assigned (specialised copy only)
        mode = ["sz0"]          # static FPSCR mode in the specialised copy: sz0, sz1 or unknown
        last_w = [frozenset()]  # the general registers the last emitted instruction may write (group_scan)
        last_t = [("t", False, False)]  # the last emitted instruction's effect on T: ("t", reads T, writes T) for a
                                         # template, ("h",) for a handler call (Links tkill)

        def handler_call(name, op, addr, slot=False):
            nonlocal uses_t
            fields, tb = self.access.get(name, ("all", True))
            if fields == "all":
                gpr = frozenset(range(16))
            else:
                gpr = frozenset(((op >> 8) & 15) if f == "RN" else ((op >> 4) & 15) if f == "RM" else f for f in fields)
            pre = ""
            if name in NEEDS_CURPC or slot:
                pre = "c->cur_pc = 0x%08Xu; " % addr
            last_w[0] = gpr     # (every register a handler may touch, read or written)
            return ("h", name, op, gpr, tb, pre, spec and name in FPU_STATE)

        def emit_insn(name, op, addr, slot=False):
            nonlocal uses_t, t_written, has_fpu
            if name in FPU_STATE:
                has_fpu = True
            if spec and name in FPU_STATE:
                if name == "op_fschg":
                    if mode[0] != "unknown":
                        mode[0] = "sz1" if mode[0] == "sz0" else "sz0"
                    last_w[0] = frozenset()
                    last_t[0] = ("t", False, False)
                    return ("t", "c->fpscr ^= FPSCR_SZ;", False)
                f = self.ftmpl(name, op) if mode[0] == "sz0" else None
                if f is not None:
                    c_code, u, w, fu, fw, tw, store = f
                    U.update(u); U.update(w); W.update(w)
                    FU.update(fu); FU.update(fw); FW.update(fw)
                    if tw:
                        uses_t = t_written = True
                    last_w[0] = frozenset(w)
                    last_t[0] = ("t", False, bool(tw))
                    return ("t", c_code, store)
                if name in ("op_lds_fpscr", "op_ldsl_fpscr"):
                    mode[0] = "unknown"
                h = handler_call(name, op, addr, slot)
                last_t[0] = ("h",)
                if h[4]:
                    uses_t = True
                return h
            t = self.tmpl(name, op, addr)
            if t is not None:
                c_code, u, w, tr, tw, store = t
                U.update(u); U.update(w); W.update(w)
                if tr or tw:
                    uses_t = True
                if tw:
                    t_written = True
                last_w[0] = frozenset(w)
                last_t[0] = ("t", bool(tr), bool(tw))
                return ("t", c_code, store)
            h = handler_call(name, op, addr, slot)
            last_t[0] = ("h",)
            if h[4]:
                uses_t = True
            return h

        # call links (CallLinks): the general registers whose value is a literal-pool word of this snapshot, {rn: value}
        kc = {} if (self.clinks is not None and rctx is None and not nosl) else None
        seq = []  # (item, addr, n_after, kind)
        wsets = []  # per seq item: the general registers it may write (group_scan)
        tseq = []   # per seq item: its effect on T (last_t)
        term = None
        while True:
            # The last instruction of the snapshot still fits unless it is a
            # delayed branch (its slot lies beyond): a block that runs to the
            # end then stops where the tracer's next 128-byte entry starts.
            if off + 2 > len(code) or n >= max_insns or (off and off == stop):
                term = ("cut", pc + off)
                fall = off
                break
            addr = pc + off
            if (addr & 0xFFFFF000) == 0x8C001000 and off:
                term = ("cut", addr)
                break
            op = struct.unpack_from("<H", code, off)[0]
            name = self.table[op]
            if self.ut is not None and (self.ut.blocked(addr) or (name in DELAYED and self.ut.blocked(addr + 2))):
                # untimed: never cover a sync PC (Untimed); a branch is never split from its delay slot
                if not off:
                    return None
                term = ("cut", addr)
                fall = off
                break
            if name in DELAYED and off + 4 > len(code):
                term = ("cut", addr)
                fall = off
                break
            if name in COND:
                n += 1
                tgt = (addr + 4 + s8(op & 0xFF) * 2) & 0xFFFFFFFF
                term = ("cond", name, tgt, addr)
                uses_t = True
                fall = off + 2
                break
            if name in DELAYED:
                slot_op = struct.unpack_from("<H", code, off + 2)[0]
                slot_name = self.table[slot_op]
                if slot_name in DELAYED or slot_name in COND or slot_name in SPECIAL_END:
                    return None
                slot_item = emit_insn(slot_name, slot_op, addr + 2, slot=True)
                slot_w = last_w[0]
                rn = (op >> 8) & 15
                if name in ("op_bfs", "op_bts"):
                    uses_t = True
                    fall = off + 2
                if name in ("op_braf", "op_bsrf", "op_jmp", "op_jsr"):
                    U.add(rn)
                term = ("delayed", name, op, addr, slot_item, slot_name, slot_op)
                n += 2
                break
            if name in SPECIAL_END:
                n += 1
                term = ("special", name, op, addr)
                break
            item = emit_insn(name, op, addr)
            n += 1
            seq.append((item, addr, n, name, op))
            wsets.append(last_w[0])
            tseq.append(last_t[0])
            if kc is not None:
                for r_ in last_w[0]:
                    kc.pop(r_, None)
                if name == "op_movl_pc":
                    lo_ = ((((addr + 4) & ~3) + (op & 0xFF) * 4) & 0xFFFFFFFF) - pc
                    if 0 <= lo_ and lo_ + 4 <= len(code):
                        kc[(op >> 8) & 15] = struct.unpack_from("<I", code, lo_)[0]
            off += 2

        # Links: T is killed when the first instruction of the block that touches T writes it (no read, no handler
        # call before it: nothing in between can see c->sr or leave the block). A block with no such instruction
        # keeps T (its predecessor's T reaches its exit), the terminator's bt/bf reads it: both are "not killed".
        self.last_tkill = False
        for ts in tseq:
            if ts[0] != "t" or ts[1]:
                break
            if ts[2]:
                self.last_tkill = True
                break

        # Constant FPU operations (module doc): barriers before the ones the
        # compiler would fold in round-to-nearest.
        insns = [(it, nm, o, ad) for it, ad, _, nm, o in seq]
        if term[0] == "delayed":
            insns.append((term[4], term[5], term[6], term[3] + 2))
        bar = self.fold_scan(pc, insns, spec)
        if bar and self.barriers:
            for i, b_ in bar.items():
                if i < len(seq):
                    it, ad, na, nm, o = seq[i]
                    seq[i] = (self.with_barrier(it, b_), ad, na, nm, o)
                else:
                    term = term[:4] + (self.with_barrier(term[4], b_),) + term[5:]
        # Address groups (group_scan, mem.h): accesses off one value share one RAM test. Not the
        # store-queue runs (rendered below with their own fast path: the same runs as there). The delay
        # slot may join a group (it runs after every check, in the terminator's code), never start one.
        sq_skip = set()
        k_ = 0
        while k_ < len(seq):
            s0_ = self.sq_store_of(seq[k_])
            j_ = k_
            if s0_:
                while j_ < len(seq) and self.sq_store_of(seq[j_]) and self.sq_store_of(seq[j_])[0] == s0_[0]:
                    j_ += 1
            if j_ - k_ >= 2:
                sq_skip.update(range(k_, j_))
                k_ = j_
            else:
                k_ += 1
        gsetup = {}
        if self.groups:
            gseq, gw = list(seq), list(wsets)
            if term[0] == "delayed":
                gseq.append((term[4], term[3] + 2, n, term[5], term[6]))
                gw.append(slot_w)
            gmem, gsetup = group_scan(gseq, gw, sq_skip)
            if gmem:
                group_selfcheck(gseq, gw, gmem, gsetup)
                assert all(i_ < len(seq) for i_ in gsetup), "a group starting in the delay slot"
            for i_, (gid_, kk_) in gmem.items():
                it_, ad_, na_, nm_, o_ = gseq[i_]
                git_ = ("t", group_access(it_[1], gid_, kk_), it_[2])
                if i_ < len(seq):
                    seq[i_] = (git_, ad_, na_, nm_, o_)
                else:
                    term = term[:4] + (git_,) + term[5:]
            self.group_stats[0] += len(gsetup)
            self.group_stats[1] += len(gmem)
        info = None
        if rctx is not None:
            # Facts the function generator needs (its pass over every member), then the
            # function's sets in place of this block's own: every register any member uses is a
            # local loaded at the function's entry, and the exits write back what any path to
            # them may have changed (rctx "wb", "t_wb", "wbf"; sh4gen_func.py).
            slot_it = term[4] if term[0] == "delayed" else None

            def risky(it):   # a store, or a handler that may store or set c->irq_dirty
                return (it[0] == "t" and it[2]) or (it[0] == "h" and it[1] in self.irq)
            fpscr_w = any(it[0] == "h" and it[1] in ("op_lds_fpscr", "op_ldsl_fpscr") for it, _, _, _, _ in seq) or (
                slot_it is not None and slot_it[0] == "h" and slot_it[1] in ("op_lds_fpscr", "op_ldsl_fpscr"))
            info = {"U": set(U), "W": set(W), "uses_t": uses_t, "t_written": t_written, "FU": set(FU), "FW": set(FW),
                    "has_fpu": has_fpu, "mode_end": mode[0], "succ": [], "fold_end": self.fold_end,
                    "fpscr_write": fpscr_w,
                    "may_store": any(risky(it) for it, _, _, _, _ in seq) or (slot_it is not None and risky(slot_it)),
                    "slot_dirty": slot_it is not None and risky(slot_it),
                    # untimed: only a slot handler that may set c->irq_dirty in fast mode (Untimed.irq)
                    "slot_dirty_ut": (self.ut is not None and slot_it is not None and slot_it[0] == "h"
                                      and slot_it[1] in self.ut.irq)}
            U, W = set(rctx["load"]), set(rctx["wb"])
            uses_t, t_written = rctx["uses_t"], rctx["t_wb"]
            FU, FW = (set(rctx["loadf"]), set(rctx["wbf"])) if spec else (set(), set())
        regs = sorted(U)
        decl = " ".join("u32 r%d = c->r[%d];" % (k, k) for k in regs)
        if uses_t:
            decl += " u32 T = c->sr & 1;"
        if FU:
            decl += " " + " ".join("f32 f%d = u2f(c->fr[%d]);" % (k, k) for k in sorted(FU))
        # Only locals some template assigns can differ from c->r / c->sr
        # (handler calls reload everything they may change), so only those
        # are written back.
        wb_list = ["c->r[%d] = r%d;" % (k, k) for k in sorted(W)]
        if t_written:
            wb_list.append("c->sr = (c->sr & ~1u) | T;")
        WBG = " ".join(wb_list)
        WB_R = " ".join("c->r[%d] = r%d;" % (k, k) for k in sorted(W))        # the exit's general registers
        WB_T = "c->sr = (c->sr & ~1u) | T;" if t_written else ""              # ... and T (Links: the part a link may skip)
        RLG = " ".join("r%d = c->r[%d];" % (k, k) for k in regs) + (" T = c->sr & 1;" if uses_t else "")
        WBF = " ".join("c->fr[%d] = f2u(f%d);" % (k, k) for k in sorted(FW))
        RLF = " ".join("f%d = u2f(c->fr[%d]);" % (k, k) for k in sorted(FU))
        WB = (WBG + " " + WBF).strip()
        RL = RLG

        counted = [False]
        Wset, Uset = set(W), set(regs)

        def sync_before(gpr, tb):
            """Write back the locals a handler can read (only modified ones differ)."""
            out = ["c->r[%d] = r%d;" % (k, k) for k in sorted(gpr & Wset)]
            if tb and t_written:
                out.append("c->sr = (c->sr & ~1u) | T;")
            return " ".join(out)

        def sync_after(gpr, tb):
            """Reload the locals a handler can change."""
            out = ["r%d = c->r[%d];" % (k, k) for k in sorted(gpr & Uset)]
            if tb and uses_t:
                out.append("T = c->sr & 1;")
            return " ".join(out)

        def store_code(code):
            """RAM stores go through mem_wN, which skips the store counter and
            returns nonzero only for slow-path (hardware) stores. The counter
            only has to change when a block stores (idle-loop check), so the
            block's first store bumps it once."""
            for k in ("8", "16", "32"):
                code = code.replace("mem_write%s(" % k, "hw_ |= mem_w%s(" % k)
                code = code.replace("mem_write%sg(" % k, "hw_ |= mem_w%sg(" % k)   # an address group's store
            pre = ""
            if not counted[0]:
                pre = "c->mem_stores++; "
                counted[0] = True
            if ut:
                # untimed: no store exit (Untimed), so the slow-path flag is not needed
                return pre + code.replace("hw_ |= ", "(void)")
            return pre + "{ u32 hw_ = 0; " + code

        def SL(k):
            """The slice update of an exit after k instructions of this block (a function's
            member counts the slice in the local sl). Untimed: none."""
            if nosl:
                return ""
            return ("c->slice_left -= %d;" % k) if rctx is None else ("c->slice_left = sl - %d;" % k)

        def irq_exit(next_pc, n_after, cond="UNLIKELY(c->irq_dirty)"):
            """After a templated store that may have hit hardware: leave, and
            the dispatcher takes a pending interrupt. (Rare; an in-block check
            here would put a call into every store's slow path, and the
            locals would have to survive it.) Untimed: none (a store never sets
            c->irq_dirty in fast mode)."""
            if ut:
                return ""
            return "if (%s) { %s c->pc = 0x%08Xu; %s return; }" % (cond, WB, next_pc, SL(n_after))

        def irq_check(next_pc, n_after):
            """After a handler call that may set c->irq_dirty (sh4recomp.py
            load_irq_handlers; an SR write sets it only when it clears BL or lowers IMASK, see
            sh4_set_sr): take a pending interrupt like the dispatcher would
            (recomp_irq_taken, recomp.h) and leave only if one was taken;
            otherwise carry on in the block. The locals stay valid: nothing
            changes registers unless an interrupt is taken, and the handler
            call already made them live across a call. Untimed: the same without the
            slice (only after the handlers of Untimed.irq, the unmask points)."""
            if nosl:
                return "if (UNLIKELY(c->irq_dirty)) { %s c->pc = 0x%08Xu; if (recomp_irq_taken(c)) return; }" % (WB, next_pc)
            return ("if (UNLIKELY(c->irq_dirty)) { %s c->pc = 0x%08Xu; if (recomp_irq_taken(c)) { %s return; } }"
                    % (WB, next_pc, SL(n_after)))

        def render(item, addr, n_after, name):
            out = []
            if item[0] == "t":
                if item[2] and "mem_write" in item[1]:
                    out.append(store_code(item[1]))
                    if not ut:
                        out.append(irq_exit(addr + 2, n_after, "UNLIKELY(hw_) && UNLIKELY(c->irq_dirty)") + " }")
                    return " ".join(out)
                out.append(item[1])
                if item[2] and not ut:  # store: may hit hardware that raises an interrupt
                    out.append(irq_exit(addr + 2, n_after))
            else:
                _, hname, op, gpr, tb, pre, fpr = item
                out.append(sync_before(gpr, tb))
                if fpr:
                    out.append(WBF)
                out.append("%s%s(c, 0x%04X);" % (pre, hname, op))
                out.append(sync_after(gpr, tb))
                if fpr:
                    out.append(RLF)
                if hname in (self.ut.irq if ut else self.irq):
                    out.append(irq_check(addr + 2, n_after))
            return " ".join(x for x in out if x)

        def render_slot(item):
            if item[0] == "t":
                # stores in a slot: the interpreter checks irq after the branch, so do we (dispatcher)
                if item[2] and "mem_write" in item[1]:
                    code = item[1]
                    for k in ("8", "16", "32"):
                        code = code.replace("mem_write%s(" % k, "(void)mem_w%s(" % k)
                        code = code.replace("mem_write%sg(" % k, "(void)mem_w%sg(" % k)   # an address group's store
                    return "c->mem_stores++; " + code
                return item[1]
            _, hname, op, gpr, tb, pre, fpr = item
            s = "c->in_delay_slot = 1; " + sync_before(gpr, tb) + " "
            if fpr:
                s += WBF + " "
            s += "%s%s(c, 0x%04X); c->in_delay_slot = 0;" % (pre, hname, op)
            s += " " + sync_after(gpr, tb)
            if fpr:
                s += " " + RLF
            return s

        # A loop whose body always stores can never pass the idle check (the
        # store counter changes every pass), so its back edge skips it and
        # keeps the registers in locals.
        always_stores = any(it[0] == "t" and it[2] and "mem_write" in it[1] for it, _, _, _, _ in seq)
        if kind_slot_store(term):
            always_stores = True

        def go(tgt, cost, idle=None, call=False):
            """Leave this block for a static target: chain to it. In a function, a branch to
            another member (not a call) becomes a goto, taken only where the dispatcher would run
            that member next (recomp_func.h); otherwise the same exit as a block's."""
            if rctx is not None:
                info["succ"].append((tgt, not call))
                lab = None if call or (spec and mode[0] != "sz0") else rctx["labels"].get(tgt)
                if lab is not None and nosl:
                    # untimed: no slice; the stop test after the idle check stays
                    # (sh4_stop sets c->irq_dirty: an idle loop inside the function must still stop); the goto
                    # is taken unless a delay-slot handler set c->irq_dirty or a store hit watched code
                    out = []
                    if idle is not None and tgt < idle:
                        out.append("if (UNLIKELY(idle_back_fast(c, 0x%08Xu))) { %s idle_back_slow(c);"
                                   " if (UNLIKELY(c->irq_dirty)) { c->pc = 0x%08Xu; return; } }" % (tgt, WB, tgt))
                    conds = []
                    if info["slot_dirty_ut"]:
                        conds.append("!c->irq_dirty")
                    if info["may_store"]:
                        conds.append("c->code_gen == gen0")
                    if not conds:
                        out.append("FUNC_STAT(gotos); goto %s;" % lab)
                        return " ".join(out)
                    out.append("if (LIKELY(%s)) { FUNC_STAT(gotos); goto %s; }" % (" && ".join(conds), lab))
                    out.append("FUNC_STAT(leaves); %s c->pc = 0x%08Xu; RECOMP_NEXT(c);" % (WB, tgt))
                    return " ".join(out)
                if lab is not None:
                    out = ["sl -= %d;" % cost]
                    if idle is not None and tgt < idle:
                        # the interpreter's idle_check of a taken backward branch; a stop sets c->irq_dirty
                        out.append("if (UNLIKELY(idle_back_fast(c, 0x%08Xu))) { %s idle_back_slow(c);"
                                   " if (UNLIKELY(c->irq_dirty)) { c->pc = 0x%08Xu; c->slice_left = sl; return; } }"
                                   % (tgt, WB, tgt))
                    conds = ["sl >= %d" % rctx["n"][tgt]]
                    if info["slot_dirty_ut" if ut else "slot_dirty"]:
                        conds.append("!c->irq_dirty")
                    if info["may_store"]:
                        conds.append("c->code_gen == gen0")
                    out.append("if (LIKELY(%s)) { FUNC_STAT(gotos); goto %s; }" % (" && ".join(conds), lab))
                    out.append("FUNC_STAT(leaves); %s c->pc = 0x%08Xu; c->slice_left = sl; RECOMP_NEXT(c);" % (WB, tgt))
                    return " ".join(out)
            ic = ("idle_check(c, 0x%08Xu, 0x%08Xu); " % (tgt, idle)) if idle is not None else ""
            lk = self.links.targets.get(tgt) if (self.links is not None and rctx is None and not nosl) else None
            if lk is not None:
                # a direct link (Links): the registers the block changed now, the slice charged and the target
                # called when it fits; c->pc, and T when the target kills it, only on the other path. The idle check
                # reads c->r, c->sr and the stores counter, not c->pc, and sees T (so no skip with one).
                lname, lnt, lkill = lk
                skip_t = bool(WB_T) and self.links.tskip and lkill and idle is None
                common = " ".join(x for x in (WB_R, WBF, "" if skip_t else WB_T) if x)
                self.links.used.add(tgt)
                self.links.stats["linked"] += 1
                self.links.stats["tskip"] += 1 if skip_t else 0
                return "%s %sRECOMP_LINK(c, %s, 0x%08Xu, %d, %d, %s);" % (
                    common, ic, lname, tgt, cost, lnt, WB_T if skip_t else "(void)0")
            return "%s c->pc = 0x%08Xu; %s%s RECOMP_NEXT(c);" % (WB, tgt, ic, SL(cost))

        def back_edge(tgt, cost, slot=""):
            if always_stores and nosl:
                # untimed: no slice; leave only if something set c->irq_dirty (a stop or an unmask)
                return "%s if (UNLIKELY(c->irq_dirty)) { %s c->pc = 0x%08Xu; return; } continue;" % (slot, WB, tgt)
            if always_stores:
                return ("%s c->slice_left -= %d; if (UNLIKELY(c->stop || c->slice_left < %d)) { %s c->pc = 0x%08Xu; return; } continue;"
                        % (slot, cost, cost, WB, tgt))
            return None

        def loop_end(k, cont=" continue;"):
            """A self-loop's back edge after its idle check: exact, the slice and the stop; untimed, leave only
            if something set c->irq_dirty (sh4_stop sets it: the idle check's stop)."""
            if nosl:
                return "if (UNLIKELY(c->irq_dirty)) return;" + cont
            return "c->slice_left -= %d; if (c->stop || c->slice_left < %d) return;%s" % (k, k, cont)

        def dyn_end(k):
            """An exit through a computed target: exact, the slice (the regex at the end makes it a chain);
            untimed, the chain."""
            return "RECOMP_NEXT(c);" if nosl else "c->slice_left -= %d; return;" % k

        def rpush(ret):
            """A call's return link (RLinks; recomp.h RECOMP_RPUSH): when the return address starts a v2 block that the
            links may target, the call stores both in the return links' cache; that block becomes a link target (so
            it is verified at fast-mode start). Only in v2 blocks of a set with links (a function's members never
            push: their returns come back into the function, no link target)."""
            if self.rlinks is None or self.links is None or rctx is not None or nosl or ret is None:
                return ""
            lk = self.links.targets.get(ret)
            if lk is None or lk[1] > RL_NEED:
                return ""
            self.links.used.add(ret)
            self.rlinks.stats["push"] += 1
            return "RECOMP_RPUSH(c, 0x%08Xu, %s); " % (ret, lk[0])

        def rts_end(k):
            """rts: the return link (RECOMP_RPOP; a function's member RECOMP_RPOPF) in a set with links, else dyn_end."""
            if self.rlinks is None or nosl:
                return dyn_end(k)
            self.rlinks.stats["pop_fn" if rctx is not None else "pop"] += 1
            return "c->slice_left -= %d; %s" % (k, "RECOMP_RPOPF(c);" if rctx is not None else "RECOMP_RPOP(c);")

        def call_end(k, rn_, ret=None):
            """jsr / jmp @Rn: a call link (CallLinks) when Rn holds a literal word of this snapshot that is a code
            address, else dyn_end. The register is read before the delay slot (the generated `u32 t = rN`). ret (jsr):
            the return address, which the call stores for the return links (rpush)."""
            kv = kc.get(rn_) if kc is not None else None
            if kv is not None and (kv & 0x1C000000) == 0x0C000000 and not (kv & 1):
                ci = self.clinks.index(kv)
                if ci is not None:
                    self.clinks.stats["sites"] += 1
                    return "c->slice_left -= %d; %sRECOMP_CLINK(c, %d);" % (k, rpush(ret), ci)
            return rpush(ret) + dyn_end(k)

        def sq_store(i):
            return self.sq_store_of(seq[i])

        # Runs of pre-decrement stores through one pointer (how the games fill
        # a store queue before `pref`): one check that the whole run lies in
        # the store-queue area, then direct writes (what mem_w32 does there);
        # anything else takes the per-store code.
        i = 0
        while i < len(seq):
            s0 = sq_store(i)
            j = i
            if s0:
                while j < len(seq) and sq_store(j) and sq_store(j)[0] == s0[0]:
                    j += 1
            if j - i < 2:
                if i in gsetup:
                    # an address group's check, just before its first access (mem.h mem_grp)
                    gid_, base_, span_, s0_, s1_ = gsetup[i]
                    if s0_ is None:
                        L.append("u8 *gp%d = mem_grp(%s, %du);" % (gid_, base_, span_))
                    else:
                        L.append("u8 *gp%d = mem_grp_st(%s, %du, %du, %du);" % (gid_, base_, span_, s0_, s1_))
                r = render(*seq[i][:4])
                if r:
                    L.append(r)
                i += 1
                continue
            base = "r%d" % s0[0]
            span = 4 * (j - i)
            has_pref = j < len(seq) and seq[j][3] == "op_pref" and ((seq[j][4] >> 8) & 15) == s0[0]
            if not counted[0]:
                L.append("c->mem_stores++;")
                counted[0] = True
            fast = ["if (LIKELY((%s & 0xFC000000u) == 0xE0000000u && ((%s - %du) & 0xFC000000u) == 0xE0000000u)) {"
                    % (base, base, span)]
            for k in range(i, j):
                fast.append("{ u32 a = %s - 4; g_sq[(a >> 2) & 15] = %s; %s = a; }" % (base, sq_store(k)[1], base))
            end = j + 1 if has_pref else j
            if has_pref:
                _, paddr, pn_after, _, _ = seq[j]
                fast.append(("mem_sq_flush(%s);" % base) if ut else "mem_sq_flush(%s); %s" % (base, irq_exit(paddr + 2, pn_after)))
            fast.append("} else {")
            for k in range(i, end):
                r = render(*seq[k][:4])
                if r:
                    fast.append(r)
            fast.append("}")
            L.append(" ".join(fast))
            i = end

        kind = term[0]
        # (terminator kind, its offset: where a cut leaves, or the branch /
        # special instruction) for splitting the block into pieces
        self.last_shape = (kind, off)
        term_start = len(L)
        if kind == "cut":
            L.append(go(term[1], n))
        elif kind == "special":
            _, name, op, addr = term
            if nosl:
                L.append("%s c->cur_pc = 0x%08Xu; c->pc = 0x%08Xu; %s(c, 0x%04X); return;" % (WB, addr, addr + 2, name, op))
            else:
                L.append("%s %sc->cur_pc = 0x%08Xu; c->pc = 0x%08Xu; %s(c, 0x%04X); c->slice_left -= %d; return;"
                         % (WB, "" if rctx is None else "c->slice_left = sl; ", addr, addr + 2, name, op, n))
        elif kind == "cond":
            _, name, tgt, addr = term
            cond = "T" if name == "op_bt" else "!T"
            if tgt == pc and rctx is None:
                loop = True
                be = back_edge(tgt, n)
                if be:
                    L.append("if (%s) { %s }" % (cond, be))
                else:
                    L.append("if (%s) { %s c->pc = 0x%08Xu; idle_check(c, 0x%08Xu, 0x%08Xu); %s }"
                             % (cond, WB, tgt, tgt, addr, loop_end(n)))
                L.append(go(addr + 2, n))
            else:
                L.append("if (%s) { %s } %s" % (cond, go(tgt, n, addr), go(addr + 2, n)))
        else:  # delayed
            _, name, op, addr, slot_item, slot_name, slot_op = term
            slot = render_slot(slot_item)
            rn = (op >> 8) & 15
            if name in ("op_bfs", "op_bts"):
                tgt = (addr + 4 + s8(op & 0xFF) * 2) & 0xFFFFFFFF
                cond = "T" if name == "op_bts" else "!T"
                if tgt == pc and rctx is None:
                    loop = True
                    be = back_edge(tgt, n, slot)
                    if be:
                        L.append("if (%s) { %s }" % (cond, be))
                    else:
                        L.append("if (%s) { %s %s c->pc = 0x%08Xu; idle_check(c, 0x%08Xu, 0x%08Xu); %s }"
                                 % (cond, slot, WB, tgt, tgt, addr, loop_end(n)))
                else:
                    L.append("if (%s) { %s %s }" % (cond, slot, go(tgt, n, addr)))
                L.append(go(addr + 2, n - 1))
            elif name == "op_bra":
                tgt = (addr + 4 + disp12(op) * 2) & 0xFFFFFFFF
                if tgt == pc and rctx is None:
                    loop = True
                    be = back_edge(tgt, n, slot)
                    if be:
                        L.append(be)
                    else:
                        L.append("%s %s c->pc = 0x%08Xu; idle_check(c, 0x%08Xu, 0x%08Xu); %s"
                                 % (slot, WB, tgt, tgt, addr, loop_end(n, "")))
                else:
                    L.append("%s %s" % (slot, go(tgt, n, addr)))
            elif name == "op_bsr":
                tgt = (addr + 4 + disp12(op) * 2) & 0xFFFFFFFF
                L.append("c->pr = 0x%08Xu; %s %s%s" % (addr + 4, slot, rpush(addr + 4), go(tgt, n, call=True)))
            elif name == "op_braf":
                L.append("{ u32 t = 0x%08Xu + r%d; %s %s c->pc = t; } %s" % (addr + 4, rn, slot, WB, dyn_end(n)))
            elif name == "op_bsrf":
                L.append("{ u32 t = 0x%08Xu + r%d; c->pr = 0x%08Xu; %s %s c->pc = t; } %s%s"
                         % (addr + 4, rn, addr + 4, slot, WB, rpush(addr + 4), dyn_end(n)))
            elif name == "op_jmp":
                L.append("{ u32 t = r%d; %s %s c->pc = t; } %s" % (rn, slot, WB, call_end(n, rn)))
            elif name == "op_jsr":
                L.append("{ u32 t = r%d; c->pr = 0x%08Xu; %s %s c->pc = t; } %s" % (rn, addr + 4, slot, WB, call_end(n, rn, addr + 4)))
            else:  # rts
                L.append("{ u32 t = c->pr; %s %s c->pc = t; } %s" % (slot, WB, rts_end(n)))

        # Normal exits continue straight into the next block (RECOMP_NEXT);
        # exceptions/traps (special) return to the dispatcher.
        if kind != "special" and not nosl:   # (untimed without slices: the exits are written as chains already)
            for i in range(term_start, len(L)):
                L[i] = re.sub(r"c->slice_left -= (\d+); return;", r"c->slice_left -= \1; RECOMP_NEXT(c);", L[i])
                if rctx is not None:   # a member's dynamic exits: the slice from the local sl
                    L[i] = re.sub(r"c->slice_left -= (\d+); (RECOMP_NEXT|RECOMP_RPOPF)\(c\);", r"c->slice_left = sl - \1; \2(c);", L[i])

        if n == 0:
            return None
        covered = min(len(code), off + 4)
        if ut:
            covered = self.ut.clamp(pc, covered)
        if rctx is not None:
            return "\n    ".join(L), n, covered, fall, has_fpu, info
        body ="\n        ".join(L) if loop else "\n    ".join(L)
        if loop:
            text = (decl + "\n    for (;;) {\n        " + body + "\n    }") if decl else ("for (;;) {\n        " + body + "\n    }")
        else:
            text = (decl + "\n    " + body) if decl else body
        return text, n, covered, fall, has_fpu
