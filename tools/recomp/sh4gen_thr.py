"""SH-4 block code generator, threaded (compact) tier.

Used by tools/recomp/sh4recomp.py for blocks that run rarely or were found only by
static discovery (count-0 trace records): v2 (tools/recomp/sh4gen_v2.py) spends 77 to
152 bytes of ARM code per guest instruction on speed, this tier about 12.

Same block boundaries, hashes and table entries as v2, so either tier can
serve any block. The code is call-threaded and position-independent:

  * every instruction is one call to a shared routine specialised on its
    opcode, Sh4 *k_XXXX(Sh4 *c) { op_name(c, 0xXXXX); return c; }, in the
    generated library source/recomp/recomp_klib.c. Returning c keeps it in
    the first argument register from call to call, so a register op costs a
    single `bl`. Opcodes used fewer than --klib-min times get no routine of
    their own and call kx(c, op), which runs the interpreter's own handler
    (g_ops[op]): static discovery brings in thousands of rare opcodes that
    would otherwise each add a routine;
  * guest registers stay in c->r (nothing to write back at exits);
  * no address is compiled in: c->pc holds the block's entry PC while the
    block runs (the dispatcher and every chained exit set it before the
    call, and nothing in a block body writes it), so PC-relative loads,
    mova (kpc), branch targets and return addresses are computed from it
    and from the instruction's index in the block. The C of a block then
    depends only on its code bytes: identical code at several addresses
    (the event library copies, 0x0C/0x8C mirrors) shares one function, with
    a table entry per address;
  * a routine whose handler may set c->irq_dirty returns c with bit 0 set
    when it did (THR_TAG, recomp_thr.h): the block tests one bit. After a
    store (the flag can only come from a hardware register) the block
    leaves, as v2 does after a templated store that hit hardware, and the
    dispatcher takes the interrupt (cx_irqx); after an SR write or a store
    queue flush it does what v2's in-block check does (cx_irqt: take a
    pending interrupt, leave only if one was taken). In a delay slot nothing
    is tested (the interpreter checks after the branch): the exit helpers
    clear the bit;
  * every terminator is a tail call of a shared exit helper (recomp_thr.c)
    that sets pc (static targets come from the branch opcode, read from
    RAM: the block's hash covers it), runs the idle-loop check where the
    interpreter would, charges the slice and chains to the next block
    exactly like RECOMP_NEXT.

No FPU-mode copies, pieces or regions. The handlers run in the interpreter's
order with the interpreter's code, so the tier is exact by construction;
the 5,600-frame gate checks it like every other generator change.
"""
import os
import re
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

# Handlers whose body does nothing (no state change at all).
EMPTY = {"op_nop", "op_cacheop", "op_ldtlb"}
# Handlers that read or write PR (besides the branches).
PR_OPS = {"op_sts_pr", "op_lds_pr", "op_stsl_pr", "op_ldsl_pr"}
# PC-relative handlers: run by kpc from the block's entry PC.
PC_REL = {"op_mova", "op_movl_pc", "op_movw_pc"}


def handler_bodies():
    from sh4gen_v2 import strip_census   # census hooks are no-ops in generated code
    src = open(os.path.join(ROOT, "source", "core", "sh4_ops.h"), encoding="utf-8").read()
    out = {}
    for m in re.finditer(r"static inline (?:__attribute__\(\(always_inline\)\) )?\w+ (op_\w+)\(Sh4 \*c, u16 op\) \{", src):
        i = m.end()
        depth = 1
        j = i
        while depth and j < len(src):
            if src[j] == "{":
                depth += 1
            elif src[j] == "}":
                depth -= 1
            j += 1
        out[m.group(1)] = strip_census(src[i:j])
    return out


def irq_classes(irq_handlers):
    """For the handlers sh4recomp.py says may set c->irq_dirty: "leave" (it
    can only come from a store to a hardware register), "none" (the only
    reason was pop32, a load like any other) or "check" (SR/FPSCR writes,
    store-queue flushes, anything else)."""
    bodies = handler_bodies()
    out = {}
    for n in irq_handlers:
        b = bodies.get(n, "")
        if re.search(r"sh4_set_sr|sh4_set_fpscr|irq_dirty|mem_sq_flush|exec_slot|sh4_stop", b):
            out[n] = "check"
        elif re.search(r"mem_write|push32", b):
            out[n] = "leave"
        elif "pop32" in b and not (set(re.findall(r"\b([A-Za-z_]\w*)\s*\(", b)) - {"pop32", "sh4_set_fpscr", "bank_reg"}):
            out[n] = "none"
        else:
            out[n] = "check"
    return out


class Gen:
    def __init__(self, table, irq_handlers, access, untimed=None):
        self.table = table
        self.irq = irq_classes(irq_handlers)
        self.access = access          # sh4gen_v2.load_access(): registers each handler touches
        self.last_shape = None
        # The untimed set (F2: sh4gen_v2.Untimed, sh4recomp.py --untimed): no store exit (cx_irqx), the in-block
        # interrupt check (cx_irqt) only after the handlers of Untimed.irq, no slice (recomp_thr.c built with
        # -DSA_FAST_UNTIMED), and no block covers a sync PC.
        self.ut = untimed
        if untimed is not None:
            self.irq = {n: "check" for n in untimed.irq}

    def tagging(self, name):
        """Does this handler's library routine return a tagged pointer?"""
        return self.irq.get(name, "none") != "none"

    def touches(self, name, op, reg):
        """May the (delay-slot) instruction read or write general register reg?"""
        if name in EMPTY:
            return False
        if name == "op_mova":
            return reg == 0
        if name in ("op_movl_pc", "op_movw_pc"):
            return reg == (op >> 8) & 15
        fields, _ = self.access.get(name, ("all", True))
        if fields == "all":
            return True
        regs = {((op >> 8) & 15) if f == "RN" else ((op >> 4) & 15) if f == "RM" else f for f in fields}
        return reg in regs

    def insn(self, name, op, i, slot):
        """C for the block's i-th instruction (0-based; a delay slot is never
        tested for interrupts)."""
        if name in EMPTY:
            return ""
        if name in PC_REL:
            return "c = kpc(c, 0x%Xu);" % ((i << 16) | op)
        s = "c = k_%04X(c);" % op
        kind = self.irq.get(name, "none")
        if not slot and kind == "leave":
            s += " if (UNLIKELY(THR_TAGGED(c))) THR_TAIL return cx_irqx(c, %d);" % (i + 1)
        elif not slot and kind == "check":
            s += " if (UNLIKELY(THR_TAGGED(c)) && !(c = cx_irqt(c, %d))) return;" % (i + 1)
        return s

    def block(self, pc, code, max_insns, COND, DELAYED, SPECIAL_END, stop=None):
        """Returns (c_body, n_insns, covered_bytes, fallthrough_offset or None)
        or None, exactly the boundaries of sh4gen_v2.Gen._build. The body
        depends only on the code bytes (and on where the block was cut)."""
        if (pc & 0xFFFFF000) == 0x8C001000:
            return None
        L = []
        n = 0
        off = 0
        fall = None
        term = None
        while True:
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
                # untimed: never cover a sync PC (sh4gen_v2.Untimed; the same cut as sh4gen_v2's)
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
                term = ("cond", name, op, addr)
                fall = off + 2
                break
            if name in DELAYED:
                slot_op = struct.unpack_from("<H", code, off + 2)[0]
                slot_name = self.table[slot_op]
                if slot_name in DELAYED or slot_name in COND or slot_name in SPECIAL_END:
                    return None
                if name in ("op_bfs", "op_bts"):
                    fall = off + 2
                term = ("delayed", name, op, addr, slot_name, slot_op)
                n += 2
                break
            if name in SPECIAL_END:
                n += 1
                term = ("special", name, op, addr)
                break
            s = self.insn(name, op, n, False)
            n += 1
            if s:
                L.append(s)
            off += 2
        self.last_shape = (term[0], off)
        if n == 0:
            return None
        kind = term[0]
        T = "THR_TAIL return "
        # Body instructions are consecutive from the entry: instruction i is
        # at c->pc + 2i, a cut leaves for c->pc + 2n, a branch is
        # instruction n - 1 (n - 2 with its delay slot).
        if kind == "cut":
            L.append(T + "cx_cut(c, %d);" % n)
        elif kind == "special":
            L.append(T + "cx_sp(c, %d);" % n)
        elif kind == "cond":
            _, name, op, addr = term
            L.append(T + "cx_%s(c, %d);" % ("bt" if name == "op_bt" else "bf", n))
        else:
            _, name, op, addr, slot_name, slot_op = term
            slot = self.insn(slot_name, slot_op, n - 1, True)
            rn = (op >> 8) & 15
            pr_free = slot_name not in PR_OPS
            rn_free = not self.touches(slot_name, slot_op, rn)
            ret = "c->pc + %du" % (2 * n)   # the branch's PC + 4
            if name in ("op_bfs", "op_bts"):
                # taken: the slot runs, then the target; not taken: the slot
                # instruction is the next ordinary instruction (the cut at n - 1)
                cond = "(c->sr & SR_T)" if name == "op_bts" else "!(c->sr & SR_T)"
                L.append("if (%s) { %s %scx_bsx(c, %d); } %scx_cut(c, %d);" % (cond, slot, T, n, T, n - 1))
            elif name == "op_bra":
                L.append("%s %scx_bra(c, %d);" % (slot, T, n))
            elif name == "op_bsr":
                if pr_free:
                    L.append("%s %scx_bsr(c, %d);" % (slot, T, n))
                else:  # PR is set before the slot runs
                    L.append("c->pr = %s; %s %scx_d12(c, %d);" % (ret, slot, T, n))
            elif name == "op_braf":
                if rn_free:
                    L.append("%s %scx_braf(c, %d);" % (slot, T, n))
                else:
                    L.append("{ u32 t = %s + c->r[%d]; %s %scx_go(c, t, %d); }" % (ret, rn, slot, T, n))
            elif name == "op_bsrf":
                if rn_free and pr_free:
                    L.append("%s %scx_bsrf(c, %d);" % (slot, T, n))
                else:
                    L.append("{ u32 t = %s + c->r[%d]; c->pr = %s; %s %scx_go(c, t, %d); }" % (ret, rn, ret, slot, T, n))
            elif name == "op_jmp":
                if rn_free:
                    L.append("%s %scx_jmp(c, %d);" % (slot, T, n))
                else:
                    L.append("{ u32 t = c->r[%d]; %s %scx_go(c, t, %d); }" % (rn, slot, T, n))
            elif name == "op_jsr":
                if rn_free and pr_free:
                    L.append("%s %scx_jsr(c, %d);" % (slot, T, n))
                else:
                    L.append("{ u32 t = c->r[%d]; c->pr = %s; %s %scx_go(c, t, %d); }" % (rn, ret, slot, T, n))
            else:  # rts: the target is PR before the slot runs
                if slot_name not in ("op_lds_pr", "op_ldsl_pr"):
                    L.append("%s %scx_rts(c, %d);" % (slot, T, n))
                else:
                    L.append("{ u32 t = c->pr; %s %scx_go(c, t, %d); }" % (slot, T, n))
        covered = min(len(code), off + 4)
        if self.ut is not None:
            covered = self.ut.clamp(pc, covered)
        return "\n    ".join(x for x in L if x), n, covered, fall

    def kx_name(self, op):
        """The routine a threaded block calls for an opcode without a library routine: kx (exact: always
        tagged); untimed, kx (untagged) or kxt (tagged) for the handlers of Untimed.irq (recomp_thr.h)."""
        if self.ut is not None and self.tagging(self.table[op]):
            return "kxt"
        return "kx"

    def klib_source(self, abi, thr_abi, ops):
        """recomp_klib.c: one routine per dedicated opcode (ops: opcodes)."""
        out = ["/* Generated by tools/sh4recomp.py%s (threaded tier opcode library) - do not edit. */"
               % (" --untimed" if self.ut is not None else ""),
               "#define SH4GEN_ABI %d" % abi, "#define SH4THR_ABI %d" % thr_abi,
               '#include "../core/recomp_thr.h"', ""]
        for o in sorted(ops):
            name = self.table[o]
            ret = "THR_TAG(c)" if self.tagging(name) else "c"
            out.append("Sh4 *k_%04X(Sh4 *c) { %s(c, 0x%04X); return %s; }" % (o, name, o, ret))
        return "\n".join(out) + "\n"


def file_header(abi, thr_abi, ops, untimed=False):
    """Start of a threaded block file: the stamps, the helpers, and the
    library routines this file calls."""
    out = ["/* Generated by tools/sh4recomp.py%s (threaded tier) - do not edit. */" % (" --untimed" if untimed else ""),
           "#define SH4GEN_ABI %d" % abi, "#define SH4THR_ABI %d" % thr_abi,
           '#include "../core/recomp_thr.h"', ""]
    out += ["Sh4 *k_%04X(Sh4 *c);" % o for o in sorted(ops)]
    return "\n".join(out) + "\n\n"
